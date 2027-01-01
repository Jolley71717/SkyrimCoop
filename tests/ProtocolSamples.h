#pragma once

// One valid packet of every message type, with the decoder that reads it back. The hostile tests (HostileTests.cpp) break
// each of them, and the fuzzers (tools/fuzz) start from them. A new message type gets its sample here: a test looks through
// the types of common/Protocol.h and fails for one that has none. The shape is F4Multiplayer's tests/ProtocolSamples.h.

#include "ModLooks.h"
#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ProtocolSamples
{
	using namespace Protocol;
	using MT = MessageType;
	using Bytes = std::vector<std::uint8_t>;
	using Decoder = std::function<bool(std::span<const std::uint8_t>)>;

	struct Sample
	{
		std::string name;
		Bytes       packet;
		Decoder     decode;
		bool        bare = false;  // nothing but its type: the server looks at its length alone, and decode is the samples' own
	};

	// Forms of the first plugin of a load order, which every session has; made up, no record of the game is meant.
	inline constexpr std::uint32_t REF = 0x0001F00D, REF_B = 0x0001F00E, BASE = 0x00012345, ITEM = 0x00012346, QUEST = 0x00012347;
	inline constexpr std::uint32_t WORLD = 0x0000003C, CELL = 0x00012348, MAGIC_ITEM = 0x00012349, EFFECT = 0x0001234A, RACE = 0x0001234B;
	// An NPC placed in the world, and one a game made as it ran (named by the player whose game it was).
	inline constexpr NpcKey NPC{ 0x0001D162, 0 }, SPAWN{ 0xFF000801, 2 };

	template <class Fn>
	Decoder D(Fn a_decode)
	{
		return [a_decode](std::span<const std::uint8_t> a_data) { return a_decode(a_data).has_value(); };
	}

	inline PlayerState State(std::uint32_t a_sequence = 1, float a_x = 1000.0f)
	{
		PlayerState s;
		s.sequence = a_sequence;
		s.worldspace = WORLD;
		s.x = a_x;
		s.y = -2000.0f;
		s.z = 100.0f;
		s.heading = 1.0f;
		s.speed = 250.0f;
		s.flags = kSprinting;
		s.sentMs = 100 + a_sequence * 50;
		s.direction = 64;
		s.pitch = -10;
		return s;
	}

	inline PlayerLooks PlayerLook()
	{
		PlayerLooks l;
		l.race = l.faceRace = RACE;
		l.female = true;
		l.weight = 50.0f;
		l.worn = { Worn{ ITEM, 1u << 2, Worn::kHeavy }, Worn{ BASE, 1u << 7, Worn::kLight } };
		l.right = ITEM;
		l.ammo = BASE;
		l.unnamed = kLeftUnnamed;
		return l;
	}

	inline PlayerFace Face()
	{
		PlayerFace f;
		f.race = RACE;
		f.headParts = { BASE, ITEM };
		f.partTypes = 3;
		f.hairColor = BASE;
		f.presets = { 1, 2, FACE_UNSET, 4 };
		f.morphs[3] = 0.5f;
		f.tints = { FaceTint{ 1, 0x1234, 0xFF112233, 50, 6 }, FaceTint{ 2, 0x5678, 0xFF445566, 0, 7 } };
		f.bodyTint = 0xFF808080;
		f.paints = { FacePaint{ "paints\\war.dds", 0xFF0000FF, 80, 7, 1 } };
		return f;
	}

	inline PlayerStatus Status()
	{
		PlayerStatus s;
		s.health = 80;
		s.location = BASE;
		s.mapWorld = WORLD;
		s.mapX = 10.0f;
		s.level = 12;
		return s;
	}

	inline DroppedItem Drop(std::uint32_t a_id = 0, std::uint64_t a_nonce = 0x0102030405060708ull)
	{
		DroppedItem d;
		d.dropId = a_id;
		d.ownerId = a_id != 0 ? 2 : 0;
		d.nonce = a_nonce;
		d.base = ITEM;
		d.count = 3;
		d.health = 1.2f;
		d.enchantment = MAGIC_ITEM;
		d.enchantmentMax = 500;
		d.charge = 250.0f;
		d.soul = 2;
		d.name = "Old Faithful";
		d.worldspace = WORLD;
		d.x = 1000.0f;
		d.y = -2000.0f;
		d.z = 100.0f;
		d.angle = 1.0f;
		return d;
	}

	inline LootEntry Move(std::uint8_t a_kind, std::uint32_t a_count, std::uint32_t a_tag)
	{
		LootEntry e;
		e.number = e.playerId = a_tag;
		e.tag = a_tag;
		e.holderId = REF;
		e.itemId = a_kind == LootEntry::kEmptied ? 0 : ITEM;
		e.count = a_count;
		e.kind = a_kind;
		return e;
	}

	// What looks mods add: a valid run of bytes of each kind (ModLooks.h).
	inline std::vector<std::pair<ModLookKind, Bytes>> ModLookRuns()
	{
		ModLooks::Overlay overlay;
		overlay.has = ModLooks::Drawn::kTint | ModLooks::Drawn::kAlpha;
		overlay.tint = 0x00112233;
		overlay.alpha = 0.5f;
		overlay.textures = { { 0, "tattoos\\one.dds" } };
		overlay.slot = 1;
		ModLooks::Skin skin;
		skin.has = ModLooks::Drawn::kGloss;
		skin.gloss = 30.0f;
		skin.slots = 4;
		ModLooks::Bone bone;
		bone.node = "Bone A";
		bone.maker = "a mod";
		bone.has = ModLooks::Bone::kAll;
		bone.place = { 1.0f, 2.0f, 3.0f };
		return {
			{ ModLookKind::kSliders, ModLooks::EncodeSliders({ { "Arms", 0.5f }, { "Belly", -0.25f } }) },
			{ ModLookKind::kOverlays, ModLooks::EncodeOverlays({ overlay }) },
			{ ModLookKind::kHead, ModLooks::EncodeHead({ { "Face", 0x1234, 2, 0.01f, { 1, 2, 3, -4, -5, -6 } }, { "Hair", 0x5678, 9, 0.0f, {} } }) },
			{ ModLookKind::kBones, ModLooks::EncodeBones({ bone }) },
			{ ModLookKind::kSkin, ModLooks::EncodeSkins({ skin }) },
			{ ModLookKind::kDyes, ModLooks::EncodeDyes({ { 0x1234, { { 0, 1, 0xFF112233, 0, "", "" }, { 1, 2, 0, 1, "overlay", "dyes\\one.dds" } } } }) },
			{ ModLookKind::kShapes, BodyShapes::EncodePrints({ { 1, 2, 3, 4 }, { 5, 6, 7, 8 } }) },
			{ ModLookKind::kShapeWanted, BodyShapes::EncodeWanted({ 1, 2, 3 }) },
			{ ModLookKind::kShapePlaces, BodyShapes::EncodePlaces({ 2, 3, { { 1.0f, 2.0f, 3.0f }, { -1.0f, 0.0f, 9.0f } } }) },
		};
	}

	inline std::vector<Sample> Samples()
	{
		std::vector<Sample> out;
		const auto          add = [&](std::string a_name, Bytes a_packet, Decoder a_decode) { out.push_back({ std::move(a_name), std::move(a_packet), std::move(a_decode) }); };
		// A message that is its type and nothing more.
		const auto bare = [&](std::string a_name, MT a_type) {
			add(std::move(a_name), { static_cast<std::uint8_t>(a_type) }, [](std::span<const std::uint8_t> a_data) { return a_data.size() == 1; });
			out.back().bare = true;
		};

		Hello hello;
		hello.contentHash = 0x1234;
		hello.name = "Lydia";
		hello.identity = 77;
		hello.plugins = ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
		add("hello", Encode(hello), D(DecodeHello));
		hello.proof.assign(CHALLENGE_PROOF_SIZE, 0xAB);
		add("hello with an answer", Encode(hello), D(DecodeHello));
		add("challenge", Encode(Challenge{ 50, Bytes(CHALLENGE_SALT_SIZE, 1), Bytes(CHALLENGE_NONCE_SIZE, 2) }), D(DecodeChallenge));
		add("welcome", Encode(Welcome{ 2, 0x1122334455667788ull, 1, { 10, 20 } }), D(DecodeWelcome));
		add("reject", Encode(Reject{ "no" }), D(DecodeReject));
		add("player joined", Encode(PlayerJoined{ 2, "Lydia" }), D(DecodePlayerJoined));
		add("name", EncodeName(PlayerJoined{ 2, "Lydia" }), D(DecodePlayerJoined));
		add("player left", Encode(PlayerLeft{ 2 }), D(DecodePlayerLeft));
		add("player state", Encode(State()), D(DecodePlayerState));
		add("remote state", Encode(RemoteState{ 2, State() }), D(DecodeRemoteState));
		add("heartbeat", Encode(Heartbeat{ 5 }, MT::kHeartbeat), D(DecodeHeartbeat));
		add("heartbeat ack", Encode(Heartbeat{ 5 }, MT::kHeartbeatAck), D(DecodeHeartbeat));
		add("player looks", Encode(PlayerLook()), D(DecodePlayerLooks));
		add("remote looks", Encode(RemoteLooks{ 2, PlayerLook() }), D(DecodeRemoteLooks));
		add("player face", Encode(Face()), D(DecodePlayerFace));
		add("remote face", Encode(RemoteFace{ 2, Face() }), D(DecodeRemoteFace));
		add("plugin table", Encode(PluginTable{ hello.plugins }), D(DecodePluginTable));
		add("player mods", Encode(PlayerMods{ 2, hello.plugins }), D(DecodePlayerMods));

		// The host's rules and commands, and who may come in.
		add("rules", Encode(Rules{ .friendlyFire = true, .duels = true, .downSeconds = 60, .groupUp = false, .difficulty = 3 }), D(DecodeRules));
		add("blow damage", Encode(BlowDamage{ 0, 20.0f, 10.0f }), D(DecodeBlowDamage));
		add("duel", Encode(DuelSay{ DuelWord::kAsk, 3 }), D(DecodeDuelSay));
		add("duel news", Encode(DuelNews{ DuelWhat::kBegan, 2, 3 }), D(DecodeDuelNews));
		add("houses", Encode(HouseClaim{ { 0x000165A3, 0x000165A7 }, HouseRule::kChosen, { 2, 3 }, { 0x000E0E51 }, { { 0x0001A332, 0x000165A3, HouseRule::kEveryone, false }, { 0x000F3922, 0, HouseRule::kOwner, true } } }), D(DecodeHouseClaim));
		add("house chests", Encode(HouseChestList{ 0x000165A3, { 0x0001A332, 0x0001A333 } }), D(DecodeHouseChestList));
		add("house rights", Encode(HouseRights{ HouseRule::kOwner, HouseRule::kChosen, { 2 }, { { 0x000165A3, "Ada" }, { 0x000165A7, "" } }, { 0x000E0E51, 0x000DF5A9 },
									 { { 0x0001A332, true, false, "Ada" }, { 0x000F3922, false, true, "" } }, { { 0x0001A333, HouseRights::Why::kTaken, "Ada" } } }),
			D(DecodeHouseRights));
		add("house default", Encode(HouseDefault{ HouseRule::kOwner }), D(DecodeHouseDefault));
		add("host command", Encode(HostCommand{ HostAction::kKick, 9, 0 }), D(DecodeHostCommand));
		add("removed", Encode(Removed{ true }), D(DecodeRemoved));
		add("host info", Encode(HostInfo{ HostResult::kDone, { { 1, 2, "Nazeem" } } }), D(DecodeHostInfo));
		add("join rule", Encode(JoinRule{ false }), D(DecodeJoinRule));
		bare("join wait", MT::kJoinWait);
		JoinRequests requests;
		requests.requests.push_back({ 1, "Lydia", "account", true, true, false });
		add("join requests", Encode(requests), D(DecodeJoinRequests));
		add("join answer", Encode(JoinAnswer{ 1, JoinVerdict::kLetIn }), D(DecodeJoinAnswer));

		// Doors, traps, mechanisms.
		const RefState door{ .refId = REF, .open = RefState::kYes, .locked = RefState::kNo, .lockLevel = 2, .playerId = 2, .cell = CELL };
		add("ref state", Encode(door, MT::kRefState), D(DecodeRefState));
		add("remote ref state", Encode(door, MT::kRemoteRefState), D(DecodeRefState));
		add("host refs", Encode(HostRefs{ { door } }), D(DecodeHostRefs));
		add("host world", Encode(HostWorld{ 0x1234 }), D(DecodeHostWorld));
		add("host forgot", Encode(HostForgot{ { REF, REF_B } }), D(DecodeHostForgot));
		add("ref refused", Encode(RefRefusal::Of(door, RefRefusal::kBusy, &door)), D(DecodeRefRefusal));
		const Activation use{ REF, 2, 7, { { ITEM, 1 } }, Activation::kUse };
		add("activate", Encode(use, MT::kActivate), D(DecodeActivation));
		add("remote activate", Encode(use, MT::kRemoteActivate), D(DecodeActivation));
		bare("ask ref states", MT::kAskRefStates);
		const UseEffects used{ 2, 7, REF, { { REF_B, UseEffect::kAnim, 100, "Open", CELL, false }, { REF, UseEffect::kDisable, 200, "", 0, true } } };
		add("use effects", Encode(used, MT::kUseEffects), D(DecodeUseEffects));
		add("remote use effects", Encode(used, MT::kRemoteUseEffects), D(DecodeUseEffects));
		add("piece changes", Encode(used, MT::kPieceChanges), D(DecodeUseEffects));
		const UseMarks marks{ { { REF_B, CELL, UseMark::kDisabled, "" }, { REF, CELL, UseMark::kUnknown, "Open" } } };
		add("host marks", Encode(marks, MT::kHostMarks), D(DecodeUseMarks));
		add("use marks", Encode(marks, MT::kUseMarks), D(DecodeUseMarks));
		add("piece marks", Encode(marks, MT::kPieceMarks), D(DecodeUseMarks));
		Puzzles puzzle{ 2, false, false, { { { REF, CELL, { { "Lever", "ready", { PuzzleValue::Of("solved", true), PuzzleValue::Of("count", std::int32_t{ 3 }) } } } },
			{ REF_B, CELL, { { "Pillar", "", { PuzzleValue::Of("turn", 1.5f) } } } } } } };
		add("puzzles", Encode(puzzle, MT::kPuzzles), D(DecodePuzzles));
		add("puzzle words", Encode(puzzle, MT::kPuzzleWords), D(DecodePuzzles));
		puzzle.moved = true;
		add("puzzles moved on", Encode(puzzle, MT::kPuzzles), D(DecodePuzzles));
		add("puzzle words moved on", Encode(puzzle, MT::kPuzzleWords), D(DecodePuzzles));
		const TrapBatch traps{ false, { { REF, BASE, TrapKind::kBearTrap, Trap::kFired, 2, CELL }, { REF_B, BASE, TrapKind::kPuzzleRing, Trap::kArmed, 2, 0 } } };
		add("traps", Encode(traps, MT::kTraps), D(DecodeTrapBatch));
		add("remote traps", Encode(traps, MT::kRemoteTraps), D(DecodeTrapBatch));
		add("host traps", Encode(traps, MT::kHostTraps), D(DecodeTrapBatch));
		bare("ask traps", MT::kAskTraps);
		const AltarBatch altars{ false, true, { { REF, REF_B, 2, { { BASE, 1, REF_B, 2, 3 } } }, { REF_B, 0, 0, {} } }, true, 5, 1ull << 40, 6, { { BASE, 2 } } };
		const AltarBatch changes{ false, false, { { .ref = REF, .via = REF_B, .things = { { BASE, 1, REF_B } }, .cell = CELL, .stamp = 1 }, { .ref = REF_B, .cell = CELL, .stamp = 2, .took = { { BASE, 1, 0, 2, 3 } } } } };
		add("altars", Encode(changes, MT::kAltars), D(DecodeAltarBatch));
		add("remote altars", Encode(altars, MT::kRemoteAltars), D(DecodeAltarBatch));
		add("things each world has", Encode(AltarBatch{ .altars = { { .ref = REF, .things = { { BASE, 1 } }, .cell = CELL, .each = true }, { .ref = REF_B, .cell = CELL, .each = true } } }, MT::kAltars), D(DecodeAltarBatch));
		add("remote things each world has", Encode(AltarBatch{ .altars = { { .ref = REF, .playerId = 2, .things = { { BASE, 1, 0, 2, 0 } }, .each = true, .turn = 3 }, { .ref = REF_B, .playerId = 2, .each = true, .turn = 4 } } }, MT::kRemoteAltars), D(DecodeAltarBatch));
		add("ask altars", Encode(AltarAsk{ 3, { { 1ull << 40, 7 } } }), D(DecodeAltarAsk));
		add("triggers done", Encode(TriggersDone{ { REF, REF_B } }), D(DecodeTriggersDone));
		add("host triggers", Encode(TriggersDone{ { REF, REF_B } }, MT::kHostTriggers), D(DecodeTriggersDone));
		bare("ask triggers", MT::kAskTriggers);

		// Quests, and what is said.
		const QuestBatch quests{ 2, { { QUEST, QuestEntry::kStage, 10, 0, 0 }, { QUEST, QuestEntry::kObjective, 10, 1, 10 } } };
		add("quests", Encode(quests, MT::kQuests), D(DecodeQuestBatch));
		add("quest world", Encode(quests, MT::kQuestWorld), D(DecodeQuestBatch));
		add("remote quests", Encode(quests, MT::kRemoteQuests), D(DecodeQuestBatch));
		add("quest answer", Encode(quests, MT::kQuestAnswer), D(DecodeQuestBatch));
		bare("ask quests", MT::kAskQuests);
		add("quest reset", Encode(QuestReset{}, false), [](std::span<const std::uint8_t> a_data) { return DecodeQuestReset(a_data, false).has_value(); });
		add("quest reset from the server", Encode(QuestReset{ 1 }, true), [](std::span<const std::uint8_t> a_data) { return DecodeQuestReset(a_data, true).has_value(); });
		bare("quest reset seen", MT::kQuestResetSeen);
		add("quest plan", Encode(QuestPlan{ { { QUEST, 0x1234 } } }), D(DecodeQuestPlan));
		add("side rows", Encode(SideRows{ true, { { 0, SideMark::kCommitA, 200, QUEST } } }), D(DecodeSideRows));
		add("own sides", Encode(OwnSides{ 1, true, { { 0, kSideA } } }), D(DecodeOwnSides));
		add("sides", Encode(Sides{ 1, { { 0, kSideA, false, 2 } } }), D(DecodeSides));
		add("side ask", Encode(SideAsk{ 2, 0, false }), D(DecodeSideAsk));
		add("quest rules", Encode(QuestRuleSet{ true, { { QUEST, 10, 20, 1, 10, false } } }), D(DecodeQuestRules));
		const QuestRun run{ 2, QUEST, 1, QuestRun::kFresh | QuestRun::kFilled, { { 1, REF, AliasFill::kRef }, { 2, 0, AliasFill::kEmpty } } };
		add("quest run", Encode(run, MT::kQuestRun), D(DecodeQuestRun));
		add("remote quest run", Encode(run, MT::kRemoteQuestRun), D(DecodeQuestRun));
		add("friend run", Encode(run, MT::kFriendRun), D(DecodeQuestRun));
		add("friend run answer", Encode(FriendRunAnswer{ 2, QUEST, 1, FriendRunAnswer::kTaken }), D(DecodeFriendRunAnswer));
		add("quest reward", Encode(QuestReward{ 2, QUEST, ITEM, 100 }, MT::kQuestReward), D(DecodeQuestReward));
		add("remote quest reward", Encode(QuestReward{ 2, QUEST, ITEM, 100 }, MT::kRemoteQuestReward), D(DecodeQuestReward));
		const QuestGifts gifts{ 2, false, { { QUEST, 10, ITEM, 1, REF, REF_B, QuestGift::kItself } } };
		add("quest gifts", Encode(gifts, MT::kQuestGifts), D(DecodeQuestGifts));
		add("remote quest gifts", Encode(gifts, MT::kRemoteQuestGifts), D(DecodeQuestGifts));
		add("chat", Encode(ChatSay{ 1, "Sk\xC3\xA5l, e\xCC\x81 \xF0\x9F\x90\x89" }), D(DecodeChatSay));
		add("remote chat", Encode(ChatLine{ 2, "$Continue" }), D(DecodeChatLine));
		add("chat refused", Encode(ChatRefusal{ 1, ChatRefusal::kNotAllowed }), D(DecodeChatRefusal));
		const Line line{ 2, Line::kSay, Line::kRef, REF, BASE, 1, 1, "Guard", "Halt.", "sound\\one.fuz" };
		add("line", Encode(line, MT::kLine), D(DecodeLine));
		add("remote line", Encode(line, MT::kRemoteLine), D(DecodeLine));
		add("talk", Encode(Talk{ REF, true }), D(DecodeTalk));
		add("talk answer", Encode(TalkAnswer{ REF, 2 }), D(DecodeTalkAnswer));

		// The clock and the weather.
		const ClockState clock{ 1, 13.5f, 20.5f, 20.0f, WORLD, BASE };
		add("clock", Encode(clock, MT::kClock), D(DecodeClockState));
		add("remote clock", Encode(clock, MT::kRemoteClock), D(DecodeClockState));
		add("weather ask", Encode(WeatherAsk{ 2, WORLD, BASE, true, false }, MT::kWeatherAsk), D(DecodeWeatherAsk));
		add("remote weather ask", Encode(WeatherAsk{ 2, WORLD, BASE, true, false }, MT::kRemoteWeatherAsk), D(DecodeWeatherAsk));

		// Containers, dropped items, things picked up.
		const LootBatch loot{ 1, { Move(LootEntry::kTake, 2, 1), Move(LootEntry::kPut, 1, 2), Move(LootEntry::kEmptied, 0, 3) } };
		add("loot", Encode(loot, MT::kLoot), D(DecodeLootBatch));
		add("remote loot", Encode(loot, MT::kRemoteLoot), D(DecodeLootBatch));
		add("loot answer", Encode(loot, MT::kLootAnswer), D(DecodeLootBatch));
		add("ask loot", Encode(LootAsk{ 1, 0, 1 }), D(DecodeLootAsk));
		add("loot caught up", Encode(LootCaughtUp{ 1, 0x1234, 1, 4 }), D(DecodeLootCaughtUp));
		add("report drop", Encode(Drop(), MT::kReportDrop), D(DecodeDroppedItem));
		add("drop placed", Encode(Drop(1), MT::kDropPlaced), D(DecodeDroppedItem));
		add("drop yours", Encode(Drop(1), MT::kDropYours), D(DecodeDroppedItem));
		add("claim drop", Encode(ClaimDrop{ 1, DropClaim::kTake, 5 }), D(DecodeClaimDrop));
		add("drop gone", Encode(DropGone{ 1, 2, 5 }), D(DecodeDropGone));
		add("drop record", Encode(DropRecord{ 1, { 7, 8 }, { 1, 2 } }), D(DecodeDropRecord));
		add("drop list", Encode(DropList{ true, { Drop(1), Drop(2) } }), D(DecodeDropList));
		add("drops lent", Encode(DropList{ true, { Drop(1) } }, MT::kDropsLent), D(DecodeDropList));
		add("drop book", Encode(DropBook{ 9 }), D(DecodeDropBook));
		add("drops saved", Encode(DropsSaved{ { 1, 2 } }), D(DecodeDropsSaved));
		const PickupBatch pickups{ false, { { REF, BASE, Pickup::kTaken, 2, 1.0f }, { REF_B, BASE, Pickup::kHarvested, 2, Pickup::AGE_UNKNOWN } } };
		add("pickups", Encode(pickups, MT::kPickups), D(DecodePickupBatch));
		add("remote pickups", Encode(pickups, MT::kRemotePickups), D(DecodePickupBatch));
		bare("ask pickups", MT::kAskPickups);

		// NPCs.
		add("npc claims", Encode(NpcClaims{ { { NPC, ClaimWhy::kHave }, { SPAWN, ClaimWhy::kFight } } }), D(DecodeNpcClaims));
		add("npc owners", Encode(NpcOwners{ true, { { NPC, 2 } }, { SPAWN } }), D(DecodeNpcOwners));
		add("npc states", Encode(NpcStates{ 2, { { NPC, BASE, State(), { 10, -10, 100, false } } } }), D(DecodeNpcStates));
		add("npc actions", Encode(NpcActions{ 2, { { NPC, 100, "staggerStart", Stagger{ 100, 64 } }, { SPAWN, 101, "attackStart", {} } } }), D(DecodeNpcActions));
		add("npc gear", Encode(NpcGear{ 2, NPC, { { ITEM, 4 } }, ITEM, 0, BASE, 0, kLeftUnnamed, 8 }), D(DecodeNpcGear));
		add("npc hits", Encode(NpcHits{ 2, { { NPC, 1, 0.25f, kHitPower, 30.0f } } }), D(DecodeNpcHits));
		add("npc hit answers", Encode(NpcHitAnswers{ { { NPC, 2, 1, HitVerdict::kApplied, 0.75f, 0.25f, 0 } } }), D(DecodeNpcHitAnswers));
		add("npc healths", Encode(NpcHealths{ 2, { { NPC, 0.75f } } }), D(DecodeNpcHealths));
		add("npc deaths", Encode(NpcDeaths{ 2, false, { { NPC, 2, 0 } } }), D(DecodeNpcDeaths));
		add("npc reactions", Encode(NpcReactions{ 2, { { NPC, "staggerStart", Stagger{ 100, 64 } } } }), D(DecodeNpcReactions));
		add("sneak self", Encode(SneakSelf{ 0, 60.0f, 0.5f, 30.0f, 40.0f, 1.0f, 0.0f, 1.0f, SneakSelf::kUnseen | SneakSelf::kMoving | SneakSelf::kRunning }), D(DecodeSneakSelf));
		add("sneak seen", Encode(SneakSeen{ 2, { { NPC, 40 } } }), D(DecodeSneakSeen));
		add("npc effects", Encode(NpcEffects{ 2, { { NPC, MAGIC_ITEM, 0, ITEM, 10.0f, 1.0f, 1, kEffectArea } } }), D(DecodeNpcEffects));
		add("made effects", Encode(MadeEffects{ 2, { { NPC, EFFECT, ITEM, 10.0f, 1.0f, 5, 0, 1, 1, 1, 0 } } }), D(DecodeMadeEffects));
		NpcMade made;
		made.key = SPAWN;
		made.source.made = BASE;
		made.source.pick = BASE;
		made.source.body = BODY_PERSON;
		made.source.worldspace = WORLD;
		made.source.x = 1000.0f;
		add("npc mades", Encode(NpcMades{ 2, false, { made } }), D(DecodeNpcMades));
		add("npc made answers", Encode(NpcMadeAnswers{ { { SPAWN, MadeVerdict::kTwin, { 0xFF000901, 3 } }, { { 0xFF000802, 2 }, MadeVerdict::kShared, {} } } }), D(DecodeNpcMadeAnswers));
		add("npc race", Encode(NpcRace{ 2, NPC, RACE }), D(DecodeNpcRace));
		add("npc up", Encode(NpcUp{ 2, NPC, UpWhat::kUp, 0.5f, UpEnd::kFell }), D(DecodeNpcUp));
		add("npc changed", Encode(NpcChanged{ 2, NPC, true }), D(DecodeNpcChanged));
		add("scene", Encode(Scene{ 2, REF, QUEST, SceneWhat::kPlays, 1, 3, { NPC, SPAWN } }), D(DecodeScene));
		add("npc guard", Encode(NpcGuard{ 2, NPC, Guard::kInvulnerable, false }), D(DecodeNpcGuard));
		add("npc minds", Encode(NpcMinds{ 2, true, { { NPC, { { MAGIC_ITEM, 0, EFFECT, 10.0f, 0, 1, 1, 1, 60.0f, 30.0f, 2 } }, false, false } } }), D(DecodeNpcMinds));
		add("allies", Encode(Allies{ 2, { NPC, SPAWN } }), D(DecodeAllies));
		add("horses", Encode(Horses{ { REF, 0xFF001234 }, true }), D(DecodeHorses));
		add("horse ask", Encode(HorseAsk{ 1, REF }), D(DecodeHorseAsk));
		add("horse given back", Encode(HorseAsk{}), D(DecodeHorseAsk));
		add("horse answer", Encode(HorseAnswer{ 1, REF, HorseWord::kTaken }), D(DecodeHorseAnswer));
		add("horse owners", Encode(HorseOwners{ { { 1, REF, 2 }, { 2, 0xFF001234, 0 } } }), D(DecodeHorseOwners));
		add("followers", Encode(Followers{ { REF } }), D(DecodeFollowers));
		add("follower owners", Encode(FollowerOwners{ { { REF, 2 } } }), D(DecodeFollowerOwners));
		add("my level", Encode(MyLevel{ 12, true }), D(DecodeMyLevel));
		add("session level", Encode(SessionLevelIs{ 12, NpcLevelRule::kHighest }), D(DecodeSessionLevel));
		add("zone levels", Encode(ZoneLevels{ false, { { BASE, 12 } } }), D(DecodeZoneLevels));
		const Rolls rolls{ { { REF, BASE, ITEM, 1, kRollOurWay } } };
		add("rolls", Encode(rolls, MT::kRolls), D(DecodeRolls));
		add("session rolls", Encode(rolls, MT::kSessionRolls), D(DecodeRolls));
		add("dragon attacks", Encode(DragonAttacks{ { { 2, QUEST, SPAWN, WORLD, 1000.0f, -2000.0f, false } } }), D(DecodeDragonAttacks));
		add("dragon stand down", Encode(DragonStandDown{ 2, QUEST, SPAWN }), D(DecodeDragonStandDown));
		add("dragon wait", Encode(DragonWait{ 2, 3.0f }), D(DecodeDragonWait));
		add("dragons up", Encode(DragonsUp{ 2, { { SPAWN, true, true, false } } }), D(DecodeDragonsUp));

		// What players do, and what is seen of it.
		const std::vector<PlayerAction> acted{ { 100, "attackStart", {} }, { 150, "staggerStart", Stagger{ 100, 64 } } };
		add("player actions", Encode(PlayerActions{ acted }), D(DecodePlayerActions));
		add("remote actions", Encode(RemoteActions{ 2, acted }), D(DecodeRemoteActions));
		add("rides", Encode(Rides{ 2, false, { { 2, {}, NPC, true } } }), D(DecodeRides));
		Shot shot;
		shot.player = 2;
		shot.sentMs = 100;
		shot.projectile = BASE;
		shot.weapon = ITEM;
		shot.ammo = BASE;
		shot.kind = ShotKind::kArrow;
		add("shots", Encode(Shots{ 2, { shot } }), D(DecodeShots));
		add("sits", Encode(Sits{ 2, false, { { 2, {}, REF, BASE, 1000.0f, -2000.0f, 100.0f, 1, SitKind::kSit, true } } }), D(DecodeSits));
		add("pairs", Encode(Pairs{ 2, { { { 2, {} }, { 0, NPC }, 100, BASE, "pa_KillMove", kPairKill, 1000.0f, -2000.0f, 100.0f, 1.0f } } }), D(DecodePairs));
		add("knocks", Encode(Knocks{ 2, { { { 0, NPC }, 100, KnockPhase::kDown, KnockKind::kPush, 1000.0f, -2000.0f, 100.0f, 10.0f, 0.0f, 200.0f } } }), D(DecodeKnocks));
		add("looks", Encode(Looks{ 2, { { 0, NPC, EFFECT, 2.0f, 0 } } }), D(DecodeLooks));
		add("hover", Encode(Hover{ 2, {}, true }), D(DecodeHover));
		add("slow time", Encode(SlowTime{ 2, MAGIC_ITEM, 0, 0.5f, 1.0f }), D(DecodeSlowTime));
		add("player hits", Encode(PlayerHits{ 2, 3, 1, { { 1, NPC, MAGIC_ITEM, 0, ITEM, 10.0f, 1.0f, 1, 0 } } }), D(DecodePlayerHits));
		add("heals restored", Encode(HealsRestored{ 3, 2, 1, { { 1, 0.5f } } }), D(DecodeHealsRestored));
		add("skill share", Encode(SkillShare{ 2, 10.0f }), D(DecodeSkillShare));
		add("downed", Encode(Downed{ 2, 1, 45, 100 }), D(DecodeDowned));
		add("help up", Encode(HelpUp{ 3 }), D(DecodeHelpUp));
		add("crime news", Encode(CrimeNews{ 2, CrimeNews::kBounty, BASE, 40 }, MT::kCrimeNews), D(DecodeCrimeNews));
		add("remote crime news", Encode(CrimeNews{ 2, CrimeNews::kBounty, BASE, 40 }, MT::kRemoteCrimeNews), D(DecodeCrimeNews));
		add("player status", Encode(Status()), D(DecodePlayerStatus));
		add("remote status", Encode(RemoteStatus{ 2, Status() }), D(DecodeRemoteStatus));
		add("map markers", Encode(MapMarkers{ 2, { { REF, kMarkerAllFlags } } }), D(DecodeMapMarkers));
		add("trip", Encode(Trip{ 2, REF, 0, WORLD, 1000.0f, -2000.0f, 100.0f }), D(DecodeTrip));
		add("group down", Encode(GroupDown{ .kind = GroupDown::kOffer, .cell = 0x000A0359, .lies = { 1.0f, 2.0f, 3.0f }, .spot = true, .shut = true, .at = { 4.0f, 5.0f, 6.0f }, .heading = 1.0f }), D(DecodeGroupDown));
		add("bring", Encode(Bring{ Bring::kAsk, 2, 0, 0, 0, WORLD, 1000.0f, -2000.0f, 100.0f, 1.0f }), D(DecodeBring));
		add("ping", Encode(Ping{ 2, PingKind::kThing, REF, 0, WORLD, 1000.0f, -2000.0f, 100.0f }), D(DecodePing));
		add("ping word", Encode(PingWord{ 2, 1 }), D(DecodePingWord));
		add("ping answer", Encode(PingWord{ 2, PingWord::kOnMyWay, 3 }), D(DecodePingWord));
		add("waypoint", Encode(Waypoint{ 2, WORLD, 1000.0f, -2000.0f, 100.0f }), D(DecodeWaypoint));
		for (const auto& [kind, bytes] : ModLookRuns()) {
			add("mod look " + std::to_string(static_cast<int>(kind)), Encode(ModLookPart{ 2, kind, 0, 1, bytes }), D(DecodeModLookPart));
		}

		// Loose objects and bodies.
		const Quat still{};
		add("object holds", Encode(ObjectHolds{ 2, { { { ObjectKind::kRef, REF }, 10.0f, 50.0f, 60.0f, still } } }), D(DecodeObjectHolds));
		ObjectRest rest;
		rest.key = { ObjectKind::kRef, REF };
		rest.worldspace = WORLD;
		rest.x = 1000.0f;
		rest.parts = { { 1, 1000.0f, 0.0f, 0.0f, still }, { 2, 1010.0f, 0.0f, 0.0f, still } };
		add("object rests", Encode(ObjectRests{ 2, false, { rest } }), D(DecodeObjectRests));
		add("ask object rests", EncodeAskObjectRests(), DecodeAskObjectRests);
		Body body;
		body.key = NPC;
		body.worldspace = WORLD;
		body.x = 1000.0f;
		body.bones = { { 1, 1000.0f, 0.0f, 0.0f, still }, { 2, 1010.0f, 5.0f, 0.0f, still } };
		add("bodies", Encode(Bodies{ 2, false, { body } }), D(DecodeBodies));

		// The waiting room, a game apart, and sleeping together.
		add("room word", Encode(RoomWord{ true, true }), D(DecodeRoomWord));
		add("room", Encode(Room{ true, false, 1, { { 1, true, true, "Host" }, { 2, false, false, "Lydia" } } }), D(DecodeRoom));
		add("room start", Encode(RoomStart{ 1 }), D(DecodeRoomStart));
		add("apart", Encode(Apart{ 2, true, 1 }), D(DecodeApart));
		add("opening part", Encode(OpeningPart{ 2, OpeningPart::kRiding, Encode(PlayerState{ .sequence = 1, .worldspace = WORLD, .x = 1000.0f }) }), D(DecodeOpeningPart));
		add("rest ask", Encode(RestAsk{ 8 }), D(DecodeRestAsk));
		add("rest answer", Encode(RestAnswer{ 1, RestWord::kYesRest }), D(DecodeRestAnswer));
		add("rest self", Encode(RestSelf{ RestBlock::kMenu }), D(DecodeRestSelf));
		add("rest do", Encode(RestDo{ 1, RestDo::kDone, 8.0f }), D(DecodeRestDo));
		RestState rests;
		rests.ask = 1;
		rests.asker = 2;
		rests.hours = 8;
		rests.players = { { 3, RestWord::kYes, RestBlock::kFree } };
		add("rest state", Encode(rests), D(DecodeRestState));
		return out;
	}

	// Whether a game reads a_packet, which the server sent it: by the decoder it has for that type.
	inline bool ReadsFromServer(const std::vector<Sample>& a_samples, std::span<const std::uint8_t> a_packet)
	{
		if (PeekType(a_packet) == MT::kQuestReset) {
			return DecodeQuestReset(a_packet, true).has_value();
		}
		return std::ranges::any_of(a_samples, [&](const Sample& a_sample) { return !a_packet.empty() && a_sample.packet[0] == a_packet[0] && a_sample.decode(a_packet); });
	}
}
