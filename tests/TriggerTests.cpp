#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "game/TriggerRules.h"

#include <algorithm>
#include <chrono>
#include <vector>

// Trigger areas (docs/DESIGN.md, "Trigger areas"): a trigger one player walked into, said as a use of kind kTrigger
// (common/Protocol.h), passed on by the server and translated as a use (common/FormTranslate.h), and each game's rules
// (src/game/TriggerRules.h). What reads the game (the enter event's sink, the scripts that answer OnTriggerEnter, the
// script machine's sinks hooked for stand-ins, setting one off) is in src/game/WorldObjects.cpp: a game's alone.

using Protocol::Activation;
using TriggerRules::Class;
using TriggerRules::Verdict;

namespace
{
	using MT = Protocol::MessageType;
	using Clock = std::chrono::steady_clock;
	using std::chrono::seconds;

	constexpr std::uint8_t  Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }
	constexpr std::uint32_t BOX = 0x0003C1A2;

	std::size_t CountOf(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_packets, [&](const auto& a_packet) { return Protocol::PeekType(a_packet) == a_type; }));
	}

	TriggerRules::Here Shared(float a_distance, bool a_standIn = false, bool a_lately = false)
	{
		return { .loaded = true, .trigger = Class::kShared, .ourDistance = a_distance, .ourLately = a_lately, .standIn = a_standIn };
	}
}

TEST("triggers: a trigger is shared when it is of the load order and a script of it answers OnTriggerEnter")
{
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = true }) == Class::kShared);
	CHECK(TriggerRules::Of({ .shareable = false, .answersEnter = true }) == Class::kRuntime);
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = false }) == Class::kNoScript);
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = true, .trap = true }) == Class::kTrap);  // Traps' own
	CHECK(TriggerRules::SameName("onTriggerENTER", TriggerRules::ENTER_EVENT));
	CHECK(!TriggerRules::SameName("OnTriggerEnte", TriggerRules::ENTER_EVENT));
	CHECK(!TriggerRules::SameName("OnTriggerLeave", TriggerRules::ENTER_EVENT));
	CHECK(std::string_view{ TriggerRules::ClassName(Class::kShared) } == "shared");
}

TEST("triggers: a stand-in's own trigger events reach a shared trigger's scripts never, any other's always")
{
	CHECK(TriggerRules::DropStandInEvent(true, Class::kShared, true));
	CHECK(!TriggerRules::DropStandInEvent(false, Class::kShared, true));  // our player's, an NPC's
	CHECK(!TriggerRules::DropStandInEvent(true, Class::kNoScript, true));
	CHECK(!TriggerRules::DropStandInEvent(true, Class::kRuntime, true));
	CHECK(TriggerRules::DropStandInEvent(true, Class::kTrap, true));  // a shared trap: the friend's game tells it
	// With bShareTriggers off (the players' default) a stand-in's walk sets triggers off as before, but never a shared trap.
	CHECK(!TriggerRules::DropStandInEvent(true, Class::kShared, false));
	CHECK(TriggerRules::DropStandInEvent(true, Class::kTrap, false));
	CHECK(!TriggerRules::DropStandInEvent(false, Class::kTrap, false));
}

TEST("triggers: our player's walks into one trigger are said once in the report gap")
{
	TriggerRules::Recent recent;
	const auto           t0 = Clock::now();
	CHECK(recent.Entered(BOX, t0));
	CHECK(!recent.Entered(BOX, t0 + seconds(2)));  // stepped out and in on its edge
	CHECK(recent.paced == 1);
	CHECK(recent.Entered(BOX + 1, t0 + seconds(2)));  // another trigger
	CHECK(!recent.Entered(BOX, t0 + seconds(9)));
	CHECK(recent.Entered(BOX, t0 + seconds(11)));  // the gap from the last said, not the last walk
	CHECK(recent.OursLately(BOX, t0 + seconds(12)));
	CHECK(!recent.OursLately(BOX, t0 + seconds(30)));
	CHECK(!recent.OursLately(BOX + 7, t0));
	recent.Clear();
	CHECK(recent.Size() == 0);
	CHECK(recent.Entered(BOX, t0 + seconds(12)));
}

TEST("triggers: the recent walks are bounded")
{
	TriggerRules::Recent recent;
	const auto           t0 = Clock::now();
	for (std::uint32_t i = 0; i < TriggerRules::MAX_RECENT * 3; ++i) {
		recent.Entered(BOX + i, t0);
	}
	CHECK(recent.Size() <= TriggerRules::MAX_RECENT);
}

TEST("triggers: a friend's set-off is made here with our player near it, else with their stand-in, else not")
{
	CHECK(TriggerRules::Judge(Shared(100.0f)) == Verdict::kOurPlayer);
	CHECK(TriggerRules::Judge(Shared(TriggerRules::NEAR_ENOUGH)) == Verdict::kOurPlayer);
	CHECK(TriggerRules::Judge(Shared(100.0f, true)) == Verdict::kOurPlayer);  // both there: the player, for the player's scripts
	CHECK(TriggerRules::Judge(Shared(5000.0f, true)) == Verdict::kStandIn);
	CHECK(TriggerRules::Judge(Shared(-1.0f, true)) == Verdict::kStandIn);  // another cell
	CHECK(TriggerRules::Judge(Shared(5000.0f)) == Verdict::kNobody);
	CHECK(TriggerRules::Judge(Shared(100.0f, true, true)) == Verdict::kAlready);  // the engine set it off here
	CHECK(TriggerRules::Judge({ .loaded = false, .trigger = Class::kShared, .ourDistance = 10.0f }) == Verdict::kNotLoaded);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kTrap, .ourDistance = 10.0f, .standIn = true }) == Verdict::kNotShared);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kNoScript, .ourDistance = 10.0f }) == Verdict::kNotShared);
	CHECK(std::string_view{ TriggerRules::VerdictName(Verdict::kStandIn) } == "set off with their stand-in");
}

TEST("triggers: a set-off goes on the wire as a use of kind trigger, never with lent items")
{
	static_assert(Protocol::VERSION >= 41);
	const Activation said{ .refId = BOX, .seq = 3, .kind = Activation::kTrigger };
	const auto       back = Protocol::DecodeActivation(Protocol::Encode(said));
	REQUIRE(back);
	CHECK(*back == said);
	const auto plain = Protocol::DecodeActivation(Protocol::Encode(Activation{ .refId = BOX, .seq = 4 }));
	REQUIRE(plain);
	CHECK(plain->kind == Activation::kUse);
	// One with items said lent leaves without them: a trigger lends nothing.
	const auto withItems = Protocol::DecodeActivation(Protocol::Encode(Activation{ .refId = BOX, .lent = { { 0x0000000F, 5 } }, .kind = Activation::kTrigger }));
	REQUIRE(withItems);
	CHECK(withItems->lent.empty());
	// A kind this build does not know is refused (the kind is the byte before the lent items' count).
	auto packet = Protocol::Encode(said);
	REQUIRE(packet.size() >= 2);
	CHECK(packet[packet.size() - 2] == Activation::kTrigger);
	packet[packet.size() - 2] = Protocol::ACTIVATION_KIND_MAX + 1;
	CHECK(!Protocol::DecodeActivation(packet));
}

TEST("triggers: a set-off's trigger is named on the wire by its plugin, its kind kept")
{
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper guestEdge(guest, session);
	const auto            result = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToSession,
				   Protocol::Encode(Activation{ .refId = 0x02000ABC, .seq = 9, .kind = Activation::kTrigger }));
	REQUIRE(result.kind == FormTranslate::Result::Kind::kChanged);
	const auto out = Protocol::DecodeActivation(result.packet);
	REQUIRE(out);
	CHECK(out->refId == 0x01000ABC);
	CHECK(out->kind == Activation::kTrigger);
	CHECK(out->seq == 9);
}

TEST("server: a trigger's set-off goes to the others with its kind, not back to its walker")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX, .seq = 5, .kind = Activation::kTrigger }));
	const auto packet = f.fake->WaitFor(2, Type(MT::kRemoteActivate));
	REQUIRE(packet);
	const auto heard = Protocol::DecodeActivation(*packet);
	REQUIRE(heard);
	CHECK(heard->refId == BOX);
	CHECK(heard->playerId == 1);
	CHECK(heard->seq == 5);
	CHECK(heard->kind == Activation::kTrigger);
	f.fake->Deliver(1, Protocol::Encode(Protocol::RefState{ .refId = 0x50, .open = Protocol::RefState::kYes }));  // then a door, to all
	CHECK(CountOf(f.fake->TakeThrough(1, Type(MT::kRemoteRefState)), MT::kRemoteActivate) == 0);
}

TEST("triggers: an enter during a load is never said, and bShareTriggers off says none")
{
	CHECK(TriggerRules::Said(true, true));
	// Put into one by a coc or a door while the loading screen is up: not a walk, nothing read near it.
	CHECK(!TriggerRules::Said(true, false));
	// bShareTriggers off (players' default): nothing said or read, in the world or not.
	CHECK(!TriggerRules::Said(false, true));
	CHECK(!TriggerRules::Said(false, false));
}
