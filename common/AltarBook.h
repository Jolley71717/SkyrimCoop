#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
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
// - Who takes something says whose it was: two who laid one each at the same time both think theirs is counted, and the one it
//   does not count, taken back, leaves the other's there.
// - Who takes something off an altar stands where it stands. The altar's place is the one its first word named.
// - One earlier word is kept: as it was before the last player's changes. When a load took those back in their game, it is the word
//   again.
class AltarBook
{
public:
	enum class Take
	{
		kNews,     // the word is another now: everyone hears it
		kSame,     // as the session has it: the sayer alone hears what that is
		kRefused,  // no word of a game's: no reference, one made as a game ran, the player as a thing or a pedestal, no place
		kElsewhere,  // it takes something off, and the player is not there: the sayer hears what lies there
		kFull,     // a new altar, and the book holds its most already
	};
	static constexpr std::uint32_t PLAYER_REF = 0x14;

	explicit AltarBook(std::size_t a_max = Protocol::MAX_ALTARS) :
		max(a_max)
	{}

	// A player's word. a_place: the interior cell they are in, else their worldspace, as their game last said.
	Take Report(const Protocol::Altar& a_said, std::uint32_t a_playerId, std::uint32_t a_place)
	{
		if (!Fits(a_said)) {
			return Take::kRefused;
		}
		const auto it = known.find(a_said.ref);
		if (a_said.undone) {
			if (it == known.end() || it->second.word.playerId != a_playerId || !it->second.earlier) {
				return Take::kSame;
			}
			const bool same = it->second.word.things == it->second.earlier->things;
			it->second.word = std::move(*it->second.earlier);
			it->second.earlier.reset();
			return same ? Take::kSame : Take::kNews;
		}
		if (it == known.end()) {
			return a_said.things.empty() ? Take::kSame : First(a_said, a_playerId);  // off an altar nobody spoke of: nothing to take
		}
		if (!a_said.took.empty() && (a_place == 0 || a_place != it->second.cell)) {
			return Take::kElsewhere;
		}
		auto things = it->second.word.things;
		for (const auto& took : a_said.took) {
			const auto at = std::ranges::find(things, took.base, &Protocol::AltarThing::base);
			if (at != things.end() && at->playerId == (took.playerId != 0 ? took.playerId : a_playerId)) {
				at->count -= (std::min)(at->count, took.count);
			}
		}
		std::erase_if(things, [](const Protocol::AltarThing& a_t) { return a_t.count == 0; });
		for (const auto& laid : a_said.things) {
			if (std::ranges::find(things, laid.base, &Protocol::AltarThing::base) == things.end() && things.size() < Protocol::MAX_ALTAR_THINGS) {
				things.push_back({ laid.base, laid.count, laid.via, a_playerId });
			}
		}
		std::ranges::sort(things, {}, &Protocol::AltarThing::base);
		if (things == it->second.word.things) {
			return Take::kSame;
		}
		if (it->second.word.playerId != a_playerId) {
			it->second.earlier = it->second.word;
		}
		it->second.word.things = std::move(things);
		it->second.word.via = a_said.via;
		it->second.word.playerId = a_playerId;
		return Take::kNews;
	}

	// An altar of the host's record: taken only when the session has no word on it.
	Take Fill(const Protocol::Altar& a_said, std::uint32_t a_playerId)
	{
		if (!Fits(a_said) || a_said.undone || !a_said.took.empty()) {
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
	void                      Clear() { known.clear(); }

private:
	struct One
	{
		Protocol::Altar                word;
		std::optional<Protocol::Altar> earlier;  // before word.playerId's changes
		std::uint32_t                  cell = 0;
	};

	[[nodiscard]] static bool Fits(const Protocol::Altar& a_said)
	{
		const auto none = [](std::uint32_t a_id) { return a_id == PLAYER_REF || FormIds::IsRuntime(a_id); };
		const auto bad = [&](const Protocol::AltarThing& a_t) { return a_t.base == 0 || none(a_t.base) || none(a_t.via); };
		return a_said.ref != 0 && !none(a_said.ref) && !none(a_said.via) && (a_said.cell != 0 || a_said.undone) && !none(a_said.cell) && std::ranges::none_of(a_said.things, bad) &&
		       std::ranges::none_of(a_said.took, bad);
	}
	Take First(const Protocol::Altar& a_said, std::uint32_t a_playerId)
	{
		if (known.size() >= max) {
			return Take::kFull;
		}
		One one{ .earlier = Protocol::Altar{ .ref = a_said.ref }, .cell = a_said.cell };
		one.word = { .ref = a_said.ref, .via = a_said.via, .playerId = a_playerId, .things = a_said.things };
		for (auto& thing : one.word.things) {
			thing.playerId = a_playerId;
		}
		std::ranges::sort(one.word.things, {}, &Protocol::AltarThing::base);  // one order: the same things are the same word
		known.emplace(a_said.ref, std::move(one));
		return Take::kNews;
	}

	std::size_t                            max;
	std::unordered_map<std::uint32_t, One> known;
};
