#include "Test.h"

#include "FollowerBook.h"
#include "FormTranslate.h"
#include "NpcBook.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/FollowerRules.h"
#include "game/NpcRules.h"

#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Followers (docs/DESIGN.md, "Followers"): one owner each (the server's book), a second player's waits instead of going
// along, a friend's can't be hired, and a copy shows a friend's while ours stays where our game has them.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Steady = std::chrono::steady_clock;
	using FollowerRules::Do;
	using FollowerRules::Judge;

	constexpr std::uint32_t LYDIA = 0x000A2C94;
	constexpr std::uint32_t FAENDAL = 0x0001347E;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	std::vector<std::uint8_t> Say(std::vector<std::uint32_t> a_ids)
	{
		return Protocol::Encode(Protocol::Followers{ .ids = std::move(a_ids) });
	}

	std::optional<Protocol::FollowerOwners> NextOwners(Fixture& a_fixture, PeerId a_peer)
	{
		const auto packet = a_fixture.fake->WaitFor(a_peer, Type(MT::kFollowerOwners));
		return packet ? Protocol::DecodeFollowerOwners(*packet) : std::nullopt;
	}
}

// ---- the server's book ----

TEST("followers: the first player to have a follower keeps them, and the next has them once the first lets go")
{
	FollowerBook::Book book;
	CHECK(book.Say(1, { LYDIA }));
	CHECK(book.Say(2, { LYDIA, FAENDAL }));  // Faendal is news
	CHECK(book.Owner(LYDIA) == 1u);
	CHECK(book.Owner(FAENDAL) == 2u);
	CHECK(!book.Say(1, { LYDIA }));  // said again: nothing new
	CHECK(!book.Say(2, { LYDIA, FAENDAL }));
	CHECK(book.Owner(LYDIA) == 1u);
	CHECK(book.Say(1, {}));  // dismissed, or dead
	CHECK(book.Owner(LYDIA) == 2u);
	CHECK(book.Say(2, { FAENDAL }));
	CHECK(book.Owner(LYDIA) == 0u);
	CHECK((book.All() == std::vector<Protocol::FollowerOwner>{ { FAENDAL, 2 } }));
}

TEST("followers: one who waited in line and gave up does not get them")
{
	FollowerBook::Book book;
	book.Say(1, { LYDIA });
	book.Say(2, { LYDIA });
	book.Say(3, { LYDIA });
	CHECK(!book.Say(2, {}));
	book.Say(1, {});
	CHECK(book.Owner(LYDIA) == 3u);
}

TEST("followers: a player who lost the connection finds theirs still their own, and one gone for good lets go")
{
	const auto t = Steady::now();
	{
		FollowerBook::Book book;
		book.Say(1, { LYDIA });
		book.Say(2, { LYDIA });
		CHECK(!book.Left(1, t, false));
		CHECK(!book.Lapse(t + FollowerBook::HOLD - 1s));
		CHECK(book.Owner(LYDIA) == 1u);
		CHECK(!book.Say(1, { LYDIA }));  // back
		CHECK(!book.Lapse(t + FollowerBook::HOLD * 5));
		CHECK(book.Owner(LYDIA) == 1u);
	}
	{
		FollowerBook::Book book;
		book.Say(1, { LYDIA });
		book.Say(2, { LYDIA });
		CHECK(!book.Left(1, t, false));
		CHECK(book.Lapse(t + FollowerBook::HOLD));
		CHECK(book.Owner(LYDIA) == 2u);
		CHECK(!book.Lapse(t + FollowerBook::HOLD * 2));
	}
}

TEST("followers: a player who says goodbye lets go of theirs at once, also of a place in line")
{
	const auto t = Steady::now();
	FollowerBook::Book book;
	book.Say(1, { LYDIA });
	book.Say(2, { LYDIA, FAENDAL });
	book.Say(3, { FAENDAL });
	CHECK(book.Left(1, t, true));
	CHECK(book.Owner(LYDIA) == 2u);
	CHECK(!book.Left(3, t, true));  // was only waiting
	CHECK(book.Left(2, t, true));
	CHECK(book.All().empty());
	CHECK(!book.Lapse(t + FollowerBook::HOLD));  // nothing is held for any of them
}

TEST("followers: the server gives a follower on as its player says goodbye, and keeps it for one who is only gone")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, Say({ LYDIA }));
	f.fake->Deliver(2, Say({ LYDIA, FAENDAL }));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	const Protocol::FollowerOwners both{ .owners = { { FAENDAL, 2 }, { LYDIA, 1 } } };
	CHECK(NextOwners(f, 3) == both);
	f.fake->Goodbye(1);
	const Protocol::FollowerOwners bens{ .owners = { { FAENDAL, 2 }, { LYDIA, 2 } } };
	CHECK(NextOwners(f, 3) == bens);
	CHECK(f.LoggedSoon("server: player 1 left (said goodbye)"));
	f.fake->Drop(2);
	REQUIRE(f.LoggedSoon("server: player 2 left (disconnected)"));
	REQUIRE(f.Join(4, Fixture::MakeHello("Dan")));
	CHECK(NextOwners(f, 4) == bens);  // still theirs, should they come back
}

TEST("followers: one made as a game ran is no session's follower")
{
	FollowerBook::Book book;
	CHECK(!book.Say(1, { 0xFF000801 }));
	CHECK(book.Say(1, { 0xFF000801, LYDIA }));
	CHECK((book.All() == std::vector<Protocol::FollowerOwner>{ { LYDIA, 1 } }));
}

TEST("followers: the book holds no more than one message says")
{
	FollowerBook::Book book;
	for (std::uint32_t i = 0; i < Protocol::MAX_FOLLOWER_OWNERS + 10; ++i) {
		book.Say(i + 1, { 0x1000 + i });
	}
	CHECK(book.All().size() == Protocol::MAX_FOLLOWER_OWNERS);
	CHECK(Protocol::DecodeFollowerOwners(Protocol::Encode(Protocol::FollowerOwners{ book.All() }))->owners == book.All());
}

// ---- the messages ----

TEST("followers: their messages come back as sent, and nothing malformed is read")
{
	const Protocol::Followers mine{ .ids = { LYDIA, FAENDAL } };
	CHECK(Protocol::DecodeFollowers(Protocol::Encode(mine)) == mine);
	CHECK(Protocol::DecodeFollowers(Protocol::Encode(Protocol::Followers{})) == Protocol::Followers{});
	const Protocol::FollowerOwners all{ .owners = { { LYDIA, 1 }, { FAENDAL, 2 } } };
	CHECK(Protocol::DecodeFollowerOwners(Protocol::Encode(all)) == all);
	CHECK(!Protocol::DecodeFollowers(Say({ 0 })));
	CHECK(!Protocol::DecodeFollowerOwners(Protocol::Encode(Protocol::FollowerOwners{ .owners = { { LYDIA, 0 } } })));
	for (auto bytes : { Protocol::Encode(mine), Protocol::Encode(all) }) {
		auto cut = bytes;
		cut.pop_back();
		auto longer = bytes;
		longer.push_back(0);
		CHECK(!Protocol::DecodeFollowers(cut));
		CHECK(!Protocol::DecodeFollowerOwners(cut));
		CHECK(!Protocol::DecodeFollowers(longer));
		CHECK(!Protocol::DecodeFollowerOwners(longer));
	}
}

TEST("followers: each is named by the other game's own id, and one of a mod it lacks is left out")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Follower.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Follower.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	const auto out = FormTranslate::Translate(edge, FormTranslate::Way::kToSession, Say({ LYDIA, 0x01000800 }));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto said = Protocol::DecodeFollowers(out.packet);
	REQUIRE(said);
	CHECK((said->ids == std::vector<std::uint32_t>{ LYDIA, 0x02000800 }));
	const auto in = FormTranslate::Translate(edge, FormTranslate::Way::kToLocal,
		Protocol::Encode(Protocol::FollowerOwners{ .owners = { { LYDIA, 1 }, { 0x01000900, 1 }, { 0x02000800, 2 } } }));
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeFollowerOwners(in.packet);
	REQUIRE(heard);
	CHECK((heard->owners == std::vector<Protocol::FollowerOwner>{ { LYDIA, 1 }, { 0x01000800, 2 } }));
}

// ---- the server ----

TEST("followers: the server says whose each is to everyone, and to one who joins later")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, Say({ LYDIA }));
	const Protocol::FollowerOwners adas{ .owners = { { LYDIA, 1 } } };
	CHECK(NextOwners(f, 1) == adas);
	CHECK(NextOwners(f, 2) == adas);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	CHECK(NextOwners(f, 3) == adas);
	f.fake->Deliver(2, Say({ LYDIA }));  // second: nothing changes
	f.fake->Deliver(1, Say({}));
	const Protocol::FollowerOwners bens{ .owners = { { LYDIA, 2 } } };
	CHECK(NextOwners(f, 3) == bens);
}

TEST("followers: only the owner's game takes a follower over as its own")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	f.fake->Deliver(1, Say({ LYDIA }));
	REQUIRE(NextOwners(f, 1));
	const auto claim = [&](PeerId a_peer, Why a_why) {
		f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { { LYDIA, 0 }, a_why } } }));
		REQUIRE(f.fake->Settle());
		std::uint32_t runs = 0;  // as the last word this player heard has it
		for (const auto& sent : f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcOwners) {
				const auto owners = Protocol::DecodeNpcOwners(sent.data);
				runs = owners && !owners->owners.empty() ? owners->owners.back().owner : 0u;
			}
		}
		return runs;
	};
	// Cid's game has her near, no more. Ben's has her as Ben's follower too: hers is Ada's, so it can't take her over.
	CHECK(claim(3, Why::kHave) == 3u);
	std::this_thread::sleep_for(NpcBook::TAKEOVER_COOLDOWN + 200ms);  // it just came to Cid's: nobody takes it over before
	CHECK(claim(2, Why::kFollower) == 3u);
	CHECK(claim(1, Why::kFollower) == 1u);
}

TEST("followers: a crime does not take a friend's follower who waits from their game, but anyone else it does")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, Say({ LYDIA }));
	REQUIRE(NextOwners(f, 1));
	const auto claim = [&](PeerId a_peer, std::uint32_t a_npc, Why a_why) {
		f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { { a_npc, 0 }, a_why } } }));
	};
	const auto runs = [&](std::uint32_t a_npc) {  // as the last word Ben heard has it
		REQUIRE(f.fake->Settle());
		std::uint32_t runner = 0;
		for (const auto& sent : f.fake->TakeSent(2)) {
			if (Protocol::PeekType(sent.data) != MT::kNpcOwners) {
				continue;
			}
			if (const auto owners = Protocol::DecodeNpcOwners(sent.data)) {
				for (const auto& owner : owners->owners) {
					runner = owner.key.id == a_npc ? owner.owner : runner;
				}
			}
		}
		return runner;
	};
	claim(1, LYDIA, Why::kFollower);
	claim(1, LYDIA, Why::kHave);  // told to wait
	CHECK(runs(LYDIA) == 1u);
	claim(1, FAENDAL, Why::kHave);  // nobody's follower
	CHECK(runs(FAENDAL) == 1u);
	std::this_thread::sleep_for(NpcBook::TAKEOVER_COOLDOWN + 200ms);
	claim(2, LYDIA, Why::kCrime);
	CHECK(runs(LYDIA) == 1u);
	claim(2, FAENDAL, Why::kCrime);
	CHECK(runs(FAENDAL) == 2u);
}

TEST("followers: a follower's death says so by the server's own book, to a later joiner too, and no other's does")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, Say({ LYDIA }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { { LYDIA, 0 }, Why::kFollower }, { { FAENDAL, 0 }, Why::kHave } } }));
	// (her game leaves the mark out, and puts it on one who is nobody's follower)
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { { LYDIA, 0 }, 1, Protocol::kDeathKillMove }, { { FAENDAL, 0 }, 1, Protocol::kDeathFollower } } }));
	const auto check = [&](PeerId a_peer) {
		const auto packet = f.fake->WaitFor(a_peer, Type(MT::kNpcDeaths));
		const auto deaths = packet ? Protocol::DecodeNpcDeaths(*packet) : std::nullopt;
		REQUIRE(deaths);
		REQUIRE(deaths->deaths.size() == 2u);
		for (const auto& death : deaths->deaths) {
			CHECK(death.flags == (death.key.id == LYDIA ? Protocol::kDeathKillMove | Protocol::kDeathFollower : 0));
		}
	};
	check(2);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	check(3);
}

// ---- each game ----

TEST("followers: one that died is said a while longer, so its death goes out as a follower's; one dismissed is not")
{
	const auto            t = Steady::now();
	FollowerRules::Roster roster;
	roster.Look({ LYDIA, FAENDAL }, {}, t);
	CHECK((roster.Said() == std::set<std::uint32_t>{ LYDIA, FAENDAL }));
	roster.Look({}, { LYDIA, 0x99 }, t + 1s);
	CHECK(roster.Living().empty());
	CHECK(roster.Said() == std::set<std::uint32_t>{ LYDIA });  // Faendal was dismissed, 99 was never ours
	roster.Look({}, { LYDIA }, t + 1s + FollowerRules::DEAD_SAID);
	CHECK(roster.Said().empty());
	roster.Look({ LYDIA }, {}, t + 1min);
	CHECK(roster.Said() == std::set<std::uint32_t>{ LYDIA });  // raised
}

TEST("followers: ours that a friend has waits, and follows again once the friend lets go")
{
	FollowerRules::Facts facts{ .teammate = true, .waits = true, .owner = 2, .us = 1 };
	CHECK(Judge(facts) == Do::kWait);
	facts.held = facts.waiting = true;
	CHECK(Judge(facts) == Do::kNothing);
	facts.waiting = false;  // our player told them to follow, or the save was written
	CHECK(Judge(facts) == Do::kWait);
	facts.waiting = true;
	facts.owner = 1;
	CHECK(Judge(facts) == Do::kGoOn);
	facts.owner = 0;  // the session ended
	CHECK(Judge(facts) == Do::kGoOn);
	facts.waiting = false;
	CHECK(Judge(facts) == Do::kForget);
	facts.waiting = true;
	facts.teammate = false;  // dismissed meanwhile
	CHECK(Judge(facts) == Do::kForget);
}

TEST("followers: ours alone, one our player had waiting, and a quest's own companion are left as they are")
{
	CHECK(Judge({ .teammate = true, .waits = true, .owner = 1, .us = 1 }) == Do::kNothing);
	CHECK(Judge({ .teammate = true, .waits = true, .owner = 0, .us = 1 }) == Do::kNothing);
	CHECK(Judge({ .teammate = true, .waits = true, .owner = 1, .us = 1, .waiting = true }) == Do::kNothing);
	CHECK(Judge({ .teammate = true, .waits = true, .owner = 2, .us = 1, .waiting = true }) == Do::kNothing);
	CHECK(Judge({ .teammate = true, .waits = false, .owner = 2, .us = 1 }) == Do::kNothing);
	CHECK(Judge({ .teammate = false, .waits = true, .owner = 2, .us = 1 }) == Do::kNothing);
}

TEST("followers: the game's count of hires is 1 only while our player talks with a friend's, and is given back")
{
	FollowerRules::HireGate gate;
	CHECK(!gate.Look(false, 0.0f));
	CHECK(gate.Look(true, 0.0f) == 1.0f);
	CHECK(!gate.Look(true, 1.0f));
	CHECK(gate.Look(false, 1.0f) == 0.0f);
	CHECK(!gate.Look(false, 0.0f));
	// Our player has a follower: the count is the game's own, never touched.
	CHECK(!gate.Look(true, 1.0f));
	CHECK(!gate.Look(false, 1.0f));
	// The game changed it itself meanwhile, or the world is another one.
	CHECK(gate.Look(true, 0.0f) == 1.0f);
	CHECK(!gate.Look(false, 0.0f));
	CHECK(gate.Look(true, 0.0f) == 1.0f);
	gate.Forget();
	CHECK(!gate.Look(false, 1.0f));
}

TEST("followers: a script's hire of a friend's follower during the talk keeps the count it reads")
{
	FollowerRules::HireGate gate;
	CHECK(gate.Look(true, 0.0f) == 1.0f);
	CHECK(!gate.Look(false, 1.0f, true));  // the script saw 1 and left it: they are our player's one follower now
	CHECK(!gate.Look(false, 1.0f, false));  // ... and no later look gives it back
	CHECK(gate.Look(true, 0.0f) == 1.0f);
	CHECK(gate.Look(false, 1.0f, false) == 0.0f);
}

TEST("followers: a copy shows a friend's, and ours stays put, but for one that goes with our player or that our quest needs")
{
	using FollowerRules::Apart;
	CHECK(Apart({ .friends = true }));
	CHECK(Apart({ .friends = true, .ours = true, .waits = true }));  // the second player's: waits where they left them
	CHECK(!Apart({ .friends = true, .ours = true }));  // a quest's own companion, going along
	CHECK(!Apart({ .friends = true, .needed = true }));
	CHECK(!Apart({ .friends = true, .ours = true, .waits = true, .needed = true }));
	CHECK(!Apart({ .friends = true, .dead = true }));  // a body is left as it lies, open to our player
	CHECK(!Apart({}));  // no friend's: ours alone, or let go
	CHECK(!Apart({ .ours = true, .waits = true }));
}

TEST("followers: no copy of a player's follower is thrown after their owner")
{
	using namespace NpcRules;
	CHECK(FarSnaps(Mode::kFar, true, 50000.0f));
	CHECK(!FarSnaps(Mode::kFar, true, 50000.0f, true));
}

TEST("followers: ours goes out of sight while the copy is near, and comes back a while after it left")
{
	using FollowerRules::Unseen;
	const auto          t = Steady::now();
	const Unseen::Facts here{ .copyNear = true, .apart = true, .drawn = true, .free = true };
	const Unseen::Facts left{ .copyNear = false, .apart = true, .drawn = true, .free = true };
	Unseen              unseen;
	CHECK(!unseen.Tend(LYDIA, { .copyNear = true, .apart = true, .drawn = true, .free = false }, t));  // talked with, on a horse, in a fight
	CHECK(!unseen.Tend(LYDIA, left, t));
	CHECK(unseen.Tend(LYDIA, here, t));
	CHECK(unseen.Tend(LYDIA, { .copyNear = true, .apart = true, .drawn = true, .free = false }, t + 100ms));  // out of sight already: nothing holds them
	CHECK(unseen.Tend(LYDIA, left, t + 1s));  // the copy just left: it may come back
	CHECK(unseen.Tend(LYDIA, here, t + 3s));
	CHECK(unseen.Tend(LYDIA, left, t + 3s + Unseen::SHOW_AFTER - 1ms));
	CHECK(unseen.Known() == std::set{ LYDIA });
	CHECK(!unseen.Tend(LYDIA, left, t + 3s + Unseen::SHOW_AFTER));
	CHECK(unseen.Known().empty());
}

TEST("followers: a fight holds ours in sight while blows fall, and no longer than a while without one")
{
	using FollowerRules::Unseen;
	const auto          t = Steady::now();
	const Unseen::Facts fight{ .copyNear = true, .apart = true, .drawn = true, .free = true, .fighting = true };
	auto                blow = fight;
	blow.blow = true;
	auto talks = fight;
	talks.fighting = false;
	talks.free = false;
	// Looked at every second, as a tick does and more.
	const auto idle = [&](Unseen& a_unseen, Steady::time_point a_from) {
		for (auto at = a_from; at < a_from + Unseen::FIGHT_IDLE; at += 1s) {
			CHECK(!a_unseen.Tend(LYDIA, fight, at));
		}
	};
	Unseen unseen;
	idle(unseen, t);
	CHECK(!unseen.Tend(LYDIA, blow, t + 30s));  // a blow: its time starts again
	idle(unseen, t + 30s);
	CHECK(unseen.Tend(LYDIA, fight, t + 60s));  // the engine left the fight on: it is over
	Unseen other;
	idle(other, t);
	CHECK(!other.Tend(LYDIA, talks, t + 30s));  // the fight is over, but our player talks with them
	idle(other, t + 31s);                       // a new fight has its own time
	idle(other, t + 5min);                      // and so has one not looked at for a while: the copy was elsewhere
	CHECK(other.Tend(LYDIA, fight, t + 5min + Unseen::FIGHT_IDLE));
}

TEST("followers: ours is back at once when a quest needs them, the friend lets go, they die, or their cell unloads")
{
	using FollowerRules::Unseen;
	const auto          t = Steady::now();
	const Unseen::Facts here{ .copyNear = true, .apart = true, .drawn = true, .free = true };
	Unseen              unseen;
	CHECK(unseen.Tend(LYDIA, here, t));
	CHECK(unseen.Tend(FAENDAL, here, t));
	CHECK(!unseen.Tend(LYDIA, { .copyNear = true, .apart = false, .drawn = true, .free = true }, t + 50ms));  // the copy still near: no matter
	CHECK(unseen.Has(FAENDAL));
	CHECK(!unseen.Tend(FAENDAL, { .copyNear = false, .apart = true, .drawn = false, .free = true }, t + 50ms));  // no 3D left to hide
	CHECK(unseen.Known().empty());
	// Loaded again by the friend's: hidden before the 3D is made, so nobody sees two for a moment.
	CHECK(unseen.Tend(FAENDAL, { .copyNear = true, .apart = true, .drawn = false, .free = true }, t + 1s));
	unseen.Forget(FAENDAL);  // gone from our world, or switched off by a quest
	CHECK(!unseen.Has(FAENDAL));
}

TEST("followers: what keeps ours out of sight writes nothing that a save keeps")
{
	// Switched off, ours could stay so in a save after a cell unloaded, and switched on again they got a new leveled gear and lost
	// what had been done to their values. A ghost by the game's own flag and a block of activation are saved as well.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	static const std::regex saved{ R"(\b(Disable|Enable|SetGhost|SetExtraFlags|AddChange|SetPosition|SetActorValue|ResetInventory|AllowPCDialogue|Resurrect)\s*\(|formFlags|boolFlags|boolBits|extraList)" };
	int                     seen = 0;
	for (const auto& [file, code] : SourceTree::Code(*root, "src")) {
		if (!file.ends_with("game/OutOfSight.cpp")) {
			continue;
		}
		++seen;
		std::istringstream lines{ code };
		std::string        text;
		for (int number = 1; std::getline(lines, text); ++number) {
			if (std::regex_search(text, saved)) {
				Test::Fail(file.c_str(), number, "a change to one of ours that a save keeps: hide them by their 3D and by what the engine is told alone");
			}
		}
	}
	CHECK(seen == 1);
}

TEST("followers: the one mark of an unseen NPC a save would hold is off for each save")
{
	// The game writes a character controller's flags into a save and gives them back on a load: one saved while a friend had them
	// stood there afterwards and everybody walked through them. Seen in the game in the lane `changes`.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto body = [&](const char* a_file, std::string_view a_head) {
		const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file));
		const auto at = code.find(a_head);
		return at == std::string::npos ? std::string{} : code.substr(at, code.find("\n\t}\n", at) - at);
	};
	constexpr std::string_view OFF = "flags.reset(RE::CHARACTER_FLAGS::kNoCharacterCollisions)";
	CHECK(body("game/OutOfSight.cpp", "void BeforeSave()").contains(OFF));
	CHECK(body("game/Changes.cpp", "void BeforeSave()").contains("PassNoMore(actor, one);"));
	CHECK(body("game/Changes.cpp", "void PassNoMore(").contains(OFF));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	CHECK(main.contains("Changes::BeforeSave();"));
	CHECK(main.contains("OutOfSight::BeforeSave();"));
}
