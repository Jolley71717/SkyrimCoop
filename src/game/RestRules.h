#pragma once

#include "Protocol.h"
#include "Text.h"
#include "game/ClockRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Sleep and wait together, this game's side without the game (docs/DESIGN.md, "Sleep and wait together"; the server's side
// is common/RestBook.h, the thin part that touches the game src/game/Rest.cpp): whether our own Sleep/Wait menu may stay up,
// what keeps our player from agreed hours, what the player is told and when, and how far the clock's owner still has to move.
// tests/RestRulesTests.cpp.
namespace RestRules
{
	using Clock = std::chrono::steady_clock;
	using State = Protocol::RestState;
	using Word = Protocol::RestWord;
	using Block = Protocol::RestBlock;

	// F6 (the keyboard scan code): the key that agrees, unless SkyrimCoop.ini says another (iRestKey; 0: none).
	inline constexpr std::uint32_t REST_KEY = 0x40;

	// Our Sleep/Wait menu is asked to go again this often, for this long; then it is left alone and what passed in it is
	// taken back (ClockRules::TakeBack).
	inline constexpr auto SHUT_EVERY = std::chrono::milliseconds{ 500 };
	inline constexpr auto SHUT_FOR = std::chrono::seconds{ 5 };
	// What keeps our player is said at a change, no oftener than this.
	inline constexpr auto SELF_EVERY = std::chrono::milliseconds{ 500 };
	// ... and again this often while an ask stands: a game that goes quiet is not taken for free (RestBook::SELF_LASTS).
	inline constexpr auto SELF_AGAIN = std::chrono::seconds{ 2 };
	// After our own agreed rest the owner's clock has at least this long to come to ours before ours goes back to it: longer
	// than the server waits for it (RestBook::PASS_WITHIN), as its player may sit in a menu or on a loading screen.
	inline constexpr auto CATCH_UP = std::chrono::seconds{ 75 };
	// Nothing moves our clock this long after our own sleep or wait: the game's stop scripts run a little after its stop
	// event, and Survival Mode reckons what a sleep restored from the calendar as they find it. Only time the game runs in
	// counts (its scripts wait out a pausing menu or a loading screen), a frame for no more than SETTLE_STEP, as one that hung
	// was no running game. Over after SETTLES_MOST whatever the game does: within the server's patience with the clock's owner
	// (RestBook::PASS_WITHIN), whose agreed hours wait for this.
	inline constexpr auto STOP_SETTLES = std::chrono::seconds{ 5 };
	inline constexpr auto SETTLE_STEP = std::chrono::milliseconds{ 250 };
	inline constexpr auto SETTLES_MOST = std::chrono::seconds{ 45 };
	// The rest our player tried before all had agreed is opened again when they have: tried no longer than this before the
	// ask, from where they stood then, and up within REOPEN_WITHIN or the player is told to do it themselves.
	inline constexpr auto  TRIED_FOR = std::chrono::minutes{ 2 };
	inline constexpr float TRIED_NEAR = 150.0f;
	inline constexpr auto  REOPEN_WITHIN = std::chrono::seconds{ 2 };
	// A bed activated longer ago than this is not the one a sleep menu came up for.
	inline constexpr auto BED_FOR = std::chrono::seconds{ 60 };
	// Hours in our own menu that count as none.
	inline constexpr double NO_HOURS = 0.05;

	[[nodiscard]] inline Word WordOf(const State& a_state, std::uint32_t a_player)
	{
		const auto it = std::ranges::find(a_state.players, a_player, &State::Entry::player);
		return it == a_state.players.end() ? Word::kNone : it->word;
	}

	[[nodiscard]] inline bool Stands(const std::optional<State>& a_state) { return a_state && a_state->phase <= State::kResting; }

	// Whether a yes or no of ours still counts: nobody rests yet.
	[[nodiscard]] inline bool Answerable(const std::optional<State>& a_state) { return a_state && a_state->phase <= State::kOpen; }

	// Our own Sleep/Wait menu is up. May it stay?
	enum class Gate
	{
		kAlone,   // nobody else in the session: the game's own business
		kAgreed,  // everyone agreed to our rest
		kShut,    // the others were not asked, or have not all agreed: it goes, and nobody's hours pass
	};

	// a_done: our player has already rested by this ask.
	[[nodiscard]] inline Gate GateOf(std::size_t a_others, const std::optional<State>& a_state, std::uint32_t a_us, bool a_done)
	{
		if (a_others == 0) {
			return Gate::kAlone;
		}
		const bool open = a_state && (a_state->phase == State::kOpen || a_state->phase == State::kResting);
		return open && !a_done && WordOf(*a_state, a_us) == Word::kYesRest ? Gate::kAgreed : Gate::kShut;
	}

	// Whether our menu, up by a_ask, may stay: while that ask is open or rested by. For a moment also when someone is no longer
	// free, a_since seen: the server takes a begin that crossed its word (RestBook::BEGIN_GRACE).
	inline constexpr auto CROSSED = std::chrono::seconds{ 3 };

	[[nodiscard]] inline bool MayStay(const std::optional<State>& a_state, std::uint32_t a_ask, Clock::duration a_since)
	{
		return Stands(a_state) && a_state->ask == a_ask && (a_state->phase != State::kAsking || a_since < CROSSED);
	}

	// What is so of our player now.
	struct Facts
	{
		bool world = true;  // in the world, no loading screen
		bool down = false;
		bool fight = false;
		bool talk = false;
		bool menu = false;  // a menu that pauses (but the Sleep/Wait menu), or the controls taken by a scene
	};

	[[nodiscard]] constexpr Block BlockOf(const Facts& a_facts)
	{
		return !a_facts.world ? Block::kLoading : a_facts.down ? Block::kDown : a_facts.fight ? Block::kFight : a_facts.talk ? Block::kTalk : a_facts.menu ? Block::kMenu : Block::kFree;
	}

	// Whether a notice on the screen is seen now: not on a loading screen, in a menu or in a talk. It waits until then.
	[[nodiscard]] constexpr bool Sees(Block a_block) { return a_block == Block::kFree || a_block == Block::kFight || a_block == Block::kDown; }

	// When our block is said: with each new ask, at each change while it stands, and every SELF_AGAIN.
	class SelfSayer
	{
	public:
		[[nodiscard]] bool Due(std::uint32_t a_ask, Block a_block, Clock::time_point a_now)
		{
			if (ask == a_ask && a_now - at < (block == a_block ? Clock::duration{ SELF_AGAIN } : Clock::duration{ SELF_EVERY })) {
				return false;
			}
			ask = a_ask;
			block = a_block;
			at = a_now;
			return true;
		}

		void Reset() { ask = 0; }

	private:
		std::uint32_t     ask = 0;
		Block             block = Block::kUnknown;
		Clock::time_point at{};
	};

	// Asks our own menu to go: at once, then every SHUT_EVERY for SHUT_FOR.
	class Shutter
	{
	public:
		[[nodiscard]] bool Due(Clock::time_point a_now)
		{
			if (!first) {
				first = a_now;
			} else if (a_now - last < SHUT_EVERY || a_now - *first >= SHUT_FOR) {
				return false;
			}
			last = a_now;
			return true;
		}

		void Reset() { first.reset(); }

	private:
		std::optional<Clock::time_point> first;
		Clock::time_point                last{};
	};

	// The agreed hours count from when the first rest by the ask began, so what our clock ran, rested or followed since then is
	// in them and nothing passes twice: Left is what the clock's owner still moves by, Since what a rest of our own is held to.
	class Passing
	{
	public:
		// A rest by a_ask began, our day count then (the first one's is kept).
		void Began(std::uint32_t a_ask, double a_days)
		{
			if (!from || ask != a_ask) {
				ask = a_ask;
				from = a_days;
			}
		}

		// Hours our clock has moved since the first rest by a_ask began: 0 when none has.
		[[nodiscard]] double Since(std::uint32_t a_ask, double a_days) const { return from && ask == a_ask ? (std::max)((a_days - *from) * 24.0, 0.0) : 0.0; }

		[[nodiscard]] double Left(std::uint32_t a_ask, float a_hours, double a_days) const
		{
			return std::clamp(static_cast<double>(a_hours) - Since(a_ask, a_days), 0.0, static_cast<double>(Protocol::MAX_REST_HOURS));
		}

		// A load brought another day count: nothing of the hours is in it.
		void Loaded(double a_days)
		{
			if (from) {
				from = a_days;
			}
		}

		// The rest came to nothing (the menu shut again): the hours begin anew.
		void Reset() { from.reset(); }

	private:
		std::uint32_t         ask = 0;
		std::optional<double> from;
	};

	// Our own Sleep/Wait menu, from when it comes up to when it is gone. Until the game begins the hours it can be shut and
	// nothing has happened: no bed, no event, no time. After that shutting it is an interrupted sleep, which keeps the quarter
	// hours it finished and what the game gives for one, so that is done only when the hours are up or are not to pass.
	class OwnMenu
	{
	public:
		// It is up. a_ask: the ask it runs by, of a_hours; 0: nobody agreed to it.
		void Open(std::uint32_t a_ask, std::uint8_t a_hours)
		{
			*this = {};
			ask = a_ask;
			hours = a_hours;
		}

		// The game begins the hours (its start event). True: they are agreed to, and the server is to hear it. Not when we had
		// asked the menu to go before: a press that crossed that is nobody's agreed rest (it can on 1.5.97).
		[[nodiscard]] bool Started()
		{
			if (started) {
				return false;
			}
			started = true;
			busy.reset();  // from here it is the server's answer to our begin that is waited for
			if (shutting) {
				ask = 0;
			}
			return ask != 0;
		}

		// Whether the menu is to go now. a_passed: hours our clock moved since the first rest by the ask began.
		[[nodiscard]] bool Over(const std::optional<State>& a_state, double a_passed, Clock::time_point a_now)
		{
			if (!a_state || a_state->phase != State::kAsking) {
				busy.reset();
			} else if (!busy) {
				busy = a_now;
			}
			const bool stays = MayStay(a_state, ask, busy ? a_now - *busy : Clock::duration::zero());
			if (ask != 0 && started) {
				taken = taken || (a_state && a_state->ask == ask && (a_state->phase == State::kResting || a_state->phase == State::kPassed));
				if (!taken && !stays) {
					ask = 0;  // the server never took it for a rest: nobody's agreed hours
				}
			}
			const bool over = ask == 0 || !stays || (started && a_passed >= hours - NO_HOURS);
			shutting = shutting || (over && !started);
			return over;
		}

		struct End
		{
			std::uint32_t ask = 0;       // the ask we began a rest by: the server is to hear that it is over; 0 none
			double        done = 0.0;    // hours to say
			double        excess = 0.0;  // hours of our own nobody agreed to
			bool operator==(const End&) const = default;
		};

		// The hours are over (the game's stop event, or the menu is gone); once. a_own: hours that passed in the menu, a_passed as
		// for Over. What is said counts from the first rest's beginning, as the clock's owner's does.
		[[nodiscard]] End Ended(double a_own, double a_passed)
		{
			const auto by = std::exchange(ask, 0);
			if (!started || std::exchange(ended, true)) {
				return {};
			}
			if (by == 0) {
				return { .excess = a_own };
			}
			const auto passed = (std::max)(a_own, a_passed);
			return { .ask = by, .done = a_own < NO_HOURS ? 0.0 : (std::min)(passed, static_cast<double>(hours)), .excess = std::clamp(passed - hours, 0.0, a_own) };
		}

		[[nodiscard]] std::uint32_t Ask() const { return ask; }
		[[nodiscard]] bool          HasStarted() const { return started; }
		[[nodiscard]] bool          HasEnded() const { return ended; }
		[[nodiscard]] bool          Runs() const { return started && !ended && ask != 0; }

	private:
		std::uint32_t     ask = 0;
		std::uint8_t      hours = 0;
		bool              shutting = false;  // asked to go before its hours began
		bool              started = false;
		bool              taken = false;     // the server has said that hours pass by the ask
		bool              ended = false;
		std::optional<Clock::time_point> busy;  // someone is not free, seen since then
	};

	// After our own rest our clock is ahead of the owner's until that game has moved it, and the owner's is not followed
	// meanwhile. It is again once it has come to ours; or, CATCH_UP after the ask was over, when ours can go back to it within
	// the day. Across midnight nothing goes back, and going forward instead would throw our player most of a day ahead: there
	// ours stays until the owner's has come to it, however long that takes.
	class Hold
	{
	public:
		// a_ask: the ask we rested by (0: nobody agreed); a_hours: how far ahead that can have brought us.
		void Rested(std::uint32_t a_ask, double a_hours, Clock::time_point a_now)
		{
			rested = true;
			ask = a_ask;
			hours = (std::min)(hours + a_hours, 24.0);
			stopped = last = a_now;
			ran = {};
			until.reset();
		}

		// Each frame, before the rest: whether the game runs (no pausing menu, no loading screen).
		void Tick(bool a_runs, Clock::time_point a_now)
		{
			if (a_runs) {
				ran += (std::min)(a_now - last, Clock::duration{ SETTLE_STEP });
			}
			last = a_now;
		}

		// a_state: the ask as last heard; a_hour: our hour; a_ahead: hours the owner's clock is ahead of ours (below 0: behind),
		// none unheard: nothing to follow then, and the hold is kept for when it is heard again. a_us: when the session's clock is
		// ours, the others come to it and there is nothing to wait for.
		[[nodiscard]] bool Holds(const std::optional<State>& a_state, std::uint32_t a_us, double a_hour, std::optional<double> a_ahead, Clock::time_point a_now)
		{
			if (!rested) {
				return false;
			}
			const bool ours = a_state && ask != 0 && a_state->ask == ask;
			if (Settling(a_now) || (ours && Stands(a_state))) {
				return true;
			}
			if (ours && a_state->phase == State::kPassed && a_state->by == a_us) {
				Reset();
				return false;
			}
			if (!until) {
				until = a_now + (ours && a_state->phase == State::kPassed ? Clock::duration{ CATCH_UP } : Clock::duration::zero());
			}
			if (!a_ahead) {
				return false;
			}
			const bool behind = *a_ahead < -ClockRules::MAX_HOUR_DRIFT;
			if (behind && (a_now < *until || a_hour + *a_ahead < 0.0)) {
				return true;
			}
			Reset();
			return false;
		}

		// Our own sleep or wait has only just stopped: nothing moves our clock, not even agreed hours.
		[[nodiscard]] bool Settling(Clock::time_point a_now) const { return rested && ran < STOP_SETTLES && a_now - stopped < SETTLES_MOST; }

		// The most our clock can be ahead by our own rests.
		[[nodiscard]] double Hours() const { return hours; }

		void Reset() { *this = {}; }

	private:
		bool                             rested = false;
		std::uint32_t                    ask = 0;
		double                           hours = 0.0;
		Clock::time_point                stopped{};
		Clock::time_point                last{};  // the last Tick
		Clock::duration                  ran{};   // since the stop, of the game
		std::optional<Clock::time_point> until;
	};

	// Where our player stood: the interior cell or the worldspace, and the place in it.
	struct Place
	{
		std::uint32_t space = 0;
		float         x = 0.0f;
		float         y = 0.0f;
		float         z = 0.0f;
	};

	[[nodiscard]] inline bool Near(const Place& a_a, const Place& a_b)
	{
		return a_a.space != 0 && a_a.space == a_b.space && std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z) <= TRIED_NEAR;
	}

	// The sleep or wait our player tried before everyone had agreed: opened for them again once all have, if they are free and
	// still where they tried it. Once an ask, so nobody who has gone on to something else is pulled into a menu.
	enum class Tried
	{
		kNone,
		kBed,   // the same bed is activated again: the game's own questions and refusals come with it
		kWait,
	};

	class Reopen
	{
	public:
		void Try(Tried a_what, const Place& a_at, Clock::time_point a_now)
		{
			what = a_what;
			place = a_at;
			at = a_now;
		}

		// Each frame. a_free: our player is free, with no menu of the mod's up either; a_done: rested by this ask already.
		[[nodiscard]] Tried Due(const std::optional<State>& a_state, std::uint32_t a_us, bool a_free, bool a_done, const Place& a_here, Clock::time_point a_now)
		{
			if (!Stands(a_state)) {
				if (std::exchange(ask, 0) != 0) {
					what = Tried::kNone;  // that ask is over
				}
				return Tried::kNone;
			}
			if (std::exchange(ask, a_state->ask) != a_state->ask && a_now - at > TRIED_FOR) {
				what = Tried::kNone;
			}
			if (what == Tried::kNone || used == ask || !a_free || GateOf(1, a_state, a_us, a_done) != Gate::kAgreed) {
				return Tried::kNone;
			}
			used = ask;
			return Near(place, a_here) ? std::exchange(what, Tried::kNone) : Tried::kNone;
		}

		void Reset() { *this = {}; }

	private:
		Tried             what = Tried::kNone;
		Place             place;
		Clock::time_point at{};
		std::uint32_t     ask = 0;   // the ask that stands
		std::uint32_t     used = 0;  // the ask it was opened again for
	};

	// One notice: a Text key, and who and what it names.
	struct Notice
	{
		std::string_view key;
		std::uint32_t    player = 0;
		int              hours = 0;
		int              seconds = 0;
		std::uint32_t    ask = 0;  // not 0: says that this ask stands; not shown once it does not
		bool operator==(const Notice&) const = default;
	};

	[[nodiscard]] inline int Whole(double a_hours) { return (std::max)(1, static_cast<int>(std::lround(a_hours))); }

	// What a_now says that a_was did not, for player a_us. a_agrees: our player's own setting answers yes (told apart: nobody
	// is asked a question that is answered already). a_key: there is a key that agrees. a_openSaid: the ask last said to be
	// agreed by all, which is said once however often its players are free, busy and free again.
	[[nodiscard]] inline std::optional<Notice> NoticeOf(const std::optional<State>& a_was, const State& a_now, std::uint32_t a_us, bool a_agrees, bool a_key, std::uint32_t& a_openSaid)
	{
		const bool ours = a_now.asker == a_us;
		const bool same = a_was && a_was->ask == a_now.ask && a_now.ask != 0;
		if (same && a_was->phase == a_now.phase) {
			return std::nullopt;
		}
		switch (a_now.phase) {
		case State::kAsking:
			if (same) {
				return std::nullopt;  // no longer everyone free: the menu says for whom it waits
			}
			return Notice{ .key = ours ? "rest.sent" : a_agrees ? "rest.agreed_self" : a_key ? "rest.asked" : "rest.asked_menu", .player = a_now.asker, .hours = a_now.hours, .ask = a_now.ask };
		case State::kOpen:
			if (std::exchange(a_openSaid, a_now.ask) == a_now.ask) {
				return std::nullopt;
			}
			return Notice{ .key = WordOf(a_now, a_us) == Word::kYesRest ? "rest.open_us" : "rest.open", .player = a_now.asker, .hours = a_now.hours, .ask = a_now.ask };
		case State::kResting:
			return std::nullopt;
		case State::kPassed:
			return Notice{ .key = "rest.passed", .hours = Whole(a_now.passed) };
		default:
			break;
		}
		switch (a_now.end) {
		case State::kRefused:
			return Notice{ .key = a_now.by == a_us ? "rest.refused_us" : "rest.refused", .player = a_now.by };
		case State::kNoAnswer:
			return Notice{ .key = "rest.no_answer" };
		case State::kGivenUp:
		case State::kLeft:
			return Notice{ .key = ours ? "rest.given_up_us" : "rest.given_up", .player = a_now.asker };
		case State::kTooSoon:
			return Notice{ .key = "rest.too_soon", .seconds = a_now.seconds };
		default:
			return Notice{ .key = "rest.unused" };
		}
	}

	using NameOf = std::function<std::string(std::uint32_t)>;

	[[nodiscard]] inline std::string Said(const Notice& a_notice, const NameOf& a_name, std::string_view a_key)
	{
		return Text::Format(a_notice.key, { { "player", a_name(a_notice.player) }, { "hours", a_notice.hours }, { "seconds", a_notice.seconds }, { "key", a_key } });
	}

	// Why a player who agreed is still waited for: a Text key, none when they are free (or have yet to say).
	[[nodiscard]] constexpr std::string_view WhyKey(Block a_block)
	{
		switch (a_block) {
		case Block::kFight:
			return "rest.why_fight";
		case Block::kTalk:
			return "rest.why_talk";
		case Block::kMenu:
			return "rest.why_menu";
		case Block::kLoading:
			return "rest.why_loading";
		case Block::kDown:
			return "rest.why_down";
		default:
			return {};
		}
	}

	// The ask in the menu's words: whose it is, and who is waited for and why.
	[[nodiscard]] inline std::string Lines(const State& a_state, std::uint32_t a_us, const NameOf& a_name, int a_secondsLeft)
	{
		if (a_state.phase == State::kResting) {
			return Text::Get("rest.running");
		}
		if (a_state.phase == State::kOpen) {
			std::uint32_t unsaid = 0;
			return Said(*NoticeOf(std::nullopt, a_state, a_us, false, false, unsaid), a_name, {});
		}
		auto out = Text::Format(a_state.asker == a_us ? "rest.line_us" : "rest.line", { { "player", a_name(a_state.asker) }, { "hours", static_cast<int>(a_state.hours) },
			{ "seconds", (std::max)(a_secondsLeft, 0) } });
		std::string waiting;
		for (const auto& entry : a_state.players) {
			const auto why = WhyKey(entry.block);
			if (entry.word != Word::kNone && entry.block == Block::kFree) {
				continue;
			}
			waiting += waiting.empty() ? "" : ", ";
			const auto who = entry.player == a_us ? Text::Get("rest.you") : a_name(entry.player);
			waiting += why.empty() ? who : Text::Format("rest.why", { { "player", who }, { "why", Text::Get(why) } });
		}
		if (!waiting.empty()) {
			out += "\n" + Text::Format("rest.waiting", { { "players", waiting } });
		}
		return out;
	}
}
