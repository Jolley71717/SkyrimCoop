#pragma once

#include "StageRule.h"

#include <array>
#include <cstdint>
#include <string_view>

// What a kMoves row's fragment switches on or off in the world for good (ObjectReference.Enable, Disable), which a game that
// leaves the stage out makes up for (docs/DESIGN.md, "What a dropped stage still owes"): the blocker that keeps Kilkreath
// Temple shut, the rubble before Knifepoint Ridge. Written by hand from the scripts and records, unlike StageRows.h. Only
// placed references of Skyrim.esm, whose IDs are the same in every game, and none that has an enable parent (its parent is what
// is switched). An alias that holds an NPC there is one of (a unique one, placed once) holds the same reference in every game too: that
// NPC is named here. Switched on, ours is where it stood, or at the marker the stage moves it to (`to`); its quest's packages take it on, and where a friend runs it, it goes as theirs
// does, or the copy that shows theirs goes once ours is drawn (NpcSync): never both. Sorted as the rows. Not here, on purpose:
// - a stage that the row's own stage sets and that is no row itself: its word comes by itself and it is made here;
// - what an alias makes or picks as the quest starts (no ID to name), but where the alias always holds the same reference;
// - who stands in the past at the Time-Wound (MQ206 20): it is seen by who read the scroll, and 100 has the last word on each;
// - Waking Nightmare's dream (DA16 145): only the dreamer is in it, and its end is a row too;
// - jumps ahead for testing (CWFunctions, MG08 0 and 1, mg06 99, MQ303 1, TG08B 1, DLC1LD 7);
// - the sieges of the civil war, the Helgen opening, and Kolbjorn's barrow (DLC2dunKolbjornQST): not yet.
namespace QuestRules
{
	struct StageSwitch
	{
		std::string_view             editorId;
		std::uint16_t                stage = 0;
		bool                         on = false;
		std::uint32_t                ref = 0;
		std::array<std::uint16_t, 3> until{};  // the quest's later stages that switch it again, either way: each has the last word
		std::string_view             what{};   // for the log
		std::string_view             over{};   // another quest that switches it again: once it ran, the thing is that quest's
		std::uint32_t                to = 0;   // a marker the stage moves it to before it switches it on
	};

	inline constexpr std::array STAGE_SWITCHES{
		StageSwitch{ "DA01", 70, false, 0x000A2CB3, { 75 } },  // Azura's way; 75 is Nelacar's
		StageSwitch{ "DA02", 20, false, 0x000A2751, {}, "the rubble before Knifepoint Ridge" },
		StageSwitch{ "DA02", 20, true, 0x000834FF, {}, "Boethiah's champion" },
		StageSwitch{ "DA09", 200, false, 0x000AF38C, {}, "what blocks Kilkreath Temple" },
		StageSwitch{ "DA09", 200, true, 0x0004E4D7, { 300, 450, 500 }, "the ground in Meridia's sky" },
		StageSwitch{ "DA09", 200, true, 0x0004E4E0, { 300, 450, 500 }, "Meridia" },
		StageSwitch{ "DA09", 200, true, 0x00075369, { 300, 450, 500 }, "her beam" },
		StageSwitch{ "DA09", 200, true, 0x000FA21D, { 300, 500 }, "her statue's light" },
		StageSwitch{ "DA09", 300, true, 0x0004E4D7, { 450, 500 }, "the ground in Meridia's sky" },  // off, and on again at its end
		StageSwitch{ "DA09", 300, false, 0x0004E4E0, { 450, 500 }, "Meridia" },
		StageSwitch{ "DA09", 300, false, 0x00075369, { 450, 500 }, "her beam" },
		StageSwitch{ "DA09", 300, false, 0x000FA21D, { 500 }, "her statue's light" },
		StageSwitch{ "DA09", 300, false, 0x000851FE, { 500 } },
		StageSwitch{ "DA09", 450, false, 0x0007F829 },
		StageSwitch{ "DA09", 450, true, 0x000170F0 },
		StageSwitch{ "DA09", 450, true, 0x0004E4D7, { 500 }, "the ground in Meridia's sky" },
		StageSwitch{ "DA09", 450, true, 0x0004E4E0, { 500 }, "Meridia" },
		StageSwitch{ "DA09", 450, true, 0x00075369, { 500 }, "her beam" },
		StageSwitch{ "DA09", 500, false, 0x0004E4D7, {}, "the ground in Meridia's sky" },
		StageSwitch{ "DA09", 500, false, 0x0004E4E0, {}, "Meridia" },
		StageSwitch{ "DA09", 500, false, 0x00075369, {}, "her beam" },
		StageSwitch{ "DA09", 500, false, 0x000FA21D, {}, "her statue's light" },
		StageSwitch{ "DA09", 500, false, 0x000851FE },
		StageSwitch{ "DA11", 20, false, 0x000DE164 },
		StageSwitch{ "DA14", 5, true, 0x000A9652 },
		StageSwitch{ "DA14", 5, true, 0x000A9653 },
		StageSwitch{ "DA14", 5, true, 0x000A9654 },
		StageSwitch{ "DA14", 5, true, 0x000A965F },
		StageSwitch{ "DA14", 5, false, 0x000A96A0, { 135, 175 }, "Sam at the inn" },
		StageSwitch{ "DA14", 5, true, 0x0001CB38, {}, "the hagraven bride" },
		StageSwitch{ "DA14", 5, true, 0x0007A0E9, {}, "the goat's giant" },
		StageSwitch{ "DA14", 5, true, 0x0007A0EA, {}, "the goat" },
		StageSwitch{ "DA15", 190, false, 0x000198DC },
		StageSwitch{ "DB10", 1, false, 0x000ADC36 },
		StageSwitch{ "DB10", 1, false, 0x000AFA8F, { 55, 200 } },
		StageSwitch{ "DB10", 1, false, 0x000B2A2D },
		StageSwitch{ "DB10", 1, false, 0x000F039D },
		StageSwitch{ "DB10", 1, false, 0x00064035 },
		StageSwitch{ "DB10", 1, true, 0x000ADC37, { 55, 200 } },
		StageSwitch{ "DB10", 1, true, 0x000F0644 },
		StageSwitch{ "DB10", 1, true, 0x0006A459 },
		StageSwitch{ "DB10", 10, false, 0x0001BDE7 },
		StageSwitch{ "DB10", 10, false, 0x0001BDE8 },
		StageSwitch{ "DB10", 10, false, 0x0001BDEB },
		StageSwitch{ "DB10", 10, false, 0x0001C3AE },
		StageSwitch{ "DB10", 10, false, 0x0001D4BB },
		StageSwitch{ "DB10", 10, false, 0x0001D4BC, {}, "Babette", "DB11" },
		StageSwitch{ "DB10", 10, false, 0x0003289A },
		StageSwitch{ "DB10", 10, true, 0x000AF9A4, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0001C3B0 },
		StageSwitch{ "DB10", 10, true, 0x0002FB1B },
		StageSwitch{ "DB10", 10, true, 0x0004D6CB, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0004D6CC, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0004D6CD, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0004D6CE, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0004D6CF, { 55 } },
		StageSwitch{ "DB10", 10, true, 0x0003289C },
		StageSwitch{ "MQ201", 100, true, 0x000A0D63, { 230 } },
		StageSwitch{ "MQ201", 100, true, 0x001018BE, { 160, 230 } },
		StageSwitch{ "MQ201", 100, true, 0x00021234, { 160 } },
		StageSwitch{ "MQ201", 100, true, 0x0003A1D6, { 150 }, "Etienne, the prisoner", {}, 0x000362D6 },
		StageSwitch{ "MQ206", 20, false, 0x000F25DC },
		StageSwitch{ "MQ206", 20, false, 0x00064769 },
		StageSwitch{ "MQ206", 20, false, 0x000430A3, { 90 } },
		StageSwitch{ "MQ206", 20, false, 0x0005EACB, { 100 } },
		StageSwitch{ "MQ206", 20, true, 0x0005EAC9, { 100 } },
		StageSwitch{ "MQ206", 90, true, 0x000430A3 },
		StageSwitch{ "MQ206", 90, false, 0x0004377E, {}, "Alduin of the past" },
		StageSwitch{ "MQ206", 100, false, 0x0005EAC9 },
		StageSwitch{ "MQ206", 100, false, 0x0008BC83 },
		StageSwitch{ "MQ206", 100, false, 0x0008BC84 },
		StageSwitch{ "MQ206", 100, false, 0x0008BC85 },
		StageSwitch{ "MQ206", 100, false, 0x00043788, {}, "a dragon of the past" },
		StageSwitch{ "MQ206", 100, false, 0x0004423B, {}, "Felldir" },
		StageSwitch{ "MQ206", 100, false, 0x0004423D, {}, "Hakon" },
		StageSwitch{ "MQ206", 100, false, 0x00044446, {}, "Gormlaith" },
		StageSwitch{ "MQ206", 100, true, 0x0003C57D, {}, "Paarthurnax" },
		StageSwitch{ "MQ206", 100, true, 0x0004424B, { 240 }, "Alduin" },
		StageSwitch{ "MQ206", 100, true, 0x0005EACB },
		StageSwitch{ "TG05", 60, false, 0x0010FB2B },
		StageSwitch{ "TG05", 60, false, 0x0010FB2C },
		StageSwitch{ "TG05", 60, false, 0x0010FB2D },
		StageSwitch{ "TG05", 60, false, 0x0010FB2E },
		StageSwitch{ "TG05", 60, true, 0x00058F1A, {}, "Karliah", "TG06" },  // which hides her till she meets them in Winterhold
		StageSwitch{ "TG09", 50, true, 0x00058F1A, {}, "Karliah" },
	};
}
