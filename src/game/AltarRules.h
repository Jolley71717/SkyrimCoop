#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

// Altars that take armor or weapons (docs/DESIGN.md, "Altars that take armor or weapons"), the rules, free of the game:
// tests/AltarTests.cpp.
//
// A friend's use of an altar is made here by their stand-in, so the altar's own script runs here too, and it looks for the
// thing on this game's player. A gem or a key is lent for that while (UseRules::Loans). A mask or a sword never is: a script
// takes "one of this form", and could take the one our player wears or has tempered. So nothing is lent, and the run a friend's
// use began is answered instead: it is told what the friend held, and what it takes or gives back is the friend's, never ours.
namespace AltarRules
{
	using Protocol::LentItem;

	// What an altar has of one form in one use of it.
	struct Held
	{
		std::uint32_t base = 0;
		std::uint32_t count = 0;

		bool operator==(const Held&) const = default;
	};

	// The most uses remembered, over all altars and friends (past it the oldest is forgotten), and runs of one.
	inline constexpr std::size_t MAX_USES = 64;
	inline constexpr std::size_t MAX_STACKS = 16;

	enum class Take : std::uint8_t
	{
		kGame,    // none of ours to judge: the game's own call
		kAnswer,  // left out, and answered as if it were done
	};

	struct Count
	{
		Take          take = Take::kGame;
		std::uint32_t count = 0;

		bool operator==(const Count&) const = default;
	};

	// The uses friends made of altars here, and the runs of the altars' scripts each began. A run is one stack of the script
	// engine, told by who used the altar as its first function says it (the friend's stand-in), so our own player's use at the
	// same moment is another one. Two scripts on one altar are two runs of one use: what one takes, the other finds gone.
	class Uses
	{
	public:
		// A friend's stand-in uses an altar now. a_named: the armor, weapons and ammunition the altar's scripts name here; a_held:
		// what the friend's game says they held of anything. What is named and not said, they had none of.
		void Begin(std::uint32_t a_altar, std::uint32_t a_standIn, const std::vector<std::uint32_t>& a_named, const std::vector<LentItem>& a_held)
		{
			One use{ .altar = a_altar, .standIn = a_standIn };
			for (const auto base : a_named) {
				if (base != 0 && std::ranges::find(use.held, base, &Held::base) == use.held.end()) {
					const auto it = std::ranges::find(a_held, base, &LentItem::base);
					use.held.push_back({ base, it != a_held.end() ? it->count : 0u });
				}
			}
			if (use.held.empty()) {
				return;  // no altar of this kind: all of it is the game's
			}
			if (uses.size() >= MAX_USES) {
				uses.pop_front();
			}
			uses.push_back(std::move(use));
		}

		// A run asks for something the first time: its first function is a_altar's, used by a_user. True: it is a friend's, of their
		// newest use of that altar. One known already stays what it was: a script may write over who used it.
		bool Runs(std::uint32_t a_stack, std::uint32_t a_altar, std::uint32_t a_user)
		{
			if (Of(a_stack)) {
				return true;
			}
			const auto it = std::find_if(uses.rbegin(), uses.rend(), [&](const One& a_u) { return a_u.altar == a_altar && a_u.standIn == a_user; });
			if (it == uses.rend() || it->stacks.size() >= MAX_STACKS) {
				return false;
			}
			it->stacks.push_back(a_stack);
			return true;
		}

		// The run asks how many of a_base our player (or the stand-in) has.
		[[nodiscard]] Count Asked(std::uint32_t a_stack, std::uint32_t a_base)
		{
			const auto held = Find(a_stack, a_base);
			return held ? Count{ Take::kAnswer, held->count } : Count{};
		}

		// The run takes a_count of a_base from them: how many the friend gave.
		Count Taken(std::uint32_t a_stack, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto held = Find(a_stack, a_base);
			if (!held) {
				return {};
			}
			const auto n = (std::min)(held->count, a_count);
			held->count -= n;
			return { Take::kAnswer, n };
		}

		// The run hands a_count of a_base over: the friend has them back in their own game, and our player gets none.
		Count Given(std::uint32_t a_stack, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto held = Find(a_stack, a_base);
			if (!held) {
				return {};
			}
			const auto n = (std::min)(a_count, (std::numeric_limits<std::uint32_t>::max)() - held->count);
			held->count += n;
			return { Take::kAnswer, n };
		}

		[[nodiscard]] std::size_t Size() const { return uses.size(); }
		// A load, or the session's end: a stack's number says nothing after it.
		void Clear() { uses.clear(); }

	private:
		struct One
		{
			std::uint32_t              altar = 0;
			std::uint32_t              standIn = 0;
			std::vector<Held>          held;
			std::vector<std::uint32_t> stacks;
		};

		One* Of(std::uint32_t a_stack)
		{
			const auto it = std::ranges::find_if(uses, [&](const One& a_u) { return std::ranges::find(a_u.stacks, a_stack) != a_u.stacks.end(); });
			return it != uses.end() ? &*it : nullptr;
		}
		Held* Find(std::uint32_t a_stack, std::uint32_t a_base)
		{
			const auto use = Of(a_stack);
			if (!use) {
				return nullptr;
			}
			const auto it = std::ranges::find(use->held, a_base, &Held::base);
			return it != use->held.end() ? &*it : nullptr;
		}

		std::deque<One> uses;
	};

	// Whether the game's own call may take a thing from our player in a script's run. a_friends: a friend's stand-in began it, at
	// anything at all: a trap or a rack that takes what "the player" has would take ours. What is lent for the use (a gem, a key)
	// is the game's to take, and the loan's to settle; armor, weapons and ammunition are lent to nobody, so those are ours.
	[[nodiscard]] constexpr bool MayTakeOurs(bool a_friends, bool a_lendable) { return !a_friends || a_lendable; }

	// The most forms one altar's word names, and altars kept.
	inline constexpr std::size_t MAX_LAID = 8;
	inline constexpr std::size_t MAX_ALTARS = 1024;

	// What lies on each altar as this game's own scripts have it, and as the session has it: the word is what lies there after
	// the use, not the use, so a friend who joins later, or was elsewhere, gets it too. Where the two differ, the altar's own
	// script is run once more here by nobody, told of what is missing (it takes it) or of nothing (it gives it back).
	class Laid
	{
	public:
		using Things = std::vector<Held>;  // by form, none with a count of 0

		// This game's script took or gave back something at an altar, in whoever's run. An altar that gives what nobody saw laid
		// (it lay there in this save before) has none of it now.
		void Took(std::uint32_t a_altar, std::uint32_t a_base, std::uint32_t a_count) { Change(a_altar, a_base, a_count, true); }
		void Gave(std::uint32_t a_altar, std::uint32_t a_base, std::uint32_t a_count) { Change(a_altar, a_base, a_count, false); }

		// What lies there: said to the session after our own player's use that took or gave something, nothing left included.
		[[nodiscard]] Things Here(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			return it != altars.end() ? it->second.here : Things{};
		}

		// The session's word on an altar, the newest: ours too, as it comes back or is kept for a load.
		void Heard(std::uint32_t a_altar, Things a_laid)
		{
			std::erase_if(a_laid, [](const Held& a_h) { return a_h.base == 0 || a_h.count == 0; });
			if (a_laid.size() > MAX_LAID) {
				a_laid.resize(MAX_LAID);
			}
			std::ranges::sort(a_laid, {}, &Held::base);
			if (const auto altar = At(a_altar)) {
				altar->word = std::move(a_laid);
				altar->heard = true;
				altar->tries = 0;
			}
		}

		// What the altar's script is told is held, for a run that brings this game nearer to the word. None: they agree, there is
		// no word, or it was tried as often as it may be. What is too much goes first (told of nothing), then what is missing.
		[[nodiscard]] std::optional<Things> Owes(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			if (it == altars.end() || !it->second.heard || it->second.tries >= MOST_TRIES) {
				return std::nullopt;
			}
			const auto& [here, word, heard, tries] = it->second;
			if (std::ranges::any_of(here, [&](const Held& a_h) { return a_h.count > CountOf(word, a_h.base); })) {
				return Things{};
			}
			Things missing;
			for (const auto& one : word) {
				if (const auto has = CountOf(here, one.base); has < one.count) {
					missing.push_back({ one.base, one.count - has });
				}
			}
			return missing.empty() ? std::nullopt : std::optional{ std::move(missing) };
		}
		void Tried(std::uint32_t a_altar)
		{
			if (const auto it = altars.find(a_altar); it != altars.end()) {
				++it->second.tries;
			}
		}

		// The session's words go with it; what lies here stays this world's.
		void LeaveSession()
		{
			std::erase_if(altars, [](auto& a_a) {
				a_a.second.word.clear();
				a_a.second.heard = false;
				a_a.second.tries = 0;
				return a_a.second.here.empty();
			});
		}

		[[nodiscard]] std::size_t Size() const { return altars.size(); }
		void                      Clear() { altars.clear(); }

		// Runs for one word. Two may be needed where a mask lay there in this save before anybody looked: the first run gives it
		// back, the second lays it. One more for a word that both takes away and lays.
		static constexpr std::uint8_t MOST_TRIES = 3;

	private:
		struct Altar
		{
			Things       here;
			Things       word;
			bool         heard = false;
			std::uint8_t tries = 0;
		};

		[[nodiscard]] static std::uint32_t CountOf(const Things& a_in, std::uint32_t a_base)
		{
			const auto it = std::ranges::find(a_in, a_base, &Held::base);
			return it != a_in.end() ? it->count : 0;
		}
		Altar* At(std::uint32_t a_altar)
		{
			const auto it = altars.find(a_altar);
			if (it != altars.end()) {
				return &it->second;
			}
			return a_altar != 0 && altars.size() < MAX_ALTARS ? &altars[a_altar] : nullptr;
		}
		void Change(std::uint32_t a_altar, std::uint32_t a_base, std::uint32_t a_count, bool a_more)
		{
			const auto altar = a_base != 0 && a_count != 0 ? At(a_altar) : nullptr;
			if (!altar) {
				return;
			}
			auto&      here = altar->here;
			const auto it = std::ranges::lower_bound(here, a_base, {}, &Held::base);
			const bool lies = it != here.end() && it->base == a_base;
			if (!a_more) {
				if (lies && it->count > a_count) {
					it->count -= a_count;
				} else if (lies) {
					here.erase(it);
				}
			} else if (lies) {
				it->count += (std::min)(a_count, (std::numeric_limits<std::uint32_t>::max)() - it->count);
			} else if (here.size() < MAX_LAID) {
				here.insert(it, { a_base, a_count });
			}
		}

		std::unordered_map<std::uint32_t, Altar> altars;
	};
}
