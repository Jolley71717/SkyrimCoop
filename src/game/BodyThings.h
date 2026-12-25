#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// What a dead body holds, told in a way that outlives the reference: our copy of a friend's horse, summon or made NPC is a new
// reference each time it is placed again (NpcSync), and the engine rolls its lists for it anew (+23C380, ID 16129; SE +1E9D90,
// ID 15889, from +22B060) and its death things as it is killed (+672B90, ID 37198; SE +5CFAC0, ID 36218). So the first body's
// things are read, and each later copy is made to hold exactly those (LootRules::SpawnBook says when, LootSync does it).
// Kept free of the game so it can be tested (tests/BodyThingsTests.cpp).
namespace BodyThings
{
	// One effect of an enchantment made as the game ran, which has no form a later copy could name for sure.
	struct Effect
	{
		std::uint32_t id = 0;
		float         magnitude = 0.0f;
		std::uint32_t area = 0;
		std::uint32_t duration = 0;

		bool operator==(const Effect&) const = default;
	};

	// What makes a stack another one than the plain item: all of it but how many there are, and whether it is worn.
	struct Kind
	{
		std::uint32_t       base = 0;
		float               health = 0.0f;  // tempered (0: not)
		std::uint32_t       enchantment = 0;  // of a plugin's; one made as the game ran: 0, and its effects
		std::vector<Effect> effects;
		std::uint16_t       enchantmentMax = 0;
		float               charge = -1.0f;  // (below 0: full)
		std::uint32_t       poison = 0;
		std::uint32_t       poisonCount = 0;
		std::uint32_t       owner = 0;  // stolen from
		std::uint8_t        soul = 0;
		std::string         name;  // a player's

		bool operator==(const Kind&) const = default;
		[[nodiscard]] bool Plain() const { return *this == Kind{ .base = base }; }
	};

	struct Stack
	{
		Kind          kind;
		std::uint32_t count = 0;
		bool          worn = false;
		bool          quest = false;  // a quest holds it by an alias: that mark can't be made on another, the thing itself can

		bool operator==(const Stack&) const = default;
	};

	using Things = std::vector<Stack>;

	// One more stack to a list, in with the same ones.
	inline void Add(Things& a_things, const Stack& a_stack)
	{
		if (a_stack.count == 0) {
			return;
		}
		const auto it = std::ranges::find_if(a_things, [&](const Stack& a_one) { return a_one.quest == a_stack.quest && a_one.kind == a_stack.kind; });
		if (it == a_things.end()) {
			a_things.push_back(a_stack);
			return;
		}
		it->count += a_stack.count;
		it->worn = it->worn || a_stack.worn;
	}

	// What makes a copy that holds a_now hold a_want: first all of `out`, then all of `in`. What both hold stays as it is, so what
	// it wears of that stays on.
	struct Change
	{
		Things out;
		Things in;

		[[nodiscard]] bool None() const { return out.empty() && in.empty(); }
	};

	// A quest's own thing on the copy is never taken off it: it stands for one the first body held, else it stays beside them.
	[[nodiscard]] inline Change ToHold(std::span<const Stack> a_now, std::span<const Stack> a_want)
	{
		Change change;
		Things have(a_now.begin(), a_now.end());
		for (const auto& want : a_want) {
			auto left = want.count;
			// The very same ones first, then a quest's one of the same item.
			for (const bool same : { true, false }) {
				for (auto& one : have) {
					if (left == 0) {
						break;
					}
					if (same ? one.kind == want.kind && one.quest == want.quest : one.kind.base == want.kind.base && (one.quest || (want.quest && one.kind == want.kind))) {
						const auto n = (std::min)(left, one.count);
						one.count -= n;
						left -= n;
					}
				}
			}
			if (left != 0) {
				auto in = want;
				in.count = left;
				in.quest = false;
				Add(change.in, in);
			}
		}
		for (const auto& one : have) {
			if (one.count != 0 && !one.quest) {
				Add(change.out, one);
			}
		}
		return change;
	}

	[[nodiscard]] inline std::size_t Count(std::span<const Stack> a_things)
	{
		std::size_t n = 0;
		for (const auto& one : a_things) {
			n += one.count;
		}
		return n;
	}
}
