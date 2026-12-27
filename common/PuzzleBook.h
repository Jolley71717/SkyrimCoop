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

// Whether a thing standing as a_here has all that a_word says of it.
[[nodiscard]] inline bool PuzzleHas(const Protocol::PuzzlePart& a_here, const Protocol::PuzzlePart& a_word)
{
	return std::ranges::all_of(a_word.scripts, [&](const Protocol::PuzzleScript& a_script) {
		const auto it = std::ranges::find(a_here.scripts, a_script.type, &Protocol::PuzzleScript::type);
		return it != a_here.scripts.end() && it->state == a_script.state &&
		       std::ranges::all_of(a_script.values, [&](const Protocol::PuzzleValue& a_value) { return std::ranges::find(it->values, a_value) != it->values.end(); });
	});
}

// How the puzzles of the world stand (docs/DESIGN.md, "Puzzles"): the state and the plain values of the scripts of a pillar, of
// the lever that counts it, of the controller behind a gate. A pillar without its lever is wrong for good (the lever counts up
// and down by one), so they are kept, told and written as a group: whole, or not at all. A group has no name. Two that share a
// thing are one: the pillar said with its lever, then the next pillar with the same lever, and the lever's newest word is the
// group's, a value at a time: a use of the lever alone doesn't say how many pillars have counted themselves in. The server keeps one book for the session, and the host's game one in its world's record. Free of the game and of the
// transports: tests/PuzzleBookTests.cpp.
class PuzzleBook
{
public:
	enum class Take
	{
		kNews,     // kept, and something of it new
		kSame,
		kRefused,  // no group, or one that names what no other game has
		kFull,     // a new group, and the book holds its most
		kTooBig,   // it grew past what one message holds: forgotten whole, for a part of it would be wrong
	};

	explicit PuzzleBook(std::size_t a_max = Protocol::MAX_PUZZLES) :
		max(a_max)
	{}

	// The newest word on a_group's things: each replaces the one kept, in one group with all that were kept with any of them.
	// a_whole: that group as it stands now, when something of it is new.
	Take Add(const Protocol::PuzzleGroup& a_group, Protocol::PuzzleGroup& a_whole)
	{
		if (!Keeps(a_group)) {
			return Take::kRefused;
		}
		const auto ids = Of(a_group);
		if (ids.empty() && groups.size() >= max) {
			return Take::kFull;
		}
		auto merged = a_group;
		for (const auto id : ids) {
			for (const auto& part : groups.at(id).group.parts) {
				Join(merged, part);
			}
		}
		Sort(merged);
		if (ids.size() == 1 && merged == groups.at(ids.front()).group) {
			groups.at(ids.front()).order = ++last;
			return Take::kSame;
		}
		for (const auto id : ids) {
			Erase(id);
		}
		if (!Protocol::PuzzleFits(merged)) {
			return Take::kTooBig;
		}
		const auto id = ++last;
		for (const auto& part : merged.parts) {
			groupOf[part.ref] = id;
		}
		groups.emplace(id, Kept{ merged, id });
		a_whole = std::move(merged);
		return Take::kNews;
	}

	// A group of the host's record: only one the session has no word on, of any of its things.
	Take Fill(const Protocol::PuzzleGroup& a_group)
	{
		if (!Keeps(a_group)) {
			return Take::kRefused;
		}
		Protocol::PuzzleGroup whole;
		return Of(a_group).empty() ? Add(a_group, whole) : Take::kSame;
	}

	// Its game put a_ref back as it was made: the group it is in is no word any more, whole.
	bool Forget(std::uint32_t a_ref)
	{
		const auto it = groupOf.find(a_ref);
		if (it == groupOf.end()) {
			return false;
		}
		Erase(it->second);
		return true;
	}

	[[nodiscard]] const Protocol::PuzzleGroup* Find(std::uint32_t a_ref) const
	{
		const auto it = groupOf.find(a_ref);
		return it != groupOf.end() ? &groups.at(it->second).group : nullptr;
	}

	// Every one, the one said longest ago first.
	[[nodiscard]] std::vector<Protocol::PuzzleGroup> All() const
	{
		std::vector<const Kept*> ordered;
		ordered.reserve(groups.size());
		for (const auto& [id, kept] : groups) {
			ordered.push_back(&kept);
		}
		std::ranges::sort(ordered, {}, &Kept::order);
		std::vector<Protocol::PuzzleGroup> out;
		out.reserve(ordered.size());
		for (const auto* kept : ordered) {
			out.push_back(kept->group);
		}
		return out;
	}
	[[nodiscard]] std::size_t Size() const { return groups.size(); }
	void                      Clear()
	{
		groups.clear();
		groupOf.clear();
	}

private:
	struct Kept
	{
		Protocol::PuzzleGroup group;
		std::uint64_t         order = 0;
	};

	// What was kept of a thing, where the newer word on the group says nothing of it.
	static void Join(Protocol::PuzzleGroup& a_newer, const Protocol::PuzzlePart& a_kept)
	{
		const auto part = std::ranges::find(a_newer.parts, a_kept.ref, &Protocol::PuzzlePart::ref);
		if (part == a_newer.parts.end()) {
			a_newer.parts.push_back(a_kept);
			return;
		}
		part->cell = part->cell != 0 ? part->cell : a_kept.cell;
		for (const auto& script : a_kept.scripts) {
			const auto to = std::ranges::find(part->scripts, script.type, &Protocol::PuzzleScript::type);
			if (to == part->scripts.end()) {
				part->scripts.push_back(script);
				continue;
			}
			for (const auto& value : script.values) {
				if (std::ranges::find(to->values, value.name, &Protocol::PuzzleValue::name) == to->values.end()) {
					to->values.push_back(value);
				}
			}
		}
	}

	// One order for all that says the same.
	static void Sort(Protocol::PuzzleGroup& a_group)
	{
		std::ranges::sort(a_group.parts, {}, &Protocol::PuzzlePart::ref);
		for (auto& part : a_group.parts) {
			std::ranges::sort(part.scripts, {}, &Protocol::PuzzleScript::type);
			for (auto& script : part.scripts) {
				std::ranges::sort(script.values, {}, &Protocol::PuzzleValue::name);
			}
		}
	}

	static bool Keeps(const Protocol::PuzzleGroup& a_group)
	{
		return Protocol::PuzzleFits(a_group) && std::ranges::none_of(a_group.parts, [](const Protocol::PuzzlePart& a_part) { return FormIds::IsRuntime(a_part.ref); });
	}

	// The groups kept that share a thing with a_group, each once.
	[[nodiscard]] std::vector<std::uint64_t> Of(const Protocol::PuzzleGroup& a_group) const
	{
		std::vector<std::uint64_t> out;
		for (const auto& part : a_group.parts) {
			if (const auto it = groupOf.find(part.ref); it != groupOf.end() && std::ranges::find(out, it->second) == out.end()) {
				out.push_back(it->second);
			}
		}
		return out;
	}

	void Erase(std::uint64_t a_id)
	{
		std::erase_if(groupOf, [&](const auto& a_entry) { return a_entry.second == a_id; });
		groups.erase(a_id);
	}

	std::size_t                                      max;
	std::unordered_map<std::uint64_t, Kept>          groups;
	std::unordered_map<std::uint32_t, std::uint64_t> groupOf;  // by thing
	std::uint64_t                                    last = 0;
};
