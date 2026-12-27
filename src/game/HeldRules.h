#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

// Things that hold an item (docs/DESIGN.md, "Things that hold an item"), the rules, free of the game: tests/HeldTests.cpp. Which
// things those are is src/game/HeldScripts.h.
//
// Nothing goes from one world to another. The session says only whether the thing is full; each game's own script fills or
// empties its own, with that world's item out of or into that world's player's bag. Where our player has none to lay, the script
// is told of one, and the thing is full all the same. What comes back out:
// - one certain thing (a reference of the plugin: a quest's Dwemer cube, which every world has its own of) comes to our player,
//   whoever laid it, so nobody is ever short of one the quest needs;
// - one of a kind (a gem) comes to our player if it was theirs, and to nobody here if a friend's was laid: that friend has it
//   back in their own game, at once or whenever they are next near it. So a bag and what of it lies in things are the same in
//   number, whatever anybody does, and anyone may empty a socket to lay another kind there, whoever laid the first.
//
// How a thing stands here is known from what its script took and gave. One nobody has touched is not known: told of nothing, a
// full one gives and an empty one does nothing, and either way it is empty after.
namespace HeldRules
{
	using Clock = std::chrono::steady_clock;

	// A use is over this long after the last thing its script took or gave: a door's pedestal takes the cube and hands it straight
	// back, and that is no news.
	inline constexpr auto SETTLE = std::chrono::seconds(4);
	// Two players fill (or empty) their own at the same time: a friend's word that says what ours did this long ago is the same news.
	inline constexpr auto         SAME_TIME = std::chrono::seconds(30);
	inline constexpr std::uint8_t MOST_TRIES = 4;
	inline constexpr std::size_t  MAX_THINGS = Protocol::MAX_ALTARS;

	enum class Who : std::uint8_t
	{
		kOurs,    // our player's use
		kNobody,  // our own run, for the session's word
	};

	// What the next run of the thing's script is told is held: one of a_base, or nothing (it gives back what it has).
	struct Run
	{
		std::uint32_t base = 0;
		std::uint32_t count = 0;

		bool operator==(const Run&) const = default;
	};

	class Each
	{
	public:
		// The thing's script took one of a_base (it is full now), or gave it (it is empty). a_own: it came out of our player's bag. For
		// certain things a_base is one and the same whichever of them it was: any fills the thing for all.
		void Moved(std::uint32_t a_ref, std::uint32_t a_base, std::uint32_t a_cell, bool a_took, bool a_own, Who a_who, Clock::time_point a_now)
		{
			const auto one = a_base != 0 ? At(a_ref) : nullptr;
			if (!one) {
				return;
			}
			one->cell = a_cell != 0 ? a_cell : one->cell;
			if (a_who == Who::kOurs) {
				if (!one->use) {
					one->use = Use{ .before = !a_took, .base = a_base };  // it took one, so it was empty
				}
				one->use->last = a_now;
			}
			one->base = a_base;
			one->full = a_took;
			one->own = a_took && a_own;
		}

		// Whether what the thing gives here is our player's to have. a_certain: it holds certain things, not some of a kind.
		[[nodiscard]] bool GivesUs(std::uint32_t a_ref, bool a_certain) const
		{
			const auto it = things.find(a_ref);
			return a_certain || it == things.end() || it->second.full != true || it->second.own;
		}

		// Who the session says laid what lies there; 0: nobody, or not known.
		[[nodiscard]] std::uint32_t LaidBy(std::uint32_t a_ref) const
		{
			const auto it = things.find(a_ref);
			return it != things.end() && it->second.word == true ? it->second.by : 0;
		}

		// Our player's uses that are over and changed something, as the session is to hear them.
		[[nodiscard]] std::vector<Protocol::Altar> Say(Clock::time_point a_now)
		{
			std::vector<Protocol::Altar> out;
			for (auto& [ref, one] : things) {
				if (!one.use || a_now - one.use->last < SETTLE) {
					continue;
				}
				const auto use = *std::exchange(one.use, std::nullopt);
				if (!in || (one.full == use.before && (!use.before || one.base == use.base)) || one.cell == 0) {
					continue;
				}
				one.said = a_now;
				out.push_back(Word(ref, one));
			}
			std::ranges::sort(out, {}, &Protocol::Altar::ref);
			return out;
		}

		// How the things of the host's world stand, for the session to have where it knows nothing.
		[[nodiscard]] std::vector<Protocol::Altar> Record() const
		{
			std::vector<Protocol::Altar> out;
			for (const auto& [ref, one] : things) {
				if (one.full && !one.word && !one.use && one.cell != 0) {
					out.push_back(Word(ref, one));
				}
			}
			std::ranges::sort(out, {}, &Protocol::Altar::ref);
			return out;
		}

		// The session's word. a_ours: our own came back. a_all: it is of the answer to a join or a load.
		void Heard(const Protocol::Altar& a_word, bool a_ours, bool a_all, Clock::time_point a_now)
		{
			const auto one = a_word.each ? At(a_word.ref) : nullptr;
			if (!one || (!a_all && one->word && a_word.turn <= one->turn)) {
				return;
			}
			const bool full = !a_word.things.empty();
			const auto base = full ? a_word.things.front().base : 0;
			const bool known = one->word == full && one->wordBase == base;
			one->word = full;
			one->turn = a_word.turn;
			one->tries = 0;
			one->wordBase = base;
			one->by = full ? a_word.playerId : 0;
			// It was filled for all, and a friend filled theirs again: something else had emptied it there (a quest's scene), and here
			// too, maybe. What we know is not to be gone by.
			const bool atOnce = one->said && a_now - *one->said < SAME_TIME;
			if (known && !a_ours && !a_all && !one->use && !atOnce && one->full == full) {
				one->full.reset();
			}
		}

		// The run that brings the thing to the word, none when it stands so, our player is at it, or it was tried often enough.
		[[nodiscard]] std::optional<Run> Owes(std::uint32_t a_ref) const
		{
			const auto it = things.find(a_ref);
			if (it == things.end()) {
				return std::nullopt;
			}
			const auto& one = it->second;
			const bool other = one.word == true && one.full == true && one.base != one.wordBase;  // another gem: out with it first
			if (!one.word || one.use || (one.full == one.word && !other) || one.tries >= MOST_TRIES) {
				return std::nullopt;
			}
			return *one.word && !other ? Run{ one.wordBase, 1 } : Run{};
		}
		void Tried(std::uint32_t a_ref)
		{
			if (const auto it = things.find(a_ref); it != things.end()) {
				++it->second.tries;
			}
		}
		// A run is over. One told of nothing that moved nothing found it empty.
		void Ran(std::uint32_t a_ref, const Run& a_run, bool a_moved)
		{
			if (const auto it = things.find(a_ref); it != things.end() && a_run.count == 0 && !a_moved && !it->second.use) {
				it->second.full = false;
			}
		}
		[[nodiscard]] std::vector<std::uint32_t> Open() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, one] : things) {
				if (Owes(ref)) {
					out.push_back(ref);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		[[nodiscard]] bool                Knows(std::uint32_t a_ref) const { return things.contains(a_ref); }
		[[nodiscard]] std::optional<bool> Full(std::uint32_t a_ref) const
		{
			const auto it = things.find(a_ref);
			return it != things.end() ? it->second.full : std::nullopt;
		}
		[[nodiscard]] std::optional<bool> WordOf(std::uint32_t a_ref) const
		{
			const auto it = things.find(a_ref);
			return it != things.end() ? it->second.word : std::nullopt;
		}

		// Into a session, or out of it: the words were the last one's. How the things stand here stays this world's.
		void Session(bool a_in)
		{
			in = a_in;
			for (auto& [ref, one] : things) {
				one.word.reset();
				one.wordBase = 0;
				one.by = 0;
				one.said.reset();
				one.turn = 0;
				one.tries = 0;
			}
		}
		void Clear() { things.clear(); }

		[[nodiscard]] std::size_t Size() const { return things.size(); }

		// For the save: a count, then each thing whose standing is known: ref, base, cell, 0 empty, 1 full, 2 full of our player's.
		static constexpr std::size_t MAX_BYTES = 4 + MAX_THINGS * 16;
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint32_t> known;
			for (const auto& [ref, one] : things) {
				if (one.full) {
					known.push_back(ref);
				}
			}
			std::ranges::sort(known);
			std::vector<std::uint8_t> out;
			const auto                put = [&](std::uint32_t a_n) {
                for (int i = 0; i < 4; ++i) {
                    out.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
                }
			};
			put(static_cast<std::uint32_t>(known.size()));
			for (const auto ref : known) {
				const auto& one = things.at(ref);
				put(ref);
				put(one.base);
				put(one.cell);
				put(!*one.full ? 0 : one.own ? 2 : 1);
			}
			return out;
		}
		// a_now: a saved form's number in this load order, 0 for one it lacks. False: no such record, and nothing is changed.
		template <class Now>
		bool Load(const std::vector<std::uint8_t>& a_bytes, Now&& a_now)
		{
			std::size_t at = 0;
			const auto  get = [&] {
				std::uint32_t n = 0;
				for (int i = 0; i < 4; ++i) {
					n |= static_cast<std::uint32_t>(a_bytes[at++]) << (8 * i);
				}
				return n;
			};
			if (a_bytes.size() < 4) {
				return false;
			}
			const auto count = get();
			if (count > MAX_THINGS || a_bytes.size() != 4 + static_cast<std::size_t>(count) * 16) {
				return false;
			}
			std::unordered_map<std::uint32_t, One> read;
			for (std::uint32_t i = 0; i < count; ++i) {
				const auto ref = get();
				const auto base = get();
				const auto cell = get();
				const auto full = get();
				const auto id = ref != 0 ? a_now(ref) : 0;
				const auto thing = base != 0 ? a_now(base) : 0;
				if (id != 0 && thing != 0) {
					read[id] = One{ .full = full != 0, .own = full == 2, .base = thing, .cell = cell != 0 ? a_now(cell) : 0 };
				}
			}
			things = std::move(read);
			return true;
		}

	private:
		struct Use
		{
			bool              before = false;  // whether it was full
			std::uint32_t     base = 0;        // ... of what
			Clock::time_point last{};
		};
		struct One
		{
			std::optional<bool>              full;  // here; none: not known
			bool                             own = false;  // ... with what our player had
			std::uint32_t                    base = 0;     // what lies there, or did last
			std::uint32_t                    cell = 0;
			std::optional<Use>               use;   // our player's, not said yet
			std::optional<Clock::time_point> said;
			std::optional<bool>              word;  // the session's: full or not, of what, and who said so
			std::uint32_t                    wordBase = 0;
			std::uint32_t                    by = 0;
			std::uint32_t                    turn = 0;
			std::uint8_t                     tries = 0;
		};

		[[nodiscard]] static Protocol::Altar Word(std::uint32_t a_ref, const One& a_one)
		{
			Protocol::Altar out{ .ref = a_ref, .cell = a_one.cell, .each = true };
			if (*a_one.full) {
				out.things.push_back({ a_one.base, 1 });
			}
			return out;
		}
		One* At(std::uint32_t a_ref)
		{
			if (const auto it = things.find(a_ref); it != things.end()) {
				return &it->second;
			}
			return a_ref != 0 && things.size() < MAX_THINGS ? &things[a_ref] : nullptr;
		}

		std::unordered_map<std::uint32_t, One> things;
		bool                                   in = false;
	};

	// What a run that is not our player's use answers a script that asks our player: our own run, told of one or of nothing, and a
	// friend's (told of nothing: the session's word brings the rest). The script's own call moves what our player has; only where
	// they have none is it told of one.
	class Answers
	{
	public:
		explicit Answers(Run a_run) :
			run(a_run) {}

		enum class Do : std::uint8_t
		{
			kGame,  // the game's own call
			kSay,   // count: this many; take, give: left out, and passes for done
		};
		struct Answer
		{
			Do            does = Do::kGame;
			std::uint32_t count = 0;

			bool operator==(const Answer&) const = default;
		};

		// GetItemCount. a_same: of what the thing holds (or a list with it). a_one: of one certain reference, not of a kind. a_has:
		// how many of the kind our player has.
		[[nodiscard]] Answer Count(bool a_same, bool a_one, std::uint32_t a_has) const
		{
			if (moved) {
				return {};  // it counts what is left, for the quest's line
			}
			if (a_one) {
				// which of the cubes: the truth, but where our player has none of any, the first asked for stands in
				return run.count != 0 && a_has == 0 && a_same ? Answer{ Do::kSay, 1 } : Answer{};
			}
			return { Do::kSay, a_same ? run.count : 0 };
		}
		// RemoveItem. One told of nothing may find its thing by asking for the very reference: that is laid then, truly, and comes back.
		[[nodiscard]] Answer Take(bool a_same, std::uint32_t a_has)
		{
			if (moved || !a_same || (run.count == 0 && a_has == 0)) {
				return { Do::kSay, 0 };  // nothing else of our player's
			}
			moved = true;
			return a_has != 0 ? Answer{ Do::kGame, 1 } : Answer{ Do::kSay, 1 };
		}
		// AddItem. a_ours: Each::GivesUs.
		[[nodiscard]] Answer Give(bool a_same, bool a_ours)
		{
			if (!a_same) {
				return { Do::kSay, 0 };
			}
			moved = true;
			return a_ours ? Answer{ Do::kGame, 1 } : Answer{ Do::kSay, 1 };
		}
		[[nodiscard]] bool Moved() const { return moved; }

	private:
		Run  run;
		bool moved = false;
	};
}
