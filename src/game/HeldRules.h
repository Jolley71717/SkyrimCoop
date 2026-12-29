#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
	// A script in the middle of a use (Place::busy) is waited for, a choice box or a slow game included, but no longer than this.
	inline constexpr auto         MOST_BUSY = std::chrono::seconds(60);
	inline constexpr std::uint8_t MOST_TRIES = 4;
	inline constexpr std::size_t  MAX_THINGS = Protocol::MAX_HELD_THINGS;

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
			one->theirs = false;
			one->laying = false;
			one->told = one->told && !a_took;
		}

		// A run of ours for a friend's use took nothing of our player's, but its script was told that it did (a_out), or has since been
		// told that it gave it back. A save between the two has the script in it and not our run: what it gives once loaded is not given.
		void Told(std::uint32_t a_ref, std::uint32_t a_base, std::uint32_t a_cell, bool a_out)
		{
			const auto one = a_base != 0 ? At(a_ref) : nullptr;
			if (!one) {
				return;
			}
			one->told = a_out;
			one->base = one->base != 0 ? one->base : a_base;
			one->cell = one->cell != 0 ? one->cell : a_cell;
			if (!a_out && !one->full && !one->word && !one->use && !one->theirs && !one->laying) {
				things.erase(a_ref);  // nothing else is known of it
			}
		}
		// Whether what its script gives now is that, once.
		[[nodiscard]] bool GivesTold(std::uint32_t a_ref)
		{
			const auto it = things.find(a_ref);
			return it != things.end() && std::exchange(it->second.told, false);
		}

		// How the thing truly stands, by the state its script is in (HeldScripts::StandsOf), at rest: no use and no run of ours is under
		// way. A quest's scene may have filled or emptied it with no item moved. It did so in every world, and later than the session's
		// word: that says no more how it is to stand, until somebody says it anew (the host, by Say).
		void Found(std::uint32_t a_ref, std::uint32_t a_base, bool a_full)
		{
			const auto it = things.find(a_ref);
			if (it == things.end() || it->second.use || it->second.full == a_full) {
				return;
			}
			auto&      one = it->second;
			const bool known = one.full.has_value();
			if (a_full && (known || one.base == 0)) {  // the scene's, or there from the start: whoever takes it has it
				one.base = a_base;
				one.own = true;
			}
			one.own = one.own && a_full;
			one.theirs = false;
			one.full = a_full;
			one.laying = false;
			if (known && one.word && *one.word != a_full) {
				one.word.reset();
				one.self = true;
			}
		}
		// A run of ours that is to fill it is under way.
		void Began(std::uint32_t a_ref, const Run& a_run)
		{
			if (const auto it = things.find(a_ref); it != things.end() && a_run.count != 0) {
				it->second.laying = true;
				it->second.base = it->second.full ? it->second.base : a_run.base;
			}
		}

		// Whether what the thing gives here is our player's to have. a_certain: it holds certain things, not some of a kind.
		[[nodiscard]] bool GivesUs(std::uint32_t a_ref, bool a_certain) const
		{
			const auto it = things.find(a_ref);
			return a_certain || it == things.end() || (it->second.full == true ? it->second.own : !it->second.theirs);
		}

		// Who the session says laid what lies there; 0: nobody, or not known.
		[[nodiscard]] std::uint32_t LaidBy(std::uint32_t a_ref) const
		{
			const auto it = things.find(a_ref);
			return it != things.end() && it->second.word == true ? it->second.by : 0;
		}

		// Our player's uses that are over and changed something, as the session is to hear them. a_host: and what a scene did.
		// a_busy: those whose script is in the middle of it.
		[[nodiscard]] std::vector<Protocol::Altar> Say(Clock::time_point a_now, bool a_host = false, std::span<const std::uint32_t> a_busy = {})
		{
			std::vector<Protocol::Altar> out;
			for (auto& [ref, one] : things) {
				if (std::exchange(one.self, false) && a_host && in && !one.use && one.full && one.cell != 0 && (!*one.full || one.base != 0)) {
					out.push_back(Word(ref, one));
					continue;
				}
				if (!one.use || a_now - one.use->last < SETTLE || (a_now - one.use->last < MOST_BUSY && std::ranges::find(a_busy, ref) != a_busy.end())) {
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

		// Those our player's use of is not over, as far as is known.
		[[nodiscard]] std::vector<std::uint32_t> InUse() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, one] : things) {
				if (one.use) {
					out.push_back(ref);
				}
			}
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
			one->self = false;
			one->wordBase = base;
			one->by = full ? a_word.playerId : 0;
			// It was filled for all, and a friend filled theirs again: something else had emptied it there (a quest's scene), and here
			// too, maybe. What we know is not to be gone by.
			const bool atOnce = one->said && a_now - *one->said < SAME_TIME;
			if (known && !a_ours && !a_all && !one->use && !atOnce && one->full == full) {
				one->theirs = full && !one->own;  // if it lies there still, it is no more our player's than it was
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
			const bool other = one.word == true && one.full == true && one.base != 0 && one.base != one.wordBase;  // another gem: out with it first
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
			const auto it = things.find(a_ref);
			if (it == things.end()) {
				return;
			}
			it->second.laying = false;
			if (a_run.count == 0 && !a_moved && !it->second.use) {
				it->second.full = false;
				it->second.theirs = false;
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
				one.self = false;
				one.turn = 0;
				one.tries = 0;
			}
		}
		void Clear() { things.clear(); }

		[[nodiscard]] std::size_t Size() const { return things.size(); }
		[[nodiscard]] std::vector<std::uint32_t> All() const
		{
			std::vector<std::uint32_t> out;
			out.reserve(things.size());
			for (const auto& [ref, one] : things) {
				out.push_back(ref);
			}
			std::ranges::sort(out);
			return out;
		}

		// For the save: a count, then each thing whose standing is known: ref, base, cell, 0 empty, 1 full, 2 full of our player's. 3: not
		// known, and a run of ours is about to fill it. The save has that run in it, and it goes on once loaded: what it lays with
		// nothing out of our player's bag is a friend's still. 4: not known, and a friend's if it is full; 5: that and 3;
		// 6: 3, and our player's own if it is full still. 7: not known, and its script was told it took one it never had (Told).
		static constexpr std::size_t MAX_BYTES = 4 + MAX_THINGS * 16;
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint32_t> known;
			for (const auto& [ref, one] : things) {
				if (one.full || one.laying || one.theirs || one.told) {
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
				put(one.told ? 7 : !one.full ? (one.theirs ? (one.laying ? 5 : 4) : one.own ? 6 : 3) : !*one.full ? 0 : one.own ? 2 : 1);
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
				if (id != 0 && thing != 0 && full <= 7) {  // a standing this build does not know is not known here
					read[id] = One{ .full = full >= 3 ? std::nullopt : std::optional{ full != 0 }, .own = full == 2 || full == 6, .theirs = full == 4 || full == 5, .laying = full == 3 || full == 5 || full == 6, .told = full == 7, .base = thing, .cell = cell != 0 ? a_now(cell) : 0 };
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
			bool                             theirs = false;  // not known, and what lay there last was a friend's: it is still, if it lies there
			bool                             laying = false;  // a run of ours is about to fill it
			bool                             told = false;    // its script was told it took one, and has not given it back (Told)
			bool                             self = false;    // it changed with no use, against the session's word: the host says so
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

	// Whether a use of our player's left the thing other than it was, or its script handed the item straight back (a pedestal that keeps
	// the cube only while it opens a door). In the first case each world's own script does what follows, once that world's own thing is
	// brought to the word. In the second there is no word, and what the use did near it is said as any mechanism's is.
	// Told by the script's own run, by its stack's number: one that both takes and gives hands back.
	class Kept
	{
	public:
		static constexpr auto FORGET = std::chrono::minutes(2);

		void Moved(std::uint32_t a_ref, std::uint32_t a_stack, bool a_took, Clock::time_point a_now)
		{
			std::erase_if(runs, [&](const Moves& a_r) { return a_now - a_r.last > FORGET; });
			auto it = std::ranges::find_if(runs, [&](const Moves& a_r) { return a_r.ref == a_ref && a_r.stack == a_stack; });
			if (it == runs.end()) {
				it = runs.insert(runs.end(), { .ref = a_ref, .stack = a_stack });
			}
			(a_took ? it->took : it->gave) = true;
			it->last = a_now;
		}
		// Of the use begun at a_at. None: not known yet. a_busy: its script is in the middle of it.
		[[nodiscard]] std::optional<bool> Of(std::uint32_t a_ref, Clock::time_point a_at, Clock::time_point a_now, bool a_busy = false) const
		{
			if (a_busy && a_now - a_at < MOST_BUSY) {
				return std::nullopt;
			}
			bool back = false;
			bool young = false;
			bool kept = false;
			for (const auto& run : runs) {
				if (run.ref != a_ref || run.last < a_at) {
					continue;
				}
				back = back || (run.took && run.gave);
				if (run.took != run.gave) {
					(a_now - run.last < SETTLE ? young : kept) = true;
				}
			}
			if (kept) {
				return true;
			}
			if (young) {
				return std::nullopt;
			}
			return back || a_now - a_at >= SETTLE ? std::optional{ false } : std::nullopt;
		}
		void Clear() { runs.clear(); }

	private:
		struct Moves
		{
			std::uint32_t     ref = 0;
			std::uint32_t     stack = 0;
			bool              took = false;
			bool              gave = false;
			Clock::time_point last{};
		};
		std::vector<Moves> runs;
	};

	// What our own run, told of one or of nothing, answers a script that asks our player. (A friend's use runs none here: the session's
	// word brings what it did.) The script's own call moves what our player has; only where
	// they have none is it told of one.
	class Answers
	{
	public:
		// a_told: for a friend's use that kept nothing. Its script is told it took one and gave it back, and our player's bag is never touched.
		explicit Answers(Run a_run, bool a_told = false) :
			run(a_run), told(a_told) {}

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
			lent = a_has == 0;
			return a_has != 0 && !told ? Answer{ Do::kGame, 1 } : Answer{ Do::kSay, 1 };
		}
		// AddItem. a_ours: Each::GivesUs. What this very run only was told of is not handed back in truth: a door's pedestal, used by a
		// friend, would give our player a cube they never had.
		[[nodiscard]] Answer Give(bool a_same, bool a_ours)
		{
			if (!a_same) {
				return { Do::kSay, 0 };
			}
			moved = true;
			return a_ours && !std::exchange(lent, false) && !told ? Answer{ Do::kGame, 1 } : Answer{ Do::kSay, 1 };
		}
		[[nodiscard]] bool Moved() const { return moved; }
		[[nodiscard]] bool Told() const { return told; }

	private:
		Run  run;
		bool told = false;
		bool moved = false;
		bool lent = false;  // it took one our player has not
	};

	// Whether a friend's use handed the item straight back, by what their game says of it: the thing itself moved. Of one that was refused
	// it says at most what happened to move near it.
	[[nodiscard]] inline bool HandedBack(const Protocol::UseEffects& a_said)
	{
		return a_said.mechanism != 0 && std::ranges::any_of(a_said.effects, [&](const Protocol::UseEffect& a_e) { return a_e.ref == a_said.mechanism && a_e.what == Protocol::UseEffect::kAnim; });
	}

	// How long our own runs leave a thing alone after a use or a run at it. Most scripts don't say when they are done, so the time is long.
	// One whose state says that it rests (Place::full) may have a friend's use sooner (Passes): the seal of a door drew open at once, and the
	// door let nobody through for as long as our player had pressed its pedestal just before, without a cube.
	class Quiet
	{
	public:
		// a_soon: from when on a thing at rest by its state may have a run for a friend's use.
		void Hush(std::uint32_t a_ref, Clock::time_point a_until, Clock::time_point a_soon)
		{
			auto& one = all[a_ref];
			one.until = (std::max)(one.until, a_until);
			one.soon = (std::max)(one.soon, a_soon);
		}
		[[nodiscard]] bool Has(std::uint32_t a_ref) const { return all.contains(a_ref); }
		[[nodiscard]] bool Over(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = all.find(a_ref);
			return it == all.end() || it->second.until <= a_now;
		}
		// Whether its state is worth asking now.
		[[nodiscard]] bool Soon(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = all.find(a_ref);
			return it == all.end() || it->second.soon <= a_now;
		}
		// ... and it was: whether the run may begin. a_rests: by its state; none: its script has no such states.
		[[nodiscard]] bool May(std::uint32_t a_ref, bool a_rests, Clock::time_point a_now) const { return Over(a_ref, a_now) || (a_rests && Soon(a_ref, a_now)); }
		void Look(Clock::time_point a_now)
		{
			std::erase_if(all, [&](const auto& a_one) { return a_one.second.until <= a_now; });
		}
		void Clear() { all.clear(); }

	private:
		struct One
		{
			Clock::time_point until{};
			Clock::time_point soon{};
		};
		std::unordered_map<std::uint32_t, One> all;
	};

	// Friends' uses that handed the item straight back (Kept): there is no word on such a thing, and what the use did near it is more than
	// can be seen from outside (a sealed door's script lets nobody through until it was told itself). So the thing's own script is run here
	// once for each, told of an item (Answers), as the friend's was.
	class Passes
	{
	public:
		static constexpr std::size_t  MOST_WAITING = 4;  // of one thing
		static constexpr std::size_t  MOST_SEEN = 64;
		static constexpr std::uint8_t MOST_RUNS = 2;

		// A use's effects come in several messages. Whether this is the first news of it, and the run is due.
		bool Heard(std::uint32_t a_ref, std::uint32_t a_player, std::uint32_t a_seq)
		{
			const std::pair use{ a_player, a_seq };
			if (a_ref == 0 || std::ranges::find(seen, use) != seen.end()) {
				return false;
			}
			if (seen.size() >= MOST_SEEN) {
				seen.erase(seen.begin());
			}
			seen.push_back(use);
			if (static_cast<std::size_t>(std::ranges::count(due, a_ref)) >= MOST_WAITING) {
				return false;
			}
			due.push_back(a_ref);
			return true;
		}

		enum class Late : std::uint8_t
		{
			kWait,
			kMade,  // a run played it
			kPlay,  // no run did: it is played on the thing, and that is all that can be done
		};
		// A use from before our player came: all that is kept of it is the last animation played on the thing. A script that goes back and
		// forth may need two runs to end there. a_played: the last one the thing played here, and when; a_rests: no use and no run of ours
		// is under way at it.
		Late Word(std::uint32_t a_ref, std::string_view a_event, std::optional<std::pair<std::string_view, Clock::time_point>> a_played, bool a_rests, Clock::time_point a_now)
		{
			auto& one = late[a_ref];
			if (one.event != a_event) {
				one = { .event = std::string{ a_event }, .since = a_now };
			}
			if (one.runs != 0 && a_played && a_played->second >= one.since && a_played->first == a_event) {
				late.erase(a_ref);
				return Late::kMade;
			}
			if (!a_rests || std::ranges::find(due, a_ref) != due.end()) {
				return Late::kWait;
			}
			if (one.runs < MOST_RUNS) {
				++one.runs;
				due.push_back(a_ref);
				return Late::kWait;
			}
			late.erase(a_ref);
			return Late::kPlay;
		}

		// The things a run is due at now, each once: of two uses of one the second waits until the first run is over.
		template <class Rests>
		[[nodiscard]] std::vector<std::uint32_t> Take(Rests&& a_rests)
		{
			std::vector<std::uint32_t> out;
			std::erase_if(due, [&](std::uint32_t a_ref) {
				if (std::ranges::find(out, a_ref) != out.end() || !a_rests(a_ref)) {
					return false;
				}
				out.push_back(a_ref);
				return true;
			});
			return out;
		}
		// One whose script was in the middle of something: later.
		void               Again(std::uint32_t a_ref) { due.push_back(a_ref); }
		[[nodiscard]] bool Any() const { return !due.empty() || !late.empty(); }
		void               Clear()
		{
			seen.clear();
			due.clear();
			late.clear();
		}

	private:
		struct Waits
		{
			std::string       event;
			Clock::time_point since{};
			std::uint8_t      runs = 0;
		};
		std::vector<std::pair<std::uint32_t, std::uint32_t>> seen;
		std::vector<std::uint32_t>                           due;
		std::unordered_map<std::uint32_t, Waits>             late;
	};
}
