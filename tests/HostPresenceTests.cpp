#include "Test.h"

#include "steam/HostPresence.h"

// Which friend the friends list marks as hosting (src/steam/HostPresence.h).

TEST("host presence: only a friend whose own key says hosting, with a lobby, is listed as hosting")
{
	using HostPresence::Hosts;
	CHECK(Hosts("1", 0x0186000000000001ull));
	CHECK(!Hosts("", 0x0186000000000001ull));   // a friend who joined a room: its lobby advertised, no host key
	CHECK(!Hosts("0", 0x0186000000000001ull));
	CHECK(!Hosts("1", 0));                       // hosting, but no lobby open yet: nothing to join
	CHECK(HostPresence::ValueFor(true) == "1");
	CHECK(HostPresence::ValueFor(false).empty());
	CHECK(Hosts(HostPresence::ValueFor(true), 1));
	CHECK(!Hosts(HostPresence::ValueFor(false), 1));
}
