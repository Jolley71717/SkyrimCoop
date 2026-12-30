// The shared story, handler by handler (common/server/Quests.cpp, Scenes.cpp), without a server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Protocol::QuestEntry;
	using Protocol::Scene;
	using Protocol::SceneWhat;
	using ProtocolSamples::NPC;
	using ProtocolSamples::QUEST;

	constexpr std::uint32_t SCENE = 0x00012400;

	std::vector<std::uint8_t> Stage(std::uint16_t a_stage) { return Protocol::Encode(Protocol::QuestBatch{ .entries = { { .questId = QUEST, .index = a_stage } } }); }
	std::vector<std::uint8_t> Plays(std::uint16_t a_phase) { return Protocol::Encode(Scene{ .scene = SCENE, .quest = QUEST, .phase = a_phase, .cast = { NPC } }); }
}

TEST("server quests: a stage new to the session goes to everybody with who did it, and the same again is answered to its reporter alone")
{
	WorldFixture f;
	const auto   news = f.Hear(2, &World::onQuests, Stage(10));
	REQUIRE(f.To(news) == (Peers{ 1, 2, 3 }));
	CHECK(Protocol::PeekType(news[0].packet) == MT::kRemoteQuests);
	const auto heard = Protocol::DecodeQuestBatch(news[0].packet);
	REQUIRE(heard && heard->entries.size() == 1);
	CHECK(heard->playerId == 2u);
	CHECK(heard->entries[0].index == 10u);
	const auto again = f.Hear(3, &World::onQuests, Stage(10));
	REQUIRE(f.To(again) == Peers{ 3 });
	CHECK(Protocol::PeekType(again[0].packet) == MT::kQuestAnswer);
	const auto answer = Protocol::DecodeQuestBatch(again[0].packet);
	REQUIRE(answer && answer->entries.size() == 1);
	CHECK(answer->entries[0].value == QuestEntry::kSame);
}

TEST("server quests: after the host's reset a friend's word counts only once their game has heard of it")
{
	WorldFixture f;
	CHECK(f.Hear(2, &World::onQuestReset, Protocol::Encode(Protocol::QuestReset{}, false)).empty());
	const auto reset = f.Hear(1, &World::onQuestReset, Protocol::Encode(Protocol::QuestReset{}, false));
	CHECK(f.To(reset) == (Peers{ 2, 3, 1 }));  // the host last: whatever was passed on before it is of its old world
	CHECK(f.Hear(2, &World::onQuests, Stage(10)).empty());
	CHECK(f.world.quests.Entries() == 0u);
	const std::vector seen{ static_cast<std::uint8_t>(MT::kQuestResetSeen) };
	CHECK(f.Hear(2, &World::onQuestResetSeen, seen).empty());
	CHECK(!f.Hear(2, &World::onQuests, Stage(10)).empty());
	CHECK(f.world.quests.Entries() == 1u);
}

TEST("server quests: the first to play a scene runs its cast, said before anybody hears who leads; the next one follows")
{
	WorldFixture f;
	const auto   first = f.Hear(2, &World::onScene, Plays(1));
	REQUIRE(f.To(first) == (Peers{ 1, 2, 3, 1, 3, 2 }));
	const auto owners = Protocol::DecodeNpcOwners(first[0].packet);
	REQUIRE(owners && owners->owners.size() == 1);
	CHECK(owners->owners[0].key == NPC);
	CHECK(owners->owners[0].owner == 2u);
	const auto heard = Protocol::DecodeScene(first[3].packet);
	REQUIRE(heard);
	CHECK(heard->what == SceneWhat::kFollows);
	CHECK(heard->player == 2u);
	const auto leads = Protocol::DecodeScene(first[5].packet);
	REQUIRE(leads);
	CHECK(leads->what == SceneWhat::kLeads);
	CHECK(leads->cast == std::vector{ NPC });

	const auto second = f.Hear(3, &World::onScene, Plays(0));
	REQUIRE(f.To(second) == Peers{ 3 });
	const auto follows = Protocol::DecodeScene(second[0].packet);
	REQUIRE(follows);
	CHECK(follows->what == SceneWhat::kFollows);
	CHECK(follows->player == 2u);
	CHECK(follows->phase == 1u);
}
