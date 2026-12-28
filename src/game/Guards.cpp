#include "game/Guards.h"

#include "FormIds.h"
#include "game/GuardRules.h"
#include "game/NpcSync.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"
#include "game/VtableHook.h"

#include <atomic>
#include <charconv>
#include <format>
#include <mutex>

namespace Guards
{
	namespace
	{
		using Protocol::Guard;
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;

		constexpr auto        LOOK_EVERY = 500ms;
		constexpr std::size_t MAX_CALLS = 256;  // a tick's: past it a script does nothing else

		struct Call
		{
			Guard         guard = Guard::kGhost;
			std::uint32_t id = 0;
			bool          on = false;
		};
		std::atomic<bool> active{ false };
		std::mutex        callLock;
		std::vector<Call> calls;  // under callLock

		GuardRules::Words words;
		Clock::time_point nextLook{};
		struct Counts
		{
			std::uint64_t said = 0, heard = 0, made = 0, notOurs = 0, stands = 0;
		};
		Counts counts;

		constexpr std::string_view NAMES[]{ "ghost", "invulnerable", "essential" };
		static_assert(std::size(NAMES) == Protocol::GUARDS);
		std::uint32_t     ourId = 0;
		std::string_view WordFor(Guard a_guard) { return NAMES[static_cast<std::size_t>(a_guard)]; }

		// The base record the engine reads an NPC's protection from (+673F30): the one its extra data names, else its own.
		RE::TESActorBase* BaseOf(RE::Actor* a_actor)
		{
			const auto leveled = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			return leveled && leveled->originalBase ? leveled->originalBase : a_actor->GetActorBase();
		}

		using Flag = RE::ACTOR_BASE_DATA::Flag;
		bool Has(RE::Actor* a_actor, Guard a_guard)
		{
			if (a_guard == Guard::kGhost) {
				return a_actor->IsGhost();
			}
			const auto base = BaseOf(a_actor);
			return base && base->actorData.actorBaseFlags.all(a_guard == Guard::kEssential ? Flag::kEssential : Flag::kInvulnerable);
		}

		// As the scripts' own calls do it: SetGhost's function, and the base record's flag with the change marked for the save
		// (+1DD2C0, as ActorBase.SetEssential +A3E0B0 calls it, SE +98C1A0). The hooks do not see it, so it is not said again.
		void Set(RE::Actor* a_actor, Guard a_guard, bool a_on)
		{
			if (a_guard == Guard::kGhost) {
				using SetGhostFn = void(RE::Actor*, bool);
				static REL::Relocation<SetGhostFn*> setGhost{ REL::RelocationID(36287, 37276) };  // +675770; SE +5D25E0
				setGhost(a_actor, a_on);
				return;
			}
			if (const auto base = BaseOf(a_actor)) {
				auto&      flags = base->actorData.actorBaseFlags;
				const auto flag = a_guard == Guard::kEssential ? Flag::kEssential : Flag::kInvulnerable;
				if (a_on) {
					flags.set(flag);
				} else {
					flags.reset(flag);
				}
				base->AddChange(RE::TESNPC::ChangeFlags::kBaseData);
			}
		}

		bool OfSharedQuest(RE::Actor* a_actor)
		{
			std::vector<RE::TESQuest*> quests;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ held->lock };
				for (const auto* instance : held->aliases) {
					if (instance && instance->quest) {
						quests.push_back(instance->quest);
					}
				}
			}
			return std::ranges::any_of(quests, [](const RE::TESQuest* a_quest) { return QuestFlags::Runs(*a_quest) && QuestSync::SharesQuest(a_quest->GetFormID()); });
		}

		GuardRules::Here Read(RE::Actor* a_actor, Guard a_guard)
		{
			return { .shown = a_actor->Is3DLoaded(), .ofQuest = OfSharedQuest(a_actor), .dead = a_actor->IsDead(), .on = Has(a_actor, a_guard) };
		}

		// Whom a call was about, near our player or not: the one made a ghost, or, for a base record's flag, those of that record
		// a shared quest under way holds. Rare enough to ask every such quest.
		std::vector<RE::NiPointer<RE::Actor>> Meant(const Call& a_call)
		{
			std::vector<RE::NiPointer<RE::Actor>> out;
			if (a_call.guard == Guard::kGhost) {
				if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_call.id)) {
					out.emplace_back(actor);
				}
				return out;
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return out;
			}
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (!quest || !QuestFlags::Runs(*quest) || !QuestSync::SharesQuest(quest->GetFormID())) {
					continue;
				}
				std::vector<std::uint32_t> ids;
				{
					RE::BSReadLockGuard l{ quest->aliasAccessLock };
					for (const auto alias : quest->aliases) {
						if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID) {
							ids.push_back(alias->aliasID);
						}
					}
				}
				for (const auto id : ids) {
					const auto ref = quest->GetAliasedRef(id).get();
					const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
					const auto base = actor && !actor->IsPlayerRef() ? BaseOf(actor) : nullptr;
					if (base && base->GetFormID() == a_call.id && std::ranges::none_of(out, [&](const auto& a_one) { return a_one.get() == actor; })) {
						out.emplace_back(actor);
					}
				}
			}
			return out;
		}

		// Every native of its shape has this vtable: the name tells. Slot 0x16 (+A103B0; SE +95E2C0), as NpcSync's.
		using DispatchFn = bool (*)(const RE::BSScript::NF_util::NativeFunctionBase*, RE::BSScript::Variable&, RE::BSScript::Internal::VirtualMachine&, RE::VMStackID,
			RE::BSScript::Variable&, const RE::BSScript::StackFrame&);
		constexpr std::size_t DISPATCH_INDEX = 0x16;
		DispatchFn            original = nullptr;
		bool ActorHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMStackID a_stack,
			RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			const auto actor = active && a_this->GetName() == "SetGhost" ? a_self.Unpack<RE::Actor*>() : nullptr;
			const auto id = actor ? actor->GetFormID() : 0;
			const bool did = original(a_this, a_self, a_vm, a_stack, a_result, a_frame);
			if (id != 0) {
				Called(Guard::kGhost, id, actor->IsGhost());
			}
			return did;
		}
	}

	bool Install()
	{
		return VtableHook::Slot<DispatchFn>(REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSScript__NativeFunction1_Actor_void_bool_[0] }.address(), DISPATCH_INDEX, &ActorHook, original,
			"Guards", "scripts' SetGhost");
	}

	void Called(Guard a_guard, std::uint32_t a_id, bool a_on)
	{
		if (!active) {
			return;
		}
		std::scoped_lock l{ callLock };
		if (calls.size() < MAX_CALLS) {
			calls.push_back({ a_guard, a_id, a_on });
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
	}

	void Clear()
	{
		active = false;
		words.Clear();
		std::scoped_lock l{ callLock };
		calls.clear();
	}

	void ForgetWorld()
	{
		words.NewWorld(false);
		std::scoped_lock l{ callLock };
		calls.clear();
	}

	void ResetSent()
	{
		words.NewWorld(true);
	}

	void HostReset()
	{
		words.Reset();
		// What scripts did here before the reset was heard belongs to the stages that are gone; the new world's are made after it.
		std::scoped_lock l{ callLock };
		calls.clear();
	}

	void NextLife(const Protocol::NpcKey& a_key)
	{
		words.Gone(a_key);
	}

	void Heard(const Protocol::NpcGuard& a_msg)
	{
		if (QuestSync::AwaitsReset()) {
			return;  // the host's own game, whose reset is not back yet: a word of the world before
		}
		++counts.heard;
		words.Heard({ a_msg.key, a_msg.guard }, a_msg.on);
	}

	void Frame(const SendFn& a_send)
	{
		if (QuestSync::ResetDue()) {
			return;  // the host's new world is not said yet: the server would forget our words with the old world's
		}
		std::vector<Call> now;
		{
			std::scoped_lock l{ callLock };
			now.swap(calls);
		}
		const auto time = Clock::now();
		// Not before the reset is back: until then the server's words are of the world before.
		const auto owed = time >= nextLook && !QuestSync::AwaitsReset() ? words.Owed() : std::vector<GuardRules::Of>{};
		const bool look = time >= nextLook && (words.Size() != 0 || !owed.empty());
		const auto waiting = look ? words.Waiting() : std::vector<GuardRules::Of>{};
		if (look) {
			nextLook = time + LOOK_EVERY;
		}
		if (now.empty() && waiting.empty() && owed.empty()) {
			return;
		}
		for (const auto& call : now) {
			for (const auto& actor : Meant(call)) {
				const auto id = actor->GetFormID();
				const auto key = NpcSync::KeyOf(actor.get()).value_or(Protocol::NpcKey{ id, 0 });
				if (FormIds::IsRuntime(id) || key.IsSpawn() || !GuardRules::Tells(Read(actor.get(), call.guard))) {
					++counts.notOurs;
					continue;
				}
				if (words.Ours({ key, call.guard }, call.on)) {
					++counts.said;
					logs::info("Guards: a script here has {:08X} {} {}: told to the others", key.id, call.on ? "made" : "no longer", WordFor(call.guard));
					a_send(Protocol::Encode(Protocol::NpcGuard{ .key = key, .guard = call.guard, .on = call.on }), true);
				}
			}
		}
		for (const auto& of : owed) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(of.first.id);
			if (!actor) {
				continue;  // not in this world yet
			}
			if (const auto on = words.Stands(of, Read(actor, of.second))) {
				++counts.stands;
				logs::info("Guards: {:08X} is {} {} in the world we loaded: told to the others", of.first.id, *on ? "still" : "no longer", WordFor(of.second));
				a_send(Protocol::Encode(Protocol::NpcGuard{ .player = ourId, .key = of.first, .guard = of.second, .on = *on }), true);
			}
		}
		if (waiting.empty()) {
			return;
		}
		const auto shown = NpcSync::ShownActors();
		for (const auto& of : waiting) {
			const auto it = std::ranges::find_if(shown, [&](const auto& a_one) { return a_one.first == of.first; });
			if (it == shown.end()) {
				continue;
			}
			if (const auto on = words.Make(of, Read(it->second.get(), of.second))) {
				Set(it->second.get(), of.second, *on);
				++counts.made;
				logs::info("Guards: {:08X} is {} {} here, as a script in a friend's game made it", of.first.id, *on ? "now" : "no longer", WordFor(of.second));
			}
		}
	}

	std::string Command(std::string_view a_args)
	{
		std::uint32_t id = 0;
		if (const auto end = a_args.data() + a_args.size(); std::from_chars(a_args.data(), end, id, 16).ec == std::errc{} && id != 0) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor) {
				return "error: no such actor";
			}
			return std::format("ghost={} invulnerable={} essential={} ofQuest={}", Has(actor, Guard::kGhost) ? 1 : 0, Has(actor, Guard::kInvulnerable) ? 1 : 0,
				Has(actor, Guard::kEssential) ? 1 : 0, OfSharedQuest(actor) ? 1 : 0);
		}
		return std::format("said={} heard={} made={} notOurs={} words={} waiting={} stands={} owed={}", counts.said, counts.heard, counts.made, counts.notOurs, words.Size(), words.Waiting().size(),
			counts.stands, words.Owed().size());
	}
}
