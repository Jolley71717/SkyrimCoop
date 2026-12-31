#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A player's death in a session, and what follows it (docs/DESIGN.md, "Downed and helped up"), the parts that need no
// game. Chosen as the sister project (F4Multiplayer) does it, with the bugs it fixed over time designed out:
// - With a friend in the session, our player is made essential (by our own flag, never written into a save): a blow
//   that would kill them brings them down instead, kneeling in the engine's own bleedout.
// - Down, they wait for help for BLEED_OUT (real time: the friends' games keep running while a menu is open here). A
//   friend who stays within HELP_RANGE of them for HELP_TIME helps them up; they get up with HEALTH_ON_UP of their
//   health. No help in time: our flag comes off, they die, and the game loads their last save, as a death alone does.
// - The downed player's game decides: a friend's help is a request it takes once (a second does nothing), and only
//   while they wait. "Waits for help" is said apart from "on the ground": a player getting up is helped by nobody.
// - Nothing leaves a player stuck: a get-up the engine does not finish is finished by hand, and one that still has not
//   happened after GET_UP_MAX of play (menus not counted) ends in the death the bleed-out would have; a kill that does not
//   take is tried again with our flag kept off; a bleedout camera left behind by any path is ended; friends who leave
//   do not end a down (one may come back), and a down that another mod's or a quest's essential flag began is that
//   flag's, never ours to end.
// - Nothing of ours goes in a save: before any save (ours, an autosave, the console's, another mod's: SKSE's kSaveGame
//   comes for each) our essential flag and the no-recovery flag come off, and the next frame puts them back while still
//   down. A save made while down still holds the engine's bleedout: loaded, it is a down no flag holds, and it is ended,
//   never begun again: after GET_UP_WAIT of play the player is stood up by hand as a helped one is, and one that never
//   gets up ends in the bleed-out's death. A load or a new game after quitting while down takes our flags off first. A
//   crash writes nothing.
// The game's side is src/game/Downed.cpp. No game here: tests/DownedTests.cpp.
namespace DownRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto  BLEED_OUT = 45s;           // unless the host says another (Facts::downFor): down this long with no help: the death
	inline constexpr auto  DUEL_DOWN = 5s;            // down in a duel: up by themselves after this long, no save lost over it
	inline constexpr auto  HELP_TIME = 2s;            // a friend this long within HELP_RANGE helps us up
	inline constexpr float HELP_RANGE = 300.0f;       // game units (about four metres) from where the friend lies
	inline constexpr auto  HELP_AGAIN = 3s;           // a helper asks again no sooner (its first was lost, or came late)
	inline constexpr float HEALTH_ON_UP = 0.3f;       // of the most health, given on getting up
	inline constexpr auto  GET_UP_WAIT = 1500ms;      // the engine's own get-up is waited for this long (play time)
	inline constexpr auto  GET_UP_RETRY = 1s;         // then it is done by hand, again this often
	inline constexpr auto  GET_UP_MAX = 20s;          // of play: a get-up that never happens ends in the bleed-out's death
	inline constexpr auto  MOVE_MAX = 10s;            // of play: the move to the group's new start is waited for this long, then up it is
	inline constexpr auto  LANDED_FOR = 300ms;        // there this long is there: a ragdoll left behind takes our player back within it
	inline constexpr auto  MOVE_AGAIN = 1s;           // elsewhere this long with no move on its way: moved again
	inline constexpr auto  MOVE_FRAME = 1s;           // of that, what one frame counts for at most (a loading screen lies between two)
	inline constexpr auto  KILL_RETRY = 2s;           // a kill the game did not take is tried again
	inline constexpr auto  CAMERA_STRAY = 1s;         // a bleedout camera with nobody down this long is ended
	inline constexpr auto  CAMERA_RETRY = 2s;
	inline constexpr int   CAMERA_TRIES = 3;          // ends asked for one stray camera; then it is said once and left
	inline constexpr auto  KNOCK_STUCK = 6s;          // of play: getting up off the ground (a knock's last state) this long after a down is stuck
	inline constexpr auto  RISE_COMES = 3s;           // of play: a body told to get up is in the knock's last state within this
	inline constexpr auto  KNOCK_RETRY = 2s;
	inline constexpr int   KNOCK_TRIES = 3;           // ends asked for one such get-up; then it is said once and left
	inline constexpr auto  SAY_EVERY = 5s;            // a down is said again (its seconds left) this often
	inline constexpr int   REMIND_AT[] = { 30, 10 };  // seconds left told to the downed player (when the bleed-out is longer)

	// What a player's down is, as the others are told (Protocol::Downed::state).
	enum class Said : std::uint8_t
	{
		kUp = 0,         // standing (or dead: their game loads their save)
		kWaiting = 1,    // on the ground, waiting for help
		kGettingUp = 2,  // on the ground, helped: nobody helps again
	};
	inline constexpr std::uint8_t SAID_COUNT = 3;

	[[nodiscard]] constexpr std::string_view SaidName(Said a_said)
	{
		switch (a_said) {
		case Said::kUp:
			return "up";
		case Said::kWaiting:
			return "waiting";
		case Said::kGettingUp:
			return "gettingUp";
		}
		return "?";
	}

	enum class Phase : std::uint8_t
	{
		kUp,         // standing (or down by an essential flag not ours: the engine's own bleedout)
		kDown,       // down by ours: waiting for help
		kMoving,     // everybody was down: taken to where the group starts again, then up
		kGettingUp,  // helped: getting up
		kBledOut,    // no help in time (or a get-up that never came): our flag off, dying
	};

	[[nodiscard]] constexpr std::string_view PhaseName(Phase a_phase)
	{
		switch (a_phase) {
		case Phase::kUp:
			return "up";
		case Phase::kDown:
			return "down";
		case Phase::kMoving:
			return "moving";
		case Phase::kGettingUp:
			return "gettingUp";
		case Phase::kBledOut:
			return "bledOut";
		}
		return "?";
	}

	// What makes our player unkillable now, and which of it is ours. The engine works an actor's essential and protected flags out
	// from its base and from the aliases that hold it, and from nothing else (+673F30).
	struct Marks
	{
		bool baseEssential = false;
		bool baseProtected = false;
		bool actorEssential = false;
		bool actorProtected = false;
		bool baseOurs = false;    // the base's essential flag was turned on by us
		bool actorOurs = false;   // the actor's was
		bool questHolds = false;  // an essential or protected alias of a running quest holds our player
	};
	enum class Holder : std::uint8_t
	{
		kNobody,  // nothing, or our own flag alone
		kQuest,   // a quest's own down (a brawl's, a first night as a werewolf): it ends that itself
		kStray,   // a mark no quest answers for: another co-op mod's, left in the save, the console's
	};
	[[nodiscard]] constexpr Holder HolderOf(const Marks& a_marks)
	{
		const bool others = a_marks.baseProtected || a_marks.actorProtected || (a_marks.baseEssential && !a_marks.baseOurs) || (a_marks.actorEssential && !a_marks.actorOurs);
		return !others ? Holder::kNobody : a_marks.questHolds ? Holder::kQuest : Holder::kStray;
	}
	// With a friend here a stray mark is taken off, and ours put in its place: else a down under it had no message, no help and no
	// end, and both players lay there until they loaded (a player's log). Alone, everything stays as it is.
	[[nodiscard]] constexpr bool TakesMark(bool a_friends, const Marks& a_marks) { return a_friends && HolderOf(a_marks) == Holder::kStray; }
	// Our flag stood on the same bit as a mark we hold, and the bit is off: somebody turned it off meanwhile (the console, that
	// mod itself). The mark is no more, and is not given back.
	[[nodiscard]] constexpr bool Cured(const Marks& a_marks) { return a_marks.baseOurs && !a_marks.baseEssential; }
	// The engine's recovery turned off by somebody else: no down would ever end, a quest's neither. Off for good.
	[[nodiscard]] constexpr bool TakesNoRecovery(bool a_friends, bool a_noRecovery, bool a_ours) { return a_friends && a_noRecovery && !a_ours; }

	// What our game shows of our player this frame.
	struct Facts
	{
		bool friends = false;        // another player is in the session
		bool duel = false;           // our player fights a duel (Duels::Fighting)
		std::chrono::seconds downFor{ BLEED_OUT };  // the host's rule (HostRules::DownFor)
		bool ours = false;           // our essential flag is on (set by us)
		bool elsewise = false;       // essential (or protected) by a quest's alias (Holder::kQuest)
		bool down = false;           // the engine's bleedout (its life state: essential down or bleeding out)
		bool noRecovery = false;     // the engine's own recovery from it is off (kNoBleedoutRecovery)
		bool dead = false;           // dying or dead
		bool paused = false;         // a menu stops the game
		bool bleedCamera = false;    // the camera is in its bleedout state
		bool knocked = false;        // in a knock (thrown, lying, getting up): the engine's knock has the bleedout view too
		bool landed = true;          // no move of our player is on its way, and they are at the place they were sent to
		bool moveWaits = false;      // a move of our player is on its way
		bool offGround = false;      // that knock is at its last state, getting up (6), the ragdoll let go
		bool bodyLies = false;       // their knock was ended for a move: its state is over, their body has not got up
		bool elsewhere = false;      // in another interior or worldspace than the one they were sent to
	};

	// A text's sentences, each a line of its own on the HUD: it writes a long line so small that nobody can read it.
	[[nodiscard]] inline std::vector<std::string> Sentences(std::string_view a_text)
	{
		constexpr std::string_view full = "\xE3\x80\x82";  // the full stop of Japanese and Chinese, with no space after it
		std::vector<std::string> out;
		std::size_t              from = 0;
		const auto               cut = [&](std::size_t a_to, std::size_t a_next) {
			if (a_to > from) {
				out.emplace_back(a_text.substr(from, a_to - from));
			}
			from = a_next;
		};
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			if (a_text.substr(i).starts_with(full)) {
				cut(i + full.size(), i + full.size());
				i += full.size() - 1;
			} else if (a_text[i] == '.' && i + 1 < a_text.size() && a_text[i + 1] == ' ') {
				cut(i + 1, i + 2);
			}
		}
		cut(a_text.size(), a_text.size());
		return out;
	}

	// What to do, in this order: the flag, then the rest.
	struct Step
	{
		std::optional<bool> essential;  // set (true) or take off (false) our essential flag
		bool noRecovery = false;        // the engine must not stand them up on its own (went down)
		bool recovery = false;          // it may again (helped, or up)
		bool wentDown = false;
		bool ownUp = false;             // up by themselves: they went down in a duel
		bool health = false;            // give HEALTH_ON_UP of the most health (helped)
		bool standUp = false;           // end the bleedout by hand (the engine's own get-up did not come)
		std::optional<bool> moved;      // the wait for the move is over: at the new start (true), or up where they are (false)
		bool moveAgain = false;         // not there and no move on its way: ask for it again
		bool flagless = false;          // (with standUp) the down was no flag's: a save made while down, loaded
		bool kill = false;
		bool gotUp = false;
		bool fixCamera = false;         // end a bleedout camera nobody's down is in
		bool cameraStuck = false;       // CAMERA_TRIES ends did not take: said once, left alone
		bool bodyUp = false;            // have their body get up off the ground (Facts::bodyLies)
		bool endKnock = false;          // end a get-up off the ground that never ended by itself
		bool knockStuck = false;        // KNOCK_TRIES ends did not take: said once, left alone
		bool say = false;               // tell the others our down now (Said)
		int  remind = 0;                // tell our player this many seconds are left (0: nothing)
	};

	struct Counts
	{
		std::uint64_t downs = 0;
		std::uint64_t helped = 0;       // helps taken
		std::uint64_t helpsRefused = 0; // helps that came while not waiting
		std::uint64_t together = 0;     // new starts with the whole group down
		std::uint64_t moveLost = 0;     // ... whose move did not come in time: got up all the same
		std::uint64_t movesAgain = 0;   // moves asked for again: our player was not where they were sent
		std::uint64_t ownUps = 0;       // got up with nobody's help: a duel's down
		std::uint64_t gotUp = 0;
		std::uint64_t flagless = 0;     // downs no flag held (a save made while down, loaded): stood up
		std::uint64_t upElsewise = 0;   // stood up by another path while down (a console, a script): taken as up
		std::uint64_t standUps = 0;     // get-ups done by hand
		std::uint64_t bledOut = 0;
		std::uint64_t neverUp = 0;      // get-ups that never happened: ended in the bleed-out's death
		std::uint64_t kills = 0;        // kills asked (retries included)
		std::uint64_t cameraFixes = 0;
		std::uint64_t camerasStuck = 0; // stray cameras CAMERA_TRIES ends did not end
		std::uint64_t knocksEnded = 0;  // get-ups off the ground ended by hand (tries included)
		std::uint64_t knocksStuck = 0;  // ... that KNOCK_TRIES ends did not end
	};

	class Self
	{
	public:
		Step Frame(const Facts& a_facts, Clock::time_point a_now)
		{
			Step step;
			bleedOutAfter = a_facts.downFor;
			const auto played = last && !a_facts.paused ? a_now - *last : Clock::duration::zero();
			last = a_now;
			switch (phase) {
			case Phase::kUp:
				if (a_facts.down && a_facts.ours && !a_facts.dead) {
					phase = Phase::kDown;
					duel = a_facts.duel;
					downAt = a_now;
					reminded = 0;
					saidAt = a_now;
					++counts.downs;
					step.wentDown = step.noRecovery = step.say = true;
					break;
				}
				// A down no flag holds, ours or another's (a save made while down, loaded): nobody's to wait out. Never made
				// ours (that would be a fresh down, and a death that loads the same save again): after GET_UP_WAIT of play it
				// is ended as a helped one is, stood up by hand.
				if (a_facts.down && !a_facts.dead && !a_facts.ours && !a_facts.elsewise) {
					flagless += played;
					if (flagless >= GET_UP_WAIT) {
						phase = Phase::kGettingUp;
						gettingUp = GET_UP_WAIT;
						flagless = Clock::duration::zero();
						standUpAt = a_now;
						++counts.flagless;
						++counts.standUps;
						step.standUp = step.health = step.recovery = step.say = step.flagless = true;
					}
					break;
				}
				flagless = Clock::duration::zero();
				// Ours on while a friend is here and nothing else makes our player essential; never on a dead player.
				if (const bool want = a_facts.friends && !a_facts.elsewise && !a_facts.dead; want != a_facts.ours) {
					step.essential = want;
				}
				break;
			case Phase::kDown:
				if (a_facts.dead) {
					phase = Phase::kBledOut;  // a script's or a console's kill: their game loads the save
					step.say = true;
					break;
				}
				if (!a_facts.down) {
					phase = Phase::kUp;  // stood up by another path (a console's resurrect, a script): up it is
					++counts.upElsewise;
					step.gotUp = step.recovery = step.say = true;
					break;
				}
				keepOurs(a_facts, step);  // put back after a save took it off
				if (!a_facts.noRecovery) {
					step.noRecovery = true;  // the same
				}
				if (duel && a_now - downAt >= DUEL_DOWN) {
					StartUp(a_now);
					++counts.ownUps;
					step.ownUp = step.health = step.recovery = step.say = true;
					break;
				}
				if (a_now - downAt >= bleedOutAfter) {
					phase = Phase::kBledOut;
					++counts.bledOut;
					bleedOut(a_now, step);
					break;
				}
				for (const int at : REMIND_AT) {
					if (bleedOutAfter > std::chrono::seconds(at) + 5s && SecondsLeft(a_now) <= at && (reminded == 0 || at < reminded)) {
						reminded = at;
						step.remind = at;
					}
				}
				if (a_now - saidAt >= SAY_EVERY) {
					saidAt = a_now;
					step.say = true;
				}
				break;
			case Phase::kMoving:
				if (a_facts.dead) {
					phase = Phase::kBledOut;
					step.say = true;
					break;
				}
				if (!a_facts.down) {
					phase = Phase::kUp;
					++counts.gotUp;
					step.gotUp = step.recovery = step.say = true;
					break;
				}
				keepOurs(a_facts, step);
				if (!a_facts.noRecovery) {
					step.noRecovery = true;
				}
				{
					const auto frame = (std::min)(played, Clock::duration{ MOVE_FRAME });
					moving += frame;
					// Counted from the first frame that finds them there, or not there.
					landedFor = !a_facts.landed ? std::nullopt : std::optional{ landedFor ? *landedFor + frame : Clock::duration::zero() };
					elsewhereFor = a_facts.landed || a_facts.moveWaits ? std::nullopt : std::optional{ elsewhereFor ? *elsewhereFor + frame : Clock::duration::zero() };
				}
				if (const bool there = landedFor && *landedFor >= LANDED_FOR; there || a_facts.elsewhere || moving >= MOVE_MAX) {
					counts.moveLost += there ? 0 : 1;
					StartUp(a_now);
					step.moved = there;
					step.noRecovery = false;
					step.health = step.recovery = true;
				} else if (elsewhereFor && *elsewhereFor >= MOVE_AGAIN) {
					elsewhereFor.reset();
					++counts.movesAgain;
					step.moveAgain = true;
				}
				break;
			case Phase::kGettingUp:
				if (a_facts.dead) {
					phase = Phase::kBledOut;
					step.say = true;
					break;
				}
				if (!a_facts.down) {
					phase = Phase::kUp;
					++counts.gotUp;
					step.gotUp = step.recovery = step.say = true;
					break;
				}
				keepOurs(a_facts, step);
				gettingUp += played;
				if (gettingUp >= GET_UP_MAX) {
					phase = Phase::kBledOut;
					++counts.neverUp;
					bleedOut(a_now, step);
					break;
				}
				if (gettingUp >= GET_UP_WAIT && !a_facts.paused && (!standUpAt || a_now - *standUpAt >= GET_UP_RETRY)) {
					standUpAt = a_now;
					++counts.standUps;
					step.standUp = step.health = step.recovery = true;
				}
				break;
			case Phase::kBledOut:
				if (a_facts.dead) {
					break;  // the game's death goes on to its load
				}
				if (!a_facts.down) {
					phase = Phase::kUp;  // raised (a console's resurrect): up it is
					step.gotUp = step.recovery = step.say = true;
					break;
				}
				if (a_facts.ours) {
					step.essential = false;
				}
				if (!killAt || a_now - *killAt >= KILL_RETRY) {
					killAt = a_now;
					++counts.kills;
					step.kill = true;
				}
				break;
			}
			// A bleedout camera with nobody down or knocked in it (a get-up by any path that left it): ended. The
			// engine ends it only when the life state leaves bleedout (SetLifeState +693200 calls the camera's end, +8F9EB0),
			// and that end does nothing while the camera is still in its transition into the bleedout view, which then lands
			// with nobody down. A few ends at most; one that does not take is said once and left (no warning every 2 s).
			// A knock's is the knock's own: the engine puts a knocked player's camera in it (+7360D0, from the push's
			// +7237C0) and ends it when the knock does (+723FF0 calls +8F9EB0); ended under a lying player, the knock never
			// got up (the rig's knocks and H7: lying at knock state 5, its ragdoll never let go).
			if (a_facts.bleedCamera && !a_facts.down && !a_facts.knocked && !a_facts.dead) {
				if (!strayCameraSince) {
					strayCameraSince = a_now;
					cameraTries = 0;
				} else if (a_now - *strayCameraSince >= CAMERA_STRAY && (!cameraFixAt || a_now - *cameraFixAt >= CAMERA_RETRY)) {
					cameraFixAt = a_now;
					if (cameraTries < CAMERA_TRIES) {
						++cameraTries;
						++counts.cameraFixes;
						step.fixCamera = true;
					} else if (cameraTries == CAMERA_TRIES) {
						++cameraTries;
						++counts.camerasStuck;
						step.cameraStuck = true;
					}
				}
			} else {
				strayCameraSince.reset();
			}
			// One who went down while lying on the ground (paralysed, thrown) gets up twice at once: out of the bleedout
			// (SetLifeState's ActionBleedoutStop) and off the ground. The knock ends only with its own get-up's end
			// (GetUpEndHandler, +7CEC80, then +723FF0), and nothing of the engine's ends it later: cut off by the other, it
			// stayed at getting up. After a down of ours alone, and long past any get-up's length, it is ended as the engine
			// ends it. A knock with no down of ours is the engine's, as ever.
			// One whose knock was ended for a move has no knock left, and a body that still lies: it is told to get up, and the
			// knock's last state comes back with that. Once, as they come up, and not with a knock on (one the engine would not
			// end, as they were paralysed; a second throw): the engine gets those up itself, body and all, when it is over.
			if (step.gotUp) {
				fromGround = a_facts.knocked;
				risingFor = Clock::duration::zero();
				knockTries = 0;
				step.bodyUp = a_facts.bodyLies && !a_facts.knocked;
				riseComes = step.bodyUp ? Clock::duration{ RISE_COMES } : Clock::duration::zero();
			} else if (riseComes > Clock::duration::zero()) {
				riseComes -= played;
				if (a_facts.knocked) {
					fromGround = true;
					riseComes = Clock::duration::zero();
				}
			}
			if (fromGround && (a_facts.down || a_facts.dead || !a_facts.knocked)) {
				fromGround = false;
			}
			if (fromGround) {
				risingFor = a_facts.offGround ? risingFor + played : Clock::duration::zero();
				if (!a_facts.paused && risingFor >= KNOCK_STUCK + knockTries * KNOCK_RETRY && knockTries <= KNOCK_TRIES) {
					if (knockTries < KNOCK_TRIES) {
						++counts.knocksEnded;
						step.endKnock = true;
					} else {
						++counts.knocksStuck;
						step.knockStuck = true;
					}
					++knockTries;
				}
			}
			return step;
		}

		// A friend's help. Taken only while we wait for it: the first one gets us up, a second does nothing. The next frame
		// gives the health and lets the engine stand us up.
		bool Help(Clock::time_point a_now)
		{
			if (phase != Phase::kDown) {
				++counts.helpsRefused;
				return false;
			}
			StartUp(a_now);
			++counts.helped;
			helpPending = true;
			return true;
		}

		// Everybody is down: the group starts again. Taken only while we wait for help, never in a duel, and only for the down it
		// is about (a_down, as ThisDown said it): one that comes late would end the next down, with a friend on their feet. a_moved: a move of
		// our player was asked for just now, and they get up once it is done; else at once, where they lie.
		bool StartAgain(std::uint32_t a_down, bool a_moved, Clock::time_point a_now)
		{
			if (phase != Phase::kDown || duel || a_down != ThisDown()) {
				return false;
			}
			++counts.together;
			if (a_moved) {
				phase = Phase::kMoving;
				moving = Clock::duration::zero();
				landedFor.reset();
				elsewhereFor.reset();
			} else {
				StartUp(a_now);
				helpPending = true;
			}
			return true;
		}

		// What the frame after a help does first: the health given and the engine let stand us up (its own get-up).
		[[nodiscard]] bool TakeHelpPending()
		{
			return std::exchange(helpPending, false);
		}

		// A load or a new game: whatever was before is another world's. Our flag is judged again next frame; a down the
		// save holds is no flag's, and is stood up.
		void Forget()
		{
			phase = Phase::kUp;
			flagless = Clock::duration::zero();
			killAt.reset();
			standUpAt.reset();
			strayCameraSince.reset();
			cameraFixAt.reset();
			last.reset();
			helpPending = false;
			fromGround = false;
			riseComes = Clock::duration::zero();
		}

		[[nodiscard]] Phase Now() const { return phase; }
		// The number of the down our player is in, or was last in.
		[[nodiscard]] std::uint32_t ThisDown() const { return static_cast<std::uint32_t>(counts.downs); }
		[[nodiscard]] Said Says() const
		{
			return phase == Phase::kDown ? Said::kWaiting : phase == Phase::kGettingUp || phase == Phase::kMoving ? Said::kGettingUp : Said::kUp;
		}
		[[nodiscard]] bool InDuel() const { return phase == Phase::kDown && duel; }
		[[nodiscard]] bool WaitsForHelp() const { return phase == Phase::kDown; }
		[[nodiscard]] int SecondsLeft(Clock::time_point a_now) const
		{
			if (phase != Phase::kDown) {
				return 0;
			}
			const auto left = std::chrono::duration_cast<std::chrono::seconds>((duel ? DUEL_DOWN : bleedOutAfter) - (a_now - downAt) + 999ms).count();
			return static_cast<int>(std::clamp<long long>(left, 0, 0xFFFF));
		}

		Counts counts;

	private:
		std::chrono::seconds bleedOutAfter{ BLEED_OUT };

		void StartUp(Clock::time_point a_now)
		{
			phase = Phase::kGettingUp;
			gettingUp = Clock::duration::zero();
			standUpAt.reset();
			helpedAt = a_now;
			last = a_now;  // the get-up's play time counts from here
		}

		void keepOurs(const Facts& a_facts, Step& a_step) const
		{
			if (!a_facts.ours) {
				a_step.essential = true;
			}
		}

		void bleedOut(Clock::time_point a_now, Step& a_step)
		{
			a_step.essential = false;
			a_step.kill = true;
			a_step.say = true;
			killAt = a_now;
			++counts.kills;
		}

		Phase                            phase = Phase::kUp;
		Clock::time_point                downAt{};
		Clock::time_point                saidAt{};
		Clock::time_point                helpedAt{};
		Clock::duration                  gettingUp{};
		Clock::duration                  moving{};
		std::optional<Clock::duration>   landedFor;     // at the new start this long
		std::optional<Clock::duration>   elsewhereFor;  // ... or not there, with no move on its way
		Clock::duration                  flagless{};  // play time down with no flag, while up
		bool                             fromGround = false;  // up from a down, the ground's knock still on
		Clock::duration                  riseComes{};  // play time left for a body told to get up to begin it
		Clock::duration                  risingFor{};  // play time its last state has lasted
		int                              knockTries = 0;
		bool                             duel = false;  // this down is a duel's
		int                              reminded = 0;
		bool                             helpPending = false;
		std::optional<Clock::time_point> last;
		std::optional<Clock::time_point> killAt;
		std::optional<Clock::time_point> standUpAt;
		std::optional<Clock::time_point> strayCameraSince;
		std::optional<Clock::time_point> cameraFixAt;
		int                              cameraTries = 0;  // ends asked for the stray camera now
	};

	// ---- helping a friend up ----

	// Each frame, for a friend who waits for help: whether our player is near enough to help them (and able: standing,
	// alive, in the world, not in a menu). Near for HELP_TIME in a row is a help, sent; not again for HELP_AGAIN while they
	// still wait (the first was lost, or is on its way). Away or unable, the time starts again.
	class Helper
	{
	public:
		// a_distance: from our player to where the friend's stand-in lies (none: no stand-in here, so too far).
		// True: send a help now.
		bool Frame(bool a_waits, bool a_able, std::optional<float> a_distance, Clock::time_point a_now)
		{
			const Off off = !a_waits ? Off::kNotWaiting : !a_able ? Off::kUnable : !a_distance ? Off::kNoStandIn : *a_distance > HELP_RANGE ? Off::kFar : Off::kNone;
			if (off != Off::kNone) {
				if (nearSince) {
					// an approach that ended before its help: why (the rig read approaches=10 helpsSent=0, the cause unsaid)
					ended = off;
					++endedBy[static_cast<std::size_t>(off)];
				}
				nearSince.reset();
				return false;
			}
			if (!nearSince) {
				nearSince = a_now;
				++approaches;
			}
			if (a_now - *nearSince < HELP_TIME || (sentAt && a_now - *sentAt < HELP_AGAIN)) {
				return false;
			}
			sentAt = a_now;
			++sent;
			return true;
		}

		// Why an approach ends before its help (Frame): kNone, none ended.
		enum class Off : std::uint8_t
		{
			kNone,
			kNotWaiting,  // the friend no longer waits (helped, up, dead)
			kUnable,      // our player down, dead, in a menu or out of the world
			kNoStandIn,   // no stand-in of them here (taken away)
			kFar,         // past HELP_RANGE
		};
		static constexpr std::size_t OFF_COUNT = 5;
		[[nodiscard]] static constexpr std::string_view OffName(Off a_off)
		{
			constexpr std::string_view names[OFF_COUNT] = { "none", "notWaiting", "unable", "noStandIn", "far" };
			return names[static_cast<std::size_t>(a_off)];
		}
		// The last approach's end (kNone: none ended since it was read), taken once.
		[[nodiscard]] Off TakeEnded() { return std::exchange(ended, Off::kNone); }
		[[nodiscard]] std::uint64_t EndedBy(Off a_off) const { return endedBy[static_cast<std::size_t>(a_off)]; }

		// Whether our player is within reach and the help is under way (for the notice).
		[[nodiscard]] bool Helping() const { return nearSince.has_value(); }

		std::uint64_t approaches = 0;
		std::uint64_t sent = 0;

	private:
		std::optional<Clock::time_point> nearSince;
		std::optional<Clock::time_point> sentAt;
		Off                              ended = Off::kNone;
		std::uint64_t                    endedBy[OFF_COUNT]{};
	};

	// ---- a downed friend's stand-in ----

	// The stand-in of a friend on the ground kneels and gets up when they do, by the engine's own bleedout actions
	// (ActionBleedoutStart and ActionBleedoutStop, which SetLifeState, +693200, does as an actor's life state enters and
	// leaves the bleedout). Never by its life state, which would make it a stand-in that fell here
	// (src/game/StandInRules.h). Nothing is asked, and no try counted, before its body is there to do it (StandInBody). What
	// was asked is tracked by its form id and its body's graph: a new stand-in (placed again, a load) or a body made anew
	// stands, and is asked again. An action the engine turned away (its graph busy: a stagger, a get-up) is asked again
	// KNEEL_RETRY later, KNEEL_TRIES times, then every KNEEL_LATE for as long as it is still wanted, so none is left kneeling
	// with its friend up, or standing with its friend down. One helped up already (kGettingUp) does not begin to kneel; one
	// that never knelt is not told to rise.
	inline constexpr auto        KNEEL_RETRY = 1s;
	inline constexpr auto        KNEEL_LATE = 5s;
	inline constexpr std::size_t KNEEL_TRIES = 5;

	enum class Kneel : std::uint8_t
	{
		kNothing,
		kStart,  // do its bleedout's start action
		kStop,   // ... its stop action
	};

	// What the engine's own update of an actor asks for before it does anything with it (Actor::Update, +67A7E0, ID 37348;
	// SE +5D6FB0, 36357): its 3D and an attached cell; and the graph its 3D brings, which an action plays on.
	struct StandInBody
	{
		std::uintptr_t graph = 0;  // which graph (its address); 0: no 3D or no graph yet
		bool           attached = false;
	};

	class StandInKneel
	{
	public:
		// a_said: what its friend's game says of them; a_standIn: the stand-in now there (0: none).
		Kneel Frame(Said a_said, std::uint32_t a_standIn, const StandInBody& a_body, Clock::time_point a_now)
		{
			if (a_standIn == 0 || a_body.graph == 0) {
				shownOn = 0;
				return Kneel::kNothing;
			}
			if (!a_body.attached) {
				return Kneel::kNothing;  // the same body, held still: as it was once its cell is back
			}
			if (a_standIn != shownOn || a_body.graph != graph) {
				// A new body stands: it kneels only if its friend is down.
				shownOn = a_standIn;
				graph = a_body.graph;
				kneeling = false;
				tries = 0;
			}
			const bool wanted = a_said == Said::kWaiting || (a_said == Said::kGettingUp && kneeling);
			if (wanted == kneeling) {
				tries = 0;
				return Kneel::kNothing;
			}
			if (tries > 0 && a_now - askedAt < (tries < KNEEL_TRIES ? KNEEL_RETRY : KNEEL_LATE)) {
				return Kneel::kNothing;
			}
			askedAt = a_now;
			++tries;
			return wanted ? Kneel::kStart : Kneel::kStop;
		}

		// Whether the last action asked was done.
		void Took(bool a_taken)
		{
			if (a_taken) {
				kneeling = !kneeling;
				tries = 0;
			} else {
				++turnedAway;
			}
		}

		[[nodiscard]] bool Kneeling() const { return kneeling && shownOn != 0; }

		std::uint64_t turnedAway = 0;

	private:
		std::uint32_t     shownOn = 0;
		std::uintptr_t    graph = 0;
		bool              kneeling = false;  // what it last did
		std::size_t       tries = 0;         // turned away in a row
		Clock::time_point askedAt{};
	};

	// ---- the controls around our player's bleed-out ----

	// The engine's own, in SetLifeState (+693200; ControlMap's get and set of the two are
	// CommonLib's, +CEFB80 and +CEFBA0): our player going down keeps the controls on as the stored set (+CEFB30, only when none is stored,
	// NONE_STORED) and turns off activate, POV switch and jumping (BLEEDOUT_OFF, +CEFAA0); getting up it puts the stored set
	// back whole (+CEFB50). A stored set left from before (a down a load or a death ended, never put back) is what that
	// up puts back: the rig's H7, helped up with movement and looking off. What to store when our player goes down
	// instead: the stale set with the controls on now added (none: it is the engine's fresh one, or holds them all).
	inline constexpr std::uint32_t NONE_STORED = 0x80000000u;
	inline constexpr std::uint32_t BLEEDOUT_OFF = 0x424u;

	[[nodiscard]] constexpr std::optional<std::uint32_t> StoredOnDown(std::uint32_t a_enabled, std::uint32_t a_stored)
	{
		if (a_stored == NONE_STORED) {
			return std::nullopt;
		}
		const auto lacking = a_enabled & ~a_stored & ~BLEEDOUT_OFF;
		return lacking != 0 ? std::optional<std::uint32_t>{ a_stored | lacking } : std::nullopt;
	}

	// The controls on as our player went down (after the engine's BLEEDOUT_OFF) that are off once they are up: given
	// back (0: none). Whatever took them, it was the up's put back.
	[[nodiscard]] constexpr std::uint32_t LostOnUp(std::uint32_t a_enabledAtDown, std::uint32_t a_enabledNow)
	{
		return a_enabledAtDown & ~a_enabledNow & ~BLEEDOUT_OFF;
	}
}
