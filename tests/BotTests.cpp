#include "Test.h"

#include "SourceTree.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <sstream>

#include "../bot/Motion.h"
#include "../bot/NpcWatch.h"
#include "../bot/Replay.h"
#include "../bot/Script.h"

// SkyrimCoopBot, the fast lane's fake friend: its recordings (bot/Replay.h), its scripts and flags (bot/Script.h) and
// how it moves (bot/Motion.h).

TEST("bot replay: a recording reads, short lines keeping the fields before")
{
	const auto p = Replay::Parse(
		"# a short walk\n"
		"0 100 200 300 90 150 4 64 -5\r\n"
		"\n"
		"33 110.5 200 300   # moved on x\n"
		"66,120,200,300,95,370,18\n");
	CHECK(p.error.empty());
	REQUIRE(p.samples.size() == 3);
	CHECK((p.samples[0] == Replay::Sample{ 0, 100, 200, 300, 90, 150, 0x04, 64, -5 }));
	CHECK((p.samples[1] == Replay::Sample{ 33, 110.5f, 200, 300, 90, 150, 0x04, 64, -5 }));
	CHECK((p.samples[2] == Replay::Sample{ 66, 120, 200, 300, 95, 370, 0x18, 64, -5 }));
}

TEST("bot replay: a wrong line refuses the whole recording, saying where")
{
	CHECK(Replay::Parse("0 1 2\n").error == "line 1: wants <ms> <x> <y> <z> [heading] [speed] [flags] [direction] [pitch]");
	CHECK(Replay::Parse("0 1 2 3 4 5 6 7 8 9\n").error == "line 1: wants <ms> <x> <y> <z> [heading] [speed] [flags] [direction] [pitch]");
	CHECK(Replay::Parse("0 1 2 3\n10 1 two 3\n").error == "line 2: a field is not a number");
	CHECK(Replay::Parse("0 1 2 3\n10 1 2 3\n5 1 2 3\n").error == "line 3: its time is before the line before's");
	CHECK(Replay::Parse("0 1 2 3 0 0 100\n").error == "line 1: a field is not a number");  // flags past 8 bits
	CHECK(Replay::Parse("0 1 2 3 0 0 0 256\n").error == "line 1: a field is not a number");  // a direction past 255
	CHECK(Replay::Parse("0 1 2 nan\n").error == "line 1: a field is not a number");
	CHECK(Replay::Parse("# nothing\n\n").error == "no samples");
	CHECK(Replay::Parse("0 1 2 3\n10 1 two 3\n").samples.empty());
}

TEST("bot replay: the sample sent is the newest whose time has come; a loop starts over")
{
	const auto s = Replay::Parse("0 0 0 0\n100 1 0 0\n200 2 0 0\n").samples;
	CHECK(Replay::At(s, 0, false)->x == 0);
	CHECK(Replay::At(s, 99, false)->x == 0);
	CHECK(Replay::At(s, 100, false)->x == 1);
	CHECK(Replay::At(s, 250, false)->x == 2);  // the last holds
	CHECK(Replay::At(s, 201, true)->x == 0);   // round again
	CHECK(Replay::At(s, 301, true)->x == 1);
	CHECK(!Replay::At({}, 0, false));
	CHECK(!Replay::Done(s, 199, false));
	CHECK(Replay::Done(s, 200, false));
	CHECK(!Replay::Done(s, 5000, true));
}

TEST("bot record: a recorded state's line reads back as the same sample, its time across the clock's wrap")
{
	const Replay::Sample s{ 1234, -80352.5f, 89600.25f, 7790, 271.5f, 360, 0x1B, 192, -12 };
	const auto           line = Replay::Format(s);
	CHECK(line == "1234 -80352.5 89600.2 7790.0 271.5 360 1B 192 -12");
	const auto back = Replay::Parse(line);
	REQUIRE(back.samples.size() == 1);
	CHECK(back.samples[0].ms == 1234);
	CHECK(back.samples[0].flags == 0x1B);
	CHECK(back.samples[0].direction == 192);
	CHECK(std::abs(back.samples[0].y - s.y) < 0.1f);
	CHECK(Replay::Since(100, 150) == 50);
	CHECK(Replay::Since(0xFFFFFFF0u, 0x10u) == 0x20u);
}

TEST("bot script: a piece moved near another mechanism names the one used")
{
	const auto p = BotScript::Parse("1 piece 3C7D7 Forward 142F1 by:1C717\n2 piece 3C7D7 on 142F1\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 2);
	CHECK((p.actions[0].ref == 0x3C7D7 && p.actions[0].player == 0x1C717 && p.actions[0].flags == 0 && !p.actions[0].on));
	CHECK(p.actions[1].player == 0);
	CHECK(!BotScript::Parse("1 piece 3C7D7 Forward 142F1 by:0\n").error.empty());
}

TEST("bot script: lines read in time order, + after the line before, each with its words")
{
	const auto p = BotScript::Parse(
		"# a friend that walks, jumps and talks\n"
		"0 goto 10 20 30\n"
		"1.5 jump\n"
		"+0.5 jump 120     # half a second after\n"
		"0.25 sneak on\n"
		"3 talk 0001A66B\n"
		"4 claim 1A66B have\n"
		"5 hit 0x1a66b 25.5 power sneak\n"
		"6 hitplayer 2 1A66B 12FCC 30 1\n"
		"7 swim under\n"
		"8 leave\n"
		"9 rejoin\n"
		"10 lose\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 12);
	using V = BotScript::Verb;
	CHECK(p.actions[0].verb == V::kGoto);
	CHECK((p.actions[0].points == std::vector<BotScript::Point>{ { 10, 20, 30 } }));
	CHECK(p.actions[1].verb == V::kSneak);  // sorted: 0.25 before 1.5
	CHECK(p.actions[1].ms == 250);
	CHECK(p.actions[1].on);
	CHECK(p.actions[2].ms == 1500);
	CHECK(p.actions[2].value == BotScript::JUMP_HEIGHT);
	CHECK(p.actions[3].ms == 2000);
	CHECK(p.actions[3].value == 120.0f);
	CHECK(p.actions[3].text == "jump 120");
	CHECK(p.actions[4].ref == 0x1A66B);
	CHECK(p.actions[5].flags == static_cast<std::uint8_t>(Protocol::ClaimWhy::kHave));
	CHECK(p.actions[6].verb == V::kHit);
	CHECK(p.actions[6].ref == 0x1A66B);
	CHECK(p.actions[6].value == 25.5f);
	CHECK(p.actions[6].flags == (Protocol::kHitPower | Protocol::kHitSneak));
	CHECK(p.actions[7].verb == V::kHitPlayer);
	CHECK(p.actions[7].player == 2);
	CHECK(p.actions[7].ref == 0x1A66B);
	CHECK(p.actions[7].item == 0x12FCC);
	CHECK(p.actions[7].value == 30.0f);
	CHECK(p.actions[7].index == 1);
	CHECK(p.actions[8].on);
	CHECK(p.actions[8].under);
	CHECK(p.actions[9].verb == V::kLeave);
	CHECK(p.actions[10].verb == V::kRejoin);
	CHECK(p.actions[11].verb == V::kLose);
}

TEST("bot script: the verbs of a long session (places, spawns, drops, downs, doors, shots)")
{
	const auto p = BotScript::Parse(
		"0 place 0 3C 1 2 3\n"
		"1 place 133C6 0 4 5 6\n"
		"2 spawn 23ABE\n"
		"3 despawn\n"
		"4 drop F 25\n"
		"5 takedrops on\n"
		"6 helpall off\n"
		"7 down waiting\n"
		"8 down up\n"
		"9 door 1A6F4 open\n"
		"10 askweather 3C 10A7A8\n"
		"11 endweather\n"
		"12 shoot 3BE11 13985 1397D 3\n"
		"13 swing\n"
		"14 mount 9B7A9\n"
		"15 mount FF000812 1\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 16);
	CHECK(p.actions[14].ref == 0x9B7A9);
	CHECK(p.actions[14].item == 0);
	CHECK(p.actions[15].ref == 0xFF000812);
	CHECK(p.actions[15].item == 1);
	CHECK(!BotScript::Parse("0 mount FF000812 0\n").error.empty());
	using V = BotScript::Verb;
	CHECK(p.actions[0].verb == V::kPlace);
	CHECK(p.actions[0].ref == 0);
	CHECK(p.actions[0].item == 0x3C);
	CHECK((p.actions[0].points == std::vector<BotScript::Point>{ { 1, 2, 3 } }));
	CHECK(p.actions[1].ref == 0x133C6);
	CHECK(p.actions[1].item == 0);
	CHECK(p.actions[2].verb == V::kSpawn);
	CHECK(p.actions[2].ref == 0x23ABE);
	CHECK(p.actions[3].verb == V::kDespawn);
	CHECK(p.actions[4].verb == V::kDrop);
	CHECK(p.actions[4].ref == 0xF);
	CHECK(p.actions[4].count == 25);
	CHECK(p.actions[5].on);
	CHECK(p.actions[6].verb == V::kHelpAll);
	CHECK(!p.actions[6].on);
	CHECK(p.actions[7].verb == V::kDown);
	CHECK(p.actions[8].flags == 0);
	CHECK(p.actions[9].on);
	CHECK(p.actions[10].item == 0x10A7A8);
	CHECK(p.actions[11].verb == V::kEndWeather);
	CHECK(p.actions[12].verb == V::kShoot);
	CHECK(p.actions[12].ammo == 0x1397D);
	CHECK(p.actions[12].count == 3);
	CHECK(p.actions[13].verb == V::kSwing);
	const auto fancy = BotScript::Parse("3 drop 1397E 1 1.6 45D58 800 Gift\n");
	REQUIRE(fancy.actions.size() == 1);
	CHECK(fancy.actions[0].ref == 0x1397E);
	CHECK(fancy.actions[0].value == 1.6f);
	CHECK(fancy.actions[0].item == 0x45D58);
	CHECK(fancy.actions[0].ammo == 800);
	CHECK(fancy.actions[0].said == "Gift");
	const auto own = BotScript::Parse("3 drop 1397E 1 1.6 45D58/20/0/3+45D59/5.5/1/0 800 Gift\n");
	REQUIRE(own.actions.size() == 1);
	CHECK((own.actions[0].made == std::vector<Protocol::MadePart>{ { 0x45D58, 20.0f, 0, 3 }, { 0x45D59, 5.5f, 1, 0 } }));
	CHECK(own.actions[0].item == 0);
	CHECK(fancy.actions[0].made.empty());
	CHECK(!BotScript::Parse("3 drop 1397E 1 1.6 45D58/20/0 800 Gift\n").error.empty());
	CHECK(!BotScript::Parse("3 drop 1397E 1 1.6\n").error.empty());
	const auto brew = BotScript::Parse("3 drop 5661F 2 3EB15/77/0/0\n");  // two potions of its own brewing
	REQUIRE(brew.actions.size() == 1);
	CHECK(brew.actions[0].count == 2);
	CHECK((brew.actions[0].made == std::vector<Protocol::MadePart>{ { 0x3EB15, 77.0f, 0, 0 } }));
	CHECK(!BotScript::Parse("3 drop 1397E 1 0.5 45D58 800 Gift\n").error.empty());
	CHECK(BotScript::Parse("0 place 0 0 1 2 3\n").error == "line 1: wants place CELL WORLD X Y Z (one of the two 0)");
	CHECK(BotScript::Parse("0 drop F 0\n").error == "line 1: wants drop BASE COUNT (1 to 1000) [EFFECT/SIZE/AREA/SECONDS[+...] | HEALTH (above 1) ENCH|EFFECT/SIZE/AREA/SECONDS[+...] CHARGE NAME]");
	const auto bring = BotScript::Parse("0 bring\n");
	REQUIRE(bring.actions.size() == 1);
	CHECK(bring.actions[0].verb == V::kBring);
	CHECK(BotScript::Parse("0 bring 1\n").error == "line 1: wants bring");
	const auto picked = BotScript::Parse("0 pickup A1C20 12FEC\n");
	REQUIRE(picked.actions.size() == 1);
	CHECK(picked.actions[0].verb == V::kPickUp);
	CHECK(picked.actions[0].ref == 0xA1C20);
	CHECK(picked.actions[0].item == 0x12FEC);
	CHECK(BotScript::Parse("0 pickup A1C20\n").error == "line 1: wants pickup REF BASE");
	CHECK(BotScript::Parse("0 door 1A6F4\n").error == "line 1: wants door HEX open|close|lock|keylock|unlock [CELL]");
	CHECK(BotScript::Parse("0 door 1A6F4 open\n").actions.at(0).item == 0);
	CHECK(BotScript::Parse("0 door 1A6F4 close 13A7C\n").actions.at(0).item == 0x13A7C);
	CHECK(!BotScript::Parse("0 door 1A6F4 close here\n").error.empty());
	const auto locks = BotScript::Parse("0 door 1A6F4 open\n1 door 1A6F4 lock 13A7C\n2 door 1A6F4 unlock\n3 door 1A6F4 keylock 13A7C\n");
	REQUIRE(locks.actions.size() == 4);
	CHECK((locks.actions[3].index == 2 && locks.actions[3].on && locks.actions[3].item == 0x13A7C));
	CHECK((!locks.actions[0].index && locks.actions[0].on));
	CHECK((locks.actions[1].index == 1 && locks.actions[1].on && locks.actions[1].item == 0x13A7C));
	CHECK((locks.actions[2].index == 1 && !locks.actions[2].on));
	CHECK(BotScript::Parse("0 shoot 3BE11 13985 1397D 17\n").error == "line 1: wants shoot PROJECTILE WEAPON AMMO [N [DEGREES UP]] (1 to 16, -90 to 90)");
}

TEST("bot script: how its character sneaks, and what its NPCs have noticed")
{
	const auto p = BotScript::Parse("0 sneakself 80 0.5 12 30 running unseen\n1 sneakself 15 1 40 90 moving\n2 seen 13486 2 -60\n3 seen 13486 2 off\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 4u);
	using V = BotScript::Verb;
	CHECK((p.actions[0].verb == V::kSneakSelf && p.actions[0].value == 80.0f && p.actions[0].flags == (Protocol::SneakSelf::kMoving | Protocol::SneakSelf::kRunning | Protocol::SneakSelf::kUnseen) && p.actions[0].points == std::vector{ BotScript::Point{ 0.5f, 12.0f, 30.0f } }));
	CHECK(p.actions[1].flags == Protocol::SneakSelf::kMoving);
	CHECK((p.actions[2].verb == V::kSeen && p.actions[2].ref == 0x13486u && p.actions[2].player == 2u && p.actions[2].value == -60.0f && p.actions[2].on));
	CHECK(!p.actions[3].on);
	for (const auto* wrong : { "0 sneakself 80 1 12\n", "0 sneakself 80 1 12 30 hidden\n", "0 sneakself 80 1 12 30 unseen moving\n", "0 sneakself 80 1 12 30 moving running\n", "0 seen 13486 2\n", "0 seen 13486 0 5\n", "0 seen 13486 2 101\n", "0 seen 13486 2 1.5\n" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
}

TEST("bot script: a heal on a player, the session's clock and weather magic")
{
	const auto rules = BotScript::Parse("0 rules on 90 5\n1 rules off 45 own\n2 blows 20.5 0\n3 allies on\n");
	REQUIRE(rules.error.empty());
	REQUIRE(rules.actions.size() == 4u);
	CHECK((rules.actions[0].on && rules.actions[0].count == 90u && rules.actions[0].index == 5));
	CHECK((!rules.actions[1].on && rules.actions[1].index == Protocol::Rules::OWN_DIFFICULTY));
	CHECK((rules.actions[2].value == 20.5f && rules.actions[2].way == 0.0f));
	CHECK(rules.actions[3].on);
	CHECK(!BotScript::Parse("0 rules on 10 5\n").error.empty());
	CHECK(BotScript::Parse("0 rules on 90 5 duels\n1 duel ask 2\n2 duel yes 2\n3 duel no 2\n4 duel stop\n").error.empty());
	for (const auto* wrong : { "0 rules on 90 5 duel\n", "0 duel\n", "0 duel ask\n", "0 duel ask 0\n", "0 duel stop 2\n", "0 duel maybe 2\n" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
	CHECK(BotScript::Parse("0 shoot 3BE11 13985 1397D 1 -5\n").actions.at(0).value == -5.0f);
	CHECK(BotScript::Parse("0 shoot 3BE11 13985 1397D\n").actions.at(0).value == 8.6f);
	CHECK(!BotScript::Parse("0 shoot 3BE11 13985 1397D 1 91\n").error.empty());
	const auto ball = BotScript::Parse("0 castat 10FBED 1C789 -80\n1 castat 10FBED 1C789\n");
	REQUIRE((ball.error.empty() && ball.actions.size() == 2u));
	CHECK((ball.actions[0].verb == BotScript::Verb::kCastAt && ball.actions[0].ref == 0x10FBEDu && ball.actions[0].item == 0x1C789u && ball.actions[0].value == -80.0f));
	CHECK(ball.actions[1].value == 0.0f);
	for (const auto* wrong : { "0 castat 10FBED\n", "0 castat 10FBED 1C789 91\n", "0 castat 10FBED 1C789 1 2\n" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
	CHECK(!BotScript::Parse("0 rules on 90 6\n").error.empty());
	CHECK(!BotScript::Parse("0 blows -1 0\n").error.empty());
	const auto p = BotScript::Parse("0 healplayer 0 12FD2 75\n1 healplayer 2 4D3F2 10 1\n2 clock 3C 81A\n3 clock 3C C8220 6.5\n4 askweather 3C 81A\n5 askweather 3C 81A once\n6 endweather\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 7);
	using V = BotScript::Verb;
	CHECK(p.actions[0].verb == V::kHealPlayer);
	CHECK(p.actions[0].player == 0);
	CHECK(p.actions[0].item == 0x12FD2);
	CHECK(p.actions[0].value == 75.0f);
	CHECK(p.actions[1].player == 2);
	CHECK(p.actions[1].index == 1);
	CHECK(p.actions[2].verb == V::kClock);
	CHECK(p.actions[2].ref == 0x3C);
	CHECK(p.actions[2].item == 0x81A);
	CHECK(p.actions[2].value == 12.0f);
	CHECK(p.actions[3].value == 6.5f);
	CHECK(p.actions[4].verb == V::kAskWeather);
	CHECK(p.actions[4].on);
	CHECK(!p.actions[5].on);
	CHECK(p.actions[6].verb == V::kEndWeather);
	const auto minds = BotScript::Parse("0 cast 1A2B 4DEEB 0 9\n1 cast 1A2B 7E8E2 1 9.5 met\n2 mind spawn none\n3 mind 1A2B 4DEEB 0 4DEEC 9 60 45.5\n");
	REQUIRE(minds.error.empty() && minds.actions.size() == 4u);
	CHECK(minds.actions[0].verb == V::kCast && minds.actions[0].ref == 0x1A2Bu && minds.actions[0].item == 0x4DEEBu && !minds.actions[0].on);
	CHECK(minds.actions[1].on && minds.actions[1].index == 1);
	CHECK(minds.actions[2].verb == V::kMind && minds.actions[2].ref == 0u && !minds.actions[2].on);
	CHECK(minds.actions[3].on && minds.actions[3].ammo == 0x4DEECu && minds.actions[3].count == 60u && minds.actions[3].way == 45.5f);
	for (const auto* wrong : { "0 cast 1A2B 4DEEB 0\n", "0 cast 1A2B 4DEEB 0 9 maybe\n", "0 mind 1A2B\n", "0 mind 1A2B some\n", "0 mind spawn 4DEEB 0 4DEEC 9 60 61\n" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
	const auto dragons = BotScript::Parse("0 dragonattack FDBAF 9C1B8 3C -50010 -30385.5\n1 dragonover FDBAF 9C1B8\n2 dragonwait 2.5\n3 dragonup FDBAF fly\n4 dragonup FDBAF ground\n5 dragonup FDBAF held\n6 dragonup FDBAF raised\n7 dragonattack spawn 9C1B8 3C 1 2\n");
	REQUIRE(dragons.error.empty() && dragons.actions.size() == 8u);
	CHECK(dragons.actions[4].index == 0 && dragons.actions[5].index == 1 && dragons.actions[6].index == 2 && dragons.actions[7].ref == 0u);
	CHECK(dragons.actions[0].verb == V::kDragonAttack && dragons.actions[0].on && dragons.actions[0].ref == 0xFDBAFu && dragons.actions[0].item == 0x9C1B8u);
	CHECK(dragons.actions[0].ammo == 0x3Cu && dragons.actions[0].value == -50010.0f && dragons.actions[0].way == -30385.5f);
	CHECK(dragons.actions[1].verb == V::kDragonAttack && !dragons.actions[1].on);
	CHECK(dragons.actions[2].verb == V::kDragonWait && dragons.actions[2].value == 2.5f);
	CHECK(dragons.actions[3].verb == V::kDragonUp && dragons.actions[3].on && !dragons.actions[4].on);
	for (const auto* wrong : { "0 dragonattack FDBAF 9C1B8 3C 1\n", "0 dragonover FDBAF\n", "0 dragonwait 0\n", "0 dragonwait 61\n", "0 dragonup FDBAF\n", "0 dragonup FDBAF swim\n" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
	CHECK(BotScript::Parse("0 healplayer 1 0 75\n").error == "line 1: wants healplayer ID ITEM MAGNITUDE [INDEX]");
	const auto back = BotScript::Parse("0 healsback 0.5\n1 healsback 0\n");
	REQUIRE(back.actions.size() == 2);
	CHECK(back.actions[0].verb == V::kHealsBack);
	CHECK(back.actions[0].value == 0.5f);
	CHECK(BotScript::Parse("0 healsback 1.5\n").error == "line 1: wants healsback SHARE (0 to 1)");
	CHECK(BotScript::Parse("0 healsback -1\n").error == "line 1: wants healsback SHARE (0 to 1)");
	CHECK(BotScript::Parse("0 healsback\n").error == "line 1: wants healsback SHARE (0 to 1)");
	CHECK(BotScript::Parse("0 clock 3C 81A 24\n").error == "line 1: wants clock WORLD WEATHER [HOUR] (0 to under 24)");
	CHECK(BotScript::Parse("0 askweather 3C 81A maybe\n").error == "line 1: wants askweather WORLD WEATHER [held|once]");

	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	CHECK(BotScript::FromFlag("--heal-player", "5:0:12FD2:75", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--clock", "3C:81A", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--ask-weather", "2.5:3C:81A:held", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--end-weather-at", "9", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--heal-player", "0", a) == R::kBad);
	REQUIRE(a.size() == 4);
	CHECK(a[0].ms == 5000);
	CHECK(a[0].item == 0x12FD2);
	CHECK(a[2].ms == 2500);
	CHECK(a[3].ms == 9000);
}

TEST("bot script: types a chat line, as a line of a script and as a flag that keeps its commas and colons")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 chat Hello there\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 1);
	CHECK(p.actions[0].verb == V::kChat);
	CHECK(p.actions[0].said == "Hello there");
	CHECK(BotScript::Parse("0 chat\n").error == "line 1: wants chat TEXT");
	CHECK(BotScript::Parse("0 chat " + std::string(Protocol::MAX_CHAT_TEXT + 1, 'a') + "\n").error == "line 1: wants chat TEXT");

	std::vector<BotScript::Action> flags;
	CHECK(BotScript::FromFlag("--chat", "3:Now: go, go", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--chat", "3", flags) == BotScript::FlagResult::kBad);
	CHECK(BotScript::FromFlag("--chat", "3:", flags) == BotScript::FlagResult::kBad);
	CHECK(BotScript::FromFlag("--chat", "soon:Hello", flags) == BotScript::FlagResult::kBad);
	REQUIRE(flags.size() == 1);
	CHECK(flags[0].verb == V::kChat);
	CHECK(flags[0].ms == 3000);
	CHECK(flags[0].said == "Now: go, go");
}

TEST("bot script: says what its last ping means, and that it is gone")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 pingword enemy\n1 pingword going\n2 pingword look\n3 pingword gone\n4 pingword 77\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 5);
	const std::uint32_t words[] = { 1, 2, 0, Protocol::PingWord::kGone, 77 };
	for (std::size_t i = 0; i < 5; ++i) {
		CHECK(p.actions[i].verb == V::kPingWord && p.actions[i].ref == words[i]);
	}
	for (const auto bad : { "0 pingword\n", "0 pingword foe\n", "0 pingword 256\n", "0 pingword enemy going\n" }) {
		CHECK(BotScript::Parse(bad).error == "line 1: wants pingword enemy|going|look|gone|NUMBER");
	}
}

TEST("bot script: whose the houses are, who may use their chests, and which house its moves are in")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 house own 165A3 165A7\n1 house own none\n2 house rule chosen 2 3\n3 house rule owner\n4 house needs E0E51\n5 house chests 165A3 A1 A2\n6 house at 165A3\n7 house at none\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 8);
	for (const auto& one : p.actions) {
		CHECK(one.verb == V::kHouse);
	}
	CHECK((p.actions[0].event == "own" && p.actions[0].ids == std::vector<std::uint32_t>{ 0x165A3, 0x165A7 }));
	CHECK((p.actions[1].event == "own" && p.actions[1].ids.empty()));
	CHECK((p.actions[2].index == static_cast<std::uint8_t>(Protocol::HouseRule::kChosen) && p.actions[2].ids == std::vector<std::uint32_t>{ 2, 3 }));
	CHECK((p.actions[3].index == static_cast<std::uint8_t>(Protocol::HouseRule::kOwner) && p.actions[3].ids.empty()));
	CHECK((p.actions[4].event == "needs" && p.actions[4].ids == std::vector<std::uint32_t>{ 0xE0E51 }));
	CHECK((p.actions[5].ref == 0x165A3 && p.actions[5].ids == std::vector<std::uint32_t>{ 0xA1, 0xA2 }));
	CHECK((p.actions[6].event == "at" && p.actions[6].ref == 0x165A3));
	CHECK((p.actions[7].event == "at" && p.actions[7].ref == 0));
	const auto claims = BotScript::Parse("0 house claim A1 owner\n1 house claim A1 everyone 165A3\n2 house claim none\n").actions;
	REQUIRE(claims.size() == 3);
	CHECK((claims[0].event == "claim" && claims[0].ref == 0xA1 && claims[0].index == static_cast<std::uint8_t>(Protocol::HouseRule::kOwner) && claims[0].ids.empty()));
	CHECK((claims[1].ref == 0xA1 && claims[1].index == static_cast<std::uint8_t>(Protocol::HouseRule::kEveryone) && claims[1].ids == std::vector<std::uint32_t>{ 0x165A3 }));
	CHECK((claims[2].event == "claim" && claims[2].ref == 0));
	for (const auto bad : { "0 house\n", "0 house own\n", "0 house claim A1\n", "0 house claim A1 session\n", "0 house claim A1 owner 1 2\n", "0 house own 0\n", "0 house rule mine\n", "0 house rule owner 2\n", "0 house chests 165A3\n", "0 house at 1 2\n" }) {
		CHECK(BotScript::Parse(bad).error.starts_with("line 1: wants house own"));
	}
}

TEST("bot script: points things out, and places and removes its map marker")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 ping\n1 ping 13A73\n2 pingplayer 3\n3 waypoint\n4 waypoint 1 -2 3.5\n5 nowaypoint\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 6);
	const auto& a = p.actions;
	CHECK(a[0].verb == V::kPing && a[0].ref == 0u && a[0].player == 0u);
	CHECK(a[1].verb == V::kPing && a[1].ref == 0x13A73u);
	CHECK(a[2].verb == V::kPing && a[2].player == 3u);
	CHECK(a[3].verb == V::kWaypoint && a[3].points.empty());
	CHECK(a[4].verb == V::kWaypoint);
	CHECK((a[4].points == std::vector<BotScript::Point>{ { 1, -2, 3.5f } }));
	CHECK(a[5].verb == V::kNoWaypoint);
	CHECK(BotScript::Parse("0 ping here\n").error == "line 1: wants ping [HEX]");
	CHECK(BotScript::Parse("0 pingplayer 0\n").error == "line 1: wants pingplayer ID");
	CHECK(BotScript::Parse("0 waypoint 1 2\n").error == "line 1: wants waypoint [X Y Z]");
	CHECK(BotScript::Parse("0 waypoint 1 2 inf\n").error == "line 1: wants waypoint [X Y Z]");
	CHECK(BotScript::Parse("0 nowaypoint 1\n").error == "line 1: wants nowaypoint alone");
}

TEST("bot script: sits and gets up, says an NPC's line, fails a quest; the flags are the same")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 sit 1341E 1338C\n1 say 1A66B Hello there friend.\n2 failquest 1AB2C\n3 getup\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 4);
	CHECK(p.actions[0].verb == V::kSit);
	CHECK(p.actions[0].ref == 0x1341E);
	CHECK(p.actions[0].item == 0x1338C);
	CHECK(p.actions[1].verb == V::kSay);
	CHECK(p.actions[1].ref == 0x1A66B);
	CHECK(p.actions[1].said == "Hello there friend.");
	CHECK(p.actions[2].verb == V::kFailQuest);
	CHECK(p.actions[2].ref == 0x1AB2C);
	CHECK(p.actions[3].verb == V::kGetUp);
	CHECK(BotScript::Parse("0 sit 1341E\n").error == "line 1: wants sit HEX BASE");
	CHECK(BotScript::Parse("0 say 1A66B\n").error == "line 1: wants say HEX TEXT");

	std::vector<BotScript::Action> flags;
	CHECK(BotScript::FromFlag("--sit", "1341E:1338C", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--getup-at", "12", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--say", "1A66B:3:Hello there, friend.", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--fail-quest", "1AB2C:4", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--say", "1A66B:Hello", flags) == BotScript::FlagResult::kBad);
	REQUIRE(flags.size() == 4);
	CHECK(flags[0].verb == V::kSit);
	CHECK(flags[1].verb == V::kGetUp);
	CHECK(flags[1].ms == 12000);
	CHECK(flags[2].verb == V::kSay);
	CHECK(flags[3].verb == V::kFailQuest);
	CHECK(flags[2].said == "Hello there, friend.");
	CHECK(flags[3].ms == 4000);

	const auto lay = BotScript::Parse("3 layas 13491 1348A 0 250 -5\n");
	REQUIRE(lay.error.empty());
	CHECK(lay.actions[0].verb == V::kLayAs);
	CHECK(lay.actions[0].ref == 0x13491);
	CHECK(lay.actions[0].item == 0x1348A);
	REQUIRE(lay.actions[0].points.size() == 1);
	CHECK(lay.actions[0].points[0].y == 250.0f);
	CHECK(lay.actions[0].points[0].z == -5.0f);
	CHECK(BotScript::Parse("0 layas 13491 1348A 0 250\n").error == "line 1: wants layas HEX OTHER DX DY DZ");
	const auto end = BotScript::Parse("4 endquest 4E50D\n");
	REQUIRE(end.error.empty());
	REQUIRE(end.actions.size() == 1);
	CHECK(end.actions[0].verb == V::kEndQuest);
	CHECK(end.actions[0].ref == 0x4E50D);
	CHECK(BotScript::Parse("0 endquest\n").error == "line 1: wants endquest HEX");

	const auto died = BotScript::Parse("0 claim 1A66B\n2 died 1A66B\n");
	REQUIRE(died.error.empty());
	REQUIRE(died.actions.size() == 2);
	CHECK(died.actions[1].verb == V::kDied);
	CHECK(died.actions[1].ref == 0x1A66B);
	CHECK(!died.actions[1].on);  // by the bot's own hand
	const auto spawnDied = BotScript::Parse("0 spawn 3550B\n2 died spawn 1\n");  // the last it made, by player 1's hand
	REQUIRE(spawnDied.error.empty());
	CHECK(spawnDied.actions[1].verb == V::kDied);
	CHECK(spawnDied.actions[1].ref == 0u);
	CHECK(spawnDied.actions[1].on);
	CHECK(spawnDied.actions[1].item == 1u);
	CHECK(!BotScript::Parse("0 died 0\n").error.empty());
	const auto keep = BotScript::Parse("0 keep 35534 35533\n");
	REQUIRE(keep.error.empty());
	CHECK(keep.actions[0].verb == V::kKeep);
	CHECK(keep.actions[0].ref == 0x35534);
	CHECK(keep.actions[0].item == 0x35533);
	CHECK(BotScript::Parse("0 keep 35534\n").error == "line 1: wants keep HEX BASE");
	const auto follower = BotScript::Parse("0 follower 35534\n1 dismiss 35534\n");
	REQUIRE(follower.error.empty());
	CHECK(follower.actions[0].verb == V::kFollower);
	CHECK(follower.actions[1].verb == V::kDismiss);
	CHECK(follower.actions[1].ref == 0x35534);
	const auto named = BotScript::Parse("0 died 1A66B 0\n1 died 1A66B 3\n2 hit 1A66B 5 script killing\n");
	REQUIRE(named.error.empty());
	CHECK(named.actions[0].on);  // nobody's
	CHECK(named.actions[0].item == 0u);
	CHECK(named.actions[1].item == 3u);
	CHECK(named.actions[2].flags == (Protocol::kHitScript | Protocol::kHitKilling));
	CHECK(BotScript::Parse("0 hit 1A66B 0 lifted\n").actions[0].flags == Protocol::kHitLifted);
	CHECK(BotScript::Parse("0 hit 1A66B 0 script essential\n").actions[0].flags == (Protocol::kHitScript | Protocol::kHitEssential));

	const auto move = BotScript::Parse("1 killmove 1A66B 5570D pa_KillMoveM\n2 finish 1A66B\n3 killmove 1A66B 5570D pa_KillMoveM 35534\n");
	REQUIRE(move.error.empty());
	CHECK(move.actions[0].verb == V::kKillMove);
	CHECK(move.actions[0].ref == 0x1A66B);
	CHECK(move.actions[0].item == 0x5570D);
	CHECK(move.actions[0].event == "pa_KillMoveM");
	CHECK(move.actions[0].player == 0u);  // by the bot's own player
	CHECK(move.actions[1].verb == V::kFinish);
	CHECK(move.actions[2].player == 0x35534);
	CHECK(BotScript::Parse("0 killmove 1A66B 5570D\n").error == "line 1: wants killmove HEX IDLE EVENT [BY]");
	CHECK(BotScript::Parse("0 killmove 1A66B 5570D pa_KillMoveM 1A66B\n").error == "line 1: wants killmove HEX IDLE EVENT [BY]");  // not on itself

	const auto stage = BotScript::Parse("5 queststage 36193 70\n");
	REQUIRE(stage.error.empty());
	REQUIRE(stage.actions.size() == 1);
	CHECK(stage.actions[0].verb == V::kQuestStage);
	CHECK(stage.actions[0].ref == 0x36193);
	CHECK(stage.actions[0].count == 70);
	CHECK(!BotScript::Parse("5 queststage 36193\n").error.empty());
	CHECK(!BotScript::Parse("5 queststage 36193 65536\n").error.empty());
	flags.clear();
	CHECK(BotScript::FromFlag("--quest-stage", "36193:70:4", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--quest-stage", "36193:70", flags) == BotScript::FlagResult::kBad);
	REQUIRE(flags.size() == 1);
	CHECK(flags[0].count == 70);
	CHECK(flags[0].ms == 4000);

	const auto gift = BotScript::Parse("5 questgift 240B8 100 240D2\n6 questgift 3B681 200 2ACD2 2E526 2E528\n");
	REQUIRE(gift.error.empty());
	REQUIRE(gift.actions.size() == 2);
	CHECK(gift.actions[0].verb == V::kQuestGift);
	CHECK(gift.actions[0].ref == 0x240B8);
	CHECK(gift.actions[0].count == 100);
	CHECK(gift.actions[0].item == 0x240D2);
	CHECK(gift.actions[0].ammo == 0);
	CHECK(gift.actions[1].ammo == 0x2E526);
	CHECK(gift.actions[1].player == 0x2E528);
	CHECK(gift.actions[1].flags == 0);
	const auto held = BotScript::Parse("5 questgift 2A49A 65 2AC62 alias\n");
	REQUIRE(held.error.empty());
	CHECK(held.actions[0].flags == Protocol::QuestGift::kFromAlias);
	CHECK(held.actions[0].ammo == 0);
	CHECK(!BotScript::Parse("5 questgift 240B8 100\n").error.empty());
	CHECK(!BotScript::Parse("5 questgift 240B8 65536 240D2\n").error.empty());

	const auto start = BotScript::Parse("5 queststart FE001803 0=D7506 3=14\n");
	REQUIRE(start.error.empty());
	REQUIRE(start.actions.size() == 1);
	CHECK(start.actions[0].verb == V::kQuestStart);
	CHECK(start.actions[0].ref == 0xFE001803);
	REQUIRE(start.actions[0].fills.size() == 2);
	CHECK((start.actions[0].fills[0] == Protocol::AliasFill{ 0, 0xD7506, Protocol::AliasFill::kRef }));
	CHECK((start.actions[0].fills[1] == Protocol::AliasFill{ 3, 0x14, Protocol::AliasFill::kRef }));
	CHECK(BotScript::Parse("5 queststart FE001803\n").error.empty());
	CHECK(!BotScript::Parse("5 queststart FE001803 0\n").error.empty());
	CHECK(!BotScript::Parse("5 queststart FE001803 0=0\n").error.empty());
	const auto run = BotScript::Parse("5 questrun E0E04 2=L19157 3=14\n");
	REQUIRE(run.error.empty());
	CHECK(run.actions[0].verb == V::kQuestRun);
	REQUIRE(run.actions[0].fills.size() == 2);
	CHECK((run.actions[0].fills[0] == Protocol::AliasFill{ 2, 0x19157, Protocol::AliasFill::kLoc }));
	CHECK((run.actions[0].fills[1] == Protocol::AliasFill{ 3, 0x14, Protocol::AliasFill::kRef }));
	CHECK(!BotScript::Parse("5 questrun E0E04 2=L\n").error.empty());
	CHECK(!BotScript::Parse("5 queststart E0E04 2=L19157\n").error.empty());  // a friend's start names references alone
	const auto looks = BotScript::Parse("5 questlooks FE001801 1234567890ABCDEF\n");
	REQUIRE(looks.actions.size() == 1);
	CHECK(looks.actions[0].print == 0x1234567890ABCDEFull);
	CHECK(!BotScript::Parse("5 questlooks FE001801\n").error.empty());
	const auto side = BotScript::Parse("5 side 0 b was\n6 sideask 0 crown\n");
	REQUIRE(side.error.empty() && side.actions.size() == 2);
	CHECK(side.actions[0].flags == Protocol::kSideB && side.actions[0].on && side.actions[0].count == 0);
	CHECK(side.actions[1].on);
	const auto rows = BotScript::Parse("5 siderows 0=1=200=D517A 0=2=200=E2D29\n");
	REQUIRE(rows.error.empty() && rows.actions[0].marks.size() == 2);
	CHECK((rows.actions[0].marks[1] == Protocol::SideMark{ 0, Protocol::SideMark::kCommitB, 200, 0xE2D29 }));
	CHECK(!BotScript::Parse("5 siderows 0=9=200=D517A\n").error.empty());
	CHECK(!BotScript::Parse("5 siderows 0=1=D517A\n").error.empty());
	CHECK(!BotScript::Parse("5 side 0 c\n").error.empty());
	CHECK(!BotScript::Parse("5 side 99 a\n").error.empty());
	CHECK(!BotScript::Parse("5 sideask 0 b\n").error.empty());
}

TEST("bot script: a clock read before the welcome makes no later action due")
{
	using namespace std::chrono_literals;
	const std::chrono::steady_clock::time_point welcome{ 100s };
	CHECK(BotScript::MsSince(welcome, welcome - 3ms) == 0);
	CHECK(BotScript::MsSince(welcome, welcome) == 0);
	CHECK(BotScript::MsSince(welcome, welcome + 25s) == 25000);
}

TEST("bot script: a wrong line refuses the whole script, saying where and what it wants")
{
	CHECK(BotScript::Parse("0 goto 1 2\n").error == "line 1: wants goto X Y Z");
	CHECK(BotScript::Parse("0 stand\n1 fly\n").error == "line 2: no verb fly");
	CHECK(BotScript::Parse("soon jump\n").error == "line 1: wants <seconds> <verb> [args...]");
	CHECK(BotScript::Parse("-1 jump\n").error == "line 1: wants <seconds> <verb> [args...]");
	CHECK(BotScript::Parse("0 path 1 2 3 4 5\n").error == "line 1: wants path X Y Z [X Y Z ...]");
	CHECK(BotScript::Parse("0 at 1 2 1e30\n").error == "line 1: wants at X Y Z [HEADING]");  // not a place a game holds
	CHECK(BotScript::Parse("0 sneak maybe\n").error == "line 1: wants sneak on|off");
	CHECK(BotScript::Parse("0 talk 0\n").error == "line 1: wants talk HEX");  // no form is 0
	CHECK(BotScript::Parse("0 hit 1A66B 5 kick\n").error == "line 1: wants hit HEX POINTS [power|sneak|bash|spell|killing|script|lifted ...]");
	CHECK(BotScript::Parse("0 died\n").error == "line 1: wants died HEX|spawn [PLAYER]");
	CHECK(BotScript::Parse("0 claim 1A66B mine\n").error == "line 1: wants claim HEX [have|fight|follower|crime|scene|change]");
	CHECK(BotScript::Parse("0 hitplayer 0 1A66B 12FCC 30\n").error == "line 1: wants hitplayer ID HEX ITEM MAGNITUDE [INDEX]");
	CHECK(BotScript::Parse("0 leave now\n").error == "line 1: wants leave");
	CHECK(BotScript::Parse("# only a comment\n").error == "no actions");
	CHECK(BotScript::Parse("0 stand\n1 fly\n").actions.empty());
}

TEST("bot flags: each action flag is a script line at its time; the bot's own flags are not")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--server", "127.0.0.1", a) == R::kNotOurs);
	CHECK(BotScript::FromFlag("--path", "0,0,0;100,0,0;100,100,0", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--run", "1", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--jump-at", "2.5", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--hit-npc", "1A66B:40:power", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--hit-player", "2:1A66B:12FCC:30", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--release", "1A66B:10", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--swim", "under", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--leave-at", "5", a) == R::kAdded);
	REQUIRE(a.size() == 8);
	CHECK(a[0].verb == V::kPath);
	CHECK(a[0].points.size() == 3);
	CHECK(a[1].verb == V::kSpeed);
	CHECK(a[1].value == BotScript::RUN_SPEED);
	CHECK(a[2].verb == V::kJump);
	CHECK(a[2].ms == 2500);
	CHECK(a[3].flags == Protocol::kHitPower);
	CHECK(a[3].value == 40.0f);
	CHECK(a[4].player == 2);
	CHECK(a[5].verb == V::kRelease);
	CHECK(a[5].ms == 10000);
	CHECK(a[6].under);
	CHECK(a[7].verb == V::kLeave);
	CHECK(a[7].ms == 5000);

	std::vector<BotScript::Action> sneaks;
	CHECK(BotScript::FromFlag("--sneak-until", "6", sneaks) == R::kAdded);
	CHECK(BotScript::FromFlag("--sneak-until", "off", sneaks) == R::kBad);
	CHECK(BotScript::FromFlag("--fall", "0", sneaks) == R::kBad);
	REQUIRE(sneaks.size() == 1);
	CHECK(sneaks[0].verb == V::kSneak);
	CHECK(!sneaks[0].on);
	CHECK(sneaks[0].ms == 6000);

	CHECK(BotScript::FromFlag("--goto", "1,2", a) == R::kBad);
	CHECK(BotScript::FromFlag("--sneak", "yes", a) == R::kBad);
	CHECK(BotScript::FromFlag("--release", "1A66B", a) == R::kBad);  // it needs its time
	CHECK(BotScript::FromFlag("--mount", "horse", a) == R::kBad);
	CHECK(a.size() == 8);
}

TEST("bot script: a walk into a trigger area")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("2 trigger 4E421\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 1);
	CHECK(p.actions[0].verb == V::kTrigger);
	CHECK(p.actions[0].ref == 0x4E421);
	CHECK(!BotScript::Parse("2 trigger\n").error.empty());
	CHECK(!BotScript::Parse("2 trigger 4E421 5\n").error.empty());
}

TEST("bot script: what it laid on an altar and took off it, and asking for it all")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 altar F8486 61CAB:1 F:2\n1 altar F8486 -61CAB:1 -F:2:own\n1 askaltars 5\n2 askaltars\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 4);
	CHECK(p.actions[0].verb == V::kAltar);
	CHECK(p.actions[0].ref == 0xF8486);
	REQUIRE(p.actions[0].lent.size() == 2);
	CHECK(p.actions[0].lent[1].count == 2);
	CHECK(p.actions[1].verb == V::kAltar);
	CHECK(p.actions[1].lent.empty());
	CHECK((p.actions[1].took == std::vector<Protocol::AltarThing>{ { 0x61CAB, 1 }, { 0xF, 2, 0, 0, Protocol::NO_ALTAR_STAMP } }));
	CHECK(p.actions[2].verb == V::kAskAltars);
	CHECK((p.actions[2].on && p.actions[2].count == 5));
	CHECK(!p.actions[3].on);
	CHECK(p.actions[3].verb == V::kAskAltars);
	CHECK(!p.actions[0].on);
	const auto each = BotScript::Parse("0 altar 401C717 each 40173BB:1\n1 altar 401C717 each\n");
	CHECK(each.error.empty());
	REQUIRE(each.actions.size() == 2);
	CHECK((each.actions[0].on && each.actions[0].lent.size() == 1 && each.actions[0].lent[0].base == 0x40173BB));
	CHECK((each.actions[1].on && each.actions[1].ref == 0x401C717 && each.actions[1].lent.empty()));
	for (const auto* bad : { "0 altar F8486 each F:1 61CAB:1\n", "0 altar F8486 each -F:1\n", "0 altar F8486\n", "0 altar 61CAB:1\n", "0 altar F8486 -\n", "0 altar F8486 -F:1:x\n", "0 askaltars x\n", "0 askaltars now\n" }) {
		CHECK(!BotScript::Parse(bad).error.empty());
	}
}

TEST("bot script and flags: a trap's word, a claw door's puzzle, a chest's moves and a use with what it lends")
{
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 trap 247B7 22F54 tripwire fired\n1 trap 4E2BA 4E2AB ring 3\n2 take 1A66B F 10\n3 put 1A66B F 5\n4 use 1A66B 4B56C:1 F\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 5);
	CHECK(p.actions[0].verb == V::kTrap);
	CHECK(p.actions[0].ref == 0x247B7);
	CHECK(p.actions[0].item == 0x22F54);
	CHECK(p.actions[0].index == static_cast<std::uint8_t>(Protocol::TrapKind::kTripwire));
	CHECK(p.actions[0].flags == Protocol::Trap::kFired);
	CHECK(p.actions[1].flags == 3);
	CHECK(p.actions[2].verb == V::kTake);
	CHECK(p.actions[2].count == 10);
	CHECK(p.actions[3].verb == V::kPut);
	REQUIRE(p.actions[4].lent.size() == 2);
	CHECK(p.actions[4].lent[0].base == 0x4B56C);
	CHECK(p.actions[4].lent[1].count == 1);
	CHECK(!BotScript::Parse("0 trap 247B7 22F54 tripwire armed\n").error.empty());  // never set again
	CHECK(!BotScript::Parse("0 trap 247B7 22F54 ring 4\n").error.empty());
	CHECK(!BotScript::Parse("0 trap 247B7 22F54 clawdoor disarmed\n").error.empty());
	CHECK(!BotScript::Parse("0 take 1A66B F 0\n").error.empty());
	CHECK(!BotScript::Parse("0 take 1A66B F 1 of 0\n").error.empty());
	const auto marked = BotScript::Parse("0 put 1A66B 5661F 2 as 3EB15/77/0/0+3EAEB/30/0/60\n0 put 1A66B 1397E 1 as 1.6 45D58 800 Gift 3EB42/40/0/5\n0 take 1A66B 1397E 1 as 1.6 0 0 Gift\n");
	CHECK(marked.error.empty());
	REQUIRE(marked.actions.size() == 3u);
	CHECK(marked.actions[0].itemMarks.made.size() == 2u);
	CHECK(marked.actions[1].itemMarks.enchantment == 0x45D58u);
	CHECK(marked.actions[1].itemMarks.poisonMade.size() == 1u);
	CHECK(marked.actions[2].itemMarks.charge == -1.0f);
	CHECK(marked.actions[2].itemMarks.name == "Gift");
	CHECK(!BotScript::Parse("0 put 1A66B 1397E 1 as 1.6 45D58 800\n").error.empty());
	CHECK(!BotScript::Parse("0 put 1A66B 1397E 1 as 1 45D58 800 Gift\n").error.empty());
	const auto body = BotScript::Parse("0 take FF000D80 F 1 of 2\n");
	REQUIRE(body.actions.size() == 1u);
	CHECK(body.actions[0].player == 2u);

	std::vector<BotScript::Action> a;
	CHECK(BotScript::FromFlag("--trap", "4E2B9:4E2A9:clawdoor:fired:6", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--trap", "247B7:22F54:tripwire:fired", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--take", "1A66B:F:10:2.5", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--put", "1A66B:F:10", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--use", "1A66B", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--use", "1A66B:3:4B56C:2", a) == R::kAdded);
	REQUIRE(a.size() == 6);
	CHECK(a[0].ms == 6000);
	CHECK(a[1].ms == 0);
	CHECK(a[2].ms == 2500);
	CHECK(a[2].count == 10);
	CHECK(a[4].lent.empty());
	CHECK(a[5].ms == 3000);
	CHECK(a[5].lent[0].count == 2);
	CHECK(BotScript::FromFlag("--trap", "247B7:22F54:tripwire", a) == R::kBad);
	CHECK(BotScript::FromFlag("--take", "1A66B:F", a) == R::kBad);
}

TEST("bot script: hold names what each hand has, the left empty when not said")
{
	using R = BotScript::FlagResult;
	std::vector<BotScript::Action> a;
	CHECK(BotScript::FromFlag("--do", "1:hold:3B562;2:hold:12FCD:12FCD;3:hold:0", a) == R::kAdded);
	REQUIRE(a.size() == 3u);
	CHECK(a[0].verb == BotScript::Verb::kHold && a[0].ref == 0x3B562u && a[0].item == 0u);
	CHECK(a[1].ref == 0x12FCDu && a[1].item == 0x12FCDu);
	CHECK(a[2].ref == 0u && a[2].item == 0u);
	CHECK(BotScript::FromFlag("--do", "1:hold", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:hold:1:2:3", a) == R::kBad);
}

TEST("bot script: mirror takes a face anew, wear changes clothes")
{
	using V = BotScript::Verb;
	using R = BotScript::FlagResult;
	std::vector<BotScript::Action> a;
	CHECK(BotScript::FromFlag("--do", "5:mirror;6:wear:12E49:12E4B;7:wear:none", a) == R::kAdded);
	REQUIRE(a.size() == 3u);
	CHECK(a[0].verb == V::kMirror);
	CHECK(a[1].verb == V::kWear);
	REQUIRE(a[1].lent.size() == 2u);
	CHECK(a[1].lent[0].base == 0x12E49u && a[1].lent[1].base == 0x12E4Bu);
	CHECK(a[2].verb == V::kWear && a[2].lent.empty());
	CHECK(BotScript::FromFlag("--do", "5:mirror:2", a) == R::kBad);
	std::vector<BotScript::Action> theirs;
	CHECK(BotScript::FromFlag("--do", "5:wear:theirs", theirs) == R::kAdded);
	REQUIRE(theirs.size() == 1);
	CHECK(theirs[0].on);
	CHECK(theirs[0].lent.empty());
	CHECK(BotScript::FromFlag("--do", "5:wear:theirs:12E49", theirs) == R::kBad);
	std::vector<BotScript::Action> lacks;
	CHECK(BotScript::FromFlag("--do", "5:wear:12E4B:-32:-61", lacks) == R::kAdded);
	REQUIRE(lacks.size() == 1);
	CHECK(lacks[0].lent.size() == 1u);
	CHECK(lacks[0].lacks == (4u | 0x80000000u));
	CHECK(BotScript::FromFlag("--do", "5:wear:-29", lacks) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "5:wear:-62", lacks) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "5:wear", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "5:wear:none:12E49", a) == R::kBad);
}

TEST("bot script: race changes the race it says it is of")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	CHECK(BotScript::FromFlag("--do", "5:race:88794", a) == R::kAdded);
	REQUIRE(a.size() == 1);
	CHECK(a[0].verb == BotScript::Verb::kRace);
	CHECK(a[0].ref == 0x00088794u);
	CHECK(BotScript::FromFlag("--do", "5:race", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "5:race:0", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "5:race:nord", a) == R::kBad);
}

TEST("bot flags: --face keeps a heading whichever way it goes (a strafe); --relative points are offsets from where it stands")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--face", "90", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--face", "off", a) == R::kAdded);
	CHECK(BotScript::FromFlag("--face", "east", a) == R::kBad);
	REQUIRE(a.size() == 2);
	CHECK(a[0].verb == V::kFace);
	CHECK(a[0].on);
	CHECK(a[0].value == 90.0f);
	CHECK(!a[1].on);

	CHECK(BotScript::FromFlag("--path", "0,0,0;200,0,0", a) == R::kAdded);
	BotScript::Offset(a, { 1000, -2000, 50 });
	REQUIRE(a.size() == 3);
	CHECK((a[2].points[0] == BotScript::Point{ 1000, -2000, 50 }));
	CHECK((a[2].points[1] == BotScript::Point{ 1200, -2000, 50 }));
	// Going east (a quarter turn clockwise of north) while facing north is going right: 64 of 256.
	CHECK(Protocol::PackDirection(0.25f) == 64);
	CHECK(Protocol::PackDirection(-0.25f) == 192);
}

TEST("bot script: with --relative the points of a script are offsets from the bot's place, but layas's, a distance between two bodies, stays")
{
	auto parsed = BotScript::Parse("1 goto 0 200 0\n2 layas 13491 13483 0 300 -600\n");
	REQUIRE(parsed.error.empty());
	REQUIRE(parsed.actions.size() == 2);
	BotScript::Offset(parsed.actions, { 1000, -2000, 50 });
	CHECK((parsed.actions[0].points.front() == BotScript::Point{ 1000, -1800, 50 }));
	REQUIRE(parsed.actions[1].points.size() == 1);
	CHECK((parsed.actions[1].points.front() == BotScript::Point{ 0, 300, -600 }));
}

TEST("bot script: --relative leaves the numbers of sneakself as they were given")
{
	auto parsed = BotScript::Parse("0 sneakself 10 1 100 0 running\n");
	REQUIRE(parsed.error.empty());
	REQUIRE(parsed.actions.size() == 1);
	BotScript::Offset(parsed.actions, { 2164, 1324, 13348 });
	REQUIRE(parsed.actions[0].points.size() == 1);
	CHECK((parsed.actions[0].points.front() == BotScript::Point{ 1, 100, 0 }));
}

TEST("bot script and flags: its character's level and the XP its combat skills earn")
{
	using V = BotScript::Verb;
	const auto parsed = BotScript::Parse("0 level 10\n5 level 65535\n6 earnxp 63.5\n");
	REQUIRE(parsed.error.empty());
	REQUIRE(parsed.actions.size() == 3);
	CHECK(parsed.actions[0].verb == V::kLevel);
	CHECK(parsed.actions[0].count == 10u);
	CHECK(parsed.actions[1].count == 65535u);
	CHECK(!parsed.actions[1].on);
	const auto opening = BotScript::Parse("0 level 10 opening\n");
	REQUIRE(opening.actions.size() == 1);
	CHECK(opening.actions[0].on);
	CHECK(opening.actions[0].count == 10u);
	CHECK(parsed.actions[2].verb == V::kEarnXp);
	CHECK(parsed.actions[2].value == 63.5f);
	for (const auto* wrong : { "0 level", "0 level 0", "0 level 65536", "0 level ten", "0 level 10 helgen", "0 level 10 opening 2", "0 earnxp 0", "0 earnxp -3", "0 earnxp nan", "0 earnxp" }) {
		CHECK(!BotScript::Parse(wrong).error.empty());
	}
	std::vector<BotScript::Action> flags;
	CHECK(BotScript::FromFlag("--level", "10", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--level", "0", flags) == BotScript::FlagResult::kBad);
	REQUIRE(flags.size() == 1);
	CHECK(flags[0] == parsed.actions[0]);
}

TEST("bot getup: ends the sit, the knock or both, whichever it is in; in neither it is refused")
{
	using Up = BotScript::Held::Up;
	BotScript::Held held;
	CHECK(held.GetUp().Refused());  // nothing ever held it
	held.Sat();
	CHECK((held.GetUp() == Up{ .seat = true, .knock = false }));
	CHECK(held.GetUp().Refused());  // up already
	held.Knocked();
	CHECK((held.GetUp() == Up{ .seat = false, .knock = true }));
	CHECK(held.GetUp().Refused());
	held.Sat();
	held.Knocked();
	const auto both = held.GetUp();
	CHECK((both == Up{ .seat = true, .knock = true }));
	CHECK(!both.Refused());
	CHECK(held.GetUp().Refused());
	held.Sat();
	held.Knocked();
	held.Left();  // a rejoin starts on its feet
	CHECK(held.GetUp().Refused());
}

TEST("bot flags: --do takes a vampire lord's rise and landing, and an NPC a script changed")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--do", "2:hover:up;3:hover:down;4:npcrace:1A66B:CDD84;5:npcrace:1A66B:0", a) == R::kAdded);
	REQUIRE(a.size() == 4);
	CHECK(a[0].verb == V::kHover);
	CHECK(a[0].on);
	CHECK(!a[1].on);
	CHECK(a[2].verb == V::kNpcRace);
	CHECK(a[2].ref == 0x1A66B);
	CHECK(a[2].item == 0xCDD84);
	CHECK(a[3].item == 0);
	CHECK(BotScript::FromFlag("--do", "1:hover", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:npcrace:1A66B", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:npcrace:0:CDD84", a) == R::kBad);
	CHECK(a.size() == 4);
}

TEST("bot flags: --do plays a scene, ends it, and says whom a script lets be hurt")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--do", "1:scene:58EED:57F99:1:3:2BA9E:A2BB;2:sceneover:58EED;3:scenesilent:58EED;4:guard:2BA9E:essential:off", a) == R::kAdded);
	REQUIRE(a.size() == 4);
	CHECK(a[0].verb == V::kScene);
	CHECK(a[0].ref == 0x58EED);
	CHECK(a[0].item == 0x57F99);
	CHECK(a[0].count == 1);
	CHECK(a[0].ammo == 3);
	CHECK((a[0].ids == std::vector<std::uint32_t>{ 0x2BA9E, 0xA2BB }));
	CHECK(a[1].verb == V::kSceneOver);
	CHECK(a[2].verb == V::kSceneSilent);
	CHECK(a[3].verb == V::kGuard);
	CHECK(a[3].index == static_cast<std::uint8_t>(Protocol::Guard::kEssential));
	CHECK(!a[3].on);
	CHECK(BotScript::FromFlag("--do", "1:scene:58EED:57F99:1", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:scene:58EED:57F99:1:3:0", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:scene:58EED:57F99:70000:3", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:guard:2BA9E:mortal:off", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:guard:2BA9E:ghost", a) == R::kBad);
	CHECK(a.size() == 4);
}

TEST("bot flags: --do says the value a script hides an NPC by")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	CHECK(BotScript::FromFlag("--do", "1:mark:22651:3;2:mark:22651:off", a) == R::kAdded);
	REQUIRE(a.size() == 2);
	CHECK(a[0].verb == BotScript::Verb::kMark);
	CHECK(a[0].ref == 0x22651);
	CHECK(a[0].on);
	CHECK(a[0].count == 3);
	CHECK(!a[1].on);
	CHECK(BotScript::FromFlag("--do", "1:mark:22651:32", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:mark:22651", a) == R::kBad);
}

TEST("bot flags: --do asks for hours, answers and rests")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--do", "2:rest:8;3:restanswer:too;4:restself:fight;5:restbegin;6:restdone:7.5;7:restall:yes;8:restall:off", a) == R::kAdded);
	REQUIRE(a.size() == 7);
	CHECK(a[5].verb == V::kRestAll);
	CHECK(a[5].flags == static_cast<std::uint8_t>(Protocol::RestWord::kYes));
	CHECK(a[6].flags == 0);
	CHECK(a[0].verb == V::kRest);
	CHECK(a[0].value == 8.0f);
	CHECK(a[1].verb == V::kRestAnswer);
	CHECK(a[1].flags == static_cast<std::uint8_t>(Protocol::RestWord::kYesRest));
	CHECK(a[2].verb == V::kRestSelf);
	CHECK(a[2].flags == static_cast<std::uint8_t>(Protocol::RestBlock::kFight));
	CHECK(a[3].verb == V::kRestBegin);
	CHECK(a[4].verb == V::kRestDone);
	CHECK(a[4].value == 7.5f);
	for (const auto wrong : { "2:rest:0", "2:rest:25", "2:rest:1.5", "2:rest", "2:restanswer:maybe", "2:restall:maybe", "2:restself:unknown", "2:restbegin:1", "2:restdone:25" }) {
		CHECK(BotScript::FromFlag("--do", wrong, a) == R::kBad);
	}
}

TEST("bot flags: --do takes a script's lines: a graph event, a hit reaction, a knock, a down")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--do", "2:act:staggerStart:1:0.5;4.5:react:1A66B:recoilStart;5:knock:paralysis;8:getup;9:down:waiting;12:down:up;13:help:2", a) == R::kAdded);
	REQUIRE(a.size() == 7);
	CHECK(a[0].verb == V::kAct);
	CHECK(a[0].ms == 2000);
	CHECK(a[0].event == "staggerStart");
	CHECK(a[0].on);
	CHECK(a[0].value == 1.0f);
	CHECK(a[0].way == 0.5f);
	CHECK(a[1].verb == V::kReact);
	CHECK(a[1].ms == 4500);
	CHECK(a[1].ref == 0x1A66B);
	CHECK(a[1].event == "recoilStart");
	CHECK(!a[1].on);  // no size said
	CHECK(a[2].verb == V::kKnock);
	CHECK(a[2].on);
	CHECK(a[3].verb == V::kGetUp);
	CHECK(a[4].verb == V::kDown);
	CHECK(a[4].flags == 1);
	CHECK(a[5].flags == 0);
	CHECK(a[6].verb == V::kHelp);
	CHECK(a[6].player == 2);

	CHECK(BotScript::FromFlag("--do", "act:staggerStart", a) == R::kBad);  // no time
	CHECK(BotScript::FromFlag("--do", "1:act", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:act:staggerStart:3", a) == R::kBad);  // past the most
	CHECK(BotScript::FromFlag("--do", "1:react:staggerStart", a) == R::kBad);  // no NPC
	CHECK(BotScript::FromFlag("--do", "1:knock", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:down:dead", a) == R::kBad);
	CHECK(a.size() == 7);
}

TEST("bot motion: the circle is the bot's old walk, facing along it")
{
	BotMotion::Walker w;
	w.speed = 150;
	w.Circle({ 1000, 2000, 30 }, 300);
	CHECK(w.at == (BotScript::Point{ 1300, 2000, 30 }));
	w.Step(0.5f);  // a quarter radian round
	CHECK(std::abs(w.at.x - (1000 + 300 * std::cos(0.25f))) < 0.01f);
	CHECK(std::abs(w.at.y - (2000 + 300 * std::sin(0.25f))) < 0.01f);
	CHECK(std::abs(w.heading - (2 * std::numbers::pi_v<float> - 0.25f)) < 0.001f);
	CHECK(std::abs(w.moved - 150) < 1.0f);
}

TEST("bot motion: a path is walked at the speed, through each point, then it stands; a loop goes round")
{
	BotMotion::Walker w;
	w.Put({ 0, 0, 0 }, 0);
	w.speed = 100;
	w.Walk({ { 0, 100, 0 }, { 100, 100, 0 } }, false);
	w.Step(0.5f);
	CHECK(w.at == (BotScript::Point{ 0, 50, 0 }));
	CHECK(std::abs(w.heading) < 0.001f);  // north
	w.Step(1.0f);                         // past the corner: 50 up, then 50 east
	CHECK(std::abs(w.at.x - 50) < 0.01f);
	CHECK(std::abs(w.at.y - 100) < 0.01f);
	CHECK(std::abs(w.heading - std::numbers::pi_v<float> / 2) < 0.001f);  // east
	w.Step(5.0f);
	CHECK(w.at == (BotScript::Point{ 100, 100, 0 }));
	CHECK(w.mode == BotMotion::Mode::kStand);
	w.Step(1.0f);
	CHECK(w.moved == 0.0f);

	BotMotion::Walker l;
	l.Put({ 0, 0, 0 }, 0);
	l.speed = 100;
	l.Walk({ { 0, 100, 0 }, { 0, 0, 0 } }, true);
	l.Step(2.5f);  // up, down, and half up again
	CHECK(l.mode == BotMotion::Mode::kPath);
	CHECK(std::abs(l.at.y - 50) < 0.01f);

	BotMotion::Walker still;  // a loop whose points are one: it stays, and the step ends
	still.Put({ 5, 5, 5 }, 0);
	still.Walk({ { 5, 5, 5 }, { 5, 5, 5 } }, true);
	still.Step(1.0f);
	CHECK(still.at == (BotScript::Point{ 5, 5, 5 }));
}

TEST("bot motion: a jump rises to its height and lands after its time; jumps come every so often")
{
	CHECK(std::abs(BotMotion::JumpRise(70, BotMotion::JumpSeconds(70) / 2) - 70) < 0.01f);
	CHECK(BotMotion::JumpRise(70, BotMotion::JumpSeconds(70)) < 0.01f);
	BotMotion::Walker w;
	w.Put({ 0, 0, 0 }, 0);
	w.Jump(70);
	CHECK(w.InAir());
	w.Step(BotMotion::JumpSeconds(70) / 2);
	CHECK(std::abs(w.Rise() - 70) < 0.5f);
	w.Jump(500);  // not again in the air
	CHECK(w.jumpHeight == 70);
	w.Step(BotMotion::JumpSeconds(70));
	CHECK(!w.InAir());
	CHECK(w.Rise() == 0.0f);

	BotMotion::Walker falls;  // from its highest down: no way up first
	falls.Put({ 0, 0, 0 }, 0);
	falls.Fall(2000);
	CHECK(falls.InAir());
	CHECK(std::abs(falls.Rise() - 2000) < 0.5f);
	falls.Step(0.1f);
	CHECK(falls.Rise() < 2000);
	falls.Step(BotMotion::JumpSeconds(2000) / 2);
	CHECK(!falls.InAir());

	w.jumpEvery = 1.0f;
	w.Step(0.6f);
	CHECK(!w.InAir());
	w.Step(0.6f);
	CHECK(w.InAir());
}

// The words a lane waits for (tools/fastlane/menustill.lane): an NPC that stands while its states come is not one heard of
// no more, and neither is said of one that walks.
TEST("bot watch: an NPC walks, stands with its states still coming, walks again, falls silent, is taken over, jumps")
{
	using namespace std::chrono_literals;
	NpcWatch::Watch          watch;
	const auto               from = NpcWatch::Clock::now();
	auto                     now = from;
	float                    x = 0;
	std::vector<std::string> said;
	const auto               run = [&](std::uint32_t a_runner, float a_speed, std::chrono::milliseconds a_for) {
		for (const auto end = now + a_for; now < end; now += 100ms) {
			x += a_speed * 0.1f;
			for (auto& what : watch.Heard(a_runner, { x, 0, 0 }, now)) {
				said.push_back(std::move(what));
			}
			CHECK(!watch.Tick(now));
		}
	};
	run(1, 80, 5s);
	CHECK((said == std::vector<std::string>{ "run by player 1", "walks" }));
	said.clear();
	run(1, 0, 2900ms);
	CHECK(said.empty());
	run(1, 0, 10s);
	CHECK(said == std::vector<std::string>{ "stands, 30 states in 3.0 s" });
	said.clear();
	run(1, 80, 5s);
	CHECK(said == std::vector<std::string>{ "walks" });
	now += 2s;
	CHECK(watch.Tick(now) == "is heard of no more");
	CHECK(!watch.Tick(now + 1min));
	said.clear();
	run(2, 80, 5s);
	CHECK(said.size() == 2 && said[0] == "run by player 2, 8 units from where player 1 had it" && said[1] == "walks");
	said.clear();
	x += 400;
	run(2, 80, 200ms);
	CHECK(said.size() == 1 && said[0] == "jumps 408 units");
}

TEST("bot script: its level and what its game rolled a levelled NPC as")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 rolllevel 40\n1 rolllevel 8 own\n2 rolled 1A66B 3DF08 37C00\n3 rolled 1A66B 3DF08 37C00 2\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 4);
	CHECK(p.actions[0].verb == V::kRollLevel);
	CHECK(p.actions[0].count == 40);
	CHECK(p.actions[0].on);
	CHECK(!p.actions[1].on);
	CHECK(p.actions[2].verb == V::kRolled);
	CHECK(p.actions[2].ref == 0x1A66B);
	CHECK(p.actions[2].item == 0x3DF08);
	CHECK(p.actions[2].ammo == 0x37C00);
	CHECK(p.actions[2].count == 0);
	CHECK(p.actions[3].count == 2);
	CHECK(!BotScript::Parse("0 rolllevel 0\n").error.empty());
	CHECK(!BotScript::Parse("0 rolllevel 1001\n").error.empty());
	CHECK(!BotScript::Parse("0 rolled 1A66B 3DF08\n").error.empty());
}


TEST("bot script: the waiting room of a new game together, and its own opening")
{
	const auto p = BotScript::Parse("0 ready\n1 ready off\n2 opening 60\n3 apart on\n4 apart off\n5 room\n6 start\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 7);
	using V = BotScript::Verb;
	CHECK(p.actions[0].verb == V::kReady && p.actions[0].on);
	CHECK(p.actions[1].verb == V::kReady && !p.actions[1].on);
	CHECK(p.actions[2].verb == V::kOpening && p.actions[2].value == 60.0f);
	CHECK(p.actions[3].verb == V::kApart && p.actions[3].on);
	CHECK(p.actions[4].verb == V::kApart && !p.actions[4].on);
	CHECK(p.actions[5].verb == V::kRoom);
	CHECK(p.actions[6].verb == V::kStart);
	CHECK(BotScript::Parse("0 apart\n").error == "line 1: wants apart on|off");
	const auto cart = BotScript::Parse("0 cart on\n1 cart off\n");
	REQUIRE(cart.actions.size() == 2);
	CHECK(cart.actions[0].verb == V::kCart && cart.actions[0].on);
	CHECK(cart.actions[1].verb == V::kCart && !cart.actions[1].on);
	CHECK(BotScript::Parse("0 cart\n").error == "line 1: wants cart on|off|making|keep|cave|out");
	const auto places = BotScript::Parse("0 cart making\n1 cart keep\n2 cart cave\n3 cart out\n");
	REQUIRE(places.actions.size() == 4);
	CHECK(places.actions[0].verb == V::kCart && !places.actions[0].on && places.actions[0].value == 2.0f);
	CHECK(places.actions[1].value == 3.0f);
	CHECK(places.actions[2].value == 4.0f);
	CHECK(places.actions[3].value == 5.0f);
	CHECK(BotScript::Parse("0 opening soon\n").error == "line 1: wants opening SECONDS");
	CHECK(BotScript::Parse("0 room now\n").error == "line 1: wants room");
	std::vector<BotScript::Action> flags;
	CHECK(BotScript::FromFlag("--ready", "1", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--opening", "30", flags) == BotScript::FlagResult::kAdded);
	CHECK(BotScript::FromFlag("--opening", "x", flags) == BotScript::FlagResult::kBad);
	REQUIRE(flags.size() == 2);
	CHECK(flags[0].verb == V::kReady && flags[1].value == 30.0f);
}

TEST("bot script: horses borrowed and lent, and one its game made to ride")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 mount spawn\n1 horse ask 1 FF000812\n2 horse back\n3 horse mine\n4 horse mine anew\n5 horse none\n6 horse call\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 7);
	CHECK(p.actions[0].verb == V::kMount);
	CHECK(p.actions[0].ref == 0);
	CHECK(p.actions[1].verb == V::kHorse);
	CHECK(p.actions[1].event == "ask");
	CHECK(p.actions[1].player == 1);
	CHECK(p.actions[1].ref == 0xFF000812);
	CHECK(p.actions[2].event == "back");
	CHECK(p.actions[3].event == "mine");
	CHECK(!p.actions[3].on);
	CHECK(p.actions[4].on);
	CHECK(p.actions[5].event == "none");
	CHECK(p.actions[6].event == "call");
	for (const auto bad : { "mount 0", "mount spawn 1", "horse", "horse ask", "horse ask 0 14", "horse ask 1 0", "horse ask 1", "horse back 1", "horse none anew", "horse mine twice", "horse ride" }) {
		CHECK(!BotScript::Parse(std::string("0 ") + bad + "\n").error.empty());
	}
}

TEST("bot script: a spawn's id given again, said or silent")
{
	const auto p = BotScript::Parse("0 respawn 23ABE\n1 respawn 68D6E silent\n");
	CHECK(p.error.empty());
	REQUIRE(p.actions.size() == 2);
	CHECK(p.actions[0].verb == BotScript::Verb::kRespawn);
	CHECK(p.actions[0].ref == 0x23ABE);
	CHECK(p.actions[0].on);
	CHECK(p.actions[1].ref == 0x68D6E);
	CHECK(!p.actions[1].on);
	CHECK(!BotScript::Parse("0 respawn\n").error.empty());
	CHECK(!BotScript::Parse("0 respawn 23ABE loud\n").error.empty());
}

TEST("bot script: a down names the safe spot its game knows, and the rules can have the new start off")
{
	const auto p = BotScript::Parse("0 down waiting\n1 down waiting spot 1 2 3\n2 down waiting spot 1 2 3 shut\n3 rules on 45 own norestart\n4 rules on 45 own duels\n5 rules off 45 2\n");
	REQUIRE(p.error.empty());
	REQUIRE(p.actions.size() == 6u);
	CHECK(p.actions[0].points.empty());
	CHECK((p.actions[1].points == std::vector<BotScript::Point>{ { 1, 2, 3 } }));
	CHECK(!p.actions[1].on);
	CHECK(p.actions[2].on);
	CHECK(p.actions[2].flags == 1);
	CHECK(p.actions[3].flags == 2);
	CHECK(p.actions[4].flags == 1);
	CHECK(p.actions[5].flags == 0);
	for (const auto bad : { "0 down up spot 1 2 3\n", "0 down waiting spot 1 2\n", "0 down waiting spot 1 2 3 open\n", "0 down waiting here 1 2 3\n", "0 rules on 45 own nothing\n" }) {
		CHECK(!BotScript::Parse(bad).error.empty());
	}
}

// A command the bot refuses stops a lane in the middle of a game: the houses lane's second step did.
TEST("bot script: every command a lane tells a bot is one the bot reads")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	int         told = 0;
	std::string refused;
	for (const auto& file : std::filesystem::directory_iterator(*root / "tools" / "fastlane")) {
		if (file.path().extension() != ".lane") {
			continue;
		}
		std::istringstream lines{ SourceTree::Read(file.path()) };
		std::string        line;
		for (int number = 1; std::getline(lines, line); ++number) {
			if (!line.starts_with("tell bot:")) {
				continue;
			}
			auto command = line.substr(std::min(line.find(' ', 9), line.size()));
			command = command.substr(0, command.find(" -- "));
			// What the lane fills in while it runs: ${X+80} or $X, a number or an id; for goto a whole place.
			std::string filled;
			for (std::size_t at = 0; at < command.size();) {
				if (command[at] != '$') {
					filled += command[at++];
					continue;
				}
				filled += command.starts_with(" goto ") ? "1 1 1" : "1";
				if (++at < command.size() && command[at] == '{') {
					at = std::min(command.find('}', at), command.size() - 1) + 1;
				} else {
					while (at < command.size() && (std::isalnum(static_cast<unsigned char>(command[at])) || command[at] == '_')) {
						++at;
					}
				}
			}
			++told;
			if (const auto error = BotScript::Parse("0" + filled).error; !error.empty()) {
				refused += "\n" + file.path().filename().string() + ":" + std::to_string(number) + filled + ": " + error;
			}
		}
	}
	if (!refused.empty()) {
		std::printf("%s\n", refused.c_str());
	}
	CHECK(refused.empty());
	CHECK(told > 100);
}
