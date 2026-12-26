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
	// along. An oath or a change counts once the stage that makes it is reported too (Commit), so the group is never on a side
	// whose oath nobody's game can make. Nobody else's word moves it: a friend whose world was on a side before, or who comes
	// second, stands apart, and the story is their own until their side and the group's are the same.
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
			if (a_rows.first && a_rows.marks.empty()) {
				split.clear();  // the rule is off
			}
			split.resize((std::max)(split.size(), groups.size()));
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
			changers.clear();
			std::ranges::fill(groups, Group{});
			for (auto& [id, player] : players) {
				// an oath given before is of the world before, and is no oath in this one: the host may have loaded to undo it
				player.current = false;
				for (auto& at : player.stories) {
					at = { .own = at.own };
				}
			}
		}

		// Nothing of any session.
		void Clear()
		{
			*this = {};
		}

		void Left(std::uint32_t a_player) { players.erase(a_player); }

		// A game's word on its own world. True: the group's side is another now, so everyone is to hear theirs. a_oldWorld: it
		// has not heard yet that the host's world is new. a_walked: whether the session's word has a mark's stage (an oath
		// refused is not in it).
		bool Say(std::uint32_t a_player, const Protocol::OwnSides& a_said, bool a_host, bool a_oldWorld = false, const std::function<bool(const SideMark&)>& a_walked = {})
		{
			auto&      player = players[a_player];
			const bool news = !a_said.base && player.said;
			player.turn = a_said.turn;
			player.said = true;
			player.current = !a_oldWorld;
			player.stories.resize(groups.size());
			bool       changed = false;
			const auto splitBefore = split;
			for (std::size_t story = 0; story < groups.size(); ++story) {
				const auto it = std::ranges::find(a_said.sides, static_cast<std::uint8_t>(story), &Protocol::OwnSide::story);
				const auto side = it == a_said.sides.end() ? static_cast<std::uint8_t>(Side::kNoSide) : it->side;
				auto&      at = player.stories[story];
				auto&      group = groups[story];
				const auto before = std::exchange(at.own, side);
				if (side != before) {
					at.sworn = news && before == Side::kNoSide && OneOfTwo(side);
					at.moved = news && !a_oldWorld && OneOfTwo(before) && side == Other(before);
					at.words = 0;
					at.kept.clear();
				}
				if (hostSaid && at.sworn) {
					++at.words;
				}
				if (a_host && a_said.base && group.side == Side::kNoSide && side != Side::kNoSide) {
					group = { side, Side::kNoSide, 0 };
					changed = true;
				}
				// the other side's oath, by one who was on none: a second oath, and the story is their own from here on. But where
				// the group swore that one itself and changed sides later, they are only on its way, and the change comes next
				if (OneOfTwo(side) && side == Other(group.side) && before != group.side && before != side &&
					!(news && hostSaid && before == Side::kNoSide && Walked(story, side, a_walked))) {
					at.with = false;
				}
			}
			if (a_host && !hostSaid) {
				hostSaid = true;
				changed = true;  // those who spoke before it wait for their answer
			}
			StandAll();
			return changed || (hostSaid && split != splitBefore);  // the first apart in a story: its leaders are each world's own now
		}

		// A stage a player reports: whether it makes the oath or the change of sides their game said just before, and the group's
		// side is another by it. A friend changes the group's side once in a story, until the host's next world.
		bool Commit(std::uint32_t a_player, std::uint32_t a_quest, std::uint16_t a_stage, bool a_host)
		{
			const auto it = players.find(a_player);
			if (it == players.end() || !it->second.current || !hostSaid) {
				return false;
			}
			bool changed = false;
			for (const auto& m : marks) {
				if (m.questId != a_quest || m.stage != a_stage || m.story >= it->second.stories.size()) {
					continue;
				}
				auto&      at = it->second.stories[m.story];
				auto&      group = groups[m.story];
				const auto side = CommitOf(m.kind);
				const auto to = ChangeOf(m.kind);
				if (side != Side::kNoSide && at.sworn && at.own == side && group.side == Side::kNoSide) {
					group = { side, Side::kNoSide, a_player };
				} else if (to != Side::kNoSide && at.moved && at.with && at.own == to && group.side == Other(to)) {
					at.moved = false;
					if (!a_host && !changers.insert({ m.story, a_player }).second) {
						at.with = false;  // theirs alone from here on, and they are told
						changed = true;
						continue;
					}
					group = { to, Other(to), a_player };
				} else {
					continue;
				}
				changed = true;
				std::erase_if(asked, [&](const auto& a_ask) { return a_ask.first == m.story; });  // the crown may come up now, or again
			}
			if (changed) {
				StandAll();
			}
			return changed;
		}

		// ... one reported while the host was loading: dropped with all of the world before, but an oath given then is of no world
		// that is gone. It is kept, and heard (Ripe) once the host's world and that player's game have spoken.
		struct Oath
		{
			std::uint32_t player = 0;
			std::uint32_t quest = 0;
			std::uint16_t stage = 0;
			bool operator==(const Oath&) const = default;
		};
		void Keep(std::uint32_t a_player, std::uint32_t a_quest, std::uint16_t a_stage)
		{
			const auto it = players.find(a_player);
			for (const auto& m : marks) {
				if (it == players.end() || m.questId != a_quest || m.stage != a_stage || m.story >= it->second.stories.size()) {
					continue;
				}
				auto&      at = it->second.stories[m.story];
				const Oath oath{ a_player, a_quest, a_stage };
				if (at.sworn && CommitOf(m.kind) == at.own && !std::ranges::contains(at.kept, oath)) {
					at.kept.push_back(oath);  // at most one for each mark
				}
			}
		}
		[[nodiscard]] std::vector<Oath> Ripe()
		{
			std::vector<Oath> out;
			for (auto& [id, player] : players) {
				for (auto& at : player.stories) {
					if (hostSaid && player.current && !at.kept.empty()) {
						out.insert(out.end(), at.kept.begin(), at.kept.end());
						at.kept.clear();
					}
				}
			}
			return out;
		}

		// Whether the host's world has said its side: until then nobody else can be told how they stand.
		[[nodiscard]] bool Known() const { return hostSaid; }

		// What a player is told: none before they said their own (in the host's world as it is), and none between their oath and its stage.
		[[nodiscard]] std::optional<Protocol::Sides> For(std::uint32_t a_player) const
		{
			const auto it = players.find(a_player);
			if (it == players.end() || !it->second.said || !it->second.current || !hostSaid) {
				return std::nullopt;
			}
			Protocol::Sides out{ .turn = it->second.turn };
			for (std::size_t story = 0; story < groups.size() && story < it->second.stories.size(); ++story) {
				const auto& at = it->second.stories[story];
				if (Unsettled(at, groups[story])) {
					return std::nullopt;
				}
				if (groups[story].side != Side::kNoSide || !at.with || split[story]) {
					out.sides.push_back({ static_cast<std::uint8_t>(story), groups[story].side, !at.with, groups[story].by, split[story] });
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
			const auto& stories = it->second.stories;
			if (std::ranges::any_of(quest->second, [&](std::uint8_t a_story) { return Unsettled(stories[a_story], groups[a_story]); })) {
				return Word::kWait;
			}
			return std::ranges::all_of(quest->second, [&](std::uint8_t a_story) { return stories[a_story].with; }) ? Word::kTaken : Word::kRefused;
		}

		// A player is about to choose: whether everyone is told (once for each player, until the group's side is another).
		[[nodiscard]] bool Ask(std::uint32_t a_player, const Protocol::SideAsk& a_ask)
		{
			const auto it = players.find(a_player);
			if (a_ask.story >= groups.size() || it == players.end() || !it->second.said || !it->second.stories[a_ask.story].with ||
				a_ask.crown != OneOfTwo(groups[a_ask.story].side) || groups[a_ask.story].side == Side::kBothSides) {
				return false;
			}
			return asked.insert({ a_ask.story, a_player }).second;
		}

		[[nodiscard]] const std::vector<SideMark>& Marks() const { return marks; }
		[[nodiscard]] Group                        Of(std::size_t a_story) const { return a_story < groups.size() ? groups[a_story] : Group{}; }

	private:
		struct At
		{
			std::uint8_t      own = Side::kNoSide;
			bool              with = false;
			bool              sworn = false;  // that side was sworn in this session, in the host's world as it is
			bool              moved = false;  // ... changed to, and its stage not reported yet
			std::uint8_t      words = 0;      // how often it was said since the host's world was known
			std::vector<Oath> kept;
		};
		struct Player
		{
			std::uint32_t   turn = 0;
			bool            said = false;
			bool            current = false;  // ... since its game heard of the host's world
			std::vector<At> stories;
		};

		[[nodiscard]] static constexpr std::uint8_t CommitOf(std::uint8_t a_kind)
		{
			return a_kind == SideMark::kCommitA ? Side::kSideA : a_kind == SideMark::kCommitB ? Side::kSideB : Side::kNoSide;
		}
		[[nodiscard]] static constexpr std::uint8_t ChangeOf(std::uint8_t a_kind)
		{
			return a_kind == SideMark::kToA ? Side::kSideA : a_kind == SideMark::kToB ? Side::kSideB : Side::kNoSide;
		}

		// Sworn, and the stage that makes it so is still to come: how they stand is not known. Said twice with no stage: they
		// are told as it is, so nobody waits for good.
		[[nodiscard]] static bool Unsettled(const At& a_at, const Group& a_group)
		{
			return a_at.sworn && OneOfTwo(a_at.own) && a_group.side == Side::kNoSide && a_at.words <= 1;
		}

		[[nodiscard]] bool Walked(std::size_t a_story, std::uint8_t a_side, const std::function<bool(const SideMark&)>& a_walked) const
		{
			return a_walked && std::ranges::any_of(marks, [&](const SideMark& a_m) {
				return a_m.story == a_story && a_m.kind == (a_side == Side::kSideA ? SideMark::kCommitA : SideMark::kCommitB) && a_walked(a_m);
			});
		}

		void StandAll()
		{
			for (auto& [id, player] : players) {
				if (!player.said) {
					continue;
				}
				player.stories.resize(groups.size());
				for (std::size_t story = 0; story < groups.size(); ++story) {
					auto&      at = player.stories[story];
					const auto group = groups[story];
					// one who was with the group on the side it left (or is on its way, Say) is with it still: their game makes the change next
					at.with = at.own == Side::kNoSide || at.own == Side::kBothSides || group.side == Side::kBothSides || at.own == group.side ||
					          (group.side != Side::kNoSide && at.with);
					if (hostSaid && !at.with && !Unsettled(at, group)) {
						split[story] = true;
					}
				}
			}
		}

		std::vector<SideMark>                                        marks;
		std::vector<Group>                                           groups;
		// Somebody stood apart in the story. It stays so when they have left or are on the group's side: what the one side's end
		// killed in one world would else die in the others from then on (src/game/StoryLives.h).
		std::vector<bool>                                            split;
		std::unordered_map<std::uint32_t, std::set<std::uint8_t>>    quests;   // the stories each is of
		std::map<std::uint32_t, Player>                              players;
		std::set<std::pair<std::size_t, std::uint32_t>>              asked;    // story, player
		std::set<std::pair<std::size_t, std::uint32_t>>              changers;  // ... who changed the group's side there
		bool                                                         hostSaid = false;
	};
}
