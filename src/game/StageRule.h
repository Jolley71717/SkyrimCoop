#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

// A row of the stage rules (QuestRules::STAGE_RULES, written by tools/questscan.ps1 into src/game/StageRows.h): a stage of
// a quest, by the quest's editor ID, that is not made as it is from the session's word. Kept apart from QuestRules.h so
// the written rows need nothing else.
namespace QuestRules
{
	enum class StageVerdict : std::uint8_t
	{
		kMoves,  // its fragment moves the player, or takes their screen or controls (a summons, "come with me", a scene
		         // the player is held in): made only with the friend who did it near
		kOwn,    // each game's own: never made from the session's word (a trigger every player walks into takes all they carry)
	};

	// What a kMoves row's fragment does to the player, as the scan found it (for the log line of a stage held or given
	// up: a friend frozen or left with a black screen is said as such).
	enum class StageEffect : std::uint8_t
	{
		kMove,      // MoveTo, SetPosition, TranslateTo, a door, fast travel
		kScreen,    // the screen faded or held black (FadeOutGame, an image space applied)
		kControls,  // controls taken (DisablePlayerControls, SetPlayerAIDriven)
		kFrozen,    // the player restrained, made not to move, or their AI off
		kChargen,   // SetInChargen: no saving or waiting
		kItems,     // RemoveAllItems: all they carry put into a container
	};

	[[nodiscard]] constexpr std::string_view EffectName(StageEffect a_effect)
	{
		switch (a_effect) {
		case StageEffect::kMove:
			return "moves the player";
		case StageEffect::kScreen:
			return "fades or holds the screen black";
		case StageEffect::kControls:
			return "takes the player's controls";
		case StageEffect::kFrozen:
			return "freezes the player";
		case StageEffect::kChargen:
			return "stops saving and waiting";
		case StageEffect::kItems:
			return "takes all the player carries";
		}
		return "?";
	}

	// When a row's effect cannot happen here, read by the scan from the fragment's own branches: a quest of this game at a
	// stage or past it (MG08's start-up stage moves the player only while MG07 is below 50, a jump ahead for testing), or
	// our player anywhere but in a cell (the Sanctuary's fire is put on the screen only of a player inside). The stage is
	// then made as any other (ClearHere). Nothing named: never.
	struct StageClear
	{
		std::string_view quest;      // this quest's current stage is stage or more
		std::uint16_t    stage = 0;
		std::uint32_t    cell = 0;   // our player is not in this cell (a form of Skyrim.esm, whose IDs are the same in every game)
	};

	struct StageRule
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
		StageVerdict     verdict = StageVerdict::kMoves;
		StageEffect      effect = StageEffect::kMove;
		bool             startUp = false;  // the quest's start-up stage: run by any stage made while the quest is not started
		StageClear       clear{};
	};

	// What a kMoves row's fragment does for good beside its effect, which a game that drops the stage still owes its player:
	// written by the scan (questscan -Owed lists every candidate, with why it is one or not).
	enum class OwedKind : std::uint8_t
	{
		kWord,   // teaches and unlocks a word of power (Dragonrend, seen in the Elder Scroll's vision): form
		kQuest,  // starts the next quest (name), one a session may share
		kItem,   // gives the player a thing, itself or by a quest no session shares: form, an item or a list one is drawn from
	};

	struct StageOwed
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
		OwedKind         kind = OwedKind::kWord;
		std::string_view what;      // the word's or the item's property, for the log; the quest's editor ID
		std::uint32_t    form = 0;  // of Skyrim.esm, whose IDs are the same in every game
		std::uint32_t    count = 0;    // kItem: how many
		std::uint32_t    instead = 0;  // ... for this one, taken back (the quest's own Wabbajack); 0: for none
	};

	// A thing an object's own script puts on the player who uses it, out of an alias of its quest, that a later quest cannot
	// go on without: written by the scan (HandedRows.h; questscan -Handed lists every candidate).
	struct HandedThing
	{
		std::string_view editorId;    // the quest whose object gives it
		std::uint16_t    ends = 0;    // its first stage that completes or fails it: past that the object gives nothing for good
		std::uint32_t    alias = 0;   // the alias that holds the thing
		std::string_view needs;       // the quest that cannot go on without it
		std::uint16_t    until = 0;   // ... until this stage of it, which using the thing sets
	};

	// The rows' order: editor ID in any case (compared upper-cased, as the scan sorts them: C#'s OrdinalIgnoreCase), then
	// stage.
	[[nodiscard]] constexpr char Upper(char a_c) { return a_c >= 'a' && a_c <= 'z' ? static_cast<char>(a_c - 'a' + 'A') : a_c; }

	[[nodiscard]] constexpr int CompareName(std::string_view a_a, std::string_view a_b)
	{
		const auto n = std::min(a_a.size(), a_b.size());
		for (std::size_t i = 0; i < n; ++i) {
			const auto x = static_cast<unsigned char>(Upper(a_a[i]));
			const auto y = static_cast<unsigned char>(Upper(a_b[i]));
			if (x != y) {
				return x < y ? -1 : 1;
			}
		}
		return a_a.size() == a_b.size() ? 0 : (a_a.size() < a_b.size() ? -1 : 1);
	}

	[[nodiscard]] constexpr bool RuleLess(const StageRule& a_a, const StageRule& a_b)
	{
		const auto c = CompareName(a_a.editorId, a_b.editorId);
		return c != 0 ? c < 0 : a_a.stage < a_b.stage;
	}
}
