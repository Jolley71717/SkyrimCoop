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

// The last word on each piece that uses switched or moved (docs/DESIGN.md, "What a use did"): whether a wall or a bridge is
// there, and the last animation a pillar or a gate played. The server keeps one for the session, for who joins or loads, and
// each game one of the words whose piece is not loaded yet. Free of the game and of the transports: tests/UseMarkTests.cpp.
class UseMarkBook
{
public:
	enum class Take
	{
		kNews,     // kept, and something of it new
		kSame,
		kRefused,  // no reference, a runtime one (no other game has it), or a word that says nothing
		kFull,     // a new piece, and the book holds its most
	};

	explicit UseMarkBook(std::size_t a_max = Protocol::MAX_USE_MARKS) :
		max(a_max)
	{}

	// The newest word on a piece: its parts replace the ones kept.
	Take Add(const Protocol::UseMark& a_mark)
	{
		if (a_mark.ref == 0 || FormIds::IsRuntime(a_mark.ref) || !a_mark.Says()) {
			return Take::kRefused;
		}
		const auto it = known.find(a_mark.ref);
		if (it == known.end()) {
			if (known.size() >= max) {
				return Take::kFull;
			}
			known.emplace(a_mark.ref, Kept{ a_mark, ++last });
			return Take::kNews;
		}
		auto merged = Protocol::MergeUseMark(it->second.mark, a_mark);
		it->second.order = ++last;  // said again last: a joiner's list ends with the newest
		if (merged == it->second.mark) {
			return Take::kSame;
		}
		it->second.mark = std::move(merged);
		return Take::kNews;
	}

	// What a use did. One of a piece a quest holds is not kept, and the word kept on that part of it is no longer true.
	Take Add(const Protocol::UseEffect& a_effect)
	{
		const auto mark = Protocol::MarkOf(a_effect);
		if (a_effect.quest) {
			Drop(mark);
			return Take::kRefused;
		}
		return Add(mark);
	}

	// A kept piece changed since, whoever moved it: its last word follows it. One not kept is no use's, and stays so. a_news: the
	// part of it that is another now (the other games are told so).
	Take Follow(const Protocol::UseEffect& a_effect, Protocol::UseMark& a_news)
	{
		const auto it = known.find(a_effect.ref);
		if (it == known.end()) {
			return Take::kRefused;
		}
		auto       mark = Protocol::MarkOf(a_effect);
		const auto was = it->second.mark;
		const auto take = Add(a_effect);
		if (take == Take::kNews && (mark.on != Protocol::UseMark::kUnknown ? mark.on != was.on : mark.event != was.event)) {
			mark.cell = it->second.mark.cell;
			a_news = std::move(mark);
		}
		return take;
	}

	// A word of the host's record: only the parts there is no word on yet. What was new, if anything.
	Take Fill(const Protocol::UseMark& a_mark, Protocol::UseMark& a_new)
	{
		const auto it = known.find(a_mark.ref);
		a_new = it != known.end() ? Protocol::WithoutUseMark(a_mark, it->second.mark) : a_mark;
		return a_new.Says() ? Add(a_new) : Take::kSame;
	}

	// The parts a_parts says are not kept any more.
	void Drop(const Protocol::UseMark& a_parts)
	{
		if (const auto it = known.find(a_parts.ref); it != known.end()) {
			it->second.mark = Protocol::WithoutUseMark(it->second.mark, a_parts);
			if (!it->second.mark.Says()) {
				known.erase(it);
			}
		}
	}

	void Forget(std::uint32_t a_ref) { known.erase(a_ref); }

	// Every one, the one said longest ago first.
	[[nodiscard]] std::vector<Protocol::UseMark> All() const
	{
		std::vector<const Kept*> ordered;
		ordered.reserve(known.size());
		for (const auto& [ref, kept] : known) {
			ordered.push_back(&kept);
		}
		std::ranges::sort(ordered, {}, &Kept::order);
		std::vector<Protocol::UseMark> out;
		out.reserve(ordered.size());
		for (const auto* kept : ordered) {
			out.push_back(kept->mark);
		}
		return out;
	}

	[[nodiscard]] std::optional<Protocol::UseMark> Find(std::uint32_t a_ref) const
	{
		const auto it = known.find(a_ref);
		return it != known.end() ? std::optional{ it->second.mark } : std::nullopt;
	}
	[[nodiscard]] std::size_t Size() const { return known.size(); }
	void                      Clear() { known.clear(); }

private:
	struct Kept
	{
		Protocol::UseMark mark;
		std::uint64_t     order = 0;
	};
	std::size_t                             max;
	std::unordered_map<std::uint32_t, Kept> known;
	std::uint64_t                           last = 0;
};
