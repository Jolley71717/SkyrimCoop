#include "Test.h"

#include "SourceTree.h"

#include "game/QuestMendRules.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

// The game's own quest faults that are mended (docs/DESIGN.md, "The game's own quest faults"; src/game/QuestMendRules.h).

using namespace QuestMendRules;

namespace
{
	PexRead::Instruction Method(std::string a_name) { return { .op = PexRead::kCallMethod, .args = { std::move(a_name), "self", "::NoneVar" } }; }
	PexRead::Instruction Static(std::string a_name) { return { .op = PexRead::kCallStatic, .args = { "game", std::move(a_name), "::temp0" } }; }

	std::vector<Term> Package()
	{
		const Term guard{ .function = GET_DEAD, .op = NOT_EQUAL, .value = 1.0f, .onRef = true };
		return { Term{ .function = GET_STAGE, .op = EQUAL, .value = 20.0f, .form = NILHEIM }, guard, guard, guard };
	}

	// As the engine reads a list (+4A6FA0): items joined by OR, up to and with the first that is not, are one.
	bool Holds(const std::vector<Term>& a_terms, const std::vector<bool>& a_true)
	{
		for (std::size_t i = 0; i < a_terms.size(); ++i) {
			bool any = a_true[i];
			while (a_terms[i].either && i + 1 < a_terms.size()) {
				any = a_true[++i] || any;
			}
			if (!any) {
				return false;
			}
		}
		return true;
	}
}

TEST("mends: at stage 20 Telrav has a way to his camp whoever of its guards is dead, and one alone")
{
	auto terms = Package();
	CHECK(!Holds(terms, { true, false, true, true }));  // the fault: neither package holds with one dead
	REQUIRE(JudgeCamp(terms) == Camp::kMend);
	for (const auto at : CAMP_EITHER) {
		terms[at].either = true;
	}
	CHECK(JudgeCamp(terms) == Camp::kMended);
	for (int dead = 0; dead < 8; ++dead) {
		const std::vector<bool> alive{ true, (dead & 1) == 0, (dead & 2) == 0, (dead & 4) == 0 };
		CHECK(Holds(terms, alive) == (dead != 7));  // 7, all dead, is the other package's
		CHECK(!Holds(terms, { false, alive[1], alive[2], alive[3] }));  // at another stage never
	}
}

TEST("mends: a package with other conditions than the game's is left alone")
{
	const auto other = [](auto&& a_change) {
		auto terms = Package();
		a_change(terms);
		return JudgeCamp(terms) == Camp::kOther;
	};
	CHECK(other([](auto& a_t) { a_t.clear(); }));
	CHECK(other([](auto& a_t) { a_t.pop_back(); }));
	CHECK(other([](auto& a_t) { a_t.push_back(a_t.back()); }));
	CHECK(other([](auto& a_t) { a_t[0].value = 30.0f; }));
	CHECK(other([](auto& a_t) { a_t[0].op = 3; }));
	CHECK(other([](auto& a_t) { a_t[0].form = 0x0001BAED; }));
	CHECK(other([](auto& a_t) { a_t[0].either = true; }));
	CHECK(other([](auto& a_t) { a_t[2].op = EQUAL; }));
	CHECK(other([](auto& a_t) { a_t[2].onRef = false; }));
	CHECK(other([](auto& a_t) { a_t[3].function = GET_STAGE; }));
	CHECK(other([](auto& a_t) { a_t[1].plain = false; }));
	CHECK(other([](auto& a_t) { a_t[1].either = true; }));  // half of it
	CHECK(other([](auto& a_t) { a_t[3].either = true; }));
}

TEST("mends: a script is told by the calls of its function, in whatever case it was written")
{
	constexpr Shape shape{ "Door", "OnTriggerEnter", 4, { "GetPlayer", "Lock", "Activate" } };
	const auto      script = [](std::vector<PexRead::Instruction> a_code) { return PexRead::Script{ .name = "door", .functions = { { .name = "onTriggerEnter", .code = std::move(a_code) } } }; };
	const auto      own = script({ Static("getPlayer"), { .op = PexRead::kAssign, .args = { "a", "b" } }, Method("lock"), Method("Activate"), Method("Lock") });
	CHECK(Reads(&own, shape));
	CHECK(!Reads(nullptr, shape));
	const auto fewer = script({ Static("getPlayer"), Method("lock"), Method("Activate") });
	CHECK(!Reads(&fewer, shape));
	const auto another = script({ Static("getPlayer"), Method("lock"), Method("Activate"), Method("GetStage") });
	CHECK(!Reads(&another, shape));
	const auto order = script({ Method("lock"), Static("getPlayer"), Method("Activate"), Method("Lock") });
	CHECK(!Reads(&order, shape));
	auto twice = own;
	twice.functions.push_back(twice.functions[0]);
	twice.functions[1].state = "done";
	CHECK(!Reads(&twice, shape));
	auto renamed = own;
	renamed.functions[0].name = "OnTriggerLeave";
	CHECK(!Reads(&renamed, shape));
}

TEST("mends: a record that is not loaded says nothing yet; a changed one says no, whatever is missing beside it")
{
	constexpr Record OWN{ .there = true, .own = true }, OTHERS{ .there = true, .own = false }, AWAY{};
	const auto       judge = [](std::vector<Record> a_records, bool a_scripts = true) { return Judge(a_records, a_scripts); };
	CHECK(judge({ OWN, OWN, OWN }) == Answer::kStands);
	CHECK(judge({ OWN, AWAY, OWN }) == Answer::kNotYet);
	CHECK(judge({ AWAY, AWAY }) == Answer::kNotYet);
	CHECK(judge({ OWN, OTHERS }) == Answer::kChanged);
	CHECK(judge({ AWAY, OTHERS, AWAY }) == Answer::kChanged);
	CHECK(judge({ OWN, OWN }, false) == Answer::kChanged);
	CHECK(judge({ AWAY }, false) == Answer::kChanged);
}

TEST("mends: only an answer that can't change is kept: a look from elsewhere does not switch a mend off")
{
	Answers    answers;
	int        looks = 0;
	const auto ask = [&](const Own& a_own, Answer a_now) {
		return answers.Of(a_own, [&] { ++looks; return a_now; });
	};
	for (int i = 0; i < 60; ++i) {
		CHECK(ask(WAY_IN, Answer::kNotYet) == Answer::kNotYet);  // a minute away from the laboratory
	}
	CHECK(looks == 60);
	CHECK(ask(WAY_IN, Answer::kStands) == Answer::kStands);  // our player walks in
	CHECK(ask(WAY_IN, Answer::kNotYet) == Answer::kStands);  // and out again
	CHECK(looks == 61);
	CHECK(ask(CAMP, Answer::kChanged) == Answer::kChanged);  // each for itself
	CHECK(ask(CAMP, Answer::kStands) == Answer::kChanged);
	CHECK(looks == 62);
}

TEST("mends: the way into the Soul Cairn is opened once the quest settled it, and only when something shuts it")
{
	CHECK(OpensWay(true, true, true));
	CHECK(OpensWay(true, true, false));  // the laboratory's trigger puts them back one after the other
	CHECK(OpensWay(true, false, true));
	CHECK(!OpensWay(true, false, false));
	CHECK(!OpensWay(false, true, true));  // the story's own wall, before anybody chose
	CHECK(std::ranges::equal(CAIRN_SETTLED, std::array<std::uint16_t, 4>{ 110, 111, 115, 200 }));  // not 100: she still waits for a word
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestMends.cpp"));
	const auto asks = code.find("|| Stands(QuestMendRules::WAY_IN) != Answer::kStands");
	const auto acts = code.find("Keeps::Disable(wall)");
	REQUIRE(asks != std::string::npos && acts != std::string::npos);
	CHECK(asks < acts);
	const auto near = code.find("!lab->IsAttached()");
	REQUIRE(near != std::string::npos);
	CHECK(near < asks);  // nothing is asked of the laboratory from elsewhere
	CHECK(code.contains("if (Stands(QuestMendRules::CAMP) != Answer::kStands) {"));
	CHECK(code.contains("return answers.Of(a_own, "));
	CHECK(code.contains("return QuestMendRules::Judge(records, scripts);"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("QuestMends::Install();") && main.contains("QuestMends::Frame();"));
	CHECK(!SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp")).contains("QuestMends::"));  // also with no session
}

TEST("mends: a fort's battle that does not begin is said once, after five minutes, and the next one anew")
{
	FortWatch watch;
	const auto said = [&](bool a_waits, std::uint32_t a_looks) {
		int out = 0;
		for (std::uint32_t i = 0; i < a_looks; ++i) {
			out += watch.Look(a_waits) ? 1 : 0;
		}
		return out;
	};
	CHECK(said(true, FORT_LONG - 1) == 0);
	CHECK(said(false, 1) == 0);  // begun, or over
	CHECK(said(true, FORT_LONG - 1) == 0);
	CHECK(said(true, 1) == 1);
	CHECK(said(true, 5 * FORT_LONG) == 0);
	CHECK(said(false, 1) == 0);
	CHECK(said(true, 2 * FORT_LONG) == 1);
}

TEST("mends: the wall on the College's bridge is off once a friend's staff has opened it, not before")
{
	CHECK(OpensCollege(true, true));
	CHECK(!OpensCollege(false, true));  // MG07 50 has just put it there
	CHECK(!OpensCollege(true, false));
	CHECK(std::ranges::equal(COLLEGE_OPEN, std::array<std::uint16_t, 5>{ 20, 30, 40, 50, 200 }));  // not 10: the wall is what 10 is about
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestMends.cpp"));
	const auto asks = code.find("|| Stands(QuestMendRules::COLLEGE) != Answer::kStands");
	const auto acts = code.find("++college;");  // beside its Disable
	REQUIRE(asks != std::string::npos && acts != std::string::npos);
	CHECK(asks < acts);
	CHECK(code.contains("LookAtCollege();"));
	CHECK(code.substr(asks, acts - asks).contains("Keeps::Disable(wall);"));
}

TEST("mends: the staff is let work on the Eye only in the fight, and never while Ancano's own scene plays")
{
	CHECK(ReadiesEye(true, true, false, false, false));
	CHECK(!ReadiesEye(true, false, false, false, false));  // before 30
	CHECK(!ReadiesEye(true, true, true, false, false));    // Ancano is dead
	CHECK(!ReadiesEye(true, true, false, true, false));    // set already
	CHECK(!ReadiesEye(true, true, false, false, true));    // the scene sets it at its end
	CHECK(!ReadiesEye(false, true, false, false, false));
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestMends.cpp"));
	CHECK(code.contains("Plays(QuestMendRules::EYE_TAUNT)"));
	CHECK(code.contains("LookAtEye();"));
	CHECK(std::string_view{ EYE_SCRIPT } == "MG08QuestScript");  // of the quest's scripts the one that has it
}

TEST("mends: the Eye and the monks are gone once the quest has ended, but not from under the monks' own scene")
{
	CHECK(TakesEyeAway(true, false, true));
	CHECK(!TakesEyeAway(false, false, true));
	CHECK(!TakesEyeAway(true, true, true));
	CHECK(!TakesEyeAway(true, false, false));
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestMends.cpp"));
	CHECK(code.contains("data->LookupForm(id, QuestMendRules::EYE_AWAY.plugin)"));  // the monks are actors: a lookup by the type of a reference finds none
	CHECK(code.contains("TakesEyeAway(true, Plays(QuestMendRules::EYE_MONKS), !thing->IsDisabled())"));
}

TEST("mends: the barrier before Valerica is off once the last keeper is dead or she was spoken to after it, not before")
{
	CHECK(OpensBarrier(true, true));
	CHECK(!OpensBarrier(true, false));
	CHECK(!OpensBarrier(false, true));  // the keepers live: it is the quest's
	CHECK(std::ranges::equal(KEEPERS_DEAD, std::array<std::uint16_t, 2>{ 40, 50 }));  // not 30, her word to go and kill them
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestMends.cpp"));
	const auto asks = code.find("|| Stands(QuestMendRules::BARRIER) != Answer::kStands");
	const auto acts = code.find("Keeps::Disable(marker)");
	REQUIRE(asks != std::string::npos && acts != std::string::npos);
	CHECK(asks < acts);
	CHECK(code.contains("LookAtBarrier();"));
}
