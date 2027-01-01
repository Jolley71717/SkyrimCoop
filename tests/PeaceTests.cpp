#include "Test.h"

#include "game/AllyRules.h"
#include "game/PeaceRules.h"
#include "game/StandInRules.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

// The world leaves a friend's stand-in alone (docs/DESIGN.md, "Players"; src/game/PeaceRules.h): who is a stand-in for
// the engine's hooks, what the engine's asking about one is turned away, an actor seen fighting one told to stop and
// given up on, and the effects put on one.

using namespace std::chrono_literals;

namespace
{
	using Ask = PeaceRules::Ask;
	using Calm = PeaceRules::Calm;
	using Magic = PeaceRules::Magic;
	using Steady = std::chrono::steady_clock;

	constexpr std::uint32_t HOSTS = 0xFF000801;   // the host's stand-in, in the VM's game
	constexpr std::uint32_t THIRDS = 0xFF000802;  // a third player's
	constexpr std::uint32_t LEAVING = 0xFF0007F0;  // one on its way out
	constexpr std::uint32_t GUARD = 0x0001A68A;
	constexpr std::uint32_t WOLF = 0xFF000900;
}

TEST("peace ids: the set is what it was given, zero and repeats left out; empty finds nothing")
{
	PeaceRules::IdSet<8> set;
	CHECK(!set.Contains(HOSTS));
	CHECK(!set.Contains(0));
	CHECK(set.Count() == 0);
	const std::vector<std::uint32_t> ids{ HOSTS, 0, LEAVING, HOSTS };
	CHECK(set.Assign(ids));
	CHECK(set.Count() == 2);
	CHECK(set.Contains(HOSTS));
	CHECK(set.Contains(LEAVING));
	CHECK(!set.Contains(THIRDS));
	CHECK(!set.Contains(0));  // an empty slot is never an id

	// The one on its way out is gone, a third player's stand-in comes.
	const std::vector<std::uint32_t> next{ HOSTS, THIRDS };
	CHECK(set.Assign(next));
	CHECK(set.Count() == 2);
	CHECK(set.Contains(HOSTS));
	CHECK(set.Contains(THIRDS));
	CHECK(!set.Contains(LEAVING));

	CHECK(set.Assign({}));
	CHECK(set.Count() == 0);
	CHECK(!set.Contains(HOSTS));
}

TEST("peace ids: more than the set holds is said (false), and as many as fit are kept")
{
	PeaceRules::IdSet<2> set;
	const std::vector<std::uint32_t> three{ HOSTS, THIRDS, LEAVING };
	CHECK(!set.Assign(three));
	CHECK(set.Count() == 2);
	CHECK(set.Contains(HOSTS));
	CHECK(set.Contains(THIRDS));
	CHECK(!set.Contains(LEAVING));
	// The overflow went: room again.
	const std::vector<std::uint32_t> two{ HOSTS, LEAVING };
	CHECK(set.Assign(two));
	CHECK(set.Contains(LEAVING));
	CHECK(!set.Contains(THIRDS));
	CHECK(PeaceRules::MAX_WATCHED >= 16);
}

TEST("peace ids: an id kept from one set to the next is never missing while the set is written (a hook reads with no lock)")
{
	PeaceRules::IdSet<PeaceRules::MAX_WATCHED> set;
	const std::vector<std::uint32_t> first{ HOSTS, THIRDS };
	const std::vector<std::uint32_t> second{ LEAVING, HOSTS };
	set.Assign(first);
	std::atomic<bool>          done{ false };
	std::atomic<std::uint64_t> misses{ 0 };
	std::atomic<std::uint64_t> reads{ 0 };
	std::thread                reader([&] {
		while (!done.load()) {
			if (!set.Contains(HOSTS)) {
				misses.fetch_add(1);
			}
			reads.fetch_add(1);
		}
	});
	for (int i = 0; i < 20000; ++i) {
		set.Assign(i % 2 == 0 ? second : first);
	}
	done = true;
	reader.join();
	CHECK(misses.load() == 0);
	CHECK(reads.load() > 0);
	CHECK(set.Contains(HOSTS));
}

TEST("peace asks: a stand-in is no one's target, talker, crowd or threat, and asks none of it; everyone else as the engine says")
{
	CHECK(PeaceRules::Refused(false, true));   // a guard asked about the stand-in
	CHECK(PeaceRules::Refused(true, false));   // the stand-in asked about anyone (getting into furniture, its own update runs)
	CHECK(PeaceRules::Refused(true, true));    // one stand-in about another
	CHECK(!PeaceRules::Refused(false, false));  // a wolf about our player, a guard about a bandit: untouched
	// A friend's effect put on our NPC, their stand-in its caster, or the impact of a friend's arrow launched from their
	// stand-in on our player or an NPC: the engine's asking the stand-in about its target is the friend's deed, let
	// through; never about another stand-in, nor anyone's asking about a stand-in.
	CHECK(!PeaceRules::Refused(true, false, true));
	CHECK(PeaceRules::Refused(true, true, true));
	CHECK(PeaceRules::Refused(false, true, true));
	CHECK(PeaceRules::Refused(true, false, false));
	CHECK(PeaceRules::Name(Ask::kTarget) == "target");
	CHECK(PeaceRules::Name(Ask::kTalk) == "talk");
	CHECK(PeaceRules::Name(Ask::kWatch) == "watch");
	CHECK(PeaceRules::Name(Ask::kFlee) == "flee");
	CHECK(PeaceRules::Name(Ask::kAttack) == "attack");
	CHECK(static_cast<int>(Ask::kCount) == 5);
}

TEST("peace asks: a friend's blast reaches our player when they may harm them, and nobody else by that")
{
	const auto turned = [](bool a_askerIsStandIn, bool a_otherIsStandIn, bool a_ourPlayer, bool a_mayHarm) {
		return PeaceRules::Refused(a_askerIsStandIn, a_otherIsStandIn, PeaceRules::FriendsDeed(false, false, a_ourPlayer, a_mayHarm));
	};
	CHECK(!turned(true, false, true, true));   // the foe's blast, or anyone's with friendly fire on
	CHECK(turned(true, false, true, false));   // a third player's
	CHECK(turned(true, false, false, true));   // the foe's on an NPC near by: their own game deals that
	CHECK(turned(true, true, false, true));    // ... and on another friend's stand-in
	CHECK(PeaceRules::FriendsDeed(true, false, false, false));
	CHECK(PeaceRules::FriendsDeed(false, true, false, false));
	CHECK(!PeaceRules::FriendsDeed(false, false, false, false));
}

TEST("peace asks: may-it-attack (a creature's way to a fight) refuses a stand-in either way, and every hook kind has a name")
{
	// Actor::CanAttackActor, asked of each combat group member before a target joins the group's list: a wolf (hostile to
	// all) may not attack the stand-in it stands beside, the stand-in no one, our player not the stand-in; a wolf our
	// player, as the engine says. No friend's-effect exception: the hook never passes one (that is the target check's).
	CHECK(PeaceRules::Refused(false, true));
	CHECK(PeaceRules::Refused(true, false));
	CHECK(!PeaceRules::Refused(false, false));
	for (int i = 0; i < static_cast<int>(Ask::kCount); ++i) {
		CHECK(PeaceRules::Name(static_cast<Ask>(i)) != "?");
	}
	CHECK(PeaceRules::Name(Ask::kCount) == "?");
}

TEST("peace foes: an enemy of the players we run may pick a stand-in as its target and attack it; no one else, and only those asks")
{
	// A bandit or a wolf we run, alive: our player's enemy here is the friend's too.
	CHECK(PeaceRules::Foe(true, false, false, true, false));
	CHECK(!PeaceRules::Foe(false, false, false, true, false));  // dead
	CHECK(!PeaceRules::Foe(true, true, false, true, false));    // a guard: a stand-in's deeds are no crime here
	CHECK(!PeaceRules::Foe(true, false, true, true, false));    // our player's follower
	CHECK(!PeaceRules::Foe(true, false, false, false, false));  // a townsperson, a friendly NPC: leaves stand-ins alone
	CHECK(!PeaceRules::Foe(true, false, false, true, true));     // a shopkeeper our player stole from: angry with them alone
	// Its asking about a stand-in is let through; a stand-in's asking still is not, nor one stand-in's about another.
	CHECK(!PeaceRules::Refused(false, true, false, true));
	CHECK(PeaceRules::Refused(true, false, false, true));
	CHECK(PeaceRules::Refused(true, true, false, true));
	CHECK(!PeaceRules::Refused(false, false, false, true));
	// Only a target or an attack is a foe's to ask: no talk, crowd or flight from a stand-in.
	CHECK(PeaceRules::FoeMayAsk(Ask::kTarget));
	CHECK(PeaceRules::FoeMayAsk(Ask::kAttack));
	CHECK(!PeaceRules::FoeMayAsk(Ask::kTalk));
	CHECK(!PeaceRules::FoeMayAsk(Ask::kWatch));
	CHECK(!PeaceRules::FoeMayAsk(Ask::kFlee));
}

TEST("peace turns: a friend's hit makes the foe's target their stand-in, held by one fixed selector, let go once it steers no more")
{
	using PeaceRules::Turn;
	// The engine's ordered attack's priority, above the standard selector's (1, +55FEE0's).
	static_assert(PeaceRules::TURN_PRIORITY == 3);
	// None held: one made; MAX_TURNS held: the hit only starts the fight.
	CHECK(PeaceRules::TurnOf(false, false, false, 0) == Turn::kNew);
	CHECK(PeaceRules::TurnOf(false, false, false, PeaceRules::MAX_TURNS - 1) == Turn::kNew);
	CHECK(PeaceRules::TurnOf(false, false, false, PeaceRules::MAX_TURNS) == Turn::kFull);
	// Held, live, on the same stand-in: nothing more (the 8 hits of one friend make one turn).
	CHECK(PeaceRules::TurnOf(true, true, true, 1) == Turn::kAlready);
	// Another friend struck it: on them now. One the engine let go (a new fight, the target off the list): made again.
	CHECK(PeaceRules::TurnOf(true, true, false, 1) == Turn::kReplace);
	CHECK(PeaceRules::TurnOf(true, false, true, 1) == Turn::kReplace);
	CHECK(PeaceRules::TurnOf(true, false, true, PeaceRules::MAX_TURNS) == Turn::kReplace);  // a replace frees its own slot
	// Kept while the foe is here, a foe and steered; any of those gone: released.
	CHECK(PeaceRules::KeepTurn(true, true, true));
	CHECK(!PeaceRules::KeepTurn(false, true, true));  // unloaded or gone
	CHECK(!PeaceRules::KeepTurn(true, false, true));  // dead, or no foe now (calmed, a follower)
	CHECK(!PeaceRules::KeepTurn(true, true, false));  // its fight ended or the stand-in is off its group's list
}

TEST("peace foes: the set takes one more between sweeps, never 0, never twice, none past its room")
{
	PeaceRules::IdSet<2> set;
	const std::array<std::uint32_t, 1> one{ 0x10 };
	CHECK(set.Assign(one));
	CHECK(!set.Add(0));
	CHECK(set.Add(0x10));  // there already
	CHECK(set.Count() == 1);
	CHECK(set.Add(0x20));
	CHECK(set.Contains(0x20));
	CHECK(!set.Add(0x30));  // full
	CHECK(!set.Contains(0x30));
	CHECK(set.Count() == 2);
}

TEST("peace calm: an actor fighting a stand-in is told to stop, again only after the cool-down")
{
	PeaceRules::CalmBook book;
	const auto           t0 = Steady::now();
	CHECK(book.Seen(WOLF, t0) == Calm::kStop);
	CHECK(book.Seen(WOLF, t0 + 500ms) == Calm::kWait);  // the next sweep: told already
	CHECK(book.Seen(WOLF, t0 + PeaceRules::CALM_COOL - 1ms) == Calm::kWait);
	CHECK(book.Seen(WOLF, t0 + PeaceRules::CALM_COOL) == Calm::kStop);
	CHECK(book.Seen(GUARD, t0 + PeaceRules::CALM_COOL) == Calm::kStop);  // each actor on its own
	CHECK(book.Size() == 2);
	CHECK(book.GivenUp() == 0);
}

TEST("peace calm: one that fights a stand-in again each time it is told is given up on once, rests, then is told again")
{
	PeaceRules::CalmBook book;
	auto                 t = Steady::now();
	for (std::size_t i = 0; i < PeaceRules::CALM_TRIES; ++i) {
		CHECK(book.Seen(WOLF, t) == Calm::kStop);
		t += PeaceRules::CALM_COOL;
	}
	CHECK(book.Seen(WOLF, t) == Calm::kGiveUp);  // said once
	CHECK(book.GivenUp() == 1);
	CHECK(book.Seen(WOLF, t + 1s) == Calm::kWait);
	CHECK(book.Seen(WOLF, t + PeaceRules::CALM_REST - 1ms) == Calm::kWait);
	CHECK(book.Seen(WOLF, t + PeaceRules::CALM_REST) == Calm::kStop);  // its rest is over: told again, counted afresh
	CHECK(book.GivenUp() == 0);
}

TEST("peace calm: stops spread wider than the window never give an actor up")
{
	PeaceRules::CalmBook book;
	auto                 t = Steady::now();
	const auto           apart = PeaceRules::CALM_WINDOW / static_cast<int>(PeaceRules::CALM_TRIES - 1);
	for (int i = 0; i < 12; ++i) {
		CHECK(book.Seen(WOLF, t) == Calm::kStop);
		t += apart;
	}
	CHECK(book.GivenUp() == 0);
}

TEST("peace calm: an actor told nothing for the window is forgotten; one given up on is kept until its rest is over")
{
	PeaceRules::CalmBook book;
	const auto           t0 = Steady::now();
	book.Seen(GUARD, t0);
	auto t = t0;
	for (std::size_t i = 0; i <= PeaceRules::CALM_TRIES; ++i) {
		book.Seen(WOLF, t);
		t += PeaceRules::CALM_COOL;
	}
	CHECK(book.GivenUp() == 1);
	book.Age(t0 + PeaceRules::CALM_WINDOW);
	CHECK(book.Size() == 1);  // the guard went, the wolf rests
	const auto restEnd = t - PeaceRules::CALM_COOL + PeaceRules::CALM_REST;
	book.Age(restEnd - 1ms);
	CHECK(book.Size() == 1);
	book.Age(restEnd);
	CHECK(book.Size() == 0);
	book.Seen(GUARD, restEnd);
	book.Clear();
	CHECK(book.Size() == 0);
}

TEST("peace calm: a full book makes room by forgetting old entries, and a new actor waits while it is full of recent ones")
{
	PeaceRules::CalmBook book;
	const auto           t0 = Steady::now();
	for (std::uint32_t i = 0; i < PeaceRules::CALM_MAX; ++i) {
		CHECK(book.Seen(0x00100000 + i, t0) == Calm::kStop);
	}
	CHECK(book.Size() == PeaceRules::CALM_MAX);
	CHECK(book.Seen(WOLF, t0 + 1s) == Calm::kWait);  // all told within the window: no room
	CHECK(book.Size() == PeaceRules::CALM_MAX);
	CHECK(book.Seen(WOLF, t0 + PeaceRules::CALM_WINDOW) == Calm::kStop);  // the old ones forgotten
	CHECK(book.Size() == 1);
}

TEST("peace magic: anyone's effect on a stand-in is refused; a stand-in's on another refused, on itself as its kind says")
{
	// Anyone's on a stand-in: a guard's spell, our player's heal, a trap's or a hazard's (no caster).
	CHECK(PeaceRules::JudgeMagic(false, true, false, false) == Magic::kRefusedOn);
	CHECK(PeaceRules::JudgeMagic(false, true, false, true) == Magic::kRefusedOn);  // even a kind a stand-in shows on itself
	// One stand-in's on another: refused on the target (the caster's friend's game deals it).
	CHECK(PeaceRules::JudgeMagic(true, true, false, false) == Magic::kRefusedOn);
	// A stand-in's on someone else: its friend's game deals it.
	CHECK(PeaceRules::JudgeMagic(true, false, false, false) == Magic::kRefused);
	// Its own on itself: what it shows (a light, a cloak, invisibility) held; the rest refused.
	CHECK(PeaceRules::JudgeMagic(true, true, true, true) == Magic::kKept);
	CHECK(PeaceRules::JudgeMagic(true, true, true, false) == Magic::kRefused);
	CHECK(PeaceRules::JudgeMagic(true, false, true, true) == Magic::kKept);
	// Neither a stand-in: the engine's.
	CHECK(PeaceRules::JudgeMagic(false, false, false, false) == Magic::kLet);
	CHECK(PeaceRules::JudgeMagic(false, false, true, true) == Magic::kLet);
}

TEST("peace magic: what a stand-in casts is judged as before (StandInRules::MagicKept), now with the target's side")
{
	const std::array kinds{ StandInRules::kArchNone, StandInRules::kValueModifier, StandInRules::kScript, StandInRules::kCloak, StandInRules::kLight,
		StandInRules::kSummonCreature, StandInRules::kBoundWeapon, StandInRules::kInvisibility };
	for (const auto kind : kinds) {
		for (const bool onItself : { false, true }) {
			const bool kept = StandInRules::MagicKept(onItself, kind);
			const auto verdict = PeaceRules::JudgeMagic(true, onItself, onItself, kept);
			CHECK((verdict == Magic::kKept) == kept);
			CHECK(verdict != Magic::kLet);
		}
	}
}

TEST("peace calm: a stand-in found in a fight is taken out by the same book as the actors fighting one, apart from them")
{
	PeaceRules::CalmBook book;
	const auto           t0 = Steady::time_point{} + 100s;
	// The guard fighting it and the stand-in itself are told apart (their own entries), each at most once a cool-down.
	CHECK(book.Seen(GUARD, t0) == Calm::kStop);
	CHECK(book.Seen(HOSTS, t0) == Calm::kStop);
	CHECK(book.Seen(HOSTS, t0 + 1s) == Calm::kWait);
	CHECK(book.Seen(GUARD, t0 + 1s) == Calm::kWait);
	CHECK(book.Size() == 2);
	// Back in a fight after each stop (its furniture update, say): given up on for the rest, not stopped every sweep.
	CHECK(book.Seen(HOSTS, t0 + 2s) == Calm::kStop);
	CHECK(book.Seen(HOSTS, t0 + 4s) == Calm::kStop);
	CHECK(book.Seen(HOSTS, t0 + 6s) == Calm::kStop);
	CHECK(book.Seen(HOSTS, t0 + 8s) == Calm::kGiveUp);
	CHECK(book.Seen(HOSTS, t0 + 10s) == Calm::kWait);
	CHECK(book.Seen(HOSTS, t0 + 8s + PeaceRules::CALM_REST) == Calm::kStop);
}

TEST("peace prompt: none over a stand-in, whatever the game would show; anyone else's is the game's")
{
	CHECK(!PeaceRules::ShowsPrompt(true, true));   // the game's own Pickpocket, Search, Talk: all one
	CHECK(!PeaceRules::ShowsPrompt(true, false));
	CHECK(PeaceRules::ShowsPrompt(false, true));   // a townsperson can still be talked to and robbed, a body searched
	CHECK(!PeaceRules::ShowsPrompt(false, false));  // none is made up
}

TEST("peace line: whoever stands on the line through the stand-in, out past it, is on it; beside, behind the caster or far is not")
{
	using PeaceRules::Flat;
	using PeaceRules::OnLine;
	const Flat caster{ 0.0f, 0.0f };
	const Flat standIn{ 100.0f, 0.0f };  // 100 u ahead, along x
	// Behind the stand-in, on the line: hit by a spell passing through it.
	CHECK(OnLine(caster, standIn, { 400.0f, 0.0f }, 3000.0f, 200.0f));
	CHECK(OnLine(caster, standIn, { 3000.0f, 150.0f }, 3000.0f, 200.0f));
	// Between the caster and the stand-in (a Flames cone reaches it too), and just behind the caster.
	CHECK(OnLine(caster, standIn, { 50.0f, -50.0f }, 3000.0f, 200.0f));
	CHECK(OnLine(caster, standIn, { -150.0f, 0.0f }, 3000.0f, 200.0f));
	// Beside the line, beyond its reach, or well behind the caster: not on it.
	CHECK(!OnLine(caster, standIn, { 400.0f, 250.0f }, 3000.0f, 200.0f));
	CHECK(!OnLine(caster, standIn, { 3200.0f, 0.0f }, 3000.0f, 200.0f));
	CHECK(!OnLine(caster, standIn, { -300.0f, 0.0f }, 3000.0f, 200.0f));
	// Any direction: a diagonal line, a villager on it and one off it.
	const Flat diagonal{ 100.0f, 100.0f };
	CHECK(OnLine(caster, diagonal, { 1000.0f, 1000.0f }, 3000.0f, 200.0f));
	CHECK(!OnLine(caster, diagonal, { 1000.0f, 0.0f }, 3000.0f, 200.0f));
	// A stand-in on the caster's own spot: anyone within the reach is on it (no direction to judge by).
	CHECK(OnLine(caster, { 0.5f, 0.0f }, { 0.0f, 2900.0f }, 3000.0f, 200.0f));
	CHECK(!OnLine(caster, { 0.5f, 0.0f }, { 0.0f, 3100.0f }, 3000.0f, 200.0f));
}

// ---- a friend's companion ----

TEST("peace companions: a friend's is no enemy of our side either way, unless that friend and our player may harm each other")
{
	using enum PeaceRules::Side;
	using PeaceRules::Judged;
	for (const bool fighting : { false, true }) {
		for (const bool foe : { false, true }) {
			CHECK(PeaceRules::JudgeCompanion(kFriends, kOurs, false, fighting, foe) == Judged::kNo);
			CHECK(PeaceRules::JudgeCompanion(kOurs, kFriends, false, fighting, foe) == Judged::kNo);
			// Friendly fire on, or a duel with that friend: what the stand-in itself would be.
			CHECK(PeaceRules::JudgeCompanion(kFriends, kOurs, true, fighting, foe) == Judged::kAsStandIn);
			CHECK(PeaceRules::JudgeCompanion(kOurs, kFriends, true, fighting, foe) == Judged::kAsStandIn);
			// The friends among themselves, whatever our player may do.
			for (const bool harm : { false, true }) {
				CHECK(PeaceRules::JudgeCompanion(kFriends, kFriends, harm, fighting, foe) == Judged::kNo);
				CHECK(PeaceRules::JudgeCompanion(kFriends, kStandIn, harm, fighting, foe) == Judged::kNo);
				CHECK(PeaceRules::JudgeCompanion(kStandIn, kFriends, harm, fighting, foe) == Judged::kNo);
			}
		}
	}
}

TEST("peace companions: anyone else takes a friend's for what the friend is, may fight back, and is attacked by none of its own accord")
{
	using enum PeaceRules::Side;
	using PeaceRules::Judged;
	for (const bool harm : { false, true }) {
		CHECK(PeaceRules::JudgeCompanion(kOther, kFriends, harm, false, false) == Judged::kAsStandIn);  // a guard, a townsman
		CHECK(PeaceRules::JudgeCompanion(kOther, kFriends, harm, false, true) == Judged::kYes);         // an enemy of the players
		CHECK(PeaceRules::JudgeCompanion(kOther, kFriends, harm, true, false) == Judged::kYes);         // one struck, or in that fight
		CHECK(PeaceRules::JudgeCompanion(kFriends, kOther, harm, false, false) == Judged::kNo);
		CHECK(PeaceRules::JudgeCompanion(kFriends, kOther, harm, false, true) == Judged::kNo);
		CHECK(PeaceRules::JudgeCompanion(kFriends, kOther, harm, true, false) == Judged::kYes);
	}
}

TEST("peace companions: where neither is a friend's the engine is asked, whatever else holds")
{
	using enum PeaceRules::Side;
	for (const auto asker : { kOther, kOurs, kStandIn }) {
		for (const auto other : { kOther, kOurs, kStandIn }) {
			CHECK(PeaceRules::JudgeCompanion(asker, other, true, true, true) == PeaceRules::Judged::kEngine);
		}
	}
}

TEST("ally companions: each is found with its friend and stand-in, no other is, and what is told anew replaces what was")
{
	using AllyRules::Companion;
	AllyRules::Companions<3> set;
	CHECK(!set.Any() && !set.MayHold(WOLF) && !set.Of(WOLF));
	const Companion wolf{ WOLF, 2, 77 };
	const Companion guard{ GUARD, 3, 0 };
	CHECK(set.Assign(std::array{ wolf, Companion{}, guard, wolf }));
	CHECK(set.Any());
	CHECK(set.Of(WOLF) == wolf);
	CHECK(set.Of(GUARD) == guard);
	CHECK(!set.MayHold(WOLF + 1));   // told apart without a walk
	CHECK(set.MayHold(WOLF + 1024));  // the same last ten bits: looked for, and not found
	CHECK(!set.Of(WOLF + 1024));
	CHECK(!set.Of(0));
	const Companion again{ WOLF, 2, 78 };  // its friend's stand-in was placed anew
	CHECK(set.Assign(std::array{ again }));
	CHECK(set.Of(WOLF) == again);
	CHECK(!set.Of(GUARD) && !set.MayHold(GUARD));
	CHECK(!set.Assign(std::array{ again, guard, Companion{ 5, 1, 0 }, Companion{ 6, 1, 0 } }));  // one more than fits
	CHECK(set.Of(WOLF) == again && set.Of(GUARD) == guard && set.Of(5) && !set.Of(6));
	CHECK(set.Assign({}));
	CHECK(!set.Any() && !set.Of(WOLF));
}

TEST("ally companions: one that stays is never missing while they are written (the engine asks on any thread)")
{
	using AllyRules::Companion;
	AllyRules::Companions<8> set;
	const Companion          stays{ WOLF, 2, 77 };
	set.Assign(std::array{ stays });
	std::atomic<bool> stop{ false };
	std::atomic<int>  missed{ 0 };
	std::thread       reader{ [&] {
        while (!stop) {
            missed += set.Of(WOLF) == stays ? 0 : 1;
        }
    } };
	for (std::uint32_t i = 0; i < 20000; ++i) {
		if (i % 2 == 0) {
			set.Assign(std::array{ Companion{ 0xFF001000 + i, 3, i }, stays });
		} else {
			set.Assign(std::array{ stays });
		}
	}
	stop = true;
	reader.join();
	CHECK(missed == 0);
}

namespace
{
	// Whether a_who may attack that companion, as StandInPeace puts it together. The guards are two comrades; nobody else is
	// anybody's. A handle here is the id itself.
	constexpr std::uint32_t GUARDS_MATE = GUARD + 1;
	template <std::size_t N>
	PeaceRules::Judged MayAttack(const AllyRules::Struck<N>& a_struck, std::uint32_t a_who, std::uint32_t a_companion, Steady::time_point a_now)
	{
		const auto comrade = [&](std::uint32_t a_victim, std::uint32_t a_handle) {
			const bool guards = (a_victim == GUARD || a_victim == GUARDS_MATE) && (a_who == GUARD || a_who == GUARDS_MATE);
			return a_handle == a_victim && PeaceRules::Comrades(false, guards ? 2 : 0);
		};
		return PeaceRules::JudgeCompanion(PeaceRules::Side::kOther, PeaceRules::Side::kFriends, false,
			a_struck.Lately(a_who, a_companion, a_now) || a_struck.LatelyBy(a_companion, a_now, comrade), false);
	}
}

TEST("ally apart: a companion that fights another still has our side on its list from before, and is told to stop")
{
	using enum PeaceRules::Side;
	using PeaceRules::Apart;
	using PeaceRules::Judged;
	const auto ours = PeaceRules::JudgeCompanion(kFriends, kOurs, false, true, false);
	CHECK(ours == Judged::kNo);
	CHECK(Apart(ours, kOurs, true, true));
	CHECK(Apart(ours, kOurs, false, true));   // its target is a bandit: the compass would show it as our enemy all the same
	CHECK(Apart(ours, kOurs, true, false));
	CHECK(!Apart(ours, kOurs, false, false));
	CHECK(!Apart(PeaceRules::JudgeCompanion(kFriends, kOther, false, true, false), kOther, true, true));   // the bandit's fight goes on
	CHECK(!Apart(PeaceRules::JudgeCompanion(kFriends, kOurs, true, true, false), kOurs, true, true));      // friendly fire, or a duel
}

TEST("ally struck: a comrade the companion never struck may join the struck one's fight, for as long as it strikes them")
{
	using enum PeaceRules::Judged;
	constexpr std::uint32_t  BANDIT = 0xFF000B01;  // the companion
	AllyRules::Struck<4>     struck;
	const Steady::time_point t{ 1000s };
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t) == kAsStandIn);
	struck.Note(GUARD, BANDIT, t, GUARD);
	CHECK(MayAttack(struck, GUARD, BANDIT, t + 9s) == kYes);
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t + 9s) == kYes);
	CHECK(!struck.Lately(GUARDS_MATE, BANDIT, t));                             // whose enemy it is stays between the two
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT + 1, t) == kAsStandIn);        // another companion struck nobody
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t + 10s) == kAsStandIn);
	struck.Note(GUARD, BANDIT, t + 8s, GUARD);                                 // again
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t + 17s) == kYes);
	struck.Clear();
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t + 9s) == kAsStandIn);
}

TEST("ally struck: a companion that struck only an enemy, or only a copy, leaves a bystander as they were")
{
	using enum PeaceRules::Judged;
	constexpr std::uint32_t  BANDIT = 0xFF000B01;
	AllyRules::Struck<4>     struck;
	const Steady::time_point t{ 1000s };
	struck.Note(WOLF, BANDIT, t, WOLF);  // a wolf near the guards
	CHECK(MayAttack(struck, WOLF, BANDIT, t) == kYes);  // it may fight back
	CHECK(MayAttack(struck, GUARD, BANDIT, t) == kAsStandIn);
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t) == kAsStandIn);
	struck.Note(GUARD, BANDIT, t);  // a guard another game runs: no handle
	CHECK(MayAttack(struck, GUARD, BANDIT, t) == kYes);
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t) == kAsStandIn);
	struck.Note(GUARD, BANDIT, t, GUARD);  // struck again, ours now
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t) == kYes);
	struck.Note(GUARD, BANDIT, t);  // and another game's again
	CHECK(MayAttack(struck, GUARDS_MATE, BANDIT, t) == kAsStandIn);
	CHECK(PeaceRules::Comrades(true, 0));  // one combat group, no ties of faction
	CHECK(PeaceRules::Comrades(false, 3));
	CHECK(!PeaceRules::Comrades(false, 0) && !PeaceRules::Comrades(false, 1));
}

TEST("ally struck: whom a companion struck may fight that one back for a while, and the oldest makes room")
{
	AllyRules::Struck<2>    struck;
	const Steady::time_point t{ 1000s };
	CHECK(!struck.Lately(GUARD, WOLF, t));
	struck.Note(GUARD, WOLF, t);
	CHECK(struck.Lately(GUARD, WOLF, t + 9s));
	CHECK(!struck.Lately(GUARD, WOLF, t + 10s));
	CHECK(!struck.Lately(WOLF, GUARD, t));         // not the other way about
	CHECK(!struck.Lately(GUARD, WOLF + 1, t));     // nor another's companion
	struck.Note(GUARD, WOLF, t + 8s);              // struck again
	CHECK(struck.Lately(GUARD, WOLF, t + 17s));
	struck.Note(GUARD, WOLF + 1, t + 9s);
	struck.Note(GUARD, WOLF + 2, t + 9s);
	CHECK(!struck.Lately(GUARD, WOLF, t + 9s));
	CHECK(struck.Lately(GUARD, WOLF + 1, t + 9s) && struck.Lately(GUARD, WOLF + 2, t + 9s));
	struck.Clear();
	CHECK(!struck.Lately(GUARD, WOLF + 2, t + 9s));
}
