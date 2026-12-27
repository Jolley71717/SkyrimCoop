#include "game/GoTo.h"

#include "Text.h"
#include "game/Bring.h"
#include "game/BringRules.h"
#include "game/GoRules.h"
#include "game/LocalPlayer.h"
#include "game/Menu.h"
#include "game/Party.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "net/Session.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace GoTo
{
	using GoRules::Place;

	Place PlaceOf(const RE::TESObjectREFR* a_ref)
	{
		const auto cell = a_ref->GetParentCell();
		if (cell && cell->IsInteriorCell()) {
			return { .cell = cell->GetFormID() };
		}
		const auto world = a_ref->GetWorldspace();
		return { .world = world ? world->GetFormID() : 0 };
	}

	namespace
	{
		using Clock = std::chrono::steady_clock;
		using GoRules::Why;

		std::optional<std::uint32_t>                    wanted;  // who to go to, once the menu is gone
		BringRules::Cooldown                            cooldown;
		std::uint64_t                                   went = 0;
		std::uint64_t                                   waited = 0;    // inside the cooldown
		std::map<Why, std::uint64_t>                    unreachable;   // the friend's reasons
		std::map<BringRules::Answer, std::uint64_t>     refused;       // our own player's
		std::string                                     last = "none";

		// Every load door of the load order by the place it stands in: they are all persistent, so they are in memory wherever
		// our player is. Read once, when first asked for; whether one is locked or gone is looked at each time.
		std::optional<std::map<Place, std::vector<RE::FormID>>> doors;

		constexpr RE::FormID PRISON_MARKER = 0x00000004;   // the engine's PrisonMarker: where a prisoner stands
		constexpr RE::FormID LOC_TYPE_JAIL = 0x0001CD59;   // the location keyword LocTypeJail
		std::map<RE::FormID, std::vector<GoRules::Spot>> prisons;  // by interior; read with the doors (these are persistent too)

		std::uint64_t             searches = 0;     // for a way out
		std::chrono::microseconds longestSearch{};

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		const std::map<Place, std::vector<RE::FormID>>& Doors()
		{
			if (!doors) {
				const auto from = Clock::now();
				auto&      found = doors.emplace();
				std::size_t count = 0;
				if (const auto [map, mapLock] = RE::TESForm::GetAllForms(); map) {
					RE::BSReadLockGuard guard{ mapLock };
					for (const auto& [id, form] : *map) {
						const auto ref = form && form->Is(RE::FormType::Reference) ? form->As<RE::TESObjectREFR>() : nullptr;
						const auto base = ref ? ref->GetBaseObject() : nullptr;
						if (base && base->GetFormID() == PRISON_MARKER) {
							if (const auto at = PlaceOf(ref); at.cell != 0) {
								const auto spot = ref->GetPosition();
								prisons[at.cell].push_back({ spot.x, spot.y, spot.z });
							}
							continue;
						}
						if (!base || !base->Is(RE::FormType::Door) || !ref->extraList.HasType<RE::ExtraTeleport>()) {
							continue;
						}
						if (const auto at = PlaceOf(ref); at != Place{}) {
							found[at].push_back(id);
							++count;
						}
					}
				}
				logs::info("GoTo: {} load doors in {} places and {} prisons, read in {} ms", count, found.size(), prisons.size(), std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count());
			}
			return *doors;
		}

		// Where a load door leads now; none for one that is gone, or locked for a key our player hasn't got.
		std::optional<Place> LeadsTo(RE::FormID a_door)
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_door);
			if (!door || door->IsDisabled() || door->IsDeleted()) {
				return std::nullopt;
			}
			if (door->IsLocked() && door->GetLockLevel() == RE::LOCK_LEVEL::kRequiresKey) {
				const auto lock = door->GetLock();
				const auto player = RE::PlayerCharacter::GetSingleton();
				if (!lock || !lock->key || !player) {
					return std::nullopt;
				}
				const RE::TESBoundObject* key = lock->key;
				const auto                held = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == key; });
				if (std::ranges::none_of(held, [](const auto& a_one) { return a_one.second > 0; })) {
					return std::nullopt;
				}
			}
			const auto teleport = door->extraList.GetByType<RE::ExtraTeleport>();
			const auto mate = teleport && teleport->teleportData ? teleport->teleportData->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
			const auto to = mate ? PlaceOf(mate.get()) : Place{};
			return to != Place{} ? std::optional{ to } : std::nullopt;
		}

		// Whether the game's data lets a player fast travel from there (an interior: +2BF7B0, 1.5.97 +266200).
		bool TravelFrom(const Place& a_place)
		{
			if (a_place.cell != 0) {
				const auto cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_place.cell);
				return cell && GoRules::Travels(true, cell->cellFlags.any(RE::TESObjectCELL::Flag::kCanTravelFromHere), false);
			}
			const auto world = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_place.world);
			return world && GoRules::Travels(false, false, world->flags.any(RE::TESWorldSpace::Flag::kCantFastTravel));
		}

		bool Jailed(const Protocol::PlayerState& a_state)
		{
			if (a_state.cell == 0) {
				return false;
			}
			(void)Doors();  // the prisons are read with them
			const auto cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_state.cell);
			const auto location = cell ? cell->GetLocation() : nullptr;
			const auto it = prisons.find(a_state.cell);
			return GoRules::InJail({ a_state.x, a_state.y, a_state.z }, it != prisons.end() ? std::span<const GoRules::Spot>{ it->second } : std::span<const GoRules::Spot>{},
				location && location->HasKeywordID(LOC_TYPE_JAIL));
		}

		// Where the load doors in a place lead now.
		std::vector<Place> NextOf(const Place& a_place)
		{
			const auto&        all = Doors();
			std::vector<Place> out;
			if (const auto it = all.find(a_place); it != all.end()) {
				for (const auto door : it->second) {
					if (const auto to = LeadsTo(door)) {
						out.push_back(*to);
					}
				}
			}
			return out;
		}

		bool Closed(const Place& a_from)
		{
			const Place from = a_from;
			if (Doors().empty() || from == Place{}) {
				return false;  // nothing known: nobody is kept away
			}
			const auto  began = Clock::now();
			std::size_t places = 0;
			const bool  closed = !GoRules::WayOut(from, [&](const Place& a_place) {
				++places;
				return TravelFrom(a_place);
			}, NextOf);
			const auto took = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - began);
			++searches;
			if (took > longestSearch) {
				longestSearch = took;
				logs::info("GoTo: the longest search for a way out so far: {} us, {} places, from cell {:08X} world {:08X}, closed={}", took.count(), places, from.cell,
					from.world, closed ? 1 : 0);
			}
			return closed;
		}

		std::optional<RemotePlayers::Friend> Find(std::uint32_t a_playerId)
		{
			for (auto& one : RemotePlayers::Friends()) {
				if (one.id == a_playerId) {
					return std::move(one);
				}
			}
			return std::nullopt;
		}

		// a_friend: none for one in the session who is not in the world with us, so in their own opening.
		GoRules::Friend Read(const std::optional<RemotePlayers::Friend>& a_friend)
		{
			GoRules::Friend out;
			if (!a_friend) {
				out.opening = true;
				return out;
			}
			const auto status = Party::StatusOf(a_friend->id);
			out.known = a_friend->state.has_value();
			out.travelling = status && (status->flags & Protocol::kStatusTravelling) != 0;
			out.stopped = Party::Stopped(a_friend->id);
			out.opening = status && (status->flags & Protocol::kStatusOpening) != 0;
			if (a_friend->state) {
				out.inAir = (a_friend->state->flags & Protocol::kJumping) != 0;
				out.mounted = (a_friend->state->flags & Protocol::kMounted) != 0;
				out.mountFlies = Riding::MountFlies(a_friend->id);
				out.jailed = Jailed(*a_friend->state);
				out.closed = Closed({ .cell = a_friend->state->cell, .world = a_friend->state->worldspace });
				const auto player = RE::PlayerCharacter::GetSingleton();
				out.together = player && PlaceOf(player) == Place{ .cell = a_friend->state->cell, .world = a_friend->state->worldspace };
			}
			return out;
		}

		void Go(std::uint32_t a_playerId)
		{
			const auto others = Session::Now().others;
			if (std::ranges::find(others, a_playerId, &Session::Other::id) == others.end()) {
				return;  // they left meanwhile, and the session said so
			}
			const auto found = Find(a_playerId);
			auto       who = RemotePlayers::NameOf(a_playerId);
			if (who.empty()) {
				who = std::ranges::find(others, a_playerId, &Session::Other::id)->name;
			}
			if (const auto now = Clock::now(); !cooldown.Ready(now)) {
				++waited;
				Show(Text::Format("go.wait", { { "seconds", std::to_string(cooldown.SecondsLeft(now)) } }));
				return;
			}
			if (const auto why = GoRules::Reach(Read(found)); why != Why::kNone) {
				++unreachable[why];
				last = std::format("player {} can't be reached ({})", a_playerId, GoRules::WhyName(why));
				logs::info("GoTo: {}", last);
				Show(Text::Format("go.cant_them", { { "player", who }, { "why", Text::Get(GoRules::WhyText(why)) } }));
				return;
			}
			const auto& state = *found->state;
			const auto  answer = Bring::Move(a_playerId, { state.cell, state.worldspace, state.x, state.y, state.z, state.heading }, last);
			if (answer != BringRules::Answer::kCame) {
				++refused[answer];
				last = std::format("refused to go to player {} ({})", a_playerId, BringRules::AnswerName(answer));
				logs::info("GoTo: {}", last);
				Show(Text::Format("go.cant_you", { { "player", who }, { "why", Text::Get(BringRules::WhyText(answer)) } }));
				return;
			}
			cooldown.Start(Clock::now());
			++went;
			logs::info("GoTo: {}", last);
			Show(Text::Format("bring.going", { { "player", who } }));
		}
	}

	bool ShutIn(const Place& a_place) { return Closed(a_place); }

	bool LeadsBackTo(const Place& a_from, const Place& a_to) { return GoRules::LeadsBackTo(a_from, a_to, TravelFrom, NextOf); }

	void Ask(std::uint32_t a_playerId)
	{
		wanted = a_playerId;
	}

	void Frame()
	{
		if (wanted && !Menu::IsOpen() && LocalPlayer::InWorld()) {
			const auto who = *wanted;
			wanted.reset();
			Go(who);
		}
	}

	void Clear()
	{
		wanted.reset();
		cooldown.Reset();
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args == "status") {
			const auto list = [](const auto& a_counts, const auto& a_name) {
				std::string out;
				for (const auto& [why, count] : a_counts) {
					out += std::format(" {}={}", a_name(why), count);
				}
				return out.empty() ? std::string{ " none" } : out;
			};
			std::size_t count = 0;
			for (const auto& [place, there] : Doors()) {
				count += there.size();
			}
			auto line = std::format("went={} waited={} cooldown={}s unreachable:{} | refused:{} | doors={} places={} prisons={} searches={} longest={}us | last={}", went, waited, cooldown.SecondsLeft(Clock::now()),
				list(unreachable, GoRules::WhyName), list(refused, BringRules::AnswerName), count, Doors().size(), prisons.size(), searches, longestSearch.count(), last);
			for (const auto& one : RemotePlayers::Friends()) {
				const auto there = Read(one);
				line += std::format(" | friend={} reach={} closed={} jailed={} together={}", one.id, GoRules::WhyName(GoRules::Reach(there)), there.closed ? 1 : 0, there.jailed ? 1 : 0, there.together ? 1 : 0);
				if (one.state) {
					line += std::format(" cell={:08X} world={:08X}", one.state->cell, one.state->worldspace);
				}
			}
			return line;
		}
		std::uint32_t id = 0;
		const auto    read = std::from_chars(a_args.data(), a_args.data() + a_args.size(), id);
		if (a_args.empty() || read.ec != std::errc{} || read.ptr != a_args.data() + a_args.size()) {
			return "error: usage: goto <player> | status";
		}
		Ask(id);
		return std::format("going to player {} (next frame, once the menu is closed)", id);
	}
}
