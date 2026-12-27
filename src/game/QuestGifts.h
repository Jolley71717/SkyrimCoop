#pragma once

#include "Protocol.h"
#include "game/GiftRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Gifts of a quest's objects, and the things a stage left out here owes (docs/DESIGN.md, "Gifts of a quest's objects"; the
// rules, free of the game, are src/game/GiftRules.h). Keeps tells what an object's script gives our player and which stage it
// sets, on whatever thread the script engine runs it; the rest is the tick's and SKSE's messages'. One lock over all of it,
// under which nothing of the game is called.
namespace QuestGifts
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// From Keeps, any thread: a_stack, the script engine's number of the run an object's own event began (a_giver, 0 when it
	// has no ID of a plugin's), gave our player a_item (a_ref: the reference it is, 0 for one of the kind), put a_placed in
	// the world, or set a stage.
	void Gave(std::uint32_t a_stack, std::uint32_t a_giver, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_ref);
	void Placed(std::uint32_t a_stack, std::uint32_t a_giver, std::uint32_t a_placed, std::uint32_t a_item);
	void Set(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage);
	// ... or a run a line of our player's talk or a scene of theirs began taught them a word of power (a_level: GiftRules::WORD_KNOWN or
	// WORD_UNLOCKED) or a spell (1), or took their gold or made them another kind of being: what it teaches is theirs alone then.
	void Taught(std::uint32_t a_stack, std::uint32_t a_form, std::uint32_t a_level);
	void OursAlone(std::uint32_t a_stack);
	// ... or took a_placed out of the world again.
	void TookAway(std::uint32_t a_stack, std::uint32_t a_placed);
	// Whether that object gave our player that already, through a friend's use of it.
	[[nodiscard]] bool GaveFor(std::uint32_t a_giver, std::uint32_t a_item);
	void               Refused();

	// From QuestSync, the tick: a stage was done here, or the session's word on it was left out for good.
	void StageHad(std::uint32_t a_quest, std::uint16_t a_stage);
	// ... or our world went past it another way (GiftRules::Word::kPassed).
	void StagePassed(std::uint32_t a_quest, std::uint16_t a_stage);
	// ... or is about to be made here: a thing an alias of the quest holds is given now, as the stage may end the quest and
	// empty its aliases.
	void BeforeStage(std::uint32_t a_quest, std::uint16_t a_stage);
	// ... and that one owes our player a thing (QuestRules::OwedKind::kItem).
	void Owe(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_instead);
	// ... the host's game says its world: every gift of an object in it, after its stages.
	void SayWorld(const SendFn& a_send);

	// Once a tick while in a session: says what our player got, gives what is due.
	void Frame(const SendFn& a_send);
	// From the session (kRemoteQuestGifts).
	void Heard(const Protocol::QuestGifts& a_gifts);
	void Clear();

	// The co-save: what our player had of these, and what waits.
	inline constexpr std::uint32_t COSAVE_GIFTS = 0x46474B53;  // "SKGF"
	inline constexpr std::uint32_t COSAVE_GIFTS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `gifts` (counts in one line), `gifts list`.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
