#include "Test.h"

#include "game/HealXpRules.h"

#include <chrono>
#include <optional>

// Which of our heals of a friend healed them (docs/DESIGN.md, "Healing a friend").

namespace
{
	using namespace std::chrono_literals;
	using namespace HealXpRules;

	constexpr std::uint32_t HEAL_OTHER = 0x00012FD2;
	constexpr std::uint32_t HEALING_HANDS = 0x0004D3F2;
	constexpr std::int32_t  HEALTH = EffectRules::AV_HEALTH;
	constexpr std::int32_t  STAMINA = 26;

	const auto T0 = Clock::time_point{} + 100s;
}

TEST("heal xp: only health given for good by our own spell is a heal")
{
	CHECK(IsHeal(true, EffectRules::kValueModifier, HEALTH, -1, false, false));
	CHECK(IsHeal(true, EffectRules::kValueAndParts, HEALTH, -1, false, false));
	CHECK(IsHeal(true, EffectRules::kDualValueModifier, STAMINA, HEALTH, false, false));
	CHECK(!IsHeal(true, EffectRules::kValueModifier, STAMINA, -1, false, false));  // Respite's stamina
	CHECK(!IsHeal(false, EffectRules::kValueModifier, HEALTH, -1, false, false));  // a staff, a scroll
	CHECK(!IsHeal(true, EffectRules::kValueModifier, HEALTH, -1, true, false));    // it harms
	CHECK(!IsHeal(true, EffectRules::kValueModifier, HEALTH, -1, false, true));    // Fortify Health: taken back at its end
	CHECK(!IsHeal(true, EffectRules::kRally, HEALTH, -1, false, false));           // Courage
}

TEST("heal xp: a hurt friend's rise after a heal is found once, with the heal and how far")
{
	Book book;
	book.Sent(2, HEAL_OTHER, 40, T0);
	CHECK(!book.Said(2, 40, T0 + 100ms));  // not there yet
	CHECK((book.Said(2, 70, T0 + 400ms) == Book::Healed{ HEAL_OTHER, 30 }));
	CHECK(!book.Said(2, 70, T0 + 500ms));
	CHECK(!book.Said(2, 90, T0 + 900ms));  // their own regeneration after it
	CHECK(book.Waiting().empty());
}

TEST("heal xp: healing a friend at full health, or one whose health is not known, is nothing")
{
	Book book;
	book.Sent(2, HEAL_OTHER, 100, T0);
	book.Sent(3, HEAL_OTHER, std::nullopt, T0);
	CHECK(book.Waiting().empty());
	CHECK(!book.Said(2, 100, T0 + 1s));
	CHECK(!book.Said(3, 100, T0 + 1s));
}

TEST("heal xp: a spell held on a friend is one heal for each rise, however often it is sent")
{
	Book book;
	for (int i = 0; i < 4; ++i) {
		book.Sent(2, HEALING_HANDS, 40, T0 + i * 250ms);
	}
	CHECK((book.Said(2, 45, T0 + 1s) == Book::Healed{ HEALING_HANDS, 5 }));
	CHECK(!book.Said(2, 45, T0 + 1100ms));
	book.Sent(2, HEALING_HANDS, 45, T0 + 1250ms);
	CHECK((book.Said(2, 50, T0 + 2s) == Book::Healed{ HEALING_HANDS, 5 }));
}

TEST("heal xp: each heal sent begins the wait again, so a slow rise under a held spell is found")
{
	Book book;
	book.Sent(2, HEALING_HANDS, 40, T0);
	CHECK(!book.Said(2, 40, T0 + 2s));
	book.Sent(2, HEALING_HANDS, 40, T0 + 2s);
	CHECK((book.Said(2, 45, T0 + 4s) == Book::Healed{ HEALING_HANDS, 5 }));
}

TEST("heal xp: a friend hurt on after the heal was sent rises from where they fell to")
{
	Book book;
	book.Sent(2, HEAL_OTHER, 60, T0);
	CHECK(!book.Said(2, 30, T0 + 200ms));
	CHECK((book.Said(2, 50, T0 + 600ms) == Book::Healed{ HEAL_OTHER, 20 }));
}

TEST("heal xp: a rise too late, or of another friend, is not the heal's")
{
	Book book;
	book.Sent(2, HEAL_OTHER, 40, T0);
	book.Sent(3, HEAL_OTHER, 40, T0);
	CHECK(!book.Said(4, 90, T0 + 1s));
	CHECK(!book.Said(2, 80, T0 + Book::WAIT));  // the wait is over
	CHECK(!book.Said(2, 90, T0 + Book::WAIT));
	CHECK(!book.Said(3, std::nullopt, T0 + 1s));  // they left
	CHECK(book.Waiting().empty());
	// A heal sent long after one that did nothing starts from the health of its own time.
	book.Sent(2, HEAL_OTHER, 20, T0);
	book.Sent(2, HEAL_OTHER, 80, T0 + 10s);
	CHECK(!book.Said(2, 80, T0 + 10s + 100ms));
	book.Clear();
	CHECK(book.Waiting().empty());
}

TEST("heal xp: the book keeps a bounded number of friends")
{
	Book book;
	for (std::uint32_t id = 1; id <= Book::MAX_FRIENDS + 10; ++id) {
		book.Sent(id, HEAL_OTHER, 40, T0);
	}
	CHECK(book.Waiting().size() == Book::MAX_FRIENDS);
}
