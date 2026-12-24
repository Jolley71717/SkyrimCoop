#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

// The session's moves of loot (docs/DESIGN.md, "Containers and loot"): the server's numbered log, kept for the
// session's run. Every move a game reports that the log takes gets the next number and goes to every game, the
// reporter's own included, in that order; a game keeps the number of the first move its world does not hold yet (its
// ledger, kept in its co-save), and after a load or a join asks for the moves from there. A new session (its first player
// in) starts the log again under a new id, so a ledger of another session's log is answered from the first move.
// Free of the game and of the transports: tests/LootTests.cpp.
class LootLog
{
public:
	enum class Take
	{
		kNews,     // numbered and kept: pass it on to every game
		kFull,     // the log holds its most (Protocol::MAX_LOOT_LOG): not kept, not passed on
		kRefused,  // no holder (0), a runtime holder or item (FF: no other game has it), or a move no game could make
	};

	static constexpr std::size_t MAX_ENDED = 4096;  // a move is under way for a moment: older ends need not be known

	explicit LootLog(std::size_t a_max = Protocol::MAX_LOOT_LOG) :
		max(a_max)
	{}

	// A player's move: a_out is it numbered, with the player's id, for kNews. a_notFor: the players whose game never hears of
	// it, now or in a catch-up (Houses::Book::NotFor).
	Take Report(const Protocol::LootEntry& a_move, std::uint32_t a_playerId, Protocol::LootEntry& a_out, std::vector<std::uint32_t> a_notFor = {})
	{
		if (!Takes(a_move)) {
			return Take::kRefused;
		}
		if (ended.contains(Key{ a_move.holderId, a_move.spawner })) {
			return Take::kRefused;  // a move at a body that is gone: under way as it went, and no later one's
		}
		if (moves.size() >= max) {
			return Take::kFull;
		}
		a_out = a_move;
		a_out.number = next++;
		a_out.playerId = a_playerId;
		a_out.answer = 0;
		if (!a_notFor.empty()) {
			notFor.emplace(a_out.number, std::move(a_notFor));
		}
		moves.push_back(a_out);
		return Take::kNews;
	}

	// A spawn's end (its spawner's game deleted it): every move at it goes, all together, and one still under way is refused.
	// Its key may be the next spawn's, whose body holds what it holds. The numbers of the others stay as they are, with a gap:
	// a game's ledger goes on from the number it hears, and to the log's next one at a catch-up's end.
	void Ended(const Protocol::NpcKey& a_spawn)
	{
		const Key key{ a_spawn.id, a_spawn.spawner };
		std::erase_if(moves, [&](const Protocol::LootEntry& a_move) { return Key{ a_move.holderId, a_move.spawner } == key; });
		if (ended.size() >= MAX_ENDED) {
			ended.clear();
		}
		ended.insert(key);
	}

	// A spawn is run or shared under that key (again): moves at it are its own.
	void Born(const Protocol::NpcKey& a_spawn) { ended.erase(Key{ a_spawn.id, a_spawn.spawner }); }

	// Whether the log would number a_move (its room aside).
	[[nodiscard]] static bool Takes(const Protocol::LootEntry& a_move)
	{
		// A runtime holder is taken only as a spawn's (its spawner named: each game finds its own copy of that spawn).
		if (a_move.holderId == 0 || (FormIds::IsRuntime(a_move.holderId) && a_move.spawner == 0) || !Protocol::LootMoveReadable(a_move)) {
			return false;
		}
		return a_move.kind == Protocol::LootEntry::kEmptied || !FormIds::IsRuntime(a_move.itemId);
	}

	// The moves numbered a_from and later, in order (all of them for a_from 0 or 1).
	[[nodiscard]] std::vector<Protocol::LootEntry> From(std::uint32_t a_from) const
	{
		const auto first = std::ranges::lower_bound(moves, a_from, {}, &Protocol::LootEntry::number);
		return std::vector<Protocol::LootEntry>(first, moves.end());
	}

	// ... those of them a_player's game hears of.
	[[nodiscard]] std::vector<Protocol::LootEntry> For(std::uint32_t a_player, std::uint32_t a_from) const
	{
		auto out = From(a_from);
		std::erase_if(out, [&](const Protocol::LootEntry& a_move) { return !Hears(a_player, a_move.number); });
		return out;
	}

	[[nodiscard]] bool Hears(std::uint32_t a_player, std::uint32_t a_number) const
	{
		const auto it = notFor.find(a_number);
		return it == notFor.end() || std::ranges::find(it->second, a_player) == it->second.end();
	}

	// Where a catch-up asked by a game with ledger (a_logId, a_from) starts: its number when the ledger is of this log
	// and not past its end, else the first move (another session's ledger, none, or one this log never reached).
	[[nodiscard]] std::uint32_t StartFor(std::uint64_t a_logId, std::uint32_t a_from) const
	{
		return a_logId == id && a_from >= 1 && a_from <= next ? a_from : 1;
	}

	// A new session: no moves, numbers from 1 again, under a_id (never 0: a game's ledger of no log is 0).
	void Restart(std::uint64_t a_id)
	{
		moves.clear();
		notFor.clear();
		ended.clear();
		next = 1;
		id = a_id != 0 ? a_id : 1;
	}

	[[nodiscard]] std::uint64_t Id() const { return id; }
	[[nodiscard]] std::uint32_t Next() const { return next; }
	[[nodiscard]] std::size_t   Size() const { return moves.size(); }

private:
	using Key = std::pair<std::uint32_t, std::uint32_t>;  // the spawn's id in its spawner's game, the spawner

	std::size_t                     max;
	std::vector<Protocol::LootEntry> moves;  // numbered 1 up, in order; a gap where a spawn's were (Ended)
	std::map<std::uint32_t, std::vector<std::uint32_t>> notFor;  // by the move's number: who never hears of it
	std::set<Key>                    ended;  // spawns gone, none under their key since
	std::uint32_t                   next = 1;
	std::uint64_t                   id = 1;
};
