#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

// Who may use a house's chests, this game's part (docs/DESIGN.md, "A house's chests"): what our player put into a chest of
// somebody else's house that lies in our copy of it alone. The session shares plain things only, so a tempered sword, a book
// or a key a friend stores there is in that friend's own game and nowhere else, and so is all they stored with no session.
// Shut out of the chest they could never get it back: it is remembered here, and handed back once the chest is closed to
// them. The rule for every doubt: nothing is lost, and a thing may rarely be there twice.
// Kept free of the engine: tests/HouseTests.cpp. Houses and LootSync read and move the things.
namespace HouseRules
{
	// What tells a stack from a plain one of its item, as far as it stays the same while it lies in a chest and in a later run
	// of the game. An enchantment and a poison are given as numbers of the caller's: the form's ID, or, for one a player made
	// (whose ID is only that run's), its effects. Left out is what use changes: an enchantment's charge, a poison's doses.
	struct Traits
	{
		std::string                name;         // one a player gave it
		float                      health = 1.0f;  // 1: not tempered
		std::vector<std::uint32_t> enchantment;
		std::vector<std::uint32_t> poison;
		std::uint8_t               soul = 0;        // what a gem was filled with
		std::uint32_t              stolenFrom = 0;  // of a stack with nothing else to it
		bool                       quest = false;  // a quest holds it
	};

	// 0: a plain stack, and nothing else is.
	[[nodiscard]] inline std::uint64_t Mark(const Traits& a_traits)
	{
		const auto temper = static_cast<std::uint32_t>(a_traits.health * 100.0f + 0.5f);
		const bool bare = a_traits.name.empty() && temper == 100 && a_traits.enchantment.empty() && a_traits.poison.empty() && a_traits.soul == 0 && !a_traits.quest;
		if (bare && a_traits.stolenFrom == 0) {
			return 0;
		}
		std::uint64_t hash = 0xCBF29CE484222325ull;  // FNV-1a
		const auto    byte = [&](std::uint8_t a_byte) { hash = (hash ^ a_byte) * 0x100000001B3ull; };
		const auto    number = [&](std::uint32_t a_value) {
			for (int i = 0; i < 4; ++i) {
				byte(static_cast<std::uint8_t>(a_value >> (8 * i)));
			}
		};
		const auto list = [&](const std::vector<std::uint32_t>& a_list) {
			number(static_cast<std::uint32_t>(a_list.size()));
			std::ranges::for_each(a_list, number);
		};
		number(static_cast<std::uint32_t>(a_traits.name.size()));
		for (const char c : a_traits.name) {
			byte(static_cast<std::uint8_t>(c));
		}
		number(temper);
		list(a_traits.enchantment);
		list(a_traits.poison);
		byte(a_traits.soul);
		number(bare ? a_traits.stolenFrom : 0);  // a take out of its owner's chest marks a made thing stolen only on its way: it is the same one
		byte(a_traits.quest ? 1 : 0);
		return hash != 0 ? hash : 1;
	}

	// A kind of stack in a chest: the item, and what tells its stack from a plain one (Mark).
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
	// Of those, the most before what is put outside houses is left out: a house may shut our player out at any time, and another
	// container only once somebody claims it.
	inline constexpr std::size_t   MAX_PUTS_OUTSIDE = MAX_PUTS / 2;

	// What our player put into houses' chests that is in no other game, kept in the co-save beside the chests themselves: a
	// save loaded brings back both as they were, so the book is always that world's.
	class PutBook
	{
	public:
		static constexpr std::size_t ENTRY_SIZE = 4 + 4 + 8 + 4;
		static constexpr std::size_t MAX_BYTES = 4 + MAX_PUTS * ENTRY_SIZE;

		// Our player put a_stack into a_chest, and no other game has it there. False: no room to remember it, so the caller
		// hands it back at once, the chest open or not.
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

		// Whether one more put there is remembered: of a kind the book has there always, else while there is room for what is outside
		// houses (Put says when the book itself is full).
		[[nodiscard]] bool Fits(std::uint32_t a_chest, const Kind& a_kind, bool a_house) const { return a_house || puts.size() < MAX_PUTS_OUTSIDE || puts.contains(Key{ a_chest, a_kind }); }

		// a_stack left a_chest by our player's own hand, or was handed back: no longer there to hand back. Not for a take of plain
		// ones the session shares: whether it was ours that went only the chest can say (TookOwn).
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

		// Our player took a_stack, of a kind the session shares, and a_left of that kind lie there since. How many of those they took
		// were theirs alone: what isn't comes first, as with a friend's take (ForOthers), so the book's that a_left no longer has.
		// They leave the book at once, and the session is told of the others only: told of all, the owner's copy would lose as many
		// of its own. Several takes read after the last of them was made come to the same, in any order.
		[[nodiscard]] std::uint32_t TookOwn(std::uint32_t a_chest, const Stack& a_stack, std::int64_t a_left)
		{
			const auto gone = std::int64_t{ Count(a_chest, a_stack.kind) } - (std::max)(a_left, std::int64_t{ 0 });
			const auto own = static_cast<std::uint32_t>(std::clamp(gone, std::int64_t{ 0 }, std::int64_t{ a_stack.count }));
			if (own != 0) {
				Took(a_chest, { a_stack.kind, own });
			}
			return own;
		}

		// A script moved a_count of a_item from chest to chest (a room furnished anew empties into its successor), whichever
		// stacks: ours that a_there, what a_from holds since, no longer has went along.
		void Followed(std::uint32_t a_from, std::uint32_t a_to, std::uint32_t a_item, std::uint32_t a_count, std::span<const Stack> a_there)
		{
			if (a_from == a_to || a_to == 0) {
				return;
			}
			std::vector<Stack> gone;
			for (auto it = puts.lower_bound(Key{ a_from, { a_item, 0 } }); it != puts.end() && it->first.first == a_from && it->first.second.item == a_item && a_count != 0; ++it) {
				const auto stays = HasOf(a_there, it->first.second);
				if (const auto n = stays >= it->second ? 0 : (std::min)(it->second - static_cast<std::uint32_t>(stays), a_count); n != 0) {
					gone.push_back({ it->first.second, n });
					a_count -= n;
				}
			}
			for (const auto& stack : gone) {
				Took(a_from, stack);
				Put(a_to, stack);
			}
		}

		// Nothing there is to be handed back any more: the house is our player's own.
		void Forget(std::uint32_t a_chest)
		{
			std::erase_if(puts, [&](const auto& a_put) { return a_put.first.first == a_chest; });
		}

		// What a_chest holds, read whole (every move of our player's before it told to the book): no entry is for more than is
		// there, or a later thing of its kind would be handed out for it. A marked thing whose mark has changed is the one
		// marked stack of its item that no entry is for; with several, or if the chest reads as empty (one not filled yet
		// does too), the book stays as it is. How many entries it couldn't place.
		std::size_t Read(std::uint32_t a_chest, std::span<const Stack> a_there)
		{
			std::map<Kind, std::uint64_t> there;
			for (const auto& stack : a_there) {
				if (stack.count != 0) {
					there[stack.kind] += stack.count;
				}
			}
			std::map<Kind, std::uint32_t> ours;
			for (auto it = puts.lower_bound(Key{ a_chest, {} }); it != puts.end() && it->first.first == a_chest; ++it) {
				ours.insert({ it->first.second, it->second });
			}
			if (there.empty()) {
				return ours.size();
			}
			std::size_t unplaced = 0;
			for (const auto& [kind, count] : ours) {
				auto now = kind;
				if (!there.contains(kind) && kind.mark != 0) {
					std::vector<Kind> others;
					for (const auto& [other, n] : there) {
						if (other.item == kind.item && other.mark != 0 && !puts.contains(Key{ a_chest, other })) {
							others.push_back(other);
						}
					}
					if (others.size() > 1) {
						++unplaced;
						continue;
					}
					if (others.size() == 1) {
						now = others.front();
					}
				}
				puts.erase(Key{ a_chest, kind });
				if (const auto it = there.find(now); it != there.end()) {
					puts.emplace(Key{ a_chest, now }, static_cast<std::uint32_t>((std::min)(it->second, static_cast<std::uint64_t>(count))));
				}
			}
			return unplaced;
		}

		// As Read, for what every game has there (Lent): an entry is for that very kind alone, so nothing of another's is taken for it.
		// a_sure: a_there is right even if it is empty.
		void Lower(std::uint32_t a_chest, std::span<const Stack> a_there, bool a_sure)
		{
			if (a_there.empty() && !a_sure) {
				return;
			}
			std::erase_if(puts, [&](auto& a_put) {
				if (a_put.first.first != a_chest) {
					return false;
				}
				a_put.second = static_cast<std::uint32_t>((std::min)(std::uint64_t{ a_put.second }, HasOf(a_there, a_put.first.second)));
				return a_put.second == 0;
			});
		}

		// What of a_chest goes back to our player, now that it is closed to them: what they put there, as far as a_there (what
		// the chest holds in this game now) still has it. After Read, which knows a thing whose mark has changed. A plan only:
		// the book keeps each stack until Took says it moved, so one cut short (a load, the session's end) is made again, and
		// one done twice finds nothing left.
		[[nodiscard]] std::vector<Stack> HandBack(std::uint32_t a_chest, std::span<const Stack> a_there) const
		{
			std::vector<Stack> out;
			for (auto it = puts.lower_bound(Key{ a_chest, {} }); it != puts.end() && it->first.first == a_chest; ++it) {
				const auto there = HasOf(a_there, it->first.second);
				if (const auto count = static_cast<std::uint32_t>((std::min)(there, static_cast<std::uint64_t>(it->second))); count != 0) {
					out.push_back({ it->first.second, count });
				}
			}
			return out;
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

		template <class Fn>
		void ForEach(Fn a_fn) const
		{
			for (const auto& [key, count] : puts) {
				a_fn(key.first, Stack{ key.second, count });
			}
		}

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
		bool Load(std::span<const std::uint8_t> a_bytes, Form a_form)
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

		static std::uint64_t HasOf(std::span<const Stack> a_there, const Kind& a_kind)
		{
			std::uint64_t n = 0;
			for (const auto& stack : a_there) {
				n += stack.kind == a_kind ? stack.count : 0;
			}
			return n;
		}

		std::map<Key, std::uint32_t> puts;
	};

	// What our player's own hand moves at the chest their container menu shows, told by what it holds before and after: the
	// game says which item moved, not which of its stacks. Nothing else moves there meanwhile (LootSync's moves wait).
	class HandWatch
	{
	public:
		struct Change
		{
			Stack stack;
			bool  take = false;

			bool operator==(const Change&) const = default;
		};

		void Opened(std::uint32_t a_chest, std::span<const Stack> a_there)
		{
			*this = {};
			chest = a_chest;
			Sum(a_there, before);
		}
		// A move there that is dealt with already: it went to the session, so the others have it too, or the book knows of it.
		void Reported(const Stack& a_stack, bool a_take) { (a_take ? takes : puts)[a_stack.kind] += a_stack.count; }

		// Every move made so far is told: what they came to, less what went to the session.
		[[nodiscard]] std::vector<Change> Settle(std::span<const Stack> a_there)
		{
			std::map<Kind, std::int64_t> now;
			Sum(a_there, now);
			auto sums = now;
			for (const auto& [kind, count] : before) {
				sums[kind] -= count;
			}
			for (const auto& [kind, count] : puts) {
				sums[kind] -= count;
			}
			for (const auto& [kind, count] : takes) {
				sums[kind] += count;
			}
			std::vector<Change> out;
			for (const auto& [kind, count] : sums) {
				if (count != 0) {
					out.push_back({ { kind, static_cast<std::uint32_t>((std::min)(count < 0 ? -count : count, std::int64_t{ MAX_COUNT })) }, count < 0 });
				}
			}
			before = std::move(now);
			puts.clear();
			takes.clear();
			return out;
		}

		[[nodiscard]] std::uint32_t Chest() const { return chest; }
		void                        Shut() { *this = {}; }

	private:
		static void Sum(std::span<const Stack> a_there, std::map<Kind, std::int64_t>& a_out)
		{
			for (const auto& stack : a_there) {
				a_out[stack.kind] += stack.count;
			}
		}

		std::uint32_t                chest = 0;
		std::map<Kind, std::int64_t> before;
		std::map<Kind, std::int64_t> puts;
		std::map<Kind, std::int64_t> takes;
	};

	// The plain ones of an item in a chest, by whom they were stolen from (0: nobody).
	using ByOwner = std::map<std::uint32_t, std::int64_t>;

	// Of a_plain in a chest, how many another player's take may come out of: not our player's own that lie there (a_ours), which
	// no other game has and the take was never of. Each kind by itself: ours of one, gone from there or not, are none of another.
	[[nodiscard]] inline std::int64_t ForOthers(const ByOwner& a_plain, const ByOwner& a_ours)
	{
		std::int64_t n = 0;
		for (const auto& [from, there] : a_plain) {
			const auto it = a_ours.find(from);
			n += (std::max)(std::int64_t{ 0 }, there - (it == a_ours.end() ? 0 : (std::max)(std::int64_t{ 0 }, it->second)));
		}
		return n;
	}

	// Of a_there, the plain ones of an item in a chest that another player says they emptied, how many may go. a_sure: our player's own
	// by the book without those in doubt; a_own: with them. a_putsOut: our puts the session has not numbered yet, of which those in
	// doubt are some, so the larger of the two stays and not both.
	[[nodiscard]] inline std::int64_t ForEmptied(const ByOwner& a_there, const ByOwner& a_sure, const ByOwner& a_own, std::uint32_t a_putsOut)
	{
		const auto others = ForOthers(a_there, a_sure);
		return others - (std::max)(std::int64_t{ a_putsOut }, others - ForOthers(a_there, a_own));
	}

	// Whether another player's take is made at a chest of our own game. a_ours: the house it is in is our player's. a_named: the
	// house the take names. One that names it the server has judged, by our rule as it was then; any other only our game can.
	[[nodiscard]] constexpr bool MayBeMade(std::uint32_t a_house, bool a_ours, std::uint32_t a_named, bool a_letsIn)
	{
		return a_house == 0 || !a_ours || a_named == a_house || a_letsIn;
	}

	// Puts of our player's the session never answered: whether another game has them nobody can say, so they are remembered as
	// if none had, until the session's own word comes (a rejoin's catch-up has them by their tag). Not in the co-save's book
	// (Without): the ledger's record beside it has the moves, and a load asks for them again.
	class Doubts
	{
	public:
		// False: known already.
		bool Add(std::uint32_t a_tag, std::uint32_t a_chest, const Stack& a_stack) { return a_tag != 0 && puts.emplace(a_tag, std::pair{ a_chest, a_stack }).second; }

		// The same for one a_remember() has to put into the book first: what isn't in the book is not in doubt, or its answer would take
		// another of its kind off.
		template <class Remember>
		bool Add(std::uint32_t a_tag, std::uint32_t a_chest, const Stack& a_stack, Remember a_remember)
		{
			return a_tag != 0 && !puts.contains(a_tag) && a_remember() && Add(a_tag, a_chest, a_stack);
		}

		[[nodiscard]] std::optional<std::pair<std::uint32_t, Stack>> Find(std::uint32_t a_tag) const
		{
			const auto it = puts.find(a_tag);
			return it != puts.end() ? std::optional{ it->second } : std::nullopt;
		}

		// The session's word on it, whichever: it is in doubt no more. Whether it was. a_arrived: the others have it.
		bool Answered(std::uint32_t a_tag, bool a_arrived, PutBook& a_book)
		{
			const auto it = puts.find(a_tag);
			if (it == puts.end()) {
				return false;
			}
			if (a_arrived) {
				a_book.Took(it->second.first, it->second.second);
			}
			puts.erase(it);
			return true;
		}

		// a_out: our moves the session may still answer or number, by their tags. One in doubt that isn't among them (it went to
		// another session, or was given up on) never is: ours alone, as if refused.
		void Settle(const std::set<std::uint32_t>& a_out)
		{
			std::erase_if(puts, [&](const auto& a_put) { return !a_out.contains(a_put.first); });
		}

		// How many of a kind in a chest are in doubt.
		[[nodiscard]] std::int64_t Count(std::uint32_t a_chest, const Kind& a_kind) const
		{
			std::int64_t count = 0;
			for (const auto& [tag, put] : puts) {
				count += put.first == a_chest && put.second.kind == a_kind ? put.second.count : 0;
			}
			return count;
		}

		[[nodiscard]] PutBook Without(PutBook a_book) const
		{
			for (const auto& [tag, put] : puts) {
				a_book.Took(put.first, put.second);
			}
			return a_book;
		}
		[[nodiscard]] std::size_t Size() const { return puts.size(); }
		void                      Clear() { puts.clear(); }

	private:
		std::map<std::uint32_t, std::pair<std::uint32_t, Stack>> puts;  // by the move's tag
	};

	// A quest's hold on a container in a house.
	struct HoldFacts
	{
		bool running = false;
		bool completed = false;  // some are never stopped once they are done
		bool exact = false;      // the alias names that very reference, none found by type or condition: the adoptions' quest holds the child's chest of the home so, for good
	};
	// Whether the container stays open to everybody, whoever's the house is: the quest can't go on without it.
	[[nodiscard]] constexpr bool HoldsOpen(const HoldFacts& a_facts) { return a_facts.running && !a_facts.completed && a_facts.exact; }

	// The chest a menu of our player's is up on, as it opened and now.
	struct MenuFacts
	{
		bool closedThen = false;  // the house was closed to them
		bool heldThen = false;    // a quest needed the chest
		bool closedNow = false;
		bool heldNow = false;
		bool unread = false;  // it came up since the last look: what is known "then" is of the menu before
	};
	// Whether the menu is shut. Opened with the right, it goes with it, needed or not: what is moved in it goes to the session, and
	// opened again it doesn't. One opened for a quest's sake goes as that ends; one a script opened on a closed chest stays.
	[[nodiscard]] constexpr bool ShutsMenu(const MenuFacts& a_facts)
	{
		return !a_facts.unread && a_facts.closedNow && (!a_facts.closedThen || (a_facts.heldThen && !a_facts.heldNow));
	}

	// The houses our player owns, read from several places of the game's data. One that can't be read just now says nothing new:
	// what it said last holds, or its houses would stand open to all.
	class Owned
	{
	public:
		using Clock = std::chrono::steady_clock;
		static constexpr auto UNREAD_FOR = std::chrono::seconds(20);  // in a world: what was never read by then isn't there

		// a_houses: what the place says; none: it can't be read now.
		void Read(std::size_t a_place, std::optional<std::set<std::uint32_t>> a_houses, Clock::time_point a_now)
		{
			since = since.value_or(a_now);
			if (a_houses) {
				places[a_place] = std::move(a_houses);
			} else {
				places.try_emplace(a_place);
			}
		}

		// All there are; none while a place that may have more was not read once.
		[[nodiscard]] std::optional<std::set<std::uint32_t>> All(Clock::time_point a_now) const
		{
			std::set<std::uint32_t> out;
			for (const auto& [place, houses] : places) {
				if (houses) {
					out.insert(houses->begin(), houses->end());
				} else if (a_now - *since < UNREAD_FOR) {
					return std::nullopt;
				}
			}
			return places.empty() ? std::nullopt : std::optional{ std::move(out) };
		}

		void Clear() { *this = {}; }

	private:
		std::map<std::size_t, std::optional<std::set<std::uint32_t>>> places;
		std::optional<Clock::time_point>                              since;
	};

	// What our player pressed last. A bookshelf's script opens the container linked to it a moment after the press, when they may
	// look elsewhere already.
	class LastPress
	{
	public:
		using Clock = std::chrono::steady_clock;
		static constexpr auto LASTS = std::chrono::seconds(3);

		void Pressed(std::uint32_t a_ref, Clock::time_point a_now)
		{
			ref = a_ref;
			at = a_now;
		}
		// 0: nothing lately.
		[[nodiscard]] std::uint32_t Now(Clock::time_point a_now) const { return ref != 0 && a_now - at < LASTS ? ref : 0; }

	private:
		std::uint32_t     ref = 0;
		Clock::time_point at{};
	};

	// Whether a put of our player's is remembered: at a container that could be closed to them one day (Placed), in no house of
	// theirs in their own save, when no other game has it there (with no session, none has).
	// a_reported: it went to the session as a move (one the session refuses after all is remembered then).
	[[nodiscard]] constexpr bool Remembers(bool a_placed, bool a_ours, bool a_reported) { return a_placed && !a_ours && !a_reported; }

	// A container that may be closed to our player: one in a house, and any other that somebody may claim. No merchant's and no
	// jail's (a_keepsOwn), whose things are never shared, and none made as a game ran, which no other has.
	struct PlacedFacts
	{
		bool container = false;
		bool runtime = false;
		bool house = false;
		bool keepsOwn = false;
	};
	[[nodiscard]] constexpr bool Placed(const PlacedFacts& a_facts) { return a_facts.container && !a_facts.runtime && (a_facts.house || !a_facts.keepsOwn); }

	// What becomes now of a thing a chest and our player owe each other.
	enum class Owing : std::uint8_t
	{
		kPay,
		kWait,
		kDrop,  // there is no such chest
	};

	// a_chest: its reference is in memory. a_never: its id can't come to be one: made as a game ran, or another kind of form. A chest that is
	// just not there is one whose cell the engine has unloaded (LootRules::Absent): owed until our player comes by again.
	[[nodiscard]] constexpr Owing OwingAt(bool a_chest, bool a_never, bool a_loaded, bool a_open)
	{
		if (!a_chest) {
			return a_never ? Owing::kDrop : Owing::kWait;
		}
		return a_loaded && !a_open ? Owing::kPay : Owing::kWait;
	}

	// What a chest and our player owe each other, for the save: the way the book of puts is kept, once for each side. A length, then what
	// is owed to our player, then what is owed to the chests.
	[[nodiscard]] inline std::vector<std::uint8_t> OwedBytes(const PutBook& a_toPlayer, const PutBook& a_toChest)
	{
		const auto                first = a_toPlayer.Bytes();
		const auto                second = a_toChest.Bytes();
		const auto                length = static_cast<std::uint32_t>(first.size());
		std::vector<std::uint8_t> out(sizeof(length));
		std::memcpy(out.data(), &length, sizeof(length));
		out.insert(out.end(), first.begin(), first.end());
		out.insert(out.end(), second.begin(), second.end());
		return out;
	}

	// a_form as in PutBook::Load. False: not one of ours, and nothing is owed; or it ended early, and what our player is owed stands if
	// that part was whole: it is written first.
	template <class Form>
	[[nodiscard]] bool OwedFrom(std::span<const std::uint8_t> a_bytes, Form a_form, PutBook& a_toPlayer, PutBook& a_toChest)
	{
		std::uint32_t length = 0;
		if (a_bytes.size() >= sizeof(length)) {
			std::memcpy(&length, a_bytes.data(), sizeof(length));
			const auto rest = a_bytes.subspan(sizeof(length));
			if (length <= rest.size() && a_toPlayer.Load(rest.first(length), a_form)) {
				if (a_toChest.Load(rest.subspan(length), a_form)) {
					return true;
				}
				a_toChest.Clear();
				return false;
			}
		}
		a_toPlayer.Clear();
		a_toChest.Clear();
		return false;
	}

	// Something of our player's went into a container.
	struct PutFacts
	{
		std::uint32_t count = 0;
		std::uint32_t reported = 0;  // of them, went to the session
		bool          watched = false;   // by their hand in the menu, open for a frame at least: HandWatch tells it
		bool          keepsOwn = false;  // a jail's, a script's stash, a merchant's: who put it there gives it back
		bool          quest = false;     // a quest holds the thing, and its script has put it where it wants it
	};

	// How many are to be remembered as the put itself is read: one a script or another mod made ("store all"), which no menu showed.
	// One made while the menu is watched all the same is then told to the watch (HandWatch::Reported), or it would count twice.
	[[nodiscard]] constexpr std::uint32_t Unwatched(const PutFacts& a_put)
	{
		return a_put.watched || a_put.keepsOwn || a_put.quest || a_put.reported >= a_put.count ? 0 : a_put.count - a_put.reported;
	}

	// The session refused a take of ours at a closed chest: how many of the a_count go back into it, of the a_has our player
	// still has. What was used or sold meanwhile is there twice.
	[[nodiscard]] constexpr std::uint32_t PutBack(std::uint32_t a_count, std::int64_t a_has)
	{
		return a_has <= 0 ? 0 : static_cast<std::uint32_t>((std::min)(static_cast<std::int64_t>(a_count), a_has));
	}
}
