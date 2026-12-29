#include "Test.h"

#include "game/CharacterCalls.h"
#include "game/KeepRules.h"
#include "game/QuestRules.h"
#include "SourceTree.h"

#include <algorithm>

// What a stage another player set may take from our player (docs/DESIGN.md, "What a friend's stage never takes"): the
// rules of src/game/KeepRules.h. The hooks that ask them (src/game/Keeps.cpp) run in a game only.

using namespace KeepRules;

namespace
{
	constexpr std::uint32_t ELDER = 0x0200352A, NIRNROOT = 0x000B7E2B, GOLD = 0xF, OTHER = 0x100;
	const Clock::time_point T0 = Clock::time_point{} + std::chrono::hours{ 1 };

	Taking Take(bool a_session, std::uint32_t a_item, int a_count, bool a_thing = false)
	{
		return { a_session, a_item == GOLD, a_thing, ELDER, a_item, a_count };
	}
}

TEST("keep rules: a friend's stage takes no gold and nothing of ours the quest did not give; our own takes what it always took")
{
	Ledger ledger;
	CHECK(MayTake(ledger, Take(true, GOLD, 2000)) == 0);
	CHECK(MayTake(ledger, Take(true, NIRNROOT, 30)) == 0);
	CHECK(MayTake(ledger, Take(false, GOLD, 2000)) == 2000);
	CHECK(MayTake(ledger, Take(false, NIRNROOT, 30)) == 30);
	CHECK(MayTake(ledger, Take(true, NIRNROOT, 1, true)) == 1);  // the quest's own thing: a letter, a key it named
}

TEST("keep rules: what the quest gave it takes back, once, and gold not even then")
{
	Ledger ledger;
	ledger.Give(ELDER, Kind::kItem, NIRNROOT, 5);
	ledger.Give(ELDER, Kind::kItem, GOLD, 100);
	ledger.Give(OTHER, Kind::kItem, NIRNROOT, 50);  // another quest's gift is no claim of this one
	CHECK(MayTake(ledger, Take(true, NIRNROOT, 8)) == 5);
	CHECK(MayTake(ledger, Take(true, NIRNROOT, 8)) == 0);
	CHECK(MayTake(ledger, Take(true, GOLD, 100)) == 0);
	CHECK(ledger.Holds(OTHER, Kind::kItem, NIRNROOT) == 50);
	// taken by our own stage, it is off the ledger too
	ledger.Give(ELDER, Kind::kItem, NIRNROOT, 5);
	CHECK(MayTake(ledger, Take(false, NIRNROOT, 5)) == 5);
	CHECK(MayTake(ledger, Take(true, NIRNROOT, 5)) == 0);
}

TEST("keep rules: a friend's stage lowers a value only as far as the quest raised it")
{
	Ledger        ledger;
	constexpr auto SOULS = ValueId("DragonSouls");
	CHECK(ValueId("dragonsouls") == SOULS);
	CHECK(ValueId("Health") != SOULS);
	CHECK(MayChange(ledger, true, ELDER, SOULS, -12.0f) == 0.0f);
	CHECK(MayChange(ledger, false, ELDER, SOULS, -12.0f) == -12.0f);
	CHECK(MayChange(ledger, true, ELDER, SOULS, 3.0f) == 3.0f);
	CHECK(MayChange(ledger, true, ELDER, SOULS, -12.0f) == -3.0f);
	CHECK(MayChange(ledger, true, ELDER, SOULS, -12.0f) == 0.0f);
	CHECK(MayChange(ledger, true, ELDER, SOULS, 0.5f) == 0.5f);
	CHECK(MayChange(ledger, true, ELDER, SOULS, -0.5f) == -0.5f);  // a fraction the quest gave is its to take, no more
}

TEST("keep rules: a friend's stage puts no curse on our player; a gift, a spell to cast and a mixed blessing are given")
{
	CHECK(!MayAddSpell(true, true, 7, 7));  // Serana's soul trap: seven effects, all harm
	CHECK(MayAddSpell(false, true, 7, 7));  // our own choice
	CHECK(MayAddSpell(true, true, 0, 1));
	CHECK(MayAddSpell(true, true, 1, 2));
	CHECK(MayAddSpell(true, false, 3, 3));  // it harms who it is cast at
	CHECK(MayAddSpell(true, true, 0, 0));
}

TEST("keep rules: the ledger is saved whole and holds a bounded number of rows")
{
	Ledger ledger;
	ledger.Give(ELDER, Kind::kItem, NIRNROOT, 5);
	ledger.Give(ELDER, Kind::kValue, ValueId("DragonSouls"), 2);
	ledger.Give(0, Kind::kItem, NIRNROOT, 5);
	ledger.Give(ELDER, Kind::kItem, 0, 5);
	ledger.Give(ELDER, Kind::kItem, GOLD, -5);
	Ledger loaded;
	loaded.Give(OTHER, Kind::kItem, GOLD, 9);  // the world before the load
	loaded.Load(ledger.Rows());
	CHECK(loaded.Size() == std::size_t{ 2 });
	CHECK(loaded.Holds(ELDER, Kind::kItem, NIRNROOT) == 5);
	CHECK(loaded.Holds(ELDER, Kind::kValue, ValueId("DragonSouls")) == 2);
	CHECK(loaded.Holds(OTHER, Kind::kItem, GOLD) == 0);
	for (std::uint32_t i = 1; i <= MAX_LEDGER + 10; ++i) {
		loaded.Give(OTHER, Kind::kItem, i, 1);
	}
	CHECK(loaded.Size() == MAX_LEDGER);
}

TEST("keep marks: only a stage made for the session, or a start-up stage of a quest started for it, and only for a while")
{
	Marks marks;
	marks.Stage(ELDER, 25, T0);
	CHECK(marks.OfSession(ELDER, 25, false, T0 + 1s));
	CHECK(!marks.OfSession(ELDER, 30, false, T0 + 1s));
	CHECK(!marks.OfSession(OTHER, 25, false, T0 + 1s));
	CHECK(!marks.OfSession(ELDER, 25, false, T0 + MADE_FOR + 1s));
	marks.Start(ELDER, T0);
	CHECK(marks.OfSession(ELDER, 0, true, T0 + 1s));
	CHECK(!marks.OfSession(ELDER, 10, false, T0 + 1s));  // our player went on in it by themselves
	CHECK(!marks.OfSession(ELDER, 0, true, T0 + MADE_FOR + 1s));
}

TEST("keep marks: a fragment is the session's until our own player's stage runs it; names are the same in any case")
{
	Marks marks;
	marks.Fragment(ELDER, "Fragment_7", Whose::kSession);
	CHECK(marks.Runs(ELDER, "fragment_7") == Whose::kSession);
	CHECK(marks.Runs(ELDER, "Fragment_8") == Whose::kOurs);
	CHECK(marks.Runs(OTHER, "Fragment_7") == Whose::kOurs);
	marks.Fragment(ELDER, "FRAGMENT_7", Whose::kOurs);
	CHECK(marks.Runs(ELDER, "Fragment_7") == Whose::kOurs);
	marks.Fragment(ELDER, "Fragment_7", Whose::kSession);
	marks.Clear();
	CHECK(marks.Runs(ELDER, "Fragment_7") == Whose::kOurs);
}

TEST("keep marks: what a scene does is the session's when the session's fragment started it, until our own player's does")
{
	constexpr std::uint32_t SCENE = 0x0200E885;
	Marks                   marks;
	CHECK(marks.PlaysScene(SCENE) == Whose::kOurs);
	marks.Scene(SCENE, Whose::kSession);
	CHECK(marks.PlaysScene(SCENE) == Whose::kSession);
	CHECK(marks.PlaysScene(SCENE + 1) == Whose::kOurs);
	CHECK(marks.PlaysScene(0) == Whose::kOurs);
	marks.Scene(SCENE, Whose::kOurs);
	CHECK(marks.PlaysScene(SCENE) == Whose::kOurs);
	marks.Scene(SCENE, Whose::kSession);
	marks.Clear();
	CHECK(marks.PlaysScene(SCENE) == Whose::kOurs);
}

TEST("keep past: a story quest finished before us is told from one a friend plays now, and gives only what the story needs")
{
	Marks marks;
	marks.Stage(ELDER, 25, T0, Whose::kPast);
	marks.Stage(OTHER, 25, T0);
	CHECK(marks.WhoseStage(ELDER, 25, false, T0 + 1s) == Whose::kPast);
	CHECK(marks.WhoseStage(OTHER, 25, false, T0 + 1s) == Whose::kSession);
	CHECK(marks.WhoseStage(ELDER, 30, false, T0 + 1s) == Whose::kOurs);
	marks.Start(ELDER, T0, Whose::kPast);
	CHECK(marks.WhoseStage(ELDER, 0, true, T0 + 1s) == Whose::kPast);
	CHECK(marks.StartedByPast(ELDER, T0 + KeepRules::MADE_FOR));
	CHECK(!marks.StartedByPast(ELDER, T0 + KeepRules::MADE_FOR + 1ms));  // our player's own start, later
	CHECK(!marks.StartedByPast(OTHER, T0 + 1s));
	marks.OurStart(ELDER);  // our player's own script starts it meanwhile: it gives what it gives
	CHECK(!marks.StartedByPast(ELDER, T0 + 1s));
	CHECK(marks.WhoseStage(ELDER, 0, true, T0 + 1s) == Whose::kOurs);
	marks.Start(OTHER, T0);  // for what a friend plays now
	CHECK(!marks.StartedByPast(OTHER, T0 + 1s));
	marks.Fragment(ELDER, "Fragment_7", Whose::kPast);
	CHECK(marks.Runs(ELDER, "Fragment_7") == Whose::kPast);
	marks.Scene(ELDER, Whose::kPast);
	CHECK(marks.PlaysScene(ELDER) == Whose::kPast);
	CHECK(MaySetRace(Whose::kOurs));
	CHECK(!MaySetRace(Whose::kSession));
	CHECK(!MaySetRace(Whose::kPast));
	CHECK(PastGives(0x000990DF));  // the key to Delphine's secret room
	CHECK(!PastGives(0x000139BD));
	CHECK(!PastGives(0));
}

TEST("keep rules: a friend's stage does not begin a quest that each player plays for themselves")
{
	// Harkon's lesson as its record has it: DLC1VQ02 40 sets its stage 10
	const bool lesson = QuestRules::OnlyItsPlayerBegins({ .type = 6, .editorId = "DLC1VampireTutorial" });
	CHECK(lesson);
	CHECK(MayBegin(Whose::kOurs, lesson, false));  // our player was bitten
	CHECK(!MayBegin(Whose::kSession, lesson, false));
	CHECK(!MayBegin(Whose::kPast, lesson, false));
	CHECK(MayBegin(Whose::kSession, lesson, true));  // one that runs here goes on, and ends (MQ102 160 sets MQ102A 200)
	CHECK(MayBegin(Whose::kPast, lesson, true));
	// what 180 begins next is the session's, and comes
	const bool next = QuestRules::OnlyItsPlayerBegins({ .type = 10, .editorId = "DLC1VampireBaseIntro" });
	CHECK(!next);
	CHECK(MayBegin(Whose::kSession, next, false));
	CHECK(MayBegin(Whose::kPast, next, false));
}

// MQ102's start-up stage 5 sets MQ00 5, which starts HousePurchase: nothing else in the game does.
TEST("keep rules: the stewards' offer of a house begins with a story made here, and stays each player's own")
{
	const QuestRules::Facts offer{ .type = 6, .flags = 0x0008, .editorId = "HousePurchase", .objective = true, .told = true };  // as its record has it
	CHECK(QuestRules::Classify(offer) == QuestRules::Class::kOwn);
	const bool own = QuestRules::OnlyItsPlayerBegins(offer);
	CHECK(MayBegin(Whose::kPast, own, false));
	CHECK(MayBegin(Whose::kSession, own, false));
	CHECK(MayBegin(Whose::kOurs, own, false));
	// it is the only one of the list that does
	for (const auto& quest : QuestRules::OWN_QUESTS) {
		CHECK(quest.offers == (quest.editorId == "HousePurchase"));
		CHECK(quest.offers == !quest.with.empty());  // the stage it is due after (OfferStarter)
	}
}

TEST("keep rules: an offer the story begins is begun here once our game is past its stage and did not begin it")
{
	using Offers = QuestRules::OfferStarter;
	const auto at = [](int a_s) { return std::chrono::steady_clock::time_point{} + std::chrono::hours{ 1 } + std::chrono::seconds{ a_s }; };
	Offers offers;
	CHECK(!offers.Next("HousePurchase", false, false, at(0)));    // the story is not there yet
	CHECK(!offers.Next("HousePurchase", false, false, at(100)));
	CHECK(!offers.Next("HousePurchase", true, false, at(101)));   // the game's own scripts come first
	CHECK(!offers.Next("HousePurchase", true, false, at(115)));
	CHECK(offers.Next("HousePurchase", true, false, at(116)));
	CHECK(!offers.Next("HousePurchase", true, false, at(117)));   // refused: again in a minute, three times in all
	CHECK(offers.Next("HousePurchase", true, false, at(176)));
	CHECK(offers.Next("HousePurchase", true, false, at(236)));
	CHECK(!offers.Next("HousePurchase", true, false, at(1000)));
	offers.Clear();
	CHECK(!offers.Next("HousePurchase", true, false, at(1001)));
	CHECK(!offers.Next("HousePurchase", true, true, at(1005)));   // the game did it, or it ran before
	CHECK(!offers.Next("HousePurchase", true, true, at(1100)));
}

// It is a friend's game that needs it, and one whose story ended in an earlier session has the quest's end alone.
TEST("keep rules: the offer's stage is read from this game, or the end of its quest")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("offers.Next(own.editorId, StageDone(with, own.withStage) || with->IsCompleted(), ran, a_now)"));
	const auto call = code.find("StepOffers(now);");
	REQUIRE(call != std::string::npos);
	const auto gate = code.rfind("if (", call);
	REQUIRE(gate != std::string::npos);
	CHECK(code.substr(gate).starts_with("if (!host && !busy) {"));
}

TEST("keep rules: the night the blood font begins is its drinker's own")
{
	const QuestRules::Facts night{ .type = 0, .editorId = "C03Rampage" };
	CHECK(QuestRules::OnlyItsPlayerBegins(night));
	CHECK(!MayBegin(ByFriendsUse(true), QuestRules::OnlyItsPlayerBegins(night), false));
	CHECK(MayBegin(Whose::kOurs, QuestRules::OnlyItsPlayerBegins(night), false));
	CHECK(!QuestRules::OnlyItsPlayerBegins({ .type = 0, .editorId = "C03AelaRadiantKicker" }));  // the game's machinery goes on
}

TEST("keep rules: what a line of our own talk does is ours, though a stage of the session's has a fragment of that name")
{
	Marks marks;
	marks.Fragment(0x1F251, "Fragment_0", { Whose::kSession });
	CHECK(marks.Of(false, 0, 0x1F251, "Fragment_0") == Whose::kSession);
	CHECK(marks.Of(true, 0, 0x1F251, "Fragment_0") == Whose::kOurs);  // the purchase takes its gold
	marks.Scene(0xA6F59, { Whose::kSession });
	CHECK(marks.Of(false, 0xA6F59, 0x1F251, "Fragment_1") == Whose::kSession);
	CHECK(marks.Of(false, 0xA6F5A, 0x1F251, "Fragment_0") == Whose::kOurs);
}

TEST("keep rules: what a friend's use of an object begins is the session's, and moves our player only beside it")
{
	const auto beside = ByFriendsUse(true);
	CHECK(beside == Whose::kSession);
	CHECK(!beside.away);
	const auto elsewhere = ByFriendsUse(false);
	CHECK(elsewhere == Whose::kSession);
	CHECK(elsewhere.away);
	CHECK(!MaySetRace(beside));
	CHECK(!MayBegin(beside, true, false));  // a quest each player plays for themselves
	CHECK(MayBegin(beside, false, false));  // everybody's
	CHECK(MayAddSpellByFriend(true));
	CHECK(!MayAddSpellByFriend(false));

	Marks marks;  // a stage and a scene such a run starts, down to their fragments
	marks.Stage(0x10, 20, T0, beside);
	CHECK(marks.WhoseStage(0x10, 20, false, T0) == Whose::kSession);
	marks.Scene(0x20, beside);
	CHECK(marks.PlaysScene(0x20) == Whose::kSession);
}

// The rule is asked before the call is noted as the session's and made, for a stage set and for a start.
TEST("keep rules: the script engine's calls ask whether a quest may begin")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Keeps.cpp"));
	const auto whose = code.find("if (const auto whose = WhoseRun(origin, a_stack.stackID); whose != KeepRules::Whose::kOurs) {");
	REQUIRE(whose != std::string::npos);
	const auto asked = code.find("if (!KeepRules::MayBegin(whose, QuestSync::OnlyItsPlayerBegins(quest), quest->IsEnabled())) {", whose);
	REQUIRE(asked != std::string::npos);
	const auto refused = code.find("return false;", asked);
	const auto noted = code.find("marks.Stage(quest->GetFormID()", whose);
	REQUIRE(noted != std::string::npos);
	CHECK(asked < refused);
	CHECK(refused < noted);
	const auto branch = code.rfind("if (a_asked.act == ", whose);
	REQUIRE(branch != std::string::npos);
	CHECK(code.substr(branch).starts_with("if (a_asked.act == Act::kSetStage || a_asked.act == Act::kStartQuest) {"));
}

TEST("keep calls: the scan's list holds both gifts of vampire blood and the script that makes a vampire")
{
	const auto has = [](std::string_view a_script, std::string_view a_function) {
		return std::ranges::any_of(CHARACTER_CALLS, [&](const auto& a_row) { return a_row.script == a_script && a_row.function == a_function; });
	};
	CHECK(has("DLC1VampireTurnScript", "ReceiveHarkonsGift"));
	CHECK(has("DLC1VampireTurnScript", "ReceiveSeranasGift"));
	CHECK(has("PlayerVampireQuestScript", "VampireChange"));
	CHECK(!has("PlayerVampireQuestScript", "VampireFeed"));
}

namespace
{
	const Looked WHOLE{ .installed = true, .looked = true };
	const Looked UNLINKED{ .installed = true, .looked = true, .unlinked = { "Actor.SetRace", "Game.FastTravel" } };
	const Looked LOST{ .installed = true, .looked = true, .lost = { "Debug.CenterOnCell", "Game.FastTravel" } };
}

TEST("keeps: a script not linked yet is waited for; a linked one that lacks the function, or hooks not in, is final, and each says which")
{
	CHECK(GuardOf(WHOLE) == Guard::kWhole);
	CHECK(WhyNot(WHOLE).empty());
	CHECK(GuardOf(Looked{ .installed = true }) == Guard::kWaits);  // not looked at yet
	CHECK(!WhyNot(Looked{ .installed = true }).empty());
	CHECK(GuardOf(UNLINKED) == Guard::kWaits);
	CHECK(GuardOf(LOST) == Guard::kBroken);
	CHECK(GuardOf(Looked{}) == Guard::kBroken);
	CHECK(!WhyNot(Looked{}).empty());
	auto both = LOST;
	both.unlinked = { "Actor.SetRace" };
	CHECK(GuardOf(both) == Guard::kBroken);
	for (const auto name : { "Debug.CenterOnCell", "Game.FastTravel" }) {
		CHECK(WhyNot(LOST).find(name) != std::string::npos);
	}
	for (const auto name : { "Actor.SetRace", "Game.FastTravel" }) {
		CHECK(WhyNot(UNLINKED).find(name) != std::string::npos);
	}
}

TEST("keeps: a guard that waits shares nothing for the moment, is asked again, and settles; only a broken one lasts the session")
{
	GuardWatch watch;
	CHECK(watch.Shares());
	CHECK(!watch.News());
	watch.See(UNLINKED);
	CHECK(!watch.Shares());
	CHECK(watch.News() == Guard::kWaits);
	CHECK(!watch.News());
	CHECK(watch.AskNow(UNLINKED, T0));
	CHECK(!watch.AskNow(UNLINKED, T0 + GUARD_AGAIN / 2));
	CHECK(watch.AskNow(UNLINKED, T0 + GUARD_AGAIN));
	watch.See(UNLINKED);
	CHECK(!watch.News());  // nothing new
	watch.See(WHOLE);
	CHECK(watch.Shares());
	CHECK(watch.News() == Guard::kWhole);
	CHECK(!watch.AskNow(WHOLE, T0 + 10 * GUARD_AGAIN));

	CHECK(watch.AskNow(UNLINKED, T0 + 10 * GUARD_AGAIN));  // a load makes the scripts anew
	watch.See(UNLINKED);
	CHECK(watch.News() == Guard::kWaits);
	watch.See(LOST);
	CHECK(watch.News() == Guard::kBroken);
	CHECK(watch.Why().find("Debug.CenterOnCell") != std::string::npos);
	watch.See(WHOLE);
	CHECK(!watch.Shares());
	CHECK(!watch.News());
	CHECK(!watch.AskNow(UNLINKED, T0 + 20 * GUARD_AGAIN));
	watch.EndSession();
	CHECK(watch.Shares());
	watch.See(WHOLE);
	CHECK(watch.Shares());
}

TEST("keeps: a guard that waits a minute in the world is told of once and looked at less often; loading screens do not count, and a late find still shares")
{
	GuardWatch watch;
	auto       now = T0;
	const auto frames = [&](std::chrono::seconds a_for, bool a_inWorld) {
		for (const auto end = now + a_for; now < end;) {
			now += std::chrono::milliseconds{ 500 };
			watch.Tick(a_inWorld, now);
		}
	};
	watch.Tick(true, now);
	watch.See(UNLINKED);
	frames(std::chrono::seconds{ 40 }, true);
	CHECK(!watch.TellPlayer());
	frames(std::chrono::seconds{ 300 }, false);  // a loading screen, the main menu
	CHECK(!watch.TellPlayer());
	frames(std::chrono::seconds{ 19 }, true);
	CHECK(!watch.TellPlayer());
	CHECK(watch.AskNow(UNLINKED, now));
	CHECK(watch.AskNow(UNLINKED, now + GUARD_AGAIN));
	frames(std::chrono::seconds{ 3 }, true);
	CHECK(watch.TellPlayer());
	CHECK(!watch.TellPlayer());
	CHECK(!watch.AskNow(UNLINKED, now));  // 3 s after the last look
	frames(std::chrono::seconds{ 3 }, true);
	CHECK(watch.AskNow(UNLINKED, now));
	CHECK(!watch.AskNow(UNLINKED, now + GUARD_AGAIN_LONG / 2));
	CHECK(watch.AskNow(UNLINKED, now + GUARD_AGAIN_LONG));
	watch.See(WHOLE);
	CHECK(watch.Shares());
	CHECK(watch.News() == Guard::kWhole);
	watch.See(LOST);
	CHECK(!watch.TellPlayer());  // told already in this session
	watch.EndSession();
	watch.See(LOST);
	CHECK(watch.TellPlayer());
	CHECK(!watch.TellPlayer());
}

TEST("keeps: the balcony's fight does not begin once its story is past it, and one that runs then is ended")
{
	using KeepRules::MayBeginFight;
	using KeepRules::EndsFight;
	CHECK(MayBeginFight("DLC1_BF_DunTempleQST", false));
	CHECK(!MayBeginFight("DLC1_BF_DunTempleQST", true));  // its waves were a friend's: they would never be counted
	CHECK(MayBeginFight("DLC1VQ07", true));
	CHECK(EndsFight(true, true, false));    // also with nobody loading a save: a friend was done while ours went on
	CHECK(!EndsFight(false, true, false));  // our player's own fight
	CHECK(!EndsFight(true, false, false));
	CHECK(!EndsFight(true, true, true));    // won: it ends by itself, and the story turns travel on
}

TEST("keeps: the hall before the balcony is opened where its fight was not won here, and by the fight's own end where it was")
{
	using KeepRules::OpensHall;
	CHECK(OpensHall(true, false, true, true));
	CHECK(!OpensHall(false, false, true, true));  // the fight is still to come
	CHECK(!OpensHall(true, true, true, true));    // its own end is at it: the roof goes last there
	CHECK(!OpensHall(true, false, false, true));  // once
	CHECK(!OpensHall(true, false, true, false));  // what remains of it must play its animation, which needs it drawn
	const auto& off = KeepRules::BALCONY_OFF;
	CHECK(std::ranges::find(off, KeepRules::BALCONY_TRIGGER) != off.end());
	CHECK(std::ranges::find(off, KeepRules::BALCONY_REMAINS) == off.end());  // it stays, open
	CHECK(std::ranges::find(off, 0x00505Fu) == off.end());                   // the bow's pedestal: the story may have raised it
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("Keeps::BalconyFrame();"));  // not from a session's tick: who plays alone is shut out as well
	const auto keeps = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Keeps.cpp"));
	const auto plays = keeps.find("if (!remains->NotifyAnimationGraph(RE::BSFixedString{ \"Stage2\" })) {");
	REQUIRE(plays != std::string::npos);
	CHECK(plays < keeps.find("Disable(roof);"));  // asked before the roof goes
}

TEST("keeps: the balcony turns fast travel off for its fight, and never once its story is past it")
{
	using KeepRules::MaySetTravel;
	using KeepRules::OfBalcony;
	CHECK(OfBalcony("DLC1_BF_DunTempleQST", 0));
	CHECK(OfBalcony("", 0x020144EF));
	CHECK(!OfBalcony("", 0));
	CHECK(!OfBalcony("DLC1VQ07", 0));  // its own 140 turns it off and on again, ten seconds later
	CHECK(!OfBalcony("", 0x020144EE));
	CHECK(MaySetTravel(false, true, false));   // our player's own fight
	CHECK(!MaySetTravel(false, true, true));   // a friend was there first
	CHECK(MaySetTravel(true, true, true));
	CHECK(MaySetTravel(false, false, true));   // any other place's
}

// A real achievement can't be taken back, and a player's own must never be kept from them: the block is a test's alone, sits at
// the game's one way out, and says it is there only by what is in the game's table.
TEST("achievements: kept out only by the test command, at the one way out, and said so by the game's table")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Keeps.cpp"));
	const auto count = [&](std::string_view a_text) {
		std::size_t found = 0;
		for (auto at = code.find(a_text); at != std::string::npos; at = code.find(a_text, at + 1)) {
			++found;
		}
		return found;
	};
	const auto command = code.find("if (a_args == \"awards off\") {");
	REQUIRE(command != std::string::npos);
	const auto body = code.substr(command, code.find("\n\t\t}\n", command) - command);
	CHECK(body.contains("VtableHook::Slot<AwardFn>("));
	CHECK(count("VtableHook::Slot<AwardFn>(") == 1);  // nowhere else
	CHECK(count("&NoAward") == 2);                    // put there, and looked for there
	const auto put = body.find("VtableHook::Slot<AwardFn>(");
	CHECK(body.find("const bool blocked = AwardsBlocked();") > put);  // asked after, not taken for granted
	CHECK(body.contains("blocked ? \"off\" : \"on\""));
	CHECK(count("originalAward") == 2);  // its declaration and the hook's: never called
	CHECK(code.contains("return *slot == reinterpret_cast<std::uintptr_t>(&NoAward);"));
	const auto probe = code.find("if (a_args == \"awards probe\") {");
	REQUIRE(probe != std::string::npos);
	const auto refused = code.find("if (!AwardsBlocked() || !vm) {", probe);
	const auto sent = code.find("\"AddAchievement\"", probe);
	CHECK((refused != std::string::npos && refused < sent));
	for (const auto& entry : std::filesystem::recursive_directory_iterator(*root / "src")) {
		if (entry.is_regular_file() && entry.path().filename() != "Keeps.cpp" && SourceTree::Read(entry.path()).contains("BSWin32AwardsSystemUtility")) {
			Test::Fail(__FILE__, __LINE__, entry.path().filename().string() + " touches the game's achievements too");
		}
	}
}

TEST("keep raises: a stage's fragment set now raises for the session, one caught up with and every other script do not")
{
	using KeepRules::By;
	using KeepRules::StageRaises;
	constexpr std::uint32_t DRAGON = 0x0200C73A;
	CHECK(StageRaises(DRAGON, false, 0, "Fragment_0", By{}));
	CHECK(StageRaises(DRAGON, false, 0, "fragment_12", By{ Whose::kSession }));
	CHECK(StageRaises(DRAGON, false, 0, "Fragment_0", By{ Whose::kSession, true }));  // set far away: they are raised all the same
	CHECK(!StageRaises(DRAGON, false, 0, "Fragment_0", By{ Whose::kSession, false, true }));  // they may have died since
	CHECK(!StageRaises(DRAGON, false, 0, "Fragment_0", By{ Whose::kPast }));
	CHECK(!StageRaises(0, false, 0, "OnReset", By{}));  // a boss its cell brings back
	CHECK(!StageRaises(DRAGON, false, 0, "OnReset", By{}));
	CHECK(!StageRaises(DRAGON, false, 0, "Fragment_", By{}));
	CHECK(!StageRaises(DRAGON, true, 0, "Fragment_0", By{}));  // a talk's line, in one game only
	CHECK(!StageRaises(DRAGON, false, 0x02001234, "Fragment_0", By{}));

	// ... and a stage a caught-up stage sets is as old as that one.
	Marks marks;
	marks.Stage(ELDER, 25, T0, By{ Whose::kSession, false, true });
	marks.Fragment(ELDER, "Fragment_7", marks.WhoseStage(ELDER, 25, false, T0 + 1s));
	CHECK(marks.Runs(ELDER, "Fragment_7").before);
	CHECK(!(By{ Whose::kOurs, true, true }.before));
	// ... and a stage says when it was heard, to what its fragment raises (CopyHealth::Raises).
	marks.Stage(ELDER, 30, T0 + 5min, By{ Whose::kSession, false, false, T0 });
	marks.Fragment(ELDER, "Fragment_8", marks.WhoseStage(ELDER, 30, false, T0 + 5min + 1s));
	CHECK(marks.Runs(ELDER, "Fragment_8").heard == T0);
}
