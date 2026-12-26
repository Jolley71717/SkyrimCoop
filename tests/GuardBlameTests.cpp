#include "GuardBlame.h"
#include "Test.h"

#include <vector>

namespace
{
	using Names = std::vector<std::string_view>;
	using GuardBlame::Seen;
	using PoolRules::Finding;

	constexpr std::string_view GAME = "SkyrimSE.exe";
	constexpr std::string_view OURS = "SkyrimCoop.dll";

	// As seen in a game: a file's stream that another plugin opens and closes, written to after its free.
	const Names MADE{ GAME, GAME, GAME, "skee64.dll", "skee64.dll", "skse64_1_7_104.dll", GAME };
	const Names FREED{ GAME, GAME, "skee64.dll", "skee64.dll", "skse64_1_7_104.dll", GAME };

	Seen Others() { return { .what = Finding::kWrittenAfterFree, .closing = true, .madeThread = 7, .freedThread = 7, .made = MADE, .freed = FREED }; }
	auto Judge(const Seen& a_seen) { return GuardBlame::Other(a_seen, GAME, OURS); }
}

TEST("guard's blame: what a plugin made and freed, found written to as the game closes, is that plugin's own")
{
	CHECK(Judge(Others()) == "skee64.dll");
	auto        seen = Others();
	const Names through{ "ucrtbase.dll", "VCRUNTIME140.dll", "SKSE_Other.dll" };
	const Names other{ "skyrimse.exe", "MSVCP140.dll", "skse_other.dll" };
	seen.made = through;
	seen.freed = other;
	CHECK(Judge(seen) == "SKSE_Other.dll");
}

TEST("guard's blame: found while the game is played it is an error")
{
	auto seen = Others();
	seen.closing = false;
	CHECK(!Judge(seen));
}

TEST("guard's blame: any other fault than a write after the free is an error")
{
	auto seen = Others();
	for (const auto what : { Finding::kNone, Finding::kFreedTwice, Finding::kWrongAddress, Finding::kListBroken, Finding::kGivenWhileInUse }) {
		seen.what = what;
		CHECK(!Judge(seen));
	}
}

TEST("guard's blame: made and freed on two threads, or on one not known, is an error")
{
	auto seen = Others();
	seen.freedThread = 8;
	CHECK(!Judge(seen));
	seen.madeThread = seen.freedThread = 0;
	CHECK(!Judge(seen));
}

TEST("guard's blame: made by one plugin and freed by another is an error")
{
	auto        seen = Others();
	const Names other{ GAME, "other.dll", "skee64.dll" };
	seen.freed = other;
	CHECK(!Judge(seen));
}

TEST("guard's blame: made or freed by the game alone is an error")
{
	const Names game{ GAME, GAME, GAME };
	auto        seen = Others();
	seen.made = game;
	CHECK(!Judge(seen));
	seen = Others();
	seen.freed = game;
	CHECK(!Judge(seen));
	seen.made = game;
	CHECK(!Judge(seen));
}

TEST("guard's blame: with our own module anywhere among the callers it is an error")
{
	const Names freed{ OURS, GAME };
	const Names behind{ GAME, "skee64.dll", GAME, "skyrimcoop.dll" };
	auto        seen = Others();
	seen.freed = freed;
	CHECK(!Judge(seen));
	seen.freed = behind;
	CHECK(!Judge(seen));
	seen = Others();
	seen.made = behind;
	CHECK(!Judge(seen));
	CHECK(!GuardBlame::Other(Others(), GAME, ""));  // our name not known: it could be there
	CHECK(!GuardBlame::Other(Others(), "", OURS));
}

TEST("guard's blame: a block where a reference is known is an error, as the mod may have acted on it")
{
	auto seen = Others();
	seen.reference = true;
	CHECK(!Judge(seen));
}

TEST("guard's blame: callers that are not known, or one of no module before the plugin, are an error")
{
	const Names unclear{ GAME, "", "skee64.dll" };
	auto        seen = Others();
	seen.made = {};
	CHECK(!Judge(seen));
	seen = Others();
	seen.freed = {};
	CHECK(!Judge(seen));
	seen.freed = unclear;
	CHECK(!Judge(seen));
}

TEST("guard's blame: a few of each plugin are written out, the rest counted")
{
	GuardBlame::Book book;
	CHECK(book.Names() == "none");
	std::uint64_t said = 0;
	for (int i = 0; i < 108; ++i) {
		const auto number = book.Add("skee64.dll");
		said += number <= GuardBlame::Book::WHOLE || GuardBlame::Book::Counted(number);
	}
	CHECK(said == 6);  // 1, 2, 3 whole; the count at 4, 10 and 100
	CHECK(book.Add("Other Plugin.dll") == 1);  // its own few
	CHECK(book.Add("SKEE64.DLL") == 109);
	CHECK(book.All() == 110);
	CHECK(book.Names() == "skee64.dll:109,Other_Plugin.dll:1");
}
