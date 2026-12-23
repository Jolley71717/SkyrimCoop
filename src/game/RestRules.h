#pragma once

#include "Protocol.h"
#include "Text.h"
#include "game/ClockRules.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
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
	// After our own agreed rest the owner's clock has this long to come to ours before it is followed again whatever it says.
	inline constexpr auto CATCH_UP = std::chrono::seconds{ 15 };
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

	// Whether our menu, up by a_ask since a_since, may stay: while that ask is open or rested by. For a moment also when
	// someone was no longer free just as it came up: the server takes a begin that crossed its word (RestBook::BEGIN_GRACE).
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

	// How much of the agreed hours our own clock still has to move by, as the clock's owner: the hours count from when the
	// first rest began, so what our clock ran or rested since then is in them and nothing passes twice.
	class Passing
	{
	public:
		// The rest began, our day count then (kept if one is there already).
		void Began(double a_days)
		{
			if (!from) {
				from = a_days;
			}
		}

		[[nodiscard]] double Left(float a_passed, double a_days) const
		{
			const double moved = from ? (a_days - *from) * 24.0 : 0.0;
			return std::clamp(static_cast<double>(a_passed) - (std::max)(moved, 0.0), 0.0, static_cast<double>(Protocol::MAX_REST_HOURS));
		}

		// A load brought another day count: nothing of the hours is in it.
		void Loaded(double a_days)
		{
			if (from) {
				from = a_days;
			}
		}

		void Reset() { from.reset(); }

	private:
		std::optional<double> from;
	};

	// After our own agreed rest our clock is ahead of the owner's until that game has moved it: the owner's is not followed
	// back meanwhile. It is again once it has come to ours, when the ask came to nothing, or after CATCH_UP.
	class Hold
	{
	public:
		void Rested() { rested = true; }

		// a_state: the ask we rested by; a_ahead: hours the owner's clock is ahead of ours (below 0: behind), none unheard.
		[[nodiscard]] bool Holds(const std::optional<State>& a_state, std::optional<double> a_ahead, Clock::time_point a_now)
		{
			if (!rested) {
				return false;
			}
			if (a_state && a_state->phase == State::kResting) {
				return true;
			}
			if (a_state && a_state->phase == State::kPassed) {
				if (!until) {
					until = a_now + CATCH_UP;
				}
				if (a_now < *until && a_ahead && *a_ahead < -ClockRules::MAX_HOUR_DRIFT) {
					return true;
				}
			}
			Reset();
			return false;
		}

		void Reset()
		{
			rested = false;
			until.reset();
		}

	private:
		bool                             rested = false;
		std::optional<Clock::time_point> until;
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
	// is asked a question that is answered already). a_key: there is a key that agrees.
	[[nodiscard]] inline std::optional<Notice> NoticeOf(const std::optional<State>& a_was, const State& a_now, std::uint32_t a_us, bool a_agrees, bool a_key)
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
			return Said(*NoticeOf(std::nullopt, a_state, a_us, false, false), a_name, {});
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
