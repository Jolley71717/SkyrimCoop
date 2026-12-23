#include "Test.h"

#include "game/AllyRules.h"
#include "game/CopyHealth.h"
#include "game/DamageRules.h"
#include "game/EffectRules.h"

#include <vector>

// Who deals a piece of damage, to whom, and what counts of it (docs/DESIGN.md, "Combat"): the rules.

namespace
{
	using DamageRules::Counted;
	using DamageRules::Dealer;
	using DamageRules::Judge;
	using DamageRules::On;

	// One actor in a game: who deals as it there, who is hurt as it there.
	struct Part
	{
		Dealer dealer;
		On     on;
	};
}

TEST("damage rules: our player's on a copy is sent, on what we run it stands; another's on a copy is its runner's")
{
	CHECK(Judge(Dealer::kOurPlayer, On::kCopy) == Counted::kSent);
	CHECK(Judge(Dealer::kOurPlayer, On::kRunHere) == Counted::kStands);
	for (const auto dealer : { Dealer::kNobody, Dealer::kOurAlly, Dealer::kRunHere, Dealer::kCopy, Dealer::kFriendAlly }) {
		CHECK(Judge(dealer, On::kCopy) == Counted::kBack);
		CHECK(Judge(dealer, On::kRunHere) == Counted::kStands);
	}
	for (const auto dealer : { Dealer::kNobody, Dealer::kRunHere, Dealer::kCopy }) {
		CHECK(Judge(dealer, On::kOurPlayer) == Counted::kStands);  // an enemy's, run here or a copy, a trap's: ours to take, here
	}
}

TEST("damage rules: a stand-in deals nothing and takes nothing, whoever the other is")
{
	for (int on = 0; on < static_cast<int>(On::kCount); ++on) {
		CHECK(Judge(Dealer::kStandIn, static_cast<On>(on)) == Counted::kBack);
	}
	for (int dealer = 0; dealer < static_cast<int>(Dealer::kCount); ++dealer) {
		CHECK(Judge(static_cast<Dealer>(dealer), On::kStandIn) == Counted::kBack);
	}
}

TEST("damage rules: with friendly fire on, a friend's stand-in's deed counts on our player and on no one else")
{
	CHECK(Judge(Dealer::kStandIn, On::kOurPlayer, true) == Counted::kStands);
	CHECK(Judge(Dealer::kStandIn, On::kOurPlayer, false) == Counted::kBack);
	for (int dealer = 0; dealer < static_cast<int>(Dealer::kCount); ++dealer) {
		for (int on = 0; on < static_cast<int>(On::kCount); ++on) {
			if (static_cast<Dealer>(dealer) != Dealer::kStandIn || static_cast<On>(on) != On::kOurPlayer) {
				CHECK(Judge(static_cast<Dealer>(dealer), static_cast<On>(on), true) == Judge(static_cast<Dealer>(dealer), static_cast<On>(on)));
			}
		}
	}
}

TEST("damage rules: in three games that all show one blow, it counts exactly once, or never between friends")
{
	// Game 0 is the dealer's where it has one. Each row: the dealer and the hurt one as games 0, 1 and 2 have them, and how
	// many of them count it (a hit sent counts in the runner's game, so it is one).
	struct Row
	{
		std::vector<Part> games;
		int               times;
	};
	const std::vector<Row> rows{
		// Player 0 strikes the NPC game 1 runs: sent by 0; the stand-in's own there and in 2 nothing.
		{ { { Dealer::kOurPlayer, On::kCopy }, { Dealer::kStandIn, On::kRunHere }, { Dealer::kStandIn, On::kCopy } }, 1 },
		// Player 0 strikes an NPC it runs.
		{ { { Dealer::kOurPlayer, On::kRunHere }, { Dealer::kStandIn, On::kCopy }, { Dealer::kStandIn, On::kCopy } }, 1 },
		// The NPC game 0 runs strikes the NPC game 1 runs.
		{ { { Dealer::kRunHere, On::kCopy }, { Dealer::kCopy, On::kRunHere }, { Dealer::kCopy, On::kCopy } }, 1 },
		// The NPC game 0 runs strikes player 1.
		{ { { Dealer::kRunHere, On::kStandIn }, { Dealer::kCopy, On::kOurPlayer }, { Dealer::kCopy, On::kStandIn } }, 1 },
		// Player 0's follower strikes the NPC game 1 runs.
		{ { { Dealer::kOurAlly, On::kCopy }, { Dealer::kFriendAlly, On::kRunHere }, { Dealer::kFriendAlly, On::kCopy } }, 1 },
		// A trap of every game's world strikes the NPC game 0 runs.
		{ { { Dealer::kNobody, On::kRunHere }, { Dealer::kNobody, On::kCopy }, { Dealer::kNobody, On::kCopy } }, 1 },
		// Player 0 strikes player 1, player 1's follower; player 0's follower strikes player 1 and their follower.
		{ { { Dealer::kOurPlayer, On::kStandIn }, { Dealer::kStandIn, On::kOurPlayer }, { Dealer::kStandIn, On::kStandIn } }, 0 },
		{ { { Dealer::kOurPlayer, On::kFriendAlly }, { Dealer::kStandIn, On::kOurAlly }, { Dealer::kStandIn, On::kFriendAlly } }, 0 },
		{ { { Dealer::kOurAlly, On::kStandIn }, { Dealer::kFriendAlly, On::kOurPlayer }, { Dealer::kFriendAlly, On::kStandIn } }, 0 },
		{ { { Dealer::kOurAlly, On::kFriendAlly }, { Dealer::kFriendAlly, On::kOurAlly }, { Dealer::kFriendAlly, On::kFriendAlly } }, 0 },
	};
	for (const auto& row : rows) {
		int times = 0;
		for (const auto& game : row.games) {
			times += Judge(game.dealer, game.on) != Counted::kBack ? 1 : 0;
		}
		CHECK(times == row.times);
	}
}

TEST("damage rules: health an effect gives back as it ends is no damage to add up, and it is its runner's NPC's")
{
	CHECK(DamageRules::Adds(Counted::kSent, false));
	CHECK(!DamageRules::Adds(Counted::kSent, true));
	CHECK(!DamageRules::Adds(Counted::kStands, false));
	using EffectRules::OnCopy;
	using EffectRules::Route;
	CHECK(OnCopy(EffectRules::kValueModifier, EffectRules::AV_HEALTH, { .recovers = true }) == Route::kRunner);
	CHECK(OnCopy(EffectRules::kPeakValueModifier, EffectRules::AV_HEALTH, { .recovers = true }) == Route::kRunner);
	CHECK(OnCopy(EffectRules::kValueModifier, EffectRules::AV_HEALTH) == Route::kBoth);
}

TEST("damage rules: our kill move kills a copy here, never a friend's companion; its runner's word kills either")
{
	CHECK(CopyHealth::DiesHere(false, true));
	CHECK(!CopyHealth::DiesHere(false, true, true));
	CHECK(!CopyHealth::DiesHere(false, false, true));
	CHECK(CopyHealth::DiesHere(true, false, true));
}

TEST("ally rules: companions are said at each change and every SAY_EVERY while there are any; a friend's are believed BELIEVED long")
{
	using namespace AllyRules;
	using namespace std::chrono_literals;
	const Clock::time_point t{ 100s };
	Saying<int>             saying;
	CHECK(!saying.Due({}, t));  // none, and none ever said
	CHECK(saying.Due({ 1 }, t));
	CHECK(!saying.Due({ 1 }, t + 1s));
	CHECK(saying.Due({ 1, 2 }, t + 1s));
	CHECK(saying.Due({ 1, 2 }, t + 1s + SAY_EVERY));
	CHECK(saying.Due({}, t + 7s));
	CHECK(!saying.Due({}, t + 60s));

	Friends<int> friends;
	friends.Heard(2, { 10, 11 }, t);
	friends.Heard(3, { 12 }, t + 10s);
	CHECK(friends.Now(t + 1s).size() == 3u);
	friends.Heard(2, { 11 }, t + 2s);
	CHECK((friends.Now(t + 11s) == std::vector<std::pair<std::uint32_t, int>>{ { 2u, 11 }, { 3u, 12 } }));
	CHECK((friends.Now(t + 2s + BELIEVED) == std::vector<std::pair<std::uint32_t, int>>{ { 3u, 12 } }));
}
