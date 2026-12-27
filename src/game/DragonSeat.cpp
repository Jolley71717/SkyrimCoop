#include "game/DragonSeat.h"

#include "MainThread.h"
#include "game/EntryHook.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace DragonSeat
{
	namespace
	{
		using DragonSeatRules::Flag;
		using DragonSeatRules::No;
		using MayMountFn = bool(RE::Actor*, RE::Actor*);  // rider, mount
		using MountFlagFn = void(RE::Actor*);

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 5 };

		constexpr std::array<std::uint8_t, 21> CHECK_START{ 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9 };
		constexpr std::array<std::uint8_t, 21> CHECK_START_SE{ 0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9 };
		constexpr std::array<std::uint8_t, 13> FLAG_START{ 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9 };

		MayMountFn*  originalMayMount = nullptr;
		MountFlagFn* originalMountFlag = nullptr;
		bool         installed = false;

		// Who is to be on what, for the hooks: looked at under the lock, which is never held into the engine.
		struct Two
		{
			RE::FormID rider = 0;
			RE::FormID mount = 0;
		};
		std::mutex        pairsLock;
		std::vector<Two>  pairs;
		std::atomic<bool> anyPairs{ false };

		// The dragons whose flag we keep. Main thread.
		struct Kept
		{
			RE::ActorHandle mount;
			RE::ActorHandle rider;  // the last one
			bool            said = false;  // paired in this tick
		};
		std::map<RE::FormID, Kept> kept;
		std::chrono::steady_clock::time_point lookNext{};

		std::atomic<std::uint64_t> yes{ 0 };
		std::atomic<std::uint64_t> no{ 0 };
		std::atomic<No>            lastNo{ No::kNone };
		std::uint64_t              flagsSet = 0, flagsAnew = 0, direct = 0, freed = 0;

		bool Paired(RE::FormID a_rider, RE::FormID a_mount)
		{
			if (!anyPairs.load(std::memory_order_acquire)) {
				return false;
			}
			std::scoped_lock l{ pairsLock };
			return std::ranges::any_of(pairs, [&](const Two& a_two) { return (a_rider == 0 || a_two.rider == a_rider) && a_two.mount == a_mount; });
		}

		void Publish()
		{
			std::vector<Two> now;
			for (const auto& [id, one] : kept) {
				if (const auto rider = one.said ? one.rider.get() : nullptr) {
					now.push_back({ rider->GetFormID(), id });
				}
			}
			std::scoped_lock l{ pairsLock };
			pairs = std::move(now);
			anyPairs.store(!pairs.empty(), std::memory_order_release);
		}

		bool Linked(const RE::Actor* a_actor) { return a_actor && a_actor->extraList.HasType(RE::ExtraDataType::kInteraction); }

		bool GettingOn(const RE::Actor* a_actor) { return a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount); }

		// Whether a knock waits for it: it only reads.
		bool KnockWaits(RE::Actor* a_actor)
		{
			using func_t = bool(RE::Actor*);
			static REL::Relocation<func_t*> func{ REL::RelocationID(36328, 37318) };  // +677C40; SE +5D49C0
			return func(a_actor);
		}

		void SetFlag(RE::Actor* a_mount)
		{
			// engine-direct: the engine's own write for a dragon with its keyword, which this copy lacks, +6ACD20
			auto& flags = a_mount->GetActorRuntimeData().boolFlags;
			if (flags.none(RE::Actor::BOOL_FLAGS::kIsAMount)) {
				flags.set(RE::Actor::BOOL_FLAGS::kIsAMount);
				++flagsSet;
			}
		}

		// The engine's own answer whether it is a mount.
		void WorkOut(RE::Actor* a_mount)
		{
			if (originalMountFlag && a_mount->IsAMount()) {
				originalMountFlag(a_mount);
				++flagsAnew;
			}
		}

		bool Flies(const RE::Actor* a_actor)
		{
			const auto race = a_actor ? a_actor->GetRace() : nullptr;
			return race && race->data.flags.any(RE::RACE_DATA::Flag::kFlies);
		}

		DragonSeatRules::Seen See(RE::Actor* a_rider, RE::Actor* a_mount)
		{
			DragonSeatRules::Seen out;
			const auto            rides = a_rider->AsActorState();
			const auto            carries = a_mount->AsActorState();
			const auto            world = a_rider->GetWorldspace();
			out.gone = a_rider->IsDisabled() || a_rider->IsDeleted() || a_mount->IsDisabled() || a_mount->IsDeleted();
			out.dead = a_rider->IsDead() || a_mount->IsDead();
			out.flying = !carries || carries->GetFlyState() != RE::FLY_STATE::kNone;
			out.linked = Linked(a_mount) || Linked(a_rider);
			out.sameSpace = world == a_mount->GetWorldspace() && (world || a_rider->GetParentCell() == a_mount->GetParentCell());
			out.apart = a_rider->GetPosition().GetDistance(a_mount->GetPosition());
			out.held = a_rider->IsInKillMove() || a_mount->IsInKillMove() || Pairs::Held(a_rider) || Pairs::Held(a_mount) || (rides && rides->IsUnconscious()) ||
			           (carries && carries->IsUnconscious());
			out.swims = (rides && rides->IsSwimming()) || (carries && carries->IsSwimming());
			out.flagged = a_mount->IsAMount();
			out.gettingOn = GettingOn(a_rider) || GettingOn(a_mount);
			const auto controller = a_rider->GetCharController();
			out.inAir = controller && controller->context.currentState == RE::hkpCharacterStateType::kInAir;
			out.knocked = (carries && carries->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) || KnockWaits(a_mount);
			return out;
		}

		bool MayMount(RE::Actor* a_rider, RE::Actor* a_mount)
		{
			if (originalMayMount(a_rider, a_mount)) {
				return true;
			}
			if (!a_rider || !a_mount || !Paired(a_rider->GetFormID(), a_mount->GetFormID())) {
				return false;
			}
			const auto why = DragonSeatRules::WhyNotAtCheck(See(a_rider, a_mount));
			lastNo = why;
			++(why == No::kNone ? yes : no);
			return why == No::kNone;
		}

		void MountFlag(RE::Actor* a_actor)
		{
			originalMountFlag(a_actor);
			// On another thread it waits for the next tick: other bits share the word, and the engine writes it with no lock.
			if (a_actor && MainThread::IsMain() && Paired(0, a_actor->GetFormID())) {
				SetFlag(a_actor);
			}
		}

		// Flags a save kept of a ride that is over, on dragons as they come near.
		void LookAnew()
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return;
			}
			for (const auto& handle : lists->highActorHandles) {
				if (const auto actor = handle.get(); actor && Flies(actor.get()) && actor->IsAMount() && !Linked(actor.get()) && !kept.contains(actor->GetFormID())) {
					WorkOut(actor.get());
				}
			}
		}
	}

	void Install()
	{
		constexpr std::string_view LOST = "a friend who rides a dragon is shown on foot beside it";
		const bool                 se = REL::Module::IsSE();
		installed = EntryHook::Hook<MayMountFn*>(REL::RelocationID(37761, 38706).address(), se ? CHECK_START_SE : CHECK_START, &MayMount, originalMayMount, "Riding",  // +6D3720; SE +62F000
						"check whether an actor may get on a mount", LOST) &&
		            EntryHook::Hook<MountFlagFn*>(REL::RelocationID(36894, 37918).address(), FLAG_START, &MountFlag, originalMountFlag, "Riding",  // +6ACD20; SE +606AC0
						"working out of whether an actor is a mount", LOST);
	}

	bool Takes(RE::Actor* a_mount) { return installed && Flies(a_mount) && NpcSync::OthersCopy(a_mount); }

	bool Carries(const RE::Actor* a_mount)
	{
		return DragonSeatRules::Carries(a_mount->IsDead(), a_mount->IsDisabled() || a_mount->IsDeleted(), a_mount->Is3DLoaded());
	}

	void Pair(RE::Actor* a_rider, RE::Actor* a_mount)
	{
		auto&      one = kept[a_mount->GetFormID()];
		const auto rider = a_rider->GetHandle();
		const bool same = one.said && one.rider == rider;
		one = { .mount = a_mount->GetHandle(), .rider = rider, .said = true };
		if (!same) {
			Publish();
		}
		SetFlag(a_mount);
	}

	bool InAir(const RE::Actor* a_mount)
	{
		const auto state = Flies(a_mount) ? a_mount->AsActorState() : nullptr;
		return state && state->GetFlyState() != RE::FLY_STATE::kNone;
	}

	No WhyNot(RE::Actor* a_rider, RE::Actor* a_mount, bool a_air) { return DragonSeatRules::WhyNot(See(a_rider, a_mount), a_air); }

	No Direct(RE::Actor* a_rider, RE::Actor* a_mount, bool a_air)
	{
		if (const auto no = DragonSeatRules::WhyNotAtCheck(See(a_rider, a_mount), a_air); no != No::kNone) {
			return no;
		}
		using func_t = void(RE::Actor*, RE::Actor*, bool);
		static REL::Relocation<func_t*> func{ REL::RelocationID(37759, 38704) };  // +6D34A0; SE +62EDA0
		++direct;
		func(a_rider, a_mount, false);  // true would only finish a link that is there
		return No::kNone;
	}

	void Free(RE::Actor* a_rider, RE::Actor* a_mount)
	{
		using func_t = void(RE::Actor*, bool);
		static REL::Relocation<func_t*> func{ REL::RelocationID(36464, 37462) };  // +686420; SE +5E1CD0
		for (const auto actor : { a_rider, a_mount }) {
			if (GettingOn(actor)) {
				func(actor, false);
			}
		}
		++freed;
	}

	void Frame()
	{
		if (!installed) {
			return;
		}
		if (const auto now = std::chrono::steady_clock::now(); now >= lookNext) {
			lookNext = now + LOOK_EVERY;
			LookAnew();
		}
		Publish();
		for (auto it = kept.begin(); it != kept.end();) {
			auto&      one = it->second;
			const auto mount = one.mount.get();
			if (!mount || mount->GetFormID() != it->first) {
				it = kept.erase(it);
				continue;
			}
			const bool said = std::exchange(one.said, false);
			const auto rider = one.rider.get();
			switch (DragonSeatRules::FlagOf(said, Linked(mount.get()) || Linked(rider.get()), mount->IsAMount())) {
			case Flag::kSet:
				SetFlag(mount.get());
				break;
			case Flag::kAnew:
				WorkOut(mount.get());
				it = kept.erase(it);
				continue;
			case Flag::kLeave:
				break;
			}
			++it;
		}
	}

	void BeforeSave()
	{
		for (const auto& [id, one] : kept) {
			const auto mount = one.mount.get();
			if (mount && DragonSeatRules::FlagInSave(Linked(mount.get()) || Linked(one.rider.get().get())) == Flag::kAnew) {
				WorkOut(mount.get());
			}
		}
	}

	void Forget()
	{
		kept.clear();
		Publish();
		lookNext = {};
	}

	void AfterLoad()
	{
		if (installed) {
			LookAnew();
		}
	}

	std::string Describe()
	{
		return std::format("dragons hooked={} kept={} yes={} no={} lastNo={} flagsSet={} flagsAnew={} direct={} freed={}", installed ? 1 : 0, kept.size(), yes.load(), no.load(),
			DragonSeatRules::NoName(lastNo.load()), flagsSet, flagsAnew, direct, freed);
	}
}
