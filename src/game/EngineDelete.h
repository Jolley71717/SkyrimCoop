#pragma once

namespace RE
{
	class TESObjectREFR;
}

// A reference this game placed as it ran (a stand-in, a copy, a dropped item shown here, a walk's marker) marked for
// deletion as the engine marks its own (docs/DESIGN.md, "Nothing of the session in a save").
namespace EngineDelete
{
	// a_ref (disabled, its 3D gone where it had any) deleted: SetDelete, then, for one made as the game ran, the "wants
	// delete" mark, as the script Delete (+A45360, ID 56154; SE +993860), the console's markfordelete (+3629B0) and the
	// engine's own expiry (+6FE1F0) do after it. SetDelete alone takes its record out of the changes a save holds, but only
	// the mark has the engine say the form's end (TESFormDeleteEvent) as its cell lets go of it; without that, scripts keep
	// what they registered for its id, in the save too, and the next form made with that id inherits it.
	// The engine's destroy at once (+64DAB0, queued by the script Delete) is left out on purpose: the reference may still be
	// held here and by the game's own jobs; its cell's unload frees it. Main thread.
	void Delete(RE::TESObjectREFR* a_ref);
}
