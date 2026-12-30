#pragma once

// Messages that only count one after another, for ServerFuzz to start from: who sends each (1 the host's game or, with
// nobody hosting, a player; 2 and 3 players; 4 a stranger; 0: time passes, by the first byte in half seconds). The players'
// IDs are 1 to 3 too, as they join in that order.

#include "../../tests/ProtocolSamples.h"

#include <string>
#include <utility>
#include <vector>

namespace Scenarios
{
	using namespace Protocol;
	using namespace ProtocolSamples;

	enum Setup : std::uint8_t
	{
		kNobodyHosts = 1 << 0,  // a dedicated server
		kPassword = 1 << 1,     // the players answered its challenge
	};

	struct Scenario
	{
		std::string                        name;
		std::uint8_t                       setup = 0;
		std::vector<std::pair<int, Bytes>> steps;
	};

	inline const std::vector<Scenario>& All()
	{
		static const auto all = [] {
			const auto at = [](std::uint32_t a_sequence, float a_x) { return Encode(State(a_sequence, a_x)); };
			const auto claim = [](NpcKey a_npc, ClaimWhy a_why) { return Encode(NpcClaims{ { { a_npc, a_why } } }); };
			const auto hit = [](std::uint32_t a_seq, std::uint8_t a_flags) { return Encode(NpcHits{ 0, { { NPC, a_seq, 0.25f, a_flags, 30.0f } } }); };
			const auto took = [](std::uint32_t a_drop, DropClaim a_op, std::uint32_t a_nonce = 5) { return Encode(ClaimDrop{ a_drop, a_op, a_nonce }); };
			const auto bare = [](MT a_type) { return Bytes{ static_cast<std::uint8_t>(a_type) }; };
			const auto door = [](std::uint8_t a_open) { return Encode(RefState{ .refId = REF, .open = a_open, .cell = CELL }); };
			const auto time = [](std::uint8_t a_halves) { return Bytes{ a_halves }; };

			Hello stranger;
			stranger.name = "Stranger";
			stranger.identity = 4;
			stranger.contentHash = 0x4321;  // another load order than the players': the session's plugin table grows by it
			stranger.plugins = ComparedLoadOrder({ "Skyrim.esm", "D.esp", "A.esp" }, { "L4.esl" });
			NpcMade made;
			made.key = { 0xFF000801, 0 };
			made.key.spawner = 2;
			made.source.made = made.source.pick = BASE;
			made.source.body = BODY_PERSON;
			made.source.worldspace = WORLD;
			const NpcKey dragon = made.key;

			// A look too long for one part.
			const std::vector<BodyShapes::Point> points(1000, { 1.0f, 2.0f, 3.0f });
			const auto                           shape = BodyShapes::EncodePlaces({ 2, 3, points });
			const auto                           part = [&](std::uint16_t a_index) {
				const auto from = std::size_t{ a_index } * MAX_MOD_LOOK_PART;
				const auto to = std::min(shape.size(), from + MAX_MOD_LOOK_PART);
				return Encode(ModLookPart{ 3, ModLookKind::kShapePlaces, a_index, 2, { shape.begin() + static_cast<std::ptrdiff_t>(from), shape.begin() + static_cast<std::ptrdiff_t>(to) } });
			};

			return std::vector<Scenario>{
				// Dropped, there for all, taken, given back, taken by another, saved; the next one kept by its dropper; the taker leaves the world.
				{ "drop", 0, { { 2, at(1, 1000.0f) }, { 3, at(1, 1100.0f) }, { 2, Encode(Drop(0, 7), MT::kReportDrop) }, { 2, took(1, DropClaim::kPlaced) }, { 3, took(1, DropClaim::kTake) },
								 { 3, took(1, DropClaim::kGiveBack) }, { 1, took(1, DropClaim::kTake) }, { 1, Encode(DropsSaved{ { 1 } }) }, { 2, Encode(Drop(0, 8), MT::kReportDrop) },
								 { 2, took(2, DropClaim::kKept) }, { 3, Encode(DropRecord{ 1, { 7 }, { 1 } }) } } },
				// A chest: put into, emptied, a take of what is not there; asked for again from the start and from far ahead.
				{ "loot", 0, { { 2, Encode(LootBatch{ 0, { Move(LootEntry::kPut, 5, 1) } }) }, { 3, Encode(LootBatch{ 0, { Move(LootEntry::kTake, 2, 1), Move(LootEntry::kEmptied, 0, 2) } }) },
								 { 2, Encode(LootBatch{ 0, { Move(LootEntry::kTake, 9, 2) } }) }, { 3, Encode(LootAsk{ 1, 0, 1 }) }, { 2, Encode(LootAsk{ 2, 1, 900 }) } } },
				// An NPC another game runs is hit: answered by its runner, the runner changes, it is hurt and dies; hit once more.
				{ "fight", 0, { { 2, at(1, 1000.0f) }, { 3, at(1, 1100.0f) }, { 2, claim(NPC, ClaimWhy::kHave) }, { 2, Encode(NpcStates{ 0, { { NPC, BASE, State(), {} } } }) }, { 3, hit(1, kHitPower) },
								  { 2, Encode(NpcHitAnswers{ { { NPC, 3, 1, HitVerdict::kApplied, 0.75f, 0.25f, 0 } } }) }, { 0, time(20) }, { 3, claim(NPC, ClaimWhy::kFight) }, { 2, hit(1, 0) },
								  { 3, Encode(NpcHealths{ 0, { { NPC, 0.5f } } }) }, { 3, Encode(NpcDeaths{ 0, false, { { NPC, 2, 0 } } }) }, { 2, hit(2, kHitKilling) }, { 2, claim(NPC, ClaimWhy::kRelease) } } },
				// NPCs two games made of the same thing, one's gear and mind, its maker lets go of it.
				{ "made", 0, { { 2, Encode(NpcMades{ 0, false, { made } }) }, { 0, time(4) }, { 2, claim(made.key, ClaimWhy::kHave) }, { 2, Encode(NpcGear{ 0, made.key, { { ITEM, 4 } }, ITEM }) },
								 { 3, Encode(NpcMinds{ 0, false, { { made.key, { { MAGIC_ITEM, 0, EFFECT, 10.0f, 0, 1, 1, 1, 60.0f, 30.0f, 3 } }, false, false } } }) }, { 3, claim(made.key, ClaimWhy::kFight) },
								 { 2, claim(made.key, ClaimWhy::kGone) } } },
				// The host's world, its record, a door and a trap; a load of another world; asked for all of it.
				{ "world", 0, { { 1, Encode(HostWorld{ 7 }) }, { 1, Encode(QuestReset{}, false) }, { 1, Encode(HostRefs{ { { .refId = REF, .open = 1, .cell = CELL } } }) }, { 2, bare(MT::kQuestResetSeen) },
								  { 2, door(RefState::kNo) }, { 3, door(RefState::kYes) }, { 3, bare(MT::kAskRefStates) }, { 3, bare(MT::kAskTraps) }, { 1, Encode(HostForgot{ { REF } }) },
								  { 1, Encode(HostWorld{ 8 }) }, { 1, Encode(QuestReset{}, false) }, { 2, bare(MT::kAskQuests) } } },
				// Quests: the host's, a friend's stage, a run a friend asks for, its answer, its end.
				{ "quests", 0, { { 1, Encode(QuestReset{}, false) }, { 2, bare(MT::kQuestResetSeen) }, { 1, Encode(QuestPlan{ { { QUEST, 5 } } }) }, { 2, Encode(QuestPlan{ { { QUEST, 6 } } }) },
								   { 1, Encode(QuestBatch{ 0, { { QUEST, QuestEntry::kStage, 10, 0, 0 } } }, MT::kQuestWorld) }, { 2, Encode(QuestBatch{ 0, { { QUEST, QuestEntry::kStage, 20, 0, 0 } } }) },
								   { 2, Encode(QuestRun{ 0, QUEST, 1, QuestRun::kFresh, {} }, MT::kFriendRun) }, { 1, Encode(FriendRunAnswer{ 2, QUEST, 1, FriendRunAnswer::kTaken }) },
								   { 1, Encode(QuestRun{ 0, QUEST, 2, QuestRun::kFresh | QuestRun::kFilled, { { 1, REF, AliasFill::kRef } } }) }, { 1, Encode(QuestRun{ 0, QUEST, 2, QuestRun::kStopped, {} }) },
								   { 3, bare(MT::kAskQuests) } } },
				// All sleep: asked, answered by both, begun, the clock moved on, done.
				{ "rest", 0, { { 1, Encode(ClockState{ 0, 20.0f, 3.8f, 20.0f, WORLD, BASE }) }, { 2, Encode(RestAsk{ 8 }) }, { 1, Encode(RestAnswer{ 1, RestWord::kYesRest }) }, { 3, Encode(RestSelf{ RestBlock::kFight }) },
								 { 3, Encode(RestSelf{ RestBlock::kFree }) }, { 3, Encode(RestAnswer{ 1, RestWord::kYes }) }, { 2, Encode(RestDo{ 1, RestDo::kBegun, 0.0f }) }, { 1, Encode(RestDo{ 1, RestDo::kPassed, 0.0f }) },
								 { 2, Encode(RestDo{ 1, RestDo::kDone, 8.0f }) }, { 0, time(120) }, { 2, Encode(RestAsk{ 1 }) } } },
				// A duel asked for, taken up, one of the two goes down.
				{ "duel", 0, { { 1, Encode(Rules{ false, true, 45, true, Rules::OWN_DIFFICULTY }) }, { 2, Encode(DuelSay{ DuelWord::kAsk, 3 }) }, { 3, Encode(DuelSay{ DuelWord::kYes, 2 }) }, { 0, time(8) },
								 { 3, Encode(Downed{ 0, 1, 45, 100 }) }, { 2, Encode(HelpUp{ 3 }) }, { 3, Encode(Downed{ 0, 0, 0, 200 }) }, { 2, Encode(DuelSay{ DuelWord::kStop, 3 }) } } },
				// The waiting room, a new game begun together, one in an opening of their own and back.
				{ "room", 0, { { 1, Encode(RoomWord{ true, true }) }, { 2, Encode(RoomWord{ false, true }) }, { 3, Encode(RoomWord{ false, true }) }, { 1, Encode(RoomStart{ 0 }) }, { 2, Encode(Apart{ 0, true, 1 }) },
								 { 2, at(1, 1000.0f) }, { 2, Encode(Apart{ 0, false, 2 }) } } },
				// The host is asked before a stranger comes in, lets them in, and bans them; the stranger chats meanwhile.
				{ "door keeper", 0, { { 4, Encode(ChatSay{ 1, "hello?" }) }, { 1, Encode(JoinRule{ true }) }, { 4, Encode(stranger) }, { 0, time(4) }, { 1, Encode(JoinAnswer{ 1, JoinVerdict::kLetIn }) },
										{ 4, Encode(ChatSay{ 1, "hello" }) }, { 1, Encode(HostCommand{ HostAction::kBan, 4, 0 }) }, { 4, Encode(stranger) }, { 1, Encode(JoinRule{ false }) } } },
				// Two attacks by dragons in one place, one held by a quest and let go of, one over.
				{ "dragons", 0, { { 2, Encode(DragonAttacks{ { { 0, QUEST, dragon, WORLD, 1000.0f, 0.0f, false } } }) }, { 3, Encode(DragonAttacks{ { { 0, QUEST, { 0xFF000802, 3 }, WORLD, 1100.0f, 0.0f, false } } }) },
									{ 2, Encode(DragonsUp{ 0, { { dragon, true, false, false } } }) }, { 2, Encode(DragonWait{ 0, 5.0f }) }, { 2, Encode(DragonAttacks{ { { 0, QUEST, dragon, WORLD, 0.0f, 0.0f, true } } }) } } },
				// A shape asked for of a friend, who sends it in two parts.
				{ "shape", 0, { { 2, Encode(ModLookPart{ 3, ModLookKind::kShapes, 0, 1, BodyShapes::EncodePrints({ { 1, 2, 3, 4 } }) }) }, { 3, Encode(ModLookPart{ 2, ModLookKind::kShapeWanted, 0, 1, BodyShapes::EncodeWanted({ 1, 3, 9 }) }) },
								  { 2, part(0) }, { 2, part(1) }, { 0, time(10) } } },
				// Nobody hosts: what only a host's game may say, and what goes on without one.
				{ "dedicated", kNobodyHosts, { { 1, Encode(Rules{}) }, { 1, Encode(HostWorld{ 7 }) }, { 1, Encode(HostCommand{ HostAction::kKick, 2, 0 }) }, { 1, at(1, 1000.0f) }, { 1, Encode(Drop(0, 7), MT::kReportDrop) },
												  { 1, took(1, DropClaim::kPlaced) }, { 2, took(1, DropClaim::kTake) }, { 3, Encode(LootAsk{ 1, 0, 1 }) } } },
				// A password: a stranger who answers a challenge that was never theirs, and one who guesses.
				{ "password", kPassword, { { 4, Encode(stranger) }, { 4, [&] { stranger.proof.assign(CHALLENGE_PROOF_SIZE, 1); return Encode(stranger); }() }, { 0, time(4) }, { 4, Encode(stranger) }, { 0, time(30) } } },
			};
		}();
		return all;
	}
}
