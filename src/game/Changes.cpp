#include "game/Changes.h"

#include "FormIds.h"
#include "game/ChangeRules.h"
#include "game/EffectRules.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/PeaceRules.h"
#include "game/WorldObjects.h"

#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Changes
{
	namespace
	{
		using Clock = ChangeRules::Clock;
		using Key = Protocol::NpcKey;

		constexpr std::size_t MAX_TOUCHED = 64;
		constexpr std::size_t MAX_CHANGED = Protocol::MAX_CHANGED;
		constexpr std::size_t MAX_DEPTH = 16;

		// The scripts a record carries, as the engine keeps them until something takes them on: in its bind policy's map at +20,
		// by the record's handle (+148A0C0 ID 104189 reads them, +1488DA0 ID 104179 puts them there, +148D460 ID 104232 finds them). Each
		// is counted, then its script's name. The same in 1.5.97, whose lookup is +122C060 (ID 97369): lock at +18, map at +20.
		struct BoundScript
		{
			std::uint32_t     refCount;  // 00
			std::uint32_t     pad04;     // 04
			RE::BSFixedString name;      // 08
		};
		using BoundScripts = RE::BSTHashMap<RE::VMHandle, RE::BSTSmallSharedArray<BoundScript*>>;
		static_assert(sizeof(BoundScripts) == sizeof(RE::BSScript::ObjectBindPolicy::attachedScripts));
		static_assert(offsetof(RE::BSScript::ObjectBindPolicy, attachedScripts) == 0x20);

		std::atomic<bool> active{ false };
		std::uint32_t     ourId = 0;

		std::mutex                                     namesLock;
		std::unordered_map<RE::FormID, bool>           names;    // effects looked at
		std::unordered_map<std::string, std::vector<RE::FormID>> effectsOf;  // by script, in small letters: those that are its doing
		std::unordered_set<RE::FormID>                 winning;  // ... that win their target over (WinsOver)
		std::atomic<bool>                              anyWins{ false };
		std::mutex                                     touchedLock;
		std::unordered_map<RE::FormID, Clock::duration> touched;  // until when, in play
		std::set<RE::FormID>                            jumping;  // Jumps, under touchedLock too
		std::atomic<Clock::duration::rep>               played{ 0 };  // play in this session: no time while the game is stopped
		Clock::time_point                               lastFrame{};
		Clock::time_point                               nextWonLook{};

		std::map<Key, ChangeRules::Taken>     held;    // ours, out of the world by a script here
		std::set<Key>                         ended;   // to say
		std::set<Key>                         words;   // the others'
		// One of ours kept unseen, and what of it was as it is before.
		struct Hidden
		{
			RE::NiPointer<RE::NiAVObject> body;             // the 3D we culled
			bool                          passes = false;   // nobody bumps into it: ours
			bool                          blocked = false;  // it can't be activated: ours
		};
		std::map<Key, Hidden>            hidden;
		std::set<Key>                    owed;    // unloaded with our block still on: off again as soon as they are back
		PeaceRules::IdSet<MAX_CHANGED>   unseen;  // their ids, for the hooks
		struct Counts
		{
			std::uint64_t said = 0, ended = 0, heard = 0, hidden = 0, shown = 0, unblocked = 0, struck = 0, wonEnded = 0;
		};
		Counts counts;

		RE::Actor* Find(const Key& a_key)
		{
			return a_key.IsSpawn() ? nullptr : RE::TESForm::LookupByID<RE::Actor>(a_key.id);
		}

		constexpr auto BLOCKED = static_cast<RE::ExtraFlags::Flag>(std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) |
			std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockActivateText));

		// Not drawn, not bumped into, not activated: all on what is loaded. The first leaves nothing in a save; the other two are taken
		// off for one (BeforeSave): a save holds the controller's flags (+7287B0, ID 40044; SE +6822E0) and a load gives them back
		// (+728AE0, ID 40045; SE +682630). None of it asks for a change record (a script's
		// BlockActivation asks for one itself, +A450A0, before it sets the flag, +1726C0). The cull bit is the 3D's own; a character
		// touched by another one's passes it when its controller's flags hold bit 27 (+10976A0 reads it for the layer of characters,
		// 0x1E, and takes the contact away). A 3D built anew comes without the first two: put on again each frame.
		void Hide(const Key& a_key, RE::Actor* a_actor, Hidden& a_hidden)
		{
			const auto body = a_actor->Get3D();
			if (body && a_hidden.body.get() != body) {
				if (!a_hidden.body) {
					++counts.hidden;
					logs::info("Changes: {:08X} unseen here while it is something else in a friend's game", a_key.id);
				}
				a_hidden.body.reset(body);
			}
			if (body && !body->GetAppCulled()) {
				body->SetAppCulled(true);
			}
			if (const auto controller = a_actor->GetCharController()) {
				if (controller->flags.none(RE::CHARACTER_FLAGS::kNoCharacterCollisions)) {
					controller->flags.set(RE::CHARACTER_FLAGS::kNoCharacterCollisions);  // engine-direct: the engine only reads this bit, +10976A0
				}
				a_hidden.passes = true;  // also one OutOfSight set, which may let go of it first; nothing in the game sets it
			}
			if (!a_hidden.blocked) {
				// One a quest of ours has blocked already keeps its own.
				const auto flags = a_actor->extraList.GetByType<RE::ExtraFlags>();
				if (!flags || flags->flags.none(BLOCKED)) {
					a_actor->extraList.SetExtraFlags(BLOCKED, true);
					a_hidden.blocked = true;
				}
			}
		}

		void PassNoMore(RE::Actor* a_actor, Hidden& a_hidden)
		{
			if (const auto controller = a_actor->GetCharController(); controller && std::exchange(a_hidden.passes, false)) {
				controller->flags.reset(RE::CHARACTER_FLAGS::kNoCharacterCollisions);  // engine-direct: the engine sets this bit on the player alone, +689370
			}
		}

		void Unblock(RE::Actor* a_actor, Hidden& a_hidden)
		{
			if (std::exchange(a_hidden.blocked, false)) {
				a_actor->extraList.SetExtraFlags(BLOCKED, false);
			}
		}

		void Show(const Key& a_key, RE::Actor* a_actor, Hidden& a_hidden)
		{
			// Ours of a friend's follower is out of sight for that as well: OutOfSight brings it back, not this, or it would be
			// seen for a frame beside the friend's copy.
			const bool stays = a_actor && OutOfSight::Has(a_key.id);
			if (a_hidden.body) {
				if (!stays) {
					a_hidden.body->SetAppCulled(false);
				}
				a_hidden.body.reset();
				++counts.shown;
				logs::info("Changes: {:08X} {}", a_key.id, stays ? "itself again, ours out of sight still" : "seen here again");
			}
			if (!a_actor) {
				if (a_hidden.blocked) {
					owed.insert(a_key);
				}
				a_hidden = {};
				return;
			}
			if (!stays) {
				PassNoMore(a_actor, a_hidden);
			}
			Unblock(a_actor, a_hidden);
		}

		void ShowAll()
		{
			for (auto& [key, one] : hidden) {
				Show(key, Find(key), one);
				NpcSync::Stand(key, false);
			}
			hidden.clear();
			(void)unseen.Assign({});
		}

		// The scripts an effect's record carries.
		std::vector<RE::BSFixedString> ScriptsOf(const RE::EffectSetting* a_base)
		{
			using namespace RE::BSScript;
			std::vector<RE::BSFixedString> scripts;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto policy = vm ? vm->GetObjectBindPolicy() : nullptr;
			if (!handles || !policy) {
				return scripts;
			}
			const auto handle = handles->GetHandleForObject(a_base->GetFormType(), a_base);
			if (handle == handles->EmptyHandle()) {
				return scripts;
			}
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
			return scripts;
		}

		// The effects that are a script's doing and what each script does to its target, read once, on the reader's thread.
		void ReadWins()
		{
			const auto               data = RE::TESDataHandler::GetSingleton();
			std::vector<std::string> types;
			if (!data) {
				return;
			}
			{
				std::scoped_lock l{ namesLock };
				if (!effectsOf.empty()) {
					return;
				}
				for (const auto base : data->GetFormArray<RE::EffectSetting>()) {
					if (!base || base->GetArchetype() != RE::EffectSetting::Archetype::kScript) {
						continue;
					}
					for (const auto& name : ScriptsOf(base)) {
						auto& of = effectsOf[PexRead::Lowered(name.c_str())];
						if (of.empty()) {
							types.emplace_back(name.c_str());
						}
						of.push_back(base->GetFormID());
					}
				}
			}
			WorldObjects::ReadScripts(std::move(types), [](const std::string& a_type, const PexRead::Script* a_script, double) {
				if (!a_script || !ChangeRules::WinsOver(*a_script)) {
					return;
				}
				std::scoped_lock l{ namesLock };
				for (const auto id : effectsOf[PexRead::Lowered(a_type)]) {
					winning.insert(id);
					logs::info("Changes: effect {:08X} wins its target over, by its script {}", id, a_type);
				}
				anyWins = true;
			});
		}

		// One our player won over whom another game runs by now: our effect on them ends here, and its script takes back the rest.
		void EndWon(Clock::time_point a_now)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!anyWins || a_now < nextWonLook || !lists) {
				return;
			}
			nextWonLook = a_now + std::chrono::seconds(1);
			std::vector<RE::NiPointer<RE::Actor>> theirs;
			for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
				for (const auto& handle : *handles) {
					auto actor = handle.get();
					if (actor && actor->IsPlayerTeammate() && !FormIds::IsRuntime(actor->GetFormID()) && ChangeRules::EndsWon(NpcSync::RunnerOf({ actor->GetFormID(), 0 }), ourId)) {
						theirs.push_back(std::move(actor));
					}
				}
			}
			for (const auto& actor : theirs) {
				RE::ActiveEffect* won = nullptr;
				const auto        target = actor->AsMagicTarget();
				if (const auto list = target ? target->GetActiveEffectList() : nullptr) {
					for (const auto effect : *list) {
						if (effect && effect->flags.none(RE::ActiveEffect::Flag::kDispelled) && WinsOver(effect->GetBaseObject())) {
							won = effect;
							break;  // one a look: its end may end others
						}
					}
				}
				if (won) {
					won->Dispel(true);
					++counts.wonEnded;
					logs::info("Changes: {:08X} is our player's ally no more: another game runs them", actor->GetFormID());
				}
			}
		}

		bool ReadNames(const RE::EffectSetting* a_base)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			for (const auto& name : ScriptsOf(a_base)) {
				RE::BSTSmartPointer<ObjectTypeInfo> type;

				if (!vm->GetScriptObjectType1(name, type) || !type || !type->IsLinkedValid()) {
					continue;
				}
				std::size_t depth = 0;
				for (const ObjectTypeInfo* link = type.get(); link && depth < MAX_DEPTH; link = link->GetParent(), ++depth) {
					const auto properties = link->GetPropertyIter();
					for (std::uint32_t i = 0; properties && i < link->GetNumProperties(); ++i) {
						const auto& kind = properties[i].info.type;
						const auto  of = kind.IsObject() ? kind.GetTypeInfo() : nullptr;
						if (of && of->GetName() && ChangeRules::NamesCreature(of->GetName())) {
							return true;
						}
					}
				}
			}
			return false;
		}

		// The script of a_actor that holds a_other in one of its variables (the creature's remembers whom to bring back).
		std::optional<RE::BSFixedString> ScriptHolding(RE::Actor* a_actor, RE::Actor* a_other)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!handles) {
				return std::nullopt;
			}
			const auto mine = handles->GetHandleForObject(a_actor->GetFormType(), a_actor);
			const auto theirs = handles->GetHandleForObject(a_other->GetFormType(), a_other);
			if (mine == handles->EmptyHandle() || theirs == handles->EmptyHandle()) {
				return std::nullopt;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(mine);
			if (it == vm->attachedScripts.end()) {
				return std::nullopt;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				const auto type = object && object->IsInitialized() ? object->GetTypeInfo() : nullptr;
				const auto count = type ? type->GetTotalNumVariables() : 0;
				for (std::uint32_t i = 0; i < count; ++i) {
					const auto& variable = object->variables[i];
					const auto  value = variable.IsObject() ? variable.GetObject() : nullptr;
					if (value && value->GetHandle() == theirs) {
						return RE::BSFixedString{ type->GetName() };
					}
				}
			}
			return std::nullopt;
		}

		// Whether a creature here remembers a_other (one placed as the game runs, beside our player).
		bool Remembered(RE::Actor* a_other)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return false;
			}
			for (const auto& handle : lists->highActorHandles) {
				const auto actor = handle.get();
				if (actor && actor.get() != a_other && FormIds::IsRuntime(actor->GetFormID()) && ScriptHolding(actor.get(), a_other)) {
					return true;
				}
			}
			return false;
		}

		// Such an effect lately on one we run, and it is out of the world: held from now, told once a creature remembers it (Taken).
		void TendTouched(Clock::duration a_now)
		{
			std::vector<RE::FormID> ids;
			{
				std::scoped_lock l{ touchedLock };
				std::erase_if(touched, [&](const auto& a_one) { return a_now >= a_one.second; });
				for (const auto& [id, until] : touched) {
					ids.push_back(id);
				}
			}
			for (const auto id : ids) {
				const Key  key{ id, 0 };
				const auto actor = Find(key);
				if (!actor || actor->IsDeleted() || !actor->IsDisabled() || actor->IsDead() || held.contains(key) || held.size() >= MAX_CHANGED || NpcSync::RunnerOf(key) != ourId) {
					continue;
				}
				held.emplace(key, ChangeRules::Taken{ a_now });
				NpcSync::Hold(key, true);
				std::scoped_lock l{ touchedLock };
				touched.erase(id);  // it did its work: the next change is another effect's
			}
		}

		// ... or a boss's own script takes him away for a jump: held from its call on.
		void TendJumps(Clock::duration a_now)
		{
			std::set<RE::FormID> ids;
			{
				std::scoped_lock l{ touchedLock };
				ids.swap(jumping);
			}
			for (const auto id : ids) {
				const Key  key{ id, 0 };
				const auto actor = Find(key);
				if (!actor || actor->IsDeleted() || actor->IsDead() || FormIds::IsRuntime(id) || held.size() >= MAX_CHANGED || NpcSync::RunnerOf(key) != ourId) {
					continue;
				}
				if (const auto old = held.find(key); old != held.end() && old->second.Said()) {
					continue;  // away already
				}
				held.insert_or_assign(key, ChangeRules::Taken{ a_now, true });
				NpcSync::Hold(key, true);
			}
		}

		void TendHeld(const SendFn& a_send, Clock::duration a_now)
		{
			using Do = ChangeRules::Taken::Do;
			for (auto it = held.begin(); it != held.end();) {
				const auto& key = it->first;
				const auto  actor = Find(key);
				const bool  disabled = actor && actor->IsDisabled();
				const auto  what = it->second.Look({ .ours = actor && !actor->IsDeleted() && NpcSync::RunnerOf(key) == ourId,
													   .disabled = disabled,
													   .dead = actor && actor->IsDead(),
													   .remembered = disabled && !it->second.Said() && Remembered(actor),
													   .drawn = actor && actor->Is3DLoaded() },
					a_now);
				if (what == Do::kSay) {
					ended.erase(key);
					a_send(Protocol::Encode(Protocol::NpcChanged{ .key = key, .changed = true }), true);
					++counts.said;
					logs::info("Changes: {:08X} is out of our world by a script: the others keep theirs unseen", key.id);
				} else if (what == Do::kEnd || what == Do::kLost) {
					logs::info("Changes: {:08X} is itself again", key.id);
					ended.insert(key);
				}
				if (what == Do::kLeave || what == Do::kLost) {
					NpcSync::Hold(key, false);
					it = held.erase(it);
				} else {
					++it;
				}
			}
		}

		bool Attached(const RE::Actor* a_actor)
		{
			const auto cell = a_actor ? a_actor->GetParentCell() : nullptr;
			return cell && cell->IsAttached();
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
		ReadWins();
	}

	void Clear()
	{
		ShowAll();
		active = false;
		ourId = 0;
		for (const auto& [key, one] : held) {
			NpcSync::Hold(key, false);
		}
		held.clear();
		owed.clear();
		lastFrame = {};
		ended.clear();
		words.clear();
		std::scoped_lock l{ touchedLock };
		touched.clear();
		jumping.clear();
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		const auto ui = RE::UI::GetSingleton();
		if (lastFrame != Clock::time_point{} && !(ui && ui->GameIsPaused())) {
			played += (now - lastFrame).count();
		}
		lastFrame = now;
		const Clock::duration play{ played.load() };
		TendTouched(play);
		TendJumps(play);
		TendHeld(a_send, play);
		EndWon(now);
		for (const auto& key : std::exchange(ended, {})) {
			a_send(Protocol::Encode(Protocol::NpcChanged{ .key = key }), true);
			++counts.ended;
		}
		std::erase_if(owed, [](const Key& a_key) {
			const auto actor = Find(a_key);
			if (actor) {
				actor->extraList.SetExtraFlags(BLOCKED, false);
			}
			return actor != nullptr;
		});
		const auto player = RE::PlayerCharacter::GetSingleton();
		RE::NiPointer<RE::Actor> mount;
		if (player) {
			(void)player->GetMount(mount);
		}
		for (const auto& key : words) {
			const auto actor = Find(key);
			if (!actor || actor->IsPlayerRef()) {
				continue;
			}
			if (ChangeRules::Unseen(true, actor->Is3DLoaded() && !actor->IsDeleted(), Attached(actor), actor->IsDisabled(), mount.get() == actor)) {
				const auto [it, fresh] = hidden.try_emplace(key);
				Hide(key, actor, it->second);
				if (fresh) {
					NpcSync::Stand(key, true);
				}
			}
		}
		std::vector<std::uint32_t> ids;
		for (auto it = hidden.begin(); it != hidden.end();) {
			const auto actor = Find(it->first);
			if (ChangeRules::Unseen(words.contains(it->first), actor && actor->Is3DLoaded() && !actor->IsDeleted(), Attached(actor), actor && actor->IsDisabled(), mount && mount.get() == actor)) {
				ids.push_back(it->first.id);
				++it;
				continue;
			}
			// Itself again, or its cell is let go of: nothing of ours goes with it. Hidden anew if it comes back meanwhile.
			Show(it->first, actor, it->second);
			NpcSync::Stand(it->first, false);
			it = hidden.erase(it);
		}
		(void)unseen.Assign(ids);
	}

	void Heard(const Protocol::NpcChanged& a_msg)
	{
		if (!active || a_msg.key.IsSpawn() || FormIds::IsRuntime(a_msg.key.id)) {
			return;
		}
		++counts.heard;
		if (!a_msg.changed) {
			words.erase(a_msg.key);
		} else if (words.size() < MAX_CHANGED) {
			words.insert(a_msg.key);
		}
	}

	void BeforeSave()
	{
		for (auto& [key, one] : hidden) {
			if (const auto actor = Find(key)) {
				// The two of ours a save would write; the rest is on what is drawn alone. On again with the next frame.
				PassNoMore(actor, one);
				Unblock(actor, one);
				++counts.unblocked;
			}
		}
	}

	bool Unseen(std::uint32_t a_id) { return unseen.Contains(a_id); }

	bool Told(const Protocol::NpcKey& a_key) { return active && words.contains(a_key); }

	void ForgetWorld()
	{
		ShowAll();
		for (const auto& [key, one] : held) {
			NpcSync::Hold(key, false);
			if (one.Said()) {
				ended.insert(key);
			}
		}
		held.clear();
		owed.clear();
		std::scoped_lock l{ touchedLock };
		touched.clear();
		jumping.clear();
	}

	bool NamesCreature(const RE::EffectSetting* a_base)
	{
		if (!a_base || FormIds::IsRuntime(a_base->GetFormID())) {
			return false;
		}
		{
			std::scoped_lock l{ namesLock };
			if (const auto it = names.find(a_base->GetFormID()); it != names.end()) {
				return it->second;
			}
		}
		const bool       is = ReadNames(a_base);
		std::scoped_lock l{ namesLock };
		names.emplace(a_base->GetFormID(), is);
		return is;
	}

	bool WinsOver(const RE::EffectSetting* a_base)
	{
		if (!a_base || !anyWins.load(std::memory_order_relaxed)) {
			return false;
		}
		std::scoped_lock l{ namesLock };
		return winning.contains(a_base->GetFormID());
	}

	void Touched(RE::MagicTarget* a_target, const RE::MagicTarget::AddTargetData& a_data)
	{
		const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
		if (!active.load(std::memory_order_relaxed) || !base || !a_target || !a_target->MagicTargetIsActor()) {
			return;
		}
		const auto ref = a_target->GetTargetStatsObject();
		if (!ref || ref->IsPlayerRef() || FormIds::IsRuntime(ref->GetFormID()) || !NamesCreature(base)) {
			return;
		}
		std::scoped_lock l{ touchedLock };
		if (touched.size() < MAX_TOUCHED || touched.contains(ref->GetFormID())) {
			touched[ref->GetFormID()] = Clock::duration{ played.load(std::memory_order_relaxed) } + ChangeRules::TOUCH_LASTS;
		}
	}

	void Jumps(std::uint32_t a_npc)
	{
		if (active) {
			std::scoped_lock l{ touchedLock };
			jumping.insert(a_npc);
		}
	}

	void Struck(RE::Actor* a_actor)
	{
		using namespace RE::BSScript;
		const auto vm = Internal::VirtualMachine::GetSingleton();
		const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!a_actor || !handles) {
			return;
		}
		for (const auto& [key, taken] : held) {
			const auto other = Find(key);
			const auto script = other ? ScriptHolding(a_actor, other) : std::nullopt;
			if (!script) {
				continue;
			}
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			const bool                                 told = vm->DispatchMethodCall2(handles->GetHandleForObject(a_actor->GetFormType(), a_actor), *script, "OnHit",
				RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton()), static_cast<RE::TESForm*>(nullptr), static_cast<RE::BGSProjectile*>(nullptr),
					false, false, false, false),
				none);
			++counts.struck;
			logs::info("Changes: a friend struck {:08X}, which stands for {:08X}: its script {} told", a_actor->GetFormID(), key.id, told ? "is" : "could not be");
			return;
		}
	}

	namespace
	{
		std::size_t WinsKnown()
		{
			std::scoped_lock l{ namesLock };
			return winning.size();
		}
	}

	std::string Describe(std::uint32_t a_npc)
	{
		std::string out = std::format("active={} said={} ended={} heard={} hidden={} shown={} saves={} struck={} wonEnded={} wins={}", active ? 1 : 0, counts.said, counts.ended, counts.heard, counts.hidden,
			counts.shown, counts.unblocked, counts.struck, counts.wonEnded, WinsKnown());
		const auto one = [&](std::string_view a_whose, const Key& a_key) {
			const auto actor = Find(a_key);
			const auto body = actor ? actor->Get3D() : nullptr;
			const auto controller = actor ? actor->GetCharController() : nullptr;
			const auto flags = actor ? actor->extraList.GetByType<RE::ExtraFlags>() : nullptr;
			out += std::format(" | {} npc={:08X} disabled={} drawn={} passes={} blocked={}", a_whose, a_key.id, actor && actor->IsDisabled() ? 1 : 0,
				body && !body->GetAppCulled() ? 1 : 0, controller && controller->flags.any(RE::CHARACTER_FLAGS::kNoCharacterCollisions) ? 1 : 0,
				flags && flags->flags.any(BLOCKED) ? 1 : 0);
		};
		for (const auto& [key, taken] : held) {
			one(taken.Said() ? "ours" : "held", key);
		}
		for (const auto& key : words) {
			one("theirs", key);
		}
		if (a_npc != 0) {
			one("asked", { a_npc, 0 });
		}
		return out;
	}
}
