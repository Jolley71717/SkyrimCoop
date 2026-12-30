#pragma once

// common/Server.cpp and the files of common/server/ built once more, with every decoder they call counted by the type of the
// message: that a message was sent does not say its handler ever saw it. For one source file of a program (tests/HostileServerTests.cpp,
// tools/fuzz/ServerFuzz.cpp), where Server and Fixture mean the counted ones from here on.

#define Server CountedServer
#define Fixture CountedFixture
#include "ServerFixture.h"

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
#include "AltarBook.h"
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
#include "ServerVital.h"
#include "SessionLevel.h"
#include "RoomBook.h"
#include "SitBook.h"
#include "TalkBook.h"
#include "Text.h"
#include "TickRules.h"
#include "TokenBucket.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <exception>
#include <format>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace
{
	// How often a decoder was called for a message of each type, by the servers of this program.
	std::array<std::atomic<std::uint32_t>, 256> g_looked{};

	// Where the next failure is put in (a SERVER_PROBE's name in common/Server.cpp), once; none: nowhere.
	std::atomic<const char*> g_failAt{ nullptr };
	// ... and what fails each time.
	std::atomic<const char*> g_failing{ nullptr };

	struct Probe
	{
		explicit Probe(std::string_view a_name, int = 0)
		{
			if (const auto always = g_failing.load(); always && a_name == always) {
				throw std::runtime_error("put in by the test");
			}
			auto at = g_failAt.load();
			if (at && a_name == at && g_failAt.compare_exchange_strong(at, nullptr)) {
				throw std::runtime_error("put in by the test");
			}
		}
	};
}

#ifndef SERVER_PROBE  // the bench has its own
#	define SERVER_PROBE(...) const Probe probe{ __VA_ARGS__ }
#endif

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
	COUNTED(DecodeAltarBatch)
	COUNTED(DecodeAltarAsk)
	COUNTED(DecodeApart)
	COUNTED(DecodeAskObjectRests)
	COUNTED(DecodeBlowDamage)
	COUNTED(DecodeSneakSeen)
	COUNTED(DecodeSneakSelf)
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
	COUNTED(DecodeHorseAsk)
	COUNTED(DecodeHorses)
	COUNTED(DecodeFriendRunAnswer)
	COUNTED(DecodeHealsRestored)
	COUNTED(DecodeHeartbeat)
	COUNTED(DecodeHello)
	COUNTED(DecodeGroupDown)
	COUNTED(DecodeHelpUp)
	COUNTED(DecodeHostCommand)
	COUNTED(DecodeHouseChestList)
	COUNTED(DecodeHouseClaim)
	COUNTED(DecodeHouseDefault)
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
	COUNTED(DecodeScene)
	COUNTED(DecodeNpcGuard)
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
	COUNTED(DecodeNpcUp)
	COUNTED(DecodeObjectHolds)
	COUNTED(DecodeOpeningPart)
	COUNTED(DecodeObjectRests)
	COUNTED(DecodePairs)
	COUNTED(DecodePickupBatch)
	COUNTED(DecodePing)
	COUNTED(DecodePingWord)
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
	COUNTED(DecodePuzzles)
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
	COUNTED(DecodeOwnSides)
	COUNTED(DecodeSideAsk)
	COUNTED(DecodeSideRows)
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

// The code of common/server/ is in the namespace SessionServer, which has another name here too, so that both can be in one program.
// Each .cpp of that folder is included below the first; HostileServerTests.cpp compares these lines with the folder.
#define Protocol CountedProtocol
#define SessionServer CountedSessionServer
#include "../common/Server.cpp"
#include "../common/server/Clock.cpp"
#include "../common/server/Drops.cpp"
#include "../common/server/Duels.cpp"
#include "../common/server/Horses.cpp"
#include "../common/server/Joining.cpp"
#include "../common/server/Leaving.cpp"
#include "../common/server/Loot.cpp"
#include "../common/server/NpcFights.cpp"
#include "../common/server/Npcs.cpp"
#include "../common/server/PassedOn.cpp"
#include "../common/server/Players.cpp"
#include "../common/server/Quests.cpp"
#include "../common/server/Say.cpp"
#include "../common/server/Scenes.cpp"
#include "../common/server/Session.cpp"
#include "../common/server/Things.cpp"
#include "../common/server/World.cpp"
#include "../common/server/WorldReset.cpp"
#undef SessionServer
#undef Protocol

namespace
{
	using MT = Protocol::MessageType;

	// The types a server hears from the host's game alone: it looks at no other's.
	const std::set<MT> HOST_ONLY{ MT::kHostWorld, MT::kHostForgot, MT::kHostRefs, MT::kHostTraps, MT::kHostTriggers, MT::kHostMarks,
		MT::kRules, MT::kHostCommand, MT::kJoinRule, MT::kJoinAnswer, MT::kHouseDefault };

	// The types that are nothing but their type, which no decoder reads: the last test in
	// HostileServerTests.cpp looks at what each brings.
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
}
