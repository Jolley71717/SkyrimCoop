#include "Test.h"
#include "SourceTree.h"

#include "game/DragonSeatRules.h"

#include <limits>
#include <string>

// When a friend's stand-in may get on the copy of a dragon, and how long that copy is a mount (src/game/DragonSeatRules.h).

namespace
{
	using DragonSeatRules::No;
	using DragonSeatRules::Seen;
}

TEST("dragon seat: the engine's no is a yes when nothing but the perk was missing, and stays a no for each thing it asks or should")
{
	const auto check = [](auto a_change) {
		Seen seen{ .apart = 200.0f };
		a_change(seen);
		return DragonSeatRules::WhyNotAtCheck(seen);
	};
	CHECK(check([](Seen&) {}) == No::kNone);
	CHECK(check([](Seen& a) { a.gone = true; }) == No::kGone);
	CHECK(check([](Seen& a) { a.dead = true; }) == No::kDead);
	CHECK(check([](Seen& a) { a.flying = true; }) == No::kFlying);
	CHECK(check([](Seen& a) { a.linked = true; }) == No::kTaken);
	CHECK(check([](Seen& a) { a.sameSpace = false; }) == No::kApart);
	CHECK(check([](Seen& a) { a.apart = 3000.0f; }) == No::kNone);
	CHECK(check([](Seen& a) { a.apart = 3001.0f; }) == No::kApart);
	CHECK(check([](Seen& a) { a.apart = std::numeric_limits<float>::quiet_NaN(); }) == No::kApart);
	CHECK(check([](Seen& a) { a.held = true; }) == No::kHeld);
	CHECK(check([](Seen& a) { a.swims = true; }) == No::kSwims);
	CHECK(check([](Seen& a) { a.flagged = false; }) == No::kFlag);
	CHECK(check([](Seen& a) { a.gettingOn = true; }) == No::kBusy);
	CHECK(check([](Seen& a) { a.inAir = true; }) == No::kInAir);
	CHECK(check([](Seen& a) { a.knocked = true; }) == No::kKnocked);
	CHECK(DragonSeatRules::NoName(No::kNone) == "none");
	CHECK(DragonSeatRules::NoName(No::kGone) == "gone");
	CHECK(DragonSeatRules::NoName(No::kFlag) == "flag");
	CHECK(DragonSeatRules::NoName(No::kKnocked) == "knocked");
}

TEST("dragon seat: what passes by itself doesn't keep a rider from being brought to the saddle, only the check from saying yes")
{
	const Seen passing{ .flagged = false, .gettingOn = true, .inAir = true, .knocked = true };
	CHECK(DragonSeatRules::WhyNot(passing) == No::kNone);
	CHECK(DragonSeatRules::WhyNotAtCheck(passing) != No::kNone);
	CHECK(DragonSeatRules::WhyNot({ .flying = true }) == No::kFlying);
	CHECK(DragonSeatRules::WhyNot({ .linked = true }) == No::kTaken);
	CHECK(DragonSeatRules::WhyNot({ .flying = true }, true) == No::kNone);  // both in the air: seated there
	CHECK(DragonSeatRules::WhyNot({ .flying = true, .linked = true }, true) == No::kTaken);
	CHECK(DragonSeatRules::WhyNot({ .dead = true }, true) == No::kDead);
	// just before the seat without the climb, which skips the engine's check
	CHECK(DragonSeatRules::WhyNotAtCheck({ .flying = true, .inAir = true }, true) == No::kNone);
	CHECK(DragonSeatRules::WhyNotAtCheck({ .flying = true, .gettingOn = true }, true) == No::kBusy);
	CHECK(DragonSeatRules::WhyNotAtCheck({ .flagged = false }, true) == No::kFlag);
	CHECK(DragonSeatRules::WhyNotAtCheck({ .knocked = true }, true) == No::kKnocked);
}

TEST("dragon seat: a dead dragon, or one that is unloaded or out of the world, carries nobody")
{
	CHECK(DragonSeatRules::Carries(false, false, true));
	CHECK(!DragonSeatRules::Carries(true, false, true));
	CHECK(!DragonSeatRules::Carries(false, true, true));
	CHECK(!DragonSeatRules::Carries(false, false, false));
}

TEST("dragon seat: a dragon has a tamed one's keyword while a friend's game says so or somebody is linked to it, and in a save only while linked")
{
	CHECK(DragonSeatRules::HasKeyword(true, false));
	CHECK(DragonSeatRules::HasKeyword(false, true));  // the friend's word ended, its stand-in still on it: the getting off asks for it
	CHECK(!DragonSeatRules::HasKeyword(false, false));
	CHECK(!DragonSeatRules::HasKeyword(true, false, true));
	CHECK(DragonSeatRules::HasKeyword(true, true, true));
	CHECK(DragonSeatRules::HasKeyword(false, true, true));
}

TEST("dragon seat: our own player is kept off a dragon that is a mount here only for a friend; a dead one is searched")
{
	CHECK(DragonSeatRules::KeepsOff(true, true));
	CHECK(!DragonSeatRules::KeepsOff(true, false));  // their own tamed one
	CHECK(!DragonSeatRules::KeepsOff(false, true));  // the friend's stand-in
	CHECK(!DragonSeatRules::KeepsOff(true, true, true));
	const auto root = *SourceTree::Root();
	const auto seat = SourceTree::WithoutComments(SourceTree::Read(root / "src/game/DragonSeat.cpp"));
	const auto check = seat.substr(seat.find("bool MayMount(RE::Actor* a_rider"));
	CHECK(check.find("KeepsOff(") < check.find("originalMayMount("));  // before the engine is asked, whose yes would stand
	const auto horses = SourceTree::WithoutComments(SourceTree::Read(root / "src/game/Horses.cpp"));
	const auto press = horses.substr(horses.find("bool ActivateHook("));
	CHECK(press.find("KeepsOff(") < press.find("originalActivate("));
}

TEST("dragon seat: a save is written after the stand-ins are off, so no dragon of theirs is a mount in it")
{
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*SourceTree::Root() / "src/main.cpp"));
	const auto off = main.find("RemotePlayers::BeforeSave()");
	const auto flag = main.find("DragonSeat::BeforeSave()");
	REQUIRE(off != std::string::npos);
	REQUIRE(flag != std::string::npos);
	CHECK(off < flag);
	CHECK(main.find("RemotePlayers::AfterLoad()") < main.find("DragonSeat::AfterLoad()"));  // nor after a load, once those it brought are gone
}
