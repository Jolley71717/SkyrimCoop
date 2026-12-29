#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// What a stage another player set may do to our player (docs/DESIGN.md, "Quests", "What a friend's stage never takes"),
// free of the game so tests/KeepTests.cpp can run every rule; src/game/Keeps.cpp reads the game and asks these.
//
// A shared quest's stage is made in every game by the game's own `setstage`, so its fragment runs for our player too: what
// it gives, it gives each player, and what it takes, it would take from each: the 2000 gold a friend paid, the red
// nirnroots they had gathered, all our dragon souls, or our race, when it was the friend who became a vampire. So:
// - gold is never taken, nor all they carry, nor a value lowered (dragon souls) that the quest had not raised;
// - an item is taken only as far as the quest gave it to our player before (Ledger), or when it is the quest's own thing:
//   one it names by reference, or one it holds in an alias;
// - a spell that only harms who holds it (Serana's soul trap, DLC1VQ04 115: 45 health, magicka and stamina less) is not
//   put on them;
// - our player's race is never set, and a script that makes or cures a vampire is not run (CharacterCalls.h).
// All that only in a fragment run for a stage the session's word made here, or for one such a fragment sets, or a scene it
// starts sets (Marks: DLC1VQ04 112 only starts Serana's scene, and the scene's end sets 115, the curse). A
// stage our own player sets takes what it always took.
namespace KeepRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// What a story quest made here long after its players finished it gives our player (QuestRules::StoryStarter, and the ones
	// its end starts): what the story needs later, nothing they would have earned by playing. Shouts, perks, factions and
	// friendships are given by other functions and always are; every item a script adds is kept out but the ones here, and so
	// is every achievement: those stay for good. What a later quest needs of the things an object gives, not a stage, is given by
	// QuestRules::HANDED_THINGS (the Blood scroll). Nothing else left out is asked for by a later quest or talk (the scan's
	// -Handed and -Rewards, and every dialogue condition on an item).
	struct PastGift
	{
		std::uint32_t    item;
		std::string_view what;
	};
	inline constexpr std::array PAST_GIFTS{
		PastGift{ 0x000990DF, "the key to Delphine's secret room (MQ106 200): the Blades are met there later" },
	};

	[[nodiscard]] constexpr bool PastGives(std::uint32_t a_item)
	{
		return std::ranges::any_of(PAST_GIFTS, [&](const PastGift& a_gift) { return a_gift.item == a_item; });
	}

	// What was found when the functions the rules here are asked by were last looked up in the script engine.
	struct Looked
	{
		bool                     installed = false;  // the engine's hooks are in
		bool                     looked = false;     // the functions were looked up since
		std::vector<std::string> unlinked;           // the function's script is not there or not linked yet: asked again
		std::vector<std::string> lost;               // the script is linked, the function is not in it or is of another kind
	};

	// Whether a far friend's stage is kept off our player. kWaits is not final: a game that starts or loads links its
	// scripts one after another. kBroken is: a linked script gets no function more.
	enum class Guard : std::uint8_t
	{
		kWhole,
		kWaits,
		kBroken,
	};

	[[nodiscard]] inline Guard GuardOf(const Looked& a_looked)
	{
		if (!a_looked.installed || !a_looked.lost.empty()) {
			return Guard::kBroken;
		}
		return a_looked.looked && a_looked.unlinked.empty() ? Guard::kWhole : Guard::kWaits;
	}

	// ... and why not, for the log: every function of the kind that decides it. Empty: it is.
	[[nodiscard]] inline std::string WhyNot(const Looked& a_looked)
	{
		if (!a_looked.installed) {
			return "the script engine's hooks are not in";
		}
		if (GuardOf(a_looked) == Guard::kWaits && a_looked.unlinked.empty()) {
			return "the script engine was not looked at yet";
		}
		const bool  broken = !a_looked.lost.empty();
		std::string out;
		for (const auto& one : broken ? a_looked.lost : a_looked.unlinked) {
			out += (!out.empty() ? ", " : broken ? "not asked about: " : "not linked yet: ") + one;
		}
		return out;
	}

	inline constexpr auto GUARD_AGAIN = std::chrono::milliseconds{ 250 };  // a guard that waits is looked at again this often
	inline constexpr auto GUARD_LONG = std::chrono::seconds{ 60 };          // ... until it has waited this long with the player in the world
	inline constexpr auto GUARD_AGAIN_LONG = std::chrono::seconds{ 5 };     // ... and from then on this often

	// The guard over a session: whether the quests other plugins add are shared here now (ModRules::ApartHere). A broken
	// one stays broken until the session ends; one that waits settles either way, however late; the player is told of a broken one, or once it has waited GUARD_LONG.
	class GuardWatch
	{
	public:
		void See(const Looked& a_looked)
		{
			if (state == Guard::kBroken) {
				return;
			}
			state = GuardOf(a_looked);
			if (state != Guard::kWhole) {
				why = WhyNot(a_looked);
			}
		}

		// Before the session's first look nothing of it is made: the quests are as their records have them.
		[[nodiscard]] bool Shares() const { return !state || state == Guard::kWhole; }

		// Whether to look the functions up again now: what was found last is not final.
		bool AskNow(const Looked& a_looked, Clock::time_point a_now)
		{
			if (state == Guard::kBroken || GuardOf(a_looked) != Guard::kWaits || (asked && a_now - *asked < (Long() ? Clock::duration{ GUARD_AGAIN_LONG } : Clock::duration{ GUARD_AGAIN }))) {
				return false;
			}
			asked = a_now;
			return true;
		}

		// Each frame of the session. a_inWorld: our player is in a world; a loading screen or the main menu is no part of the
		// wait, as the engine may link nothing meanwhile.
		void Tick(bool a_inWorld, Clock::time_point a_now)
		{
			if (state == Guard::kWaits && a_inWorld && ticked) {
				waited += a_now - *ticked;
			}
			ticked = a_inWorld ? std::optional{ a_now } : std::nullopt;
		}

		// Whether to tell our player now that these quests are not shared: once a session.
		bool TellPlayer() { return (state == Guard::kBroken || (state == Guard::kWaits && Long())) && !std::exchange(toldPlayer, true); }

		// What it changed to since this was last asked, once each.
		std::optional<Guard> News()
		{
			if (state == told) {
				return std::nullopt;
			}
			told = state;
			return state;
		}

		[[nodiscard]] const std::string& Why() const { return why; }  // of the last look that was not whole
		void                             EndSession() { *this = {}; }

	private:
		[[nodiscard]] bool Long() const { return waited >= GUARD_LONG; }

		std::optional<Guard>             state, told;
		std::optional<Clock::time_point> ticked;  // the last frame in a world
		Clock::duration                  waited{};
		bool                             toldPlayer = false;
		std::optional<Clock::time_point> asked;
		std::string                      why;
	};

	// Whose doing a fragment is: our own player's, a stage of the session's word, or one of its past our player missed.
	enum class Whose : std::uint8_t
	{
		kOurs,
		kSession,
		kPast,
	};

	// Vyrthur's balcony (DLC1_BF_DunTempleQST, which each game plays for itself): its first stage, its last and a trigger on the way there
	// turn fast travel off, and what turns it on again is DLC1VQ07 140, after his end. That one is the session's: where a friend was
	// there first it is done already, and a player who comes to see the balcony later would have no fast travel for good. The fight would
	// not end either: a line of somebody dead is over as it begins (+3AB540, +3AB8B0), so its scenes go by, but each wave ends by
	// counting its enemies as they die, and those a friend killed do not die again. So past that stage it does not begin.
	inline constexpr std::string_view BALCONY = "DLC1_BF_DunTempleQST";
	inline constexpr std::uint32_t    BALCONY_TRIGGER = 0x0144EF;  // of Dawnguard.esm, without its place in the load order
	inline constexpr std::string_view BALCONY_STORY = "DLC1VQ07";
	inline constexpr std::uint16_t    BALCONY_OVER = 140;
	inline constexpr std::uint16_t    BALCONY_LAST = 700;  // the fight won: from here on it ends by itself
	// Whether it may begin (its triggers call Start and SetStage), and whether one that runs is to be ended for it: its music, the
	// weather held over the sky and fast travel would stay as the fight has them for good.
	[[nodiscard]] constexpr bool MayBeginFight(std::string_view a_quest, bool a_over) { return a_quest != BALCONY || !a_over; }
	[[nodiscard]] constexpr bool EndsFight(bool a_over, bool a_runs, bool a_won) { return a_over && a_runs && !a_won; }
	// The fight's end also opens the hall to the balcony, where the prelate and the bow are: a hall whose fight was never won here is
	// opened for it. a_stands: the roof that end takes away is there still. a_loaded: it and what remains of it are, as the second's
	// collision goes by its animation (read from its mesh: a box on a node of its own that the animation moves).
	[[nodiscard]] constexpr bool OpensHall(bool a_over, bool a_won, bool a_stands, bool a_loaded) { return a_over && !a_won && a_stands && a_loaded; }
	inline constexpr std::uint32_t BALCONY_ROOF = 0x00D093;     // these are of Dawnguard.esm, without its place in the load order
	inline constexpr std::uint32_t BALCONY_REMAINS = 0x01A3F7;
	// What the fight's stages 200, 700, 800 and 810 switch off besides the roof. The bow's pedestal is not touched: 810 lowers it, and
	// the story's 150 raises it, which may be done already.
	inline constexpr std::array<std::uint32_t, 8> BALCONY_OFF{
		0x003626,  // the shield of ice about the throne
		0x019D1C,  // icicles
		0x002886,  // the fight's lights
		0x012CE2,  // what hides the balcony
		0x01959B,  // a trigger that holds a weather over the sky
		BALCONY_TRIGGER,
		0x0144F0,  // the triggers of a vampire's sunlight
		0x0145CA,  // the trigger that keeps a dragon on the ground
	};
	inline constexpr std::array<std::uint32_t, 2> BALCONY_ZERO{ 0x00E8D9, 0x0145CB };  // globals: no vampire lord, no flying dragon
	[[nodiscard]] constexpr bool OfBalcony(std::string_view a_quest, std::uint32_t a_object)
	{
		return a_quest == BALCONY || (a_object != 0 && (a_object & 0xFFFFFF) == BALCONY_TRIGGER);
	}
	// Whether a script may turn fast travel on or off (Game.EnableFastTravel). a_over: BALCONY_OVER is done here.
	[[nodiscard]] constexpr bool MaySetTravel(bool a_on, bool a_ofBalcony, bool a_over) { return a_on || !a_ofBalcony || !a_over; }

	// Whether a fragment may set our player's race: who becomes a vampire, or is one no more, is who chose it. The functions of
	// CharacterCalls.h are stopped before they come to it; this holds for a script not among them.
	[[nodiscard]] constexpr bool MaySetRace(Whose a_whose) { return a_whose == Whose::kOurs; }

	// Whether a fragment may start another quest, or set a stage of it. One that each player plays for themselves
	// (a_own: QuestRules::OnlyItsPlayerBegins) begins by its own player's doing alone. Harkon's lesson, which DLC1VQ02 40 begins, locks
	// a door and lets nobody speak to Harkon until the one he bit has finished it as a vampire lord: a friend could never end
	// it, nor go on in the vampires' story. One that runs here is moved on and ended as ever (MQ102 160 ends MQ102A).
	[[nodiscard]] constexpr bool MayBegin(Whose a_whose, bool a_own, bool a_runs) { return a_whose == Whose::kOurs || !a_own || a_runs; }

	// Whether the script of an object a friend used may put a spell on our player: one they cast, as a teacher's. A blessing, a
	// standing stone's sign, a disease, a werewolf's power is what the friend chose.
	[[nodiscard]] constexpr bool MayAddSpellByFriend(bool a_ordinary) { return a_ordinary; }

	inline constexpr auto        MADE_FOR = 30s;  // a stage made or a quest started for the session: its event comes within this
	inline constexpr std::size_t MAX_LEDGER = 4096;
	inline constexpr int         MAX_COUNT = 1'000'000;

	enum class Kind : std::uint32_t
	{
		kItem = 0,   // id: the item's form
		kValue = 1,  // id: ValueId of the actor value's name; count: how much it was raised, rounded up
	};

	// An actor value's name as an id, any case (FNV-1a).
	[[nodiscard]] constexpr std::uint32_t ValueId(std::string_view a_name)
	{
		std::uint32_t hash = 2166136261u;
		for (const char c : a_name) {
			hash = (hash ^ static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c)) * 16777619u;
		}
		return hash;
	}

	// What each quest gave our player and has not taken back, saved with the game.
	class Ledger
	{
	public:
		struct Row
		{
			std::uint32_t quest = 0;
			Kind          kind = Kind::kItem;
			std::uint32_t id = 0;
			std::int32_t  count = 0;
		};

		void Give(std::uint32_t a_quest, Kind a_kind, std::uint32_t a_id, int a_count)
		{
			if (a_quest == 0 || a_id == 0 || a_count <= 0) {
				return;
			}
			const Key  key{ a_quest, a_kind, a_id };
			const auto it = rows.find(key);
			if (it == rows.end()) {
				if (rows.size() < MAX_LEDGER) {
					rows.emplace(key, (std::min)(a_count, MAX_COUNT));
				}
				return;
			}
			it->second = (std::min)(it->second + (std::min)(a_count, MAX_COUNT), MAX_COUNT);
		}

		[[nodiscard]] int Holds(std::uint32_t a_quest, Kind a_kind, std::uint32_t a_id) const
		{
			const auto it = rows.find(Key{ a_quest, a_kind, a_id });
			return it == rows.end() ? 0 : it->second;
		}

		// Takes back up to a_count; how many the quest had given.
		int Take(std::uint32_t a_quest, Kind a_kind, std::uint32_t a_id, int a_count)
		{
			const auto it = rows.find(Key{ a_quest, a_kind, a_id });
			if (it == rows.end() || a_count <= 0) {
				return 0;
			}
			const int took = (std::min)(a_count, it->second);
			if ((it->second -= took) == 0) {
				rows.erase(it);
			}
			return took;
		}

		[[nodiscard]] std::vector<Row> Rows() const
		{
			std::vector<Row> out;
			out.reserve(rows.size());
			for (const auto& [key, count] : rows) {
				out.push_back({ std::get<0>(key), std::get<1>(key), std::get<2>(key), count });
			}
			return out;
		}

		void Load(const std::vector<Row>& a_rows)
		{
			rows.clear();
			for (const auto& row : a_rows) {
				Give(row.quest, row.kind, row.id, row.count);
			}
		}

		[[nodiscard]] std::size_t Size() const { return rows.size(); }

	private:
		using Key = std::tuple<std::uint32_t, Kind, std::uint32_t>;
		std::map<Key, int> rows;
	};

	// A quest's script takes a_count of an item from our player.
	struct Taking
	{
		bool          session = false;  // for a stage another player set
		bool          gold = false;
		bool          questThing = false;  // the quest names it by reference, or holds it in an alias
		std::uint32_t quest = 0;
		std::uint32_t item = 0;
		int           count = 0;
	};

	// How many of them it may take. What the quest gave is off its ledger once taken, whoever set the stage.
	[[nodiscard]] inline int MayTake(Ledger& a_ledger, const Taking& a_taking)
	{
		const int count = (std::max)(a_taking.count, 0);
		const int given = a_ledger.Take(a_taking.quest, Kind::kItem, a_taking.item, count);
		if (!a_taking.session) {
			return count;
		}
		if (a_taking.gold) {
			return 0;
		}
		return a_taking.questThing ? count : given;
	}

	// A quest's script changes one of our player's values by a_by; what it may change it by.
	[[nodiscard]] inline float MayChange(Ledger& a_ledger, bool a_session, std::uint32_t a_quest, std::uint32_t a_value, float a_by)
	{
		if (!(a_by < 0.0f)) {  // raised (or no number at all): the engine's own business
			if (a_by > 0.0f) {
				a_ledger.Give(a_quest, Kind::kValue, a_value, static_cast<int>((std::min)(a_by, static_cast<float>(MAX_COUNT)) + 0.999f));
			}
			return a_by;
		}
		const float asked = (std::min)(-a_by, static_cast<float>(MAX_COUNT));
		const int   given = a_ledger.Take(a_quest, Kind::kValue, a_value, static_cast<int>(asked + 0.999f));
		return a_session ? -(std::min)(-a_by, static_cast<float>(given)) : a_by;
	}

	// Whether a quest's script may put a spell on our player. a_constant: one that works by being held (an ability, a
	// disease), not one they cast; a_harmful, a_effects: how many of its effects harm who has them, of how many.
	[[nodiscard]] constexpr bool MayAddSpell(bool a_session, bool a_constant, std::size_t a_harmful, std::size_t a_effects)
	{
		return !a_session || !a_constant || a_effects == 0 || a_harmful < a_effects;
	}

	// Whose doing a fragment is, and whether the player who did it was far from ours (StageMoves.h): then it moves and holds
	// nobody here. Our own player's doing is never far.
	struct By
	{
		Whose whose = Whose::kOurs;
		bool  away = false;
		bool  before = false;  // done before now, nobody knows when: a stage caught up with
		Clock::time_point heard{};  // when the session's word of it was heard, which may be long before it is made here; none: as it runs

		constexpr By() = default;
		constexpr By(Whose a_whose, bool a_away = false, bool a_before = false, Clock::time_point a_heard = {}) :
			whose(a_whose), away(a_away && a_whose != Whose::kOurs), before(a_before && a_whose != Whose::kOurs), heard(a_whose != Whose::kOurs ? a_heard : Clock::time_point{}) {}
		constexpr operator Whose() const { return whose; }
	};

	inline constexpr float BESIDE = 4096.0f;  // as near as a friend is whose stage may take our player along (QuestSync)

	// ... of a run of an object's script a friend's stand-in began by using the object: the stages and scenes it starts are the
	// session's, as that friend's word of them would be. a_near: our player is by the object, and so by the friend.
	[[nodiscard]] constexpr By ByFriendsUse(bool a_near) { return { Whose::kSession, !a_near }; }

	// Whether a script's Actor.Resurrect is the session's raise wherever they lie (CopyHealth::Raises): a stage's fragment asks for it,
	// which runs in every game of the session, and the stage was set just now. One caught up with says nothing: they may have died since.
	// Any other script's is each game's own: two of the game's bring their boss back as its cell resets (OnReset).
	[[nodiscard]] constexpr bool StageRaises(std::uint32_t a_quest, bool a_line, std::uint32_t a_scene, std::string_view a_function, By a_by)
	{
		constexpr std::string_view FRAGMENT = "fragment_";
		return a_quest != 0 && !a_line && a_scene == 0 && !a_by.before && a_by.whose != Whose::kPast && a_function.size() > FRAGMENT.size() &&
		       std::ranges::equal(a_function.substr(0, FRAGMENT.size()), FRAGMENT, [](char a_a, char a_b) { return (a_a >= 'A' && a_a <= 'Z' ? a_a - 'A' + 'a' : a_a) == a_b; });
	}

	// Which fragments run for the session's word. Before a stage is made here (or a quest started) it is marked; its event
	// names it, and the fragment the game then runs for it is remembered by its quest and its name, which is how a script
	// on its way is told again (its first frame). A fragment that runs for our own player's stage is forgotten.
	class Marks
	{
	public:
		void Stage(std::uint32_t a_quest, std::uint16_t a_stage, Clock::time_point a_now, By a_by = Whose::kSession) { stages[{ a_quest, a_stage }] = { a_now, a_by }; }
		void Start(std::uint32_t a_quest, Clock::time_point a_now, By a_by = Whose::kSession) { starts[a_quest] = { a_now, a_by }; }

		// Our player's own script starts it, not the session's past: an older mark no longer says whose it is.
		void OurStart(std::uint32_t a_quest) { starts.erase(a_quest); }

		// The game says a stage was set: whether for the session's word. a_startUp: one of the quest's start-up stages, set
		// by its start.
		[[nodiscard]] By WhoseStage(std::uint32_t a_quest, std::uint16_t a_stage, bool a_startUp, Clock::time_point a_now)
		{
			std::erase_if(stages, [&](const auto& a_e) { return a_now - a_e.second.first > MADE_FOR; });
			std::erase_if(starts, [&](const auto& a_e) { return a_now - a_e.second.first > MADE_FOR; });
			if (const auto it = stages.find({ a_quest, a_stage }); it != stages.end()) {
				return it->second.second;
			}
			const auto it = a_startUp ? starts.find(a_quest) : starts.end();
			return it != starts.end() ? it->second.second : By{};
		}

		// Whether a quest was started last for a finished story quest our player is brought through (within MADE_FOR).
		[[nodiscard]] bool StartedByPast(std::uint32_t a_quest, Clock::time_point a_now) const
		{
			const auto it = starts.find(a_quest);
			return it != starts.end() && it->second.second == Whose::kPast && a_now - it->second.first <= MADE_FOR;
		}

		[[nodiscard]] bool OfSession(std::uint32_t a_quest, std::uint16_t a_stage, bool a_startUp, Clock::time_point a_now) { return WhoseStage(a_quest, a_stage, a_startUp, a_now) != Whose::kOurs; }

		void Fragment(std::uint32_t a_quest, std::string_view a_name, By a_by)
		{
			if (a_by.whose != Whose::kOurs) {
				fragments[a_quest][Lower(a_name)] = a_by;
			} else if (const auto it = fragments.find(a_quest); it != fragments.end()) {
				it->second.erase(Lower(a_name));
			}
		}

		[[nodiscard]] By Runs(std::uint32_t a_quest, std::string_view a_name) const
		{
			const auto it = fragments.find(a_quest);
			if (it == fragments.end()) {
				return {};
			}
			const auto at = it->second.find(Lower(a_name));
			return at != it->second.end() ? at->second : By{};
		}

		// A fragment, or a script it called, starts a scene: whether what the scene's own fragments do is the session's.
		void Scene(std::uint32_t a_scene, By a_by)
		{
			if (a_by.whose != Whose::kOurs) {
				scenes[a_scene] = a_by;
			} else {
				scenes.erase(a_scene);
			}
		}

		[[nodiscard]] By PlaysScene(std::uint32_t a_scene) const
		{
			const auto it = scenes.find(a_scene);
			return a_scene != 0 && it != scenes.end() ? it->second : By{};
		}

		// Whose a run is. One that a talk's line began is our player's always: a line's fragment and a stage's may have one name
		// in one quest (Fragment_0), and a friend's stage 10 of MG01 would else make our purchase from Nirya the session's.
		[[nodiscard]] By Of(bool a_line, std::uint32_t a_scene, std::uint32_t a_quest, std::string_view a_name) const
		{
			return a_line ? By{} : a_scene != 0 ? PlaysScene(a_scene) : Runs(a_quest, a_name);
		}

		void Clear()
		{
			scenes.clear();
			stages.clear();
			starts.clear();
			fragments.clear();
		}

	private:
		// Script names are the same in any case.
		[[nodiscard]] static std::string Lower(std::string_view a_name)
		{
			std::string out{ a_name };
			std::ranges::transform(out, out.begin(), [](char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; });
			return out;
		}

		using Mark = std::pair<Clock::time_point, By>;

		std::map<std::pair<std::uint32_t, std::uint16_t>, Mark>  stages;
		std::map<std::uint32_t, Mark>                            starts;
		std::map<std::uint32_t, std::map<std::string, By>>       fragments;
		std::map<std::uint32_t, By>                              scenes;
	};
}
