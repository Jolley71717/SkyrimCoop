#include "game/QuestSync.h"

#include "ActionLog.h"
#include "MainThread.h"
#include "Text.h"
#include "game/Apocrypha.h"
#include "game/BranchRules.h"
#include "game/BusyRules.h"
#include "game/Console.h"
#include "game/Crossings.h"
#include "game/GiftRules.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/ModRules.h"
#include "game/PutByRules.h"
#include "game/QuestGifts.h"
#include "game/QuestRules.h"
#include "game/QuestSyncParts.h"
#include "game/RemotePlayers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The session's word made here: whether our player is free for it, a stage, an objective or an end made, and what a stage not made
// here still owes our player. The main thread; the script engine's threads ask for the branches (branchLock).
namespace QuestSync
{
	inline namespace Parts
	{
		ModRules::Warnings warnings;  // the stages everyone goes along with, their warning up
		std::uint64_t      warned = 0;
		QuestRules::Maker              maker;
		QuestRules::MoveGuard          guard;
		std::vector<Check>   checks;
		constexpr std::size_t MAX_CHECKS = 256;
		std::vector<OwedWord>   owedWords;
		std::set<std::uint32_t> wordsLost;  // words the engine would not teach within OWED_WAIT: not asked for again until a load
		std::vector<OwedSwitch> owedSwitches;
		std::mutex            branchLock;  // the script engine's threads ask
		BranchRules::Branches branches;    // under it
		std::vector<Handed> handed;
		constexpr auto       OWED_WAIT = std::chrono::seconds{ 30 };
		QuestRules::StoryStarter story;            // brings our player's story through the quests the session has ended
		QuestRules::OfferStarter offers;           // begins what the story offers each player, where this game did not
		Clock::time_point    nextOffers{};
		BusyRules::Watch     busyWatch;            // our player's talk or scene holds the session's steps back
		bool                 busyHolds = false;    // ... now, with something waiting (said once)
		std::string lastMoved = "none";
		std::string lastMade = "none";
		std::string lastUnmade = "none";

		// A failed objective is made by the game's own SetObjectiveFailed (the script command beside GetObjectiveFailed,
		// as SetObjectiveCompleted makes a completed one), when this game's command table has it with the parameters
		// SetObjectiveCompleted takes (a quest, an objective, a flag): read once at Install, and said in the log.
		bool canFailObjective = false;

		bool FailObjectiveCommand()
		{
			const auto fail = RE::SCRIPT_FUNCTION::LocateScriptCommand("SetObjectiveFailed");
			const auto complete = RE::SCRIPT_FUNCTION::LocateScriptCommand("SetObjectiveCompleted");
			const auto sameParams = [&] {
				if (!fail || !complete || !fail->executeFunction || fail->numParams != complete->numParams || fail->numParams != 3 || !fail->params ||
					!complete->params) {
					return false;
				}
				for (std::uint16_t i = 0; i < fail->numParams; ++i) {
					if (fail->params[i].paramType.get() != complete->params[i].paramType.get()) {
						return false;
					}
				}
				return fail->params[0].paramType.get() == RE::SCRIPT_PARAM_TYPE::kQuest;
			}();
			if (sameParams) {
				logs::info("Quests: the game's SetObjectiveFailed takes a quest, an objective and a flag: a failed objective is made here");
			} else {
				logs::warn("Quests: the game's SetObjectiveFailed is {} (parameters: {}); a failed objective is counted, not made (failedKept=)",
					fail ? "not as SetObjectiveCompleted" : "not there", fail ? fail->numParams : 0);
			}
			return sameParams;
		}

		// A failed end: the console has no command for it (a quest fails by its stage's log entry, which `setstage` runs as
		// it ran where it failed), so a quest the session's word has failed and whose stages did not fail here (one held
		// far and given up, a branch this game took another way) is failed as the stage path does it (+3E1F60): TESQuest::
		// SetFailed marks it failed and completed, saves its flags, shows the notice and takes it off the active quests
		// (a miscellaneous one: neither), then the player's list of quest targets drops it. The session's past is made
		// without the notice (QuestRules::HowToFail). Never on a quest that completed here: its end was the other way.
		// Nothing of it is said back: neither function sends a stage or start/stop event, and the poll reads the failed
		// end, which the session's word holds already.
		QuestRules::FailWay FailHere(RE::TESQuest* a_quest, std::uint32_t a_reporter)
		{
			const auto way = QuestRules::HowToFail(a_quest->IsCompleted(), Failed(a_quest), a_reporter);
			if (way == QuestRules::FailWay::kKept) {
				return way;
			}
			if (way == QuestRules::FailWay::kTold) {
				using SetFailed = void (*)(RE::TESQuest*, bool);
				static REL::Relocation<SetFailed> setFailed{ REL::RelocationID(24469, 24988) };  // +3D03D0; SE +370020
				setFailed(a_quest, true);
			} else {
				// engine-direct: SetFailed always shows its notice, not wanted for the past; its other steps, in its order, +3D03D0
				a_quest->data.flags.set(RE::QuestFlag::kFailed, RE::QuestFlag::kCompleted);
				a_quest->AddChange(RE::TESQuest::ChangeFlags::kQuestFlags);
				if (a_quest->GetType() != RE::QUEST_DATA::Type::kMiscellaneous) {
					// engine-direct: as above, +3D03D0
					a_quest->data.flags.reset(RE::QuestFlag::kActive);
				}
			}
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				using DropTargets = void (*)(RE::PlayerCharacter*, RE::TESQuest*);
				static REL::Relocation<DropTargets> dropTargets{ REL::RelocationID(39440, 40516) };  // +74B6A0; SE +6A4490
				dropTargets(player, a_quest);
			}
			return way;
		}

		// A game write made here asserts the main thread (MainThread::Assert: off it, logged once and counted, offmain=).
		void NoteThread()
		{
			MainThread::Assert("Quests: a console command run");
		}

		// False only when the game made no script to run it in (norun). A command the console could not compile is not
		// seen here: what is made is read again after CHECK_AFTER (unmade), and a stage that never reads done is stuck.
		bool Run(const std::string& a_command)
		{
			NoteThread();
			if (!Console::Run(a_command).empty()) {  // the reason it did not run; empty when it did
				++counts.noRun;
				return false;
			}
			return true;
		}

		QuestRules::Place PlaceOf(const RE::TESObjectREFR* a_ref)
		{
			QuestRules::Place place;
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				return place;
			}
			const auto world = a_ref->GetWorldspace();
			place.space = cell->IsInteriorCell() || !world ? cell->GetFormID() : world->GetFormID();
			const auto at = a_ref->GetPosition();
			place.x = at.x;
			place.y = at.y;
			place.z = at.z;
			return place;
		}

		bool Near(std::uint32_t a_playerId)
		{
			if (a_playerId == 0) {
				return false;
			}
			const auto standIn = RemotePlayers::StandInOf(a_playerId);
			const auto player = Player();
			if (!standIn || standIn->IsDisabled() || standIn->IsDeleted() || !standIn->Is3DLoaded() || !player) {
				return false;
			}
			const auto a = PlaceOf(player);
			const auto b = PlaceOf(standIn.get());
			return a.space != 0 && a.space == b.space && std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) <= QuestRules::NEAR_FRIEND;
		}

		// Whether that stage takes our player home from where they are (QuestRules::HOMES).
		bool TakesHome(const RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			const auto player = Player();
			return player && QuestRules::TakesHome(EditorId(a_quest), a_stage, PlaceOf(player).space);
		}

		// Whether our player is in the room that stage shuts (QuestRules::ROOMS). On a loading screen they are not: their own walk sets it.
		bool InRoom(const QuestRules::RoomStage& a_room)
		{
			const auto player = Player();
			const auto cell = player ? player->GetParentCell() : nullptr;
			const auto data = RE::TESDataHandler::GetSingleton();
			return cell && data && cell->GetFormID() == data->LookupFormID(a_room.cell, a_room.plugin);
		}

		// Whether a_playerId was near ours as their word came: now, or read so within NEAR_LATELY before (a stage that
		// moves its doer has moved their stand-in by the time its word is read here).
		bool NearLately(std::uint32_t a_playerId) { return Near(a_playerId) || friends.Lately(a_playerId); }

		// The time since the last call that was no play is counted out of the waits: every frame, a loading one too, and before
		// a word of the session is judged (it is handled before the frame's own work).
		void CountPlay(Clock::time_point a_now)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto idle = friends.Count(a_now, !LocalPlayer::InWorld() || (ui && ui->GameIsPaused()));
			maker.NotPlayed(idle, a_now);
			follower.NotPlayed(idle, a_now);
		}

		// A stage row's effect on the player, for the log.
		std::string_view EffectOf(const Entry& a_entry)
		{
			const auto quest = QuestOf(a_entry.questId);
			const auto row = quest ? RowNow(quest, a_entry.index) : nullptr;
			return row ? QuestRules::EffectName(row->effect) : "moves the player"sv;
		}

		// The effect of a quest's start-up stage on the player, for the log.
		std::string_view StartUpEffectOf(const RE::TESQuest* a_quest)
		{
			const auto row = QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, EditorId(a_quest));
			return row ? QuestRules::EffectName(row->effect) : "moves the player"sv;
		}

		std::set<std::pair<std::uint32_t, std::uint16_t>> roomWaits;  // ROOM_WAITS said to wait

		// What this game reads of one thing the session says (QuestRules::Judge).
		QuestRules::Here Look(const Entry& a_entry, std::uint32_t a_reporter)
		{
			QuestRules::Here here;
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return here;
			}
			here.exists = true;
			here.cls = ClassOf(quest);
			if (SharedHere(quest, here.cls)) {
				here.cls = Class::kShared;  // a radiant job this game runs as the session's run
			}
			// ... or, in the host's game, a friend's start of it waits or is under way
			here.hold = host ? friendStarts.Waits(quest->GetFormID()) || (friendStarts.StarterOf(quest->GetFormID()) != 0 && quest->IsEnabled() && StartUnderWay(quest)) :
			                   follower.Hold(quest->GetFormID());
			// ... or how our player stands in its story is not known yet, or its side is the group's since a moment only
			here.hold = here.hold || sides.Waits(quest->GetFormID()) || sides.Settles(quest->GetFormID(), Clock::now());
			here.started = Started(quest);
			const bool brings = sides.Brings(quest->GetFormID());
			here.caughtUp = brings || story.Begun(quest->GetFormID());
			here.beforeOath = brings && a_reporter == 0 && !here.started && Current(quest) == 0 && a_entry.kind == Entry::kStage && !sides.Oath(quest->GetFormID(), a_entry.index);
			here.beforeOath = here.beforeOath || (a_entry.kind == Entry::kStage && !here.started && Current(quest) == 0 && sides.Already(quest->GetFormID(), a_entry.index));
			here.sessionEnded = view.Known(Entry{ a_entry.questId, Entry::kCompleted, 0, 0 }) || view.Known(Entry{ a_entry.questId, Entry::kFailed, 0, 0 });
			here.current = Current(quest);
			switch (a_entry.kind) {
			case Entry::kStage:
				here.has = StageDone(quest, a_entry.index);
				here.hold = here.hold || Apocrypha::WaitsTillLeft(EditorId(quest), a_entry.index);  // what a friend's leaving ends there
				if (const auto wait = here.started && !here.has ? QuestRules::RoomWaitOf(EditorId(quest), a_entry.index) : nullptr) {
					const auto now = QuestRules::WaitIn(InRoom(wait->at), StageDone(quest, wait->until) || view.Known(Entry{ a_entry.questId, Entry::kStage, wait->until, 0 }));
					here.waitOver = now == QuestRules::WaitNow::kPass;
					here.hold = here.hold || now == QuestRules::WaitNow::kWait;
					if (now == QuestRules::WaitNow::kWait && roomWaits.insert({ a_entry.questId, a_entry.index }).second) {
						logs::info("Quests: {} stage {} waits here until our player is in the room it needs", QuestName(a_entry.questId), a_entry.index);
					}
				}
				here.otherEnd = !here.has && (EndsAnotherWay(quest, a_entry.index) || BranchRules::OtherAnswer(EditorId(quest), a_entry.index, Done));
				{
					const auto row = RowNow(quest, a_entry.index);
					const auto file = FileRule(quest, a_entry.index);
					here.rule = ModRules::VerdictHere(file.treat, row ? std::optional{ row->verdict } : std::nullopt);
					here.begins = row && here.rule && QuestRules::BeginsScene(EditorId(quest), a_entry.index, row->effect, !here.started && StartUpRowNow(quest));
					here.holdsDoerOnly = here.rule && row && QuestRules::HoldsItsDoerOnly(EditorId(quest), a_entry.index);
					if (const auto room = here.rule ? QuestRules::RoomOf(EditorId(quest), a_entry.index) : nullptr) {
						here.outOfRoom = !InRoom(*room);
					}
					here.reporterNear = here.rule && (Near(a_reporter) || TakesHome(quest, a_entry.index));
					if (const auto ending = here.rule && !here.has ? QuestRules::EndingOf(EditorId(quest), a_entry.index) : nullptr; ending && !StageDone(quest, ending->begin)) {
						here.notBegun = ending->onlyBegun;
					} else if (ending && here.started) {
						const auto map = RE::ControlMap::GetSingleton();
						here.ending = ending;
						here.canMove = !map || map->IsMovementControlsEnabled();
					}
					if (file.treat == ModRules::Treat::kEveryone && a_reporter != 0 && !here.hold && QuestRules::Judge(a_entry, a_reporter, here) == QuestRules::Verdict::kMake) {
						bool fresh = false;
						here.hold = warnings.Holds(a_entry.questId, a_entry.index, file.warn, Clock::now(), fresh);
						if (fresh) {
							++warned;
							logs::info("Quests: {} stage {} takes our player along in {} s, by its plugin's rules file", QuestName(a_entry.questId), a_entry.index, file.warn);
							NoteThread();
							RE::SendHUDMessage::ShowHUDMessage(Text::Format("quest.everyone_moves", { { "seconds", std::to_string(file.warn) } }).c_str(), nullptr, false);
						}
					}
				}
				break;
			case Entry::kObjective:
				here.has = !QuestRules::ObjectiveToMake(a_entry, ObjectiveState(quest, a_entry.index), here.current, quest->IsCompleted()).Any();
				break;
			case Entry::kCompleted:
				here.has = quest->IsCompleted();
				break;
			case Entry::kFailed:
				here.has = Failed(quest);
				break;
			default:
				break;
			}
			if (here.started && a_entry.kind != Entry::kObjective) {
				const auto scene = QuestRules::SceneOn(EditorId(quest), [&](std::uint16_t a_stage) { return StageDone(quest, a_stage); });
				if (scene && (a_entry.kind != Entry::kStage || a_entry.index > scene->end)) {
					const auto map = RE::ControlMap::GetSingleton();
					here.scene = scene;
					here.canMove = !map || map->IsMovementControlsEnabled();
				}
			}
			return here;
		}

		void CheckLater(const Entry& a_entry)
		{
			if (checks.size() < MAX_CHECKS) {
				checks.push_back({ a_entry, Clock::now() + CHECK_AFTER });
			}
		}

		// Whether the session's steps wait for what our player is in the middle of (BusyRules).
		bool PlayerBusy(Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ui = RE::UI::GetSingleton();
			const auto scene = player ? player->GetCurrentScene() : nullptr;
			const auto quest = scene && scene->parentQuest ? scene->parentQuest->GetFormID() : 0u;
			const auto container = ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME) ? RE::TESObjectREFR::LookupByHandle(RE::ContainerMenu::GetTargetRefHandle()) : nullptr;
			const bool holder = container && PutByRules::IsHolder(container->GetFormID());
			const bool holds = busyWatch.Holds({ .talking = ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME),
												   .holder = holder,
												   .scene = scene ? scene->GetFormID() : 0u,
												   .sceneQuest = quest,
												   .sceneQuestWaiting = quest != 0 && maker.Has(quest) },
				a_now);
			const bool waits = holds && maker.Size() != 0;
			if (waits != busyHolds) {
				busyHolds = waits;
				if (waits) {
					++counts.busyWaits;
					logs::info("Quests: our player is in a {}: what the session said ({} waiting) is made after it",
						holder || busyWatch.AwaitsHolder() ? "container a quest opened for them" : scene ? "scene" : "talk", maker.Size());
				} else {
					logs::info("Quests: our player's talk, scene or container no longer holds what the session said back ({} waiting)", maker.Size());
				}
			}
			return holds;
		}

		// Makes one thing of the session's word here, by the game's own console command (a failed end: FailHere). a_reporter:
		// who did it now, 0 for the session's past. a_nearAtStep: they were near ours as they did it. a_came: when its word was heard.
		void Make(const Entry& a_entry, std::uint32_t a_reporter, bool a_nearAtStep, Clock::time_point a_came)
		{
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return;
			}
			const auto name = EditorId(quest);
			switch (a_entry.kind) {
			case Entry::kStage:
				if (!MayTouch(quest, Keeps::BeforeStage(quest, a_entry.index, Withholds(quest->GetFormID(), a_reporter),
										 !QuestRules::HoldsItsDoerOnly(name, a_entry.index) &&
											 (a_nearAtStep || Near(a_reporter) || TakesHome(quest, a_entry.index) || ModRules::TakesAlong(FileRule(quest, a_entry.index).treat, a_reporter == 0)),
										 a_reporter != 0, a_came))) {  // what its fragment would take from our player stays theirs
					return;  // each player's own from the next frame (LookAtGuard)
				}
				guard.Made(a_entry, PlaceOf(Player()), Clock::now());
				busyWatch.Made(quest->GetFormID(), Clock::now());
				warnings.Made(a_entry.questId, a_entry.index);
				if (Run(std::format("setstage {} {}", name, a_entry.index))) {
					if (PutByRules::Opens(name, a_entry.index)) {
						busyWatch.Opens(Clock::now());
					}
					++counts.made;
					{
						std::lock_guard guard{ branchLock };
						branches.Made(name, a_entry.index);
					}
					lastMade = std::format("{} {}", name, a_entry.index);
					logs::info("Quests: made {} stage {} here (the session's word)", name, a_entry.index);
					Crossings::Made(a_entry.questId, a_entry.index, a_reporter);
				}
				break;
			case Entry::kObjective:
				{
					const auto ours = ObjectiveState(quest, a_entry.index);
					const auto make = QuestRules::ObjectiveToMake(a_entry, ours, Current(quest), quest->IsCompleted());
					bool       ran = false;
					if (make.show && (make.end != 2 || canFailObjective || QuestBook::End(ours) == 0)) {  // a failed one we could not fail again stays as it is
						ran = Run(std::format("setobjectivedisplayed {} {} 1", name, a_entry.index)) || ran;
					}
					if (make.end == 1) {
						ran = Run(std::format("setobjectivecompleted {} {} 1", name, a_entry.index)) || ran;
					} else if (make.end == 2) {
						if (canFailObjective) {
							ran = Run(std::format("setobjectivefailed {} {} 1", name, a_entry.index)) || ran;
						} else {
							++counts.failedKept;  // this game's command table has no SetObjectiveFailed as expected (said at Install)
						}
					}
					if (ran) {
						++counts.made;
						lastMade = std::format("{} objective {}", name, a_entry.index);
						logs::info("Quests: made {} objective {} state {} here (the session's word, read at stage {}; it was {})", name, a_entry.index,
							QuestBook::MergeObjective(ours, a_entry.value), a_entry.stage, ours);
						CheckLater(a_entry);
					}
					break;
				}
			case Entry::kCompleted:
				if (Run(std::format("completequest {}", name))) {
					++counts.made;
					lastMade = std::format("{} completed", name);
					logs::info("Quests: completed {} here (the session's word)", name);
					CheckLater(a_entry);
				}
				break;
			case Entry::kFailed:
				NoteThread();
				if (const auto way = FailHere(quest, a_reporter); way != QuestRules::FailWay::kKept) {
					++counts.made;
					++counts.failedMade;
					lastMade = std::format("{} failed", name);
					logs::info("Quests: failed {} here (the session's word; its stages did not fail it here; {})", name,
						way == QuestRules::FailWay::kTold ? "with the game's notice" : "the session's past, no notice");
					CheckLater(a_entry);
				} else {
					++counts.failedKept;
					logs::info("Quests: {} failed in the session's word but completed here: kept as it is", name);
				}
				break;
			default:
				break;
			}
		}

		// ---- what a dropped stage still owes (QuestRules::STAGE_OWED) ----

		RE::TESWordOfPower* WordOf(std::uint32_t a_form) { return RE::TESForm::LookupByID<RE::TESWordOfPower>(a_form); }

		// Known and unlocked are form flags the game saves with the player's: 0x40 (+1E6150, read by GetKnown) and 0x10000
		// (+1E6190; Game.IsWordUnlocked, +A25940, reads it).
		bool WordUnlocked(const RE::TESWordOfPower* a_word) { return (a_word->formFlags & 0x10000) != 0; }

		// A word owed: Game.TeachWord (+A25690: known, its shout given to the player) then Game.UnlockWord (+A257E0), the
		// calls the stage's own fragment makes, by the script engine.
		bool AskWord(const char* a_function, RE::TESWordOfPower* a_word)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm && vm->DispatchStaticCall("Game", a_function, RE::MakeFunctionArguments(static_cast<RE::TESWordOfPower*>(a_word)), none);
		}

		void StepWords(Clock::time_point a_now)
		{
			for (auto it = owedWords.begin(); it != owedWords.end();) {
				const auto word = WordOf(it->form);
				const auto step = word ? QuestRules::NextWordStep(word->GetKnown(), WordUnlocked(word), it->taught, it->unlocked, it->unlock) : QuestRules::WordStep::kDone;
				if (step == QuestRules::WordStep::kTeach) {
					it->taught = AskWord("TeachWord", word);
				} else if (step == QuestRules::WordStep::kUnlock) {
					it->unlocked = AskWord("UnlockWord", word);
				} else if (step == QuestRules::WordStep::kDone) {
					if (word) {
						++counts.owedWords;
						logs::info("Quests: the word {} ({:08X}) is taught{} here: {} stage {} {}", it->word, it->form, it->unlock ? " and unlocked" : "", it->quest, it->stage,
							it->talk ? "came with it in a friend's talk" : "teaches it, and was not made here");
					}
					it = owedWords.erase(it);
					continue;
				}
				if (a_now - it->since >= OWED_WAIT) {
					logs::warn("Quests: the word {} ({:08X}) that {} stage {} teaches could not be taught here in {} s (known={} unlocked={})", it->word, it->form,
						it->quest, it->stage, OWED_WAIT.count(), word->GetKnown() ? 1 : 0, WordUnlocked(word) ? 1 : 0);
					wordsLost.insert(it->form);
					it = owedWords.erase(it);
					continue;
				}
				++it;
			}
		}

		// A thing a stage left out here switches (QuestRules::STAGE_SWITCHES), by the script engine's own Enable and Disable, as the
		// fragment does: asked for until the game says it is so.
		std::vector<QuestRules::StageSwitch> SwitchesNow(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			return QuestRules::SwitchesOf(QuestRules::STAGE_SWITCHES, EditorId(a_quest), a_stage, [&](std::uint16_t a_later) {
				return StageDone(a_quest, a_later) || view.Known(Entry{ a_quest->GetFormID(), Entry::kStage, a_later, 0 }) != nullptr;
			}, [](std::string_view a_other) {
				const auto other = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_other);
				return other && (Ran(other) || view.Reached(other->GetFormID(), 0));
			});
		}

		void StepSwitches(Clock::time_point a_now)
		{
			std::erase_if(owedSwitches, [&](OwedSwitch& a_o) {
				const auto& row = a_o.row;
				const auto  quest = QuestOf(a_o.quest);
				const auto  still = quest ? SwitchesNow(quest, row.stage) : std::vector<QuestRules::StageSwitch>{};
				if (std::ranges::none_of(still, [&](const auto& a_s) { return a_s.ref == row.ref; })) {
					return true;  // a later stage has the word now
				}
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.ref);
				if (ref && ref->IsDeleted()) {
					return true;
				}
				if (ref && ref->IsDisabled() != row.on) {
					++counts.owedSwitches;
					logs::info("Quests: {:08X}{} is {} here: {} stage {} does that, and was not made here", row.ref, row.what.empty() ? "" : std::format(" ({})", row.what), row.on ? "on" : "off",
						row.editorId, row.stage);
					return true;
				}
				if (!a_o.asked) {
					if (const auto to = ref && row.on && row.to != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(row.to) : nullptr) {
						ActionLog::Did("move to a reference", ref);
						ref->MoveTo(to);  // as the fragment does, while it is off still
					}
					a_o.asked = ref && (row.on ? Keeps::Enable(ref) : Keeps::Disable(ref));
				}
				if (a_now - a_o.since < OWED_WAIT) {
					return false;
				}
				logs::warn("Quests: {:08X}, which {} stage {} switches {}, could not be switched here in {} s ({})", row.ref, row.editorId, row.stage, row.on ? "on" : "off", OWED_WAIT.count(),
					ref ? "the game would not" : "it is not in this game");
				return true;
			});
		}

		// A stage of the session's that was dropped here, or is below the one its quest is at here: what its fragment would
		// have done for good is done without it. Asked again with every word of that stage (a join, a load): what the player
		// has, and a quest that ran, are left as they are.
		void PayOwed(const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now)
		{
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return;
			}
			for (const auto& row : SwitchesNow(quest, a_entry.index)) {
				std::erase_if(owedSwitches, [&](const OwedSwitch& a_o) { return a_o.row.ref == row.ref; });
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.ref);
				if (!ref || (!ref->IsDeleted() && ref->IsDisabled() == row.on)) {  // one picked up since is gone for good
					owedSwitches.push_back({ .row = row, .quest = a_entry.questId, .since = a_now });
				}
			}
			for (const auto& owed : QuestRules::OwedOf(QuestRules::STAGE_OWED, EditorId(quest), a_entry.index)) {
				if (owed.kind == QuestRules::OwedKind::kWord) {
					const auto word = WordOf(owed.form);
					if (word && !(word->GetKnown() && WordUnlocked(word)) && std::ranges::none_of(owedWords, [&](OwedWord& a_w) { return a_w.form == owed.form && (a_w.unlock = true); })) {
						owedWords.push_back({ owed.form, std::string{ owed.what }, EditorId(quest), a_entry.index, a_now });
					}
					continue;
				}
				if (owed.kind == QuestRules::OwedKind::kItem) {
					if (!Withholds(a_entry.questId, a_reporter)) {
						QuestGifts::Owe(a_entry.questId, a_entry.index, owed.form, owed.count, owed.instead);  // once: known by its co-save
					}
					continue;
				}
				const auto next = QuestOf(owed.form);
				if (!next || !QuestRules::SameName(EditorId(next), owed.what) || !QuestRules::StartsOwed(Look(Entry{ owed.form, Entry::kStage, 0, 0 }, 0))) {
					continue;
				}
				NoteThread();
				// the engine's own start: nothing on a quest that runs, refused for one that runs once and has (+3D0CB0)
				bool       result = false;
				if (!MayTouch(next, Keeps::BeforeStart(next, false))) {  // owed by a stage not made here: its player is elsewhere
					continue;
				}
				const bool took = next->EnsureQuestStarted(result, true) || result;
				++(took ? counts.owedStarts : counts.owedRefused);
				logs::info("Quests: {} here: {} stage {} starts it, and was not made here: {}", took ? "started " + std::string{ owed.what } : std::string{ owed.what } + " not started",
					QuestName(a_entry.questId), a_entry.index, took ? "its own stages follow as they come" : "the game would not (an alias it needs did not fill)");
			}
		}

		std::int64_t Carried(RE::TESBoundObject* a_base)
		{
			const auto player = Player();
			if (!player || !a_base) {
				return 0;
			}
			const auto held = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == a_base; });
			const auto it = held.find(a_base);
			return it != held.end() ? it->second : 0;
		}

		RE::TESQuest* QuestNamed(std::string_view a_editorId)
		{
			const auto it = std::ranges::find_if(catalog, [&](const auto& a_known) { return QuestRules::SameName(EditorId(a_known.quest), a_editorId); });
			return it != catalog.end() ? it->quest : nullptr;
		}

		// Before an entry of the session's past that ends a quest is made here: what the quest's object would have given our
		// player, and a later quest needs (QuestRules::HandsOver). The alias still holds it: its own reference is given.
		void HandOver(RE::TESQuest* a_quest, const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now)
		{
			for (const auto& thing : QuestRules::HandedBy(QuestRules::HANDED_THINGS, EditorId(a_quest), a_entry)) {
				const auto needs = QuestNamed(thing.needs);
				if (!needs) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(thing.alias).get();
				const auto base = ref ? ref->GetBaseObject() : nullptr;
				const auto known = [&](Entry::Kind a_kind, std::uint16_t a_index) { return view.Known(Entry{ needs->GetFormID(), a_kind, a_index, 0 }) != nullptr; };
				if (!QuestRules::HandsOver({ .past = a_reporter == 0,
						.needDone = StageDone(needs, thing.until) || needs->IsCompleted(),
						.sessionPast = known(Entry::kStage, thing.until) || known(Entry::kCompleted, 0) || known(Entry::kFailed, 0),
						.has = Carried(base) > 0,
						.given = std::ranges::any_of(handed, [&](const Handed& a_h) { return a_h.quest == a_quest->GetFormID() && a_h.alias == thing.alias; }) })) {
					continue;
				}
				const auto what = QuestRules::HandOf(base != nullptr, ref && (ref->GetFormFlags() & RE::TESForm::RecordFlags::kTemporary) != 0);
				const bool kind = what == QuestRules::Hand::kKind;
				const bool asked = kind || (what == QuestRules::Hand::kThing && Keeps::HandOver(ref.get()));
				counts.handedNot += asked ? 0 : 1;
				handed.push_back({ a_quest->GetFormID(), thing.alias, base, a_now, !asked, kind });
				if (kind) {
					logs::info("Quests: {} ends here as the session's past while it still starts, and {} needs what our player never took in it ({}): one of its kind is given",
						EditorId(a_quest), thing.needs, base->GetName());
				} else if (asked) {
					logs::info("Quests: {} ends here as the session's past, and {} needs what our player never took in it ({}): given to them", EditorId(a_quest), thing.needs, base->GetName());
				} else {
					logs::warn("Quests: {} ends here as the session's past, and {} needs what our player never took in it: its alias {} holds nothing to give", EditorId(a_quest), thing.needs, thing.alias);
				}
			}
		}

		// Whether what was handed over came; if not, one of its kind, which the later quest takes as well (it asks for the kind).
		void StepHanded(Clock::time_point a_now)
		{
			for (auto& thing : handed) {
				if (thing.done) {
					continue;
				}
				if (Carried(thing.base) > 0) {
					thing.done = true;
					++counts.handed;
				} else if (thing.kind || a_now - thing.since >= OWED_WAIT) {
					thing.done = true;
					if (const auto player = Player()) {
						NoteThread();
						ActionLog::Did("give an item to", player);
						player->AddObjectToContainer(thing.base, nullptr, 1, nullptr);
						++counts.handedLate;
						if (!thing.kind) {
							logs::warn("Quests: {} did not come to our player in {} s: one of its kind given", thing.base->GetName(), OWED_WAIT.count());
						}
					}
				}
			}
		}

		// The next story quest the session has ended and this game never started (QuestRules::StoryStarter).
		void StepStory(Clock::time_point a_now)
		{
			std::vector<QuestRules::StoryStarter::Aside> aside;
			if (maker.Idle()) {
				for (const auto id : maker.ParkedIds()) {
					if (const auto quest = QuestOf(id)) {
						aside.push_back({ id, static_cast<std::uint8_t>(quest->GetType()), EditorId(quest) });
					}
				}
			}
			if (const auto id = story.Next(maker.Idle(), aside, a_now)) {
				logs::info("Quests: {} is of the story the session has finished and never started here: our player's story is brought through it now", QuestName(*id));
				Unpark(*id, a_now);
			}
		}

		// What only offers something, and the story begins for everyone (QuestRules::OfferStarter): begun here when our game has
		// passed the stage that does so and did not begin it. Asked by what this game has, so a character whose story was
		// brought through in an earlier session has it too.
		void StepOffers(Clock::time_point a_now)
		{
			if (a_now < nextOffers) {
				return;
			}
			nextOffers = a_now + POLL_EVERY;
			for (const auto& own : QuestRules::OWN_QUESTS) {
				if (!own.offers) {
					continue;
				}
				const auto offer = QuestNamed(own.editorId);
				const auto with = QuestNamed(own.with);
				if (!offer || !with) {
					continue;
				}
				const bool ran = Started(offer) || Current(offer) != 0 || offer->alreadyRun;
				if (!offers.Next(own.editorId, StageDone(with, own.withStage) || with->IsCompleted(), ran, a_now) || !MayTouch(offer, Keeps::BeforeStart(offer, false))) {
					continue;
				}
				NoteThread();
				bool       result = false;
				const bool took = offer->EnsureQuestStarted(result, true) || result;
				++(took ? counts.offersBegun : counts.offersRefused);
				logs::info("Quests: {} is past {} here, which begins {}, and this game had not begun it: {}", own.with, own.withStage, own.editorId,
					took ? "started now" : "the game would not start it (an alias it needs did not fill)");
			}
		}

		// Whether a stage done here is ours to say, and not an answer another player's game gives (BranchRules).
		bool TellsBranch(const Entry& a_entry, bool a_did)
		{
			const auto quest = a_entry.kind == Entry::kStage ? QuestOf(a_entry.questId) : nullptr;
			if (!quest) {
				return true;
			}
			std::lock_guard guard{ branchLock };
			if (a_did) {
				branches.Did(EditorId(quest), a_entry.index);
			}
			return branches.Tells(EditorId(quest), a_entry.index, othersIn);
		}

		void PartBranches()
		{
			std::lock_guard guard{ branchLock };
			branches.Parted();
		}

		// What a fragment was kept from here is made as the session has it, or by our own world when nobody says.
		void StepBranches(Clock::time_point a_now)
		{
			std::vector<BranchRules::Due> due;
			{
				std::lock_guard guard{ branchLock };
				due = branches.Take(othersIn, host, a_now, [](std::string_view a_editorId, std::uint16_t a_stage) { return Done(a_editorId, a_stage); });
			}
			for (const auto& one : due) {
				if (one.stage != 0) {
					const bool ran = Run(std::format("setstage {} {}", one.editorId, one.stage));
					logs::info("Quests: {} {} is set here by our own world: nobody in the session answered{}", one.editorId, one.stage, ran ? "" : " (the game did not take it)");
				}
				if (one.scene != 0) {
					const bool begun = Keeps::BeginScene(RE::TESForm::LookupByID<RE::BGSScene>(one.scene));
					logs::info("Quests: {}: the scene {:08X} begins here, as the session has it{}", one.editorId, one.scene, begun ? "" : " (the game did not take it)");
				}
			}
		}
	}

	bool TeachWord(RE::TESWordOfPower* a_word, bool a_unlock, std::uint32_t a_quest, std::uint16_t a_stage)
	{
		if (GiftRules::WordHad(a_unlock ? GiftRules::WORD_UNLOCKED : GiftRules::WORD_KNOWN, a_word->GetKnown(), WordUnlocked(a_word))) {
			return true;
		}
		const auto form = a_word->GetFormID();
		if (const auto it = std::ranges::find(owedWords, form, &OwedWord::form); it != owedWords.end()) {
			it->unlock = it->unlock || a_unlock;
		} else if (!wordsLost.contains(form)) {
			owedWords.push_back({ .form = form, .word = std::format("{:08X}", form), .quest = QuestName(a_quest), .stage = a_stage, .since = Clock::now(), .unlock = a_unlock, .talk = true });
		}
		return false;
	}

	bool MayBranch(std::string_view a_editorId, std::uint16_t a_stage)
	{
		std::lock_guard guard{ branchLock };
		return branches.MayStage(a_editorId, a_stage, othersIn, Clock::now());
	}

	bool MayBranchScene(std::uint32_t a_scene)
	{
		std::lock_guard guard{ branchLock };
		return branches.MayScene(a_scene, othersIn, Clock::now());
	}
}
