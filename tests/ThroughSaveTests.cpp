#include "Test.h"

#include "game/ThroughSave.h"

// A friend's stand-in stays in the world through a save, kept out of it by the engine's temporary flag
// (src/game/ThroughSave.h).

namespace
{
	ThroughSave::StandIn Standing()
	{
		return { .there = true, .disabled = false, .anchored = true };
	}
}

TEST("through save: a stand-in standing in a cell stays through the save")
{
	CHECK(ThroughSave::Stays(Standing()));
}

TEST("through save: one gone, disabled, out of a cell, seated or riding goes as before")
{
	auto s = Standing();
	s.there = false;
	CHECK(!ThroughSave::Stays(s));
	s = Standing();
	s.disabled = true;
	CHECK(!ThroughSave::Stays(s));
	s = Standing();
	s.anchored = false;
	CHECK(!ThroughSave::Stays(s));
	s = Standing();
	s.seated = true;
	CHECK(!ThroughSave::Stays(s));
	s = Standing();
	s.riding = true;
	CHECK(!ThroughSave::Stays(s));
}

TEST("through save: the flag is bit 14 and comes off alone")
{
	CHECK(ThroughSave::TEMPORARY == 0x4000u);
	CHECK(ThroughSave::Without(0x4000u | 0x20u | 0x400u) == (0x20u | 0x400u));
	CHECK(ThroughSave::Without(0x8u) == 0x8u);
}

TEST("through save: a form is kept once, with the bit added to its flags")
{
	ThroughSave::Book book;
	int               a = 0;
	const auto        flags = book.Keep(0xFF000801, &a, 0x400);
	REQUIRE(flags.has_value());
	CHECK(*flags == (0x400u | ThroughSave::TEMPORARY));
	CHECK(book.Has(&a));
	CHECK(!book.Keep(0xFF000801, &a, 0x400).has_value());  // listed already
	CHECK(book.Size() == 1);
}

TEST("through save: a form that has the bit already, no id or no form is not touched")
{
	ThroughSave::Book book;
	int               a = 0;
	CHECK(!book.Keep(0xFF000801, &a, ThroughSave::TEMPORARY).has_value());  // the engine's own temporary form
	CHECK(!book.Keep(0, &a, 0).has_value());
	CHECK(!book.Keep(0xFF000801, nullptr, 0).has_value());
	CHECK(book.Empty());
}

TEST("through save: the book holds at most MAX_KEPT")
{
	ThroughSave::Book book;
	std::vector<int>  forms(ThroughSave::MAX_KEPT + 1);
	for (std::size_t i = 0; i < ThroughSave::MAX_KEPT; ++i) {
		CHECK(book.Keep(static_cast<std::uint32_t>(0xFF000800 + i), &forms[i], 0).has_value());
	}
	CHECK(!book.Keep(0xFF100000, &forms.back(), 0).has_value());
	CHECK(book.Size() == ThroughSave::MAX_KEPT);
}

TEST("through save: after the save only the forms still under their ids are given back, and the book is emptied")
{
	ThroughSave::Book book;
	int               a = 0;
	int               b = 0;
	int               other = 0;
	(void)book.Keep(0xFF000801, &a, 0);
	(void)book.Keep(0xFF000802, &b, 0);
	const auto back = book.TakeBack([&](std::uint32_t a_id) -> const void* {
		return a_id == 0xFF000801 ? static_cast<const void*>(&a) : static_cast<const void*>(&other);  // b's id names another now
	});
	REQUIRE(back.size() == 1);
	CHECK(back[0].form == &a);
	CHECK(back[0].id == 0xFF000801u);
	CHECK(book.Empty());
	CHECK(!book.Has(&a));
}

TEST("through save: a stand-in in a cell that is not attached is kept out of its changes; attached, out of any cell or gone it is not (TLA+ SavePath F2)")
{
	CHECK(ThroughSave::KeptOutWhileDetached({ .there = true, .cell = true, .attached = false }));
	CHECK(!ThroughSave::KeptOutWhileDetached({ .there = true, .cell = true, .attached = true }));
	CHECK(!ThroughSave::KeptOutWhileDetached({ .there = true, .cell = false, .attached = false }));
	CHECK(!ThroughSave::KeptOutWhileDetached({ .there = false, .cell = true, .attached = false }));
}

TEST("through save: the detached book gives back only those let go of and drops the gone, keeping the rest (TLA+ SavePath F2)")
{
	ThroughSave::Book book;
	int               stays = 0;
	int               back = 0;
	int               gone = 0;
	REQUIRE(book.Keep(0xFF000801, &stays, 0).has_value());
	REQUIRE(book.Keep(0xFF000802, &back, 0).has_value());
	REQUIRE(book.Keep(0xFF000803, &gone, 0).has_value());
	const auto now = [&](std::uint32_t a_id) -> const void* {
		return a_id == 0xFF000801 ? static_cast<const void*>(&stays) : a_id == 0xFF000802 ? static_cast<const void*>(&back) : nullptr;  // the third went with its cell
	};
	const auto released = book.TakeBackIf(now, [&](const void* a_form) { return a_form == &back; });
	REQUIRE(released.back.size() == 1);
	CHECK(released.back[0].form == &back);
	REQUIRE(released.gone.size() == 1);
	CHECK(released.gone[0].id == 0xFF000803u);
	CHECK(book.Size() == 1);
	CHECK(book.Has(&stays));
	CHECK(!book.Has(&back));
	CHECK(!book.Has(&gone));
}
