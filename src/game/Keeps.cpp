#include "game/Keeps.h"

#include "ActionLog.h"
#include "game/Altars.h"
#include "game/BeastBlood.h"
#include "game/Bosses.h"
#include "game/Crossings.h"
#include "game/BeastBloodRules.h"
#include "game/GuildEndRules.h"
#include "game/Held.h"
#include "game/CharacterCalls.h"
#include "game/ControlsBack.h"
#include "game/ControlsRule.h"
#include "game/KeepRules.h"
#include "game/LootSync.h"
#include "game/NpcSync.h"
#include "game/QuestGifts.h"
#include "game/QuestRules.h"
#include "game/RewardRules.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/StageMoves.h"
#include "game/UseRules.h"
#include "game/VtableHook.h"
#include "game/WorldObjects.h"

#include <array>
#include <atomic>

#undef GetObject  // the Windows headers' macro: Variable has a member of that name

namespace Keeps
{
	namespace
	{
		using KeepRules::Clock;
		using namespace RE::BSScript;
		using VM = Internal::VirtualMachine;
		using CallResult = IFunction::CallResult;

		constexpr RE::FormID PLAYER_REF = 0x14;
		constexpr RE::FormID GOLD = 0xF;  // Gold001

		std::mutex        lock;  // over marks, ledger, screens, counts, last and spellsSaid
		KeepRules::Marks  marks;
		KeepRules::Ledger ledger;
		StageMoves::Screens screens;
		UseRules::ObjectRuns objectRuns;  // whose use of an object a script runs for
		std::atomic<bool> anyOpen{ false };  // ... one of them is left open (UseRules::Box::kLeftOpen)
		bool              installed = false;

		struct Counts
		{
			std::uint64_t stages = 0;     // stage events of the session's word
			std::uint64_t fragments = 0;  // ... their fragments run
			std::uint64_t items = 0;      // takes of an item cut or refused
			std::uint64_t all = 0;        // RemoveAllItems refused
			std::uint64_t races = 0;      // SetRace refused
			std::uint64_t values = 0;     // a value's lowering cut or refused
			std::uint64_t spells = 0;     // spells a quest's script puts on them, any stage's
			std::uint64_t curses = 0;     // a spell that only harms not put on them
			std::uint64_t calls = 0;      // a script that changes the character not run
			std::uint64_t pastItems = 0;   // items of a story quest finished before us, not given
			std::uint64_t pastAwards = 0;  // ... achievements
			std::uint64_t again = 0;      // stages that would start a quest that is over again, not set
			std::uint64_t notLeft = 0;    // stages that say our player has left a place they do not come from, not set
			std::uint64_t notBegun = 0;   // stages and starts of a quest each player plays for themselves, not made for a friend
			std::uint64_t allowed = 0;    // takes a friend's stage made: the quest's own things
			std::uint64_t friendsUse = 0;  // takes from our player by the script of an object a friend used, not made
			std::uint64_t friendsBoxes = 0;  // ... boxes it would show them, not shown
			std::uint64_t moves = 0;      // a far friend's stage that would move or hold our player: that call not made
			std::uint64_t friendsChanges = 0;  // what the script of an object a friend used would have changed of our player itself, not done
			std::uint64_t leftOpen = 0;   // what a friend's run would do after a question only the friend can answer, not done
		};
		Counts      counts;
		std::string last;
		std::string lastMove;
		KeepRules::Looked looked;  // Looked()
		std::set<std::pair<std::uint32_t, RE::FormID>> spellsSaid;  // the spells let through, by quest: each logged once

		// ---- whose stage a script runs for ----

		// The quest whose fragment or script began a stack (its first frame), and that function's name; the scene, when it is
		// a scene's fragment.
		struct Origin
		{
			std::uint32_t quest = 0;
			std::uint32_t scene = 0;
			std::string   function;
			// a script of an object, or of a reference alias, at its own event (no quest above): what runs in one game only
			bool          object = false;
			std::uint32_t giver = 0;  // that object, when it is known
			bool          talk = false;  // a line said in a talk began it, or a scene's step: often in one game only
			bool          line = false;  // a talk's line
			std::uint32_t by = 0;     // the object's: who the event names first (who used it, walked into it, hit it), a reference
		};

		Origin OriginOf(const Stack& a_stack)
		{
			Origin      out;
			const auto* frame = a_stack.top;
			bool        called = false;  // a script's function calls this one: not our own call (HandOver)
			while (frame && frame->previousFrame) {
				frame = frame->previousFrame;
				called = true;
			}
			const auto vm = VM::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!frame || !frame->owningFunction || !policy || !frame->self.IsObject()) {
				return out;
			}
			const auto object = frame->self.GetObject();
			if (!object) {
				return out;
			}
			const auto handle = object->GetHandle();
			const auto as = [&](RE::FormType a_type) -> RE::TESForm* {
				return policy->HandleIsType(a_type, handle) ? policy->GetObjectForHandle(a_type, handle) : nullptr;
			};
			if (const auto quest = as(RE::FormType::Quest)) {
				out.quest = quest->GetFormID();
			} else if (const auto form = as(RE::FormType::Info)) {
				const auto info = form->As<RE::TESTopicInfo>();
				const auto topic = info ? info->parentTopic : nullptr;
				out.talk = called;
				out.line = true;
				out.quest = topic && topic->ownerQuest ? topic->ownerQuest->GetFormID() : 0;
			} else if (const auto played = as(RE::FormType::Scene)) {
				const auto scene = played->As<RE::BGSScene>();
				out.quest = scene && scene->parentQuest ? scene->parentQuest->GetFormID() : 0;
				out.scene = played->GetFormID();
				out.talk = called;
			} else if (const auto ref = called ? as(RE::FormType::Reference) : nullptr) {
				out.object = true;
				out.giver = ref->GetFormID();
			} else if (called && policy->HandleIsType(RE::BGSRefAlias::VMTYPEID, handle)) {
				const auto alias = static_cast<RE::BGSBaseAlias*>(policy->GetObjectForHandle(RE::BGSRefAlias::VMTYPEID, handle));
				const auto held = alias ? static_cast<RE::BGSRefAlias*>(alias)->GetReference() : nullptr;
				out.object = alias != nullptr;
				out.giver = held ? held->GetFormID() : 0;
			}
			if (out.object && frame->owningFunction->GetParamCount() != 0) {
				if (const auto& first = frame->GetStackFrameVariable(0, frame->GetPageForFrame()); first.IsObject()) {
					const auto by = first.Unpack<RE::TESObjectREFR*>();
					out.by = by ? by->GetFormID() : 0;
				}
			}
			if (const auto name = frame->owningFunction->GetName().c_str()) {
				out.function = name;
			}
			return out;
		}

		// The plugin of whatever a script on this stack stands on (a quest, an object, an effect), when it is not the game's own:
		// ControlsRule::Net leaves alone what such a one takes. Empty: all of them are the game's, or what they stand on is not known.
		// A script a mod puts on a thing of the game's counts as the game's.
		std::string ForeignPlugin(const Stack& a_stack)
		{
			const auto vm = VM::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			for (const auto* frame = policy ? a_stack.top : nullptr; frame; frame = frame->previousFrame) {
				const auto object = frame->self.IsObject() ? frame->self.GetObject() : nullptr;
				if (!object) {
					continue;
				}
				const auto handle = object->GetHandle();
				const auto of = [&](RE::VMTypeID a_type) -> void* { return policy->HandleIsType(a_type, handle) ? policy->GetObjectForHandle(a_type, handle) : nullptr; };
				const RE::TESForm* form = nullptr;
				const RE::TESForm* spell = nullptr;
				for (const auto type : { RE::FormType::Quest, RE::FormType::Info, RE::FormType::Scene, RE::FormType::Reference, RE::FormType::ActorCharacter, RE::FormType::Package, RE::FormType::Perk }) {
					if (!form) {
						form = static_cast<RE::TESForm*>(of(static_cast<RE::VMTypeID>(type)));
					}
				}
				if (!form) {
					if (const auto effect = static_cast<RE::ActiveEffect*>(of(RE::ActiveEffect::VMTYPEID))) {
						form = effect->GetBaseObject();
						spell = effect->spell;
					} else if (const auto alias = static_cast<RE::BGSBaseAlias*>(of(RE::BGSRefAlias::VMTYPEID))) {
						form = alias->owningQuest;
					}
				}
				const auto ref = form ? form->As<RE::TESObjectREFR>() : nullptr;
				if (ref && !ref->GetFile(0)) {
					form = ref->GetBaseObject();  // made in play
				}
				for (const auto* one : { form, spell }) {
					const auto file = one ? one->GetFile(0) : nullptr;
					if (file && !ControlsRule::GamesOwn(file->GetFilename())) {
						return std::string{ file->GetFilename() };
					}
				}
			}
			return {};
		}

		// The form a script's event was told first (OnLocationChange: the location left). 0: none.
		std::uint32_t FirstForm(const Stack& a_stack)
		{
			const auto* frame = a_stack.top;
			while (frame && frame->previousFrame) {
				frame = frame->previousFrame;
			}
			if (!frame || !frame->owningFunction || frame->owningFunction->GetParamCount() == 0) {
				return 0;
			}
			const auto& first = frame->GetStackFrameVariable(0, frame->GetPageForFrame());
			const auto  form = first.IsObject() ? first.Unpack<RE::TESForm*>() : nullptr;
			return form ? form->GetFormID() : 0;
		}

		// `keeps awards off`, a test's: this PC's player is given no achievement, from the asking until the game closes. The game
		// gives every one through BSWin32AwardsSystemUtility's Award (slot 5: +159F2A0, SE +1343200), whose only callers are the script
		// function Game.AddAchievement (+A23DD0; SE +972270, 54818) and a debug text's "award" (+381250). Blocked there and not at the
		// script's call: a load may make the script's function anew, and at the main menu it may not be there yet.
		constexpr std::size_t   AWARD_SLOT = 5;
		constexpr std::int32_t  NO_SUCH_AWARD = 9999;  // `keeps awards probe`: Steam knows none of this number, so even unblocked it gives nothing
		using AwardFn = void (*)(void*, std::uint32_t);
		AwardFn                    originalAward = nullptr;  // never called again
		std::atomic<std::uint64_t> awardsStopped{ 0 };
		std::atomic<std::uint64_t> farShakes{ 0 };  // GuildEndRules::Shakes

		void NoAward(void*, std::uint32_t a_award)
		{
			++awardsStopped;
			logs::info("Keeps: achievement {} not given: a test keeps them all out", a_award);
		}

		// Read from the game's own table each time, never from a note of ours.
		bool AwardsBlocked()
		{
			const auto slot = reinterpret_cast<const std::uintptr_t*>(RE::VTABLE_BSWin32AwardsSystemUtility[0].address()) + AWARD_SLOT;
			return *slot == reinterpret_cast<std::uintptr_t>(&NoAward);
		}

		// Whose stage a stack runs for. Under the lock.
		KeepRules::By WhoseIs(const Origin& a_origin)
		{
			if (a_origin.quest != 0 && !a_origin.line && a_origin.scene == 0 && Crossings::OurRun(a_origin.quest, a_origin.function)) {
				return { KeepRules::Whose::kSession, true };  // a friend's crossing, run for the world
			}
			return marks.Of(a_origin.line, a_origin.scene, a_origin.quest, a_origin.function);
		}

		std::string QuestName(std::uint32_t a_quest)
		{
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
			const auto name = quest ? quest->GetFormEditorID() : nullptr;
			return name && *name ? name : std::format("{:08X}", a_quest);
		}

		bool BalconyOver() { return QuestSync::DidStage(KeepRules::BALCONY_STORY, KeepRules::BALCONY_OVER); }

		bool OfDawnguard(std::uint32_t a_ref)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto file = data ? data->LookupModByName("Dawnguard.esm") : nullptr;
			return file && a_ref >> 24 == file->GetPartialIndex();
		}

		// Whether our player holds one of a_base that the quest holds in an alias: the quest's own, wherever it was picked up.
		bool HeldFor(RE::TESObjectREFR* a_player, const RE::TESBoundObject* a_base, std::uint32_t a_quest)
		{
			const auto changes = a_player->GetInventoryChanges();
			if (!changes || !changes->entryList) {
				return false;
			}
			for (const auto* entry : *changes->entryList) {
				if (!entry || entry->object != a_base || !entry->extraLists) {
					continue;
				}
				for (const auto* extra : *entry->extraLists) {
					const auto aliases = extra ? extra->GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
					if (!aliases) {
						continue;
					}
					RE::BSReadLockGuard guard{ aliases->lock };
					for (const auto* one : aliases->aliases) {
						if (one && one->quest && one->quest->GetFormID() == a_quest) {
							return true;
						}
					}
				}
			}
			return false;
		}

		// ---- the functions asked about ----

		enum class Act
		{
			kGiveItem,    // ObjectReference.AddItem
			kTakeItem,    // ObjectReference.RemoveItem
			kCountItem,   // ObjectReference.GetItemCount
			kTakeAll,     // ObjectReference.RemoveAllItems
			kDrop,        // ObjectReference.DropObject
			kShow,        // Message.Show
			kSetRace,     // Actor.SetRace
			kValue,       // Actor.ModActorValue
			kAddSpell,    // Actor.AddSpell
			kSetStage,    // Quest.SetCurrentStageID, which SetStage calls
			kStartQuest,  // Quest.Start
			kAchievement,  // Game.AddAchievement
			kStartScene,  // Scene.Start, Scene.ForceStart
			kCharacter,   // a row of CharacterCalls.h
			kHold,        // a row of StageMoves::HOLD_CALLS
			kTeachWord,   // Game.TeachWord
			kUnlockWord,  // Game.UnlockWord
			kEnable,      // ObjectReference.Enable, EnableNoWait
			kDisable,     // ObjectReference.Disable, DisableNoWait
			kTravel,      // Game.EnableFastTravel
			kSetGlobal,   // GlobalVariable.SetValue, which SetValueInt, Mod and the Value property come to
			kRumble,      // Game.ShakeController, which ObjectReference.RampRumble, a script, calls too
			kShake,       // Game.ShakeCamera
			kSound,       // Sound.Play
			kGhost,       // Actor.SetGhost
			kPlace,       // ObjectReference.PlaceActorAtMe
			kWait,        // Utility.Wait
			kRaise,       // Actor.Resurrect
		};

		using CallFn = CallResult (*)(IFunction*, const RE::BSTSmartPointer<Stack>&, ErrorLogger*, VM*, bool);

		inline constexpr std::size_t CALL_SLOT = 0x0F;
		inline constexpr std::size_t NATIVE_SLOTS = 0x17;  // NativeFunctionBase, MarshallAndDispatch the last
		inline constexpr std::size_t SCRIPT_SLOTS = 0x15;  // IFunction, SetCallableFromTasklets the last

		struct Asked
		{
			std::string_view type;
			std::string_view function;
			Act              act;
			const StageMoves::HoldCall* hold = nullptr;  // kHold: its row

			std::uintptr_t                               original = 0;  // the table the function came with
			CallFn                                       call = nullptr;
			std::array<std::uintptr_t, NATIVE_SLOTS + 1> table{};  // the type information's pointer first, then the slots
		};

		// Never moved nor freed: function objects point into it.
		std::vector<std::unique_ptr<Asked>>& AllAsked()
		{
			static auto all = [] {
				std::vector<std::unique_ptr<Asked>> out;
				const auto add = [&](std::string_view a_type, std::string_view a_name, Act a_act) { out.push_back(std::make_unique<Asked>(Asked{ a_type, a_name, a_act })); };
				add("ObjectReference", "AddItem", Act::kGiveItem);
				add("ObjectReference", "RemoveItem", Act::kTakeItem);
				// a native of ObjectReference, put there by +A4A610 (SE +998840); it reads the holder's count, of a list the sum
				add("ObjectReference", "GetItemCount", Act::kCountItem);
				add("ObjectReference", "RemoveAllItems", Act::kTakeAll);
				add("ObjectReference", "DropObject", Act::kDrop);
				add("Message", "Show", Act::kShow);
				add("Actor", "SetRace", Act::kSetRace);
				add("Actor", "ModActorValue", Act::kValue);
				add("Actor", "AddSpell", Act::kAddSpell);
				add("Quest", "SetCurrentStageID", Act::kSetStage);
				add("Quest", "Start", Act::kStartQuest);
				add("Game", "AddAchievement", Act::kAchievement);
				add("Game", "TeachWord", Act::kTeachWord);
				add("Game", "UnlockWord", Act::kUnlockWord);
				add("Game", "EnableFastTravel", Act::kTravel);  // a native, put there by +A25A70
				add("Scene", "Start", Act::kStartScene);
				add("Scene", "ForceStart", Act::kStartScene);
				add("ObjectReference", "Enable", Act::kEnable);
				add("ObjectReference", "EnableNoWait", Act::kEnable);
				// both natives of ObjectReference, put there by +A4A610 (SE +998840)
				add("ObjectReference", "Disable", Act::kDisable);
				add("ObjectReference", "DisableNoWait", Act::kDisable);
				// the native: +A39EC0, ID 55923 (SE +988450, ID 55352), put there by +A39F10 (SE +9884A0)
				add("GlobalVariable", "SetValue", Act::kSetGlobal);
				add("Game", "ShakeController", Act::kRumble);
				add("Game", "ShakeCamera", Act::kShake);
				add("Sound", "Play", Act::kSound);
				// natives of a boss's jump and doubles (Bosses): SetGhost made by +A0B9E0 (SE +955590), PlaceActorAtMe put there by +A4A610 (SE +998840)
				add("Actor", "SetGhost", Act::kGhost);
				add("ObjectReference", "PlaceActorAtMe", Act::kPlace);
				add("Utility", "Wait", Act::kWait);
				// a native of Actor: it queues what calls the actor's own Resurrect (+9FF500; SE +949A90, ID 53841)
				add("Actor", "Resurrect", Act::kRaise);
				for (const auto& row : KeepRules::CHARACTER_CALLS) {
					add(row.script, row.function, Act::kCharacter);
				}
				for (const auto& row : StageMoves::HOLD_CALLS) {
					add(row.script, row.function, Act::kHold);
					out.back()->hold = &row;
				}
				return out;
			}();
			return all;
		}

		// A script takes everything our player carries: where it puts it is theirs alone from now (LootSync::TookAll).
		void KeptIn(const StackFrame& a_frame, const Variable& a_to)
		{
			const auto self = a_frame.self.IsObject() ? a_frame.self.Unpack<RE::TESObjectREFR*>() : nullptr;
			if (self && self->GetFormID() == PLAYER_REF && a_to.IsObject()) {
				LootSync::TookAll(a_to.Unpack<RE::TESObjectREFR*>());
			}
		}

		// Whether an object's run is a friend's: their stand-in began it here by using the object.
		bool FriendsRun(const Origin& a_origin, std::uint32_t a_stack)  // under the lock
		{
			const bool friends = (a_origin.by != 0 && RemotePlayers::IsStandInId(a_origin.by)) ||
			                     Altars::NotOurs(a_origin.giver, a_origin.by);
			return objectRuns.Friends(a_stack, a_origin.giver, friends, Clock::now());
		}

		// Whether our player is by an object: with the friend who uses it.
		bool Beside(std::uint32_t a_object)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ref = a_object != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_object) : nullptr;
			const auto cell = ref ? ref->GetParentCell() : nullptr;
			const auto ours = player ? player->GetParentCell() : nullptr;
			if (!cell || !ours || (cell != ours && (cell->IsInteriorCell() || ours->IsInteriorCell() || ref->GetWorldspace() != player->GetWorldspace()))) {
				return false;
			}
			return ref->GetPosition().GetSquaredDistance(player->GetPosition()) <= KeepRules::BESIDE * KeepRules::BESIDE;
		}

		// Whose doing a run is: a stage's, or an object's that a friend used. Under the lock.
		KeepRules::By WhoseRun(const Origin& a_origin, std::uint32_t a_stack)
		{
			if (a_origin.object) {
				return FriendsRun(a_origin, a_stack) ? KeepRules::ByFriendsUse(Beside(a_origin.giver)) : KeepRules::By{};
			}
			return WhoseIs(a_origin);
		}

		// ... for the log.
		std::string Told(const Origin& a_origin)
		{
			return a_origin.object ? std::format("the object {:08X}, used by a friend,", a_origin.giver) : QuestName(a_origin.quest) + " (a stage another player set)";
		}

		// A call that would move our player or hold them (StageMoves.h): made, unless it runs for a far friend's stage, or is of
		// the very script of an object a friend used.
		template <class Arg>
		bool JudgeHold(const StageMoves::HoldCall& a_row, const StackFrame& a_frame, const Origin& a_origin, std::uint32_t a_stack, const Arg& a_arg)
		{
			std::array<float, 8> args{};
			const auto           count = (std::min<std::size_t>)(a_frame.size, args.size());
			for (std::uint32_t i = 0; i < count; ++i) {
				const auto& one = a_arg(i);
				args[i] = one.IsBool() ? (one.GetBool() ? 1.0f : 0.0f) : one.IsInt() ? static_cast<float>(one.GetSInt()) : one.IsFloat() ? one.GetFloat() : 0.0f;
			}
			const auto isPlayer = [](const RE::TESObjectREFR* a_ref) { return a_ref && a_ref->GetFormID() == PLAYER_REF; };
			StageMoves::Call call{ .args = std::span{ args }.first(count) };
			if (a_row.ofPlayer || a_row.hold == StageMoves::Hold::kDoor) {
				const auto self = a_frame.self.IsObject() ? a_frame.self.Unpack<RE::TESObjectREFR*>() : nullptr;
				call.onPlayer = isPlayer(self);
				if (a_row.hold == StageMoves::Hold::kDoor && self && count != 0 && a_arg(0).IsObject()) {
					call.playerActs = isPlayer(a_arg(0).Unpack<RE::TESObjectREFR*>());
					call.door = self->extraList.HasType(RE::ExtraDataType::kTeleport);
					// a talking activator opens the talk wherever its player is: neither its own activation (+267360) nor the start of a
					// talk (+5EF4C0) asks how far off or whether it is there
					const auto base = self->GetBaseObject();
					static_assert(static_cast<std::uint8_t>(RE::FormType::TalkingActivator) == StageMoves::TALKING_ACTIVATOR);
					call.speaks = base && StageMoves::Speaks(static_cast<std::uint8_t>(base->GetFormType()));
				}
			}
			if (!StageMoves::Takes(a_row, call)) {
				return true;
			}
			const auto idOf = [](const RE::TESForm* a_form) { return a_form ? a_form->GetFormID() : 0; };
			const auto screen = [&](const Variable& a_of) { return a_of.IsObject() ? idOf(a_of.Unpack<RE::TESImageSpaceModifier*>()) : 0; };
			std::lock_guard guard{ lock };
			const bool      away = a_origin.object ? FriendsRun(a_origin, a_stack) : WhoseIs(a_origin).away;
			const bool      made = a_row.hold == StageMoves::Hold::kScreen ? screens.Apply(screen(a_frame.self), away) :
			                       a_row.hold == StageMoves::Hold::kPop    ? screens.PopTo(screen(a_frame.self), count != 0 ? screen(a_arg(0)) : 0, away) :
			                                                                 !away;
			if (!made) {
				++counts.moves;
				lastMove = std::format("{}: {}.{}", a_origin.object ? std::format("{:08X}", a_origin.giver) : QuestName(a_origin.quest), a_row.script, a_row.function);
				logs::info("Keeps: {} would {} ({}.{}): not done here", a_origin.object ? Told(a_origin) : QuestName(a_origin.quest) + " (a stage set by a player who was not near ours)",
					a_row.does, a_row.script, a_row.function);
			}
			return made;
		}

		// Whether our player carries one of a_base.
		bool Holds(RE::TESObjectREFR* a_player, const RE::TESBoundObject* a_base)
		{
			const auto changes = a_player->GetInventoryChanges();
			if (!changes || !changes->entryList) {
				return false;
			}
			for (const auto* entry : *changes->entryList) {
				if (entry && entry->object == a_base && entry->countDelta > 0) {
					return true;
				}
			}
			return false;
		}

		// An object's own script gives our player a thing (QuestGifts). False: it gave it already through a friend's use, and
		// they carry it: a second one is not given.
		bool ObjectGives(const Origin& a_origin, std::uint32_t a_stack, RE::TESObjectREFR* a_player, RE::TESForm* a_form, int a_count)
		{
			const auto ref = a_form ? a_form->As<RE::TESObjectREFR>() : nullptr;
			const auto base = ref ? ref->GetBaseObject() : a_form ? a_form->As<RE::TESBoundObject>() : nullptr;
			if (!base || a_count <= 0) {
				return true;
			}
			if (QuestGifts::GaveFor(a_origin.giver, base->GetFormID()) && Holds(a_player, base)) {
				QuestGifts::Refused();
				logs::info("Keeps: the object {:08X} gave our player {} when a friend used it: no second one", a_origin.giver, base->GetName());
				return false;
			}
			QuestGifts::Gave(a_stack, a_origin.giver, base->GetFormID(), static_cast<std::uint32_t>(a_count), ref ? ref->GetFormID() : 0);
			return true;
		}

		// The quest's own thing that another quest's stage swaps for the real one (the Wabbajack): taken in every game.
		bool Swapped(const RE::TESBoundObject* a_base)
		{
			return std::ranges::any_of(QuestRules::STAGE_OWED, [&](const auto& a_o) { return a_o.instead != 0 && a_o.instead == a_base->GetFormID(); });
		}

		// The script of an object a friend used puts a box on the screen that is meant for the friend: what is answered for them,
		// or nothing: it is shown.
		std::optional<std::int32_t> FriendsBox(const Origin& a_origin, std::uint32_t a_stack, const StackFrame& a_frame)
		{
			const auto  message = a_frame.self.IsObject() ? a_frame.self.Unpack<RE::BGSMessage*>() : nullptr;
			std::size_t buttons = 0;
			if (message) {
				for ([[maybe_unused]] const auto* one : message->menuButtons) {
					++buttons;
				}
			}
			const bool box = message && message->flags.any(RE::BGSMessage::MessageFlag::kMessageBox);
			if (Held::Own(a_stack, a_origin.giver, a_origin.by) && !Held::Shows(a_stack, box)) {
				return 0;  // our own run for the session's word: our player used nothing
			}
			std::lock_guard guard{ lock };
			const bool friends = FriendsRun(a_origin, a_stack);
			if (friends && Altars::Nobodys(a_stack, a_origin.giver, a_origin.by)) {
				return 0;  // nobody used it: a line in the corner is for nobody too
			}
			const auto what = UseRules::BoxOf(friends, box, buttons, objectRuns.Open(a_stack, a_origin.giver));
			if (what == UseRules::Box::kShown) {
				return std::nullopt;
			}
			const bool open = what == UseRules::Box::kLeftOpen;
			if (open) {
				objectRuns.LeaveOpen(a_stack, a_origin.giver);
				anyOpen = true;
			}
			++counts.friendsBoxes;
			logs::info("Keeps: the object {:08X}, used by a friend, would show our player the box {:08X}: not shown{}", a_origin.giver, message ? message->GetFormID() : 0,
				open ? ", and its script does nothing more here: the friend answers it" : "");
			const auto file = message ? message->GetFile(0) : nullptr;
			return !open ? 0 : file ? UseRules::LeftAnswer(file->GetFilename(), message->GetLocalFormID()) : UseRules::NO_BUTTON;
		}

		// Whether a run is one that asked something only the friend can answer.
		bool LeftOpen(const Origin& a_origin, std::uint32_t a_stack, const Asked& a_asked)
		{
			if (!a_origin.object || !anyOpen) {
				return false;
			}
			std::lock_guard guard{ lock };
			if (!objectRuns.Open(a_stack, a_origin.giver)) {
				anyOpen = objectRuns.AnyOpen();
				return false;
			}
			++counts.leftOpen;
			last = std::format("{:08X}: {}.{} left to the friend", a_origin.giver, a_asked.type, a_asked.function);
			logs::info("Keeps: the object {:08X} asked a friend something: {}.{} not done here", a_origin.giver, a_asked.type, a_asked.function);
			return true;
		}

		// ... takes from our player (UseRules::MayTakeOurs). False: that is not made.
		bool FriendsUseTakes(const Asked& a_asked, const Origin& a_origin, std::uint32_t a_stack, const StackFrame& a_frame, const Variable& a_what)
		{
			const auto from = a_frame.self.IsObject() ? a_frame.self.Unpack<RE::TESObjectREFR*>() : nullptr;
			const bool ours = from && from->GetFormID() == PLAYER_REF;
			std::lock_guard guard{ lock };
			if (!FriendsRun(a_origin, a_stack) || !ours) {
				return true;
			}
			const auto what = a_asked.act != Act::kTakeAll && a_what.IsObject() ? a_what.Unpack<RE::TESForm*>() : nullptr;
			if (a_asked.act != Act::kTakeAll && WorldObjects::FriendsUseMayTake(what)) {
				return true;
			}
			++counts.friendsUse;
			logs::info("Keeps: the object {:08X}, used by a friend, would take {} from our player ({}): not done here", a_origin.giver, what ? std::format("{:08X}", what->GetFormID()) : "all they carry", a_asked.function);
			return false;
		}

		// The game's own call, or none: the function answers nothing, as one that does nothing, or a_answer.
		// What a call is of a boss's jump or doubles (BossRules.h): what brings him back is none.
		std::optional<BossRules::Call> BossCall(const Asked& a_asked, const StackFrame& a_frame)
		{
			switch (a_asked.act) {
			case Act::kDisable:
				return BossRules::Call::kOut;
			case Act::kPlace:
				return BossRules::Call::kPlace;
			case Act::kGhost:
				{
					const auto& on = a_frame.GetStackFrameVariable(0, a_frame.GetPageForFrame());
					return on.IsBool() && on.GetBool() ? std::optional{ BossRules::Call::kGhost } : std::nullopt;
				}
			case Act::kHold:
				return a_asked.function == "MoveTo" ? std::optional{ BossRules::Call::kMove } : std::nullopt;
			default:
				return std::nullopt;
			}
		}

		bool Judge(const Asked& a_asked, Stack& a_stack, std::optional<std::int32_t>& a_answer)
		{
			const auto* frame = a_stack.top;
			if (!frame) {
				return true;
			}
			if (a_asked.act == Act::kWait) {
				Bosses::Waits(a_stack);
				return true;
			}
			if (a_asked.act == Act::kRaise) {  // only told of: always made
				const auto who = frame->self.IsObject() ? frame->self.Unpack<RE::Actor*>() : nullptr;
				const auto origin = OriginOf(a_stack);
				KeepRules::By whose;
				{
					std::lock_guard guard{ lock };
					whose = WhoseIs(origin);
				}
				if (who && !origin.object && KeepRules::StageRaises(origin.quest, origin.line, origin.scene, origin.function, whose)) {
					NpcSync::StageRaised(who->GetFormID(), origin.quest, whose != KeepRules::Whose::kOurs, whose.heard);
				}
				return true;
			}
			if (const auto call = BossCall(a_asked, *frame); call && Bosses::LeavesOut(a_stack, *call)) {
				return false;
			}
			if (a_asked.act == Act::kGhost || a_asked.act == Act::kPlace) {
				return true;
			}
			if (a_asked.hold && a_asked.hold->hold == StageMoves::Hold::kControls) {
				const auto page = frame->GetPageForFrame();
				const auto takes = [&](std::uint32_t a_index) {
					const auto& one = frame->GetStackFrameVariable(a_index, page);
					return one.IsBool() && one.GetBool();
				};
				if (takes(0) || takes(6)) {  // movement, activating: a mod may take the camera or the fight alone
					ControlsBack::Taken(ForeignPlugin(a_stack));
				}
			}
			if (a_asked.hold && a_asked.hold->ofPlayer) {  // the game moves many things; ours is told at once
				const auto moved = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				if (!moved || moved->GetFormID() != PLAYER_REF) {
					return true;
				}
			}
			if ((a_asked.act == Act::kEnable || a_asked.act == Act::kDisable) && anyOpen && LeftOpen(OriginOf(a_stack), a_stack.stackID, a_asked)) {
				return false;
			}
			if (a_asked.act == Act::kEnable) {  // the game enables many things; one a player takes is asked about, and always made
				const auto ref = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				const auto base = ref && ref->IsDisabled() ? ref->GetBaseObject() : nullptr;
				if (base && RewardRules::KindShared(LootSync::KindOf(base))) {
					if (const auto from = OriginOf(a_stack); from.object) {
						QuestGifts::Placed(a_stack.stackID, from.giver, ref->GetFormID(), base->GetFormID());
					}
				}
				return true;
			}
			if (a_asked.act == Act::kDisable) {  // one the same run put there: only shown (always made too)
				const auto ref = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				const auto base = ref ? ref->GetBaseObject() : nullptr;
				if (base && RewardRules::KindShared(LootSync::KindOf(base))) {
					QuestGifts::TookAway(a_stack.stackID, ref->GetFormID());
				}
				return true;
			}
			if (a_asked.act == Act::kSetGlobal) {  // the game sets many: one alone is asked about
				const auto global = frame->self.IsObject() ? frame->self.Unpack<RE::TESGlobal*>() : nullptr;
				const auto barred = BeastBlood::LordBarred();
				if (!global || barred == 0 || global->GetFormID() != barred) {
					return true;
				}
				const auto      from = OriginOf(a_stack);
				std::lock_guard guard{ lock };
				if (!from.object || !BeastBloodRules::BarsOurLord(FriendsRun(from, a_stack.stackID), global->GetFormID(), barred)) {
					return true;
				}
				++counts.friendsChanges;
				logs::info("Keeps: {} would bar our player's form of a vampire lord: not done here", Told(from));
				return false;
			}
			if (a_asked.act == Act::kCountItem && !Altars::Answers() && !Held::Answers()) {  // many scripts count: only a friend's run is told otherwise
				return true;
			}
			if (a_asked.act == Act::kSound) {  // the game plays many: one alone is asked about
				const auto sound = frame->self.IsObject() ? frame->self.Unpack<RE::TESForm*>() : nullptr;
				if (!sound || sound->GetFormID() != GuildEndRules::QUAKE_SOUND) {
					return true;
				}
			}
			const auto origin = OriginOf(a_stack);
			if (a_asked.act == Act::kRumble || a_asked.act == Act::kShake || a_asked.act == Act::kSound) {
				const auto player = RE::PlayerCharacter::GetSingleton();
				const auto cell = player ? player->GetParentCell() : nullptr;
				if (cell && !GuildEndRules::Shakes(origin.giver, cell->GetFormID())) {
					++farShakes;
					if (a_asked.act == Act::kSound) {
						a_answer = 0;  // no sound
					}
					return false;
				}
				if (a_asked.act != Act::kRumble) {
					return true;
				}
			}
			const auto page = frame->GetPageForFrame();
			const auto arg = [&](std::uint32_t a_index) -> Variable& { return frame->GetStackFrameVariable(a_index, page); };
			if (a_asked.act == Act::kRumble) {  // in our own run for the session's word: our player used nothing
				return !origin.object || !Held::Own(a_stack.stackID, origin.giver, origin.by);
			}
			if (origin.quest != 0 && !origin.line && origin.scene == 0 && (a_asked.act == Act::kSetStage || a_asked.act == Act::kHold) && Crossings::OurRun(origin.quest, origin.function)) {
				const auto who = frame->self.IsObject() ? frame->self.Unpack<RE::TESForm*>() : nullptr;
				if (a_asked.act == Act::kSetStage && who && who->GetFormID() == origin.quest) {
					return false;  // the friend's stage, made here already
				}
				if (a_asked.act == Act::kHold && a_asked.function == "MoveTo") {
					return Crossings::MayMove(who ? who->As<RE::TESObjectREFR>() : nullptr, arg(0).IsObject() ? arg(0).Unpack<RE::TESObjectREFR*>() : nullptr);
				}
			}
			if (a_asked.act == Act::kSetStage && arg(0).IsInt()) {
				if (const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr) {
					Crossings::SetStage(a_stack.stackID, quest->GetFormID(), static_cast<std::uint16_t>(arg(0).GetSInt()));
				}
			}
			if (a_asked.act == Act::kSetStage && arg(0).IsInt()) {  // whoever's script it is: a trigger box's too
				const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr;
				const auto stage = static_cast<std::uint16_t>(arg(0).GetSInt());
				if (QuestSync::SetsOffAgain(quest, stage)) {
					std::lock_guard guard{ lock };
					++counts.again;
					last = std::format("{}: stage {} not set, the quest is over", QuestName(quest->GetFormID()), stage);
					logs::info("Keeps: {} is over here and its stage {} was left out: a script that sets it now would start the quest again, so it is not set", QuestName(quest->GetFormID()), stage);
					return false;
				}
			}
			if (a_asked.act == Act::kSetStage && arg(0).IsInt()) {
				const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr;
				const auto stage = static_cast<std::uint16_t>(arg(0).GetSInt());
				if (QuestSync::LeftNothing(quest, stage, origin.function, FirstForm(a_stack))) {
					std::lock_guard guard{ lock };
					++counts.notLeft;
					last = std::format("{}: stage {} not set, our player was not there", QuestName(quest->GetFormID()), stage);
					logs::info("Keeps: {} stage {} says our player has left a place they do not come from: not set, whoever is there sets it", QuestName(quest->GetFormID()), stage);
					return false;
				}
			}
			// a stage's fragment that asks our world what another player's game answers (BranchRules)
			if (origin.quest != 0 && !origin.line && origin.scene == 0 && a_asked.act == Act::kSetStage && arg(0).IsInt()) {
				const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr;
				const auto stage = static_cast<std::uint16_t>(arg(0).GetSInt());
				if (quest && quest->GetFormID() == origin.quest && !QuestSync::MayBranch(QuestName(origin.quest), stage)) {
					logs::info("Keeps: {} would set its stage {} by our own world: left out, the session's answer is made", QuestName(origin.quest), stage);
					return false;
				}
			}
			if (origin.quest != 0 && !origin.line && origin.scene == 0 && a_asked.act == Act::kStartScene) {
				const auto scene = frame->self.IsObject() ? frame->self.Unpack<RE::BGSScene*>() : nullptr;
				if (scene && !QuestSync::MayBranchScene(scene->GetFormID())) {
					logs::info("Keeps: {} would start the scene {:08X} by our own world: left out, the session's is started", QuestName(origin.quest), scene->GetFormID());
					return false;
				}
			}
			if (a_asked.act == Act::kShow) {
				a_answer = origin.object ? FriendsBox(origin, a_stack.stackID, *frame) : std::nullopt;
				return !a_answer;
			}
			if (a_asked.act != Act::kCountItem && LeftOpen(origin, a_stack.stackID, a_asked)) {
				return false;
			}
			if (a_asked.act == Act::kTeachWord || a_asked.act == Act::kUnlockWord) {
				const auto word = origin.talk && arg(0).IsObject() ? arg(0).Unpack<RE::TESForm*>() : nullptr;
				if (word) {
					QuestGifts::Taught(a_stack.stackID, word->GetFormID(), a_asked.act == Act::kTeachWord ? GiftRules::WORD_KNOWN : GiftRules::WORD_UNLOCKED);
				}
				return true;
			}
			bool laidBefore = false;
			if (origin.object && (a_asked.act == Act::kCountItem || a_asked.act == Act::kTakeItem || a_asked.act == Act::kGiveItem) && arg(0).IsObject()) {
				Altars::Call call{ .act = a_asked.act == Act::kCountItem ? Altars::Act::kCount : a_asked.act == Act::kTakeItem ? Altars::Act::kTake : Altars::Act::kGive,
					.stack = a_stack.stackID, .object = origin.giver, .user = origin.by };
				{
					std::lock_guard guard{ lock };
					call.friends = FriendsRun(origin, a_stack.stackID);
				}
				call.on = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				call.form = arg(0).Unpack<RE::TESForm*>();
				call.count = call.act != Altars::Act::kCount && arg(1).IsInt() ? arg(1).GetSInt() : 0;
				if (const auto say = Altars::Judge(call)) {
					if (!say->made) {
						if (call.act == Altars::Act::kCount) {
							a_answer = say->answer;
						}
						return false;
					}
					laidBefore = say->laid;
				}
				const Held::Call held{ .act = call.act == Altars::Act::kCount ? Held::Act::kCount : call.act == Altars::Act::kTake ? Held::Act::kTake : Held::Act::kGive,
					.stack = call.stack, .object = call.object, .user = call.user, .friends = call.friends, .on = call.on, .form = call.form };
				if (const auto say = Held::Judge(held)) {
					if (!say->made && held.act == Held::Act::kCount) {
						a_answer = say->answer;
					}
					return say->made;  // laid there and taken back: no gift, and no second one
				}
			}
			if (a_asked.act == Act::kCountItem) {
				return true;
			}
			if (origin.object && (a_asked.act == Act::kTakeItem || a_asked.act == Act::kTakeAll || a_asked.act == Act::kDrop) && !FriendsUseTakes(a_asked, origin, a_stack.stackID, *frame, arg(0))) {
				return false;
			}
			if (origin.talk && a_asked.act == Act::kTakeItem && arg(0).IsObject()) {  // bought, whatever stage comes with it
				const auto from = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				const auto what = arg(0).Unpack<RE::TESForm*>();
				if (from && from->GetFormID() == PLAYER_REF && what && what->GetFormID() == GOLD) {
					QuestGifts::OursAlone(a_stack.stackID);
				}
			}
			if ((origin.object || origin.talk) && a_asked.act == Act::kSetStage && arg(0).IsInt()) {
				if (const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr) {
					QuestGifts::Set(a_stack.stackID, quest->GetFormID(), static_cast<std::uint16_t>(arg(0).GetSInt()));
				}
			}
			if (origin.object && a_asked.act == Act::kGiveItem && arg(0).IsObject() && arg(1).IsInt()) {
				const auto to = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
				// what was laid there and is taken back is no gift, and no second one
				return laidBefore || !to || to->GetFormID() != PLAYER_REF || ObjectGives(origin, a_stack.stackID, to, arg(0).Unpack<RE::TESForm*>(), arg(1).GetSInt());
			}
			if (a_asked.act == Act::kTravel) {
				const bool on = !arg(0).IsBool() || arg(0).GetBool();
				if (on || !KeepRules::OfBalcony(origin.quest != 0 ? QuestName(origin.quest) : std::string{}, OfDawnguard(origin.giver) ? origin.giver : 0)) {
					return true;
				}
				const bool may = KeepRules::MaySetTravel(on, true, BalconyOver());
				if (!may) {
					logs::info("Keeps: fast travel stays on: {} {} is done, and nothing would turn it on again", KeepRules::BALCONY_STORY, KeepRules::BALCONY_OVER);
				}
				return may;
			}
			if (a_asked.act == Act::kStartScene) {  // a trigger box's too: a scene the session started once is our player's then
				if (const auto scene = frame->self.IsObject() ? frame->self.Unpack<RE::BGSScene*>() : nullptr) {
					std::lock_guard guard{ lock };
					marks.Scene(scene->GetFormID(), WhoseRun(origin, a_stack.stackID));
				}
				return true;
			}
			if (a_asked.act == Act::kSetStage || a_asked.act == Act::kStartQuest) {
				const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr;
				if (quest && !quest->IsEnabled()) {  // a stage set on a quest that does not run starts it
					if (const auto name = QuestName(quest->GetFormID()); name == KeepRules::BALCONY && !KeepRules::MayBeginFight(name, BalconyOver())) {
						logs::info("Keeps: {} does not begin: {} {} is done", name, KeepRules::BALCONY_STORY, KeepRules::BALCONY_OVER);
						return false;
					}
					std::lock_guard guard{ lock };
					if (WhoseRun(origin, a_stack.stackID) == KeepRules::Whose::kOurs) {
						marks.OurStart(quest->GetFormID());
					}
				}
			}
			bool friends = false;
			if (origin.object) {
				std::lock_guard guard{ lock };
				friends = FriendsRun(origin, a_stack.stackID);
			}
			// what a friend's use takes, puts and gives was asked about above; what else it does to our player is below
			const bool items = a_asked.act == Act::kGiveItem || a_asked.act == Act::kTakeItem || a_asked.act == Act::kTakeAll || a_asked.act == Act::kDrop;
			if (origin.quest == 0 && (!friends || items)) {
				if (a_asked.act == Act::kTakeAll) {
					KeptIn(*frame, arg(0));  // a trigger's script, a mod's: nobody's stage, so it takes
				}
				return true;
			}

			if (a_asked.act == Act::kHold) {
				const bool made = JudgeHold(*a_asked.hold, *frame, origin, a_stack.stackID, arg);
				if (made && a_asked.function == "MoveTo") {
					if (const auto who = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr; who && who->GetFormID() == PLAYER_REF) {
						Crossings::MovedOurs(a_stack.stackID);
					}
				}
				return made;
			}
			if (a_asked.act == Act::kSetStage || a_asked.act == Act::kStartQuest) {
				const auto quest = frame->self.IsObject() ? frame->self.Unpack<RE::TESQuest*>() : nullptr;
				if (quest) {
					std::lock_guard guard{ lock };
					if (const auto whose = WhoseRun(origin, a_stack.stackID); whose != KeepRules::Whose::kOurs) {
						if (!KeepRules::MayBegin(whose, QuestSync::OnlyItsPlayerBegins(quest), quest->IsEnabled())) {
							++counts.notBegun;
							last = std::format("{}: {} not begun", Told(origin), QuestName(quest->GetFormID()));
							logs::info("Keeps: {} would begin {}, which each player plays for themselves: not begun here", Told(origin),
								QuestName(quest->GetFormID()));
							BeastBlood::Left(QuestName(quest->GetFormID()));
							return false;
						}
						const auto now = Clock::now();
						if (a_asked.act == Act::kSetStage && arg(0).IsInt()) {
							marks.Stage(quest->GetFormID(), static_cast<std::uint16_t>(arg(0).GetSInt()), now, whose);
						}
						marks.Start(quest->GetFormID(), now, whose);  // a stage set on a quest that does not run starts it
						const auto offer = quest->IsEnabled() ? nullptr : QuestRules::OwnQuestOf(QuestName(quest->GetFormID()));
						if (offer && offer->offers) {
							logs::info("Keeps: {} begins {}: left to the game", Told(origin), offer->editorId);
						}
					}
				}
				return true;
			}
			if (a_asked.act == Act::kAchievement) {
				std::lock_guard guard{ lock };
				if (WhoseIs(origin) != KeepRules::Whose::kPast) {
					return true;
				}
				++counts.pastAwards;
				logs::info("Keeps: {} (finished before our player came to it) would give an achievement: not given", QuestName(origin.quest));
				return false;
			}
			if (a_asked.act == Act::kCharacter) {
				if (origin.talk) {
					QuestGifts::OursAlone(a_stack.stackID);
				}
				std::lock_guard guard{ lock };
				if (WhoseRun(origin, a_stack.stackID) == KeepRules::Whose::kOurs) {
					return true;
				}
				++counts.calls;
				last = std::format("{}: {}.{} not run", Told(origin), a_asked.type, a_asked.function);
				logs::info("Keeps: {} would change what our player is ({}.{}): not run here", Told(origin), a_asked.type, a_asked.function);
				return false;
			}

			const auto self = frame->self.IsObject() ? frame->self.Unpack<RE::TESObjectREFR*>() : nullptr;
			if (!self || self->GetFormID() != PLAYER_REF) {
				return true;
			}
			if (origin.talk && a_asked.act == Act::kSetRace) {
				QuestGifts::OursAlone(a_stack.stackID);
			}
			if (origin.talk && a_asked.act == Act::kAddSpell && arg(0).IsObject()) {
				if (const auto spell = arg(0).Unpack<RE::SpellItem*>()) {
					QuestGifts::Taught(a_stack.stackID, spell->GetFormID(), 1);
				}
			}
			std::lock_guard guard{ lock };
			const auto      whose = WhoseRun(origin, a_stack.stackID);
			const bool      session = whose != KeepRules::Whose::kOurs;
			const auto      denied = [&](std::uint64_t& a_count, std::string a_what) {
				++a_count;
				counts.friendsChanges += friends ? 1 : 0;
				last = std::format("{}: {}", Told(origin), a_what);
				logs::info("Keeps: {} would {}: not done here", Told(origin), a_what);
			};
			switch (a_asked.act) {
			case Act::kTakeAll:
				if (session) {
					denied(counts.all, "take all they carry");
				} else {
					KeptIn(*frame, arg(0));
				}
				return !session;
			case Act::kSetRace:
				if (KeepRules::MaySetRace(whose)) {
					return true;
				}
				denied(counts.races, "set their race");
				return false;
			case Act::kAddSpell:
				{
					const auto spell = arg(0).IsObject() ? arg(0).Unpack<RE::SpellItem*>() : nullptr;
					if (!spell) {
						return true;
					}
					++counts.spells;
					const auto  type = spell->GetSpellType();
					if (friends && !KeepRules::MayAddSpellByFriend(type == RE::MagicSystem::SpellType::kSpell)) {
						denied(counts.curses, std::format("put the spell {:08X} on them, which the friend chose", spell->GetFormID()));
						return false;
					}
					const bool  constant = type == RE::MagicSystem::SpellType::kAbility || type == RE::MagicSystem::SpellType::kDisease;
					std::size_t harmful = 0;
					for (const auto* effect : spell->effects) {
						harmful += effect && effect->baseEffect && effect->baseEffect->IsDetrimental() ? 1 : 0;
					}
					if (KeepRules::MayAddSpell(session, constant, harmful, spell->effects.size())) {
						if (spellsSaid.emplace(origin.quest, spell->GetFormID()).second) {
							logs::info("Keeps: {} ({}, {}) puts the spell {:08X} on them: let through", QuestName(origin.quest), origin.function, session ? "a stage another player set" : "our own", spell->GetFormID());
						}
						return true;
					}
					denied(counts.curses, std::format("put the spell {:08X} on them, which only harms", spell->GetFormID()));
					return false;
				}
			case Act::kValue:
				{
					if (!arg(0).IsString() || !arg(1).IsFloat()) {
						return true;
					}
					const auto value = arg(0).GetString();
					const auto asked = arg(1).GetFloat();
					const auto may = KeepRules::MayChange(ledger, session, origin.quest, KeepRules::ValueId(value), asked);
					if (may == asked || !(asked < 0.0f)) {
						return true;
					}
					denied(counts.values, std::format("lower {} by {} ({} of it the quest's own)", value, -asked, -may));
					arg(1).SetFloat(may);
					return may < 0.0f;
				}
			case Act::kGiveItem:
			case Act::kTakeItem:
				{
					if (!arg(0).IsObject() || !arg(1).IsInt()) {
						return true;
					}
					const auto form = arg(0).Unpack<RE::TESForm*>();
					if (!form) {
						return true;
					}
					const auto ref = form->As<RE::TESObjectREFR>();
					const auto base = ref ? ref->GetBaseObject() : form->As<RE::TESBoundObject>();
					const int  asked = arg(1).GetSInt();
					if (!base) {
						// a list of forms: the engine's own business, but for what a finished story quest gives (KeepRules::PAST_GIFTS)
						return a_asked.act != Act::kGiveItem || whose != KeepRules::Whose::kPast;
					}
					if (a_asked.act == Act::kGiveItem && whose == KeepRules::Whose::kPast && !KeepRules::PastGives(base->GetFormID())) {
						++counts.pastItems;
						logs::info("Keeps: {} (finished before our player came to it) would give {} x{}: not given", QuestName(origin.quest), base->GetName(), asked);
						return false;
					}
					if (a_asked.act == Act::kGiveItem) {
						ledger.Give(origin.quest, KeepRules::Kind::kItem, base->GetFormID(), asked);
						return true;
					}
					const bool thing = session && (ref || HeldFor(self, base, origin.quest) || Swapped(base));
					const int  may = KeepRules::MayTake(ledger, { session, base->GetFormID() == GOLD, thing, origin.quest, base->GetFormID(), asked });
					if (may >= asked) {
						counts.allowed += session ? 1 : 0;
						return true;
					}
					denied(counts.items, std::format("take {} x{} ({} of it the quest's own)", base->GetName(), asked, may));
					if (may > 0) {
						arg(1).SetSInt(may);
					}
					return may > 0;
				}
			default:
				return true;
			}
		}

		CallResult CallHook(IFunction* a_function, const RE::BSTSmartPointer<Stack>& a_stack, ErrorLogger* a_logger, VM* a_vm, bool a_tasklet)
		{
			// the table is the function's own: the one asked about is the struct it lies in
			const auto table = *reinterpret_cast<const std::uintptr_t*>(a_function);
			const auto asked = reinterpret_cast<const Asked*>(table - sizeof(std::uintptr_t) - offsetof(Asked, table));
			std::optional<std::int32_t> answer;
			if (a_stack && !Judge(*asked, *a_stack, answer)) {
				// Also right for a function the script waits on (latent): the stack is put to sleep in the call left out here
				// (+14A9C10 calls +14B9EE0), so nothing has to wake it. Never leave out a latent function's code itself.
				if (answer) {
					a_stack->returnValue.SetSInt(*answer);
				} else {
					a_stack->returnValue.SetNone();
				}
				return CallResult::kCompleted;
			}
			return asked->call(a_function, a_stack, a_logger, a_vm, a_tasklet);
		}

		IFunction* FunctionOf(VM& a_vm, std::string_view a_type, std::string_view a_name, bool* a_unlinked = nullptr)
		{
			RE::BSTSmartPointer<ObjectTypeInfo> type;
			if (!a_vm.GetScriptObjectType1(RE::BSFixedString{ std::string{ a_type }.c_str() }, type) || !type || !type->IsLinkedValid()) {
				if (a_unlinked) {  // one whose link failed is as it will be
					*a_unlinked = !type || type->linkedValid != ObjectTypeInfo::LinkValidState::kLinkedInvalid;
				}
				return nullptr;
			}
			const auto functions = type->GetMemberFuncIter();
			const std::string name{ a_name };
			for (std::uint32_t i = 0; i < type->GetNumMemberFuncs(); ++i) {
				const auto function = functions[i].func.get();
				if (function && ::_stricmp(function->GetName().c_str(), name.c_str()) == 0) {
					return function;
				}
			}
			const auto globals = type->GetGlobalFuncIter();
			for (std::uint32_t i = 0; i < type->GetNumGlobalFuncs(); ++i) {
				const auto function = globals[i].func.get();
				if (function && ::_stricmp(function->GetName().c_str(), name.c_str()) == 0) {
					return function;
				}
			}
			return nullptr;
		}

		// Gives each function its table. Asked before every stage made: a load may have made the script types anew.
		void AskAll()
		{
			const auto vm = VM::GetSingleton();
			if (!vm) {
				return;
			}
			KeepRules::Looked now{ .installed = true, .looked = true };
			auto&             lost = now.lost;
			for (const auto& asked : AllAsked()) {
				bool       unlinked = false;
				const auto function = FunctionOf(*vm, asked->type, asked->function, &unlinked);
				if (!function && (asked->act == Act::kTeachWord || asked->act == Act::kUnlockWord)) {
					continue;  // only told of (QuestGifts): nothing here is kept off our player by it
				}
				if (!function && asked->act == Act::kShow) {
					continue;  // the type is there once a script uses it: asked again before each use; no part of the guard over stages
				}
				if (!function && (asked->act == Act::kGhost || asked->act == Act::kPlace || asked->act == Act::kWait || asked->act == Act::kRaise)) {
					continue;  // a boss's own (Bosses), and a raise that is only told of: nothing of our player is kept by it
				}
				if (!function && unlinked) {
					now.unlinked.push_back(std::format("{}.{}", asked->type, asked->function));
					continue;
				}
				if (!function) {
					lost.push_back(std::format("{}.{}", asked->type, asked->function));
					static std::set<std::string> said;
					if (said.insert(lost.back()).second) {
						logs::warn("Keeps: {} is not in this game: a friend's stage that calls it is not stopped", lost.back());
					}
					continue;
				}
				auto&      held = *reinterpret_cast<std::uintptr_t*>(function);
				const auto ours = reinterpret_cast<std::uintptr_t>(&asked->table[1]);
				if (held == ours) {
					continue;
				}
				if (asked->original == 0) {
					const auto slots = function->GetIsNative() ? NATIVE_SLOTS : SCRIPT_SLOTS;
					std::copy_n(reinterpret_cast<const std::uintptr_t*>(held) - 1, slots + 1, asked->table.begin());
					asked->call = reinterpret_cast<CallFn>(asked->table[CALL_SLOT + 1]);
					asked->table[CALL_SLOT + 1] = reinterpret_cast<std::uintptr_t>(&CallHook);
					asked->original = held;
				} else if (asked->original != held) {
					logs::warn("Keeps: {}.{} came back as another kind of function: left as it is", asked->type, asked->function);
					lost.push_back(std::format("{}.{}", asked->type, asked->function));
					continue;
				}
				std::atomic_ref{ held }.store(ours, std::memory_order_release);
			}
			std::lock_guard guard{ lock };
			looked = std::move(now);
		}

		bool Whole()
		{
			std::lock_guard guard{ lock };
			return KeepRules::GuardOf(looked) == KeepRules::Guard::kWhole;
		}

		// The script engine's object of a reference, as a script class of the game's own.
		RE::BSTSmartPointer<Object> ObjectOf(RE::TESForm* a_ref, const char* a_class)
		{
			const auto vm = VM::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			RE::BSTSmartPointer<Object> object;
			if (!a_ref || !policy) {
				return object;
			}
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			if (!vm->FindBoundObject(handle, a_class, object) || !object) {
				if (!vm->CreateObject2(a_class, object) || !object) {
					object.reset();
					return object;
				}
				vm->GetObjectBindPolicy()->BindObject(object, handle);
			}
			return object;
		}

		// ---- which fragment the game runs for a stage ----

		struct Setting
		{
			std::uint32_t quest = 0;
			KeepRules::By whose;
		};
		thread_local Setting setting;  // the stage whose event the game's sink is on, on this thread

		using StageFn = RE::BSEventNotifyControl (*)(RE::BSTEventSink<RE::TESQuestStageEvent>*, const RE::TESQuestStageEvent*, RE::BSTEventSource<RE::TESQuestStageEvent>*);
		StageFn originalStage = nullptr;

		RE::BSEventNotifyControl StageHook(RE::BSTEventSink<RE::TESQuestStageEvent>* a_sink, const RE::TESQuestStageEvent* a_event,
			RE::BSTEventSource<RE::TESQuestStageEvent>* a_source)
		{
			const auto before = setting;
			setting = {};
			if (a_event && a_event->formID != 0) {
				const bool      startUp = QuestSync::StartUpStage(RE::TESForm::LookupByID<RE::TESQuest>(a_event->formID), a_event->stage);
				std::lock_guard guard{ lock };
				setting = { a_event->formID, marks.WhoseStage(a_event->formID, a_event->stage, startUp, Clock::now()) };
				counts.stages += setting.whose != KeepRules::Whose::kOurs ? 1 : 0;
			}
			const auto result = originalStage(a_sink, a_event, a_source);
			setting = before;
			return result;
		}

		using DispatchFn = bool (*)(VM*, RE::VMHandle, const RE::BSFixedString&, const RE::BSFixedString&, IFunctionArguments*, RE::BSTSmartPointer<IStackCallbackFunctor>&);
		DispatchFn originalDispatch = nullptr;
		constexpr std::size_t DISPATCH_SLOT = 0x28;  // DispatchMethodCall2

		bool DispatchHook(VM* a_vm, RE::VMHandle a_handle, const RE::BSFixedString& a_script, const RE::BSFixedString& a_function, IFunctionArguments* a_args,
			RE::BSTSmartPointer<IStackCallbackFunctor>& a_result)
		{
			if (setting.quest != 0) {
				std::lock_guard guard{ lock };
				marks.Fragment(setting.quest, a_function.c_str() ? a_function.c_str() : "", setting.whose);  // before it can run
				counts.fragments += setting.whose != KeepRules::Whose::kOurs ? 1 : 0;
			}
			return originalDispatch(a_vm, a_handle, a_script, a_function, a_args, a_result);
		}
	}

	bool Install()
	{
		const auto game = RE::SkyrimVM::GetSingleton();
		const auto vm = VM::GetSingleton();
		if (installed || !game || !vm) {
			return installed;
		}
		// the objects' own tables: no address of a table is needed
		const auto sink = static_cast<RE::BSTEventSink<RE::TESQuestStageEvent>*>(game);
		const auto dispatch = *reinterpret_cast<const std::uintptr_t*>(vm);
		if (!VtableHook::Slot<DispatchFn>(dispatch, DISPATCH_SLOT, &DispatchHook, originalDispatch, "Keeps", "script engine's method call") ||
			!VtableHook::Slot<StageFn>(*reinterpret_cast<const std::uintptr_t*>(sink), 1, &StageHook, originalStage, "Keeps", "script engine's stage event")) {
			logs::warn("Keeps: a friend's stage takes from our player what it takes from its own");
			return false;
		}
		installed = true;
		return true;
	}

	KeepRules::Looked Looked()
	{
		if (!installed) {
			return {};
		}
		std::lock_guard guard{ lock };
		auto            out = looked;
		out.installed = true;
		return out;
	}

	namespace
	{
		int balconyRefused = 0;  // how often what remains of the balcony's roof did not take its animation, in this world
	}

	void AfterLoad()
	{
		balconyRefused = 0;
		BeforeUse();
	}

	void BalconyFrame()
	{
		static std::chrono::steady_clock::time_point next{};
		static std::chrono::steady_clock::time_point asked{};
		const auto                                   now = std::chrono::steady_clock::now();
		const auto                                   player = RE::PlayerCharacter::GetSingleton();
		if (now < next || !player || !player->Is3DLoaded()) {
			return;
		}
		next = now + std::chrono::seconds{ 2 };
		if (!BalconyOver()) {
			return;
		}
		const auto fight = QuestSync::StagesHere(KeepRules::BALCONY, KeepRules::BALCONY_LAST, 0);
		const auto data = RE::TESDataHandler::GetSingleton();
		const auto vm = VM::GetSingleton();
		if (!fight || !data || !vm) {
			return;
		}
		constexpr auto PLUGIN = "Dawnguard.esm";
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		if (KeepRules::EndsFight(true, fight->running, fight->first)) {
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(KeepRules::BALCONY);
			const auto music = RE::TESForm::LookupByID<RE::BGSMusicType>(0x0008CDA3);  // the music its stage 220 adds
			auto       object = ObjectOf(quest, "Quest");
			auto       song = ObjectOf(music, "MusicType");
			const bool ends = object && vm->DispatchMethodCall1(object, "Stop", RE::MakeFunctionArguments(), none);
			const bool quiet = song && vm->DispatchMethodCall1(song, "Remove", RE::MakeFunctionArguments(), none);
			const bool sky = vm->DispatchStaticCall("Weather", "ReleaseOverride", RE::MakeFunctionArguments(), none);
			const bool travel = vm->DispatchStaticCall("Game", "EnableFastTravel", RE::MakeFunctionArguments(true), none);
			logs::info("Keeps: {} runs though its story is over: ended here (stop={} music={} sky={} travel={})", KeepRules::BALCONY, ends ? 1 : 0, quiet ? 1 : 0, sky ? 1 : 0, travel ? 1 : 0);
			for (const auto id : KeepRules::BALCONY_ZERO) {
				if (auto global = ObjectOf(data->LookupForm(id, PLUGIN), "GlobalVariable")) {
					vm->DispatchMethodCall1(global, "SetValue", RE::MakeFunctionArguments(0.0f), none);
				}
			}
		}
		const auto roof = data->LookupForm<RE::TESObjectREFR>(KeepRules::BALCONY_ROOF, PLUGIN);
		const auto remains = data->LookupForm<RE::TESObjectREFR>(KeepRules::BALCONY_REMAINS, PLUGIN);
		if (!roof || !remains || now - asked < std::chrono::seconds{ 10 } ||
			!KeepRules::OpensHall(true, fight->first, !roof->IsDisabled(), roof->Is3DLoaded() && remains->Is3DLoaded())) {
			return;
		}
		asked = now;
		if (!remains->NotifyAnimationGraph(RE::BSFixedString{ "Stage2" })) {  // engine-direct: all that a script's PlayAnimation does with a thing that is no actor, +A47370, and it says whether the graph took it
			// Asked again: without it the way stays shut, and the roof is the sign of that. Drawn and refused three times it is most
			// likely in that position already, and the roof would stay for good.
			if (++balconyRefused == 1) {
				logs::info("Keeps: the hall before the balcony: what remains of its roof did not take its animation, asked again");
			}
			if (balconyRefused < 3) {
				return;
			}
			logs::warn("Keeps: the hall before the balcony is opened without that animation, refused {} times", balconyRefused);
		}
		balconyRefused = 0;
		for (const auto id : KeepRules::BALCONY_OFF) {
			if (const auto ref = data->LookupForm<RE::TESObjectREFR>(id, PLUGIN); ref && !ref->IsDisabled()) {
				Disable(ref);
			}
		}
		Disable(roof);
		if (const auto valley = data->LookupForm(0x000BB5, PLUGIN)) {  // where a trigger on the way spares a vampire the sun, as the fight's end does
			if (auto spared = ObjectOf(data->LookupForm(0x000969, "Update.esm"), "FormList")) {
				vm->DispatchMethodCall1(spared, "RemoveAddedForm", RE::MakeFunctionArguments(static_cast<RE::TESForm*>(valley)), none);
			}
		}
		vm->DispatchStaticCall("Weather", "ReleaseOverride", RE::MakeFunctionArguments(), none);  // the trigger's, whose word nothing else takes back here
		logs::info("Keeps: the hall before the balcony is opened: {} {} is done, and its fight was not won here", KeepRules::BALCONY_STORY, KeepRules::BALCONY_OVER);
	}

	void BeforeUse()
	{
		if (installed) {
			AskAll();
		}
	}

	bool BeforeStage(const RE::TESQuest* a_quest, std::uint16_t a_stage, bool a_past, bool a_near, bool a_now, Clock::time_point a_heard)
	{
		if (!installed || !a_quest) {
			return false;
		}
		AskAll();
		const auto      now = Clock::now();
		const KeepRules::By whose{ a_past ? KeepRules::Whose::kPast : KeepRules::Whose::kSession, !a_near, !a_now, a_heard };
		const bool whole = Whole();
		std::lock_guard guard{ lock };
		marks.Stage(a_quest->GetFormID(), a_stage, now, whose);
		marks.Start(a_quest->GetFormID(), now, whose);  // a stage set on a quest that does not run starts it
		return whole;
	}

	bool BeforeStart(const RE::TESQuest* a_quest, bool a_near)
	{
		if (!installed || !a_quest) {
			return false;
		}
		AskAll();
		const bool whole = Whole();
		std::lock_guard guard{ lock };
		marks.Start(a_quest->GetFormID(), Clock::now(), { KeepRules::Whose::kSession, !a_near, true });  // when it began there is not said
		return whole;
	}

	bool StartedByPast(std::uint32_t a_quest)
	{
		std::lock_guard guard{ lock };
		return marks.StartedByPast(a_quest, Clock::now());
	}

	void Given(std::uint32_t a_quest, std::uint32_t a_item, std::uint32_t a_count)
	{
		std::lock_guard guard{ lock };
		ledger.Give(a_quest, KeepRules::Kind::kItem, a_item, static_cast<int>((std::min<std::uint32_t>)(a_count, KeepRules::MAX_COUNT)));
	}

	bool HandOver(RE::TESObjectREFR* a_thing)
	{
		const auto vm = VM::GetSingleton();
		auto object = ObjectOf(RE::PlayerCharacter::GetSingleton(), "Actor");
		if (!vm || !a_thing || !object) {
			return false;
		}
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		if (a_thing->IsDisabled()) {
			auto thing = ObjectOf(a_thing, "ObjectReference");
			ActionLog::Did("enable", a_thing);
			if (!thing || !vm->DispatchMethodCall1(thing, "Enable", RE::MakeFunctionArguments(false), none)) {
				return false;
			}
		}
		// a reference: moved out of what holds it, one at most, nothing when our player has it already (+A415C0, +A564C0)
		ActionLog::Did("give to our player", a_thing);
		return vm->DispatchMethodCall1(object, "AddItem", RE::MakeFunctionArguments(static_cast<RE::TESForm*>(a_thing), std::int32_t{ 1 }, false), none);
	}

	bool Hand(RE::TESForm* a_thing, std::uint32_t a_count, RE::TESForm* a_instead)
	{
		const auto vm = VM::GetSingleton();
		auto       object = ObjectOf(RE::PlayerCharacter::GetSingleton(), "Actor");
		if (!vm || !a_thing || !object) {
			return false;
		}
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		ActionLog::Did("give an item to", RE::PlayerCharacter::GetSingleton());
		// the script engine's own AddItem: it draws from a leveled list as a stage's fragment does
		if (!vm->DispatchMethodCall1(object, "AddItem", RE::MakeFunctionArguments(static_cast<RE::TESForm*>(a_thing), static_cast<std::int32_t>(a_count), false), none)) {
			return false;
		}
		if (a_instead) {  // nothing when they have none
			vm->DispatchMethodCall1(object, "RemoveItem",
				RE::MakeFunctionArguments(static_cast<RE::TESForm*>(a_instead), std::int32_t{ 1 }, true, static_cast<RE::TESObjectREFR*>(nullptr)), none);
		}
		return true;
	}

	bool Enable(RE::TESObjectREFR* a_thing)
	{
		const auto vm = VM::GetSingleton();
		auto       thing = ObjectOf(a_thing, "ObjectReference");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && thing && vm->DispatchMethodCall1(thing, "Enable", RE::MakeFunctionArguments(false), none);
	}

	bool Disable(RE::TESObjectREFR* a_thing)
	{
		const auto vm = VM::GetSingleton();
		auto       thing = ObjectOf(a_thing, "ObjectReference");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		ActionLog::Did("disable", a_thing);
		return vm && thing && vm->DispatchMethodCall1(thing, "Disable", RE::MakeFunctionArguments(false), none);
	}

	bool Rise(RE::TESObjectREFR* a_thing, float a_height, float a_speed)
	{
		const auto vm = VM::GetSingleton();
		auto       thing = ObjectOf(a_thing, "ObjectReference");
		if (!vm || !thing || !a_thing->Is3DLoaded()) {
			return false;
		}
		const auto degrees = [](float a_angle) { return RE::rad_to_deg(a_angle); };
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		ActionLog::Did("move", a_thing);
		return vm->DispatchMethodCall1(thing, "TranslateTo",
			RE::MakeFunctionArguments(a_thing->GetPositionX(), a_thing->GetPositionY(), static_cast<float>(a_height), degrees(a_thing->GetAngleX()), degrees(a_thing->GetAngleY()), degrees(a_thing->GetAngleZ()),
				static_cast<float>(a_speed), 0.0f),
			none);
	}

	bool Activate(RE::TESObjectREFR* a_thing, RE::TESObjectREFR* a_by)
	{
		const auto vm = VM::GetSingleton();
		auto       thing = ObjectOf(a_thing, "ObjectReference");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		ActionLog::Did("use", a_thing);
		return vm && thing && vm->DispatchMethodCall1(thing, "Activate", RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_by), false), none);
	}

	bool Call(RE::BSTSmartPointer<Object>& a_script, const char* a_function)
	{
		const auto vm = VM::GetSingleton();
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && a_script && vm->DispatchMethodCall1(a_script, a_function, RE::MakeFunctionArguments(), none);
	}

	bool Call(RE::BSTSmartPointer<Object>& a_script, const char* a_function, bool a_value)
	{
		const auto vm = VM::GetSingleton();
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && a_script && vm->DispatchMethodCall1(a_script, a_function, RE::MakeFunctionArguments(static_cast<bool>(a_value)), none);
	}

	bool EndScene(RE::BGSScene* a_scene)
	{
		const auto vm = VM::GetSingleton();
		auto       scene = ObjectOf(a_scene, "Scene");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && scene && vm->DispatchMethodCall1(scene, "Stop", RE::MakeFunctionArguments(), none);
	}

	bool BeginScene(RE::BGSScene* a_scene)
	{
		const auto vm = VM::GetSingleton();
		auto       scene = ObjectOf(a_scene, "Scene");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && scene && vm->DispatchMethodCall1(scene, "ForceStart", RE::MakeFunctionArguments(), none);
	}

	bool GiveRace(RE::Actor* a_actor, RE::TESRace* a_race)
	{
		const auto vm = VM::GetSingleton();
		auto       actor = ObjectOf(a_actor, "Actor");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		ActionLog::Did("give a race", a_actor);
		return vm && actor && a_race && vm->DispatchMethodCall1(actor, "SetRace", RE::MakeFunctionArguments(static_cast<RE::TESRace*>(a_race)), none);
	}

	bool GiveBack(RE::TESObjectREFR* a_from, RE::Actor* a_to, RE::BGSOutfit* a_outfit)
	{
		const auto vm = VM::GetSingleton();
		auto       from = ObjectOf(a_from, "ObjectReference");
		auto       to = ObjectOf(a_to, "Actor");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		if (!vm || !from || !to || !a_outfit) {
			return false;
		}
		ActionLog::Did("give back all of", a_from);
		return vm->DispatchMethodCall1(from, "RemoveAllItems", RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_to), false, false), none) &&  // as the story's script does
		       vm->DispatchMethodCall1(to, "SetOutfit", RE::MakeFunctionArguments(static_cast<RE::BGSOutfit*>(a_outfit), false), none);
	}

	bool MoveAll(RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to)
	{
		const auto vm = VM::GetSingleton();
		auto       from = ObjectOf(a_from, a_from && a_from->Is(RE::FormType::ActorCharacter) ? "Actor" : "ObjectReference");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		if (!vm || !from || !a_to) {
			return false;
		}
		ActionLog::Did("move all of", a_from);
		return vm->DispatchMethodCall1(from, "RemoveAllItems", RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_to), true, false), none);  // the owners kept, the quest items left: as MQ201's stage 90
	}

	bool SetGlobal(RE::TESGlobal* a_global, float a_value)
	{
		const auto vm = VM::GetSingleton();
		auto       global = ObjectOf(a_global, "GlobalVariable");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && global && vm->DispatchMethodCall1(global, "SetValue", RE::MakeFunctionArguments(static_cast<float>(a_value)), none);
	}

	bool AddSpell(RE::SpellItem* a_spell)
	{
		const auto vm = VM::GetSingleton();
		auto       object = ObjectOf(RE::PlayerCharacter::GetSingleton(), "Actor");
		RE::BSTSmartPointer<IStackCallbackFunctor> none;
		return vm && a_spell && object && vm->DispatchMethodCall1(object, "AddSpell", RE::MakeFunctionArguments(static_cast<RE::SpellItem*>(a_spell), true), none);
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<KeepRules::Ledger::Row> rows;
		{
			std::lock_guard guard{ lock };
			rows = ledger.Rows();
		}
		// a thing made as the game ran has no name a load can find again
		std::erase_if(rows, [](const auto& a_row) { return a_row.quest >= 0xFF000000 || (a_row.kind == KeepRules::Kind::kItem && a_row.id >= 0xFF000000); });
		if (rows.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_KEEPS, COSAVE_KEEPS_VERSION)) {
			logs::warn("Co-save: could not open the record of what quests gave");
			return;
		}
		const auto count = static_cast<std::uint32_t>(rows.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(rows.data(), static_cast<std::uint32_t>(rows.size() * sizeof(rows[0])));
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		using Row = KeepRules::Ledger::Row;
		std::uint32_t count = 0;
		if (a_version != COSAVE_KEEPS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) ||
			count > KeepRules::MAX_LEDGER || a_length != sizeof(count) + count * sizeof(Row)) {
			logs::warn("Co-save: a record of what quests gave that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<Row> rows;
		for (std::uint32_t i = 0; i < count; ++i) {
			Row row;
			if (a_intf->ReadRecordData(&row, sizeof(row)) != sizeof(row)) {
				logs::warn("Co-save: the record of what quests gave ended early");
				break;
			}
			// a quest or an item of a plugin this load order lacks is gone
			if (a_intf->ResolveFormID(row.quest, row.quest) && (row.kind != KeepRules::Kind::kItem || a_intf->ResolveFormID(row.id, row.id))) {
				rows.push_back(row);
			}
		}
		std::lock_guard guard{ lock };
		ledger.Load(rows);
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		ledger.Load({});
		marks.Clear();
		screens.Clear();
		objectRuns.Clear();
		anyOpen = false;
		BeastBlood::Clear();
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args.starts_with("spell ")) {
			std::uint32_t id = 0;
			const auto    text = a_args.substr(6);
			std::from_chars(text.data(), text.data() + text.size(), id, 16);
			const auto spell = RE::TESForm::LookupByID<RE::SpellItem>(id);
			const auto player = RE::PlayerCharacter::GetSingleton();
			return spell && player ? std::format("spell={:08X} has={}", id, player->HasSpell(spell) ? 1 : 0) : "keeps: no such spell";
		}
		if (a_args == "awards off") {
			if (!AwardsBlocked()) {
				VtableHook::Slot<AwardFn>(RE::VTABLE_BSWin32AwardsSystemUtility[0].address(), AWARD_SLOT, &NoAward, originalAward, "Keeps", "giving of achievements (a test asked)");
			}
			const bool blocked = AwardsBlocked();
			return std::format("awards={} asked={} exit={} stopped={}", blocked ? "off" : "on", blocked ? 1 : 0, blocked ? 1 : 0, awardsStopped.load());
		}
		if (a_args == "blood") {
			return "blood: " + BeastBlood::Describe();
		}
		if (a_args == "awards probe") {  // a script's call of one that does not exist, down the whole way: `stopped` counts it
			const auto vm = VM::GetSingleton();
			if (!AwardsBlocked() || !vm) {
				return "keeps: achievements are not blocked: nothing tried";
			}
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			return vm->DispatchStaticCall("Game", "AddAchievement", RE::MakeFunctionArguments(static_cast<std::int32_t>(NO_SUCH_AWARD)), none) ? "keeps: sent" : "keeps: the script engine took no call";
		}
		if (a_args.starts_with("strip ")) {
			std::uint32_t id = 0;
			const auto    text = a_args.substr(6);
			std::from_chars(text.data(), text.data() + text.size(), id, 16);
			const auto to = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto vm = VM::GetSingleton();
			if (!to || !player || !vm) {
				return "keeps: no such container";
			}
			auto object = ObjectOf(player, "Actor");
			if (!object) {
				return "keeps: the script engine made no object for our player";
			}
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			const auto args = RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(to), false, false);
			const bool sent = vm->DispatchMethodCall1(object, "RemoveAllItems", args, none);
			return sent ? "keeps: sent" : "keeps: the script engine took no call";
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto race = player ? player->GetRace() : nullptr;
		const auto values = player ? player->AsActorValueOwner() : nullptr;
		std::size_t asked = 0;
		for (const auto& one : AllAsked()) {
			asked += one->original != 0 ? 1 : 0;
		}
		std::lock_guard guard{ lock };
		return std::format("race={:08X} souls={:.0f} installed={} asked={}/{} stages={} fragments={} items={} all={} races={} values={} spells={} curses={} calls={} allowed={} pastItems={} pastAwards={} testAwards={} again={} notLeft={} notBegun={} friendsUse={} friendsBoxes={} friendsChanges={} leftOpen={} moves={} farShakes={} lastMove=\"{}\" ledger={} last=\"{}\"", race ? race->GetFormID() : 0,
			values ? values->GetActorValue(RE::ActorValue::kDragonSouls) : 0.0f, installed ? 1 : 0, asked,
			AllAsked().size(), counts.stages, counts.fragments, counts.items, counts.all, counts.races, counts.values, counts.spells, counts.curses, counts.calls, counts.allowed, counts.pastItems, counts.pastAwards, awardsStopped.load(), counts.again, counts.notLeft, counts.notBegun, counts.friendsUse, counts.friendsBoxes, counts.friendsChanges, counts.leftOpen, counts.moves, farShakes.load(), lastMove, ledger.Size(), last);
	}
}
