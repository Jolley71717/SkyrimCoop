#include "game/PuzzleStates.h"

#include "Config.h"
#include "DevLine.h"
#include "FormIds.h"
#include "MainThread.h"
#include "game/LocalPlayer.h"
#include "game/PexRead.h"
#include "game/PuzzleScripts.h"
#include "game/PuzzleShare.h"
#include "game/RefRules.h"
#include "game/Traps.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

#undef GetObject  // the Windows headers' name for another call

namespace PuzzleStates
{
	namespace
	{
		using namespace PuzzleShare;
		using PuzzleScripts::Shape;

		Settling            settling;
		Following           following;
		std::optional<bool> writeAnyway;  // the developer channel's
		bool                saidUnknown = false;
		Pace                pace;

		struct Counts
		{
			std::uint64_t said = 0;
			std::uint64_t heard = 0;
			std::uint64_t same = 0;
			std::uint64_t written = 0;
			std::uint64_t kept = 0;   // would have been written, and the switch is off
			std::uint64_t never = 0;
			std::uint64_t moved = 0;    // on here with no use, and said so
		} counts;

		// The script machine's stacks, frozen flags and lists of timed updates lie where they are read in these two alone, as far
		// as is proven (both: allRunningStacks at +9320; SkyrimVM's flag and its lists' lock at +690 and +724 in 1.7.104, +680 and +714 in 1.5.97).
		bool Known()
		{
			const auto version = REL::Module::get().version();
			return version == SKSE::RUNTIME_SSE_1_7_104 || version == SKSE::RUNTIME_SSE_1_5_97;
		}
		bool Writes() { return Known() && writeAnyway.value_or(Config::Get().writePuzzles); }

		// ---- what a script's code says, read once on the thread that reads scripts ----

		std::mutex                                  shapesLock;
		std::map<std::string, std::optional<Shape>> shapes;  // by type, in small letters; none: being read. An entry is never taken out

		// None while it is being read. What it hands out stays where it is.
		const Shape* ShapeOf(std::string_view a_type)
		{
			auto key = PexRead::Lowered(a_type);
			{
				std::lock_guard guard{ shapesLock };
				const auto [it, added] = shapes.try_emplace(key);
				if (!added) {
					return it->second ? &*it->second : nullptr;
				}
			}
			WorldObjects::OnReader([key = std::move(key)] {
				auto            shape = PuzzleScripts::Of(key, [](std::string_view a_name) { return WorldObjects::ScriptFile(a_name); });
				std::lock_guard guard{ shapesLock };
				shapes[key] = std::move(shape);
			});
			return nullptr;
		}

		// ---- the group a thing belongs to ----

		RE::TESObjectREFR* Find(std::uint32_t a_id) { return a_id != 0 && !FormIds::IsRuntime(a_id) ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr; }

		bool Loaded(const RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref && !a_ref->IsDeleted() ? a_ref->GetParentCell() : nullptr;
			return cell && cell->IsAttached();
		}

		// Whether how it stands is nobody else's word: a door's, a trap's, a trigger area's, an altar's and what holds an item (Held) are.
		bool May(RE::TESObjectREFR* a_ref)
		{
			return a_ref && RefRules::Shareable(a_ref->GetFormID()) && !a_ref->IsDeleted() && a_ref->GetBaseObject() && !a_ref->Is(RE::FormType::ActorCharacter) &&
			       !a_ref->GetBaseObject()->Is(RE::FormType::Door) && !a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive) && !Traps::IsTrap(a_ref) &&
			       WorldObjects::AltarOf(a_ref).named.empty() && !WorldObjects::HeldAt(a_ref);
		}

		struct Bound
		{
			RE::TESObjectREFR* ref = nullptr;
			RE::VMHandle       handle = 0;
		};

		RE::BSScript::Internal::VirtualMachine* Machine() { return RE::BSScript::Internal::VirtualMachine::GetSingleton(); }

		std::vector<Bound> Handles(const std::vector<RE::TESObjectREFR*>& a_refs)
		{
			std::vector<Bound> out;
			const auto         vm = Machine();
			const auto         policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			for (const auto ref : a_refs) {
				const auto handle = policy ? policy->GetHandleForObject(ref->GetFormType(), ref) : 0;
				if (policy && handle != policy->EmptyHandle()) {
					out.push_back({ ref, handle });
				}
			}
			return out;
		}

		// a_do with each script bound to a thing, under the lock on the bound scripts, which the caller holds.
		template <class Do>
		void EachScript(RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMHandle a_handle, Do a_do)
		{
			const auto it = a_vm.attachedScripts.find(a_handle);
			if (it == a_vm.attachedScripts.end()) {
				return;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				if (object && object->GetTypeInfo() && object->GetTypeInfo()->GetName()) {
					a_do(*object);
				}
			}
		}

		// a_do with each variable of a script, its own type's first, then those it extends; a name that comes again is the first's.
		template <class Do>
		void EachVariable(RE::BSScript::Object& a_object, Do a_do)
		{
			std::set<std::string> seen;
			for (auto type = a_object.GetTypeInfo(); type; type = type->GetParent()) {
				const auto vars = type->GetVariableIter();
				for (std::uint32_t i = 0; vars && i < type->GetNumVariables(); ++i) {
					if (const char* name = vars[i].name.c_str(); name && seen.insert(PexRead::Lowered(name)).second) {
						if (const auto value = a_object.GetVariable(vars[i].name)) {
							a_do(std::string_view{ name }, *value);
						}
					}
				}
			}
		}

		bool Scripted(RE::TESObjectREFR* a_ref)
		{
			const auto bound = Handles({ a_ref });
			if (bound.empty()) {
				return false;
			}
			bool                any = false;
			RE::BSSpinLockGuard guard{ Machine()->attachedScriptsLock };
			EachScript(*Machine(), bound[0].handle, [&](RE::BSScript::Object&) { any = true; });
			return any;
		}

		// The thing used and what lies one step from it: what it is linked to, and the references its scripts' variables name. None while
		// one of them that has scripts is not loaded.
		std::vector<RE::TESObjectREFR*> Members(RE::TESObjectREFR* a_ref, bool& a_notNow)
		{
			std::vector<RE::TESObjectREFR*> out;
			const auto                      add = [&](RE::TESObjectREFR* a_one) {
				if (!a_one || std::ranges::find(out, a_one) != out.end()) {
					return;
				}
				Facts facts{ .may = May(a_one), .loaded = Loaded(a_one) };
				facts.scripted = facts.may && !facts.loaded && Scripted(a_one);
				const auto member = MemberOf(facts);
				if (member == Member::kIn) {
					out.push_back(a_one);
				}
				a_notNow = a_notNow || member == Member::kNotNow;
			};
			add(a_ref);
			if (out.empty()) {
				return out;
			}
			if (const auto links = a_ref->extraList.GetByType<RE::ExtraLinkedRef>()) {
				for (const auto& link : links->linkedRefs) {
					add(link.refr);
				}
			}
			std::vector<RE::TESObjectREFR*> named;
			if (const auto own = Handles({ a_ref }); !own.empty()) {
				RE::BSSpinLockGuard guard{ Machine()->attachedScriptsLock };
				EachScript(*Machine(), own[0].handle, [&](RE::BSScript::Object& a_object) {
					EachVariable(a_object, [&](std::string_view, RE::BSScript::Variable& a_value) {
						if (a_value.IsObject()) {
							const auto form = a_value.Unpack<RE::TESForm*>();
							if (const auto ref = form ? form->As<RE::TESObjectREFR>() : nullptr) {
								named.push_back(ref);
							}
						}
					});
				});
			}
			for (const auto ref : named) {
				add(ref);
			}
			return out;
		}

		// ---- the script machine at rest ----

		// Whether a timed update of one of them waits: it would come upon what was written, so the group is left alone.
		bool UpdateWaits(const std::vector<Bound>& a_bound)
		{
			auto&      data = RE::SkyrimVM::GetSingleton()->GetVMRuntimeData();
			const auto waits = [&](const auto& a_list) {
				return std::ranges::any_of(a_list, [&](const auto& a_entry) { return a_entry && std::ranges::find(a_bound, a_entry->handle, &Bound::handle) != a_bound.end(); });
			};
			RE::BSSpinLockGuard guard{ data.queuedOnUpdateEventLock };
			return waits(data.queuedOnUpdateEvents) || waits(data.queuedOnUpdateGameEvents);
		}

		// Under the lock on the bound scripts: none of a_bound's scripts is held or at work anywhere, and the machine isn't
		// freezing for a save. The running stacks have the frozen ones, those in a wait and the events not begun yet: a stack with no
		// frame doesn't say whose it is, so while there is one nothing is at rest.
		bool AtRest(RE::BSScript::Internal::VirtualMachine& a_vm, const std::vector<Bound>& a_bound)
		{
			if (RE::SkyrimVM::GetSingleton()->GetVMRuntimeData().isFrozen != 0 || a_vm.freezeState.underlying() != 0) {
				return false;
			}
			bool rest = true;
			for (const auto& bound : a_bound) {
				EachScript(a_vm, bound.handle, [&](RE::BSScript::Object& a_object) { rest = rest && a_object.lockStructure == nullptr; });
			}
			if (!rest) {
				return false;
			}
			RE::BSSpinLockGuard guard{ a_vm.runningStacksLock };
			for (const auto& [id, stack] : a_vm.allRunningStacks) {
				if (!stack || !stack->top) {
					return false;
				}
				for (auto frame = stack->top; frame; frame = frame->previousFrame) {
					if (frame->self.IsObject()) {
						const auto self = frame->self.GetObject();
						if (self && std::ranges::find(a_bound, self->GetHandle(), &Bound::handle) != a_bound.end()) {
							return false;
						}
					}
				}
			}
			return true;
		}

		Here HereOf(RE::BSScript::Object& a_object)
		{
			Here out;
			out.now.type = Protocol::PuzzleName(a_object.GetTypeInfo()->GetName());
			out.now.state = a_object.currentState.empty() ? std::string{} : Protocol::PuzzleName(a_object.currentState.c_str());
			for (auto type = a_object.GetTypeInfo(); type; type = type->GetParent()) {
				const auto states = type->GetNamedStateIter();
				for (std::uint32_t i = 0; states && i < type->GetNumNamedStates(); ++i) {
					if (!states[i].name.empty()) {
						out.states.insert(PexRead::Lowered(states[i].name.c_str()));
					}
				}
			}
			EachVariable(a_object, [&](std::string_view a_name, RE::BSScript::Variable& a_value) {
				auto name = Protocol::PuzzleName(a_name);
				if (a_value.IsBool()) {
					out.now.values.push_back(PuzzleValue::Of(std::move(name), a_value.GetBool()));
				} else if (a_value.IsInt()) {
					out.now.values.push_back(PuzzleValue::Of(std::move(name), a_value.GetSInt()));
				} else if (a_value.IsFloat() && std::isfinite(a_value.GetFloat())) {
					out.now.values.push_back(PuzzleValue::Of(std::move(name), a_value.GetFloat()));
				}
			});
			return out;
		}

		enum class Reading : std::uint8_t
		{
			kRead,
			kAtWork,  // or its code is still being read
			kNone,    // nothing of it can be shared
		};
		const char* ReadingName(Reading a_r) { return a_r == Reading::kRead ? "read" : a_r == Reading::kAtWork ? "atwork" : "none"; }

		// What is shared of each script of a_here (PuzzleScripts), by its own code and that of the others with it. a_used stays, with
		// nothing of it shared too: the session takes a word only from one who used a thing of it.
		Reading Sort(std::vector<HerePart>& a_here, std::uint32_t a_used = 0)
		{
			std::vector<const Shape*> all;
			bool                      reading = false;
			for (const auto& part : a_here) {
				for (const auto& script : part.scripts) {
					const auto shape = ShapeOf(script.now.type);
					reading = reading || !shape;
					all.push_back(shape);
				}
			}
			if (reading) {
				return Reading::kAtWork;
			}
			if (std::ranges::any_of(all, [](const Shape* a_s) { return !a_s->readable || a_s->keeps || a_s->acts; })) {
				return Reading::kNone;  // the others may go by it: a part of a group is wrong
			}
			std::size_t at = 0;
			bool        any = false;
			for (auto& part : a_here) {
				for (auto& script : part.scripts) {
					script.shared = PuzzleScripts::SharedOf(*all[at], all);
					script.starts = all[at]->starts;
					any = any || !script.shared.empty() || !script.states.empty();
					++at;
				}
				if (part.ref != a_used) {
					std::erase_if(part.scripts, [](const Here& a_s) { return a_s.shared.empty() && a_s.states.empty(); });
				}
			}
			std::erase_if(a_here, [](const HerePart& a_part) { return a_part.scripts.empty(); });
			return any ? Reading::kRead : Reading::kNone;
		}

		std::vector<HerePart> HereUnderLock(RE::BSScript::Internal::VirtualMachine& a_vm, const std::vector<Bound>& a_bound)
		{
			std::vector<HerePart> out;
			for (const auto& bound : a_bound) {
				HerePart part{ .ref = bound.ref->GetFormID() };
				EachScript(a_vm, bound.handle, [&](RE::BSScript::Object& a_object) { part.scripts.push_back(HereOf(a_object)); });
				if (!part.scripts.empty()) {
					out.push_back(std::move(part));
				}
			}
			return out;
		}

		// Said once for each thing: its puzzle is not shared for a number no message holds.
		void TellNumber(std::uint32_t a_used, const PuzzleGroup& a_group)
		{
			static std::mutex              toldLock;
			static std::set<std::uint32_t> told;
			for (const auto& part : a_group.parts) {
				for (const auto& script : part.scripts) {
					for (const auto& value : script.values) {
						if (value.kind != PuzzleValue::kFloat || Protocol::PuzzleRealFits(value.real)) {
							continue;
						}
						const std::string& variable = value.name;
						std::lock_guard guard{ toldLock };
						if (told.insert(a_used).second) {
							logs::warn("Puzzles: {:08X} is not shared: {} of {} on {:08X} is {}, more than is sent", a_used, variable, script.type, part.ref, value.real);
						}
						return;
					}
				}
			}
		}

		// The group of a thing our player used, as it stands. a_rest: only while it is at rest.
		Reading ReadGroup(RE::TESObjectREFR* a_ref, PuzzleGroup& a_group, bool a_rest = true)
		{
			bool       notNow = false;
			const auto members = Members(a_ref, notNow);
			if (notNow) {
				return Reading::kAtWork;
			}
			const auto bound = Handles(members);
			if (bound.empty() || !RE::SkyrimVM::GetSingleton()) {
				return Reading::kNone;
			}
			if (a_rest && UpdateWaits(bound)) {
				return Reading::kAtWork;
			}
			std::vector<HerePart> here;
			{
				auto&               vm = *Machine();
				RE::BSSpinLockGuard guard{ vm.attachedScriptsLock };
				if (a_rest && !AtRest(vm, bound)) {
					return Reading::kAtWork;
				}
				here = HereUnderLock(vm, bound);
			}
			if (std::ranges::find(here, a_ref->GetFormID(), &HerePart::ref) == here.end()) {
				return Reading::kNone;  // no script of its own: no word can be told to follow its use
			}
			if (const auto sorted = Sort(here, a_ref->GetFormID()); sorted != Reading::kRead) {
				return sorted;
			}
			a_group.parts.clear();
			for (auto& one : here) {
				PuzzlePart part{ .ref = one.ref, .cell = WorldRecord::CellOf(Find(one.ref)) };
				for (auto& script : one.scripts) {
					std::erase_if(script.now.values, [&](const PuzzleValue& a_v) { return !script.shared.contains(PexRead::Lowered(a_v.name)); });
					part.scripts.push_back(std::move(script.now));
				}
				a_group.parts.push_back(std::move(part));
			}
			if (!Protocol::PuzzleFits(a_group)) {
				TellNumber(a_ref->GetFormID(), a_group);
				return Reading::kNone;
			}
			return Reading::kRead;
		}

		// A word written into the scripts, each value and state as Judge found it can be. Under the lock on the bound scripts,
		// which it was judged under.
		void Write(RE::BSScript::Internal::VirtualMachine& a_vm, const PuzzleGroup& a_word, const std::vector<Bound>& a_bound)
		{
			for (const auto& bound : a_bound) {
				const auto part = a_word.Find(bound.ref->GetFormID());
				if (!part) {
					continue;
				}
				EachScript(a_vm, bound.handle, [&](RE::BSScript::Object& a_object) {
					const auto script = std::ranges::find_if(part->scripts, [&](const PuzzleScript& a_s) { return PexRead::Same(a_s.type, a_object.GetTypeInfo()->GetName()); });
					if (script == part->scripts.end()) {
						return;
					}
					EachVariable(a_object, [&](std::string_view a_name, RE::BSScript::Variable& a_value) {
						const auto value = ValueOf(*script, a_name);
						if (!value) {
							return;
						}
						// engine-direct: no engine setter exists for a script's plain variable alone; the save loader writes them raw too, +148E8A0
						if (value->kind == PuzzleValue::kBool && a_value.IsBool()) {
							a_value.SetBool(value->whole != 0);
						} else if (value->kind == PuzzleValue::kInt && a_value.IsInt()) {
							a_value.SetSInt(value->whole);
						} else if (value->kind == PuzzleValue::kFloat && a_value.IsFloat()) {
							a_value.SetFloat(value->real);
						}
					});
					// engine-direct: GotoState would run the states' events again, which this world has had; the loader's raw write, +148E8A0
					a_object.currentState = RE::BSFixedString{ script->state.c_str() };
				});
			}
		}

		// A word on a group whose things are all in: made here, or none yet while one is at work.
		std::optional<Verdict> Make(const PuzzleGroup& a_word)
		{
			std::vector<RE::TESObjectREFR*> refs;
			for (const auto& part : a_word.parts) {
				const auto ref = Find(part.ref);
				if (!May(ref) || !Loaded(ref)) {
					return Verdict::kNever;
				}
				refs.push_back(ref);
			}
			const auto bound = Handles(refs);
			if (bound.size() != refs.size() || !RE::SkyrimVM::GetSingleton()) {
				return Verdict::kNever;
			}
			// Which variables are shared goes by the scripts' types, read ahead of the lock the word is judged and written under.
			std::vector<HerePart> sorted;
			{
				RE::BSSpinLockGuard guard{ Machine()->attachedScriptsLock };
				sorted = HereUnderLock(*Machine(), bound);
			}
			if (const auto read = Sort(sorted); read != Reading::kRead) {
				return read == Reading::kNone ? std::optional{ Verdict::kNever } : std::nullopt;
			}
			if (UpdateWaits(bound)) {
				return std::nullopt;
			}
			MainThread::Assert("World: how a puzzle stands written");
			auto&               vm = *Machine();
			RE::BSSpinLockGuard guard{ vm.attachedScriptsLock };
			if (!AtRest(vm, bound)) {
				return std::nullopt;
			}
			auto here = HereUnderLock(vm, bound);
			for (auto& part : here) {
				const auto was = std::ranges::find(sorted, part.ref, &HerePart::ref);
				for (auto& script : part.scripts) {
					if (was == sorted.end()) {
						continue;
					}
					if (const auto same = std::ranges::find_if(was->scripts, [&](const Here& a_s) { return a_s.now.type == script.now.type; }); same != was->scripts.end()) {
						script.shared = same->shared;
						script.starts = same->starts;
					}
				}
			}
			const auto verdict = Judge(a_word, here);
			if (verdict == Verdict::kNotYet) {
				return std::nullopt;
			}
			if (verdict == Verdict::kWrite && Writes()) {
				Write(vm, a_word, bound);
			}
			return verdict;
		}

		void SayUses(const SendFn* a_send, Clock::time_point a_now)
		{
			for (const auto id : settling.Due(a_now)) {
				const auto  ref = Find(id);
				PuzzleGroup read;
				const auto  how = ref ? ReadGroup(ref, read) : Reading::kNone;
				if (how == Reading::kNone) {
					settling.Forget(id);
					continue;
				}
				const auto group = settling.Read(id, how == Reading::kRead ? std::optional{ read } : std::nullopt, a_now);
				if (!group) {
					continue;
				}
				WorldRecord::Made(*group);
				if (!a_send) {
					continue;
				}
				following.Heard(*group, true, a_now);
				if (const auto whole = following.ForRecord(id)) {
					WorldRecord::Owe(*whole);  // a friend's words on its other things may have waited for this one
				}
				(*a_send)(Protocol::Encode(Protocol::Puzzles{ .group = *group }, Protocol::MessageType::kPuzzles));
				++counts.said;
				logs::info("World: how {:08X} stands after our player's use said, with {} thing(s) of its puzzle", id, group->parts.size());
			}
		}

		void MakeWords(Clock::time_point a_now)
		{
			following.See([](std::uint32_t a_ref) { return Loaded(Find(a_ref)); }, a_now);
			for (auto& [word, stood] : following.Due(a_now)) {
				if (std::ranges::any_of(word.parts, [](const PuzzlePart& a_part) { return settling.Watches(a_part.ref); })) {
					continue;  // our player is at it: their word comes after
				}
				const auto first = word.parts.front().ref;
				if (!stood.empty()) {
					bool reading = false;
					word = OnlyResets(std::move(word), stood, [&](const std::string& a_type) {
						const auto shape = ShapeOf(a_type);
						reading = reading || !shape;
						return shape && shape->resets;
					});
					if (reading) {
						continue;
					}
					if (word.parts.empty()) {
						following.Done(first, true);  // none of them sets itself back
						continue;
					}
				}
				const auto verdict = Make(word);
				if (!verdict) {
					continue;
				}
				following.Done(first, *verdict == Verdict::kSame || (*verdict == Verdict::kWrite && Writes()));
				if (*verdict == Verdict::kNever) {
					++counts.never;
					WorldRecord::DropPuzzle(first);
					logs::info("World: the puzzle of {:08X} can't be made to stand as the session has it here", first);
				} else if (*verdict == Verdict::kWrite && !Writes()) {
					++counts.kept;
					logs::info("World: the puzzle of {:08X} stands otherwise here than in the session, and is left so (bWritePuzzles is off, or this game's version is not known for it)", first);
				} else {
					++(*verdict == Verdict::kSame ? counts.same : counts.written);
					WorldRecord::Made(word);
					if (*verdict == Verdict::kWrite) {
						logs::info("World: the puzzle of {:08X}, {} thing(s), made to stand as the session has it", first, word.parts.size());
					}
				}
			}
		}

		// Whether a group that stood here as the session has it still does: moved by a timer, a quest, a trigger or an arrow, it is not
		// put back as it next loads, and its word is out of force for the others and for this world's record.
		void WatchOne(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto word = following.ToWatch(a_now);
			if (!word) {
				return;
			}
			const auto                      first = word->parts.front().ref;
			std::vector<RE::TESObjectREFR*> refs;
			for (const auto& part : word->parts) {
				if (const auto ref = Find(part.ref); May(ref) && Loaded(ref)) {
					refs.push_back(ref);
				}
			}
			const auto                 bound = Handles(refs);
			std::optional<PuzzleGroup> read;
			if (!bound.empty() && RE::SkyrimVM::GetSingleton() && !UpdateWaits(bound)) {
				auto&               vm = *Machine();
				RE::BSSpinLockGuard guard{ vm.attachedScriptsLock };
				if (AtRest(vm, bound)) {
					read.emplace();
					for (auto& part : HereUnderLock(vm, bound)) {
						auto& to = read->parts.emplace_back(PuzzlePart{ .ref = part.ref });
						for (auto& script : part.scripts) {
							to.scripts.push_back(std::move(script.now));
						}
					}
				}
			}
			auto gone = following.Watched(first, read, a_now);
			if (gone.empty()) {
				return;
			}
			for (const auto& part : gone) {
				++counts.moved;
				logs::info("World: {:08X} has moved on here with no use: how it stood is no longer the session's word", part.ref);
				WorldRecord::PuzzleMoved(part);
			}
			a_send(Protocol::Encode(Protocol::Puzzles{ .moved = true, .group = { std::move(gone) } }, Protocol::MessageType::kPuzzles));
		}
	}

	bool Keeps() { return Writes(); }

	void UsedByFriend(std::uint32_t a_ref)
	{
		following.Used(a_ref, false);
		WorldRecord::PuzzleUsed(a_ref);
	}

	void Used(std::uint32_t a_ref)
	{
		following.Used(a_ref, true);
		WorldRecord::PuzzleUsed(a_ref);  // only the word that follows says how it stands
		if (Known()) {
			settling.Used(a_ref, Clock::now());
		}
	}

	void Frame(const SendFn& a_send)
	{
		if (!LocalPlayer::InWorld() || !Machine()) {
			return;
		}
		if (!Known()) {
			if (!std::exchange(saidUnknown, true)) {
				logs::info("World: how puzzles stand is not shared by this version of the game (only by 1.7.104 and 1.5.97): a pillar turns for everyone, but who joins or loads later may have to solve its puzzle again");
			}
			return;
		}
		const auto now = Clock::now();
		if (!pace.Go(now)) {
			return;
		}
		SayUses(&a_send, now);
		MakeWords(now);
		WatchOne(a_send, now);
	}

	void Alone()
	{
		if (const auto now = Clock::now(); settling.Any() && LocalPlayer::InWorld() && Machine() && pace.Go(now)) {
			SayUses(nullptr, now);
		}
	}

	void Heard(const Protocol::Puzzles& a_word)
	{
		if (a_word.moved) {
			for (const auto& part : a_word.group.parts) {
				if (following.MovedElsewhere(part)) {
					logs::info("World: {:08X} has moved on in player {}'s game with no use: how it stood is not made here", part.ref, a_word.playerId);
				}
				WorldRecord::PuzzleMoved(part);
			}
			return;
		}
		++counts.heard;
		following.Heard(a_word.group, false, Clock::now(), WorldRecord::PuzzleStood);
		if (following.Find(a_word.group.parts.front().ref)) {  // else it is older than a use of our player's
			WorldRecord::Owe(a_word.group);
		}
	}

	void Owed(const std::vector<Protocol::PuzzleGroup>& a_groups)
	{
		for (const auto& group : a_groups) {
			following.Heard(group, false, Clock::now(), WorldRecord::PuzzleStood);
		}
	}

	void Forgotten(const std::vector<std::uint32_t>& a_refs)
	{
		for (const auto ref : a_refs) {
			following.Forget(ref);
		}
	}

	void Clear()
	{
		settling.Clear();
		following.Clear();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			return std::format("known={} write={} groups={} waiting={} said={} heard={} same={} written={} left={} never={} moved={} gaveup={}/{}", Known() ? 1 : 0, Writes() ? 1 : 0, following.Size(),
				following.Waiting(), counts.said, counts.heard, counts.same, counts.written, counts.kept, counts.never, counts.moved, settling.GaveUp(), following.GaveUp());
		}
		if (words.size() == 2 && words[0] == "write" && (words[1] == "on" || words[1] == "off")) {
			writeAnyway = words[1] == "on";
			return std::format("write={}", Writes() ? 1 : 0);
		}
		const auto list = [](const std::set<std::string>& a_names) {
			std::string out;
			for (const auto& name : a_names) {
				out += (out.empty() ? "" : ",") + name;
			}
			return out.empty() ? std::string{ "-" } : out;
		};
		if (words.size() == 2 && words[0] == "type") {
			const auto shape = ShapeOf(words[1]);
			return !shape ? "error: being read; ask again" :
			                std::format("readable={} keeps={} acts={} resets={} states={} changes={} sets={} starts={}", shape->readable ? 1 : 0, shape->keeps ? 1 : 0, shape->acts ? 1 : 0, shape->resets ? 1 : 0, shape->states ? 1 : 0, list(shape->changes),
								list(shape->sets), list(shape->starts));
		}
		const auto id = words.size() == 2 && words[0] == "ref" ? DevLine::Hex(words[1]) : std::nullopt;
		const auto ref = id ? Find(*id) : nullptr;
		if (!ref) {
			return "error: usage: puzzle | puzzle write <on | off> | puzzle ref <ref hex> | puzzle type <script>";
		}
		if (!Known()) {
			return "error: not known for this version of the game";
		}
		PuzzleGroup group;
		const auto  how = ReadGroup(ref, group, false);
		PuzzleGroup unused;
		std::string out = std::format("group={} rest={}", ReadingName(how), how == Reading::kRead && ReadGroup(ref, unused) == Reading::kRead ? 1 : 0);
		if (how != Reading::kRead) {
			return out;
		}
		const auto word = following.Find(*id);
		out += std::format(" word={}", !word ? "none" :
											   std::ranges::all_of(word->parts, [&](const PuzzlePart& a_part) {
												   const auto here = group.Find(a_part.ref);
												   return !here || PuzzleHas(*here, a_part);
											   }) ? "same" : "other");
		for (const auto& part : group.parts) {
			out += std::format(" | {:08X}", part.ref);
			for (const auto& script : part.scripts) {
				out += std::format(" {}:{}", script.type, script.state.empty() ? "-" : script.state);
				for (const auto& value : script.values) {
					out += value.kind == PuzzleValue::kFloat ? std::format(" {}={:.3f}", value.name, value.real) : std::format(" {}={}", value.name, value.whole);
				}
			}
		}
		return out.size() > 1800 ? out.substr(0, 1800) : out;
	}
}
