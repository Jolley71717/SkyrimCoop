#include "Test.h"

#include "steam/AccountNames.h"

// Steam's names for the accounts that ask to join, read on the main thread for the server's (src/steam/AccountNames.h).

namespace
{
	using namespace std::chrono_literals;
	constexpr AccountNames::Clock::time_point START{ std::chrono::hours{ 1 } };
	constexpr std::uint64_t                   BOB = 0x0110000100000B0B;
}

TEST("account names: known once the main thread has read them, and read again as they can change")
{
	AccountNames names;
	CHECK(names.Due(START).empty());
	CHECK(names.Of(BOB, START) == AccountNames::Account{});
	CHECK(!names.Of(BOB, START).steamFriend);  // not looked at yet, which is not "no friend"
	CHECK(names.Due(START) == std::vector{ BOB });
	CHECK(names.Due(START + 500ms).empty());
	CHECK(!names.Read(BOB, { "bob_the_nord", true }, START));
	CHECK((names.Of(BOB, START) == AccountNames::Account{ "bob_the_nord", true }));
	CHECK(names.Due(START + 1s) == std::vector{ BOB });
	CHECK(names.Of(0, START) == AccountNames::Account{});
	CHECK(names.Due(START + 2s) == std::vector{ BOB });  // no account: nothing to read
}

TEST("account names: Steam is asked for a name it does not know, but not on every read")
{
	AccountNames names;
	(void)names.Of(BOB, START);
	CHECK(names.Read(BOB, { "[unknown]", false }, START));
	CHECK((names.Of(BOB, START) == AccountNames::Account{ "", false }));
	CHECK(!names.Read(BOB, { "", false }, START + 1s));
	CHECK(names.Read(BOB, { "", false }, START + 10s));
	CHECK(!names.Read(BOB, { "bob_the_nord", false }, START + 30s));
}

TEST("account names: one nobody asks about any more is forgotten, and only so many are kept")
{
	AccountNames names;
	(void)names.Of(BOB, START);
	CHECK(names.Due(START + 61s).empty());
	CHECK(!names.Read(BOB, { "", false }, START + 61s));
	for (std::uint64_t id = 1; id <= AccountNames::MOST + 5; ++id) {
		(void)names.Of(id, START + 61s);
	}
	CHECK(names.Due(START + 61s).size() == AccountNames::MOST);
}
