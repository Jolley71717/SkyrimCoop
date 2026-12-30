#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

// Miraak's end for more than one player (docs/DESIGN.md, "Miraak's end"), the rules, free of the game: tests/ApocryphaTests.cpp.
// What reads and changes the game is src/game/Apocrypha.cpp.
namespace ApocryphaRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr std::string_view QUEST = "DLC2MQ06";
	inline constexpr std::uint16_t    RIDES = 330;    // the dragon carries its rider to him: the books' reader is let go of on purpose
	inline constexpr std::uint16_t    FIGHT = 400;    // he and his dragons fight
	inline constexpr std::uint16_t    FALLS = 500;    // he is beaten, a ghost, and his death's scene begins
	inline constexpr std::uint16_t    DIES = 550;     // his death is called for, in every game
	inline constexpr std::uint16_t    RISES = 580;    // his book rises, and the quest makes our player its reader
	inline constexpr std::uint16_t    LEFT = 600;     // a player left Apocrypha: his body and the dragons are switched off, the quest stops
	inline constexpr std::size_t      DRAGONS = 3;

	// ---- the count of his dragons ----

	// How long a dragon has been dead before the count is mended: his script counts it as its death begins, and heals him then.
	inline constexpr auto SETTLE = 10s;

	// His script counts a dragon only while its own game's player is in Apocrypha, once they are near its body otherwise, and
	// dies only at exactly three. A game that comes to lead him may have missed one (its player came late), or count one again as
	// its player walks by the body: he would never die. So the count is the dragons that are dead.
	class Count
	{
	public:
		// What the count is to be: nothing while it is right, or a death is fresh. Never sooner, a session's end or not: the dragon is
		// dead before his script has counted it, and one put right in between is counted twice.
		std::optional<std::uint32_t> Look(std::uint32_t a_counted, std::uint32_t a_dead, Clock::time_point a_now)
		{
			if (a_counted == a_dead) {
				wrong.reset();
				return std::nullopt;
			}
			if (!wrong || wrongDead != a_dead) {
				wrong = a_now;
				wrongDead = a_dead;
			}
			if (a_now - *wrong < SETTLE) {
				return std::nullopt;
			}
			wrong.reset();
			return a_dead;
		}
		void Forget() { wrong.reset(); }

	private:
		std::optional<Clock::time_point> wrong;  // since when it is, with so many dead
		std::uint32_t                    wrongDead = 0;
	};

	// ---- the souls he gives back ----

	inline constexpr std::uint32_t SOULS = 3;  // his own script's, besides those he stole and one for each dragon

	[[nodiscard]] constexpr std::uint32_t SoulsDue(float a_stolen, std::uint32_t a_dragons)
	{
		return SOULS + (a_stolen > 0.0f ? static_cast<std::uint32_t>(a_stolen) : 0u) + a_dragons;
	}

	// Where his fight script is, as this world's save keeps it.
	enum class Script : std::uint8_t
	{
		kNone,   // not found
		kFight,  // it has not come to his death
		kDying,  // it leads his death here, and pays our player itself
		kDone,   // it paid, or was put here as our player was paid
	};
	[[nodiscard]] constexpr Script ScriptOf(bool a_found, std::string_view a_state)
	{
		// The engine keeps a state's name as it met it first, in any case.
		constexpr auto same = [](std::string_view a_a, std::string_view a_b) {
			if (a_a.size() != a_b.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_a.size(); ++i) {
				const auto lower = [](char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; };
				if (lower(a_a[i]) != lower(a_b[i])) {
					return false;
				}
			}
			return true;
		};
		return !a_found ? Script::kNone : same(a_state, "done") ? Script::kDone : same(a_state, "runningMiraakDeathState") ? Script::kDying : Script::kFight;
	}

	enum class Do : std::uint8_t
	{
		kNothing,
		kEnd,  // put his script at its end
		kPay,  // it is: our player gets their souls
	};

	// The script that leads his death pays its own game's player alone. Whoever was in the fight is paid here where this world's
	// script does not. That script's end is the receipt: the save keeps it, so no load pays twice, and it is there before the souls are.
	class Souls
	{
	public:
		// a_there: our player is in Apocrypha, in a session.
		Do Look(bool a_fight, bool a_dies, bool a_there, Script a_script)
		{
			if (!a_dies) {
				fought = fought || (a_fight && a_there);
				asked = paid = false;
				return Do::kNothing;
			}
			if (!fought || a_script == Script::kNone || a_script == Script::kDying) {
				return Do::kNothing;
			}
			if (a_script == Script::kDone) {
				if (!asked || paid) {
					return Do::kNothing;
				}
				paid = true;
				return Do::kPay;
			}
			asked = true;
			return Do::kEnd;  // again, paid or not: a call of its own that was still under way may have put it back
		}
		// A load: that our player was in the fight stays so for the session; what was paid is in the save.
		void NewWorld() { asked = paid = false; }
		void Clear() { *this = {}; }

		[[nodiscard]] bool Fought() const { return fought; }
		[[nodiscard]] bool Paid() const { return paid; }

	private:
		bool fought = false;
		bool asked = false;
		bool paid = false;
	};

	// ---- what the first to leave would end for the others ----

	// Whether a stage of the session's word waits here till our own player has left Apocrypha, which sets it in their own game too.
	[[nodiscard]] constexpr bool WaitsTillLeft(std::string_view a_quest, std::uint16_t a_stage, bool a_there)
	{
		return a_there && a_stage >= LEFT && a_quest == QUEST;
	}

	// ---- the way home ----

	// The marker a Black Book puts where its reader stands, and sends them back to. In the game of one who never read, it lies in
	// a cell of markers nobody can leave. Whether a move to a friend puts it where our player stands: they are not in
	// Apocrypha (there it is already the place they came from), nor in that cell.
	[[nodiscard]] constexpr bool PlacesWayHome(bool a_there, bool a_amongMarkers) { return !a_there && !a_amongMarkers; }

	// Who came to Apocrypha by another way than a book or such a move has the way home still in that cell, and whoever took it stands
	// there, in the save too. So it is mended wherever they are found so, in a session or not: the marker is put at a place outside,
	// and our player is sent to it.
	struct Place
	{
		bool there = false;          // our player is in Apocrypha
		bool amongMarkers = false;   // ... or in the cell of markers
		bool homeAmong = false;      // the way home leads into that cell
		bool scripted = false;       // a script holds our player's controls: it may have them there on purpose
		bool halted = false;         // the game stands still, or our player is in a scene
	};
	enum class Mend : std::uint8_t
	{
		kNothing,
		kMarker,  // put the way home outside
		kPlayer,  // send our player there
	};
	class WayHome
	{
	public:
		static constexpr auto STAYS = 5s;     // of play in that cell, with their controls: nothing is about to take them on
		static constexpr auto AT_MOST = 2min;  // of play there, whoever holds their controls, but for a scene

		Mend Look(const Place& a_at, Clock::time_point a_now)
		{
			const auto step = last ? std::min<Clock::duration>(a_now - *last, 2s) : Clock::duration{ 0 };  // a load, a stall: not all of it
			last = a_now;
			if (a_at.there) {
				stayed = among = {};
				return a_at.homeAmong ? Mend::kMarker : Mend::kNothing;  // a book puts it outside before it takes its reader in
			}
			stayed = a_at.amongMarkers && !a_at.scripted && !a_at.halted ? stayed + step : Clock::duration{ 0 };
			among = a_at.amongMarkers ? among + (a_at.halted ? Clock::duration{ 0 } : step) : Clock::duration{ 0 };
			if (stayed < STAYS && among < AT_MOST) {
				return Mend::kNothing;
			}
			if (a_at.homeAmong) {
				return Mend::kMarker;  // first, and at the next look our player
			}
			stayed = among = {};
			return Mend::kPlayer;
		}
		void Forget() { *this = {}; }

	private:
		std::optional<Clock::time_point> last;
		Clock::duration                  stayed{};
		Clock::duration                  among{};
	};

	// Miraak's quest holds no reader from the ride to him until his book rises, so that who goes down at his summit is not taken home
	// out of the fight. A friend's game may never have made the ride's stage. By this game's own quest, not the session's: its own
	// book rises by it, and makes our player the reader. Only at his summit: another Black Book read meanwhile is as ever.
	// The ride's stage alone is not enough there: it is made in every friend's game, and one on foot whose friend is lost before the
	// fight's would be shut in, with no fight and no risen book. On foot before the fight they are held as anywhere: nobody there is
	// hostile yet, and who goes down all the same is taken home, from where the book leads back to the summit (330 has set it so).
	[[nodiscard]] constexpr bool ReaderLeftOut(bool a_atSummit, bool a_rides, bool a_fight, bool a_rises, bool a_flyingMount)
	{
		return a_atSummit && !a_rises && (a_fight || (a_rides && a_flyingMount));
	}

	// Miraak's own Black Book takes its reader's controls and, unlike the others, is not told to give them back: the first visit's
	// scene does that, and its end (a stage of DLC2MQ02) tells the book to do it from then on. In the game of one who was not at that
	// visit the book was never told, and on the way home from his summit nothing gives them back. As it rises there (RISES) that scene
	// is long over, so it is told here.
	[[nodiscard]] constexpr bool TellsBook(bool a_there, bool a_rises, bool a_givesBack) { return a_there && a_rises && !a_givesBack; }

	// Alone, on the dragon's back to him: the game means to hold no reader, and no friend needs one. In a session a friend may be in
	// another book's part of that world meanwhile, and has to get out of it. The ride's stage alone does not say who rides: it is made
	// for every friend (QuestRules::FREES), whose own game may be anywhere there. The game sets it once its player is on a flying mount,
	// and takes the ride for over when they are on none (its scene 0401FB96), so that is asked too.
	[[nodiscard]] constexpr bool RidesAlone(bool a_session, bool a_inWorld, bool a_rides, bool a_rises, bool a_flyingMount)
	{
		return !a_session && a_inWorld && a_rides && !a_rises && a_flyingMount;
	}

	enum class Hold : std::uint8_t
	{
		kNothing,
		kHold,   // our player is to be its reader
		kLetGo,  // it is to hold nobody
	};

	// The Black Books' own quest sends home only whom it holds as its reader, and it takes no friend who came another way: the book
	// would take their controls and leave them there. Whether to have it hold our player now, or nobody (ReaderLeftOut).
	// Alone too: the session may have ended before they were held, and where that quest does not run (a guest whose own story never
	// came to Solstheim) a save forgets whom it held, a book's own reader as well.
	// One who leaves by a move to a friend, not by a book, is its reader still, and the quest answers the next time they go down,
	// wherever that is: it takes them "home" and gives them their controls in the middle of it. So it is to let go of them.
	class Reader
	{
	public:
		static constexpr auto AGAIN = 5s;  // the script machine answers later
		static constexpr auto AWAY = 30s;  // of play: a book just read holds its reader before they are there, and its own way out ends after it

		// a_paused: the game stands still, and its scripts. a_scripted: a script holds our player's controls, as a book's does from its
		// first page till it is done with its reader. a_ridesAlone: RidesAlone.
		Hold Look(bool a_there, bool a_held, bool a_leftOut, Clock::time_point a_now, bool a_paused = false, bool a_scripted = false, bool a_ridesAlone = false)
		{
			const auto step = last && !a_paused && !a_scripted ? std::min<Clock::duration>(a_now - *last, 2s) : Clock::duration{ 0 };  // a load, a stall: not all of it
			last = a_now;
			away = !a_there && a_held ? away + step : Clock::duration{ 0 };
			if (away >= AWAY) {
				away = {};  // refused, or not done: once more after the same wait
				return Hold::kLetGo;
			}
			if (!a_there || a_held != a_leftOut || (!a_held && (a_scripted || a_ridesAlone)) || (asked && a_leftOut == askedLeftOut && a_now - *asked < AGAIN)) {
				return Hold::kNothing;
			}
			asked = a_now;
			askedLeftOut = a_leftOut;  // the other ask does not wait for this one: the fight may begin as they are held
			return a_leftOut ? Hold::kLetGo : Hold::kHold;
		}
		void Forget() { *this = {}; }

	private:
		std::optional<Clock::time_point> asked;
		bool                             askedLeftOut = false;
		std::optional<Clock::time_point> last;
		Clock::duration                  away{};  // held, and not there
	};

	// The stage that raises his book is his death scene's, or a friend's word. A game that has neither (its friend was lost in the
	// middle, its own scene never came to its end) would leave our player on the summit with no way out: past RISES_AFTER of play
	// with him at his end, the stage is set here. Its scene waits first for him to come to where he dies, and only then calls for his
	// death: one that hangs there, or was lost with the friend, has FALLS_AFTER with no step forward, as he may have a way to go.
	inline constexpr auto RISES_AFTER = 120s;
	inline constexpr auto FALLS_AFTER = 300s;
	// That scene's first step waits for him to sit down where he dies, and nothing else ends it. He sits some ten seconds after he is
	// beaten; seen once, he never did. So where he is run here and stands this long in one place without sitting, it is given up sooner.
	// The stage calls for his death as the scene would (his own script then pays, and his body has what it has): only the scene's words
	// and the tentacle are missed. On his way he has the longer time.
	inline constexpr auto  SITS_AFTER = 60s;
	inline constexpr float STANDS_WITHIN = 64.0f;  // units: moved further, he is on his way, and the time begins anew
	struct Spot
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};
	[[nodiscard]] constexpr bool Within(const Spot& a_a, const Spot& a_b, float a_by)
	{
		const float x = a_a.x - a_b.x, y = a_a.y - a_b.y, z = a_a.z - a_b.z;
		return x * x + y * y + z * z <= a_by * a_by;
	}
	// Whether he is one who should sit and does not, as our game has him: it runs him (a copy sits by its runner's word), he is loaded
	// and alive, his scene plays in its first step, and he is not in a seat or getting into one (the scene asks for a sit state of 2).
	struct Sitter
	{
		bool          ours = false;
		bool          loaded = false;
		bool          dead = false;
		std::uint32_t sit = 0;
		std::int32_t  phase = -1;
	};
	[[nodiscard]] constexpr bool Stands(const Sitter& a_him) { return a_him.ours && a_him.loaded && !a_him.dead && a_him.sit < 2 && a_him.phase == 0; }
	enum class End : std::uint8_t
	{
		kNot,
		kFallen,  // he is beaten (FALLS)
		kOver,    // his death is called for, or he is dead
	};
	class Shut
	{
	public:
		static constexpr std::int32_t NO_SCENE = -1;

		// a_phase: how far his death's scene is in our own game, NO_SCENE when it does not play: each new step begins the wait anew
		// while he is only beaten. a_paused: the game stands still, and the scene with it. a_stands: where he stands and does not sit (Stands).
		bool Look(bool a_atSummit, End a_end, std::int32_t a_phase, bool a_rises, bool a_paused, Clock::time_point a_now, std::optional<Spot> a_stands = std::nullopt)
		{
			const auto step = last && !a_paused ? std::min<Clock::duration>(a_now - *last, 2s) : Clock::duration{ 0 };  // a load, a stall: not all of it
			last = a_now;
			const bool on = a_end != end || (a_end == End::kFallen && a_phase != phase && a_phase != NO_SCENE);
			end = a_end;
			phase = a_phase;
			if (!a_atSummit || a_end == End::kNot || a_rises) {
				waited = {};
				spot.reset();
				return false;
			}
			if (a_end != End::kFallen || !a_stands) {
				spot.reset();
			} else if (!spot || !Within(*spot, *a_stands, STANDS_WITHIN)) {
				spot = a_stands;
				stood = {};
			} else if (stood += step; stood >= SITS_AFTER) {
				waited = {};
				spot.reset();
				return true;
			}
			waited = on ? Clock::duration{ 0 } : waited + step;
			if (waited < (a_end == End::kOver ? RISES_AFTER : FALLS_AFTER)) {
				return false;
			}
			waited = {};
			return true;
		}
		void Forget() { *this = {}; }

	private:
		std::optional<Clock::time_point> last;
		Clock::duration                  waited{};
		End                              end = End::kNot;     // as of the last look
		std::int32_t                     phase = NO_SCENE;
		std::optional<Spot>              spot;  // where he stands without sitting, and for how long
		Clock::duration                  stood{};
	};

	// Whether a friend's blow on an NPC we run takes nothing: a ghost, whom no blow, shot or spell touches in the engine
	// (+6CD2F0 ID 38627, +6CCC50 ID 38626, +6D7B90 ID 38786 ask +6756B0 ID 37275 first). Their copy may be none for a moment.
	// A kill of a script's goes through, as in the engine (+A0E5A0).
	[[nodiscard]] constexpr bool PassesThrough(bool a_ghost, bool a_scriptKill) { return a_ghost && !a_scriptKill; }
}
