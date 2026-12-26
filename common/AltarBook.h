#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

// What the session says lies on each altar that takes armor or weapons (docs/DESIGN.md, "Altars that take armor or weapons"):
// the server's book, kept for the session's run and sent to each game that joins, and again to one that loads a save. Free of the
// game and of the transports: tests/AltarTests.cpp.
//
// - The last word on an altar is what lies there, nothing included: an altar emptied is not one nobody used.
// - The same said again is no news, but its sayer has the word from then on: whose it is tells a game that its own load undid it.
// - Everybody is sent all of it, their own too: a save of theirs from before the use has the altar otherwise.
class AltarBook
{
public:
	enum class Take
	{
		kNews,     // kept, and other than the session had it: pass it on
		kSame,     // as the session has it
		kRefused,  // no reference, one made as a game ran, or a thing or a pedestal so made
		kFull,     // a new altar, and the book holds its most already
	};

	explicit AltarBook(std::size_t a_max = Protocol::MAX_ALTARS) :
		max(a_max)
	{}

	Take Report(const Protocol::Altar& a_altar, std::uint32_t a_playerId)
	{
		const auto runtime = [](std::uint32_t a_id) { return FormIds::IsRuntime(a_id); };
		if (a_altar.ref == 0 || runtime(a_altar.ref) || runtime(a_altar.via) ||
			std::ranges::any_of(a_altar.things, [&](const Protocol::AltarThing& a_t) { return a_t.base == 0 || runtime(a_t.base) || runtime(a_t.via); })) {
			return Take::kRefused;
		}
		const auto it = known.find(a_altar.ref);
		if (it == known.end() && known.size() >= max) {
			return Take::kFull;
		}
		auto altar = a_altar;
		altar.playerId = a_playerId;
		std::ranges::sort(altar.things, {}, &Protocol::AltarThing::base);  // one order: the same things are the same word
		if (it == known.end()) {
			known.emplace(altar.ref, std::move(altar));
			return Take::kNews;
		}
		const bool same = it->second.things == altar.things;
		it->second = std::move(altar);
		return same ? Take::kSame : Take::kNews;
	}

	// An altar of the host's record: taken only when the session has no word on it.
	Take Fill(const Protocol::Altar& a_altar, std::uint32_t a_playerId) { return known.contains(a_altar.ref) ? Take::kSame : Report(a_altar, a_playerId); }

	[[nodiscard]] const Protocol::Altar* Find(std::uint32_t a_ref) const
	{
		const auto it = known.find(a_ref);
		return it != known.end() ? &it->second : nullptr;
	}

	// All of them, by reference.
	[[nodiscard]] std::vector<Protocol::Altar> All() const
	{
		std::vector<Protocol::Altar> out;
		out.reserve(known.size());
		for (const auto& [ref, altar] : known) {
			out.push_back(altar);
		}
		std::ranges::sort(out, {}, &Protocol::Altar::ref);
		return out;
	}

	[[nodiscard]] std::size_t Size() const { return known.size(); }
	void                      Clear() { known.clear(); }

private:
	std::size_t                                        max;
	std::unordered_map<std::uint32_t, Protocol::Altar> known;
};
