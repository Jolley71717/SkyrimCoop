#include "Test.h"

#include "FormTranslate.h"
#include "NpcFates.h"
#include "Protocol.h"
#include "RollBook.h"
#include "ServerFixture.h"
#include "SessionLevel.h"
#include "Settings.h"
#include "SharedRoll.h"
#include "SourceTree.h"
#include "game/HookTarget.h"
#include "game/RollRules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Shared enemy rolls (docs/DESIGN.md): the dice and levels every game rolls a levelled NPC with (common/SharedRoll.h),
// whose level counts (common/SessionLevel.h), the server's word where games still differ (common/RollBook.h), a game's own
// side of it and what it puts back after a session (src/game/RollRules.h), and the calls its hooks look for
// (src/game/HookTarget.h).

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::Roll;
	using RollBook::Taken;
	using Rule = Protocol::NpcLevelRule;

	static_assert(Protocol::VERSION >= 49);

	constexpr std::uint32_t GUARD = 0x0001A66B;    // a reference
	constexpr std::uint32_t LIST_NPC = 0x0003DF08;  // what it was placed as
	constexpr std::uint32_t WEAK = 0x00037C00;
	constexpr std::uint32_t STRONG = 0x00037C01;
	constexpr std::uint32_t MODDED = 0x05000801;
	constexpr std::uint32_t CAVE = 0x00020D40;  // an encounter zone
	constexpr std::uint64_t SESSION = 0x1122334455667788ull;

	constexpr RollRules::Settings GAME{ .scale = 0.6f, .down = 1, .up = 1 };

	std::uint64_t KeyOf(std::uint32_t a_ref)
	{
		return SharedRoll::StableKey(SharedRoll::PluginHash("Skyrim.esm"), FormIds::LocalPart(a_ref));
	}

	Roll RolledAs(std::uint32_t a_ref, std::uint32_t a_pick, std::uint32_t a_life = 0, std::uint8_t a_flags = Protocol::kRollOurWay)
	{
		return { .ref = a_ref, .original = LIST_NPC, .pick = a_pick, .life = a_life, .flags = a_flags };
	}

	// One game's list code, much as the engine's: the entries at or below the level, one of them by the dice. It stands for
	// the engine's here (which is not in the tests): what matters is that it is fed the plan's level and dice.
	struct OneList
	{
		struct Entry
		{
			std::uint16_t level;
			std::uint32_t pick;
		};
		std::vector<Entry> entries;

		[[nodiscard]] std::uint32_t Pick(const RollRules::Plan& a_plan) const
		{
			SharedRoll::Rng            dice{ a_plan.seed };
			std::vector<std::uint32_t> open;
			for (const auto& entry : entries) {
				if (entry.level <= a_plan.listLevel) {
					open.push_back(entry.pick);
				}
			}
			return open.empty() ? 0 : open[dice.AsEngine(static_cast<std::uint32_t>(open.size()))];
		}
	};

	const OneList BANDITS{ { { 1, 0x101 }, { 1, 0x102 }, { 5, 0x103 }, { 9, 0x104 }, { 14, 0x105 }, { 19, 0x106 }, { 25, 0x107 } } };

	// A game that may bring back one that died at hour 0 of its calendar: ten days on, by the engine's own ten.
	const RollRules::Waits LONG_DEAD{ .hour = 240, .ours = 240, .longest = 240 };

	// A game in the session, whose level it has heard.
	RollRules::Book GameIn(std::uint64_t a_session, std::uint16_t a_level)
	{
		RollRules::Book book;
		book.Start(a_session);
		book.Level({ a_level, Rule::kAverage });
		return book;
	}

	template <class T, class Decode>
	std::vector<T> Sent(Fixture& a_f, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<T> out;
		for (const auto& packet : a_f.fake->Take(a_peer)) {
			if (Protocol::PeekType(packet) == a_type) {
				const auto msg = a_decode(packet);
				CHECK(msg);
				if (msg) {
					out.push_back(*msg);
				}
			}
		}
		return out;
	}

	void Clock(Fixture& a_f, PeerId a_peer, float a_day)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::ClockState{ .gameHour = 12.0f, .daysPassed = a_day, .timeScale = 20.0f }));
	}

	// A roll of the life after a death, from a game whose engine waited that long.
	Roll NextOf(std::uint32_t a_pick, std::uint32_t a_life, std::uint32_t a_wait = 240)
	{
		auto roll = RolledAs(GUARD, a_pick, a_life);
		roll.wait = a_wait;
		return roll;
	}

	std::vector<Roll> RollsIn(const std::vector<Protocol::Rolls>& a_msgs)
	{
		std::vector<Roll> out;
		for (const auto& msg : a_msgs) {
			out.insert(out.end(), msg.rolls.begin(), msg.rolls.end());
		}
		return out;
	}
}

// ---- seeds and dice ------------------------------------------------------------------------------------------------

TEST("shared rolls: the dice are the same in every build: known numbers for known seeds")
{
	// SplitMix64's published first outputs for seed 0: a change of the dice, or of how they are drawn, fails here.
	SharedRoll::Rng rng{ 0 };
	CHECK(rng.Next() == 0xE220A8397B1DCDAFull);
	CHECK(rng.Next() == 0x6E789E6AA1B965F4ull);
	CHECK(rng.Next() == 0x06C45D188009454Full);
	CHECK(SharedRoll::Mix(0) == 0xE220A8397B1DCDAFull);
	CHECK(SharedRoll::PluginHash("") == 0xCBF29CE484222325ull);
	CHECK(SharedRoll::PluginHash("a") == 0xAF63DC4C8601EC8Cull);  // FNV-1a's own
	CHECK(SharedRoll::PluginHash("Skyrim.ESM") == SharedRoll::PluginHash("skyrim.esm"));
	CHECK(SharedRoll::PluginHash("A.esp") != SharedRoll::PluginHash("B.esp"));
}

TEST("shared rolls: the dice answer as the engine's own do: none for 0, any 32 bits for all ones, else below what is asked")
{
	SharedRoll::Rng rng{ 42 };
	CHECK(rng.AsEngine(0) == 0);
	std::set<std::uint32_t> faces;
	std::uint32_t           high = 0;
	for (int i = 0; i < 2000; ++i) {
		const auto face = rng.AsEngine(7);
		REQUIRE(face < 7);
		faces.insert(face);
		high = (std::max)(high, rng.AsEngine(0xFFFFFFFF));
	}
	CHECK(faces.size() == 7);
	CHECK(high > 0xF0000000);  // not cut to a smaller range
}

TEST("shared rolls: another session, reference, plugin or life is another roll; a load order is not")
{
	const auto a = SharedRoll::PluginHash("A.esp");
	const auto b = SharedRoll::PluginHash("B.esp");
	std::set<std::uint64_t> seeds;
	for (const auto session : { 1ull, 2ull }) {
		for (const auto plugin : { a, b }) {
			for (const std::uint32_t local : { 0x800u, 0x801u }) {
				for (const std::uint32_t life : { 0u, 1u }) {
					seeds.insert(SharedRoll::SeedOf(session, SharedRoll::StableKey(plugin, local), life));
				}
			}
		}
	}
	CHECK(seeds.size() == 16);
	// The same reference of A.esp, third in one game's order and fifth in another's: one seed.
	CHECK(SharedRoll::StableKey(a, FormIds::LocalPart(0x03000800)) == SharedRoll::StableKey(a, FormIds::LocalPart(0x05000800)));
}

// ---- levels --------------------------------------------------------------------------------------------------------

TEST("shared rolls: a zone's level is worked out as the engine does for its player")
{
	using SharedRoll::Zone;
	using SharedRoll::ZoneLevel;
	CHECK(ZoneLevel(24, std::nullopt, 0.6f) == 24);  // no zone: the session's
	CHECK(ZoneLevel(5, Zone{ .min = 10, .max = 0 }, 0.6f) == 10);
	CHECK(ZoneLevel(5, Zone{ .min = 10, .max = 0, .matchBelowMin = true }, 0.6f) == 5);
	CHECK(ZoneLevel(10, Zone{ .min = 10 }, 0.6f) == 10);
	CHECK(ZoneLevel(24, Zone{ .min = 10 }, 0.6f) == 18);  // 10 + 14 * 0.6 = 18.4, cut
	CHECK(ZoneLevel(24, Zone{ .min = 10, .max = 15 }, 0.6f) == 15);
	CHECK(ZoneLevel(24, Zone{ .min = 10 }, 1.0f) == 24);
	CHECK(ZoneLevel(0, std::nullopt, 1.0f) == 1);
	CHECK(ZoneLevel(1000, Zone{ .min = 1 }, 100.0f) == 1000);  // held to what a message can say
	CHECK(ZoneLevel(24, Zone{ .min = 10 }, std::numeric_limits<float>::quiet_NaN()) == 24);
}

TEST("shared rolls: a list is read at the zone's level or a step beside it, the same step in every game, every step met")
{
	std::set<std::uint16_t> met;
	for (std::uint64_t seed = 0; seed < 200; ++seed) {
		const auto level = SharedRoll::ListLevel(20, 1, 1, seed);
		CHECK(level == SharedRoll::ListLevel(20, 1, 1, seed));
		met.insert(level);
	}
	CHECK((met == std::set<std::uint16_t>{ 19, 20, 21 }));
	CHECK(SharedRoll::ListLevel(20, 0, 0, 7) == 20);
	for (std::uint64_t seed = 0; seed < 50; ++seed) {
		CHECK(SharedRoll::ListLevel(1, 3, 0, seed) == 1);  // never below 1
		CHECK(SharedRoll::ListLevel(1000, 0, 3, seed) == 1000);
		CHECK(SharedRoll::ListLevel(20, -5, INT32_MIN, seed) == 20);  // settings no game has
	}
}

TEST("shared rolls: a record's level by the player's is the session's times its share, within its bounds")
{
	CHECK(SharedRoll::NpcLevel(24, 1000, 0, 0) == 24);
	CHECK(SharedRoll::NpcLevel(24, 500, 0, 0) == 12);
	CHECK(SharedRoll::NpcLevel(25, 500, 0, 0) == 12);  // cut
	CHECK(SharedRoll::NpcLevel(24, 1000, 30, 0) == 30);
	CHECK(SharedRoll::NpcLevel(24, 1000, 1, 10) == 10);
	CHECK(SharedRoll::NpcLevel(1000, 0xFFFF, 0, 0) == 0xFFFF);
}

TEST("session level: whose it is, by the host's setting")
{
	using SessionLevel::Next;
	const std::vector<SessionLevel::Player> two{ { 8, false }, { 40, true } };
	CHECK(Next(Rule::kAverage, 0, two) == 24);
	CHECK(Next(Rule::kHighest, 0, two) == 40);
	CHECK(Next(Rule::kHost, 0, two) == 40);
	CHECK(Next(Rule::kOwn, 24, two) == 0);
	CHECK(Next(Rule::kAverage, 0, std::vector<SessionLevel::Player>{ { 10 }, { 11 } }) == 11);  // to the nearest
	// One not heard yet does not pull it down; with nobody heard it stays.
	CHECK(Next(Rule::kAverage, 0, std::vector<SessionLevel::Player>{ { 0 }, { 40 } }) == 40);
	CHECK(Next(Rule::kAverage, 24, std::vector<SessionLevel::Player>{ { 0 } }) == 24);
	CHECK(Next(Rule::kHighest, 40, std::vector<SessionLevel::Player>{ { 8 } }) == 40);
	CHECK(Next(Rule::kHost, 40, std::vector<SessionLevel::Player>{ { 8 } }) == 40);             // the host is away
	CHECK(Next(Rule::kHost, 0, std::vector<SessionLevel::Player>{ { 8 }, { 12 } }, false) == 10);  // a dedicated server
	CHECK(SessionLevel::Parse("Average") == Rule::kAverage);
	CHECK(SessionLevel::Parse("HOST") == Rule::kHost);
	CHECK(!SessionLevel::Parse("mine"));
	CHECK(!SessionLevel::Parse(""));
	for (const auto rule : { Rule::kAverage, Rule::kHighest, Rule::kHost, Rule::kOwn }) {
		CHECK(SessionLevel::Parse(SessionLevel::Name(rule)) == rule);
	}
}

TEST("settings: whose level the enemies are made for is read, any case, and a word that is none of them is said")
{
	CHECK(Settings::Parse("").npcLevel == "average");
	CHECK(Settings::Parse("sNpcLevel = Highest\n").npcLevel == "highest");
	std::vector<std::string> notes;
	CHECK(Settings::Parse("sNpcLevel = hard\n", &notes).npcLevel == "average");
	REQUIRE(notes.size() == 1);
	CHECK(notes[0].find("sNpcLevel") != std::string::npos);
}

// ---- a game's own side ---------------------------------------------------------------------------------------------

TEST("shared rolls: two games with players of other levels roll a whole camp alike, with no word between them")
{
	auto one = GameIn(SESSION, 24);
	auto two = GameIn(SESSION, 24);
	auto other = GameIn(SESSION + 1, 24);
	int  elsewhere = 0;
	std::set<std::uint32_t> picks;
	for (std::uint32_t ref = 0x1000; ref < 0x1100; ++ref) {
		const auto a = one.For(ref, KeyOf(ref), {}, GAME);
		const auto b = two.For(ref, KeyOf(ref), {}, GAME);
		const auto c = other.For(ref, KeyOf(ref), {}, GAME);
		REQUIRE(a && b && c);
		REQUIRE(BANDITS.Pick(*a) == BANDITS.Pick(*b));
		picks.insert(BANDITS.Pick(*a));
		elsewhere += BANDITS.Pick(*a) != BANDITS.Pick(*c);
	}
	CHECK(picks.size() >= 6);  // rolled, not all one
	CHECK(elsewhere > 128);    // another session is another roll
}

TEST("shared rolls: a list a plugin adds, or changes in both games, rolls alike; changed in one game alone, the server's word settles it")
{
	auto    changed = BANDITS;
	changed.entries.push_back({ 1, MODDED });
	auto one = GameIn(SESSION, 24);
	auto two = GameIn(SESSION, 24);
	RollBook::Rolls server;
	int same = 0;
	int settled = 0;
	for (std::uint32_t ref = 0x05001000; ref < 0x05001100; ++ref) {
		const auto a = one.For(ref, KeyOf(ref), {}, GAME);
		const auto b = two.For(ref, KeyOf(ref), {}, GAME);
		REQUIRE(a && b);
		REQUIRE(changed.Pick(*a) == changed.Pick(*b));
		// One game alone has the mod, and rolls first.
		const auto first = RolledAs(ref, changed.Pick(*a));
		const auto second = RolledAs(ref, BANDITS.Pick(*b));
		CHECK(server.Take(first, true, {}) == Taken::kNew);
		const auto taken = server.Take(second, false, {});
		same += taken == Taken::kSame;
		settled += taken == Taken::kStands;
		CHECK(server.Of(ref)->pick == first.pick);
	}
	CHECK(settled > 0);
	CHECK(same + settled == 256);
}

TEST("shared rolls: nothing is rolled for a session that has none, no level yet, or whose level is nobody's")
{
	RollRules::Book book;
	CHECK(!book.For(GUARD, KeyOf(GUARD), {}, GAME));
	book.Start(SESSION);
	CHECK(!book.For(GUARD, KeyOf(GUARD), {}, GAME));
	book.Level({ 0, Rule::kOwn });
	CHECK(!book.For(GUARD, KeyOf(GUARD), {}, GAME));
	book.Level({ 24, Rule::kAverage });
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME));
	book.Clear();
	CHECK(!book.For(GUARD, KeyOf(GUARD), {}, GAME));
	CHECK(book.SessionLevel() == 0);
}

TEST("shared rolls: the average counts only for rolls after it changes: players far apart, and one who joins later")
{
	// Two in the session at 8 and 40 (24): one meets a guard and a cave.
	const RollRules::ZoneHere zone{ CAVE, { .min = 6 } };
	const RollRules::ZoneHere open{};
	const RollRules::Settings still{ .scale = 1.0f };
	auto                      near = GameIn(SESSION, SessionLevel::Next(Rule::kAverage, 0, std::vector<SessionLevel::Player>{ { 8 }, { 40, true } }));
	auto                      far = near;
	const auto                first = near.For(GUARD, KeyOf(GUARD), open, still);
	const auto                inCave = near.For(GUARD + 1, KeyOf(GUARD + 1), zone, still);
	REQUIRE(first && inCave);
	CHECK(first->listLevel == 24);
	CHECK(inCave->zoneLevel == 24);
	CHECK(inCave->newZone);
	near.Rolled(GUARD, LIST_NPC, STRONG, first->life);

	// What the session holds then: the server's books, told to all.
	RollBook::Rolls rolls;
	RollBook::Zones zones;
	CHECK(rolls.Take(RolledAs(GUARD, STRONG), false, {}) == Taken::kNew);
	CHECK(zones.Take({ CAVE, inCave->zoneLevel }, false) == Taken::kNew);

	// A third of level 60 joins: 36. Theirs is told the books first; the far one hears both.
	const auto now = SessionLevel::Next(Rule::kAverage, 24, std::vector<SessionLevel::Player>{ { 8 }, { 40, true }, { 60 } });
	CHECK(now == 36);
	auto late = GameIn(SESSION, now);
	near.Level({ now, Rule::kAverage });
	far.Level({ now, Rule::kAverage });
	for (auto* game : { &far, &late }) {
		game->Zones({ .zones = zones.All() });
		for (const auto& roll : rolls.All()) {
			CHECK(!game->Said(roll));
		}
	}
	for (auto* game : { &near, &far, &late }) {
		// The guard rolled before stays as it was, whoever meets it; so does the cave's level, for the ones not rolled yet.
		CHECK(game->For(GUARD, KeyOf(GUARD), open, still)->pick == STRONG);
		const auto deeper = game->For(GUARD + 2, KeyOf(GUARD + 2), zone, still);
		CHECK(deeper->zoneLevel == 24);
		CHECK(!deeper->newZone);
		// One nobody has met is rolled at the new level.
		const auto fresh = game->For(GUARD + 3, KeyOf(GUARD + 3), open, still);
		CHECK(fresh->pick == 0);
		CHECK(fresh->listLevel == 36);
	}
}

TEST("shared rolls: one that died is the same body for who meets it later, and another roll once its cell brings it back")
{
	auto       one = GameIn(SESSION, 24);
	auto       two = GameIn(SESSION, 24);
	const auto first = one.For(GUARD, KeyOf(GUARD), {}, GAME);
	one.Rolled(GUARD, LIST_NPC, STRONG, first->life);
	const auto dead = RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead);
	CHECK(!one.Said(dead));
	CHECK(!two.Said(dead));
	// It never stood in the second game: that game meets the body.
	const auto body = two.For(GUARD, KeyOf(GUARD), {}, GAME);
	CHECK(body->life == 0);
	CHECK(body->pick == STRONG);
	// The first game had it: its cell brings it back, another life with other dice.
	one.Died(GUARD, 0, 0, false);
	const auto next = one.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD);
	CHECK(next->life == 1);
	CHECK(next->pick == 0);
	CHECK(next->seed != first->seed);
	one.Rolled(GUARD, LIST_NPC, WEAK, 1);
	// The other hears of that life, and rolls it the same way.
	two.Rolled(GUARD, LIST_NPC, STRONG, 0);
	CHECK(!two.Said(RolledAs(GUARD, WEAK, 1)));
	CHECK(two.For(GUARD, KeyOf(GUARD), {}, GAME)->life == 1);
	CHECK(two.For(GUARD, KeyOf(GUARD), {}, GAME)->pick == WEAK);
}

TEST("shared rolls: one killed before this game met it is the same body here, though it was rolled here already")
{
	const auto dead = RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead);
	// Rolled here before its cell ever came in, by this session or with the world that was loaded.
	auto       rolled = GameIn(SESSION, 24);
	rolled.Rolled(GUARD, LIST_NPC, WEAK, 0);
	auto       loaded = GameIn(SESSION, 24);
	for (auto* book : { &rolled, &loaded }) {
		book->Said(dead);
		book->Stands(GUARD);
		const auto body = book->For(GUARD, KeyOf(GUARD), {}, GAME, false);
		CHECK(body->life == 0);
		CHECK(body->pick == STRONG);
		book->Rolled(GUARD, LIST_NPC, STRONG, body->life);
		// Met now: its cell brings it back as another.
		book->Died(GUARD, 0, 0, false);
		const auto next = book->For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD);
		CHECK(next->life == 1);
		CHECK(next->pick == 0);
	}
}

TEST("shared rolls: a dead one reset by a script beside the player was met, though the engine holds its mark at none there")
{
	CHECK(!RollRules::Met(0, false));
	CHECK(RollRules::Met(1234, false));
	CHECK(RollRules::Met(0, true));
	auto book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, STRONG, 0);
	book.Said(RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead));
	book.Died(GUARD, 0, 0, false);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, RollRules::Met(0, true), false, LONG_DEAD)->life == 1);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, RollRules::Met(0, false), false, LONG_DEAD)->life == 0);
}

TEST("shared rolls: one a loaded save already holds dead is another life at its next roll, and a load forgets what stood before")
{
	auto       book = GameIn(SESSION, 24);
	const auto dead = RolledAs(GUARD, STRONG, 0, Protocol::kRollDead);
	book.Said(dead);
	book.Died(GUARD, 0, 0, false);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD)->life == 0);
	book.Stands(GUARD);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD)->life == 1);
	CHECK((book.Dead() == std::vector<std::uint32_t>{ GUARD }));
	book.ForgetWorld();
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD)->life == 0);
	book.Stands(GUARD + 1);  // the session never had it
	CHECK(book.For(GUARD + 1, KeyOf(GUARD + 1), {}, GAME)->life == 0);
}

TEST("shared rolls: one killed here before a load, not in memory as the load ends, comes back as another life")
{
	const auto dead = RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead);
	auto       book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, STRONG, 0);
	book.Said(dead);
	book.ForgetWorld();  // the load; it is not found here, so nothing says it stands (Stands)
	book.Died(GUARD, 0, 0, false);
	const auto next = book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, LONG_DEAD);
	CHECK(next->life == 1);
	CHECK(next->pick == 0);
	// Never met here: the session's body, whatever it reads as. Alive in the save, met long ago: the session's body too.
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, false, true, LONG_DEAD)->life == 0);
	const auto body = book.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD);
	CHECK(body->life == 0);
	CHECK(body->pick == STRONG);
	// One the session has alive goes on in its life.
	auto lives = GameIn(SESSION, 24);
	lives.Said(RolledAs(GUARD, STRONG, 0));
	CHECK(lives.For(GUARD, KeyOf(GUARD), {}, GAME, true, true)->life == 0);
}

TEST("shared rolls: the life known here of a dead one counts before what it reads as")
{
	auto book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, WEAK, 0);
	book.Said(RolledAs(GUARD, STRONG, 1, Protocol::kRollOurWay | Protocol::kRollDead));  // it came back and died again elsewhere
	book.Died(GUARD, 1, 0, false);
	const auto body = book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, LONG_DEAD);
	CHECK(body->life == 1);
	CHECK(body->pick == STRONG);
	book.Rolled(GUARD, LIST_NPC, STRONG, 1);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, LONG_DEAD)->life == 2);
}

// The game's side of it (src/game/SharedRolls.cpp), which runs only in the game: this reads it, it does not run it.
TEST("shared rolls: an essential one that is only down does not read as dead as its list is asked")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/SharedRolls.cpp"));
	std::erase_if(code, [](char a_c) { return std::isspace(static_cast<unsigned char>(a_c)) != 0; });
	const auto actor = code.find("constautoactor=a_ref&&!loading&&sessionLevel!=0?a_ref->As<RE::Actor>():nullptr;");
	const auto none = code.find("if(!key||!a_out){OwnRoll(a_list,a_ref,a_out);return;}", actor);
	const auto dead = code.find("constbooldead=actor->IsDead();", none);  // IsDead(false) counts one that is down
	const auto asks = code.find("plan=book.For(ref,*key,zone,settings,met,dead,waits);", dead);
	CHECK((actor != std::string::npos && none != std::string::npos && dead != std::string::npos && asks != std::string::npos));
	auto book = GameIn(SESSION, 24);
	book.Said(RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead));
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, false, LONG_DEAD)->life == 0);
}

TEST("shared rolls: a game hears when the session has one otherwise than it stands there")
{
	auto book = GameIn(SESSION, 24);
	CHECK(!book.Said(RolledAs(GUARD, WEAK)));  // never met here
	book.Rolled(GUARD, LIST_NPC, WEAK, 0);
	CHECK(!book.Said(RolledAs(GUARD, WEAK)));
	CHECK(book.Said(RolledAs(GUARD, STRONG)));
	CHECK(!book.Said(RolledAs(GUARD, STRONG)));  // said again: known
	CHECK(!book.Said(RolledAs(GUARD, WEAK)));    // and back to what stands here
}

TEST("shared rolls: which hooks are in says how a game takes part")
{
	using RollRules::Of;
	using RollRules::Part;
	CHECK(Of(true, true, true) == Part::kFull);
	CHECK(Of(true, false, true) == Part::kTakesOnly);
	CHECK(Of(true, true, false) == Part::kTakesOnly);
	CHECK(Of(false, true, true) == Part::kOff);
}

// ---- NPCs a save already holds (stage B) ---------------------------------------------------------------------------

TEST("saved picks: one our save holds is said once, as the life the session has it at; one the session has dead or alike is not")
{
	auto book = GameIn(SESSION, 24);
	const auto said = book.Saved(GUARD, LIST_NPC, WEAK);
	REQUIRE(said);
	CHECK((*said == RolledAs(GUARD, WEAK, 0, Protocol::kRollSaved)));
	CHECK(!book.Saved(GUARD, LIST_NPC, WEAK));  // each second's look finds it again
	CHECK(book.Wrong(GUARD) == 0);

	auto later = GameIn(SESSION, 24);
	later.Said(RolledAs(GUARD, STRONG, 2));
	const auto other = later.Saved(GUARD, LIST_NPC, WEAK);
	REQUIRE(other);
	CHECK(other->life == 2);
	CHECK(later.Wrong(GUARD) == STRONG);  // the session's word was there first: known at once

	auto alike = GameIn(SESSION, 24);
	alike.Said(RolledAs(GUARD, WEAK));
	CHECK(!alike.Saved(GUARD, LIST_NPC, WEAK));
	CHECK(alike.Wrong(GUARD) == 0);

	auto dead = GameIn(SESSION, 24);
	dead.Said(RolledAs(GUARD, STRONG, 0, Protocol::kRollDead));
	CHECK(!dead.Saved(GUARD, LIST_NPC, WEAK));
	CHECK(dead.Wrong(GUARD) == 0);

	RollRules::Book none;
	CHECK(!none.Saved(GUARD, LIST_NPC, WEAK));  // no session
}

TEST("saved picks: a host and a friend with other saves end with the host's, and the friend's is rolled as it")
{
	RollBook::Rolls             server;
	RollBook::Clock::time_point t{};
	auto                        host = GameIn(SESSION, 24);
	auto                        guest = GameIn(SESSION, 24);
	// They walk in together, the friend's word first; the server tells everyone what takes its place.
	CHECK(server.Take(*guest.Saved(GUARD, LIST_NPC, STRONG), false, t) == Taken::kNew);
	host.Said(*server.Of(GUARD));
	CHECK(server.Take(*host.Saved(GUARD, LIST_NPC, WEAK), true, t + 60s) == Taken::kReplaced);  // however late
	host.Said(*server.Of(GUARD));
	guest.Said(*server.Of(GUARD));
	CHECK(host.Wrong(GUARD) == 0);
	REQUIRE(guest.Wrong(GUARD) == WEAK);
	// Turned: rolled again as the same life, whatever our dice give, and then it stands as it should.
	const auto plan = guest.For(GUARD, KeyOf(GUARD), {}, GAME);
	REQUIRE(plan);
	CHECK(plan->pick == WEAK);
	CHECK(plan->life == 0);
	guest.Rolled(GUARD, LIST_NPC, plan->pick, plan->life);
	CHECK(guest.Wrong(GUARD) == 0);
	// A load brings our save's back: said and turned again.
	guest.ForgetWorld();
	CHECK(guest.Wrong(GUARD) == 0);
	CHECK(guest.Saved(GUARD, LIST_NPC, STRONG));
	CHECK(guest.Wrong(GUARD) == WEAK);
}

TEST("saved picks: a friend's game knows one for another as its cell comes in; the host's says its own first")
{
	auto guest = GameIn(SESSION, 24);
	CHECK(!guest.Meets(GUARD, WEAK, false));  // the session has no word on it: said once it is near
	CHECK(guest.Saved(GUARD, LIST_NPC, WEAK));

	auto later = GameIn(SESSION, 24);
	later.Said(RolledAs(GUARD, STRONG, 2));
	CHECK(!later.Meets(GUARD, STRONG, false));  // it stands as it should
	CHECK(later.Meets(GUARD, WEAK, false));
	CHECK(later.Wrong(GUARD) == STRONG);
	CHECK(!later.Meets(GUARD, WEAK, false));  // met once
	CHECK(!later.Saved(GUARD, LIST_NPC, WEAK));  // the session's word stands over it: nothing to say
	const auto plan = later.For(GUARD, KeyOf(GUARD), {}, GAME);
	REQUIRE(plan);
	CHECK(plan->pick == STRONG);
	CHECK(plan->life == 2);

	auto host = GameIn(SESSION, 24);
	host.Said(RolledAs(GUARD, STRONG, 0, Protocol::kRollSaved));
	CHECK(!host.Meets(GUARD, WEAK, true));
	CHECK(host.Wrong(GUARD) == 0);               // not turned before the server has heard of it
	CHECK(host.Saved(GUARD, LIST_NPC, WEAK));

	auto dead = GameIn(SESSION, 24);
	dead.Said(RolledAs(GUARD, STRONG, 0, Protocol::kRollDead));
	CHECK(!dead.Meets(GUARD, WEAK, false));

	RollRules::Book none;
	CHECK(!none.Meets(GUARD, WEAK, false));  // no session
}

TEST("saved picks: who is turned, who waits, and who is left as our save has it")
{
	using RollRules::JudgeTurn;
	using RollRules::Turn;
	using RollRules::TurnFacts;
	const TurnFacts fit{ .npc = { .sureOfBase = true }, .on = true, .wrong = true, .ours = true };
	const auto      with = [&](auto a_change) {
		auto facts = fit;
		a_change(facts);
		return JudgeTurn(facts);
	};
	CHECK(JudgeTurn(fit) == Turn::kTurn);
	CHECK(with([](TurnFacts& f) { f.drawn = true; }) == Turn::kLater);  // never while it is drawn
	CHECK(with([](TurnFacts& f) { f.npc.session = true; f.npc.elsewhere = true; }) == Turn::kTurn);
	CHECK(with([](TurnFacts& f) { f.on = false; }) == Turn::kNo);
	CHECK(with([](TurnFacts& f) { f.wrong = false; }) == Turn::kNo);
	CHECK(with([](TurnFacts& f) { f.npc.dead = true; }) == Turn::kNo);
	CHECK(with([](TurnFacts& f) { f.ours = false; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.tried = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.touched = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.disabled = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.sureOfBase = false; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.special = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.alias = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.companion = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.liked = true; }) == Turn::kLeave);
	CHECK(with([](TurnFacts& f) { f.npc.loading = true; }) == Turn::kLater);
}

TEST("saved picks: what our player gave to or took from one is remembered, in a session or not, until it is rolled again")
{
	RollRules::Book none;
	CHECK(!none.Touch(GUARD));
	CHECK(none.Touched(GUARD));  // given before any session
	CHECK(!none.Touched(GUARD + 1));

	auto book = GameIn(SESSION, 24);
	book.Touch(GUARD);  // before it was said: remembered all the same
	CHECK(book.Saved(GUARD, LIST_NPC, WEAK));
	CHECK(book.Saved(GUARD + 1, LIST_NPC, WEAK));
	CHECK(book.Touched(GUARD));
	CHECK(!book.Touched(GUARD + 1));
	book.Rolled(GUARD, LIST_NPC, STRONG, 1);  // brought back by its cell: another life, with its first things
	CHECK(!book.Touched(GUARD));
	book.Touch(GUARD + 1);
	book.Untouch(GUARD + 1);  // it died
	CHECK(!book.Touched(GUARD + 1));
}

TEST("saved picks: a gift is remembered over a lost connection, one made while the game tries to get back in, and in the host's next session")
{
	auto book = GameIn(SESSION, 24);
	book.Touch(GUARD);
	book.Clear();  // the connection is lost
	book.Touch(GUARD + 1);
	book.Start(SESSION);  // back in
	CHECK(book.Touched(GUARD));
	CHECK(book.Touched(GUARD + 1));
	book.Clear();
	book.Start(SESSION + 1);  // the host's game was started again
	CHECK(book.Touched(GUARD));
	CHECK(book.Touched(GUARD + 1));
}

namespace
{
	// One player's saves: what the game writes and reads around them (SharedRolls.cpp). a_order: the load order, by which a
	// plugin's NPCs have other ids.
	std::vector<std::uint8_t> SaveGifts(const RollRules::Book& a_book)
	{
		return RollRules::WriteGifts({ a_book.TouchedOnes(), a_book.AllTouched() }, [](std::uint32_t a_ref) { return a_ref >> 24 == 5 ? std::string{ "B.esp" } : std::string{ "A.esm" }; });
	}

	void LoadGifts(RollRules::Book& a_book, const std::vector<std::uint8_t>& a_save, std::uint32_t a_indexOfB = 5, std::uint32_t a_version = RollRules::GIFTS_VERSION)
	{
		a_book.TouchedAre({}, false);  // SKSE's revert
		const auto gifts = RollRules::ReadGifts(a_version, a_save, [&](const std::string& a_plugin, std::uint32_t a_number) {
			return a_plugin == "A.esm" ? a_number : a_indexOfB != 0 ? (a_indexOfB << 24) | a_number : 0;
		});
		a_book.TouchedAre(gifts.list, gifts.all);
	}

	constexpr std::uint32_t FROM_B = 0x05001234;
}

TEST("saved picks: a gift outlives the game being closed, in the same session and in the host's next, but only in a save made after it")
{
	auto       book = GameIn(SESSION, 24);
	const auto before = SaveGifts(book);
	book.Touch(GUARD);
	const auto after = SaveGifts(book);
	for (const auto session : { SESSION, SESSION + 1 }) {
		RollRules::Book again;  // the game started anew
		LoadGifts(again, after);
		again.Start(session);
		CHECK(again.Touched(GUARD));
		CHECK(!again.Touched(GUARD + 1));
	}
	LoadGifts(book, before);  // from before the gift: the player has it back, and the NPC never did
	CHECK(!book.Touched(GUARD));
	LoadGifts(book, after);
	CHECK(book.Touched(GUARD));
}

TEST("saved picks: the save's gifts name the same NPCs in another load order, and those of a plugin that is gone go with it")
{
	RollRules::Book book;
	book.Touch(FROM_B);
	book.Touch(GUARD);
	const auto      save = SaveGifts(book);
	RollRules::Book moved;
	LoadGifts(moved, save, 9);
	CHECK(moved.Touched(0x09001234));
	CHECK(!moved.Touched(FROM_B));
	RollRules::Book gone;
	LoadGifts(gone, save, 0);
	CHECK(gone.Touched(GUARD));
	CHECK(gone.TouchedOnes().size() == 1);
	CHECK(!gone.AllTouched());
}

TEST("saved picks: with a list of gifts that can't be read, or is a later version's, nobody is turned")
{
	RollRules::Book book;
	book.Touch(GUARD);
	const auto save = SaveGifts(book);
	auto       cut = save;
	cut.pop_back();
	auto odd = save;
	odd[0] = 2;
	for (const auto& bytes : { cut, odd, std::vector<std::uint8_t>{}, std::vector<std::uint8_t>(RollRules::MAX_GIFTS_BYTES + 1) }) {
		RollRules::Book again;
		LoadGifts(again, bytes);
		CHECK(again.Touched(GUARD));
		CHECK(again.Touched(GUARD + 1));
	}
	RollRules::Book later;
	LoadGifts(later, save, 5, RollRules::GIFTS_VERSION + 1);
	CHECK(later.Touched(GUARD + 1));
	LoadGifts(later, save);  // a whole one again
	CHECK(!later.Touched(GUARD + 1));
}

TEST("saved picks: more gifts than a save's list holds are all left alone in the session, said once, and nobody is turned after a load")
{
	RollRules::Book book;
	std::size_t     said = 0;
	const auto      most = static_cast<std::uint32_t>(RollRules::MAX_PUT_BACK);
	for (std::uint32_t i = 1; i <= most; ++i) {
		said += book.Touch(i) ? 1 : 0;
	}
	CHECK(said == 0);
	RollRules::Book fits;
	LoadGifts(fits, SaveGifts(book));
	CHECK(fits.Touched(most));
	CHECK(!fits.Touched(most + 1));  // a full list that lacks none
	for (std::uint32_t i = most + 1; i <= most + 10; ++i) {
		said += book.Touch(i) ? 1 : 0;
	}
	CHECK(said == 1);
	CHECK(book.Touched(most + 10));
	CHECK(!book.Touched(most + 11));  // in the session it is known who
	RollRules::Book again;
	LoadGifts(again, SaveGifts(book));
	CHECK(again.Touched(most + 11));
	RollRules::Book third;
	LoadGifts(third, SaveGifts(again));  // the next save still says so
	CHECK(third.Touched(most + 11));
}

TEST("settings: turning a save's own enemies is off until asked for")
{
	CHECK(!Settings::Parse("").turnEnemies);
	CHECK(Settings::Parse("bTurnEnemies = true\n").turnEnemies);
}

// ---- the server's books --------------------------------------------------------------------------------------------

TEST("roll book: the first word on a life stands, a better one takes its place only while nobody has met it long")
{
	const RollBook::Clock::time_point t{};
	RollBook::Rolls                   book;
	CHECK(book.Take(RolledAs(GUARD, WEAK, 0, 0), false, t) == Taken::kNew);  // a game that can't roll our way
	CHECK(book.Take(RolledAs(GUARD, WEAK), false, t) == Taken::kSame);
	CHECK(book.Take(RolledAs(GUARD, STRONG), false, t + 5s) == Taken::kReplaced);  // the session's own dice, soon after
	CHECK(book.Take(RolledAs(GUARD, WEAK), false, t + 6s) == Taken::kStands);
	CHECK(book.Of(GUARD)->pick == STRONG);
	// The host's save is the world, but nobody turns an NPC others have met for a while.
	CHECK(book.Take(RolledAs(GUARD, WEAK, 0, Protocol::kRollSaved), true, t + 60s) == Taken::kStands);
	CHECK(book.Take(RolledAs(GUARD + 1, STRONG), false, t) == Taken::kNew);
	CHECK(book.Take(RolledAs(GUARD + 1, WEAK, 0, Protocol::kRollSaved), false, t + 1s) == Taken::kStands);  // a friend's save
	CHECK(book.Take(RolledAs(GUARD + 1, WEAK, 0, Protocol::kRollSaved), true, t + 2s) == Taken::kReplaced);
	CHECK(book.Take(RolledAs(GUARD + 2, WEAK, 0, 0), false, t) == Taken::kNew);
	CHECK(book.Take(RolledAs(GUARD + 2, STRONG), false, t + 11s) == Taken::kStands);  // too late
}

TEST("roll book: a dead one keeps its roll until a game rolls its next life; words on other lives change nothing")
{
	const RollBook::Clock::time_point t{};
	RollBook::Rolls                   book;
	CHECK(!book.Died(GUARD));
	CHECK(book.Take(RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead), false, t) == Taken::kNew);
	CHECK((book.Of(GUARD)->flags & Protocol::kRollDead) == 0);  // no game says one dead that way
	CHECK(book.Take(RolledAs(GUARD, WEAK, 1), false, t) == Taken::kStands);  // it lives
	const auto dead = book.Died(GUARD);
	REQUIRE(dead);
	CHECK((dead->flags & Protocol::kRollDead) != 0);
	CHECK(dead->pick == STRONG);
	CHECK(!book.Died(GUARD));  // once
	CHECK(book.Take(RolledAs(GUARD, STRONG), false, t) == Taken::kSame);
	CHECK(book.Take(RolledAs(GUARD, WEAK, 0, Protocol::kRollSaved), true, t) == Taken::kStands);  // the body stays the one that died
	CHECK(book.Take(RolledAs(GUARD, WEAK, 2), false, t) == Taken::kStands);
	CHECK(book.Take(RolledAs(GUARD, WEAK, 1), false, t) == Taken::kNew);
	CHECK(book.Of(GUARD)->life == 1);
	CHECK((book.Of(GUARD)->flags & Protocol::kRollDead) == 0);
	CHECK(book.Take(RolledAs(GUARD, STRONG, 0), false, t) == Taken::kStands);
}

TEST("roll book: what no session can name is refused, and it holds only so many")
{
	RollBook::Rolls book;
	CHECK(book.Take(RolledAs(0xFF000800, WEAK), false, {}) == Taken::kRefused);
	CHECK(book.Take(RolledAs(GUARD, 0xFF000800), false, {}) == Taken::kRefused);
	CHECK(book.Take(RolledAs(GUARD, 0), false, {}) == Taken::kRefused);
	for (std::uint32_t i = 0; i < RollBook::MAX_ROLLS; ++i) {
		REQUIRE(book.Take(RolledAs(0x10000 + i, WEAK), false, {}) == Taken::kNew);
	}
	CHECK(book.Take(RolledAs(0x9000, WEAK), false, {}) == Taken::kRefused);
	CHECK(book.Take(RolledAs(0x10000, STRONG), false, {}) == Taken::kStands);
	RollBook::Zones zones;
	CHECK(zones.Take({ CAVE, 0 }, true) == Taken::kRefused);
	CHECK(zones.Take({ CAVE, 1001 }, true) == Taken::kRefused);
	CHECK(zones.Take({ 0xFF000001, 5 }, true) == Taken::kRefused);
	for (std::uint32_t i = 0; i < RollBook::MAX_ZONES; ++i) {
		REQUIRE(zones.Take({ 0x10000 + i, 5 }, false) == Taken::kNew);
	}
	CHECK(zones.Take({ CAVE, 5 }, true) == Taken::kRefused);
}

TEST("roll book: a zone's first level stands, but the host's save comes before any")
{
	RollBook::Zones zones;
	CHECK(zones.Take({ CAVE, 24 }, false) == Taken::kNew);
	CHECK(zones.Take({ CAVE, 30 }, false) == Taken::kStands);
	CHECK(zones.Take({ CAVE, 12 }, true) == Taken::kReplaced);
	CHECK(zones.Take({ CAVE, 30 }, true) == Taken::kStands);
	CHECK(zones.Take({ CAVE, 12 }, false) == Taken::kSame);
	CHECK(zones.Of(CAVE) == 12);
}

TEST("roll book: whatever order the games' words arrive in, every game ends with the server's")
{
	// Four games meet one NPC at the same moment, each before it hears of another: ours twice (alike), one with a mod that
	// changes the list, one that can't roll our way. Each arrival order, all within the time a better word is taken in.
	struct Word
	{
		int  game;
		Roll roll;
	};
	std::vector<Word> words{ { 0, RolledAs(GUARD, STRONG) }, { 1, RolledAs(GUARD, STRONG) }, { 2, RolledAs(GUARD, MODDED) }, { 3, RolledAs(GUARD, WEAK, 0, 0) } };
	std::array        order{ 0, 1, 2, 3 };
	int               orders = 0;
	do {
		RollBook::Rolls                server;
		std::array<RollRules::Book, 4> games;
		for (int g = 0; g < 4; ++g) {
			games[static_cast<std::size_t>(g)] = GameIn(SESSION, 24);
			games[static_cast<std::size_t>(g)].Rolled(GUARD, LIST_NPC, words[static_cast<std::size_t>(g)].roll.pick, 0);
		}
		RollBook::Clock::time_point t{};
		for (const int at : order) {
			const auto& word = words[static_cast<std::size_t>(at)];
			t += 1s;
			// As the server does (Server.cpp, kRolls): one that stands goes to the others, else its sender hears which does.
			switch (server.Take(word.roll, false, t)) {
			case Taken::kReplaced:
				games[static_cast<std::size_t>(word.game)].Said(*server.Of(GUARD));
				[[fallthrough]];
			case Taken::kNew:
				for (int g = 0; g < 4; ++g) {
					if (g != word.game) {
						games[static_cast<std::size_t>(g)].Said(*server.Of(GUARD));
					}
				}
				break;
			case Taken::kStands:
				games[static_cast<std::size_t>(word.game)].Said(*server.Of(GUARD));
				break;
			default:
				break;
			}
		}
		++orders;
		CHECK(server.Of(GUARD)->pick != WEAK);  // a game's own dice never win over the session's
		for (auto& game : games) {
			CHECK(game.For(GUARD, KeyOf(GUARD), {}, GAME)->pick == server.Of(GUARD)->pick);
		}
	} while (std::ranges::next_permutation(order).found);
	CHECK(orders == 24);
}

// ---- messages ------------------------------------------------------------------------------------------------------

TEST("roll messages: each reads back as it was written")
{
	const Protocol::MyLevel mine{ 40, true };
	CHECK(Protocol::DecodeMyLevel(Protocol::Encode(mine)) == mine);
	const Protocol::SessionLevelIs level{ 24, Rule::kHighest };
	CHECK(Protocol::DecodeSessionLevel(Protocol::Encode(level)) == level);
	const Protocol::ZoneLevels zones{ .saved = true, .zones = { { CAVE, 12 }, { CAVE + 1, 1000 } } };
	CHECK(Protocol::DecodeZoneLevels(Protocol::Encode(zones)) == zones);
	const Protocol::Rolls rolls{ { RolledAs(GUARD, STRONG, 3, Protocol::kRollAllFlags), RolledAs(GUARD + 1, 0) } };
	for (const auto type : { MT::kRolls, MT::kSessionRolls }) {
		const auto packet = Protocol::Encode(rolls, type);
		CHECK(Protocol::PeekType(packet) == type);
		CHECK(Protocol::DecodeRolls(packet) == rolls);
	}
}

TEST("roll messages: one cut short, too long, or of what no game has is refused")
{
	const std::vector<std::vector<std::uint8_t>> good{ Protocol::Encode(Protocol::MyLevel{ 40, true }), Protocol::Encode(Protocol::SessionLevelIs{ 24, Rule::kHost }),
		Protocol::Encode(Protocol::ZoneLevels{ .zones = { { CAVE, 12 } } }), Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls) };
	const auto reads = [](std::size_t a_which, const std::vector<std::uint8_t>& a_packet) {
		switch (a_which) {
		case 0:
			return Protocol::DecodeMyLevel(a_packet).has_value();
		case 1:
			return Protocol::DecodeSessionLevel(a_packet).has_value();
		case 2:
			return Protocol::DecodeZoneLevels(a_packet).has_value();
		default:
			return Protocol::DecodeRolls(a_packet).has_value();
		}
	};
	for (std::size_t i = 0; i < good.size(); ++i) {
		CHECK(reads(i, good[i]));
		for (std::size_t size = 1; size < good[i].size(); ++size) {
			CHECK(!reads(i, { good[i].begin(), good[i].begin() + static_cast<std::ptrdiff_t>(size) }));
		}
		auto longer = good[i];
		longer.push_back(0);
		CHECK(!reads(i, longer));
	}
	CHECK(!Protocol::DecodeMyLevel(Protocol::Encode(Protocol::MyLevel{ 0, true })));
	CHECK(!Protocol::DecodeMyLevel(Protocol::Encode(Protocol::MyLevel{ 1001, true })));
	CHECK(!Protocol::DecodeSessionLevel(Protocol::Encode(Protocol::SessionLevelIs{ 24, static_cast<Rule>(4) })));
	CHECK(!Protocol::DecodeZoneLevels(Protocol::Encode(Protocol::ZoneLevels{ .zones = { { 0, 12 } } })));
	CHECK(!Protocol::DecodeZoneLevels(Protocol::Encode(Protocol::ZoneLevels{ .zones = { { CAVE, 0 } } })));
	CHECK(!Protocol::DecodeRolls(Protocol::Encode(Protocol::Rolls{ { RolledAs(0, STRONG) } }, MT::kRolls)));
	CHECK(!Protocol::DecodeRolls(Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG, 0, 0x80) } }, MT::kRolls)));
}

TEST("roll messages: a long list goes in as many messages as it needs, each one datagram, none left out")
{
	std::vector<Roll>                rolls;
	std::vector<Protocol::ZoneLevel> zones;
	for (std::uint32_t i = 1; i <= 300; ++i) {
		rolls.push_back(RolledAs(i, WEAK));
		zones.push_back({ i, 7 });
	}
	std::vector<Roll> back;
	for (const auto& packet : Protocol::RollBatches(rolls, MT::kSessionRolls)) {
		CHECK(packet.size() <= 1200);
		const auto msg = Protocol::DecodeRolls(packet);
		REQUIRE(msg);
		back.insert(back.end(), msg->rolls.begin(), msg->rolls.end());
	}
	CHECK(back == rolls);
	std::size_t zonesBack = 0;
	for (const auto& packet : Protocol::ZoneBatches(zones, true)) {
		const auto msg = Protocol::DecodeZoneLevels(packet);
		REQUIRE(msg);
		CHECK(msg->saved);
		zonesBack += msg->zones.size();
	}
	CHECK(zonesBack == 300);
	CHECK(Protocol::RollBatches({}, MT::kRolls).empty());
}

TEST("roll messages: forms are read in each game's own numbering; what a game lacks is left out, or read as none")
{
	using FormTranslate::Way;
	const auto host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "Mod.esp" }, {});
	const auto guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	std::vector<std::string> session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge{ host, session };
	const FormIds::Mapper guestEdge{ guest, session };
	const auto across = [&](const std::vector<std::uint8_t>& a_packet) {
		const auto sent = FormTranslate::Translate(hostEdge, Way::kToSession, a_packet);
		const auto on = sent.kind == FormTranslate::Result::Kind::kChanged ? sent.packet : a_packet;
		const auto got = FormTranslate::Translate(guestEdge, Way::kToLocal, on);
		return got.kind == FormTranslate::Result::Kind::kChanged ? got.packet : on;
	};
	const Protocol::Rolls rolls{ { RolledAs(0x01000801, WEAK), RolledAs(0x01000802, 0x02000900), RolledAs(0x02000803, WEAK) } };
	const auto            read = Protocol::DecodeRolls(across(Protocol::Encode(rolls, MT::kSessionRolls)));
	REQUIRE(read);
	REQUIRE(read->rolls.size() == 2);  // the reference of Mod.esp is no game's but the host's
	CHECK(read->rolls[0].ref == 0x02000801);
	CHECK(read->rolls[0].pick == WEAK);
	CHECK(read->rolls[1].ref == 0x02000802);
	CHECK(read->rolls[1].pick == 0);  // an enemy the guest lacks: its own roll stands
	const auto zones = Protocol::DecodeZoneLevels(across(Protocol::Encode(Protocol::ZoneLevels{ .zones = { { 0x01000810, 9 }, { 0x02000810, 9 } } })));
	REQUIRE(zones);
	CHECK((zones->zones == std::vector<Protocol::ZoneLevel>{ { 0x02000810, 9 } }));
	CHECK(FormTranslate::CarriesForms(MT::kRolls));
	CHECK(!FormTranslate::CarriesForms(MT::kMyLevel));
}

// ---- the server ----------------------------------------------------------------------------------------------------

TEST("roll server: the session's level follows its players, and every game hears each change")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::MyLevel{ 8, true }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::MyLevel{ 40, true }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = Sent<Protocol::SessionLevelIs>(f, peer, MT::kSessionLevel, Protocol::DecodeSessionLevel);
		REQUIRE(told.size() >= 3);
		CHECK(told.front().level == 0);  // at the welcome: nobody had said theirs
		CHECK(told[told.size() - 2].level == 8);
		CHECK(told.back().level == 24);
	}
	// Said again: no change, no word. One leaves: the other's alone.
	f.fake->Deliver(2, Protocol::Encode(Protocol::MyLevel{ 40, true }));
	REQUIRE(f.fake->Settle());
	CHECK(Sent<Protocol::SessionLevelIs>(f, 1, MT::kSessionLevel, Protocol::DecodeSessionLevel).empty());
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	const auto told = Sent<Protocol::SessionLevelIs>(f, 2, MT::kSessionLevel, Protocol::DecodeSessionLevel);
	REQUIRE(told.size() == 1);
	CHECK(told[0].level == 40);
}

TEST("roll server: what one game rolled goes to the others and to who joins later; another word is answered with the one that stands")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::ZoneLevels{ .zones = { { CAVE, 24 } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	CHECK((RollsIn(Sent<Protocol::Rolls>(f, 2, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, STRONG) }));
	CHECK(f.fake->Take(1).empty());
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, MODDED) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	CHECK((RollsIn(Sent<Protocol::Rolls>(f, 2, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, STRONG) }));
	CHECK(f.fake->Take(1).empty());

	REQUIRE(f.Join(3, Fixture::MakeHello("C")));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(3);
	std::vector<Roll>                rolls;
	std::vector<Protocol::ZoneLevel> zones;
	for (const auto& packet : packets) {
		if (Protocol::PeekType(packet) == MT::kSessionRolls) {
			rolls = Protocol::DecodeRolls(packet)->rolls;
		} else if (Protocol::PeekType(packet) == MT::kZoneLevels) {
			zones = Protocol::DecodeZoneLevels(packet)->zones;
		}
	}
	CHECK((rolls == std::vector<Roll>{ RolledAs(GUARD, STRONG) }));
	CHECK((zones == std::vector<Protocol::ZoneLevel>{ { CAVE, 24 } }));
}

TEST("roll server: a word that takes another's place goes to its sender too, which may have heard the other")
{
	Fixture f{ [] {
		Server::Options o;
		o.hostIdentity = 0x4057;
		return o;
	}() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("B", 0x2222)));
	// B's game can't roll our way, and is first with its own dice; it meets the cave first too. Both words reach the host.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, WEAK, 0, 0) } }, MT::kRolls));
	f.fake->Deliver(2, Protocol::Encode(Protocol::ZoneLevels{ .zones = { { CAVE, 24 } } }));
	REQUIRE(f.fake->Settle());
	CHECK((RollsIn(Sent<Protocol::Rolls>(f, 1, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, WEAK, 0, 0) }));
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		CHECK((RollsIn(Sent<Protocol::Rolls>(f, peer, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, STRONG) }));
	}
	f.fake->Deliver(1, Protocol::Encode(Protocol::ZoneLevels{ .saved = true, .zones = { { CAVE, 12 } } }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = Sent<Protocol::ZoneLevels>(f, peer, MT::kZoneLevels, Protocol::DecodeZoneLevels);
		REQUIRE(told.size() == 1);
		CHECK((told[0].zones == std::vector<Protocol::ZoneLevel>{ { CAVE, 12 } }));
	}
}

TEST("roll server: a levelled NPC's death marks its roll for everyone, and its next life is taken as new")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { { GUARD, 0 }, Protocol::ClaimWhy::kHave } } }));
	Clock(f, 1, 10);
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = { GUARD, 0 } } } }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = RollsIn(Sent<Protocol::Rolls>(f, peer, MT::kSessionRolls, Protocol::DecodeRolls));
		REQUIRE(told.size() == 1);
		CHECK((told[0].flags & Protocol::kRollDead) != 0);
		CHECK(told[0].pick == STRONG);
	}
	Clock(f, 1, 20);
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ { NextOf(WEAK, 1) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	CHECK((RollsIn(Sent<Protocol::Rolls>(f, 1, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, WEAK, 1) }));
}

TEST("roll server: only the host's save says the zones' levels, and a session of nobody's level shares nothing")
{
	{
		Fixture f{ [] {
			Server::Options o;
			o.hostIdentity = 0x4057;
			return o;
		}() };
		f.fake->SetLocal(1);
		const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
		REQUIRE(host);
		REQUIRE(host->hostId == host->playerId);
		REQUIRE(f.Join(2, Fixture::MakeHello("B", 0x2222)));
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(1);
		f.fake->Deliver(2, Protocol::Encode(Protocol::ZoneLevels{ .saved = true, .zones = { { CAVE, 40 } } }));
		REQUIRE(f.fake->Settle());
		CHECK(f.fake->Take(1).empty());
		(void)f.fake->Take(2);
		f.fake->Deliver(1, Protocol::Encode(Protocol::ZoneLevels{ .saved = true, .zones = { { CAVE, 12 } } }));
		REQUIRE(f.fake->Settle());
		const auto told = Sent<Protocol::ZoneLevels>(f, 2, MT::kZoneLevels, Protocol::DecodeZoneLevels);
		REQUIRE(told.size() == 1);
		CHECK((told[0].zones == std::vector<Protocol::ZoneLevel>{ { CAVE, 12 } }));
	}
	Server::Options own;
	own.npcLevel = Rule::kOwn;
	Fixture f{ own };
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::MyLevel{ 40, true }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());
}

// ---- put back after a session --------------------------------------------------------------------------------------

TEST("put back: one a session left above our level is brought back; whoever a respawn would spoil is left as it is")
{
	using RollRules::Facts;
	using RollRules::Judge;
	using RollRules::Verdict;
	const Facts plain{ .listed = true, .sureOfBase = true };
	CHECK(Judge(plain) == Verdict::kPutBack);
	const auto with = [&](bool Facts::* a_fact, bool a_value = true) {
		auto facts = plain;
		facts.*a_fact = a_value;
		return Judge(facts);
	};
	CHECK(with(&Facts::listed, false) == Verdict::kNotListed);
	for (const auto fact : { &Facts::session, &Facts::loading, &Facts::playersCell }) {
		CHECK(with(fact) == Verdict::kNotNow);
	}
	CHECK(with(&Facts::dead) == Verdict::kForget);
	CHECK(with(&Facts::sureOfBase, false) == Verdict::kLeft);
	for (const auto fact : { &Facts::touched, &Facts::disabled, &Facts::special, &Facts::alias, &Facts::companion, &Facts::liked, &Facts::elsewhere }) {
		CHECK(with(fact) == Verdict::kLeft);
	}
	// A dead one in a session is not forgotten on what may be another's word: not now.
	auto facts = plain;
	facts.dead = facts.session = true;
	CHECK(Judge(facts) == Verdict::kNotNow);
}

TEST("put back: the list holds each NPC once, knows who our player touched, and takes no more than its size")
{
	RollRules::PutBacks list;
	CHECK(list.After(0) == 0);
	CHECK(list.Add(GUARD));
	list.Touch(GUARD);
	list.Touch(GUARD + 9);  // not on it
	CHECK(list.Add(GUARD));
	CHECK(list.Size() == 1);
	CHECK(list.Of(GUARD)->touched);
	CHECK(!list.Of(GUARD + 9));
	CHECK(list.Add(GUARD + 1));
	CHECK(list.After(0) == GUARD);
	CHECK(list.After(GUARD) == GUARD + 1);
	CHECK(list.After(GUARD + 1) == GUARD);  // round again
	CHECK(list.Erase(GUARD));
	CHECK(!list.Erase(GUARD));
	CHECK(list.Add(GUARD));
	CHECK(!list.Of(GUARD)->touched);  // another roll of it: what was done to the one before is over
	list.Clear();
	for (std::uint32_t i = 1; i <= RollRules::MAX_PUT_BACK; ++i) {
		REQUIRE(list.Add(i));
	}
	CHECK(!list.Add(0x99999));
	CHECK(list.Add(1));
	CHECK(list.Size() == RollRules::MAX_PUT_BACK);
}

namespace
{
	std::string PluginOf(const std::vector<std::string>& a_full, const std::vector<std::string>& a_light, std::uint32_t a_ref)
	{
		const auto  place = FormIds::PlaceOf(a_ref);
		const auto& names = place && place->light ? a_light : a_full;
		return place && place->index < names.size() ? names[place->index] : std::string{};
	}

	std::uint32_t FormOf(const std::vector<std::string>& a_full, const std::vector<std::string>& a_light, const std::string& a_plugin, std::uint32_t a_number)
	{
		if (const auto at = std::ranges::find(a_full, a_plugin); at != a_full.end()) {
			return static_cast<std::uint32_t>(at - a_full.begin()) << 24 | a_number;
		}
		if (const auto at = std::ranges::find(a_light, a_plugin); at != a_light.end()) {
			return 0xFE000000 | static_cast<std::uint32_t>(at - a_light.begin()) << 12 | a_number;
		}
		return 0;
	}
}

TEST("put back: the co-save names the same NPCs in a changed load order, and lets go those of a plugin that is gone")
{
	const std::vector<std::string> before{ "Skyrim.esm", "A.esp", "B.esp" };
	const std::vector<std::string> lightBefore{ "L1.esl", "L2.esl" };
	const std::vector<std::string> after{ "Skyrim.esm", "New.esp", "B.esp" };
	const std::vector<std::string> lightAfter{ "L2.esl" };
	const std::vector<RollRules::Harder> list{ { 0x0001A66B, false }, { 0x01000801, true }, { 0x02000802, true }, { 0xFE001803, false }, { 0xFF000900, false }, { 0x07000001, false } };
	const auto bytes = RollRules::WritePutBacks(list, [&](std::uint32_t a_ref) { return PluginOf(before, lightBefore, a_ref); });
	const auto read = [&](const std::vector<std::string>& a_full, const std::vector<std::string>& a_light) {
		return RollRules::ReadPutBacks(bytes, [&](const std::string& a_plugin, std::uint32_t a_number) { return FormOf(a_full, a_light, a_plugin, a_number); });
	};
	const auto same = read(before, lightBefore);
	REQUIRE(same);
	// All but the runtime one and the one of no plugin.
	CHECK((same->list == std::vector<RollRules::Harder>{ list[0], list[1], list[2], list[3] }));
	CHECK(same->gone == 0);
	const auto moved = read(after, lightAfter);
	REQUIRE(moved);
	CHECK((moved->list == std::vector<RollRules::Harder>{ { 0x0001A66B, false }, { 0x02000802, true }, { 0xFE000803, false } }));
	CHECK(moved->gone == 1);
}

TEST("put back: a list in the co-save that this mod did not write is refused whole, whatever is wrong with it")
{
	const auto plugin = [](std::uint32_t) { return std::string{ "A.esp" }; };
	const auto form = [](const std::string&, std::uint32_t a_number) { return a_number; };
	const auto good = RollRules::WritePutBacks({ { 0x801, true }, { 0x802, false } }, plugin);
	REQUIRE(RollRules::ReadPutBacks(good, form));
	CHECK(RollRules::ReadPutBacks(good, form)->list.size() == 2);
	for (std::size_t size = 0; size < good.size(); ++size) {
		CHECK(!RollRules::ReadPutBacks(std::span{ good }.first(size), form));
	}
	auto longer = good;
	longer.push_back(0);
	CHECK(!RollRules::ReadPutBacks(longer, form));
	const auto changed = [&](std::size_t a_at, std::uint8_t a_value) {
		auto bytes = good;
		bytes[a_at] = a_value;
		return RollRules::ReadPutBacks(bytes, form).has_value();
	};
	// U16 1 plugin, U16 5, "A.esp", U32 2 entries at 9, then U16 plugin at 13, U32 number at 15, U8 touched at 19.
	CHECK(changed(4, 'B'));
	CHECK(!changed(0, 2));      // more plugins than there are
	CHECK(!changed(2, 0));      // a name of none
	CHECK(!changed(3, 0xFF));   // a name longer than any
	CHECK(!changed(9, 3));      // more entries
	CHECK(!changed(12, 0x80));  // far more
	CHECK(!changed(13, 1));     // a plugin that is not listed
	CHECK(!changed(18, 1));     // a number no plugin gives
	CHECK(!changed(19, 2));
	CHECK(!RollRules::ReadPutBacks(std::vector<std::uint8_t>(RollRules::MAX_PUT_BACK_BYTES + 1), form));
	// The most the list holds is written and read back.
	std::vector<RollRules::Harder> many;
	for (std::uint32_t i = 1; i <= RollRules::MAX_PUT_BACK + 10; ++i) {
		many.push_back({ i, false });
	}
	const auto full = RollRules::ReadPutBacks(RollRules::WritePutBacks(many, plugin), form);
	REQUIRE(full);
	CHECK(full->list.size() == RollRules::MAX_PUT_BACK);
}

// ---- finding the calls to hook -------------------------------------------------------------------------------------

TEST("hook target: a function's calls are found by what they call, wherever they stand")
{
	constexpr std::uintptr_t  BASE = 0x1401E9530;
	constexpr std::uintptr_t  WANTED = 0x140300B90;
	std::vector<std::uint8_t> code(64, 0x90);
	const auto                call = [&](std::size_t a_at, std::uintptr_t a_target) {
		const auto rel = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::intptr_t>(a_target) - static_cast<std::intptr_t>(BASE + a_at + 5)));
		code[a_at] = 0xE8;
		for (std::size_t i = 0; i < 4; ++i) {
			code[a_at + 1 + i] = static_cast<std::uint8_t>(rel >> (8 * i));
		}
	};
	const auto find = [&] { return HookTarget::FindCalls(BASE, code, [&](std::uintptr_t a_target) { return a_target == WANTED; }); };
	CHECK(find().empty());
	call(7, WANTED);
	call(20, 0x140111111);
	call(59, WANTED);  // the last five bytes
	CHECK((find() == std::vector<std::size_t>{ 7, 59 }));
	code[6] = 0xE8;  // a byte before that only looks like a call
	CHECK((find() == std::vector<std::size_t>{ 7, 59 }));
}

TEST("hook target: the calls hooked are the ones that were read: all the game's, or with other plugins' hooks making up the number")
{
	using HookTarget::ChooseCalls;
	using Calls = std::vector<std::size_t>;
	CHECK((ChooseCalls({ 5, 9, 40 }, {}, 3) == Calls{ 5, 9, 40 }));
	CHECK((ChooseCalls({ 5, 9, 40 }, { 70 }, 3) == Calls{ 5, 9, 40 }));  // another plugin's call elsewhere in it is not ours
	CHECK((ChooseCalls({ 5, 40 }, { 9 }, 3) == Calls{ 5, 9, 40 }));      // one of them is hooked already: chained
	CHECK((ChooseCalls({}, { 9 }, 1) == Calls{ 9 }));
	CHECK(ChooseCalls({ 5 }, {}, 3).empty());
	CHECK(ChooseCalls({ 5, 9, 40, 50 }, {}, 3).empty());
	CHECK(ChooseCalls({ 5 }, { 9 }, 3).empty());
	CHECK(ChooseCalls({}, {}, 1).empty());
}

TEST("hook target: an entry another plugin made a jump is read through, near or far")
{
	constexpr std::uintptr_t SITE = 0x1401DD3B0;
	const auto               read = [](std::uintptr_t a_at) { return a_at == SITE + 6 + 0x10 ? std::uintptr_t{ 0x7FF812345678 } : std::uintptr_t{ 0 }; };
	CHECK(HookTarget::JumpTarget(SITE, { 0xE9, 0x20, 0, 0, 0, 0x90 }, read) == SITE + 5 + 0x20);
	CHECK(HookTarget::JumpTarget(SITE, { 0xFF, 0x25, 0x10, 0, 0, 0 }, read) == 0x7FF812345678);
	CHECK(HookTarget::JumpTarget(SITE, { 0x8B, 0x41, 0x08, 0x44, 0x0F, 0xB7 }, read) == 0);
	CHECK(HookTarget::JumpTarget(SITE, { 0xFF, 0x15, 0x10, 0, 0, 0 }, read) == 0);  // a call, no jump
}

// ---- which life ----------------------------------------------------------------------------------------------------

TEST("shared rolls: a life that begins after a death is told once, rolled here or heard, and a body of the one before stays of that one")
{
	using Begun = RollRules::Book::Begun;
	const auto deadIn = [](std::uint32_t a_life) { return RolledAs(GUARD, STRONG, a_life, Protocol::kRollOurWay | Protocol::kRollDead); };
	// The game whose cell brings it back.
	auto book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, STRONG, 0);
	CHECK(book.TakeBegun().empty());  // its first life
	book.Said(deadIn(0));
	CHECK(book.TakeBegun().empty());
	CHECK(book.LifeHere(GUARD, true) == 0);
	book.Rolled(GUARD, LIST_NPC, WEAK, 1);
	CHECK((book.TakeBegun() == std::vector<Begun>{ { GUARD, 1, true } }));
	CHECK(book.TakeBegun().empty());
	CHECK(book.LifeHere(GUARD, false) == 1);
	CHECK(book.LifeHere(GUARD, true) == 1);  // killed here a moment ago, not said yet

	// A friend's game that has the old body still.
	auto theirs = GameIn(SESSION, 24);
	theirs.Rolled(GUARD, LIST_NPC, STRONG, 0);
	theirs.Said(deadIn(0));
	CHECK(!theirs.Back(GUARD));
	theirs.Said(RolledAs(GUARD, WEAK, 1));
	CHECK((theirs.TakeBegun() == std::vector<Begun>{ { GUARD, 1, false } }));
	CHECK(theirs.Back(GUARD));
	CHECK(theirs.Life(GUARD) == 1);
	CHECK(theirs.LifeHere(GUARD, true) == 0);
	theirs.Said(deadIn(1));
	CHECK(theirs.LifeHere(GUARD, true) == 0);  // killed again elsewhere: not what lies here
	CHECK(!theirs.Back(GUARD));

	// Nothing known since a load: a body is of the life the session has dead, or of the one before the life it lives.
	auto loaded = GameIn(SESSION, 24);
	loaded.Said(RolledAs(GUARD, WEAK, 1));
	CHECK(loaded.LifeHere(GUARD, true) == 0);
	CHECK(loaded.LifeHere(GUARD, false) == 1);
	loaded.Said(deadIn(1));
	CHECK(loaded.LifeHere(GUARD, true) == 1);
	CHECK(loaded.LifeHere(GUARD + 1, true) == 0);  // one with no roll
	CHECK(!loaded.Back(GUARD + 1));
}

TEST("shared rolls: an old body raised to show the session's next life dies as that one, and its cell brings the life after")
{
	const auto deadIn = [](std::uint32_t a_life) { return RolledAs(GUARD, STRONG, a_life, Protocol::kRollOurWay | Protocol::kRollDead); };
	auto       book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, STRONG, 0);
	book.Said(deadIn(0));
	book.Said(RolledAs(GUARD, WEAK, 1));
	CHECK(book.Alive(GUARD) == 1);
	CHECK(book.LifeHere(GUARD, true) == 1);
	book.Said(deadIn(1));
	book.Died(GUARD, 1, 0, false);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, LONG_DEAD)->life == 2);
	book.ForgetWorld();
	CHECK(book.LifeHere(GUARD, true) == 1);
	// Seen alive while the session has it dead (it is killed for that): no word on what it is.
	auto other = GameIn(SESSION, 24);
	other.Rolled(GUARD, LIST_NPC, STRONG, 0);
	other.Said(deadIn(1));
	CHECK(other.Alive(GUARD) == 1);
	CHECK(other.LifeHere(GUARD, true) == 0);
}

TEST("roll server: the next life of a dead one ends its death in every book: a joiner hears no death, a late one kills nothing, and the old body's runner holds it no more")
{
	Fixture                f;
	const Protocol::NpcKey guard{ GUARD, 0 };
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	const auto forget = [&] {
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(1);
		(void)f.fake->Take(2);
	};
	const auto died = [&](PeerId a_from, std::uint32_t a_life) { f.fake->Deliver(a_from, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .life = a_life } } })); };
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
	Clock(f, 1, 10);
	died(1, 0);
	Clock(f, 1, 20);
	forget();

	// B's cell brings it back, while A stands by the old body and runs it still.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ { NextOf(WEAK, 1) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto owners = Sent<Protocol::NpcOwners>(f, peer, MT::kNpcOwners, Protocol::DecodeNpcOwners);
		REQUIRE(owners.size() == 1);
		CHECK((owners[0].owners == std::vector<Protocol::NpcOwner>{ { guard, 0 } }));
	}
	// A's death of it comes again, late: of the one before, whoever runs it.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
	forget();
	died(1, 0);
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());

	REQUIRE(f.Join(3, Fixture::MakeHello("C")));
	REQUIRE(f.fake->Settle());
	bool rolled = false;
	for (const auto& packet : f.fake->Take(3)) {
		CHECK(Protocol::PeekType(packet) != MT::kNpcDeaths);
		if (Protocol::PeekType(packet) == MT::kSessionRolls) {
			rolled = true;
			CHECK((Protocol::DecodeRolls(packet)->rolls == std::vector<Roll>{ RolledAs(GUARD, WEAK, 1) }));
		}
	}
	CHECK(rolled);

	// It dies in its own turn.
	forget();
	died(1, 1);
	REQUIRE(f.fake->Settle());
	const auto told = Sent<Protocol::NpcDeaths>(f, 2, MT::kNpcDeaths, Protocol::DecodeNpcDeaths);
	REQUIRE(told.size() == 1);
	CHECK((told[0].deaths == std::vector<Protocol::NpcDeath>{ { .key = guard, .life = 1 } }));
	REQUIRE(f.Join(4, Fixture::MakeHello("D")));
	REQUIRE(f.fake->Settle());
	std::size_t deaths = 0;
	for (const auto& packet : f.fake->Take(4)) {
		if (Protocol::PeekType(packet) == MT::kNpcDeaths) {
			deaths += Protocol::DecodeNpcDeaths(packet)->deaths.size();
		}
	}
	CHECK(deaths == 1);
}

TEST("roll server: a roll that begins no life leaves the dead dead: of the life that ended, or two ahead")
{
	Fixture                f;
	const Protocol::NpcKey guard{ GUARD, 0 };
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
	// A life no game has said is the session's own one.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .life = 7 } } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, WEAK, 0), RolledAs(GUARD, WEAK, 2) } }, MT::kRolls));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("C")));
	REQUIRE(f.fake->Settle());
	const auto told = Sent<Protocol::NpcDeaths>(f, 3, MT::kNpcDeaths, Protocol::DecodeNpcDeaths);
	REQUIRE(told.size() == 1);
	CHECK((told[0].deaths == std::vector<Protocol::NpcDeath>{ { .key = guard, .life = 0 } }));
}

TEST("roll server: where the last life's body lay is no word of the next one's body")
{
	const Protocol::NpcKey guard{ GUARD, 0 };
	Protocol::Body         body{ .key = guard, .kind = Protocol::BodyKind::kRest, .cell = 0x3C, .x = 1, .y = 2, .z = 3 };
	body.bones = { { .name = 7, .x = 1, .y = 2, .z = 3 } };
	const auto kept = [&](bool a_cameBack) {
		Fixture f;
		REQUIRE(f.Join(1, Fixture::MakeHello("A")));
		f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
		Clock(f, 1, 10);
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard } } }));
		f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { body } }));
		if (a_cameBack) {
			Clock(f, 1, 20);
			f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { NextOf(WEAK, 1) } }, MT::kRolls));
			f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .life = 1 } } }));
			f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { body } }));  // the old one's rest, late: both are dead by now
		}
		REQUIRE(f.fake->Settle());
		REQUIRE(f.Join(2, Fixture::MakeHello("B")));
		REQUIRE(f.fake->Settle());
		std::size_t bodies = 0;
		for (const auto& packet : f.fake->Take(2)) {
			bodies += Protocol::PeekType(packet) == MT::kBodies ? Protocol::DecodeBodies(packet)->bodies.size() : 0;
		}
		return bodies;
	};
	CHECK(kept(false) == 1);
	CHECK(kept(true) == 0);
}

// ---- a young death stands ------------------------------------------------------------------------------------------

TEST("lives: a death's age, a roll's wait and day, and whose life a body is read back as they were written")
{
	const Protocol::NpcKey    guard{ GUARD, 0 };
	const Protocol::NpcDeaths deaths{ .deaths = { { .key = guard, .life = 2, .ago = 700 } } };
	CHECK(Protocol::DecodeNpcDeaths(Protocol::Encode(deaths)) == deaths);
	const Protocol::Rolls rolls{ .rolls = { NextOf(WEAK, 2, 720), RolledAs(GUARD + 1, WEAK) }, .day = 401.5f };
	CHECK(Protocol::DecodeRolls(Protocol::Encode(rolls, MT::kRolls)) == rolls);
	CHECK(!Protocol::DecodeRolls(Protocol::Encode(Protocol::Rolls{ .rolls = rolls.rolls, .day = -1 }, MT::kRolls)));
	const Protocol::NpcUp up{ .player = 1, .key = guard, .what = Protocol::UpWhat::kUp, .share = 0.5f, .life = 2 };
	CHECK(Protocol::DecodeNpcUp(Protocol::Encode(up)) == up);
	Protocol::Bodies bodies{ .bodies = { { .key = guard, .kind = Protocol::BodyKind::kFall, .cell = 0x3C, .life = 2 } } };
	CHECK(Protocol::DecodeBodies(Protocol::Encode(bodies)) == bodies);
}

TEST("shared rolls: a cell brings one back only once it has been dead in the session as long as the engine waits; till then it is the one that died")
{
	using RollRules::Waits;
	const auto dead = RolledAs(GUARD, STRONG, 1, Protocol::kRollOurWay | Protocol::kRollDead);
	// Killed at hour 1000 of our calendar, whatever year the session's says.
	const auto life = [&](const Waits& a_waits, bool a_ours = false, bool a_knowsWhen = true) {
		auto book = GameIn(SESSION, 24);
		book.Said(dead);
		book.Stands(GUARD);
		if (a_knowsWhen) {
			book.Died(GUARD, 1, 1000, a_ours);
		}
		const auto plan = book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, a_waits);
		CHECK((plan->wait != Protocol::WAIT_UNKNOWN) == (plan->life == 2));
		CHECK(plan->pick == (plan->life == 2 ? 0 : STRONG));
		book.Rolled(GUARD, LIST_NPC, STRONG, plan->life);
		CHECK(book.TakeBegun().size() == (plan->life == 2 ? 1u : 0u));  // the body of the life the session has dead begins none
		return plan->life;
	};
	CHECK(life({ .hour = 1001, .ours = 240, .longest = 240 }) == 1);  // our own save killed it long ago; the session an hour ago
	CHECK(life({ .hour = 1239, .ours = 240, .longest = 240 }) == 1);
	CHECK(life({ .hour = 1240, .ours = 240, .longest = 240 }) == 2);
	CHECK(life({ .hour = 900, .ours = 240, .longest = 240 }) == 1);   // an older save of ours loaded since
	// Another's death: their world may have the place cleared and ours not.
	CHECK(life({ .hour = 1300, .ours = 240, .longest = 720 }) == 1);
	CHECK(life({ .hour = 1720, .ours = 240, .longest = 720 }) == 2);
	// Our own, or the host's world: as this world waits.
	CHECK(life({ .hour = 1300, .ours = 240, .longest = 720 }, true) == 2);
	CHECK(life({ .hour = 1300, .ours = 240, .longest = 720, .hosting = true }) == 2);
	CHECK(life({ .hour = 1300, .ours = 720, .longest = 720, .hosting = true }) == 1);
	// Nobody knows the wait, or when it died.
	CHECK(life({ .hour = 99999 }) == 1);
	CHECK(life({ .hour = 99999, .ours = 240, .longest = 240 }, false, false) == 1);
	CHECK(life({ .hour = 1000, .ours = 0, .longest = 0 }) == 2);      // a mod that has them back at once

	// Raised since (it lives in the session): no death to end.
	auto book = GameIn(SESSION, 24);
	book.Said(dead);
	book.Stands(GUARD);
	book.Died(GUARD, 1, 1000, false);
	book.Lives(GUARD);
	CHECK(book.For(GUARD, KeyOf(GUARD), {}, GAME, true, true, { .hour = 9000, .ours = 240, .longest = 240 })->life == 1);
}

TEST("shared rolls: a life the server did not take is over here too, before anyone is told it began")
{
	const auto dead = RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead);
	auto       book = GameIn(SESSION, 24);
	book.Rolled(GUARD, LIST_NPC, STRONG, 0);
	book.Said(dead);
	book.Rolled(GUARD, LIST_NPC, WEAK, 1);
	book.Said(dead);  // the answer
	CHECK(book.TakeBegun().empty());
	CHECK(book.Life(GUARD) == 0);
	CHECK(!book.Back(GUARD));
	CHECK(book.LifeHere(GUARD, true) == 0);
}

TEST("session days: the owner's waits and sleeps count, another owner goes on from there, and a friend's own calendar counts for nothing")
{
	DeathAge::SessionDays days;
	CHECK(!days.Now());
	CHECK(!days.Of(1, 5));
	days.Heard(1, 10);
	CHECK(days.Now() == 10.0);
	days.Heard(1, 11);  // slept
	CHECK(days.Now() == 11.0);
	CHECK(days.Of(1, 30) == 30.0);  // a journey its clock has not said yet
	CHECK(days.Of(1, 0) == 11.0);
	CHECK(days.Of(2, 400) == 11.0);
	days.Heard(2, 400);  // the owner left: the next one is a year ahead
	CHECK(days.Now() == 11.0);
	days.Heard(2, 401.5);
	CHECK(days.Now() == 12.5);
	CHECK(days.Of(2, 402) == 13.0);
	days.Heard(1, 12);
	CHECK(days.Now() == 12.5);
	days.Heard(1, 9);  // an older save of theirs
	CHECK(days.Now() == 9.5);

	CHECK(DeathAge::Outlived(240, 240));
	CHECK(!DeathAge::Outlived(239.9, 240));
	CHECK(!DeathAge::Outlived(1e9, Protocol::WAIT_UNKNOWN));
}

TEST("roll server: a dungeon cleared a minute ago stays so when a friend walks in whose own save cleared it long ago; it fills again when its time is up")
{
	Fixture                f;
	const Protocol::NpcKey guard{ GUARD, 0 };
	REQUIRE(f.Join(1, Fixture::MakeHello("A")));
	REQUIRE(f.Join(2, Fixture::MakeHello("B")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
	Clock(f, 1, 10);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard } } }));
	const auto forget = [&] {
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(1);
		(void)f.fake->Take(2);
	};
	forget();
	// B's calendar is a year ahead, and says so.
	const auto roll = [&](std::uint32_t a_wait, float a_day) { f.fake->Deliver(2, Protocol::Encode(Protocol::Rolls{ .rolls = { NextOf(WEAK, 1, a_wait) }, .day = a_day }, MT::kRolls)); };
	const auto stands = [&](std::uint32_t a_ago) {
		REQUIRE(f.fake->Settle());
		CHECK(f.fake->Take(1).empty());  // nobody else hears of it
		bool answered = false;
		bool dead = false;
		for (const auto& packet : f.fake->Take(2)) {
			if (Protocol::PeekType(packet) == MT::kSessionRolls) {
				answered = true;
				CHECK((Protocol::DecodeRolls(packet)->rolls == std::vector<Roll>{ RolledAs(GUARD, STRONG, 0, Protocol::kRollOurWay | Protocol::kRollDead) }));
			} else if (Protocol::PeekType(packet) == MT::kNpcDeaths) {
				dead = true;
				CHECK((Protocol::DecodeNpcDeaths(packet)->deaths == std::vector<Protocol::NpcDeath>{ { .key = guard, .ago = a_ago } }));
			}
		}
		CHECK(answered);
		CHECK(dead);
	};
	roll(240, 375);
	stands(0);
	Clock(f, 2, 400);  // not the session's clock
	roll(240, 400);
	stands(0);
	// They sleep and wait together: the owner's clock moves on.
	Clock(f, 1, 19.5f);
	forget();
	roll(240, 384.5f);
	stands(228);
	roll(Protocol::WAIT_UNKNOWN, 384.5f);
	stands(228);
	Clock(f, 1, 20);
	forget();
	roll(720, 385);  // B's world waits longer
	stands(240);
	roll(240, 385);
	REQUIRE(f.fake->Settle());
	CHECK((RollsIn(Sent<Protocol::Rolls>(f, 1, MT::kSessionRolls, Protocol::DecodeRolls)) == std::vector<Roll>{ RolledAs(GUARD, WEAK, 1) }));
}

TEST("roll server: with no clock heard yet a death stands; the owner's own day counts though their clock has not said it")
{
	for (const bool clock : { false, true }) {
		Fixture                f;
		const Protocol::NpcKey guard{ GUARD, 0 };
		REQUIRE(f.Join(1, Fixture::MakeHello("A")));
		REQUIRE(f.Join(2, Fixture::MakeHello("B")));
		f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
		if (clock) {
			Clock(f, 1, 10);
		}
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard } } }));
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(2);
		// A travels for ten days and more, and rolls as the cell loads.
		f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ .rolls = { NextOf(WEAK, 1) }, .day = 21 }, MT::kRolls));
		REQUIRE(f.fake->Settle());
		CHECK(RollsIn(Sent<Protocol::Rolls>(f, 2, MT::kSessionRolls, Protocol::DecodeRolls)).size() == (clock ? 1u : 0u));
	}
}

TEST("npc fates: a body the host's save had is as old as that world says; no word makes a death younger, or one of another life")
{
	NpcFates::Book         book;
	const Protocol::NpcKey guard{ GUARD, 0 };
	CHECK(!book.DiedBefore({ .key = guard }, 1));
	CHECK(book.Died(2, 2, { .key = guard }, {}, 0, 100.0) == NpcFates::Death::kNew);
	CHECK(!book.MayEnd(guard, 1, 100.5, 240));
	CHECK(!book.DiedBefore({ .key = guard, .life = 1 }, 50));
	CHECK(book.DiedBefore({ .key = guard }, 95));
	CHECK(book.DiedBefore({ .key = guard }, 99));
	CHECK(book.DeathOf(guard, 100.0)->ago == 120);
	CHECK(book.Dead(100.0)[0].ago == 120);
	CHECK(!book.MayEnd(guard, 1, 104.9, 240));
	CHECK(book.MayEnd(guard, 1, 105.0, 240));
	CHECK(!book.MayEnd(guard, 0, 105.0, 240));
	CHECK(!book.MayEnd(guard, 1, std::nullopt, 240));
	NpcFates::Book undated;
	CHECK(undated.Died(2, 2, { .key = guard }, {}, 0) == NpcFates::Death::kNew);
	CHECK(!undated.MayEnd(guard, 1, 9000.0, 240));
}

TEST("roll server: only the host's game says how long ago one died; a friend's word of it is as old as the session's")
{
	for (const bool host : { true, false }) {
		Server::Options o;
		o.hostIdentity = host ? 0x4057 : 0;
		Fixture                f{ o };
		f.fake->SetLocal(1);
		const Protocol::NpcKey guard{ GUARD, 0 };
		REQUIRE(f.Join(1, Fixture::MakeHello("A", 0x4057)));
		REQUIRE(f.Join(2, Fixture::MakeHello("B")));
		f.fake->Deliver(2, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
		Clock(f, 1, 100);
		f.fake->Deliver(2, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .ago = 500 } } }));
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .ago = 120 } } }));
		REQUIRE(f.fake->Settle());
		REQUIRE(f.Join(3, Fixture::MakeHello("C")));
		REQUIRE(f.fake->Settle());
		const auto told = Sent<Protocol::NpcDeaths>(f, 3, MT::kNpcDeaths, Protocol::DecodeNpcDeaths);
		REQUIRE(told.size() == 1);
		CHECK(told[0].deaths[0].ago == (host ? 120u : 0u));
	}
}

TEST("roll server: a raised body is of its own life: up for all while that one is the last, its caster's alone once the next began")
{
	using Protocol::NpcUp;
	using What = Protocol::UpWhat;
	const Protocol::NpcKey guard{ GUARD, 0 };
	const auto             ups = [](Fixture& a_f, PeerId a_peer) {
        auto out = Sent<NpcUp>(a_f, a_peer, MT::kNpcUp, Protocol::DecodeNpcUp);
        std::erase_if(out, [](const NpcUp& a_up) { return a_up.what == What::kReads; });
        return out;
	};
	// Up before its next life, whoever's cell brings that.
	for (const PeerId roller : { 1u, 2u }) {
		Fixture f;
		for (const PeerId peer : { 1u, 2u, 3u }) {
			REQUIRE(f.Join(peer, Fixture::MakeHello(std::string(1, static_cast<char>('A' + peer)))));
			f.fake->Deliver(peer, Protocol::Encode(NpcUp{}));
		}
		f.fake->Deliver(1, Protocol::Encode(Protocol::Rolls{ { RolledAs(GUARD, STRONG) } }, MT::kRolls));
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kHave } } }));
		Clock(f, 1, 10);
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard } } }));
		f.fake->Deliver(1, Protocol::Encode(NpcUp{ .key = guard, .what = What::kUp }));
		REQUIRE(f.fake->Settle());
		CHECK(ups(f, 3).size() == 1);
		(void)f.fake->Take(1);
		(void)f.fake->Take(2);
		Clock(f, 1, 20);
		f.fake->Deliver(roller, Protocol::Encode(Protocol::Rolls{ { NextOf(WEAK, 1) } }, MT::kRolls));
		REQUIRE(f.fake->Settle());
		const auto caster = ups(f, 1);
		CHECK(caster.size() == (roller == 1 ? 0u : 1u));
		CHECK((roller == 1 || caster[0].what == What::kLives));
		for (const PeerId peer : { 2u, 3u }) {
			const auto told = ups(f, peer);
			REQUIRE(told.size() == 1);
			CHECK(told[0].what == What::kDown);
		}
		// Said again, with nobody running the new one, and with the new one dead: still the old body.
		f.fake->Deliver(1, Protocol::Encode(NpcUp{ .key = guard, .what = What::kUp }));
		f.fake->Deliver(roller, Protocol::Encode(Protocol::NpcClaims{ .claims = { { guard, Protocol::ClaimWhy::kFight } } }));
		f.fake->Deliver(roller, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = guard, .life = 1 } } }));
		f.fake->Deliver(1, Protocol::Encode(NpcUp{ .key = guard, .what = What::kUp }));
		REQUIRE(f.fake->Settle());
		CHECK(ups(f, 3).empty());
		const auto answers = ups(f, 1);
		REQUIRE(answers.size() == 2);
		CHECK(answers[0].what == What::kLives);
		CHECK(answers[1].what == What::kLives);
		// The new one's own body is raised as any.
		f.fake->Deliver(roller, Protocol::Encode(NpcUp{ .key = guard, .what = What::kUp, .life = 1 }));
		REQUIRE(f.fake->Settle());
		const auto raised = ups(f, 3);
		REQUIRE(raised.size() == 1);
		CHECK(raised[0].what == What::kUp);
		CHECK(raised[0].life == 1);
	}
}

TEST("hooks: a call known by the one after it is found wherever the version has it, and only that one")
{
	// A function at 0x1000 that calls 0x5000 twice: once before 0x6000, once before 0x7000 (the one wanted).
	std::vector<std::uint8_t> code(0x80, 0x90);
	const auto call = [&](std::size_t a_at, std::uint32_t a_target) {
		const auto rel = a_target - static_cast<std::uint32_t>(0x1000 + a_at + 5);
		code[a_at] = 0xE8;
		for (std::size_t i = 0; i < 4; ++i) {
			code[a_at + 1 + i] = static_cast<std::uint8_t>(rel >> (8 * i));
		}
	};
	call(0x08, 0x5000);
	call(0x10, 0x6000);
	call(0x41, 0x5000);
	call(0x49, 0x7000);
	CHECK(HookTarget::FindCallsBefore(0x1000, code, 0x5000, 0x7000, 0x20) == std::vector<std::size_t>{ 0x41 });
	CHECK(HookTarget::FindCallsBefore(0x1000, code, 0x5000, 0x6000, 0x20) == std::vector<std::size_t>{ 0x08 });
	CHECK(HookTarget::FindCallsBefore(0x1000, code, 0x5000, 0x7000, 0x04).empty());  // too far on
	CHECK(HookTarget::FindCallsBefore(0x1000, code, 0x5000, 0x8000, 0x20).empty());  // not called at all
	CHECK(HookTarget::FindCallsBefore(0x1000, code, 0x7000, 0x5000, 0x20).empty());  // before it, not after
}
