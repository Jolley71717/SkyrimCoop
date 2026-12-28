#include "game/HitWord.h"

#include "game/HitWordRules.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"

#include <atomic>
#include <format>
#include <mutex>

namespace HitWord
{
	namespace
	{
		using Clock = HitWordRules::Clock;

		std::atomic<bool>  active{ false };
		std::mutex         lock;  // the book; never held as the scripts are told
		HitWordRules::Book book;

		std::atomic<std::uint64_t> landed{ 0 };
		std::atomic<std::uint64_t> reported{ 0 };
		std::atomic<std::uint64_t> told{ 0 };

		// The engine's reports, on the thread that made the hit. Ours go to the script machine alone, so none of them comes by here.
		struct HitSink final : RE::BSTEventSink<RE::TESHitEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				const auto target = a_event && active.load(std::memory_order_relaxed) ? a_event->target.get() : nullptr;
				const auto cause = target ? a_event->cause.get() : nullptr;
				if (!cause || !target->IsActor() || !RemotePlayers::IsStandInId(cause->GetFormID())) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto source = a_event->source != 0 ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_event->source) : nullptr;
				const bool weapon = a_event->source == 0 || (source && !source->IsStaff());
				reported.fetch_add(weapon ? 1 : 0, std::memory_order_relaxed);
				std::scoped_lock l{ lock };
				book.Reported(target->GetFormID(), cause->GetFormID(), weapon, Clock::now());
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		HitSink hitSink;

		// What the stand-in strikes with: it holds what its friend holds.
		RE::FormID WeaponOf(RE::Actor* a_attacker)
		{
			for (const bool left : { false, true }) {
				const auto held = a_attacker->GetEquippedObject(left);
				const auto weapon = held ? held->As<RE::TESObjectWEAP>() : nullptr;
				if (weapon && !weapon->IsStaff()) {
					return weapon->GetFormID();
				}
			}
			return 0;
		}

		// As the engine makes the event of a weapon's hit (+6CA640; SE +626400): struck, attacker, weapon, no projectile even for an
		// arrow, and the four marks, of which a friend's word has all but whether it was blocked. Given to the script machine's own
		// sink of it alone (+9DCE00; SE +9271E0), which hands it to the scripts of the reference and of its aliases: whatever else
		// listens for hits would take it for one that lands here.
		void Give(RE::Actor* a_npc, RE::Actor* a_attacker, std::uint8_t a_flags)
		{
			const auto vm = RE::SkyrimVM::GetSingleton();
			if (!vm) {
				return;
			}
			using Flag = RE::TESHitEvent::Flag;
			RE::TESHitEvent event{ a_npc, a_attacker, (a_flags & Protocol::kHitSpell) != 0 ? 0 : WeaponOf(a_attacker), 0, Flag::kNone };
			const auto mark = [&](std::uint8_t a_ours, Flag a_theirs) {
				if ((a_flags & a_ours) != 0) {
					event.flags.set(a_theirs);
				}
			};
			mark(Protocol::kHitPower, Flag::kPowerAttack);
			mark(Protocol::kHitSneak, Flag::kSneakAttack);
			mark(Protocol::kHitBash, Flag::kBashAttack);
			told.fetch_add(1, std::memory_order_relaxed);
			static_cast<RE::BSTEventSink<RE::TESHitEvent>*>(vm)->ProcessEvent(&event, nullptr);
		}

		void Tell(const HitWordRules::Blow& a_blow)
		{
			const auto npc = RE::TESForm::LookupByID<RE::Actor>(a_blow.npc);
			const auto attacker = RemotePlayers::IsStandInId(a_blow.attacker) ? RE::TESForm::LookupByID<RE::Actor>(a_blow.attacker) : nullptr;
			if (!npc || !attacker || npc->IsDeleted() || !HitWordRules::StillTold(npc->IsDead(), NpcSync::OthersCopy(npc))) {
				return;
			}
			if (told.load(std::memory_order_relaxed) < 20) {
				logs::info("HitWord: a friend's blow on {:08X} that no swing here made: its scripts are told, struck by {:08X}", a_blow.npc, a_blow.attacker);
			}
			Give(npc, attacker, a_blow.flags);
		}
	}

	void Install()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&hitSink);
		}
	}

	void Started()
	{
		Clear();
		active.store(true, std::memory_order_relaxed);
	}

	void Landed(RE::Actor* a_npc, RE::Actor* a_attacker, std::uint8_t a_flags)
	{
		if (!active.load(std::memory_order_relaxed) || !a_npc || !a_attacker || !HitWordRules::IsBlow(a_flags, a_npc->IsGhost())) {
			return;
		}
		landed.fetch_add(1, std::memory_order_relaxed);
		std::scoped_lock l{ lock };
		book.Landed({ a_npc->GetFormID(), a_attacker->GetFormID(), a_flags }, Clock::now());
	}

	bool Kills(RE::Actor* a_npc, RE::Actor* a_attacker, std::uint8_t a_flags)
	{
		if (!active.load(std::memory_order_relaxed) || !a_npc || !a_attacker || !HitWordRules::ToldAsItKills(a_flags, a_npc->IsGhost())) {
			return false;
		}
		if (told.load(std::memory_order_relaxed) < 20) {
			logs::info("HitWord: a friend's blow kills {:08X}: its scripts are told before it dies, struck by {:08X}", a_npc->GetFormID(), a_attacker->GetFormID());
		}
		Give(a_npc, a_attacker, a_flags);
		return true;
	}

	void Frame()
	{
		std::vector<HitWordRules::Blow> due;
		{
			std::scoped_lock l{ lock };
			due = book.Due(Clock::now());
		}
		for (const auto& blow : due) {
			Tell(blow);
		}
	}

	void Clear()
	{
		active.store(false, std::memory_order_relaxed);
		std::scoped_lock l{ lock };
		book.Clear();
	}

	void ForgetWorld()
	{
		std::scoped_lock l{ lock };
		book.Clear();
	}

	std::string Command()
	{
		std::scoped_lock l{ lock };
		return std::format("active={} landed={} reported={} told={} waiting={}", active.load() ? 1 : 0, landed.load(), reported.load(), told.load(), book.Count());
	}
}
