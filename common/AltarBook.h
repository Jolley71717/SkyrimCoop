#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

// What the session says lies on each altar that takes armor or weapons (docs/DESIGN.md, "Altars that take armor or weapons"):
// the server's book, kept for the session's run and sent to each game that joins, and again to one that loads a save. Free of the
// game and of the transports: tests/AltarTests.cpp.
//
// - A game says what its player laid and took, and the book makes the word of it: two players' words about different things on one
//   altar both hold, whichever comes first.
// - The word is what lies there, nothing included: an altar emptied is not one nobody used. Each thing says who laid it.
// - A thing the word counts already is not counted twice: the second player's is their own still, and their game hears whose lies
//   there.
// - Who takes something says whose it was, and by which change of theirs it lay there: two who laid one each at the same time both
//   think theirs is counted, and the one it does not count, taken back, leaves the other's there.
// - Who takes something off an altar stands where it stands. The altar's place is the one its first word named.
// - Each player's changes have numbers, and a game that loaded a save says the newest its world holds (Since). What they laid after
//   that is in their bag again: off the altar. What they took after that they have no more: it is handed to them, and not laid
//   there again, as a save from after the taking, loaded next, has it in the bag. So nothing is asked of what lies on their altars,
//   which a load can leave in any state.
class AltarBook
{
public:
	enum class Take
	{
		kNews,     // the word is another now: everyone hears it
		kSame,     // as the session has it: the sayer alone hears what that is
		kRefused,  // no word of a game's: no reference, one made as a game ran, the player as a thing or a pedestal, no place
		kElsewhere,  // it only takes something off, and the player is not there: the sayer hears what lies there
		kFull,     // a new altar, and the book holds its most already
	};
	static constexpr std::uint32_t PLAYER_REF = 0x14;

	static constexpr std::size_t   MAX_CHANGES = 512;  // of one player's, kept for their loads; past it the oldest are forgotten
	static constexpr std::uint32_t MAX_STAMP = 0xF0000000;
	// An answer's number is this far above the player's newest told: a save may hold later ones that were never told (laid and
	// taken back at once), and must not pass for one from after the answer.
	static constexpr std::uint32_t GAP = 1000;

	explicit AltarBook(std::size_t a_max = Protocol::MAX_ALTARS, std::uint64_t a_session = 1, std::size_t a_maxEach = Protocol::MAX_HELD_THINGS) :
		max(a_max), maxEach(a_maxEach), session(a_session)
	{}

	// A player's word. a_place: the interior cell they are in, else their worldspace, as their game last said.
	// a_used: they used the thing lately, where it stands (HeldUses), or the word is the host's: asked for a thing every world has its
	// own item for.
	Take Report(const Protocol::Altar& a_said, std::uint32_t a_playerId, std::uint32_t a_place, bool a_used = false)
	{
		if (!Fits(a_said)) {
			return Take::kRefused;
		}
		if (a_said.each) {
			return a_used ? ReportEach(a_said, a_playerId) : Take::kRefused;
		}
		if (a_said.stamp == 0 || a_said.stamp > MAX_STAMP) {
			return Take::kRefused;
		}
		auto& player = players[a_playerId];
		player.newest = (std::max)(player.newest, a_said.stamp);
		const auto it = known.find(a_said.ref);
		if (it != known.end() && it->second.word.each) {
			return Take::kRefused;
		}
		if (it == known.end()) {
			return a_said.things.empty() ? Take::kSame : First(a_said, a_playerId);  // off an altar nobody spoke of: nothing to take
		}
		auto       things = it->second.word.things;
		const bool there = a_place != 0 && a_place == it->second.cell;
		if (there) {
			for (const auto& took : a_said.took) {
				const auto by = took.playerId != 0 ? took.playerId : a_playerId;
				const auto at = std::ranges::find(things, took.base, &Protocol::AltarThing::base);
				if (at == things.end() || at->playerId != by || at->stamp != took.stamp) {
					continue;
				}
				const auto count = (std::min)(at->count, took.count);
				Keep(player.changes, { .stamp = a_said.stamp, .base = took.base, .count = count, .by = by, .laidBy = took.stamp });
				at->count -= count;
			}
		}
		std::erase_if(things, [](const Protocol::AltarThing& a_t) { return a_t.count == 0; });
		for (const auto& laid : a_said.things) {
			if (std::ranges::find(things, laid.base, &Protocol::AltarThing::base) == things.end() && things.size() < Protocol::MAX_ALTAR_THINGS) {
				things.push_back({ laid.base, laid.count, laid.via, a_playerId, a_said.stamp });
			}
		}
		std::ranges::sort(things, {}, &Protocol::AltarThing::base);
		if (things == it->second.word.things) {
			return !there && !a_said.took.empty() ? Take::kElsewhere : Take::kSame;
		}
		it->second.word.things = std::move(things);
		it->second.word.via = a_said.via;
		it->second.word.playerId = a_playerId;
		return Take::kNews;
	}

	struct Answer
	{
		std::uint32_t                     stamp = 0;  // the player's next change is numbered higher
		std::vector<Protocol::AltarThing> handed;     // theirs, that their world has not: a form and how many
		std::vector<std::uint32_t>        changed;    // altars with another word now: everyone hears it
	};
	// A player's world is as old as a_known says (one that names no change of this session holds none): it was loaded, or they joined.
	Answer Since(std::uint32_t a_playerId, const std::vector<Protocol::AltarAsk::Known>& a_known)
	{
		std::uint32_t holds = 0;  // none is above MAX_STAMP: with GAP no number wraps
		for (const auto& one : a_known) {
			if (one.session == session) {
				holds = (std::max)(holds, (std::min)(one.stamp, MAX_STAMP));
			}
		}
		auto&  player = players[a_playerId];
		player.newest = (std::min)((std::max)(player.newest, holds) + GAP, MAX_STAMP);
		Answer out{ .stamp = player.newest };
		for (auto& [ref, one] : known) {
			const auto off = std::erase_if(one.word.things, [&](const Protocol::AltarThing& a_t) {
				if (one.word.each || a_t.playerId != a_playerId || a_t.stamp <= holds) {
					return false;
				}
				Keep(player.changes, { .stamp = a_t.stamp, .base = a_t.base, .count = a_t.count, .undone = out.stamp });
				return true;
			});
			if (off != 0) {
				one.word.playerId = a_playerId;
				out.changed.push_back(ref);
			}
		}
		for (const auto& one : player.changes) {
			// Taken after that save. Not theirs that they laid after it as well: that is in the bag.
			const bool took = one.undone == 0 && one.stamp > holds && !(one.by == a_playerId && one.laidBy > holds);
			// Laid before it, and off the altar since a load of an older one, whose world had it in the bag: this one has it nowhere.
			const bool laid = one.undone != 0 && one.stamp <= holds && holds < one.undone;
			if (!took && !laid) {
				continue;
			}
			if (const auto at = std::ranges::find(out.handed, one.base, &Protocol::AltarThing::base); at != out.handed.end()) {
				at->count += (std::min)(one.count, 0xFFFFFFFF - at->count);
			} else if (out.handed.size() < Protocol::MAX_ALTAR_HANDED) {
				out.handed.push_back({ one.base, one.count });
			}
		}
		std::ranges::sort(out.changed);
		return out;
	}

	// An altar of the host's record: taken only when the session has no word on it.
	Take Fill(const Protocol::Altar& a_said, std::uint32_t a_playerId)
	{
		if (!Fits(a_said) || a_said.stamp != 0 || !a_said.took.empty()) {
			return Take::kRefused;
		}
		return known.contains(a_said.ref) ? Take::kSame : First(a_said, a_playerId);
	}

	[[nodiscard]] const Protocol::Altar* Find(std::uint32_t a_ref) const
	{
		const auto it = known.find(a_ref);
		return it != known.end() ? &it->second.word : nullptr;
	}

	// All of them, by reference.
	[[nodiscard]] std::vector<Protocol::Altar> All() const
	{
		std::vector<Protocol::Altar> out;
		out.reserve(known.size());
		for (const auto& [ref, one] : known) {
			out.push_back(one.word);
		}
		std::ranges::sort(out, {}, &Protocol::Altar::ref);
		return out;
	}

	[[nodiscard]] std::size_t Size() const { return known.size(); }
	[[nodiscard]] std::uint64_t Session() const { return session; }
	// Another world's altars from here on: what was said of the last one's is nobody's, and a save made in it knows nothing of this.
	void Clear()
	{
		known.clear();
		eachKnown = 0;
		players.clear();
		++session;
	}

private:
	struct One
	{
		Protocol::Altar word;
		std::uint32_t   cell = 0;
	};
	// A thing a player took, or one they laid that a load took back.
	struct Change
	{
		std::uint32_t stamp = 0;
		std::uint32_t base = 0;
		std::uint32_t count = 0;
		std::uint32_t by = 0;      // taken: who had laid it, and by which change
		std::uint32_t laidBy = 0;
		std::uint32_t undone = 0;  // laid: the number of the answer to the load that took it back
	};
	struct Player
	{
		std::uint32_t       newest = 0;
		std::vector<Change> changes;
	};
	static void Keep(std::vector<Change>& a_changes, const Change& a_change)
	{
		if (a_changes.size() >= MAX_CHANGES) {
			a_changes.erase(a_changes.begin());
		}
		a_changes.push_back(a_change);
	}

	[[nodiscard]] static bool Fits(const Protocol::Altar& a_said)
	{
		const auto none = [](std::uint32_t a_id) { return a_id == PLAYER_REF || FormIds::IsRuntime(a_id); };
		const auto bad = [&](const Protocol::AltarThing& a_t) { return a_t.base == 0 || none(a_t.base) || none(a_t.via); };
		if (a_said.each && (a_said.things.size() > 1 || !a_said.took.empty() || a_said.stamp != 0)) {
			return false;
		}
		return a_said.ref != 0 && !none(a_said.ref) && !none(a_said.via) && a_said.cell != 0 && !none(a_said.cell) && std::ranges::none_of(a_said.things, bad) &&
		       std::ranges::none_of(a_said.took, bad);
	}
	// Whether it is full, as its last user left it. Every word is news: a game that has it so already is told that it was filled
	// anew, so that it was empty there (HeldRules).
	Take ReportEach(const Protocol::Altar& a_said, std::uint32_t a_playerId)
	{
		const auto it = known.find(a_said.ref);
		if (it == known.end()) {
			return First(a_said, a_playerId);
		}
		auto& word = it->second.word;
		if (!word.each || a_said.cell != it->second.cell) {
			return Take::kRefused;
		}
		word.things = a_said.things;
		for (auto& thing : word.things) {
			thing.playerId = a_playerId;
			thing.stamp = 0;
		}
		word.playerId = a_playerId;
		++word.turn;
		return Take::kNews;
	}
	Take First(const Protocol::Altar& a_said, std::uint32_t a_playerId)
	{
		if (a_said.each ? eachKnown >= maxEach : known.size() - eachKnown >= max) {  // room of its own for either kind
			return Take::kFull;
		}
		One one{ .cell = a_said.cell };
		one.word = { .ref = a_said.ref, .via = a_said.via, .playerId = a_playerId, .things = a_said.things, .each = a_said.each, .turn = a_said.each ? 1u : 0u };
		for (auto& thing : one.word.things) {
			thing.playerId = a_playerId;
			thing.stamp = a_said.stamp;
		}
		std::ranges::sort(one.word.things, {}, &Protocol::AltarThing::base);  // one order: the same things are the same word
		known.emplace(a_said.ref, std::move(one));
		eachKnown += a_said.each ? 1 : 0;
		return Take::kNews;
	}

	std::size_t                               max;
	std::size_t                               maxEach;
	std::size_t                               eachKnown = 0;
	std::uint64_t                             session;
	std::unordered_map<std::uint32_t, One>    known;
	std::unordered_map<std::uint32_t, Player> players;
};

// What one player used lately, and where they were as they did: the word on a thing every world has its own item for follows a use
// of theirs, made where it stands. They may be far away by the time the word comes, and a script may take a while.
class HeldUses
{
public:
	using Clock = std::chrono::steady_clock;
	static constexpr auto        WINDOW = std::chrono::minutes{ 5 };
	static constexpr std::size_t MOST = 256;

	void Used(std::uint32_t a_ref, std::uint32_t a_place, Clock::time_point a_now)
	{
		std::erase_if(uses, [&](const auto& a_e) { return a_now - a_e.second.at > WINDOW; });
		if (uses.size() >= MOST && !uses.contains(a_ref)) {
			uses.erase(std::ranges::min_element(uses, {}, [](const auto& a_e) { return a_e.second.at; }));
		}
		uses[a_ref] = { a_place, a_now };
	}
	// a_place: where they are now. Through a door as the use was made, the server may have had the place before or after it.
	[[nodiscard]] bool Follows(const Protocol::Altar& a_said, std::uint32_t a_place, Clock::time_point a_now) const
	{
		const auto it = uses.find(a_said.ref);
		return it != uses.end() && a_now - it->second.at <= WINDOW && a_said.cell != 0 && (a_said.cell == it->second.place || a_said.cell == a_place);
	}

private:
	struct Use
	{
		std::uint32_t     place = 0;
		Clock::time_point at{};
	};
	std::unordered_map<std::uint32_t, Use> uses;
};
