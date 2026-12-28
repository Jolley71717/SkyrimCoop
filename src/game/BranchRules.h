#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// A stage whose fragment asks this world a question and sets one of two others by the answer (docs/DESIGN.md, "The peace talks").
// Every game of a session makes that stage, and each would answer for itself: a friend whose world answers otherwise has both
// stages, both scenes at once, and says both to everybody. So one game answers, the one whose player did what the answer goes by, and
// in the others what the fragment would set and start is left out; they make what the session was told, and start its scene.
//
// Rows, by hand: that a script sets a stage by a condition is no sign, as most such conditions are meant for each world, and which
// scene stands for which answer is not in the script either. No game here: tests/BranchTests.cpp.
namespace BranchRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	struct Side
	{
		std::uint16_t                stage = 0;
		std::array<std::uint32_t, 2> scenes{};  // the fragment starts one of these with it; the same place in the other side is its counterpart
	};
	struct Row
	{
		std::string_view             editorId;
		std::uint16_t                asks = 0;
		std::array<Side, 2>          sides{};
		std::array<std::uint16_t, 3> by{};  // whose player did one of these answers
		std::uint16_t                over = 0;  // done: the scene had its end, and no answer is owed any more. 0: none
	};

	// Season Unending (MQ302). 150: who is angry at the first bargain, Tullius (151) or Ulfric (152), each with a scene for a player who is
	// not of the Stormcloaks and one for a player who is; 180: who asks for more, the Empire (181) or the Stormcloaks (182), whose own
	// fragments start the scene. Both go by the side of the war its player is on and by a tally each game keeps: what was
	// bargained so far, and at its beginning who holds what in that world. The bargain is 141, 142 or 143, a line our player picks.
	inline constexpr std::array ROWS{
		Row{ "MQ302", 150, { { { 151, { 0x04BA00, 0x04BA01 } }, { 152, { 0x04BA03, 0x04BA04 } } } }, { 141, 142, 143 }, 160 },
		Row{ "MQ302", 180, { { { 181 }, { 182 } } }, { 141, 142, 143 } },
	};

	// Nobody answers: whoever bargained left, or loaded a save. The host's game does then, and any other once that is silent too.
	inline constexpr auto HOST_ANSWERS = 10s;
	inline constexpr auto ANYBODY_ANSWERS = 25s;
	inline constexpr auto SCENE_AFTER = 1s;     // the fragment calls for its scene right after the stage
	inline constexpr auto STAGE_WITHIN = 30s;   // the session's stage is made here within this, or its scene begins without it

	[[nodiscard]] inline bool Same(std::string_view a_a, std::string_view a_b)
	{
		return std::ranges::equal(a_a, a_b, [](unsigned char a_x, unsigned char a_y) { return std::tolower(a_x) == std::tolower(a_y); });
	}

	// Whether our world has the other answer already: two players bargained in one moment, or one did the council before the others. The
	// session's is not made on top, as the second one's own fragment would start a second scene. a_done(editorId, stage): done here.
	template <class Done>
	[[nodiscard]] bool OtherAnswer(std::string_view a_editorId, std::uint16_t a_stage, Done&& a_done)
	{
		for (const auto& row : ROWS) {
			for (std::size_t s = 0; s < 2; ++s) {
				if (row.sides[s].stage == a_stage && Same(row.editorId, a_editorId)) {
					return a_done(row.editorId, row.sides[1 - s].stage);
				}
			}
		}
		return false;
	}

	// What is owed here for a fragment that was left out.
	struct Due
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;  // to be set: our game answers. 0: the session's is made as any stage is
		std::uint32_t    scene = 0;  // to be started. 0: none
	};

	class Branches
	{
	public:
		// The session's word made here, before the game says that the stage is done; and a stage the game says is done.
		void Made(std::string_view a_editorId, std::uint16_t a_stage) { Bargain(a_editorId, a_stage, [](One& a_one, std::size_t a_i) { a_one.made[a_i] = true; }); }
		void Did(std::string_view a_editorId, std::uint16_t a_stage)
		{
			Bargain(a_editorId, a_stage, [](One& a_one, std::size_t a_i) { a_one.ours = a_one.ours || !a_one.made[a_i]; });
		}
		// The session has it. The first one said stands.
		void Said(std::string_view a_editorId, std::uint16_t a_stage)
		{
			if (const auto at = Find(a_editorId, a_stage); at && !all[at->row].said) {
				all[at->row].said = at->side;
			}
		}

		// Whether the fragment may set the stage, or start the scene. a_others: another player is in the session.
		[[nodiscard]] bool MayStage(std::string_view a_editorId, std::uint16_t a_stage, bool a_others, Clock::time_point a_now)
		{
			const auto at = Find(a_editorId, a_stage);
			if (!at || !a_others) {
				return true;
			}
			auto& one = all[at->row];
			if (one.said ? *one.said == at->side : one.ours) {
				return true;
			}
			one.wants = at->side;
			one.since = one.since.value_or(a_now);
			return false;
		}
		[[nodiscard]] bool MayScene(std::uint32_t a_scene, bool a_others, Clock::time_point a_now)
		{
			for (std::size_t r = 0; a_others && a_scene != 0 && r < ROWS.size(); ++r) {
				for (std::size_t s = 0; s < 2; ++s) {
					const auto& scenes = ROWS[r].sides[s].scenes;
					const auto  it = std::ranges::find(scenes, a_scene);
					if (it == scenes.end()) {
						continue;
					}
					auto& one = all[r];
					if (one.said ? *one.said == s : one.ours) {
						return true;
					}
					one.wants = s;
					one.scene = static_cast<std::size_t>(it - scenes.begin());
					one.since = one.since.value_or(a_now);
					return false;
				}
			}
			return true;
		}

		// Whether a stage done here is said to the others: not one that another player's game answers with.
		[[nodiscard]] bool Tells(std::string_view a_editorId, std::uint16_t a_stage, bool a_others) const
		{
			const auto at = Find(a_editorId, a_stage);
			if (!at || !a_others) {
				return true;
			}
			const auto& one = all[at->row];
			return one.said ? *one.said == at->side : one.ours;
		}

		// a_done(editorId, stage): whether it is done here.
		template <class Done>
		[[nodiscard]] std::vector<Due> Take(bool a_others, bool a_host, Clock::time_point a_now, Done&& a_done)
		{
			std::vector<Due> out;
			for (std::size_t r = 0; r < ROWS.size(); ++r) {
				auto& one = all[r];
				if (!one.since || !one.wants) {
					continue;
				}
				const auto waited = a_now - *one.since;
				if (waited < SCENE_AFTER) {
					continue;
				}
				const bool alone = !one.said && (!a_others || one.ours || waited >= (a_host ? HOST_ANSWERS : ANYBODY_ANSWERS));
				if (!one.said && !alone) {
					continue;
				}
				const auto& row = ROWS[r];
				auto        answer = one.said.value_or(*one.wants);
				const auto  has = [&](std::size_t a_side) { return a_done(row.editorId, row.sides[a_side].stage); };
				if (!has(answer) && has(1 - answer)) {
					answer = 1 - answer;  // our world's answer stands, and its scene
				}
				const auto& side = row.sides[answer];
				const bool  done = has(answer);
				if (!alone && !done && waited < STAGE_WITHIN) {
					continue;
				}
				one.ours = one.ours || alone;
				Due due{ row.editorId, alone && !done ? side.stage : std::uint16_t{ 0 }, one.scene ? side.scenes[*one.scene] : 0u };
				if (row.over != 0 && a_done(row.editorId, row.over)) {
					due = {};  // the talks went on without it: a scene begun now would break into the next one
				}
				one.since.reset();
				one.wants.reset();
				one.scene.reset();
				if (due.stage != 0 || due.scene != 0) {
					out.push_back(due);
				}
			}
			return out;
		}

		// Another session, or none, or the host's world anew: what was said and who bargained is of the one before. What is owed here stays:
		// the stage that asked is done in our world, and nothing else would ever answer it.
		void Parted()
		{
			for (auto& one : all) {
				one.made = {};
				one.ours = false;
				one.said.reset();
			}
		}
		void Clear() { all = {}; }  // our own load: another world

	private:
		struct One
		{
			std::array<bool, 3>              made{};
			bool                             ours = false;
			std::optional<std::size_t>       said;
			std::optional<std::size_t>       wants;  // what our world would answer
			std::optional<std::size_t>       scene;  // which of a side's scenes it called for
			std::optional<Clock::time_point> since;
		};
		struct At
		{
			std::size_t row = 0;
			std::size_t side = 0;
		};

		[[nodiscard]] static std::optional<At> Find(std::string_view a_editorId, std::uint16_t a_stage)
		{
			for (std::size_t r = 0; r < ROWS.size(); ++r) {
				for (std::size_t s = 0; s < 2; ++s) {
					if (ROWS[r].sides[s].stage == a_stage && Same(ROWS[r].editorId, a_editorId)) {
						return At{ r, s };
					}
				}
			}
			return std::nullopt;
		}
		template <class Fn>
		void Bargain(std::string_view a_editorId, std::uint16_t a_stage, Fn&& a_fn)
		{
			for (std::size_t r = 0; r < ROWS.size(); ++r) {
				const auto it = std::ranges::find(ROWS[r].by, a_stage);
				if (it != ROWS[r].by.end() && Same(ROWS[r].editorId, a_editorId)) {
					a_fn(all[r], static_cast<std::size_t>(it - ROWS[r].by.begin()));
				}
			}
		}

		std::array<One, ROWS.size()> all{};
	};
}
