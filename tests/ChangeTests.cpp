#include "Test.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "../bot/Script.h"
#include "SourceTree.h"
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
	CHECK(TakesNpc(EffectRules::kValueModifier, 1.0f, true, false, false));  // the Wabbajack
	CHECK(TakesNpc(EffectRules::kValueModifier, 0.0f, true, false, false));
	CHECK(TakesNpc(EffectRules::kScript, 40.0f, true, false, false));
	CHECK(!TakesNpc(EffectRules::kValueModifier, 50.0f, true, false, false));  // Fire Breath, whose script calls a wyrm up
	CHECK(!TakesNpc(EffectRules::kValueModifier, 1.0f, false, false, false));
	CHECK(!TakesNpc(EffectRules::kScript, 0.0f, false, false, false));  // Dragonrend: its runner's, as before
	CHECK(!TakesNpc(EffectRules::kScript, 0.0f, true, true, false));    // another game's spawn can't change hands
	CHECK(!TakesNpc(EffectRules::kScript, 0.0f, true, false, true));  // in a scene under way
	CHECK(EffectRules::RouteName(EffectRules::Route::kTake) == "take");
}

namespace
{
	using PexRead::Instruction;

	// An effect's script with that OnEffectStart, in the shape of the game's own.
	PexRead::Script Begins(std::vector<Instruction> a_code, std::string a_name = "OnEffectStart")
	{
		return { .name = "Effect", .functions = { { .name = std::move(a_name), .params = { { "akTarget", "Actor" }, { "akCaster", "Actor" } }, .code = std::move(a_code) } } };
	}
	Instruction Teammate(std::string a_on, std::int8_t a_is) { return { .op = PexRead::kCallMethod, .args = { "SetPlayerTeammate", std::move(a_on), "::NoneVar", "", "" }, .truths = { -1, -1, -1, a_is, 0 } }; }
}

TEST("change rules: a script that makes its target the player's ally as it begins, whatever else is so, wins them over")
{
	using ChangeRules::WinsOver;
	CHECK(WinsOver(Begins({ Teammate("akTarget", 1), { .op = PexRead::kCallMethod, .args = { "StopCombat", "akTarget", "::NoneVar" } } })));  // Bend Will
	CHECK(WinsOver(Begins({ { .op = PexRead::kAssign, .args = { "selfRef", "akTarget" } }, Teammate("SELFREF", 1) })));                         // the spider's scroll
	CHECK(!WinsOver(Begins({ Teammate("akCaster", 1) })));
	CHECK(!WinsOver(Begins({ Teammate("akTarget", 0) })));
	CHECK(!WinsOver(Begins({ Teammate("akTarget", 1) }, "OnEffectFinish")));
	CHECK(!WinsOver(Begins({ { .op = PexRead::kJumpUnless, .args = { "::bMakePlayerTeammate_var", "" } }, Teammate("akTarget", 1) })));  // Animal Allegiance: a property says
	CHECK(!WinsOver(Begins({ { .op = PexRead::kAssign, .args = { "one", "akTarget" } }, { .op = PexRead::kAssign, .args = { "one", "akCaster" } }, Teammate("one", 1) })));
	CHECK(!WinsOver(Begins({})));
}

TEST("change rules: a person is won over once ours to run, never as a friend's copy, and no longer than they are ours")
{
	using EffectRules::Win;
	using EffectRules::WinOver;
	CHECK(WinOver(false, true, true, true, true) == Win::kHere);
	CHECK(WinOver(false, false, false, false, false) == Win::kHere);
	CHECK(WinOver(true, true, true, true, true) == Win::kTake);
	CHECK(WinOver(true, false, true, true, true) == Win::kNowhere);
	CHECK(WinOver(true, true, false, true, true) == Win::kNowhere);
	CHECK(WinOver(true, true, true, false, true) == Win::kNowhere);
	CHECK(WinOver(true, true, true, true, false) == Win::kNowhere);
	CHECK(ChangeRules::EndsWon(3, 2));
	CHECK(!ChangeRules::EndsWon(2, 2));
	CHECK(!ChangeRules::EndsWon(0, 2));  // nobody's: it runs out by itself, as alone
	const auto effects = SourceTree::WithoutComments(SourceTree::Read("src/game/Effects.cpp"));
	const auto wins = effects.find("const bool wins = Changes::WinsOver(base);");
	REQUIRE(wins != std::string::npos);
	CHECK(effects.find("route = EffectRules::Route::kTake;", wins) < effects.find("const bool madeHere", wins));
	const auto changes = SourceTree::WithoutComments(SourceTree::Read("src/game/Changes.cpp"));
	CHECK(changes.contains("ChangeRules::EndsWon(NpcSync::RunnerOf({ actor->GetFormID(), 0 }), ourId)"));
	CHECK(changes.contains("won->Dispel(true);"));
	CHECK(changes.contains("EndWon(now);"));
	CHECK(changes.contains("active = true;\n\t\tReadWins();"));
}

TEST("change rules: a friend's follower is not won over, nor somebody in a scene or one a friend's game made")
{
	using EffectRules::WonFree;
	CHECK(WonFree(false, false, false));
	CHECK(!WonFree(true, false, false));  // the mark that keeps the effect off a follower is in the friend's game alone
	CHECK(!WonFree(false, true, false));
	CHECK(!WonFree(false, false, true));
	const auto effects = SourceTree::WithoutComments(SourceTree::Read("src/game/Effects.cpp"));
	CHECK(effects.contains("WonFree(false, FormIds::IsRuntime(a_target->GetFormID()), a_target->GetCurrentScene() != nullptr)"));
	const auto frame = effects.find("void Frame(");
	const auto asks = effects.find("!EffectRules::WonFree(Followers::IsFriends(key->id), key->IsSpawn(), actor->GetCurrentScene() != nullptr)", frame);
	const auto claims = effects.find("Protocol::ClaimWhy::kChange", frame);
	REQUIRE(frame != std::string::npos && asks != std::string::npos && claims != std::string::npos);
	CHECK(asks < claims);  // before the server is asked for them
}

TEST("change rules: a script's property names a creature by its type, whatever its capitals")
{
	CHECK(ChangeRules::NamesCreature("ActorBase"));
	CHECK(ChangeRules::NamesCreature("actorbase"));
	CHECK(ChangeRules::NamesCreature("LeveledActor"));
	for (const auto other : { "", "Race", "Actor", "ObjectReference", "ActorBas", "ActorBases", "Spell", "Explosion" }) {
		CHECK(!ChangeRules::NamesCreature(other));
	}
}

TEST("change rules: an NPC is unseen while the word holds and it is loaded; not one our own game has out of the world, nor our player's mount")
{
	using ChangeRules::Unseen;
	CHECK(Unseen(true, true, true, false, false));
	CHECK(!Unseen(false, true, true, false, false));
	CHECK(!Unseen(true, false, true, false, false));
	CHECK(!Unseen(true, true, false, false, false));  // its cell may be let go of any moment: nothing of ours goes with it
	CHECK(!Unseen(true, true, true, true, false));
	CHECK(!Unseen(true, true, true, false, true));
}

TEST("change rules: one taken out of the world is held at once, told when a creature remembers it, and held till it is drawn again")
{
	using ChangeRules::Taken;
	using Do = Taken::Do;
	Taken one{ 100s };
	CHECK(one.Look({ .disabled = true }, 100s) == Do::kNothing);  // held, and its creature not placed yet
	CHECK(!one.Said());
	CHECK(one.Look({ .disabled = true }, 101s) == Do::kNothing);
	CHECK(one.Look({ .disabled = true, .remembered = true }, 102s) == Do::kSay);
	CHECK(one.Said());
	CHECK(one.Look({ .disabled = true }, 200s) == Do::kNothing);  // for as long as it lasts, and said once
	CHECK(one.Look({ .drawn = false }, 201s) == Do::kEnd);
	CHECK(!one.Said());
	CHECK(one.Look({ .drawn = false }, 202s) == Do::kNothing);  // its 3D is on its way: not let go of
	CHECK(one.Look({ .drawn = true }, 203s) == Do::kLeave);

	Taken quest{ 0s };  // a quest's own disable: nobody remembers it
	CHECK(quest.Look({ .disabled = true }, Taken::REMEMBERED_BY) == Do::kNothing);
	CHECK(quest.Look({ .disabled = true }, Taken::REMEMBERED_BY + 1s) == Do::kLeave);
	Taken back{ 0s };  // there again before anybody remembered it
	CHECK(back.Look({ .drawn = true }, 1s) == Do::kLeave);
	Taken body{ 0s };
	CHECK(body.Look({ .disabled = true, .dead = true, .remembered = true }, 1s) == Do::kLeave);
	Taken lost{ 0s };
	CHECK(lost.Look({ .disabled = true, .remembered = true }, 1s) == Do::kSay);
	CHECK(lost.Look({ .ours = false, .disabled = true }, 2s) == Do::kLost);
	Taken never{ 0s };  // it comes back somewhere it is not drawn
	CHECK(never.Look({ .disabled = true, .remembered = true }, 1s) == Do::kSay);
	CHECK(never.Look({}, 2s) == Do::kEnd);
	CHECK(never.Look({}, 2s + Taken::DRAWN_BY + 1s) == Do::kLeave);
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

TEST("change book: an NPC in a kill move is not taken for an effect till the move is over")
{
	NpcBook::Book book;
	const auto    t = NpcBook::Clock::time_point{} + 1000s;
	using Outcome = NpcBook::Outcome;
	REQUIRE(book.Claim(2, { BANDIT, Why::kFight }, t) == Outcome::kGranted);
	book.Paired(BANDIT, t + 20s);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 21s) == Outcome::kRefused);
	CHECK(book.Owner(BANDIT) == 2u);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 20s + NpcBook::PAIR_KEEPS) == Outcome::kGranted);
}

TEST("change book: a guard in a scene of its runner's is not taken for an effect while the scene lasts")
{
	NpcBook::Book book;
	const auto    t = NpcBook::Clock::time_point{} + 1000s;
	using Outcome = NpcBook::Outcome;
	REQUIRE(book.Claim(2, { BANDIT, Why::kScene }, t) == Outcome::kGranted);
	CHECK(book.Claim(2, { BANDIT, Why::kScene }, t + 10s) == Outcome::kKept);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 11s) == Outcome::kRefused);
	CHECK(book.Owner(BANDIT) == 2u);
	CHECK(book.Claim(1, { BANDIT, Why::kChange }, t + 10s + NpcBook::TAKEOVER_COOLDOWN) == Outcome::kGranted);  // the scene is over
	CHECK(book.Owner(BANDIT) == 1u);
}

TEST("change messages: number, round trip, what is refused, and another load order's")
{
	static_assert(static_cast<std::uint8_t>(MT::kNpcChanged) == 225);
	static_assert(static_cast<std::uint8_t>(Why::kChange) == 7);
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

TEST("change server: the NPC is back in every world as its runner leaves or lets go of it")
{
	for (const int how : { 0, 1 }) {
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
			Claim(f, 1, Why::kRelease);
		}
		REQUIRE(f.fake->Settle());
		CHECK((Changed(f, 2) == std::vector<NpcChanged>{ { .key = BANDIT } }));
		Join(f, 3);
		REQUIRE(f.fake->Settle());
		CHECK(Changed(f, 3).empty());
	}
}

TEST("change server: one that is something else stays its runner's whoever asks, is not struck, and is anyone's again after")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Claim(f, 1, Why::kChange);
	Say(f, 1, true);
	Quiet(f, { 1, 2 });
	const auto owner = [&](PeerId a_peer) {
		std::optional<std::uint32_t> out;
		for (const auto& sent : f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcOwners) {
				const auto msg = Protocol::DecodeNpcOwners(sent.data);
				REQUIRE(msg);
				for (const auto& one : msg->owners) {
					if (one.key == BANDIT) {
						out = one.owner;
					}
				}
			}
		}
		return out;
	};
	for (const auto why : { Why::kChange, Why::kFollower, Why::kFight }) {
		Claim(f, 2, why);
		REQUIRE(f.fake->Settle());
		CHECK(owner(2) == 1u);
	}
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHits{ .hits = { { .key = BANDIT, .seq = 1, .points = 5.0f } } }));
	REQUIRE(f.fake->Settle());
	for (const auto& sent : f.fake->TakeSent(1)) {
		CHECK(Protocol::PeekType(sent.data) != MT::kNpcHits);
	}
	Say(f, 1, false);
	Claim(f, 2, Why::kChange);
	REQUIRE(f.fake->Settle());
	CHECK(owner(2) == 2u);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHits{ .hits = { { .key = BANDIT, .seq = 1, .points = 5.0f } } }));
	REQUIRE(f.fake->Settle());
	bool struck = false;
	for (const auto& sent : f.fake->TakeSent(2)) {
		struck = struck || Protocol::PeekType(sent.data) == MT::kNpcHits;
	}
	CHECK(struck);
}

TEST("change server: claims for changes past their budget are refused, and a run-time number with no game named is nobody's")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Protocol::NpcClaims have, change;
	for (std::uint32_t i = 0; i < 12; ++i) {
		have.claims.push_back({ { 0x00020000 + i, 0 }, Why::kHave });
		change.claims.push_back({ { 0x00020000 + i, 0 }, Why::kChange });
	}
	have.claims.push_back({ { 0xFF000801, 0 }, Why::kHave });
	f.fake->Deliver(1, Protocol::Encode(have));
	REQUIRE(f.fake->Settle());
	const auto owned = [&](PeerId a_peer, std::uint32_t a_owner) {
		std::size_t out = 0;
		for (const auto& sent : f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcOwners) {
				const auto msg = Protocol::DecodeNpcOwners(sent.data);
				REQUIRE(msg);
				for (const auto& one : msg->owners) {
					CHECK(one.key.id != 0xFF000801);
					out += one.owner == a_owner ? 1 : 0;
				}
			}
		}
		return out;
	};
	CHECK(owned(1, 1) == 12u);
	(void)f.fake->Take(2);
	f.fake->Deliver(2, Protocol::Encode(change));
	REQUIRE(f.fake->Settle());
	const auto taken = owned(2, 2);
	CHECK(taken >= 6u);
	CHECK(taken < 10u);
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
