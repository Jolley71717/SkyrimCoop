#include "game/Fights.h"

#include "DevLine.h"
#include "game/FightRules.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/StandInPeace.h"
#include "game/VtableHook.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <format>
#include <mutex>
#include <set>
#include <vector>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Fights
{
	namespace
	{
		using Clock = FightRules::Clock;
		using State = RE::ACTOR_COMBAT_STATE;

		std::atomic<bool> active{ false };
		std::atomic<bool> waits{ false };  // somebody is still to be told: also with no session
		std::uint32_t     ourId = 0;

		std::mutex       lock;  // the book, asked by the engine's threads; never held as the scripts are told
		FightRules::Book book;

		std::atomic<std::uint64_t> asPlayer{ 0 };
		std::atomic<std::uint64_t> held{ 0 };
		std::atomic<std::uint64_t> told{ 0 };
		std::atomic<std::uint64_t> puton{ 0 };
		std::atomic<RE::FormID>    last{ 0 };
		std::atomic<RE::FormID>    lastTarget{ 0 };
		std::atomic<RE::FormID>    lastAsPlayer{ 0 };

		// With the lock held, after each change of who waits.
		void Note()
		{
			waits.store(book.Count() != 0, std::memory_order_relaxed);
		}

		// ---- what a script listens to ----

		void Note(FightRules::Listens& a_listens, const RE::BSTSmartPointer<RE::BSScript::IFunction>& a_function)
		{
			if (!a_function) {
				return;
			}
			const auto& name = a_function->GetName();
			a_listens |= { .fight = name == "OnCombatStateChanged", .hit = name == "OnHit", .update = name == "OnUpdate" };
		}

		// Up to the engine's own type, which has every event with nothing in it.
		FightRules::Listens ListensOf(const RE::BSScript::ObjectTypeInfo* a_type)
		{
			FightRules::Listens out;
			for (auto type = a_type; type && _stricmp(type->GetName(), "ReferenceAlias") != 0; type = type->GetParent()) {
				if (!type->IsLinkedValid()) {
					break;
				}
				const auto functions = type->GetMemberFuncIter();
				for (std::uint32_t i = 0; i < type->GetNumMemberFuncs(); ++i) {
					Note(out, functions[i].func);
				}
				const auto states = type->GetNamedStateIter();
				for (std::uint32_t i = 0; i < type->GetNumNamedStates(); ++i) {
					const auto inState = states[i].GetFuncIter();
					for (std::uint32_t j = 0; j < states[i].GetNumFuncs(); ++j) {
						Note(out, inState[j].func);
					}
				}
			}
			return out;
		}

		// Whether an alias has a script that leads its NPC through a fight. a_names given: and that script itself moves that actor
		// about (one of its variables holds it).
		bool ScriptLeads(const RE::BGSBaseAlias* a_alias, const RE::Actor* a_names = nullptr)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = handles && a_alias ? handles->GetHandleForObject(a_alias->GetVMTypeID(), a_alias) : 0;
			if (!handles || handle == handles->EmptyHandle()) {
				return false;
			}
			const auto          named = a_names ? handles->GetHandleForObject(a_names->GetFormType(), a_names) : 0;
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return false;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				const auto type = object ? object->GetTypeInfo() : nullptr;
				if (!type || !FightRules::Leads(ListensOf(type))) {
					continue;
				}
				if (!a_names) {
					return true;
				}
				for (std::uint32_t i = 0; object->IsInitialized() && i < type->GetTotalNumVariables(); ++i) {
					const auto& variable = object->variables[i];
					if (const auto value = variable.IsObject() ? variable.GetObject() : nullptr; value && value->GetHandle() == named) {
						return true;
					}
				}
			}
			return false;
		}

		struct Part
		{
			const RE::BGSBaseAlias* alias = nullptr;
			RE::TESQuest*           quest = nullptr;
		};
		std::vector<Part> PartsOf(RE::Actor* a_actor)
		{
			std::vector<Part> parts;
			if (const auto list = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard reading{ list->lock };
				for (const auto* instance : list->aliases) {
					if (instance && instance->alias) {
						parts.push_back({ instance->alias, instance->quest });
					}
				}
			}
			return parts;
		}

		// The quest whose script leads a_actor through its fights (0: none does).
		RE::FormID LedBy(RE::Actor* a_actor)
		{
			for (const auto& part : PartsOf(a_actor)) {
				if (ScriptLeads(part.alias)) {
					return part.quest ? part.quest->GetFormID() : 0;
				}
			}
			return 0;
		}

		// ... or whose script, leading somebody else, moves a_actor about as well: the other body of a boss of two, a dragon he calls.
		RE::FormID MovedBy(RE::Actor* a_actor)
		{
			const auto parts = PartsOf(a_actor);
			for (const auto& part : parts) {
				if (ScriptLeads(part.alias)) {
					return part.quest ? part.quest->GetFormID() : 0;
				}
			}
			std::set<RE::TESQuest*> quests;
			for (const auto& part : parts) {
				if (!part.quest || !quests.insert(part.quest).second) {
					continue;
				}
				std::vector<const RE::BGSBaseAlias*> aliases;
				{
					RE::BSReadLockGuard reading{ part.quest->aliasAccessLock };
					aliases.assign(part.quest->aliases.begin(), part.quest->aliases.end());
				}
				if (std::ranges::any_of(aliases, [&](const RE::BGSBaseAlias* a_alias) { return ScriptLeads(a_alias, a_actor); })) {
					return part.quest->GetFormID();
				}
			}
			return 0;
		}

		struct Lead
		{
			RE::BGSRefAlias* alias = nullptr;
			RE::TESQuest*    quest = nullptr;
		};
		// The alias whose script leads a boss a_actor is the other body of (FightRules::OtherBody).
		Lead OtherBodyOf(RE::Actor* a_actor)
		{
			const auto              cell = a_actor->GetParentCell();
			std::set<RE::TESQuest*> quests;
			for (const auto& part : PartsOf(a_actor)) {
				if (!part.quest || !cell || !quests.insert(part.quest).second) {
					continue;
				}
				std::vector<RE::BGSBaseAlias*> aliases;
				{
					RE::BSReadLockGuard reading{ part.quest->aliasAccessLock };
					aliases.assign(part.quest->aliases.begin(), part.quest->aliases.end());
				}
				for (const auto one : aliases) {
					if (!one || !ScriptLeads(one, a_actor)) {
						continue;
					}
					const auto alias = one->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID ? static_cast<RE::BGSRefAlias*>(one) : nullptr;
					const auto stands = alias ? alias->GetActorReference() : nullptr;
					if (stands && FightRules::OtherBody(stands == a_actor, _stricmp(stands->GetDisplayFullName(), a_actor->GetDisplayFullName()) == 0,
									  stands->GetRace() == a_actor->GetRace(), stands->GetParentCell() == cell)) {
						return { alias, part.quest };
					}
				}
			}
			return {};
		}

		bool InFight(RE::FormID a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			return actor && !actor->IsDead() && actor->IsInCombat();
		}

		// Whether a script's word to a_id's body takes: StartDeferredKill writes into the actor's process of the nearer levels alone, and
		// is lost with no word where there is none (+6CC910; its end is +6CC950, ID 38618).
		bool Stands(RE::FormID a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			const auto process = actor ? actor->GetActorRuntimeData().currentProcess : nullptr;
			return process && process->middleHigh && actor->Is3DLoaded();
		}

		// ---- the engine's word of a fight, to the scripts ----
		//
		// The script machine's sink of TESCombatEvent (+9DB950; SE +925DF0, ID 53154) hands it to the scripts on the actor and on its
		// aliases. The engine sends one as an actor's combat controller starts (+5610F0, ID 33231), with its first target, and one as
		// it ends (+6C9B20, ID 38566); a change of target says nothing, so a fight begun on a stand-in was never one with the player.
		using CombatFn = RE::BSEventNotifyControl (*)(void*, const RE::TESCombatEvent*, RE::BSTEventSource<RE::TESCombatEvent>*);
		constexpr std::size_t COMBAT_SINK = 8;  // which of SkyrimVM's vtables: 1991678 (SE 16CDE98)
		CombatFn              originalCombat = nullptr;
		bool                  hooked = false;
		// Our first call of it says where the machine's sink and the source are, for the ones told later.
		std::atomic<void*>                                      sink{ nullptr };
		std::atomic<RE::BSTEventSource<RE::TESCombatEvent>*> source{ nullptr };

		// Whom the scripts are told a_actor fights, a_target its target as the engine has it.
		RE::NiPointer<RE::TESObjectREFR> TargetFor(RE::Actor* a_actor, const RE::NiPointer<RE::TESObjectREFR>& a_target, bool a_begins)
		{
			const auto id = a_target ? a_target->GetFormID() : 0;
			if (FightRules::TargetOf(a_begins, RemotePlayers::IsStandInId(id), StandInPeace::IsFoeId(a_actor->GetFormID()), NpcSync::OthersCopy(a_actor)) ==
				FightRules::Target::kPlayer) {
				lastAsPlayer.store(a_actor->GetFormID(), std::memory_order_relaxed);
				if (asPlayer.fetch_add(1) < 20) {
					logs::info("Fights: {:08X} begins on a friend ({:08X}): its scripts hear it fights the player", a_actor->GetFormID(), id);
				}
				return RE::NiPointer<RE::TESObjectREFR>{ RE::PlayerCharacter::GetSingleton() };
			}
			return a_target;
		}

		RE::BSEventNotifyControl CombatHook(void* a_this, const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>* a_source)
		{
			const bool session = active.load(std::memory_order_relaxed);
			const auto actor = a_event && (session || waits.load(std::memory_order_relaxed)) && a_event->actor ? a_event->actor->As<RE::Actor>() : nullptr;
			if (!actor || actor->IsPlayerRef() || RemotePlayers::IsStandInId(actor->GetFormID())) {
				return originalCombat(a_this, a_event, a_source);
			}
			const auto id = actor->GetFormID();
			if (!session && !Owed(id)) {
				return originalCombat(a_this, a_event, a_source);
			}
			const bool begins = a_event->newState.get() != State::kNone;
			const bool leads = LedBy(actor) != 0;
			if (leads) {
				sink.store(a_this, std::memory_order_relaxed);
				source.store(a_source, std::memory_order_relaxed);
				std::scoped_lock l{ lock };
				const auto what = book.Heard(id, begins, leads, NpcSync::OthersCopy(actor), Clock::now());
				Note();
				if (what == FightRules::Do::kHold) {
					if (begins) {
						held.fetch_add(1, std::memory_order_relaxed);
						last.store(id, std::memory_order_relaxed);
					}
					return RE::BSEventNotifyControl::kContinue;
				}
			} else if (const auto other = begins ? OtherBodyOf(actor) : Lead{}; other.quest) {
				sink.store(a_this, std::memory_order_relaxed);
				source.store(a_source, std::memory_order_relaxed);
				std::scoped_lock l{ lock };
				book.BodyFights(id, other.quest->GetFormID());
			}
			RE::TESCombatEvent event{ *a_event };
			event.targetActor = TargetFor(actor, a_event->targetActor, begins);
			lastTarget.store(event.targetActor ? event.targetActor->GetFormID() : 0, std::memory_order_relaxed);
			return originalCombat(a_this, &event, a_source);
		}

		void Tell(RE::FormID a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			auto       to = sink.load(std::memory_order_relaxed);
			auto       from = source.load(std::memory_order_relaxed);
			if (!to) {  // after a load no fight may have been heard yet
				to = static_cast<RE::BSTEventSink<RE::TESCombatEvent>*>(RE::SkyrimVM::GetSingleton());
				from = RE::ScriptEventSourceHolder::GetSingleton()->GetEventSource<RE::TESCombatEvent>();
			}
			if (!actor || !to || !originalCombat) {
				return;
			}
			if (const auto quest = LedBy(actor)) {
				std::scoped_lock l{ lock };
				book.Leads(a_id, quest);
			}
			RE::TESCombatEvent event;
			event.actor.reset(actor);
			event.targetActor = TargetFor(actor, RE::NiPointer<RE::TESObjectREFR>{ actor->GetActorRuntimeData().currentCombatTarget.get().get() }, true);
			event.newState = State::kCombat;
			told.fetch_add(1, std::memory_order_relaxed);
			lastTarget.store(event.targetActor ? event.targetActor->GetFormID() : 0, std::memory_order_relaxed);
			logs::info("Fights: {:08X} is this game's: its script hears of the fight, with {:08X}", a_id, lastTarget.load(std::memory_order_relaxed));
			originalCombat(to, &event, from);
		}

		// The script's alias onto the body that fights, as the script itself does it (the native of ForceRefTo, +A1B6A0, calls the same:
		// +3D4FA0, ID 25052; SE +375050, ID 24523), and the word of the fight. The script's next jump then takes the health over from it.
		void PutOn(RE::FormID a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			const auto other = actor ? OtherBodyOf(actor) : Lead{};
			if (!other.alias) {
				return;
			}
			logs::info("Fights: {:08X} is the body its boss fights in, and ours: the script that leads him is put on it", a_id);
			other.alias->ForceRefTo(actor);
			puton.fetch_add(1, std::memory_order_relaxed);
			Tell(a_id);
		}

		// a_alone: no other game is left to lead anybody.
		void TellDue(bool a_alone)
		{
			const auto whose = [&](RE::FormID a_id) {
				const auto actor = a_alone ? nullptr : RE::TESForm::LookupByID<RE::Actor>(a_id);
				const auto key = actor ? NpcSync::KeyOf(actor) : std::nullopt;
				const auto runner = key ? NpcSync::RunnerOf(*key) : 0;
				return a_alone || (runner != 0 && runner == ourId) ? FightRules::Whose::kUs : runner != 0 ? FightRules::Whose::kOther : FightRules::Whose::kNobody;
			};
			const auto              now = Clock::now();
			std::vector<RE::FormID> due;
			{
				std::scoped_lock l{ lock };
				if (book.Count() != 0) {
					due = book.Due(whose, InFight, Stands, now);
					Note();
				}
			}
			for (const auto id : due) {
				Tell(id);
			}
			// After those: a script that began by its own body's fight is told of no other.
			{
				std::scoped_lock l{ lock };
				if (book.Bodies() == 0) {
					return;
				}
				due = book.DueBodies(whose, InFight, now, a_alone ? Clock::duration::zero() : Clock::duration{ FightRules::BODY_FOR });
			}
			for (const auto id : due) {
				PutOn(id);
			}
		}
	}

	void Install()
	{
		hooked = VtableHook::Slot<CombatFn>(RE::VTABLE_SkyrimVM[COMBAT_SINK].address(), 1, &CombatHook, originalCombat, "Fights", "script machine's word of a fight");
		if (!hooked) {
			logs::warn("Fights: a fight begun on a friend is none with the player for its scripts, and a boss's script runs in every game");
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		active.store(hooked, std::memory_order_relaxed);
	}

	void Frame()
	{
		if (active.load(std::memory_order_relaxed)) {
			TellDue(false);
		}
	}

	void Clear()
	{
		if (active.exchange(false)) {
			TellDue(true);
		}
		std::scoped_lock l{ lock };
		book.Left();
		if (book.Count() != 0) {
			logs::info("Fights: {} boss(es) far from here are told of their fight as they come", book.Count());
		}
	}

	void Alone()
	{
		if (active.load(std::memory_order_relaxed) || !hooked || !waits.load(std::memory_order_relaxed) || !LocalPlayer::InWorld()) {
			return;
		}
		TellDue(true);
		std::scoped_lock l{ lock };
		book.Left();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		const auto who = [] {
			std::scoped_lock l{ lock };
			return book.Waiting();
		}();
		if (!who.empty() && (!a_intf->OpenRecord(COSAVE_FIGHTS, COSAVE_FIGHTS_VERSION) ||
								!a_intf->WriteRecordData(who.data(), static_cast<std::uint32_t>(who.size() * sizeof(std::uint32_t))))) {
			logs::warn("Co-save: could not write which boss is still to be told of his fight");
			GameThread::SaveFailed();
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t    MOST = 64;
		std::vector<std::uint32_t> who;
		if (a_version == COSAVE_FIGHTS_VERSION && a_length % sizeof(std::uint32_t) == 0 && a_length <= MOST * sizeof(std::uint32_t)) {
			who.resize(a_length / sizeof(std::uint32_t));
			if (a_intf->ReadRecordData(who.data(), a_length) != a_length) {
				who.clear();
			}
		}
		if (who.empty()) {
			logs::warn("Co-save: which boss was still to be told of his fight can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::scoped_lock l{ lock };
		for (const auto saved : who) {
			RE::FormID id = 0;
			if (a_intf->ResolveFormID(saved, id) && id != 0) {
				book.Loaded(id, Clock::now());
				logs::info("Co-save: {:08X} was still to be told of his fight", id);
			}
		}
		Note();
	}

	void ForgetWorld()
	{
		std::scoped_lock l{ lock };
		book.Clear();
		Note();
	}

	bool Led(RE::Actor* a_actor)
	{
		return hooked && a_actor && MovedBy(a_actor) != 0;
	}

	bool LeadsHere(RE::Actor* a_actor)
	{
		if (!active.load(std::memory_order_relaxed) || !a_actor) {
			return false;
		}
		{
			std::scoped_lock l{ lock };
			if (!book.LeadsAny()) {
				return false;
			}
		}
		const auto       quest = MovedBy(a_actor);
		std::scoped_lock l{ lock };
		return book.LeadsNow(quest, InFight);
	}

	bool Owed(RE::FormID a_id)
	{
		std::scoped_lock l{ lock };
		return book.Owed(a_id);
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty()) {
			std::uint32_t id = 0;
			const auto    end = words[0].data() + words[0].size();
			const auto    read = std::from_chars(words[0].data(), end, id, 16);
			const auto    actor = read.ec == std::errc{} && read.ptr == end ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
			if (!actor) {
				return "error: usage: fights [<form id of an actor>]";
			}
			const auto       leads = MovedBy(actor);
			std::scoped_lock l{ lock };
			return std::format("id={:08X} led={:08X} copy={} waits={} heard={} combat={}", id, leads, NpcSync::OthersCopy(actor) ? 1 : 0, book.Owed(id) ? 1 : 0,
				book.Told(id) ? 1 : 0, actor->IsInCombat() ? 1 : 0);
		}
		std::scoped_lock l{ lock };
		return std::format("active={} hooked={} asPlayer={} lastAsPlayer={:08X} held={} told={} puton={} waiting={} last={:08X} lastTarget={:08X}", active.load() ? 1 : 0, hooked ? 1 : 0, asPlayer.load(), lastAsPlayer.load(), held.load(),
			told.load(), puton.load(), book.Count(), last.load(), lastTarget.load());
	}
}
