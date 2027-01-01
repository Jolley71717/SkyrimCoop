#include "game/QuestSync.h"

#include "game/GameThread.h"
#include "game/QuestRules.h"
#include "game/QuestSyncParts.h"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

// What a load and the co-save are given of the runs and of the quests caught up on (coSaveLock).
namespace QuestSync
{
	inline namespace Parts
	{
		// The co-save (WriteCoSave, ReadCoSave): the radiant jobs this game runs, or ran, for the session's runs, so that a
		// load of a save made while one ran for a run stops it when no run claims it; and the shared quests stopped to start
		// again (restartOpen), so that a load of a save made in between starts them. Kept by the tick (savedRuns, every
		// poll) and read by the save on the main thread; the load's list is taken by AfterLoad.
		std::mutex              coSaveLock;
		std::vector<RE::FormID> savedRuns;   // under coSaveLock
		std::vector<RE::FormID> loadedRuns;  // under coSaveLock
		QuestRules::CaughtUp    caughtUp;    // under coSaveLock: what they give is kept out (KeepRules)

		bool Withholds(RE::FormID a_quest, std::uint32_t a_reporter)
		{
			std::lock_guard lock{ coSaveLock };
			return caughtUp.Withholds(a_quest, a_reporter);
		}
	}

	void BeforeLoad()
	{
		RestoreRecords();  // a record is never left rewritten into a load
	}

	void AfterLoad(bool a_worked)
	{
		// A load that failed: the world our player is in, its quests and what the session has of them are as they were. Said again as a new
		// world, every friend would drop the rewards that wait there and stop the jobs it runs.
		if (!a_worked) {
			return;
		}
		worldChanged = true;
		sessionWorld.Loaded();
		keeper.Forsake();
		Forget();
		{
			std::lock_guard guard{ branchLock };
			branches.Clear();  // what the world before owed
		}
		seen.clear();  // the loaded world's stages are its own
		// the jobs that ran for the session's runs in the loaded world (its co-save; none for a new game): stopped here
		// when no run claims them once the session's runs are asked for again
		// ... and the shared quests that save was made in the middle of starting again, which run again soon (Reopen)
		auto saved = TakeLoadedRuns();
		restartOpen.clear();
		if (!saved.empty()) {
			Catalog();
			std::erase_if(saved, [&](RE::FormID a_id) {
				const auto it = byId.find(a_id);
				if (it == byId.end() || catalog[it->second].record == Class::kRadiant) {
					return false;
				}
				restartOpen.insert_or_assign(a_id, OpenRestart{ .since = Clock::now() });
				logs::info("Quests: the loaded save was made while {} was stopped for the host's location: it is started again", QuestName(a_id));
				return true;
			});
		}
		follower.Loaded(saved);
		if (!saved.empty()) {
			logs::info("Quests: the loaded save ran {} radiant job(s) for the session's runs when it was saved: each stops here unless a run of the host's claims it",
				saved.size());
		}
		if (ourId != 0) {
			view.Clear();
			rebase = true;
			if (host) {
				sayWorld = true;
				addsWorld = false;
				follower.Forsake();  // the host's world is the session's: its jobs are its own
			} else {
				askAgain = true;
				follower.Arm(Clock::now());
			}
		}
		NoteRan();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<RE::FormID> ran;
		{
			std::lock_guard lock{ coSaveLock };
			ran = savedRuns;
		}
		if (ran.empty()) {
			return;  // no job ran for a run here
		}
		if (!a_intf->OpenRecord(COSAVE_RUNS, COSAVE_RUNS_VERSION)) {
			logs::warn("Co-save: could not open the quest runs record");
			GameThread::SaveFailed();
			return;
		}
		const auto count = static_cast<std::uint32_t>(ran.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(ran.data(), static_cast<std::uint32_t>(ran.size() * sizeof(RE::FormID)));
		logs::info("Co-save: quest runs record written ({} quest(s): the radiant jobs running for the session's runs, and those stopped to start again)", ran.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t MAX_RUNS = 4096;
		std::uint32_t           count = 0;
		if (a_version != COSAVE_RUNS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > MAX_RUNS ||
			a_length != sizeof(count) + count * sizeof(RE::FormID)) {
			logs::warn("Co-save: a quest runs record that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<RE::FormID> ran;
		for (std::uint32_t i = 0; i < count; ++i) {
			RE::FormID id = 0;
			if (a_intf->ReadRecordData(&id, sizeof(id)) != sizeof(id)) {
				logs::warn("Co-save: the quest runs record ended early: {} of {} read", i, count);
				break;
			}
			RE::FormID resolved = 0;
			if (a_intf->ResolveFormID(id, resolved) && resolved != 0) {
				ran.push_back(resolved);  // a quest of a plugin this load order lacks is gone
			}
		}
		std::lock_guard lock{ coSaveLock };
		loadedRuns = std::move(ran);
	}

	void RevertCoSave()
	{
		std::lock_guard lock{ coSaveLock };
		loadedRuns.clear();
		caughtUp.Load({});
	}

	void WriteCaughtUp(SKSE::SerializationInterface* a_intf)
	{
		std::vector<std::uint32_t> rows;
		{
			std::lock_guard lock{ coSaveLock };
			rows = caughtUp.Rows();
		}
		if (rows.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_CAUGHT_UP, COSAVE_CAUGHT_UP_VERSION)) {
			logs::warn("Co-save: could not open the record of the quests caught up");
			GameThread::SaveFailed();
			return;
		}
		const auto count = static_cast<std::uint32_t>(rows.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(rows.data(), static_cast<std::uint32_t>(rows.size() * sizeof(rows[0])));
		logs::info("Co-save: {} quest(s) caught up that our player never began", rows.size());
	}

	void ReadCaughtUp(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t MAX_QUESTS = 4096;
		std::uint32_t           count = 0;
		if (a_version != COSAVE_CAUGHT_UP_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > MAX_QUESTS ||
			a_length != sizeof(count) + count * sizeof(std::uint32_t)) {
			logs::warn("Co-save: a record of the quests caught up that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<std::uint32_t> rows;
		for (std::uint32_t i = 0; i < count; ++i) {
			RE::FormID id = 0;
			if (a_intf->ReadRecordData(&id, sizeof(id)) != sizeof(id)) {
				logs::warn("Co-save: the record of the quests caught up ended early");
				break;
			}
			RE::FormID resolved = 0;
			if (a_intf->ResolveFormID(id, resolved) && resolved != 0) {
				rows.push_back(resolved);
			}
		}
		std::lock_guard lock{ coSaveLock };
		caughtUp.Load(rows);
	}
}
