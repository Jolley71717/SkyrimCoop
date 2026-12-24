#pragma once

#include <cmath>
#include <string>
#include <string_view>

// High heels on a friend's stand-in (docs/DESIGN.md, "Players"): what the rig reads to say whether a stand-in in heels
// stands as high as its friend does. The game's side is RemotePlayers::Actions (`heels=`). No game here:
// tests/HeelTests.cpp.
//
// The sister project had to send a dressed stand-in's load event again, since Fallout 4's heels mod lifts a character
// only at its load and equip events, and a stand-in is dressed after its 3D loads. Skyrim's heels need no such event.
// They are RaceMenu's (skee64.dll): a shoe's model carries a float extra data named HH_OFFSET, and RaceMenu lifts the
// wearer's "NPC" node by it, as the model is put in the biped. Its hook is on the engine's biped attach (SE 1.5.97
// +1CAC70, ID 15534; AE 1.7.104 +21CE30, ID 15711, the addon models named there by the slot routine +218E50, its format
// "%s (%08X)[%d]/%s (%08X) [%2.0f%%]"), and it runs for any reference whose biped takes the model, whenever that is:
// at the 3D's load or at an equip after it. RaceMenu's load event handler only re-applies transforms it keeps per
// reference (and BodyGen), not heels. So a stand-in dressed after its 3D loaded is lifted at the attach of its shoes.
// This header lets the rig see that it was.
namespace HeelRules
{
	// A model's HH_OFFSET under this is no heel.
	inline constexpr float MIN_OFFSET = 0.5f;

	enum class Shown
	{
		kNone,         // no worn model carries a heel offset
		kNoRaceMenu,   // one does, but RaceMenu is not loaded in this game: nothing lifts it here
		kLifted,       // one does, and the "NPC" node stands at least half its offset up
		kFlat,         // one does, RaceMenu is loaded, and the "NPC" node is not lifted: the bug this watches for
	};

	// What a stand-in shows: a_offset the largest HH_OFFSET among the models in its 3D (0 for none), a_npcZ its "NPC"
	// node's local height (RaceMenu sets it to the sum of its transforms on that node, the heel's among them).
	// RaceMenu's furniture fixes lower it while sitting; the rig reads it standing.
	[[nodiscard]] inline Shown Read(bool a_raceMenu, float a_offset, float a_npcZ)
	{
		if (!std::isfinite(a_offset) || a_offset < MIN_OFFSET) {
			return Shown::kNone;
		}
		if (!a_raceMenu) {
			return Shown::kNoRaceMenu;
		}
		return std::isfinite(a_npcZ) && a_npcZ >= a_offset * 0.5f ? Shown::kLifted : Shown::kFlat;
	}

	[[nodiscard]] inline std::string_view Name(Shown a_shown)
	{
		switch (a_shown) {
		case Shown::kNone:
			return "none";
		case Shown::kNoRaceMenu:
			return "noRaceMenu";
		case Shown::kLifted:
			return "lifted";
		case Shown::kFlat:
			return "flat";
		}
		return "none";
	}
}
