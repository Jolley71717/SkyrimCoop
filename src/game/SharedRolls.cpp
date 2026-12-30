#include "game/SharedRolls.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Config.h"
#include "SharedRoll.h"
#include "game/CallHook.h"
#include "game/GameThread.h"
#include "game/RollRules.h"
#include "net/FormsCommand.h"

#include <atomic>
#include <map>
#include <mutex>

namespace SharedRolls
{
	namespace
	{
		constexpr std::string_view WHO = "Rolls";
		constexpr auto             LOOK_EVERY = std::chrono::seconds(1);

		// ---- what the hooks and the main thread share: under `lock` ------------------------------------------------------

		std::mutex                       lock;
		RollRules::Book                  book;
		RollRules::PutBacks              harder;  // what this world holds above our level (the co-save)
		std::vector<Protocol::Roll>      rollsToSay;
		std::vector<Protocol::ZoneLevel> zonesToSay;
		std::map<RE::FormID, RE::FormID> triedTurn;  // what each was turned into last, in this session
		bool                             harderFullSaid = false;
		RE::FormID                       standsIn = 0;  // the cell our player was in at the last tick (0: none yet since a load)

		// Read by hooks the engine calls often: no lock.
		std::atomic<std::uint16_t> sessionLevel{ 0 };
		std::atomic<bool>          busy{ false };
		std::atomic<bool>          loading{ false };

		RollRules::Part part = RollRules::Part::kOff;
		bool            levelHooked = false;  // +1DD3B0
		bool            putBackHooked = false;

		// Plugins' names as the seeds read them, by a form id's place; filled once, before anything is hooked.
		std::vector<std::uint64_t> fullKeys;
		std::vector<std::uint64_t> lightKeys;

		std::atomic<bool> turnOn{ false };  // bTurnEnemies, as of the last frame (the hooks run on loader threads)
		std::atomic<bool> hosting{ false };

		// Main thread.
		std::uint16_t saidLevel = 0;
		std::chrono::steady_clock::time_point nextLook{};
		bool          sayHostZones = false;
		RE::FormID    tended = 0;  // the last of the list looked at (Tend)
		bool          lackedSaid = false;

		// For the log and the developer channel.
		std::atomic<std::uint64_t> rolled{ 0 };   // rolled for the session
		std::atomic<std::uint64_t> took{ 0 };     // given the session's pick in the place of another
		std::atomic<std::uint64_t> lacked{ 0 };   // the session's pick is no NPC of this game
		std::atomic<std::uint64_t> empty{ 0 };    // the list gave nothing at that level
		std::atomic<std::uint64_t> own{ 0 };      // rolled by the game alone: no session, no level yet, a load, a runtime reference
		std::atomic<std::uint64_t> differs{ 0 };  // the session has it otherwise than it already stands here
		std::atomic<std::uint64_t> putBack{ 0 };
		std::atomic<std::uint64_t> leftAsIs{ 0 };
		std::atomic<std::uint64_t> saved{ 0 };         // of our save, said to the session
		std::atomic<std::uint64_t> turnedAtLoad{ 0 };  // turned into the session's as their cell came in

		// ---- the roll under way on this thread ------------------------------------------------------------------------

		struct Rolling
		{
			SharedRoll::Rng dice;
			std::uint16_t   level;
		};
		thread_local Rolling* rolling = nullptr;

		class RollingScope
		{
		public:
			explicit RollingScope(Rolling& a_now) :
				before(std::exchange(rolling, &a_now))
			{}
			~RollingScope() { rolling = before; }
			RollingScope(const RollingScope&) = delete;
			RollingScope& operator=(const RollingScope&) = delete;

		private:
			Rolling* before;
		};

		using List = RE::BSScrapArray<RE::CALCED_OBJECT>;
		using ListForRefFn = void (*)(RE::TESLeveledList*, RE::TESObjectREFR*, List*);
		using CalcLevelFn = std::uint16_t (*)(RE::TESObjectREFR*, bool);
		using DiceFn = std::uint32_t (*)(void*, std::uint32_t);
		using BaseLevelFn = std::uint16_t (*)(const RE::TESActorBaseData*);
		using MayRerollFn = bool (*)(RE::Actor*, std::uint32_t, bool);

		constexpr std::size_t DICE = 4;

		ListForRefFn             listForRef = nullptr;
		CalcLevelFn              calcLevel = nullptr;
		std::array<DiceFn, DICE> dice{};
		BaseLevelFn              baseLevel = nullptr;
		MayRerollFn              mayReroll = nullptr;

		std::optional<std::uint64_t> KeyOf(RE::FormID a_id)
		{
			const auto  place = FormIds::PlaceOf(a_id);
			const auto& keys = place && place->light ? lightKeys : fullKeys;
			if (!place || place->index >= keys.size() || keys[place->index] == 0) {
				return std::nullopt;
			}
			return SharedRoll::StableKey(keys[place->index], FormIds::LocalPart(a_id));
		}

		RE::Setting* GameSetting(const char* a_name)
		{
			const auto settings = RE::GameSettingCollection::GetSingleton();
			return settings ? settings->GetSetting(a_name) : nullptr;
		}

		float FloatSetting(const char* a_name, float a_none)
		{
			const auto setting = GameSetting(a_name);
			return setting && setting->GetType() == RE::Setting::Type::kFloat ? setting->GetFloat() : a_none;
		}

		std::int32_t IntSetting(const char* a_name)
		{
			const auto setting = GameSetting(a_name);
			return setting && setting->GetType() == RE::Setting::Type::kInteger ? setting->GetInteger() : 0;
		}

		// By name, so a mod that changes them is heeded and no address is needed (+207B5F8, +207BCC8, +207BCE0). Where they are
		// set otherwise in one game alone, the zones' levels are the session's word, and a pick that differs is settled by it.
		RollRules::Settings ReadSettings()
		{
			return { .scale = FloatSetting("fLevelScalingMult", 1.0f), .down = IntSetting("iCalcLevelAdjustDown"), .up = IntSetting("iCalcLevelAdjustUp") };
		}

		float DaysPassed()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? calendar->GetDaysPassed() : 0.0f;
		}

		// The engine's wait before a cell brings an actor back, as it asks it (+6A0E40, ID 37730; SE +5FB330, 36718; then +2C4080):
		// iHoursToRespawnCell, or iHoursToRespawnCellCleared where the location the actor was placed in is cleared. Read unsigned, as
		// it reads them: one below 0 never ends. A setting that is not there: not known.
		RollRules::Waits WaitsOf(RE::Actor* a_actor)
		{
			const auto hours = [](const char* a_name) {
				const auto setting = GameSetting(a_name);
				return setting && setting->GetType() == RE::Setting::Type::kInteger ? static_cast<std::uint32_t>(setting->GetInteger()) : Protocol::WAIT_UNKNOWN;
			};
			const auto open = hours("iHoursToRespawnCell");
			const auto cleared = hours("iHoursToRespawnCellCleared");
			const auto place = a_actor->GetActorRuntimeData().editorLocation;  // +140, as the engine reads it there
			return { .hour = DaysPassed() * 24.0, .ours = place && place->IsCleared() ? cleared : open, .longest = (std::max)(open, cleared), .hosting = hosting };
		}

		constexpr RE::FormID NO_ZONE = 0x1E;  // NoZoneZone, the engine's stand-in for no zone; its own level reads it as none (+300B90)

		// The engine's own read of a reference's zone (+300AB0: the reference's, its cell's, its world's).
		RollRules::ZoneHere ZoneOf(RE::TESObjectREFR* a_ref)
		{
			const auto zone = a_ref->GetEncounterZone();
			if (!zone || zone->GetFormID() == NO_ZONE || zone->GetFormID() == 0) {
				return {};
			}
			return { zone->GetFormID(), { .min = static_cast<std::uint8_t>(zone->data.minLevel), .max = static_cast<std::uint8_t>(zone->data.maxLevel),
											.matchBelowMin = zone->data.flags.all(RE::ENCOUNTER_ZONE_DATA::Flag::kMatchPCBelowMinimumLevel) } };
		}

		RE::TESNPC* NpcOf(RE::FormID a_id)
		{
			const auto form = a_id != 0 ? RE::TESForm::LookupByID(a_id) : nullptr;
			return form ? form->As<RE::TESNPC>() : nullptr;
		}

		// A roll of the game's own, not for the session: what a session left there before is over with it.
		void OwnRoll(RE::TESLeveledList* a_list, RE::TESObjectREFR* a_ref, List* a_out)
		{
			listForRef(a_list, a_ref, a_out);
			own.fetch_add(1, std::memory_order_relaxed);
			// Outside a load only: what a load rolls, the save then says otherwise of (and the list is the save's too).
			if (a_ref && !loading) {
				std::lock_guard guard{ lock };
				harder.Erase(a_ref->GetFormID());
			}
		}

		// The resolver's one call of the list for a reference. a_ref still has the record it was placed as (+1DCBA0 does
		// nothing for one that is resolved). Any thread.
		void ListForRef(RE::TESLeveledList* a_list, RE::TESObjectREFR* a_ref, List* a_out)
		{
			const auto actor = a_ref && !loading && sessionLevel != 0 ? a_ref->As<RE::Actor>() : nullptr;
			const auto original = actor ? actor->GetActorBase() : nullptr;
			const auto key = original ? KeyOf(a_ref->GetFormID()) : std::nullopt;
			if (!key || !a_out) {
				OwnRoll(a_list, a_ref, a_out);
				return;
			}
			const auto ref = a_ref->GetFormID();
			const auto zone = ZoneOf(a_ref);
			const auto settings = ReadSettings();
			// What it would be read at alone, the zone's lock in our save heeded.
			const auto                     mine = (std::max<std::uint16_t>)(a_ref->GetCalcLevel(false), 1);
			const auto                     process = actor->GetActorRuntimeData().currentProcess;
			const bool                     met = RollRules::Met(actor->GetActorRuntimeData().lastSeenTime, process && process->InHighProcess());
			const bool                     dead = actor->IsDead();  // not an essential one that is only down
			const auto                     waits = WaitsOf(actor);
			std::optional<RollRules::Plan> plan;
			{
				std::lock_guard guard{ lock };
				plan = book.For(ref, *key, zone, settings, met, dead, waits);
				if (plan && plan->newZone) {
					zonesToSay.push_back({ zone.id, plan->zoneLevel });
				}
			}
			if (!plan) {
				OwnRoll(a_list, a_ref, a_out);
				return;
			}
			const bool full = part == RollRules::Part::kFull;
			if (full) {
				Rolling      now{ SharedRoll::Rng{ plan->seed }, plan->listLevel };
				RollingScope scope{ now };
				listForRef(a_list, a_ref, a_out);
			} else {
				listForRef(a_list, a_ref, a_out);
			}
			const auto given = !a_out->empty() && a_out->front().form ? a_out->front().form->As<RE::TESNPC>() : nullptr;
			if (!given) {
				empty.fetch_add(1, std::memory_order_relaxed);  // the resolver disables it, as it does alone
				std::lock_guard guard{ lock };
				harder.Erase(ref);
				return;
			}
			rolled.fetch_add(1, std::memory_order_relaxed);
			auto stands = given;
			if (plan->pick != 0 && plan->pick != given->GetFormID()) {
				if (const auto said = NpcOf(plan->pick)) {
					a_out->front().form = said;
					stands = said;
					took.fetch_add(1, std::memory_order_relaxed);
				} else {
					lacked.fetch_add(1, std::memory_order_relaxed);
				}
			}
			// Above what our player would meet alone: read at a higher level, or the session's pick is of one.
			const bool sessions = full || stands != given;
			const bool above = (sessions && plan->zoneLevel > mine) ||
			                   (stands != given && !stands->actorData.actorBaseFlags.all(RE::ACTOR_BASE_DATA::Flag::kPCLevelMult) && stands->actorData.level > mine);
			bool sayFull = false;
			{
				std::lock_guard guard{ lock };
				book.Rolled(ref, original->GetFormID(), stands->GetFormID(), plan->life);
				rollsToSay.push_back({ .ref = ref, .original = original->GetFormID(), .pick = given->GetFormID(), .life = plan->life,
					.flags = static_cast<std::uint8_t>(full ? Protocol::kRollOurWay : 0), .wait = plan->wait });
				harder.Erase(ref);
				sayFull = above && !harder.Add(ref) && !std::exchange(harderFullSaid, true);
			}
			if (sayFull) {
				logs::warn("{}: more than {} NPCs were rolled above our level in this world: the rest stay so after the session (said once)", WHO, RollRules::MAX_PUT_BACK);
			}
			logs::debug("{}: {:08X} ({:08X}) is {:08X}{} at level {} (zone {:08X} {}, ours {}), life {}", WHO, ref, original->GetFormID(), stands->GetFormID(),
				stands != given ? std::format(", the session's (our dice: {:08X})", given->GetFormID()) : "", plan->listLevel, zone.id, plan->zoneLevel, mine, plan->life);
		}

		std::uint16_t CalcLevel(RE::TESObjectREFR* a_ref, bool a_adjust)
		{
			return rolling ? rolling->level : calcLevel(a_ref, a_adjust);
		}

		template <std::size_t I>
		std::uint32_t Dice(void* a_generator, std::uint32_t a_n)
		{
			return rolling ? rolling->dice.AsEngine(a_n) : dice[I](a_generator, a_n);
		}

		// The level of a record that says "the player's times this": for a levelled NPC (its record is one the game made for
		// it, a runtime form) in a session, the session's times this. Every other record (named NPCs) is as alone.
		std::uint16_t BaseLevel(const RE::TESActorBaseData* a_data)
		{
			const auto level = sessionLevel.load(std::memory_order_relaxed);
			if (level != 0 && a_data && a_data->actorData.actorBaseFlags.all(RE::ACTOR_BASE_DATA::Flag::kPCLevelMult) &&
				FormIds::IsRuntime(static_cast<const RE::TESActorBase*>(a_data)->GetFormID())) {
				return SharedRoll::NpcLevel(level, a_data->actorData.level, a_data->actorData.calcLevelMin, a_data->actorData.calcLevelMax);
			}
			return baseLevel(a_data);
		}

		// ---- put back ------------------------------------------------------------------------------------------------

		bool Special(const RE::TESNPC* a_npc)
		{
			using Flag = RE::ACTOR_BASE_DATA::Flag;
			return a_npc->actorData.actorBaseFlags.any(Flag::kEssential, Flag::kProtected, Flag::kUnique);
		}

		bool Liked(RE::TESNPC* a_npc, RE::TESNPC* a_player)
		{
			const auto relationship = RE::BGSRelationship::GetRelationship(a_npc, a_player);
			return relationship && relationship->level.underlying() < static_cast<std::uint8_t>(RE::BGSRelationship::RELATIONSHIP_LEVEL::kAcquaintance);
		}

		// Inside, not in the cell it was placed in; outside, not in the land (guards and hunters walk from cell to cell).
		bool Elsewhere(RE::Actor* a_actor)
		{
			RE::NiPoint3 place;
			RE::NiPoint3 angle;
			RE::TESForm* from = nullptr;
			const auto   cell = a_actor->GetParentCell();
			if (!cell || !a_actor->GetEditorLocation(place, angle, from, nullptr) || !from) {
				return true;
			}
			if (cell->IsInteriorCell()) {
				return from != cell;
			}
			const auto land = a_actor->GetWorldspace();
			const auto fromCell = from->As<RE::TESObjectCELL>();
			return !land || (fromCell ? fromCell->IsInteriorCell() || fromCell->GetRuntimeData().worldSpace != land : from != land);
		}

		// What the actor itself says, whether it is brought back after a session or turned in one.
		void Look(RE::Actor* a_actor, RollRules::Facts& a_facts)
		{
			a_facts.dead = a_actor->IsDead();
			a_facts.disabled = a_actor->IsDisabled() || a_actor->IsDeleted();
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ours = player ? player->GetActorBase() : nullptr;
			const auto now = a_actor->GetActorBase();
			const auto extra = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			const auto placed = extra && extra->originalBase ? extra->originalBase->As<RE::TESNPC>() : nullptr;
			if (!ours || !now || !placed) {
				return;  // not sure of its record
			}
			a_facts.sureOfBase = true;
			const auto pick = extra->templateBase ? extra->templateBase->As<RE::TESNPC>() : nullptr;
			a_facts.special = a_actor->IsEssential() || a_actor->IsProtected() || Special(now) || Special(placed) || (pick && Special(pick));
			if (const auto aliases = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard guard{ aliases->lock };
				a_facts.alias = !aliases->aliases.empty();
			}
			a_facts.companion = a_actor->IsPlayerTeammate() || a_actor->IsSummoned() || a_actor->IsCommandedActor();
			a_facts.liked = Liked(now, ours) || Liked(placed, ours);
		}

		RollRules::Facts FactsOf(RE::Actor* a_actor)
		{
			RollRules::Facts facts{ .session = busy, .loading = loading };
			const auto       cell = a_actor->GetParentCell();
			{
				std::lock_guard guard{ lock };
				const auto      entry = harder.Of(a_actor->GetFormID());
				facts.listed = entry.has_value();
				facts.touched = entry && entry->touched;
				facts.playersCell = !cell || standsIn == 0 || standsIn == cell->GetFormID();
			}
			if (!facts.listed || facts.session || facts.loading || facts.playersCell) {
				return facts;
			}
			Look(a_actor, facts);
			facts.elsewhere = Elsewhere(a_actor);
			return facts;
		}

		// What a levelled NPC stands as, by the engine's own note on it: what it was placed as, and what the list gave.
		struct Standing
		{
			RE::FormID original = 0;
			RE::FormID pick = 0;
		};

		// None: not a levelled one, or made as the game runs, dead or disabled.
		std::optional<Standing> StandingOf(RE::Actor* a_actor)
		{
			if (FormIds::IsRuntime(a_actor->GetFormID()) || a_actor->IsDead() || a_actor->IsDisabled()) {
				return std::nullopt;
			}
			const auto extra = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			if (!extra || !extra->originalBase || !extra->templateBase) {
				return std::nullopt;
			}
			return Standing{ extra->originalBase->GetFormID(), extra->templateBase->GetFormID() };
		}

		// Whether one that stands here otherwise than the session has it may be turned now.
		RollRules::Turn TurnOf(RE::Actor* a_actor)
		{
			RollRules::TurnFacts facts{ .npc = { .loading = loading }, .on = turnOn && sessionLevel != 0 && part != RollRules::Part::kOff };
			if (!facts.on) {
				return RollRules::Turn::kNo;
			}
			const auto ref = a_actor->GetFormID();
			RE::FormID pick = 0;
			{
				std::lock_guard guard{ lock };
				pick = book.Wrong(ref);
				facts.npc.touched = book.Touched(ref);
				const auto tried = triedTurn.find(ref);
				facts.tried = tried != triedTurn.end() && tried->second == pick;
			}
			facts.wrong = pick != 0;
			if (!facts.wrong) {
				return RollRules::Turn::kNo;
			}
			facts.ours = NpcOf(pick) != nullptr;
			Look(a_actor, facts.npc);
			facts.drawn = a_actor->Is3DLoaded();
			return RollRules::JudgeTurn(facts);
		}

		// As its cell comes in, one that stands otherwise than the session has it, met before or right now, and not drawn: the
		// engine's own way back (+676210) rolls it again, and our hook gives the session's pick.
		bool TurnedAsItComesIn(RE::Actor* a_actor)
		{
			if (!turnOn || loading || sessionLevel == 0 || a_actor->Is3DLoaded()) {
				return false;
			}
			const auto ref = a_actor->GetFormID();
			if (const auto stands = StandingOf(a_actor)) {
				std::lock_guard guard{ lock };
				static_cast<void>(book.Meets(ref, stands->pick, hosting));
			}
			if (TurnOf(a_actor) != RollRules::Turn::kTurn) {
				return false;
			}
			RE::FormID pick = 0;
			{
				std::lock_guard guard{ lock };
				pick = book.Wrong(ref);
				triedTurn[ref] = pick;
			}
			turnedAtLoad.fetch_add(1, std::memory_order_relaxed);
			logs::info("{}: {:08X} is of our save, and {:08X} in the session: turned into it as its cell comes in", WHO, ref, pick);
			return true;
		}

		// As a cell comes back, the engine asks of each actor whether it may be brought back now (+2D2CB0 asks +6A0E40: its
		// zone resets, and it was last here long enough ago), and brings it back (+676210) if so. For one a session left
		// above our level the answer is yes, whatever its zone and its hours say.
		bool MayReroll(RE::Actor* a_actor, std::uint32_t a_now, bool a_loaded)
		{
			const auto may = mayReroll(a_actor, a_now, a_loaded);
			if (!a_actor || part == RollRules::Part::kOff) {
				return may;
			}
			if (TurnedAsItComesIn(a_actor)) {
				// engine-direct: as below, for +676210 to roll one with no Respawn flag
				a_actor->GetActorRuntimeData().lastSeenTime = 0;
				return true;
			}
			switch (RollRules::Judge(FactsOf(a_actor))) {
			case RollRules::Verdict::kPutBack:
				logs::info("{}: {:08X} was rolled above our level in a session: brought back as the game does its own", WHO, a_actor->GetFormID());
				putBack.fetch_add(1, std::memory_order_relaxed);
				// engine-direct: +676210 rolls one with no Respawn flag again only when this is 0, as for one never met; its one setter writes the hours of now, +6A0EE0
				a_actor->GetActorRuntimeData().lastSeenTime = 0;
				return true;  // its entry goes as it is rolled (OwnRoll)
			case RollRules::Verdict::kForget:
				{
					std::lock_guard guard{ lock };
					harder.Erase(a_actor->GetFormID());
				}
				break;
			case RollRules::Verdict::kLeft:
				leftAsIs.fetch_add(1, std::memory_order_relaxed);
				break;
			case RollRules::Verdict::kNotListed:
			case RollRules::Verdict::kNotNow:
				break;
			}
			return may;
		}

		// Our player put something on an NPC of the list, or took something from it.
		class Moves final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				constexpr RE::FormID PLAYER = 0x14;
				if (a_event && (a_event->oldContainer == PLAYER || a_event->newContainer == PLAYER)) {
					const auto other = a_event->oldContainer == PLAYER ? a_event->newContainer : a_event->oldContainer;
					// Only one a turn could take the things of: no chest, no body.
					const auto actor = RE::TESForm::LookupByID<RE::Actor>(other);
					const bool levelled = actor && StandingOf(actor).has_value();
					std::lock_guard guard{ lock };
					harder.Touch(other);
					if (levelled && book.Touch(other)) {
						logs::info("Shared enemies: our player gave to or took from more than {} NPCs: a save can't name them all, so from its next load none is turned", RollRules::MAX_PUT_BACK);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Moves moves;

		// ---- hooking -------------------------------------------------------------------------------------------------

		bool HookList()
		{
			const auto resolver = REL::RelocationID(14256, 14374).address();  // +1DCBA0; SE +18C0C0
			const auto list = REL::RelocationID(14580, 14752).address();      // +1E9530; SE +197E70
			const auto sites = CallHook::Find(resolver, REL::Module::IsSE() ? 0x2BE : 0x394, list, 1, WHO, "the levelled NPCs' list");
			if (sites.empty()) {
				return false;
			}
			CallHook::Write(sites[0], &ListForRef, listForRef);
			return true;
		}

		// The level and the dice go together, all found before any is written: half of them would roll neither way.
		bool HookLevelAndDice()
		{
			const bool se = REL::Module::IsSE();
			const auto forRef = REL::RelocationID(14580, 14752).address();     // +1E9530; SE +197E70
			const auto level = REL::RelocationID(19800, 20205).address();      // +300B90; SE +2A6D80
			const auto pick = REL::RelocationID(14578, 14750).address();       // +1E8D20; SE +197690
			const auto all = REL::RelocationID(14579, 14751).address();        // +1E90F0; SE +197A30
			const auto generator = REL::RelocationID(67018, 68276).address();  // +CE44E0; SE +C081A0
			const auto levels = CallHook::Find(forRef, se ? 0xCE : 0xCD, level, 1, WHO, "the level a list is read at");
			auto       rolls = CallHook::Find(pick, se ? 0x38F : 0x3C8, generator, DICE - 1, WHO, "the lists' dice");
			const auto more = CallHook::Find(all, se ? 0x435 : 0x436, generator, 1, WHO, "the lists' dice, a list of many");
			if (levels.empty() || rolls.empty() || more.empty()) {
				return false;
			}
			rolls.push_back(more[0]);
			CallHook::Write(levels[0], &CalcLevel, calcLevel);
			CallHook::Write(rolls[0], &Dice<0>, dice[0]);
			CallHook::Write(rolls[1], &Dice<1>, dice[1]);
			CallHook::Write(rolls[2], &Dice<2>, dice[2]);
			CallHook::Write(rolls[3], &Dice<3>, dice[3]);
			return true;
		}

		bool HookBaseLevel()
		{
			const auto entry = REL::RelocationID(14262, 14384).address();  // +1DD3B0; SE +18C750
			const auto hook = [&](const auto& a_start) {
				return CallHook::Entry(entry, a_start, &BaseLevel, baseLevel, WHO, "level of a record",
					"a levelled NPC whose record says the player's level times something is at each game's own");
			};
			// mov eax, [rcx+8], then movzx edx (SE) or r8d, word [rcx+10h]
			return REL::Module::IsSE() ? hook(std::array<std::uint8_t, 7>{ 0x8B, 0x41, 0x08, 0x0F, 0xB7, 0x51, 0x10 }) :
			                             hook(std::array<std::uint8_t, 8>{ 0x8B, 0x41, 0x08, 0x44, 0x0F, 0xB7, 0x41, 0x10 });
		}

		bool HookPutBack()
		{
			const auto reset = REL::RelocationID(18843, 19286).address();  // +2D2CB0; SE +278920
			const auto may = REL::RelocationID(36718, 37730).address();    // +6A0E40; SE +5FB330 (called through a jump to it)
			const auto sites = CallHook::Find(reset, REL::Module::IsSE() ? 0x464 : 0x4D2, may, 1, WHO, "whether an actor is brought back as its cell is");
			if (sites.empty()) {
				return false;
			}
			CallHook::Write(sites[0], &MayReroll, mayReroll);
			return true;
		}

		void ReadPluginKeys()
		{
			const auto keys = [](const auto& a_files) {
				std::vector<std::uint64_t> out;
				for (const auto* file : a_files) {
					out.push_back(file ? SharedRoll::PluginHash(file->GetFilename()) : 0);
				}
				return out;
			};
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				fullKeys = keys(data->compiledFileCollection.files);
				lightKeys = keys(data->compiledFileCollection.smallFiles);
			}
		}

		const char* Name(RollRules::Part a_part)
		{
			switch (a_part) {
			case RollRules::Part::kOff:
				return "off";
			case RollRules::Part::kTakesOnly:
				return "takes";
			case RollRules::Part::kFull:
				return "full";
			}
			return "?";
		}

		// The levelled NPCs our save holds, as they come near: said to the session, whose word may be another.
		void SaySaved(const RE::BSTArray<RE::ActorHandle>& a_handles)
		{
			for (const auto& handle : a_handles) {
				const auto actor = handle.get();
				const auto stands = actor ? StandingOf(actor.get()) : std::nullopt;
				if (!stands) {
					continue;
				}
				std::lock_guard guard{ lock };
				if (const auto roll = book.Saved(actor->GetFormID(), stands->original, stands->pick)) {
					rollsToSay.push_back(*roll);
					saved.fetch_add(1, std::memory_order_relaxed);
				}
			}
		}

		// Whether a levelled NPC is already resolved in this world. Not that it was met: the engine sets some up before their
		// cell comes in, so the last-seen mark is asked too when it is rolled again (ListForRef).
		bool StandsHere(RE::FormID a_ref)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_ref);
			return actor && actor->extraList.HasType<RE::ExtraLeveledCreature>();
		}

		// The zones our save has locked at a level that still counts: the host's are the session's.
		std::vector<Protocol::ZoneLevel> LockedZones()
		{
			using MayResetFn = bool (*)(RE::BGSEncounterZone*);
			static REL::Relocation<MayResetFn> mayReset{ REL::RelocationID(17785, 18200) };  // +28FB20; SE +238410
			std::vector<Protocol::ZoneLevel>   zones;
			const auto                         data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return zones;
			}
			for (const auto zone : data->GetFormArray<RE::BGSEncounterZone>()) {
				if (zone && zone->gameData.zoneLevel != 0 && zone->GetFormID() != NO_ZONE && !FormIds::IsRuntime(zone->GetFormID()) && !mayReset(zone)) {
					zones.push_back({ zone->GetFormID(), (std::min)(zone->gameData.zoneLevel, Protocol::MAX_ROLL_LEVEL) });
				}
			}
			return zones;
		}
	}

	bool Install()
	{
		ReadPluginKeys();
		if (fullKeys.empty()) {
			logs::error("{}: the load order could not be read: levelled NPCs are each game's own", WHO);
			return false;
		}
		// The way back first: without it nobody's own game may be left harder, so nothing is rolled for a session.
		putBackHooked = HookPutBack();
		if (putBackHooked && HookList()) {
			const bool both = HookLevelAndDice();
			part = RollRules::Of(true, both, both);
			levelHooked = HookBaseLevel();
			if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
				events->AddEventSink<RE::TESContainerChangedEvent>(&moves);
			}
		}
		switch (part) {
		case RollRules::Part::kFull:
			logs::info("{}: levelled NPCs are rolled the session's way in a session", WHO);
			break;
		case RollRules::Part::kTakesOnly:
			logs::warn("{}: this game can't roll the session's way (said above): in a session it takes what the others' games rolled, where it hears it in time", WHO);
			break;
		case RollRules::Part::kOff:
			logs::warn("{}: levelled NPCs are this game's own, in a session too (said above)", WHO);
			break;
		}
		return part != RollRules::Part::kOff;
	}

	void Busy(bool a_busy)
	{
		busy = a_busy;
	}

	void Started(std::uint32_t a_ourId, std::uint32_t a_hostId, std::uint64_t a_sessionId)
	{
		saidLevel = 0;
		sayHostZones = a_ourId == a_hostId;
		hosting = a_ourId == a_hostId;
		sessionLevel = 0;
		std::lock_guard guard{ lock };
		rollsToSay.clear();
		zonesToSay.clear();
		triedTurn.clear();
		book.Start(a_sessionId);
	}

	void Clear()
	{
		sessionLevel = 0;
		sayHostZones = false;
		hosting = false;
		std::lock_guard guard{ lock };
		rollsToSay.clear();
		zonesToSay.clear();
		book.Clear();
	}

	void Level(const Protocol::SessionLevelIs& a_msg)
	{
		{
			std::lock_guard guard{ lock };
			book.Level(a_msg);
		}
		// Off: nothing is rolled for the session here, and no record's level is the session's either.
		const auto next = part == RollRules::Part::kOff ? std::uint16_t{ 0 } : a_msg.level;
		if (sessionLevel.exchange(next) != next) {
			logs::info("{}: levelled NPCs are rolled at level {} from now on", WHO, next);
		}
	}

	void Zones(const Protocol::ZoneLevels& a_msg)
	{
		std::lock_guard guard{ lock };
		book.Zones(a_msg);
	}

	void Rolls(const Protocol::Rolls& a_msg)
	{
		for (const auto& roll : a_msg.rolls) {
			// One that died and stands here as a save held it: its next roll is another life.
			const bool stands = (roll.flags & Protocol::kRollDead) != 0 && StandsHere(roll.ref);
			bool       other = false;
			{
				std::lock_guard guard{ lock };
				other = book.Said(roll);
				if (stands && !book.KnowsHere(roll.ref)) {  // a body of a life before stays that: its cell brings this one next
					book.Stands(roll.ref);
				}
			}
			if (other) {
				differs.fetch_add(1, std::memory_order_relaxed);
				logs::info("{}: {:08X} stands here otherwise than the session has it ({:08X})", WHO, roll.ref, roll.pick);
			}
		}
	}

	std::vector<RollRules::Book::Begun> TakeBegun()
	{
		std::lock_guard guard{ lock };
		return book.TakeBegun();
	}

	std::uint32_t AliveHere(std::uint32_t a_ref)
	{
		std::lock_guard guard{ lock };
		return book.Alive(a_ref);
	}

	std::uint32_t LifeHere(std::uint32_t a_ref, bool a_dead)
	{
		std::lock_guard guard{ lock };
		return book.LifeHere(a_ref, a_dead);
	}

	std::uint32_t SessionLife(std::uint32_t a_ref)
	{
		std::lock_guard guard{ lock };
		return book.Life(a_ref);
	}

	bool Back(std::uint32_t a_ref)
	{
		std::lock_guard guard{ lock };
		return book.Back(a_ref);
	}

	void Died(std::uint32_t a_ref, std::uint32_t a_life, std::uint32_t a_hoursAgo, bool a_ours)
	{
		const auto      hour = DaysPassed() * 24.0;
		std::lock_guard guard{ lock };
		book.Died(a_ref, a_life, hour - a_hoursAgo, a_ours);
	}

	void Lives(std::uint32_t a_ref)
	{
		std::lock_guard guard{ lock };
		book.Lives(a_ref);
	}

	void Frame(const Send& a_send)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_send) {
			return;
		}
		if (const auto level = std::clamp<std::uint16_t>(player->GetLevel(), 1, Protocol::MAX_ROLL_LEVEL); level != saidLevel) {
			saidLevel = level;
			a_send(Protocol::Encode(Protocol::MyLevel{ level, part == RollRules::Part::kFull }));
		}
		if (part == RollRules::Part::kOff) {
			return;
		}
		if (std::exchange(sayHostZones, false)) {
			const auto zones = LockedZones();
			logs::info("{}: {} encounter zone(s) are locked at a level in our world: the session's too", WHO, zones.size());
			{
				std::lock_guard guard{ lock };
				book.Zones({ .zones = zones });
			}
			for (auto& packet : Protocol::ZoneBatches(zones, true)) {
				a_send(std::move(packet));
			}
		}
		turnOn = Config::Get().turnEnemies;
		const auto now = std::chrono::steady_clock::now();
		if (turnOn && !loading && player->GetParentCell() && now >= nextLook) {
			nextLook = now + LOOK_EVERY;
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				SaySaved(lists->highActorHandles);
			}
		}
		std::vector<Protocol::Roll>      sayRolls;
		std::vector<Protocol::ZoneLevel> sayZones;
		{
			std::lock_guard guard{ lock };
			sayRolls.swap(rollsToSay);
			sayZones.swap(zonesToSay);
		}
		for (auto& packet : Protocol::ZoneBatches(sayZones, false)) {
			a_send(std::move(packet));
		}
		for (auto& packet : Protocol::RollBatches(sayRolls, Protocol::MessageType::kRolls, std::clamp(DaysPassed(), 0.0f, Protocol::MAX_DAYS_PASSED))) {
			a_send(std::move(packet));
		}
		if (lacked != 0 && !std::exchange(lackedSaid, true)) {
			logs::info("{}: the session has a levelled NPC as one this game's plugins lack: this game keeps its own (said once)", WHO);
		}
	}

	void Tend()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		if (!cell || loading) {
			return;
		}
		{
			std::lock_guard guard{ lock };
			standsIn = cell->GetFormID();
			tended = harder.After(tended);
		}
		if (const auto actor = tended != 0 ? RE::TESForm::LookupByID<RE::Actor>(tended) : nullptr; actor && actor->IsPlayerTeammate()) {
			std::lock_guard guard{ lock };
			harder.Touch(tended);
		}
	}

	void BeforeLoad()
	{
		loading = true;
		std::lock_guard guard{ lock };
		standsIn = 0;
	}

	void AfterLoad()
	{
		loading = false;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		std::vector<std::uint32_t> dead;
		{
			std::lock_guard guard{ lock };
			standsIn = cell ? cell->GetFormID() : 0;
			book.ForgetWorld();
			triedTurn.clear();
			dead = book.Dead();
		}
		std::erase_if(dead, [](std::uint32_t a_ref) { return !StandsHere(a_ref); });
		std::lock_guard guard{ lock };
		for (const auto ref : dead) {
			book.Stands(ref);
		}
	}

	namespace
	{
		std::string PluginOf(RE::FormID a_ref)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto place = FormIds::PlaceOf(a_ref);
			if (!data || !place) {
				return {};
			}
			const auto file = place->light ? data->LookupLoadedLightModByIndex(place->index) : data->LookupLoadedModByIndex(static_cast<std::uint8_t>(place->index));
			return file ? std::string{ file->GetFilename() } : std::string{};
		}

		// Who our player gave to or took from, in the save that holds the things (RollRules::WriteGifts).
		void WriteGiftsRecord(SKSE::SerializationInterface* a_intf)
		{
			RollRules::Gifts gifts;
			{
				std::lock_guard guard{ lock };
				gifts = { book.TouchedOnes(), book.AllTouched() };
			}
			std::vector<std::uint32_t> dead;
			std::erase_if(gifts.list, [&](std::uint32_t a_ref) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_ref);
				if (!actor || !actor->IsDead()) {
					return false;
				}
				dead.push_back(a_ref);  // a body is never turned
				return true;
			});
			{
				std::lock_guard guard{ lock };
				for (const auto ref : dead) {
					book.Untouch(ref);
				}
			}
			if (gifts.list.empty() && !gifts.all) {
				return;
			}
			const auto bytes = RollRules::WriteGifts(gifts, PluginOf);
			if (!a_intf->OpenRecord(COSAVE_GIFTS, RollRules::GIFTS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::warn("Co-save: could not write the list of NPCs our player gave to or took from: after a load of this save one may be turned, and a gift lost");
				GameThread::SaveFailed();
				return;
			}
			logs::info("Co-save: {} NPC(s) our player gave to or took from are noted, to be left as they are{}", (std::min)(gifts.list.size(), RollRules::MAX_PUT_BACK),
				bytes[0] != 0 ? "; not all fit, so none is turned after a load" : "");
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		GameThread::Part("Rolls: whom our player gave to, into a save", [&] { WriteGiftsRecord(a_intf); });
		std::vector<RollRules::Harder> all;
		{
			std::lock_guard guard{ lock };
			all = harder.All();
		}
		if (all.empty()) {
			return;
		}
		const auto bytes = RollRules::WritePutBacks(all, PluginOf);
		if (!a_intf->OpenRecord(COSAVE_HARDER, RollRules::PUT_BACK_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write the list of NPCs a session rolled above our level");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: {} NPC(s) a session rolled above our level are noted, to be put back", all.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		if (a_version != RollRules::PUT_BACK_VERSION || a_length > RollRules::MAX_PUT_BACK_BYTES) {
			logs::warn("Co-save: a list of NPCs rolled above our level that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<std::uint8_t> bytes(a_length);
		const auto                read = a_intf->ReadRecordData(bytes.data(), a_length);
		const auto                data = RE::TESDataHandler::GetSingleton();
		std::optional<RollRules::ReadBack> back;
		if (read == a_length && data) {
			back = RollRules::ReadPutBacks(bytes, [&](const std::string& a_plugin, std::uint32_t a_number) { return data->LookupFormID(a_number, a_plugin); });
		}
		if (!back) {
			logs::warn("Co-save: a list of NPCs rolled above our level that can't be read ({} bytes); none is put back", a_length);
			return;
		}
		std::lock_guard guard{ lock };
		harder.Clear();
		for (const auto& entry : back->list) {
			harder.Add(entry.ref);
			if (entry.touched) {
				harder.Touch(entry.ref);
			}
		}
		logs::info("Co-save: {} NPC(s) a session rolled above our level are to be put back ({} of plugins no longer here)", harder.Size(), back->gone);
	}

	void ReadGiftsCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		{
			std::lock_guard guard{ lock };
			book.TouchedAre({}, true);  // until the list is read: none is turned, and no gift lost
		}
		std::vector<std::uint8_t> bytes;
		if (a_length <= RollRules::MAX_GIFTS_BYTES) {
			bytes.resize(a_length);
			if (a_length != 0 && a_intf->ReadRecordData(bytes.data(), a_length) != a_length) {
				bytes.clear();
			}
		}
		const auto data = RE::TESDataHandler::GetSingleton();
		const auto gifts = RollRules::ReadGifts(a_version, bytes, [&](const std::string& a_plugin, std::uint32_t a_number) { return data ? data->LookupFormID(a_number, a_plugin) : 0; });
		{
			std::lock_guard guard{ lock };
			book.TouchedAre(gifts.list, gifts.all);
		}
		if (gifts.all) {
			logs::warn("Co-save: the list of NPCs our player gave to or took from is not whole (version {}, {} bytes, {} read): no NPC of this save is turned", a_version, a_length,
				gifts.list.size());
		} else {
			logs::info("Co-save: {} NPC(s) our player gave to or took from are left as they are", gifts.list.size());
		}
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		harder.Clear();
		book.TouchedAre({}, false);  // the next world's own list comes with its save
		harderFullSaid = false;
		standsIn = 0;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.size() == 1 && words[0] == "list") {
			// The levelled NPCs a plugin placed that are in our player's cell: reference:pick:level, a + for one on the list, a x for a dead one.
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto cell = player ? player->GetParentCell() : nullptr;
			if (!cell) {
				return "our player is in no cell";
			}
			std::vector<std::string> here;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				const auto actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
				const auto extra = actor && !FormIds::IsRuntime(actor->GetFormID()) ? actor->extraList.GetByType<RE::ExtraLeveledCreature>() : nullptr;
				if (extra && extra->templateBase) {
					std::lock_guard guard{ lock };
					here.push_back(std::format("{:08X}:{:08X}:{}{}{}", actor->GetFormID(), extra->templateBase->GetFormID(), actor->GetLevel(), harder.Of(actor->GetFormID()) ? "+" : "",
						actor->IsDead() ? "x" : ""));
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::ranges::sort(here);
			std::string line = std::format("cell={:08X} levelled={}", cell->GetFormID(), here.size());
			for (const auto& one : here) {
				line += " " + one;
			}
			return line;
		}
		if (words.size() == 2 && words[0] == "ref") {
			const auto id = FormsCommand::ParseHex(words[1]);
			const auto actor = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			if (!actor) {
				return "no actor of that id here";
			}
			const auto      extra = actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			const auto      original = extra && extra->originalBase ? extra->originalBase->GetFormID() : 0;
			const auto      pick = extra && extra->templateBase ? extra->templateBase->GetFormID() : 0;
			std::lock_guard guard{ lock };
			const auto      entry = harder.Of(*id);
			return std::format("ref={:08X} original={:08X} pick={:08X} level={} dead={} harder={} touched={}", *id, original, pick, actor->GetLevel(), actor->IsDead() ? 1 : 0,
				entry ? 1 : 0, entry && entry->touched ? 1 : 0);
		}
		std::lock_guard guard{ lock };
		return std::format("part={} baselevel={} putbackhook={} level={} zones={} known={} rolled={} took={} lacked={} empty={} own={} differs={} harder={} putback={} left={} turn={} saved={} turnedatload={}",
			Name(part), levelHooked ? 1 : 0, putBackHooked ? 1 : 0, sessionLevel.load(), book.ZoneCount(), book.RollCount(), rolled.load(), took.load(), lacked.load(), empty.load(),
			own.load(), differs.load(), harder.Size(), putBack.load(), leftAsIs.load(), turnOn ? 1 : 0, saved.load(), turnedAtLoad.load());
	}
}
