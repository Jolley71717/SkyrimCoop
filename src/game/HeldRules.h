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

// Things that hold an item every world has its own of (docs/DESIGN.md, "Things that hold an item"), the rules, free of the game:
// tests/HeldTests.cpp. Which things those are is src/game/HeldScripts.h.
//
// A quest that gives one certain thing (a Dwemer cube, a reference of the plugin) gives it in every world. So nothing is handed
// from one world to another: the session says only whether the pedestal is full, and each game's own script fills or empties its
// own, with that world's cube out of or into that world's player's bag. So a world always has as many as the quest gave it, and
// whoever stands at a pedestal can empty it. (A thing the session has one of, a gem, is an altar's affair: AltarRules.h.)
//
// How a pedestal stands here is known from what its script took and gave. One nobody has touched is not known: told of
// nothing, a full one gives and an empty one does nothing, and either way it is empty after.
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
		// The thing's script took one of a_base (it is full now), or gave it (it is empty).
		void Moved(std::uint32_t a_ref, std::uint32_t a_base, std::uint32_t a_cell, bool a_took, Who a_who, Clock::time_point a_now)
		{
			const auto one = a_base != 0 ? At(a_ref) : nullptr;
			if (!one) {
				return;
			}
			one->base = a_base;
			one->cell = a_cell != 0 ? a_cell : one->cell;
			if (a_who == Who::kOurs) {
				if (!one->use) {
					one->use = Use{ .before = !a_took };  // it took one, so it was empty
				}
				one->use->last = a_now;
			}
			one->full = a_took;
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
				if (!in || one.full == use.before || one.cell == 0) {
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
			one->word = full;
			one->turn = a_word.turn;
			one->tries = 0;
			if (full) {
				one->base = a_word.things.front().base;
			}
			// A friend filled theirs, so it was empty in their world, and ours is full: something else moved one of the two (a quest's
			// scene). What we know is not to be gone by.
			const bool atOnce = one->said && a_now - *one->said < SAME_TIME;
			if (!a_ours && !a_all && !one->use && !atOnce && one->full == full) {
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
			if (!one.word || one.use || one.full == one.word || one.tries >= MOST_TRIES) {
				return std::nullopt;
			}
			return Run{ *one.word ? one.base : 0, *one.word ? 1u : 0u };
		}
		void Tried(std::uint32_t a_ref)
		{
			if (const auto it = things.find(a_ref); it != things.end()) {
				++it->second.tries;
			}
		}
		// A run is over. One told of nothing that gave nothing found it empty.
		void Ran(std::uint32_t a_ref, const Run& a_run)
		{
			if (const auto it = things.find(a_ref); it != things.end() && a_run.count == 0 && !it->second.use) {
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
				one.said.reset();
				one.turn = 0;
				one.tries = 0;
			}
		}
		void Clear() { things.clear(); }

		[[nodiscard]] std::size_t Size() const { return things.size(); }

		// For the save: a count, then each thing whose standing is known: ref, base, cell, full.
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
				put(*one.full ? 1 : 0);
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
					read[id] = One{ .full = full != 0, .base = thing, .cell = cell != 0 ? a_now(cell) : 0 };
				}
			}
			things = std::move(read);
			return true;
		}

	private:
		struct Use
		{
			bool              before = false;  // whether it was full
			Clock::time_point last{};
		};
		struct One
		{
			std::optional<bool>              full;  // here; none: not known
			std::uint32_t                    base = 0;
			std::uint32_t                    cell = 0;
			std::optional<Use>               use;   // our player's, not said yet
			std::optional<Clock::time_point> said;
			std::optional<bool>              word;  // the session's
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

	// What a run of ours, told of one or of nothing, answers a script that asks our player (docs/DESIGN.md, "Things that hold an
	// item"). The script's own call moves this world's cube where our player has it; only where they have none is it told of one.
	class Answers
	{
	public:
		Answers(Run a_run, std::uint32_t a_has) :
			run(a_run), real(a_has) {}

		enum class Do : std::uint8_t
		{
			kGame,  // the game's own call
			kSay,   // count: this many; take: left out, and passes for done
		};
		struct Answer
		{
			Do            does = Do::kGame;
			std::uint32_t count = 0;

			bool operator==(const Answer&) const = default;
		};

		// GetItemCount. a_same: of the held thing's base (or a list with it). a_one: of one certain reference, not of a kind.
		[[nodiscard]] Answer Count(bool a_same, bool a_one)
		{
			if (moved) {
				return {};  // it counts what is left, for the quest's line
			}
			if (a_one) {
				// which of the cubes: the truth, but where our player has none of any, the first asked for stands in
				return run.count != 0 && real == 0 && a_same ? Answer{ Do::kSay, 1 } : Answer{};
			}
			return { Do::kSay, a_same ? run.count : 0 };
		}
		// RemoveItem.
		[[nodiscard]] Answer Take(bool a_same)
		{
			if (moved || run.count == 0 || !a_same) {
				return { Do::kSay, 0 };  // nothing else of our player's
			}
			moved = true;
			return real != 0 ? Answer{ Do::kGame, 1 } : Answer{ Do::kSay, 1 };
		}
		// AddItem: this world's own comes back to its player.
		[[nodiscard]] Answer Give()
		{
			moved = true;
			return { Do::kGame, 1 };
		}
		[[nodiscard]] bool Moved() const { return moved; }

	private:
		Run           run;
		std::uint32_t real = 0;  // how many of it our player has as the run begins
		bool          moved = false;
	};
}
