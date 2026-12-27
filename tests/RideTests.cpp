#include "Test.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "RideBook.h"
#include "ServerFixture.h"
#include "game/NpcRules.h"
#include "game/RideRules.h"
#include "game/StandInRules.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>

// Riding (docs/DESIGN.md, "Riding"): who rides what on the wire, the server's book of it, how a game seats a friend's
// stand-in or a copy on its mount, what it says of its own riders, and how a mount goes with its rider's game.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Ride = Protocol::Ride;
	using Act = RideRules::Act;
	using Steady = std::chrono::steady_clock;

	constexpr Protocol::NpcKey HORSE{ 0x00068D07, 0 };
	constexpr Protocol::NpcKey OTHER_HORSE{ 0x00068D08, 0 };
	constexpr Protocol::NpcKey SOLDIER{ 0x00012345, 0 };
	constexpr Protocol::NpcKey PLACED_HORSE_OF_1{ 0xFF000801, 1 };

	Ride PlayerOn(std::uint32_t a_player, Protocol::NpcKey a_mount) { return Ride{ .player = a_player, .rider = {}, .mount = a_mount, .on = true }; }
	Ride PlayerOff(std::uint32_t a_player) { return Ride{ .player = a_player, .rider = {}, .mount = {}, .on = false }; }
	Ride NpcOn(Protocol::NpcKey a_rider, Protocol::NpcKey a_mount) { return Ride{ .player = 0, .rider = a_rider, .mount = a_mount, .on = true }; }
	Ride NpcOff(Protocol::NpcKey a_rider) { return Ride{ .player = 0, .rider = a_rider, .mount = {}, .on = false }; }

	using Names = std::vector<std::string>;

	// The host's and a guest's load orders: B.esp is 03 in the host's game and 01 in the guest's; Extra.esp is the
	// host's alone.
	struct Edges
	{
		Names           host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "B.esp", "Extra.esp" }, {});
		Names           guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp" }, {});
		Names           session;
		FormIds::Mapper hostEdge;
		FormIds::Mapper guestEdge;

		Edges()
		{
			FormIds::Extend(session, host);
			FormIds::Extend(session, guest);
			hostEdge = FormIds::Mapper(host, session);
			guestEdge = FormIds::Mapper(guest, session);
		}

		std::vector<std::uint8_t> HostToGuest(const std::vector<std::uint8_t>& a_packet) const
		{
			auto       out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
			const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
			auto       in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
			return in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
		}
	};

	template <class T, class Decode>
	std::vector<T> SentOf(Fixture& a_fixture, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<T> out;
		for (auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				CHECK(sent.reliable);
				if (auto msg = a_decode(sent.data)) {
					out.push_back(std::move(*msg));
				}
			}
		}
		return out;
	}

	void AllIn(Fixture& a_f, PeerId a_count)
	{
		const char* names[] = { "Ada", "Bo", "Cy", "Di" };
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			REQUIRE(a_f.Join(peer, Fixture::MakeHello(names[peer - 1])));
		}
		REQUIRE(a_f.fake->Settle());
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			(void)a_f.fake->Take(peer);
		}
	}

	auto RunsNone() { return [](const Protocol::NpcKey&) { return false; }; }
	auto RunsSoldier() { return [](const Protocol::NpcKey& a_key) { return a_key == SOLDIER; }; }
}

// ---- the message ----

TEST("ride protocol: rides read back as they were written, as message 55 of protocol 14, and carry forms")
{
	const Protocol::Rides rides{ .sender = 2, .full = true, .rides = { PlayerOn(2, HORSE), NpcOn(SOLDIER, PLACED_HORSE_OF_1), NpcOff(PLACED_HORSE_OF_1), PlayerOff(3), Ride{ .player = 4, .mount = HORSE, .on = true, .air = true } } };
	CHECK(Protocol::DecodeRides(Protocol::Encode(rides)) == rides);
	CHECK(Protocol::PeekType(Protocol::Encode(rides)) == MT::kRides);
	CHECK(Protocol::DecodeRides(Protocol::Encode(Protocol::Rides{})) == Protocol::Rides{});
	static_assert(static_cast<int>(MT::kRides) == 55);
	static_assert(Protocol::VERSION >= 12);
	CHECK(FormTranslate::CarriesForms(MT::kRides));
}

TEST("ride protocol: the longest fits; a ride of nobody, a player's naming an NPC, a bad on, a mount of a spawner and no id, or too many are refused")
{
	Protocol::Rides many{ .full = true };
	for (std::uint32_t i = 0; i < Protocol::MAX_RIDES; ++i) {
		many.rides.push_back(NpcOn({ 0x00100000 + i, 0 }, { 0xFF000100 + i, 1 }));
	}
	const auto bytes = Protocol::Encode(many);
	CHECK(bytes.size() == Protocol::MAX_RIDES_SIZE);
	CHECK(Protocol::DecodeRides(bytes) == many);
	// One more is cut at the limit by the writer.
	many.rides.push_back(NpcOn(SOLDIER, HORSE));
	CHECK(Protocol::DecodeRides(Protocol::Encode(many))->rides.size() == Protocol::MAX_RIDES);

	CHECK(!Protocol::DecodeRides(Protocol::Encode(Protocol::Rides{ .rides = { NpcOn({ 0, 0 }, HORSE) } })));
	CHECK(!Protocol::DecodeRides(Protocol::Encode(Protocol::Rides{ .rides = { NpcOn(SOLDIER, { 0, 1 }) } })));
	// The writer leaves a player's NPC out; written by hand, a player's ride that names one is refused.
	auto withNpc = Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } });
	withNpc[1 + 4 + 1 + 1 + 4] = 0x01;
	CHECK(!Protocol::DecodeRides(withNpc));
	auto badOn = Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } });
	badOn.back() = 2;  // in the air, and on nothing
	CHECK(!Protocol::DecodeRides(badOn));
	badOn.back() = 4;
	CHECK(!Protocol::DecodeRides(badOn));
	badOn.back() = 5;
	CHECK(!Protocol::DecodeRides(badOn));
	badOn.back() = 3;
	REQUIRE(Protocol::DecodeRides(badOn));
	CHECK(Protocol::DecodeRides(badOn)->rides[0].on);
	CHECK(Protocol::DecodeRides(badOn)->rides[0].air);
	auto badFull = Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } });
	badFull[5] = 2;
	CHECK(!Protocol::DecodeRides(badFull));
	auto tooMany = Protocol::Encode(Protocol::Rides{});
	tooMany[6] = static_cast<std::uint8_t>(Protocol::MAX_RIDES + 1);
	CHECK(!Protocol::DecodeRides(tooMany));
	auto shortOne = Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } });
	shortOne.pop_back();
	CHECK(!Protocol::DecodeRides(shortOne));
	auto longOne = Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } });
	longOne.push_back(0);
	CHECK(!Protocol::DecodeRides(longOne));
	// A player on foot, a mount none: a ride that holds.
	CHECK(Protocol::RideHolds(PlayerOff(1)));
	CHECK(!Protocol::RideHolds(Ride{}));
}

TEST("ride form translate: an NPC rider the reader lacks is left out; a mount it lacks becomes none, the ride kept")
{
	const Edges            e;
	const Protocol::NpcKey ofB{ 0x03000ABC, 0 };      // B.esp's reference in the host's numbering
	const Protocol::NpcKey ofExtra{ 0x04000ABC, 0 };  // Extra.esp's: the guest lacks it
	const Protocol::NpcKey inGuest{ 0x01000ABC, 0 };
	const Protocol::NpcKey ofSkyrim{ 0x00013BBF, 0 };

	const auto rides = Protocol::DecodeRides(e.HostToGuest(Protocol::Encode(Protocol::Rides{ .sender = 1,
		.rides = { PlayerOn(1, ofB), PlayerOn(2, ofExtra), NpcOn(ofExtra, ofSkyrim), NpcOn(ofSkyrim, ofExtra), NpcOn(ofB, PLACED_HORSE_OF_1), NpcOff(ofSkyrim) } })));
	REQUIRE(rides);
	CHECK(rides->sender == 1u);
	CHECK(rides->rides == std::vector<Ride>({ PlayerOn(1, inGuest), PlayerOn(2, {}), NpcOn(ofSkyrim, {}), NpcOn(inGuest, PLACED_HORSE_OF_1), NpcOff(ofSkyrim) }));
}

// ---- the server's book ----

TEST("ride book: a player says only their own ride, an NPC's only its runner; each change once; an end of nothing is nothing")
{
	RideBook::Book book;
	CHECK(book.Take(1, { PlayerOn(1, HORSE) }, RunsNone()) == std::vector<Ride>({ PlayerOn(1, HORSE) }));
	CHECK(book.Take(1, { PlayerOn(1, HORSE) }, RunsNone()).empty());  // the same again
	CHECK(book.Take(2, { PlayerOn(1, OTHER_HORSE) }, RunsNone()).empty());  // not Bo's to say
	CHECK(book.Take(1, { PlayerOn(1, OTHER_HORSE) }, RunsNone()) == std::vector<Ride>({ PlayerOn(1, OTHER_HORSE) }));
	CHECK(book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsNone()).empty());  // Ada does not run the soldier
	CHECK(book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	CHECK(book.Take(0, { PlayerOn(0, HORSE) }, RunsNone()).empty());
	CHECK(book.Refused() == 3u);
	CHECK(book.Count() == 2u);
	CHECK(book.Take(2, { PlayerOff(2) }, RunsNone()).empty());  // Bo was riding nothing
	// An end is passed on as an end, whatever mount it names.
	CHECK(book.Take(1, { Ride{ .player = 1, .rider = {}, .mount = HORSE, .on = false } }, RunsNone()) == std::vector<Ride>({ PlayerOff(1) }));
	CHECK(book.All() == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
}

TEST("ride book: a mount that takes off or lands is a change, passed on once, and a joiner hears where it is now")
{
	RideBook::Book book;
	const auto     none = [](const Protocol::NpcKey&) { return false; };
	auto           ride = PlayerOn(1, HORSE);
	CHECK(book.Take(1, { ride }, none).size() == 1);
	ride.air = true;
	CHECK(book.Take(1, { ride }, none) == std::vector<Ride>{ ride });
	CHECK(book.Take(1, { ride }, none).empty());
	CHECK(book.All() == std::vector<Ride>{ ride });
	CHECK(book.On(1, HORSE));
	CHECK(book.Take(1, { PlayerOff(1) }, none) == std::vector<Ride>{ PlayerOff(1) });
}

TEST("ride book: a player who leaves takes their ride and their NPCs' with them; owed changes go as their newest state")
{
	RideBook::Book book;
	(void)book.Take(1, { PlayerOn(1, HORSE), NpcOn(SOLDIER, OTHER_HORSE) }, RunsSoldier());
	(void)book.Take(2, { PlayerOn(2, PLACED_HORSE_OF_1) }, RunsNone());
	const auto ended = book.Leave(1);
	CHECK(ended.size() == 2u);
	CHECK(std::ranges::find(ended, PlayerOff(1)) != ended.end());
	CHECK(std::ranges::find(ended, NpcOff(SOLDIER)) != ended.end());
	CHECK(book.All() == std::vector<Ride>({ PlayerOn(2, PLACED_HORSE_OF_1) }));

	// Bo's change past the budget is owed; the newest state goes, an end as an end.
	book.Owe(2, PlayerOn(2, PLACED_HORSE_OF_1));
	CHECK(book.Owes(2));
	(void)book.Take(2, { PlayerOff(2) }, RunsNone());
	Ride next;
	CHECK(book.NextOwed(2, next));
	CHECK(next == PlayerOff(2));
	CHECK(!book.Owes(2));
	CHECK(!book.NextOwed(2, next));
	book.Owe(3, PlayerOn(3, HORSE));
	book.Clear();
	CHECK(!book.Owes(3));
	CHECK(book.Count() == 0u);
}

TEST("ride book: an NPC handed to another game is that game's to say; its same ride from it is passed on, and the old runner's leave does not end it")
{
	RideBook::Book book;
	CHECK(book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	// The soldier goes to Bo, who says the same ride: a change (its sender), passed on.
	CHECK(book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	CHECK(book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()).empty());  // and once only
	// Ada leaves: the soldier rides on, Bo's word.
	CHECK(book.Leave(1).empty());
	CHECK(book.All() == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	// Bo leaves: it ends.
	CHECK(book.Leave(2) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	// Handed over on foot: the new runner's end ends it.
	(void)book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	CHECK(book.Take(2, { NpcOff(SOLDIER) }, RunsSoldier()) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(book.Count() == 0u);
}

TEST("ride server: a handover's ride goes to every other game, the old runner's too, with the new runner named; the old runner's leave keeps it")
{
	Fixture f;
	AllIn(f, 3);
	const auto claim = [&](PeerId a_peer, Protocol::ClaimWhy a_why) {
		f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { SOLDIER, a_why } } }));
		REQUIRE(f.fake->Settle());
		for (PeerId peer = 1; peer <= 3; ++peer) {
			(void)f.fake->Take(peer);
		}
	};
	claim(1, Protocol::ClaimWhy::kHave);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { NpcOn(SOLDIER, HORSE) } }));
	REQUIRE(f.fake->Settle());
	for (PeerId peer = 1; peer <= 3; ++peer) {
		(void)f.fake->Take(peer);
	}
	// Ada lets go of the soldier and Bo takes it; Bo's game says the ride it shows.
	claim(1, Protocol::ClaimWhy::kRelease);
	claim(2, Protocol::ClaimWhy::kHave);
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rides{ .rides = { NpcOn(SOLDIER, HORSE) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		const auto heard = SentOf<Protocol::Rides>(f, peer, MT::kRides, Protocol::DecodeRides);
		REQUIRE(heard.size() == 1u);
		CHECK(heard[0].sender == 2u);
		CHECK(heard[0].rides == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	}
	// Ada's late word of it (she runs it no more) is nobody's.
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { NpcOff(SOLDIER) } }));
	REQUIRE(f.fake->Settle());
	CHECK(SentOf<Protocol::Rides>(f, 3, MT::kRides, Protocol::DecodeRides).empty());
	// Ada leaves: Cy is told no end of the soldier's ride.
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	for (const auto& msg : SentOf<Protocol::Rides>(f, 3, MT::kRides, Protocol::DecodeRides)) {
		CHECK(std::ranges::find(msg.rides, NpcOff(SOLDIER)) == msg.rides.end());
	}
}

TEST("ride server: a ride goes to the others with its sender named, only from whoever may say it; a joiner hears them all; a leaver's end")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { SOLDIER, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Bo's word of Ada's ride and of Ada's soldier is nobody's.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE), NpcOn(SOLDIER, HORSE) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());

	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .sender = 99, .rides = { PlayerOn(1, HORSE), NpcOn(SOLDIER, OTHER_HORSE), PlayerOn(2, HORSE) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	const auto toBo = SentOf<Protocol::Rides>(f, 2, MT::kRides, Protocol::DecodeRides);
	REQUIRE(toBo.size() == 1u);
	CHECK(toBo[0].sender == 1u);
	CHECK(!toBo[0].full);
	CHECK(toBo[0].rides == std::vector<Ride>({ PlayerOn(1, HORSE), NpcOn(SOLDIER, OTHER_HORSE) }));

	// The same again is not passed on.
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { PlayerOn(1, HORSE) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());

	// Cy joins: every ride, as a full list.
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto toCy = SentOf<Protocol::Rides>(f, 3, MT::kRides, Protocol::DecodeRides);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].full);
	CHECK(toCy[0].rides.size() == 2u);
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Ada leaves: Bo and Cy get her and her soldier off.
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
		const auto ends = SentOf<Protocol::Rides>(f, peer, MT::kRides, Protocol::DecodeRides);
		REQUIRE(ends.size() == 1u);
		CHECK(ends[0].rides.size() == 2u);
		CHECK(std::ranges::find(ends[0].rides, PlayerOff(1)) != ends[0].rides.end());
		CHECK(std::ranges::find(ends[0].rides, NpcOff(SOLDIER)) != ends[0].rides.end());
	}
}

TEST("ride book: the ride of an NPC let go of waits to be said anew by whoever runs it, then ends once; a deleted one's ends at once")
{
	RideBook::Book book;
	const Steady::time_point t{};
	const auto               ends = [&](Steady::duration a_at) { return book.Overdue(t + a_at, 3s); };
	(void)book.Take(1, { NpcOn(SOLDIER, HORSE), PlayerOn(1, OTHER_HORSE) }, RunsSoldier());
	book.Left(SOLDIER, t);
	CHECK(book.Take(1, { NpcOff(SOLDIER) }, RunsNone()).empty());  // the old runner's end, after its release
	book.Left(SOLDIER, t + 2s);                                     // let go of again: the wait is the first one's
	CHECK(ends(2999ms).empty());
	CHECK(book.Count() == 2u);
	CHECK(ends(3s) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(ends(1h).empty());
	CHECK(book.All() == std::vector<Ride>({ PlayerOn(1, OTHER_HORSE) }));

	// Granted to someone: the whole wait again from there, and it ends if nothing is said.
	(void)book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	book.Left(SOLDIER, t);
	book.Granted(SOLDIER, t + 2900ms);
	CHECK(ends(5899ms).empty());
	CHECK(ends(5900ms) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	book.Granted(SOLDIER, t);  // one that waits for nothing: nothing
	CHECK(ends(1h).empty());

	// Said anew, by the same game too: passed on, and it waits no more.
	(void)book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	book.Left(SOLDIER, t);
	CHECK(book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	CHECK(book.Take(1, { NpcOn(SOLDIER, HORSE) }, RunsSoldier()).empty());
	CHECK(ends(1h).empty());

	// Its end said by its new runner is that end.
	book.Left(SOLDIER, t);
	CHECK(book.Take(2, { NpcOff(SOLDIER) }, RunsSoldier()) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(ends(1h).empty());

	// One on foot waits for nothing: a ride said later is not ended by it.
	book.Left(SOLDIER, t);
	(void)book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	CHECK(ends(1h).empty());

	// Deleted: at once, a change of it still owed with it, and nothing left waiting.
	book.Owe(2, NpcOn(SOLDIER, HORSE));
	book.Left(SOLDIER, t);
	CHECK(ends(3s) == std::vector<Ride>({ NpcOff(SOLDIER) }));  // the wait's end takes what is owed of it too
	CHECK(!book.Owes(2));
	(void)book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	book.Owe(2, NpcOn(SOLDIER, HORSE));
	book.Left(SOLDIER, t);
	CHECK(book.Gone(SOLDIER) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(!book.Owes(2));
	CHECK(book.Gone(SOLDIER).empty());
	CHECK(ends(1h).empty());

	// The last runner left the session: ended by that, not again.
	(void)book.Take(2, { NpcOn(SOLDIER, HORSE) }, RunsSoldier());
	book.Left(SOLDIER, t);
	CHECK(book.Leave(2).size() == 1u);
	CHECK(ends(1h).empty());
}

namespace
{
	Server::Options Waits(std::chrono::milliseconds a_wait)
	{
		Server::Options options;
		options.rideWait = a_wait;
		return options;
	}

	void Claims(Fixture& a_f, PeerId a_peer, Protocol::NpcKey a_npc, Protocol::ClaimWhy a_why)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_npc, a_why } } }));
	}

	void Says(Fixture& a_f, PeerId a_peer, Ride a_ride) { a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Rides{ .rides = { a_ride } })); }

	// Every ride told to a_peer since it was last asked, in order.
	std::vector<Ride> RidesTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<Ride> out;
		for (const auto& msg : SentOf<Protocol::Rides>(a_f, a_peer, MT::kRides, Protocol::DecodeRides)) {
			out.insert(out.end(), msg.rides.begin(), msg.rides.end());
		}
		return out;
	}

	// What a_peer is told until that is something (or 5 s went by), and for a while after: said once is once.
	std::vector<Ride> RidesSoon(Fixture& a_f, PeerId a_peer)
	{
		auto out = RidesTo(a_f, a_peer);
		for (int i = 0; i < 500 && out.empty(); ++i) {
			std::this_thread::sleep_for(10ms);
			out = RidesTo(a_f, a_peer);
		}
		std::this_thread::sleep_for(400ms);  // past the wait of the tests that ask this
		REQUIRE(a_f.fake->Settle());
		const auto more = RidesTo(a_f, a_peer);
		out.insert(out.end(), more.begin(), more.end());
		return out;
	}

	std::vector<Ride> JoinerHears(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Joiner")));
		REQUIRE(a_f.fake->Settle());
		return RidesTo(a_f, a_peer);
	}

	// Ada runs a_rider, which rides HORSE; Bo heard it.
	void AdasRides(Fixture& a_f, Protocol::NpcKey a_rider)
	{
		AllIn(a_f, 2);
		Claims(a_f, 1, a_rider, Protocol::ClaimWhy::kHave);
		Says(a_f, 1, NpcOn(a_rider, HORSE));
		REQUIRE(a_f.fake->Settle());
		REQUIRE(RidesTo(a_f, 2) == std::vector<Ride>({ NpcOn(a_rider, HORSE) }));
		(void)a_f.fake->Take(1);
	}
}

TEST("ride server: an NPC let go of in the saddle: its ride ends after the wait, told once to everyone, and a joiner hears none")
{
	Fixture f(Waits(200ms));
	AdasRides(f, SOLDIER);
	// As the game sends them: the release (NpcSync::Frame), then the end (Riding::Frame).
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Says(f, 1, NpcOff(SOLDIER));
	CHECK(RidesSoon(f, 2) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(RidesTo(f, 1) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: an NPC that died in the saddle and was then let go of rides no more")
{
	Fixture f(Waits(200ms));
	AdasRides(f, SOLDIER);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = SOLDIER } } }));
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Says(f, 1, NpcOff(SOLDIER));
	CHECK(RidesSoon(f, 2) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: a spawn deleted in the saddle rides no more, at once")
{
	Fixture f(Waits(1h));
	const Protocol::NpcKey spawn{ 0xFF000900, 1 };
	AdasRides(f, spawn);
	Claims(f, 1, spawn, Protocol::ClaimWhy::kGone);
	Says(f, 1, NpcOff(spawn));
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 2) == std::vector<Ride>({ NpcOff(spawn) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: at a handover the ride outlasts the release and goes on with the new runner")
{
	Fixture f(Waits(1s));
	AdasRides(f, SOLDIER);
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Says(f, 1, NpcOff(SOLDIER));
	REQUIRE(f.fake->Settle());  // nobody runs it for a moment
	Claims(f, 2, SOLDIER, Protocol::ClaimWhy::kHave);
	Says(f, 2, NpcOn(SOLDIER, HORSE));
	std::this_thread::sleep_for(1500ms);
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 1) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));  // Bo's word, and no end
	CHECK(RidesTo(f, 2).empty());
	CHECK(JoinerHears(f, 3) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	f.fake->Drop(1);  // it is Bo's now: Ada's leave does not end it
	std::this_thread::sleep_for(1200ms);
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 3).empty());
	CHECK(JoinerHears(f, 4) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
}

TEST("ride server: a new runner who says nothing of the ride: it ends once, after the wait")
{
	Fixture f(Waits(200ms));
	AdasRides(f, SOLDIER);
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Claims(f, 2, SOLDIER, Protocol::ClaimWhy::kHave);
	CHECK(RidesSoon(f, 1) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: an NPC taken up again by the same game: still mounted, its ride is told anew and stays; on foot, it ends")
{
	Fixture f(Waits(1s));
	AdasRides(f, SOLDIER);
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Says(f, 1, NpcOff(SOLDIER));
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kHave);
	Says(f, 1, NpcOn(SOLDIER, HORSE));
	std::this_thread::sleep_for(1500ms);
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 2) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));

	// On foot this time: Ada's game says nothing of it, as it said its end already.
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Says(f, 1, NpcOff(SOLDIER));
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kHave);
	CHECK(RidesSoon(f, 2) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: the runner leaves the session: its NPC's ride ends, also one an earlier runner said")
{
	Fixture f(Waits(200ms));
	AdasRides(f, SOLDIER);
	// Bo takes the soldier and leaves before he said its ride: it is still held as Ada's word, who stays.
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kRelease);
	Claims(f, 2, SOLDIER, Protocol::ClaimWhy::kHave);
	REQUIRE(f.fake->Settle());
	f.fake->Drop(2);
	CHECK(RidesSoon(f, 1) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 3).empty());

	// And the plain way: the game that said it leaves (one end, none after the wait: RidesSoon looks past it).
	Claims(f, 1, SOLDIER, Protocol::ClaimWhy::kHave);
	Says(f, 1, NpcOn(SOLDIER, HORSE));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(3);
	f.fake->Drop(1);
	CHECK(RidesSoon(f, 3) == std::vector<Ride>({ NpcOff(SOLDIER) }));
	CHECK(JoinerHears(f, 4).empty());
}

TEST("ride server: a takeover with no release waits for nothing: the server ends no ride of it")
{
	Fixture f(Waits(100ms));
	AdasRides(f, SOLDIER);
	std::this_thread::sleep_for(NpcBook::TAKEOVER_COOLDOWN + 200ms);
	Claims(f, 2, SOLDIER, Protocol::ClaimWhy::kFight);
	REQUIRE(f.fake->Settle());
	const auto owners = SentOf<Protocol::NpcOwners>(f, 1, MT::kNpcOwners, Protocol::DecodeNpcOwners);
	REQUIRE(owners.size() == 1u);
	REQUIRE(owners[0].owners == std::vector<Protocol::NpcOwner>({ { SOLDIER, 2 } }));
	std::this_thread::sleep_for(400ms);
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 1).empty());
	CHECK(RidesTo(f, 2).empty());
	CHECK(JoinerHears(f, 3) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
}

TEST("ride server: a made NPC its maker says gone rides no more, at once, and the next one under its id rides nothing")
{
	Fixture f(Waits(1h));
	AllIn(f, 2);
	Protocol::MadeSource source;
	source.made = source.pick = 0x000E5F1C;
	source.body = Protocol::BODY_PERSON;
	source.worldspace = 0x3C;
	source.flags = static_cast<std::uint8_t>(Protocol::kMadeByAlias);
	source.quest = 0x00039F82;
	source.alias = 3;
	const Protocol::NpcKey adas{ 0xFF000801, 1 };
	auto                   gone = source;
	gone.flags = static_cast<std::uint8_t>(gone.flags | Protocol::kMadeGone);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcMades{ .mades = { { adas, source } } }));
	Says(f, 1, NpcOn(adas, HORSE));
	REQUIRE(f.fake->Settle());
	REQUIRE(RidesTo(f, 2) == std::vector<Ride>({ NpcOn(adas, HORSE) }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcMades{ .mades = { { adas, gone }, { adas, source } } }));  // and another one under its id
	REQUIRE(f.fake->Settle());
	CHECK(RidesTo(f, 2) == std::vector<Ride>({ NpcOff(adas) }));
	CHECK(JoinerHears(f, 3).empty());
}

TEST("ride server: a made NPC merged into its twin in the saddle rides no more")
{
	Fixture f(Waits(200ms));
	AllIn(f, 2);
	const auto courier = [](std::uint32_t a_id, std::uint32_t a_spawner, float a_x) {
		Protocol::MadeSource s;
		s.made = s.pick = 0x000E5F1C;
		s.body = Protocol::BODY_PERSON;
		s.worldspace = 0x3C;
		s.x = a_x;
		s.flags = static_cast<std::uint8_t>(Protocol::kMadeByAlias);
		s.quest = 0x00039F82;
		s.alias = 3;
		return Protocol::NpcMade{ Protocol::NpcKey{ a_id, a_spawner }, s };
	};
	const Protocol::NpcKey bos{ 0xFF000901, 2 };
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcMades{ .mades = { courier(0xFF000801, 1, 0.0f) } }));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcMades{ .mades = { courier(bos.id, 2, 30000.0f) } }));
	Says(f, 2, NpcOn(bos, HORSE));
	REQUIRE(f.fake->Settle());
	REQUIRE(RidesTo(f, 1) == std::vector<Ride>({ NpcOn(bos, HORSE) }));
	Protocol::PlayerState near;
	near.sequence = 1;
	near.worldspace = 0x3C;
	near.x = 200.0f;
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcStates{ .npcs = { { bos, 0x000E5F1C, near } } }));
	REQUIRE(f.LoggedSoon("stands as the twin of"));
	Says(f, 2, NpcOff(bos));
	CHECK(RidesSoon(f, 1) == std::vector<Ride>({ NpcOff(bos) }));
	CHECK(JoinerHears(f, 3).empty());
}

// ---- seating a rider ----

TEST("ride seat: the mount activated, then the console, in rounds 5 s apart; given up after 3; the quick put-on is no try")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = false };
	CHECK(seat.Step(facts, t) == Act::kNone);  // not ready: rider or mount still loading
	facts.ready = true;
	facts.busy = true;
	CHECK(seat.Step(facts, t) == Act::kNone);  // the engine is getting it on or off
	facts.busy = false;
	for (int round = 0; round < RideRules::MAX_ROUNDS; ++round) {
		CHECK(seat.Step(facts, t) == Act::kActivate);
		CHECK(seat.Step(facts, t + 1s) == Act::kNone);
		CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
		CHECK(seat.Step(facts, t + 3s) == Act::kNone);
		CHECK(seat.Step(facts, t + 4s) == Act::kNone);  // no third try: the quick put-on takes no mount
		CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
		CHECK(seat.Rounds() == round + 1);
		CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH + 1s) == Act::kNone);  // the gap between rounds
		t += RideRules::ROUND_LENGTH + RideRules::ROUND_GAP;
	}
	CHECK(seat.GivenUp());
	CHECK(seat.Step(facts, t + 1h) == Act::kNone);
	CHECK(!seat.Seated());
	// Its player gets off and on again: tried afresh.
	CHECK(seat.Step(RideRules::SeatFacts{}, t) == Act::kNone);
	CHECK(!seat.GivenUp());
	CHECK(seat.Step(facts, t) == Act::kActivate);
}

TEST("ride seat: seated once the engine has it on its mount, by whichever try it was; off when it should not ride, or rides another")
{
	RideRules::Seat      seat;
	const auto           t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true };
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
	facts.onWanted = true;
	CHECK(seat.Step(facts, t + 3s) == Act::kNone);
	CHECK(seat.Seated());
	CHECK(seat.SeatedBy() == Act::kConsole);
	CHECK(seat.Rounds() == 0);
	// Its player got off: it gets off, once a second at most, not while the engine is busy with it.
	facts.wanted = false;
	CHECK(seat.Step(facts, t + 4s) == Act::kDismount);
	CHECK(!seat.Seated());
	CHECK(seat.Step(facts, t + 4s + 500ms) == Act::kNone);
	facts.busy = true;
	CHECK(seat.Step(facts, t + 6s) == Act::kNone);
	facts.busy = false;
	CHECK(seat.Step(facts, t + 6s) == Act::kDismount);
	CHECK(seat.Dismounts() == 2u);
	// On another mount than its player's: off it first, then on the right one.
	facts = { .wanted = true, .ready = true, .onWanted = false, .onOther = true };
	CHECK(seat.Step(facts, t + 8s) == Act::kDismount);
	facts.onOther = false;
	CHECK(seat.Step(facts, t + 8s + 100ms) == Act::kActivate);
	// Already on when first looked at (a joiner's list, a world loaded): seated, nothing tried.
	RideRules::Seat already;
	CHECK(already.Step({ .wanted = true, .ready = true, .onWanted = true }, t) == Act::kNone);
	CHECK(already.Seated());
	CHECK(already.SeatedBy() == Act::kNone);
}

TEST("ride seat: a rider whose friend has a weapon out has it away until it sits, and out again then")
{
	CHECK(RideRules::ShowsDrawn(true, false));
	CHECK(!RideRules::ShowsDrawn(true, true));  // the engine puts nobody with a weapon out on a horse
	CHECK(!RideRules::ShowsDrawn(false, false));
	CHECK(!RideRules::ShowsDrawn(false, true));

	// Their own draw is not played meanwhile; what they do else is.
	CHECK(StandInRules::LeavesOut("WeapEquip", true));
	CHECK(StandInRules::LeavesOut("Unequip", true));
	CHECK(!StandInRules::LeavesOut("WeapEquip", false));
	CHECK(!StandInRules::LeavesOut("attackStart", true));

	// What it is told: away as it begins to board, out as it sits; the engine's sheathe passes only in between.
	using W = StandInRules::Weapon;
	using Ask = StandInRules::DrawFix::Ask;
	const auto            t = Steady::now();
	StandInRules::DrawFix fix;
	CHECK(fix.Due(RideRules::ShowsDrawn(true, false), W::kSheathed, true, t) == Ask::kFirst);          // on foot: drawn
	CHECK(fix.Due(RideRules::ShowsDrawn(true, false), W::kDrawn, true, t + 1s) == Ask::kNone);
	CHECK(StandInRules::HoldsOffSheathe("Unequip", false, RideRules::ShowsDrawn(true, false)));
	CHECK(fix.Due(RideRules::ShowsDrawn(true, true), W::kDrawn, true, t + 2s) == Ask::kFirst);         // boarding: put away
	CHECK(!StandInRules::HoldsOffSheathe("Unequip", false, RideRules::ShowsDrawn(true, true)));
	CHECK(StandInRules::FinishWish(W::kWantToSheathe, RideRules::ShowsDrawn(true, true)) == std::optional<bool>{ false });
	CHECK(fix.Due(RideRules::ShowsDrawn(true, true), W::kSheathed, true, t + 3s) == Ask::kNone);       // the climb: left away
	CHECK(fix.Due(RideRules::ShowsDrawn(true, false), W::kSheathed, true, t + 4s) == Ask::kFirst);     // in the saddle: drawn
}

TEST("ride left: a rider whose graph is done with is kept while its weapon is watched after a late reset, unless it rides again")
{
	using Lost = StandInRules::LostDraw;
	const auto t = Steady::time_point{} + 1h;
	Lost       drawn;
	CHECK(RideRules::ForgetGotOff(true, drawn.Watching(), false));  // nothing reset
	drawn.Begin(t + 4s);                                            // a reset taken late: the graph's watch ends before the look
	CHECK(!RideRules::ForgetGotOff(true, drawn.Watching(), false));
	CHECK(RideRules::ForgetGotOff(true, drawn.Watching(), true));
	CHECK(RideRules::ForgetGotOff(false, drawn.Watching(), true));
	CHECK(drawn.Step({ .state = StandInRules::Weapon::kDrawn, .friendDrawn = true, .ready = true }, t + 5500ms) == Lost::Do::kFine);
	CHECK(RideRules::ForgetGotOff(true, drawn.Watching(), false));
	CHECK(!RideRules::ForgetGotOff(false, false, false));
}

TEST("ride climb: on while the engine still gets a seated rider on, CLIMB_MAX at most, and afresh for the next")
{
	RideRules::Climb climb;
	const auto       t = Steady::now();
	CHECK(!climb.Step(false, true, t));  // not on it yet: boarding, not this
	CHECK(climb.Step(true, true, t + 1s));
	CHECK(climb.Step(true, true, t + 1s + RideRules::CLIMB_MAX - 1ms));
	CHECK(!climb.Step(true, true, t + 1s + RideRules::CLIMB_MAX));  // a flag never cleared
	CHECK(!climb.Step(true, false, t + 20s));
	CHECK(climb.Step(true, true, t + 21s));
}

TEST("ride seat: readiness lost in a round after its activate: not boarding, nothing tried, the round still ends; the next round and the give-up come")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true };
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Boarding());
	facts.ready = false;  // the rider's or the mount's 3D gone (or not had READY_AFTER again) after the activate
	CHECK(seat.Step(facts, t + 1s) == Act::kNone);
	CHECK(!seat.Boarding());  // nothing the engine can get on: its friend's place
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kNone);  // no console while not ready
	CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
	CHECK(seat.Rounds() == 1);  // the round ended all the same (it once stalled here for good)
	CHECK(seat.UnreadyRounds() == 1u);
	CHECK(seat.Step(facts, t + 1h) == Act::kNone);  // no new round while not ready
	CHECK(!seat.Boarding());
	facts.ready = true;
	t += 1h;
	CHECK(seat.Step(facts, t) == Act::kActivate);  // round 2
	CHECK(seat.Boarding());
	// Ready again within the round: the console's try still comes.
	facts.ready = false;
	CHECK(seat.Step(facts, t + 1s) == Act::kNone);
	facts.ready = true;
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER + 1s) == Act::kConsole);
	CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
	CHECK(seat.Rounds() == 2);
	CHECK(seat.UnreadyRounds() == 2u);
	t += RideRules::ROUND_LENGTH + RideRules::ROUND_GAP;
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
	CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
	CHECK(seat.GivenUp());
	CHECK(seat.UnreadyRounds() == 2u);
	// Not ready all through a round past its console time: the round ends with no console (none late after its end).
	RideRules::Seat late;
	facts.ready = true;
	CHECK(late.Step(facts, t) == Act::kActivate);
	facts.ready = false;
	CHECK(late.Step(facts, t + 1s) == Act::kNone);
	facts.ready = true;
	CHECK(late.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
	CHECK(late.Rounds() == 1);
	CHECK(late.LastTried() == Act::kActivate);
}

TEST("ride seat: boarding (left to the engine, not placed at its friend's saddle) while a round is tried or the engine gets it on; not between rounds, seated or given up")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = false };
	CHECK(seat.Step(facts, t) == Act::kNone);
	CHECK(!seat.Boarding());  // not ready, nothing tried yet: its friend's place
	facts.ready = true;
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Boarding());
	facts.busy = true;  // the engine getting it on
	CHECK(seat.Step(facts, t + 1s) == Act::kNone);
	CHECK(seat.Boarding());
	facts.busy = false;
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
	CHECK(seat.Boarding());
	CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);  // the round ends
	CHECK(!seat.Boarding());  // between rounds it follows its friend again
	facts.onWanted = true;
	CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH + RideRules::ROUND_GAP) == Act::kNone);
	CHECK(seat.Seated());
	CHECK(!seat.Boarding());
	// Given up: its friend's place again.
	RideRules::Seat never;
	facts = { .wanted = true, .ready = true };
	for (int round = 0; round < RideRules::MAX_ROUNDS; ++round) {
		CHECK(never.Step(facts, t) == Act::kActivate);
		CHECK(never.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
		CHECK(never.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
		t += RideRules::ROUND_LENGTH + RideRules::ROUND_GAP;
	}
	CHECK(never.GivenUp());
	facts.busy = true;
	CHECK(never.Step(facts, t) == Act::kNone);
	CHECK(!never.Boarding());
	// Not wanted on a mount: never boarding.
	CHECK(never.Step(RideRules::SeatFacts{ .busy = true }, t) == Act::kNone);
	CHECK(!never.Boarding());
}

TEST("ride seat: a getting on that the engine began and gives up after its 8 seconds is tried again, and given up in the end")
{
	// The engine marks rider and mount getting on before the rider's graph has begun to (+6ABE40, ID 37905), and only its own
	// limit (fMountDismountTimeout, 8 s) takes the mark off a getting on that never came. Each try goes so here.
	RideRules::Seat      seat;
	const auto           t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true };
	Steady::time_point   marked{};
	int                  tries = 0;
	for (auto now = t; now < t + 3min; now += 100ms) {
		facts.busy = marked != Steady::time_point{} && now - marked < 8s;
		const auto act = seat.Step(facts, now);
		if (act == Act::kActivate || act == Act::kConsole) {
			CHECK(!facts.busy);
			marked = now;
			++tries;
		}
	}
	CHECK(tries >= RideRules::MAX_ROUNDS);
	CHECK(seat.GivenUp());
	CHECK(!seat.Boarding());  // with its friend again, not short of the saddle for good
}

TEST("ride seat: a rider whose graph is in a jump is not tried until it lands (boarding meanwhile, to be landed); JUMP_WAIT at most")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .jumping = true };
	CHECK(seat.Step(facts, t) == Act::kNone);  // in a jump: the activate waits
	CHECK(seat.Boarding());                    // its graph landed, no walk told it
	CHECK(seat.JumpWaits() == 1);
	CHECK(seat.Step(facts, t + 1s) == Act::kNone);
	facts.jumping = false;  // landed
	CHECK(seat.Step(facts, t + 2s) == Act::kActivate);
	// In its round, a jump holds the console's try, which comes once it lands; the round ends after it.
	facts.jumping = true;
	CHECK(seat.Step(facts, t + 2s + RideRules::CONSOLE_AFTER) == Act::kNone);
	CHECK(seat.Step(facts, t + 2s + RideRules::CONSOLE_AFTER + 1s) == Act::kNone);
	facts.jumping = false;
	const auto landed = t + 2s + RideRules::CONSOLE_AFTER + 2s;
	CHECK(seat.Step(facts, landed) == Act::kConsole);
	CHECK(seat.Rounds() == 0);
	CHECK(seat.Step(facts, landed + RideRules::ROUND_LENGTH - RideRules::CONSOLE_AFTER) == Act::kNone);
	CHECK(seat.Rounds() == 1);
	// A graph its landing never reaches: tried all the same JUMP_WAIT on, and no longer boarding for it between rounds.
	RideRules::Seat stuck;
	facts = { .wanted = true, .ready = true, .jumping = true };
	CHECK(stuck.Step(facts, t) == Act::kNone);
	CHECK(stuck.Step(facts, t + RideRules::JUMP_WAIT - 1s) == Act::kNone);
	CHECK(stuck.Step(facts, t + RideRules::JUMP_WAIT) == Act::kActivate);
	CHECK(stuck.Step(facts, t + RideRules::JUMP_WAIT + RideRules::CONSOLE_AFTER) == Act::kConsole);
	CHECK(stuck.Step(facts, t + RideRules::JUMP_WAIT + RideRules::ROUND_LENGTH) == Act::kNone);
	CHECK(!stuck.Boarding());
	// Not wanted on a mount: a jump is nothing to it.
	RideRules::Seat afoot;
	CHECK(afoot.Step(RideRules::SeatFacts{ .jumping = true }, t) == Act::kNone);
	CHECK(!afoot.Boarding());
	CHECK(afoot.JumpWaits() == 0);
}

TEST("ride seat: on a dragon the seat without the climb is tried last in each round, however long the engine was busy; never on a horse")
{
	RideRules::Seat      seat;
	const auto           t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .direct = true };
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kConsole);
	CHECK(seat.Step(facts, t + RideRules::DIRECT_AFTER - 100ms) == Act::kNone);
	CHECK(seat.Step(facts, t + RideRules::DIRECT_AFTER) == Act::kDirect);
	CHECK(seat.Step(facts, t + RideRules::DIRECT_AFTER + 100ms) == Act::kNone);  // once
	CHECK(seat.Boarding());
	facts.onWanted = true;
	CHECK(seat.Step(facts, t + 5s) == Act::kNone);
	CHECK(seat.SeatedBy() == Act::kDirect);
	CHECK(RideRules::ActName(Act::kDirect) == "direct");

	// the climb begun and given up by the engine after the round's length
	RideRules::Seat climbs;
	facts.onWanted = false;
	CHECK(climbs.Step(facts, t) == Act::kActivate);
	facts.busy = true;
	CHECK(climbs.Step(facts, t + 3s) == Act::kNone);
	CHECK(climbs.Step(facts, t + 8s) == Act::kNone);
	facts.busy = false;
	CHECK(climbs.Step(facts, t + 9s) == Act::kDirect);
	CHECK(climbs.Step(facts, t + 9100ms) == Act::kNone);
	CHECK(climbs.Rounds() == 1);

	// not ready: not that way either
	RideRules::Seat waits;
	CHECK(waits.Step(facts, t) == Act::kActivate);
	facts.ready = false;
	CHECK(waits.Step(facts, t + 5s) == Act::kNone);

	RideRules::Seat horse;
	facts.ready = true;
	facts.direct = false;
	CHECK(horse.Step(facts, t) == Act::kActivate);
	CHECK(horse.Step(facts, t + 5s) == Act::kConsole);
	CHECK(horse.Step(facts, t + 5500ms) == Act::kNone);
}

TEST("ride seat: beside a dragon in the air nothing is tried nor given up, and all begins anew once it is down; one on it stays as it takes off")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .direct = true };
	for (int i = 0; i < 200; ++i, t += 500ms) {
		(void)seat.Step(facts, t);
	}
	CHECK(seat.GivenUp());
	facts.aloft = true;
	facts.ready = false;
	CHECK(seat.Step(facts, t) == Act::kNone);
	CHECK(!seat.GivenUp());
	CHECK(!seat.Boarding());  // shown at its friend's place
	CHECK(seat.Step(facts, t + 1h) == Act::kNone);
	facts.aloft = false;
	facts.ready = true;
	CHECK(seat.Step(facts, t + 1h) == Act::kActivate);
	facts.onWanted = true;
	facts.aloft = true;
	CHECK(seat.Step(facts, t + 1h + 1s) == Act::kNone);
	CHECK(seat.Seated());
}

TEST("ride seat: a climb onto a dragon that hangs is ended, then the seat without it is tried; three such and it is given up; a horse's waits as before")
{
	RideRules::Seat      seat;
	const auto           t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .direct = true };
	CHECK(seat.Step(facts, t) == Act::kActivate);
	facts.busy = true;
	CHECK(seat.Step(facts, t + 1s) == Act::kNone);
	CHECK(seat.Step(facts, t + 1s + RideRules::BUSY_MAX - 100ms) == Act::kNone);
	CHECK(seat.Step(facts, t + 1s + RideRules::BUSY_MAX) == Act::kFree);
	CHECK(RideRules::ActName(Act::kFree) == "free");
	CHECK(seat.Step(facts, t + 1100ms + RideRules::BUSY_MAX) == Act::kNone);  // the engine began again
	facts.busy = false;
	CHECK(seat.Step(facts, t + 1200ms + RideRules::BUSY_MAX) == Act::kDirect);

	// linked, and the climb hangs
	RideRules::Seat linked;
	facts.busy = facts.onWanted = true;
	CHECK(linked.Step(facts, t) == Act::kNone);
	CHECK(linked.Step(facts, t + RideRules::BUSY_MAX - 100ms) == Act::kNone);
	CHECK(linked.Step(facts, t + RideRules::BUSY_MAX) == Act::kFree);
	CHECK(linked.Seated());
	CHECK(linked.Step(facts, t + RideRules::BUSY_MAX + 1s) == Act::kNone);
	facts.busy = false;
	CHECK(linked.Step(facts, t + 30s) == Act::kNone);
	facts.busy = true;
	CHECK(linked.Step(facts, t + 31s) == Act::kNone);  // from the start again
	CHECK(linked.Step(facts, t + 31s + RideRules::BUSY_MAX) == Act::kFree);
	int ended = 1;
	for (auto in = 41s; in < 200s; in += 1s) {
		ended += linked.Step(facts, t + in) == Act::kFree ? 1 : 0;
	}
	CHECK(ended == RideRules::MAX_ROUNDS);
	facts.direct = false;
	RideRules::Seat rides;
	CHECK(rides.Step(facts, t) == Act::kNone);
	CHECK(rides.Step(facts, t + 1min) == Act::kNone);
	facts = { .wanted = true, .ready = true, .direct = true };

	RideRules::Seat hangs;
	facts.busy = true;
	int frees = 0;
	for (auto in = 0s; in < 120s; in += 1s) {
		frees += hangs.Step(facts, t + in) == Act::kFree ? 1 : 0;
	}
	CHECK(frees == RideRules::MAX_ROUNDS);
	CHECK(hangs.GivenUp());

	RideRules::Seat horse;
	facts.direct = false;
	for (auto in = 0s; in < 60s; in += 1s) {
		CHECK(horse.Step(facts, t + in) == Act::kNone);
	}
	CHECK(!horse.GivenUp());
}

TEST("ride seat: off a dragon at once; a climb that hangs doesn't keep it on, and a horse's is waited for as before")
{
	const auto           t = Steady::now();
	RideRules::Seat      seat;
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .onWanted = true, .direct = true };
	CHECK(seat.Step(facts, t) == Act::kNone);
	CHECK(seat.Seated());
	facts.wanted = facts.ready = false;
	CHECK(seat.Step(facts, t + 100ms) == Act::kDismount);
	CHECK(!seat.Seated());  // its friend's place from this tick on
	CHECK(!seat.Boarding());

	RideRules::Seat hangs;
	facts.busy = true;
	CHECK(hangs.Step(facts, t) == Act::kNone);
	CHECK(hangs.Step(facts, t + RideRules::BUSY_MAX - 100ms) == Act::kNone);
	CHECK(hangs.Step(facts, t + RideRules::BUSY_MAX) == Act::kFree);
	CHECK(hangs.Step(facts, t + RideRules::BUSY_MAX + 100ms) == Act::kNone);
	facts.busy = false;
	CHECK(hangs.Step(facts, t + RideRules::BUSY_MAX + 200ms) == Act::kDismount);

	RideRules::Seat horse;
	facts.busy = true;
	facts.direct = false;
	CHECK(horse.Step(facts, t) == Act::kNone);
	CHECK(horse.Step(facts, t + 1min) == Act::kNone);
}

TEST("ride seat: in the air the seat without the climb at once, in rounds, the rider never left to fall; anew as the dragon lands or takes off")
{
	RideRules::Seat      seat;
	auto                 t = Steady::now();
	RideRules::SeatFacts facts{ .wanted = true, .ready = true, .jumping = true, .direct = true, .air = true };
	CHECK(seat.Step(facts, t) == Act::kNone);  // its graph in a jump: no round is spent on it, however long
	CHECK(!seat.TellJump(t + RideRules::JUMP_STUCK - 1ms));
	CHECK(seat.TellJump(t + RideRules::JUMP_STUCK));
	CHECK(!seat.TellJump(t + RideRules::JUMP_STUCK + 1s));  // once
	CHECK(seat.Step(facts, t + 1min) == Act::kNone);
	CHECK(seat.JumpWaits() == 2u);
	CHECK(!seat.Boarding());
	CHECK(seat.Rounds() == 0);
	RideRules::Seat sits;  // on it, or wanted on none: a jump is no wait of its seat's
	CHECK(sits.Step(facts, t - 1s) == Act::kNone);  // waits, and is seated some other way
	facts.onWanted = true;
	CHECK(sits.Step(facts, t) == Act::kNone);
	CHECK(!sits.TellJump(t + RideRules::JUMP_STUCK));
	RideRules::Seat off;
	CHECK(off.Step({ .jumping = true, .direct = true, .air = true }, t) == Act::kNone);
	CHECK(!off.TellJump(t + RideRules::JUMP_STUCK));
	facts.onWanted = false;
	facts.jumping = false;
	t += 1min;
	for (int round = 0; round < RideRules::MAX_ROUNDS; ++round) {
		CHECK(seat.Step(facts, t) == Act::kDirect);
		CHECK(!seat.Boarding());
		CHECK(seat.Step(facts, t + RideRules::CONSOLE_AFTER) == Act::kNone);
		CHECK(seat.Step(facts, t + RideRules::DIRECT_AFTER) == Act::kNone);
		CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH) == Act::kNone);
		CHECK(seat.Step(facts, t + RideRules::ROUND_LENGTH + 1s) == Act::kNone);
		t += RideRules::ROUND_LENGTH + RideRules::ROUND_GAP;
	}
	CHECK(seat.GivenUp());
	facts.air = false;  // down
	CHECK(seat.Step(facts, t) == Act::kActivate);
	CHECK(seat.Boarding());
	facts.air = true;  // up again before it got on
	CHECK(seat.Step(facts, t + 1s) == Act::kDirect);
	facts.onWanted = true;
	CHECK(seat.Step(facts, t + 2s) == Act::kNone);
	CHECK(seat.SeatedBy() == Act::kDirect);
	facts.air = false;
	CHECK(seat.Step(facts, t + 3s) == Act::kNone);
	CHECK(seat.Seated());

	RideRules::Seat busy;
	CHECK(busy.Step({ .wanted = true, .ready = true, .busy = true, .direct = true, .air = true }, t) == Act::kNone);
	CHECK(busy.Boarding());  // the engine has it
	RideRules::Seat loads;
	CHECK(loads.Step({ .wanted = true, .direct = true, .air = true }, t) == Act::kNone);
}

TEST("ride saddle: a seated rider far from its mount for a second is finished onto it, then put back each second; near, or not long, nothing")
{
	RideRules::SaddleWatch watch;
	const auto             t = Steady::now();
	const float            far = RideRules::SADDLE_FAR + 1.0f;
	CHECK(watch.Step(20.0f, t) == Act::kNone);
	CHECK(watch.Step(far, t) == Act::kNone);
	CHECK(watch.Step(far, t + 500ms) == Act::kNone);
	CHECK(watch.Step(far, t + RideRules::SADDLE_HOLD_AFTER) == Act::kQuick);  // the engine's own finish first
	CHECK(watch.Step(far, t + RideRules::SADDLE_HOLD_AFTER + 500ms) == Act::kNone);
	CHECK(watch.Step(far, t + 2 * RideRules::SADDLE_HOLD_AFTER) == Act::kHold);  // still far: put back
	CHECK(watch.Step(far, t + 3 * RideRules::SADDLE_HOLD_AFTER) == Act::kHold);
	CHECK(watch.Step(10.0f, t + 4s) == Act::kNone);
	CHECK(watch.Step(far, t + 4s) == Act::kNone);  // far again: a new stretch, the second starts over
	CHECK(watch.Step(far, t + 5s) == Act::kQuick);
	CHECK(watch.Quicks() == 2u);
	CHECK(watch.Holds() == 2u);
	CHECK(watch.Step(-1.0f, t + 8s) == Act::kNone);  // not seated
	// a dragon's saddle is far above its feet
	CHECK(watch.Step(far, t + 10s, 600.0f) == Act::kNone);
	CHECK(watch.Step(far, t + 12s, 600.0f) == Act::kNone);
	CHECK(watch.Step(601.0f, t + 13s, 600.0f) == Act::kNone);
	CHECK(watch.Step(601.0f, t + 14s, 600.0f) == Act::kQuick);
}

TEST("ride graph left: got off while it still climbed on, its graph goes into the saddle after: reset; never while it rides, boards or sits")
{
	using Left = RideRules::GraphLeft;
	using Do = Left::Do;
	const auto t = Steady::time_point{} + 1h;
	const auto facts = [](bool a_riding) { return RideRules::GraphLeftFacts{ .riding = a_riding }; };

	// As seen: bIsRiding 0 as it gets off, 1 from half a second later on.
	Left climbed;
	CHECK(climbed.Step(facts(false), t) == Do::kWatch);
	CHECK(climbed.Step(facts(false), t + 400ms) == Do::kWatch);
	CHECK(climbed.Step(facts(true), t + 500ms) == Do::kWatch);
	CHECK(climbed.Step(facts(true), t + 799ms) == Do::kWatch);
	CHECK(climbed.Step(facts(true), t + 800ms) == Do::kReset);
	CHECK(climbed.Step(facts(true), t + 900ms) == Do::kWatch);    // asked: given a moment
	CHECK(climbed.Step(facts(false), t + 1000ms) == Do::kWatch);  // it stands
	CHECK(climbed.Step(facts(false), t + 5s) == Do::kDone);
	CHECK(climbed.Tries() == 1);

	// A graph that never takes it: a try each second, GRAPH_TRIES of them, then let be.
	Left        stuck;
	std::size_t resets = 0;
	bool        done = false;
	for (auto at = 0ms; at < 20s && !done; at += 100ms) {
		const auto what = stuck.Step(facts(true), t + at);
		resets += what == Do::kReset ? 1 : 0;
		done = what == Do::kDone;
	}
	CHECK(done);
	CHECK(resets == RideRules::GRAPH_TRIES);

	// A clean way off is never touched, and is watched GRAPH_WATCH only.
	Left clean;
	CHECK(clean.Step(facts(false), t) == Do::kWatch);
	CHECK(clean.Step(facts(false), t + RideRules::GRAPH_WATCH) == Do::kDone);

	// On a mount again: its graph rides rightly.
	Left again;
	CHECK(again.Step(facts(true), t) == Do::kWatch);
	CHECK(again.Step(RideRules::GraphLeftFacts{ .onMount = true, .riding = true }, t + 1s) == Do::kDone);

	// Getting on or off, however long: never touched, and watched from its end on.
	Left busy;
	CHECK(busy.Step(RideRules::GraphLeftFacts{ .busy = true, .riding = true }, t) == Do::kWatch);
	CHECK(busy.Step(RideRules::GraphLeftFacts{ .busy = true, .riding = true }, t + 8s) == Do::kWatch);
	CHECK(busy.Step(facts(true), t + 8100ms) == Do::kWatch);
	CHECK(busy.Step(facts(true), t + 8400ms) == Do::kReset);

	// Its sit state not normal yet: the engine still ends the ride.
	Left sits;
	CHECK(sits.Step(RideRules::GraphLeftFacts{ .sits = true, .riding = true }, t) == Do::kWatch);
	CHECK(sits.Step(RideRules::GraphLeftFacts{ .sits = true, .riding = true }, t + 2s) == Do::kWatch);
	CHECK(sits.Step(facts(true), t + 2100ms) == Do::kWatch);
	CHECK(sits.Step(facts(true), t + 2400ms) == Do::kReset);
}

TEST("ride handover: an NPC's ride from a game that runs it no more is kept a moment for its new runner, then not believed")
{
	RideRules::Handover handover;
	const auto          t = Steady::now();
	CHECK(!handover.Holds(false, t));  // believed: nothing held
	CHECK(handover.Holds(true, t));
	CHECK(handover.Holds(true, t + RideRules::HANDOVER_WAIT - 1ms));
	CHECK(!handover.Holds(true, t + RideRules::HANDOVER_WAIT));  // no new word in time: got off
	CHECK(!handover.Holds(false, t + 10s));  // the new runner said it
	CHECK(handover.Holds(true, t + 20s));  // a later handover waits afresh
}

// ---- what a game says of its own riders ----

TEST("ride said: each ride of ours that begins or changes mount is said once, and the end of each said before")
{
	using Rider = RideRules::Said::Rider;
	RideRules::Said said;
	const Rider     us{ 1, {} };
	const Rider     soldier{ 0, SOLDIER };
	CHECK(said.Changes({ { us, {} } }).empty());  // on foot: nothing to say
	CHECK(said.Changes({ { us, HORSE } }) == std::vector<Ride>({ PlayerOn(1, HORSE) }));
	CHECK(said.Changes({ { us, HORSE } }).empty());
	CHECK(said.Changes({ { us, { HORSE, true } } }) == std::vector<Ride>({ Ride{ .player = 1, .mount = HORSE, .on = true, .air = true } }));  // it took off
	CHECK(said.Changes({ { us, { HORSE, true } } }).empty());
	CHECK(said.Changes({ { us, HORSE } }) == std::vector<Ride>({ PlayerOn(1, HORSE) }));  // and is down
	CHECK(said.Changes({ { us, OTHER_HORSE }, { soldier, PLACED_HORSE_OF_1 } }) == std::vector<Ride>({ NpcOn(SOLDIER, PLACED_HORSE_OF_1), PlayerOn(1, OTHER_HORSE) }));
	// Our player got off; the soldier is no longer ours (or got off): both end.
	CHECK(said.Changes({ { us, {} } }) == std::vector<Ride>({ NpcOff(SOLDIER), PlayerOff(1) }));
	CHECK(said.Count() == 0u);
	CHECK(said.Changes({}).empty());
}

TEST("ride said: an NPC handed to us that another game said rides is said from here, on its horse or on foot (its end)")
{
	using Rider = RideRules::Said::Rider;
	const Rider soldier{ 0, SOLDIER };
	const Rider other{ 0, Protocol::NpcKey{ 0x00012346, 0 } };
	// On its horse here too: said as a new ride (the server passes it on with us as its sender).
	RideRules::Said riding;
	riding.HandedOver(soldier);
	CHECK(riding.Changes({ { soldier, HORSE } }) == std::vector<Ride>({ NpcOn(SOLDIER, HORSE) }));
	CHECK(riding.Changes({ { soldier, HORSE } }).empty());
	// On foot here (not in the list, or on a mount shared with no game): its end, once.
	RideRules::Said onFoot;
	onFoot.HandedOver(soldier);
	onFoot.HandedOver(other);
	CHECK(onFoot.Changes({ { other, {} } }) == std::vector<Ride>({ NpcOff(SOLDIER), NpcOff(other.npc) }));
	CHECK(onFoot.Changes({}).empty());
	CHECK(onFoot.Count() == 0u);
	// A new session forgets it.
	RideRules::Said cleared;
	cleared.HandedOver(soldier);
	cleared.Clear();
	CHECK(cleared.Changes({}).empty());
}

TEST("ride believed: a player's ride only from that player, an NPC's only from its runner; a joiner's list from the server")
{
	CHECK(RideRules::Believed(PlayerOn(2, HORSE), 2, 0));
	CHECK(!RideRules::Believed(PlayerOn(2, HORSE), 3, 0));
	CHECK(RideRules::Believed(PlayerOn(2, HORSE), 0, 0));
	CHECK(RideRules::Believed(NpcOn(SOLDIER, HORSE), 2, 2));
	CHECK(!RideRules::Believed(NpcOn(SOLDIER, HORSE), 2, 3));
	CHECK(!RideRules::Believed(NpcOn(SOLDIER, HORSE), 2, 0));
	CHECK(RideRules::Believed(NpcOn(SOLDIER, HORSE), 0, 0));
}

// ---- the mount and the rider's graph ----

TEST("ride events: getting on and off and riding are each game's own, never played again on a stand-in or a copy")
{
	for (const auto name : { "HorseEnter", "horseExit", "HORSELOCOMOTION", "MountedCombatStart", "dismount", "DragonRidingStart", "DragonMount", "pa_HorseEnter", "PA_HORSEEXIT" }) {
		CHECK(NpcRules::MountEvent(name));
		CHECK(!NpcRules::Replayed(name));
	}
	for (const auto name : { "attackStart", "bowAttackStart", "FlyStartCruise", "BeginCastRight", "shoutStart" }) {
		CHECK(!NpcRules::MountEvent(name));
		CHECK(NpcRules::Replayed(name));
	}
}

TEST("ride claims: a mount our rider sits on is asked for at the claim rate; one another game's NPC rides is let go of")
{
	using NpcRules::Ask;
	using NpcRules::Owner;
	const auto t = Steady::now();

	NpcRules::Facts theirs{ .owner = Owner::kOther, .followsUs = true, .ridden = true };
	theirs.lastClaim = t - NpcRules::CLAIM_EVERY;
	CHECK(NpcRules::Decide(theirs, t) == Ask::kFollower);
	theirs.lastClaim = t - 500ms;
	CHECK(NpcRules::Decide(theirs, t) == Ask::kNone);
	// A follower that is no mount of ours waits the follower's time.
	NpcRules::Facts follower{ .owner = Owner::kOther, .followsUs = true };
	follower.lastClaim = t - NpcRules::CLAIM_EVERY;
	CHECK(NpcRules::Decide(follower, t) == Ask::kNone);

	NpcRules::Facts ours{ .owner = Owner::kUs, .riddenThere = true };
	CHECK(NpcRules::Decide(ours, t) == Ask::kRelease);
	ours.lastClaim = t - 500ms;
	CHECK(NpcRules::Decide(ours, t) == Ask::kNone);
	// Ours and ridden by ours (two riders' word at once): kept, as our follower.
	NpcRules::Facts both{ .owner = Owner::kUs, .followsUs = true, .ridden = true, .riddenThere = true };
	CHECK(NpcRules::Decide(both, t) == Ask::kFollower);
	// A spawn of ours is never let go of.
	NpcRules::Facts spawn{ .owner = Owner::kUs, .spawn = true, .riddenThere = true };
	CHECK(NpcRules::Decide(spawn, t) == Ask::kNone);
}

TEST("ride share: a horse made as the game ran is shared as our spawn while ours ride it or it is our player's last")
{
	using NpcRules::Commander;
	CHECK(NpcRules::SharedRuntime(Commander::kNobody, true));
	CHECK(!NpcRules::SharedRuntime(Commander::kNobody, false));
	CHECK(!NpcRules::SharedRuntime(Commander::kOther, false));
	CHECK(NpcRules::SharedRuntime(Commander::kOurPlayer, false));
	CHECK(NpcRules::SharedRuntime(Commander::kOurNpc, false));
}

TEST("ride acts: each try has a name for the developer channel")
{
	for (const auto act : { Act::kNone, Act::kActivate, Act::kConsole, Act::kQuick, Act::kDismount, Act::kHold }) {
		CHECK(RideRules::ActName(act) != "?");
	}
}

// An actor leaving the world while in a ride (RideRules.h): the crash the rig saw was a horse deleted under our player.

TEST("ride leave: an actor in no ride goes at once, and nothing is asked")
{
	RideRules::Leave leave;
	const auto       t = Steady::now();
	CHECK(leave.Step({}, t) == RideRules::LeaveAct::kGo);
	CHECK(!leave.Waited());
	CHECK(leave.Asks() == 0u);
}

TEST("ride leave: a mount our player rides is never let go while our player is on it; our player is asked off the game's way, again each few seconds")
{
	using LA = RideRules::LeaveAct;
	RideRules::Leave        leave;
	const auto              t = Steady::now();
	RideRules::LeaveFacts   on{ .ourPlayer = true };
	CHECK(leave.Step(on, t) == LA::kDismount);  // the game's own way off: never the quick end for our player
	CHECK(leave.OurPlayer());                   // its AI left running meanwhile
	CHECK(leave.Step(on, t + 1s) == LA::kWait);
	CHECK(leave.Step(on, t + RideRules::LEAVE_ASK_EVERY) == LA::kDismount);  // refused (no room to get off): asked again
	// Long past the others' wait, still on: still waited for, and the log is told once.
	CHECK(leave.Step(on, t + 10min) == LA::kDismount);
	CHECK(leave.Step(on, t + 10min + 1s) == LA::kWait);
	CHECK(leave.TellStuck(on, t + 10min));
	CHECK(!leave.TellStuck(on, t + 11min));
	// Getting off now (the engine plays it): waited, nothing asked.
	RideRules::LeaveFacts gettingOff{ .ourPlayer = true, .busy = true };
	CHECK(leave.Step(gettingOff, t + 20min) == LA::kWait);
	// Off: it goes.
	CHECK(leave.Step({}, t + 20min + 1s) == LA::kGo);
	CHECK(!leave.OurPlayer());
	CHECK(leave.Waited());
	CHECK(leave.Asks() == 3u);
}

TEST("ride leave: our player's getting on or off is never cut short, however long it takes")
{
	using LA = RideRules::LeaveAct;
	RideRules::Leave      leave;
	const auto            t = Steady::now();
	RideRules::LeaveFacts busy{ .ourPlayer = true, .busy = true };
	CHECK(leave.Step(busy, t) == LA::kWait);
	CHECK(leave.Step(busy, t + 1min) == LA::kWait);
	CHECK(leave.Asks() == 0u);
	CHECK(leave.TellStuck(busy, t + 1min));
}

TEST("ride leave: a stand-in or a copy on it, or it on a mount, is got off quickly, then it goes after a short wait")
{
	using LA = RideRules::LeaveAct;
	RideRules::Leave      leave;
	const auto            t = Steady::now();
	RideRules::LeaveFacts other{ .other = true };
	CHECK(leave.Step(other, t) == LA::kQuick);
	CHECK(!leave.OurPlayer());  // retiring at once (its AI off), as before
	CHECK(leave.Step(other, t + 1s) == LA::kWait);
	CHECK(leave.Step(other, t + RideRules::LEAVE_ASK_EVERY) == LA::kQuick);
	CHECK(leave.Step(other, t + RideRules::LEAVE_WAIT_OTHERS) == LA::kGo);  // the quick end never took: it goes anyway
	CHECK(!leave.TellStuck(other, t + 1h));  // only our player's wait is told

	RideRules::Leave      busyLeave;
	RideRules::LeaveFacts busy{ .other = true, .busy = true };
	CHECK(busyLeave.Step(busy, t) == LA::kWait);
	CHECK(busyLeave.Step(busy, t + RideRules::LEAVE_WAIT_OTHERS) == LA::kGo);

	RideRules::Leave      offSoon;
	CHECK(offSoon.Step(other, t) == LA::kQuick);
	CHECK(offSoon.Step({}, t + 100ms) == LA::kGo);  // off by the next tick
}

TEST("ride leave: our player and a stand-in both in the ride: our player's rule holds it")
{
	using LA = RideRules::LeaveAct;
	RideRules::Leave      leave;
	const auto            t = Steady::now();
	RideRules::LeaveFacts both{ .ourPlayer = true, .other = true };
	CHECK(leave.Step(both, t) == LA::kDismount);
	CHECK(leave.Step(both, t + RideRules::LEAVE_WAIT_OTHERS + 1s) == LA::kDismount);
	CHECK(leave.Step(both, t + 1h) == LA::kDismount);  // never kGo while our player is on it
}

TEST("ride lost mount: our player's mount taken out of the world by anything else: off the game's way while it has its process, a few tries, then said once")
{
	using LA = RideRules::LostAct;
	RideRules::LostMount lost;
	const auto           t = Steady::now();
	CHECK(lost.Step({ .aboard = true, .gone = false, .hasProcess = true }, t) == LA::kNone);  // a mount in the world
	CHECK(lost.Step({ .aboard = false, .gone = true }, t) == LA::kNone);                       // on foot
	RideRules::LostFacts gone{ .aboard = true, .gone = true, .hasProcess = true };
	CHECK(lost.Step(gone, t) == LA::kDismount);
	CHECK(lost.Step(gone, t + 1s) == LA::kNone);
	for (int i = 1; i < RideRules::LOST_TRIES; ++i) {
		CHECK(lost.Step(gone, t + i * RideRules::LEAVE_ASK_EVERY) == LA::kDismount);
	}
	CHECK(lost.Tries() == RideRules::LOST_TRIES);
	CHECK(lost.Step(gone, t + 1h) == LA::kCannot);  // refused each time: said once
	CHECK(lost.Step(gone, t + 2h) == LA::kNone);
	// Off: a new mount lost later starts over.
	CHECK(lost.Step({ .aboard = false }, t + 3h) == LA::kNone);
	CHECK(lost.Tries() == 0);
	CHECK(lost.Step(gone, t + 4h) == LA::kDismount);
}

TEST("ride lost mount: a mount with no process left, or our player getting off: nothing the game offers is forced")
{
	using LA = RideRules::LostAct;
	RideRules::LostMount lost;
	const auto           t = Steady::now();
	CHECK(lost.Step({ .aboard = true, .gone = true, .hasProcess = true, .busy = true }, t) == LA::kNone);  // the engine is at it
	CHECK(lost.Step({ .aboard = true, .gone = true, .hasProcess = false }, t + 1s) == LA::kCannot);
	CHECK(lost.Step({ .aboard = true, .gone = true, .hasProcess = false }, t + 2s) == LA::kNone);
	CHECK(lost.Tries() == 0);
}

TEST("ride leave: every act has a name")
{
	using LA = RideRules::LeaveAct;
	for (const auto act : { LA::kGo, LA::kWait, LA::kDismount, LA::kQuick }) {
		CHECK(RideRules::LeaveActName(act) != "?");
	}
}

TEST("ride dismount gate: why the engine's way off would refuse a rider, in the engine's own order")
{
	using DB = RideRules::DismountBlock;
	const RideRules::DismountFacts free{ .onMount = true, .busy = false, .hasMount = true, .mountState = 0, .jumping = false };
	CHECK(RideRules::DismountBlocked(free) == DB::kNone);  // only the room beside the mount is left to the engine
	CHECK(RideRules::DismountBlocked({}) == DB::kNotOn);
	CHECK(RideRules::DismountBlocked({ .onMount = true, .busy = true, .hasMount = true, .mountState = 2, .jumping = true }) == DB::kBusy);
	CHECK(RideRules::DismountBlocked({ .onMount = true, .hasMount = false }) == DB::kNoMount);
	CHECK(RideRules::DismountBlocked({ .onMount = true, .hasMount = true, .mountState = RideRules::CHARACTER_IN_AIR, .jumping = true }) == DB::kMountInAir);
	CHECK(RideRules::DismountBlocked({ .onMount = true, .hasMount = true, .mountState = 1, .jumping = false }) == DB::kNone);  // a jump's start is not the air
	CHECK(RideRules::DismountBlocked({ .onMount = true, .hasMount = true, .mountState = -1, .jumping = true }) == DB::kJump);
	for (const auto block : { DB::kNone, DB::kNotOn, DB::kBusy, DB::kNoMount, DB::kMountInAir, DB::kJump }) {
		CHECK(RideRules::DismountBlockName(block) != "?");
	}
}

TEST("ride book: a spawn's end ends its ride, and only its own; a sit's book does the same")
{
	RideBook::Book          book;
	const Protocol::NpcKey  rider{ 0xFF000900, 1 };
	const auto              all = [](const Protocol::NpcKey&) { return true; };
	REQUIRE(book.Take(1, { NpcOn(rider, HORSE), NpcOn(SOLDIER, OTHER_HORSE) }, all).size() == 2u);
	CHECK(book.Gone(rider) == std::vector<Ride>({ NpcOff(rider) }));
	CHECK(book.Gone(rider).empty());
	CHECK(book.All() == std::vector<Ride>({ NpcOn(SOLDIER, OTHER_HORSE) }));
}

TEST("ride order: a carriage's horse is never picked, however near")
{
	using Horse = RideRules::HorseSeen;
	const Horse carriage{ .mount = false, .loaded = true, .distance = 50.0f };
	const Horse stable{ .mount = true, .loaded = true, .distance = 900.0f };
	const Horse nearer{ .mount = true, .loaded = true, .distance = 400.0f };
	const Horse away{ .mount = true, .loaded = false, .distance = 10.0f };
	CHECK(!RideRules::BetterHorse(carriage, nullptr));  // alone there: none is better than one nobody can ride
	CHECK(!RideRules::BetterHorse(carriage, &stable));
	CHECK(RideRules::BetterHorse(stable, nullptr));
	CHECK(RideRules::BetterHorse(nearer, &stable));
	CHECK(!RideRules::BetterHorse(stable, &nearer));
	CHECK(RideRules::BetterHorse(stable, &away));  // one with its 3D before one without
	CHECK(!RideRules::BetterHorse(away, &stable));
}
