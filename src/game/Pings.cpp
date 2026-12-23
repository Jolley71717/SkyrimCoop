#include "game/Pings.h"

#include "Config.h"
#include "MainThread.h"
#include "Text.h"
#include "game/FriendMarkers.h"
#include "game/LocalPlayer.h"
#include "game/MapRules.h"
#include "game/MarkerRules.h"
#include "game/Menu.h"
#include "game/PingRules.h"
#include "game/RemotePlayers.h"
#include "game/TravelRules.h"
#include "game/Water.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <optional>
#include <utility>

namespace Pings
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr int PICK_TRIES = 10;  // frames a press waits while the engine turns our ray away

		std::atomic<bool>    pressed{ false };  // the ping key, since the last frame
		bool                 installed = false;
		int                  tries = 0;  // frames a press has waited
		std::uint32_t        us = 0;
		PingRules::Limiter   limiter;
		PingRules::Board     board;
		PingRules::Waypoints waypoints;
		PingRules::Ours      ours;
		MapRules::Feed       notices;
		std::uint64_t        sent = 0, heard = 0, elsewhere = 0, tooFar = 0, turnedAway = 0, pointsSent = 0, pointsHeard = 0;

		class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto key = Config::Get().pingKey;
				for (auto event = a_event ? *a_event : nullptr; key != 0 && event; event = event->next) {
					if (event->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || event->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					const auto button = event->AsButtonEvent();
					if (button && button->GetIDCode() == key && button->IsDown()) {
						pressed = true;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		PingRules::Moment Now()
		{
			const auto        ui = RE::UI::GetSingleton();
			const auto        map = RE::ControlMap::GetSingleton();
			PingRules::Moment now;
			now.inWorld = ui && map && LocalPlayer::InWorld();
			now.paused = ui && ui->GameIsPaused();
			now.textField = map && (map->GetRuntimeData().textEntryCount != 0 || (ui && ui->IsMenuOpen(RE::Console::MENU_NAME)));
			now.ownMenu = Menu::IsOpen();
			now.modal = ui && ui->modal;
			now.loading = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
			// The gameplay context is always at the bottom of the stack, and alone in it while the player walks about; a
			// menu's or a conversation's stands on it.
			if (map) {
				const auto& contexts = map->GetRuntimeData().contextPriorityStack;
				now.gameplay = !contexts.empty() && contexts.back() == RE::UserEvents::INPUT_CONTEXT_ID::kGameplay;
			}
			return now;
		}

		PingRules::Vec ToVec(const RE::NiPoint3& a_p)
		{
			return { a_p.x, a_p.y, a_p.z };
		}

		// The middle of an actor or a thing: a mark points at it, not at its feet.
		RE::NiPoint3 MiddleOf(const RE::TESObjectREFR* a_ref)
		{
			auto at = a_ref->GetPosition();
			at.z += a_ref->As<RE::Actor>() ? a_ref->GetHeight() / 2.0f : (a_ref->GetBoundMin().z + a_ref->GetBoundMax().z) / 2.0f * a_ref->GetScale();
			return at;
		}

		// Names what a ping is of: a player by the stand-in that shows them, anything else by its reference.
		void Name(Protocol::Ping& a_ping, const RE::TESObjectREFR* a_ref)
		{
			const auto actor = a_ref->As<RE::Actor>();
			const auto player = actor ? RemotePlayers::PlayerOf(actor) : 0;
			a_ping.kind = player != 0 ? Protocol::PingKind::kPlayer : Protocol::PingKind::kThing;
			a_ping.target = player != 0 ? player : a_ref->GetFormID();
			const auto at = MiddleOf(a_ref);
			a_ping.x = at.x;
			a_ping.y = at.y;
			a_ping.z = at.z;
		}

		// The actors the crosshair may be on: the game's own near ones and the friends' stand-ins.
		std::vector<RE::NiPointer<RE::Actor>> ActorsNear(const RE::Actor* a_player)
		{
			std::vector<RE::NiPointer<RE::Actor>> out;
			const auto                            add = [&](RE::NiPointer<RE::Actor> a_actor) {
				if (a_actor && a_actor.get() != a_player && a_actor->Is3DLoaded() && !a_actor->IsDisabled() && std::ranges::find(out, a_actor) == out.end()) {
					out.push_back(std::move(a_actor));
				}
			};
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					add(handle.get());
				}
			}
			for (const auto& [id, actor] : RemotePlayers::StandIns()) {
				add(actor);
			}
			return out;
		}

		enum class Look
		{
			kFound,
			kNothing,  // the sky, or past REACH
			kLater,    // the engine turned the ray away: ask again next frame
		};

		// What our player looks at. What the game's own crosshair has comes first (what the activate key would take), then
		// the actor nearest the middle of the view, then the surface there, the water's too: the first a ray meets from past our own body, by
		// the engine's own pick on the character controllers' layer (bhkWorld::PickObject, as DevCommands' `ground`).
		Look LookedAt(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, Protocol::Ping& a_ping)
		{
			const auto world = a_player->GetWorldspace();
			a_ping.cell = a_cell->IsInteriorCell() ? a_cell->GetFormID() : 0;
			a_ping.worldspace = a_ping.cell == 0 && world ? world->GetFormID() : 0;
			if (const auto pick = RE::CrosshairPickData::GetSingleton()) {
				if (const auto target = pick->GetActiveTarget().get(); target && target.get() != a_player && target->Is3DLoaded()) {
					Name(a_ping, target.get());
					return Look::kFound;
				}
			}
			const auto camera = RE::Main::WorldRootCamera();
			const auto physics = a_cell->GetbhkWorld();
			if (!camera || !physics) {
				return Look::kNothing;
			}
			const auto&          m = camera->world.rotate.entry;  // it looks along its own x
			const PingRules::Ray ray{ ToVec(camera->world.translate), { m[0][0], m[1][0], m[2][0] } };
			const float          from = PingRules::StartAlong(ray, ToVec(MiddleOf(a_player)));
			const auto           a = PingRules::Along(ray, from);
			const auto           b = PingRules::Along(ray, PingRules::REACH);
			const float          scale = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData      cast;
			cast.rayInput.from = RE::hkVector4{ a.x * scale, a.y * scale, a.z * scale, 0.0f };
			cast.rayInput.to = RE::hkVector4{ b.x * scale, b.y * scale, b.z * scale, 0.0f };
			// In our player's own collision group: with none (0) the engine's filter lets the ray hit everything, whatever its
			// layer (AE ID 78553, SE ID 76681), bodies and debris too; with it the layers count, and our own shapes are passed.
			RE::CFilter own{};
			a_player->GetCollisionFilterInfo(own);
			cast.rayInput.filterInfo.SetSystemGroup(own.GetSystemGroup());
			cast.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kCharController);
			physics->PickObject(cast);
			if (cast.pickFailed) {
				return Look::kLater;
			}
			std::optional<float> surface;
			if (cast.rayOutput.HasHit()) {
				surface = from + (PingRules::REACH - from) * cast.rayOutput.hitFraction;
			}
			const auto                        actors = ActorsNear(a_player);
			std::vector<PingRules::Candidate> candidates;
			for (const auto& actor : actors) {
				candidates.push_back({ ToVec(MiddleOf(actor.get())), (std::max)(actor->GetHeight() / 2.0f, 20.0f) });
			}
			if (const auto chosen = PingRules::ChooseTarget(ray, from, surface, candidates)) {
				Name(a_ping, actors[*chosen].get());
				return Look::kFound;
			}
			const auto tes = RE::TES::GetSingleton();
			const auto water = PingRules::WaterAlong(ray, from, surface.value_or(PingRules::REACH), [&](const PingRules::Vec& a_at) {
				const RE::NiPoint3 at{ a_at.x, a_at.y, a_at.z };
				return Water::HeightAt(at, a_cell->IsInteriorCell() ? a_cell : tes ? tes->GetCell(at) : nullptr);
			});
			const auto met = PingRules::Nearer(surface, water);
			if (!met) {
				return Look::kNothing;
			}
			const auto at = PingRules::Along(ray, *met);
			a_ping.x = at.x;
			a_ping.y = at.y;
			a_ping.z = at.z;
			return Look::kFound;
		}

		void Press(RE::PlayerCharacter* a_player, Clock::time_point a_now, const SendFn& a_send)
		{
			const auto cell = a_player->GetParentCell();
			if (!cell || !PingRules::KeyCounts(Now())) {
				tries = 0;
				return;
			}
			Protocol::Ping ping;
			const auto     look = LookedAt(a_player, cell, ping);
			if (look == Look::kLater && ++tries < PICK_TRIES) {
				pressed = true;
				return;
			}
			tries = 0;
			if (look == Look::kLater) {
				++turnedAway;
				logs::info("Pings: the engine turned our ray away {} frames long: no ping", PICK_TRIES);
				return;
			}
			if (look == Look::kNothing) {
				++tooFar;
				RE::SendHUDMessage::ShowHUDMessage(Text::Get("ping.too_far").c_str());
				return;
			}
			if (!Protocol::PingHolds(ping) || !limiter.Try(a_now)) {
				return;
			}
			a_send(Protocol::Encode(PingRules::ForOthers(ping)), true);
			++sent;
			ping.playerId = us;
			board.Add(ping, a_now);
			logs::info("Pings: our player points out {}", ping.kind == Protocol::PingKind::kSpot ? "a spot" : ping.kind == Protocol::PingKind::kPlayer ? "a friend" : "a thing");
		}

		// What a ping names, as this game has it: loaded and there. None: the mark stays where it is.
		RE::NiPointer<RE::TESObjectREFR> TargetOf(const Protocol::Ping& a_ping, RE::PlayerCharacter* a_player)
		{
			RE::NiPointer<RE::TESObjectREFR> ref;
			if (a_ping.kind == Protocol::PingKind::kThing) {
				ref.reset(RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ping.target));
			} else if (a_ping.kind == Protocol::PingKind::kPlayer && a_ping.target == us) {
				ref.reset(a_player);
			} else if (a_ping.kind == Protocol::PingKind::kPlayer) {
				for (const auto& [id, actor] : RemotePlayers::StandIns()) {
					if (id == a_ping.target) {
						ref.reset(actor.get());
					}
				}
			}
			return ref && ref->Is3DLoaded() && !ref->IsDisabled() && !ref->IsDeleted() ? ref : nullptr;
		}

		// The custom marker our player has on the map (PingRules::IsOurMarker). In play the player's own handle
		// of it is only ever read (`pings mark` alone writes it, below): the game clears it when the marker is taken off, and moves the same reference when it is moved.
		RE::NiPointer<RE::TESObjectREFR> OurMarker(const RE::PlayerCharacter* a_player)
		{
			auto       ref = a_player->GetInfoRuntimeData().playerMapMarker.get();
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			return base && !ref->IsDeleted() && PingRules::IsOurMarker(base->GetFormID()) ? ref : nullptr;
		}

		Protocol::Waypoint ReadOurs(const RE::PlayerCharacter* a_player)
		{
			const auto ref = OurMarker(a_player);
			const auto world = ref ? ref->GetWorldspace() : nullptr;  // none: a marker on an interior's own map, which is not shared
			if (!world) {
				return {};
			}
			const auto at = ref->GetPosition();
			return { .worldspace = world->GetFormID(), .x = at.x, .y = at.y, .z = at.z };
		}

		// What the player's own marker handle names, whatever we make of it. The raw handle tells a new marker from the one
		// before it, which may have had the same form ID.
		std::string MarkerNow(const RE::PlayerCharacter* a_player)
		{
			const auto handle = a_player ? a_player->GetInfoRuntimeData().playerMapMarker : RE::ObjectRefHandle{};
			const auto ref = handle.get();
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			const auto at = ref ? ref->GetPosition() : RE::NiPoint3{};
			return std::format("marker=(handle={:08X} ref={:08X} base={:08X} at={:.0f},{:.0f},{:.0f} deleted={} disabled={})", handle.native_handle(), ref ? ref->GetFormID() : 0,
				base ? base->GetFormID() : 0, at.x, at.y, at.z, ref && ref->IsDeleted() ? 1 : 0, ref && ref->IsDisabled() ? 1 : 0);
		}

		// `pings mark` and `pings unmark`: our player's own marker placed (or moved, when there is one) and taken off by the
		// functions the map menu calls, so a lane can see what the others get of it. For the developer channel alone: this is
		// the one place that writes the marker, and nothing in play may (tests/PingTests.cpp reads the code for it). Placing
		// it runs a path search: once a command, never in a frame.
		std::string SetMarker(RE::PlayerCharacter* a_player, const PingRules::Command& a_asked)
		{
			MainThread::Assert("Pings::SetMarker");
			const auto            ui = RE::UI::GetSingleton();
			const auto            cell = a_player ? a_player->GetParentCell() : nullptr;
			const auto            outside = cell && !cell->IsInteriorCell() ? a_player->GetWorldspace() : nullptr;
			const auto            world = RE::TESForm::LookupByID<RE::TESWorldSpace>(PingRules::MarkWorld(outside ? outside->GetFormID() : 0));
			PingRules::MarkMoment now;
			now.inWorld = a_player && ui && LocalPlayer::InWorld();
			now.loading = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
			now.cell = cell != nullptr;
			now.mapOpen = ui && ui->IsMenuOpen(RE::MapMenu::MENU_NAME);
			now.place = world != nullptr;
			now.path = a_player && a_player->GetInfoRuntimeData().playerMarkerPath != nullptr;
			if (const auto why = PingRules::WhyNotMark(a_asked.ask, now); !why.empty()) {
				return std::format("error: {}", why);
			}
			if (a_asked.ask == PingRules::Ask::kMark) {
				// (player, position, a cell or a worldspace): the position as given, no ground looked for.
				using place_t = void (*)(RE::PlayerCharacter*, const RE::NiPoint3*, RE::TESForm*);
				static REL::Relocation<place_t> placeMarker{ RELOCATION_ID(39458, 40535) };  // +74CC30; SE +6A59D0
				const RE::NiPoint3              at{ a_asked.at.x, a_asked.at.y, a_asked.at.z };
				placeMarker(a_player, &at, world);
			} else {
				using remove_t = void (*)(RE::PlayerCharacter*);
				static REL::Relocation<remove_t> removeMarker{ RELOCATION_ID(39459, 40536) };  // +74CD90; SE +6A5B30
				removeMarker(a_player);
			}
			return std::format("done {}", MarkerNow(a_player));
		}
	}

	void Install()
	{
		const auto input = RE::BSInputDeviceManager::GetSingleton();
		if (!input) {
			logs::warn("Pings: no input manager: the ping key does nothing (friends' pings and waypoints are still shown)");
			return;
		}
		static KeySink sink;
		input->AddEventSink(&sink);
		installed = true;
		logs::info("Pings: the ping key is {}", Config::Get().pingKey == 0 ? std::string{ "off" } : TravelRules::KeyName(Config::Get().pingKey));
	}

	void Started(std::uint32_t a_us)
	{
		Clear();
		us = a_us;
	}

	void Frame(const SendFn& a_send)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto now = Clock::now();
		board.Expire(now);
		if (!player || !LocalPlayer::InWorld()) {
			pressed = false;  // a key pressed on a loading screen is no ping
			return;           // and our marker is not read: a world going away has none, and that is no news
		}
		if (pressed.exchange(false)) {
			Press(player, now, a_send);
		}
		for (auto& [id, mark] : board.Marks()) {
			if (const auto ref = TargetOf(mark.ping, player)) {
				const auto cell = ref->GetParentCell();
				const auto world = ref->GetWorldspace();
				const bool inside = cell && cell->IsInteriorCell();
				PingRules::Follow(mark.ping, inside ? cell->GetFormID() : 0, inside || !world ? 0 : world->GetFormID(), ToVec(MiddleOf(ref.get())));
			}
		}
		if (ours.Due(now)) {
			if (const auto news = ours.News(ReadOurs(player), Config::Get().shareWaypoint)) {
				a_send(Protocol::Encode(*news), true);
				++pointsSent;
				logs::info("Pings: our player's own map marker {}: said to the others", news->worldspace == 0 ? "is gone or kept private" : "was placed");
			}
		}
	}

	void Heard(const Protocol::Ping& a_ping)
	{
		++heard;
		board.Add(PingRules::ForOthers(a_ping), Clock::now());
		logs::info("Pings: player {} points something out", a_ping.playerId);
		if (!PingRules::ShowsPing(a_ping.playerId, us, Config::Get().showPings) || !LocalPlayer::InWorld()) {
			return;
		}
		// One our player can't see from where they are is told, never drawn in a wrong place.
		const MarkerRules::MarkPlace place{ a_ping.cell, FriendMarkers::MapWorldOf(a_ping.worldspace), a_ping.x, a_ping.y, a_ping.z };
		if (!MarkerRules::Where(MarkerRules::View::kCompass, FriendMarkers::HereNow(), place)) {
			++elsewhere;
			if (const auto who = RemotePlayers::NameOf(a_ping.playerId); !who.empty() && notices.Take(Clock::now())) {
				RE::SendHUDMessage::ShowHUDMessage(Text::Format("ping.elsewhere", { { "player", who } }).c_str());
			}
		}
	}

	void Heard(const Protocol::Waypoint& a_point)
	{
		++pointsHeard;
		waypoints.Hear(a_point, us);
		logs::info("Pings: player {}'s own map marker {}", a_point.playerId, a_point.worldspace == 0 ? "is gone" : "is on our map");
	}

	void Left(std::uint32_t a_playerId)
	{
		board.Forget(a_playerId);
		waypoints.Forget(a_playerId);
	}

	void Clear()
	{
		board.Clear();
		waypoints.Clear();
		ours.Started();
		limiter.Reset();
		pressed = false;
		tries = 0;
		us = 0;
	}

	std::vector<Mark> Marks()
	{
		std::vector<Mark> out;
		const auto&       wants = Config::Get();
		for (const auto& [id, mark] : board.Marks()) {
			if (PingRules::ShowsPing(id, us, wants.showPings)) {
				const auto& p = mark.ping;
				out.push_back({ id, false, id == us ? Text::Get("ping.you") : RemotePlayers::NameOf(id), p.cell, p.worldspace, p.x, p.y, p.z });
			}
		}
		if (wants.showWaypoints) {
			for (const auto& [id, p] : waypoints.All()) {
				out.push_back({ id, true, RemotePlayers::NameOf(id), 0, p.worldspace, p.x, p.y, p.z });
			}
		}
		return out;
	}

	std::string Command(std::string_view a_args)
	{
		const auto asked = PingRules::ParseCommand(a_args);
		if (!asked) {
			return "error: usage: pings [press | mark <x> <y> <z> | unmark]";
		}
		if (asked->ask == PingRules::Ask::kPress) {
			pressed = true;
			return "ping pressed (taken next frame)";
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (asked->ask != PingRules::Ask::kReport) {
			return SetMarker(player, *asked);
		}
		const auto& said = ours.Said();
		std::string out = std::format(
			"key={} installed={} sent={} heard={} elsewhere={} tooFar={} turnedAway={} pointsSent={} pointsHeard={} share={} said=({:08X} {:.0f},{:.0f},{:.0f}) {}",
			Config::Get().pingKey, installed ? 1 : 0, sent, heard, elsewhere, tooFar, turnedAway, pointsSent, pointsHeard, Config::Get().shareWaypoint ? 1 : 0, said.worldspace, said.x,
			said.y, said.z, MarkerNow(player));
		const auto marks = Marks();
		out += std::format(" marks={}", marks.size());
		for (const auto& mark : marks) {
			out += std::format(" | {} player={} cell={:08X} world={:08X} at=({:.0f},{:.0f},{:.0f})", mark.waypoint ? "waypoint" : "ping", mark.player, mark.cell, mark.worldspace,
				mark.x, mark.y, mark.z);
		}
		return out;
	}
}
