#include "Test.h"

#include "CatchUpXp.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/MarkerRules.h"
#include "game/SkillXpRules.h"

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

// Catch-up XP and shared combat skill XP (docs/DESIGN.md, "Catch-up XP"): the rule, its messages and the server's part.
// The amounts in the first tests are Skyrim's own: a skill's XP is mult * points + offset.

namespace
{
	using namespace CatchUpXp;
	using MT = Protocol::MessageType;
	using Levels = std::vector<std::uint16_t>;

	constexpr Use ONE_HANDED_USE{ 6.3f, 0.0f };
	constexpr Use LOCKPICKING_USE{ 45.0f, 10.0f };

	bool Near(float a_a, float a_b) { return std::fabs(a_a - a_b) <= 0.001f * (std::max)(1.0f, std::fabs(a_b)); }

	std::vector<Protocol::SkillShare> SharesOf(Fixture& a_f, PeerId a_peer)
	{
		std::vector<Protocol::SkillShare> out;
		for (const auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kSkillShare) {
				CHECK(sent.reliable);
				if (const auto msg = Protocol::DecodeSkillShare(sent.data)) {
					out.push_back(*msg);
				}
			}
		}
		return out;
	}
}

// ---- the rule ----

TEST("catch-up xp: each level behind the average earns the host's percent more")
{
	// 10 and 20: the average is 15, five levels above the first.
	const auto behind = Of(10, 10, Levels{ 10, 20 });
	CHECK(behind.average == 15);
	CHECK(behind.behind == 5);
	CHECK(Near(behind.ownGain, 1.5f));
	CHECK(behind.share == 1.0f);
	CHECK(Percent(behind) == 50);
	CHECK(Near(Of(20, 13, Levels{ 13, 17 }).ownGain, 1.4f));
}

TEST("catch-up xp: at most doubled, however far behind")
{
	CHECK(Near(Of(10, 1, Levels{ 1, 81 }).ownGain, 2.0f));
	CHECK(Near(Of(100, 1, Levels{ 1, 1000 }).ownGain, 2.0f));
	CHECK(Near(Of(255, 1, Levels{ 1, 65535 }).ownGain, 2.0f));
}

TEST("catch-up xp: a player ahead keeps all of their own and gets less of the others'")
{
	const auto ahead = Of(10, 20, Levels{ 10, 20 });
	CHECK(ahead.behind == -5);
	CHECK(ahead.ownGain == 1.0f);
	CHECK(Near(ahead.share, 0.5f));
	CHECK(Percent(ahead) == -50);
	CHECK(Of(10, 80, Levels{ 1, 80 }).share == 0.0f);
	CHECK(Of(10, 80, Levels{ 1, 80 }).ownGain == 1.0f);
}

TEST("catch-up xp: alone, level with the others, off, or with no level known nothing changes")
{
	const Factors none;
	CHECK(Of(10, 0, Levels{ 0, 30 }) == none);  // our own level not known
	CHECK(Of(10, 8, Levels{}) == none);
	for (const auto& factors : { Of(10, 8, Levels{ 8 }), Of(10, 8, Levels{ 8, 0, 0 }), Of(10, 8, Levels{ 8, 8 }), Of(0, 8, Levels{ 8, 30 }) }) {
		CHECK(factors.ownGain == 1.0f);
		CHECK(factors.share == 1.0f);
		CHECK(Percent(factors) == 0);
	}
	// The same player, once a friend above them is heard from: the checks above judge a rule that does something.
	CHECK(Of(10, 8, Levels{ 8, 30 }).ownGain > 1.0f);
}

TEST("catch-up xp: the average leaves out players not heard from and rounds to the nearest")
{
	CHECK(Average(Levels{ 10, 0, 20 }) == 15);
	CHECK(Average(Levels{ 10, 11 }) == 11);
	CHECK(Average(Levels{ 10, 10, 11 }) == 10);
	CHECK(!Average(Levels{ 0, 0 }));
	CHECK(!Average(Levels{}));
}

TEST("catch-up xp: a player still in the game's opening is left out of the average, and counts once they are through")
{
	Protocol::PlayerStatus helgen{ .flags = Protocol::kStatusOpening, .level = 1 };
	Protocol::PlayerStatus friendly{ .level = 20 };
	// Ours 10, a friend 20: five behind the average. One who has just begun a new game takes nothing of that.
	const auto beside = Of(10, 10, Levels{ 10, LevelOf(friendly), LevelOf(helgen) });
	CHECK(beside == Of(10, 10, Levels{ 10, 20 }));
	CHECK(beside.behind == 5);
	// With them alone nothing changes: we are not ahead of a group of one.
	CHECK(Of(10, 10, Levels{ 10, LevelOf(helgen) }).share == 1.0f);
	CHECK(Of(10, 10, Levels{ 10, LevelOf(helgen) }).behind == 0);
	// Other flags leave them in, and so does the end of the opening.
	helgen.flags = Protocol::kStatusTravelling | Protocol::kStatusInside;
	CHECK(LevelOf(helgen) == 1);
	CHECK(Of(10, 10, Levels{ 10, LevelOf(helgen) }).behind == -4);
	// It travels, and the end of it is worth a status by itself.
	Protocol::PlayerStatus in{ .flags = Protocol::kStatusOpening, .level = 1 };
	const auto             back = Protocol::DecodePlayerStatus(Protocol::Encode(in));
	REQUIRE(back);
	CHECK(LevelOf(*back) == 0);
	auto through = in;
	through.flags = 0;
	CHECK(MarkerRules::Worth(in, through, std::chrono::seconds{ 1 }));
	CHECK(!MarkerRules::Worth(in, in, std::chrono::seconds{ 1 }));
}

TEST("catch-up xp: a level no player has counts as the most there is, and hurts nobody")
{
	// A changed game says 65535: 32768 without the limit.
	CHECK(Average(Levels{ 20, 65535 }) == (20 + Protocol::MAX_LEVEL) / 2);
	for (const std::uint16_t wrong : { std::uint16_t{ 1 }, std::uint16_t{ 1001 }, std::uint16_t{ 65535 } }) {
		for (const std::uint16_t ours : { std::uint16_t{ 1 }, std::uint16_t{ 20 }, std::uint16_t{ 300 } }) {
			const auto factors = Of(10, ours, Levels{ ours, 20, wrong });
			CHECK(factors.ownGain >= 1.0f && factors.ownGain <= 2.0f);
			CHECK(factors.share >= 0.0f && factors.share <= 1.0f);
		}
	}
	// And the one who says it only loses by it: the most ahead there is.
	CHECK(Of(10, 65535, Levels{ 65535, 20 }).share == 0.0f);
	CHECK(Of(10, 65535, Levels{ 65535, 20 }).ownGain == 1.0f);
}

TEST("catch-up xp: a skill made legendary changes nothing in the rule: the player keeps their level")
{
	std::array<float, SKILLS> levels{};
	levels.fill(15.0f);
	levels[ONE_HANDED - FIRST_SKILL] = 100.0f;
	levels[BLOCK - FIRST_SKILL] = 60.0f;
	auto after = levels;
	after[ONE_HANDED - FIRST_SKILL] = 15.0f;  // legendary: One-Handed starts again at 15, the character stays level 40
	// Used last: the share still goes to it, where it is wanted most.
	CHECK(SkillForShare(ONE_HANDED, levels) == ONE_HANDED);
	CHECK(SkillForShare(ONE_HANDED, after) == ONE_HANDED);
	// None used yet: it is not their highest any more.
	CHECK(SkillForShare(0, levels) == ONE_HANDED);
	CHECK(SkillForShare(0, after) == BLOCK);
	// A use of the skill at 15 grows by the same as one at 100: the gain comes of the character's level alone, and the
	// message that says it (kPlayerStatus) has no skill in it.
	const auto gain = Of(10, 40, Levels{ 40, 50 }).ownGain;
	CHECK(Near(gain, 1.5f));
	CHECK(Near(Xp(Points(10.0f, gain, ONE_HANDED_USE), ONE_HANDED_USE), 94.5f));
}

// ---- a use of a skill ----

TEST("catch-up xp: the points handed to the game make exactly the gain, with a skill's fixed part too")
{
	CHECK(Near(Xp(Points(10.0f, 1.5f, ONE_HANDED_USE), ONE_HANDED_USE), 1.5f * 63.0f));
	// A lock: 45 * 3 + 10 = 145, doubled 290 (doubling the points alone would make it 280).
	CHECK(Near(Xp(Points(3.0f, 2.0f, LOCKPICKING_USE), LOCKPICKING_USE), 290.0f));
	CHECK(Near(Xp(Points(0.25f, 1.3f, LOCKPICKING_USE), LOCKPICKING_USE), 1.3f * 21.25f));
}

TEST("catch-up xp: never fewer points than the game's own, and what it takes no notice of is left alone")
{
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	CHECK(Points(10.0f, 1.0f, ONE_HANDED_USE) == 10.0f);
	CHECK(Points(10.0f, 0.5f, ONE_HANDED_USE) == 10.0f);
	CHECK(Points(10.0f, nan, ONE_HANDED_USE) == 10.0f);
	CHECK(Points(0.0f, 2.0f, LOCKPICKING_USE) == 0.0f);  // no use at all: not even the fixed part
	CHECK(Points(-3.0f, 2.0f, ONE_HANDED_USE) == -3.0f);
	CHECK(Points(10.0f, 2.0f, Use{ 0.0f, 5.0f }) == 10.0f);
	CHECK(Points(10.0f, 2.0f, Use{ inf, 0.0f }) == 10.0f);
	CHECK(Points(10.0f, 2.0f, Use{ 6.3f, -1000.0f }) == 10.0f);  // a mod's odd skill: not less than it was
	CHECK(Near(Points(10.0f, 50.0f, ONE_HANDED_USE), 20.0f));   // never more than twice
}

// ---- combat skill XP shared ----

TEST("shared xp: weapons, block, armor and Destruction always, the other schools only in a fight, crafts never")
{
	for (const auto skill : { ONE_HANDED, TWO_HANDED, ARCHERY, BLOCK, HEAVY_ARMOR, LIGHT_ARMOR, DESTRUCTION }) {
		CHECK(Shared(skill, false));
		CHECK(Shared(skill, true));
	}
	for (const auto skill : { ALTERATION, CONJURATION, ILLUSION, RESTORATION }) {
		CHECK(!Shared(skill, false));
		CHECK(Shared(skill, true));
	}
	// Smithing, Pickpocket, Lockpicking, Sneak, Alchemy, Speech, Enchanting; then no skills.
	for (const std::uint32_t skill : { 10u, 13u, 14u, 15u, 16u, 17u, 23u, 0u, 5u, 24u, 0xFFFFFFFFu }) {
		CHECK(!Shared(skill, true));
		CHECK(!CombatSkill(skill));
	}
}

TEST("shared xp: it goes to the combat skill used last, else to the highest one")
{
	std::array<float, SKILLS> levels{};
	levels.fill(15.0f);
	levels[10 - FIRST_SKILL] = 90.0f;  // Smithing: the highest, and no combat skill
	levels[DESTRUCTION - FIRST_SKILL] = 45.0f;
	levels[RESTORATION - FIRST_SKILL] = 44.0f;
	CHECK(SkillForShare(ARCHERY, levels) == ARCHERY);
	CHECK(SkillForShare(0, levels) == DESTRUCTION);
	CHECK(SkillForShare(10, levels) == DESTRUCTION);  // no combat skill was the last
	levels.fill(15.0f);
	CHECK(SkillForShare(0, levels) == ONE_HANDED);  // all the same: the first
	levels.fill(std::numeric_limits<float>::quiet_NaN());
	CHECK(SkillForShare(0, levels) == ONE_HANDED);
}

TEST("shared xp: the host's percent of what a friend earned, as XP of the skill it goes to")
{
	// 135 XP of Destruction at 50 percent: 67.5 XP of One-Handed, 10.7 points of it.
	const float points = SharedPoints(135.0f, 50, 1.0f, ONE_HANDED_USE);
	CHECK(Near(Xp(points, ONE_HANDED_USE), 67.5f));
	CHECK(Near(Xp(SharedPoints(135.0f, 50, 0.5f, ONE_HANDED_USE), ONE_HANDED_USE), 33.75f));  // ahead by five levels at 10
	CHECK(Near(Xp(SharedPoints(100.0f, 100, 1.0f, LOCKPICKING_USE), LOCKPICKING_USE), 100.0f));
}

TEST("shared xp: nothing at 0 percent or far ahead, and an amount no fight earns is cut")
{
	CHECK(SharedPoints(135.0f, 0, 1.0f, ONE_HANDED_USE) == 0.0f);
	CHECK(SharedPoints(135.0f, 50, 0.0f, ONE_HANDED_USE) == 0.0f);
	CHECK(SharedPoints(-5.0f, 50, 1.0f, ONE_HANDED_USE) == 0.0f);
	CHECK(SharedPoints(std::numeric_limits<float>::quiet_NaN(), 50, 1.0f, ONE_HANDED_USE) == 0.0f);
	CHECK(SharedPoints(135.0f, 50, 1.0f, Use{ 0.0f, 0.0f }) == 0.0f);
	CHECK(SharedPoints(135.0f, 50, 1.0f, Use{ 1.0f, 500.0f }) == 0.0f);
	CHECK(Near(Xp(SharedPoints(1e9f, 100, 1.0f, ONE_HANDED_USE), ONE_HANDED_USE), Protocol::MAX_SHARED_XP));
	CHECK(Near(Xp(SharedPoints(100.0f, 255, 9.0f, ONE_HANDED_USE), ONE_HANDED_USE), 100.0f));
	CHECK(SharedPoints(135.0f, 50, 1.0f, ONE_HANDED_USE) > 0.0f);
}

// ---- in the game ----

TEST("catch-up xp: the game's use of a skill is hooked only when its code is as it was read, on both game lines")
{
	// The function's first bytes as the two games have them, one per line of the game.
	constexpr std::array<std::uint8_t, 38> AE{ 0x48, 0x83, 0xEC, 0x48, 0x0F, 0x57, 0xC0, 0x0F, 0x2F, 0xD0, 0x76, 0x1E, 0x8B, 0x44, 0x24, 0x70, 0x48, 0x8B, 0x89, 0xC0, 0x09, 0x00,
		0x00, 0xC6, 0x44, 0x24, 0x30, 0x00, 0xC6, 0x44, 0x24, 0x28, 0x01, 0x89, 0x44, 0x24, 0x20, 0xE8 };
	auto se = AE;
	se[19] = 0xB0;
	auto older = AE;
	older[19] = 0xB8;  // 1.6.1170, as its log showed
	CHECK(!SkillXpRules::Differs(AE, 0x9C0));
	CHECK(!SkillXpRules::Differs(se, 0x9B0));
	CHECK(!SkillXpRules::Differs(older, 0x9B8));
	CHECK(SkillXpRules::Differs(older, 0x9C0) == std::size_t{ 19 });
	CHECK(SkillXpRules::Differs(AE, 0x9B0) == std::size_t{ 19 });  // the other game's: its player keeps the skills elsewhere
	for (std::size_t i = 0; i < AE.size(); ++i) {
		auto changed = AE;
		changed[i] ^= 0x01;
		CHECK(SkillXpRules::Differs(changed, 0x9C0) == i);
	}
	CHECK(SkillXpRules::Differs(std::span{ AE }.first(20), 0x9C0) == std::size_t{ 20 });
}

TEST("xp gained: what a skill gained between two readings, over a level too, and none it can't know")
{
	const SkillXpRules::Reading from{ 20, 100.0f, 688.0f };
	const auto                  same = SkillXpRules::Gained(from, { 20, 163.0f, 688.0f });
	REQUIRE(same);
	CHECK(same->levels == 0);
	CHECK(Near(same->xp, 63.0f));
	const auto up = SkillXpRules::Gained(from, { 21, 12.0f, 757.0f });
	REQUIRE(up);
	CHECK(up->levels == 1);
	CHECK(Near(up->xp, 600.0f));
	CHECK(!SkillXpRules::Gained(from, { 22, 12.0f, 830.0f }));
	CHECK(!SkillXpRules::Gained(from, { 15, 100.0f, 392.0f }));  // made legendary
	CHECK(!SkillXpRules::Gained(from, { 20, 50.0f, 688.0f }));   // a load
}

// ---- the messages (protocol 49) ----

TEST("catch-up xp: the welcome brings the host's rules, and rules past the most there is are read as that")
{
	static_assert(Protocol::VERSION >= 49);
	const Protocol::Welcome welcome{ 3, 7, 1, { 25, 50 } };
	const auto              back = Protocol::DecodeWelcome(Protocol::Encode(welcome));
	REQUIRE(back);
	CHECK(*back == welcome);
	const auto wild = Protocol::DecodeWelcome(Protocol::Encode(Protocol::Welcome{ 3, 7, 1, { 255, 200 } }));
	REQUIRE(wild);
	CHECK((wild->rules == Protocol::SessionRules{ Protocol::MAX_CATCH_UP_XP, Protocol::MAX_SHARE_COMBAT_XP }));
	CHECK((Protocol::SessionRules{} == Protocol::SessionRules{ 10, 0 }));
}

TEST("catch-up xp: a status brings the player's level, and one past the most there is is read as that")
{
	Protocol::PlayerStatus status;
	status.level = 37;
	const auto back = Protocol::DecodePlayerStatus(Protocol::Encode(status));
	REQUIRE(back);
	CHECK(back->level == 37);
	status.level = 65535;
	const auto alone = Protocol::DecodePlayerStatus(Protocol::Encode(status));
	REQUIRE(alone);
	CHECK(alone->level == Protocol::MAX_LEVEL);
	const auto remote = Protocol::DecodeRemoteStatus(Protocol::Encode(Protocol::RemoteStatus{ 2, status }));
	REQUIRE(remote);
	CHECK(remote->status.level == Protocol::MAX_LEVEL);
}

TEST("catch-up xp: a level gained is worth a status, after the gap")
{
	Protocol::PlayerStatus sent;
	sent.level = 8;
	auto now = sent;
	CHECK(!MarkerRules::Worth(sent, now, std::chrono::seconds(10)));
	now.level = 9;
	CHECK(MarkerRules::Worth(sent, now, std::chrono::seconds(10)));
	CHECK(!MarkerRules::Worth(sent, now, std::chrono::milliseconds(10)));
}

TEST("shared xp: its message comes back as it went, a wrong amount is not read and a wild one is cut")
{
	static_assert(static_cast<int>(MT::kSkillShare) == 110);
	CHECK(!FormTranslate::CarriesForms(MT::kSkillShare));
	const Protocol::SkillShare share{ 2, 63.5f };
	const auto                 packet = Protocol::Encode(share);
	CHECK(Protocol::PeekType(packet) == MT::kSkillShare);
	const auto back = Protocol::DecodeSkillShare(packet);
	REQUIRE(back);
	CHECK(*back == share);
	for (const float bad : { 0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		CHECK(!Protocol::DecodeSkillShare(Protocol::Encode(Protocol::SkillShare{ 0, bad })));
	}
	const auto wild = Protocol::DecodeSkillShare(Protocol::Encode(Protocol::SkillShare{ 0, 1e30f }));
	REQUIRE(wild);
	CHECK(wild->xp == Protocol::MAX_SHARED_XP);
	auto shorter = packet;
	shorter.pop_back();
	CHECK(!Protocol::DecodeSkillShare(shorter));
	auto longer = packet;
	longer.push_back(0);
	CHECK(!Protocol::DecodeSkillShare(longer));
}

// ---- the server ----

TEST("server: every welcome says the host's rules, read as the most there is past that")
{
	Fixture    f{ { .rules = { 25, 200 } } };
	const auto welcome = f.Join(1, Fixture::MakeHello("Ada"));
	REQUIRE(welcome);
	CHECK((welcome->rules == Protocol::SessionRules{ 25, Protocol::MAX_SHARE_COMBAT_XP }));
}

TEST("server: a player's level reaches the others, and one who joins later")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(bo);
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	Protocol::PlayerStatus status;
	status.level = 65535;  // a changed game's word: kept and passed on as the most there is
	f.fake->Deliver(2, Protocol::Encode(status));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		std::optional<Protocol::RemoteStatus> heard;
		for (const auto& sent : f.fake->TakeSent(peer)) {
			if (Protocol::PeekType(sent.data) == MT::kRemoteStatus) {
				heard = Protocol::DecodeRemoteStatus(sent.data);
			}
		}
		REQUIRE(heard);
		CHECK(heard->playerId == bo->playerId);
		CHECK(heard->status.level == Protocol::MAX_LEVEL);
	}
}

TEST("server: shared XP goes to the others with its player named, never back to them")
{
	Fixture f{ { .rules = { 10, 50 } } };
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(bo);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 }, PeerId{ 3 } }) {
		(void)f.fake->Take(peer);
	}
	f.fake->Deliver(2, Protocol::Encode(Protocol::SkillShare{ 77, 63.0f }));  // another player's number: the server's word counts
	f.fake->Deliver(2, Protocol::Encode(Protocol::SkillShare{ 0, 1e9f }));
	REQUIRE(f.fake->Settle());
	const std::vector<Protocol::SkillShare> wanted{ { bo->playerId, 63.0f }, { bo->playerId, Protocol::MAX_SHARED_XP } };
	CHECK(SharesOf(f, 1) == wanted);
	CHECK(SharesOf(f, 3) == wanted);
	CHECK(SharesOf(f, 2).empty());
}

TEST("server: shared XP is not passed on while the host does not share it")
{
	// The same words with sharing on reach the other player, so the silence with it off is the rule's.
	for (const std::uint8_t percent : { std::uint8_t{ 50 }, std::uint8_t{ 0 } }) {
		Fixture f{ { .rules = { 10, percent } } };
		REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
		REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
		REQUIRE(f.fake->Settle());
		f.fake->Deliver(2, Protocol::Encode(Protocol::SkillShare{ 0, 63.0f }));
		REQUIRE(f.fake->Settle());
		CHECK(SharesOf(f, 1).size() == (percent ? 1u : 0u));
	}
}

TEST("server: a flood of shared XP is cut to a few messages")
{
	Fixture f{ { .rules = { 10, 50 } } };
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	for (int i = 0; i < 100; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::SkillShare{ 0, 1000.0f }));
	}
	REQUIRE(f.fake->Settle());
	const auto got = SharesOf(f, 1).size();
	CHECK(got >= 4u);
	CHECK(got <= 20u);
	CHECK(f.LoggedSoon("shared XP"));
}
