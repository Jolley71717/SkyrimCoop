#include "Test.h"

#include "FormTranslate.h"
#include "GiftBook.h"
#include "TaughtRows.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/GiftRules.h"
#include "game/QuestRules.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <regex>
#include <string>
#include <vector>

// Gifts of a quest's objects (docs/DESIGN.md, "Gifts of a quest's objects"): the messages, their form IDs on the wire, the
// server's book, and each game's rules (src/game/GiftRules.h). What asks the script engine (src/game/Keeps.cpp) and gives
// (src/game/QuestGifts.cpp) is tested in a game only.

using Protocol::QuestGift;
using Protocol::QuestGifts;
using namespace GiftRules;

namespace
{
	using MT = Protocol::MessageType;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	const Clock::time_point T0 = Clock::time_point{} + 1h;

	constexpr std::uint32_t RAZOR_QUEST = 0x240B8;
	constexpr std::uint32_t RAZOR = 0x240D2;
	constexpr std::uint32_t ALTAR = 0xBA14B;

	QuestGift Razor() { return { .questId = RAZOR_QUEST, .stage = 100, .itemId = RAZOR, .giver = ALTAR }; }

	std::vector<QuestGifts> GiftsTo(Fixture& a_f, std::uint64_t a_conn)
	{
		std::vector<QuestGifts> out;
		for (const auto& packet : a_f.fake->Take(a_conn)) {
			if (Protocol::PeekType(packet) == MT::kRemoteQuestGifts) {
				out.push_back(Protocol::DecodeQuestGifts(packet).value());
			}
		}
		return out;
	}
}

// ---- which stage a thing came with ---------------------------------------------------------------------------------------

TEST("quest gifts: a thing goes with the stage its script's run sets after it, or the last one it set before")
{
	Stacks stacks;
	CHECK(!stacks.Gave(7, { .itemId = RAZOR, .giver = ALTAR }, T0));
	auto took = stacks.Set(7, RAZOR_QUEST, 100, T0 + 1s);
	REQUIRE(took.size() == 1);
	CHECK(took[0] == Razor());
	CHECK(stacks.Set(7, RAZOR_QUEST, 110, T0 + 2s).empty());  // it went with the first

	CHECK(stacks.Set(8, 0x1EA57, 10, T0).empty());  // two stages, then two things: Cicero's trigger
	const auto after = stacks.Gave(8, { .itemId = 0x59654 }, T0 + 1s);
	REQUIRE(after);
	CHECK(after->questId == 0x1EA57);
	CHECK(after->stage == 10);
	CHECK(stacks.Gave(8, { .itemId = 0xC0406 }, T0 + 1s));
}

TEST("quest gifts: another run's stage takes no thing along, nor one set long after")
{
	Stacks stacks;
	CHECK(!stacks.Gave(7, { .itemId = RAZOR }, T0));
	CHECK(stacks.Set(8, RAZOR_QUEST, 100, T0).empty());
	CHECK(stacks.Set(7, RAZOR_QUEST, 100, T0 + STACK_KEEP + 1s).empty());
	for (std::uint32_t i = 0; i < MAX_STACKS + 10; ++i) {
		(void)stacks.Gave(100 + i, { .itemId = RAZOR }, T0 + 10min);
	}
	CHECK(stacks.Size() == MAX_STACKS);
}

TEST("quest gifts: a word taught in a talk and then unlocked is one gift, unlocked; three things are three")
{
	constexpr std::uint32_t WORD = 0x44251;
	Stacks                  stacks;
	CHECK(!stacks.Gave(7, { .itemId = WORD, .count = WORD_KNOWN }, T0, More::kLevel));
	CHECK(!stacks.Gave(7, { .itemId = WORD, .count = WORD_UNLOCKED }, T0, More::kLevel));
	CHECK(!stacks.Gave(7, { .itemId = WORD, .count = WORD_KNOWN }, T0, More::kLevel));  // taught again: no step back
	const auto took = stacks.Set(7, RAZOR_QUEST, 40, T0);
	REQUIRE(took.size() == 1);
	CHECK(took[0].count == WORD_UNLOCKED);
	const auto after = stacks.Gave(7, { .itemId = WORD + 1, .count = WORD_KNOWN }, T0, More::kLevel);  // past its stage
	REQUIRE(after);
	CHECK(after->stage == 40);
	const auto unlocked = stacks.Gave(7, { .itemId = WORD + 1, .count = WORD_UNLOCKED }, T0, More::kLevel);
	REQUIRE(unlocked);
	CHECK(unlocked->count == WORD_UNLOCKED);
	for (int i = 0; i < 3; ++i) {
		CHECK(!stacks.Gave(8, { .itemId = 0x64B3F }, T0));
	}
	CHECK(stacks.Set(8, RAZOR_QUEST, 40, T0).at(0).count == 3);
}

TEST("quest gifts: a word is had once known, and unlocked when it was given unlocked")
{
	CHECK(WordHad(WORD_KNOWN, true, false));
	CHECK(!WordHad(WORD_UNLOCKED, true, false));
	CHECK(WordHad(WORD_UNLOCKED, true, true));
	CHECK(!WordHad(WORD_KNOWN, false, false));
	CHECK(!WordHad(WORD_KNOWN, false, true));
	using QuestRules::NextWordStep;
	using QuestRules::WordStep;
	CHECK(NextWordStep(false, false, false, false, false) == WordStep::kTeach);
	CHECK(NextWordStep(true, false, true, false, false) == WordStep::kDone);  // their own soul is theirs to spend on it
	CHECK(NextWordStep(true, false, true, false, true) == WordStep::kUnlock);
	CHECK(NextWordStep(true, false, true, false) == WordStep::kUnlock);
}

TEST("quest gifts: a talk that makes our player a vampire shares nothing it teaches, before or after")
{
	Stacks stacks;
	CHECK(!stacks.Gave(7, { .itemId = 0x100 }, T0));
	(void)stacks.OursAlone(7, T0);
	CHECK(!stacks.Gave(7, { .itemId = 0x200 }, T0));
	CHECK(stacks.Set(7, RAZOR_QUEST, 110, T0).empty());
	CHECK(!stacks.Gave(7, { .itemId = 0x300 }, T0));
	CHECK(!stacks.Gave(8, { .itemId = 0x100 }, T0));  // another talk is another matter
	CHECK(stacks.Set(8, RAZOR_QUEST, 110, T0).size() == 1);
	(void)stacks.OursAlone(9, T0);  // the change first
	CHECK(!stacks.Gave(9, { .itemId = 0x200 }, T0));
	CHECK(stacks.Set(9, RAZOR_QUEST, 110, T0).empty());
}

TEST("quest gifts: a spell paid for in the run that teaches it is taken back before it is said, whichever came first")
{
	Stacks          stacks;  // Nirya: the stage, the spell, then the gold
	Book            book;
	ToSay           say;
	const QuestGift bought{ .questId = 0x1F251, .stage = 20, .itemId = 0x43323 };
	CHECK(stacks.Set(7, bought.questId, 20, T0).empty());
	const auto gave = stacks.Gave(7, { .itemId = 0x43323 }, T0, More::kLevel);
	REQUIRE(gave);
	CHECK(book.Ours(*gave));
	say.Add(*gave, T0 + MORE_WAIT);
	CHECK(stacks.Set(7, bought.questId, 21, T0).empty());  // another stage does not make it hers to keep
	const auto back = stacks.OursAlone(7, T0);
	REQUIRE(back.size() == 1);
	CHECK(back[0] == bought);
	for (const auto& gift : back) {
		book.TakeBack(gift);
		say.Drop(gift);
	}
	CHECK(book.All().empty());
	CHECK(book.World().empty());  // nor does a host's world say it to who joins
	CHECK(say.Take(T0 + 1h).empty());
	CHECK(stacks.OursAlone(8, T0).empty());

	CHECK(book.Heard(bought));  // a friend was given it: their gift is no matter of our purchase
	book.TakeBack(bought);
	CHECK(book.All().size() == 1);
}

TEST("quest gifts: only what the quest itself teaches is taught")
{
	CHECK(TaughtRows::Teaches("Skyrim.esm", 0x026C4D, "skyrim.esm", 0x05DD5D));
	CHECK(TaughtRows::Teaches("Dawnguard.esm", 0x00C73A, "Dawnguard.esm", 0x007CB9));
	CHECK(!TaughtRows::Teaches("Skyrim.esm", 0x026C4D, "Skyrim.esm", 0x0618C6));  // another quest's
	CHECK(!TaughtRows::Teaches("Skyrim.esm", 0x01F251, "Skyrim.esm", 0x013018));  // the ward: with no stage, the talker's
	CHECK(!TaughtRows::Teaches("Skyrim.esm", 0x01F251, "Skyrim.esm", 0x043323));  // sold, not given
	CHECK(!TaughtRows::Teaches("Skyrim.esm", 0x00C73A, "Skyrim.esm", 0x007CB7));  // the same numbers in another plugin
	CHECK(!TaughtRows::Teaches("Dawnguard.esm", 0x00C73A, "Mod.esp", 0x007CB7));
	for (const auto& row : TaughtRows::ROWS) {
		CHECK(row.form != 0x092C48);  // a werewolf's
		CHECK(TaughtRows::MayBeOf((row.plugin == "Skyrim.esm" ? 0u : 0x02000000u) | row.quest, (row.plugin == "Skyrim.esm" ? 0u : 0x02000000u) | row.form));
	}

	GiftBook   book;
	const auto took = book.Report({ { .questId = 0x26C4D, .stage = 100, .itemId = 0x5DD5D }, { .questId = 0x1F251, .stage = 10, .itemId = 0x5DD5D }, { .questId = 0x240B8, .stage = 100, .itemId = 0x02007CB7 },
		{ .questId = 0x240B8, .stage = 100, .itemId = 0x240D2 } });
	REQUIRE(took.news.size() == 2);
	CHECK(took.news[0].questId == 0x26C4D);
	CHECK(took.news[1].itemId == 0x240D2);
	CHECK(book.Size() == 2);
}

// ---- never lost, never doubled -------------------------------------------------------------------------------------------

TEST("quest gifts: a friend's is given once its stage was made here, and once only, however often it is heard")
{
	Book book;
	CHECK(book.Heard(Razor()));
	CHECK(!book.Heard(Razor()));
	auto waiting = book.Waiting();
	REQUIRE(waiting.size() == 1);
	CHECK(Judge(waiting[0], { .shared = true }) == Next::kWait);  // its stage is held here
	CHECK(Judge(waiting[0], {}) == Next::kWait);                   // not shared yet: known later
	book.StageHad(RAZOR_QUEST, 90);
	REQUIRE(book.Waiting().size() == 1);
	CHECK(!book.Waiting()[0].due);
	book.StageHad(RAZOR_QUEST, 100);
	waiting = book.Waiting();
	REQUIRE(waiting.size() == 1);
	CHECK(waiting[0].due);
	CHECK(Judge(waiting[0], { .shared = true, .done = true }) == Next::kGive);
	book.Given(Razor());
	CHECK(book.Waiting().empty());
	CHECK(!book.Heard(Razor()));  // a rejoin: the session says it again
	CHECK(book.Waiting().empty());
	CHECK(book.Owe(Razor(), 0, false, false) == Owing::kKnown);
}

TEST("quest gifts: a stage our world did before, or a story finished before our player, gives nothing from the session")
{
	const Had heard{ .gift = Razor(), .from = From::kSession, .waits = true };
	CHECK(Judge(heard, { .shared = true, .done = true }) == Next::kDrop);
	auto due = heard;
	due.due = true;
	CHECK(Judge(due, { .shared = true, .withheld = true, .done = true }) == Next::kDrop);
	CHECK(Judge(due, { .shared = true, .done = false }) == Next::kGive);  // left out here for good, as our player was far away
}

TEST("quest gifts: our own from the object is said once, and stands for a friend's of the same moment")
{
	Book book;
	CHECK(book.Ours(Razor()));
	CHECK(!book.Heard(Razor()));  // a friend was at it too
	CHECK(book.Waiting().empty());
	CHECK(!book.Ours(Razor()));

	Book other;
	CHECK(other.Heard(Razor()));
	CHECK(other.Ours(Razor()));       // the object gave it while the friend's was still on its way
	CHECK(other.Waiting().empty());   // so it is not given again
}

TEST("quest gifts: an object that gave through a friend's use is known by itself and the thing, no other object or thing")
{
	Book book;
	CHECK(book.Heard(Razor()));
	CHECK(!book.GaveFor(ALTAR, RAZOR));  // not given yet: its own would be the first
	book.StageHad(RAZOR_QUEST, 100);
	book.Given(Razor());
	CHECK(book.GaveFor(ALTAR, RAZOR));
	CHECK(!book.GaveFor(ALTAR, 0xF));
	CHECK(!book.GaveFor(0x9AE42, RAZOR));
	CHECK(!book.GaveFor(0, RAZOR));
	Book ours;
	CHECK(ours.Ours(Razor()));
	CHECK(!ours.GaveFor(ALTAR, RAZOR));  // what an object gives again and again to its own user is the game's
}

TEST("quest gifts: a leave forgets what waits for its stage, keeps what is due and what was had; a load brings back the save's")
{
	Book book;
	const QuestGift skull{ .questId = 0x242AF, .stage = 200, .itemId = 0x35066 };
	const QuestGift bow{ .questId = 0x02002B6E, .stage = 200, .itemId = 0x02000800 };
	CHECK(book.Heard(Razor()));
	CHECK(book.Heard(skull));
	CHECK(book.Heard(bow));
	book.StageHad(skull.questId, 200);
	book.StageHad(bow.questId, 200);
	book.Given(bow);
	const auto saved = book.All();
	book.LeaveSession();
	CHECK(book.All().size() == 2);
	REQUIRE(book.Waiting().size() == 1);
	CHECK(book.Waiting()[0].gift == skull);
	book.Clear();
	CHECK(book.Heard(bow));  // another world, which never had it
	book.Load(saved);
	CHECK(book.All() == saved);
	CHECK(!book.Heard(bow));
}

TEST("quest gifts: the host's world says what its objects gave, whoever used them, not what waits nor what a stage owed")
{
	Book book;
	CHECK(book.Ours(Razor()));
	const QuestGift skull{ .questId = 0x242AF, .stage = 200, .itemId = 0x35066 };
	CHECK(book.Heard(skull));
	CHECK(book.Owe({ .questId = 0x4E4E1, .stage = 450, .itemId = 0x4E4F3 }, 0, false, false) == Owing::kOwed);
	book.Given({ .questId = 0x4E4E1, .stage = 450, .itemId = 0x4E4F3 });  // every game owes its own player that one
	CHECK(book.World() == std::vector<QuestGift>{ Razor() });
	book.StageHad(skull.questId, 200);
	CHECK(book.World().size() == 2);  // on its way to our player, who is in a talk: a joiner hears of it all the same
	book.Given(skull);
	CHECK(book.World().size() == 2);
}

TEST("quest rules: a stage left out owes its thing: Dawnbreaker, and the real Wabbajack for the quest's own")
{
	using QuestRules::OwedKind;
	const auto dawn = QuestRules::OwedOf(QuestRules::STAGE_OWED, "DA09", 450);
	REQUIRE(dawn.size() == 1);
	CHECK(dawn[0].kind == OwedKind::kItem);
	CHECK(dawn[0].form == 0x4E4F3);
	CHECK(dawn[0].count == 1);
	CHECK(dawn[0].instead == 0);
	const auto wabbajack = QuestRules::OwedOf(QuestRules::STAGE_OWED, "DA15", 200);
	REQUIRE(wabbajack.size() == 1);
	CHECK(wabbajack[0].form == 0x2AC6F);
	CHECK(wabbajack[0].instead == 0x9B2B2);
	for (const auto& row : QuestRules::STAGE_OWED) {  // Skyrim.esm's alone are the same ID in every game
		CHECK((row.form >> 24) == 0);
		CHECK((row.kind == OwedKind::kItem) == (row.count != 0));
	}
	CHECK(QuestRules::OwedOf(QuestRules::STAGE_OWED, "MG08", 1).empty());  // the Staff of Magnus from a jump ahead for testing

	Book book;
	const QuestGift dawnbreaker{ .questId = 0x4E4E1, .stage = 450, .itemId = 0x4E4F3 };
	CHECK(book.Owe(dawnbreaker, 0, false, false) == Owing::kOwed);
	CHECK(book.Owe(dawnbreaker, 0, false, false) == Owing::kKnown);  // the stage's word again, at the next join
	REQUIRE(book.Waiting().size() == 1);
	CHECK(Judge(book.Waiting()[0], { .shared = true }) == Next::kGive);  // never done here, and due all the same
}

TEST("quest gifts: an owed thing our player carries is not owed again, nor one of a save whose record can't be read")
{
	const QuestGift dawnbreaker{ .questId = 0x4E4E1, .stage = 450, .itemId = 0x4E4F3 };
	Book            carries;
	CHECK(carries.Owe(dawnbreaker, 0, true, false) == Owing::kHas);
	CHECK(carries.Waiting().empty());
	CHECK(carries.Owe(dawnbreaker, 0, false, false) == Owing::kKnown);  // sold since: it was theirs
	Book lost;
	CHECK(lost.Owe(dawnbreaker, 0, false, true) == Owing::kLost);
	CHECK(lost.Waiting().empty());
	CHECK(lost.World().empty());
}

// ---- the other ending ----------------------------------------------------------------------------------------------------

namespace
{
	// A stage of the session's word judged in a world of ours, and what its gift becomes: QuestSync's step and QuestGifts'.
	std::size_t GiftsAfter(Book& a_book, const QuestGift& a_gift, const QuestRules::Here& a_here)
	{
		const auto verdict = QuestRules::Judge({ a_gift.questId, QuestRules::Entry::kStage, a_gift.stage, 0 }, 0, a_here);
		switch (WordOf(verdict)) {
		case Word::kHad:
			a_book.StageHad(a_gift.questId, a_gift.stage);
			break;
		case Word::kPassed:
			(void)a_book.StagePassed(a_gift.questId, a_gift.stage);
			break;
		case Word::kNothing:
			break;
		}
		const StageHere here{ .shared = true, .done = a_here.has };
		return static_cast<std::size_t>(std::ranges::count_if(a_book.Waiting(), [&](const Had& a_h) { return GiftRules::Judge(a_h, here) == Next::kGive; }));
	}
}

TEST("quest gifts: a world that took the other ending gets nothing of the group's: Silus spared, the ring kept, the sapling taken")
{
	const auto passed = [](std::uint16_t a_ours) {
		return QuestRules::Here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = a_ours };
	};
	const QuestGift skin{ .questId = 0x2A49A, .stage = 65, .itemId = 0x2AC62, .flags = QuestGift::kFromAlias };
	const QuestGift sap{ .questId = 0x1C48E, .stage = 70, .itemId = 0x1EF6B, .flags = QuestGift::kFromAlias };
	const std::vector<std::pair<QuestGift, std::uint16_t>> all{ { Razor(), std::uint16_t{ 150 } }, { skin, std::uint16_t{ 105 } }, { sap, std::uint16_t{ 75 } } };
	for (const auto& [gift, ours] : all) {
		Book book;
		REQUIRE(book.Heard(gift));
		CHECK(GiftsAfter(book, gift, passed(ours)) == 0);
		CHECK(book.Waiting().empty());
		// a world at an earlier stage makes it, and has it
		Book behind;
		REQUIRE(behind.Heard(gift));
		CHECK(GiftsAfter(behind, gift, passed(static_cast<std::uint16_t>(gift.stage - 10))) == 1);
	}
	// left out here before, as our player was far away, and our quest went on: theirs all the same
	Book far;
	REQUIRE(far.Heard(Razor()));
	far.StageHad(RAZOR_QUEST, 100);
	CHECK(GiftsAfter(far, Razor(), passed(150)) == 1);
}

TEST("quest rules: a quest our world ended one way is not ended another: no Black Star beside Azura's Star")
{
	using QuestRules::EndStage;
	const auto ends = [](bool a_azura, bool a_azuraSaid, bool a_blackSaid) {
		return std::vector<EndStage>{ { 100, a_azura, a_azuraSaid }, { 110, false, a_blackSaid }, { 250, false, false } };
	};
	CHECK(QuestRules::EndsAnotherWay(ends(true, false, true), 110, true));
	CHECK(!QuestRules::EndsAnotherWay(ends(false, false, true), 110, true));   // no end of ours known
	CHECK(!QuestRules::EndsAnotherWay(ends(true, false, true), 110, false));   // it runs on here
	CHECK(!QuestRules::EndsAnotherWay(ends(true, true, true), 110, true));     // the session came by the same end, and goes on
	CHECK(!QuestRules::EndsAnotherWay(ends(true, false, true), 100, true));    // the end it has
	CHECK(!QuestRules::EndsAnotherWay(ends(true, false, true), 120, true));    // no end at all

	QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 100, .otherEnd = true };
	const QuestRules::Entry black{ 0x28AD6, QuestRules::Entry::kStage, 110, 0 };
	CHECK(QuestRules::Judge(black, 0, here) == QuestRules::Verdict::kPassed);
	CHECK(QuestRules::Judge(black, 2, here) == QuestRules::Verdict::kPassed);
	here.otherEnd = false;
	CHECK(QuestRules::Judge(black, 0, here) == QuestRules::Verdict::kMake);
}

TEST("quest gifts: a thing the quest's alias holds is handed over before its stage is made, and not again after it")
{
	const QuestGift skin{ .questId = 0x2A49A, .stage = 65, .itemId = 0x2AC62, .flags = QuestGift::kFromAlias };
	const GiftRules::StageHere toCome{ .shared = true };
	Book                       book;
	REQUIRE(book.Heard(skin));
	REQUIRE(book.Waiting().size() == 1);
	const auto had = book.Waiting().front();
	CHECK(GiftRules::GoesBefore(had, 0x2A49A, 65, toCome));
	CHECK(!GiftRules::GoesBefore(had, 0x2A49A, 61, toCome));  // another stage of it
	CHECK(!GiftRules::GoesBefore(had, 0x2A49B, 65, toCome));
	CHECK(!GiftRules::GoesBefore(had, 0x2A49A, 65, { .shared = true, .done = true }));      // done here before: never theirs
	CHECK(!GiftRules::GoesBefore(had, 0x2A49A, 65, { .shared = true, .withheld = true }));  // an old story's
	CHECK(!GiftRules::GoesBefore(had, 0x2A49A, 65, {}));
	auto placed = had;
	placed.gift.flags = 0;  // one made new, or put in the world: with its stage, as ever
	CHECK(!GiftRules::GoesBefore(placed, 0x2A49A, 65, toCome));
	book.Given(skin);
	book.StageHad(0x2A49A, 65);  // the stage is made now
	CHECK(book.Waiting().empty());
	CHECK(!book.Heard(skin));  // nor when it is said again
	auto given = had;
	given.waits = false;
	CHECK(!GiftRules::GoesBefore(given, 0x2A49A, 65, toCome));
}

// ---- one run of a script --------------------------------------------------------------------------------------------------

TEST("quest gifts: a thing put in the world and taken out again before the stage was only shown: the hammer before Volendrung")
{
	constexpr std::uint32_t TRIGGER = 0x2E528;
	constexpr std::uint32_t HAMMER = 0x97A60;
	constexpr std::uint32_t VOLENDRUNG = 0x2E526;
	Stacks                  stacks;
	CHECK(!stacks.Gave(7, { .itemId = 0x13992, .giver = TRIGGER, .placed = HAMMER }, T0));
	CHECK(!stacks.TookAway(8, HAMMER));  // another run's
	CHECK(stacks.TookAway(7, HAMMER));
	CHECK(!stacks.TookAway(7, HAMMER));
	CHECK(!stacks.Gave(7, { .itemId = 0x2ACD2, .giver = TRIGGER, .placed = VOLENDRUNG }, T0 + 2s));
	const auto took = stacks.Set(7, 0x3B681, 200, T0 + 2s);
	REQUIRE(took.size() == 1);
	CHECK(took[0].placed == VOLENDRUNG);
}

TEST("quest gifts: several of a thing in one run are one gift of so many, before the stage or after it; two placed things are two")
{
	const QuestGift taproot{ .itemId = 0x401AAD5, .flags = QuestGift::kFromAlias };
	Stacks          stacks;
	for (int i = 0; i < 3; ++i) {
		CHECK(!stacks.Gave(7, taproot, T0));
	}
	const auto took = stacks.Set(7, 0x401AAC0, 200, T0);
	REQUIRE(took.size() == 1);
	CHECK(took[0].count == 3);

	Book  book;
	ToSay say;
	(void)stacks.Set(8, RAZOR_QUEST, 10, T0);
	for (int i = 0; i < 3; ++i) {
		const auto whole = stacks.Gave(8, { .itemId = 0xF, .count = 2 }, T0 + i * 100ms);
		REQUIRE(whole);
		CHECK(book.Ours(*whole));
		say.Add(*whole, T0 + i * 100ms + MORE_WAIT);
	}
	REQUIRE(book.All().size() == 1);
	CHECK(book.All()[0].gift.count == 6);
	CHECK(say.Take(T0 + MORE_WAIT).empty());  // more of it came meanwhile
	const auto said = say.Take(T0 + 200ms + MORE_WAIT);
	REQUIRE(said.size() == 1);
	CHECK(said[0].count == 6);
	CHECK(say.Take(T0 + 1h).empty());

	QuestGift left{ .questId = RAZOR_QUEST, .stage = 10, .itemId = 0x13992, .placed = 0x100 };
	auto      right = left;
	right.placed = 0x101;
	CHECK(book.Ours(left));
	CHECK(book.Ours(right));
	GiftBook server;
	CHECK(server.Report({ left, right, left }).news.size() == 2);
}

// ---- the messages and the server -----------------------------------------------------------------------------------------

TEST("quest gifts: the messages come back as they went, and no wrong one is read")
{
	static_assert(Type(MT::kQuestGifts) == 165);
	static_assert(Type(MT::kRemoteQuestGifts) == 166);
	QuestGifts mine{ 0, true, { Razor(), { .questId = 0x3B681, .stage = 200, .itemId = 0x2ACD2, .count = 1, .placed = 0x2E526 } } };
	CHECK(Protocol::DecodeQuestGifts(Protocol::Encode(mine, MT::kQuestGifts)) == mine);
	auto theirs = mine;
	theirs.playerId = 3;
	theirs.past = false;
	theirs.gifts[0].flags = QuestGift::kFromAlias;
	auto packet = Protocol::Encode(theirs, MT::kRemoteQuestGifts);
	CHECK(Protocol::DecodeQuestGifts(packet) == theirs);
	packet.push_back(0);
	CHECK(!Protocol::DecodeQuestGifts(packet));
	const auto refused = [](QuestGift a_gift) { return !Protocol::DecodeQuestGifts(Protocol::Encode(QuestGifts{ 0, false, { a_gift } }, MT::kQuestGifts)); };
	CHECK(!refused(Razor()));
	auto bad = Razor();
	bad.questId = 0;
	CHECK(refused(bad));
	bad = Razor();
	bad.itemId = 0;
	CHECK(refused(bad));
	bad = Razor();
	bad.count = 0;
	CHECK(refused(bad));
	bad.count = Protocol::MAX_REWARD_COUNT + 1;
	CHECK(refused(bad));
	bad = Razor();
	bad.flags = 0x80;
	CHECK(refused(bad));
	CHECK(!Protocol::DecodeQuestGifts(Protocol::Encode(QuestGifts{}, MT::kQuestGifts)));  // none

	std::vector<QuestGift> many;
	for (std::uint32_t i = 0; i < Protocol::MAX_QUEST_GIFTS + 1; ++i) {
		many.push_back({ .questId = 0x40, .itemId = 0x100 + i });
	}
	const auto batches = Protocol::GiftBatches(many, MT::kRemoteQuestGifts, 0, true);
	REQUIRE(batches.size() == 2);
	CHECK(MUST(Protocol::DecodeQuestGifts(batches[1])).gifts.size() == 1);
	CHECK(Protocol::GiftBatches({}, MT::kQuestGifts, 0, false).empty());
}

TEST("quest gifts: their form IDs go into the session's order; one whose item the other side lacks is left out")
{
	CHECK(FormTranslate::CarriesForms(MT::kQuestGifts));
	CHECK(FormTranslate::CarriesForms(MT::kRemoteQuestGifts));
	const std::vector<std::string> ours{ "Skyrim.esm", "Mod.esp", "Only.esp" };
	const std::vector<std::string> session{ "Skyrim.esm", "Else.esp", "Mod.esp" };
	const FormIds::Mapper          mapper{ ours, session };
	const QuestGifts               mine{ 0, false,
        { { .questId = 0x01000800, .stage = 5, .itemId = 0x01000801, .giver = 0x02000802, .placed = 0x01000803 }, { .questId = 0x01000800, .stage = 6, .itemId = 0x02000801 },
			{ .questId = 0x01000800, .stage = 7, .itemId = 0x01000801, .placed = 0xFF000800 } } };
	const auto out = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(mine, MT::kQuestGifts));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto read = Protocol::DecodeQuestGifts(out.packet);
	REQUIRE(read);
	REQUIRE(read->gifts.size() == 1);
	CHECK((read->gifts[0] == QuestGift{ .questId = 0x02000800, .stage = 5, .itemId = 0x02000801, .giver = 0, .placed = 0x02000803 }));
	const QuestGifts none{ 0, false, { mine.gifts[1] } };
	CHECK(FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(none, MT::kQuestGifts)).kind == FormTranslate::Result::Kind::kDrop);
}

TEST("quest gifts: the session's book keeps the first word on each, within its room")
{
	GiftBook book{ 2 };
	auto     took = book.Report({ Razor(), Razor() });
	CHECK(took.news.size() == 1);
	auto again = Razor();
	again.giver = 0;
	CHECK(book.Report({ again }).news.empty());
	REQUIRE(book.All().size() == 1);
	CHECK(book.All()[0].giver == ALTAR);
	CHECK(book.Report({ { .questId = 0x40, .itemId = 0xFF000001 } }).news.empty());  // a runtime form is no other game's
	took = book.Report({ { .questId = 0x40, .itemId = 1 }, { .questId = 0x40, .itemId = 2 } });
	CHECK(took.news.size() == 1);
	CHECK(took.over == 1);
	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(book.Report({ Razor() }).news.size() == 1);
}

TEST("quest gifts: over the server a gift goes to the others once, and to who comes later, its getter's own game too, after the quests")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("ben")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestBatch{ 0, { { RAZOR_QUEST, Protocol::QuestEntry::kStage, 100, 0 } } }));
	f.fake->Deliver(1, Protocol::Encode(QuestGifts{ 0, false, { Razor() } }, MT::kQuestGifts));
	f.fake->Deliver(2, Protocol::Encode(QuestGifts{ 0, false, { Razor() } }, MT::kQuestGifts));
	REQUIRE(f.fake->Settle());
	const auto ben = GiftsTo(f, 2);
	REQUIRE(ben.size() == 1);
	CHECK(ben[0].playerId != 0);
	CHECK(ben[0].gifts == std::vector<QuestGift>{ Razor() });
	CHECK(GiftsTo(f, 1).empty());

	REQUIRE(f.Join(3, Fixture::MakeHello("cat")));
	REQUIRE(f.fake->Settle());
	bool quests = false;
	bool gifts = false;
	for (const auto& packet : f.fake->Take(3)) {
		quests = quests || Protocol::PeekType(packet) == MT::kRemoteQuests;
		if (const auto msg = Protocol::PeekType(packet) == MT::kRemoteQuestGifts ? Protocol::DecodeQuestGifts(packet) : std::nullopt) {
			CHECK(quests);
			CHECK(msg->past);
			CHECK(msg->gifts == std::vector<QuestGift>{ Razor() });
			gifts = true;
		}
	}
	CHECK(gifts);

	f.fake->Deliver(1, Protocol::Writer{ MT::kAskQuests }.Data());  // ada loaded a save from before it
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuestGifts)));
}

TEST("quest gifts: the host's world alone says its past; its reset empties the book, and a friend's word from before it is dropped")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("ben", 0x2222)));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(2, Protocol::Encode(QuestGifts{ 0, true, { Razor() } }, MT::kQuestGifts));
	REQUIRE(f.fake->Settle());
	CHECK(GiftsTo(f, 1).empty());

	f.fake->Deliver(1, Protocol::Encode(QuestGifts{ 0, true, { Razor() } }, MT::kQuestGifts));
	REQUIRE(f.fake->Settle());
	const auto ben = GiftsTo(f, 2);
	REQUIRE(ben.size() == 1);
	CHECK(ben[0].past);

	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	f.fake->Deliver(2, Protocol::Encode(QuestGifts{ 0, false, { Razor() } }, MT::kQuestGifts));
	REQUIRE(f.LoggedSoon("said a quest object's gift of the world before the host's reset"));
	REQUIRE(f.fake->Settle());
	CHECK(GiftsTo(f, 1).empty());
	REQUIRE(f.Join(3, Fixture::MakeHello("cat", 0x3333)));
	REQUIRE(f.fake->Settle());
	CHECK(GiftsTo(f, 3).empty());
}

// Records of a co-save lie side by side by their tags alone: SKSE hands each to whoever knows its tag, whatever the order.
TEST("the co-save: every record has a tag of its own, and is read back by it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::map<std::string, std::string> tags;  // tag -> the name it was given
	const std::regex                   tag{ R"((COSAVE_[A-Z_]+)\s*=\s*0x([0-9A-Fa-f]{8})\s*;)" };
	for (const auto& [file, code] : SourceTree::Code(*root, "src")) {
		for (std::sregex_iterator it{ code.begin(), code.end(), tag }, end; it != end; ++it) {
			std::string value = (*it)[2];
			std::ranges::transform(value, value.begin(), [](char a_c) { return a_c >= 'a' && a_c <= 'f' ? static_cast<char>(a_c - 'a' + 'A') : a_c; });
			const auto [at, fresh] = tags.emplace(value, (*it)[1]);
			if (!fresh) {
				Test::Fail(__FILE__, __LINE__, file + ": " + std::string{ (*it)[1] } + " has the tag of " + at->second);
			}
		}
	}
	REQUIRE(tags.contains("46474B53"));  // the gifts' own, "SKGF": the scan reads what is there
	REQUIRE(tags.contains("4F434B53"));  // the plugin's own id

	const auto dispatch = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	for (const auto& [value, name] : tags) {
		if (value != "4F434B53" && dispatch.find("::" + name + ")") == std::string::npos) {
			Test::Fail(__FILE__, __LINE__, name + " is read back by nobody in main.cpp");
		}
	}
	// and these keep the tags they were given while each was in a branch of its own: the quests caught up, what each quest gave,
	// the containers that keep our player's things, the session's world
	const std::map<std::string, std::string> taken{ { "55434B53", "COSAVE_CAUGHT_UP" }, { "504B4B53", "COSAVE_KEEPS" }, { "434B4B53", "COSAVE_KEPT" },
		{ "44574B53", "COSAVE_WORLD" } };
	for (const auto& [value, name] : taken) {
		if (const auto it = tags.find(value); it == tags.end() || it->second != name) {
			Test::Fail(__FILE__, __LINE__, it == tags.end() ? name + " is gone, or has another tag" : it->second + " has the tag of " + name);
		}
	}
}

TEST("quest gifts: many said at once are all kept and passed on: one dropped would never be said again")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("ada", 0x1111)));
	REQUIRE(f.Join(2, Fixture::MakeHello("ben", 0x2222)));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	constexpr std::uint32_t MANY = 200;
	for (std::uint32_t i = 0; i < MANY; ++i) {
		f.fake->Deliver(1, Protocol::Encode(QuestGifts{ 0, false, { { .questId = 0x40, .itemId = 0x100 + i } } }, MT::kQuestGifts));
	}
	REQUIRE(f.fake->Settle());
	CHECK(GiftsTo(f, 2).size() == MANY);
}
