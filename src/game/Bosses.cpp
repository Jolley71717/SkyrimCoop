#include "game/Bosses.h"

#include "DevLine.h"
#include "game/Changes.h"
#include "game/NpcSync.h"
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

		constexpr auto SPARE_KEPT = std::chrono::seconds(30);
		constexpr auto SPARE_NEEDED = std::chrono::seconds(5);  // its script asks each second whether it is gone

		std::atomic<bool> active{ false };
		std::atomic<bool> anyWaits{ false };  // a script that may wait for ever is known

		std::mutex                              lock;    // the shapes, those being read and those stuck; never held as a file is read
		std::map<std::string, BossRules::Shape> shapes;  // by type, lowered; never taken out
		std::set<std::string>                   asked;   // being read

		struct Spare
		{
			RE::ActorHandle   actor;
			Clock::time_point until;
		};
		std::vector<Spare> spares;  // main thread

		// A script found waiting for doubles there never were here: seen to in Frame, while it waits.
		struct Stuck
		{
			RE::BSTSmartPointer<Object> script;
			RE::ActorHandle             own;
			std::string                 function;
		};
		std::vector<Stuck> stuck;  // under lock

		// Where the scripts of copies would have moved them, in order, till this game runs one (BossRules::MissedMove).
		constexpr std::size_t MAX_PLACES = 4, MAX_LEFT = 32;
		std::map<RE::FormID, std::vector<RE::ObjectRefHandle>> places;  // under lock

		std::atomic<std::uint64_t> left{ 0 }, placed{ 0 }, jumps{ 0 }, freed{ 0 }, caughtUp{ 0 };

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
			if (fresh && shape.Any()) {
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

		// The scripts on an actor and on the aliases it is in.
		std::vector<RE::BSTSmartPointer<Object>> ScriptsOf(RE::Actor* a_actor)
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

		// Those whose time is up by a_at.
		void DeleteSpares(Clock::time_point a_at)
		{
			std::erase_if(spares, [&](const Spare& a_one) {
				if (a_at < a_one.until) {
					return false;
				}
				if (const auto actor = a_one.actor.get()) {
					actor->SetDelete(true);
				}
				return true;
			});
		}

		// A copy's script moves him, and it is left out.
		void NotePlace(RE::FormID a_own, const StackFrame& a_call)
		{
			const auto& to = a_call.GetStackFrameVariable(0, a_call.GetPageForFrame());
			const auto  place = to.IsObject() ? to.Unpack<RE::TESObjectREFR*>() : nullptr;
			if (!place) {
				return;
			}
			std::scoped_lock l{ lock };
			if (places.size() >= MAX_LEFT && !places.contains(a_own)) {
				return;
			}
			auto& list = places[a_own];
			if (list.size() >= MAX_PLACES) {
				list.erase(list.begin());
			}
			list.push_back(place->GetHandle());
		}

		// Those this game runs by now are put where their script here had them last, if they were left at a place before that.
		void CatchUp()
		{
			std::map<RE::FormID, std::vector<RE::ObjectRefHandle>> ours;
			{
				std::scoped_lock l{ lock };
				for (auto it = places.begin(); it != places.end();) {
					const auto own = RE::TESForm::LookupByID<RE::Actor>(it->first);
					if (own && NpcSync::OthersCopy(own)) {
						++it;
						continue;
					}
					if (own && !own->IsDead() && !own->IsDeleted()) {
						ours.insert(*it);
					}
					it = places.erase(it);
				}
			}
			for (const auto& [id, list] : ours) {
				const auto         own = RE::TESForm::LookupByID<RE::Actor>(id);
				std::vector<float> away;
				for (const auto& handle : list) {
					const auto place = handle.get();
					away.push_back(place && place->GetParentCell() ? own->GetPosition().GetDistance(place->GetPosition()) : FLT_MAX);
				}
				const auto last = list.back().get();
				if (last && BossRules::MissedMove(away)) {
					++caughtUp;
					logs::info("Bosses: {:08X} is ours to run now, and stands where his last runner's script had left him: put where ours has him", id);
					own->MoveTo(last.get());
				}
			}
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
			spares.push_back({ spare->GetHandle(), Clock::now() + SPARE_KEPT });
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
		DeleteSpares(Clock::time_point::max());  // the world goes on without us: none stays in it
		ForgetWorld();
	}

	void ForgetWorld()
	{
		spares.clear();
		std::scoped_lock l{ lock };
		stuck.clear();
		places.clear();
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
		CatchUp();
		DeleteSpares(Clock::now());
	}

	void BeforeSave() { DeleteSpares(Clock::now() + SPARE_KEPT - SPARE_NEEDED); }

	bool LeavesOut(const Stack& a_stack, BossRules::Call a_call)
	{
		const auto* call = a_stack.top;
		const auto* caller = call ? call->previousFrame : nullptr;
		if (!active.load(std::memory_order_relaxed) || !caller || !caller->owningObjectType) {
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
		if (a_call == BossRules::Call::kPlace ? !copy : !onOwn || (!copy && a_call != BossRules::Call::kOut)) {
			return false;
		}
		const auto* first = caller;
		while (first->previousFrame) {
			first = first->previousFrame;
		}
		const char* event = first->owningFunction ? first->owningFunction->GetName().c_str() : nullptr;
		const auto  shape = ShapeOf(caller->owningObjectType->GetName());
		switch (BossRules::Judge(shape, a_call, { .onOwn = onOwn, .copy = copy, .ending = event && BossRules::IsEnding(event) })) {
		case BossRules::Answer::kLeaveOut:
			++(a_call == BossRules::Call::kPlace ? placed : left);
			if (a_call == BossRules::Call::kMove) {
				NotePlace(own->GetFormID(), *call);
			}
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
		bool                     shaped = false;
		std::vector<std::string> unread;
		for (const auto& script : ScriptsOf(a_actor)) {
			const auto key = PexRead::Lowered(script->GetTypeInfo()->GetName());
			if (const auto known = Known(key)) {
				shaped = shaped || known->Any();
				continue;
			}
			std::scoped_lock l{ lock };
			if (asked.insert(key).second) {
				unread.push_back(key);
			}
		}
		// Its parents are read with it, on that thread.
		WorldObjects::ReadScripts(std::move(unread), [](const std::string& a_type, const PexRead::Script*, double) { (void)ShapeOf(a_type.c_str()); });
		return shaped;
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
			return std::format("active={} known={} out={} placed={} jumps={} freed={} caughtup={} spares={}", active ? 1 : 0, shapes.size(), left.load(), placed.load(), jumps.load(), freed.load(), caughtUp.load(),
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
				out += std::format(" script={} jumps={} hides={} places={} partly={}", type, shape.jumps ? 1 : 0, shape.hides ? 1 : 0, shape.places ? 1 : 0, shape.partly ? 1 : 0);
			}
		}
		return out;
	}
}
