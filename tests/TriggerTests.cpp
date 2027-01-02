#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "TriggerBook.h"
#include "game/RefRules.h"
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
	// A quest alias's script on the same box runs with the set-off as well: judged with the box's own.
	const auto withAlias = [](std::uint32_t a_does) { return TriggerRules::Of({ .shareable = true, .answersEnter = true, .does = WORLD, .aliasDoes = a_does }); };
	CHECK(withAlias(TriggerScripts::kNothing) == Class::kShared);
	CHECK(withAlias(WORLD) == Class::kShared);
	CHECK(withAlias(TriggerScripts::kPlayer) == Class::kOwn);
	CHECK(withAlias(TriggerScripts::kUnread) == Class::kOwn);
	CHECK(withAlias(TriggerScripts::kLeave) == Class::kOwn);
	CHECK(withAlias(TriggerScripts::kStage) == Class::kOwn);  // its stage is the quests' to share: it may take what the player carries
	CHECK(TriggerRules::Of({ .shareable = true, .answersEnter = false, .aliasDoes = WORLD }) == Class::kNoScript);  // an alias's alone: each game's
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
	// With bShareTriggerAreas off a stand-in's walk sets triggers off as before, but never a shared trap.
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

TEST("triggers: a walk behind a friend's counts when theirs moved nothing here, or was never made")
{
	Walks      walks;
	const auto t0 = Clock::now();
	const auto WAITING = "ModBox:waiting;";
	walks.Made(BOX, t0, WAITING);
	CHECK(walks.Ours(BOX, t0 + std::chrono::milliseconds(200), WAITING) == Walk::kInGroup);  // its scripts have not run yet
	CHECK(walks.Ours(BOX, t0 + seconds(4), "ModBox:done;") == Walk::kInGroup);              // they did their part
	CHECK(walks.Ours(BOX, t0 + seconds(5), WAITING) == Walk::kSay);  // our player was in a fight then, and is not now: they still wait
	walks.Made(BOX + 1, t0);  // scripts of no state tell nothing
	CHECK(walks.Ours(BOX + 1, t0 + seconds(5)) == Walk::kInGroup);
	walks.Made(BOX + 2, t0);
	RefRules::Settle settle;
	TriggerRules::Sent(walks, settle, BOX + 2, t0, false, false);  // the script machine took no event
	CHECK(!settle.Active(t0));
	CHECK(walks.Ours(BOX + 2, t0 + seconds(1)) == Walk::kSay);
	walks.Unmade(BOX + 3);
}

TEST("triggers: an area set off late ends with its gate as the session has it, and says nothing of it")
{
	// The group opened a gate by walking into an area; this game made the session's word on it. Our player walks in later:
	// the script flips the gate it finds open.
	const auto run = [](bool a_late) {
		RefRules::Book    book;
		RefRules::Pending pending;
		RefRules::Settle  settle;
		const auto        t0 = Clock::now();
		const auto        gate = [](std::uint8_t a_open) { return Protocol::RefState{ .refId = 20, .open = a_open }; };
		auto              word = gate(Protocol::RefState::kYes);
		word.locked = Protocol::RefState::kNo;
		word.playerId = 1;
		REQUIRE(book.Heard(word, 2));
		auto here = std::uint8_t{ Protocol::RefState::kYes };
		if (a_late) {
			settle.Late(t0);
		} else {
			Walks walks;
			walks.Made(BOX, t0);
			TriggerRules::Sent(walks, settle, BOX, t0, true, false);
		}
		here = Protocol::RefState::kNo;  // the script
		const auto now = t0 + std::chrono::milliseconds(300);
		const bool said = !settle.Active(now) && book.News(gate(here));
		if (const auto back = RefRules::BackTo(settle, book, 20, now)) {
			CHECK(back->locked == Protocol::RefState::kUnknown);  // its lock is left alone
			pending.Add(*back);
		}
		CHECK(!RefRules::BackTo(settle, book, 21, now));  // a gate the session has no word on stays as the script leaves it
		CHECK(!RefRules::BackTo(settle, book, 20, t0 + RefRules::SETTLE));
		for (const auto& want : pending.All()) {
			if (const auto change = RefRules::Plan(want, gate(here)); change.open) {
				here = *change.open ? Protocol::RefState::kYes : Protocol::RefState::kNo;
			}
		}
		return std::pair{ here, said };
	};
	CHECK((run(true) == std::pair{ std::uint8_t{ Protocol::RefState::kYes }, false }));
	// A friend's walk made here is no late one: their word is on its way, and the one known is older than what they did.
	CHECK((run(false) == std::pair{ std::uint8_t{ Protocol::RefState::kNo }, false }));
}

TEST("triggers: a friend's walk made here settles before a word on what it moves is made, or what it did is said")
{
	// The friend opened a gate by walking in. Our own scripts flip it a moment from now: were their word made first, the
	// script would find it open and shut it, here and then, said back, for everyone.
	const auto run = [](bool a_sent) {
		Walks            walks;
		RefRules::Settle settle;
		const auto       t0 = Clock::now();
		walks.Made(BOX, t0);
		TriggerRules::Sent(walks, settle, BOX, t0, a_sent, false);
		const bool wordWaits = settle.Active(t0 + std::chrono::milliseconds(100));
		CHECK(!settle.Restores(t0));  // no late walk: nothing goes back to an older word
		CHECK(!settle.Active(t0 + RefRules::SETTLE));
		return std::pair{ wordWaits, walks.Ours(BOX, t0 + seconds(1)) };
	};
	CHECK((run(true) == std::pair{ true, Walk::kInGroup }));
	CHECK((run(false) == std::pair{ false, Walk::kSay }));
}

TEST("triggers: a friend's walk into an area the group did before us leaves its gate open here")
{
	// The group opened a gate by the area while our game did not have it; the session's word opened it here. Someone who had
	// done it walks in again with us beside the gate: our own scripts run for the first time, and flip it.
	const auto gateAfter = [](bool a_missed) {
		Walks             walks;
		RefRules::Settle  settle;
		RefRules::Book    book;
		const auto        t0 = Clock::now();
		REQUIRE(book.Heard({ .refId = 20, .open = Protocol::RefState::kYes, .playerId = 1 }, 2));
		if (a_missed) {
			walks.Missed(BOX);
		}
		const bool late = walks.Made(BOX, t0);
		TriggerRules::Sent(walks, settle, BOX, t0, true, late);
		CHECK(walks.Waiting() == 0);
		CHECK(settle.Active(t0 + std::chrono::milliseconds(300)));  // what our scripts do is not said
		const auto back = RefRules::BackTo(settle, book, 20, t0 + std::chrono::milliseconds(300));
		return back ? back->open : std::uint8_t{ Protocol::RefState::kNo };
	};
	CHECK(gateAfter(true) == Protocol::RefState::kYes);
	CHECK(gateAfter(false) == Protocol::RefState::kNo);  // the group's first walk: the word known is older than it
}

TEST("triggers: the host's walk while the session's list was on its way leaves the gate as the session has it")
{
	// The host loaded an older save and walked in at once; the list, which has the area, comes behind the walk, before the
	// area's script has flipped the gate.
	const auto gateAfter = [](std::uint32_t a_listed, Clock::duration a_behind, std::size_t a_crossed) {
		Walks            walks;
		RefRules::Settle settle;
		RefRules::Book   book;
		const auto       t0 = Clock::now();
		REQUIRE(book.Heard({ .refId = 20, .open = Protocol::RefState::kYes, .playerId = 1 }, 2));
		REQUIRE(walks.Ours(BOX, t0) == Walk::kSay);
		const std::vector<std::uint32_t> list{ BOX + 7, a_listed };
		const auto                       now = t0 + a_behind;
		const auto                       crossed = TriggerRules::Crossed(walks, settle, list, now);
		CHECK(crossed == a_crossed);
		CHECK(settle.Active(now) == (a_crossed != 0));  // what the script does then is not said
		const auto back = RefRules::BackTo(settle, book, 20, now + std::chrono::milliseconds(100));
		return back ? back->open : std::uint8_t{ Protocol::RefState::kNo };
	};
	CHECK(gateAfter(BOX, std::chrono::milliseconds(50), 1) == Protocol::RefState::kYes);
	CHECK(gateAfter(BOX + 1, std::chrono::milliseconds(50), 0) == Protocol::RefState::kNo);  // another area's
	CHECK(gateAfter(BOX, TriggerRules::OWN_WINDOW, 0) == Protocol::RefState::kNo);           // long ago: no walk of that moment
}

TEST("triggers: the host's game hears no walk of the world before its load, and asks for no list of it")
{
	CHECK(TriggerRules::Refuses(true, false) == nullptr);
	CHECK(TriggerRules::Refuses(true, true) != nullptr);
	CHECK(TriggerRules::Refuses(false, false) != nullptr);
	CHECK(TriggerRules::AsksAfterLoad(false));
	CHECK(!TriggerRules::AsksAfterLoad(true));
}

TEST("triggers: whether a friend's set-off has started in this world, for its save to remember")
{
	CHECK(TriggerRules::StartedHere(Verdict::kSetOff, true));
	CHECK(TriggerRules::StartedHere(Verdict::kAlready, false));    // by our own walk
	CHECK(TriggerRules::StartedHere(Verdict::kNotShared, false));  // nothing of it is owed to our player
	CHECK(!TriggerRules::StartedHere(Verdict::kSetOff, false));
	CHECK(!TriggerRules::StartedHere(Verdict::kNotLoaded, false));
	CHECK(!TriggerRules::StartedHere(Verdict::kFar, false));
}

TEST("triggers: the host's new world has every area to walk into again, for everyone")
{
	Walks      walks;
	const auto t0 = Clock::now();
	walks.Missed(BOX);
	walks.Missed(BOX + 1);
	walks.NewWorld();
	CHECK(walks.Waiting() == 0);
	CHECK(walks.Ours(BOX, t0) == Walk::kSay);
	walks.Missed(BOX + 1);  // set off in the new world
	CHECK(walks.Ours(BOX + 1, t0) == Walk::kLate);
	// The host's own: those its save remembers that never started in it are waited for, and only those.
	walks.Missed(BOX + 2);
	const std::vector<std::uint32_t> notHere{ BOX + 3 };
	walks.HostReset(notHere);
	CHECK(walks.Waiting() == 1);
	CHECK(walks.Ours(BOX + 3, t0) == Walk::kLate);
	CHECK(walks.Ours(BOX + 2, t0) == Walk::kSay);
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
	// One that sets a quest's stage too: only near the friend, as the quests' own sharing judges a stage. Else it waits for ours.
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kShared, .stage = true }) == Verdict::kFar);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kShared, .stage = true, .friendNear = true }) == Verdict::kSetOff);
	CHECK(TriggerRules::Judge({ .loaded = true, .trigger = Class::kShared, .ourLately = true, .stage = true }) == Verdict::kAlready);
	CHECK(TriggerRules::Keeps(Verdict::kFar));
	CHECK(TriggerRules::Keeps(Verdict::kNotLoaded));
	CHECK(!TriggerRules::Keeps(Verdict::kSetOff));
	CHECK(!TriggerRules::Keeps(Verdict::kAlready));
	CHECK(!TriggerRules::Keeps(Verdict::kNotShared));
}

TEST("triggers: the list of areas set off goes on the wire in batches, whole or not at all")
{
	static_assert(static_cast<std::uint8_t>(MT::kTriggersDone) == 160);
	static_assert(static_cast<std::uint8_t>(MT::kAskTriggers) == 161);
	static_assert(static_cast<std::uint8_t>(MT::kHostTriggers) == 162);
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
	const auto fromHost = Protocol::TriggerBatches(refs, MT::kHostTriggers);  // the host's own, the same but for its type
	REQUIRE(fromHost.size() == 2);
	CHECK(Protocol::PeekType(fromHost[1]) == MT::kHostTriggers);
	CHECK(Protocol::DecodeTriggersDone(fromHost[1]) == Protocol::DecodeTriggersDone(packets[1]));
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
	// The host's goes to the session's numbering with its own type.
	CHECK(FormTranslate::CarriesForms(MT::kHostTriggers));
	const auto up = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToSession, Protocol::Encode(Protocol::TriggersDone{ .refs = { 0x01000DEF } }, MT::kHostTriggers));
	REQUIRE(up.kind == FormTranslate::Result::Kind::kChanged);
	CHECK(Protocol::PeekType(up.packet) == MT::kHostTriggers);
	CHECK((MUST(Protocol::DecodeTriggersDone(up.packet)).refs == std::vector<std::uint32_t>{ 0x02000DEF }));
}

TEST("triggers: the session's book keeps each area once, bounded, and none made as a game ran")
{
	using Take = TriggerBook::Take;
	TriggerBook book{ 3 };
	CHECK(book.Add(BOX) == Take::kNew);
	CHECK(book.Add(BOX) == Take::kKnown);
	CHECK(book.Add(0) == Take::kRefused);
	CHECK(book.Add(0xFF000801) == Take::kRefused);
	CHECK(book.Add(BOX + 2) == Take::kNew);
	CHECK(book.Add(BOX + 1) == Take::kNew);
	CHECK(book.Add(BOX + 3) == Take::kFull);  // it keeps what it has
	CHECK(book.Add(BOX) == Take::kKnown);     // full or not
	CHECK((book.All() == std::vector<std::uint32_t>{ BOX, BOX + 2, BOX + 1 }));
	book.Forget(BOX + 2);  // the host's game put its cell back
	book.Forget(BOX + 2);
	CHECK((book.All() == std::vector<std::uint32_t>{ BOX, BOX + 1 }));
	CHECK(book.Add(BOX + 2) == Take::kNew);
	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(book.Add(BOX) == Take::kNew);
}

TEST("server: who joins later, or loads a save, hears which areas the group set off; a new world has none")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0x4057)));  // the host
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX, .seq = 1, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX, .seq = 2, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = 0x50, .seq = 3 }));  // a lever is no area
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto at = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(at);
	CHECK((MUST(Protocol::DecodeTriggersDone(*at)).refs == std::vector<std::uint32_t>{ BOX }));
	f.fake->Deliver(2, Protocol::Encode(Activation{ .refId = BOX + 1, .seq = 1, .kind = Activation::kTrigger }));
	f.fake->Deliver(2, Protocol::Writer{ MT::kAskTriggers }.Data());
	const auto asked = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(asked);
	CHECK((MUST(Protocol::DecodeTriggersDone(*asked)).refs == std::vector<std::uint32_t>{ BOX, BOX + 1 }));  // their own too: their save is from before
	// The host is in another world: nobody has walked into anything of it. A list asked for just before is the old world's
	// still; the word of the new one comes to every game after it, and each forgets then what it had missed.
	Walks      host;
	Walks      guest;
	const auto hear = [](Walks& a_walks, const std::vector<std::vector<std::uint8_t>>& a_packets) {
		std::size_t listed = 0;
		for (const auto& packet : a_packets) {
			if (const auto done = Protocol::DecodeTriggersDone(packet)) {
				for (const auto ref : done->refs) {
					a_walks.Missed(ref);
				}
				listed += done->refs.size();
			} else if (Protocol::DecodeHostWorld(packet)) {
				a_walks.NewWorld();
			}
		}
		return listed;
	};
	guest.Missed(BOX);
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTriggers }.Data());
	REQUIRE(f.fake->Settle());
	f.fake->TakeThrough(1, Type(MT::kHostWorld));  // the first world's
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 8 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	CHECK(hear(host, f.fake->TakeThrough(1, Type(MT::kQuestReset))) == 2);
	const auto toGuest = f.fake->TakeThrough(2, Type(MT::kQuestReset));
	REQUIRE(!toGuest.empty());
	hear(guest, toGuest);
	CHECK(host.Ours(BOX, Clock::now()) == Walk::kSay);
	CHECK(guest.Ours(BOX, Clock::now()) == Walk::kSay);
	// Bo walks into one before their game heard the reset: it is nobody's in the new world, the host's least.
	f.fake->Deliver(2, Protocol::Encode(Activation{ .refId = BOX + 5, .seq = 2, .kind = Activation::kTrigger }));
	f.fake->Deliver(2, Protocol::Encode(Activation{ .refId = 0x50, .seq = 3 }));  // a lever after it
	const auto toHost = f.fake->TakeThrough(1, Type(MT::kRemoteActivate));
	REQUIRE(!toHost.empty());
	const auto first = Protocol::DecodeActivation(toHost.back());
	REQUIRE(first);
	CHECK(first->refId == 0x50);
	f.fake->Deliver(1, Protocol::Encode(Activation{ .refId = BOX + 9, .seq = 4, .kind = Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTriggers }.Data());
	const auto fresh = f.fake->WaitFor(1, Type(MT::kTriggersDone));
	REQUIRE(fresh);
	CHECK((MUST(Protocol::DecodeTriggersDone(*fresh)).refs == std::vector<std::uint32_t>{ BOX + 9 }));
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

TEST("triggers: a door that ends in an area says it on arrival, a save that has us stand in one never, bShareTriggerAreas off none")
{
	using TriggerRules::Telling;
	CHECK(TriggerRules::Said(true, true, false) == Telling::kNow);
	CHECK(TriggerRules::Said(true, true, true) == Telling::kNow);  // in the world just loaded, and walking
	CHECK(TriggerRules::Said(true, false, false) == Telling::kOnArrival);  // the loading screen up: nothing read near it
	CHECK(TriggerRules::Said(true, false, true) == Telling::kNever);
	for (const bool inWorld : { true, false }) {
		for (const bool newWorld : { true, false }) {
			CHECK(TriggerRules::Said(false, inWorld, newWorld) == Telling::kNever);
		}
	}
}
