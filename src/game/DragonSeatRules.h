#pragma once

#include <cstdint>
#include <string_view>

// A friend in the saddle of a dragon, the rules (docs/DESIGN.md, "Riding dragons"; the game's side is src/game/DragonSeat.cpp).
// The engine puts a rider on a dragon as on a horse, but its check of the mount (+6D3720, ID 38706; SE +62F000, ID 37761) wants of
// the rider of anything but a horse a perk that no stand-in has, and of the dragon the mount flag, which it works out anew at every
// activate (+6ACD20, ID 37918; SE +606AC0, ID 36894) from a keyword only the tame quest gives. The animations of getting on and off ask
// for that keyword too, and with none of them no way of getting on works. So for a pair another game says (that rider, that dragon) the
// dragon has the keyword for the engine, and the check's no is made a yes when nothing but the perk was missing. Its no doesn't say what
// it was for, so all of what it asks is asked here again.
// No game here: tests/DragonSeatTests.cpp.
namespace DragonSeatRules
{
	inline constexpr float MOST_APART = 3000.0f;  // the check's own
	// A dragon's place is by its feet and its saddle high above: farther than this is out of it. (A horse's is RideRules::SADDLE_FAR.)
	inline constexpr float SADDLE_FAR = 600.0f;

	struct Seen
	{
		bool  gone = false;        // rider or dragon is disabled or deleted
		bool  dead = false;        // rider or dragon
		bool  flying = false;      // the dragon's fly state is any but on the ground, a perch too
		bool  linked = false;      // somebody has the dragon as their mount, that rider too, or the rider has another mount
		bool  sameSpace = true;    // rider and dragon in one worldspace, or one interior
		float apart = 0.0f;
		// What the check doesn't ask.
		bool  held = false;        // one of them in a paired animation, or unconscious
		bool  swims = false;       // one of them
		// Only at the check itself, or just before the seat without the climb: they pass by themselves while the rider waits beside the dragon.
		bool  flagged = true;      // the dragon's mount flag
		bool  gettingOn = false;   // the rider is getting on or off already, or somebody the dragon
		bool  inAir = false;       // the rider's body is
		bool  knocked = false;     // the dragon is knocked, or about to be
	};

	enum class No : std::uint8_t
	{
		kNone,
		kGone,
		kDead,
		kFlying,
		kTaken,
		kApart,
		kHeld,
		kSwims,
		kFlag,
		kBusy,
		kInAir,
		kKnocked,
	};
	[[nodiscard]] constexpr std::string_view NoName(No a_no)
	{
		constexpr std::string_view NAMES[] = { "none", "gone", "dead", "flying", "taken", "apart", "held", "swims", "flag", "busy", "inair", "knocked" };
		return NAMES[static_cast<std::size_t>(a_no)];
	}

	// Why the rider can't be brought to that dragon's saddle now. a_air: its game says the two are in the air, where the engine's check
	// isn't asked (DragonSeat::Direct).
	[[nodiscard]] constexpr No WhyNot(const Seen& a_seen, bool a_air = false)
	{
		return a_seen.gone                                        ? No::kGone :
		       a_seen.dead                                        ? No::kDead :
		       a_seen.flying && !a_air                            ? No::kFlying :
		       a_seen.linked                                      ? No::kTaken :
		       !a_seen.sameSpace || !(a_seen.apart <= MOST_APART) ? No::kApart :
		       a_seen.held                                        ? No::kHeld :
		       a_seen.swims                                       ? No::kSwims :
		                                                            No::kNone;
	}

	// ... and at the engine's check, whose no was that: kNone makes it a yes. The seat without the climb (+6D34A0) skips that check and is
	// asked this just before, in the air too (a_air).
	[[nodiscard]] constexpr No WhyNotAtCheck(const Seen& a_seen, bool a_air = false)
	{
		const auto no = WhyNot(a_seen, a_air);
		return no != No::kNone    ? no :
		       !a_seen.flagged    ? No::kFlag :
		       a_seen.gettingOn   ? No::kBusy :
		       a_seen.inAir && !a_air ? No::kInAir :
		       a_seen.knocked     ? No::kKnocked :
		                            No::kNone;
	}

	// Whether a dragon still carries the friend shown on it. If not, they are got off it at once and shown at their friend's place, not
	// when their friend's game says so: that word may come late, and meanwhile they would lie with it, or hang where it was last loaded.
	[[nodiscard]] constexpr bool Carries(bool a_dead, bool a_gone, bool a_loaded) { return !a_dead && !a_gone && a_loaded; }

	// Whether our own player is kept off a dragon: one that has a tamed one's keyword here only for the friend on it (or about to be). With
	// the tame quest's perk the engine would offer them the ride, and take them on it before the friend is. A dead one is searched as any.
	[[nodiscard]] constexpr bool KeepsOff(bool a_ourPlayer, bool a_marked, bool a_dead = false) { return a_ourPlayer && a_marked && !a_dead; }

	// Whether a dragon we know has the keyword of a tamed one for the engine, and by that its mount flag. a_said: another game says that
	// somebody shown here rides it. a_linked: the engine has it as somebody's mount, or its last rider on one: without the keyword the engine
	// wouldn't find that mount, nor play the getting off, so it stays till the link is gone, whatever the other game says. a_saving: a save
	// holds the flag, so around one only what is ridden keeps it.
	[[nodiscard]] constexpr bool HasKeyword(bool a_said, bool a_linked, bool a_saving = false) { return a_linked || (a_said && !a_saving); }
}
