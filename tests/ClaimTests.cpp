// Who may use a container a player claims: our player's claims and their place in the save (src/game/ClaimRules.h), and the server's book
// of them beside the houses (common/HouseBook.h). What goes over the wire and who hears it: ServerLootTests.cpp.

#include "Test.h"
#include "game/ClaimRules.h"
#include "game/HouseNews.h"
#include "game/HouseRules.h"

#include "HouseBook.h"

#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace
{
	using ClaimRules::Can;
	using ClaimRules::MayClaim;
	using ClaimRules::Rule;
	using ClaimRules::Space;
	using Why = Protocol::HouseRights::Why;
	using Houses::Place;

	constexpr std::uint32_t BARREL = 0x0001A332, CHEST = 0x000F3922, MODDED = 0x01000D62, BREEZEHOME = 0x0001F86F;
	constexpr std::uint32_t ADA = 1, BEN = 2, CLEO = 3;

	const std::set<std::uint32_t> NONE_OURS;
	const std::set<std::uint32_t> OURS{ BREEZEHOME };

	// A load order of two plugins, the second there or not.
	std::pair<std::string, std::uint32_t> NameOf(std::uint32_t a_form) { return { (a_form >> 24) == 0 ? "Skyrim.esm" : "Mod.esp", a_form & 0x00FFFFFF }; }
	auto FormIn(bool a_modded)
	{
		return [=](const std::string& a_plugin, std::uint32_t a_number) -> std::uint32_t { return a_plugin == "Skyrim.esm" ? a_number : a_modded ? 0x01000000 | a_number : 0; };
	}

	Houses::Book::Owner Claims(std::string a_name, Rule a_rule, bool a_fresh, std::uint32_t a_house = 0, std::uint32_t a_chest = BARREL)
	{
		Houses::Book::Owner out;
		out.name = std::move(a_name);
		out.claims[a_chest] = { .house = a_house, .rule = a_rule, .fresh = a_fresh };
		return out;
	}
}

TEST("claims: whose rule is asked at a container is its own first, then its house's, then nobody's")
{
	CHECK(Space({ .chest = BARREL }) == 0u);
	CHECK(Space({ .chest = BARREL, .ours = true }) == BARREL);
	CHECK(Space({ .chest = BARREL, .claimed = true }) == BARREL);
	CHECK(Space({ .chest = CHEST, .house = BREEZEHOME }) == BREEZEHOME);
	CHECK(Space({ .chest = CHEST, .house = BREEZEHOME, .claimed = true }) == CHEST);
	CHECK(Space({ .chest = CHEST, .house = BREEZEHOME, .ours = true, .ourHouse = true }) == CHEST);
	CHECK(Space({ .chest = CHEST, .house = BREEZEHOME, .ourHouse = true, .claimed = true }) == BREEZEHOME);  // our own house: another's claim shuts us out of nothing
	CHECK(Space({ .chest = 0, .house = BREEZEHOME, .claimed = true }) == 0u);                                 // made as the game ran
}

TEST("claims: a container is claimed by whoever may use it, not another's, a quest's or a merchant's")
{
	CHECK(MayClaim({ .there = true, .shared = true }) == Can::kYes);
	CHECK(MayClaim({ .shared = true }) == Can::kNone);
	CHECK(MayClaim({ .there = true }) == Can::kNone);
	CHECK(MayClaim({ .there = true, .shared = true, .closed = true }) == Can::kTheirs);
	CHECK(MayClaim({ .there = true, .shared = true, .others = true }) == Can::kTheirs);
	CHECK(MayClaim({ .there = true, .shared = true, .held = true }) == Can::kQuest);
	CHECK(MayClaim({ .there = true, .shared = true, .full = true }) == Can::kFull);
	CHECK(MayClaim({ .there = true, .shared = true, .ours = true, .held = true, .full = true }) == Can::kYes);    // to give it up
	CHECK(MayClaim({ .there = true, .shared = true, .ours = true, .others = true }) == Can::kBoth);  // given up, it would be the other's alone
}

TEST("claims: everyone is no claim outside our player's house, and a rule of its own inside it")
{
	ClaimRules::Book book;
	CHECK(book.Set(BARREL, 0, false, Rule::kOwner, true));
	CHECK(book.Has(BARREL, NONE_OURS));
	CHECK((book.Said(NONE_OURS) == std::vector<Protocol::ChestClaim>{ { BARREL, 0, Rule::kOwner, true } }));
	CHECK(book.Set(BARREL, 0, false, Rule::kChosen, true));
	CHECK(book.Chosen());
	CHECK(book.Set(BARREL, 0, false, Rule::kEveryone, true));
	CHECK(book.Size() == 0u);

	CHECK(book.Set(CHEST, BREEZEHOME, true, Rule::kEveryone, false));
	CHECK(book.Has(CHEST, OURS));
	CHECK(book.Said(OURS).size() == 1u);
	CHECK(!book.Has(CHEST, NONE_OURS));  // an older save: the house isn't theirs there, and the chest is as it was for all
	CHECK(book.Said(NONE_OURS).empty());
	CHECK(book.Set(CHEST, BREEZEHOME, true, Rule::kSession, false));  // as the house again
	CHECK(book.Size() == 0u);
	CHECK(!book.Set(0, 0, false, Rule::kOwner, false));
}

TEST("claims: a player claims 128 at most, and changes one of them even then")
{
	ClaimRules::Book book;
	for (std::uint32_t i = 1; i <= ClaimRules::Book::MOST; ++i) {
		CHECK(book.Set(i, 0, false, Rule::kOwner, false));
	}
	CHECK(!book.Set(BARREL, 0, false, Rule::kOwner, false));
	CHECK(!book.RuleOf(BARREL));
	CHECK(book.Set(5, 0, false, Rule::kChosen, false));
	CHECK(book.Set(5, 0, false, Rule::kEveryone, false));
	CHECK(book.Set(BARREL, 0, false, Rule::kOwner, false));
}

TEST("claims: one the server refuses is gone if it was made just now, and stays if a save brought it")
{
	ClaimRules::Book book;
	(void)book.Set(BARREL, 0, false, Rule::kOwner, true);
	(void)book.Set(CHEST, 0, false, Rule::kOwner, false);
	Protocol::HouseRights rights;
	rights.refused = { { BARREL, Why::kTaken, "Ada" }, { CHEST, Why::kFull, "" } };
	book.Heard(rights);
	CHECK(!book.RuleOf(BARREL));
	CHECK(book.RuleOf(CHEST) == Rule::kOwner);

	(void)book.Set(BARREL, 0, false, Rule::kOwner, true);
	rights = {};
	rights.claimed = { { BARREL, false, true, "" } };
	book.Heard(rights);  // taken
	CHECK((book.Said(NONE_OURS).front() == Protocol::ChestClaim{ BARREL, 0, Rule::kOwner, false }));
	(void)book.Set(BARREL, 0, false, Rule::kChosen, true);
	CHECK(!book.Said(NONE_OURS).front().fresh);  // another rule of a claim that stands
	(void)book.Set(MODDED, 0, false, Rule::kOwner, true);
	book.Over();
	rights = {};
	rights.refused = { { MODDED, Why::kTaken, "Ada" } };
	book.Heard(rights);
	CHECK(book.RuleOf(MODDED) == Rule::kOwner);  // of the session before: theirs by now
}

TEST("claims: the save names them by plugin, keeps those of one that is gone, and takes what is whole of a broken record")
{
	ClaimRules::Book book;
	(void)book.Set(BARREL, 0, false, Rule::kOwner, true);
	(void)book.Set(CHEST, BREEZEHOME, true, Rule::kEveryone, false);
	(void)book.Set(MODDED, 0, false, Rule::kChosen, false);
	const auto bytes = book.Bytes(NameOf);
	CHECK(bytes.size() <= ClaimRules::Book::MAX_BYTES);

	ClaimRules::Book read;
	REQUIRE(read.Load(ClaimRules::Book::VERSION, bytes, FormIn(true)));
	CHECK(read.Size() == 3u);
	CHECK(read.Gone() == 0u);
	CHECK((read.All().at(CHEST) == ClaimRules::Claim{ BREEZEHOME, Rule::kEveryone, false }));
	CHECK((read.All().at(BARREL) == ClaimRules::Claim{ 0, Rule::kOwner, false }));  // a save's is not one of just now

	ClaimRules::Book without;
	REQUIRE(without.Load(ClaimRules::Book::VERSION, bytes, FormIn(false)));
	CHECK(without.Size() == 2u);
	CHECK(without.Gone() == 1u);
	CHECK(without.Said(OURS).size() == 2u);
	ClaimRules::Book again;
	REQUIRE(again.Load(ClaimRules::Book::VERSION, without.Bytes(NameOf), FormIn(true)));
	CHECK(again.RuleOf(MODDED) == Rule::kChosen);

	for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
		CHECK(!read.Load(ClaimRules::Book::VERSION, std::span{ bytes }.first(cut), FormIn(true)));
		CHECK(read.Size() < 3u);
	}
	CHECK(!read.Load(ClaimRules::Book::VERSION, std::span{ bytes }.first(bytes.size() - 1), FormIn(true)));
	CHECK(read.Size() == 2u);
	CHECK(!read.Load(ClaimRules::Book::VERSION + 1, bytes, FormIn(true)));
	CHECK(read.Size() == 0u);
}

TEST("claims: the menu goes round the rules both ways, with the house's own only in our player's house")
{
	using ClaimRules::Next;
	CHECK(Next(Rule::kEveryone, false, false) == Rule::kChosen);
	CHECK(Next(Rule::kOwner, false, false) == Rule::kEveryone);
	CHECK(Next(Rule::kEveryone, false, true) == Rule::kOwner);
	CHECK(Next(Rule::kOwner, true, false) == Rule::kSession);
	CHECK(Next(Rule::kSession, true, true) == Rule::kOwner);
	CHECK(Next(Rule::kSession, true, false) == Rule::kEveryone);
	for (const bool back : { false, true }) {  // another decides there too: never "everyone", which gives it up
		CHECK(Next(Rule::kOwner, false, back, true) == Rule::kChosen);
		CHECK(Next(Rule::kChosen, false, back, true) == Rule::kOwner);
	}
}

TEST("claims: what our player puts into a container somebody may claim is remembered, while there is room for the houses'")
{
	using HouseRules::Placed;
	CHECK(Placed({ .container = true }));
	CHECK(!Placed({}));
	CHECK(!Placed({ .container = true, .runtime = true }));
	CHECK(!Placed({ .container = true, .keepsOwn = true }));
	CHECK(Placed({ .container = true, .house = true, .keepsOwn = true }));
	constexpr HouseRules::Kind IRON{ 0x1397E, 0 };
	HouseRules::PutBook        book;
	for (std::uint32_t chest = 1; chest < HouseRules::MAX_PUTS_OUTSIDE; ++chest) {
		REQUIRE(book.Put(chest, { IRON, 1 }));
	}
	constexpr auto LAST = static_cast<std::uint32_t>(HouseRules::MAX_PUTS_OUTSIDE);
	CHECK(book.Fits(LAST, IRON, false));
	REQUIRE(book.Put(LAST, { IRON, 1 }));
	CHECK(!book.Fits(LAST + 1, IRON, false));
	CHECK(book.Fits(LAST + 1, IRON, true));
	CHECK(book.Fits(LAST, IRON, false));  // one more of a kind it has there
	CHECK(!book.Fits(LAST, { 0xF, 0 }, false));
}

TEST("claims: an unanswered put there was no room for is not in doubt, so its answer takes nothing of another off the book")
{
	const HouseRules::Stack iron{ { 0x1397E, 0 }, 1 };
	HouseRules::PutBook     book;
	HouseRules::Doubts      doubts;
	REQUIRE(book.Put(1, iron));
	CHECK(!doubts.Add(7, 1, iron, [] { return false; }));
	CHECK(!doubts.Answered(7, true, book));
	CHECK(book.Count(1, iron.kind) == 1);
	CHECK(doubts.Add(8, 1, iron, [&] { return book.Put(1, iron); }));
	CHECK(!doubts.Add(8, 1, iron, [&] { return book.Put(1, iron); }));  // known: not remembered twice
	CHECK(book.Count(1, iron.kind) == 2);
}

TEST("claims: a friend's emptied marker leaves what only our player has there, plain or stolen, and takes the rest")
{
	using HouseRules::ByOwner;
	using HouseRules::ForEmptied;
	constexpr std::uint32_t INNKEEPER = 0x13BA0;
	const ByOwner           there{ { 0, 5 }, { INNKEEPER, 3 } };
	CHECK(ForEmptied(there, {}, {}, 0) == 8);
	const ByOwner own{ { 0, 2 }, { INNKEEPER, 1 } };
	CHECK(ForEmptied(there, own, own, 0) == 5);
	CHECK(ForEmptied(there, {}, own, 0) == 5);  // in doubt: ours until the session's word comes
	CHECK(ForEmptied(there, {}, own, 3) == 5);  // the same three, as the ledger has them out
	CHECK(ForEmptied(there, own, own, 2) == 3);
	CHECK(ForEmptied(there, { { 0, 9 } }, { { 0, 9 } }, 0) == 3);  // more in the book than lies there: none of the other kind
}

TEST("claims: our game knows a claimed container for closed, and has told the server of ours only once it said the same")
{
	Houses::Known         known;
	Protocol::HouseRights rights{ .session = Rule::kEveryone, .rule = Rule::kSession };
	rights.claimed = { { BARREL, true, false, "Ada" }, { CHEST, false, true, "" } };
	known.Heard(rights);
	CHECK(known.ClosedBy(BARREL) == std::optional<std::string>{ "Ada" });
	CHECK(!known.ClosedBy(CHEST));
	CHECK(known.Claimed(BARREL) != nullptr);
	CHECK(known.Claimed(CHEST) == nullptr);  // ours alone
	CHECK(known.LetsIn(BEN));
	CHECK(!known.LetsIn(BEN, Rule::kOwner));  // at one with a rule of its own

	const std::vector<Protocol::ChestClaim> ours{ { CHEST, 0, Rule::kOwner, false } };
	REQUIRE(known.News(Rule::kSession, {}));
	CHECK(known.Told({}));
	CHECK(!known.Told({}, ours));  // a save with that claim was loaded: no moves are asked for before the server knows
	const auto news = known.News(Rule::kSession, {}, {}, ours);
	REQUIRE(news);
	CHECK(news->claims == ours);
	CHECK(known.Told({}, ours));
	CHECK(!known.News(Rule::kSession, {}, {}, ours));
}

TEST("claim rights: first come, and who comes later hears whose it is")
{
	Houses::Book           book;
	const auto             now = Houses::Book::Clock::now();
	Houses::Book::Refusals refused;
	CHECK(book.May(BEN, Place{ 0, BARREL }));
	CHECK(book.Say(ADA, Claims("Ada", Rule::kOwner, true), now, &refused));
	CHECK(refused.empty());
	CHECK(!book.May(BEN, Place{ 0, BARREL }));
	CHECK(!book.May(BEN, Place{ BREEZEHOME, BARREL }));  // whatever house a game names
	CHECK(book.May(BEN, Place{ 0, CHEST }));
	CHECK(book.May(ADA, Place{ 0, BARREL }));
	CHECK(!book.Say(BEN, Claims("Ben", Rule::kOwner, true), now, &refused));
	CHECK((refused == Houses::Book::Refusals{ { BARREL, Why::kTaken, "Ada" } }));
	CHECK(!book.May(BEN, Place{ 0, BARREL }));

	auto chosen = Claims("Ada", Rule::kChosen, false);
	chosen.chosen = { CLEO };
	book.Say(ADA, chosen, now);
	CHECK(book.May(CLEO, Place{ 0, BARREL }));
	CHECK(!book.May(BEN, Place{ 0, BARREL }));
	book.Say(ADA, {}, now);
	CHECK(book.May(BEN, Place{ 0, BARREL }));
}

TEST("claim rights: two who claimed one container in different sessions both own it, each of their own copy")
{
	Houses::Book           book;
	const auto             now = Houses::Book::Clock::now();
	Houses::Book::Refusals refused;
	book.Say(ADA, Claims("Ada", Rule::kOwner, false), now, &refused);
	auto ben = Claims("Ben", Rule::kChosen, false);
	ben.chosen = { CLEO };
	book.Say(BEN, ben, now, &refused);
	CHECK(refused.empty());
	const auto  later = now + 60s;
	const Place barrel{ 0, BARREL };
	CHECK(book.May(ADA, barrel));
	CHECK(book.May(BEN, barrel));
	CHECK(book.May(CLEO, barrel));
	CHECK((book.NotFor(BEN, barrel, later) == std::vector<std::uint32_t>{ ADA }));
	CHECK((book.NotFor(CLEO, barrel, later) == std::vector<std::uint32_t>{ ADA }));
	const auto cleos = book.Claimed(CLEO);
	REQUIRE(cleos.size() == 1);
	CHECK(!cleos[0].closed);
	CHECK(!cleos[0].ours);
	const auto adas = book.Claimed(ADA);
	REQUIRE(adas.size() == 1);
	CHECK((adas[0] == Protocol::HouseRights::Claimed{ BARREL, false, true, "Ben" }));
}

TEST("claim rights: a move made just before the claim is in its owner's copy too, and one of after is not")
{
	const auto  now = Houses::Book::Clock::now();
	const Place barrel{ 0, BARREL };
	for (const bool fresh : { true, false }) {
		Houses::Book book;
		book.Say(ADA, Claims("Ada", Rule::kOwner, fresh), now);
		CHECK(book.Takes(BEN, barrel, now + 9s));
		CHECK(book.NotFor(BEN, barrel, now + 9s).empty() == fresh);  // one a save brought was hers in her world all along
		CHECK(!book.Takes(BEN, barrel, now + 10s));
		CHECK((book.NotFor(BEN, barrel, now + 10s) == std::vector<std::uint32_t>{ ADA }));
	}
}

TEST("claim rights: in their own house a container's rule goes before the house's, and nobody else claims there")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	auto         ada = Claims("Ada", Rule::kOwner, true, BREEZEHOME, CHEST);
	ada.houses = { BREEZEHOME };
	ada.rule = Rule::kEveryone;
	book.Say(ADA, ada, now);
	CHECK(book.May(BEN, BREEZEHOME));
	CHECK(book.May(BEN, Place{ BREEZEHOME, BARREL }));
	CHECK(!book.May(BEN, Place{ BREEZEHOME, CHEST }));
	CHECK(!book.May(BEN, Place{ 0, CHEST }));
	CHECK(!book.LetsIn(ADA, BEN, Place{ 0, CHEST }));
	ada.rule = Rule::kOwner;
	ada.claims[CHEST].rule = Rule::kEveryone;
	book.Say(ADA, ada, now);
	CHECK(!book.May(BEN, BREEZEHOME));
	CHECK(book.May(BEN, Place{ BREEZEHOME, CHEST }));

	Houses::Book::Refusals refused;
	book.Say(BEN, Claims("Ben", Rule::kOwner, true, BREEZEHOME, BARREL), now, &refused);
	CHECK((refused == Houses::Book::Refusals{ { BARREL, Why::kHouse, "Ada" } }));
	// A claim of another session's, from before she had the house: her own rule is hers all the same.
	refused.clear();
	book.Say(BEN, Claims("Ben", Rule::kOwner, false, BREEZEHOME, BARREL), now, &refused);
	CHECK(refused.empty());
	CHECK(book.May(ADA, Place{ BREEZEHOME, BARREL }));
	CHECK(book.May(BEN, Place{ BREEZEHOME, BARREL }));
	CHECK(!book.May(CLEO, Place{ BREEZEHOME, BARREL }));
}

TEST("claim rights: a player's 129th and a session's 1025th are refused, and what stood stays")
{
	Houses::Book           book;
	const auto             now = Houses::Book::Clock::now();
	Houses::Book::Refusals refused;
	const auto             many = [&](std::uint32_t a_from, std::uint32_t a_count) {
		Houses::Book::Owner out;
		out.name = "One";
		for (std::uint32_t i = 0; i < a_count; ++i) {
			out.claims[a_from + i] = { .fresh = true };
		}
		return out;
	};
	book.Say(ADA, many(0x1000, 129), now, &refused);
	CHECK((refused == Houses::Book::Refusals{ { 0x1000 + 128, Why::kFull, "" } }));
	CHECK(book.Of(ADA)->claims.size() == 128u);
	refused.clear();
	for (std::uint32_t player = 2; player <= 8; ++player) {
		book.Say(player, many(0x1000 * player, 128), now, &refused);
	}
	CHECK(refused.empty());
	CHECK(book.Claimed(ADA).size() == 1024u);
	book.Say(9, many(0x9000, 1), now, &refused);
	CHECK((refused == Houses::Book::Refusals{ { 0x9000, Why::kFull, "" } }));
	CHECK(book.Claimed(ADA).size() == 1024u);
}
