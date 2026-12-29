#pragma once

#include "game/QuestMendRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

// Our player shut in by a stage that locks the doors behind whoever went on (docs/DESIGN.md, "Shut in behind a friend"). A stage's
// fragment runs in every game of a session, also in that of a player who is not through the doors yet: a lock for a key nobody
// has then holds them for good. Every such place is a row; which stages lock what is listed by tools/questscan.ps1 -Locks. Our
// player is brought to a friend who is through, or, with none, put where the row says. The same for a room shut on a player who stands
// before its door and belongs inside. Two load doors that lead to each other
// have one lock (+301360, ID 20223; SE 19818). Free of the game.
namespace ShutInRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr std::uint32_t TAMRIEL = 0x0000003C;
	inline constexpr std::uint32_t SOVNGARDE = 0x0002EE41;
	inline constexpr std::uint32_t SOLITUDE = 0x00037EDF;  // the worlds inside the walls
	inline constexpr std::uint32_t MARKARTH = 0x00016D71;
	inline constexpr std::uint32_t TOWER = 0x00019454;     // the Emperor's tower in Castle Dour
	inline constexpr std::uint32_t HOUSE = 0x00018BE9;     // the abandoned house in Markarth
	inline constexpr std::uint32_t SHACK = 0x00050F1E;     // where Astrid brings a sleeper
	inline constexpr std::uint32_t VALOR = 0x00095C44;     // the Hall of Valor
	inline constexpr std::uint32_t EMBASSY = 0x00018C92;   // as a location: every room of it
	inline constexpr std::uint32_t PARTY = 0x0007C98B;     // the party's cell; the kitchen and the guards' rooms are in it too
	inline constexpr std::uint32_t BARRACKS = 0x0006DAA0;  // its only door leads to the front court

	struct At
	{
		std::uint32_t cell = 0;   // an interior
		std::uint32_t world = 0;  // or a worldspace
		float         x = 0.0f, y = 0.0f, z = 0.0f;
	};

	// Whether that spot is on the party's side of the embassy's doors: the hall, the bar and the passage behind it, or the front
	// court. Read from the navigation meshes with those doors and the gate taken for walls.
	[[nodiscard]] constexpr bool PartySide(const At& a_at)
	{
		if (a_at.cell == PARTY) {
			const bool kitchen = a_at.x > -1300.0f && a_at.x < -745.0f && a_at.y < -100.0f;
			return a_at.y > -700.0f && a_at.z < 200.0f && !kitchen;  // upstairs and the guards' rooms lie on the other side
		}
		return a_at.cell == 0 && a_at.world == TAMRIEL && a_at.x > -81300.0f && a_at.x < -79000.0f && a_at.y > 111700.0f && a_at.y < 114600.0f && a_at.z < -2000.0f && a_at.z > -2700.0f;
	}
	[[nodiscard]] constexpr bool PartyHall(const At& a_at) { return a_at.cell != 0 && PartySide(a_at); }
	[[nodiscard]] constexpr bool InShack(const At& a_at) { return a_at.cell == SHACK; }
	[[nodiscard]] constexpr bool InValor(const At& a_at) { return a_at.cell == VALOR; }
	[[nodiscard]] constexpr bool InSovngarde(const At& a_at) { return a_at.cell == VALOR || (a_at.cell == 0 && a_at.world == SOVNGARDE); }

	// Whether a friend there (a_location: the room's) is one to be brought to.
	// Past the embassy's doors, in one of its rooms. Not in its grounds: where those begin is not told apart from the front court's
	// here, and they go in again at once.
	[[nodiscard]] constexpr bool Beyond(const At& a_at, std::uint32_t a_location)
	{
		return a_at.cell != 0 && a_location == EMBASSY && a_at.cell != BARRACKS && !PartySide(a_at);
	}
	[[nodiscard]] constexpr bool OutOfParty(const At& a_at, std::uint32_t) { return !PartySide(a_at); }
	// On the field before the Hall. Not one at home: our player would miss the end of the story.
	[[nodiscard]] constexpr bool OnTheField(const At& a_at, std::uint32_t) { return a_at.cell == 0 && a_at.world == SOVNGARDE; }

	// Outdoors in the same city, on the bridge from the tower too. Whoever is farther off has left it behind.
	[[nodiscard]] constexpr bool InSolitude(const At& a_at, std::uint32_t) { return a_at.cell == 0 && a_at.world == SOLITUDE; }
	[[nodiscard]] constexpr bool InMarkarth(const At& a_at, std::uint32_t) { return a_at.cell == 0 && a_at.world == MARKARTH; }

	// Harkon's hall in Castle Volkihar (Dawnguard.esm's, Row::plugin), and before its door outside.
	inline constexpr std::uint32_t HALL = 0x00000803;
	[[nodiscard]] constexpr bool AtHallDoor(const At& a_at)
	{
		const float x = a_at.x + 175853.0f, y = a_at.y - 148455.0f;
		return a_at.cell == 0 && a_at.world == TAMRIEL && x * x + y * y < 1000.0f * 1000.0f;
	}
	[[nodiscard]] constexpr bool InHall(const At& a_at, std::uint32_t) { return a_at.cell == HALL; }

	// The last room of Kilkreath, behind the door that shuts itself on whoever goes in (KilkreathRuins03), and Meridia's sky above
	// her statue, where the one who took the sword hears her out: nobody is brought up there.
	inline constexpr std::uint32_t KILKREATH = 0x00027D1C;
	[[nodiscard]] constexpr bool InKilkreath(const At& a_at) { return a_at.cell == KILKREATH && a_at.x > 8992.0f; }
	[[nodiscard]] constexpr bool OutOfKilkreath(const At& a_at, std::uint32_t)
	{
		const float x = a_at.x + 93900.0f, y = a_at.y - 101300.0f;
		return !InKilkreath(a_at) && !(a_at.cell == 0 && a_at.world == TAMRIEL && a_at.z > 10000.0f && x * x + y * y < 8000.0f * 8000.0f);
	}
	// What shuts that door: each time our own player walks in, whatever the quest is at.
	inline constexpr QuestMendRules::Own KILKREATH_DOOR{ "the last door of Kilkreath", "Skyrim.esm", { 0x000CB3AC, 0x0009BE57, 0x0009BE5B, 0x000C583D, 0x0007F829 },
        { QuestMendRules::Shape{ "DA09CloseLockDoor", "OnTriggerEnter", 4, { "GetPlayer", "GetOpenState", "Activate", "Lock" } } } };

	// What our player is told.
	enum class Told : std::uint8_t
	{
		kOutside,  // before the embassy's front door
		kKitchen,  // past the party's doors
		kValor,    // before the Hall of Valor's doors
		kHome,     // back from Sovngarde
		kTower,    // before the tower's door
		kHouse,    // before the house's
		kHall,     // inside Harkon's hall
	};

	struct Row
	{
		const char*                  spotName;   // of the place, for the log
		const char*                  quest;      // its editor ID
		std::uint16_t                shuts = 0;  // the stage that locks the doors
		std::uint16_t                over = 0;   // from this one on the row is over
		bool (*inside)(const At&) = nullptr;     // the place our player is shut in
		std::array<std::uint32_t, 4> locks{};    // every way out of it: all locked for a key
		bool (*friendOut)(const At&, std::uint32_t) = nullptr;  // none: nobody is gone to
		bool (*waits)(const At&) = nullptr;                     // a friend there still has something to do with our player: not yet (WAITS)
		// With no friend to go to: by the marker of this load door, on its other side, in that world; or to this reference; or here.
		std::uint32_t door = 0;
		std::uint32_t world = 0;
		std::uint32_t marker = 0;
		At            spot{};
		Told          told = Told::kOutside;
		// The game played alone may leave a player in there too. So alone they are only helped with one of these done, which nobody does
		// from in there, or where a friend was seen past the doors.
		std::array<std::uint16_t, 6> proof{};
		bool                         controls = false;  // the stage left out would have given the controls back
		const char*                  plugin = nullptr;   // whose ids locks, door, marker, spot.cell and the cells asked about are, without its place in the load order; none: Skyrim.esm
		// The stage may be left out here (it moves whoever did it): then it counts as done with this thing, which it takes
		// away, switched off (QuestRules::STAGE_SWITCHES does that for a stage left out).
		std::uint32_t              gone = 0;
		const QuestMendRules::Own* own = nullptr;  // what of the game's the row was made for: not where another plugin changed it
		bool                         keyOnBody = false;  // the game played alone leaves the key on a body in there: not while it is to be had
	};

	inline constexpr std::array ROWS{
		// "Dragonslayer": the heroes go to the field, and the Hall's four doors are locked, never to open again
		Row{ .spotName = "the Hall of Valor", .quest = "MQ305", .shuts = 100, .over = 300, .inside = InValor, .locks = { 0x00095F3E, 0x000227C9, 0x00022F00, 0x00022F01 }, .friendOut = OnTheField,
			.door = 0x00095F3E, .world = SOVNGARDE, .told = Told::kValor },
		// ... and it ended here without the stage that takes the player home: nobody in Sovngarde does that any more
		Row{ .spotName = "Sovngarde", .quest = "MQ305", .shuts = 300, .over = 260, .inside = InSovngarde, .waits = InSovngarde, .marker = 0x0009E096, .told = Told::kHome, .controls = true },
		// "Diplomatic Immunity": the doors between the party and the rest of the embassy, once Malborn is through, and the front gate. They
		// take no pick, and fast travel is off
		Row{ .spotName = "the embassy", .quest = "MQ201", .shuts = 165, .over = 230, .inside = PartySide, .locks = { 0x000365E8, 0x0007DF48 }, .friendOut = Beyond,
			.spot = { .cell = PARTY, .x = -911.0f, .y = -200.0f }, .told = Told::kKitchen, .proof = { 180, 200, 202, 205, 208, 210 } },
		// ... once the group has left: the gate takes a pick and fast travel is on again, but the hall's front door is locked. Played alone
		// nobody is in there then: what sets that stage finds the player outside, and every way back in is locked
		Row{ .spotName = "the embassy", .quest = "MQ201", .shuts = 230, .over = 0, .inside = PartyHall, .locks = { 0x000365E8, 0x0007C98F }, .friendOut = OutOfParty,
			.door = 0x0007C98F, .world = TAMRIEL, .told = Told::kOutside },
		// "To Kill an Empire": the killer is out on the bridge, and both ways into the tower are locked until the quest's end (200), which is
		// set in the Sanctuary. Before 70 they are locked too, as the quest wants it: its stage 60 opens the way to the bridge
		Row{ .spotName = "the Emperor's tower", .quest = "DB09", .shuts = 70, .over = 200, .inside = [](const At& a_at) { return a_at.cell == TOWER; }, .locks = { 0x000199D9, 0x00075B5B }, .friendOut = InSolitude,
			.door = 0x000199D9, .world = SOLITUDE, .told = Told::kTower },
		// "The House of Horrors" failed, as the priest was attacked outside: its only door is locked, and the quest is over
		Row{ .spotName = "the abandoned house", .quest = "DA10", .shuts = 500, .over = 0, .inside = [](const At& a_at) { return a_at.cell == HOUSE; }, .locks = { 0x00018BF9 }, .friendOut = InMarkarth,
			.door = 0x00018BF9, .world = MARKARTH, .told = Told::kHouse },
		// Astrid's shack: its key comes with one talk of hers, in the talker's game alone, and she has it only at DB02 30. That talk sets
		// 40, so once a friend had it she has no key for our player. Before it the quest holds a player there on purpose
		Row{ .spotName = "Astrid's shack", .quest = "DB02", .shuts = 40, .over = 220, .inside = InShack, .locks = { 0x00050F28 }, .door = 0x00050F28, .world = TAMRIEL, .told = Told::kHouse, .keyOnBody = true },
		// ... or she was killed (220): the key is on her, unless a friend took it
		Row{ .spotName = "Astrid's shack", .quest = "DB02", .shuts = 220, .over = 0, .inside = InShack, .locks = { 0x00050F28 }, .door = 0x00050F28, .world = TAMRIEL, .told = Told::kHouse, .keyOnBody = true },
		// "Bloodline": Harkon's hall is shut until his offer is answered (200), and its door outside with it. Whoever has 8 and stands before that
		// door can't fight, and alone nobody else answers him: a save from before QuestRules::ROOMS, or our player left the hall by going
		// to a friend. In again
		Row{ .spotName = "the door of Harkon's hall", .quest = "DLC1VQ02", .shuts = 8, .over = 200, .inside = AtHallDoor, .locks = { 0x00002888 }, .friendOut = InHall,
			.spot = { .cell = HALL, .x = 2816.0f, .y = -6049.0f, .z = 6915.0f }, .told = Told::kHall, .plugin = "Dawnguard.esm" },
		// "The Break of Dawn": the last door shuts behind whoever goes in, for a key that is not in the game, and the crystal that opens
		// it stands outside and works once. The way out is Meridia's, for the one who takes the sword (450, then 500): both stages move
		// their player and are left out for a friend who was not near. Down to her statue, where she puts whoever took it
		Row{ .spotName = "Kilkreath", .quest = "DA09", .shuts = 450, .over = 0, .inside = InKilkreath, .locks = { 0x0009BE57 }, .friendOut = OutOfKilkreath, .marker = 0x0004E4EA, .told = Told::kHome,
			.gone = 0x0007F829, .own = &KILKREATH_DOOR },
	};

	struct Facts
	{
		bool shut = false;    // the stage that locks the doors is done here
		bool over = false;    // ... and the one that ends the row
		bool inside = false;  // our player is there
		bool locked = false;  // every way out is, for a key our player hasn't got
		bool proven = false;  // Row::proof
		bool keyHere = false; // Row::keyOnBody: it lies there, for our player to take
		bool changed = false; // Row::own does not stand, or can't be told yet
	};

	[[nodiscard]] constexpr bool ShutIn(const Facts& a_facts) { return a_facts.shut && !a_facts.over && a_facts.inside && a_facts.locked && !a_facts.keyHere && !a_facts.changed; }

	inline constexpr auto SETTLES = 10s;  // the friend may only just have gone through, and ours be on their heels
	inline constexpr auto ALONE = 20s;    // with no friend to be brought to: one on a loading screen is none for a while, nor is there one while a session is being joined
	inline constexpr auto AGAIN = 2s;     // while our player can't be moved: a talk, a menu, a fight (BringRules::Refuse)
	inline constexpr int  MOST = 3;       // moves in one stay: the move that does not get them out is no way out

	inline constexpr auto WAITS = 20min;  // for a friend who still plays there (Row::waits). Counted from the last fight; not for ever: they may be left there too

	enum class Way
	{
		kNone,
		kFriend,  // to them
		kAlone,   // to where the row says
	};

	class Watch
	{
	public:
		// Where our player is to be moved now. a_friend: somebody is to be gone to. a_proven: Facts.
		// a_waits: Row::waits, of a friend there now. a_fights: our player is in a fight.
		[[nodiscard]] Way Look(bool a_shutIn, bool a_proven, bool a_friend, Clock::time_point a_now, bool a_waits = false, bool a_fights = false)
		{
			if (!a_shutIn) {
				Clear();
				return Way::kNone;
			}
			if (!since) {
				since = a_now;
				next = a_now + SETTLES;
			}
			if (a_fights) {
				since = a_now;  // a pause in the dragon's fight is no end of it
			}
			seen = seen || a_friend;
			const bool toFriend = a_friend && moves < MOST;
			if (toFriend || !(a_proven || seen) || !alone || (a_waits && a_now - *since < WAITS)) {
				alone = a_now;
			}
			if (a_now < next) {
				return Way::kNone;
			}
			const auto way = toFriend ? Way::kFriend : !put && a_now - *alone >= ALONE ? Way::kAlone : Way::kNone;
			if (way != Way::kNone) {
				next = a_now + AGAIN;
			}
			return way;
		}
		// They were moved.
		void Moved(Way a_way, Clock::time_point a_now)
		{
			if (a_way == Way::kAlone) {
				put = true;
			} else {
				++moves;
			}
			next = a_now + SETTLES;
		}
		void Clear() { *this = {}; }

	private:
		std::optional<Clock::time_point> since;
		std::optional<Clock::time_point> alone;  // no friend to be brought to since then
		Clock::time_point                next{};
		int                              moves = 0;
		bool                             put = false;   // where the row says, once: a move that does not get them out is no way out either
		bool                             seen = false;  // a friend was past the doors in this stay: the stage came from them
	};

	// ---- shut out ----
	//
	// The other way round: a stage locks the way in behind a friend, for a key nobody has, and our player is still outside. In their
	// game the quest goes on all the same, so they miss it, and with that friend gone it stands still behind the door. Whoever uses
	// the locked door is let through it, as if it were open. Nobody is taken in unasked: they may only be passing. Where the door
	// stands, what it leads to and where one comes in are the door's own, read in the game: one a plugin has moved is followed.
	// With no friend in there our player is let in only where the quest can go on by them alone; and whoever is in there where it
	// can't, as the friend they came in with has left, is let out through the same door by using it.

	// Somebody the rest of the quest needs in the room, by the quest's alias, from the one stage until the other.
	struct Need
	{
		std::uint32_t alias = 0;
		std::uint16_t from = 0;   // 0: from the first; before it the game has them switched off
		std::uint16_t until = 0;  // 0: no such need
	};

	// Stages between which the quest goes on only for whoever had a talk themselves: it sets a number of the quest's own script, in the
	// talker's game alone, and the next talk asks for it.
	struct OwnTalk
	{
		const char*   script = nullptr;
		const char*   property = nullptr;
		std::uint16_t from = 0;
		std::uint16_t until = 0;
	};

	struct Door
	{
		const char*         spotName;    // for the log
		const char*         quest;       // its editor ID
		std::uint32_t       door = 0;    // the one outside; Skyrim.esm's
		std::uint32_t       inner = 0;   // ... and its other side
		std::uint16_t       shuts = 0;   // the first stage at which it is locked behind somebody
		std::uint16_t       over = 0;    // from this one on nobody belongs in there
		std::uint16_t       uproar = 0;  // from this one on not while a friend is in there or before it: they are fighting their way out, and it is over in a moment. 0: never so
		std::array<Need, 2> needs{};     // with no friend in there
		OwnTalk             talk{};      // so too
	};

	inline constexpr std::array DOORS{
		// "To Kill an Empire": a box inside the main door (at 20) and stage 30 lock it behind whoever goes in to cook, until 200. Alone it
		// goes on so: at 20 Gianna (alias 2) greets anybody; at 25, where she wants a cook's hat, only whoever she has met; at 30 she asks
		// anybody for the soup again, and at 40 walks out with it by her packages alone. The Emperor's stand-in (alias 3) is switched on by
		// 40, and his death from 50 on sets 60, which opens the bridge. At 60 the guards are after the killer. From 70 on the tower's row
		// in ROWS lets people out, not in
		Door{ .spotName = "the Emperor's tower", .quest = "DB09", .door = 0x00037F3D, .inner = 0x000199D9, .shuts = 20, .over = 70, .uproar = 60,
			.needs = { Need{ .alias = 2, .until = 50 }, Need{ .alias = 3, .from = 40, .until = 60 } },
			.talk = { .script = "pDB09Script", .property = "pGiannaMet", .from = 25, .until = 30 } },
		// "The House of Horrors": its only door is locked from 15 to 80. Everything in there hangs on Tyranus (alias 21): his death in the
		// house (70) opens the cellar, whatever came before it, and the altar down there sets 80, which opens the door
		Door{ .spotName = "the abandoned house", .quest = "DA10", .door = 0x0001CDD2, .inner = 0x00018BF9, .shuts = 15, .over = 80, .needs = { Need{ .alias = 21, .until = 70 } } },
	};

	// The row of a door, by either side of it.
	[[nodiscard]] constexpr const Door* DoorOf(std::uint32_t a_ref)
	{
		for (const auto& door : DOORS) {
			if (a_ref != 0 && (door.door == a_ref || door.inner == a_ref)) {
				return &door;
			}
		}
		return nullptr;
	}

	// Whether everybody the quest needs now is in there. a_done: a stage is; a_there: that alias is in the room, alive.
	template <class Done, class There>
	[[nodiscard]] constexpr bool Needed(const Door& a_door, Done&& a_done, There&& a_there)
	{
		return std::ranges::all_of(a_door.needs, [&](const Need& a_need) {
			const bool asked = a_need.until != 0 && !a_done(a_need.until) && (a_need.from == 0 || a_done(a_need.from));
			return !asked || a_there(a_need.alias);
		});
	}

	// Whether the quest stands where only the one who had the talk can go on.
	template <class Done>
	[[nodiscard]] constexpr bool WantsTalk(const Door& a_door, Done&& a_done)
	{
		return a_door.talk.until != 0 && a_done(a_door.talk.from) && !a_done(a_door.talk.until);
	}

	struct DoorFacts
	{
		bool                running = false;     // the quest: one that failed or ended calls nobody in any more
		bool                shut = false;        // Door::shuts is done here
		bool                over = false;        // Door::over
		bool                locked = false;      // our own door is, for a key our player hasn't got
		bool                uproar = false;      // Door::uproar
		bool                friendIn = false;    // a friend is in the room behind it
		bool                friendNear = false;  // ... or outdoors where the door is, or nowhere yet (a loading screen)
		bool                friendLost = false;  // a friend is nowhere yet
		bool                needed = false;      // Needed
		bool                wantsTalk = false;   // WantsTalk
		std::optional<bool> talked;              // our player had that talk; none: the script can't be asked
	};

	enum class Through
	{
		kYes,
		kNotOurs,  // the door is no matter of this: open, or locked for another reason
		kUproar,   // the friend's fight in there first
		kNobody,   // the quest could not go on in there
	};

	// The door is locked behind somebody by the row's quest. All else is the game's own lock.
	[[nodiscard]] constexpr bool Ours(const DoorFacts& a_facts) { return a_facts.running && a_facts.shut && !a_facts.over && a_facts.locked; }

	// Our player uses it from outside.
	[[nodiscard]] constexpr Through JudgeIn(const DoorFacts& a_facts)
	{
		if (!Ours(a_facts)) {
			return Through::kNotOurs;
		}
		if (a_facts.uproar && (a_facts.friendIn || a_facts.friendNear)) {
			return Through::kUproar;
		}
		const bool goesOn = a_facts.needed && (!a_facts.wantsTalk || a_facts.talked.value_or(false));
		return a_facts.friendIn || goesOn ? Through::kYes : Through::kNobody;
	}

	// ... and from inside: out, only where the quest can't go on by them alone and no friend is there. Played alone it can: everybody
	// it needs is in there, and the talk was theirs. A script that can't be asked is taken for that.
	[[nodiscard]] constexpr bool JudgeOut(const DoorFacts& a_facts)
	{
		const bool stands = !a_facts.needed || (a_facts.wantsTalk && !a_facts.talked.value_or(true));
		return Ours(a_facts) && !a_facts.friendIn && !a_facts.friendLost && stands;
	}

	[[nodiscard]] constexpr const char* ThroughName(Through a_through)
	{
		switch (a_through) {
		case Through::kYes:
			return "let in";
		case Through::kUproar:
			return "not while a friend fights their way out";
		case Through::kNobody:
			return "the quest can't go on in there without a friend";
		case Through::kNotOurs:
			break;
		}
		return "nothing to do with it";
	}
}
