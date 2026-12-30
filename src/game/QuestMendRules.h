#pragma once

#include "game/LookRules.h"
#include "game/PexRead.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <vector>

// Faults of the game's own quests that stop a quest or a player, mended (docs/DESIGN.md, "The game's own quest faults"). Free of the
// game (tests/QuestMendTests.cpp); src/game/QuestMends.cpp reads the game and does what these decide. Each mend holds for the
// game's own record and script alone: where a plugin has the last word on one of them, or a script reads otherwise than the one
// the mend was made for, it steps back.
namespace QuestMendRules
{
	// A function of a compiled script, told by what it calls: how many calls, and which functions, each once, as they first come.
	struct Shape
	{
		std::string_view                script;
		std::string_view                function;
		std::size_t                     calls = 0;
		std::array<std::string_view, 9> names{};
	};

	[[nodiscard]] inline bool Reads(const PexRead::Script* a_script, const Shape& a_shape)
	{
		if (!a_script) {
			return false;
		}
		const PexRead::Function* found = nullptr;
		for (const auto& function : a_script->functions) {
			if (PexRead::Same(function.name, a_shape.function)) {
				if (found) {
					return false;  // in two states: not the one that was read
				}
				found = &function;
			}
		}
		if (!found) {
			return false;
		}
		std::size_t                   calls = 0;
		std::vector<std::string_view> names;
		for (const auto& line : found->code) {
			const std::size_t at = line.op == PexRead::kCallStatic ? 1 : 0;
			if ((line.op != PexRead::kCallMethod && line.op != PexRead::kCallParent && line.op != PexRead::kCallStatic) || line.args.size() <= at) {
				continue;
			}
			++calls;
			if (std::ranges::none_of(names, [&](std::string_view a_name) { return PexRead::Same(a_name, line.args[at]); })) {
				names.emplace_back(line.args[at]);
			}
		}
		const auto wanted = static_cast<std::size_t>(std::ranges::count_if(a_shape.names, [](std::string_view a_name) { return !a_name.empty(); }));
		return calls == a_shape.calls && std::ranges::equal(names, std::span{ a_shape.names }.first(wanted), [](std::string_view a_a, std::string_view a_b) { return PexRead::Same(a_a, a_b); });
	}

	// What a mend was made for: records of one plugin, no other having the last word on any, and the scripts that act on them.
	struct Own
	{
		const char*                  what;  // for the log
		const char*                  plugin;
		std::array<std::uint32_t, 6> records{};  // without the plugin's place in the load order
		std::array<Shape, 2>         scripts{};
	};

	// Whether an Own is the game's own here. A placed reference that is not persistent is a form only while its cell is loaded, so
	// one that is not there says nothing: neither that another plugin changed it nor that none did.
	enum class Answer
	{
		kStands,
		kChanged,  // for this run of the game: its data and its scripts' files stay as they are
		kNotYet,   // a record is not loaded: to be asked again
	};

	// One of its records, as it is found now.
	struct Record
	{
		bool there = false;
		bool own = false;  // its plugin has the last word on it
	};

	[[nodiscard]] constexpr Answer Judge(std::span<const Record> a_records, bool a_scripts)
	{
		if (!a_scripts || std::ranges::any_of(a_records, [](const Record& a_one) { return a_one.there && !a_one.own; })) {
			return Answer::kChanged;
		}
		return std::ranges::all_of(a_records, &Record::there) ? Answer::kStands : Answer::kNotYet;
	}

	// The answers given. Only one that can't change any more is kept.
	class Answers
	{
	public:
		template <class Look>
		Answer Of(const Own& a_own, Look&& a_look)
		{
			if (const auto it = kept.find(&a_own); it != kept.end()) {
				return it->second;
			}
			const Answer answer = a_look();
			if (answer != Answer::kNotYet) {
				kept.emplace(&a_own, answer);
			}
			return answer;
		}

	private:
		std::map<const Own*, Answer> kept;
	};

	// ---- Telrav's camp at Nilheim (dunNilheimQST) ----
	//
	// At stage 20 he goes to his men by one of two packages, and its end turns him on the player (stage 30). The one wants all three
	// guards alive, the other all three dead. With one or two dead neither holds: he stays where he is and the quest stands still.
	// The first is made to want any of the three alive, which is what the second leaves over; all else is the game's own.
	inline constexpr std::uint32_t GUARDS_ALIVE = 0x0001BB1D;
	inline constexpr std::uint32_t GUARDS_DEAD = 0x00072A92;
	inline constexpr std::uint32_t NILHEIM = 0x0001BAEC;  // the quest
	inline constexpr std::uint16_t GET_STAGE = 58;        // the condition's functions
	inline constexpr std::uint16_t GET_DEAD = 46;
	inline constexpr std::uint8_t  EQUAL = 0;
	inline constexpr std::uint8_t  NOT_EQUAL = 1;
	inline constexpr Own           CAMP{ "Telrav's camp", "Skyrim.esm", { GUARDS_ALIVE, GUARDS_DEAD },
        { Shape{ "PF_TelravTravelStage20_0001BB1D", "Fragment_0", 30, { "SetStage", "SetObjectiveDisplayed", "GetActorReference", "SetFactionRank", "ForceRefTo", "RemoveFromFaction", "GetPlayer", "StartCombat" } } } };

	// One condition of a package.
	struct Term
	{
		std::uint16_t function = 0;
		std::uint8_t  op = 0;
		float         value = 0.0f;
		std::uint32_t form = 0;       // what it asks about
		bool          onRef = false;  // of a reference it names
		bool          either = false;  // OR with the next
		bool          plain = true;   // no global, alias, package data or swap in it

		bool operator==(const Term&) const = default;
	};

	enum class Camp
	{
		kMend,
		kMended,  // so already
		kOther,   // not what the mend was made for
	};

	// The package for the guards alive, as the game has it: the stage, then each of three references not dead, all of them.
	[[nodiscard]] inline Camp JudgeCamp(std::span<const Term> a_terms)
	{
		constexpr Term STAGE{ .function = GET_STAGE, .op = EQUAL, .value = 20.0f, .form = NILHEIM };
		if (a_terms.size() != 4 || a_terms[0] != STAGE) {
			return Camp::kOther;
		}
		const auto guards = a_terms.subspan(1);
		for (const auto& term : guards) {
			auto one = term;
			one.either = false;
			if (one != Term{ .function = GET_DEAD, .op = NOT_EQUAL, .value = 1.0f, .onRef = true }) {
				return Camp::kOther;
			}
		}
		if (guards[2].either || guards[0].either != guards[1].either) {
			return Camp::kOther;
		}
		return guards[0].either ? Camp::kMended : Camp::kMend;
	}
	// ... and which of them are joined to the next by OR.
	inline constexpr std::array<std::size_t, 2> CAMP_EITHER{ 1, 2 };

	// ---- The way into the Soul Cairn (DLC1VQ04) ----
	//
	// The stairs are shut by a wall and a thing that hurts, for whoever is neither a vampire nor lent a part of their soul. The quest's
	// stages that settle it (the bite 110, turned by another 111, the soul 115) take both away, but the laboratory's own trigger
	// puts them back each time our player walks in as neither, from stage 90 on and for ever. The only talks that offer a way
	// belong to the quest: they are gone with its end (200), and a bite taken once sets no stage again. So a friend of the one who
	// was bitten, and whoever was cured since, stay out of the next quest for good. Once it is settled, the way stays open.
	inline constexpr std::string_view             CAIRN = "DLC1VQ04";
	inline constexpr std::array<std::uint16_t, 4> CAIRN_SETTLED{ 110, 111, 115, 200 };  // any of them done here
	inline constexpr std::uint32_t                CAIRN_WALL = 0x0000D410;  // what the two walls follow
	inline constexpr std::uint32_t                CAIRN_HURT = 0x0000D412;
	inline constexpr std::uint32_t                CAIRN_SAFE = 0x0000D40D;  // the quest's own word on it, for Serana's packages
	inline constexpr Own                          WAY_IN{ "the way into the Soul Cairn", "Dawnguard.esm", { 0x00003C41, CAIRN_WALL, CAIRN_HURT, CAIRN_SAFE, 0x0000D40F, 0x000161B9 },
        { Shape{ "DLC1VQ04LabTriggerScript", "OnTriggerEnter", 8, { "GetStage", "GetPlayer", "HasKeyword", "GetValue", "NoLongerAVamp", "IAmVampAgain" } },
            Shape{ "DLC1VQ04QuestScript", "NoLongerAVamp", 5, { "SetValue", "Enable", "GetActorRef", "EvaluatePackage" } } } };

	[[nodiscard]] constexpr bool OpensWay(bool a_settled, bool a_wall, bool a_hurt) { return a_settled && (a_wall || a_hurt); }

	// ---- The barrier before Valerica (DLC1VQ05) ----
	//
	// Stage 40, the last keeper's death, switches it off. If all three died before our player spoke with Valerica, the quest's script
	// does it as they die, and her line then sets 50 at once, without 40. A friend's game is told the stage alone, so the wall stayed
	// up there with the quest past it, and shut its player out of the Boneyard for good. With 40 or 50 done it is off.
	inline constexpr std::string_view             KEEPERS = "DLC1VQ05";
	inline constexpr std::array<std::uint16_t, 2> KEEPERS_DEAD{ 40, 50 };  // any of them done here
	inline constexpr std::uint32_t                BARRIER_MARKER = 0x000154B6;  // what the walls follow; always loaded
	inline constexpr Own                          BARRIER{ "the barrier before Valerica", "Dawnguard.esm", { BARRIER_MARKER },
        { Shape{ "DLC1VQ05QuestScript", "AltKeepersDie", 3, { "GetValue", "Disable", "SetValue" } } } };

	[[nodiscard]] constexpr bool OpensBarrier(bool a_dead, bool a_on) { return a_dead && a_on; }

	// ---- The College under Ancano (MG07, MG08) ----
	//
	// MG07 50 puts a wall across the College's bridge in every game. The wall's own script takes it away, and no stage does: it asks for
	// the staff's beam, plays the wall's end, sets MG08 20 and switches off the box the wall and its snow follow. A game that only hears
	// of 20 kept it, with everyone on the wrong side of it. The box is always loaded, so an old save and a late joiner are mended too.
	inline constexpr std::string_view             EYE_QUEST = "MG08";
	inline constexpr std::array<std::uint16_t, 5> COLLEGE_OPEN{ 20, 30, 40, 50, 200 };  // 20, or past it
	inline constexpr std::uint32_t                COLLEGE_WALL = 0x000ACB72;
	inline constexpr Own                          COLLEGE{ "the wall on the College's bridge", "Skyrim.esm", { COLLEGE_WALL },
        { Shape{ "MG08BarrierRefScript", "OnHit", 6, { "PlayAnimation", "Enable", "Wait", "SetStage", "Disable" } } } };

	[[nodiscard]] constexpr bool OpensCollege(bool a_open, bool a_on) { return a_open && a_on; }

	// The staff does nothing to the Eye, and Ancano does not raise his shield again, until the quest's script has GoTime set. Only the
	// scene in which Ancano mocks the player sets it, at its end, just before or after stage 30; a game in which that scene did not play
	// has the stage alone. Nothing else reads it: it makes nobody mortal, sets no stage and starts no fight.
	inline constexpr const char*   EYE_SCRIPT = "MG08QuestScript";
	inline constexpr const char*   EYE_TIME = "GoTime";
	inline constexpr std::uint16_t EYE_FIGHT = 30;
	inline constexpr std::uint16_t EYE_WON = 40;
	inline constexpr std::uint32_t EYE_TAUNT = 0x000596F9;  // that scene
	inline constexpr Own           EYE_READY{ "the fight at the Eye of Magnus", "Skyrim.esm", {},
        { Shape{ "SF_MG08AncanoTauntScene_000596F9", "Fragment_4", 2, { "GetOwningQuest", "PlaceAtMe" } } } };

	// a_set: GoTime is set; a_playing: the scene plays here, and sets it itself.
	[[nodiscard]] constexpr bool ReadiesEye(bool a_running, bool a_fight, bool a_won, bool a_set, bool a_playing)
	{
		return a_running && a_fight && !a_won && !a_set && !a_playing;
	}

	// The Eye and the monks who take it away go in the monks' scene, which plays for the one who spoke with Quaranir alone, and it sets
	// 200 once they are gone. Elsewhere 200 left them in the hall for good (it takes one of the three away itself).
	inline constexpr std::uint16_t                EYE_GONE = 200;
	inline constexpr std::uint32_t                EYE_MONKS = 0x0005A413;  // that scene
	inline constexpr std::array<std::uint32_t, 4> EYE_LEAVES{ 0x00025224, 0x0002BA3D, 0x00039251, 0x0003983F };  // the Eye, Quaranir, Tandil, Gelebros
	inline constexpr Own                          EYE_AWAY{ "the Eye of Magnus once it is taken away", "Skyrim.esm", {},
        { Shape{ "SF_MG08MonkScene_0005A413", "Fragment_0", 25,
            { "PlaceAtMe", "Wait", "GetReference", "Play", "GetActorReference", "SetAlpha", "Disable", "GetOwningQuest", "SetStage" } } } };

	[[nodiscard]] constexpr bool TakesEyeAway(bool a_gone, bool a_playing, bool a_on) { return a_gone && !a_playing && a_on; }

	// ---- A fort battle that does not begin (CWFortSiegeFort) ----
	//
	// Only said in the log, once for each battle: why it happens is not known. Its stage 0 sets the battle up, and the word of the
	// officer who leads it sets 10. So a battle whose officer our player has not met yet is said too: the line tells who is missing.
	inline constexpr std::string_view FORT = "CWFortSiegeFort";
	inline constexpr std::uint16_t    FORT_BEGUN = 10;
	inline constexpr std::uint32_t    FORT_OFFICER = 184;  // his alias
	inline constexpr std::uint32_t    FORT_LONG = 300;     // looks, one a second of play

	class FortWatch
	{
	public:
		// Whether to say it now. a_waits: the battle runs here and its stage 10 is not done.
		[[nodiscard]] constexpr bool Look(bool a_waits)
		{
			return looks.Look(a_waits, FORT_LONG) && looks.Count() == FORT_LONG;
		}

	private:
		LookRules::InARow looks;
	};
}
