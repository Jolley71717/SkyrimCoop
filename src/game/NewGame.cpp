#include "game/NewGame.h"

#include "RuntimeFeatures.h"
#include "Text.h"
#include "game/GatherRules.h"
#include "game/LocalPlayer.h"
#include "game/OpeningRules.h"
#include "game/RemotePlayers.h"
#include "game/SeatRules.h"
#include "net/Session.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>

namespace NewGame
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;

		constexpr std::size_t POINTS = GatherRules::OPENING.size();
		constexpr std::size_t MAX_SEATED = 64;
		// How often the seats are looked at while a point seats riders.
		constexpr auto SEAT_EVERY = 500ms;
		// A vehicle's own riders are the actors whose place in its frame is within its bounds and this much more.
		constexpr float RIDER_SLACK = 10.0f;

		// --- the game's own code (SE 1.7.104) ---
		// The main menu's "StartNewGame" callback (registered with the menu's FxDelegate in +958690 ID 52049's handler table):
		// +959160 ID 52118. It looks up MQ101 (0003372B), starts it (+3D0CB0 ID 25003) and readies the game's new world, as
		// the New button does. It reads no argument.
		using StartNewGameFn = void (*)(const void*);
		// TESQuest's GetStageDone: +3D0EC0 ID 25011 (walks the quest's stage list at +E8; QuestSync.cpp reads the same).
		using StageDoneFn = bool (*)(RE::TESQuest*, std::uint16_t);
		// Actor::SetVehicle: +6ABC00 ID 37903, called by Papyrus Actor.SetVehicle (+A02D50 ID 54764, which the opening's
		// stage 12 uses). It keeps the vehicle's handle on the actor, puts it in its vehicle state (+6E1BD0 with 3) and hangs
		// its 3D under the vehicle's (+304CF0 ID 20311), where it keeps the place it had relative to the vehicle; the invalid
		// handle (the global at +219E55C ID 400312) takes it off again (+6E1BD0 with 0, +304FD0).
		using SetVehicleFn = void (*)(RE::Actor*, const std::uint32_t*);
		// The scene's per-frame update, BGSScene::Update +3A7970 ID 24126: at +3A7B03 (+0x193) it calls the phase's end
		// check +3ADE60 ID 24305 (phase, scene, phase index, the phase's actions done) and steps to the next phase when that
		// says the phase is over. Answered "not over" for a held phase, the scene stays in it: its actions and their timers
		// run on, its end fragment (which sets the next stage) waits. The check itself only reads the phase's completion
		// conditions and queues its end fragment, so not calling it for a while loses nothing.
		using PhaseEndFn = bool (*)(void*, RE::BGSScene*, std::uint32_t, bool);
		constexpr std::ptrdiff_t PHASE_END_CALL = 0x193;
		PhaseEndFn               originalPhaseEnd = nullptr;

		// What the scene hook reads (any thread): per point, the scene held (its form id here; 0: none).
		std::array<std::atomic<std::uint32_t>, POINTS> heldScene{};
		std::array<std::atomic<std::uint32_t>, POINTS> holdsSeen{};  // phase ends answered "not over", for the rig
		// Seated stand-ins (form ids; 0: a free slot), read by the stand-in hooks on any thread.
		std::array<std::atomic<std::uint32_t>, MAX_SEATED> seatedIds{};

		bool PhaseEnd(void* a_phase, RE::BGSScene* a_scene, std::uint32_t a_index, bool a_done)
		{
			if (a_scene) {
				const auto id = a_scene->GetFormID();
				for (std::size_t i = 0; i < POINTS; ++i) {
					if (id != 0 && heldScene[i].load(std::memory_order_relaxed) == id && GatherRules::OPENING[i].holdPhase == a_index) {
						holdsSeen[i].fetch_add(1, std::memory_order_relaxed);
						return false;
					}
				}
			}
			return originalPhaseEnd(a_phase, a_scene, a_index, a_done);
		}

		// --- the run ---
		struct Seat
		{
			std::uint32_t       player = 0;
			RE::ActorHandle     actor;
			RE::ObjectRefHandle vehicle;
			std::size_t         index = 0;  // the vehicle's place in the point's list
			SeatRules::Spot     spot;       // where it was seated, in the vehicle's frame
		};

		std::mutex                    menuLock;  // the menu watch's latch (the UI's thread)
		std::array<bool, POINTS>      menuOpened{};
		std::array<bool, POINTS>      menuEverOpened{};  // the point's menu opened once in this run (the hood comes off)
		bool                          hoodOn = false;     // our player wears the opening's hood we put on
		bool                          hoodPutOn = false;  // put on in this run already (never twice)
		bool                          hoodSaid = false;   // the hood found (or not) is logged
		std::uint32_t                 ourId = 0;
		Protocol::Room                room;
		bool                          wantOpen = false;
		bool                          wantReady = false;
		std::optional<Protocol::RoomWord> said;
		bool                          wantStart = false;
		GatherRules::Run              run;
		std::vector<Seat>             seats;
		bool                          seatWaitSaid = false;  // the log said the seats wait for the riders' places
		std::size_t                   convoyRiders = 0;  // riders past every vehicle's seats, last look (not placed yet)
		Clock::time_point             nextSeatLook{};
		std::array<std::size_t, POINTS> toldCount{};
		std::array<std::optional<Clock::time_point>, POINTS> heldSince{};  // when our game was first seen held at each point
		std::array<bool, POINTS>      waitSaid{};                         // whom it waits for, said on the screen
		bool                          wantGoOn = false;                   // the host picked "Go on without them"
		bool                          installed = false;

		RE::TESForm* FormOf(std::string_view a_plugin, std::uint32_t a_id)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data && a_id != 0 ? data->LookupForm(a_id, a_plugin) : nullptr;
		}

		std::uint32_t SceneOf(const GatherRules::Point& a_point)
		{
			const auto form = FormOf(a_point.plugin, a_point.scene);
			return form && form->Is(RE::FormType::Scene) ? form->GetFormID() : 0;
		}

		RE::TESQuest* QuestOf(const GatherRules::Point& a_point)
		{
			const auto form = FormOf(a_point.plugin, a_point.quest);
			return form ? form->As<RE::TESQuest>() : nullptr;
		}

		bool StageDone(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			static REL::Relocation<StageDoneFn> done{ REL::RelocationID(0, 25011) };  // +3D0EC0; SE: off, newgame
			return a_quest && a_stage != 0 && done(a_quest, a_stage);
		}

		bool AtMainMenu()
		{
			const auto ui = RE::UI::GetSingleton();
			return !LocalPlayer::InWorld() && ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
		}

		bool InRoom(std::uint32_t a_id)
		{
			return std::ranges::any_of(room.members, [&](const Protocol::RoomMember& a_member) { return a_member.playerId == a_id; });
		}

		void MarkSeated(RE::FormID a_id, bool a_on)
		{
			for (auto& slot : seatedIds) {
				auto expected = a_on ? 0u : a_id;
				if (slot.compare_exchange_strong(expected, a_on ? a_id : 0u)) {
					return;
				}
			}
		}

		void SetVehicle(RE::Actor* a_actor, RE::TESObjectREFR* a_vehicle)
		{
			static REL::Relocation<SetVehicleFn> set{ REL::RelocationID(0, 37903) };     // +6ABC00; SE: off, newgame
			static REL::Relocation<std::uint32_t*> none{ REL::RelocationID(0, 400312) };  // +219E55C; SE: off, newgame
			const std::uint32_t handle = a_vehicle ? a_vehicle->GetHandle().native_handle() : *none;
			set(a_actor, &handle);
		}

		void Unseat(Seat& a_seat, std::string_view a_why)
		{
			if (const auto actor = a_seat.actor.get()) {
				SetVehicle(actor.get(), nullptr);
				MarkSeated(actor->GetFormID(), false);
			}
			logs::info("NewGame: player {}'s stand-in let off its seat ({})", a_seat.player, a_why);
		}

		void UnseatAll(std::string_view a_why)
		{
			for (auto& seat : seats) {
				Unseat(seat, a_why);
			}
			seats.clear();
			for (auto& slot : seatedIds) {
				slot.store(0, std::memory_order_relaxed);
			}
		}

		// The vehicles of a point that seats riders, as the quest's aliases hold them, loaded.
		std::vector<RE::TESObjectREFR*> VehiclesOf(const GatherRules::Point& a_point)
		{
			std::vector<RE::TESObjectREFR*> out;
			const auto                      quest = QuestOf(a_point);
			if (!quest) {
				return out;
			}
			for (const auto name : a_point.vehicles) {
				if (name.empty()) {
					continue;
				}
				for (const auto alias : quest->aliases) {
					if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && std::string_view{ alias->aliasName.c_str() } == name) {
						const auto ref = static_cast<RE::BGSRefAlias*>(alias)->GetReference();
						if (ref && ref->Is3DLoaded()) {
							out.push_back(ref);
						}
					}
				}
			}
			return out;
		}

		SeatRules::Spot SpotOf(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// The vehicle's frame: its 3D's world transform (the frame its base's bounds are in), and back. None: its 3D is not
		// loaded (no seat given).
		std::optional<RE::NiTransform> FrameOf(RE::TESObjectREFR* a_ref)
		{
			const auto node = a_ref ? a_ref->Get3D() : nullptr;
			return node ? std::optional{ node->world } : std::nullopt;
		}

		// A reference as a vehicle: its base's bounds, and its own riders (actors standing within them; never a stand-in).
		// Each rider's place is where its body is drawn, in the vehicle's frame: a rider's 3D hangs under the vehicle's
		// (Actor::SetVehicle 1.7.104 +6ABC00 -> +304CF0, which attaches it through +305550), so its 3D's root sits at the
		// vehicle's own origin (own_at (0,0,0) in the live game) and the seat is in its skeleton (the sitting idle moves the
		// bones). So its pelvis, else its centre of mass or its skeleton's root, world place times the inverse of the
		// vehicle's world transform. One with no 3D, or none of those away from the origin, is not known yet: no seat is
		// given until it is (SeatRules::Ready). The player's third-person 3D (Get3D1 with first person off: PlayerCharacter
		// 1.7.104 +747B70 gives the first-person one only when asked).
		SeatRules::Vehicle AsVehicle(RE::TESObjectREFR* a_ref)
		{
			SeatRules::Vehicle out;
			out.id = a_ref->GetFormID();
			out.bounds = { SpotOf(a_ref->GetBoundMin()), SpotOf(a_ref->GetBoundMax()) };
			const auto frame = FrameOf(a_ref);
			if (!frame) {
				out.unknown = 1;
				return out;
			}
			const auto toLocal = frame->Invert();
			const auto localOf = [&](const RE::NiPoint3& a_world) { return SpotOf(toLocal * a_world); };
			const auto inside = [&](const SeatRules::Spot& a_local) {
				const auto& box = out.bounds;
				return a_local.x >= box.min.x - RIDER_SLACK && a_local.x <= box.max.x + RIDER_SLACK && a_local.y >= box.min.y - RIDER_SLACK &&
				       a_local.y <= box.max.y + RIDER_SLACK && a_local.z >= box.min.z - 100.0f && a_local.z <= box.max.z + 100.0f;
			};
			const auto atOrigin = [](const SeatRules::Spot& a_local) { return std::fabs(a_local.x) < 1.0f && std::fabs(a_local.y) < 1.0f; };
			const auto look = [&](RE::Actor* a_actor) {
				if (!a_actor || RemotePlayers::IsStandInId(a_actor->GetFormID())) {
					return;
				}
				const auto byRef = localOf(a_actor->GetPosition());
				const auto root = a_actor->Get3D(false);
				std::optional<SeatRules::Spot> local;
				if (root) {
					for (const auto name : { "NPC Pelvis [Pelv]", "NPC COM [COM ]", "NPC Root [Root]" }) {
						if (const auto bone = root->GetObjectByName(name)) {
							const auto spot = localOf(bone->world.translate);
							if (!atOrigin(spot)) {
								local = spot;
								break;
							}
						}
					}
					if (!local) {
						const auto spot = localOf(root->world.translate);
						if (!atOrigin(spot)) {
							local = spot;
						}
					}
				}
				if (!local) {
					if (inside(byRef)) {
						++out.unknown;  // in the vehicle, but where it sits is not drawn yet
					}
					return;
				}
				// Its height is its reference's (where its feet are as the engine keeps it, as the seats were sat at before): the
				// pelvis is a sitter's seat height above that, which the seat idle gives a stand-in again.
				local->z = byRef.z;
				if (inside(*local)) {
					out.riders.push_back(*local);
					if (a_actor->IsPlayerRef()) {
						out.ours = *local;
					}
				}
			};
			look(RE::PlayerCharacter::GetSingleton());
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					if (const auto actor = handle.get()) {
						look(actor.get());
					}
				}
			}
			return out;
		}

		// A stand-in let off its seat is set on the ground: the navmesh vertex of its cell (the cell's own navmesh data,
		// TESObjectCELL runtime navMeshes, read: no engine call) nearest where it sits that is clear of every vehicle of the
		// point (SeatRules::ClearOf), never inside a parked cart. None found: left where it is.
		void SetDown(RE::Actor* a_actor, const std::vector<RE::TESObjectREFR*>& a_vehicles)
		{
			const auto cell = a_actor ? a_actor->GetParentCell() : nullptr;
			const auto meshes = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!meshes) {
				return;
			}
			std::vector<std::pair<RE::NiTransform, SeatRules::Bounds>> frames;
			for (const auto vehicle : a_vehicles) {
				if (const auto frame = FrameOf(vehicle)) {
					frames.emplace_back(frame->Invert(), SeatRules::Bounds{ SpotOf(vehicle->GetBoundMin()), SpotOf(vehicle->GetBoundMax()) });
				}
			}
			const auto                  from = a_actor->GetPosition();
			float                       best = (std::numeric_limits<float>::max)();
			std::optional<RE::NiPoint3> at;
			for (const auto& mesh : meshes->navMeshes) {
				if (!mesh) {
					continue;
				}
				for (const auto& vertex : mesh->vertices) {
					const float d = from.GetDistance(vertex.location);
					if (d >= best) {
						continue;
					}
					const bool clear = std::ranges::all_of(frames, [&](const auto& a_frame) { return SeatRules::ClearOf(a_frame.second, SpotOf(a_frame.first * vertex.location)); });
					if (clear) {
						best = d;
						at = vertex.location;
					}
				}
			}
			if (at) {
				a_actor->SetPosition(*at, true);
			}
		}

		// Our riders got off: each stand-in is let off once its friend's own ride is over too (SeatRules::KeepsSeat: their
		// game reached the next point), and set on the ground clear of the carts; until then it stays in our cart.
		void LetOffDone(const GatherRules::Point& a_point)
		{
			const auto next = GatherRules::Run::NextPoint(a_point.id);
			const auto refs = VehiclesOf(a_point);
			for (auto it = seats.begin(); it != seats.end();) {
				const bool passed = next == 0 || run.PlayerArrived(next, it->player);
				if (SeatRules::KeepsSeat(true, passed) && run.On()) {
					++it;
					continue;
				}
				const auto actor = it->actor.get();
				Unseat(*it, "the riders got off, and its friend's ride is over too");
				if (actor) {
					SetDown(actor.get(), refs);
				}
				it = seats.erase(it);
			}
		}

		// Seats the run's friends in the point's vehicles (every game plans every player in id order; ours sits in its own
		// seat), and lets them off once the point's riders get off.
		void TendSeats(const GatherRules::Point& a_point)
		{
			const auto quest = QuestOf(a_point);
			const bool riding = run.Arrived(a_point.id) && !(a_point.leaveStage != 0 && StageDone(quest, a_point.leaveStage));
			if (!riding) {
				if (!seats.empty()) {
					LetOffDone(a_point);
				}
				return;
			}
			const auto now = Clock::now();
			if (now < nextSeatLook) {
				return;
			}
			nextSeatLook = now + SEAT_EVERY;
			const auto refs = VehiclesOf(a_point);
			if (refs.empty()) {
				return;
			}
			std::vector<SeatRules::Vehicle> vehicles;
			for (const auto ref : refs) {
				vehicles.push_back(AsVehicle(ref));
			}
			// The seats every game gives: the vehicles' own riders seen here are ours, so the plan is made with their seats
			// taken as this game sees them (the same scene in every game: the same riders).
			std::vector<std::uint32_t> riders;
			for (const auto& member : room.members) {
				if (member.playerId != ourId) {
					riders.push_back(member.playerId);
				}
			}
			const auto plan = SeatRules::Seat(vehicles, riders);
			if (plan.waiting) {
				// Not every rider's place is known yet (its 3D not loaded, or not placed in the vehicle yet): nobody is
				// seated at a guess (on our player's own place, before). Looked at again in SEAT_EVERY.
				if (!seatWaitSaid) {
					seatWaitSaid = true;
					std::size_t unknown = 0, known = 0;
					for (const auto& vehicle : vehicles) {
						unknown += vehicle.unknown;
						known += vehicle.riders.size();
					}
					logs::info("NewGame: the seats of point {} wait for its riders' places ({} known, {} not yet)", a_point.id, known, unknown);
				}
				return;
			}
			seatWaitSaid = false;
			// A stand-in seated too near one of the vehicles' own riders (our player included): every seat is given anew
			// from the list as it is now.
			const bool crowded = std::ranges::any_of(seats, [&](const Seat& a_seat) { return a_seat.index < vehicles.size() && SeatRules::Crowded(vehicles[a_seat.index], a_seat.spot); });
			if (crowded) {
				UnseatAll("a stand-in sat on a rider's place: seated anew");
			}
			convoyRiders = 0;
			for (const auto& place : plan.places) {
				if (!place.vehicle) {
					++convoyRiders;
					continue;
				}
				const auto standIn = RemotePlayers::StandInOf(place.rider);
				if (!standIn || !standIn->Is3DLoaded()) {
					continue;
				}
				const auto it = std::ranges::find(seats, place.rider, &Seat::player);
				if (it != seats.end() && it->actor.get().get() == standIn.get()) {
					continue;  // seated already
				}
				if (it != seats.end()) {
					Unseat(*it, "its stand-in was placed anew");
					seats.erase(it);
				}
				const auto vehicle = refs[*place.vehicle];
				const auto frame = FrameOf(vehicle);
				if (!frame) {
					continue;
				}
				const auto at = SpotOf(*frame * RE::NiPoint3{ place.spot.x, place.spot.y, place.spot.z });  // the seat, from the vehicle's frame to the world
				// Placed at its seat, then hung under the vehicle there (SetVehicle keeps that place relative to it).
				MarkSeated(standIn->GetFormID(), true);
				standIn->SetPosition({ at.x, at.y, at.z }, true);
				standIn->SetHeading(vehicle->data.angle.z);
				SetVehicle(standIn.get(), vehicle);
				if (const auto idle = a_point.seatIdle != 0 ? FormOf(a_point.plugin, a_point.seatIdle) : nullptr) {
					if (const auto process = standIn->GetActorRuntimeData().currentProcess; process && idle->Is(RE::FormType::Idle)) {
						process->PlayIdle(standIn.get(), static_cast<RE::TESIdleForm*>(idle), nullptr);
					}
				}
				seats.push_back({ place.rider, standIn->GetHandle(), vehicle->GetHandle(), *place.vehicle, place.spot });
				logs::info("NewGame: player {}'s stand-in seated in vehicle {} of point {} ({:.0f}, {:.0f}, {:.0f} in its frame)", place.rider, *place.vehicle,
					a_point.id, place.spot.x, place.spot.y, place.spot.z);
			}
		}

		// The hook's table: each point's scene held while the run is on and the point not let go.
		void SetHolds()
		{
			for (std::size_t i = 0; i < POINTS; ++i) {
				const auto& point = GatherRules::OPENING[i];
				heldScene[i].store(run.On() && !run.Released(point.id) ? SceneOf(point) : 0, std::memory_order_relaxed);
			}
		}

		struct MenuWatch : RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (a_event && a_event->opening) {
					const std::string_view name{ a_event->menuName.c_str() };
					std::scoped_lock l{ menuLock };
					for (std::size_t i = 0; i < POINTS; ++i) {
						if (!GatherRules::OPENING[i].menu.empty() && GatherRules::OPENING[i].menu == name) {
							menuOpened[i] = true;
							menuEverOpened[i] = true;
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		MenuWatch menuWatch;

		void StartHere(std::uint32_t a_run)
		{
			if (!AtMainMenu()) {
				logs::warn("NewGame: the host started run {}, but our game is not at its main menu: no new game here", a_run);
				return;
			}
			logs::info("NewGame: the host started run {}: our game starts its new game (the main menu's StartNewGame, +959160)", a_run);
			SKSE::GetTaskInterface()->AddUITask([] {
				if (!AtMainMenu()) {
					return;
				}
				static REL::Relocation<StartNewGameFn> start{ REL::RelocationID(0, 52118) };  // +959160; SE: off, newgame
				start(nullptr);
			});
		}
	}

	bool Install()
	{
		if (std::exchange(installed, true)) {
			return true;
		}
		if (const auto ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&menuWatch);
		}
		// Start new with friends was read in the AE decompile only; on 1.5.97 it stays off
		// (RuntimeFeatures, "newgame") until its addresses are matched there.
		if (RuntimeFeatures::Off("newgame", REL::Module::IsSE())) {
			logs::info("NewGame: Start new with friends is off on the Special Edition (1.5.97) for now");
			return true;
		}
		const auto update = REL::RelocationID(0, 24126).address();  // BGSScene::Update, +3A7970; SE: off, newgame
		const auto check = REL::RelocationID(0, 24305).address();   // the phase's end check, +3ADE60; SE: off, newgame
		const auto site = update + PHASE_END_CALL;
		const auto code = reinterpret_cast<const std::uint8_t*>(site);
		std::int32_t rel = 0;
		std::memcpy(&rel, code + 1, sizeof(rel));
		if (code[0] != 0xE8 || site + 5 + static_cast<std::intptr_t>(rel) != check) {
			logs::warn("NewGame: the game's scene update does not call its phase end check as it should: not hooked, a new game together starts but its "
					   "gathering points hold nothing");
			return false;
		}
		originalPhaseEnd = reinterpret_cast<PhaseEndFn>(check);
		SKSE::GetTrampoline().write_call<5>(site, &PhaseEnd);
		logs::info("NewGame: hooked the scene update's phase end check (gathering points)");
		return true;
	}

	void Together()
	{
		if (RuntimeFeatures::Off("newgame", REL::Module::IsSE())) {
			logs::info("NewGame: Start new with friends is off on the Special Edition (1.5.97) for now");
			return;
		}
		const auto status = Session::Now();
		if (!status.host) {
			if (std::string why; !Session::Host(why)) {
				logs::warn("NewGame: hosting for a new game together failed: {}", why);
				return;
			}
		}
		wantOpen = true;
		wantReady = false;
		logs::info("NewGame: the waiting room of a new game together opens");
	}

	void Ready(bool a_ready)
	{
		wantReady = a_ready;
	}

	void StartTogether()
	{
		wantStart = true;
	}

	void GoOn()
	{
		wantGoOn = true;
	}

	namespace
	{
		// The run's players as the room has them, by id; whether our game is the host's; names for the screen.
		std::vector<std::uint32_t> MemberIds()
		{
			std::vector<std::uint32_t> out;
			for (const auto& member : room.members) {
				out.push_back(member.playerId);
			}
			return out;
		}

		bool WeHost()
		{
			return std::ranges::any_of(room.members, [](const Protocol::RoomMember& a_member) { return a_member.host && a_member.playerId == ourId; });
		}

		std::string IdsOf(const std::vector<std::uint32_t>& a_ids)  // for the log and the dev line: player ids, no names
		{
			std::string out;
			for (const auto id : a_ids) {
				out += std::format("{}p{}", out.empty() ? "" : ",", id);
			}
			return out;
		}

		std::string NamesOf(const std::vector<std::uint32_t>& a_ids)
		{
			std::string out;
			for (const auto id : a_ids) {
				const auto it = std::ranges::find(room.members, id, &Protocol::RoomMember::playerId);
				out += std::format("{}{}", out.empty() ? "" : ", ", it != room.members.end() ? it->name : std::to_string(id));
			}
			return out;
		}

		// The points our game is held at now (arrived, not let go) that still miss someone.
		bool HeldMissing()
		{
			const auto members = MemberIds();
			return std::ranges::any_of(GatherRules::OPENING, [&](const GatherRules::Point& a_point) {
				return run.Arrived(a_point.id) && !run.Released(a_point.id) && !run.MissingAt(a_point.id, members).empty();
			});
		}
	}

	MenuModel::Room Room()
	{
		MenuModel::Room out{ .open = room.open, .started = room.started };
		bool everyone = true;
		for (const auto& member : room.members) {
			out.members.push_back({ member.name, member.ready, member.host, member.playerId == ourId });
			everyone = everyone && (member.host || member.ready);
		}
		out.canStart = room.open && !room.started && everyone;
		out.canGoOn = run.On() && GatherRules::OffersGoOn(WeHost(), true, HeldMissing());
		return out;
	}

	void Welcomed(std::uint32_t a_playerId)
	{
		ourId = a_playerId;
		said.reset();
	}

	void HeardRoom(const Protocol::Room& a_room)
	{
		const bool opened = a_room.open && !room.open;
		room = a_room;
		if (opened) {
			logs::info("NewGame: the host opened the waiting room of a new game together ({} in it)", room.members.size());
		}
		// Our word follows the room's: a ready taken back with the room closed, the room opened again by its host.
		for (const auto& member : room.members) {
			if (member.playerId == ourId && said) {
				said->ready = member.ready;
			}
		}
	}

	void HeardStart(const Protocol::RoomStart& a_start)
	{
		if (a_start.run == 0 || !InRoom(ourId)) {
			return;
		}
		run.Start(a_start.run);
		menuOpened = {};
		menuEverOpened = {};
		hoodPutOn = false;
		toldCount = {};
		heldSince = {};
		waitSaid = {};
		wantGoOn = false;
		UnseatAll("a new run");
		SetHolds();
		wantStart = false;
		StartHere(a_start.run);
	}

	void HeardGather(const Protocol::GatherState& a_state)
	{
		const bool was = run.Released(a_state.point);
		const auto droppedBefore = run.Dropped();
		run.Heard(a_state);
		if (!was && run.Released(a_state.point)) {
			logs::info("NewGame: gathering point {} is let go ({} there): our game goes on", a_state.point, a_state.arrived.size());
		}
		if (a_state.run == run.Number() && run.Dropped() != droppedBefore) {
			const bool us = std::ranges::find(run.Dropped(), ourId) != run.Dropped().end();
			logs::info("NewGame: the run goes on without {} (point {} let go without them){}", IdsOf(run.Dropped()), a_state.point,
				us ? ": that is us, our game goes on alone" : "");
			const auto text = us ? Text::Get("gather.alone") : Text::Format("gather.without", { { "names", NamesOf(run.Dropped()) } });
			RE::SendHUDMessage::ShowHUDMessage(text.c_str());
		}
		SetHolds();
	}

	namespace
	{
		// ---- the opening's hood (OpeningRules::WearsHood) ----
		// Skyrim.esm's ExecutionHood (0005A9DF): the only armor of the base game whose model is a sack over the head
		// (Clothes\ExecutionHood\ExecutionHoodGO.nif), on the head, hair and ears slots (BOD2 0x3003), playable (so a
		// stand-in wears it as its friend does). Found from the data at the first use, its name logged.
		constexpr RE::FormID HOOD = 0x0005A9DF;


		RE::TESObjectARMO* Hood()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto hood = data ? data->LookupForm<RE::TESObjectARMO>(HOOD, "Skyrim.esm") : nullptr;
			const bool head = hood && (hood->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kHead) || hood->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kHair));
			if (!hoodSaid) {
				hoodSaid = true;
				if (hood && head) {
					logs::info("NewGame: the opening's hood is {:08X} '{}' (Skyrim.esm's sack hood: ExecutionHood, head and hair)", hood->GetFormID(), hood->GetName());
				} else {
					logs::warn("NewGame: no opening hood: Skyrim.esm's ExecutionHood (0005A9DF) is {} here", hood ? "not head armor" : "missing");
				}
			}
			return head ? hood : nullptr;
		}

		std::int32_t HoodsCarried()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto hood = Hood();
			if (!player || !hood) {
				return 0;
			}
			const auto counts = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == hood; });
			const auto it = counts.find(hood);
			return it != counts.end() ? it->second : 0;
		}

		// Put on: added to our player's inventory and worn, held on (the equip's force: it cannot be taken off by hand).
		// ActorEquipManager::EquipObject (1.7.104 +6DC310, SE +637A80 ID 37938): the manager, actor, object, extra list,
		// count, slot, queue, force, sounds, apply now; it equips from what the actor carries, so the hood is added first
		// (TESObjectREFR::AddObjectToContainer, Character vtable slot 0x5A: 1.7.104 +68BA50, SE +5E6F20).
		void PutHoodOn()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto manager = RE::ActorEquipManager::GetSingleton();
			const auto hood = Hood();
			hoodPutOn = true;
			if (!player || !manager || !hood) {
				return;
			}
			if (HoodsCarried() <= 0) {
				player->AddObjectToContainer(hood, nullptr, 1, nullptr);
			}
			manager->EquipObject(player, hood, nullptr, 1, nullptr, false, true, false, true);
			hoodOn = true;
			logs::info("NewGame: our player wears the opening's hood ({:08X}; {} carried)", hood->GetFormID(), HoodsCarried());
		}

		// Taken off and out of the inventory, every one carried: nothing left behind, the rest of the gear untouched.
		// ActorEquipManager::UnequipObject (1.7.104 +6DCB00, SE +638190 ID 37945; force: a forced equip comes off), then
		// TESObjectREFR::RemoveItem (Character vtable slot 0x56: 1.7.104 +6A5370, SE +5FF750; kRemove: gone, not dropped).
		void TakeHoodOff(std::string_view a_why)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto manager = RE::ActorEquipManager::GetSingleton();
			const auto hood = Hood();
			hoodOn = false;
			if (!player || !manager || !hood) {
				return;
			}
			manager->UnequipObject(player, hood, nullptr, 1, nullptr, false, true, false, true, nullptr);
			if (const auto carried = HoodsCarried(); carried > 0) {
				player->RemoveItem(hood, carried, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			}
			logs::info("NewGame: the opening's hood is off and gone ({}; {} left carried)", a_why, HoodsCarried());
		}

		void TendHood()
		{
			std::size_t menuPoint = 0;
			for (std::size_t i = 0; i < POINTS; ++i) {
				menuPoint = GatherRules::OPENING[i].menu.empty() ? menuPoint : i;
			}
			bool opened = false;
			{
				std::scoped_lock l{ menuLock };
				opened = menuEverOpened[menuPoint];
			}
			const bool dropped = std::ranges::find(run.Dropped(), ourId) != run.Dropped().end();
			const bool wants = OpeningRules::WearsHood(run.On(), OpeningRuns(), opened, dropped);
			switch (OpeningRules::StepHood(wants, hoodOn, hoodPutOn)) {
			case OpeningRules::HoodStep::kPutOn:
				PutHoodOn();
				break;
			case OpeningRules::HoodStep::kTakeOff:
				TakeHoodOff(opened ? "our race menu opened" : dropped ? "the run went on without us" : "the opening is over");
				break;
			default:
				break;
			}
		}
	}

	void Frame(const SendFn& a_send)
	{
		// The room: the host's open, anyone's ready, said when it changes.
		const Protocol::RoomWord word{ wantOpen, wantReady };
		if (!room.started && (!said || *said != word) && (wantOpen || InRoom(ourId))) {
			a_send(Protocol::Encode(word), true);
			said = word;
		}
		if (wantStart) {
			wantStart = false;
			a_send(Protocol::Encode(Protocol::RoomStart{ 0 }), true);
			logs::info("NewGame: we start the new game together");
		}
		if (!run.On() || !LocalPlayer::InWorld()) {
			return;
		}
		TendHood();
		// Our arrivals, as our game shows them.
		std::array<bool, POINTS> latched{};
		{
			std::scoped_lock l{ menuLock };
			latched = menuOpened;
		}
		const auto ui = RE::UI::GetSingleton();
		const auto arrivals = run.Step([&](const GatherRules::Point& a_point) {
			const auto i = static_cast<std::size_t>(&a_point - GatherRules::OPENING.data());
			const bool done = StageDone(QuestOf(a_point), a_point.stage);
			bool       open = !a_point.menu.empty() && ui && ui->IsMenuOpen(std::string_view{ a_point.menu });
			// A menu that opened and closed between two looks (the race menu pauses the game) counts as seen open once the
			// stage is done: the watch is told it open now, and closed at the next look.
			if (!open && done && latched[i]) {
				open = true;
				std::scoped_lock l{ menuLock };
				menuOpened[i] = false;
			}
			return std::pair{ done, open };
		});
		for (const auto& arrived : arrivals) {
			logs::info("NewGame: our game reached gathering point {} of run {}", arrived.point, arrived.run);
			a_send(Protocol::Encode(arrived), true);
		}
		// Waiting at a point: said on the screen as the count there changes.
		for (std::size_t i = 0; i < POINTS; ++i) {
			const auto& point = GatherRules::OPENING[i];
			if (run.Arrived(point.id) && !run.Released(point.id)) {
				const auto there = run.ArrivedCount(point.id);
				if (there != toldCount[i]) {
					toldCount[i] = there;
					const auto text = Text::Format("gather.wait", { { "there", there }, { "all", room.members.size() } });
					RE::SendHUDMessage::ShowHUDMessage(text.c_str());
				}
				// Waited long for someone: said whom (once); the host may go on without them (the server does at GIVE_UP).
				const auto now = Clock::now();
				if (!heldSince[i]) {
					heldSince[i] = now;
				}
				const auto missing = run.MissingAt(point.id, MemberIds());
				const auto held = std::chrono::duration_cast<std::chrono::seconds>(now - *heldSince[i]);
				if (!waitSaid[i] && GatherRules::SaysWaiting(held, !missing.empty())) {
					waitSaid[i] = true;
					logs::info("NewGame: gathering point {} has held {} s, waiting for {}", point.id, held.count(), IdsOf(missing));
					const auto text = Text::Format("gather.waiting_for", { { "names", NamesOf(missing) } });
					RE::SendHUDMessage::ShowHUDMessage(text.c_str());
				}
				if (wantGoOn && GatherRules::OffersGoOn(WeHost(), true, !missing.empty())) {
					logs::info("NewGame: the host goes on from gathering point {} without {} (held {} s)", point.id, IdsOf(missing), held.count());
					a_send(Protocol::Encode(Protocol::GatherLetGo{ run.Number(), point.id }), true);
				}
			}
			if (point.vehicles[0].size() != 0) {
				TendSeats(point);
			}
		}
		wantGoOn = false;
	}

	void Clear()
	{
		if (run.On()) {
			logs::info("NewGame: out of the session: run {} is over here, nothing held", run.Number());
		}
		if (hoodOn && LocalPlayer::InWorld()) {
			TakeHoodOff("out of the session");
		}
		hoodOn = hoodPutOn = false;
		UnseatAll("out of the session");
		heldSince = {};
		waitSaid = {};
		wantGoOn = false;
		run.Clear();
		SetHolds();
		room = {};
		said.reset();
		wantOpen = wantReady = wantStart = false;
		ourId = 0;
	}

	void ForgetWorld()
	{
		hoodOn = false;  // gone with the old world
		seats.clear();
		for (auto& slot : seatedIds) {
			slot.store(0, std::memory_order_relaxed);
		}
	}

	bool Seated(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		const auto id = a_actor->GetFormID();
		return std::ranges::any_of(seatedIds, [&](const std::atomic<std::uint32_t>& a_slot) { return a_slot.load(std::memory_order_relaxed) == id; });
	}

	bool OpeningRuns()
	{
		const auto quest = QuestOf(GatherRules::OPENING[0]);
		return run.On() && quest && quest->IsRunning();
	}

	namespace
	{
		// The places in a vehicle's frame of its own riders (ours marked) and of the seats given, for the log and the rig.
		std::string Places(const SeatRules::Vehicle& a_vehicle, const SeatRules::Plan& a_plan)
		{
			const auto at = [](const SeatRules::Spot& a_spot) { return std::format("({:.0f},{:.0f},{:.0f})", a_spot.x, a_spot.y, a_spot.z); };
			std::string out = " own_at=";
			for (const auto& rider : a_vehicle.riders) {
				out += at(rider) + (a_vehicle.ours && *a_vehicle.ours == rider ? "*" : "");
			}
			out += " given=";
			for (const auto& place : a_plan.places) {
				if (place.vehicle) {
					out += at(place.spot);
				}
			}
			return out;
		}

		std::string SeatsOf(RE::TESObjectREFR* a_vehicle, std::size_t a_riders)
		{
			if (!a_vehicle) {
				return "no such reference";
			}
			const auto vehicle = AsVehicle(a_vehicle);
			std::vector<std::uint32_t> riders;
			for (std::uint32_t i = 1; i <= a_riders; ++i) {
				riders.push_back(i);
			}
			const auto plan = SeatRules::Seat({ vehicle }, riders);
			std::size_t seated = 0;
			for (const auto& place : plan.places) {
				seated += place.vehicle ? 1 : 0;
			}
			const auto& box = vehicle.bounds;
			return std::format("vehicle={:08X} size={:.0f}x{:.0f}x{:.0f} own={} seats={} riders={} seated={} convoys={}", vehicle.id, box.max.x - box.min.x, box.max.y - box.min.y,
				box.max.z - box.min.z, vehicle.riders.size(), SeatRules::Seats(vehicle).size(), a_riders, seated, plan.convoys) +
				   Places(vehicle, plan);
		}

		RE::TESObjectREFR* RefOf(std::string_view a_hex)
		{
			std::uint32_t id = 0;
			if (std::from_chars(a_hex.data(), a_hex.data() + a_hex.size(), id, 16).ec != std::errc{}) {
				return nullptr;
			}
			const auto form = RE::TESForm::LookupByID(id);
			return form ? form->AsReference() : nullptr;
		}

		// The smallest reference within a_radius of a_ref whose bounds hold it (not an actor, not a_ref): what a seat is part of.
		RE::TESObjectREFR* Around(RE::TESObjectREFR* a_ref, float a_radius)
		{
			RE::TESObjectREFR* best = nullptr;
			float              bestVolume = 0;
			const auto         tes = RE::TES::GetSingleton();
			if (!tes || !a_ref) {
				return nullptr;
			}
			const auto at = SpotOf(a_ref->GetPosition());
			tes->ForEachReferenceInRange(a_ref, a_radius, [&](RE::TESObjectREFR* a_other) {
				if (a_other && a_other != a_ref && !a_other->As<RE::Actor>()) {
					const auto min = a_other->GetBoundMin(), max = a_other->GetBoundMax();
					const auto local = SeatRules::ToLocal(at, SpotOf(a_other->GetPosition()), a_other->data.angle.z);
					const float volume = (max.x - min.x) * (max.y - min.y) * (max.z - min.z);
					if (volume > 0 && local.x >= min.x && local.x <= max.x && local.y >= min.y && local.y <= max.y && local.z >= min.z - 50 && local.z <= max.z + 50 &&
						(!best || volume < bestVolume)) {
						best = a_other;
						bestVolume = volume;
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return best;
		}
	}

	std::string Command(std::string_view a_args)
	{
		std::vector<std::string_view> words;
		for (std::size_t at = 0; at < a_args.size();) {
			const auto end = a_args.find(' ', at);
			const auto word = a_args.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
			if (!word.empty()) {
				words.push_back(word);
			}
			if (end == std::string_view::npos) {
				break;
			}
			at = end + 1;
		}
		const auto number = [&](std::size_t a_index, std::size_t a_default) {
			std::size_t value = a_default;
			if (a_index < words.size()) {
				std::from_chars(words[a_index].data(), words[a_index].data() + words[a_index].size(), value);
			}
			return value;
		};
		if (!words.empty() && words[0] == "seats") {
			if (words.size() >= 3 && words[1] == "around") {
				const auto ref = RefOf(words[2]);
				return SeatsOf(Around(ref, static_cast<float>(number(3, 400))), number(4, 4));
			}
			if (words.size() >= 2 && words[1] != "point") {
				return SeatsOf(RefOf(words[1]), number(2, 4));
			}
			// seats point: the cart point's vehicles as they stand now, for every rider of the run
			std::string out;
			for (const auto& point : GatherRules::OPENING) {
				for (const auto ref : VehiclesOf(point)) {
					out += (out.empty() ? "" : " | ") + SeatsOf(ref, number(2, room.members.size()));
				}
			}
			return out.empty() ? std::string{ "no vehicle loaded" } : out;
		}
		if (words.size() >= 2 && words[0] == "racemenu" && words[1] == "close") {
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				return "not open";
			}
			if (const auto queue = RE::UIMessageQueue::GetSingleton()) {
				queue->AddMessage(RE::RaceSexMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			}
			return "closing";
		}
		std::size_t ready = 0;
		for (const auto& member : room.members) {
			ready += member.ready ? 1 : 0;
		}
		std::string points, waited;
		for (std::size_t i = 0; i < POINTS; ++i) {
			const auto& point = GatherRules::OPENING[i];
			points += std::format(" {}={}{}/{}/held{}", point.name, run.Arrived(point.id) ? "here" : "away", run.Released(point.id) ? ",let-go" : "", run.ArrivedCount(point.id),
				holdsSeen[i].load(std::memory_order_relaxed));
			waited += std::format("{}{}:{}", waited.empty() ? "" : ",", point.name,
				run.Arrived(point.id) && !run.Released(point.id) && heldSince[i] ? std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - *heldSince[i]).count() : 0);
		}
		const auto ui = RE::UI::GetSingleton();
		return std::format("room={} started={} members={} ready={} run={}{} seated={} convoy={} racemenu={} hook={} waited={} dropped={} hood={}/{}", room.open ? "open" : "closed", room.started ? 1 : 0,
			room.members.size(), ready, run.Number(), points, seats.size(), convoyRiders, ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) ? 1 : 0, originalPhaseEnd ? 1 : 0,
			waited, run.Dropped().empty() ? std::string{ "none" } : IdsOf(run.Dropped()), hoodOn ? "on" : "off", LocalPlayer::InWorld() ? HoodsCarried() : 0);
	}
}
