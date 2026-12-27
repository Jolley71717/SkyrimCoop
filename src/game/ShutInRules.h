#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

// Our player shut in by a stage that locks the doors behind whoever went on (docs/DESIGN.md, "Shut in behind a friend"). A stage's
// fragment runs in every game of a session, also in that of a player who is not through the doors yet: a lock for a key nobody
// has then holds them for good. Every such place is a row; which stages lock what is listed by tools/questscan.ps1 -Locks. Our
// player is brought to a friend who is through, or, with none, put where the row says. Two load doors that lead to each other
// have one lock (+301360, ID 20223; SE 19818). Free of the game.
namespace ShutInRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr std::uint32_t TAMRIEL = 0x0000003C;
	inline constexpr std::uint32_t SOVNGARDE = 0x0002EE41;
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

	// What our player is told.
	enum class Told : std::uint8_t
	{
		kOutside,  // before the embassy's front door
		kKitchen,  // past the party's doors
		kValor,    // before the Hall of Valor's doors
		kHome,     // back from Sovngarde
	};

	struct Row
	{
		const char*                  name;       // for the log
		const char*                  quest;      // its editor ID
		std::uint16_t                shuts = 0;  // the stage that locks the doors
		std::uint16_t                over = 0;   // from this one on the row is over
		bool (*inside)(const At&) = nullptr;     // the place our player is shut in
		std::array<std::uint32_t, 4> locks{};    // every way out of it: all locked for a key
		bool (*friendOut)(const At&, std::uint32_t) = nullptr;  // none: nobody is gone to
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
	};

	inline constexpr std::array ROWS{
		// "Dragonslayer": the heroes go to the field, and the Hall's four doors are locked, never to open again
		Row{ .name = "the Hall of Valor", .quest = "MQ305", .shuts = 100, .over = 300, .inside = InValor, .locks = { 0x00095F3E, 0x000227C9, 0x00022F00, 0x00022F01 }, .friendOut = OnTheField,
			.door = 0x00095F3E, .world = SOVNGARDE, .told = Told::kValor },
		// ... and it ended here without the stage that takes the player home: nobody in Sovngarde does that any more
		Row{ .name = "Sovngarde", .quest = "MQ305", .shuts = 300, .over = 260, .inside = InSovngarde, .marker = 0x0009E096, .told = Told::kHome, .controls = true },
		// "Diplomatic Immunity": the doors between the party and the rest of the embassy, once Malborn is through, and the front gate. They
		// take no pick, and fast travel is off
		Row{ .name = "the embassy", .quest = "MQ201", .shuts = 165, .over = 230, .inside = PartySide, .locks = { 0x000365E8, 0x0007DF48 }, .friendOut = Beyond,
			.spot = { .cell = PARTY, .x = -911.0f, .y = -200.0f }, .told = Told::kKitchen, .proof = { 180, 200, 202, 205, 208, 210 } },
		// ... once the group has left: the gate takes a pick and fast travel is on again, but the hall's front door is locked. Played alone
		// nobody is in there then: what sets that stage finds the player outside, and every way back in is locked
		Row{ .name = "the embassy", .quest = "MQ201", .shuts = 230, .over = 0, .inside = PartyHall, .locks = { 0x000365E8, 0x0007C98F }, .friendOut = OutOfParty,
			.door = 0x0007C98F, .world = TAMRIEL, .told = Told::kOutside },
	};

	struct Facts
	{
		bool shut = false;    // the stage that locks the doors is done here
		bool over = false;    // ... and the one that ends the row
		bool inside = false;  // our player is there
		bool locked = false;  // every way out is, for a key our player hasn't got
		bool proven = false;  // Row::proof
	};

	[[nodiscard]] constexpr bool ShutIn(const Facts& a_facts) { return a_facts.shut && !a_facts.over && a_facts.inside && a_facts.locked; }

	inline constexpr auto SETTLES = 10s;  // the friend may only just have gone through, and ours be on their heels
	inline constexpr auto ALONE = 20s;    // with no friend to be brought to: one on a loading screen is none for a while, nor is there one while a session is being joined
	inline constexpr auto AGAIN = 2s;     // while our player can't be moved: a talk, a menu, a fight (BringRules::Refuse)
	inline constexpr int  MOST = 3;       // moves in one stay: the move that does not get them out is no way out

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
		[[nodiscard]] Way Look(bool a_shutIn, bool a_proven, bool a_friend, Clock::time_point a_now)
		{
			if (!a_shutIn) {
				Clear();
				return Way::kNone;
			}
			if (!since) {
				since = a_now;
				next = a_now + SETTLES;
			}
			seen = seen || a_friend;
			const bool toFriend = a_friend && moves < MOST;
			if (toFriend || !(a_proven || seen) || !alone) {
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
}
