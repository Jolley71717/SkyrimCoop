#include "Test.h"

#include "NoticeRules.h"

#include <chrono>

// A HUD message that stays (src/NoticeRules.h).

using namespace std::chrono_literals;

TEST("notice: one that is to stay is said again before the last is gone, for some 20 seconds, then no more")
{
	constexpr auto        T0 = NoticeRules::Clock::time_point{} + 100s;
	constexpr auto        LINE = 3333ms;  // the HUD's movie: 80 frames, 24 a second
	NoticeRules::Repeated notice;
	CHECK(!notice.Next(T0, true));
	notice.Start("The game crashed.");
	auto gone = T0;
	int  said = 0;
	for (auto now = T0; now < T0 + 60s; now += 16ms) {
		if (const auto text = notice.Next(now, true)) {
			CHECK(*text == "The game crashed.");
			CHECK(now <= gone);
			gone = now + LINE;
			++said;
		}
	}
	CHECK(said == NoticeRules::Repeated::TIMES);
	CHECK(gone - T0 >= 20s && gone - T0 < 25s);
}

TEST("notice: it waits while nobody could read it, and a menu half-way takes nothing of it")
{
	constexpr auto        T0 = NoticeRules::Clock::time_point{} + 100s;
	NoticeRules::Repeated notice;
	notice.Start("A");
	CHECK(!notice.Next(T0, false));  // the main menu
	CHECK(!notice.Next(T0 + 60s, false));
	CHECK(notice.Next(T0 + 61s, true));
	CHECK(!notice.Next(T0 + 62s, true));
	CHECK(!notice.Next(T0 + 80s, false));
	CHECK(notice.Next(T0 + 90s, true));
	CHECK(notice.ToSay() == NoticeRules::Repeated::TIMES - 2);
}

TEST("notice: once the player knows, or left for the main menu, it is said no more; but never not at all")
{
	constexpr auto        T0 = NoticeRules::Clock::time_point{} + 100s;
	NoticeRules::Repeated notice;
	notice.Seen();
	CHECK(!notice.Next(T0, true));  // nothing to say
	notice.Start("A");
	notice.Left();  // the main menu they start at
	CHECK(notice.ToSay() == NoticeRules::Repeated::TIMES);
	CHECK(notice.Next(T0, true));
	notice.Left();
	CHECK(!notice.Next(T0 + 60s, true));

	notice.Start("B");
	notice.Seen();  // before it was said once
	notice.Seen();
	CHECK(notice.Next(T0 + 70s, true) == std::optional<std::string>{ "B" });
	CHECK(!notice.Next(T0 + 80s, true));

	notice.Start("C");
	CHECK(notice.Next(T0 + 90s, true));
	CHECK(notice.Next(T0 + 93s, true));
	notice.Seen();
	CHECK(!notice.Next(T0 + 96s, true));
}
