// A server that is sent every message there is, whole and broken: by a player, by the host's own game, by a stranger who never
// said hello, and by one whose broken hello was let in. The others must notice nothing, and every packet the server sends must
// be one a game reads.
//
// That a message was sent does not say its handler ever saw it: whoever sends it may not be let in, or is apart from the
// world, or is not the host. So this file has a server of its own, common/Server.cpp built once more with every decoder it
// calls counted, by who may call it: a type whose handler never looked at a message fails the test.

#define Server CountedServer
#define Fixture CountedFixture
#include "ServerFixture.h"

#include "Hostile.h"
#include "MessageReaders.h"
#include "SourceTree.h"

// What common/Server.cpp includes, before the names below change.
#include "BanList.h"
#include "DropStore.h"
#include "DuelBook.h"
#include "EnetTransport.h"
#include "FormIds.h"
#include "GuessPace.h"
#include "JoinBook.h"
#include "JoinProof.h"
#include "KeyMaker.h"
#include "LootLog.h"
#include "MapBook.h"
#include "Name.h"
#include "MadeBook.h"
#include "FollowerBook.h"
#include "DragonBook.h"
#include "MindBook.h"
#include "ModLooks.h"
#include "NpcBook.h"
#include "NpcFates.h"
#include "PickupBook.h"
#include "GiftBook.h"
#include "PrintBook.h"
#include "TrapBook.h"
#include "TriggerBook.h"
#include "UseMarkBook.h"
#include "QuestBook.h"
#include "ApartRules.h"
#include "BodyBook.h"
#include "ChatText.h"
#include "ObjectBook.h"
#include "QuestRuns.h"
#include "Redact.h"
#include "RefBook.h"
#include "RestBook.h"
#include "RideBook.h"
#include "RollBook.h"
#include "SessionLevel.h"
#include "RoomBook.h"
#include "SitBook.h"
#include "TalkBook.h"
#include "Text.h"
#include "TokenBucket.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace
{
	// How often a decoder was called for a message of each type, by the servers of this file.
	std::array<std::atomic<std::uint32_t>, 256> g_looked{};
}

// Protocol, with the decoders the server calls counted. One missing here leaves its type at nothing, and the test says so.
namespace CountedProtocol
{
	using namespace ::Protocol;

#define COUNTED(a_decoder)                                                          \
	template <class... Args>                                                        \
	auto a_decoder(std::span<const std::uint8_t> a_data, Args... a_args)            \
	{                                                                               \
		if (!a_data.empty()) {                                                      \
			++g_looked[a_data[0]];                                                  \
		}                                                                           \
		return ::Protocol::a_decoder(a_data, a_args...);                            \
	}
	COUNTED(DecodeActivation)
	COUNTED(DecodeAllies)
	COUNTED(DecodeApart)
	COUNTED(DecodeAskObjectRests)
	COUNTED(DecodeBlowDamage)
	COUNTED(DecodeBodies)
	COUNTED(DecodeBring)
	COUNTED(DecodeChatSay)
	COUNTED(DecodeClaimDrop)
	COUNTED(DecodeClockState)
	COUNTED(DecodeCrimeNews)
	COUNTED(DecodeDowned)
	COUNTED(DecodeDragonAttacks)
	COUNTED(DecodeDragonWait)
	COUNTED(DecodeDragonsUp)
	COUNTED(DecodeDropRecord)
	COUNTED(DecodeDroppedItem)
	COUNTED(DecodeDropsSaved)
	COUNTED(DecodeDuelSay)
	COUNTED(DecodeFollowers)
	COUNTED(DecodeFriendRunAnswer)
	COUNTED(DecodeHealsRestored)
	COUNTED(DecodeHeartbeat)
	COUNTED(DecodeHello)
	COUNTED(DecodeHelpUp)
	COUNTED(DecodeHostCommand)
	COUNTED(DecodeHostForgot)
	COUNTED(DecodeHostRefs)
	COUNTED(DecodeHostWorld)
	COUNTED(DecodeHover)
	COUNTED(DecodeJoinAnswer)
	COUNTED(DecodeJoinRule)
	COUNTED(DecodeKnocks)
	COUNTED(DecodeLine)
	COUNTED(DecodeLooks)
	COUNTED(DecodeLootAsk)
	COUNTED(DecodeLootBatch)
	COUNTED(DecodeMadeEffects)
	COUNTED(DecodeMapMarkers)
	COUNTED(DecodeModLookPart)
	COUNTED(DecodeMyLevel)
	COUNTED(DecodeNpcActions)
	COUNTED(DecodeNpcChanged)
	COUNTED(DecodeNpcClaims)
	COUNTED(DecodeNpcDeaths)
	COUNTED(DecodeNpcEffects)
	COUNTED(DecodeNpcGear)
	COUNTED(DecodeNpcHealths)
	COUNTED(DecodeNpcHitAnswers)
	COUNTED(DecodeNpcHits)
	COUNTED(DecodeNpcMades)
	COUNTED(DecodeNpcMinds)
	COUNTED(DecodeNpcRace)
	COUNTED(DecodeNpcReactions)
	COUNTED(DecodeNpcStates)
	COUNTED(DecodeObjectHolds)
	COUNTED(DecodeObjectRests)
	COUNTED(DecodePairs)
	COUNTED(DecodePickupBatch)
	COUNTED(DecodePing)
	COUNTED(DecodePlayerActions)
	COUNTED(DecodePlayerFace)
	COUNTED(DecodePlayerHits)
	COUNTED(DecodePlayerJoined)
	COUNTED(DecodePlayerLooks)
	COUNTED(DecodePlayerState)
	COUNTED(DecodePlayerStatus)
	COUNTED(DecodeQuestBatch)
	COUNTED(DecodeQuestGifts)
	COUNTED(DecodeQuestPlan)
	COUNTED(DecodeQuestReset)
	COUNTED(DecodeQuestReward)
	COUNTED(DecodeQuestRules)
	COUNTED(DecodeQuestRun)
	COUNTED(DecodeRefState)
	COUNTED(DecodeRestAnswer)
	COUNTED(DecodeRestAsk)
	COUNTED(DecodeRestDo)
	COUNTED(DecodeRestSelf)
	COUNTED(DecodeRides)
	COUNTED(DecodeRolls)
	COUNTED(DecodeRoomStart)
	COUNTED(DecodeRoomWord)
	COUNTED(DecodeRules)
	COUNTED(DecodeShots)
	COUNTED(DecodeSits)
	COUNTED(DecodeSkillShare)
	COUNTED(DecodeSlowTime)
	COUNTED(DecodeTalk)
	COUNTED(DecodeTrapBatch)
	COUNTED(DecodeTriggersDone)
	COUNTED(DecodeTrip)
	COUNTED(DecodeUseEffects)
	COUNTED(DecodeUseMarks)
	COUNTED(DecodeWaypoint)
	COUNTED(DecodeWeatherAsk)
	COUNTED(DecodeZoneLevels)
#undef COUNTED
}

#define Protocol CountedProtocol
#include "../common/Server.cpp"
#undef Protocol

namespace
{
	using Hostile::Bytes;

	constexpr std::uint64_t HOST = 0x1122334455667788ull;
	constexpr PeerId        HOSTS = 1, FRIEND = 2, PLAYER = 3, LATER = 5, STRANGER = 9;

	// The types a server hears from the host's game alone: it looks at no other's.
	const std::set<MT> HOST_ONLY{ MT::kHostWorld, MT::kHostForgot, MT::kHostRefs, MT::kHostTraps, MT::kHostTriggers, MT::kHostMarks,
		MT::kRules, MT::kHostCommand, MT::kJoinRule, MT::kJoinAnswer };

	// The types that are nothing but their type, which no decoder reads: the last test here looks at what each brings.
	const std::set<MT> BARE{ MT::kAskRefStates, MT::kAskQuests, MT::kAskPickups, MT::kAskTraps, MT::kAskTriggers, MT::kQuestResetSeen };

	// The server's own word, never taken from a game: its handler does nothing.
	const std::set<MT> TAKEN_FOR_NOTHING{ MT::kNpcMadeAnswers };

	// The types the server has a handler for, read where it is written (common/Server.cpp, onPacket), by name.
	std::map<std::string, MT> Handled()
	{
		const auto root = SourceTree::Root();
		REQUIRE(root);
		const auto                 protocol = SourceTree::WithoutComments(SourceTree::Read(*root / "common" / "Protocol.h"));
		const auto                 server = SourceTree::WithoutComments(SourceTree::Read(*root / "common" / "Server.cpp"));
		const auto                 from = server.find("const auto onPacket");
		const auto                 to = server.find("\n\t\tdefault:", from);
		const auto                 types = protocol.find("enum class MessageType");
		std::map<std::string, MT> out;
		REQUIRE(from != std::string::npos && to != std::string::npos && types != std::string::npos);
		constexpr std::string_view LABEL = "\n\t\tcase MT::";
		for (auto at = server.find(LABEL, from); at < to; at = server.find(LABEL, at + 1)) {
			const auto begin = at + LABEL.size();
			const auto name = server.substr(begin, server.find(':', begin) - begin);
			const auto value = protocol.find("\t" + name + " = ", types);
			REQUIRE(value != std::string::npos);
			out[name] = static_cast<MT>(std::atoi(protocol.c_str() + value + name.size() + 4));
		}
		return out;
	}

	void Forget() { std::ranges::for_each(g_looked, [](auto& a_count) { a_count = 0; }); }
	std::uint32_t Looked(MT a_type) { return g_looked[static_cast<std::uint8_t>(a_type)]; }

	Protocol::Hello HelloOf(std::string a_name, std::uint64_t a_identity)
	{
		auto msg = Fixture::MakeHello(std::move(a_name), a_identity);
		msg.plugins = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
		return msg;
	}

	Server::Options WithHost()
	{
		Server::Options options;
		options.hostIdentity = HOST;
		options.maxPlayers = 100;
		return options;
	}

	void Open(Fixture& a_f)
	{
		a_f.fake->SetLocal(HOSTS);
		REQUIRE(a_f.Join(HOSTS, HelloOf("Host", HOST)));
		REQUIRE(a_f.Join(FRIEND, HelloOf("Friend", FRIEND)));
	}

	// Every sample from one peer: whole, a byte short, which no decoder reads, and broken in two ways, which some still do (a
	// short message is often still one after it). Four of each: the resting ones share a budget of 16. One who went apart from
	// the world by it comes back at once, or none of what follows would be heard.
	void SayAll(Fixture& a_f, PeerId a_peer)
	{
		std::uint32_t turn = 100;
		for (const auto& sample : Hostile::Samples()) {
			auto random = Hostile::RandomFor(sample.name);
			a_f.fake->Deliver(a_peer, sample.packet);
			a_f.fake->Deliver(a_peer, Bytes(sample.packet.begin(), sample.packet.end() - 1));
			for (int times = 0; times < 2; ++times) {
				a_f.fake->Deliver(a_peer, Hostile::Broken(sample.packet, random));
			}
			a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Apart{ 0, false, ++turn }));
		}
		REQUIRE(a_f.fake->Settle());
	}

	// Every type the server has a handler for was looked at there, but those of the host when a player sent them.
	void CheckLooked(bool a_host, const char* a_who)
	{
		const auto handled = Handled();
		CHECK(handled.size() > 80);
		for (const auto& [name, type] : handled) {
			if (BARE.contains(type) || TAKEN_FOR_NOTHING.contains(type)) {
				continue;
			}
			const bool looked = Looked(type) != 0;
			if (looked != (a_host || !HOST_ONLY.contains(type))) {
				Test::Fail(__FILE__, __LINE__, std::format("{} from {}: {}", name, a_who, looked ? "looked at, and only the host may say it" : "its handler never looked at one"));
			}
		}
	}

	// Everything the server sent so far is what a game reads.
	std::size_t CheckReads(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		std::size_t heard = 0;
		for (const PeerId peer : a_peers) {
			for (const auto& packet : a_f.fake->Take(peer)) {
				++heard;
				if (!ProtocolSamples::ReadsFromServer(Hostile::Samples(), packet)) {
					Test::Fail(__FILE__, __LINE__, std::format("peer {} was sent what no game reads: {}", peer, Hostile::Hex(packet)));
				}
				if (const auto wrong = MessageReaders::Read(packet); !wrong.empty()) {
					Test::Fail(__FILE__, __LINE__, std::format("peer {} was sent this: {}: {}", peer, wrong, Hostile::Hex(packet)));
				}
			}
		}
		return heard;
	}

	// a_from says something of the world and a_to hears it: the one is still in it, and the server still passes things on.
	bool Hears(Fixture& a_f, PeerId a_from, PeerId a_to, float a_x)
	{
		a_f.fake->Deliver(a_from, Protocol::Encode(Protocol::Waypoint{ 0, ProtocolSamples::WORLD, a_x, 0.0f, 0.0f }));
		for (int tries = 0; tries < 100; ++tries) {
			const auto packet = a_f.fake->WaitFor(a_to, Fixture::Type(MT::kWaypoint));
			const auto point = packet ? Protocol::DecodeWaypoint(*packet) : std::nullopt;
			if (!point || point->x == a_x) {
				return point.has_value();
			}
		}
		return false;
	}
}

TEST("hostile server: a player sends every message broken, each is looked at, and the others notice nothing")
{
	Test::Print("  seed %u\n", Hostile::SEED);
	Fixture f{ WithHost() };
	Open(f);
	REQUIRE(f.Join(PLAYER, HelloOf("Hostile", PLAYER)));
	Forget();
	SayAll(f, PLAYER);
	CheckLooked(false, "a player");
	CHECK(Hears(f, PLAYER, FRIEND, 4321.0f));
	CHECK(Hears(f, FRIEND, HOSTS, 1234.0f));
	CHECK(CheckReads(f, { HOSTS, FRIEND, PLAYER }) > 50);
	CHECK(!f.fake->Disconnected(HOSTS));
	CHECK(!f.fake->Disconnected(FRIEND));
}

TEST("hostile server: the host's own game sends every message broken, each is looked at, and the session goes on")
{
	Test::Print("  seed %u\n", Hostile::SEED);
	Fixture f{ WithHost() };
	Open(f);
	Forget();
	SayAll(f, HOSTS);
	CheckLooked(true, "the host");
	CHECK(CheckReads(f, { HOSTS, FRIEND }) > 50);
	CHECK(!f.fake->Disconnected(HOSTS));
	// The host may have sent the friend away, or asked to be asked about others: from here on they are not.
	f.fake->Deliver(HOSTS, Protocol::Encode(Protocol::JoinRule{ false }));
	REQUIRE(f.Join(LATER, HelloOf("Later", LATER)));
	CHECK(Hears(f, HOSTS, LATER, 4321.0f));
	CheckReads(f, { HOSTS, LATER });
}

TEST("hostile server: a stranger is not listened to, and one let in by a broken hello is like any player")
{
	Test::Print("  seed %u\n", Hostile::SEED);
	Fixture f{ WithHost() };
	Open(f);
	Forget();
	f.fake->Connect(STRANGER);
	for (const auto& sample : Hostile::Samples()) {
		if (sample.packet[0] != Fixture::Type(MT::kHello)) {
			auto random = Hostile::RandomFor(sample.name);
			f.fake->Deliver(STRANGER, sample.packet);
			f.fake->Deliver(STRANGER, Hostile::Broken(sample.packet, random));
		}
	}
	REQUIRE(f.fake->Settle());
	for (std::size_t type = 0; type < g_looked.size(); ++type) {
		if (g_looked[type] != 0) {
			Test::Fail(__FILE__, __LINE__, std::format("a stranger's message of type {} was looked at", type));
		}
	}

	// Each broken hello on a connection of its own, by someone else: the first one that can't be read ends the connection.
	constexpr PeerId    FIRST = 100, HELLOS = 60;
	auto                random = Hostile::RandomFor("hello");
	for (PeerId peer = FIRST; peer < FIRST + HELLOS; ++peer) {
		f.fake->Connect(peer);
		f.fake->Deliver(peer, Hostile::Broken(Protocol::Encode(HelloOf(std::format("Stranger {}", peer), peer)), random));
	}
	REQUIRE(f.fake->Settle());
	std::optional<PeerId> in;
	std::size_t           refused = 0;
	for (PeerId peer = FIRST; peer < FIRST + HELLOS; ++peer) {
		refused += f.fake->Disconnected(peer);
		if (f.fake->WaitFor(peer, Fixture::Type(MT::kWelcome), std::chrono::milliseconds(0))) {
			in = peer;
		}
	}
	CHECK(refused > 0);
	REQUIRE(in);

	Forget();
	SayAll(f, *in);
	CheckLooked(false, "one with a broken hello");
	CHECK(Hears(f, *in, FRIEND, 4321.0f));
	CheckReads(f, { HOSTS, FRIEND, STRANGER, *in });
	CHECK(!f.fake->Disconnected(HOSTS));
	CHECK(!f.fake->Disconnected(FRIEND));
}

TEST("hostile server: the messages with nothing in them are answered, and not with a byte more")
{
	using namespace ProtocolSamples;
	const auto handled = Handled();
	std::set<MT> bare;
	for (const auto& sample : Hostile::Samples()) {
		const auto type = static_cast<MT>(sample.packet[0]);
		if (sample.bare && std::ranges::any_of(handled, [&](const auto& a_entry) { return a_entry.second == type; })) {
			bare.insert(type);
		}
	}
	CHECK(bare == BARE);

	Fixture f{ WithHost() };
	Open(f);
	REQUIRE(f.Join(PLAYER, HelloOf("Player", PLAYER)));
	const auto say = [&](PeerId a_peer, Bytes a_packet) {
		f.fake->Deliver(a_peer, std::move(a_packet));
		REQUIRE(f.fake->Settle());
	};
	// The host's world is loaded: what a player says of quests counts once their game has heard it.
	say(HOSTS, Protocol::Encode(Protocol::QuestReset{}, false));
	const auto reward = Protocol::Encode(Protocol::QuestReward{ 0, QUEST, ITEM, 100 }, MT::kQuestReward);
	const auto rewarded = [&] {
		say(PLAYER, reward);
		return f.fake->WaitFor(FRIEND, Fixture::Type(MT::kRemoteQuestReward), std::chrono::milliseconds(0)).has_value();
	};
	say(FRIEND, { Fixture::Type(MT::kQuestResetSeen) });
	CHECK(!rewarded());
	say(PLAYER, { Fixture::Type(MT::kQuestResetSeen), 0 });
	CHECK(!rewarded());
	say(PLAYER, { Fixture::Type(MT::kQuestResetSeen) });
	CHECK(rewarded());

	// One of each thing that is kept, and then asked for.
	say(HOSTS, Protocol::Encode(Protocol::QuestBatch{ 0, { { QUEST, Protocol::QuestEntry::kStage, 10, 0, 0 } } }, MT::kQuestWorld));
	say(HOSTS, Protocol::Encode(Protocol::TriggersDone{ { REF } }, MT::kHostTriggers));
	say(FRIEND, Protocol::Encode(Protocol::RefState{ .refId = REF, .open = Protocol::RefState::kYes, .cell = CELL }, MT::kRefState));
	say(FRIEND, Protocol::Encode(Protocol::PickupBatch{ false, { { REF, BASE, Protocol::Pickup::kTaken, 0, 1.0f } } }, MT::kPickups));
	say(FRIEND, Protocol::Encode(Protocol::TrapBatch{ false, { { REF, BASE, Protocol::TrapKind::kBearTrap, Protocol::Trap::kFired, 0, CELL } } }, MT::kTraps));
	const std::map<MT, MT> asks{ { MT::kAskRefStates, MT::kRemoteRefState }, { MT::kAskQuests, MT::kRemoteQuests }, { MT::kAskPickups, MT::kRemotePickups },
		{ MT::kAskTraps, MT::kRemoteTraps }, { MT::kAskTriggers, MT::kTriggersDone } };
	for (const auto& [ask, answer] : asks) {
		for (const bool longer : { true, false }) {
			f.fake->Take(PLAYER);
			say(PLAYER, longer ? Bytes{ Fixture::Type(ask), 0 } : Bytes{ Fixture::Type(ask) });
			if (f.fake->WaitFor(PLAYER, Fixture::Type(answer), std::chrono::milliseconds(0)).has_value() == longer) {
				Test::Fail(__FILE__, __LINE__, std::format("message type {}{}", static_cast<int>(ask), longer ? " with a byte too many is answered" : " is not answered"));
			}
		}
		Test::Checked();
	}
	CHECK(asks.size() + 1 == BARE.size());
}
