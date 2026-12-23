#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// Sleep and wait together (docs/DESIGN.md, "Sleep and wait together"): the server's book. A player who would sleep or wait
// asks for a number of hours; the hours pass only once every player in the session has agreed and is free, and nobody's
// silence is a yes. One ask at a time. The book decides alone: a game says only what its own player answers and does (whose
// word it is comes from the connection), how long an ask stands is the server's clock, and hours are never more than the ones
// agreed.
//
// asking -> open (everyone agreed and is free: who rests may begin) -> resting (someone's Sleep/Wait menu runs) -> passed
// (the clock's owner moves the session's one clock; the book says who until that game says it did), or ended with no hours.
// Every step has an end in time, so no player is ever left waiting on a game that went quiet.
//
// Free of the game and of the transports: tests/RestTests.cpp.
class RestBook
{
public:
	using Clock = std::chrono::steady_clock;
	using State = Protocol::RestState;
	using Word = Protocol::RestWord;
	using Block = Protocol::RestBlock;

	// To answer an ask, from when it was made (or from when a joiner was added to it).
	static constexpr auto ANSWER_WITHIN = std::chrono::seconds(60);
	// To begin, once everyone has agreed; also how long the hours wait for the last one who agreed to be free.
	static constexpr auto BEGIN_WITHIN = std::chrono::seconds(90);
	// For a rest to be over, from when the first one began (24 hours take the game's menu well under a minute).
	static constexpr auto REST_WITHIN = std::chrono::seconds(180);
	// Others who said they rest too have this long to begin after the first one did.
	static constexpr auto JOIN_WITHIN = std::chrono::seconds(20);
	// The longest an ask stands with nobody resting, whatever its players do. A rest that has begun has its REST_WITHIN even so.
	static constexpr auto ASK_MOST = std::chrono::seconds(300);
	// Someone was no longer free as a rest began: the game had been told "open", and its menu may be up already.
	static constexpr auto BEGIN_GRACE = std::chrono::seconds(3);
	// A game says what keeps its player again every few seconds while an ask stands (src/game/RestRules.h, SELF_AGAIN). One
	// not heard for this long is not known to be free: a loading screen can stop the game's main loop, and the mod with it.
	static constexpr auto SELF_LASTS = std::chrono::seconds(8);
	// The clock's owner has this long to say it moved the clock; no new ask meanwhile.
	static constexpr auto PASS_WITHIN = std::chrono::seconds(60);
	// After an ask of theirs came to nothing, a player asks again no sooner than this, twice as long each time in a row. The
	// first one they give up themselves costs nothing (the hours were wrong).
	static constexpr auto AGAIN_FIRST = std::chrono::seconds(30);
	static constexpr auto AGAIN_MOST = std::chrono::seconds(600);
	// Less than this passed: the menu was opened and shut again.
	static constexpr float LEAST_HOURS = 0.05f;

	struct Out
	{
		std::uint32_t to = 0;  // a player, or 0: everyone
		State         state;
		bool operator==(const Out&) const = default;
	};

	void Joined(std::uint32_t a_player, Clock::time_point a_now)
	{
		players[a_player] = {};
		if (!ask) {
			return;
		}
		// They are asked too, in time to answer. Once the hours run they are only told (no answer counts then), but for a rest
		// that is cancelled: then they are asked like the others.
		Extend(ask->begun ? ask->beforeBegun : ask->deadline, a_now + ANSWER_WITHIN);
		changed = true;
		Judge(a_now);
	}

	void Left(std::uint32_t a_player, Clock::time_point a_now)
	{
		players.erase(a_player);
		if (!ask) {
			return;
		}
		changed = true;
		if (a_player == ask->asker && !ask->begun) {
			End(State::kLeft, a_player, a_now);
			return;
		}
		Judge(a_now);
	}

	// The world is another: an ask that stands ends for all who heard it (nobody else would tell them), and nobody of the old one
	// is in the book any more. What is said of it goes out with the next Take.
	void NewWorld(Clock::time_point a_now)
	{
		if (ask) {
			End(State::kUnused, 0, a_now);
		}
		auto said = std::move(out);
		std::erase_if(said, [](const Out& a_out) { return a_out.state.phase != State::kEnded; });  // no hours of the old world are passed in the new
		Clear();
		out = std::move(said);
	}

	// A new session.
	void Clear()
	{
		players.clear();
		again.clear();
		ask.reset();
		owed.reset();
		out.clear();
		changed = false;
	}

	// Our player would let a_hours pass. With an ask standing: a yes to it when it is for no more hours than these, else
	// nothing (they are asked like anyone).
	void Ask(std::uint32_t a_player, std::uint8_t a_hours, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (who == players.end() || a_hours == 0 || a_hours > Protocol::MAX_REST_HOURS) {
			return;
		}
		if (ask) {
			if (a_player != ask->asker && who->second.word != Word::kYesRest && ask->hours <= a_hours) {
				Answer(a_player, ask->id, Word::kYesRest, a_now);
			}
			return;
		}
		auto& wait = again[a_player];
		auto  until = wait.until;
		if (owed) {
			until = (std::max)(until, owed->until);  // the last hours are still being passed
		}
		if (a_now < until) {
			out.push_back({ a_player, State{ .asker = a_player, .hours = a_hours, .phase = State::kEnded, .end = State::kTooSoon, .seconds = Seconds(until - a_now) } });
			return;
		}
		ask = Standing{ .id = ++lastId, .asker = a_player, .hours = a_hours, .madeAt = a_now, .deadline = a_now + ANSWER_WITHIN };
		for (auto& [id, player] : players) {
			player = Player{ .down = player.down };
		}
		who->second.word = Word::kYesRest;
		changed = true;
		Judge(a_now);
	}

	void Answer(std::uint32_t a_player, std::uint32_t a_ask, Word a_word, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (!ask || a_ask != ask->id || who == players.end() || ask->begun || a_word == Word::kNone) {
			return;  // once the hours run no answer changes them
		}
		if (a_word == Word::kNo) {
			End(a_player == ask->asker ? State::kGivenUp : State::kRefused, a_player, a_now);
			return;
		}
		if (a_player == ask->asker || who->second.word == a_word) {
			return;
		}
		who->second.word = a_word;
		changed = true;
		Judge(a_now);
	}

	// What keeps a_player from it now, by their game's word.
	void Self(std::uint32_t a_player, Block a_block, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (!ask || who == players.end()) {
			return;
		}
		who->second.blockAt = a_now;
		if (std::exchange(who->second.block, a_block) == a_block) {
			return;
		}
		changed = true;
		Judge(a_now);
	}

	// Whether a_player is brought down, by the server's own book (kDowned): over their game's word, an ask standing or not.
	void Down(std::uint32_t a_player, bool a_down, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (who == players.end() || who->second.down == a_down) {
			return;
		}
		who->second.down = a_down;
		changed = ask.has_value();
		Judge(a_now);
	}

	void Begun(std::uint32_t a_player, std::uint32_t a_ask, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (!ask || a_ask != ask->id || who == players.end() || who->second.word != Word::kYesRest || who->second.resting || who->second.done) {
			return;
		}
		if (!ask->open && !ask->begun && a_now >= ask->openUntil) {
			return;  // nobody told them they may
		}
		who->second.resting = true;
		if (!ask->begun) {
			ask->begun = a_now;
			ask->beforeBegun = ask->deadline;
			ask->deadline = a_now + REST_WITHIN;
		}
		changed = true;
	}

	void Done(std::uint32_t a_player, std::uint32_t a_ask, float a_hours, Clock::time_point a_now)
	{
		const auto who = players.find(a_player);
		if (!ask || a_ask != ask->id || who == players.end() || !who->second.resting || !std::isfinite(a_hours)) {
			return;
		}
		who->second.resting = false;
		changed = true;
		if (a_hours >= LEAST_HOURS) {
			who->second.done = true;
			ask->passed = (std::max)(ask->passed, (std::min)(a_hours, static_cast<float>(ask->hours)));
		} else if (ask->passed == 0.0f && std::ranges::none_of(players, [](const auto& a_entry) { return a_entry.second.resting; })) {
			// Opened and shut again: as before it, in what was left of the time to begin.
			ask->begun.reset();
			ask->deadline = ask->beforeBegun;
		}
		Judge(a_now);
	}

	// a_player's game, the clock's owner's, has moved the session's clock.
	void Passed(std::uint32_t a_player, std::uint32_t a_ask)
	{
		if (owed && owed->state.ask == a_ask && owed->state.by == a_player) {
			owed.reset();
		}
	}

	// Once a loop: what time ends, and the clock's owner now (a new one takes over the hours the last one owed).
	void Tick(std::uint32_t a_clockOwner, Clock::time_point a_now)
	{
		clockOwner = a_clockOwner;
		if (ask) {
			Judge(a_now);
			if (ask && a_now >= ask->deadline) {
				changed = true;
				if (ask->passed > 0.0f) {
					Pass(a_now);  // someone's rest never ended here: the hours the others rested count
				} else {
					End(ask->begun || ask->agreed ? State::kUnused : State::kNoAnswer, 0, a_now);
				}
			}
		}
		if (owed) {
			if (a_now >= owed->until) {
				owed.reset();
			} else if (a_clockOwner != 0 && a_clockOwner != owed->state.by) {
				owed->state.by = a_clockOwner;
				out.push_back({ a_clockOwner, owed->state });
			}
		}
	}

	// What goes out: at most one state of the standing ask, and what was said besides.
	[[nodiscard]] std::vector<Out> Take(Clock::time_point a_now)
	{
		if (std::exchange(changed, false) && ask) {
			out.push_back({ 0, Now(a_now) });
		}
		return std::exchange(out, {});
	}

	[[nodiscard]] bool                         Stands() const { return ask.has_value(); }
	[[nodiscard]] std::optional<std::uint32_t> Owes() const { return owed ? std::optional{ owed->state.by } : std::nullopt; }

private:
	struct Player
	{
		Word  word = Word::kNone;
		Block block = Block::kUnknown;
		Clock::time_point blockAt{};
		bool  down = false;
		bool  resting = false;
		bool  done = false;
	};

	struct Standing
	{
		std::uint32_t                    id = 0;
		std::uint32_t                    asker = 0;
		std::uint8_t                     hours = 0;
		Clock::time_point                madeAt{};
		Clock::time_point                deadline{};
		Clock::time_point                beforeBegun{};  // the deadline before the rest began, for one cancelled at once
		Clock::time_point                openUntil{};
		bool                             agreed = false;   // everyone has said yes
		bool                             open = false;     // ... and was free when last looked at
		bool                             timed = false;    // BEGIN_WITHIN was given (once an ask, so nobody holds it open)
		std::optional<Clock::time_point> begun;
		float                            passed = 0.0f;
	};

	struct Again
	{
		Clock::time_point until{};
		int               misses = 0;
		bool              corrected = false;  // gave one up themselves at no cost, to ask for other hours; once until hours pass
	};

	struct Owed
	{
		State             state;
		Clock::time_point until{};
	};

	[[nodiscard]] static std::uint16_t Seconds(Clock::duration a_left)
	{
		const auto seconds = std::chrono::ceil<std::chrono::seconds>(a_left).count();
		return static_cast<std::uint16_t>(std::clamp<long long>(seconds, 0, 0xFFFF));
	}

	void Extend(Clock::time_point& a_deadline, Clock::time_point a_to) const { a_deadline = (std::min)((std::max)(a_deadline, a_to), ask->madeAt + ASK_MOST); }

	[[nodiscard]] static Block BlockOf(const Player& a_player) { return a_player.down ? Block::kDown : a_player.block; }

	void Judge(Clock::time_point a_now)
	{
		if (!ask) {
			return;
		}
		if (ask->begun) {
			const bool resting = std::ranges::any_of(players, [](const auto& a_entry) { return a_entry.second.resting; });
			const bool coming = a_now < *ask->begun + JOIN_WITHIN && std::ranges::any_of(players, [](const auto& a_entry) {
				return a_entry.second.word == Word::kYesRest && !a_entry.second.done;
			});
			if (!resting && ask->passed > 0.0f && !coming) {
				Pass(a_now);
			} else if (!resting && ask->passed == 0.0f) {
				End(State::kUnused, 0, a_now);  // who rested left the session, with nothing passed
			}
			return;
		}
		ask->agreed = std::ranges::all_of(players, [](const auto& a_entry) { return a_entry.second.word == Word::kYes || a_entry.second.word == Word::kYesRest; });
		if (ask->agreed && !std::exchange(ask->timed, true)) {
			Extend(ask->deadline, a_now + BEGIN_WITHIN);
		}
		for (auto& [id, player] : players) {
			if (player.block != Block::kUnknown && a_now - player.blockAt >= SELF_LASTS) {
				player.block = Block::kUnknown;
				changed = true;
			}
		}
		const bool open = ask->agreed && std::ranges::all_of(players, [](const auto& a_entry) { return BlockOf(a_entry.second) == Block::kFree; });
		if (open != ask->open) {
			if (!open) {
				ask->openUntil = a_now + BEGIN_GRACE;
			}
			ask->open = open;
			changed = true;
		}
	}

	[[nodiscard]] State Now(Clock::time_point a_now) const
	{
		State state{ .ask = ask->id, .asker = ask->asker, .hours = ask->hours, .phase = ask->begun ? State::kResting : ask->open ? State::kOpen : State::kAsking, .by = clockOwner,
			.seconds = Seconds(ask->deadline - a_now) };
		for (const auto& [id, player] : players) {
			state.players.push_back({ id, player.word, BlockOf(player) });
		}
		return state;
	}

	void End(State::End a_why, std::uint32_t a_by, Clock::time_point a_now)
	{
		auto state = Now(a_now);
		state.phase = State::kEnded;
		state.end = a_why;
		state.by = a_by;
		state.seconds = 0;
		out.push_back({ 0, std::move(state) });
		auto& wait = again[ask->asker];
		ask.reset();
		changed = false;
		if (a_why == State::kGivenUp && wait.misses == 0 && !std::exchange(wait.corrected, true)) {
			return;
		}
		wait.misses = (std::min)(wait.misses + 1, 10);
		wait.until = a_now + (std::min)(std::chrono::seconds{ AGAIN_MOST }, std::chrono::seconds{ AGAIN_FIRST } * (1 << (wait.misses - 1)));
	}

	void Pass(Clock::time_point a_now)
	{
		auto state = Now(a_now);
		state.phase = State::kPassed;
		state.passed = ask->passed;
		state.by = clockOwner != 0 ? clockOwner : ask->asker;
		state.seconds = 0;
		out.push_back({ 0, state });
		owed = Owed{ state, a_now + PASS_WITHIN };
		again[ask->asker] = {};
		ask.reset();
		changed = false;
	}

	std::map<std::uint32_t, Player> players;
	std::map<std::uint32_t, Again>  again;  // by player id, which a player who comes back keeps
	std::optional<Standing>         ask;
	std::optional<Owed>             owed;
	std::vector<Out>                out;
	std::uint32_t                   lastId = 0;
	std::uint32_t                   clockOwner = 0;
	bool                            changed = false;
};
