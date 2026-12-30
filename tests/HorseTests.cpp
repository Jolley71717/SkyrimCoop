#include <thread>
#include "Test.h"

#include "FormTranslate.h"
#include "HorseBook.h"
#include "game/NpcRules.h"
#include "ServerFixture.h"
#include "game/HorseRules.h"

#include <vector>

// A player's own horse (docs/DESIGN.md, "Your own horse"): named with its owner, borrowed by one friend at a time, and never
// lost or left far away by a friend's ride.

using namespace std::chrono_literals;

namespace
{
	using HorseBook::Answer;
	using HorseBook::Horse;
	using HorseRules::Back;
	using HorseRules::Loan;
	using HorseRules::Shown;
	using Do = Loan::Do;

	constexpr std::uint32_t SHADOWMERE = 0x0009CCD8;
	constexpr std::uint32_t BOUGHT = 0xFF001234;

	const HorseRules::Clock::time_point T0{ 1000s };

	std::uint32_t ByIn(const HorseBook::Book& a_book, const Horse& a_horse)
	{
		for (const auto& one : a_book.Entries()) {
			if (one.player == a_horse.owner && one.id == a_horse.id) {
				return one.by;
			}
		}
		return 999;  // not in the session
	}
}

// ---- the server's book ----

TEST("horses: two players with the same one have two, and each is lent by itself")
{
	HorseBook::Book book;
	CHECK(book.Say(1, { SHADOWMERE }));
	CHECK(book.Say(2, { SHADOWMERE }));
	CHECK(!book.Say(2, { SHADOWMERE }));  // said again: nothing new
	CHECK(book.Entries().size() == 2u);
	CHECK((book.Ask(3, { 1, SHADOWMERE }, false) == Answer::kLent));
	CHECK((ByIn(book, { 1, SHADOWMERE }) == 3u));
	CHECK((ByIn(book, { 2, SHADOWMERE }) == 0u));
}

TEST("horses: one friend at a time has it, and it is free again as they get off")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	const Horse horse{ 1, BOUGHT };
	CHECK((book.Ask(2, horse, false) == Answer::kLent));
	CHECK((book.Ask(3, horse, false) == Answer::kTaken));
	CHECK((book.Ask(2, horse, false) == Answer::kLent));  // asked again, an answer lost
	CHECK(!book.Back(3));
	const auto back = book.Back(2);
	CHECK((back && *back == horse));
	CHECK((book.Ask(3, horse, false) == Answer::kLent));
}

TEST("horses: none is lent that is unknown, the asker's own, or under its owner")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	CHECK((book.Ask(2, { 1, SHADOWMERE }, false) == Answer::kUnknown));
	CHECK((book.Ask(2, { 3, BOUGHT }, false) == Answer::kUnknown));
	CHECK((book.Ask(1, { 1, BOUGHT }, false) == Answer::kOwn));
	CHECK((book.Ask(2, { 1, BOUGHT }, true) == Answer::kRidden));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
}

TEST("horses: who takes another friend's gives back the one before, but not for one they can't have")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Say(2, { SHADOWMERE });
	book.Ask(3, { 1, BOUGHT }, false);
	CHECK((book.Ask(3, { 2, SHADOWMERE }, true) == Answer::kRidden));
	CHECK((ByIn(book, { 1, BOUGHT }) == 3u));
	CHECK((book.Ask(3, { 2, SHADOWMERE }, false) == Answer::kLent));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
	CHECK((ByIn(book, { 2, SHADOWMERE }) == 3u));
}

TEST("horses: a borrower who leaves gives it back")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(book.Left(2));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
	CHECK(!book.Left(2));
}

TEST("horses: an owner who leaves and is back finds theirs still under the friend who rides it")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(book.Left(1));
	CHECK(book.Entries().empty());
	book.Say(1, { BOUGHT });
	CHECK((ByIn(book, { 1, BOUGHT }) == 2u));  // not there twice
	book.Back(2);
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
}

TEST("horses: a loan ends when its owner has the horse no more, and when they load a world, where the same number may be another")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT, SHADOWMERE });
	book.Ask(2, { 1, BOUGHT }, false);
	book.Ask(3, { 1, SHADOWMERE }, false);
	CHECK(book.Say(1, { SHADOWMERE }));
	CHECK(book.By({ 1, BOUGHT }) == 0u);
	CHECK(book.By({ 1, SHADOWMERE }) == 3u);
	CHECK(!book.Say(1, { SHADOWMERE }));
	CHECK(book.Say(1, { SHADOWMERE }, true));  // the same list, another world
	CHECK(book.By({ 1, SHADOWMERE }) == 0u);
	CHECK(!book.Say(1, { SHADOWMERE }, true));
	book.Say(2, { SHADOWMERE });
	book.Ask(3, { 2, SHADOWMERE }, false);
	book.Say(1, {}, true);  // another's stay lent
	CHECK(book.By({ 2, SHADOWMERE }) == 3u);
}

TEST("horses: one goes back that nobody has been on for a while, or that its owner calls back or sits on")
{
	HorseBook::Book                    book;
	const HorseBook::Clock::time_point start{};
	bool                               on = false;
	const auto                         rides = [&](std::uint32_t a_by) { return on && a_by == 2; };
	book.Say(1, { BOUGHT });
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(!book.Tick(start, 20s, rides));
	on = true;
	CHECK(!book.Tick(start + 19s, 20s, rides));
	CHECK(!book.Tick(start + 100s, 20s, rides));
	on = false;
	CHECK(!book.Tick(start + 101s, 20s, rides));
	CHECK(!book.Tick(start + 120s, 20s, rides));
	CHECK(book.Tick(start + 121s, 20s, rides));
	CHECK((book.TakeEnded() == std::vector<HorseBook::Book::Ended>{ { { 1, BOUGHT }, 2 } }));
	CHECK(!book.AnyLent());
	CHECK(!book.Recall({ 1, BOUGHT }));
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(book.Recall({ 1, BOUGHT }));
	CHECK((book.TakeEnded() == std::vector<HorseBook::Book::Ended>{ { { 1, BOUGHT }, 2 } }));
	CHECK(book.By({ 1, BOUGHT }) == 0u);
}

TEST("horses: one called back waits a while for the friend it was called from, and for nobody else")
{
	using Word = HorseBook::Answer;
	const HorseBook::Clock::time_point start{ 100s };
	HorseBook::Book                    book;
	book.Say(1, { BOUGHT, SHADOWMERE });
	CHECK(!book.CallBack({ 1, BOUGHT }, start + 30s));  // nobody has it
	CHECK(book.Ask(2, { 1, BOUGHT }, false, start) == Word::kLent);
	CHECK(book.CallBack({ 1, BOUGHT }, start + 30s));
	CHECK((book.TakeEnded() == std::vector<HorseBook::Book::Ended>{ { { 1, BOUGHT }, 2 } }));
	CHECK(book.Ask(2, { 1, BOUGHT }, false, start + 29s) == Word::kUnknown);
	CHECK(book.Ask(2, { 1, SHADOWMERE }, false, start + 29s) == Word::kLent);
	CHECK(book.Ask(3, { 1, BOUGHT }, false, start + 29s) == Word::kLent);
	book.Back(3);
	CHECK(book.Ask(2, { 1, BOUGHT }, false, start + 30s) == Word::kLent);
	// One its owner only got on again is free as they get off.
	CHECK(book.Recall({ 1, BOUGHT }));
	CHECK(book.Ask(2, { 1, BOUGHT }, false, start + 31s) == Word::kLent);
}

TEST("horses: a game that can't have its own out of sight lends none")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT }, false, true);
	CHECK(book.Ask(2, { 1, BOUGHT }, false) == HorseBook::Answer::kUnknown);
	book.Say(1, { BOUGHT });
	CHECK(book.Ask(2, { 1, BOUGHT }, false) == HorseBook::Answer::kLent);
	const auto back = Protocol::DecodeHorses(Protocol::Encode(Protocol::Horses{ .ids = { BOUGHT }, .keeps = true }));
	CHECK((back && back->keeps && !back->anew));
}

TEST("horses: one no longer said is gone, and a game says no more than the book takes")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT, SHADOWMERE });
	CHECK(!book.Say(1, { SHADOWMERE, BOUGHT, BOUGHT, 0 }));  // the same, in another order
	CHECK(book.Say(1, { SHADOWMERE }));  // sold, dead, or an older save
	CHECK((ByIn(book, { 1, BOUGHT }) == 999u));
	CHECK(book.Say(1, {}));
	CHECK(!book.Say(1, {}));
	CHECK(!book.Say(0, { BOUGHT }));
	std::vector<std::uint32_t> many;
	for (std::uint32_t i = 0; i < 100; ++i) {
		many.push_back(0xFF000001 + i);
	}
	book.Say(1, many);
	CHECK(book.Entries().size() == HorseBook::MAX_OWNED);
}

// ---- which are ours ----

TEST("horses: a bought one is ours wherever it is, one of the world's stays that however often ridden, a stolen one never")
{
	CHECK(HorseRules::Ours({ .mount = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .lastRidden = true }));  // a hunter's
	CHECK(HorseRules::InUse({ .mount = true, .lastRidden = true }));
	CHECK(!HorseRules::InUse({ .mount = true, .ownerUs = true, .lastRidden = true }));
	CHECK(!HorseRules::InUse({ .mount = true }));
	CHECK(!HorseRules::Ours({ .mount = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .ownerOther = true, .lastRidden = true }));
	CHECK(!HorseRules::Ours({ .ownerUs = true }));
	CHECK(HorseRules::Ours({ .mount = true, .horseFaction = true }));  // a homestead's
	CHECK(HorseRules::Ours({ .mount = true, .given = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .gone = true, .given = true }));  // the quest is yet to come
	CHECK(!HorseRules::Ours({ .mount = true, .horseFaction = true, .ownerOther = true }));
}

TEST("horses: a dead one, a summon and a friend's under us are none of ours")
{
	CHECK(!HorseRules::Ours({ .mount = true, .dead = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .commanded = true, .ownerUs = true, .lastRidden = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .borrowed = true, .ownerUs = true, .lastRidden = true }));
}

// ---- our own reference ----

TEST("horses: ours is out of sight while lent, and the world's while the same one of a friend's is near")
{
	CHECK((HorseRules::ShownAs({ .ours = true }) == Shown::kOurs));
	CHECK((HorseRules::ShownAs({ .ours = true, .friendsNear = true }) == Shown::kOurs));  // two Shadowmeres
	CHECK((HorseRules::ShownAs({ .ours = true, .lent = true }) == Shown::kUnseen));
	CHECK((HorseRules::ShownAs({}) == Shown::kWorld));
	CHECK((HorseRules::ShownAs({ .friendsNear = true }) == Shown::kUnseen));
	CHECK((HorseRules::ShownAs({ .friendsNear = true, .free = false }) == Shown::kWorld));
	CHECK((HorseRules::ShownAs({ .friendsNear = true, .needed = true }) == Shown::kWorld));  // our player looks for Frost
	// Dormant, shown, completed, completed and shown, failed, failed and shown.
	CHECK(HorseRules::ObjectiveOpen(1));
	for (const int state : { 0, 2, 3, 4, 5 }) {
		CHECK(!HorseRules::ObjectiveOpen(state));
	}
	CHECK(!HorseRules::QuestWants({}));
	CHECK(!HorseRules::QuestWants({ .running = true }));  // the stables' own quest; a house's, its objectives all done
	CHECK(HorseRules::QuestWants({ .running = true, .objective = true }));
	CHECK(HorseRules::QuestWants({ .running = true, .questObject = true }));
	CHECK(!HorseRules::QuestWants({ .objective = true, .questObject = true }));  // one stopped with an objective still shown
}

// ---- lent out ----

TEST("horses: the copy of a horse lent to another goes, and of one lent to us it waits for the answer")
{
	CHECK((HorseRules::CopyWhile(0, 2) == HorseRules::CopyIs::kShown));
	CHECK((HorseRules::CopyWhile(2, 2) == HorseRules::CopyIs::kHeld));
	CHECK((HorseRules::CopyWhile(3, 2) == HorseRules::CopyIs::kGone));
}

TEST("horses: getting on is tried a moment after the yes, only from beside it, and a few times at most")
{
	const HorseRules::Clock::time_point start{};
	HorseRules::GetOn                   on;
	on.Begin(start);
	CHECK(!on.Tick(100.0f, false, start));
	CHECK(!on.Tick(900.0f, false, start + 1s));  // walked on
	CHECK(!on.Tick(100.0f, true, start + 1s));
	CHECK(on.Tick(100.0f, false, start + 1s));
	CHECK(!on.Tick(100.0f, false, start + 2s));
	CHECK(on.Tick(100.0f, false, start + 3s));
	CHECK(on.Tick(100.0f, false, start + 5s));
	CHECK(!on.Tick(100.0f, false, start + 9s));
	on.Begin(start + 10s);
	CHECK(on.Tick(100.0f, false, start + 11s));
}

// ---- back to its owner ----

TEST("horses: given back close by it stands where the friend got off, far away where it stood")
{
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .standsFrom = 900.0f, .outdoors = true }) == Back::kWhereLeft));
	CHECK((HorseRules::GoesBack({ .leftFrom = 50000.0f, .standsFrom = 900.0f, .lastRidden = true, .outdoors = true }) == Back::kStays));
	CHECK((HorseRules::GoesBack({ .leftFrom = std::nullopt, .standsFrom = 900.0f, .lastRidden = true, .outdoors = true }) == Back::kStays));
}

TEST("horses: the one that goes with us comes to our side when we went on without it, a stabled one stays")
{
	CHECK((HorseRules::GoesBack({ .standsFrom = 60000.0f, .lastRidden = true, .outdoors = true }) == Back::kToUs));
	CHECK((HorseRules::GoesBack({ .standsFrom = 60000.0f, .lastRidden = false, .outdoors = true }) == Back::kStays));
	CHECK((HorseRules::GoesBack({ .lastRidden = false, .outdoors = true }) == Back::kStays));
}

TEST("horses: one that stands outside the city we walked into stays there, wherever the friend got off")
{
	CHECK((HorseRules::GoesBack({ .leftFrom = 300.0f, .lastRidden = true, .outdoors = true }) == Back::kStays));
}

TEST("horses: put down only by the land: not where a friend fell through the world, nor where no land is known")
{
	CHECK(HorseRules::ByLand(100.0f, 0.0f));
	CHECK(HorseRules::ByLand(-150.0f, 0.0f));
	CHECK(!HorseRules::ByLand(-5000.0f, 0.0f));
	CHECK(!HorseRules::ByLand(900.0f, 0.0f));
	CHECK(!HorseRules::ByLand(0.0f, std::nullopt));
}

TEST("horses: after a load the book's old word that ours is lent isn't believed until it was free since")
{
	HorseRules::OldLoans old;
	old.Loaded({ BOUGHT, SHADOWMERE });
	old.Heard({ BOUGHT, SHADOWMERE });  // on its way before the server heard of the load
	CHECK(old.Has(BOUGHT));
	old.Heard({ SHADOWMERE });
	CHECK(!old.Has(BOUGHT));
	old.Heard({ BOUGHT, SHADOWMERE });  // lent anew
	CHECK(!old.Has(BOUGHT));
	CHECK(old.Has(SHADOWMERE));
}

TEST("horses: never moved indoors, nor from under a quest or a rider")
{
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .standsFrom = 60000.0f, .lastRidden = true, .outdoors = false }) == Back::kStays));
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .standsFrom = 60000.0f, .lastRidden = true, .outdoors = true, .held = true }) == Back::kStays));
}

// ---- borrowing ----

namespace
{
	constexpr Protocol::NpcKey HIS{ SHADOWMERE, 1 };
	constexpr Protocol::NpcKey OTHER{ BOUGHT, 1 };
}

TEST("horses: borrowed by a press, ridden, and given back once we are off for good")
{
	Loan loan;
	CHECK(loan.Press(HIS, T0));
	CHECK(!loan.Press(HIS, T0 + 1s));  // pressed twice: asked once
	CHECK((loan.Answered(HIS, true, T0 + 1s) == Do::kGetOn));
	CHECK((loan.Tick({ .on = false }, T0 + 10s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 12s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 500s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 502s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 504s) == Do::kNothing));  // up again
	CHECK((loan.Tick({ .on = false }, T0 + 506s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 507s) == Do::kGiveBack));
	CHECK((loan.Now() == Loan::State::kNone));
	CHECK((loan.Tick({ .on = false }, T0 + 600s) == Do::kNothing));  // once
}

TEST("horses: one we never got on goes back, and so does one that is gone or dies under us")
{
	Loan loan;
	loan.Press(HIS, T0);
	loan.Answered(HIS, true, T0);
	CHECK((loan.Tick({ .on = false }, T0 + 14s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 15s) == Do::kGiveBack));
	loan.Press(HIS, T0 + 20s);
	loan.Answered(HIS, true, T0 + 20s);
	loan.Tick({ .on = true }, T0 + 21s);
	CHECK((loan.Tick({ .on = true, .there = false }, T0 + 22s) == Do::kGiveBack));
}

TEST("horses: a refusal leaves us free to ask again, and a yes too late is given back")
{
	Loan loan;
	loan.Press(HIS, T0);
	CHECK((loan.Answered(HIS, false, T0 + 1s) == Do::kNothing));
	CHECK(loan.Press(HIS, T0 + 2s));
	loan.Tick({}, T0 + 7s);
	CHECK((loan.Now() == Loan::State::kNone));
	CHECK((loan.Answered(HIS, true, T0 + 8s) == Do::kGiveBack));
	CHECK((loan.Answered(HIS, false, T0 + 9s) == Do::kNothing));
}

TEST("horses: a load or the session's end gives back only what we have")
{
	Loan loan;
	CHECK(!loan.Drop());
	loan.Press(HIS, T0);
	CHECK(!loan.Drop());
	loan.Press(HIS, T0);
	loan.Answered(HIS, true, T0);
	CHECK(loan.Drop());
	CHECK((loan.Now() == Loan::State::kNone));
}

TEST("horses: after a borrowed one our own is the horse that travels with us again")
{
	HorseRules::LastMount last;
	last.Borrowed(BOUGHT);
	last.Borrowed(0xFF00AAAA);  // the first borrowed one, as the second is taken
	const auto back = last.Returned(0xFF00BBBB, 0xFF00BBBB);
	CHECK((back && *back == BOUGHT));
	CHECK(!last.Returned(0xFF00BBBB, 0xFF00BBBB));  // once
	last.Borrowed(BOUGHT);
	CHECK(!last.Returned(SHADOWMERE, 0xFF00BBBB));  // another was ridden since
	last.Borrowed(0);  // had none: none again
	const auto none = last.Returned(0xFF00BBBB, 0xFF00BBBB);
	CHECK((none && *none == 0u));
}

TEST("horses: a yes about the one asked for before is given back only when the later answer is no")
{
	using Do = Loan::Do;
	Loan loan;
	loan.Press(HIS, T0);
	loan.Tick({}, T0 + Loan::ANSWER_WAIT);
	loan.Press(OTHER, T0 + 6s);
	CHECK((loan.Answered(HIS, true, T0 + 6s) == Do::kNothing));
	CHECK((loan.Answered(OTHER, false, T0 + 7s) == Do::kGiveBack));
	loan.Press(HIS, T0 + 8s);
	loan.Tick({}, T0 + 13s);
	loan.Press(OTHER, T0 + 14s);
	CHECK((loan.Answered(HIS, true, T0 + 14s) == Do::kNothing));
	CHECK((loan.Answered(OTHER, true, T0 + 15s) == Do::kGetOn));
	CHECK((loan.Horse() == OTHER));
	loan.Drop();
	loan.Press(HIS, T0 + 20s);
	loan.Answered(OTHER, true, T0 + 20s);
	CHECK((loan.Tick({}, T0 + 25s) == Do::kGiveBack));  // no word on the later one at all
}

TEST("horses: a loan its owner's load ended is over for the rider, with nothing to give back")
{
	Loan loan;
	CHECK(!loan.Ended(HIS));
	loan.Press(HIS, T0);
	loan.Answered(HIS, true, T0);
	CHECK(!loan.Ended(OTHER));
	CHECK(loan.Ended(HIS));
	CHECK(!loan.Drop());
}

TEST("horses: a save has our own as the last ridden one, and the borrowed one is it again after")
{
	constexpr std::uint32_t COPY = 0xFF00BBBB;
	HorseRules::LastMount last;
	CHECK(!last.ForSave(COPY, COPY));
	last.Borrowed(BOUGHT);
	CHECK((last.ForSave(COPY, COPY) == std::optional{ BOUGHT }));
	CHECK((last.AfterSave(BOUGHT, COPY) == std::optional{ COPY }));
	CHECK(!last.ForSave(SHADOWMERE, COPY));
	CHECK((last.Returned(COPY, COPY) == std::optional{ BOUGHT }));  // still known after the save
	CHECK(!last.AfterSave(BOUGHT, COPY));
}

TEST("horses: the owner's lent one goes on none of their trips, and is theirs to travel with again after, and in a save")
{
	HorseRules::SetAside aside;
	bool                 lent = false;
	const auto           with = [&](std::uint32_t a_id) { return lent && a_id == BOUGHT; };
	CHECK(!aside.Tick(BOUGHT, 0, with));
	lent = true;
	CHECK((aside.Tick(BOUGHT, 0, with) == std::optional{ 0u }));
	CHECK(!aside.Tick(0, 0, with));
	CHECK((aside.ForSave(0) == std::optional{ BOUGHT }));
	CHECK((aside.Tick(BOUGHT, 0, with) == std::optional{ 0u }));  // after the save
	lent = false;
	CHECK((aside.Tick(0, 0, with) == std::optional{ BOUGHT }));
	CHECK(!aside.Tick(BOUGHT, 0, with));
	lent = true;
	(void)aside.Tick(BOUGHT, 0, with);
	CHECK(!aside.Tick(SHADOWMERE, 0, with));  // they rode another meanwhile
	lent = false;
	CHECK(!aside.Tick(SHADOWMERE, 0, with));
	CHECK(!aside.Tick(0, 0, with));
	CHECK(!aside.ForSave(0));
}

TEST("horses: riding a friend's while another has ours forgets neither")
{
	constexpr std::uint32_t COPY = 0xFF00BBBB;
	HorseRules::SetAside    aside;
	HorseRules::LastMount   last;
	bool                    lent = true;
	const auto              with = [&](std::uint32_t a_id) { return lent && a_id == BOUGHT; };
	CHECK((aside.Tick(BOUGHT, 0, with) == std::optional{ 0u }));
	last.Borrowed(aside.Aside());
	CHECK(!aside.Tick(COPY, COPY, with));
	CHECK(aside.Aside() == BOUGHT);
	CHECK((last.ForSave(COPY, COPY) == std::optional{ BOUGHT }));
	lent = false;
	CHECK(!aside.Tick(COPY, COPY, with));
	CHECK((last.Returned(COPY, COPY) == std::optional{ BOUGHT }));
	CHECK(!aside.Tick(BOUGHT, 0, with));
	CHECK(aside.Aside() == 0u);
}

TEST("horses: a press on a friend's asks for it, one on a body or on any other is the engine's")
{
	using HorseRules::OnPress;
	using HorseRules::Press;
	CHECK((OnPress({ .friends = true }) == Press::kAsk));
	CHECK((OnPress({}) == Press::kEngine));
	CHECK((OnPress({ .friends = true, .dead = true }) == Press::kEngine));  // searched
	CHECK((OnPress({ .friends = true, .ridden = true }) == Press::kNothing));
	CHECK((OnPress({ .friends = true, .busy = true }) == Press::kNothing));
}

TEST("horses: who sits on nothing after a load is got up, once, and nobody else is")
{
	HorseRules::SitsOnNothing sits;
	CHECK(!sits.Tick({ .sitting = true }, T0));  // no load
	sits.Loaded();
	CHECK(!sits.Tick({ .sitting = true }, T0));
	CHECK(!sits.Tick({ .sitting = true }, T0 + 1s));
	CHECK(sits.Tick({ .sitting = true }, T0 + 2s));
	CHECK(!sits.Tick({ .sitting = true }, T0 + 9s));
	for (const HorseRules::SitsOnNothing::See right : { HorseRules::SitsOnNothing::See{}, { .sitting = true, .mount = true }, { .sitting = true, .furniture = true } }) {
		sits.Loaded();
		CHECK(!sits.Tick(right, T0));
		CHECK(!sits.Tick({ .sitting = true }, T0 + 1s));
		CHECK(!sits.Tick({ .sitting = true }, T0 + 9s));
	}
}

// ---- the server ----

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> SayHorses(std::vector<std::uint32_t> a_ids) { return Protocol::Encode(Protocol::Horses{ .ids = std::move(a_ids) }); }

	std::optional<Protocol::HorseOwners> NextHorses(Fixture& a_fixture, PeerId a_peer)
	{
		const auto packet = a_fixture.fake->WaitFor(a_peer, Fixture::Type(MT::kHorseOwners));
		return packet ? Protocol::DecodeHorseOwners(*packet) : std::nullopt;
	}
}

TEST("horses: the server says whose each is to everyone and to one who joins later, and a leaver's go with them")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	const Protocol::HorseOwners adas{ { { 1, SHADOWMERE, 0 } } };
	CHECK(NextHorses(f, 1) == adas);
	CHECK(NextHorses(f, 2) == adas);
	f.fake->Deliver(2, SayHorses({ SHADOWMERE, BOUGHT }));
	const Protocol::HorseOwners both{ { { 1, SHADOWMERE, 0 }, { 2, SHADOWMERE, 0 }, { 2, BOUGHT, 0 } } };
	CHECK(NextHorses(f, 2) == both);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	CHECK(NextHorses(f, 3) == both);
	f.fake->Drop(2);
	CHECK(NextHorses(f, 3) == adas);
}

TEST("horses: one is named by the other game's own id, one made as a game ran as it is, and one of a mod it lacks not at all")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Horse.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Horse.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	const auto            out = FormTranslate::Translate(edge, FormTranslate::Way::kToSession, SayHorses({ SHADOWMERE, 0x01000800, BOUGHT }));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto said = Protocol::DecodeHorses(out.packet);
	REQUIRE(said);
	CHECK((said->ids == std::vector<std::uint32_t>{ SHADOWMERE, 0x02000800, BOUGHT }));
	const auto in = FormTranslate::Translate(edge, FormTranslate::Way::kToLocal,
		Protocol::Encode(Protocol::HorseOwners{ { { 1, BOUGHT, 0 }, { 1, 0x01000900, 0 }, { 2, 0x02000800, 1 } } }));
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeHorseOwners(in.packet);
	REQUIRE(heard);
	CHECK((heard->horses == std::vector<Protocol::HorseOwner>{ { 1, BOUGHT, 0 }, { 2, 0x01000800, 1 } }));
}

TEST("horses: ours is named as ours when it lies dead too, a stolen or a friend's never")
{
	CHECK(HorseRules::Named({ .mount = true, .ownerUs = true }));
	CHECK(HorseRules::Named({ .mount = true, .dead = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .dead = true, .ownerUs = true }));  // none to lend
	CHECK(!HorseRules::Named({ .mount = true, .dead = true }));
	CHECK(HorseRules::Named({ .mount = true, .commanded = true, .raised = true, .ownerUs = true }));  // its body, up by a spell
	CHECK(!HorseRules::Ours({ .mount = true, .commanded = true, .raised = true, .ownerUs = true }));
	CHECK(!HorseRules::Named({ .mount = true, .commanded = true, .ownerUs = true }));
	CHECK(!HorseRules::Named({ .mount = true, .dead = true, .borrowed = true, .ownerUs = true }));
	CHECK(!HorseRules::Named({ .mount = true, .horseFaction = true, .ownerOther = true }));
}

TEST("horses: a copy of one of the load order is of one of a kind, named with its owner or not")
{
	CHECK(NpcRules::OfLoadOrder({ SHADOWMERE, 0 }));
	CHECK(NpcRules::OfLoadOrder({ SHADOWMERE, 2 }));
	CHECK(!NpcRules::OfLoadOrder({ BOUGHT, 2 }));
}

TEST("horses: named with its owner, one of a plugin goes by that plugin, what is taken from its body too")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Horse.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Horse.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	using Way = FormTranslate::Way;

	Protocol::NpcOwners owners;
	owners.owners = { { { 0x02000800, 1 }, 1 }, { { 0x01000900, 1 }, 1 }, { { BOUGHT, 1 }, 1 } };
	const auto in = FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(owners));
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeNpcOwners(in.packet);
	REQUIRE(heard);
	REQUIRE(heard->owners.size() == 2u);
	CHECK((heard->owners[0].key == Protocol::NpcKey{ 0x01000800, 1 }));
	CHECK((heard->owners[1].key == Protocol::NpcKey{ BOUGHT, 1 }));

	Protocol::LootBatch batch;
	batch.entries = { { .holderId = 0x01000800, .itemId = 0xF, .count = 1, .spawner = 2 }, { .holderId = BOUGHT, .itemId = 0xF, .count = 1, .spawner = 2 } };
	const auto out = FormTranslate::Translate(edge, Way::kToSession, Protocol::Encode(batch, MT::kLoot));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto sent = Protocol::DecodeLootBatch(out.packet);
	REQUIRE(sent);
	CHECK(sent->entries[0].holderId == 0x02000800u);
	CHECK(sent->entries[1].holderId == BOUGHT);
	auto passed = *sent;
	for (auto& move : passed.entries) {
		move.number = 1;
		move.playerId = 2;
	}
	const auto back = FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(passed, MT::kRemoteLoot));
	const auto got = Protocol::DecodeLootBatch(back.packet);
	REQUIRE(got);
	CHECK(got->entries[0].holderId == 0x01000800u);
	CHECK(got->entries[1].holderId == BOUGHT);
}

namespace
{
	std::optional<Protocol::HorseAnswer> AskHorse(Fixture& a_fixture, PeerId a_peer, Protocol::HorseAsk a_ask)
	{
		a_fixture.fake->Deliver(a_peer, Protocol::Encode(a_ask));
		const auto packet = a_fixture.fake->WaitFor(a_peer, Fixture::Type(MT::kHorseAnswer));
		return packet ? Protocol::DecodeHorseAnswer(*packet) : std::nullopt;
	}
}

TEST("horses: the server lends one to one friend at a time, never from under its owner, and tells everyone")
{
	using Word = Protocol::HorseWord;
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE, BOUGHT }));
	REQUIRE(NextHorses(f, 2));
	CHECK((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Word::kLent }));
	CHECK((NextHorses(f, 2) == Protocol::HorseOwners{ { { 1, SHADOWMERE, 2 }, { 1, BOUGHT, 0 } } }));
	CHECK((AskHorse(f, 3, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Word::kTaken }));
	CHECK((AskHorse(f, 1, { 1, BOUGHT }) == Protocol::HorseAnswer{ 1, BOUGHT, Word::kOwn }));
	CHECK((AskHorse(f, 3, { 2, BOUGHT }) == Protocol::HorseAnswer{ 2, BOUGHT, Word::kUnknown }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = { BOUGHT, 1 }, .on = true } } }));
	CHECK((AskHorse(f, 1, { 1, BOUGHT }) == Protocol::HorseAnswer{ 1, BOUGHT, Word::kOwn }));  // (the ride is in the book by now)
	CHECK((AskHorse(f, 3, { 1, BOUGHT }) == Protocol::HorseAnswer{ 1, BOUGHT, Word::kRidden }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::HorseAsk{}));
	CHECK((NextHorses(f, 2) == Protocol::HorseOwners{ { { 1, SHADOWMERE, 0 }, { 1, BOUGHT, 0 } } }));
	CHECK((AskHorse(f, 3, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Word::kLent }));
}

TEST("horses: the rider is told when the owner loads another world")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	REQUIRE(NextHorses(f, 2));
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Horses{ .ids = { SHADOWMERE }, .anew = true }));
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer));
	REQUIRE(packet);
	CHECK((Protocol::DecodeHorseAnswer(*packet) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kEnded }));
}

TEST("horses: the rider is told when the owner loads another world, though another game could not be told of the horses")
{
	Fixture f;
	for (PeerId peer = 1; peer <= 3; ++peer) {
		REQUIRE(f.Join(peer, Fixture::MakeHello(std::format("Player {}", peer))));
	}
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	REQUIRE(NextHorses(f, 2));
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	f.fake->FailSend(3, Fixture::Type(MT::kHorseOwners));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Horses{ .ids = { SHADOWMERE }, .anew = true }));
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer), 10s);
	REQUIRE(packet);
	CHECK((Protocol::DecodeHorseAnswer(*packet) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kEnded }));
	CHECK(!f.server.Broke());
}

TEST("horses: the rider is told when the owner rides it or nobody did for long, though another game could not be told of the horses")
{
	for (const bool rides : { true, false }) {
		Server::Options options;
		options.horseWait = rides ? std::chrono::milliseconds{ 10min } : 400ms;
		Fixture f{ options };
		for (PeerId peer = 1; peer <= 3; ++peer) {
			REQUIRE(f.Join(peer, Fixture::MakeHello(std::format("Player {}", peer))));
		}
		f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
		REQUIRE(NextHorses(f, 2));
		REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
		f.fake->FailSend(3, Fixture::Type(MT::kHorseOwners));
		if (rides) {
			f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = { SHADOWMERE, 1 }, .on = true } } }));
		}
		const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer), 10s);
		REQUIRE(packet);
		CHECK((Protocol::DecodeHorseAnswer(*packet) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kEnded }));
		CHECK(!f.server.Broke());
	}
}

TEST("horses: each rider is told that the loan is over, though another one could not be")
{
	for (const PeerId deaf : { 2u, 3u }) {  // whoever is told first
		Fixture f;
		for (PeerId peer = 1; peer <= 3; ++peer) {
			REQUIRE(f.Join(peer, Fixture::MakeHello(std::format("Player {}", peer))));
		}
		f.fake->Deliver(1, SayHorses({ SHADOWMERE, BOUGHT }));
		REQUIRE(NextHorses(f, 2));
		REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
		REQUIRE((AskHorse(f, 3, { 1, BOUGHT }) == Protocol::HorseAnswer{ 1, BOUGHT, Protocol::HorseWord::kLent }));
		f.fake->FailSend(deaf, Fixture::Type(MT::kHorseAnswer));
		f.fake->Deliver(1, Protocol::Encode(Protocol::Horses{ .ids = { SHADOWMERE, BOUGHT }, .anew = true }));
		const auto packet = f.fake->WaitFor(5 - deaf, Fixture::Type(MT::kHorseAnswer), 10s);
		REQUIRE(packet);
		const auto said = Protocol::DecodeHorseAnswer(*packet);
		REQUIRE(said);
		CHECK(said->word == Protocol::HorseWord::kEnded);
		CHECK(!f.server.Broke());
	}
}

TEST("horses: the rider is told when the owner calls it back or rides it, long before anybody is waited for")
{
	Server::Options options;
	options.horseWait = 10min;  // longer than WaitFor: it isn't what ends the loan here
	options.horseCalledWait = 300ms;
	Fixture f{ options };
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	REQUIRE(NextHorses(f, 2));
	const Protocol::HorseAnswer over{ 1, SHADOWMERE, Protocol::HorseWord::kEnded };
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HorseAsk{ 1, SHADOWMERE }));
	auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer));
	REQUIRE(packet);
	CHECK(Protocol::DecodeHorseAnswer(*packet) == over);
	CHECK((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kUnknown }));
	std::this_thread::sleep_for(400ms);
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = { SHADOWMERE, 1 }, .on = true } } }));
	packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer));
	REQUIRE(packet);
	CHECK(Protocol::DecodeHorseAnswer(*packet) == over);
}

TEST("horses: the rider is told when nobody was on it for long")
{
	Server::Options options;
	options.horseWait = 400ms;
	Fixture f{ options };
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	REQUIRE(NextHorses(f, 2));
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer));
	REQUIRE(packet);
	CHECK((Protocol::DecodeHorseAnswer(*packet) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kEnded }));
}

TEST("horses: that a world was loaded is not lost with a message past the budget")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	REQUIRE(NextHorses(f, 2));
	REQUIRE((AskHorse(f, 2, { 1, SHADOWMERE }) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kLent }));
	for (int i = 0; i < 12; ++i) {
		f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	}
	f.fake->Deliver(1, Protocol::Encode(Protocol::Horses{ .ids = { SHADOWMERE }, .anew = true }));
	std::this_thread::sleep_for(700ms);
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kHorseAnswer));
	REQUIRE(packet);
	CHECK((Protocol::DecodeHorseAnswer(*packet) == Protocol::HorseAnswer{ 1, SHADOWMERE, Protocol::HorseWord::kEnded }));
}

TEST("horses: asked for by the other game's own id, and none of a mod the session lacks; words out of range are none")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Horse.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Horse.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	using Way = FormTranslate::Way;
	using Kind = FormTranslate::Result::Kind;
	const auto ask = FormTranslate::Translate(edge, Way::kToSession, Protocol::Encode(Protocol::HorseAsk{ 1, 0x01000800 }));
	REQUIRE(ask.kind == Kind::kChanged);
	CHECK((Protocol::DecodeHorseAsk(ask.packet) == Protocol::HorseAsk{ 1, 0x02000800 }));
	CHECK(FormTranslate::Translate(edge, Way::kToSession, Protocol::Encode(Protocol::HorseAsk{})).kind != Kind::kDrop);
	CHECK(FormTranslate::Translate(edge, Way::kToSession, Protocol::Encode(Protocol::HorseAsk{ 1, BOUGHT })).kind != Kind::kDrop);
	CHECK(FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(Protocol::HorseAnswer{ 1, 0x01000900, Protocol::HorseWord::kLent })).kind == Kind::kDrop);
	auto packet = Protocol::Encode(Protocol::HorseAnswer{ 1, BOUGHT, Protocol::HorseWord::kEnded });
	CHECK(Protocol::DecodeHorseAnswer(packet));
	packet.back() = Protocol::HORSE_WORD_COUNT;
	CHECK(!Protocol::DecodeHorseAnswer(packet));
	CHECK(!Protocol::DecodeHorseAsk(Protocol::Encode(Protocol::HorseAsk{ 1, 0 })));
}
