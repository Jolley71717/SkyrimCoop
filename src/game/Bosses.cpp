#include "game/Bosses.h"

#include "DevLine.h"
#include "game/Changes.h"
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

		// A boss with a refuge (BossRules::Shape): where our script last moved him, made or left out, and whether another game has run him.
		struct Refuged
		{
			RE::ObjectRefHandle last;
			bool                others = false;
		};
		constexpr std::size_t             MAX_REFUGED = 64;
		std::map<RE::FormID, Refuged>     refuged;  // under lock
		constexpr auto                    LOOK_AGAIN = std::chrono::seconds(5);
		std::map<RE::FormID, Clock::time_point> looked;  // main thread: copies looked at for such a script, and when to look again
		constexpr float                   BESIDE = 10000.0f;  // a player he may be put beside, out of doors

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

		// Our script moves one who has a refuge, whether it is made or left out.
		void NotePlace(RE::FormID a_own, const StackFrame& a_call)
		{
			const auto& to = a_call.GetStackFrameVariable(0, a_call.GetPageForFrame());
			const auto  place = to.IsObject() ? to.Unpack<RE::TESObjectREFR*>() : nullptr;
			if (!place) {
				return;
			}
			std::scoped_lock l{ lock };
			if (refuged.size() < MAX_REFUGED || refuged.contains(a_own)) {
				refuged[a_own].last = place->GetHandle();
			}
		}

		std::optional<Refuged> RefugedOf(RE::FormID a_id)
		{
			std::scoped_lock l{ lock };
			const auto       it = refuged.find(a_id);
			return it == refuged.end() ? std::nullopt : std::optional{ it->second };
		}

		bool SamePlace(const RE::TESObjectREFR* a_one, const RE::TESObjectREFR* a_other)
		{
			const auto cell = a_one->GetParentCell();
			const auto other = a_other->GetParentCell();
			return cell && other && (cell == other || (cell->IsExteriorCell() && other->IsExteriorCell() && a_one->GetWorldspace() == a_other->GetWorldspace()));
		}

		bool StandsAtRefuge(RE::Actor* a_actor)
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
						return true;
					}
				}
			}
			return false;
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

		// Another game ran him, and now this one does, or it is alone. False: he is still to be put somewhere.
		bool AfterRunner(RE::Actor* a_actor, const Refuged& a_one)
		{
			if (a_actor->IsDead() || a_actor->IsDeleted()) {
				return true;
			}
			const auto           last = a_one.last.get();
			std::optional<float> away;
			if (last) {
				away = SamePlace(a_actor, last.get()) ? a_actor->GetPosition().GetDistance(last->GetPosition()) : FLT_MAX;
			}
			const auto goes = BossRules::AfterRunner(StandsAtRefuge(a_actor), away);
			if (goes == BossRules::Goes::kStays) {
				return true;
			}
			const auto to = goes == BossRules::Goes::kLast ? last : RE::NiPointer<RE::TESObjectREFR>{ NearestPlayer(a_actor) };
			if (!to) {
				return false;
			}
			++caughtUp;
			logs::info("Bosses: {:08X} was left at his refuge by the game that ran him: put {}", a_actor->GetFormID(),
				goes == BossRules::Goes::kLast ? "where our script last had him" : "beside the nearest player");
			a_actor->MoveTo(to.get());
			return true;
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
		// Alone from here on: whom another game ran and left at his refuge no script but ours has back.
		std::map<RE::FormID, Refuged> all;
		{
			std::scoped_lock l{ lock };
			all = refuged;
		}
		for (const auto& [id, one] : all) {
			if (const auto actor = one.others ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr) {
				(void)AfterRunner(actor, one);
			}
		}
		DeleteSpares(Clock::time_point::max());  // the world goes on without us: none stays in it
		ForgetWorld();
	}

	void ForgetWorld()
	{
		spares.clear();
		looked.clear();
		std::scoped_lock l{ lock };
		stuck.clear();
		refuged.clear();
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
		if (a_call == BossRules::Call::kPlace ? !copy : !onOwn || (!copy && a_call != BossRules::Call::kOut && a_call != BossRules::Call::kMove)) {
			return false;
		}
		const auto* first = caller;
		while (first->previousFrame) {
			first = first->previousFrame;
		}
		const char* event = first->owningFunction ? first->owningFunction->GetName().c_str() : nullptr;
		const auto  shape = ShapeOf(caller->owningObjectType->GetName());
		if (a_call == BossRules::Call::kMove && !shape.refuges.empty()) {
			NotePlace(own->GetFormID(), *call);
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

	void RunBy(RE::Actor* a_actor, bool a_us, bool a_other)
	{
		if (!active.load(std::memory_order_relaxed) || !a_actor || a_us == a_other) {
			return;  // nobody runs him: his next runner sees to him
		}
		const auto id = a_actor->GetFormID();
		const auto one = RefugedOf(id);
		if (a_us) {
			if (one && one->others && AfterRunner(a_actor, *one)) {
				std::scoped_lock l{ lock };
				if (const auto it = refuged.find(id); it != refuged.end()) {
					it->second.others = false;
				}
			}
			return;
		}
		if (one && one->others) {
			return;
		}
		if (!one) {  // no move of our script's yet: does he have such a one?
			const auto now = Clock::now();
			auto&      again = looked[id];
			if (now < again) {
				return;
			}
			again = now + LOOK_AGAIN;
			(void)Shaped(a_actor);  // has those not read yet read
			if (!std::ranges::any_of(ScriptsOf(a_actor), [](const auto& a_script) {
					const auto shape = Known(PexRead::Lowered(a_script->GetTypeInfo()->GetName()));
					return shape && !shape->refuges.empty();
				})) {
				return;
			}
		}
		std::scoped_lock l{ lock };
		if (refuged.size() < MAX_REFUGED || refuged.contains(id)) {
			refuged[id].others = true;
		}
	}

	bool AtRefuge(RE::Actor* a_actor)
	{
		return active.load(std::memory_order_relaxed) && a_actor && RefugedOf(a_actor->GetFormID()) && StandsAtRefuge(a_actor);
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
				out += std::format(" script={} jumps={} hides={} refuges={} places={} partly={}", type, shape.jumps ? 1 : 0, shape.hides ? 1 : 0, shape.refuges.size(), shape.places ? 1 : 0, shape.partly ? 1 : 0);
			}
		}
		return out;
	}
}
