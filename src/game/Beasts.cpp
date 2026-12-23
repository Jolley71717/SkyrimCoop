#include "game/Beasts.h"

#include "FormIds.h"
#include "game/BeastRules.h"
#include "game/MoveActions.h"
#include "game/NpcSync.h"
#include "game/QuestFlags.h"
#include "game/RemotePlayers.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <vector>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Beasts
{
	namespace
	{
		using Clock = BeastRules::Clock;
		using Key = Protocol::NpcKey;
		using namespace std::chrono_literals;

		constexpr auto        LOOK_EVERY = 250ms;
		constexpr std::size_t MAX_FORMS = 256;
		constexpr std::size_t MAX_LISTED = 16;

		std::uint32_t                          ourId = 0;
		bool                                   active = false;
		Clock::time_point                      nextLook{};
		bool                                   ourHover = false;  // as last said
		std::map<std::uint32_t, bool>          friendsHover;
		std::map<Key, bool>                    npcsHover;  // others' word
		std::map<Key, bool>                    saidHover;  // ours
		std::map<std::uint32_t, BeastRules::Hover> fixPlayer;
		std::map<Key, BeastRules::Hover>       fixNpc;

		struct Npc
		{
			BeastRules::Form form;
			RE::FormID       actor = 0;
			RE::FormID       base = 0;
			bool             hidden = false;  // its record is its own for a save just written
			bool             refused = false;  // its record is its own, its actor not yet: the engine refused the switch
			bool             held = false;    // at the last look
		};
		std::map<Key, Npc>           npcs;
		std::map<Key, std::uint32_t> words;  // the session's: the NPCs that are of another race
		std::map<std::string, bool>  raceTypes;  // scripts looked at: whether one has a Race among its properties
		// Quests under way: whether such a script is the quest's own, and whether an alias or a scene of it has one. A yes stays
		// (a quest's scripts are its record's); a no counts once the quest has run a while, its scripts surely bound.
		struct QuestLook
		{
			Clock::time_point since{};  // seen under way
			bool              own = false, ownKnown = false;
			bool              parts = false, partsKnown = false;
		};
		std::map<RE::FormID, QuestLook> questLooks;
		constexpr auto                  BOUND_BY = 5s;
		struct Counts
		{
			std::uint64_t said = 0, heard = 0, given = 0, refused = 0, noBody = 0, held = 0, hidden = 0, toggles = 0;
		};
		Counts counts;

		// The race of an NPC's record set as the actor's switch does it (+6AD970, ID 37925), the actor itself left as it is: its
		// parts and attacks with it, and the change marked for the save, or unmarked when it is the record's own again.
		void SetRecordRace(RE::TESNPC* a_npc, RE::TESRace* a_race)
		{
			using Fn = bool (*)(RE::TESNPC*, RE::TESRace*);
			static REL::Relocation<Fn> set{ REL::RelocationID(24165, 24669) };  // +3BE3C0; SE +35E7D0
			if (a_npc && a_race) {
				(void)set(a_npc, a_race);
			}
		}

		RE::TESNPC*  RecordOf(const Npc& a_npc) { return a_npc.base != 0 ? RE::TESForm::LookupByID<RE::TESNPC>(a_npc.base) : nullptr; }
		RE::TESRace* RaceOf(std::uint32_t a_id) { return a_id != 0 ? RE::TESForm::LookupByID<RE::TESRace>(a_id) : nullptr; }

		// Its record is its own again, its actor too when that can still be told (the engine switches no dead one's). False: the
		// engine refused the actor's for now (a paired animation), and it is still known as ours; the record is its own all the same.
		bool TakeBack(Npc& a_npc, bool a_actor)
		{
			if (a_npc.form.ours == 0) {
				return true;
			}
			const auto own = RaceOf(a_npc.form.was);
			if (const auto actor = a_actor ? RE::TESForm::LookupByID<RE::Actor>(a_npc.actor) : nullptr; own && actor && !actor->IsDeleted()) {
				if (a_npc.hidden || a_npc.refused) {
					SetRecordRace(RecordOf(a_npc), RaceOf(a_npc.form.ours));  // or the switch finds nothing to change, and its 3D stays
				}
				actor->SwitchRace(own, false);
				if (actor->GetRace() != own && !actor->IsDead()) {
					SetRecordRace(RecordOf(a_npc), own);
					a_npc.hidden = false;
					a_npc.refused = true;
					return false;
				}
			}
			SetRecordRace(RecordOf(a_npc), own);  // nothing when the switch did it
			a_npc.form = {};
			a_npc.hidden = a_npc.refused = false;
			return true;
		}

		// ---- whether a script of ours may change it ----

		constexpr std::size_t MAX_DEPTH = 16;

		bool HasRace(const RE::BSScript::ObjectTypeInfo* a_type)
		{
			if (!a_type || !a_type->GetName() || !a_type->IsLinkedValid()) {
				return false;
			}
			const auto [it, fresh] = raceTypes.try_emplace(a_type->GetName(), false);
			if (!fresh) {
				return it->second;
			}
			std::size_t depth = 0;
			for (const auto* link = a_type; link && depth < MAX_DEPTH; link = link->GetParent(), ++depth) {
				const auto properties = link->GetPropertyIter();
				for (std::uint32_t i = 0; properties && i < link->GetNumProperties(); ++i) {
					const auto& kind = properties[i].info.type;
					const auto  of = kind.IsObject() ? kind.GetTypeInfo() : nullptr;
					if (of && of->GetName() && _stricmp(of->GetName(), "Race") == 0) {
						return it->second = true;
					}
				}
			}
			return false;
		}

		RE::VMTypeID TypeOf(const RE::TESForm* a_form) { return static_cast<RE::VMTypeID>(a_form->GetFormType()); }

		// The scripts on a form or an alias, asked one by one until one says yes.
		template <class Ask>
		bool AnyScript(RE::VMTypeID a_type, const void* a_of, Ask a_ask)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = handles && a_of ? handles->GetHandleForObject(a_type, a_of) : 0;
			if (!handles || handle == handles->EmptyHandle()) {
				return false;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return false;
			}
			for (const auto& script : it->second) {
				if (const auto object = script.get(); object && a_ask(*object)) {
					return true;
				}
			}
			return false;
		}

		// The scripts a record carries that nothing has taken on yet (a scene's before it plays), as the engine keeps them: in its
		// bind policy's map at +20, by the record's handle (+148A0C0 ID 104189 reads them, +148D460 ID 104232 finds them; in 1.5.97
		// +122C060 ID 97369). Each is counted, then its script's name.
		struct BoundScript
		{
			std::uint32_t     refCount;  // 00
			std::uint32_t     pad04;     // 04
			RE::BSFixedString name;      // 08
		};
		using BoundScripts = RE::BSTHashMap<RE::VMHandle, RE::BSTSmallSharedArray<BoundScript*>>;
		static_assert(sizeof(BoundScripts) == sizeof(RE::BSScript::ObjectBindPolicy::attachedScripts));
		static_assert(offsetof(RE::BSScript::ObjectBindPolicy, attachedScripts) == 0x20);

		bool RaceBound(RE::VMTypeID a_type, const void* a_of)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto policy = vm ? vm->GetObjectBindPolicy() : nullptr;
			const auto handle = handles && policy && a_of ? handles->GetHandleForObject(a_type, a_of) : 0;
			if (!handles || !policy || handle == handles->EmptyHandle()) {
				return false;
			}
			std::vector<RE::BSFixedString> scripts;
			{
				RE::BSSpinLockGuard guard{ policy->attachedScriptsLock };
				const auto&         bound = reinterpret_cast<const BoundScripts&>(policy->attachedScripts);
				if (const auto it = bound.find(handle); it != bound.end()) {
					for (const auto one : it->second) {
						if (one) {
							scripts.push_back(one->name);
						}
					}
				}
			}
			return std::ranges::any_of(scripts, [&](const RE::BSFixedString& a_name) {
				if (const auto it = raceTypes.find(a_name.c_str()); it != raceTypes.end()) {
					return it->second;
				}
				RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> type;
				if (!vm->GetScriptObjectType1(a_name, type) || !type) {
					raceTypes[a_name.c_str()] = false;  // its file is missing: not looked for again
					return false;
				}
				return HasRace(type.get());
			});
		}

		bool RaceOn(RE::VMTypeID a_type, const void* a_of)
		{
			return AnyScript(a_type, a_of, [](const RE::BSScript::Object& a_script) { return HasRace(a_script.GetTypeInfo()); }) || RaceBound(a_type, a_of);
		}

		bool RaceOnQuest(RE::TESQuest* a_quest)
		{
			auto& look = questLooks[a_quest->GetFormID()];
			if (!look.ownKnown) {
				const auto now = Clock::now();
				if (look.since == Clock::time_point{}) {
					look.since = now;
				}
				look.own = RaceOn(TypeOf(a_quest), a_quest);
				look.ownKnown = look.own || now - look.since > BOUND_BY;
			}
			return look.own;
		}

		bool RaceOnParts(RE::TESQuest* a_quest)
		{
			auto& look = questLooks[a_quest->GetFormID()];
			if (!look.partsKnown) {
				const auto now = Clock::now();
				if (look.since == Clock::time_point{}) {
					look.since = now;
				}
				// The aliases first copied: their scripts are asked with the quest's lock let go (one may be loaded from its file).
				std::vector<const RE::BGSBaseAlias*> aliases;
				{
					RE::BSReadLockGuard guard{ a_quest->aliasAccessLock };
					aliases.assign(a_quest->aliases.begin(), a_quest->aliases.end());
				}
				look.parts = std::ranges::any_of(aliases, [](const RE::BGSBaseAlias* a_alias) { return a_alias && RaceOn(a_alias->GetVMTypeID(), a_alias); }) ||
				             std::ranges::any_of(a_quest->scenes, [](const RE::BGSScene* a_scene) { return a_scene && RaceOn(TypeOf(a_scene), a_scene); });
				look.partsKnown = look.parts || now - look.since > BOUND_BY;
			}
			return look.parts;
		}

		// The quests under way whose own scripts have a Race among their properties (about twenty in the game's own data).
		std::vector<RE::TESQuest*> RaceQuests()
		{
			std::vector<RE::TESQuest*> out;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
					if (quest && QuestFlags::Runs(*quest) && RaceOnQuest(quest)) {
						out.push_back(quest);
					}
				}
			}
			return out;
		}

		// A script with a Race among its properties, on the NPC itself, on a quest under way whose alias holds it (the quest's, an
		// alias's or a scene's: Sinding's is in a scene), or on one that names it in a property (Harkon). Read from the scripts,
		// no list. A quest that holds an NPC only to have it talk has none, or most named NPCs would be held for good.
		// a_quests: RaceQuests.
		bool Held(RE::Actor* a_actor, const std::vector<RE::TESQuest*>& a_quests)
		{
			if (RaceOn(TypeOf(a_actor), a_actor)) {
				return true;
			}
			std::set<RE::TESQuest*> quests;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard guard{ held->lock };
				for (const auto* one : held->aliases) {
					if (one && one->quest && QuestFlags::Runs(*one->quest)) {
						quests.insert(one->quest);
					}
				}
			}
			if (std::ranges::any_of(quests, [](RE::TESQuest* a_quest) { return RaceOnQuest(a_quest) || RaceOnParts(a_quest); })) {
				return true;
			}
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!handles) {
				return false;
			}
			const auto mine = handles->GetHandleForObject(a_actor->GetFormType(), a_actor);
			for (const auto quest : a_quests) {
				if (AnyScript(TypeOf(quest), quest, [&](const RE::BSScript::Object& a_script) {
						const auto type = a_script.GetTypeInfo();
						if (!HasRace(type) || !a_script.IsInitialized()) {
							return false;
						}
						for (std::uint32_t i = 0; i < type->GetTotalNumVariables(); ++i) {
							const auto& variable = a_script.variables[i];
							if (const auto value = variable.IsObject() ? variable.GetObject() : nullptr; value && value->GetHandle() == mine) {
								return true;
							}
						}
						return false;
					})) {
					return true;
				}
			}
			return false;
		}

		std::map<Key, RE::NiPointer<RE::Actor>> Here()
		{
			std::map<Key, RE::NiPointer<RE::Actor>> out;
			for (auto& [key, actor] : NpcSync::ShownActors()) {
				out.emplace(key, std::move(actor));
			}
			return out;
		}

		void TendForms(const std::map<Key, RE::NiPointer<RE::Actor>>& a_here, const SendFn& a_send)
		{
			std::optional<std::vector<RE::TESQuest*>> quests;  // looked up once, where needed
			bool                                      told = false;
			for (const auto& [key, actor] : a_here) {
				const auto base = actor->GetActorBase();
				const auto race = actor->GetRace();
				if (!base || !race || actor->IsDead() || !actor->Is3DLoaded()) {
					continue;
				}
				const auto word = words.find(key);
				const auto own = base->originalRace ? base->originalRace->GetFormID() : race->GetFormID();
				auto       it = npcs.find(key);
				if (it == npcs.end() || it->second.actor != actor->GetFormID()) {
					if (it != npcs.end()) {
						TakeBack(it->second, true);
					}
					it = npcs.insert_or_assign(key, Npc{ .actor = actor->GetFormID(), .base = base->GetFormID() }).first;
				}
				auto&      npc = it->second;
				if (npc.refused) {
					continue;  // to be put back (Frame)
				}
				const bool runs = NpcSync::RunnerOf(key) == ourId;
				const auto of = word != words.end() ? word->second : 0u;
				if (npc.form.ours == 0) {  // one of ours: Frame has looked just now
					if (of != 0 && !quests) {
						quests = RaceQuests();
					}
					npc.held = of != 0 && Held(actor.get(), *quests);
				}
				const bool held = npc.held;
				const auto step = npc.form.Look(race->GetFormID(), own, of, runs, held);
				if (step.say) {
					if (told) {
						continue;  // one a look, within the server's budget: the next one says it
					}
					if (FormIds::IsRuntime(*step.say) || (*step.say != 0 && word == words.end() && words.size() >= MAX_FORMS)) {
						continue;
					}
					if (*step.say != 0) {
						words[key] = *step.say;
					} else {
						words.erase(key);
					}
					a_send(Protocol::Encode(Protocol::NpcRace{ .key = key, .race = *step.say }), true);
					told = true;
					++counts.said;
					logs::info("Beasts: {:08X} is of race {:08X} here by a script: told to the others", key.id, race->GetFormID());
				} else if (const auto give = RaceOf(step.give)) {
					if (step.give != own && !RemotePlayers::HasBody(give, base->IsFemale())) {
						++counts.noBody;  // a race nothing can be shown of, whoever says it
						continue;
					}
					actor->SwitchRace(give, false);  // what the script's SetRace calls; refused in a paired animation, and asked again
					if (const auto now = actor->GetRace(); now == give) {
						npc.form.Given(step.give, own);
						++counts.given;
						logs::info("Beasts: {:08X} given race {:08X}, as in the friend's game where a script changed it", key.id, step.give);
					} else {
						++counts.refused;
					}
				}
			}
		}

		void TendHover(const std::map<Key, RE::NiPointer<RE::Actor>>& a_here, const SendFn& a_send, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (player && player->Is3DLoaded()) {
				if (const bool hover = MoveActions::Hovers(player).value_or(false); hover != ourHover) {
					ourHover = hover;
					a_send(Protocol::Encode(Protocol::Hover{ .hovers = hover }), true);
				}
			}
			for (const auto& [id, wanted] : friendsHover) {
				const auto standIn = RemotePlayers::StandInOf(id);
				const auto shown = standIn && standIn->Is3DLoaded() ? MoveActions::Hovers(standIn.get()) : std::nullopt;
				if (shown && fixPlayer[id].Due(wanted, *shown, a_now)) {
					++counts.toggles;
					MoveActions::ToggleHover(standIn.get());
				}
			}
			for (const auto& [key, actor] : a_here) {
				const auto race = actor->GetRace();
				if (!race || race->data.flags.any(RE::RACE_DATA::Flag::kFaceGenHead) || !actor->Is3DLoaded() || actor->IsDead()) {
					continue;  // no person's graph has it: not asked of each of them
				}
				const auto shown = MoveActions::Hovers(actor.get());
				if (!shown) {
					continue;
				}
				if (NpcSync::RunnerOf(key) == ourId) {
					const auto before = npcsHover.extract(key);  // the last runner's word, the session's until ours
					if (auto& said = saidHover.try_emplace(key, before && before.mapped()).first->second; said != *shown) {
						said = *shown;
						a_send(Protocol::Encode(Protocol::Hover{ .key = key, .hovers = *shown }), true);
					}
				} else if (const auto wanted = npcsHover.find(key); wanted != npcsHover.end()) {
					saidHover.erase(key);
					if (fixNpc[key].Due(wanted->second, *shown, a_now)) {
						++counts.toggles;
						MoveActions::ToggleHover(actor.get());
					}
				}
			}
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
		for (auto& [key, npc] : npcs) {
			TakeBack(npc, true);
		}
		active = ourHover = false;
		ourId = 0;
		friendsHover.clear();
		npcsHover.clear();
		saidHover.clear();
		fixPlayer.clear();
		fixNpc.clear();
		npcs.clear();
		questLooks.clear();
		words.clear();
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active) {
			return;
		}
		for (auto& [key, npc] : npcs) {
			if (std::exchange(npc.hidden, false)) {
				SetRecordRace(RecordOf(npc), RaceOf(npc.form.ours));  // the save is written
			}
		}
		// One we changed that a script of ours comes to hold is put back before the script asks for its race, loaded or not: the
		// script reads its record.
		if (std::ranges::any_of(npcs, [](const auto& a_npc) { return a_npc.second.form.ours != 0; })) {
			const auto quests = RaceQuests();
			for (auto& [key, npc] : npcs) {
				if (npc.form.ours == 0) {
					continue;
				}
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(npc.actor);
				npc.held = actor && Held(actor, quests);
				if (!npc.held) {
					if (std::exchange(npc.refused, false)) {
						SetRecordRace(RecordOf(npc), RaceOf(npc.form.ours));  // the hold is over first: it goes on as given
					}
				} else if (TakeBack(npc, true)) {
					++counts.held;
					logs::info("Beasts: {:08X} is its own again here: a script of our game may change it itself", key.id);
				}
			}
		}
		if (now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		const auto here = Here();
		TendForms(here, a_send);
		TendHover(here, a_send, now);
	}

	void Heard(const Protocol::Hover& a_msg)
	{
		if (!active) {
			return;
		}
		if (a_msg.player != 0) {
			if (a_msg.player != ourId) {
				friendsHover[a_msg.player] = a_msg.hovers;
			}
		} else if (npcsHover.contains(a_msg.key) || npcsHover.size() < MAX_FORMS) {
			npcsHover[a_msg.key] = a_msg.hovers;
		}
	}

	void Heard(const Protocol::NpcRace& a_msg)
	{
		if (!active) {
			return;
		}
		++counts.heard;
		if (a_msg.race == 0) {
			words.erase(a_msg.key);
		} else if (words.contains(a_msg.key) || words.size() < MAX_FORMS) {
			words[a_msg.key] = a_msg.race;
		}
		nextLook = {};
	}

	void Left(std::uint32_t a_player)
	{
		friendsHover.erase(a_player);
		fixPlayer.erase(a_player);
	}

	void BeforeSave()
	{
		for (auto& [key, npc] : npcs) {
			if (npc.form.ours != 0 && !npc.hidden && !npc.refused) {
				SetRecordRace(RecordOf(npc), RaceOf(npc.form.was));
				npc.hidden = true;
				++counts.hidden;
			}
		}
	}

	void ForgetWorld()
	{
		for (auto& [key, npc] : npcs) {
			TakeBack(npc, false);  // the actors go with the world, the records stay in memory
		}
		npcs.clear();
		questLooks.clear();
		saidHover.clear();
		fixPlayer.clear();
		fixNpc.clear();
	}

	std::string Describe()
	{
		std::string out = std::format("active={} hover={} said={} heard={} given={} refused={} noBody={} held={} hidden={} toggles={}", active ? 1 : 0, ourHover ? 1 : 0, counts.said, counts.heard,
			counts.given, counts.refused, counts.noBody, counts.held, counts.hidden, counts.toggles);
		for (const auto& [id, wanted] : friendsHover) {
			const auto standIn = RemotePlayers::StandInOf(id);
			const auto shown = standIn && standIn->Is3DLoaded() ? MoveActions::Hovers(standIn.get()) : std::nullopt;
			out += std::format(" | friend player={} hover={} shown={}", id, wanted ? 1 : 0, shown ? (*shown ? "1" : "0") : "none");
		}
		std::size_t listed = 0;
		auto        shownNpcs = words;
		for (const auto& [key, npc] : npcs) {
			if (npc.form.ours != 0 || npc.form.scripted) {
				shownNpcs.try_emplace(key, 0);
			}
		}
		for (const auto& [key, word] : shownNpcs) {
			if (++listed > MAX_LISTED) {
				break;
			}
			const auto it = npcs.find(key);
			const auto actor = it != npcs.end() ? RE::TESForm::LookupByID<RE::Actor>(it->second.actor) : nullptr;
			const auto base = it != npcs.end() ? RecordOf(it->second) : nullptr;
			out += std::format(" | npc={:08X} word={:08X} race={:08X} ours={:08X} record={:08X} scripted={} heldBy={}", key.id, word, actor && actor->GetRace() ? actor->GetRace()->GetFormID() : 0u,
				it != npcs.end() ? it->second.form.ours : 0u, base && base->race ? base->race->GetFormID() : 0u,
				it != npcs.end() && it->second.form.scripted ? 1 : 0, it != npcs.end() && it->second.held ? "script" : "none");
		}
		return out;
	}
}
