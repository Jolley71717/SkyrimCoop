#include "game/DragonSeat.h"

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
		using DragonSeatRules::No;
		using MayMountFn = bool(RE::Actor*, RE::Actor*);  // rider, mount

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 5 };

		constexpr std::array<std::uint8_t, 21> CHECK_START{ 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9 };
		constexpr std::array<std::uint8_t, 21> CHECK_START_SE{ 0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x0F, 0x29, 0x74, 0x24, 0x20, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9 };

		constexpr RE::FormID       KEYWORD = 0x01BD7D;  // DLC2DragonMountKeyword
		constexpr std::string_view PLUGIN = "Dragonborn.esm";

		MayMountFn* originalMayMount = nullptr;
		bool        installed = false;

		std::atomic<const RE::BGSKeyword*> keyword{ nullptr };

		// Who is to be on what, for the hooks: looked at under the lock, which is never held into the engine.
		struct Two
		{
			RE::FormID rider = 0;
			RE::FormID mount = 0;
		};
		std::mutex        pairsLock;
		std::vector<Two>  pairs;
		std::atomic<bool> anyPairs{ false };
		std::vector<RE::FormID> marked;  // the dragons that have the keyword for the engine, under the same lock
		std::atomic<bool>       anyMarked{ false };

		// The dragons whose keyword we answer for, and so their flag. Main thread.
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
		std::uint64_t              flagsOn = 0, flagsOff = 0, direct = 0, freed = 0;

		bool Paired(RE::FormID a_rider, RE::FormID a_mount)
		{
			if (!anyPairs.load(std::memory_order_acquire)) {
				return false;
			}
			std::scoped_lock l{ pairsLock };
			return std::ranges::any_of(pairs, [&](const Two& a_two) { return a_two.rider == a_rider && a_two.mount == a_mount; });
		}

		bool Linked(const RE::Actor* a_actor) { return a_actor && a_actor->extraList.HasType(RE::ExtraDataType::kInteraction); }
		bool Linked(const Kept& a_one) { return Linked(a_one.mount.get().get()) || Linked(a_one.rider.get().get()); }

		// a_saving: a save is about to be written, which a friend's word alone marks no dragon in.
		void Publish(bool a_saving = false)
		{
			std::vector<Two>        now;
			std::vector<RE::FormID> marks;
			for (const auto& [id, one] : kept) {
				if (const auto rider = one.said ? one.rider.get() : nullptr) {
					now.push_back({ rider->GetFormID(), id });
				}
				if (DragonSeatRules::HasKeyword(one.said, Linked(one), a_saving)) {
					marks.push_back(id);
				}
			}
			std::scoped_lock l{ pairsLock };
			pairs = std::move(now);
			marked = std::move(marks);
			anyPairs.store(!pairs.empty(), std::memory_order_release);
			anyMarked.store(!marked.empty(), std::memory_order_release);
		}

		// An actor's own answer whether it has a keyword (+671BF0, ID 37183; SE +5CEB60, ID 36204): what the dragon's getting on and
		// off (their idles' parent) and the working out of its flag ask. On any thread, and often: the keyword is looked at first.
		struct KeywordHook
		{
			static bool Thunk(const RE::Character* a_this, const RE::BGSKeyword* a_keyword)
			{
				if (Original(a_this, a_keyword)) {
					return true;
				}
				if (!a_keyword || a_keyword != keyword.load(std::memory_order_relaxed)) {
					return false;
				}
				return Marked(a_this->GetFormID());
			}
			static inline REL::Relocation<decltype(Thunk)> Original;
		};

		bool GettingOn(const RE::Actor* a_actor) { return a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount); }

		// Whether a knock waits for it: it only reads.
		bool KnockWaits(RE::Actor* a_actor)
		{
			using func_t = bool(RE::Actor*);
			static REL::Relocation<func_t*> func{ REL::RelocationID(36328, 37318) };  // +677C40; SE +5D49C0
			return func(a_actor);
		}

		// The engine works out whether it is a mount, from its keyword (so after Publish) or its being a horse.
		void WorkOut(RE::Actor* a_mount)
		{
			using func_t = void(RE::Actor*);
			static REL::Relocation<func_t*> func{ REL::RelocationID(36894, 37918) };  // +6ACD20; SE +606AC0
			const bool was = a_mount->IsAMount();
			func(a_mount);
			if (a_mount->IsAMount() != was) {
				++(was ? flagsOff : flagsOn);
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
			if (a_rider && a_mount && DragonSeatRules::KeepsOff(a_rider->IsPlayerRef(), Marked(a_mount->GetFormID()))) {
				return false;  // asked for the prompt too
			}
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
						"check whether an actor may get on a mount", LOST);
		const auto data = RE::TESDataHandler::GetSingleton();
		keyword = data ? data->LookupForm<RE::BGSKeyword>(KEYWORD, PLUGIN) : nullptr;
		if (installed && keyword.load()) {
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
			KeywordHook::Original = vtable.write_vfunc(0x48, KeywordHook::Thunk);
		}
	}

	bool Takes(RE::Actor* a_mount) { return installed && keyword.load() && Flies(a_mount) && NpcSync::OthersCopy(a_mount); }

	bool Marked(RE::FormID a_mount)
	{
		if (!anyMarked.load(std::memory_order_acquire)) {
			return false;
		}
		std::scoped_lock l{ pairsLock };
		return std::ranges::find(marked, a_mount) != marked.end();
	}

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
		const bool flagged = a_mount->IsAMount();
		if (!same || !flagged) {
			Publish();
		}
		if (!flagged) {
			WorkOut(a_mount);
		}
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

	void Frame(bool a_session)
	{
		if (!installed) {
			return;
		}
		if (const auto now = std::chrono::steady_clock::now(); a_session && now >= lookNext) {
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
			const bool has = DragonSeatRules::HasKeyword(std::exchange(one.said, false), Linked(one));
			if (has != mount->IsAMount()) {
				WorkOut(mount.get());
			}
			it = has ? std::next(it) : kept.erase(it);
		}
	}

	void BeforeSave()
	{
		if (kept.empty()) {
			return;
		}
		Publish(true);
		for (const auto& [id, one] : kept) {
			const auto mount = one.mount.get();
			if (mount && mount->GetFormID() == id && mount->IsAMount() && !Linked(one)) {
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
		return std::format("dragons hooked={} kept={} yes={} no={} lastNo={} flagsOn={} flagsOff={} direct={} freed={}", installed ? 1 : 0, kept.size(), yes.load(), no.load(),
			DragonSeatRules::NoName(lastNo.load()), flagsOn, flagsOff, direct, freed);
	}
}
