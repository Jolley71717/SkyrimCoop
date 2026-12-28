#include "game/Bosses.h"

#include "DevLine.h"
#include "game/Changes.h"
#include "game/EngineDelete.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/WorldObjects.h"

#include <atomic>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Bosses
{
	namespace
	{
		using namespace RE::BSScript;
		using Clock = std::chrono::steady_clock;

		constexpr auto SPARE_KEPT = std::chrono::seconds(30);   // of play (BossRules::Aged)
		constexpr auto SPARE_NEEDED = std::chrono::seconds(5);  // its script asks each second whether it is gone

		std::atomic<bool> active{ false };
		std::atomic<bool> anyWaits{ false };  // a script that may wait for ever is known

		std::mutex                              lock;    // the shapes, those being read and those stuck; never held as a file is read
		std::map<std::string, BossRules::Shape> shapes;  // by type, lowered; never taken out
		std::set<std::string>                   asked;   // being read

		struct Spare
		{
			RE::ActorHandle actor;
			Clock::duration age{};  // of play
		};
		std::vector<Spare> spares;  // main thread
		Clock::time_point  sparesSeen{};

		// A script found waiting for doubles there never were here: seen to in Frame, while it waits.
		struct Stuck
		{
			RE::BSTSmartPointer<Object> script;
			RE::ActorHandle             own;
			std::string                 function;
		};
		std::vector<Stuck> stuck;  // under lock

		// The bosses with a refuge (BossRules::Shape) met here, and where our script last moved each, made or left out.
		constexpr std::size_t                       MAX_REFUGED = 64;
		std::map<RE::FormID, RE::ObjectRefHandle>   refuged;  // under lock
		BossRules::EarlyMoves<RE::ObjectRefHandle>  early;    // under lock
		std::map<RE::FormID, BossRules::Patient>    patients;  // main thread
		constexpr auto                              LOOK_EVERY = std::chrono::seconds(1);
		constexpr auto                              FIND_EVERY = std::chrono::seconds(5);
		Clock::time_point                           nextLook{}, nextFind{};
		Clock::time_point                           played{};  // the patients' clock: it stands still while the game does
		constexpr float                   BESIDE = 10000.0f;  // a player he may be put beside, out of doors

		std::atomic<std::uint64_t> left{ 0 }, placed{ 0 }, jumps{ 0 }, freed{ 0 }, caughtUp{ 0 }, struck{ 0 };

		std::optional<BossRules::Shape> Known(const std::string& a_key)
		{
			std::scoped_lock l{ lock };
			const auto       it = shapes.find(a_key);
			return it == shapes.end() ? std::nullopt : std::optional{ it->second };
		}

		BossRules::Shape ShapeOf(const char* a_type)
		{
			const auto key = PexRead::Lowered(a_type ? a_type : "");
			if (const auto known = Known(key)) {
				return *known;
			}
			const auto       shape = BossRules::ShapeOf(key, [](std::string_view a_name) { return WorldObjects::ScriptFile(a_name); });
			std::scoped_lock l{ lock };
			const auto [it, fresh] = shapes.try_emplace(key, shape);
			if (fresh && shape.calls) {
				logs::info("Bosses: {} calls helpers at the player's blow: a friend's is one too, in the game that runs its NPC", key);
			}
			if (fresh && (shape.jumps || shape.hides || shape.places)) {
				logs::info("Bosses: {} {}{}{}: only the game that runs its NPC does that", key, shape.jumps ? "jumps about" : shape.hides ? "retreats" : "",
					(shape.jumps || shape.hides) && shape.places ? " and " : "",
					shape.places ? "makes doubles" : "");
			}
			if (fresh && shape.partly) {
				logs::info("Bosses: {} has a part of what a jump or doubles are made of: it runs in every game as it is", key);
			}
			if (!shape.waits.empty()) {
				anyWaits = true;
			}
			return it->second;
		}

		// The NPC a script is on: itself, or whoever is in its alias.
		RE::Actor* OwnOf(const Variable& a_self)
		{
			const auto object = a_self.IsObject() ? a_self.GetObject() : nullptr;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!object || !policy) {
				return nullptr;
			}
			const auto handle = object->GetHandle();
			if (policy->HandleIsType(RE::BGSRefAlias::VMTYPEID, handle)) {
				const auto alias = static_cast<RE::BGSBaseAlias*>(policy->GetObjectForHandle(RE::BGSRefAlias::VMTYPEID, handle));
				return alias ? static_cast<RE::BGSRefAlias*>(alias)->GetActorReference() : nullptr;
			}
			const auto ref = a_self.Unpack<RE::TESObjectREFR*>();
			return ref ? ref->As<RE::Actor>() : nullptr;
		}

		// The scripts on a reference and on the aliases it is in.
		std::vector<RE::BSTSmartPointer<Object>> ScriptsOf(RE::TESObjectREFR* a_actor)
		{
			std::vector<RE::BSTSmartPointer<Object>> out;
			const auto                               vm = Internal::VirtualMachine::GetSingleton();
			const auto                               policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return out;
			}
			std::vector<RE::VMHandle> handles{ policy->GetHandleForObject(a_actor->GetFormType(), a_actor) };
			if (const auto list = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard reading{ list->lock };
				for (const auto* instance : list->aliases) {
					if (instance && instance->alias) {
						handles.push_back(policy->GetHandleForObject(instance->alias->GetVMTypeID(), instance->alias));
					}
				}
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			for (const auto handle : handles) {
				if (handle == policy->EmptyHandle()) {
					continue;
				}
				if (const auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end()) {
					for (const auto& script : it->second) {
						if (const auto object = script.get(); object && object->GetTypeInfo()) {
							out.emplace_back(object);
						}
					}
				}
			}
			return out;
		}

		// A script's variable by its name in the file, whose case the engine may have otherwise.
		Variable* Find(Object& a_object, const std::string& a_name) { return a_object.GetVariable(RE::BSFixedString{ a_name.c_str() }); }

		bool HoldsNone(Object& a_object, const std::string& a_name)
		{
			const auto variable = Find(a_object, a_name);
			return variable && (variable->IsNoneObject() || variable->IsNoneArray() || (variable->IsObject() && !variable->GetObject()));
		}

		RE::BSTSmartPointer<Object> ScriptObjectOf(RE::Actor* a_actor)
		{
			RE::BSTSmartPointer<Object> object;
			const auto                  vm = Internal::VirtualMachine::GetSingleton();
			const auto                  policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto                  handle = policy ? policy->GetHandleForObject(a_actor->GetFormType(), a_actor) : 0;
			if (!policy || handle == policy->EmptyHandle()) {
				return object;
			}
			if ((!vm->FindBoundObject(handle, "Actor", object) || !object) && vm->CreateObject2("Actor", object) && object) {
				vm->GetObjectBindPolicy()->BindObject(object, handle);
			}
			return object;
		}

		// The base a boss's script makes its doubles of.
		RE::TESNPC* BaseIn(Object& a_object, const BossRules::Shape& a_shape)
		{
			for (const auto& name : a_shape.bases) {
				const auto variable = Find(a_object, name);
				const auto form = variable && variable->IsObject() && variable->GetObject() ? variable->Unpack<RE::TESForm*>() : nullptr;
				if (const auto base = form ? form->As<RE::TESNPC>() : nullptr) {
					return base;
				}
			}
			return nullptr;
		}

		// Those a_age old. a_last: nobody asks again (a save, our leaving), so what can't be freed now is marked, and
		// goes with its cell; at any other time it is asked for again.
		void DeleteSpares(Clock::duration a_age, bool a_last)
		{
			std::erase_if(spares, [&](const Spare& a_one) {
				if (a_one.age < a_age) {
					return false;
				}
				const auto actor = a_one.actor.get();
				return !actor || EngineDelete::Delete(actor.get(), EngineDelete::Kind::kActor, a_last, !a_last) != EngineDelete::Done::kWait;
			});
		}

		// Our script moves one who has a refuge, whether it is made or left out.
		void NotePlace(RE::FormID a_own, const StackFrame& a_call, const std::string& a_script, bool a_known)
		{
			const auto& to = a_call.GetStackFrameVariable(0, a_call.GetPageForFrame());
			const auto  place = to.IsObject() ? to.Unpack<RE::TESObjectREFR*>() : nullptr;
			if (!place) {
				return;
			}
			std::scoped_lock l{ lock };
			if (!a_known) {
				early.Note(a_own, a_script, place->GetHandle());
			} else if (refuged.size() < MAX_REFUGED || refuged.contains(a_own)) {
				refuged[a_own] = place->GetHandle();
			}
		}

		bool SamePlace(const RE::TESObjectREFR* a_one, const RE::TESObjectREFR* a_other)
		{
			const auto cell = a_one->GetParentCell();
			const auto other = a_other->GetParentCell();
			return cell && other && (cell == other || (cell->IsExteriorCell() && other->IsExteriorCell() && a_one->GetWorldspace() == a_other->GetWorldspace()));
		}

		// Whether he stands at a refuge of a script on him, and if so whether that script is one that hides him (Shape::hides).
		std::optional<bool> StandsAtRefuge(RE::Actor* a_actor)
		{
			for (const auto& script : ScriptsOf(a_actor)) {
				const auto shape = Known(PexRead::Lowered(script->GetTypeInfo()->GetName()));
				if (!shape || shape->refuges.empty() || !script->IsInitialized()) {
					continue;
				}
				for (const auto& name : shape->refuges) {
					const auto variable = Find(*script, name);
					const auto place = variable && variable->IsObject() && variable->GetObject() ? variable->Unpack<RE::TESObjectREFR*>() : nullptr;
					if (place && SamePlace(a_actor, place) && a_actor->GetPosition().GetDistance(place->GetPosition()) <= BossRules::AT_PLACE) {
						return shape->hides;
					}
				}
			}
			return std::nullopt;
		}

		// Whether somebody else fights where he is: no player, friend's figure or follower. A copy fights as its runner's game has it: drawn.
		bool OthersFight(RE::Actor* a_actor)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			return lists && std::ranges::any_of(lists->highActorHandles, [&](const RE::ActorHandle& a_handle) {
				const auto other = a_handle.get();
				if (!other || other.get() == a_actor || other->IsPlayerRef() || RemotePlayers::IsStandInId(other->GetFormID()) || other->IsPlayerTeammate() || other->IsDead() || other->IsDisabled() ||
					!SamePlace(a_actor, other.get())) {
					return false;
				}
				return other->IsInCombat() || (NpcSync::OthersCopy(other.get()) && other->AsActorState()->IsWeaponDrawn());
			});
		}

		RE::NiPointer<RE::Actor> NearestPlayer(RE::Actor* a_actor)
		{
			std::vector<RE::NiPointer<RE::Actor>> players;
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				players.emplace_back(player);
			}
			for (auto& [id, standIn] : RemotePlayers::StandIns()) {
				players.push_back(std::move(standIn));
			}
			RE::NiPointer<RE::Actor> nearest;
			float                    least = FLT_MAX;
			for (const auto& one : players) {
				if (!one || one->IsDead() || !SamePlace(a_actor, one.get())) {
					continue;
				}
				const auto away = a_actor->GetPosition().GetDistance(one->GetPosition());
				if (away < least && (away <= BESIDE || one->GetParentCell()->IsInteriorCell())) {
					least = away;
					nearest = one;
				}
			}
			return nearest;
		}

		// Whether a script would do something in the state it is in as somebody walks into its area.
		bool AnswersWalk(const Object& a_script)
		{
			const auto is = [](const IFunction* a_function, const char* a_name) { return a_function && PexRead::Same(a_function->GetName().c_str(), a_name); };
			for (auto type = a_script.GetTypeInfo(); type && type->IsLinkedValid() && !PexRead::Same(type->GetName(), "ObjectReference"); type = type->GetParent()) {
				const auto states = type->GetNamedStateIter();
				for (std::uint32_t s = 0; s < type->GetNumNamedStates(); ++s) {
					if (!PexRead::Same(states[s].name.c_str(), a_script.currentState.c_str())) {
						continue;
					}
					const auto functions = states[s].GetFuncIter();
					for (std::uint32_t f = 0; f < states[s].GetNumFuncs(); ++f) {
						if (is(functions[f].func.get(), "OnTriggerEnter")) {
							return true;
						}
					}
				}
				const auto functions = type->GetMemberFuncIter();
				for (std::uint32_t f = 0; f < type->GetNumMemberFuncs(); ++f) {
					if (is(functions[f].func.get(), "OnTriggerEnter")) {
						return true;
					}
				}
			}
			return false;
		}

		bool HoldsHim(const Object& a_script, RE::VMHandle a_him)
		{
			for (auto type = a_script.GetTypeInfo(); type && type->IsLinkedValid(); type = type->GetParent()) {
				const auto variables = type->GetVariableIter();
				for (std::uint32_t v = 0; v < type->GetNumVariables(); ++v) {
					const auto variable = a_script.GetVariable(variables[v].name);
					const auto object = variable && variable->IsObject() ? variable->GetObject() : nullptr;
					if (object && object->GetHandle() == a_him) {
						return true;
					}
				}
			}
			return false;
		}

		// An area of his place that nobody has walked into yet, whose script knows him (the hagraven of Hag's End is called so).
		bool AreaToCome(RE::Actor* a_actor)
		{
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto cell = a_actor->GetParentCell();
			if (!policy || !cell) {
				return false;
			}
			const auto him = policy->GetHandleForObject(a_actor->GetFormType(), a_actor);
			std::vector<RE::NiPointer<RE::TESObjectREFR>> areas;  // the cell is locked meanwhile, so their scripts are asked after it
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && !a_ref->IsDisabled() && !a_ref->IsDeleted() && !a_ref->As<RE::Actor>() && a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive)) {
					areas.emplace_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return std::ranges::any_of(areas, [&](const auto& a_area) {
				return std::ranges::any_of(ScriptsOf(a_area.get()), [&](const auto& a_script) { return HoldsHim(*a_script, him) && AnswersWalk(*a_script); });
			});
		}

		// A script's own function on him, as his script would call it.
		void Ask(RE::Actor* a_actor, const char* a_function, RE::BSScript::IFunctionArguments* a_arguments)
		{
			const auto vm = Internal::VirtualMachine::GetSingleton();
			auto       as = ScriptObjectOf(a_actor);
			if (vm && as) {
				RE::BSTSmartPointer<IStackCallbackFunctor> none;
				vm->DispatchMethodCall1(as, a_function, a_arguments, none);
			}
		}

		void Look(RE::Actor* a_actor, const RE::ObjectRefHandle& a_last, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			auto&      patient = patients[a_actor->GetFormID()];
			if (!player || !a_actor->Is3DLoaded() || a_actor->IsDead() || a_actor->IsDeleted() || a_actor->IsDisabled() || !NpcSync::RunsHere(a_actor) || !SamePlace(a_actor, player)) {
				(void)patient.Over(std::nullopt, a_now);
				return;
			}
			const auto hides = StandsAtRefuge(a_actor);
			if (!hides) {
				(void)patient.Over(std::nullopt, a_now);
				return;
			}
			const auto         last = a_last.get();
			BossRules::Waiting waiting{ .ghost = a_actor->IsGhost(), .hides = *hides, .fight = OthersFight(a_actor) };
			if (last) {
				const bool there = SamePlace(a_actor, last.get()) && a_actor->GetPosition().GetDistance(last->GetPosition()) <= BossRules::AT_PLACE;
				waiting.last = there ? BossRules::Last::kAtRefuge : BossRules::Last::kElsewhere;
			}
			if (waiting.last != BossRules::Last::kElsewhere && !waiting.fight) {
				waiting.toCome = AreaToCome(a_actor);
			}
			if (!patient.Over(BossRules::Patience(waiting), a_now)) {
				return;
			}
			const bool elsewhere = waiting.last == BossRules::Last::kElsewhere;
			const auto to = elsewhere ? last : RE::NiPointer<RE::TESObjectREFR>{ NearestPlayer(a_actor) };
			if (!to) {
				return;
			}
			++caughtUp;
			logs::info("Bosses: {:08X} is left at his refuge, and nothing here has him back: put {}", a_actor->GetFormID(),
				elsewhere ? "where our script last had him" : "beside the nearest player");
			const auto back = BossRules::BroughtOut(waiting);
			if (back.unghost) {
				Ask(a_actor, "SetGhost", RE::MakeFunctionArguments(false));
			}
			if (back.show) {
				Ask(a_actor, "SetAlpha", RE::MakeFunctionArguments(1.0f, false));
			}
			a_actor->MoveTo(to.get());
			(void)patient.Over(std::nullopt, a_now);
		}

		// The scripts on an actor that nobody has read yet are read, on another thread; their shapes are known after it.
		void ReadUnread(const std::vector<RE::BSTSmartPointer<Object>>& a_scripts)
		{
			std::vector<std::string> unread;
			{
				std::scoped_lock l{ lock };
				for (const auto& script : a_scripts) {
					const auto key = PexRead::Lowered(script->GetTypeInfo()->GetName());
					if (!shapes.contains(key) && asked.insert(key).second) {
						unread.push_back(key);
					}
				}
			}
			// Its parents are read with it, on that thread.
			WorldObjects::ReadScripts(std::move(unread), [](const std::string& a_type, const PexRead::Script*, double) { (void)ShapeOf(a_type.c_str()); });
		}

		void Free(const Stuck& a_one)
		{
			const auto own = a_one.own.get();
			const auto type = a_one.script->GetTypeInfo();
			const auto shape = Known(PexRead::Lowered(type->GetName()));
			const auto wait = shape ? BossRules::StuckIn(*shape, a_one.function, [&](const std::string& a_v) { return HoldsNone(*a_one.script, a_v); }) : nullptr;
			const auto base = own && wait ? BaseIn(*a_one.script, *shape) : nullptr;
			if (!base) {
				return;
			}
			// Out of the world in the moment it is there: nobody sees it, and the scan of the NPCs passes over it.
			const auto ref = own->PlaceObjectAtMe(base, false);
			const auto spare = ref ? ref->As<RE::Actor>() : nullptr;
			if (!spare) {
				return;
			}
			spare->Disable();
			spares.push_back({ spare->GetHandle() });
			const auto as = ScriptObjectOf(spare);
			if (!as) {
				return;
			}
			for (const auto& one : wait->placed) {
				if (HoldsNone(*a_one.script, one)) {
					Find(*a_one.script, one)->SetObject(as);
				}
			}
			++freed;
			logs::info("Bosses: {}'s {} waits for doubles that another game made: it is given one that is gone", type->GetName(), a_one.function);
		}
	}

	void Started() { active = true; }

	void Clear()
	{
		active = false;
		DeleteSpares(Clock::duration::zero(), true);  // the world goes on without us: none stays in it
		spares.clear();
		std::scoped_lock l{ lock };
		stuck.clear();  // (where our scripts had whom stays known: our world goes on)
	}

	void ForgetWorld()
	{
		spares.clear();
		patients.clear();
		std::scoped_lock l{ lock };
		stuck.clear();
		refuged.clear();
		early.Clear();
	}

	void Frame()
	{
		std::vector<Stuck> waiting;
		{
			std::scoped_lock l{ lock };
			waiting.swap(stuck);
		}
		for (const auto& one : waiting) {
			Free(one);
		}
		const auto now = Clock::now();
		const auto ui = RE::UI::GetSingleton();
		for (auto& one : spares) {
			one.age = BossRules::Aged(one.age, now - sparesSeen, ui && ui->GameIsPaused());
		}
		sparesSeen = now;
		DeleteSpares(SPARE_KEPT, false);
	}

	void BeforeSave() { DeleteSpares(SPARE_NEEDED, true); }

	bool LeavesOut(const Stack& a_stack, BossRules::Call a_call)
	{
		const auto* call = a_stack.top;
		const auto* caller = call ? call->previousFrame : nullptr;
		if ((!active.load(std::memory_order_relaxed) && a_call != BossRules::Call::kMove) || !caller || !caller->owningObjectType) {
			return false;
		}
		const auto own = OwnOf(caller->self);
		if (!own || own->IsPlayerRef()) {
			return false;
		}
		const auto target = call->self.IsObject() ? call->self.Unpack<RE::TESObjectREFR*>() : nullptr;
		const bool onOwn = target == own;
		const bool copy = NpcSync::OthersCopy(own);
		// The many calls that are none of this are out before a script is looked up.
		if (a_call == BossRules::Call::kPlace ? !copy : !onOwn || (!copy && a_call != BossRules::Call::kOut && a_call != BossRules::Call::kMove)) {
			return false;
		}
		if (a_call == BossRules::Call::kMove && !copy) {  // made: only noted, and no script is read for it on this thread
			const auto script = PexRead::Lowered(caller->owningObjectType->GetName());
			if (const auto known = Known(script); !known || !known->refuges.empty()) {
				NotePlace(own->GetFormID(), *call, script, known.has_value());
			}
			return false;
		}
		const auto* first = caller;
		while (first->previousFrame) {
			first = first->previousFrame;
		}
		const char* event = first->owningFunction ? first->owningFunction->GetName().c_str() : nullptr;
		const auto  shape = ShapeOf(caller->owningObjectType->GetName());
		if (a_call == BossRules::Call::kMove && !shape.refuges.empty()) {
			NotePlace(own->GetFormID(), *call, {}, true);
		}
		switch (BossRules::Judge(shape, a_call, { .onOwn = onOwn, .copy = copy, .ending = event && BossRules::IsEnding(event) })) {
		case BossRules::Answer::kLeaveOut:
			++(a_call == BossRules::Call::kPlace ? placed : left);
			return true;
		case BossRules::Answer::kTell:
			++jumps;
			Changes::Jumps(own->GetFormID());
			return false;
		case BossRules::Answer::kMake:
			break;
		}
		return false;
	}

	void Waits(const Stack& a_stack)
	{
		const auto* caller = a_stack.top ? a_stack.top->previousFrame : nullptr;
		if (!anyWaits.load(std::memory_order_relaxed) || !active.load(std::memory_order_relaxed) || !caller || !caller->owningObjectType || !caller->owningFunction) {
			return;
		}
		const auto shape = Known(PexRead::Lowered(caller->owningObjectType->GetName()));
		const auto object = shape && !shape->waits.empty() && caller->self.IsObject() ? caller->self.GetObject() : nullptr;
		const auto name = object ? caller->owningFunction->GetName().c_str() : nullptr;
		if (!name || !BossRules::StuckIn(*shape, name, [&](const std::string& a_v) { return HoldsNone(*object, a_v); })) {
			return;
		}
		const auto own = OwnOf(caller->self);
		if (!own) {
			return;
		}
		std::scoped_lock l{ lock };
		stuck.push_back({ RE::BSTSmartPointer<Object>{ object.get() }, own->GetHandle(), name });
	}

	bool Shaped(RE::Actor* a_actor)
	{
		if (!active.load(std::memory_order_relaxed) || !a_actor) {
			return false;
		}
		const auto scripts = ScriptsOf(a_actor);
		ReadUnread(scripts);
		return std::ranges::any_of(scripts, [](const auto& a_script) {
			const auto known = Known(PexRead::Lowered(a_script->GetTypeInfo()->GetName()));
			return known && known->Any();
		});
	}

	void Struck(RE::Actor* a_actor)
	{
		const auto vm = Internal::VirtualMachine::GetSingleton();
		if (!active.load(std::memory_order_relaxed) || !vm || !a_actor || !NpcSync::RunsHere(a_actor)) {
			return;
		}
		const auto scripts = ScriptsOf(a_actor);
		ReadUnread(scripts);
		for (const auto& script : scripts) {
			const std::string type = script->GetTypeInfo()->GetName();
			const auto        known = Known(PexRead::Lowered(type));
			if (!known || !known->calls) {
				continue;
			}
			// To this script alone, and the version of its state, as an event's is (+14B3FF0; SE +125B000; see Altars.cpp).
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			if (vm->DispatchMethodCall2(script->GetHandle(), RE::BSFixedString{ type.c_str() }, "OnHit",
					RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton()), static_cast<RE::TESForm*>(nullptr),
						static_cast<RE::BGSProjectile*>(nullptr), false, false, false, false),
					none) &&
				struck.fetch_add(1, std::memory_order_relaxed) == 0) {
				logs::info("Bosses: a friend struck {:08X}: {} is told of the player's blow", a_actor->GetFormID(), type);
			}
		}
	}

	bool AtRefuge(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		{
			std::scoped_lock l{ lock };
			if (!refuged.contains(a_actor->GetFormID())) {
				return false;
			}
		}
		return StandsAtRefuge(a_actor).has_value();
	}

	void Tend()
	{
		const auto now = Clock::now();
		const auto ui = RE::UI::GetSingleton();
		if (now < nextLook || !LocalPlayer::InWorld() || !ui || ui->GameIsPaused()) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		played += LOOK_EVERY;
		if (const auto lists = RE::ProcessLists::GetSingleton(); lists && now >= nextFind) {
			nextFind = now + FIND_EVERY;
			for (const auto& handle : lists->highActorHandles) {
				const auto actor = handle.get();
				if (!actor || actor->IsDead()) {
					continue;
				}
				const auto scripts = ScriptsOf(actor.get());
				ReadUnread(scripts);
				for (const auto& script : scripts) {
					const auto type = PexRead::Lowered(script->GetTypeInfo()->GetName());
					const auto known = Known(type);
					if (!known || known->refuges.empty()) {
						continue;
					}
					std::scoped_lock l{ lock };
					const auto       moved = early.Take(actor->GetFormID(), type);
					if (refuged.size() < MAX_REFUGED) {
						refuged.try_emplace(actor->GetFormID(), moved.value_or(RE::ObjectRefHandle{}));
					}
				}
			}
		}
		std::map<RE::FormID, RE::ObjectRefHandle> all;
		{
			std::scoped_lock l{ lock };
			all = refuged;
		}
		for (const auto& [id, last] : all) {
			if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
				Look(actor, last, played);
			}
		}
	}

	bool IsDouble(RE::FormID a_base)
	{
		const auto lists = RE::ProcessLists::GetSingleton();
		if (!active.load(std::memory_order_relaxed) || !lists || a_base == 0) {
			return false;
		}
		for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
			for (const auto& handle : *handles) {
				const auto actor = handle.get();
				if (!actor) {
					continue;
				}
				for (const auto& script : ScriptsOf(actor.get())) {
					const auto shape = Known(PexRead::Lowered(script->GetTypeInfo()->GetName()));
					const auto base = shape && shape->places && script->IsInitialized() ? BaseIn(*script, *shape) : nullptr;
					if (base && base->GetFormID() == a_base) {
						return true;
					}
				}
			}
		}
		return false;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			std::scoped_lock l{ lock };
			return std::format("active={} known={} out={} placed={} jumps={} freed={} caughtup={} struck={} spares={}", active ? 1 : 0, shapes.size(), left.load(), placed.load(), jumps.load(), freed.load(), caughtUp.load(), struck.load(),
				spares.size());
		}
		std::uint32_t id = 0;
		const auto    end = words[0].data() + words[0].size();
		const auto    read = std::from_chars(words[0].data(), end, id, 16);
		const auto    actor = read.ec == std::errc{} && read.ptr == end ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
		if (!actor) {
			return "error: usage: bosses [<form id of an actor>]";
		}
		auto out = std::format("id={:08X} copy={} disabled={} ghost={} dead={}", id, NpcSync::OthersCopy(actor) ? 1 : 0, actor->IsDisabled() ? 1 : 0, actor->IsGhost() ? 1 : 0,
			actor->IsDead() ? 1 : 0);
		for (const auto& script : ScriptsOf(actor)) {
			const auto type = script->GetTypeInfo()->GetName();
			if (const auto shape = ShapeOf(type); shape.Any() || shape.partly) {
				out += std::format(" script={} jumps={} hides={} refuges={} places={} partly={} calls={}", type, shape.jumps ? 1 : 0, shape.hides ? 1 : 0, shape.refuges.size(), shape.places ? 1 : 0, shape.partly ? 1 : 0, shape.calls ? 1 : 0);
			}
		}
		return out;
	}
}
