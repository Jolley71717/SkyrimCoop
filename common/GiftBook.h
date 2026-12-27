#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "TaughtRows.h"

#include <cstddef>
#include <cstdint>
#include <set>
#include <tuple>
#include <vector>

// What the objects of a session's quests gave the players who used them (docs/DESIGN.md, "Gifts of a quest's objects"): one
// thing (or placed reference) for one stage of one quest, once, whoever got it first. Kept in the order said, so a joiner, or a game that loaded a
// save, hears of each with the quests. Free of the game and of the transports: tests/GiftTests.cpp.
class GiftBook
{
public:
	static constexpr std::size_t MAX_GIFTS = 2048;

	explicit GiftBook(std::size_t a_max = MAX_GIFTS) :
		max(a_max)
	{}

	struct Took
	{
		std::vector<Protocol::QuestGift> news;      // first said now: for the others
		std::size_t                      over = 0;  // there was no room for
	};

	Took Report(const std::vector<Protocol::QuestGift>& a_gifts)
	{
		Took out;
		for (const auto& gift : a_gifts) {
			if (gift.questId == 0 || gift.itemId == 0 || FormIds::IsRuntime(gift.questId) || FormIds::IsRuntime(gift.itemId) || FormIds::IsRuntime(gift.placed) || !TaughtRows::MayBeOf(gift.questId, gift.itemId)) {
				continue;
			}
			const Key key{ gift.questId, gift.stage, gift.itemId, gift.placed };
			if (known.contains(key)) {
				continue;
			}
			if (gifts.size() >= max) {
				++out.over;
				continue;
			}
			known.insert(key);
			gifts.push_back(gift);
			out.news.push_back(gift);
		}
		return out;
	}

	[[nodiscard]] const std::vector<Protocol::QuestGift>& All() const { return gifts; }
	[[nodiscard]] std::size_t                             Size() const { return gifts.size(); }

	void Clear()
	{
		gifts.clear();
		known.clear();
	}

private:
	using Key = std::tuple<std::uint32_t, std::uint16_t, std::uint32_t, std::uint32_t>;

	std::size_t                      max;
	std::vector<Protocol::QuestGift> gifts;
	std::set<Key>                    known;
};
