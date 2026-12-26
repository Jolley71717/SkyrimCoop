#include "GuardBlame.h"
#include "SourceTree.h"
#include "Test.h"

#include <array>
#include <cstring>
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
	std::optional<std::string_view> Judge(const Seen& a_seen)
	{
		const auto verdict = GuardBlame::Other(a_seen, GAME, OURS);
		return verdict ? std::optional{ verdict->module } : std::nullopt;
	}

	// As seen in a game, long before its end: a plugin's stream lets go of its counted part once more after its free.
	const Names OPENED{ GAME, GAME, GAME, GAME, GAME, "other.dll", "other.dll", "skse64_1_7_104.dll", GAME };
	const Names CLOSED{ GAME, GAME, GAME, GAME, "other.dll", "other.dll", "skse64_1_7_104.dll", GAME };
	Seen        Release() { return { .what = Finding::kWrittenAfterFree, .released = true, .plugins = true, .madeThread = 7, .freedThread = 7, .made = OPENED, .freed = CLOSED }; }

	// A block of 64 bytes with a_count at 16, and what a_change makes of it.
	template <class Change>
	bool Shape(std::uint32_t a_count, Change&& a_change, std::uint32_t a_size = 64)
	{
		std::array<std::uint8_t, 64> was{};
		for (std::size_t i = 0; i < was.size(); ++i) {
			was[i] = static_cast<std::uint8_t>(i * 7 + 1);
		}
		std::memcpy(was.data() + 16, &a_count, 4);
		auto is = was;
		a_change(is);
		return PoolRules::ReleasedOnceMore(is.data(), was.data(), a_size);
	}
	auto Minus(std::uint32_t a_by, std::size_t a_at = 16)
	{
		return [=](auto& a_block) {
			std::uint32_t count = 0;
			std::memcpy(&count, a_block.data() + a_at, 4);
			count -= a_by;
			std::memcpy(a_block.data() + a_at, &count, 4);
		};
	}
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

TEST("guard's blame: a plugin's own count, let go of once more after the free, is that plugin's own at any time")
{
	CHECK(Judge(Release()) == "other.dll");
	CHECK(GuardBlame::Other(Release(), GAME, OURS)->released);
	auto seen = Release();
	seen.closing = true;
	CHECK(GuardBlame::Other(seen, GAME, OURS)->released);  // told by its shape then too, so counted as one
	seen.released = false;
	CHECK(Judge(seen) == "other.dll");
	CHECK(!GuardBlame::Other(seen, GAME, OURS)->released);
}

TEST("guard's blame: while the game is played, any other write than that one is an error")
{
	auto seen = Release();
	seen.released = false;
	CHECK(!Judge(seen));
	seen = Release();
	seen.what = Finding::kFreedTwice;
	CHECK(!Judge(seen));
}

TEST("guard's blame: while the game is played, that write with us among the callers is an error")
{
	const Names behind{ GAME, "other.dll", GAME, "skyrimcoop.dll" };
	const Names own{ GAME, OURS, GAME };
	for (const auto& ours : { behind, own }) {
		auto seen = Release();
		seen.made = ours;
		CHECK(!Judge(seen));
		seen = Release();
		seen.freed = ours;
		CHECK(!Judge(seen));
		seen.made = ours;
		CHECK(!Judge(seen));
	}
}

TEST("guard's blame: while the game is played, that write on two threads or one not known is an error")
{
	auto seen = Release();
	seen.freedThread = 8;
	CHECK(!Judge(seen));
	seen.madeThread = seen.freedThread = 0;
	CHECK(!Judge(seen));
}

TEST("guard's blame: while the game is played, that write to what two plugins made and freed is an error")
{
	const Names another{ GAME, "another.dll", "other.dll" };
	auto        seen = Release();
	seen.freed = another;
	CHECK(!Judge(seen));
}

TEST("guard's blame: while the game is played, that write with any caller not known is an error")
{
	const Names behind{ GAME, "other.dll", "", GAME };  // behind the plugin: it could be anyone's
	for (const auto& unclear : { Names{}, behind }) {
		auto seen = Release();
		seen.made = unclear;
		CHECK(!Judge(seen));
		seen = Release();
		seen.freed = unclear;
		CHECK(!Judge(seen));
	}
}

TEST("guard's blame: while the game is played, that write where a reference is known is an error")
{
	auto seen = Release();
	seen.reference = true;
	CHECK(!Judge(seen));
}

TEST("guard's blame: while the game is played, that write to what SKSE or Windows made and freed is an error")
{
	auto        seen = Release();
	const Names skse{ GAME, "skse64_1_7_104.dll", GAME };
	seen.made = seen.freed = skse;
	seen.plugins = false;  // as OfPlugins says of both
	CHECK(!Judge(seen));
	CHECK(GuardBlame::OfPlugins(L"\\Device\\HarddiskVolume3\\Skyrim Special Edition\\Data\\SKSE\\Plugins\\other.dll"));
	CHECK(GuardBlame::OfPlugins(L"\\Device\\HarddiskVolume3\\mods\\Other\\skse\\plugins\\other.dll"));  // as a mod manager keeps it
	CHECK(!GuardBlame::OfPlugins(L"\\Device\\HarddiskVolume3\\Skyrim Special Edition\\skse64_1_7_104.dll"));
	CHECK(!GuardBlame::OfPlugins(L"\\Device\\HarddiskVolume3\\Windows\\System32\\d3d11.dll"));
	CHECK(!GuardBlame::OfPlugins(L"\\Device\\HarddiskVolume3\\notskse\\plugins\\other.dll"));
	CHECK(!GuardBlame::OfPlugins(L"other.dll"));
	CHECK(!GuardBlame::OfPlugins(L""));
}

TEST("guard's blame: the shape is a count that held no reference, one reference less, and not a byte besides")
{
	CHECK(Shape(0x10, Minus(0x1000)));
	CHECK(Shape(0, Minus(0x1000)));
	CHECK(Shape(0xFFF, Minus(0x1000)));
	CHECK(!Shape(0x10, [](auto&) {}));
	CHECK(!Shape(0x10, Minus(0x2000)));  // released twice
	CHECK(!Shape(0x10, Minus(0x1001)));
	CHECK(!Shape(0x10, Minus(static_cast<std::uint32_t>(-0x1000))));  // taken, not released
	CHECK(!Shape(0x1010, Minus(0x1000)));  // it still held one
	CHECK(!Shape(0xFFFFF010, Minus(0x1000)));
	for (const std::size_t at : { 0, 8, 12, 20, 24, 60 }) {
		CHECK(!Shape(0x10, Minus(0x1000, at)));  // another place
	}
	for (std::size_t at = 0; at < 64; ++at) {  // one more byte, any
		CHECK(!Shape(0x10, [&](auto& a_block) {
			Minus(0x1000)(a_block);
			a_block[at] ^= 1;
		}));
	}
	CHECK(!Shape(0x10, Minus(0x1000), 16));  // too small to have a count there
	CHECK(Shape(0x10, Minus(0x1000), 24));
}

TEST("guard's blame: every finding is judged before the limit of what is written out, and one judged asks for no dump")
{
	const auto root = SourceTree::Root();
	REQUIRE(root.has_value());
	const auto source = SourceTree::Read(*root / "src/game/MemoryGuard.cpp");
	const auto body = [&](std::string_view a_begin) {
		const auto from = source.find(a_begin);
		REQUIRE(from != std::string::npos);
		return std::string_view{ source }.substr(from, source.find("\n\t\t}\n", from) - from);
	};
	const auto found = body("void OnFound(const PoolGuard::Report& a_report)");
	CHECK(found.find("if (IsOther(a_report)) {\n\t\t\t\treturn;") < found.find("Say("));
	CHECK(!body("void SayOther(").contains("AskForDump"));
	CHECK(!body("bool IsOther(").contains("said"));
}
