#include "Test.h"

#include "SourceTree.h"
#include "game/CrossingRules.h"

#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <vector>

// A quest that takes its player to a place no road leads to (docs/DESIGN.md, "A quest's crossing"): src/game/CrossingRules.h.
// The way home comes first: a player it is refused to for good is stuck. The scripts are made up, in the shapes of the game's own.

using namespace CrossingRules;
using BringRules::Answer;

namespace
{
	constexpr std::uint32_t QUEST = 0x1DBFC;
	constexpr std::uint16_t OUT = 42;
	constexpr std::uint16_t HOME = 80;
	const Place ISLAND{ .world = 0x94B35 };
	const Place LAND{ .world = 0x3C };
	const Spot  SHIP{ LAND, 130000.0f, 33000.0f, -13000.0f, 1.0f };
	const Spot  BEACH{ ISLAND, -5683.0f, 10221.0f, 294.0f, 0.0f };
	const Spot  DOCK{ LAND, 139865.0f, 33117.0f, -13928.0f, 0.0f };

	std::vector<Leg> Legs()
	{
		return { { .stage = OUT, .away = true, .marker = 0x5227E, .at = BEACH, .function = "SetSail" },
			{ .stage = HOME, .away = false, .marker = 0xC43EF, .at = DOCK, .function = "HeadBackHome" } };
	}
	// A friend sailed: the stage was made here, and the world has its ship.
	Book Followed()
	{
		Book book;
		book.Made(QUEST, OUT);
		book.Learned(QUEST, Legs());
		book.Ran(QUEST, OUT);
		return book;
	}
	Book Sailed()
	{
		Book book;
		book.Ours(QUEST, OUT, SHIP);
		book.Learned(QUEST, Legs());
		return book;
	}
	std::uint32_t Same(std::uint32_t a_id) { return a_id; }
	bool          Has(const Place&) { return true; }

	PexRead::Instruction Method(std::string a_name, std::string a_on, std::string a_result, std::vector<std::string> a_args = {}, std::int32_t a_number = -1)
	{
		PexRead::Instruction i{ .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		i.numbers.assign(i.args.size(), -1);
		if (i.numbers.size() > 3) {
			i.numbers[3] = a_number;
		}
		return i;
	}
	PexRead::Instruction Player(std::string a_to) { return { .op = PexRead::kCallStatic, .args = { "Game", "GetPlayer", std::move(a_to) } }; }
	PexRead::Function    Sail()
	{
		PexRead::Function f{ .name = "SetSail" };
		f.code = { Method("GetReference", "::Captain_var", "::temp0"), Method("Enable", "::temp0", "::NoneVar", { "" }),
			Method("GetReference", "::Ship_var", "::temp0"), Method("Enable", "::temp0", "::NoneVar", { "" }),
			Player("::temp1"), Method("MoveTo", "::temp1", "::NoneVar", { "::There_var", "", "", "", "" }),
			Method("GetReference", "::OldShip_var", "::temp0"), Method("Disable", "::temp0", "::NoneVar", { "" }),
			Method("GetReference", "::Mate_var", "::temp0"), Method("MoveTo", "::temp0", "::NoneVar", { "::MateThere_var" }),
			Method("SetStage", "self", "::temp2", { "" }, OUT) };
		return f;
	}
}

// ---- the way home ----

TEST("crossing home: open to a friend who followed, whatever the quest and the session do")
{
	const auto book = Followed();
	const auto one = book.Find(QUEST);
	REQUIRE(one);
	for (const bool runs : { false, true }) {
		for (const bool homeDone : { false, true }) {
			for (const bool group : { false, true }) {  // alone, or with no session at all
				CHECK(MayLeave(*one, { .there = true, .groupThere = group, .runs = runs, .homeDone = homeDone }));
				CHECK(!MayLeave(*one, { .there = false, .groupThere = group, .runs = runs, .homeDone = homeDone }));
			}
		}
	}
}

TEST("crossing home: whom the quest took there it brings home, and the mod does once it no longer can")
{
	const auto book = Sailed();
	const auto one = book.Find(QUEST);
	REQUIRE(one);
	CHECK(one->sailed);
	CHECK(!MayLeave(*one, { .there = true, .runs = true, .carried = true }));
	CHECK(MayLeave(*one, { .there = true, .runs = true }));  // the captain is dead, switched off or elsewhere
	CHECK(MayLeave(*one, { .there = true, .runs = true, .homeDone = true, .carried = true }));  // a friend sailed home first: their talk with the captain is gone
	CHECK(MayLeave(*one, { .there = true, .runs = false }));                   // the quest ended
}

TEST("crossing home: a save and a load keep it, also with the quest over and nothing else known")
{
	for (const auto& before : { Followed(), Sailed() }) {
		Book after;
		REQUIRE(after.Load(before.Save(), Same));
		CHECK(after.All() == before.All());
		CHECK(MayLeave(*after.Find(QUEST), { .there = true }));
		const auto home = WayHome(*after.Find(QUEST), std::nullopt, std::nullopt, Has);
		REQUIRE(home);
		CHECK(*home == DOCK);
	}
}

TEST("crossing home: a missing marker, a missing place and no return spot each leave another way")
{
	auto book = Followed();
	book.Went(QUEST, SHIP);
	const Spot moved{ LAND, 1.0f, 2.0f, 3.0f, 0.0f };
	const Spot town{ Place{ .world = 0x1691D }, 5.0f, 5.0f, 5.0f, 0.0f };
	auto       one = *book.Find(QUEST);
	CHECK(*WayHome(one, moved, town, Has) == moved);         // the marker where it stands now
	CHECK(*WayHome(one, std::nullopt, town, Has) == DOCK);   // gone: where it stood
	one.legs.pop_back();                                     // no way home in the quest at all
	CHECK(*WayHome(one, std::nullopt, town, Has) == SHIP);   // where they left from
	CHECK(MayLeave(one, { .there = true, .runs = true }));
	CHECK(*WayHome(one, std::nullopt, town, [](const Place& a_place) { return a_place != LAND; }) == town);
	one.back = {};
	CHECK(*WayHome(one, std::nullopt, town, Has) == town);
	CHECK(!WayHome(one, std::nullopt, std::nullopt, Has));
}

TEST("crossing home: whom a friend brought there with the quest never begun has it too, and leaves nobody of theirs behind")
{
	CHECK(MustRead(true, false));
	CHECK(!MustRead(false, false));
	CHECK(MustRead(false, true));  // whatever its stage, none among them
	Book book;
	book.Learned(QUEST, Legs());
	REQUIRE(book.Find(QUEST));
	CHECK(MayLeave(*book.Find(QUEST), { .there = true }));
	CHECK(*WayHome(*book.Find(QUEST), std::nullopt, std::nullopt, Has) == DOCK);
	CHECK(ComesAlong(true, true));
	CHECK(ComesAlong(true, false));
	CHECK(ComesAlong(false, false));
	CHECK(!ComesAlong(false, true));  // told to wait somewhere at home
}

TEST("crossing home: a script that can't be read any more, or a marker that is gone, takes nothing away")
{
	auto book = Followed();
	book.Learned(QUEST, {});
	REQUIRE(book.Find(QUEST));
	CHECK(MayLeave(*book.Find(QUEST), { .there = true }));
	auto gone = Legs();
	for (auto& leg : gone) {
		leg.at = {};
		leg.away = false;
	}
	book.Learned(QUEST, gone);
	CHECK(MayLeave(*book.Find(QUEST), { .there = true }));
	CHECK(*WayHome(*book.Find(QUEST), std::nullopt, std::nullopt, Has) == DOCK);
}

TEST("crossing home: a fight that never ends holds nobody for good")
{
	const BringRules::State fights{ .combat = true };
	CHECK(Refuse(fights, { .enemyNear = true, .fight = Seconds{ 10 } }) == Answer::kCombat);
	CHECK(Refuse(fights, { .enemyNear = false, .fight = Seconds{ 10 } }) == Answer::kCame);  // out of their reach
	CHECK(Refuse(fights, { .enemyNear = true, .fight = KEPT_MOST }) == Answer::kCame);       // or after a time
}

TEST("crossing home: controls taken away or a seat hold nobody for good, and what they carry holds nobody at all")
{
	CHECK(Refuse({ .controlsOff = true }, { .held = Seconds{ 5 } }) == Answer::kControls);
	CHECK(Refuse({ .controlsOff = true }, { .held = KEPT_MOST }) == Answer::kCame);
	CHECK(Refuse({ .seating = true }, { .held = Seconds{ 5 } }) == Answer::kBusy);
	CHECK(Refuse({ .seating = true }, { .held = KEPT_MOST }) == Answer::kCame);
	CHECK(Refuse({ .tooEarly = true }, {}) == Answer::kCame);
	CHECK(Refuse({}, {}) == Answer::kCame);
	CHECK(Refuse({ .dead = true }, { .held = KEPT_MOST }) == Answer::kDead);  // the game's own load is their way then
	CHECK(Refuse({ .placeKnown = false }, {}) == Answer::kPlace);
}

TEST("crossing home: once they went out again on their own, the quest's word no longer holds them there")
{
	auto book = Sailed();
	book.Ran(QUEST, HOME);
	book.Went(QUEST, DOCK);
	CHECK(!book.Find(QUEST)->sailed);
	CHECK(book.Find(QUEST)->back == DOCK);
	CHECK(MayLeave(*book.Find(QUEST), { .there = true, .runs = true }));
}

// ---- the way there ----

TEST("crossing out: open once the world has its ship, while one of the group is there and the quest is not home again")
{
	auto book = Followed();
	const Now open{ .groupThere = true, .runs = true };
	CHECK(MayGo(*book.Find(QUEST), open));
	CHECK(!MayGo(*book.Find(QUEST), { .groupThere = false, .runs = true }));
	CHECK(!MayGo(*book.Find(QUEST), { .there = true, .groupThere = true, .runs = true }));
	CHECK(!MayGo(*book.Find(QUEST), { .groupThere = true, .runs = true, .homeDone = true }));
	Book owed;
	owed.Made(QUEST, OUT);
	owed.Learned(QUEST, Legs());
	CHECK(!MayGo(*owed.Find(QUEST), open));  // no ship there yet
}

TEST("crossing out: a question by the ship, a line for everybody else, and never a box in a fight")
{
	CHECK(Offers(true, false, Seconds{ 0 }) == Offer::kAsk);
	CHECK(Offers(true, true, Seconds{ 5 }) == Offer::kWait);
	CHECK(Offers(true, true, OFFER_WAITS) == Offer::kTell);
	CHECK(Offers(false, false, Seconds{ 0 }) == Offer::kTell);
	CHECK(Offers(false, true, Seconds{ 0 }) == Offer::kTell);
}

TEST("crossing out: near is by where the friend stood before the quest moved them")
{
	Leavings friends;
	friends.Look(2, SHIP);
	CHECK(friends.Before(2, ISLAND) == SHIP);  // the stage's word came before their new place
	friends.Look(2, BEACH);
	friends.Look(2, {});
	CHECK(friends.Before(2, ISLAND) == SHIP);
	CHECK(!friends.Before(3, ISLAND).Known());
	auto ours = SHIP;
	ours.x += 2900.0f;
	CHECK(Near(ours, SHIP));
	ours.x += 200.0f;
	CHECK(!Near(ours, SHIP));
	CHECK(!Near(BEACH, SHIP));
	CHECK(!Near({}, {}));
}

// ---- the world's part ----

TEST("crossing world: a friend's stage has it run once, in the order of the stages, and a save between keeps it owed")
{
	Book book;
	book.Made(QUEST, HOME);  // a player who came late: both at once
	book.Made(QUEST, OUT);
	book.Made(QUEST, 60);  // a stage no such function sets
	CHECK(!book.Next());   // not read yet
	Book loaded;
	REQUIRE(loaded.Load(book.Save(), Same));
	loaded.Learned(QUEST, Legs());
	CHECK(loaded.Find(QUEST)->legs.size() == 2);
	REQUIRE(loaded.Next());
	CHECK(loaded.Next()->second.function == "SetSail");
	loaded.Ran(QUEST, OUT);
	REQUIRE(loaded.Next());
	CHECK(loaded.Next()->second.function == "HeadBackHome");
	loaded.Ran(QUEST, HOME);
	CHECK(!loaded.Next());
	loaded.Made(QUEST, OUT);  // heard again
	Book again;
	REQUIRE(again.Load(loaded.Save(), Same));
	CHECK(!again.Next());
}

TEST("crossing world: nothing is run for a quest that takes its player only to places with a way out")
{
	Book book;
	book.Made(QUEST, OUT);
	auto legs = Legs();
	legs.front().away = false;
	book.Learned(QUEST, legs);
	CHECK(book.Find(QUEST)->legs.front().part == Part::kOwed);
	CHECK(!book.Next());
}

TEST("crossing world: our own player's run is the world's, and is not run again")
{
	auto book = Sailed();
	book.Made(QUEST, OUT);
	CHECK(!book.Next());
	CHECK(book.Find(QUEST)->back == SHIP);
	book.Ours(QUEST, HOME, BEACH);
	CHECK(!book.Find(QUEST)->sailed);
	CHECK(book.Find(QUEST)->back == SHIP);
}

TEST("crossing world: a quest with no such function leaves nothing behind")
{
	Book book;
	book.Made(QUEST, 10);
	book.Learned(QUEST, {});
	CHECK(book.All().empty());
}

TEST("crossing world: the sign of an older version is what the function takes away, not what it switches on")
{
	const auto shape = ShapeOf(Sail());
	REQUIRE(shape);
	CHECK(shape->takesOff == std::vector<std::string>{ "::OldShip_var" });
}

TEST("crossing world: a world from an older version is owed it by the sign alone, and what came after it too")
{
	const auto fresh = [] {
		Book book;
		book.Learned(QUEST, Legs());
		return book;
	};
	const auto both = [](std::uint16_t) { return true; };
	const auto none = [](std::uint16_t) { return false; };
	auto       book = fresh();
	book.Older(QUEST, both, none);
	CHECK(!book.Next());  // no sign: nothing
	book.Older(QUEST, none, both);
	CHECK(!book.Next());  // not done
	book.Older(QUEST, both, [](std::uint16_t a_stage) { return a_stage == OUT; });
	REQUIRE(book.Next());
	CHECK(book.Next()->second.stage == OUT);
	book.Ran(QUEST, OUT);  // it takes the old ship away: the way home, done long ago, is to bring it back
	REQUIRE(book.Next());
	CHECK(book.Next()->second.stage == HOME);
	auto ran = Sailed();
	ran.Older(QUEST, [](std::uint16_t a_stage) { return a_stage == OUT; }, both);
	CHECK(!ran.Next());  // our record says it ran
}

TEST("crossing world: a run for the world moves neither our player nor theirs, and one in a fight later")
{
	CHECK(MayMove(true, false, false) == Move::kNever);
	CHECK(MayMove(false, true, false) == Move::kNever);
	CHECK(MayMove(false, true, true) == Move::kNever);
	CHECK(MayMove(false, false, true) == Move::kLater);
	CHECK(MayMove(false, false, false) == Move::kMade);
	const auto book = Followed();
	CHECK(book.IsLeg(QUEST, "setsail"));
	CHECK(!book.IsLeg(QUEST, "Fragment_10"));
	CHECK(!book.IsLeg(QUEST + 1, "SetSail"));
}

TEST("crossing world: a co-save that is cut short or broken gives an empty book, and one of a mod gone leaves its quest out")
{
	const auto bytes = Sailed().Save();
	for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
		Book book;
		CHECK(!book.Load({ bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut) }, Same));
		CHECK(book.All().empty());
	}
	Book book;
	CHECK(book.Load(bytes, [](std::uint32_t) { return 0u; }));
	CHECK(book.All().empty());
	auto odd = Followed();
	odd.Went(QUEST, { LAND, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f });
	CHECK(book.Load(odd.Save(), Same));
	CHECK(!book.Find(QUEST)->back.Known());
	CHECK(!book.Load(std::vector<std::uint8_t>(4, 0xFF), Same));
}

// ---- its shape ----

TEST("crossing shape: a function that moves the player to a marker of its own and sets a stage of its own quest")
{
	const auto shape = ShapeOf(Sail());
	REQUIRE(shape);
	CHECK((*shape == Shape{ "SetSail", OUT, "::There_var", { "::Captain_var", "::Ship_var" }, { "::Mate_var" } }));

	auto cast = Sail();  // the player by way of a variable of another type
	cast.code[5] = Method("MoveTo", "::temp3", "::NoneVar", { "::There_var" });
	cast.code.insert(cast.code.begin() + 5, PexRead::Instruction{ .op = PexRead::kCast, .args = { "::temp3", "::temp1" } });
	CHECK(ShapeOf(cast));
}

TEST("crossing shape: a stage's fragment, an event, another's move, another quest's stage and one not fixed are none")
{
	const auto with = [](auto a_change) {
		auto f = Sail();
		a_change(f);
		return ShapeOf(f).has_value();
	};
	CHECK(with([](auto&) {}));
	CHECK(!with([](auto& a_f) { a_f.name = "Fragment_10"; }));
	CHECK(!with([](auto& a_f) { a_f.name = "OnInit"; }));
	CHECK(!with([](auto& a_f) { a_f.params.push_back({ "akWho", "Actor" }); }));
	CHECK(!with([](auto& a_f) { a_f.state = "busy"; }));
	CHECK(!with([](auto& a_f) { a_f.code[4] = Method("GetReference", "::Mate_var", "::temp1"); }));  // not the player
	CHECK(!with([](auto& a_f) { a_f.code.back().args[1] = "::OtherQuest_var"; }));
	CHECK(!with([](auto& a_f) { a_f.code.back().numbers[3] = -1; }));
	CHECK(!with([](auto& a_f) { a_f.code.push_back(a_f.code.back()); }));  // two stages: which one is it
	CHECK(!with([](auto& a_f) { a_f.code[5].args[3] = "::temp9"; }));      // to a place it does not hold
}

// ---- the landings ----

TEST("landing: a friend who was elsewhere may go after its rider, and nobody else's visit to that world opens it")
{
	const auto& skuldafn = *LandingOf("mq303");
	const auto& miraak = *LandingOf("DLC2MQ06");
	CHECK(!LandingOf("MS10"));
	CHECK(MayGo(skuldafn, { .groupThere = true }));                   // their own quest far behind it, too
	CHECK(!MayGo(miraak, { .groupThere = true, .runs = true }));      // a friend reads another Black Book near by
	CHECK(MayGo(miraak, { .groupThere = true, .offered = true, .runs = true }));
	CHECK(MayGo(miraak, { .groupThere = true, .reached = true, .runs = true }));
	for (const auto& one : LANDINGS) {
		CHECK(!MayGo(one, { .there = true, .groupThere = true, .offered = true, .reached = true, .runs = true }));
		CHECK(!MayGo(one, { .groupThere = true, .offered = true, .reached = true, .over = true }));
		CHECK(!MayGo(one, {}));
		CHECK(!MayGo(one, { .offered = true, .runs = true }));        // the friend is gone, and our quest is not there
		CHECK(MayGo(one, { .reached = true, .runs = true }));         // BREAK: our own quest goes on there, and no dragon flies twice
		CHECK((one.before < one.stage && one.stage < one.over));
	}
}

TEST("landing: home from Skuldafn for whoever a friend brought, whatever the friend, the quest and the session do")
{
	const auto& one = *LandingOf("MQ303");
	for (const bool friendThere : { false, true }) {
		for (const bool runs : { false, true }) {
			for (const bool over : { false, true }) {
				CHECK(MayLeave(one, { .there = true, .groupThere = friendThere, .reached = true, .runs = runs, .over = over, .brought = true }));
			}
		}
	}
	CHECK(!MayLeave(one, { .there = true, .reached = true, .runs = true }));  // who flew there goes on through the portal
	CHECK(MayLeave(one, { .there = true, .reached = true, .over = true }));
	CHECK(!MayLeave(one, { .brought = true }));
	CHECK(!MayLeave(*LandingOf("DLC2MQ06"), { .there = true, .brought = true }));  // by his book
}

TEST("landing: the way home leads where our player left from, after a save and a load too, and else to any place they know")
{
	const Spot  at{ { .world = 0x278DD }, 1.0f, 2.0f, 3.0f, 0.0f };
	const Spot  map{ LAND, 9.0f, 9.0f, 9.0f, 0.0f };
	Book        book;
	book.Made(0x46EF0, 55);  // a stage noted before its scripts were read
	book.Land(0x46EF0, 60, 0x4DE49, at);
	book.Went(0x46EF0, SHIP);
	CHECK(!book.Next().has_value());  // nothing of it is to be run
	book.Learned(0x46EF0, {});        // its scripts hold no such function
	Book loaded;
	REQUIRE(loaded.Load(book.Save(), Same));
	const auto one = loaded.Find(0x46EF0);
	REQUIRE(one);
	REQUIRE(one->Out());
	CHECK(one->Out()->at == at);
	CHECK(!one->sailed);
	CHECK(WayHome(*one, std::nullopt, map, Has) == SHIP);
	CHECK(!loaded.IsLeg(0x46EF0, ""));

	Book bare;  // brought by a version that did not keep where from
	bare.Land(0x46EF0, 60, 0x4DE49, at);
	CHECK(WayHome(*bare.Find(0x46EF0), std::nullopt, map, Has) == map);
	Book none;
	none.Land(0x46EF0, 60, 0x4DE49, {});
	CHECK(!none.Find(0x46EF0));
}

TEST("landing: a follower who stayed behind is fetched once our player is out, whichever way led there, and nobody else is moved")
{
	const LeftNow out{ .ours = true, .out = true, .free = true };
	CHECK(OfLeft(out) == Left::kFetch);
	const auto with = [&](auto a_change) {
		auto now = out;
		a_change(now);
		return OfLeft(now);
	};
	CHECK(with([](LeftNow& a) { a.out = false; }) == Left::kKeep);  // there still, or in Sovngarde
	CHECK(with([](LeftNow& a) { a.out = a.ours = false; }) == Left::kKeep);
	CHECK(with([](LeftNow& a) { a.free = false; }) == Left::kKeep);  // a fight first
	CHECK(with([](LeftNow& a) { a.here = true; }) == Left::kForget);
	CHECK(with([](LeftNow& a) { a.waits = true; }) == Left::kForget);
	CHECK(with([](LeftNow& a) { a.ours = false; }) == Left::kForget);  // dismissed or dead
	CHECK(with([](LeftNow& a) { a.friends = a.waits = true; }) == Left::kKeep);  // waits for the friend's sake
}

TEST("landing: who stayed behind is kept over a save, and a save of a version without them reads as before")
{
	auto       book = Sailed();
	const auto before = book.Save();
	book.Leave({ 0, 0xA2C94, 0x1348E });
	const auto bytes = book.Save();
	CHECK(bytes.size() == before.size() + 12);
	Book loaded;
	REQUIRE(loaded.Load(bytes, Same));
	CHECK((loaded.LeftBehind() == std::set<std::uint32_t>{ 0xA2C94, 0x1348E }));
	CHECK(loaded.All().size() == book.All().size());
	loaded.Settled(0x1348E);
	CHECK(loaded.LeftBehind().size() == 1);
	REQUIRE(loaded.Load(before, Same));
	CHECK(loaded.LeftBehind().empty());
	CHECK(!loaded.Load({ bytes.begin(), bytes.end() - 4 }, Same));
	REQUIRE(loaded.Load(bytes, [](std::uint32_t a_id) { return a_id == 0xA2C94 ? 0u : a_id; }));  // a mod's, gone
	CHECK(loaded.LeftBehind() == std::set<std::uint32_t>{ 0x1348E });
	Book alone;  // nothing else in the book
	alone.Leave({ 7 });
	REQUIRE(loaded.Load(alone.Save(), Same));
	CHECK(loaded.LeftBehind().contains(7));
	loaded.Clear();
	CHECK(loaded.LeftBehind().empty());
}

// ---- the game's side, read from its source ----

TEST("landing wiring: a friend's word is heard before it is judged, and every move of the mod's keeps where from")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file)); };
	{
		// BREAK: MQ303's scripts have no move the search finds, so the stage that lands a friend was dropped before it was looked at
		const auto all = read("game/Crossings.cpp");
		const auto made = all.find("void Made(");
		REQUIRE(made != std::string::npos);
		CHECK(all.find("LandingOf(EditorId(quest))", made) < all.find("it->second.empty()", made));
	}
	const auto quests = read("game/QuestSync.cpp");
	const auto heard = quests.find("Crossings::Heard(entry.questId, entry.index, a_batch.playerId);");
	REQUIRE(heard != std::string::npos);
	CHECK(heard < quests.find("maker.Add(entry, a_batch.playerId, now, nearAtStep);"));
	CHECK(read("game/Bring.cpp").contains("Crossings::BeforeMove(a_spot.cell, a_spot.world, a_spot.x, a_spot.y);"));
	CHECK(read("game/Crossings.cpp").contains("Apocrypha::BeforeMove();"));
}

TEST("crossing wiring: the way home is looked after alone too, and a load, a save, a new world and a friend's stage all reach it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file)); };
	const auto session = read("net/Session.cpp");
	const auto frame = session.find("Crossings::Frame();");
	REQUIRE(frame != std::string::npos);
	const auto alone = session.find("if (!client) {", session.find("const bool opening = NewGame::Look();"));
	REQUIRE(alone != std::string::npos);
	CHECK(frame < alone);  // before a tick with no session returns
	const auto main = read("main.cpp");
	for (const char* call : { "Crossings::AfterLoad();", "Crossings::RevertCoSave();", "Crossings::WriteCoSave(a_intf);", "Crossings::ReadCoSave(a_intf, version, length);" }) {
		CHECK(main.contains(call));
	}
	CHECK(read("game/QuestSync.cpp").contains("Crossings::Made(a_entry.questId, a_entry.index, a_reporter);"));
	const auto keeps = read("game/Keeps.cpp");
	const auto ours = keeps.find("return Crossings::MayMove(");
	const auto held = keeps.find("JudgeHold(*a_asked.hold");
	REQUIRE(ours != std::string::npos);
	CHECK(ours < held);  // the run for the world is asked first
	CHECK(keeps.contains("Crossings::MovedOurs("));
	CHECK(keeps.contains("Crossings::SetStage("));
}
