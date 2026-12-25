#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <tuple>
#include <vector>

// Who may use a house's chests, this game's part (docs/DESIGN.md, "A house's chests"): what our player put into a chest of
// somebody else's house that lies in our copy of it alone. The session shares plain things only, so a tempered sword, a book
// or a key a friend stores there is in that friend's own game and nowhere else, and so is all they stored with no session.
// Shut out of the chest they could never get it back: it is remembered here, and handed back once the chest is closed to
// them. The rule for every doubt: nothing is lost, and a thing may rarely be there twice.
// Kept free of the engine: tests/HouseTests.cpp. Houses and LootSync read and move the things.
namespace HouseRules
{
	// A kind of stack in a chest: the item, and what tells its stack from a plain one (0: plain; else a fingerprint of its
	// name, temper, enchantment and poison, the same for the same stack in a later run of the game).
	struct Kind
	{
		std::uint32_t item = 0;
		std::uint64_t mark = 0;
		auto          operator<=>(const Kind&) const = default;
	};

	struct Stack
	{
		Kind          kind;
		std::uint32_t count = 0;
		bool          operator==(const Stack&) const = default;
	};

	// The most of one stack remembered (a heap of gold), and the most kinds in all chests together.
	inline constexpr std::uint32_t MAX_COUNT = 0x7FFFFFFF;
	inline constexpr std::size_t   MAX_PUTS = 8192;

	// What our player put into houses' chests that is in no other game, kept in the co-save beside the chests themselves: a
	// save loaded brings back both as they were, so the book is always that world's.
	class PutBook
	{
	public:
		// Our player put a_stack into a_chest, and no other game has it there. False: no room to remember it, so it must not
		// stay behind a chest that closes (the caller hands it back at once if the chest is closed to our player).
		bool Put(std::uint32_t a_chest, const Stack& a_stack)
		{
			if (a_chest == 0 || a_stack.kind.item == 0 || a_stack.count == 0) {
				return true;
			}
			const Key  key{ a_chest, a_stack.kind };
			const auto it = puts.find(key);
			if (it == puts.end()) {
				if (puts.size() >= MAX_PUTS) {
					return false;
				}
				puts.emplace(key, (std::min)(a_stack.count, MAX_COUNT));
				return true;
			}
			it->second = a_stack.count > MAX_COUNT - it->second ? MAX_COUNT : it->second + a_stack.count;
			return true;
		}

		// a_stack left a_chest by our player's own hand, or was handed back: no longer there to hand back.
		void Took(std::uint32_t a_chest, const Stack& a_stack)
		{
			const auto it = puts.find(Key{ a_chest, a_stack.kind });
			if (it == puts.end()) {
				return;
			}
			if (it->second <= a_stack.count) {
				puts.erase(it);
			} else {
				it->second -= a_stack.count;
			}
		}

		// What of a_chest goes back to our player, now that it is closed to them: what they put there, as far as a_there (all
		// the chest holds in this game now) still has it. A plan only: the book keeps each stack until Took says it moved, so
		// one cut short (a load, the session's end) is made again, and one done twice finds nothing left.
		[[nodiscard]] std::vector<Stack> HandBack(std::uint32_t a_chest, std::span<const Stack> a_there) const
		{
			std::vector<Stack> out;
			for (auto it = puts.lower_bound(Key{ a_chest, {} }); it != puts.end() && it->first.first == a_chest; ++it) {
				std::uint64_t there = 0;
				for (const auto& stack : a_there) {
					there += stack.kind == it->first.second ? stack.count : 0;
				}
				if (const auto count = static_cast<std::uint32_t>((std::min)(there, static_cast<std::uint64_t>(it->second))); count != 0) {
					out.push_back({ it->first.second, count });
				}
			}
			return out;
		}

		// a_chest was read whole and everything HandBack named has moved: what is left in the book of it is there no more.
		void Settled(std::uint32_t a_chest)
		{
			std::erase_if(puts, [&](const auto& a_put) { return a_put.first.first == a_chest; });
		}

		// The chests that hold something of our player's, each once.
		[[nodiscard]] std::vector<std::uint32_t> Chests() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [key, count] : puts) {
				if (out.empty() || out.back() != key.first) {
					out.push_back(key.first);
				}
			}
			return out;
		}

		[[nodiscard]] std::uint32_t Count(std::uint32_t a_chest, const Kind& a_kind) const
		{
			const auto it = puts.find(Key{ a_chest, a_kind });
			return it == puts.end() ? 0 : it->second;
		}
		[[nodiscard]] std::size_t Size() const { return puts.size(); }
		void                      Clear() { puts.clear(); }

		// The co-save's record: a count, then chest, item, mark and count of each.
		[[nodiscard]] std::vector<std::uint8_t> Bytes() const
		{
			std::vector<std::uint8_t> out;
			const auto                put = [&](const auto& a_value) {
				const auto at = out.size();
				out.resize(at + sizeof(a_value));
				std::memcpy(out.data() + at, &a_value, sizeof(a_value));
			};
			put(static_cast<std::uint32_t>(puts.size()));
			for (const auto& [key, count] : puts) {
				put(key.first);
				put(key.second.item);
				put(key.second.mark);
				put(count);
			}
			return out;
		}

		// Reads such a record. a_form: the form an ID of the save is in this load order, 0 for one whose plugin is gone (its
		// chest or the thing is gone with it). False: not one of ours, and the book is empty.
		template <class Form>
		bool Read(std::span<const std::uint8_t> a_bytes, Form a_form)
		{
			puts.clear();
			std::size_t at = 0;
			const auto  take = [&](auto& a_value) {
				if (a_bytes.size() - at < sizeof(a_value)) {
					return false;
				}
				std::memcpy(&a_value, a_bytes.data() + at, sizeof(a_value));
				at += sizeof(a_value);
				return true;
			};
			std::uint32_t entries = 0;
			if (!take(entries) || entries > MAX_PUTS || a_bytes.size() - at != entries * ENTRY_SIZE) {
				return false;
			}
			for (std::uint32_t i = 0; i < entries; ++i) {
				std::uint32_t chest = 0;
				Stack         stack;
				take(chest), take(stack.kind.item), take(stack.kind.mark), take(stack.count);
				chest = a_form(chest);
				stack.kind.item = a_form(stack.kind.item);
				Put(chest, stack);
			}
			return true;
		}

	private:
		using Key = std::pair<std::uint32_t, Kind>;
		static constexpr std::size_t ENTRY_SIZE = 4 + 4 + 8 + 4;

		std::map<Key, std::uint32_t> puts;
	};

	// Whether a put of our player's is remembered: at a chest of a house that isn't theirs, when no other game has it there.
	// a_reported: it went to the session as a move (one the session refuses after all is remembered then).
	[[nodiscard]] constexpr bool Remembers(bool a_house, bool a_ours, bool a_reported) { return a_house && !a_ours && !a_reported; }

	// The session refused a take of ours at a closed chest: how many of the a_count go back into it, of the a_has our player
	// still has. What was used or sold meanwhile is there twice.
	[[nodiscard]] constexpr std::uint32_t PutBack(std::uint32_t a_count, std::int64_t a_has)
	{
		return a_has <= 0 ? 0 : static_cast<std::uint32_t>((std::min)(static_cast<std::int64_t>(a_count), a_has));
	}
}
