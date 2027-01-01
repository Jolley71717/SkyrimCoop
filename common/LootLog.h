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
		std::erase_if(moves, [&](const Protocol::LootEntry& a_move) {
			const bool gone = Key{ a_move.holderId, a_move.spawner } == key;
			if (gone) {
				notFor.erase(a_move.number);
				late.erase(late.lower_bound({ a_move.number, 0 }), late.lower_bound({ a_move.number + 1, 0 }));
			}
			return gone;
		});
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
		const auto runtime = [](const Protocol::MadePart& a_part) { return FormIds::IsRuntime(a_part.effect); };
		if (FormIds::IsRuntime(a_move.marks.enchantment) || FormIds::IsRuntime(a_move.marks.poison) || std::ranges::any_of(a_move.marks.made, runtime) ||
			std::ranges::any_of(a_move.marks.poisonMade, runtime)) {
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
		return (it == notFor.end() || std::ranges::find(it->second, a_player) == it->second.end()) && !late.contains({ a_number, a_player });
	}

	// a_player's game has been sent all of the log there is for it.
	void Told(std::uint32_t a_player) { told[a_player] = next; }

	// a_player's game never hears of the moves numbered a_from and later that a_which picks (Houses: made at a house before they
	// said it is theirs, by one their rule shuts out). How many. One it was sent already (Told) is only no longer in its
	// catch-ups: its copy may have lost the thing by it, so what undoes it still goes there.
	template <class Which>
	std::size_t Withhold(std::uint32_t a_player, std::uint32_t a_from, Which a_which)
	{
		std::size_t count = 0;
		const auto  sent = told.find(a_player);
		for (auto it = std::ranges::lower_bound(moves, a_from, {}, &Protocol::LootEntry::number); it != moves.end(); ++it) {
			if (Hears(a_player, it->number) && a_which(std::as_const(*it))) {
				if (sent != told.end() && it->number < sent->second) {
					late.emplace(it->number, a_player);
				} else {
					notFor[it->number].push_back(a_player);
				}
				++count;
			}
		}
		return count;
	}

	// What a_undo, a move of a_maker's that undoes earlier ones (LootEntry::undo), can still undo: how many of that item they
	// took out of that holder (for an undoing take: put into it), undoing or not, less what was undone since: a player who loads an
	// older save and then the later one again undoes their own undoing. In all, and, for each player whose
	// game did not hear of all of it, in their copy.
	struct Undoes
	{
		std::int64_t                          all = 0;
		std::map<std::uint32_t, std::int64_t> heard;
	};
	[[nodiscard]] Undoes UndoneBy(std::uint32_t a_maker, const Protocol::LootEntry& a_undo) const
	{
		using E = Protocol::LootEntry;
		Undoes                                              out;
		std::vector<std::pair<std::uint32_t, std::int64_t>> theirs;
		const auto                                          made = a_undo.kind == E::kPut ? E::kTake : E::kPut;
		const auto                                          mark = Protocol::MarkKey(a_undo.marks);
		for (const auto& move : moves) {
			const bool back = move.undo && move.kind == a_undo.kind;
			if (move.playerId != a_maker || move.holderId != a_undo.holderId || move.spawner != a_undo.spawner || move.itemId != a_undo.itemId || Protocol::MarkKey(move.marks) != mark || !(back || move.kind == made)) {
				continue;
			}
			theirs.emplace_back(move.number, back ? -std::int64_t{ move.count } : std::int64_t{ move.count });
			out.all += theirs.back().second;
			if (const auto it = notFor.find(move.number); it != notFor.end()) {
				for (const auto player : it->second) {
					out.heard.emplace(player, 0);
				}
			}
		}
		for (auto& [player, count] : out.heard) {
			for (const auto& [number, n] : theirs) {
				const auto it = notFor.find(number);
				count += it == notFor.end() || std::ranges::find(it->second, player) == it->second.end() ? n : 0;
			}
		}
		return out;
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
		late.clear();
		told.clear();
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
	std::set<std::pair<std::uint32_t, std::uint32_t>>   late;    // a move's number, and who heard of it as it was made and doesn't again
	std::map<std::uint32_t, std::uint32_t>              told;    // by player: from which number on nothing was sent to them
	std::set<Key>                    ended;  // spawns gone, none under their key since
	std::uint32_t                   next = 1;
	std::uint64_t                   id = 1;
};
