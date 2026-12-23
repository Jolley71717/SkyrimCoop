#include "Test.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "../bot/Script.h"
#include "game/ChangeRules.h"
#include "game/EffectRules.h"

#include <chrono>
#include <string>
#include <vector>

// Changed targets (docs/DESIGN.md, "Changed targets"): which effects need the NPC in their caster's game, the claim that
// brings it there, the word that it is out of the world, and when another game takes its own out and puts it back.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Protocol::NpcChanged;
	using ChangeRules::Hidden;
	using Do = Hidden::Do;

	constexpr Protocol::NpcKey BANDIT{ 0x00012345, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };

	std::vector<NpcChanged> Changed(Fixture& a_f, PeerId a_peer)
	{
		std::vector<NpcChanged> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcChanged) {
				const auto msg = Protocol::DecodeNpcChanged(sent.data);
				REQUIRE(msg);
				CHECK(sent.reliable);
				out.push_back(*msg);
			}
		}
		return out;
	}

	void Join(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer))));
	}

	void Claim(Fixture& a_f, PeerId a_peer, Why a_why)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, a_why } } }));
	}

	void Say(Fixture& a_f, PeerId a_peer, bool a_on, Protocol::NpcKey a_key = BANDIT)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(NpcChanged{ .key = a_key, .changed = a_on }));
	}

	void Quiet(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		REQUIRE(a_f.fake->Settle());
		for (const auto peer : a_peers) {
			(void)a_f.fake->Take(peer);
		}
	}
}

TEST("change rules: an effect that is all its script's, which names a creature, needs its NPC in the caster's game; a breath or a drain does not")
{
	using EffectRules::TakesNpc;
	CHECK(TakesNpc(EffectRules::kValueModifier, 1.0f, true, false));  // the Wabbajack
	CHECK(TakesNpc(EffectRules::kValueModifier, 0.0f, true, false));
	CHECK(TakesNpc(EffectRules::kScript, 40.0f, true, false));
	CHECK(!TakesNpc(EffectRules::kValueModifier, 50.0f, true, false));  // Fire Breath, whose script calls a wyrm up
	CHECK(!TakesNpc(EffectRules::kValueModifier, 1.0f, false, false));
	CHECK(!TakesNpc(EffectRules::kScript, 0.0f, false, false));  // Dragonrend: its runner's, as before
	CHECK(!TakesNpc(EffectRules::kScript, 0.0f, true, true));    // another game's spawn can't change hands
	CHECK(EffectRules::RouteName(EffectRules::Route::kTake) == "take");
}

TEST("change rules: a script's property names a creature by its type, whatever its capitals")
{
	CHECK(ChangeRules::NamesCreature("ActorBase"));
	CHECK(ChangeRules::NamesCreature("actorbase"));
	CHECK(ChangeRules::NamesCreature("Race"));
	CHECK(ChangeRules::NamesCreature("LeveledActor"));
	for (const auto other : { "", "Actor", "ObjectReference", "ActorBas", "ActorBases", "Spell", "Explosion" }) {
		CHECK(!ChangeRules::NamesCreature(other));
	}
}

TEST("change rules: an NPC is hidden once while the word holds and shown as it ends, in a save, and never when it was not we who hid it")
{
	Hidden one;
	CHECK(one.Look(true, false, false) == Do::kNothing);  // not in our loaded world: when it comes
	CHECK(one.Look(true, true, false) == Do::kHide);
	CHECK(one.Ours());
	CHECK(one.Look(true, false, true) == Do::kNothing);
	CHECK(one.Out(true) == Do::kShow);  // a save
	CHECK(!one.Ours());
	CHECK(one.Look(true, true, false) == Do::kHide);  // and hidden again after it
	CHECK(one.Look(false, false, true) == Do::kShow);
	CHECK(one.Look(false, false, true) == Do::kNothing);
	CHECK(one.Out(true) == Do::kNothing);

	Hidden theirs;  // our own game's quest has it disabled
	CHECK(theirs.Look(true, false, true) == Do::kNothing);
	CHECK(theirs.Look(false, false, true) == Do::kNothing);
	CHECK(theirs.Out(true) == Do::kNothing);

	Hidden shown;  // our own game's script enables it meanwhile: left so
	CHECK(shown.Look(true, true, false) == Do::kHide);
	CHECK(shown.Look(true, true, false) == Do::kNothing);
	CHECK(shown.Look(true, true, false) == Do::kNothing);
	CHECK(shown.Look(false, true, false) == Do::kNothing);
	CHECK(shown.Look(true, true, false) == Do::kHide);  // the next change is one more
}

TEST("change book: a claim for an effect that changes its target is granted over a fight, a follower and a hand-over just made; not of another's spawn")
{
	NpcBook::Book book;
	const auto    t = NpcBook::Clock::time_point{} + 1000s;
	using Outcome = NpcBook::Outcome;
	CHECK(book.Claim(2, { BANDIT, Why::kFollower }, t) == Outcome::kGranted);
	CHECK(book.Claim(1, { BANDIT, Why::kFight }, t + 1ms) == Outcome::kRefused);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 2ms) == Outcome::kGranted);
	CHECK(book.Owner(BANDIT) == 1u);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 3ms) == Outcome::kKept);
	CHECK(book.Claim(2, { BANDIT, Why::kFight }, t + 4ms) == Outcome::kRefused);  // not back at once under the script
	CHECK(book.Claim(1, { WOLF_OF_1, Why::kHave }, t) == Outcome::kGranted);
	CHECK(book.Claim(2, { WOLF_OF_1, Why::kChange }, t + 60s) == Outcome::kRefused);
}

TEST("change messages: number, round trip, what is refused, and another load order's")
{
	static_assert(static_cast<std::uint8_t>(MT::kNpcChanged) == 225);
	static_assert(static_cast<std::uint8_t>(Why::kChange) == 5);
	const NpcChanged msg{ .runner = 2, .key = BANDIT, .changed = true };
	auto             bytes = Protocol::Encode(msg);
	CHECK(Protocol::DecodeNpcChanged(bytes) == msg);
	bytes.back() = 2;
	CHECK(!Protocol::DecodeNpcChanged(bytes));
	CHECK(!Protocol::DecodeNpcChanged(Protocol::Encode(NpcChanged{ .changed = true })));
	bytes.push_back(0);
	CHECK(!Protocol::DecodeNpcChanged(bytes));

	using Kind = FormTranslate::Result::Kind;
	CHECK(FormTranslate::CarriesForms(MT::kNpcChanged));
	const auto            host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "B.esp" }, {});
	const auto            guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp" }, {});
	const FormIds::Mapper edge(guest, host);
	const auto            in = [&](std::uint32_t a_id) {
		return FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(NpcChanged{ .key = { a_id, 0 }, .changed = true }));
	};
	const auto theirs = in(0x02000ABC);
	REQUIRE(theirs.kind == Kind::kChanged);
	CHECK((Protocol::DecodeNpcChanged(theirs.packet) == NpcChanged{ .key = { 0x01000ABC, 0 }, .changed = true }));
	CHECK(in(0x01000ABC).kind == Kind::kDrop);
}

TEST("change server: the runner's word alone goes to the others and to a joiner, once each way")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Claim(f, 1, Why::kChange);
	Quiet(f, { 1, 2 });
	Say(f, 2, true);  // not its runner
	Say(f, 1, true, WOLF_OF_1);
	Say(f, 1, true);
	Say(f, 1, true);
	REQUIRE(f.fake->Settle());
	CHECK((Changed(f, 2) == std::vector<NpcChanged>{ { .runner = 1, .key = BANDIT, .changed = true } }));
	CHECK(Changed(f, 1).empty());

	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK((Changed(f, 3) == std::vector<NpcChanged>{ { .key = BANDIT, .changed = true } }));

	Say(f, 1, false);
	Say(f, 1, false);
	REQUIRE(f.fake->Settle());
	CHECK((Changed(f, 2) == std::vector<NpcChanged>{ { .runner = 1, .key = BANDIT } }));
	Join(f, 4);
	REQUIRE(f.fake->Settle());
	CHECK(Changed(f, 4).empty());
}

TEST("change server: the NPC is back in every world as its runner leaves, lets go of it, or loses it")
{
	for (const int how : { 0, 1, 2 }) {
		Fixture f;
		Join(f, 1);
		Join(f, 2);
		Claim(f, 1, Why::kChange);
		Say(f, 1, true);
		REQUIRE(f.fake->Settle());
		REQUIRE(Changed(f, 2).size() == 1u);
		if (how == 0) {
			f.fake->Drop(1);
		} else {
			Claim(f, how == 1 ? 1 : 2, how == 1 ? Why::kRelease : Why::kChange);
		}
		REQUIRE(f.fake->Settle());
		CHECK((Changed(f, 2) == std::vector<NpcChanged>{ { .key = BANDIT } }));
		Join(f, 3);
		REQUIRE(f.fake->Settle());
		CHECK(Changed(f, 3).empty());
	}
}

TEST("bot flags: --do takes an NPC changed, and a claim for it")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	CHECK(BotScript::FromFlag("--do", "1:claim:1A66B:change;2:changed:1A66B:on;3:changed:1A66B:off", a) == R::kAdded);
	REQUIRE(a.size() == 3);
	CHECK(a[0].flags == static_cast<std::uint8_t>(Why::kChange));
	CHECK(a[1].verb == BotScript::Verb::kChanged);
	CHECK((a[1].ref == 0x1A66B && a[1].on && !a[2].on));
	CHECK(BotScript::FromFlag("--do", "1:changed:1A66B", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:changed:0:on", a) == R::kBad);
}
