#pragma once

#include <chrono>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

// Taming a dragon together (docs/DESIGN.md, "Riding dragons"): the rules, free of the game; tests/TameTests.cpp.
//
// Bend Will's third word puts a two-second effect on a dragon, whose script gives it to a quest of the game that runs it and calls
// "the player" that game's own. So the effect is held back (of our player's shout, on a dragon of ours too: a friend may have
// shouted at it a moment before) until the session says the dragon is ours and tamed by us, and until it is a real dragon here again,
// its AI on. Only then does it begin, its two seconds whole. The session's first word wins, and the mark stays until our quest lets
// the dragon go, whoever runs it meanwhile, or the server ends it (common/TameBook.h).
namespace TameRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto ANSWER_WAIT = 3s;   // for the session's word on our shout
	inline constexpr auto REAL_WAIT = 3s;     // then for the dragon to be a real one here
	inline constexpr auto SCRIPT_WAIT = 10s;  // then, in play, for the quest to take it; one it takes later is ours still
	inline constexpr auto TAME_EVERY = 15s;   // said again while it is ours (TameBook::LAPSE)
	inline constexpr auto ASK_AGAIN = 30s;    // for one our quest holds that is nobody's in the session (a save loaded)
	inline constexpr auto SETTLE_WAIT = 10s;  // a copy loaded here this long is asked for though it doesn't show its runner's dragon yet
	inline constexpr auto TAKE_BACK = 5s;     // for one of ours loaded here again that a friend's game still runs

	// Asked as the shout lands, before the session: what the quest's script would refuse, or has nothing to do for, goes on as with no
	// friend here, and the game says its own word on it.
	struct Before
	{
		bool shared = false;     // the session has it as an NPC
		bool named = false;      // our quest has it already
		bool lettingGo = false;  // ... and means to let it go
		bool other = false;      // our quest has another, alive
		bool released = false;   // one it let go of lives still
		bool worksHere = false;  // outdoors, in a world its script works in
	};
	[[nodiscard]] constexpr bool Asks(const Before& a_before)
	{
		return a_before.shared && a_before.worksHere && !a_before.other && !a_before.released && (!a_before.named || a_before.lettingGo);
	}

	struct Facts
	{
		bool          named = false;    // our quest has it as the tamed dragon
		bool          other = false;    // our quest has another, alive
		bool          dead = false;
		bool          here = false;     // it is loaded here, a copy or not
		bool          real = false;     // ... run by us, no copy, and its AI ran since the last look
		bool          ours = false;     // the session says our game runs it
		bool          spawn = false;    // our game made it as it ran: no other has the dragon itself, only copies of ours
		bool          settled = false;  // nobody else runs it, or the copy here is where its runner has it, with its health (AsRunners)
		bool          ridden = false;   // our player is on it
		bool          stopped = false;  // the game stands still in a menu, scripts and all
		std::uint32_t tamedBy = 0;      // whose the session says it is, whoever runs it; 0: nobody's
	};

	// Whether a copy here shows its runner's dragon by now. Taken back before that, it would go on from its old place with its old
	// health, out of a friend's fight. a_apart: how far it is from its runner's place; a_share, a_theirs: its health here, and as its
	// runner has it less our hits on their way (none: not said yet), as shares of its most.
	inline constexpr float APART = 300.0f;
	inline constexpr float SHARE_APART = 0.02f;
	[[nodiscard]] constexpr bool AsRunners(std::optional<float> a_apart, float a_share, std::optional<float> a_theirs)
	{
		return a_apart && *a_apart <= APART && a_theirs && a_share - *a_theirs <= SHARE_APART && *a_theirs - a_share <= SHARE_APART;
	}

	enum class Do : std::uint8_t
	{
		kNothing,
		kAsk,     // say that we tame it, or that it is ours still and here
		kStill,   // say that it is ours still, and not here, or not as its runner has it yet
		kBegin,   // the effect is put on it now
		kTaken,   // refused: Facts::tamedBy has it
		kNotNow,  // refused: nobody's, but it can't be now
		kLetGo,   // say that it is ours no more
	};
	[[nodiscard]] constexpr std::string_view DoName(Do a_do)
	{
		constexpr std::string_view NAMES[] = { "nothing", "ask", "still", "begin", "taken", "notnow", "letgo" };
		return static_cast<std::size_t>(a_do) < std::size(NAMES) ? NAMES[static_cast<std::size_t>(a_do)] : "?";
	}

	enum class At : std::uint8_t
	{
		kNone,
		kAsked,    // the effect is held, and the session asked
		kGranted,  // ours; not a real dragon here yet
		kBegun,    // the effect is on it
		kOurs,     // our quest has it
	};
	[[nodiscard]] constexpr std::string_view AtName(At a_at)
	{
		constexpr std::string_view NAMES[] = { "none", "asked", "granted", "begun", "ours" };
		return static_cast<std::size_t>(a_at) < std::size(NAMES) ? NAMES[static_cast<std::size_t>(a_at)] : "?";
	}

	// One dragon our player shouted at, or that our quest has.
	class Taming
	{
	public:
		using At = TameRules::At;

		// Our player's third word reached it. False: one held already, so this shout is that one's again.
		bool Shouted(Clock::time_point a_now)
		{
			if (at == At::kAsked || at == At::kGranted || at == At::kBegun) {
				return false;
			}
			at = At::kAsked;
			since = a_now;
			said.reset();
			refused = false;
			return true;
		}

		// The server's no to our claim. True: it was ours, the session ended that, and we ask no more unless our player rides it. Our
		// quest keeps it, as with no friend here.
		bool Refused()
		{
			refused = at == At::kAsked;
			return at == At::kOurs && ended && !std::exchange(gaveUp, true);
		}
		// The game refused the effect as it was put on.
		void Failed() { at = at == At::kBegun ? At::kNone : at; }

		// Once a tick, or as rarely as the caller likes: what is to be done now.
		[[nodiscard]] Do Look(const Facts& a_facts, std::uint32_t a_us, Clock::time_point a_now)
		{
			const bool marked = a_us != 0 && a_facts.tamedBy == a_us;
			const bool taken = a_facts.tamedBy != 0 && a_facts.tamedBy != a_us;
			const auto passed = last ? a_now - *last : Clock::duration::zero();
			last = a_now;
			hereSince = a_facts.here ? std::optional{ hereSince.value_or(a_now) } : std::nullopt;
			// Its runner's may be too far off to be shown, or silent: one jump is less harm than no dragon.
			const bool settled = a_facts.settled || (hereSince && a_now - *hereSince >= SETTLE_WAIT);
			keeps = at == At::kGranted || at == At::kBegun || (marked && (a_facts.here || a_facts.ridden || a_facts.spawn));
			if (at == At::kNone && a_facts.named && !a_facts.dead) {
				// Not of a shout: our quest has one the session doesn't know as ours (a save loaded, or one it took late).
				at = At::kOurs;
				said.reset();
				ended = gaveUp = false;
			}
			switch (at) {
			case At::kAsked:
				// Whose it was said to be before we asked counts for nothing: a mark can have run out since.
				if (a_facts.dead || refused || a_now - since >= ANSWER_WAIT || (a_facts.other && !a_facts.named)) {
					return End(refused && taken && !a_facts.dead ? Do::kTaken : Do::kNotNow);
				}
				if (!said) {
					said = a_now;
					return Do::kAsk;
				}
				if (marked) {
					Go(At::kGranted, a_now);
					keeps = true;
				}
				return Do::kNothing;
			case At::kGranted:
				if (!marked || a_facts.dead || a_now - since >= REAL_WAIT) {
					return End(taken ? Do::kTaken : Do::kNotNow);  // the mark, if it is ours, goes at the next look
				}
				if (!a_facts.real) {
					return Do::kNothing;
				}
				Go(At::kBegun, a_now);
				return Do::kBegin;
			case At::kBegun:
				if (a_facts.stopped) {
					since += passed;
				}
				if (a_facts.named && !a_facts.dead) {
					Go(At::kOurs, a_now);
					ended = gaveUp = false;
				} else if (a_facts.dead || a_now - since >= SCRIPT_WAIT) {
					at = At::kNone;
				}
				return Do::kNothing;
			case At::kOurs:
				if (!a_facts.named || a_facts.dead) {
					at = At::kNone;
					return marked ? Let(a_now) : Do::kNothing;
				}
				if (marked) {
					was = true;
					ended = gaveUp = false;
					if (!a_facts.here || (!a_facts.ours && !settled)) {
						return Due(TAME_EVERY, a_now) ? Do::kStill : Do::kNothing;
					}
					return Due(a_facts.ours ? Clock::duration{ TAME_EVERY } : Clock::duration{ TAKE_BACK }, a_now) ? Do::kAsk : Do::kNothing;
				}
				if (std::exchange(was, false)) {
					ended = true;
					said.reset();  // once more, at once
				}
				gaveUp = gaveUp && !a_facts.ridden;
				return a_facts.here && (a_facts.ours || settled) && !taken && !gaveUp && Due(ASK_AGAIN, a_now) ? Do::kAsk : Do::kNothing;
			case At::kNone:
				break;
			}
			was = false;
			// A mark of ours nobody needs: an answer that came late, a quest that refused it.
			return marked && Due(1s, a_now) ? Do::kLetGo : Do::kNothing;
		}

		[[nodiscard]] At State() const { return at; }
		// Whether the dragon must stay with our game, as the last look found it: it is not let go of for being far, nor for a menu here.
		// Out of our loaded world with nobody on it, a friend's game may run it: a copy there would stand still.
		// But not one our own game made: a friend's would keep its copy as a dragon of its own, and there would be two.
		[[nodiscard]] bool Keeps() const { return keeps && at != At::kNone && at != At::kAsked; }

	private:
		void Go(At a_at, Clock::time_point a_now)
		{
			at = a_at;
			since = a_now;
			said = a_now;
		}
		[[nodiscard]] Do End(Do a_do)
		{
			at = At::kNone;
			said.reset();
			return a_do;
		}
		[[nodiscard]] Do Let(Clock::time_point a_now)
		{
			said = a_now;
			return Do::kLetGo;
		}
		[[nodiscard]] bool Due(Clock::duration a_every, Clock::time_point a_now)
		{
			if (said && a_now - *said < a_every) {
				return false;
			}
			said = a_now;
			return true;
		}

		At                               at = At::kNone;
		Clock::time_point                since{};
		std::optional<Clock::time_point> last;  // the last look
		std::optional<Clock::time_point> hereSince;  // it has been loaded here since
		std::optional<Clock::time_point> said;  // when the session was last told or asked
		bool                             refused = false;
		bool                             was = false;     // it was marked ours at the last look
		bool                             ended = false;   // ... and the session ended that by itself
		bool                             gaveUp = false;  // ... and refused it since
		bool                             keeps = false;
	};
}
