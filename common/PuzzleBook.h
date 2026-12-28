#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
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
//
// As one of a group's things is used, the group waits: how it stands is no longer known, so it is neither told nor given out until a word
// on that very thing comes (a use whose scripts are at work too long, or whose place goes away first, is never said). So it does when
// one of them has moved on with no use at all (Moved): a gate's old word could shut the way for who joins. The next word on any other
// thing of that group is then of what it says, and the one that moved on is not of the group till it is said again.
class PuzzleBook
{
public:
	enum class Take
	{
		kNews,     // kept, and something of it new
		kSame,
		kRefused,  // no group, or one that names what no other game has
		kWaits,    // kept, and of its group another thing was used of which nothing has been said since
		kFull,     // the book holds its most, and none of it is its player's
		kTooBig,   // the group would grow past what one message holds: the word is not taken, what was kept stays
	};

	static constexpr std::uint32_t MOVED = 0xFFFFFFFF;  // in the place of who used a thing: nobody did, and it moved on

	// One player's fair share of the book: the groups they said last. A new one past it takes the place of the one they said longest ago.
	static constexpr std::size_t MAX_EACH = Protocol::MAX_PUZZLES / 4;
	static constexpr std::size_t MAX_EACH_BYTES = 512 * 1024;

	explicit PuzzleBook(std::size_t a_max = Protocol::MAX_PUZZLES, std::size_t a_each = MAX_EACH, std::size_t a_eachBytes = MAX_EACH_BYTES) :
		most(a_max),
		each(a_each),
		eachBytes(a_eachBytes)
	{}

	// The newest word on a_group's things: each replaces the one kept, in one group with all that were kept with any of them.
	// a_whole: that group as it stands now, when something of it is new. a_player: whose word it is, 0 for one with no share to keep
	// to (a world's own record, the host's). A thing used waits on for the word of who used it last (Unsay): a_player's ends the waits
	// for theirs.
	Take Add(const Protocol::PuzzleGroup& a_group, Protocol::PuzzleGroup& a_whole, std::uint32_t a_player = 0)
	{
		return Add(a_group, a_whole, a_player, [&](std::uint32_t a_who) { return a_who == a_player; });
	}
	// a_ends(who): whether it ends a wait for that player's word.
	template <class Ends>
	Take Add(const Protocol::PuzzleGroup& a_group, Protocol::PuzzleGroup& a_whole, std::uint32_t a_player, Ends a_ends)
	{
		if (!Keeps(a_group)) {
			return Take::kRefused;
		}
		const auto ids = Of(a_group);
		auto       merged = a_group;
		Waits      waits;
		for (const auto id : ids) {
			const auto& kept = groups.at(id);
			for (const auto& part : kept.group.parts) {
				const auto it = kept.waits.find(part.ref);
				const bool moved = it != kept.waits.end() && it->second == MOVED;
				if (it != kept.waits.end() && !moved) {
					waits.insert(*it);
				}
				if (!moved) {
					Join(merged, part);
				}
			}
		}
		Sort(merged);
		if (waits.empty() && ids.size() == 1 && merged == groups.at(ids.front()).group) {
			groups.at(ids.front()).order = ++last;
			return Take::kSame;
		}
		if (!Protocol::PuzzleFits(merged)) {
			return Take::kTooBig;
		}
		const auto bytes = Protocol::PuzzleBytes(merged);
		if (!MakeRoom(a_player, ids, bytes)) {
			return Take::kFull;
		}
		for (const auto& part : a_group.parts) {
			if (const auto it = waits.find(part.ref); it != waits.end() && a_ends(it->second)) {
				waits.erase(it);
			}
		}
		for (const auto id : ids) {
			Erase(id);
		}
		const auto id = ++last;
		for (const auto& part : merged.parts) {
			groupOf[part.ref] = id;
		}
		const bool waiting = !waits.empty();
		groups.emplace(id, KeptGroup{ merged, id, std::move(waits), a_player, bytes });
		a_whole = std::move(merged);
		return waiting ? Take::kWaits : Take::kNews;
	}

	// a_ref is used by a_who: its group waits for their word on it, whoever it waited for before.
	void Unsay(std::uint32_t a_ref, std::uint32_t a_who = 0)
	{
		if (const auto it = groupOf.find(a_ref); it != groupOf.end()) {
			groups.at(it->second).waits[a_ref] = a_who;
		}
	}

	// This thing stood as a_part says, which is what is kept of it, and has moved on with no use. False: something else is kept, or it was
	// used since.
	bool Moved(const Protocol::PuzzlePart& a_part)
	{
		if (!Stands(a_part)) {
			return false;
		}
		Unsay(a_part.ref, MOVED);
		return true;
	}

	// Whether what is kept of this very thing is all a_part says, and it was not used since. Another of its group may have been.
	[[nodiscard]] bool Stands(const Protocol::PuzzlePart& a_part) const
	{
		const auto it = groupOf.find(a_part.ref);
		const auto kept = it != groupOf.end() ? &groups.at(it->second) : nullptr;
		const auto part = kept && !kept->waits.contains(a_part.ref) ? kept->group.Find(a_part.ref) : nullptr;
		return part && PuzzleHas(*part, a_part);
	}

	// A group of the host's record: only one the session has no word on, of any of its things.
	Take Fill(const Protocol::PuzzleGroup& a_group)
	{
		if (!Keeps(a_group)) {
			return Take::kRefused;
		}
		Protocol::PuzzleGroup whole;
		return Of(a_group).empty() ? Add(a_group, whole) : Take::kSame;  // one that waits is the session's too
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

	// Every group a_which says, one that waits too: forgotten. Their things.
	template <class Which>
	std::vector<std::uint32_t> ForgetEach(Which a_which)
	{
		std::vector<std::uint64_t> ids;
		std::vector<std::uint32_t> gone;
		for (const auto& [id, kept] : groups) {
			if (a_which(kept.group)) {
				ids.push_back(id);
				for (const auto& part : kept.group.parts) {
					gone.push_back(part.ref);
				}
			}
		}
		for (const auto id : ids) {
			Erase(id);
		}
		return gone;
	}

	// The group a thing is in. None too while it waits.
	[[nodiscard]] const Protocol::PuzzleGroup* Find(std::uint32_t a_ref) const
	{
		const auto it = groupOf.find(a_ref);
		const auto kept = it != groupOf.end() ? &groups.at(it->second) : nullptr;
		return kept && kept->waits.empty() ? &kept->group : nullptr;
	}
	// What is kept of this very thing, in a group that waits too.
	[[nodiscard]] const Protocol::PuzzlePart* Kept(std::uint32_t a_ref) const
	{
		const auto it = groupOf.find(a_ref);
		return it != groupOf.end() ? groups.at(it->second).group.Find(a_ref) : nullptr;
	}
	// Whether a group has it, one that waits too.
	[[nodiscard]] bool Has(std::uint32_t a_ref) const { return groupOf.contains(a_ref); }

	// a_do with each that does not wait, where it is kept, in no order.
	template <class Do>
	void Each(Do a_do) const
	{
		for (const auto& [id, kept] : groups) {
			if (kept.waits.empty()) {
				a_do(kept.group);
			}
		}
	}

	// Every one that does not wait, the one said longest ago first.
	[[nodiscard]] std::vector<Protocol::PuzzleGroup> All() const
	{
		std::vector<const KeptGroup*> ordered;
		ordered.reserve(groups.size());
		for (const auto& [id, kept] : groups) {
			if (kept.waits.empty()) {
				ordered.push_back(&kept);
			}
		}
		std::ranges::sort(ordered, {}, &KeptGroup::order);
		std::vector<Protocol::PuzzleGroup> out;
		out.reserve(ordered.size());
		for (const auto* kept : ordered) {
			out.push_back(kept->group);
		}
		return out;
	}
	[[nodiscard]] std::size_t Size() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(groups, [](const auto& a_e) { return a_e.second.waits.empty(); }));
	}
	void                      Clear()
	{
		groups.clear();
		groupOf.clear();
	}

private:
	using Waits = std::map<std::uint32_t, std::uint32_t>;  // a thing used, and who used it last
	struct KeptGroup
	{
		Protocol::PuzzleGroup group;
		std::uint64_t         order = 0;
		Waits                 waits;       // nothing said of them since by who used them
		std::uint32_t         player = 0;  // whose word it was last
		std::size_t           bytes = 0;
	};

	// Room for a group of a_bytes in the place of a_ids: in a_player's share, and in the book. What a_player said longest ago goes
	// for it, and nobody else's.
	[[nodiscard]] bool MakeRoom(std::uint32_t a_player, const std::vector<std::uint64_t>& a_ids, std::size_t a_bytes)
	{
		const bool full = a_ids.empty() && groups.size() >= most;
		if (a_player == 0) {
			return !full;
		}
		std::vector<const KeptGroup*> theirs;
		std::size_t              bytes = a_bytes;
		for (const auto& [id, kept] : groups) {
			if (kept.player == a_player && std::ranges::find(a_ids, id) == a_ids.end()) {
				theirs.push_back(&kept);
				bytes += kept.bytes;
			}
		}
		if (a_bytes > eachBytes || each == 0 || (full && theirs.empty())) {
			return false;
		}
		std::ranges::sort(theirs, {}, &KeptGroup::order);
		std::vector<std::uint32_t> gone;  // by a thing of each: what they point to goes as they do
		for (std::size_t i = 0; i < theirs.size() && (theirs.size() - i + 1 > each || bytes > eachBytes || (full && i == 0)); ++i) {
			bytes -= theirs[i]->bytes;
			gone.push_back(theirs[i]->group.parts.front().ref);
		}
		for (const auto ref : gone) {
			Forget(ref);
		}
		return true;
	}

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

	std::size_t                                      most;
	std::size_t                                      each;
	std::size_t                                      eachBytes;
	std::unordered_map<std::uint64_t, KeptGroup>     groups;
	std::unordered_map<std::uint32_t, std::uint64_t> groupOf;  // by thing
	std::uint64_t                                    last = 0;
};

// What one player used lately: how a puzzle stands is taken from them only soon after a use of theirs of one of its things.
class PuzzleUses
{
public:
	using Clock = std::chrono::steady_clock;
	static constexpr auto        WINDOW = std::chrono::seconds{ 35 };  // a game gives a use up after 30 (PuzzleShare::GIVE_UP), and its word is on the way a moment
	static constexpr std::size_t MOST = 256;

	void Used(std::uint32_t a_ref, Clock::time_point a_now)
	{
		std::erase_if(uses, [&](const auto& a_e) { return a_now - a_e.second > WINDOW; });
		if (uses.size() < MOST || uses.contains(a_ref)) {
			uses[a_ref] = a_now;
		}
	}
	[[nodiscard]] bool Follows(const Protocol::PuzzleGroup& a_group, Clock::time_point a_now) const
	{
		return std::ranges::any_of(a_group.parts, [&](const Protocol::PuzzlePart& a_part) {
			const auto it = uses.find(a_part.ref);
			return it != uses.end() && a_now - it->second <= WINDOW;
		});
	}

private:
	std::unordered_map<std::uint32_t, Clock::time_point> uses;
};
