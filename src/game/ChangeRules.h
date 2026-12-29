#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

// Changed targets (docs/DESIGN.md, "Changed targets"): the rules, free of the game. The game's side is src/game/Changes.cpp;
// tests/ChangeTests.cpp.
namespace ChangeRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// How long after an effect took hold a disable of its target is that effect's script's doing (it runs a few frames later,
	// more when the script machine is busy).
	inline constexpr auto TOUCH_LASTS = 5s;
	// How long our player's effect waits for its target to be ours.
	inline constexpr auto TAKE_WAIT = 3s;

	// A script's property that names a creature: its effect makes its target into one. A race is no sign: many scripts have one
	// only to leave that race out.
	[[nodiscard]] constexpr bool NamesCreature(std::string_view a_type)
	{
		constexpr std::string_view NAMES[] = { "actorbase", "leveledactor" };
		const auto                 same = [](std::string_view a_one, std::string_view a_lower) {
			if (a_one.size() != a_lower.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_one.size(); ++i) {
				const char c = a_one[i] >= 'A' && a_one[i] <= 'Z' ? static_cast<char>(a_one[i] + 32) : a_one[i];
				if (c != a_lower[i]) {
					return false;
				}
			}
			return true;
		};
		for (const auto name : NAMES) {
			if (same(a_type, name)) {
				return true;
			}
		}
		return false;
	}

	// Whether an effect's script wins its target over for the player: as it begins, and whatever else is so, it makes the target
	// itself a teammate of the player's (Bend Will's second word on a person, a mind control spider's scroll), who is that game's own.
	// One that does so only on a condition (Animal Allegiance's script, by a property) says nothing.
	[[nodiscard]] inline bool WinsOver(const PexRead::Script& a_script)
	{
		return std::ranges::any_of(a_script.functions, [](const PexRead::Function& a_function) {
			if (!PexRead::Same(a_function.name, "OnEffectStart") || a_function.params.empty()) {
				return false;
			}
			std::vector<std::string_view> targets{ a_function.params.front().name };
			const auto                    isTarget = [&](std::string_view a_name) { return std::ranges::any_of(targets, [&](std::string_view a_one) { return PexRead::Same(a_one, a_name); }); };
			for (const auto& one : a_function.code) {
				if (one.op == PexRead::kJump || one.op == PexRead::kJumpIf || one.op == PexRead::kJumpUnless || one.op == PexRead::kReturn) {
					return false;
				}
				if ((one.op == PexRead::kAssign || one.op == PexRead::kCast) && one.args.size() >= 2) {
					const bool is = isTarget(one.args[1]);
					std::erase_if(targets, [&](std::string_view a_one) { return PexRead::Same(a_one, one.args[0]); });
					if (is) {
						targets.push_back(one.args[0]);
					}
				}
				if (one.op == PexRead::kCallMethod && one.args.size() >= 4 && PexRead::Same(one.args[0], "SetPlayerTeammate") && isTarget(one.args[1])) {
					return one.truths.size() >= 4 && one.truths[3] == 1;
				}
			}
			return false;
		});
	}

	// Whether such an effect on an NPC here is ended by us: it holds for the player whose game runs the NPC. Taken over by another
	// game, or run by another as a save with the effect in it is loaded, ours would stay our player's ally there for good.
	[[nodiscard]] constexpr bool EndsWon(std::uint32_t a_runner, std::uint32_t a_ourId) { return a_runner != 0 && a_runner != a_ourId; }

	// Whether an NPC of ours that another game has changed is kept unseen here. It stays in our world all the while: never
	// disabled, so nothing of this is in a save, and a cell let go of takes no more with it than any other: a_attached, its cell's
	// being in the world, ends before the cell can go. a_disabled: our own game has it out of the world. a_ridden: our player sits
	// on it, and would sit on nothing.
	[[nodiscard]] constexpr bool Unseen(bool a_word, bool a_loaded, bool a_attached, bool a_disabled, bool a_ridden)
	{
		return a_word && a_loaded && a_attached && !a_disabled && !a_ridden;
	}

	// One of ours a script here took out of the world just after an effect that makes its target into something. It is held at
	// once, before the next look at what is loaded lets go of it, but the others are told only when a creature's script remembers
	// it: that comes some frames later, and without it the disable was a quest's. It is held on until it is drawn again. The times
	// are play's (scripts stand still in a menu that stops the game).
	// One a boss's own script takes away for a jump (BossRules.h) is told of as soon as it is gone, for a moment: it is held from the call on,
	// before it is gone. Away longer than a jump, it is let go of, so that another game has it: there it was never out of the world.
	class Taken
	{
	public:
		static constexpr auto REMEMBERED_BY = 10s;
		static constexpr auto DRAWN_BY = 10s;
		static constexpr auto GONE_BY = 3s;       // a jump begins
		static constexpr auto JUMP_LASTS = 30s;  // ... and ends (a few seconds, in the game's own scripts)

		enum class Do : std::uint8_t
		{
			kNothing,
			kSay,    // it is something else
			kEnd,    // it is itself again: say so, and hold it still
			kLeave,  // let go of it; nothing was said, or its end was
			kLost,   // let go of it, and its end is still to say
		};

		struct Now
		{
			bool ours = true;  // this game runs it, and it is there
			bool disabled = false;
			bool dead = false;
			bool remembered = false;
			bool drawn = false;
		};

		explicit Taken(Clock::duration a_since, bool a_jump = false) : jump(a_jump), since(a_since) {}

		[[nodiscard]] Do Look(const Now& a_now, Clock::duration a_at)
		{
			switch (state) {
			case State::kHeld:
				if (jump && a_now.ours && !a_now.dead) {
					if (a_now.disabled) {
						state = State::kSaid;
						return Do::kSay;
					}
					return a_at - since > GONE_BY ? Do::kLeave : Do::kNothing;
				}
				if (!a_now.ours || !a_now.disabled || a_now.dead) {
					return Do::kLeave;
				}
				if (a_now.remembered) {
					state = State::kSaid;
					return Do::kSay;
				}
				return a_at - since > REMEMBERED_BY ? Do::kLeave : Do::kNothing;
			case State::kSaid:
				if (!a_now.ours) {
					return Do::kLost;
				}
				if (a_now.disabled) {
					return jump && a_at - since > JUMP_LASTS ? Do::kLost : Do::kNothing;
				}
				state = State::kBack;
				since = a_at;
				return Do::kEnd;
			case State::kBack:
				return !a_now.ours || a_now.drawn || a_at - since > DRAWN_BY ? Do::kLeave : Do::kNothing;
			}
			return Do::kLeave;
		}

		[[nodiscard]] bool Said() const { return state == State::kSaid; }

	private:
		enum class State : std::uint8_t
		{
			kHeld,
			kSaid,
			kBack,
		};
		bool            jump = false;
		State           state = State::kHeld;
		Clock::duration since{};
	};
}
