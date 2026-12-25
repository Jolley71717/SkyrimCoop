#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <utility>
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

	// A body that is in no save is no place for what is a player's alone (LootRules::ItemScope: a tempered, enchanted, named or
	// poisoned thing, a brewed potion, a key, a book): the others are not told of it, and it goes with the body as its friend's game
	// deletes it or a save is loaded. What our player put into one, less what they took out, goes back into their bag as the menu shuts.
	class PutIn
	{
	public:
		using Body = std::pair<std::uint32_t, std::uint32_t>;  // its id and its handle

		// a_shown: made in the menu that shows the body. Outside it a take is of no account, but for what was just put in.
		void Moved(const Body& a_body, Kind a_kind, bool a_quest, std::uint32_t a_count, bool a_put, bool a_shown)
		{
			a_kind.owner = 0;  // a take of somebody else's thing marks it stolen
			auto       it = bodies.find(a_body);
			const auto known = [&](const Net& a_one) { return a_one.quest == a_quest && a_one.kind == a_kind; };
			if (!a_put && !a_shown && (it == bodies.end() || std::ranges::none_of(it->second, known))) {
				return;
			}
			if (it == bodies.end()) {
				it = bodies.emplace(a_body, std::vector<Net>{}).first;
			}
			auto one = std::ranges::find_if(it->second, known);
			if (one == it->second.end()) {
				one = it->second.insert(it->second.end(), Net{ std::move(a_kind), a_quest, 0 });
			}
			one->count += a_put ? static_cast<std::int64_t>(a_count) : -static_cast<std::int64_t>(a_count);
		}

		[[nodiscard]] std::vector<Body> Bodies() const
		{
			std::vector<Body> out;
			for (const auto& [body, net] : bodies) {
				out.push_back(body);
			}
			return out;
		}

		// What goes back from a_body, once. Our player's own alone: the body's own thing taken out and put in again is none.
		[[nodiscard]] Things Back(const Body& a_body)
		{
			Things     out;
			const auto it = bodies.find(a_body);
			if (it != bodies.end()) {
				for (auto& one : it->second) {
					if (one.count > 0) {
						out.push_back({ .kind = std::move(one.kind), .count = static_cast<std::uint32_t>(one.count), .quest = one.quest });
					}
				}
				bodies.erase(it);
			}
			return out;
		}

		void Clear() { bodies.clear(); }

	private:
		struct Net
		{
			Kind         kind;
			bool         quest = false;
			std::int64_t count = 0;
		};
		std::map<Body, std::vector<Net>> bodies;
	};

	// When a body is read: every EVERY, at once after our player moved something there or its menu shut, and still due until a
	// reading was made.
	class Readings
	{
	public:
		using Clock = std::chrono::steady_clock;
		using Key = std::pair<std::uint32_t, std::uint32_t>;
		static constexpr auto EVERY = std::chrono::seconds(2);

		[[nodiscard]] bool Due(const Key& a_key, Clock::time_point a_now) const
		{
			const auto it = next.find(a_key);
			return it == next.end() || a_now >= it->second;
		}
		void Read(const Key& a_key, Clock::time_point a_now) { next[a_key] = a_now + EVERY; }
		void AtOnce(const Key& a_key) { next.erase(a_key); }
		void Clear() { next.clear(); }

	private:
		std::map<Key, Clock::time_point> next;
	};

	[[nodiscard]] inline std::size_t Count(std::span<const Stack> a_things)
	{
		std::size_t n = 0;
		for (const auto& one : a_things) {
			n += one.count;
		}
		return n;
	}
}
