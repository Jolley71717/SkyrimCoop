#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "TriggerBook.h"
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
using TriggerRules::Walk;
using TriggerRules::Walks;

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

	TriggerRules::Facts Scripted(std::uint32_t a_does) { return { .shareable = true, .answersEnter = true, .does = a_does }; }
	constexpr auto WORLD = TriggerScripts::kWorld;
}

TEST("triggers: a trigger is shared when it is of the load order and its scripts change the world and nothing of the walker's")
{
	CHECK(TriggerRules::Of(Scripted(WORLD)) == Class::kShared);
	CHECK(TriggerRules::Of(Scripted(WORLD | TriggerScripts::kStage)) == Class::kShared);
	CHECK(TriggerRules::Of(Scripted(WORLD | TriggerScripts::kPlayer)) == Class::kOwn);  // two scripts on one box: the strict one counts
	CHECK(TriggerRules::Of(Scripted(WORLD | TriggerScripts::kLeave)) == Class::kOwn);
	CHECK(TriggerRules::Of(Scripted(TriggerScripts::kStage)) == Class::kOwn);
	CHECK(TriggerRules::Of(Scripted(TriggerScripts::kNothing)) == Class::kOwn);
	CHECK(TriggerRules::Of(Scripted(WORLD | TriggerScripts::kUnread)) == Class::kOwn);
	CHECK(TriggerRules::Of({ .shareable = false, .answersEnter = true, .does = WORLD }) == Class::kRuntime);
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = false }) == Class::kNoScript);
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = true, .does = WORLD, .trap = true }) == Class::kTrap);  // Traps' own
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
	// With bShareTriggers off a stand-in's walk sets triggers off as before, but never a shared trap.
	CHECK(!TriggerRules::DropStandInEvent(true, Class::kShared, false));
	CHECK(TriggerRules::DropStandInEvent(true, Class::kTrap, false));
	CHECK(!TriggerRules::DropStandInEvent(false, Class::kTrap, false));
}

TEST("triggers: our player's walks into one trigger are said, but not each step on its edge")
{
	Walks      walks;
	const auto t0 = Clock::now();
	CHECK(walks.Ours(BOX, t0) == Walk::kSay);
	CHECK(walks.Ours(BOX, t0 + seconds(1)) == Walk::kPaced);  // stepped out and in on its edge: its scripts have it all the same
	CHECK(walks.paced == 1);
	CHECK(walks.Ours(BOX + 1, t0 + seconds(1)) == Walk::kSay);  // another trigger
	// One that works each time it is entered works each time in every game: a second walk is said.
	CHECK(walks.Ours(BOX, t0 + seconds(5)) == Walk::kSay);
	CHECK(walks.OursLately(BOX, t0 + seconds(6)));
	CHECK(!walks.OursLately(BOX, t0 + seconds(9)));
	CHECK(!walks.OursLately(BOX + 7, t0));
	walks.Clear();
	CHECK(walks.Size() == 0);
	CHECK(walks.Ours(BOX, t0 + seconds(6)) == Walk::kSay);
}

TEST("triggers: a group that walks in one behind the other sets it off once")
{
	Walks      walks;
	const auto t0 = Clock::now();
	walks.Made(BOX, t0);  // a friend's walk started it here
	CHECK(walks.Ours(BOX, t0 + seconds(2)) == Walk::kInGroup);  // neither its scripts here nor the others hear of ours
	CHECK(walks.Ours(BOX, t0 + seconds(9)) == Walk::kInGroup);
	CHECK(walks.inGroup == 2);
	CHECK(!walks.OursLately(BOX, t0 + seconds(9)));  // a walk that started nothing here is none
	CHECK(walks.Ours(BOX + 1, t0 + seconds(2)) == Walk::kSay);
	CHECK(walks.Ours(BOX, t0 + seconds(11)) == Walk::kSay);  // a walk of its own again
}

TEST("triggers: a quest that moved on since the friend's walk makes ours count")
{
	Walks      walks;
	const auto t0 = Clock::now();
	walks.QuestMoved(t0 - seconds(5));
	walks.Made(BOX, t0);
	CHECK(walks.Ours(BOX, t0 + seconds(1)) == Walk::kInGroup);
	walks.QuestMoved(t0 + seconds(2));  // what the box waited for may be so only now
	CHECK(walks.Ours(BOX, t0 + seconds(3)) == Walk::kSay);
}

TEST("triggers: one the group set off without us starts for us as we walk in, and for nobody again")
{
	Walks      walks;
	const auto t0 = Clock::now();
	walks.Missed(BOX);
	CHECK(walks.Waiting() == 1);
	CHECK(walks.Ours(BOX, t0) == Walk::kLate);
	CHECK(walks.late == 1);
	CHECK(walks.Waiting() == 0);
	CHECK(walks.Ours(BOX, t0 + seconds(1)) == Walk::kPaced);  // nor by a step on its edge
	CHECK(walks.Ours(BOX, t0 + seconds(30)) == Walk::kSay);
	// Made here by a later walk of a friend's: no longer missed.
	walks.Missed(BOX + 1);
	walks.Made(BOX + 1, t0);
	CHECK(walks.Waiting() == 0);
	CHECK(walks.Ours(BOX + 1, t0 + seconds(30)) == Walk::kSay);
	walks.Missed(BOX + 2);
	walks.Clear();
	CHECK(walks.Waiting() == 0);
}

TEST("triggers: what is remembered of walks is bounded")
{
	Walks      walks;
	const auto t0 = Clock::now();
	for (std::uint32_t i = 0; i < TriggerRules::MAX_RECENT * 3; ++i) {
		CHECK(walks.Ours(BOX + i, t0) == Walk::kSay);
	}
	CHECK(walks.Size() <= TriggerRules::MAX_RECENT);
	for (std::uint32_t i = 0; i < TriggerRules::MAX_MISSED + 10; ++i) {
		walks.Missed(1 + i);
	}
	CHECK(walks.Waiting() == TriggerRules::MAX_MISSED);
	static_assert(TriggerRules::MAX_MISSED == Protocol::MAX_TRIGGERS);
}

TEST("triggers: a friend's set-off is made here wherever our player stands, once, where the trigger is loaded")
{
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kShared }) == Verdict::kSetOff);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kShared, .ourLately = true }) == Verdict::kAlready);  // both walked in at once
	CHECK(TriggerRules::Judge({ .loaded = false, .trigger = Class::kShared }) == Verdict::kNotLoaded);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kTrap }) == Verdict::kNotShared);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kOwn }) == Verdict::kNotShared);  // it would hurt our player for their walk
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kNoScript }) == Verdict::kNotShared);
	CHECK(std::string_view{ TriggerRules::VerdictName(Verdict::kSetOff) } == "set off");
}

TEST("triggers: the list of areas set off goes on the wire in batches, whole or not at all")
{
	static_assert(static_cast<std::uint8_t>(MT::kTriggersDone) == 160);
	static_assert(static_cast<std::uint8_t>(MT::kAskTriggers) == 161);
	static_assert(Protocol::VERSION >= 49);
	std::vector<std::uint32_t> refs;
	for (std::uint32_t i = 0; i < Protocol::MAX_TRIGGER_BATCH + 3; ++i) {
		refs.push_back(BOX + i);
	}
	const auto packets = Protocol::TriggerBatches(refs);
	REQUIRE(packets.size() == 2);
	std::vector<std::uint32_t> back;
	for (const auto& packet : packets) {
		const auto msg = Protocol::DecodeTriggersDone(packet);
		REQUIRE(msg);
		back.insert(back.end(), msg->refs.begin(), msg->refs.end());
	}
	CHECK(back == refs);
	CHECK(Protocol::TriggerBatches({}).empty());
	auto cut = packets[1];
	cut.pop_back();
	CHECK(!Protocol::DecodeTriggersDone(cut));
	auto more = packets[1];
	more.push_back(0);
	CHECK(!Protocol::DecodeTriggersDone(more));
	CHECK(!Protocol::DecodeTriggersDone(Protocol::Encode(Protocol::TriggersDone{})));
	CHECK(!Protocol::DecodeTriggersDone(Protocol::Encode(Protocol::TriggersDone{ .refs = { 0 } })));
}

TEST("triggers: the list names each area by its plugin, and leaves out a mod's a game lacks")
{
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "B.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	const FormIds::Mapper guestEdge(guest, session);
	CHECK(FormTranslate::CarriesForms(MT::kTriggersDone));
	CHECK(!FormTranslate::CarriesForms(MT::kAskTriggers));
	const auto some = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, Protocol::Encode(Protocol::TriggersDone{ .refs = { BOX, 0x01000ABC, 0x02000DEF } }));
	REQUIRE(some.kind == FormTranslate::Result::Kind::kChanged);
	const auto out = Protocol::DecodeTriggersDone(some.packet);
	REQUIRE(out);
	CHECK((out->refs == std::vector<std::uint32_t>{ BOX, 0x01000DEF }));
	const auto none = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, Protocol::Encode(Protocol::TriggersDone{ .refs = { 0x01000ABC } }));
	CHECK(none.kind == FormTranslate::Result::Kind::kDrop);
}

TEST("triggers: the session's book keeps each area once, bounded, and none made as a game ran")
{
	TriggerBook book{ 3 };
	CHECK(book.Add(BOX));
	CHECK(!book.Add(BOX));
	CHECK(!book.Add(0));
	CHECK(!book.Add(0xFF000801));
	CHECK(book.Add(BOX + 2));
	CHECK(book.Add(BOX + 1));
	CHECK(!book.Add(BOX + 3));  // full: it keeps what it has
	CHECK((book.All() == std::vector<std::uint32_t>{ BOX, BOX + 2, BOX + 1 }));
	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(book.Add(BOX));
}

TEST("server: who joins later, or loads a save, hears which areas the group set off; a new world has none")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0x4057)));  // the host
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX, .seq = 1, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX, .seq = 2, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = 0x50, .seq = 3 }));  // a lever is no area
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto at = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(at);
	CHECK((Protocol::DecodeTriggersDone(*at)->refs == std::vector<std::uint32_t>{ BOX }));
	f.fake->Deliver(2, Protocol::Encode(Activation{ .refId = BOX + 1, .seq = 1, .kind = Activation::kTrigger }));
	f.fake->Deliver(2, Protocol::Writer{ MT::kAskTriggers }.Data());
	const auto asked = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(asked);
	CHECK((Protocol::DecodeTriggersDone(*asked)->refs == std::vector<std::uint32_t>{ BOX, BOX + 1 }));  // their own too: their save is from before
	// The host's world is a new one: nobody has walked into anything of it.
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	REQUIRE(!f.fake->TakeThrough(2, Type(MT::kQuestReset)).empty());
	f.fake->Deliver(2, Protocol::Encode(Activation{ .refId = BOX + 5, .seq = 2, .kind = Activation::kTrigger }));  // before Bo's game heard the reset
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX + 9, .seq = 4, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTriggers }.Data());
	const auto fresh = f.fake->WaitFor(1, Type(MT::kTriggersDone));
	REQUIRE(fresh);
	CHECK((Protocol::DecodeTriggersDone(*fresh)->refs == std::vector<std::uint32_t>{ BOX + 9 }));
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
	// bShareTriggers off: nothing said or read, in the world or not.
	CHECK(!TriggerRules::Said(false, true));
	CHECK(!TriggerRules::Said(false, false));
}
