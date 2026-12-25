#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

// One side for the group (docs/DESIGN.md): some stories have two sides, and the game lets one world take only one of them (the
// Legion or the Stormcloaks). Each player has a world of their own, so two friends could take one each, and what both did would
// then be made in both worlds. So a session has one side in each such story. No game and no network: tests/SideTests.cpp.
namespace SideRules
{
	using Protocol::Side;
	using Protocol::SideMark;

	[[nodiscard]] constexpr bool OneOfTwo(std::uint8_t a_side) { return a_side == Side::kSideA || a_side == Side::kSideB; }
	[[nodiscard]] constexpr std::uint8_t Other(std::uint8_t a_side) { return a_side == Side::kSideA ? Side::kSideB : a_side == Side::kSideB ? Side::kSideA : a_side; }

	// The side a world is on in a_story, by its own stages (a_done: quest, stage). Read from the world each time, so there is
	// nothing to save: a save from before the oath is on no side.
	template <class Done>
	[[nodiscard]] std::uint8_t OwnSide(const std::vector<SideMark>& a_marks, std::uint8_t a_story, Done&& a_done)
	{
		const auto any = [&](std::uint8_t a_kind) {
			return std::ranges::any_of(a_marks, [&](const SideMark& a_m) { return a_m.story == a_story && a_m.kind == a_kind && a_done(a_m.questId, a_m.stage); });
		};
		const bool a = any(SideMark::kCommitA);
		const bool b = any(SideMark::kCommitB);
		if (a && b) {
			return Side::kBothSides;
		}
		if (!a && !b) {
			return Side::kNoSide;
		}
		auto side = static_cast<std::uint8_t>(a ? Side::kSideA : Side::kSideB);
		// changed, and changed back
		for (int turn = 0; turn < 2 && any(side == Side::kSideA ? SideMark::kToB : SideMark::kToA); ++turn) {
			side = Other(side);
		}
		return side;
	}

	// How many stories the marks speak of: one more than the highest.
	[[nodiscard]] inline std::size_t Stories(const std::vector<SideMark>& a_marks)
	{
		std::size_t count = 0;
		for (const auto& m : a_marks) {
			count = (std::max)(count, std::size_t{ m.story } + 1);
		}
		return count;
	}

	// The server's: the group's side in each story, and who stands apart from it.
	//
	// The side is the host's world's. It says so as its world comes into the session (its base: a welcome, a load); a load of an
	// older save says it anew, so no side is left that the host's world does not have. While that world has none, the first
	// player whose oath the server hears brings the group to a side; one who was with the group and changes sides takes it
	// along. Nobody else's word moves it: a friend whose world was on a side before, or who comes second, stands apart, and
	// the story is their own until their side and the group's are the same.
	class SideBook
	{
	public:
		struct Group
		{
			std::uint8_t  side = Side::kNoSide;
			std::uint8_t  from = Side::kNoSide;  // the side it changed from in this session
			std::uint32_t by = 0;
		};

		void Rows(const Protocol::SideRows& a_rows)
		{
			if (a_rows.first) {
				marks.clear();
			}
			if (marks.size() + a_rows.marks.size() <= Protocol::MAX_SESSION_SIDE_MARKS) {
				marks.insert(marks.end(), a_rows.marks.begin(), a_rows.marks.end());
			}
			groups.assign(Stories(marks), {});
			quests.clear();
			for (const auto& m : marks) {
				quests[m.questId].insert(m.story);
			}
			NewWorld();
			for (auto& [id, player] : players) {
				player = {};
			}
		}

		// The host's world is another: its side comes with its next word. What the friends' worlds are on stays so.
		void NewWorld()
		{
			hostSaid = false;
			asked.clear();
			std::ranges::fill(groups, Group{});
			for (auto& [id, player] : players) {
				std::ranges::fill(player.with, false);
			}
		}

		// Nothing of any session.
		void Clear()
		{
			*this = {};
		}

		void Left(std::uint32_t a_player) { players.erase(a_player); }

		// A game's word on its own world. True: the group's side is another now, so everyone is to hear theirs. a_oldWorld: it
		// has not heard yet that the host's world is new, so what it says is of before, and no oath of now. a_walked: whether
		// the session's word has a mark's stage (an oath refused is not in it).
		bool Say(std::uint32_t a_player, const Protocol::OwnSides& a_said, bool a_host, bool a_oldWorld = false, const std::function<bool(const SideMark&)>& a_walked = {})
		{
			auto&      player = players[a_player];
			const bool now = !a_said.base && !a_oldWorld && hostSaid && player.said;
			player.turn = a_said.turn;
			player.said = true;
			player.own.resize(groups.size(), Side::kNoSide);
			player.with.resize(groups.size(), false);
			bool       changed = false;
			for (std::size_t story = 0; story < groups.size(); ++story) {
				const auto it = std::ranges::find(a_said.sides, static_cast<std::uint8_t>(story), &Protocol::OwnSide::story);
				const auto side = it == a_said.sides.end() ? static_cast<std::uint8_t>(Side::kNoSide) : it->side;
				const auto before = std::exchange(player.own[story], side);
				auto&      group = groups[story];
				if (group.side == Side::kNoSide) {
					if (a_host ? side != Side::kNoSide : now && before == Side::kNoSide && OneOfTwo(side)) {
						group = { side, Side::kNoSide, now ? a_player : 0u };
						changed = true;
						std::erase_if(asked, [&](const auto& a_ask) { return a_ask.first == story; });  // what comes next is the crown
					}
				} else if (now && player.with[story] && OneOfTwo(side) && before == group.side && side == Other(before)) {
					group = { side, before, a_player };
					changed = true;
					std::erase_if(asked, [&](const auto& a_ask) { return a_ask.first == story; });  // the crown may come up again
				}
				// the other side's oath, by one who was on none: a second oath, and the story is their own from here on. But where
				// the group swore that one itself and changed sides later, they are only on its way, and the change comes next
				if (OneOfTwo(side) && side == Other(group.side) && before != group.side && before != side && !(now && before == Side::kNoSide && Walked(story, side, a_walked))) {
					player.with[story] = false;
				}
			}
			if (a_host && !hostSaid) {
				hostSaid = true;
				changed = true;  // those who spoke before it wait for their answer
			}
			for (auto& [id, other] : players) {
				Stand(other);
			}
			return changed;
		}

		// Whether the host's world has said its side: until then nobody else can be told how they stand.
		[[nodiscard]] bool Known() const { return hostSaid; }

		// What a player is told: none before they said their own.
		[[nodiscard]] std::optional<Protocol::Sides> For(std::uint32_t a_player) const
		{
			const auto it = players.find(a_player);
			if (it == players.end() || !it->second.said || !hostSaid) {
				return std::nullopt;
			}
			Protocol::Sides out{ .turn = it->second.turn };
			for (std::size_t story = 0; story < groups.size() && story < it->second.with.size(); ++story) {
				const bool apart = !it->second.with[story];
				if (groups[story].side != Side::kNoSide || apart) {
					out.sides.push_back({ static_cast<std::uint8_t>(story), groups[story].side, apart, groups[story].by });
				}
			}
			return out;
		}

		// What becomes of a player's word on a quest.
		enum class Word : std::uint8_t
		{
			kTaken,
			kWait,     // of a story, and how they stand in it is not known yet: said again later
			kRefused,  // of a story they stand apart in: it is their own
		};
		[[nodiscard]] Word Judge(std::uint32_t a_player, std::uint32_t a_quest) const
		{
			const auto quest = quests.find(a_quest);
			if (quest == quests.end()) {
				return Word::kTaken;
			}
			const auto it = players.find(a_player);
			if (it == players.end() || !it->second.said || !hostSaid) {
				return Word::kWait;
			}
			return std::ranges::all_of(quest->second, [&](std::uint8_t a_story) { return it->second.with[a_story]; }) ? Word::kTaken : Word::kRefused;
		}

		// A player is about to choose: whether everyone is told (once for each player, until the group's side is another).
		[[nodiscard]] bool Ask(std::uint32_t a_player, const Protocol::SideAsk& a_ask)
		{
			const auto it = players.find(a_player);
			if (a_ask.story >= groups.size() || it == players.end() || !it->second.said || !it->second.with[a_ask.story] ||
				a_ask.crown != OneOfTwo(groups[a_ask.story].side) || groups[a_ask.story].side == Side::kBothSides) {
				return false;
			}
			return asked.insert({ a_ask.story, a_player }).second;
		}

		[[nodiscard]] const std::vector<SideMark>& Marks() const { return marks; }
		[[nodiscard]] Group                        Of(std::size_t a_story) const { return a_story < groups.size() ? groups[a_story] : Group{}; }

	private:
		struct Player
		{
			std::uint32_t             turn = 0;
			bool                      said = false;
			std::vector<std::uint8_t> own;
			std::vector<bool>         with;
		};

		[[nodiscard]] bool Walked(std::size_t a_story, std::uint8_t a_side, const std::function<bool(const SideMark&)>& a_walked) const
		{
			return a_walked && std::ranges::any_of(marks, [&](const SideMark& a_m) {
				return a_m.story == a_story && a_m.kind == (a_side == Side::kSideA ? SideMark::kCommitA : SideMark::kCommitB) && a_walked(a_m);
			});
		}

		void Stand(Player& a_player) const
		{
			if (!a_player.said) {
				return;
			}
			for (std::size_t story = 0; story < groups.size(); ++story) {
				const auto own = a_player.own[story];
				const auto group = groups[story];
				// one who was with the group on the side it left (or is on its way, Say) is with it still: their game makes the change next
				a_player.with[story] = own == Side::kNoSide || own == Side::kBothSides || group.side == Side::kBothSides || own == group.side ||
				                       (group.side != Side::kNoSide && a_player.with[story]);
			}
		}

		std::vector<SideMark>                                        marks;
		std::vector<Group>                                           groups;
		std::unordered_map<std::uint32_t, std::set<std::uint8_t>>    quests;   // the stories each is of
		std::map<std::uint32_t, Player>                              players;
		std::set<std::pair<std::size_t, std::uint32_t>>              asked;    // story, player
		bool                                                         hostSaid = false;
	};
}
