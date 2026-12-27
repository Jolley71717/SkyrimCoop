#include "game/Pings.h"

#include "Config.h"
#include "MainThread.h"
#include "Text.h"
#include "game/FriendMarkers.h"
#include "game/Downed.h"
#include "game/LocalPlayer.h"
#include "game/LookHold.h"
#include "game/MapRules.h"
#include "game/MarkerRules.h"
#include "game/Menu.h"
#include "game/PingRules.h"
#include "game/PingWheel.h"
#include "game/PingWheelHud.h"
#include "game/RemotePlayers.h"
#include "game/TravelRules.h"
#include "game/Water.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <optional>
#include <utility>

namespace Pings
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;

		constexpr int PICK_TRIES = 10;  // frames a press waits while the engine turns our ray away

		using PingRules::Stroke;
		std::mutex           strokeLock;
		std::vector<Stroke>  strokes;  // under strokeLock: since the last frame
		bool                 installed = false;
		int                  tries = 0;  // frames a look has waited
		std::uint32_t        us = 0;
		bool                 wordsGo = false;  // the server passes on what a ping means (PingWord::kPassedOn)
		PingGestures::Key    touches;
		PingGestures::Own    ourPing{ PingRules::OWN };
		PingRules::Board     board;
		PingRules::Waypoints waypoints;
		PingRules::Ours      ours;
		MapRules::Feed       notices;
		std::uint64_t        wordsSent = 0, wordsHeard = 0, answersSent = 0, answersHeard = 0;

		// The wheel a held key opens. What the mouse and the right stick do while it is open, for the frame:
		struct Turn
		{
			bool  stick = false;
			float x = 0, y = 0;
		};
		std::vector<Turn>            turns;             // under strokeLock
		std::atomic<bool>            wheelUp = false;   // the sink listens to them
		PingWheel::Wheel             wheel;
		LookHold                     lookHeld;            // the view stands still meanwhile
		std::optional<Protocol::Ping> aimed;            // what the crosshair was on as it opened
		std::optional<std::uint32_t> toAnswer;          // whose ping "on my way" is to
		Clock::time_point            keyHeard{};        // the last stroke of the key
		std::uint64_t                wheels = 0;
		std::uint64_t        sent = 0, heard = 0, elsewhere = 0, tooFar = 0, turnedAway = 0, pointsSent = 0, pointsHeard = 0;

		void Struck(const Stroke& a_stroke)
		{
			const std::scoped_lock held{ strokeLock };
			strokes.push_back(a_stroke);
		}
		std::vector<Stroke> TakeStrokes()
		{
			const std::scoped_lock held{ strokeLock };
			return std::exchange(strokes, {});
		}

		void Turned(const Turn& a_turn)
		{
			const std::scoped_lock held{ strokeLock };
			if (turns.size() < 256) {
				turns.push_back(a_turn);
			}
		}

		// Whether the game's window has the keyboard. Out of it the engine reads no key and goes on saying that the last one is
		// down (BSWin32KeyboardDevice::Process, AE +E127C0, SE ID 67472), where it runs on at all.
		bool GameInFront()
		{
			DWORD pid = 0;
			if (const auto window = ::GetForegroundWindow()) {
				::GetWindowThreadProcessId(window, &pid);
			}
			return pid == ::GetCurrentProcessId();
		}

		class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto key = Config::Get().pingKey;
				for (auto event = a_event ? *a_event : nullptr; key != 0 && event; event = event->next) {
					if (wheelUp) {
						if (const auto mouse = event->AsMouseMoveEvent()) {
							Turned({ false, static_cast<float>(mouse->mouseInputX), static_cast<float>(mouse->mouseInputY) });
						} else if (const auto stick = event->AsThumbstickEvent(); stick && stick->IsRight()) {
							Turned({ true, stick->xValue, stick->yValue });
						}
					}
					if (event->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || event->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					const auto button = event->AsButtonEvent();
					if (button && button->GetIDCode() == key) {
						Struck(PingRules::StrokeOf(button->IsPressed(), button->HeldDuration(), GameInFront(), Clock::now()));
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

		// One this game placed that shows no friend in the shared world: a figure in our opening, or a stand-in on its way out.
		// Its form id is another thing in the friends' games, so it is never pinged: the look goes past it.
		bool ShowsNobody(const RE::TESObjectREFR* a_ref)
		{
			const auto actor = a_ref->As<RE::Actor>();
			return actor && RemotePlayers::IsOurs(actor) && RemotePlayers::PlayerOf(actor) == 0;
		}

		// The actors the crosshair may be on: the game's own near ones and the friends' stand-ins.
		std::vector<RE::NiPointer<RE::Actor>> ActorsNear(const RE::Actor* a_player)
		{
			std::vector<RE::NiPointer<RE::Actor>> out;
			const auto                            add = [&](RE::NiPointer<RE::Actor> a_actor) {
				if (a_actor && a_actor.get() != a_player && a_actor->Is3DLoaded() && !a_actor->IsDisabled() && !ShowsNobody(a_actor.get()) && std::ranges::find(out, a_actor) == out.end()) {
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

		// From the camera, along the middle of the view (it looks along its own x).
		PingRules::Ray RayOf(const RE::NiCamera* a_camera)
		{
			const auto& m = a_camera->world.rotate.entry;
			return { ToVec(a_camera->world.translate), { m[0][0], m[1][0], m[2][0] } };
		}

		// What our player looks at. What the game's own crosshair has comes first (what the activate key would take), then
		// the actor nearest the middle of the view, then the surface there, the water's too: the first a ray meets from past our own body, by
		// the engine's own pick on the character controllers' layer (bhkWorld::PickObject, as DevCommands' `ground`).
		Look LookedAt(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, Protocol::Ping& a_ping)
		{
			const auto world = a_player->GetWorldspace();
			a_ping.cell = a_cell->IsInteriorCell() ? a_cell->GetFormID() : 0;
			a_ping.worldspace = a_ping.cell == 0 && world ? world->GetFormID() : 0;
			if (const auto pick = RE::CrosshairPickData::GetSingleton()) {
				if (const auto target = pick->GetActiveTarget().get(); target && target.get() != a_player && target->Is3DLoaded() && !ShowsNobody(target.get())) {
					Name(a_ping, target.get());
					return Look::kFound;
				}
			}
			const auto camera = RE::Main::WorldRootCamera();
			const auto physics = a_cell->GetbhkWorld();
			if (!camera || !physics) {
				return Look::kNothing;
			}
			const auto  ray = RayOf(camera);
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

		void SayWord(std::uint8_t a_word, const SendFn& a_send)
		{
			a_send(Protocol::Encode(Protocol::PingWord{ .word = a_word }), true);
			++wordsSent;
		}

		std::string_view ChoiceName(PingWheel::Choice a_choice)
		{
			using PingWheel::Choice;
			return a_choice == Choice::kEnemy ? "enemy" : a_choice == Choice::kLook ? "look" : a_choice == Choice::kAnswer ? "answer" : "going";
		}

		std::string MeaningName(PingGestures::Meaning a_meaning, std::string_view a_before)
		{
			using PingGestures::Meaning;
			return a_meaning == Meaning::kLook ? std::string{} : std::format("{}{}", a_before, a_meaning == Meaning::kEnemy ? "an enemy here" : "where they go");
		}

		RE::NiPointer<RE::TESObjectREFR> TargetOf(const Protocol::Ping& a_ping, RE::PlayerCharacter* a_player);

		// A mark goes with what was pinged (PingRules::Follow).
		void Track(Protocol::Ping& a_ping, RE::PlayerCharacter* a_player)
		{
			if (const auto ref = TargetOf(a_ping, a_player)) {
				const auto cell = ref->GetParentCell();
				const auto world = ref->GetWorldspace();
				const bool inside = cell && cell->IsInteriorCell();
				PingRules::Follow(a_ping, inside ? cell->GetFormID() : 0, inside || !world ? 0 : world->GetFormID(), ToVec(MiddleOf(ref.get())));
			}
		}

		// The look a touch asked for (PingGestures::Do::kPlace), and the ping it comes to. Asked again each frame while the
		// engine turns our ray away. The wheel's was made as it opened.
		void LookNow(RE::PlayerCharacter* a_player, Clock::time_point a_now, const SendFn& a_send)
		{
			const auto     cell = a_player->GetParentCell();
			Protocol::Ping ping;
			auto           look = Look::kFound;
			if (const auto from = std::exchange(aimed, std::nullopt)) {
				ping = *from;
				Track(ping, a_player);
			} else {
				look = cell ? LookedAt(a_player, cell, ping) : Look::kNothing;
			}
			if (look == Look::kLater && ++tries < PICK_TRIES) {
				return;
			}
			tries = 0;
			if (look != Look::kFound || !Protocol::PingHolds(ping)) {
				ourPing.Missed();
			}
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
			if (!ourPing.Looking()) {
				return;  // (it does not hold)
			}
			const auto meaning = ourPing.Placed(a_now);
			a_send(Protocol::Encode(PingRules::ForOthers(ping)), true);
			++sent;
			if (const auto word = PingRules::WordOf(meaning)) {
				SayWord(*word, a_send);
			}
			ping.playerId = us;
			board.Add(ping, a_now, meaning);
			logs::info("Pings: our player points out {}{}", ping.kind == Protocol::PingKind::kSpot ? "a spot" : ping.kind == Protocol::PingKind::kPlayer ? "a friend" : "a thing",
				MeaningName(meaning, ", "));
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

		// A ping's mark as the crosshair may be on it, by where it is drawn: what it names counts with its size. None for one
		// that is not drawn where our player is.
		std::optional<PingRules::Candidate> Drawn(const Protocol::Ping& a_ping, RE::PlayerCharacter* a_player)
		{
			const MarkerRules::MarkPlace place{ a_ping.cell, FriendMarkers::MapWorldOf(a_ping.worldspace), a_ping.x, a_ping.y, a_ping.z };
			if (!MarkerRules::Where(MarkerRules::View::kCompass, FriendMarkers::HereNow(), place)) {
				return std::nullopt;
			}
			const auto actor = TargetOf(a_ping, a_player);
			const auto size = actor && actor->As<RE::Actor>() ? actor->GetHeight() / 2.0f : 0.0f;
			return PingRules::Candidate{ { a_ping.x, a_ping.y, a_ping.z }, (std::max)(size, 20.0f) };
		}

		bool OnOurs(RE::PlayerCharacter* a_player)
		{
			const auto it = board.Marks().find(us);
			const auto camera = RE::Main::WorldRootCamera();
			if (it == board.Marks().end() || !camera) {
				return false;
			}
			const auto mark = Drawn(it->second.ping, a_player);
			return mark && PingRules::IsOn(RayOf(camera), mark->middle, mark->radius);
		}

		// Whose ping's mark the crosshair is on, of the friends' that are shown and have no answer of ours: the one nearest its middle.
		std::optional<std::uint32_t> OnFriends(RE::PlayerCharacter* a_player)
		{
			const auto camera = RE::Main::WorldRootCamera();
			if (!camera || !Config::Get().showPings) {
				return std::nullopt;
			}
			std::vector<std::uint32_t>        whose;
			std::vector<PingRules::Candidate> marks;
			for (const auto& [id, mark] : board.Marks()) {
				if (const auto drawn = board.MayAnswer(us, id) ? Drawn(mark.ping, a_player) : std::nullopt) {
					whose.push_back(id);
					marks.push_back(*drawn);
				}
			}
			const auto on = PingRules::ChooseTarget(RayOf(camera), PingRules::OWN_BODY, std::nullopt, marks);
			return on ? std::optional{ whose[*on] } : std::nullopt;
		}

		// We are on our way to a friend's ping. Shown once the server has said it to everybody, us too (Heard), so one that
		// crosses with that ping's end is nowhere.
		void Answer(std::uint32_t a_pinger, const SendFn& a_send)
		{
			if (!board.MayAnswer(us, a_pinger)) {
				return;
			}
			a_send(Protocol::Encode(Protocol::PingWord{ .word = Protocol::PingWord::kOnMyWay, .about = a_pinger }), true);
			++wordsSent;
			++answersSent;
			logs::info("Pings: our player answers the ping of player {}", a_pinger);
		}

		// a_wheel: chosen on the wheel, which says what is meant: no mark is taken away or answered by it.
		void Touched(const PingGestures::Touch& a_touch, RE::PlayerCharacter* a_player, Clock::time_point a_now, const SendFn& a_send, bool a_wheel = false)
		{
			using PingGestures::Do;
			const auto friends = a_wheel ? std::nullopt : OnFriends(a_player);
			switch (ourPing.Touched(a_touch, a_now, !a_wheel && OnOurs(a_player), wordsGo, friends.has_value())) {
			case Do::kNothing:
				break;
			case Do::kPlace:
				tries = 0;
				LookNow(a_player, a_now, a_send);
				break;
			case Do::kChange:
				if (const auto word = PingRules::WordOf(a_touch.meaning)) {
					SayWord(*word, a_send);
					board.Hear({ us, *word }, a_now);
				}
				logs::info("Pings: our player's last ping means{}", MeaningName(a_touch.meaning, " "));
				break;
			case Do::kTakeAway:
				SayWord(Protocol::PingWord::kGone, a_send);
				board.Forget(us);
				logs::info("Pings: our player took their ping away");
				break;
			case Do::kAnswer:
				Answer(*friends, a_send);
				break;
			}
		}

		// ---- the wheel ----------------------------------------------------------------------------------------------

		// Down or dead there is no wheel, nor where the HUD can't show it: a hold is "going here" at once then.
		bool WheelMay(const RE::PlayerCharacter* a_player)
		{
			const auto state = a_player->AsActorState();
			return PingWheelHud::Ready() && GameInFront() && !a_player->IsDead() && !(state && state->IsBleedingOut()) && !Downed::OursIsDown();
		}

		// Every way out of the wheel goes through here: the look goes back to the player.
		void CloseWheel()
		{
			wheelUp = false;
			wheel.Close();
			lookHeld.GiveBack();
			aimed.reset();
			toAnswer.reset();
			PingWheelHud::Show(wheel);
		}

		void OpenWheel(RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			// "On my way" is to the mark the crosshair is on, else to the newest one that has no answer of ours yet.
			toAnswer = OnFriends(a_player);
			if (!toAnswer || board.Answered(us, *toAnswer)) {
				toAnswer = Config::Get().showPings ? board.ToAnswer(us, a_now) : std::nullopt;
			}
			wheel.Open(wordsGo && toAnswer);
			{
				const std::scoped_lock held{ strokeLock };
				turns.clear();
			}
			wheelUp = true;
			++wheels;
			// Looking alone stands still (LookHold.h): the camera's handler, of the game's input handlers (PlayerControls, +178).
			if (const auto controls = RE::PlayerControls::GetSingleton(); controls && controls->lookHandler) {
				lookHeld.Take(&controls->lookHandler->inputEventHandlingEnabled);
			}
			tries = 0;
			aimed.reset();
		}

		// What the crosshair was on as the wheel opened, asked again while the engine turns our ray away. With nothing there, or
		// no answer in time, it is looked at as the key is let go.
		void AimWheel(RE::PlayerCharacter* a_player)
		{
			if (aimed || tries >= PICK_TRIES) {
				return;
			}
			Protocol::Ping ping;
			const auto     cell = a_player->GetParentCell();
			const auto     found = cell ? LookedAt(a_player, cell, ping) : Look::kNothing;
			tries = found == Look::kLater ? tries + 1 : PICK_TRIES;
			if (found == Look::kFound) {
				aimed = ping;
			}
		}

		void SayWheel(RE::PlayerCharacter* a_player, Clock::time_point a_now, const SendFn& a_send)
		{
			const auto chosen = wheel.Chosen();
			const auto from = aimed;
			const auto friends = toAnswer;
			CloseWheel();
			if (const auto meaning = PingWheel::MeaningOf(chosen)) {
				aimed = from;
				Touched({ *meaning, false }, a_player, a_now, a_send, true);
				aimed.reset();
			} else if (friends) {
				Answer(*friends, a_send);
			}
		}

		// The key's strokes since the last frame, and a look still under way.
		void Keys(RE::PlayerCharacter* a_player, Clock::time_point a_now, const SendFn& a_send)
		{
			const auto        struck = TakeStrokes();
			std::vector<Turn> turned;
			{
				const std::scoped_lock held{ strokeLock };
				turned.swap(turns);
			}
			if (!PingRules::KeyCounts(Now())) {
				touches.Cancel();
				ourPing.Missed();
				CloseWheel();
				return;
			}
			if (ourPing.Looking()) {
				LookNow(a_player, a_now, a_send);
			}
			for (const auto& turn : turned) {
				if (turn.stick) {
					wheel.Stick(turn.x, turn.y);
				} else {
					wheel.Mouse(turn.x, turn.y);
				}
			}
			const bool may = WheelMay(a_player);
			for (const auto& stroke : struck) {
				keyHeard = stroke.at;
				const auto touch = PingRules::Feel(touches, stroke);
				switch (PingRules::StepOf(wheel.IsOpen(), may, stroke, touch)) {
				case PingRules::WheelStep::kNothing:
					break;
				case PingRules::WheelStep::kTouch:
					Touched(*touch, a_player, a_now, a_send);
					break;
				case PingRules::WheelStep::kOpen:
					OpenWheel(a_player, a_now);
					AimWheel(a_player);
					break;
				case PingRules::WheelStep::kSay:
					SayWheel(a_player, a_now, a_send);
					break;
				case PingRules::WheelStep::kCallOff:
					CloseWheel();
					break;
				}
			}
			if (wheel.IsOpen()) {
				if (!may || PingRules::KeyIsSilent(keyHeard, a_now)) {
					touches.Cancel();
					CloseWheel();
					return;
				}
				AimWheel(a_player);
				PingWheelHud::Show(wheel);
			}
		}

		// The name of what a ping is of, "" for a spot or what has none here; and whether it is an item that lies about (a
		// torch on a wall is none).
		struct Named
		{
			std::string name;
			bool        lyingAbout = false;
		};
		Named NameOfTarget(const Protocol::Ping& a_ping)
		{
			if (a_ping.kind == Protocol::PingKind::kPlayer) {
				return { a_ping.target == us ? Text::Get("ping.you") : RemotePlayers::NameOf(a_ping.target) };
			}
			const auto ref = a_ping.kind == Protocol::PingKind::kThing ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ping.target) : nullptr;
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			const auto name = base ? ref->GetDisplayFullName() : nullptr;
			if (!name || !*name) {
				return {};
			}
			const auto light = base->As<RE::TESObjectLIGH>();
			return { name, base->IsInventoryObject() && (!light || light->CanBeCarried()) };
		}

		// A ping's mark in words: whose, what it means and of what.
		std::pair<std::string, PingGestures::Reading> Words(std::uint32_t a_player, const PingRules::Board::Mark& a_mark)
		{
			using PingGestures::Reading;
			const auto who = a_player == us ? Text::Get("ping.you") : RemotePlayers::NameOf(a_player);
			const auto what = NameOfTarget(PingRules::ForOthers(a_mark.ping));  // our own as the others read it, too
			const auto reading = PingGestures::ReadingOf(a_mark.meaning, what.lyingAbout);
			switch (reading) {
			case Reading::kEnemy:
				return { Text::Format("ping.enemy", { { "player", who } }), reading };
			case Reading::kGoing:
				return { Text::Format("ping.going", { { "player", who } }), reading };
			case Reading::kLoot:
				return { Text::Format("ping.loot", { { "player", who }, { "item", what.name } }), reading };
			default:
				return { what.name.empty() ? who : Text::Format("ping.look", { { "player", who }, { "item", what.name } }), reading };
			}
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
			(void)TakeStrokes();  // a key pressed on a loading screen is no ping
			CallOff();
			return;  // and our marker is not read: a world going away has none, and that is no news
		}
		Keys(player, now, a_send);
		for (auto& [id, mark] : board.Marks()) {
			Track(mark.ping, player);
		}
		if (ours.Due(now)) {
			if (const auto news = ours.News(ReadOurs(player), Config::Get().shareWaypoint)) {
				a_send(Protocol::Encode(*news), true);
				++pointsSent;
				logs::info("Pings: our player's own map marker {}: said to the others", news->worldspace == 0 ? "is gone or kept private" : "was placed");
			}
		}
	}

	void CallOff()
	{
		touches.Cancel();
		ourPing.Missed();
		CloseWheel();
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

	void Heard(const Protocol::PingWord& a_word)
	{
		if (a_word.word == Protocol::PingWord::kPassedOn) {
			wordsGo = true;
			logs::info("Pings: this session passes on what a ping means");
			return;
		}
		++wordsHeard;
		if (a_word.about != 0) {
			++answersHeard;
			const auto now = Clock::now();
			if (!board.Hear(a_word, now)) {
				return;  // that ping is over here
			}
			logs::info("Pings: player {} is on their way to the ping of player {}", a_word.playerId, a_word.about);
			const bool ofUs = a_word.playerId == us || a_word.about == us;
			if (!LocalPlayer::InWorld() || !(ofUs || (Config::Get().showPings && notices.Take(now)))) {
				return;
			}
			const auto who = RemotePlayers::NameOf(a_word.playerId);
			const auto whose = RemotePlayers::NameOf(a_word.about);
			const auto line = a_word.playerId == us ? Text::Format("ping.answer_ours", { { "other", whose } }) :
			                  a_word.about == us    ? Text::Format("ping.answer_to_us", { { "player", who } }) :
			                                          Text::Format("ping.answer", { { "player", who }, { "other", whose } });
			RE::SendHUDMessage::ShowHUDMessage(line.c_str());
			return;
		}
		board.Hear(a_word, Clock::now());
		logs::info("Pings: player {}'s last ping {}{}", a_word.playerId, a_word.word == Protocol::PingWord::kGone ? "is taken away" : "means",
			a_word.word == Protocol::PingWord::kGone ? "" : MeaningName(PingGestures::MeaningOf(a_word.word), " "));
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
		ourPing.Reset();
		touches.Cancel();
		CloseWheel();
		(void)TakeStrokes();
		wordsGo = false;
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
				auto        words = Words(id, mark);
				if (!mark.coming.empty()) {
					words.first = Text::Format("ping.coming", { { "mark", words.first }, { "count", mark.coming.size() } });
				}
				out.push_back({ id, false, std::move(words.first), words.second, p.cell, p.worldspace, p.x, p.y, p.z, mark.coming.size() });
			}
		}
		if (wants.showWaypoints) {
			for (const auto& [id, p] : waypoints.All()) {
				out.push_back({ id, true, RemotePlayers::NameOf(id), {}, 0, p.worldspace, p.x, p.y, p.z });
			}
		}
		return out;
	}

	std::string Command(std::string_view a_args)
	{
		const auto asked = PingRules::ParseCommand(a_args);
		if (!asked) {
			return "error: usage: pings [press [twice|hold] | mark <x> <y> <z> | unmark]";
		}
		if (asked->ask == PingRules::Ask::kPress) {
			// As fingers would: each stroke with its time, up to now.
			using What = Stroke::What;
			const auto now = Clock::now();
			if (asked->taps == 0) {
				constexpr auto HOLD = PingGestures::Key::HOLD;
				Struck({ What::kDown, now - HOLD });
				Struck({ What::kStill, now, HOLD });
				Struck({ What::kUp, now, HOLD });
			}
			for (int left = asked->taps; left > 0; --left) {
				Struck({ What::kDown, now - 100ms * (left - 1) - 50ms });
				Struck({ What::kUp, now - 100ms * (left - 1), 50ms });
			}
			return "ping pressed (taken next frame)";
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (asked->ask != PingRules::Ask::kReport) {
			return SetMarker(player, *asked);
		}
		const auto& said = ours.Said();
		std::string out = std::format(
			"key={} installed={} sent={} heard={} elsewhere={} tooFar={} turnedAway={} pointsSent={} pointsHeard={} words={} wordsSent={} wordsHeard={} answersSent={} answersHeard={} wheels={} wheel={} lookHeld={} share={} said=({:08X} {:.0f},{:.0f},{:.0f}) {}",
			Config::Get().pingKey, installed ? 1 : 0, sent, heard, elsewhere, tooFar, turnedAway, pointsSent, pointsHeard, wordsGo ? 1 : 0, wordsSent, wordsHeard, answersSent, answersHeard, wheels,
			!wheel.IsOpen() ? "closed" : ChoiceName(wheel.Chosen()), lookHeld.Holds() ? 1 : 0, Config::Get().shareWaypoint ? 1 : 0, said.worldspace, said.x,
			said.y, said.z, MarkerNow(player));
		const auto marks = Marks();
		out += std::format(" marks={}", marks.size());
		for (const auto& mark : marks) {
			out += std::format(" | {} player={} cell={:08X} world={:08X} at=({:.0f},{:.0f},{:.0f})", mark.waypoint ? "waypoint" : "ping", mark.player, mark.cell, mark.worldspace,
				mark.x, mark.y, mark.z);
			if (!mark.waypoint) {
				using PingGestures::Reading;
				out += mark.reading == Reading::kEnemy ? " means=enemy" : mark.reading == Reading::kGoing ? " means=going" : mark.reading == Reading::kLoot ? " means=loot" : " means=look";
				out += std::format(" coming={}", mark.coming);
				out += std::format(" says=\"{}\"", mark.name);
			}
		}
		return out;
	}
}
