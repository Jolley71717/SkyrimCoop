#pragma once

#include "SideBook.h"
#include "game/QuestRules.h"
#include "game/StoryLives.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

// The stories with two sides (docs/DESIGN.md, "One side for the group"), and what a game does by the group's side. No game
// here: tests/SideTests.cpp.
namespace SideRules
{
	// The stories of the game and its add-ons, by their number in a session. Those found in mods (SideScripts.h) come after.
	enum Story : std::uint8_t
	{
		kCivilWar = 0,   // A: the Imperial Legion, B: the Stormcloaks
		kDawnguard = 1,  // A: the vampires of Volkihar, B: the Dawnguard
		kThirsk = 2,     // A: the Nords, B: the rieklings
		kStories = 3,
	};

	struct NamedMark
	{
		std::uint8_t     story;
		std::uint8_t     kind;
		std::uint16_t    stage;
		std::string_view quest;  // its editor id
	};

	// Read from the quests' own scripts. CW01A and CW01B are the oaths: stage 200 of one fails the other at 999 (each through
	// CW's PlayerTookOath). In CW02A and CW02B the Jagged Crown is found at 180 and can be brought to the other side at 220.
	// DLC1VQ02 parts at Harkon's offer (its 15): 40 (his blood taken) or 30 (refused), one script's two ways out. 180 is the end of
	// the lesson he gives after 40 (DLC1VampireTutorial, which only 40 begins, sets it), and 30 ends the quest itself, so no
	// world of the game's own has 30 and 180. Stage 20 of DLC2MH01 and 35 of DLC2MH02 each set the other quest's 205, which stops it.
	inline constexpr auto NAMED_MARKS = std::to_array<NamedMark>({
		{ kCivilWar, SideMark::kNotice, 160, "CW01A" },
		{ kCivilWar, SideMark::kNotice, 160, "CW01B" },
		{ kCivilWar, SideMark::kCommitA, 200, "CW01A" },
		{ kCivilWar, SideMark::kCommitB, 200, "CW01B" },
		{ kCivilWar, SideMark::kBringA, 200, "CW01A" },
		{ kCivilWar, SideMark::kBringB, 200, "CW01B" },
		{ kCivilWar, SideMark::kCrown, 180, "CW02A" },
		{ kCivilWar, SideMark::kCrown, 180, "CW02B" },
		{ kCivilWar, SideMark::kToB, 220, "CW02A" },
		{ kCivilWar, SideMark::kToA, 220, "CW02B" },
		{ kDawnguard, SideMark::kNotice, 15, "DLC1VQ02" },
		{ kDawnguard, SideMark::kCommitA, 40, "DLC1VQ02" },
		{ kDawnguard, SideMark::kCommitA, 180, "DLC1VQ02" },
		{ kDawnguard, SideMark::kCommitB, 30, "DLC1VQ02" },
		{ kThirsk, SideMark::kNotice, 30, "DLC2MH02" },
		{ kThirsk, SideMark::kCommitA, 20, "DLC2MH01" },
		{ kThirsk, SideMark::kCommitB, 35, "DLC2MH02" },
		{ kThirsk, SideMark::kBringA, 20, "DLC2MH01" },
		{ kThirsk, SideMark::kBringB, 35, "DLC2MH02" },
	});

	// The story a quest of the game or its add-ons is of, by its name: both sides' own and what they have in common.
	[[nodiscard]] inline std::optional<std::uint8_t> StoryOf(std::string_view a_name)
	{
		const auto starts = [&](std::string_view a_with) { return a_name.size() >= a_with.size() && QuestRules::SameName(a_name.substr(0, a_with.size()), a_with); };
		if (starts("CW")) {
			return kCivilWar;
		}
		if (starts("DLC1VampireBaseIntro") || starts("DLC1HunterBase") || starts("DLC1RH0") || starts("DLC1RV") || starts("DLC1VQElder")) {
			return kDawnguard;
		}
		if (starts("DLC1VQ0") && a_name.size() > 7 && a_name[7] >= '2') {  // 00 and 01 are before the choice
			return kDawnguard;
		}
		if (starts("DLC2MH0")) {
			return kThirsk;
		}
		return std::nullopt;
	}

	// The marks of the game's own stories. a_quests: the name and the id of each shared quest and radiant job of the game
	// and its add-ons in this load order. A story whose commits are not both there is left out: a side nobody can take.
	[[nodiscard]] inline std::vector<SideMark> MarksOf(const std::vector<std::pair<std::string_view, std::uint32_t>>& a_quests)
	{
		std::vector<SideMark> out;
		for (const auto& [name, id] : a_quests) {
			if (const auto story = StoryOf(name)) {
				out.push_back({ *story, SideMark::kPart, 0, id });
			}
		}
		for (const auto& mark : NAMED_MARKS) {
			const auto it = std::ranges::find_if(a_quests, [&](const auto& a_q) { return QuestRules::SameName(a_q.first, mark.quest); });
			if (it != a_quests.end()) {
				out.push_back({ mark.story, mark.kind, mark.stage, it->second });
			}
		}
		for (std::uint8_t story = 0; story < kStories; ++story) {
			const auto has = [&](std::uint8_t a_kind) { return std::ranges::any_of(out, [&](const SideMark& a_m) { return a_m.story == story && a_m.kind == a_kind; }); };
			if (!has(SideMark::kCommitA) || !has(SideMark::kCommitB)) {
				std::erase_if(out, [&](const SideMark& a_m) { return a_m.story == story; });
			}
		}
		return out;
	}

	// A game's side of it: what its own world is on, what it heard of the group, and which quests that makes its own.
	class SideWatch
	{
	public:
		static constexpr auto SAY_AGAIN = std::chrono::seconds{ 10 };
		// How long the group's side must stand before our player's oath to it is made here. In a tie with the host's own player a
		// friend's oath is the group's for a moment: until the host's game heard it, and its own word came back.
		static constexpr auto SETTLE = std::chrono::seconds{ 2 };

		// The session's stories (kSideRows; the host's own). A set begun again: everything is asked anew.
		void Rows(const Protocol::SideRows& a_rows)
		{
			if (a_rows.first) {
				// Whoever stands apart stays so until the new set is answered; with no stories in it (the host turned the rule
				// off) for the whole session: the group's side is not made in their world for a switch in a menu.
				kept = ApartQuests();
				marks.clear();
				group.clear();
				since.clear();
			}
			if (marks.size() + a_rows.marks.size() <= Protocol::MAX_SESSION_SIDE_MARKS) {
				marks.insert(marks.end(), a_rows.marks.begin(), a_rows.marks.end());
			}
			own.assign(Stories(marks), Side::kNoSide);
			before.assign(own.size(), Side::kNoSide);
			told.clear();
			comes.clear();
			proof.clear();
			heard = false;
			base = true;
		}

		// Our world is another (a load, a welcome, the host's reset): its sides are its past.
		void NewWorld() { base = true; }

		// Nothing of any session. The count goes on, so no answer of an old one is taken for one of the next.
		void Clear()
		{
			const auto kept = turn;
			*this = {};
			turn = answered = kept;
		}

		// Once a frame, before anything of the quests is said: our word, when there is one to say.
		template <class Done>
		[[nodiscard]] std::optional<Protocol::OwnSides> Step(Done&& a_done, std::chrono::steady_clock::time_point a_now)
		{
			if (marks.empty()) {
				base = false;
				proof.clear();
				answered = turn;
				return std::nullopt;
			}
			Protocol::OwnSides said{ .base = base };
			bool               changed = base;
			for (std::size_t story = 0; story < own.size(); ++story) {
				const auto side = OwnSide(marks, static_cast<std::uint8_t>(story), a_done);
				const auto was = std::exchange(own[story], side);
				if (side != was && !std::exchange(changed, true)) {
					proof.clear();
				}
				if (side != was && !base) {
					Prove(static_cast<std::uint8_t>(story), was, side, a_done);
				}
				if (side != Side::kNoSide) {
					said.sides.push_back({ static_cast<std::uint8_t>(story), side });
				}
			}
			if (!changed) {
				if (answered == turn || a_now - saidAt < SAY_AGAIN) {
					return std::nullopt;
				}
				said.base = saidBase;  // no answer: the word was past the server's budget, or the host's world is not known yet
			}
			if (base) {
				proof.clear();
			}
			base = false;
			saidBase = said.base;
			saidAt = a_now;
			said.turn = ++turn;
			return said;
		}

		// The stages that make what our last word says (an oath, a change of sides by one who is with the group): reported right
		// behind it, each time it is said, as the server takes a side only with its stage.
		[[nodiscard]] const std::vector<SideMark>& Proof() const { return proof; }

		// What our player is to be told of the group's word.
		struct News
		{
			std::vector<Protocol::GroupSide> chosen;  // a player brought the group to this side just now
			std::vector<Protocol::GroupSide> apart;   // ours is the other side
			std::vector<Protocol::GroupSide> alone;   // ours is one, and the group has none
			std::vector<Protocol::GroupSide> sworn;   // our world has come to the side the group has: a joiner's oath, made here
		};

		News Heard(const Protocol::Sides& a_sides, std::chrono::steady_clock::time_point a_now)
		{
			News news;
			if (a_sides.turn != turn || base) {
				return news;  // of before our last word: its answer comes
			}
			const bool first = !std::exchange(heard, true);
			answered = turn;
			kept.clear();
			proof.clear();
			for (const auto& now : a_sides.sides) {
				const auto last = std::ranges::find(group, now.story, &Protocol::GroupSide::story);
				const auto was = last == group.end() ? static_cast<std::uint8_t>(Side::kNoSide) : last->side;
				if (!now.apart) {
					std::erase_if(told, [&](const auto& a_told) { return a_told.first == now.story; });  // apart again is news again
				} else if (now.side == Side::kNoSide && told.insert({ now.story, now.side }).second) {
					news.alone.push_back(now);
				}
				if (now.side != was || !since.contains(now.story)) {
					since[now.story] = a_now;
				}
				if (!OneOfTwo(now.side) || now.story >= own.size()) {
					continue;
				}
				if (now.apart) {
					if (told.insert({ now.story, now.side }).second) {
						news.apart.push_back(now);
					}
				} else if (now.by != 0 && now.side != was && !first) {
					news.chosen.push_back(now);
					if (own[now.story] != now.side) {
						comes.insert(now.story);  // told now: their own oath, made here next, is no other news
					}
				} else if (now.side == was && !saidBase && own[now.story] == now.side && before[now.story] != now.side) {
					if (comes.erase(now.story) == 0) {
						news.sworn.push_back(now);
					}
				}
			}
			group = a_sides.sides;
			before = own;
			return news;
		}

		// Our last word has no answer yet: how we stand is not known, and nothing of these stories is made here meanwhile.
		[[nodiscard]] bool Waits(std::uint32_t a_quest) const { return (base || answered != turn) && Has(a_quest); }
		[[nodiscard]] bool Waits() const { return !marks.empty() && (base || answered != turn); }

		// The quest is of a story whose other side the group took: our player's own.
		[[nodiscard]] bool Apart(std::uint32_t a_quest) const
		{
			return kept.contains(a_quest) || std::ranges::any_of(group, [&](const Protocol::GroupSide& a_g) {
				return a_g.apart && std::ranges::any_of(marks, [&](const SideMark& a_m) { return a_m.story == a_g.story && a_m.questId == a_quest; });
			});
		}
		[[nodiscard]] std::set<std::uint32_t> ApartQuests() const
		{
			std::set<std::uint32_t> out = kept;
			for (const auto& m : marks) {
				if (Apart(m.questId)) {
					out.insert(m.questId);
				}
			}
			return out;
		}
		// Whose the quest's story is, for the leaders it holds (StoryLives.h).
		[[nodiscard]] StoryLives::Whose WhoseIs(std::uint32_t a_quest) const
		{
			if (kept.contains(a_quest) || std::ranges::any_of(group, [&](const Protocol::GroupSide& a_g) {
					return (a_g.split || a_g.apart) && std::ranges::any_of(marks, [&](const SideMark& a_m) { return a_m.story == a_g.story && a_m.questId == a_quest; });
				})) {
				return StoryLives::Whose::kWorlds;
			}
			return Waits(a_quest) ? StoryLives::Whose::kUnknown : StoryLives::Whose::kSession;
		}
		// Our player is on the side the group has in every story of the quest: what the story did in our world it did in the session's.
		[[nodiscard]] bool Together(std::uint32_t a_quest) const
		{
			return !kept.contains(a_quest) && !Waits(a_quest) && std::ranges::none_of(marks, [&](const SideMark& a_m) {
				if (a_m.questId != a_quest) {
					return false;  // (asked of every NPC here, each tick)
				}
				const auto side = SideOf(a_m.story);
				return (side == Side::kNoSide || a_m.story >= own.size() || own[a_m.story] != side ||
					std::ranges::any_of(group, [&](const Protocol::GroupSide& a_g) { return a_g.story == a_m.story && a_g.apart; }));
			});
		}
		[[nodiscard]] bool AnyApart() const { return !Waits() && std::ranges::any_of(group, &Protocol::GroupSide::apart); }

		// Our player is on no side of a story the group chose in, and this quest holds the oath: it is taken here at its own
		// stage, with all the game does there (the other side's quest closed among it).
		[[nodiscard]] bool Brings(std::uint32_t a_quest) const
		{
			return std::ranges::any_of(marks, [&](const SideMark& a_m) {
				return a_m.questId == a_quest && (a_m.kind == SideMark::kBringA || a_m.kind == SideMark::kBringB) && own[a_m.story] == Side::kNoSide &&
				       OneOfTwo(SideOf(a_m.story));
			});
		}
		// ... but not before the group's side has stood a moment (SETTLE): until then everything of that story waits, as the oath's
		// own next quests come right behind it.
		[[nodiscard]] bool Settles(std::uint32_t a_quest, std::chrono::steady_clock::time_point a_now) const
		{
			return std::ranges::any_of(marks, [&](const SideMark& a_m) {
				if (a_m.questId != a_quest || own[a_m.story] != Side::kNoSide || !OneOfTwo(SideOf(a_m.story))) {
					return false;
				}
				const auto it = since.find(a_m.story);
				return it == since.end() || a_now - it->second < SETTLE;
			});
		}
		// ... and what of that quest was before the oath is passed over (a_stage), as our player never walked it.
		[[nodiscard]] bool Oath(std::uint32_t a_quest, std::uint16_t a_stage) const
		{
			return std::ranges::any_of(marks, [&](const SideMark& a_m) {
				return a_m.questId == a_quest && (a_m.kind == SideMark::kBringA || a_m.kind == SideMark::kBringB) && a_m.stage == a_stage;
			});
		}

		// The stage makes the side our player is on already, by another way than theirs: in a quest that never began here it is
		// passed over (a crown handed over to their side by a group that was on the other).
		[[nodiscard]] bool Already(std::uint32_t a_quest, std::uint16_t a_stage) const
		{
			return std::ranges::any_of(marks, [&](const SideMark& a_m) {
				return a_m.questId == a_quest && a_m.stage == a_stage &&
				       ((a_m.kind == SideMark::kToA && own[a_m.story] == Side::kSideA) || (a_m.kind == SideMark::kToB && own[a_m.story] == Side::kSideB));
			});
		}

		// Our player came to this stage by themselves: whether everyone is to know that they are about to choose.
		[[nodiscard]] std::optional<Protocol::SideAsk> Asks(std::uint32_t a_quest, std::uint16_t a_stage) const
		{
			for (const auto& m : marks) {
				if (m.questId != a_quest || m.stage != a_stage || (m.kind != SideMark::kNotice && m.kind != SideMark::kCrown)) {
					continue;
				}
				const auto side = SideOf(m.story);
				const bool crown = m.kind == SideMark::kCrown;
				if (crown ? OneOfTwo(side) && own[m.story] == side : side == Side::kNoSide && own[m.story] == Side::kNoSide) {
					return Protocol::SideAsk{ 0, m.story, crown };
				}
			}
			return std::nullopt;
		}

		[[nodiscard]] std::uint8_t                 SideOf(std::uint8_t a_story) const
		{
			const auto it = std::ranges::find(group, a_story, &Protocol::GroupSide::story);
			return it == group.end() ? static_cast<std::uint8_t>(Side::kNoSide) : it->side;
		}
		[[nodiscard]] const std::vector<SideMark>&            Marks() const { return marks; }
		[[nodiscard]] const std::vector<std::uint8_t>&        Own() const { return own; }
		[[nodiscard]] const std::vector<Protocol::GroupSide>& Group() const { return group; }
		// The quest a story's side is named by, where it is a mod's: the one its commit is in.
		[[nodiscard]] std::uint32_t QuestOf(std::uint8_t a_story, std::uint8_t a_side) const
		{
			const auto it = std::ranges::find_if(marks, [&](const SideMark& a_m) { return a_m.story == a_story && a_m.kind == (a_side == Side::kSideA ? SideMark::kCommitA : SideMark::kCommitB); });
			return it == marks.end() ? 0u : it->questId;
		}

	private:
		template <class Done>
		void Prove(std::uint8_t a_story, std::uint8_t a_was, std::uint8_t a_side, Done&& a_done)
		{
			const auto theirs = SideOf(a_story);
			const bool oath = a_was == Side::kNoSide && theirs == Side::kNoSide;
			const bool change = OneOfTwo(a_was) && theirs == a_was && a_side == Other(a_was);
			if (!OneOfTwo(a_side) || (!oath && !change)) {
				return;
			}
			const auto a = static_cast<std::uint8_t>(oath ? SideMark::kCommitA : SideMark::kToA);
			const auto b = static_cast<std::uint8_t>(oath ? SideMark::kCommitB : SideMark::kToB);
			for (const auto& m : marks) {
				if (m.story == a_story && m.kind == (a_side == Side::kSideA ? a : b) && a_done(m.questId, m.stage)) {
					proof.push_back(m);
				}
			}
		}
		[[nodiscard]] bool Has(std::uint32_t a_quest) const { return std::ranges::contains(marks, a_quest, &SideMark::questId); }

		std::vector<SideMark>                          marks;
		std::vector<std::uint8_t>                      own;
		std::vector<Protocol::GroupSide>               group;  // as last heard
		std::map<std::uint8_t, std::chrono::steady_clock::time_point> since;  // when the group's side in a story came to be what it is
		std::vector<std::uint8_t>                      before;  // our own as the last answer came
		std::vector<SideMark>                          proof;
		std::set<std::uint8_t>                         comes;   // stories our player was told of, their own part in it to come
		std::set<std::uint32_t>                        kept;    // our player's own though the stories are not known now
		std::set<std::pair<std::uint8_t, std::uint8_t>> told;   // story and the group's side our player was told they are apart from
		std::uint32_t                                  turn = 0;
		std::uint32_t                                  answered = 0;
		std::chrono::steady_clock::time_point          saidAt{};
		bool                                           saidBase = false;
		bool                                           base = false;
		bool                                           heard = false;  // an answer since the rows came
	};
}
