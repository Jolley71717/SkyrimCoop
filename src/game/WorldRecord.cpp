#include "game/WorldRecord.h"

#include "DevLine.h"
#include "FormIds.h"
#include "game/EntryHook.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/PuzzleStates.h"
#include "game/QuestSync.h"
#include "game/Traps.h"
#include "game/WorldObjects.h"
#include "game/WorldRecordRules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <random>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace WorldRecord
{
	static_assert(COSAVE_WORLD_VERSION == WorldRecordRules::Record::VERSION);

	namespace
	{
		using Clock = std::chrono::steady_clock;
		using WorldRecordRules::Fate;
		using WorldRecordRules::Record;

		// How often the host's record is looked over for cells not told yet (one that was not in memory comes in).
		constexpr auto LOOK_EVERY = std::chrono::seconds(2);

		WorldRecordRules::Kept            kept;  // the record and the resets seen: a lock of its own
		std::mutex                        lock;  // over the rest here; never held while kept is asked
		bool                              joined = false;  // in a session
		std::unordered_set<std::uint32_t> told;    // the cells told this session
		Clock::time_point                 nextLook{};
		bool                              hooked = false;
		std::atomic<bool>                 hosting = false;  // as host, for the loader's thread
		WorldRecordRules::WorldHold   hold;             // as host: its world is to be said, and heard back
		WorldRecordRules::WorldNumber number;           // the world our game is in, across loads
		std::uint64_t                 savedNumber = 0;  // the number the save being loaded says, until its load is over (AfterLoad)
		bool                          noNumber = false;  // the developer channel's: none in the next save
		bool                       sayAreas = false;  // the trigger areas set off are to be told, once the server has this game's reset
		std::vector<std::uint32_t> toForget;  // for the server: what the game put back
		std::uint64_t                 saidNumber = 0;  // ... and the one the save loaded last says itself, for as long as it is asked (SaidNumber)
		Clock::time_point          nextOwedLook{};
		struct Counts
		{
			std::uint64_t forgotten = 0;  // entries gone with cells the game reset
			std::uint64_t doorsTold = 0;
			std::uint64_t trapsTold = 0;
			std::uint64_t areasTold = 0;
			std::uint64_t piecesTold = 0;
			std::uint64_t puzzlesTold = 0;
			std::uint64_t owedHere = 0;   // told ones this world is still to be brought to
		};
		Counts counts;

		std::uint64_t NewWorldId()
		{
			std::random_device random;
			std::uint64_t      id = 0;
			while (id == 0) {
				id = std::uint64_t{ random() } << 32 | random();
			}
			return id;
		}

		// Another world (a_another), or the same loaded again: the server hears which. Whether our game hosts. Under lock.
		bool WorldChanged(bool a_another)
		{
			told.clear();
			toForget.clear();
			nextLook = {};
			hold.Changed(a_another);
			sayAreas = hold.Host();
			if (a_another && hold.Host()) {
				logs::info("Session: our game hosts and is in another world now: the doors and traps the session knows are the last world's and are not made in it");
			}
			return hold.Host();
		}

		RE::TESObjectCELL* CellForm(std::uint32_t a_cell)
		{
			// By its form alone: the game's own look-up of a cell makes it, and decides on its reset as it does.
			const auto form = RE::TESForm::LookupByID(a_cell);
			return form ? form->As<RE::TESObjectCELL>() : nullptr;
		}

		// When a cell was last left, as the game asks it (+2BE600; SE +2650F0): 0 when not since it last came in.
		using DetachFn = std::uint32_t(RE::TESObjectCELL*);
		DetachFn* detachTime = nullptr;  // looked up at Install, before any cell is decided on

		std::uint32_t NowHour()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? static_cast<std::uint32_t>((std::max)(0.0f, std::floor(calendar->GetDaysPassed() * 24.0f))) : 0;
		}

		// The encounter zone that decides for a cell (+2BE700; SE +2651F0).
		RE::BGSEncounterZone* ZoneOf(RE::TESObjectCELL* a_cell)
		{
			static REL::Relocation<RE::BGSEncounterZone*(RE::TESObjectCELL*)> get{ REL::RelocationID(18530, 18988) };  // +2BE700; SE +2651F0
			return get(a_cell);
		}

		std::uint32_t Hours(const char* a_setting)
		{
			const auto settings = RE::GameSettingCollection::GetSingleton();
			const auto setting = settings ? settings->GetSetting(a_setting) : nullptr;
			const auto hours = setting ? setting->GetInteger() : 0;
			return hours > 0 ? static_cast<std::uint32_t>(hours) : 0;
		}

		WorldRecordRules::CellFacts FactsOf(std::uint32_t a_cell)
		{
			WorldRecordRules::CellFacts facts;
			const auto                  cell = CellForm(a_cell);
			if (!cell || !detachTime) {
				return facts;
			}
			facts.here = true;
			facts.attached = cell->IsAttached();
			facts.now = NowHour();
			facts.detach = detachTime(cell);
			facts.hours = Hours("iHoursToRespawnCell");
			facts.hoursCleared = Hours("iHoursToRespawnCellCleared");
			const auto location = cell->GetLocation();
			facts.cleared = location && location->IsCleared();
			if (const auto zone = ZoneOf(cell)) {
				facts.zone = WorldRecordRules::Zone{ .neverResets = zone->data.flags.any(RE::ENCOUNTER_ZONE_DATA::Flag::kNeverResets),
					.detach = zone->gameData.detachTime, .reset = zone->gameData.resetTime };
				const auto player = RE::PlayerCharacter::GetSingleton();
				const auto ours = player ? player->GetParentCell() : nullptr;
				facts.inZone = ours && ZoneOf(ours) == zone;
			}
			return facts;
		}

		const char* FateName(Fate a_fate)
		{
			switch (a_fate) {
			case Fate::kStands:
				return "stands";
			case Fate::kResets:
				return "resets";
			case Fate::kUnknown:
				break;
			}
			return "unknown";
		}

		// ---- the game's decision on a cell coming in ----

		// The decision (+2C3DC0; SE +269630): whether the cell's references are put back as they were made. Runs on the
		// loader's thread as well as the main one, maybe on both at once.
		using DecideFn = bool(RE::TESObjectCELL*);
		DecideFn*                  originalDecide = nullptr;
		std::atomic<std::uint64_t> decided = 0;

		// Its first instructions, whole; the next one stands relative to rip in both games.
		constexpr std::array<std::uint8_t, 15> DECIDE_START{ 0x40, 0x55, 0x56, 0x48, 0x8D, 0x6C, 0x24, 0xB1, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00 };
		constexpr std::array<std::uint8_t, 10> DECIDE_START_SE{ 0x40, 0x55, 0x53, 0x48, 0x8B, 0xEC, 0x48, 0x83, 0xEC, 0x78 };

		// Only queues: no lock held while the game decides, nothing logged, nothing else of the game called.
		bool Decide(RE::TESObjectCELL* a_cell)
		{
			const auto world = kept.resets.World();
			const auto left = a_cell ? detachTime(a_cell) : 0;  // the decision clears it
			const bool result = originalDecide(a_cell);
			decided.fetch_add(1, std::memory_order_relaxed);
			const bool reset = WorldRecordRules::WasReset(left, result);
			const bool alone = !hosting.load(std::memory_order_relaxed);
			if (a_cell && (reset || alone)) {
				kept.resets.Push({ .cell = a_cell->GetFormID(), .hour = NowHour(), .reset = reset, .alone = alone }, world);
			}
			return result;
		}

		bool IsHost()
		{
			std::lock_guard guard{ lock };
			return hold.Host();
		}

		// What went with the cells the game reset, said (the tick).
		void SayForgotten()
		{
			for (const auto& gone : kept.Forgotten()) {
				{
					std::lock_guard guard{ lock };
					counts.forgotten += gone.made.size() + gone.owed;
					if (hold.Host()) {
						toForget.insert(toForget.end(), gone.made.begin(), gone.made.end());
						told.erase(gone.reset.cell);
					}
				}
				logs::info("Record: cell {:08X} {} at hour {}; {} door(s), trap(s) and trigger area(s) of it forgotten, and {} a session said that this world never got", gone.reset.cell,
					gone.reset.reset ? "put back as it was made" : "came in with no session", gone.reset.hour, gone.made.size(), gone.owed);
			}
		}
	}

	void Install()
	{
		if (hooked) {
			return;
		}
		detachTime = REL::Relocation<DetachFn*>{ REL::RelocationID(18527, 18985) }.get();  // +2BE600; SE +2650F0
		const auto entry = REL::RelocationID(18615, 19084).address();  // +2C3DC0; SE +269630
		constexpr auto WHAT = "game's decision to reset a cell"sv;
		constexpr auto LOST = "a host's doors and traps from before a session are not told to it"sv;
		hooked = REL::Module::IsSE() ? EntryHook::Hook<DecideFn*>(entry, DECIDE_START_SE, &Decide, originalDecide, "Record", WHAT, LOST) :
		                               EntryHook::Hook<DecideFn*>(entry, DECIDE_START, &Decide, originalDecide, "Record", WHAT, LOST);
	}

	std::uint32_t CellOf(const RE::TESObjectREFR* a_ref)
	{
		const RE::TESObjectCELL* cell = a_ref ? a_ref->GetParentCell() : nullptr;
		if (!cell) {
			return 0;
		}
		if (const auto world = a_ref->GetWorldspace(); world && world->persistentCell == cell) {
			// The cells round our player are the main thread's own: the worldspace's map of all its cells is the loader's too.
			cell = nullptr;
			const auto at = a_ref->GetPosition();
			const auto grid = [](float a_v) { return static_cast<std::int32_t>(std::floor(a_v / 4096.0f)); };
			const auto tes = RE::TES::GetSingleton();
			const auto cells = tes ? tes->gridCells : nullptr;
			for (std::uint32_t x = 0; cells && !cell && x < cells->length; ++x) {
				for (std::uint32_t y = 0; !cell && y < cells->length; ++y) {
					const auto one = cells->GetCell(x, y);
					const auto place = one && one->GetRuntimeData().worldSpace == world ? one->GetCoordinates() : nullptr;
					if (place && place->cellX == grid(at.x) && place->cellY == grid(at.y)) {
						cell = one;
					}
				}
			}
		}
		return cell && !FormIds::IsRuntime(cell->GetFormID()) ? cell->GetFormID() : 0;
	}

	// Without the hook nothing is kept either: a reset is not seen, and what it took would be told once the hook works again.
	void Made(const Protocol::RefState& a_state)
	{
		if (!hooked) {
			return;
		}
		kept.With([&](Record& a_record) { a_record.Note(a_state); });
	}

	void Made(const Protocol::Trap& a_trap)
	{
		if (!hooked) {
			return;
		}
		kept.With([&](Record& a_record) { a_record.Note(a_trap); });
	}

	void Made(const Protocol::UseMark& a_mark)
	{
		if (hooked) {
			kept.With([&](Record& a_record) { a_record.Note(a_mark); });
		}
	}

	void Owe(const Protocol::UseMark& a_mark)
	{
		if (hooked && IsHost()) {
			kept.With([&](Record& a_record) { a_record.Note(a_mark, true); });
		}
	}

	void Drop(const Protocol::UseMark& a_parts)
	{
		kept.With([&](Record& a_record) { a_record.DropMark(a_parts); });
	}

	Protocol::UseMark Has(const Protocol::UseMark& a_mark)
	{
		auto has = kept.With([&](Record& a_record) { return a_record.Has(a_mark); });
		if (!IsHost()) {
			has.on = Protocol::UseMark::kUnknown;  // a friend's world follows the session's: seen to again when it is near
		}
		return has;
	}

	void Made(const Protocol::PuzzleGroup& a_group)
	{
		if (hooked && PuzzleStates::Keeps()) {
			kept.With([&](Record& a_record) { a_record.Note(a_group); });
		}
	}

	void Owe(const Protocol::PuzzleGroup& a_group)
	{
		if (hooked && PuzzleStates::Keeps() && IsHost()) {  // a friend's world owes the session nothing
			kept.With([&](Record& a_record) { a_record.Note(a_group, true); });
		}
	}

	bool PuzzleStood(const Protocol::PuzzlePart& a_part)
	{
		return hooked && PuzzleStates::Keeps() && kept.With([&](Record& a_record) { return a_record.PuzzleStood(a_part); });
	}

	void PuzzleUsed(std::uint32_t a_ref)
	{
		kept.With([&](Record& a_record) { a_record.PuzzleUsed(a_ref); });
	}

	void PuzzleMoved(const Protocol::PuzzlePart& a_part)
	{
		kept.With([&](Record& a_record) { a_record.PuzzleMoved(a_part); });
	}

	void DropPuzzles()
	{
		kept.With([](Record& a_record) { a_record.DropPuzzles(); });
	}

	void DropPuzzle(std::uint32_t a_ref)
	{
		kept.With([&](Record& a_record) { a_record.DropOwedPuzzle(a_ref); });
	}

	namespace
	{
		// Whether the game will put a_cell back as it is next entered.
		bool DueReset(std::uint32_t a_cell) { return a_cell != 0 && Judge(FactsOf(a_cell)) == Fate::kResets; }
	}

	bool Owe(const Protocol::RefState& a_state, bool a_live)
	{
		if (!hooked || !IsHost()) {
			return true;
		}
		const auto cell = kept.With([&](Record& a_record) {
			const auto door = a_record.FindDoor(a_state.refId);
			return door ? door->state.cell : 0u;
		});
		const bool newer = a_live && DueReset(cell);
		return kept.With([&](Record& a_record) { return a_record.Note(a_state, true, newer); });
	}

	bool Owe(const Protocol::Trap& a_trap, bool a_live)
	{
		if (!hooked || !IsHost()) {
			return true;
		}
		const auto cell = kept.With([&](Record& a_record) {
			const auto spent = a_record.FindTrap(a_trap.ref);
			return spent ? spent->trap.cell : 0u;
		});
		const bool newer = a_live && DueReset(cell);
		return kept.With([&](Record& a_record) { return a_record.Note(a_trap, true, newer); });
	}

	bool Keeps(std::uint32_t a_door)
	{
		return !hooked || !IsHost() || kept.With([&](Record& a_record) { return a_record.FindDoor(a_door) != nullptr; });
	}

	namespace
	{
		void SayFull(std::uint32_t a_area)
		{
			logs::warn("Record: this world remembers {} trigger areas set off, its most; {:08X} and any new one after it are not kept", Record::MAX_AREAS, a_area);
		}
	}

	void SetOff(std::uint32_t a_area, std::uint32_t a_cell)
	{
		const bool    hosting = hooked && IsHost();
		std::uint32_t resets = 0;  // the cell it started in before, when the game will put that back
		if (hosting && a_cell == 0) {
			const auto was = kept.With([&](Record& a_record) {
				const auto area = a_record.FindArea(a_area);
				return area ? area->cell : 0u;
			});
			resets = was != 0 && Judge(FactsOf(was)) == Fate::kResets ? was : 0;
		}
		if (kept.SetOff(hosting, a_area, a_cell, resets) == Record::Noted::kFull) {
			SayFull(a_area);
		}
	}

	std::vector<std::uint32_t> AreasNotHere()
	{
		return kept.AreasNotHere(IsHost());
	}

	std::vector<std::uint32_t> HeardAreas(const std::vector<std::uint32_t>& a_areas)
	{
		auto heard = kept.HeardAreas(hooked && IsHost(), a_areas);
		if (heard.full != 0) {
			SayFull(heard.full);
		}
		return std::move(heard.notHere);
	}

	void CantMake(std::uint32_t a_trap)
	{
		kept.With([&](Record& a_record) { a_record.DropOwedTrap(a_trap); });
	}

	std::vector<Protocol::UseMark> PiecesHere()
	{
		bool friendly = false;
		{
			std::lock_guard guard{ lock };
			friendly = joined && !hold.Host();
		}
		auto pieces = kept.With([](Record& a_record) {
			return a_record.MarksHere([](std::uint32_t a_cell) {
				const auto cell = CellForm(a_cell);
				return cell && cell->IsAttached();
			});
		});
		for (auto& piece : pieces) {
			piece.on = friendly ? static_cast<std::uint8_t>(Protocol::UseMark::kUnknown) : piece.on;
		}
		return pieces;
	}

	void Welcomed(bool a_host)
	{
		std::lock_guard guard{ lock };
		hold.Welcomed(a_host);
		joined = true;
		hosting.store(a_host, std::memory_order_relaxed);
		told.clear();
		toForget.clear();
		nextLook = {};
		sayAreas = a_host;
		if (a_host && !hooked) {
			logs::warn("Record: a cell's reset is not seen in this game: the doors and traps changed before this session are not told to it");
		}
	}

	void Clear()
	{
		std::lock_guard guard{ lock };
		hold = {};
		joined = false;
		hosting.store(false, std::memory_order_relaxed);
		told.clear();
		toForget.clear();
		sayAreas = false;
	}

	std::uint64_t World()
	{
		if (const auto world = kept.With([](Record& a_record) { return a_record.world; }); world != 0) {
			return world;
		}
		std::uint64_t running = 0;
		{
			std::lock_guard guard{ lock };
			running = number.Running(NewWorldId());
		}
		return kept.With([&](Record& a_record) { return a_record.world = a_record.world != 0 ? a_record.world : running; });
	}

	std::uint64_t SaidNumber()
	{
		std::lock_guard guard{ lock };
		return saidNumber;
	}

	void ForgetSaid()
	{
		std::lock_guard guard{ lock };
		saidNumber = 0;
	}

	bool Hosts() { return IsHost(); }

	bool OldWorld()
	{
		std::lock_guard guard{ lock };
		return hold.Old();
	}

	bool AnotherWorld()
	{
		std::lock_guard guard{ lock };
		return hold.Another();
	}

	bool Heard(const Protocol::HostWorld&)
	{
		std::lock_guard guard{ lock };
		hold.Back();
		return !hold.Host();
	}

	void Frame(const SendFn& a_send)
	{
		if (!IsHost() || !LocalPlayer::InWorld()) {
			return;
		}
		const auto world = World();
		bool                       say = false;
		std::vector<std::uint32_t> gone;
		{
			std::lock_guard guard{ lock };
			say = hold.Say();
			gone = std::exchange(toForget, {});
		}
		if (say) {
			a_send(Protocol::Encode(Protocol::HostWorld{ world }));  // before anything else of it
		}
		WorldObjects::Forgotten(gone);
		for (std::size_t at = 0; at < gone.size(); at += Protocol::MAX_HOST_FORGOT) {
			const auto end = (std::min)(gone.size(), at + Protocol::MAX_HOST_FORGOT);
			a_send(Protocol::Encode(Protocol::HostForgot{ { gone.begin() + static_cast<std::ptrdiff_t>(at), gone.begin() + static_cast<std::ptrdiff_t>(end) } }));
		}
		// The server forgets such a piece whole: the part of it a session said and this world never got is said again.
		for (auto& packet : Protocol::UseMarkBatches(kept.With([&](Record& a_record) { return a_record.OwedOf(gone); }), Protocol::MessageType::kHostMarks)) {
			a_send(std::move(packet));
		}
		for (auto& group : kept.With([&](Record& a_record) { return a_record.OwedPuzzlesOf(gone); })) {
			a_send(Protocol::Encode(Protocol::Puzzles{ .record = true, .group = std::move(group) }, Protocol::MessageType::kPuzzles));
		}
		// The trigger areas set off before, once the server has heard that this world is new (QuestSync's reset, sent in its own
		// frame after this one): another world's reset clears the session's list. Our player's walks are said after this, in WorldObjects'.
		const bool resetDue = QuestSync::ResetDue();
		bool       sayThem = false;
		{
			std::lock_guard guard{ lock };
			sayThem = !resetDue && std::exchange(sayAreas, false);
		}
		if (sayThem) {
			std::unordered_map<std::uint32_t, Fate> fates;
			for (const auto& area : kept.With([](Record& a_record) { return a_record.AreasSetOff(); })) {
				if (area.cell != 0 && !fates.contains(area.cell)) {
					fates.emplace(area.cell, Judge(FactsOf(area.cell)));
				}
			}
			const auto areas = kept.With([&](Record& a_record) {
				return a_record.TellAreas([&](std::uint32_t a_cell) {
					const auto it = fates.find(a_cell);
					return it != fates.end() ? it->second : Fate::kUnknown;
				});
			});
			for (auto& packet : Protocol::TriggerBatches(areas, Protocol::MessageType::kHostTriggers)) {
				a_send(std::move(packet));
			}
			{
				std::lock_guard guard{ lock };
				counts.areasTold += areas.size();
			}
			logs::info("Record: the session heard of {} trigger area(s) a group set off in this world before", areas.size());
		}
		std::vector<std::uint32_t> cells;
		{
			std::lock_guard guard{ lock };
			const auto      now = Clock::now();
			if (!hooked || now < nextLook) {
				return;
			}
			nextLook = now + LOOK_EVERY;
		}
		cells = kept.With([](Record& a_record) { return a_record.CellsNamed(); });
		{
			std::lock_guard guard{ lock };
			std::erase_if(cells, [](std::uint32_t a_cell) { return told.contains(a_cell); });
		}
		std::unordered_set<std::uint32_t> stand;
		for (const auto cell : cells) {
			if (Judge(FactsOf(cell)) == Fate::kStands) {
				stand.insert(cell);
			}
		}
		if (stand.empty()) {
			return;
		}
		// The resets seen up to now taken first (Kept::With): one seen since the cells were judged is not overtaken.
		auto said = kept.With([&](Record& a_record) { return a_record.Tell([&](std::uint32_t a_cell) { return stand.contains(a_cell); }); });
		// What changed while our player was elsewhere (a quest that locks a door) is not in the record: a door in memory is
		// told as it is. One this world is still to be brought to is told as the session said it.
		std::vector<Protocol::RefState> ours;
		for (const auto& door : said.doors) {
			if (std::ranges::find(said.owedDoors, door.refId, &Protocol::RefState::refId) == said.owedDoors.end()) {
				ours.push_back(door);
			}
		}
		for (const auto& now : WorldObjects::AsTheyAre(ours)) {
			*std::ranges::find(said.doors, now.refId, &Protocol::RefState::refId) = now;
			Made(now);
		}
		// A piece in memory is told switched as it is, too; what it played last can't be read.
		std::vector<Protocol::UseMark> pieces;
		for (const auto& mark : said.marks) {
			const auto owed = std::ranges::find(said.owedMarks, mark.ref, &Protocol::UseMark::ref);
			pieces.push_back(owed != said.owedMarks.end() ? Protocol::WithoutUseMark(mark, *owed) : mark);
		}
		// What it reads otherwise than it was kept has changed since, unseen: said so, or the session's older word would be made
		// in this world after a load.
		const auto changed = WorldObjects::AsTheyAre(pieces);
		for (const auto& now : changed) {
			auto& mark = *std::ranges::find(said.marks, now.ref, &Protocol::UseMark::ref);
			mark = Protocol::MergeUseMark(mark, now);
			Made(now);
		}
		{
			std::lock_guard guard{ lock };
			told.insert(stand.begin(), stand.end());
			counts.doorsTold += said.doors.size();
			counts.trapsTold += said.traps.size();
			counts.piecesTold += said.marks.size();
			counts.owedHere += said.owedDoors.size() + said.owedTraps.size() + said.owedMarks.size() + said.owedPuzzles.size();
			counts.puzzlesTold += said.puzzles.size();
		}
		for (auto& packet : Protocol::HostRefBatches(said.doors)) {
			a_send(std::move(packet));
		}
		for (auto& packet : Protocol::TrapBatches(said.traps, Protocol::MessageType::kHostTraps)) {
			a_send(std::move(packet));
		}
		for (auto& packet : Protocol::UseMarkBatches(said.marks, Protocol::MessageType::kHostMarks)) {
			a_send(std::move(packet));
		}
		for (const auto& group : said.puzzles) {
			a_send(Protocol::Encode(Protocol::Puzzles{ .record = true, .group = group }, Protocol::MessageType::kPuzzles));
		}
		for (std::size_t at = 0; at < changed.size(); at += Protocol::MAX_USE_EFFECTS) {
			Protocol::UseEffects batch;
			for (auto i = at; i < (std::min)(changed.size(), at + Protocol::MAX_USE_EFFECTS); ++i) {
				batch.effects.push_back({ .ref = changed[i].ref,
					.what = changed[i].on == Protocol::UseMark::kDisabled ? Protocol::UseEffect::kDisable : Protocol::UseEffect::kEnable,
					.cell = changed[i].cell });
			}
			a_send(Protocol::Encode(batch, Protocol::MessageType::kPieceChanges));
		}
		// This world's now, even where another world's word was the same: a later save's told, then an older one loaded.
		WorldObjects::Said(said.doors);
		Traps::Said(said.traps);
		WorldObjects::Owed(said.owedDoors);
		WorldObjects::HeardMarks({ said.owedMarks });
		Traps::Owed(said.owedTraps);
		PuzzleStates::Owed(said.owedPuzzles);
		logs::info("Record: told the session of {} door(s), {} trap(s), {} piece(s) uses moved and {} puzzle(s) of this world in {} cell(s); {} of them to be made here too",
			said.doors.size(), said.traps.size(), said.marks.size(), said.puzzles.size(), stand.size(),
			said.owedDoors.size() + said.owedTraps.size() + said.owedMarks.size() + said.owedPuzzles.size());
	}

	void BeforeLoad() { kept.BeforeLoad(); }

	bool AfterLoad(bool a_worked, bool a_otherCharacter, bool a_session)
	{
		if (kept.AfterLoad(a_worked)) {
			logs::info("Record: what the save said is let go of, and this world's own record is back");
		}
		const auto    fresh = NewWorldId();
		std::uint64_t running = 0;
		bool          other = false;
		{
			std::lock_guard guard{ lock };
			const auto      saved = std::exchange(savedNumber, 0);
			const bool      another = number.Loaded(a_worked, saved, a_otherCharacter, a_session, fresh);
			running = number.Running(fresh);
			logs::info("Record: {}: {}", !a_worked ? "the load failed" : saved != 0 ? "the save says its world's number" : "the save says no world's number", another ? "another world than the one before" : "the same world as before");
			other = WorldChanged(another) && another;
		}
		kept.With([&](Record& a_record) { a_record.world = running; });
		return other;
	}

	void Tick()
	{
		kept.With([](Record&) {});
		// What a session said and this world never got goes once our player has its cell loaded with no session: what they
		// see there is this world. The decision on a cell coming in says so too (Decide); this is for one that was in already.
		if (const auto now = Clock::now(); !IsHost() && now >= nextOwedLook && LocalPlayer::InWorld()) {
			nextOwedLook = now + LOOK_EVERY;
			for (const auto cell : kept.With([](Record& a_record) { return a_record.CellsOwed(); })) {
				if (const auto form = CellForm(cell); form && form->IsAttached()) {
					const auto gone = kept.With([&](Record& a_record) { return a_record.ForgetOwed(cell); });
					logs::info("Record: our player is in cell {:08X} with no session: {} word(s) of a session this world never got forgotten", cell, gone);
				}
			}
		}
		SayForgotten();
	}

	bool NewGame()
	{
		kept.NewWorld();  // empty first: should what follows fail, no save of this world has the last one's
		{
			std::lock_guard guard{ lock };
			savedNumber = 0;
			number.New(0);  // none yet: the last world's is not this one's
		}
		Record record;
		record.world = NewWorldId();
		const auto world = record.world;
		kept.NewWorld(std::move(record));
		std::lock_guard guard{ lock };
		number.New(world);
		return WorldChanged(true);
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		{
			std::lock_guard guard{ lock };
			if (std::exchange(noNumber, false)) {
				logs::info("Co-save: no world's record in this one, as the developer channel asked");
				return;
			}
		}
		World();
		if (!PuzzleStates::Keeps()) {
			DropPuzzles();  // switched off since they were kept
		}
		const auto [version, bytes, doors, traps, areas, pieces, puzzles] = kept.With([](Record& a_record) {
			return std::tuple{ a_record.SaveVersion(), a_record.Save(a_record.SaveVersion()), a_record.Doors(), a_record.Traps(), a_record.Areas(), a_record.Marks(), a_record.Puzzles() };
		});
		if (!a_intf->OpenRecord(COSAVE_WORLD, version)) {
			logs::warn("Co-save: could not open the world's record");
			GameThread::SaveFailed();
			return;
		}
		if (!a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write the world's record");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: the world's record written ({} door(s), {} trap(s), {} trigger area(s), {} piece(s) uses moved, {} puzzle(s), {} bytes)", doors, traps, areas, pieces, puzzles, bytes.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		RevertCoSave();  // what the old world still says is not this one's
		if (a_version == 0 || a_version > COSAVE_WORLD_VERSION || a_length > Record::MAX_BYTES) {
			logs::warn("Co-save: a world's record that can't be read (version {}, {} bytes); skipped", a_version, a_length);
			return;
		}
		std::vector<std::uint8_t> bytes(a_length);
		if (a_length != 0 && a_intf->ReadRecordData(bytes.data(), a_length) != a_length) {
			logs::warn("Co-save: the world's record ended early; skipped");
			return;
		}
		auto loaded = Record::Load(bytes, [&](std::uint32_t a_id) -> std::optional<std::uint32_t> {
			RE::FormID resolved = 0;
			return a_intf->ResolveFormID(a_id, resolved) ? std::optional<std::uint32_t>{ resolved } : std::nullopt;
		}, a_version);
		if (!loaded) {
			logs::warn("Co-save: the world's record makes no sense ({} bytes); skipped", a_length);
			return;
		}
		loaded->OnlyOpens();
		if (!PuzzleStates::Keeps()) {
			loaded->DropPuzzles();  // of a run that kept them: this one doesn't follow them, and they would be old by the next that does
		}
		logs::info("Co-save: the world's record read ({} door(s), {} trap(s), {} trigger area(s), {} piece(s) uses moved, {} puzzle(s))", loaded->Doors(), loaded->Traps(), loaded->Areas(), loaded->Marks(), loaded->Puzzles());
		{
			std::lock_guard guard{ lock };
			savedNumber = saidNumber = loaded->world;
		}
		if (!hooked && !loaded->Empty()) {
			logs::warn("Co-save: its entries are not kept: a cell's reset is not seen in this game");
			const auto world = loaded->world;
			loaded = Record{};
			loaded->world = world;
		}
		kept.NewWorld(std::move(*loaded));
	}

	void RevertCoSave()
	{
		// No number: whether the world that comes is another one is known once it is loaded (AfterLoad).
		kept.NewWorld();
		std::lock_guard guard{ lock };
		savedNumber = saidNumber = 0;
		WorldChanged(false);
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			const auto [cells, doors, traps, pieces, owed, areas, puzzles] = kept.With(
				[](Record& a_record) { return std::tuple{ a_record.CellsNamed(), a_record.Doors(), a_record.Traps(), a_record.Marks(), a_record.Owed(), a_record.Areas(), a_record.Puzzles() }; });
			const auto  resetsSeen = kept.Seen();
			std::string out;
			{
				std::lock_guard guard{ lock };
				out = std::format("hooked={} host={} doors={} traps={} pieces={} owed={} cells={} toldCells={} decided={} resets={} forgotten={} doorsTold={} trapsTold={} piecesTold={} owedHere={} areas={} areasTold={} puzzles={} puzzlesTold={}",
					hooked ? 1 : 0, hold.Host() ? 1 : 0, doors, traps, pieces, owed, cells.size(), told.size(), decided.load(), resetsSeen,
					counts.forgotten, counts.doorsTold, counts.trapsTold, counts.piecesTold, counts.owedHere, areas, counts.areasTold, puzzles, counts.puzzlesTold);
			}
			std::size_t stands = 0;
			std::size_t resets = 0;
			for (const auto cell : cells) {
				const auto fate = Judge(FactsOf(cell));
				stands += fate == Fate::kStands ? 1 : 0;
				resets += fate == Fate::kResets ? 1 : 0;
			}
			return out + std::format(" fates={}/{}/{}", stands, resets, cells.size() - stands - resets);  // stands/resets/unknown
		}
		if (words[0] == "world" && (words.size() == 1 || (words.size() == 2 && (words[1] == "new" || words[1] == "none")))) {
			if (words.size() == 2 && words[1] == "new") {
				if (IsHost()) {
					return "error: not while hosting: the session has this world's number";
				}
				const auto fresh = NewWorldId();
				kept.With([&](Record& a_record) { a_record.world = fresh; });
				std::lock_guard guard{ lock };
				number.New(fresh);
			} else if (words.size() == 2) {
				std::lock_guard guard{ lock };
				noNumber = true;
			}
			return std::format("world={:016X}", World());
		}
		const auto id = words.size() == 2 && words[0] == "ref" ? DevLine::Hex(words[1]) : std::nullopt;
		if (!id) {
			return "error: usage: record | record ref <ref hex> | record world [new | none]";
		}
		std::uint32_t cell = 0;
		std::string   piece;  // what uses did to a door or a trap, said last
		const auto    out = kept.With([&](Record& a_record) -> std::string {
			const auto moved = a_record.FindMark(*id);
			const auto said = moved ? std::format("on={} event={} owed={}", moved->mark.on, moved->mark.event.empty() ? "-" : moved->mark.event, moved->owed) : std::string{};
			piece = moved ? " piece " + said : std::string{};
			if (const auto door = a_record.FindDoor(*id)) {
				cell = door->state.cell;
				return std::format("kept=door open={} locked={} level={} owed={}", door->state.open, door->state.locked, door->state.lockLevel, door->owed ? 1 : 0);
			}
			if (const auto trap = a_record.FindTrap(*id)) {
				cell = trap->trap.cell;
				return std::format("kept=trap base={:08X} kind={} phase={} owed={}", trap->trap.base, static_cast<int>(trap->trap.kind), trap->trap.phase, trap->owed ? 1 : 0);
			}
			if (const auto area = a_record.FindArea(*id)) {
				cell = area->cell;
				return std::format("kept=area started={}", area->cell != 0 ? 1 : 0);
			}
			if (moved) {
				cell = moved->mark.cell;
				piece.clear();
				return "kept=piece " + said;
			}
			const auto owed = a_record.FindPuzzle(*id, true);
			if (const auto group = owed ? owed : a_record.FindPuzzle(*id)) {
				const auto part = group->Find(*id);
				cell = part->cell;
				auto text = std::format("kept=puzzle things={} owed={}", group->parts.size(), owed ? 1 : 0);
				for (const auto& script : part->scripts) {
					text += std::format(" {}:{}", script.type, script.state.empty() ? "-" : script.state);
				}
				return text;
			}
			return "kept=none";
		});
		if (out == "kept=none") {
			return out;
		}
		const auto facts = FactsOf(cell);
		return out + std::format(" cell={:08X} here={} attached={} now={} left={} hours={}/{} cleared={} zone={} fate={}", cell, facts.here ? 1 : 0, facts.attached ? 1 : 0,
					   facts.now, facts.detach, facts.hours, facts.hoursCleared, facts.cleared ? 1 : 0,
					   facts.zone ? std::format("{}/{}/{}/{}", facts.zone->neverResets ? 1 : 0, facts.zone->detach, facts.zone->reset, facts.inZone ? "in" : "out") : "none", FateName(Judge(facts))) +
		       piece;
	}
}
