#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

// Our player shut in by a stage that locks the doors behind whoever went on (docs/DESIGN.md, "Shut in at the embassy"). In "Diplomatic
// Immunity" stage 165 locks the doors between the party and the rest of the embassy for good, once the player is through them. A
// friend who went on alone leaves the others in the hall: the doors take no pick and have no key, the front gate neither, and
// fast travel is off until the group has left (stage 230). That stage also locks the hall's front door again, which takes no pick
// either, from both sides: two load doors that lead to each other have one lock (+301360, ID 20223; SE 19818). The game played alone
// never has a player in the hall then: what sets that stage finds them outside, and every way back in is locked. So with no friend
// to be brought to, our player is set outside that door. Free of the game.
namespace ShutInRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr const char*   QUEST = "MQ201";
	inline constexpr std::uint16_t SHUTS = 165;  // locks the doors
	inline constexpr std::uint16_t OVER = 230;   // the gate can be picked again and fast travel is on, but the hall's front door is locked
	inline constexpr std::uint32_t DOOR = 0x000365E8;      // to the kitchen
	inline constexpr std::uint32_t GATE = 0x0007DF48;      // of the front court
	inline constexpr std::uint32_t FRONT = 0x0007C98F;     // from the hall to the court
	inline constexpr std::uint32_t LOCATION = 0x00018C92;  // every room of the embassy
	inline constexpr std::uint32_t HALL = 0x0007C98B;      // the party's cell; the kitchen and the guards' rooms are in it too
	inline constexpr std::uint32_t BARRACKS = 0x0006DAA0;  // its only door leads to the front court
	inline constexpr std::uint32_t TAMRIEL = 0x0000003C;

	struct At
	{
		std::uint32_t cell = 0;   // an interior
		std::uint32_t world = 0;  // or a worldspace
		float         x = 0.0f, y = 0.0f, z = 0.0f;
	};

	// Whether that spot is on the party's side of the doors: the hall, the bar and the passage behind it, or the front court. Read
	// from the navigation meshes with those doors and the gate taken for walls.
	[[nodiscard]] constexpr bool PartySide(const At& a_at)
	{
		if (a_at.cell == HALL) {
			const bool kitchen = a_at.x > -1300.0f && a_at.x < -745.0f && a_at.y < -100.0f;
			return a_at.y > -700.0f && a_at.z < 200.0f && !kitchen;  // upstairs and the guards' rooms lie on the other side
		}
		return a_at.cell == 0 && a_at.world == TAMRIEL && a_at.x > -81300.0f && a_at.x < -79000.0f && a_at.y > 111700.0f && a_at.y < 114600.0f && a_at.z < -2000.0f && a_at.z > -2700.0f;
	}

	// Whether a friend is past the doors, in one of the embassy's rooms (a_location: the room's). Not in its grounds: where those
	// begin is not told apart from the front court's here, and they go in again at once.
	[[nodiscard]] constexpr bool Beyond(const At& a_at, std::uint32_t a_location)
	{
		return a_at.cell != 0 && a_location == LOCATION && a_at.cell != BARRACKS && !PartySide(a_at);
	}

	struct Facts
	{
		bool shut = false;        // stage SHUTS is done here
		bool over = false;        // ... and OVER
		bool doorLocked = false;  // the way to the kitchen, for a key our player hasn't got
		bool gateLocked = false;  // ... and the way out
		bool frontLocked = false;  // ... and the one from the hall to the court
		bool partySide = false;   // our player is there
		bool inHall = false;      // ... indoors
	};

	[[nodiscard]] constexpr bool ShutIn(const Facts& a_facts)
	{
		return a_facts.shut && a_facts.doorLocked && a_facts.partySide && (a_facts.over ? a_facts.inHall && a_facts.frontLocked : a_facts.gateLocked);
	}

	inline constexpr auto SETTLES = 10s;  // the friend may only just have gone through, and ours be on their heels
	inline constexpr auto ALONE = 20s;    // with no friend to be brought to: one on a loading screen is none for a while, nor is there one while a session is being joined
	inline constexpr auto AGAIN = 2s;     // while our player can't be moved: a talk, a menu, a fight (BringRules::Refuse)
	inline constexpr int  MOST = 3;       // moves in one stay: the move that does not get them out is no way out

	enum class Way
	{
		kNone,
		kFriend,   // to them
		kOutside,  // to where the hall's front door leads
	};

	class Watch
	{
	public:
		// Where our player is to be moved now. a_friend: somebody is past the doors, or, once the group has left (a_over), anywhere.
		[[nodiscard]] Way Look(bool a_shutIn, bool a_over, bool a_friend, Clock::time_point a_now)
		{
			if (!a_shutIn) {
				Clear();
				return Way::kNone;
			}
			if (!since) {
				since = a_now;
				next = a_now + SETTLES;
			}
			const bool toFriend = a_friend && moves < MOST;
			if (toFriend || !a_over || !alone) {
				alone = a_now;
			}
			if (a_now < next) {
				return Way::kNone;
			}
			const auto way = toFriend ? Way::kFriend : !outside && a_now - *alone >= ALONE ? Way::kOutside : Way::kNone;
			if (way != Way::kNone) {
				next = a_now + AGAIN;
			}
			return way;
		}
		// They were moved.
		void Moved(Way a_way, Clock::time_point a_now)
		{
			if (a_way == Way::kOutside) {
				outside = true;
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
		bool                             outside = false;  // set there once: a move that does not get them out is no way out either
	};
}
