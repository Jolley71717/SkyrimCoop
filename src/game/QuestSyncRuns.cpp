#include "game/QuestSync.h"

#include "FormIds.h"
#include "MainThread.h"
#include "Protocol.h"
#include "game/Keeps.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/QuestSyncParts.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The runs (QuestRunRules.h): a quest's aliases read, forced and put back, the locations they hold, a quest started, stopped or
// started again for a run, and what the host's and a friend's games say of runs. The main thread.
namespace QuestSync
{
	inline namespace Parts
	{
		// Quests a friend's game started, asked of the host's (QuestRunRules.h): ours asked, and the host's to start.
		QuestRunRules::FriendAsks   friendAsks;
		QuestRunRules::FriendStarts friendStarts;
		FriendCounts friendCounts;
		QuestRunRules::Keeper   keeper;    // the host's game: the runs it says
		QuestRunRules::Follower follower;  // a friend's game: the host's runs, made here
		std::string lastRun = "none";
		std::string lastStartThread = "none";  // where the last start for a run ran: main or off (the tick's thread)
		std::string lastOrphan = "none";
		// ForceFills' lines said once in the session (QuestRunRules::SaidOnce): a location apart, a reference not loaded
		QuestRunRules::SaidOnce locApartSaid;
		QuestRunRules::SaidOnce notLoadedSaid;
		QuestRunRules::SaidOnce leftSaid;  // why a shared quest with another location than the host's is left (its Left as the alias)
		QuestRunRules::Restarts                     restarts;
		std::unordered_map<RE::FormID, OpenRestart> restartOpen;

		// Location aliases (QuestRunRules::LocProbe, LocCheck): the slot of a location alias's record that holds its forced
		// location (found at the catalog, or none), every location of the load order (a value read from the engine is used
		// only when it is one of them: nothing unknown is ever read through), and whether the quests' location maps read as
		// they must.
		std::optional<std::size_t>          locSlot;
		std::unordered_set<std::uintptr_t>  locations;
		QuestRunRules::LocCheck             locCheck;
		std::unordered_set<std::uint64_t>   locChecked;  // quest and alias ids checked already
		std::vector<Rewritten> rewritten;

		// ---- runs and aliases (QuestRunRules.h) ----

		bool StartUnderWay(const RE::TESQuest* a_quest) { return a_quest->data.flags.any(RE::QuestFlag::kStageWait); }

		// The quest runs: enabled, its start done (not under way, no promotion task).
		bool Running(RE::TESQuest* a_quest) { return a_quest->IsEnabled() && !a_quest->IsStarting() && !StartUnderWay(a_quest); }

		// Whether a stop is not done: the stop itself only clears the enabled flag, and the quest manager's next update empties
		// the aliases (1.7.104 +53AD40, by +3D3B20 and +3D44B0). Until then a start fills none of them anew and says it did
		// (+3D3D10 returns at once while either map holds one or the start's event is kept).
		bool StopUnderWay(RE::TESQuest* a_quest)
		{
			if (a_quest->IsEnabled()) {
				return false;
			}
			if (StartUnderWay(a_quest) || a_quest->startEventData) {
				return true;
			}
			RE::BSReadLockGuard lock{ a_quest->aliasAccessLock };
			return !a_quest->refAliasMap.empty() || !a_quest->unk0A0.empty();
		}

		// a_hostNear: the host is near ours (as the run's word comes: near lately), for a start whose start-up stage moves
		// the player (QuestRunRules::START_FAR_WAIT).
		QuestRunRules::Here HereRun(RE::TESQuest* a_quest, bool a_hostNear)
		{
			QuestRunRules::Here here;
			if (!a_quest) {
				return here;
			}
			const auto cls = ClassOf(a_quest);
			here.exists = true;
			// the quest's start-up stage is a row that moves the player (the scan's rows: StageRule::startUp), whichever
			// stage it is; a start here runs it on our player, so it waits for the host as that stage would
			here.startUpMoves = StartUpMoves(a_quest);
			here.hostNear = a_hostNear;
			here.shared = cls == Class::kShared;
			here.radiant = cls == Class::kRadiant;
			here.starting = a_quest->IsEnabled() && (a_quest->IsStarting() || StartUnderWay(a_quest));
			here.running = Running(a_quest);
			// a radiant job ends again and again: only a shared quest ended here is ended for good
			here.ended = !here.radiant && !a_quest->IsEnabled() && (a_quest->IsCompleted() || Failed(a_quest));
			here.stopping = restartOpen.contains(a_quest->GetFormID()) && StopUnderWay(a_quest);
			return here;
		}

		bool IsRefAlias(const RE::BGSBaseAlias* a_alias) { return a_alias && a_alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID; }
		bool IsLocAlias(const RE::BGSBaseAlias* a_alias) { return a_alias && a_alias->GetVMTypeID() == RE::BGSLocAlias::VMTYPEID; }
		QuestRunRules::FillType FillTypeOf(const RE::BGSBaseAlias* a_alias) { return static_cast<QuestRunRules::FillType>(a_alias->fillType.underlying()); }

		// A location alias's record: the base alias, LOC_SLOTS pointer-sized members not named yet, and its conditions.
		static_assert(sizeof(RE::BGSBaseAlias) + QuestRunRules::LOC_SLOTS * sizeof(std::uintptr_t) + sizeof(RE::TESCondition*) == sizeof(RE::BGSLocAlias));

		// Slot a_slot of a location alias's record, as a number (compared with the load order's locations, never read
		// through).
		std::uintptr_t SlotValue(const RE::BGSBaseAlias* a_alias, std::size_t a_slot)
		{
			std::uintptr_t value = 0;
			std::memcpy(&value, reinterpret_cast<const std::byte*>(a_alias) + LOC_SLOT_BASE + a_slot * sizeof(std::uintptr_t), sizeof value);
			return value;
		}

		// The location the quest's location alias holds here, read from the quest's map of filled aliases beside its
		// references' (RE::TESQuest::unk0A0: alias id -> location, as the same engine's Fallout 4 keeps its aliasedLocMap),
		// walked as the library lays it out (no hash of ours) under the quest's alias lock. A value is used only when it is
		// a location of the load order (nothing else is read through); one that is not is counted (locUnread) and none.
		// nullptr: the alias holds nothing.
		std::optional<RE::BGSLocation*> LocationOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId)
		{
			RE::BSReadLockGuard lock{ a_quest->aliasAccessLock };
			for (const auto& entry : a_quest->unk0A0) {
				if (static_cast<std::uint32_t>(entry.first) != a_aliasId) {
					continue;
				}
				if (!locations.contains(entry.second)) {
					++counts.locUnread;
					return std::nullopt;
				}
				return reinterpret_cast<RE::BGSLocation*>(entry.second);
			}
			return nullptr;
		}

		// At the catalog: the load order's locations, and the slot of a location alias's record that holds the location
		// it is forced to (QuestRunRules::LocProbe over every alias the load order forces to a specific location).
		void ProbeLocations(RE::TESDataHandler* a_data)
		{
			for (const auto loc : a_data->GetFormArray<RE::BGSLocation>()) {
				if (loc) {
					locations.insert(reinterpret_cast<std::uintptr_t>(loc));
				}
			}
			QuestRunRules::LocProbe probe;
			std::size_t             none = 0;
			for (const auto& known : catalog) {
				for (const auto alias : known.quest->aliases) {
					if (!IsLocAlias(alias) || FillTypeOf(alias) != QuestRunRules::FillType::kForced) {
						continue;
					}
					std::uint8_t hits = 0;
					for (std::size_t i = 0; i < QuestRunRules::LOC_SLOTS; ++i) {
						if (locations.contains(SlotValue(alias, i))) {
							hits = static_cast<std::uint8_t>(hits | (1u << i));
						}
					}
					if (hits == 0) {
						++none;  // forced to no location (or kept where this game does not look)
						continue;
					}
					probe.Sample(hits);
				}
			}
			locSlot = probe.Slot();
			if (locSlot) {
				logs::info("Quests: {} locations; a location alias's record keeps its forced location at +0x{:X} ({} aliases forced to a location agree, {} hold none): "
						   "a run's locations are given at its start",
					locations.size(), LOC_SLOT_BASE + *locSlot * sizeof(std::uintptr_t), probe.Samples(), none);
			} else {
				logs::warn("Quests: {} locations; where a location alias's record keeps its forced location was not found ({} aliases forced to a location read, "
						   "{} hold none): a run's locations stay each game's own pick here",
					locations.size(), probe.Samples(), none);
			}
		}

		// Whether the quests' location maps read as they must (QuestRunRules::LocCheck): each running quest's location
		// alias forced by its record to a location must hold that one. Every 10 s until decided.
		Clock::time_point nextLocCheck{};
		void CheckLocations(Clock::time_point a_now)
		{
			if (!locSlot || locCheck.Now() != QuestRunRules::LocCheck::State::kUnread || a_now < nextLocCheck) {
				return;
			}
			nextLocCheck = a_now + std::chrono::seconds{ 10 };
			for (const auto& known : catalog) {
				const auto quest = known.quest;
				if (!quest->IsEnabled() || quest->IsStarting()) {
					continue;
				}
				for (const auto alias : quest->aliases) {
					if (!IsLocAlias(alias) || FillTypeOf(alias) != QuestRunRules::FillType::kForced) {
						continue;
					}
					const auto said = SlotValue(alias, *locSlot);
					if (!locations.contains(said) || !locChecked.insert((std::uint64_t{ quest->GetFormID() } << 32) | alias->aliasID).second) {
						continue;
					}
					const auto held = LocationOf(quest, alias->aliasID);
					locCheck.Sample(held && *held && reinterpret_cast<std::uintptr_t>(*held) == said);
					if (locCheck.Now() != QuestRunRules::LocCheck::State::kUnread) {
						if (locCheck.Now() == QuestRunRules::LocCheck::State::kVerified) {
							logs::info("Quests: the quests' location maps read as they must ({} of {} forced location aliases of running quests hold their location): "
									   "a run's locations are said",
								locCheck.Held(), locCheck.Samples());
						} else {
							logs::warn("Quests: the quests' location maps do not read as they must (only {} of {} forced location aliases of running quests hold "
									   "their location): a run's locations are never said, each game's own pick",
								locCheck.Held(), locCheck.Samples());
						}
						return;
					}
				}
			}
		}

		bool LocationsRead() { return locSlot && locCheck.Now() == QuestRunRules::LocCheck::State::kVerified; }

		// What the quest's aliases hold here, in this game's numbering: its reference aliases' references, and its
		// location aliases' locations (unknown while the location map is not checked: QuestRunRules::LocFillOf);
		// a_locations counts its location aliases.
		std::vector<Fill> ReadFills(RE::TESQuest* a_quest, std::size_t* a_locations)
		{
			std::vector<Fill> out;
			if (!a_quest) {
				return out;
			}
			const bool read = LocationsRead();
			for (const auto alias : a_quest->aliases) {
				if (!alias || out.size() >= Protocol::MAX_ALIAS_FILLS) {
					continue;
				}
				if (IsLocAlias(alias)) {
					if (a_locations) {
						++*a_locations;
					}
					std::optional<RE::BGSLocation*> loc;
					if (read) {
						loc = LocationOf(a_quest, alias->aliasID);
					}
					out.push_back(QuestRunRules::LocFillOf(alias->aliasID, loc && *loc ? (*loc)->GetFormID() : 0, loc.has_value()));
					continue;
				}
				if (!IsRefAlias(alias)) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(alias->aliasID).get();
				out.push_back(QuestRunRules::FillOf(alias->aliasID, ref ? ref->GetFormID() : 0));
			}
			return out;
		}

		RE::TESObjectREFR* RefOf(std::uint32_t a_refId)
		{
			return a_refId != 0 && !FormIds::IsRuntime(a_refId) ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refId) : nullptr;
		}

		RE::BGSLocation* LocOf(std::uint32_t a_locId)
		{
			if (a_locId == 0 || FormIds::IsRuntime(a_locId)) {
				return nullptr;
			}
			const auto loc = RE::TESForm::LookupByID<RE::BGSLocation>(a_locId);
			return loc && locations.contains(reinterpret_cast<std::uintptr_t>(loc)) ? loc : nullptr;
		}

		// Whether a script of the quest or of one of its aliases waits for a timed update, real or game time: the script
		// machine's two lists, each entry with its script's handle (1.7.104 +9D7450 walks both under their lock, the ones
		// RegisterForUpdate and RegisterForUpdateGameTime fill). None: not told, as the lists are proven in 1.7.104 alone.
		std::optional<bool> TimedUpdate(RE::TESQuest* a_quest)
		{
			const auto machine = RE::SkyrimVM::GetSingleton();
			if (!machine || REL::Module::get().version() != SKSE::RUNTIME_SSE_1_7_104) {
				return std::nullopt;
			}
			const auto id = a_quest->GetFormID();
			auto&      data = machine->GetVMRuntimeData();
			const auto waits = [&](const auto& a_list) {
				return std::ranges::any_of(a_list, [&](const auto& a_entry) { return a_entry && QuestRunRules::HandleOfQuest(a_entry->handle, id); });
			};
			RE::BSSpinLockGuard lock{ data.queuedOnUpdateEventLock };
			return waits(data.queuedOnUpdateEvents) || waits(data.queuedOnUpdateGameEvents);
		}

		// Whether our player holds a thing one of the quest's aliases holds, wherever it was picked up.
		bool HoldsThingOf(RE::TESQuest* a_quest)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto changes = player ? player->GetInventoryChanges() : nullptr;
			if (!changes || !changes->entryList) {
				return false;
			}
			for (const auto* entry : *changes->entryList) {
				if (!entry || !entry->extraLists) {
					continue;
				}
				for (const auto* extra : *entry->extraLists) {
					const auto aliases = extra ? extra->GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
					if (!aliases) {
						continue;
					}
					RE::BSReadLockGuard guard{ aliases->lock };
					if (std::ranges::any_of(aliases->aliases, [&](const auto* a_one) { return a_one && a_one->quest == a_quest; })) {
						return true;
					}
				}
			}
			return false;
		}

		// Whether a book one of the quest's aliases holds, or is made of, was read here (the game keeps it by the book).
		bool ReadBookOf(RE::TESQuest* a_quest)
		{
			for (const auto alias : a_quest->aliases) {
				if (!IsRefAlias(alias)) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(alias->aliasID).get();
				const auto held = ref ? ref->GetBaseObject() : nullptr;
				const auto made = FillTypeOf(alias) == QuestRunRules::FillType::kCreated ? static_cast<const RE::BGSRefAlias*>(alias)->fillData.created.object : nullptr;
				for (const RE::TESForm* form : { static_cast<const RE::TESForm*>(held), static_cast<const RE::TESForm*>(made) }) {
					const auto book = form ? form->As<RE::TESObjectBOOK>() : nullptr;
					if (book && book->IsRead()) {
						return true;
					}
				}
			}
			return false;
		}

		// Whether another quest that runs here fills an alias from one of the quest's.
		bool OthersLeanOn(const RE::TESQuest* a_quest)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return true;
			}
			for (const auto other : data->GetFormArray<RE::TESQuest>()) {
				if (!other || other == a_quest || !other->IsEnabled()) {
					continue;
				}
				for (const auto alias : other->aliases) {
					// a location alias's record keeps the quest it is filled from in one of its slots
					if (!alias || FillTypeOf(alias) != QuestRunRules::FillType::kFromExternal) {
						continue;
					}
					if (IsRefAlias(alias) && static_cast<const RE::BGSRefAlias*>(alias)->fillData.fromExternal.externalQuest == a_quest) {
						return true;
					}
					if (IsLocAlias(alias)) {
						for (std::size_t i = 0; i < QuestRunRules::LOC_SLOTS; ++i) {
							if (SlotValue(alias, i) == reinterpret_cast<std::uintptr_t>(a_quest)) {
								return true;
							}
						}
					}
				}
			}
			return false;
		}

		QuestRunRules::StartPlan PlanOf(RE::TESQuest* a_quest, const std::vector<Fill>* a_fills);
		bool                     ReservedHere(std::uint32_t a_formId);

		// Whether another quest keeps the host's location for an alias of this one that takes no reserved one: the start would
		// fail, so the quest is not stopped for it.
		bool TakenElsewhere(const RE::TESQuest* a_quest, const QuestRunRules::LocHere& a_apart)
		{
			const auto it = std::ranges::find_if(a_quest->aliases, [&](const auto* a_a) { return a_a && a_a->aliasID == a_apart.aliasId; });
			return it != a_quest->aliases.end() && !(*it)->flags.any(RE::BGSBaseAlias::FLAGS::kAllowReserved) && ReservedHere(a_apart.refId);
		}

		QuestRunRules::RestartFacts RestartFactsOf(RE::TESQuest* a_quest, const std::vector<QuestRunRules::LocHere>& a_apart)
		{
			const auto                  id = a_quest->GetFormID();
			QuestRunRules::RestartFacts facts;
			std::vector<std::uint32_t> from;
			for (const auto alias : a_quest->aliases) {
				if (IsRefAlias(alias) && FillTypeOf(alias) == QuestRunRules::FillType::kFromAlias) {
					from.push_back(static_cast<const RE::BGSRefAlias*>(alias)->fillData.fromAlias.forcedFromAlias);
				}
			}
			facts.picks = QuestRunRules::PicksFrom(a_apart, from);
			const auto stages = Stages(a_quest);
			const auto known = seen.find(id);
			facts.stagesRead = bit && bit->trusted;
			facts.stages = Current(a_quest) != 0 || (known != seen.end() && !known->second.empty()) || std::ranges::any_of(stages, &StageRead::done);
			facts.shutDown = std::ranges::any_of(stages, &StageRead::shutDown);
			facts.objectives = std::ranges::any_of(Objectives(a_quest), [](const auto& a_o) { return a_o.second != 0; });
			facts.held = HoldsThingOf(a_quest);
			facts.read = ReadBookOf(a_quest);
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto scene = player ? player->GetCurrentScene() : nullptr;
			facts.scene = (scene && scene->parentQuest == a_quest) || std::ranges::any_of(a_quest->scenes, [](const auto* a_s) { return a_s && a_s->isPlaying; });
			facts.otherScene = scene != nullptr;
			const auto ui = RE::UI::GetSingleton();
			facts.talk = !ui || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
			facts.runOnce = a_quest->data.flags.any(RE::QuestFlag::kRunOnce);
			facts.leansOn = OthersLeanOn(a_quest);
			facts.moves = StartUpMoves(a_quest);
			const auto plan = PlanOf(a_quest, follower.Fills(id));
			facts.startable = plan.CanStart() && std::ranges::all_of(a_apart, [&](const QuestRunRules::LocHere& a_l) {
				return std::ranges::any_of(plan.steps, [&](const QuestRunRules::PlanStep& a_s) { return a_s.aliasId == a_l.aliasId && a_s.way == QuestRunRules::Way::kLoc; });
			});
			facts.taken = std::ranges::any_of(a_apart, [&](const QuestRunRules::LocHere& a_l) { return TakenElsewhere(a_quest, a_l); });
			facts.timed = TimedUpdate(a_quest);
			return facts;
		}

		// A location is given only at a start: a quest this game took as the run (it ran here with its own pick) that holds
		// locations other than the host's (a_apart) is stopped, to be started again for the run (once a run; its stages made
		// again after). True when stopped. A radiant job always; a shared quest only while our player has done nothing in it
		// and nothing hangs on it (QuestRunRules::JudgeRestart), once while the game runs: else it is left, for good unless the
		// reason only puts it off (QuestRunRules::Restarts), the log says why once per reason, and ForceFills says its
		// locations apart.
		bool RestartForLocations(RE::TESQuest* a_quest, const std::vector<QuestRunRules::LocHere>& a_apart, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto cls = ClassOf(a_quest);
			if (a_apart.empty() || !LocationsRead() || (cls != Class::kRadiant && cls != Class::kShared)) {
				return false;
			}
			const bool startedHere = follower.CountsOf(id).startedHere;
			if (cls == Class::kRadiant && startedHere) {
				return false;
			}
			if (cls == Class::kShared) {
				auto       left = QuestRunRules::Left::kNot;
				const auto known = restarts.Known(id);
				if (known) {
					left = *known;
				} else if (startedHere) {
					left = QuestRunRules::Left::kStartedHere;
				} else {
					left = QuestRunRules::JudgeRestart(RestartFactsOf(a_quest, a_apart));
					// asked before the stop: a start refused after it would leave the quest stopped
					if (left == QuestRunRules::Left::kNot && !MayTouch(a_quest, Keeps::BeforeStart(a_quest, follower.NearAtWord(id) || NearLately(runsFrom)))) {
						left = QuestRunRules::Left::kMayNot;
					}
					restarts.Judged(id, left);
				}
				if (left != QuestRunRules::Left::kNot) {
					if (leftSaid.First(id, static_cast<std::uint32_t>(left), 0)) {
						++counts.restartsLeft;
						logs::info("Quests: {} (the host's run {}) keeps its own location here: {} (said once)", QuestName(id), follower.RunOf(id), QuestRunRules::LeftName(left));
					}
					return false;
				}
			}
			if (!follower.Restart(id, a_now)) {
				return false;
			}
			if (cls == Class::kShared) {
				restarts.Made(id);
				restartOpen.insert_or_assign(id, OpenRestart{ .since = a_now });
				NoteRan();  // before the stop: a save made from now on names it
			}
			const auto apartCount = a_apart.size();
			if (Run(std::format("stopquest {}", EditorId(a_quest)))) {
				++counts.restartsMade;
				logs::info("Quests: {} ran here with {} location(s) other than the host's run {}: stopped, to start again with the host's", QuestName(id), apartCount,
					follower.RunOf(id));
			} else {
				logs::warn("Quests: {} runs here with {} location(s) other than the host's run {}, and the game did not take its stop: it keeps its own", QuestName(id),
					apartCount, follower.RunOf(id));
			}
			return true;
		}

		// A location for the log: its form id, and its name when it has one here.
		std::string LocName(std::uint32_t a_locId)
		{
			const auto             loc = LocOf(a_locId);
			const std::string_view name = loc && loc->GetFullName() ? loc->GetFullName() : "";
			return name.empty() ? std::format("{:08X}", a_locId) : std::format("{:08X} ({})", a_locId, name);
		}

		// The run's references forced into the quest's aliases here where they do not hold. A reference not loaded here
		// (not persistent, its cell not loaded) is tried again FORCE_EVERY, said once per run and alias; a location that
		// differs (given only at a start) is said once per run and alias. Each forcing is said once per run, alias and
		// reference (a script that fills the alias again every time is not a line every 2 s).
		void ForceFills(RE::TESQuest* a_quest)
		{
			const auto id = a_quest->GetFormID();
			const auto fills = follower.Fills(id);
			if (!fills) {
				return;
			}
			const auto  compare = QuestRunRules::Against(*fills, ReadFills(a_quest));
			if (RestartForLocations(a_quest, compare.locs, Clock::now())) {
				return;
			}
			std::size_t forcedNow = 0;
			std::size_t sayForced = 0;
			for (const auto& f : compare.force) {
				const auto ref = RefOf(f.refId);
				if (!ref) {
					// counted once a run (the follower), said once a session for the quest, alias and reference
					if (follower.NotLoaded(id, f) && notLoadedSaid.First(id, f.aliasId, f.refId)) {
						logs::info("Quests: {} (the host's run {}): the host's reference {:08X} of its alias {} is not loaded here yet: forced once it is (said once)",
							QuestName(id), follower.RunOf(id), f.refId, f.aliasId);
					}
					continue;
				}
				a_quest->ForceRefIntoAlias(f.aliasId, ref);
				++forcedNow;
				sayForced += follower.Forced(id, f) ? 1 : 0;
			}
			counts.forced += forcedNow;
			for (const auto& l : compare.locs) {
				if (follower.LocApart(id, { l.aliasId, l.refId }) && locApartSaid.First(id, l.aliasId, l.refId)) {
					logs::warn("Quests: {} (the host's run {}): its location alias {} {} here, the host's holds {}; a location is given only at a start (said once)",
						QuestName(id), follower.RunOf(id), l.aliasId, l.ours != 0 ? "holds " + LocName(l.ours) : "is empty"s, LocName(l.refId));
				}
			}
			if (sayForced != 0) {
				logs::info("Quests: {} (the host's run {}): {} of its aliases given the host's reference here, {} the same already; {} the host's game made as it ran "
						   "and {} of plugins this game lacks stay this game's own",
					QuestName(id), follower.RunOf(id), forcedNow, compare.same, compare.runtime, compare.unknown);
			}
		}

		void Restore(Rewritten& a_rewritten)
		{
			for (auto& r : a_rewritten.rewrites) {
				r.alias->fillType = static_cast<RE::BGSBaseAlias::FILL_TYPE>(r.fillType);
				std::memcpy(reinterpret_cast<std::byte*>(r.alias) + r.offset, r.bytes.data(), r.size);
			}
			a_rewritten.rewrites.clear();
		}

		// The aliases' records of a quest started for a run put back (it runs, the start was given up).
		void RestoreRecords(RE::FormID a_quest)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				if (it->quest == a_quest) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// Every record rewritten put back (before a load, a welcome, the session's end), and any older than its start can
		// take (a safety: a record is never left rewritten).
		void RestoreRecords(std::optional<Clock::time_point> a_olderThan)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				if (!a_olderThan || it->since < *a_olderThan) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// Records of quests that run now put back (the host's dev start at a place, and a friend's start for a run), and
		// any older than a start can take.
		void RestoreSettled(Clock::time_point a_now)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				const auto quest = QuestOf(it->quest);
				if (!quest || Running(quest) || it->since < a_now - QuestRunRules::START_WAIT - std::chrono::seconds{ 5 }) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// The quest's aliases as their records have them (QuestRunRules::PlanStart).
		std::vector<QuestRunRules::AliasRecord> RecordsOf(RE::TESQuest* a_quest)
		{
			std::vector<QuestRunRules::AliasRecord> out;
			for (const auto alias : a_quest->aliases) {
				const bool loc = IsLocAlias(alias);
				if (!loc && !IsRefAlias(alias)) {
					continue;
				}
				out.push_back({ alias->aliasID, loc, FillTypeOf(alias), alias->flags.any(RE::BGSBaseAlias::FLAGS::kOptional) });
			}
			return out;
		}

		RE::BGSBaseAlias* AliasOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId)
		{
			for (const auto alias : a_quest->aliases) {
				if (alias && alias->aliasID == a_aliasId) {
					return alias;
				}
			}
			return nullptr;
		}

		// One alias's record made a forced fill for a start (QuestRunRules::PlanStep): of a reference (its handle), of a
		// location (in the slot LocProbe found), or of none; as it was kept in a_done, to be put back.
		void RewriteAlias(Rewritten& a_done, RE::BGSBaseAlias* a_alias, const QuestRunRules::PlanStep& a_step)
		{
			static_assert(sizeof(RE::BGSRefAlias::GenericFillData) <= sizeof(Rewrite::bytes));
			Rewrite r;
			r.alias = a_alias;
			r.fillType = a_alias->fillType.underlying();
			if (a_step.location) {
				r.offset = LOC_SLOT_BASE + *locSlot * sizeof(std::uintptr_t);
				r.size = sizeof(std::uintptr_t);
			} else {
				const auto ref = static_cast<RE::BGSRefAlias*>(a_alias);
				r.offset = static_cast<std::size_t>(reinterpret_cast<std::byte*>(&ref->fillData) - reinterpret_cast<std::byte*>(a_alias));
				r.size = sizeof(ref->fillData);
			}
			const auto bytes = reinterpret_cast<std::byte*>(a_alias) + r.offset;
			std::memcpy(r.bytes.data(), bytes, r.size);
			a_done.rewrites.push_back(r);
			a_alias->fillType = RE::BGSBaseAlias::FILL_TYPE::kForced;
			if (a_step.location) {
				const auto loc = a_step.way == QuestRunRules::Way::kLoc ? LocOf(a_step.formId) : nullptr;
				const auto value = reinterpret_cast<std::uintptr_t>(loc);
				std::memcpy(bytes, &value, sizeof value);
			} else {
				const auto alias = static_cast<RE::BGSRefAlias*>(a_alias);
				std::memset(&alias->fillData, 0, sizeof(alias->fillData));
				if (a_step.way == QuestRunRules::Way::kRef) {
					if (const auto ref = RefOf(a_step.formId)) {
						alias->fillData.forced.forcedRef = ref->GetHandle();
					}
				}
			}
		}

		// Whether another quest of this game reserves the form (a reference or a location): a forced alias that does not allow
		// reserved ones does not fill with it, and the start fails (+3D7B90, ID 25064). The engine's reservation map, only
		// read (+3D5810, ID 25058; SE +375CF0, ID 24529).
		bool ReservedHere(std::uint32_t a_formId)
		{
			using func_t = bool (*)(std::uint32_t);
			static REL::Relocation<func_t> func{ REL::RelocationID(24529, 25058) };  // +3D5810; SE +375CF0
			return func(a_formId);
		}

		// The engine's own start: whether the game took it.
		bool StartEngine(RE::TESQuest* a_quest)
		{
			bool       result = false;
			const bool started = a_quest->EnsureQuestStarted(result, true);
			NoteThread();
			// the engine writes of a start (the records, the start, the forcing after) run from the tick: which thread that
			// was is said with each start, for the rig to read (NoteThread asserts it)
			lastStartThread = MainThread::IsMain() ? "main" : "off";
			return started || result;
		}

		// The start for a run, a_plan's fills in its aliases' records: whether the game took it (the records are put back once it
		// runs, or at once when it did not).
		bool StartGiven(RE::TESQuest* a_quest, const QuestRunRules::StartPlan& a_plan, bool a_near, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			Rewritten  done{ id, {}, a_now };
			for (const auto& step : a_plan.steps) {
				if (step.way == QuestRunRules::Way::kOwn) {
					continue;
				}
				if (const auto alias = AliasOf(a_quest, step.aliasId)) {
					RewriteAlias(done, alias, step);
				}
			}
			if (!MayTouch(a_quest, Keeps::BeforeStart(a_quest, a_near))) {
				Restore(done);
				return false;  // each player's own from the next frame (LookAtGuard)
			}
			busyWatch.Made(id, a_now);
			// a radiant job that ran here before starts afresh (the Story Manager resets one it starts again)
			if (ClassOf(a_quest) == Class::kRadiant && a_quest->alreadyRun && !a_quest->IsEnabled()) {
				a_quest->Reset();
			}
			if (!StartEngine(a_quest)) {
				Restore(done);
				return false;
			}
			if (!done.rewrites.empty()) {
				rewritten.push_back(std::move(done));
			}
			return true;
		}

		std::string Reserved(const QuestRunRules::StartPlan& a_plan)
		{
			std::string out;
			for (const auto& step : a_plan.steps) {
				if (step.way != QuestRunRules::Way::kOwn && step.formId != 0 && ReservedHere(step.formId)) {
					out += std::format("{}{}:{}{:08X}", out.empty() ? "" : ",", step.aliasId, step.location ? "L" : "", step.formId);
				}
			}
			return out.empty() ? "none"s : out;
		}

		QuestRunRules::StartPlan PlanOf(RE::TESQuest* a_quest, const std::vector<Fill>* a_fills)
		{
			return QuestRunRules::PlanStart(RecordsOf(a_quest), a_fills, locSlot.has_value(),
				[](std::uint32_t a_formId, bool a_location) { return a_location ? LocOf(a_formId) != nullptr : RefOf(a_formId) != nullptr; });
		}

		// Starts the quest here for the host's run (QuestRunRules::PlanStart): each alias the host's game filled with a
		// reference or a location this game has (loaded) is made a forced fill of it for the start (an optional one the
		// host left empty, a forced fill of none), so the quest's start-up stage and scripts run with the host's references
		// and locations, whatever filled them in the host's game (its conditions, the Story Manager's event, another alias);
		// its own pick stays in the rest (an actor the host's game created, a form not loaded here or of a plugin this game
		// lacks, a location while this game cannot write one). A plan that leaves an alias only the Story Manager's event
		// fills is not tried: the start would fail. The records are put back once the quest runs. The run is told how it
		// went (Follower::StartMade or StartFailed).
		void StartForRun(RE::TESQuest* a_quest, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto plan = PlanOf(a_quest, follower.Fills(id));
			lastRun = std::format("{} run {}", QuestName(id), follower.RunOf(id));
			if (!plan.CanStart()) {
				++counts.cannotStart;
				follower.StartFailed(id, a_now, false);
				std::string aliases;
				for (const auto alias : plan.needsEvent) {
					aliases += std::format("{}{}", aliases.empty() ? "" : ",", alias);
				}
				logs::warn("Quests: {}: the host's run {} cannot start here: its aliases {} are filled only by the Story Manager's event, and the host's {} not "
						   "given here ({} not loaded or lacking{}); tried again when the host's fills change, {}",
					QuestName(id), follower.RunOf(id), aliases, plan.needsEvent.size() == 1 ? "is" : "are", plan.note.notLoaded,
					locSlot ? "" : ", locations not written in this game", ClassOf(a_quest) == Class::kRadiant ? "its stages dropped meanwhile" : "its stages made as they come");
				return;
			}
			const bool took = StartGiven(a_quest, plan, follower.NearAtWord(id) || NearLately(runsFrom), a_now);
			const bool onMain = MainThread::IsMain();
			logs::info("Quests: started {} here for the host's run {} with {} of its aliases given the host's references, {} of its location aliases the host's "
					   "locations and {} made empty as the host's ({} this game's own pick, {} of them not loaded here), on {} thread: {}",
				QuestName(id), follower.RunOf(id), plan.note.refs, plan.note.locs, plan.note.nones, plan.note.own, plan.note.notLoaded,
				onMain ? "the game's main" : "a thread other than the game's main", took ? "starting" : "the game would not start it");
			if (!took) {
				++counts.startFailed;
				const bool spent = follower.StartFailed(id, a_now, true);
				logs::info("Quests: {}: the game would not start the host's run {} here (an alias that is not optional did not fill; given this "
						   "game's reservations: {}): {}",
					QuestName(id), follower.RunOf(id), Reserved(plan),
					spent ? std::format("tried {} times with these fills, it waits for the host's to change", QuestRunRules::START_TRIES) : "tried again later"s);
				return;
			}
			counts.forcedAtStart += plan.note.refs;
			counts.locsAtStart += plan.note.locs;
			counts.ownAtStart += plan.note.own;
			follower.StartMade(id, plan.note);
		}

		// The shared quests stopped for the host's location that do not run again yet, in a session or not: one no start of the
		// host's is coming for is started with this game's own picks (QuestRunRules::JudgeOpen). It is our player's own quest,
		// so no guard of the session's is asked. A start the game refuses is tried again RETRY_EVERY, said once.
		void Reopen(bool a_mayCome, Clock::time_point a_now)
		{
			const auto before = restartOpen.size();
			for (auto it = restartOpen.begin(); it != restartOpen.end();) {
				const auto id = it->first;
				auto&      open = it->second;
				const auto quest = QuestOf(id);
				const auto next = QuestRunRules::JudgeOpen(HereRun(quest, false), follower.PhaseOf(id), a_mayCome, a_now - open.since);
				if (next == QuestRunRules::Open::kOver) {
					it = restartOpen.erase(it);
					continue;
				}
				++it;
				if (next != QuestRunRules::Open::kStart || a_now < open.next) {
					continue;
				}
				const bool first = open.next == Clock::time_point{};
				open.next = a_now + QuestRunRules::RETRY_EVERY;
				if (StartEngine(quest)) {
					++counts.restartsOwn;
					logs::warn("Quests: {} was stopped for the host's location, and no start with it came: started with this game's own picks", QuestName(id));
				} else if (first) {
					logs::warn("Quests: {} was stopped for the host's location, and the game would not start it again: tried again every {} s (said once)", QuestName(id),
						QuestRunRules::RETRY_EVERY.count());
				}
			}
			if (restartOpen.size() != before) {
				NoteRan();
			}
		}

		std::string_view AnswerName(std::uint8_t a_answer)
		{
			using A = Protocol::FriendRunAnswer;
			switch (a_answer) {
			case A::kTaken:
				return "it starts it with ours: its run is the session's";
			case A::kRunsHere:
				return "it runs it already, with its own";
			case A::kNotShared:
				return "it lacks the quest or doesn't share it";
			case A::kEnded:
				return "its world has finished that story";
			case A::kFar:
				return "the start would move its player, who is elsewhere";
			case A::kCannotFill:
				return "it lacks or can't give what the aliases hold";
			case A::kGameRefused:
				return "the game would not start it there";
			default:
				return "not now";
			}
		}

		// A friend's game: a quest our player started (no run of the host's, nothing the session said) is asked of the host's
		// game with what its aliases hold, so its picks are everyone's.
		void AskHost(const SendFn& a_send, RE::TESQuest* a_quest, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto cls = ClassOf(a_quest);
			if ((cls != Class::kShared && cls != Class::kRadiant) || FormIds::IsRuntime(id) || !Running(a_quest) || maker.Has(id) || story.Begun(id)) {
				return;
			}
			if (cls == Class::kShared && std::ranges::any_of(view.All(), [&](const Entry& a_e) { return a_e.questId == id; })) {
				return;  // the session has the quest: it runs in the host's game, or did
			}
			const auto number = friendAsks.Ask(id, a_now);
			if (!number) {
				return;
			}
			Protocol::QuestRun run;
			run.questId = id;
			run.run = *number;
			run.flags = Protocol::QuestRun::kFilled;
			run.fills = QuestRuns::Sorted(ReadFills(a_quest));
			++friendCounts.asked;
			logs::info("Quests: {} started here: the host's game is asked to start it so ({})", QuestName(id), QuestRunRules::Describe(run.fills));
			a_send(Protocol::Encode(run, Protocol::MessageType::kFriendRun));
		}

		// The host's game: the next friend's start, made or turned down, and answered. Its start event then begins the run.
		void StartForFriend(const SendFn& a_send, bool a_busy, Clock::time_point a_now)
		{
			bool       late = false;
			// ... none of a story while our own oath in it is not answered: which side's quests are the group's is not known yet
			const auto run = friendStarts.Next(a_busy || sides.Waits(friendStarts.First()), a_now, late);
			if (!run) {
				return;
			}
			using A = Protocol::FriendRunAnswer;
			const auto quest = QuestOf(run->questId);
			auto       answer = static_cast<std::uint8_t>(A::kNotNow);
			if (!late) {
				const bool nearOurs = NearLately(run->playerId);
				const auto plan = quest ? PlanOf(quest, &run->fills) : QuestRunRules::StartPlan{};
				answer = QuestRunRules::JudgeFriendRun(HereRun(quest, nearOurs), run->fills, plan);
				if (answer == A::kTaken) {
					friendStarts.Made(*run);  // before the start: its events may come at once
					if (!StartGiven(quest, plan, nearOurs, a_now)) {
						friendStarts.Over(run->questId);
						answer = A::kGameRefused;
						logs::info("Quests: the game would not start {} for player {} (reserved here: {})", QuestName(run->questId), run->playerId, Reserved(plan));
					}
				}
			}
			++(answer == A::kTaken ? friendCounts.started : friendCounts.turnedDown);
			logs::info("Quests: player {} started {} ({}): {}", run->playerId, QuestName(run->questId), QuestRunRules::Describe(run->fills),
				answer == A::kTaken ? "started here with their picks" : std::format("not started here, the answer is that {}", AnswerName(answer)));
			a_send(Protocol::Encode(A{ run->playerId, run->questId, run->run, answer }));
		}

		// The session's word on a quest its run came to run here late (it was given up, or stopped to start again): what was
		// dropped meanwhile is made again (the maker judges each again; what this game has is passed over).
		void Rewant(std::uint32_t a_questId, Clock::time_point a_now)
		{
			std::size_t n = 0;
			for (const auto& e : view.All()) {
				if (e.questId == a_questId) {
					maker.Add(e, 0, a_now);
					++n;
				}
			}
			counts.rewanted += n;
			logs::info("Quests: {} runs here late as the host's run {}: the session's {} entries of it are made again as they apply",
				QuestName(a_questId), follower.RunOf(a_questId), n);
		}

		// The session's word on a quest of the host's runs is forgotten here (a radiant job begun again or stopped).
		void ForgetQuest(std::uint32_t a_questId)
		{
			view.Forget(a_questId);
			maker.Forget(a_questId);
			apart.Forget(a_questId);
			std::erase_if(heldStages, [&](const Entry& a_e) { return a_e.questId == a_questId; });
			std::erase_if(again, [&](const Again& a_a) { return a_a.entry.questId == a_questId; });
			std::erase_if(checks, [&](const Check& a_c) { return a_c.entry.questId == a_questId; });
		}

		// The host's game: a radiant job's run is over (its stop held STOP_LINGER, or it began again). Its end as the quest
		// holds it now (its objectives, completed or failed: the poll reads only quests that run) is offered, the stages and
		// end so far are said, then the stop: the server and every friend hear the run's last word before its end.
		void EndRun(const SendFn& a_send, const Protocol::QuestRun& a_stop, Clock::time_point a_now, std::vector<Entry>& a_news)
		{
			const auto id = a_stop.questId;
			std::size_t ends = 0;
			if (const auto quest = QuestOf(id)) {
				for (const auto& entry : QuestRules::ObjectivesAndEnd(ReadOf(quest))) {
					if (ApartSay(entry.questId, a_now) == QuestRules::Apart::Say::kReport && view.Offer(entry)) {
						a_news.push_back(entry);
						++ends;
					}
				}
			}
			counts.endsSaid += ends;
			Flush(a_send, a_news);
			SendRun(a_send, a_stop);
			ForgetQuest(id);
			logs::info("Quests: the radiant job {} stopped here: its run {} is over in every game (said after its stages and {} of its end)", QuestName(id),
				a_stop.run, ends);
		}

		// A friend's game: the radiant jobs it started or took for runs that the session's runs no longer claim (the host's
		// world new, this game's load), stopped here. A shared quest is never stopped (forward only).
		void StopOrphans(Clock::time_point a_now)
		{
			for (const auto id : follower.Orphans(a_now)) {
				const auto quest = QuestOf(id);
				if (!quest || ClassOf(quest) != Class::kRadiant || !quest->IsEnabled()) {
					continue;
				}
				if (Run(std::format("stopquest {}", EditorId(quest)))) {
					++counts.orphansStopped;
					lastOrphan = QuestName(id);
					logs::info("Quests: stopped {} here: it ran for a run of the host's that the host's world does not have now (a load, or the host's world new)",
						QuestName(id));
				}
			}
		}

		// The radiant jobs this game runs, or ran, for the session's runs and that run now, and the shared quests stopped to
		// start again: what the next save's co-save names (read on the main thread as the game saves).
		void NoteRan()
		{
			std::vector<RE::FormID> ran;
			if (!host) {
				for (const auto id : follower.Ran()) {
					const auto quest = QuestOf(id);
					if (quest && ClassOf(quest) == Class::kRadiant && quest->IsEnabled()) {
						ran.push_back(id);
					}
				}
			}
			for (const auto& entry : restartOpen) {
				ran.push_back(entry.first);
			}
			std::lock_guard lock{ coSaveLock };
			savedRuns = std::move(ran);
		}

		std::vector<RE::FormID> TakeLoadedRuns()
		{
			std::lock_guard lock{ coSaveLock };
			return std::exchange(loadedRuns, {});
		}

		// The host's game: a run of a_quest begun (its start, or its snapshot), said; a radiant job's earlier run's word
		// forgotten here as at the server, and this run's stages seen so far said again (the start event may come after
		// the start-up stage's), its objectives polled anew. An earlier run's stop still held is said first.
		void BeginRun(const SendFn& a_send, RE::TESQuest* a_quest, Class a_class, bool a_fresh, Clock::time_point a_now, std::vector<Entry>& a_news)
		{
			const auto id = a_quest->GetFormID();
			if (const auto stop = keeper.StopNow(id)) {
				EndRun(a_send, *stop, a_now, a_news);
			}
			const auto run = keeper.Started(id, a_class == Class::kRadiant, a_fresh);
			SendRun(a_send, run);
			lastRun = std::format("{} run {}", QuestName(id), run.run);
			// a fresh run's stages so far go after its start word: a radiant job's were not the session's before it; a shared
			// quest's set while its start was under way waited for it (Keeper::StageWaits)
			if (a_fresh) {
				if (a_class == Class::kRadiant) {
					ForgetQuest(id);
				}
				std::vector<std::uint16_t> stages;
				if (const auto it = seen.find(id); it != seen.end()) {
					stages.assign(it->second.begin(), it->second.end());
				}
				if (Current(a_quest) != 0) {
					stages.push_back(Current(a_quest));
				}
				std::ranges::sort(stages);
				const auto [first, last] = std::ranges::unique(stages);
				stages.erase(first, last);
				for (const auto s : stages) {
					OfferStage(Entry{ id, Entry::kStage, s, 0 }, a_now, a_news);
				}
			}
			if (Running(a_quest)) {
				if (auto filled = keeper.Read(id, ReadFills(a_quest), a_now)) {
					SendRun(a_send, *filled);
				}
			}
		}
	}

	std::optional<bool> RanHere(std::string_view a_editorId)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		return quest ? std::optional{ Ran(quest) } : std::nullopt;
	}

	void HeardRun(const Protocol::QuestRun& a_run)
	{
		if (host && a_run.playerId == 0) {
			keeper.SessionHas(a_run.questId, a_run.run);  // back after a lost connection: which run of ours reached it last
		}
		if (host || ourId == 0 || opening.Holds()) {
			return;  // the host's game says the runs; it never takes one. In the Helgen opening: asked for again once out of it
		}
		const auto now = Clock::now();
		const auto quest = QuestOf(a_run.questId);
		if (a_run.playerId != 0) {
			runsFrom = a_run.playerId;  // the host's (the server says whose run it passes on)
		}
		CountPlay(now);
		// near as the word came: the host's step that started the quest may have moved its stand-in already
		const auto here = HereRun(quest, NearLately(runsFrom));
		const bool forget = follower.Hear(a_run, here, now);
		if (forget) {
			ForgetQuest(a_run.questId);
		}
		++counts.runsHeard;
		if ((a_run.flags & Protocol::QuestRun::kStopped) != 0) {
			const auto phase = follower.PhaseOf(a_run.questId);
			logs::info("Quests: the host's run {} of {} is over{}", a_run.run, QuestName(a_run.questId),
				phase == QuestRunRules::Phase::kStopping ? ": what the session said of it is made here first, then it is stopped here" :
				here.radiant                             ? ": what the session said of it is forgotten here" :
				                                           "");
		} else if ((a_run.flags & Protocol::QuestRun::kFilled) != 0) {
			logs::info("Quests: the host's run {} of {}: its aliases hold {}", a_run.run, QuestName(a_run.questId), QuestRunRules::Describe(a_run.fills));
		} else {
			logs::info("Quests: the host's game runs {} (run {}{}){}", QuestName(a_run.questId), a_run.run,
				(a_run.flags & Protocol::QuestRun::kFresh) != 0 ? ", begun afresh" : "", quest ? "" : "; this game lacks the quest");
		}
	}

	void HeardFriendRun(const Protocol::QuestRun& a_run)
	{
		if (!host || !HearsOthers()) {
			return;  // of the world before our load: the server passed it on before it had our reset
		}
		if ((a_run.flags & Protocol::QuestRun::kStopped) == 0) {
			friendStarts.Hear(a_run, Clock::now());
			return;
		}
		const auto quest = QuestOf(a_run.questId);
		if (friendStarts.Stopped(a_run) && quest && ClassOf(quest) == Class::kRadiant && Running(quest) && Run(std::format("stopquest {}", EditorId(quest)))) {
			logs::info("Quests: stopped {} here: player {} who started it was done with it before it was the session's", QuestName(a_run.questId), a_run.playerId);
		}
	}

	void HeardFriendRunAnswer(const Protocol::FriendRunAnswer& a_answer)
	{
		if (host || !friendAsks.Answered(a_answer)) {
			return;
		}
		++(a_answer.answer == Protocol::FriendRunAnswer::kTaken ? friendCounts.taken : friendCounts.refused);
		logs::info("Quests: the host's game on {}: {}", QuestName(a_answer.questId), AnswerName(a_answer.answer));
	}
}
