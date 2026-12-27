#include "game/Riding.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/Console.h"
#include "game/DragonSeat.h"
#include "game/EngineAction.h"
#include "game/Furniture.h"
#include "game/Knocks.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"
#include "game/RemotePlayers.h"
#include "game/RideRules.h"
#include "game/StandInRules.h"
#include "net/FormsCommand.h"

#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace Riding
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Rider = RideRules::Said::Rider;
		using Key = Protocol::NpcKey;

		bool          active = false;
		std::uint32_t ourId = 0;

		// A rider another game says rides (a friend, an NPC that game runs), and how this game seats it.
		struct Wanted
		{
			Key                              mount;  // id 0: a mount this game lacks (shown on foot)
			bool                             on = false;
			bool                             air = false;  // Protocol::Ride::air
			std::uint32_t                    sender = 0;  // the game that said it (0: the server's list for a joiner)
			RideRules::Seat                  seat;
			RideRules::SaddleWatch           saddle;
			RideRules::Climb                 climb;
			std::optional<Clock::time_point> readySince;  // rider and mount both here with their 3D
			RE::FormID                       riderActor = 0;  // the actors that show them here, last looked (for `ride`)
			RE::FormID                       mountActor = 0;
			bool                             engineOn = false;
			bool                             onOther = false;
			bool                             busy = false;
			bool                             ready = false;  // rider and mount ready for a try, last looked (`ride`: ready=)
			float                            gap = -1.0f;  // the rider's distance from its mount while seated
			float                            mountX = 0.0f;  // where the mount is here, last looked (the rig sees it go)
			float                            mountY = 0.0f;
			RideRules::Handover              handover;  // an NPC's ride while its runner changes
			bool                             held = false;  // kept as it was for its new runner to say (`ride`: handover=1)
			std::uint64_t                    heard = 0;
			bool                             toFinish = false;  // linked without the climb (DragonSeat::Direct), not in the saddle yet
			float                            gapMost = 0.0f;    // on a dragon: the farthest from its feet
			bool                             onDragon = false;  // seated on one, last looked
			DragonSeatRules::No              dragonNo = DragonSeatRules::No::kNone;  // why it can't get on one (logged as it changes)
		};
		std::map<Rider, Wanted> wanted;

		// A rider whose ride the engine ended a moment ago, and its graph since (RideRules::GraphLeft).
		struct GotOff
		{
			RE::FormID                       actor = 0;
			RideRules::GraphLeft             graph;
			bool                             graphDone = false;
			StandInRules::LostDraw           drawn;    // its weapon since a reset
			std::string                      reading;  // what drawn read last (logged as it changes)
		};
		std::map<Rider, GotOff> gotOff;
		RideRules::Said         said;

		// The riders this game has seated: the update hooks leave their place to the engine (any thread).
		std::mutex                     seatLock;
		std::unordered_set<RE::FormID> seated;
		std::unordered_set<RE::FormID> boarding;  // getting on (RideRules::Seat::Boarding): left to the engine too
		std::unordered_set<RE::FormID> climbing;  // on its mount for the engine, and the climb still on (GettingOn)

		struct Counts
		{
			std::uint64_t sent = 0, heard = 0, notBelieved = 0, lacked = 0;
			std::uint64_t activates = 0, consoles = 0, quicks = 0, dismounts = 0, holds = 0, releases = 0, handedToUs = 0;
			std::uint64_t leaveDismounts = 0, leaveStuck = 0, lostDismounts = 0, lostCannot = 0;  // RideRules::Leave, LostMount
			std::uint64_t graphsReset = 0, graphsNotReset = 0;  // RideRules::GraphLeft: the action taken, and turned away
		};
		Counts counts;

		std::string KeyText(const Key& a_key)
		{
			if (a_key.id == 0) {
				return "none";
			}
			return a_key.IsSpawn() ? std::format("{:08X}@{}", a_key.id, a_key.spawner) : std::format("{:08X}", a_key.id);
		}

		std::string RiderText(const Rider& a_rider)
		{
			return a_rider.player != 0 ? std::format("player={}", a_rider.player) : std::format("npc={}", KeyText(a_rider.npc));
		}

		void SetSeated(RE::FormID a_id, bool a_seated, bool a_boarding = false, bool a_climbing = false)
		{
			std::scoped_lock l{ seatLock };
			if (a_seated) {
				seated.insert(a_id);
			} else {
				seated.erase(a_id);
			}
			if (a_boarding && !a_seated) {
				boarding.insert(a_id);
			} else {
				boarding.erase(a_id);
			}
			if (a_seated && a_climbing) {
				climbing.insert(a_id);
			} else {
				climbing.erase(a_id);
			}
		}

		RE::NiPointer<RE::Actor> MountOf(RE::Actor* a_actor)
		{
			RE::NiPointer<RE::Actor> mount;
			if (!a_actor || !a_actor->GetMount(mount)) {
				return {};
			}
			return mount;
		}

		bool GettingOnOrOff(RE::Actor* a_actor)
		{
			return a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount);
		}

		float Distance(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
		{
			const auto d = a_a - a_b;
			return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		}

		// What an actor activating a seat or a mount is like as it does, for the log: how far it is, its graph's jump state
		// (bInJumpState), its character controller's state (0 on the ground, 1 jumping, 2 in the air, 5 swimming) and its sit
		// state. A diagnosis of stand-ins never seated by the activate, nothing decided by it.
		std::string ActivateReadings(RE::Actor* a_actor, const RE::TESObjectREFR* a_target)
		{
			bool jumps = false;
			const bool hasJump = a_actor->GetGraphVariableBool("bInJumpState", jumps);
			const auto controller = a_actor->GetCharController();
			const auto state = a_actor->AsActorState();
			return std::format("dist={:.0f} jump={} charState={} sitState={} gettingOnOff={}", a_target ? Distance(a_actor->GetPosition(), a_target->GetPosition()) : -1.0f,
				hasJump ? (jumps ? "1" : "0") : "-", controller ? static_cast<int>(std::to_underlying(controller->context.currentState)) : -1,
				state ? static_cast<int>(std::to_underlying(state->GetSitSleepState())) : -1,
				a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount) ? 1 : 0);
		}

		// The game's own way off a mount (Actor::Dismount, +6AC260, AE 37906; the body of Papyrus' Actor.Dismount): for a
		// rider on a mount (+285A30) and not getting on or off, out of a jump, with room to get off (for the player:
		// +725C00 and +1063E80), it gives the rider the dismount package (procedure
		// 0x16) and its mount its own (+6AC730, behind a check of the mount's process), and marks both getting off; the
		// engine plays the rest, the camera's way back to the player included. False: refused. Main thread.
		bool GameDismount(RE::Actor* a_rider)
		{
			if (!a_rider) {
				return false;
			}
			using func_t = bool(RE::Actor*);
			static REL::Relocation<func_t*> func{ REL::RelocationID(36882, 37906) };  // +6AC260; SE +605F70
			return func(a_rider);
		}

		// What the engine's way off (GameDismount) reads of a rider, read here the same way (RideRules::DismountBlocked),
		// with the engine's other marks of a ride: its sit state (kRidingMount, 3, while it rides) and the rider its mount
		// names (GetMountedBy). A rider the engine has on a mount whose mount names another rider, or none, holds a stale
		// interaction, not a ride.
		struct DismountReading
		{
			RideRules::DismountFacts facts;
			int                      sit = -1;
			RE::FormID               mountRider = 0;
		};

		DismountReading ReadDismount(RE::Actor* a_rider)
		{
			DismountReading out;
			if (!a_rider) {
				return out;
			}
			out.facts.onMount = a_rider->IsOnMount();  // +285A30
			out.facts.busy = GettingOnOrOff(a_rider);
			bool jumps = false;
			out.facts.jumping = a_rider->GetGraphVariableBool("bInJumpState", jumps) && jumps;
			if (const auto state = a_rider->AsActorState()) {
				out.sit = static_cast<int>(std::to_underlying(state->GetSitSleepState()));
			}
			const auto mount = MountOf(a_rider);
			out.facts.hasMount = mount != nullptr;
			if (mount) {
				if (const auto controller = mount->GetCharController()) {
					out.facts.mountState = static_cast<int>(std::to_underlying(controller->context.currentState));
				}
				RE::NiPointer<RE::Actor> rider;
				if (mount->GetMountedBy(rider) && rider) {
					out.mountRider = rider->GetFormID();
				}
			}
			return out;
		}

		std::string_view DismountBlockOf(RE::Actor* a_rider)
		{
			return RideRules::DismountBlockName(RideRules::DismountBlocked(ReadDismount(a_rider).facts));
		}

		// The last time our player was asked off a mount another part of the plugin holds (HoldForOurRide).
		std::optional<Clock::time_point> holdAsked;
		// Our player's mount taken out of the world by anything else (RideRules::LostMount).
		RideRules::LostMount lostMount;
		RE::FormID           lostMountId = 0;

		// Our player still on a mount that is disabled or deleted (a script, a quest, the console): off it the game's way
		// while the game can, before its process is gone and the camera reads it (RideRules.h, "An actor leaving the world").
		void WatchOurMount(Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto mount = player ? MountOf(player) : RE::NiPointer<RE::Actor>{};
			RideRules::LostFacts facts;
			facts.aboard = mount != nullptr;
			facts.gone = mount && (mount->IsDisabled() || mount->IsDeleted());
			facts.hasProcess = mount && mount->GetActorRuntimeData().currentProcess != nullptr;
			facts.busy = player && GettingOnOrOff(player);
			if (facts.gone && mount->GetFormID() != lostMountId) {
				lostMountId = mount->GetFormID();
				logs::warn("Riding: our player's mount {:08X} was taken out of the world (disabled {}, deleted {}, AI process {}) with our player on it",
					lostMountId, mount->IsDisabled() ? 1 : 0, mount->IsDeleted() ? 1 : 0, facts.hasProcess ? 1 : 0);
			}
			if (!facts.gone) {
				lostMountId = 0;
			}
			switch (lostMount.Step(facts, a_now)) {
			case RideRules::LostAct::kDismount:
				{
					++counts.lostDismounts;
					const auto block = DismountBlockOf(player);  // as the engine reads it before the call
					const bool started = GameDismount(player);
					logs::info("Riding: our player gets off {:08X}, taken out of the world, the game's way ({}; try {} of {})", mount->GetFormID(),
						started ? std::string{ "the engine took it" } : std::format("the engine refused, offBlock={}", block), lostMount.Tries(), RideRules::LOST_TRIES);
					break;
				}
			case RideRules::LostAct::kCannot:
				++counts.lostCannot;
				logs::warn("Riding: our player is still on {:08X}, taken out of the world, and the game offers no safe way off it now ({}): left to the player",
					mount->GetFormID(), facts.hasProcess ? "it refused each try" : "it has no AI process left");
				break;
			case RideRules::LostAct::kNone:
				break;
			}
		}

		// ---- ours ----

		// What our player and each NPC we run rides now: a mount the session knows (NpcSync::KeyOf), or on foot (id 0: on
		// none, or on one not shared yet: said once it is).
		std::map<Rider, RideRules::Said::Mount> OursNow()
		{
			std::map<Rider, RideRules::Said::Mount> out;
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				const auto mount = MountOf(player);
				const auto key = mount ? NpcSync::KeyOf(mount.get()) : std::nullopt;
				out[Rider{ ourId, {} }] = { key.value_or(Key{}), DragonSeat::InAir(mount.get()) };
			}
			for (const auto& [npc, actor] : NpcSync::RunActors()) {
				const auto mount = MountOf(actor.get());
				if (!mount) {
					continue;  // on foot: an end is said for one said on before (RideRules::Said)
				}
				out[Rider{ 0, npc }] = { NpcSync::KeyOf(mount.get()).value_or(Key{}), DragonSeat::InAir(mount.get()) };
			}
			return out;
		}

		void SendOurs(const SendFn& a_send)
		{
			auto changes = said.Changes(OursNow());
			for (std::size_t first = 0; first < changes.size(); first += Protocol::MAX_RIDES) {
				Protocol::Rides msg;
				const auto      end = (std::min)(changes.size(), first + Protocol::MAX_RIDES);
				msg.rides.assign(changes.begin() + static_cast<std::ptrdiff_t>(first), changes.begin() + static_cast<std::ptrdiff_t>(end));
				counts.sent += msg.rides.size();
				for (const auto& ride : msg.rides) {
					if (ride.player != 0) {
						logs::info("Riding: our player {} {}", ride.on ? "rides" : "got off", ride.on ? KeyText(ride.mount) + (ride.air ? " in the air" : "") : std::string{});
					}
				}
				a_send(Protocol::Encode(msg), true);
			}
		}

		// ---- theirs ----

		// The actor that shows a rider here: a friend's stand-in, or the copy of an NPC another game runs (none for one
		// we run: our own AI rides it).
		RE::NiPointer<RE::Actor> RiderActor(const Rider& a_rider)
		{
			if (a_rider.player != 0) {
				return RemotePlayers::StandInOf(a_rider.player);
			}
			const auto runner = NpcSync::RunnerOf(a_rider.npc);
			if (runner == 0 || runner == ourId) {
				return {};
			}
			return NpcSync::ActorOf(a_rider.npc);
		}

		// Whether this game still takes what a rider's ride says: an NPC's from the game that runs it now.
		bool StillBelieved(const Rider& a_rider, const Wanted& a_wanted)
		{
			if (a_rider.player != 0) {
				return true;
			}
			const auto runner = NpcSync::RunnerOf(a_rider.npc);
			return runner != 0 && runner != ourId && (a_wanted.sender == 0 || a_wanted.sender == runner);
		}

		// a_activate with the mount's activation open: a copy this game placed of another game's spawn is blocked from
		// activation (NpcSync's PlaceActor), and both ways onto it (the rider's activate, the console's, which goes through
		// the same activation) would be refused. Opened for this one, and blocked again.
		template <class Fn>
		void Unblocked(RE::Actor* a_mount, const Key& a_mountKey, Fn&& a_activate)
		{
			// A load-order NPC's too (NpcRules::WhoShows). A friend's own horse may be open to our player's press already (Horses).
			const bool placed = a_mountKey.spawner != ourId && (a_mount->GetFormID() >> 24) == 0xFF && a_mount->IsActivationBlocked();
			if (placed) {
				a_mount->extraList.SetExtraFlags(RE::ExtraFlags::Flag::kBlockActivate, false);
			}
			a_activate();
			if (placed) {
				a_mount->extraList.SetExtraFlags(RE::ExtraFlags::Flag::kBlockActivate, true);
			}
		}

		void Tend(const Rider& a_rider, Wanted& a_wanted, Clock::time_point a_now)
		{
			const auto rider = RiderActor(a_rider);
			// Another actor shows the rider now (a stand-in made again after a save, a copy placed again): the old one's
			// form id is let go of, a run-time id the game may give another actor.
			if (const auto now = rider ? rider->GetFormID() : 0; a_wanted.riderActor != 0 && a_wanted.riderActor != now) {
				SetSeated(a_wanted.riderActor, false);
			}
			const auto believed = StillBelieved(a_rider, a_wanted);
			// An NPC's ride said by a game that runs it no more: kept as it is a moment, for its new runner to say it (the
			// same ride, then it stays seated; its end, then it gets off), not pulled off its horse at every handover.
			a_wanted.held = a_rider.player == 0 && a_wanted.on && a_wanted.handover.Holds(!believed, a_now);
			if (a_wanted.held) {
				a_wanted.riderActor = rider ? rider->GetFormID() : 0;
				return;
			}
			auto       mount = a_wanted.on && believed && a_wanted.mount.id != 0 ? NpcSync::ActorOf(a_wanted.mount) : RE::NiPointer<RE::Actor>{};
			// A mount our player sits on is ours to ride: no friend is seated on it here.
			if (mount) {
				if (const auto player = RE::PlayerCharacter::GetSingleton(); player && MountOf(player).get() == mount.get()) {
					mount.reset();
				}
			}
			if (mount && DragonSeat::Takes(mount.get()) && !DragonSeat::Carries(mount.get())) {
				mount.reset();
			}
			a_wanted.riderActor = rider ? rider->GetFormID() : 0;
			a_wanted.mountActor = mount ? mount->GetFormID() : 0;
			if (!rider) {
				a_wanted.readySince.reset();
				a_wanted.ready = false;
				a_wanted.engineOn = false;
				a_wanted.gap = -1.0f;
				return;
			}
			const auto on = MountOf(rider.get());
			const bool ready = mount && rider->Is3DLoaded() && mount->Is3DLoaded() && !rider->IsDead() && !mount->IsDead();
			if (ready) {
				a_wanted.readySince = a_wanted.readySince.value_or(a_now);
			} else {
				a_wanted.readySince.reset();
			}
			RideRules::SeatFacts facts;
			facts.wanted = mount != nullptr;
			facts.ready = ready && a_now - *a_wanted.readySince >= RideRules::READY_AFTER;
			// Readiness lost by a rider boarding (in a round, its activate tried): said once, with which part was lost. Its
			// round ends all the same (RideRules::Seat).
			if (a_wanted.seat.Boarding() && !ready && a_wanted.ready) {
				logs::info("Riding: {} lost its readiness while boarding {} ({:08X}): rider 3D={} dead={}, mount 3D={} dead={}", RiderText(a_rider),
					KeyText(a_wanted.mount), mount ? mount->GetFormID() : 0, rider->Is3DLoaded() ? 1 : 0, rider->IsDead() ? 1 : 0,
					mount && mount->Is3DLoaded() ? 1 : 0, mount && mount->IsDead() ? 1 : 0);
			}
			facts.onWanted = on && mount && on.get() == mount.get();
			facts.onOther = on && !facts.onWanted && facts.wanted;
			if (on && !facts.wanted) {
				facts.onWanted = true;  // on a mount it should be off: Seat gets it off
				facts.onOther = false;
			}
			facts.busy = GettingOnOrOff(rider.get());
			const bool dragon = mount && DragonSeat::Takes(mount.get());
			facts.direct = on && DragonSeat::Takes(on.get());
			if (dragon && ready) {
				DragonSeat::Pair(rider.get(), mount.get());  // before anything is tried, and for the whole ride
				facts.direct = true;
				if (!facts.onWanted) {
					const auto no = DragonSeat::WhyNot(rider.get(), mount.get(), a_wanted.air);
					facts.air = a_wanted.air;
					facts.aloft = no == DragonSeatRules::No::kFlying;
					facts.ready &= no == DragonSeatRules::No::kNone;
					if (no != a_wanted.dragonNo) {
						logs::info("Riding: {} beside the dragon {} ({:08X}): {}", RiderText(a_rider), KeyText(a_wanted.mount), mount->GetFormID(),
							no == DragonSeatRules::No::kNone ? "it can get on" : DragonSeatRules::NoName(no));
						a_wanted.dragonNo = no;
					}
				}
			}
			{
				bool jumps = false;  // its graph in a jump: a try waits for its landing (RideRules::Seat)
				facts.jumping = rider->GetGraphVariableBool("bInJumpState", jumps) && jumps;
			}
			if (a_wanted.engineOn && !on) {
				gotOff[a_rider] = GotOff{ .actor = rider->GetFormID() };
			}
			a_wanted.ready = facts.ready;
			a_wanted.engineOn = on != nullptr;
			a_wanted.onOther = facts.onOther;
			a_wanted.busy = facts.busy;
			const auto act = a_wanted.seat.Step(facts, a_now);
			if (a_wanted.seat.TellJump(a_now)) {
				logs::warn("Riding: {} is not seated on {} in the air: its graph has been in a jump for {} s, and the seat asks for none; it waits", RiderText(a_rider),
					KeyText(a_wanted.mount), std::chrono::duration_cast<std::chrono::seconds>(RideRules::JUMP_STUCK).count());
			}
			switch (act) {
			case RideRules::Act::kActivate:
				++counts.activates;
				logs::info("Riding: {} is seated on {} ({:08X}): the mount activated by its rider ({})", RiderText(a_rider), KeyText(a_wanted.mount), mount->GetFormID(),
					ActivateReadings(rider.get(), mount.get()));
				ActionLog::Did("use", mount);
				Unblocked(mount.get(), a_wanted.mount, [&] { mount->ActivateRef(rider.get(), 0, nullptr, 1, false); });
				break;
			case RideRules::Act::kConsole:
				++counts.consoles;
				logs::info("Riding: {} not on {} yet: the console's activate ({})", RiderText(a_rider), KeyText(a_wanted.mount), ActivateReadings(rider.get(), mount.get()));
				Unblocked(mount.get(), a_wanted.mount, [&] { Console::Run(std::format("{:08X}.activate {:08X}", mount->GetFormID(), rider->GetFormID())); });
				break;
			case RideRules::Act::kDirect:
				logs::info("Riding: {} not on the dragon {} yet: seated without the climb", RiderText(a_rider), KeyText(a_wanted.mount));
				if (const auto no = DragonSeat::Direct(rider.get(), mount.get(), a_wanted.air); no != DragonSeatRules::No::kNone) {
					logs::info("Riding: {} is not seated so either: {}", RiderText(a_rider), DragonSeatRules::NoName(no));
				} else {
					a_wanted.toFinish = true;
				}
				break;
			case RideRules::Act::kFree:
				logs::info("Riding: {} still climbs on or off the dragon {} after {} s: ended", RiderText(a_rider), KeyText(a_wanted.mount),
					std::chrono::duration_cast<std::chrono::seconds>(RideRules::BUSY_MAX).count());
				DragonSeat::Free(rider.get(), on ? on.get() : mount.get());
				a_wanted.toFinish = facts.wanted && facts.onWanted;  // linked already: into the saddle
				break;
			case RideRules::Act::kDismount:
				++counts.dismounts;
				logs::info("Riding: {} gets off its mount", RiderText(a_rider));
				rider->StopInteractingQuick(true);
				break;
			default:
				break;
			}
			// Linked without the climb: finished into the saddle, now or at the first tick the engine names the dragon as its mount.
			if (a_wanted.toFinish && (!mount || a_wanted.seat.Seated() || act == RideRules::Act::kDirect)) {
				if (mount && MountOf(rider.get()).get() == mount.get()) {
					const bool taken = rider->PutActorOnMountQuick();  // engine-direct: the climb is what it is seated without, +6D34A0
					logs::info("Riding: {} linked to the dragon {}: put in the saddle, taken {}", RiderText(a_rider), KeyText(a_wanted.mount), taken ? 1 : 0);
					a_wanted.toFinish = false;
				} else if (!mount) {
					a_wanted.toFinish = false;
				}
			}
			const bool nowSeated = a_wanted.seat.Seated();
			if (dragon && nowSeated && !a_wanted.onDragon) {
				logs::info("Riding: {} is on the dragon {} ({:08X}), by: {}", RiderText(a_rider), KeyText(a_wanted.mount), mount->GetFormID(),
					RideRules::ActName(a_wanted.seat.SeatedBy()));
			}
			if (a_wanted.onDragon && !(dragon && nowSeated)) {
				logs::info("Riding: {} is off the dragon; the farthest it was from its feet: {:.0f} u", RiderText(a_rider), a_wanted.gapMost);
				a_wanted.gapMost = 0.0f;
			}
			a_wanted.onDragon = dragon && nowSeated;
			SetSeated(rider->GetFormID(), nowSeated, a_wanted.seat.Boarding(), a_wanted.climb.Step(nowSeated, GettingOnOrOff(rider.get()), a_now));
			a_wanted.gap = -1.0f;
			if (mount) {
				const auto mountAt = mount->GetPosition();
				a_wanted.mountX = mountAt.x;
				a_wanted.mountY = mountAt.y;
			}
			if (nowSeated && mount) {
				const auto mountAt = mount->GetPosition();
				a_wanted.gap = Distance(rider->GetPosition(), mountAt);
				a_wanted.gapMost = (std::max)(a_wanted.gapMost, a_wanted.gap);
				switch (a_wanted.saddle.Step(a_wanted.gap, a_now, dragon ? DragonSeatRules::SADDLE_FAR : RideRules::SADDLE_FAR)) {
				case RideRules::Act::kQuick:
					// The engine has it on that mount (its interaction names it) but not in the saddle: finished onto it.
					++counts.quicks;
					logs::info("Riding: {} is {:.0f} u from its mount: finished onto its saddle (quick put-on)", RiderText(a_rider), a_wanted.gap);
					rider->PutActorOnMountQuick();
					break;
				case RideRules::Act::kHold:
					if (dragon) {
						break;  // its place is at its feet, not in its saddle
					}
					++counts.holds;
					ActionLog::Often("move", rider);
					rider->SetPosition(Numbers::Point(mountAt, rider->GetPosition(), "a rider's place"), true);  // engine-direct: the game's own placing, +6770A0
					ActorEngine::NotePlaced(rider.get());
					break;
				default:
					break;
				}
			}
		}

		// A rider's weapon since a reset of its graph (StandInRules::LostDraw): drawn again when the reset took it. a_reading: what
		// is known without its graph. Every reading that differs from the last is logged.
		void WatchDrawn(const std::string& a_rider, GotOff& a_off, RE::Actor* a_actor, StandInRules::DrawnReading a_reading, Clock::time_point a_now)
		{
			if (!a_off.drawn.Looks(a_now)) {
				return;
			}
			const auto  state = a_actor->AsActorState();
			std::string line = std::format("weaponState={} friendDrawn={} attackState={} staggered={} down={} held={}", std::to_underlying(a_reading.state), a_reading.friendDrawn ? 1 : 0,
				std::to_underlying(state->GetAttackState()), state->IsStaggered() ? 1 : 0, state->IsBleedingOut() ? 1 : 0, a_reading.busy ? 1 : 0);
			const auto graph = [&](const char* a_name) {
				bool       v = false;
				const bool has = a_actor->GetGraphVariableBool(a_name, v);
				line += has ? std::format(" {}={}", a_name, v ? 1 : 0) : std::format(" {}=none", a_name);
				return has && v;
			};
			for (const auto name : { "IsAttackReady", "bMLh_Ready", "bMRh_Ready" }) {
				a_reading.ready |= graph(name);
			}
			a_reading.busy |= state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || state->IsStaggered() || state->IsBleedingOut();
			for (const auto name : { "IsAttacking", "IsEquipping", "IsUnequipping", "IsBlocking", "IsStaggering", "IsCastingRight", "IsCastingLeft", "bWantCastLeft", "bWantCastRight",
					 "IsBleedingOut" }) {
				a_reading.busy |= graph(name);
			}
			for (const auto name : { "iRightHandType", "iLeftHandType" }) {
				std::int32_t v = 0;
				line += a_actor->GetGraphVariableInt(name, v) ? std::format(" {}={}", name, v) : std::format(" {}=none", name);
			}
			const auto what = a_off.drawn.Step(a_reading, a_now);
			line += what == StandInRules::LostDraw::Do::kLost ? ": lost" : what == StandInRules::LostDraw::Do::kFine ? ": left" : ": watched";
			if (line != a_off.reading) {
				logs::info("Riding: {} ({:08X}) its weapon since the reset: {}", a_rider, a_actor->GetFormID(), line);
				a_off.reading = line;
			}
			if (what == StandInRules::LostDraw::Do::kLost) {
				// engine-direct: the engine's own write of a draw its graph did not play, +675930; no call of its sets it from kDrawn
				state->actorState2.weaponState = RE::WEAPON_STATE::kWantToDraw;
				logs::info("Riding: {} ({:08X}) counts as drawn but its graph is not since the reset: asked again", a_rider, a_actor->GetFormID());
			}
		}

		// The graphs of the riders that got off a moment ago (RideRules::GraphLeft). Main thread.
		void TendGotOff(Clock::time_point a_now)
		{
			for (auto it = gotOff.begin(); it != gotOff.end();) {
				const auto actor = RiderActor(it->first);
				const auto state = actor ? actor->AsActorState() : nullptr;
				if (!state || actor->GetFormID() != it->second.actor || !actor->Is3DLoaded() || actor->IsDead()) {
					it = gotOff.erase(it);  // another actor shows it now, or none: a graph made anew rides nothing
					continue;
				}
				bool riding = false;
				const RideRules::GraphLeftFacts facts{
					.onMount = actor->IsOnMount(),
					.busy = GettingOnOrOff(actor.get()) || Boarding(actor.get()) || actor->IsInKillMove() || state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
					        Pairs::Held(actor.get()) || Knocks::Held(actor.get()) || Furniture::Held(actor.get()),
					.sits = state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal,
					.riding = actor->GetGraphVariableBool("bIsRiding", riding) && riding,
				};
				const auto weapon = static_cast<StandInRules::Weapon>(std::to_underlying(state->GetWeaponState()));
				const auto friendDrawn = RemotePlayers::FriendDrawn(actor->GetFormID());
				WatchDrawn(RiderText(it->first), it->second, actor.get(), { weapon, friendDrawn.value_or(false), false, facts.busy || facts.sits || facts.riding }, a_now);
				const auto what = it->second.graphDone ? RideRules::GraphLeft::Do::kDone : it->second.graph.Step(facts, a_now);
				it->second.graphDone = what == RideRules::GraphLeft::Do::kDone;
				if (RideRules::ForgetGotOff(it->second.graphDone, it->second.drawn.Watching(), facts.onMount)) {
					it = gotOff.erase(it);
					continue;
				}
				if (what == RideRules::GraphLeft::Do::kReset) {
					const bool taken = EngineAction::Do(actor.get(), RE::DEFAULT_OBJECT::kActionResetAnimationGraph, RE::ActionInput::Priority::kImperative);
					++(taken ? counts.graphsReset : counts.graphsNotReset);
					if (taken) {
						it->second.drawn.Begin(a_now);
						it->second.reading.clear();
					}
					if (const auto again = taken ? StandInRules::AfterReset(weapon, friendDrawn) : std::nullopt) {
						// engine-direct: the engine's own write of an action its graph did not play, +675930; no call of its sets it from kDrawing
						state->actorState2.weaponState = static_cast<RE::WEAPON_STATE>(std::to_underlying(*again));
						logs::info("Riding: {} ({:08X}) had its weapon half {}: asked again after the reset", RiderText(it->first), actor->GetFormID(),
							*again == StandInRules::Weapon::kWantToDraw ? "drawn" : "away");
					}
					logs::info("Riding: {} ({:08X}) is on no mount but its graph still rides: reset, {} (try {})", RiderText(it->first), actor->GetFormID(),
						taken ? "taken" : "turned away", it->second.graph.Tries());
				}
				++it;
			}
		}

		// ---- `ride find` and `ride base` ----

		bool IsHorseRace(const RE::TESRace* a_race)
		{
			const auto editorId = a_race && a_race->GetFormEditorID() ? std::string_view{ a_race->GetFormEditorID() } : std::string_view{};
			return editorId.find("Horse") != std::string_view::npos;
		}

		std::string Find(float a_radius)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!player || !lists) {
				return "mount none";
			}
			const auto               at = player->GetPosition();
			RE::NiPointer<RE::Actor> best;
			float                    bestDistance = a_radius;
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor.get() == player || actor->IsDead() || actor->IsDisabled() || !actor->Is3DLoaded() || RemotePlayers::IsOurs(actor.get())) {
						continue;
					}
					if (!actor->IsAMount() && !IsHorseRace(actor->GetRace())) {
						continue;
					}
					if (RE::NiPointer<RE::Actor> rider; actor->GetMountedBy(rider) && rider) {
						continue;
					}
					const float d = Distance(actor->GetPosition(), at);
					if (d <= bestDistance) {
						bestDistance = d;
						best = actor;
					}
				}
			}
			if (!best) {
				return "mount none";
			}
			const auto pick = RE::CrosshairPickData::GetSingleton();
			const auto target = pick ? pick->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>{};
			const auto base = best->GetActorBase();
			const auto key = NpcSync::KeyOf(best.get());
			const auto mountAt = best->GetPosition();
			return std::format("mount id={:08X} base={:08X} key={} dist={:.0f} x={:.0f} y={:.0f} z={:.0f} aimed={}", best->GetFormID(), base ? base->GetFormID() : 0,
				key ? KeyText(*key) : std::string{ "none" }, bestDistance, mountAt.x, mountAt.y, mountAt.z, target && target.get() == best.get() ? 1 : 0);
		}

		std::string Base()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return "base none";
			}
			RE::TESNPC* best = nullptr;
			for (const auto npc : data->GetFormArray<RE::TESNPC>()) {
				if (!npc || !IsHorseRace(npc->race) || npc->IsUnique() || (npc->GetFormID() >> 24) != 0) {
					continue;  // Skyrim.esm's own plain horses: every game has them
				}
				if (!best || npc->GetFormID() < best->GetFormID()) {
					best = npc;
				}
			}
			return best ? std::format("base={:08X}", best->GetFormID()) : "base none";
		}

		// `ride order`: a horse of the load order (a reference of Skyrim.esm's, never one made as the game ran), alive,
		// enabled, ridden by no one and a mount to the engine (RideRules::BetterHorse: a carriage's horse is none), in our
		// player's worldspace: the nearest of those with their 3D, else the nearest the game holds. For the
		// rig to bring over with the console's moveto (set-up): its NPC rider leg needs a mount the session keys by its own
		// reference.
		std::string Order()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto [map, mapLock] = RE::TESForm::GetAllForms();
			if (!player || !map) {
				return "horse none";
			}
			const auto           at = player->GetPosition();
			const auto           world = player->GetWorldspace();
			RE::Actor*           best = nullptr;
			RideRules::HorseSeen bestSeen;
			std::size_t          seen = 0;
			RE::BSReadLockGuard guard{ mapLock };
			for (const auto& [id, form] : *map) {
				if (!form || (id >> 24) != 0 || form->GetFormType() != RE::FormType::ActorCharacter) {
					continue;
				}
				const auto actor = form->As<RE::Actor>();
				if (!actor || actor->IsDead() || actor->IsDisabled() || actor->IsDeleted() || !IsHorseRace(actor->GetRace()) || RemotePlayers::IsOurs(actor)) {
					continue;
				}
				if (!world || actor->GetWorldspace() != world) {
					continue;
				}
				if (RE::NiPointer<RE::Actor> rider; actor->GetMountedBy(rider) && rider) {
					continue;
				}
				++seen;
				const RideRules::HorseSeen horse{ .mount = actor->IsAMount(), .loaded = actor->Is3DLoaded(), .distance = Distance(actor->GetPosition(), at) };
				if (RideRules::BetterHorse(horse, best ? &bestSeen : nullptr)) {
					best = actor;
					bestSeen = horse;
				}
			}
			if (!best) {
				return "horse none";
			}
			const auto base = best->GetActorBase();
			// What the engine's mount check reads of it (+6D3720, AE id 38706, from MountActor's +6ABE40): refused when it is
			// no mount (boolFlags kIsAMount), dead, flying (its fly state), in an interaction already (ExtraInteraction, read
			// by +6BE200), or getting on or off; and whether another game runs it here (a copy the hook moves).
			const auto state = best->AsActorState();
			const auto process = best->GetActorRuntimeData().currentProcess;
			return std::format("horse id={:08X} base={:08X} loaded={} dist={:.0f} seen={} isMount={} interaction={} fly={} gettingOn={} high={} copy={}", best->GetFormID(),
				base ? base->GetFormID() : 0, bestSeen.loaded ? 1 : 0, bestSeen.distance, seen, best->IsAMount() ? 1 : 0, best->extraList.HasType(RE::ExtraDataType::kInteraction) ? 1 : 0,
				state ? static_cast<int>(std::to_underlying(state->GetFlyState())) : -1,
				best->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount) ? 1 : 0, process && process->InHighProcess() ? 1 : 0,
				NpcSync::OthersCopy(best) ? 1 : 0);
		}

		// `ride off <id>`: an NPC this game runs gets off its mount (set-up for the rig's NPC rider leg: the console has no
		// way to have an NPC get off). Refused for any other actor: a stand-in or a copy follows its own game's word.
		std::string Off(std::string_view a_id)
		{
			const auto id = FormsCommand::ParseHex(a_id);
			if (!id) {
				return "usage: ride off <form id>";
			}
			for (const auto& [npc, actor] : NpcSync::RunActors()) {
				if (actor->GetFormID() != *id) {
					continue;
				}
				if (!MountOf(actor.get())) {
					return std::format("off: {:08X} rides nothing", *id);
				}
				actor->StopInteractingQuick(true);
				logs::info("Riding: the developer channel gets {} ({:08X}) off its mount", KeyText(npc), *id);
				return std::format("off: {:08X}", *id);
			}
			return std::format("off: {:08X} is no NPC this game runs", *id);
		}

		std::string Ours()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return "ours none";
			}
			const auto mount = MountOf(player);
			const auto key = mount ? NpcSync::KeyOf(mount.get()) : std::nullopt;
			// The engine's own state of our player's ride (ReadDismount): sit= its sit state (3 riding), jump= its graph's
			// bInJumpState, mountState= the mount's character controller's state (0 on the ground, 2 in the air; -1 none),
			// mountRider= the rider the mount names (our player's 00000014 in a real ride), offBlock= what of the engine's way
			// off refuses now (none: only its room check is left), standIn= the nearest friend's stand-in (units; -1 none).
			const auto reading = ReadDismount(player);
			float      nearest = -1.0f;
			for (const auto& entry : RemotePlayers::StandIns()) {
				const auto& standIn = entry.second;
				const auto world = standIn ? standIn->GetWorldspace() : nullptr;
				const bool sameSpace = standIn && (world ? world == player->GetWorldspace() : standIn->GetParentCell() && standIn->GetParentCell() == player->GetParentCell());
				if (sameSpace) {
					const auto d = Distance(standIn->GetPosition(), player->GetPosition());
					nearest = nearest < 0.0f ? d : (std::min)(nearest, d);
				}
			}
			return std::format("ours on={} mount={} mountActor={:08X} getting={} said={} sent={} sit={} jump={} mountState={} mountRider={:08X} offBlock={} standIn={:.0f}",
				player->IsOnMount() ? 1 : 0, key ? KeyText(*key) : std::string{ "none" }, mount ? mount->GetFormID() : 0, GettingOnOrOff(player) ? 1 : 0, said.Count(),
				counts.sent, reading.sit, reading.facts.jumping ? 1 : 0, reading.facts.mountState, reading.mountRider,
				RideRules::DismountBlockName(RideRules::DismountBlocked(reading.facts)), nearest);
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		active = true;
		said.Clear();
		wanted.clear();
		gotOff.clear();
	}

	void Frame(const SendFn& a_send)
	{
		WatchOurMount(Clock::now());
		if (!active) {
			DragonSeat::Frame(false);  // a dragon whose rider was still linked as the session ended
			return;
		}
		// An NPC handed to this game that another game said rides is ours to say now: what it rides here goes out, even
		// on foot (its end), and its copy's seat is let go of (our own AI rides it now).
		for (auto it = wanted.begin(); it != wanted.end();) {
			if (it->first.player == 0 && NpcSync::RunnerOf(it->first.npc) == ourId) {
				if (it->second.on) {
					said.HandedOver(it->first);
				}
				if (it->second.riderActor != 0) {
					SetSeated(it->second.riderActor, false);
				}
				++counts.handedToUs;
				logs::info("Riding: {} was handed to this game {}: said from here now", RiderText(it->first), it->second.on ? "riding" : "on foot");
				it = wanted.erase(it);
			} else {
				++it;
			}
		}
		SendOurs(a_send);
		const auto now = Clock::now();
		for (auto it = wanted.begin(); it != wanted.end();) {
			Tend(it->first, it->second, now);
			// An end of a ride, once its rider is off (or not here), is forgotten.
			if (!it->second.on && !it->second.engineOn) {
				if (it->second.riderActor != 0) {
					SetSeated(it->second.riderActor, false);
				}
				it = wanted.erase(it);
			} else {
				++it;
			}
		}
		DragonSeat::Frame(true);
		TendGotOff(now);
	}

	void Rides(const Protocol::Rides& a_msg)
	{
		if (!active) {
			return;
		}
		if (a_msg.full) {
			for (auto& [rider, want] : wanted) {
				want.on = false;
			}
		}
		for (const auto& ride : a_msg.rides) {
			++counts.heard;
			if (ride.player == ourId) {
				continue;
			}
			const auto rider = ride.player != 0 ? Rider{ ride.player, {} } : Rider{ 0, ride.rider };
			const auto runner = ride.player != 0 ? 0 : NpcSync::RunnerOf(ride.rider);
			if (ride.player == 0 && runner == ourId) {
				continue;  // ours to say
			}
			if (!RideRules::Believed(ride, a_msg.sender, runner)) {
				++counts.notBelieved;
				continue;
			}
			auto& want = wanted[rider];
			if (want.mount != ride.mount) {
				want.seat = {};
				want.saddle = {};
			}
			want.mount = ride.mount;
			want.on = ride.on;
			want.air = ride.air;
			want.sender = a_msg.sender;
			++want.heard;
			if (ride.on && ride.mount.id == 0) {
				++counts.lacked;
				logs::info("Riding: {} rides a mount this game lacks: shown on foot", RiderText(rider));
			}
		}
	}

	std::optional<bool> MountFlies(std::uint32_t a_playerId)
	{
		const auto it = std::ranges::find_if(wanted, [&](const auto& a_one) { return a_one.first.player == a_playerId; });
		if (a_playerId == 0 || it == wanted.end() || !it->second.on || it->second.mount.id == 0) {
			return std::nullopt;
		}
		const auto& key = it->second.mount;
		const auto  here = NpcSync::ActorOf(key);
		const auto  mount = here ? here.get() : key.IsSpawn() ? nullptr : RE::TESForm::LookupByID<RE::Actor>(key.id);
		const auto  race = mount ? mount->GetRace() : nullptr;
		return race ? std::optional{ race->data.flags.any(RE::RACE_DATA::Flag::kFlies) } : std::nullopt;
	}

	void Left(std::uint32_t a_playerId)
	{
		for (auto& [rider, want] : wanted) {
			if (rider.player == a_playerId || want.sender == a_playerId) {
				want.on = false;
			}
		}
	}

	void Clear()
	{
		for (const auto& [rider, want] : wanted) {
			if (const auto actor = RiderActor(rider); actor && want.seat.Seated()) {
				actor->StopInteractingQuick(true);
			}
		}
		DragonSeat::Frame(true);  // nobody was said since the last: the dragons nobody is on are no mounts again
		wanted.clear();
		gotOff.clear();
		said.Clear();
		{
			std::scoped_lock l{ seatLock };
			seated.clear();
			boarding.clear();
			climbing.clear();
		}
		active = false;
		ourId = 0;
	}

	void ForgetWorld()
	{
		DragonSeat::Forget();
		lostMount = {};
		lostMountId = 0;
		holdAsked.reset();
		gotOff.clear();
		for (auto& [rider, want] : wanted) {
			want.seat = {};
			want.saddle = {};
			want.readySince.reset();
		}
		std::scoped_lock l{ seatLock };
		seated.clear();
		boarding.clear();
		climbing.clear();
	}

	bool Release(RE::Actor* a_actor, RideRules::Leave& a_leave)
	{
		if (!a_actor) {
			return true;
		}
		const auto               player = RE::PlayerCharacter::GetSingleton();
		const auto               mount = MountOf(a_actor);
		RE::NiPointer<RE::Actor> rider;
		if (!a_actor->GetMountedBy(rider)) {
			rider.reset();
		}
		RideRules::LeaveFacts facts;
		facts.ourPlayer = player && rider && rider.get() == player;
		facts.other = mount != nullptr || (rider && !facts.ourPlayer);
		facts.busy = GettingOnOrOff(a_actor) || (rider && GettingOnOrOff(rider.get()));
		const auto now = Clock::now();
		const auto act = a_leave.Step(facts, now);
		switch (act) {
		case RideRules::LeaveAct::kDismount:
			{
				++counts.leaveDismounts;
				const auto block = DismountBlockOf(player);  // as the engine reads it before the call
				const bool started = GameDismount(player);
				logs::info("Riding: our player rides {:08X}, which leaves the world: our player gets off it the game's way first ({}; ask {})", a_actor->GetFormID(),
					started ? std::string{ "the engine took it" } : std::format("the engine refused, offBlock={}: asked again", block), a_leave.Asks());
				break;
			}
		case RideRules::LeaveAct::kQuick:
			if (mount) {
				a_actor->StopInteractingQuick(true);
			}
			if (rider && !facts.ourPlayer) {
				rider->StopInteractingQuick(true);
				SetSeated(rider->GetFormID(), false);
			}
			++counts.releases;
			break;
		case RideRules::LeaveAct::kGo:
			if (a_leave.Waited()) {
				logs::info("Riding: {:08X} is in no ride of ours now{}: on its way out of the world", a_actor->GetFormID(),
					facts.ourPlayer || facts.other ? " (its other rider's wait is over)" : "");
			}
			SetSeated(a_actor->GetFormID(), false);
			return true;
		case RideRules::LeaveAct::kWait:
			break;
		}
		if (a_leave.TellStuck(facts, now)) {
			++counts.leaveStuck;
			logs::warn("Riding: our player is still on {:08X}, which is on its way out of the world: it stays until our player is off", a_actor->GetFormID());
		}
		return false;
	}

	bool HoldForOurRide(RE::TESObjectREFR* a_ref, std::string_view a_why)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
		if (!player || !actor) {
			return false;
		}
		const auto mount = MountOf(player);
		if (!mount || mount.get() != actor) {
			return false;
		}
		const auto now = Clock::now();
		if (!GettingOnOrOff(player) && (!holdAsked || now - *holdAsked >= RideRules::LEAVE_ASK_EVERY)) {
			holdAsked = now;
			++counts.leaveDismounts;
			const auto block = DismountBlockOf(player);  // as the engine reads it before the call
			const bool started = GameDismount(player);
			logs::info("Riding: our player rides {:08X}, which {}: held until our player is off; our player gets off it the game's way ({})", actor->GetFormID(), a_why,
				started ? std::string{ "the engine took it" } : std::format("the engine refused, offBlock={}: asked again", block));
		}
		return true;
	}

	std::optional<Protocol::NpcKey> MountKeyOf(std::uint32_t a_playerId)
	{
		const auto it = wanted.find(Rider{ a_playerId, {} });
		return a_playerId != 0 && it != wanted.end() && it->second.on && it->second.mount.id != 0 ? std::optional{ it->second.mount } : std::nullopt;
	}

	bool Seated(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		std::scoped_lock l{ seatLock };
		return !seated.empty() && seated.contains(a_actor->GetFormID());
	}

	bool Boarding(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		std::scoped_lock l{ seatLock };
		return !boarding.empty() && boarding.contains(a_actor->GetFormID());
	}

	bool GettingOn(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		std::scoped_lock l{ seatLock };
		const auto id = a_actor->GetFormID();
		return (!boarding.empty() && boarding.contains(id)) || (!climbing.empty() && climbing.contains(id));
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "find") {
			float radius = 3000.0f;
			if (words.size() > 1) {
				if (const auto number = DevLine::Number(words[1])) {
					radius = static_cast<float>(*number);
				}
			}
			return Find(radius);
		}
		if (!words.empty() && words[0] == "base") {
			return Base();
		}
		if (!words.empty() && words[0] == "order") {
			return Order();
		}
		if (!words.empty() && words[0] == "off") {
			return words.size() == 2 ? Off(words[1]) : "usage: ride off <form id>";
		}
		std::string out = Ours();
		// The rides of the NPCs we run, as said.
		for (const auto& [rider, mount] : said.Mounts()) {
			if (rider.player == 0) {
				out += std::format(" | said npc={} mount={} air={}", KeyText(rider.npc), KeyText(mount.key), mount.air ? 1 : 0);
			}
		}
		for (const auto& [rider, want] : wanted) {
			out += std::format(" | rider {} on={} air={} mount={} mountHere={:08X} riderHere={:08X} engineOn={} onOther={} busy={} seated={} boarding={} rounds={} tried={} seatedBy={} givenUp={} ready={} unreadyRounds={} jumpWaits={} gap={:.0f} gapMost={:.0f} quicks={} holds={} dismounts={} sender={} handover={} heard={} mx={:.0f} my={:.0f}",
				RiderText(rider), want.on ? 1 : 0, want.air ? 1 : 0, KeyText(want.mount), want.mountActor, want.riderActor, want.engineOn ? 1 : 0, want.onOther ? 1 : 0, want.busy ? 1 : 0,
				want.seat.Seated() ? 1 : 0, want.seat.Boarding() ? 1 : 0, want.seat.Rounds(), RideRules::ActName(want.seat.LastTried()), RideRules::ActName(want.seat.SeatedBy()), want.seat.GivenUp() ? 1 : 0,
				want.ready ? 1 : 0, want.seat.UnreadyRounds(), want.seat.JumpWaits(),
				want.gap, want.gapMost, want.saddle.Quicks(), want.saddle.Holds(), want.seat.Dismounts(), want.sender, want.held ? 1 : 0, want.heard, want.mountX, want.mountY);
		}
		out += std::format(" | rides sent={} heard={} notBelieved={} lacked={} activates={} consoles={} quicks={} dismounts={} holds={} releases={} handedToUs={} leaveDismounts={} leaveStuck={} lostDismounts={} lostCannot={} graphsReset={} graphsNotReset={}", counts.sent, counts.heard,
			counts.notBelieved, counts.lacked, counts.activates, counts.consoles, counts.quicks, counts.dismounts, counts.holds, counts.releases, counts.handedToUs,
			counts.leaveDismounts, counts.leaveStuck, counts.lostDismounts, counts.lostCannot, counts.graphsReset, counts.graphsNotReset);
		out += " | " + DragonSeat::Describe();
		return out;
	}
}
