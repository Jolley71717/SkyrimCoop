#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string_view>

// What a stage set by a friend far from our player does not do to them (docs/DESIGN.md, "Quests", "A far friend's stage
// leaves our player where they are"), free of the game (tests/StageMovesTests.cpp); src/game/Keeps.cpp asks these.
//
// A shared quest's stage is made in every game, so its fragment runs for our player too. The base game's stages that move
// the player are known by name (QuestRules::STAGE_RULES) and held until the friend is near; a mod's are not. So the
// functions that move a player or hold them are asked about as they are called, in any quest: for a stage our own player
// or a friend near them set they do what they always do; for one set by a friend elsewhere, or the session's past, they do
// nothing, and the rest of the fragment runs. What lets a player go again (controls given back, a fade in, an image space
// taken off) is never stopped.
namespace StageMoves
{
	enum class Hold : std::uint8_t
	{
		kMove,      // the player put somewhere
		kDoor,      // ... through a door they are made to use: Activate, the player its first argument
		kTravel,    // Game.FastTravel, and what the law does: jail, time served, a bounty paid (to the jail for it)
		kControls,  // Game.DisablePlayerControls: eight switches, any on
		kAlone,     // one switch, on unless said off: Game.SetPlayerAIDriven, Actor.SetRestrained, Actor.SetDontMove
		kThinking,  // Actor.EnableAI: a switch that holds them when off
		kChargen,   // Game.SetInChargen: no saving, no waiting (its first two)
		kFade,      // Game.FadeOutGame: out, or in after a long hold
		kScreen,    // an image space put on the screen
		kPop,       // ... in place of another (Screens)
		kMenu,      // the race menu
	};

	struct HoldCall
	{
		std::string_view script;
		std::string_view function;
		Hold             hold;
		bool             ofPlayer;  // only when called on the player themselves
		std::string_view does;      // for the log: "would <does>"
	};

	// The natives of the game's script engine (SE 1.7.104: ObjectReference's are given to it in +A4A610, Actor's in +A03C00,
	// Game's in +A25A70, Debug's in +A1FBF0, ImageSpaceModifier's in +A3A5B0, Faction's in +A34EF0). TranslateToRef and SplineTranslateToRef are
	// scripts over these. Six are latent (MoveToMyEditorLocation, MoveToInteractionLocation, MoveToPackageLocation,
	// SendPlayerToJail, +A34C40, and Debug's two that wait, +A1EF60 and +A1F000): a script waits in one only when its call answers 3 (+14BA380 puts the stack aside then; at 0
	// the script goes on), so a refusal, which answers 0, leaves none waiting.
	inline constexpr std::array HOLD_CALLS{
		HoldCall{ "ObjectReference", "MoveTo", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "MoveToNode", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "MoveToMyEditorLocation", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "MoveToInteractionLocation", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "SetPosition", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "TranslateTo", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "SplineTranslateTo", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "SplineTranslateToRefNode", Hold::kMove, true, "move them" },
		HoldCall{ "ObjectReference", "Activate", Hold::kDoor, false, "take them through a door or into a talk with an object that speaks" },
		HoldCall{ "Actor", "MoveToPackageLocation", Hold::kMove, true, "move them" },
		HoldCall{ "Actor", "SetRestrained", Hold::kAlone, true, "restrain them" },
		HoldCall{ "Actor", "SetDontMove", Hold::kAlone, true, "keep them from moving" },
		HoldCall{ "Actor", "EnableAI", Hold::kThinking, true, "freeze them" },
		// a cell or a reference by its name: always the player, whoever calls; the last two are latent
		HoldCall{ "Debug", "CenterOnCell", Hold::kMove, false, "move them" },
		HoldCall{ "Debug", "CenterOnCellAndWait", Hold::kMove, false, "move them" },
		HoldCall{ "Debug", "PlayerMoveToAndWait", Hold::kMove, false, "move them" },
		HoldCall{ "Game", "FastTravel", Hold::kTravel, false, "travel with them" },
		HoldCall{ "Game", "ServeTime", Hold::kTravel, false, "have them serve time" },
		HoldCall{ "Faction", "SendPlayerToJail", Hold::kTravel, false, "jail them" },
		HoldCall{ "Faction", "PlayerPayCrimeGold", Hold::kTravel, false, "have them pay their bounty" },
		HoldCall{ "Game", "DisablePlayerControls", Hold::kControls, false, "take their controls" },
		HoldCall{ "Game", "SetPlayerAIDriven", Hold::kAlone, false, "take their controls" },
		HoldCall{ "Game", "SetInChargen", Hold::kChargen, false, "stop them saving and waiting" },
		HoldCall{ "Game", "FadeOutGame", Hold::kFade, false, "fade their screen out" },
		HoldCall{ "Game", "ShowRaceMenu", Hold::kMenu, false, "open the race menu" },
		HoldCall{ "Game", "ShowLimitedRaceMenu", Hold::kMenu, false, "open the race menu" },
		HoldCall{ "ImageSpaceModifier", "Apply", Hold::kScreen, false, "change their screen" },
		HoldCall{ "ImageSpaceModifier", "ApplyCrossFade", Hold::kScreen, false, "change their screen" },
		HoldCall{ "ImageSpaceModifier", "PopTo", Hold::kPop, false, "change their screen" },
	};

	// A fade in holds the screen as it is for this long at most, and is let through (the scan's BRIEF).
	inline constexpr float BRIEF = 10.0f;

	// Whether what the player is made to activate opens a talk, by the kind of its base (the engine's form types). An object that speaks
	// alone (a talking activator: the voice of a book, of a shrine). Not a person: scripts have the player "activate" one to wake them
	// from an ambush too (masterAmbushScript), and they would sleep on.
	inline constexpr std::uint8_t TALKING_ACTIVATOR = 0x19;
	[[nodiscard]] constexpr bool Speaks(std::uint8_t a_baseKind) { return a_baseKind == TALKING_ACTIVATOR; }

	// A call as the hook reads it: its arguments in order (a switch 0 or 1, a number, 0 for anything else).
	struct Call
	{
		bool                   onPlayer = false;     // it is called on the player
		bool                   playerActs = false;   // Activate: the player is who activates
		bool                   door = false;         // ... and what they activate leads somewhere
		bool                   speaks = false;       // ... or is an object that speaks (Speaks)
		std::span<const float> args{};
	};

	// Whether the call takes a player somewhere or holds them.
	[[nodiscard]] constexpr bool Takes(const HoldCall& a_row, const Call& a_call)
	{
		const auto on = [&](std::size_t a_index, bool a_default) { return a_index < a_call.args.size() ? a_call.args[a_index] != 0.0f : a_default; };
		if (a_row.ofPlayer && !a_call.onPlayer) {
			return false;
		}
		switch (a_row.hold) {
		case Hold::kMove:
		case Hold::kTravel:
		case Hold::kScreen:
		case Hold::kPop:
		case Hold::kMenu:
			return true;
		case Hold::kDoor:
			return a_call.playerActs && (a_call.door || a_call.speaks);
		case Hold::kControls:
			return a_call.args.empty() || std::ranges::any_of(a_call.args, [](float a_one) { return a_one != 0.0f; });
		case Hold::kAlone:
			return on(0, true);
		case Hold::kThinking:
			return !on(0, true);
		case Hold::kChargen:
			return on(0, false) || on(1, false);
		case Hold::kFade:
			return on(0, true) || (a_call.args.size() > 2 && a_call.args[2] > BRIEF);
		}
		return false;
	}

	// The image spaces kept off our player's screen. A script fades out with one, holds the dark with a second put in its
	// place (PopTo) and comes back with a third: once the first is kept off, so is what follows it, or the dark would come
	// on with nothing to take it off again. One that is on is changed as asked.
	class Screens
	{
	public:
		static constexpr std::size_t MAX = 256;

		// a_id put on (Apply, ApplyCrossFade): whether it may be. a_far: for a far friend's stage.
		[[nodiscard]] bool Apply(std::uint32_t a_id, bool a_far)
		{
			if (!a_far) {
				kept.erase(a_id);
				return true;
			}
			if (kept.size() < MAX) {
				kept.insert(a_id);
			}
			return false;
		}

		// a_to put on in place of a_from (PopTo).
		[[nodiscard]] bool PopTo(std::uint32_t a_from, std::uint32_t a_to, bool a_far)
		{
			const bool off = kept.erase(a_from) != 0;
			return Apply(a_to, a_far && off);
		}

		void Clear() { kept.clear(); }

	private:
		std::set<std::uint32_t> kept;
	};
}
