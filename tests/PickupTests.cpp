#include "Test.h"

#include "FormTranslate.h"
#include "PickupBook.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/PickupRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

// What players take from the world (docs/DESIGN.md, "Taken from the world"): the messages (common/Protocol.h), their form
// IDs on the wire (common/FormTranslate.h), the server's book (common/PickupBook.h) and its handling (common/Server.cpp),
// and each game's rules (src/game/PickupRules.h). What reads and changes the game itself (src/game/Pickups.cpp) is tested
// in a game only: tools/rig/steps/pickups.sh.

using Protocol::Pickup;
using Protocol::PickupBatch;

namespace
{
	using MT = Protocol::MessageType;
	using namespace std::chrono_literals;
	using Clock = PickupRules::Clock;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	constexpr std::uint32_t SWEETROLL = 0x00064B3D;
	constexpr std::uint32_t DAGGER = 0x0001397E;
	constexpr std::uint32_t NIRNROOT = 0x000B6FBE;  // a flora

	Pickup Taken(std::uint32_t a_ref, std::uint32_t a_base = SWEETROLL)
	{
		return Pickup{ .ref = a_ref, .base = a_base, .kind = Pickup::kTaken };
	}

	Pickup Harvest(std::uint32_t a_ref, std::uint32_t a_base = NIRNROOT)
	{
		return Pickup{ .ref = a_ref, .base = a_base, .kind = Pickup::kHarvested };
	}

	std::vector<std::uint8_t> Batch(std::vector<Pickup> a_entries)
	{
		PickupBatch batch;
		batch.entries = std::move(a_entries);
		return Protocol::Encode(batch);
	}

	std::vector<std::uint8_t> Ask()
	{
		return Protocol::Writer{ MT::kAskPickups }.Data();
	}

	// The kRemotePickups batches among a_packets.
	std::vector<PickupBatch> Heard(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<PickupBatch> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kRemotePickups) {
				if (const auto batch = Protocol::DecodePickupBatch(packet)) {
					out.push_back(*batch);
				}
			}
		}
		return out;
	}

	std::vector<Pickup> Entries(const std::vector<PickupBatch>& a_batches)
	{
		std::vector<Pickup> out;
		for (const auto& batch : a_batches) {
			out.insert(out.end(), batch.entries.begin(), batch.entries.end());
		}
		return out;
	}

	const Clock::time_point T0 = Clock::time_point{} + 1h;
}

// ---- the messages -------------------------------------------------------------------------------------------------

TEST("pickups: a game's batch and the server's go there and back as they were; the server's fields never leave a game")
{
	CHECK(Protocol::VERSION >= 22);
	PickupBatch ours;
	ours.entries = { Taken(0x0001A2B3), Harvest(0x0003C001), Taken(0x02000D10, DAGGER) };
	const auto packet = Protocol::Encode(ours);
	CHECK(Protocol::PeekType(packet) == MT::kPickups);
	CHECK(packet.size() == 2 + 3 * 9);
	CHECK(Protocol::DecodePickupBatch(packet) == ours);

	// A game's own entry carries no player and no age, whatever it holds.
	auto told = ours;
	told.entries[0].playerId = 7;
	told.entries[0].ageHours = 3.0f;
	CHECK(Protocol::DecodePickupBatch(Protocol::Encode(told)) == ours);

	PickupBatch theirs;
	theirs.catchUp = true;
	theirs.entries = { Pickup{ .ref = 0x0001A2B3, .base = SWEETROLL, .kind = Pickup::kTaken, .playerId = 2 },
		Pickup{ .ref = 0x0003C001, .base = NIRNROOT, .kind = Pickup::kHarvested, .playerId = 3, .ageHours = 48.5f },
		Pickup{ .ref = 0x0003C002, .base = NIRNROOT, .kind = Pickup::kHarvested, .playerId = 3, .ageHours = 0.0f } };
	const auto remote = Protocol::Encode(theirs, MT::kRemotePickups);
	CHECK(Protocol::PeekType(remote) == MT::kRemotePickups);
	CHECK(Protocol::DecodePickupBatch(remote) == theirs);
	theirs.catchUp = false;
	CHECK(Protocol::DecodePickupBatch(Protocol::Encode(theirs, MT::kRemotePickups))->catchUp == false);

	// The ask is its type alone.
	const auto ask = Ask();
	CHECK(ask.size() == 1);
	CHECK(Protocol::PeekType(ask) == MT::kAskPickups);
	CHECK(!Protocol::DecodePickupBatch(ask));
}

TEST("pickups: a batch with no entry, too many, an entry of no reference or base, a kind or an age not known, or bytes left over is not read")
{
	CHECK(!Protocol::DecodePickupBatch(Batch({})));
	CHECK(!Protocol::DecodePickupBatch(Batch({ Taken(0) })));
	CHECK(!Protocol::DecodePickupBatch(Batch({ Taken(0x1A2B3, 0) })));
	auto odd = Taken(0x1A2B3);
	odd.kind = Pickup::KIND_MAX + 1;
	CHECK(!Protocol::DecodePickupBatch(Batch({ odd })));

	for (const float age : { -2.0f, -0.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), Protocol::MAX_PICKUP_AGE_HOURS * 2.0f }) {
		PickupBatch batch;
		batch.entries = { Pickup{ .ref = 0x1A2B3, .base = NIRNROOT, .kind = Pickup::kHarvested, .playerId = 1, .ageHours = age } };
		CHECK(!Protocol::DecodePickupBatch(Protocol::Encode(batch, MT::kRemotePickups)));
	}

	// The count byte saying more than MAX_PICKUP_BATCH (the encoder never writes one).
	auto many = Batch({ Taken(0x1A2B3) });
	many[1] = static_cast<std::uint8_t>(Protocol::MAX_PICKUP_BATCH + 1);
	CHECK(!Protocol::DecodePickupBatch(many));

	auto longer = Batch({ Taken(0x1A2B3) });
	longer.push_back(0);
	CHECK(!Protocol::DecodePickupBatch(longer));
	auto shorter = Batch({ Taken(0x1A2B3) });
	shorter.pop_back();
	CHECK(!Protocol::DecodePickupBatch(shorter));

	PickupBatch flagged;
	flagged.entries = { Taken(0x1A2B3) };
	auto remote = Protocol::Encode(flagged, MT::kRemotePickups);
	remote[1] = 2;  // a flag not known
	CHECK(!Protocol::DecodePickupBatch(remote));
}

TEST("pickups: a long list goes in batches of MAX_PICKUP_BATCH, each marked a catch-up when asked; none for none")
{
	CHECK(Protocol::PickupBatches({}, MT::kRemotePickups, true).empty());
	std::vector<Pickup> list;
	for (std::uint32_t i = 1; i <= 130; ++i) {
		list.push_back(Pickup{ .ref = 0x00100000 + i, .base = SWEETROLL, .kind = Pickup::kTaken, .playerId = 2 });
	}
	const auto packets = Protocol::PickupBatches(list, MT::kRemotePickups, true);
	REQUIRE(packets.size() == 3);
	std::vector<Pickup> back;
	for (const auto& packet : packets) {
		const auto batch = Protocol::DecodePickupBatch(packet);
		REQUIRE(batch);
		CHECK(batch->catchUp);
		CHECK(batch->entries.size() <= Protocol::MAX_PICKUP_BATCH);
		back.insert(back.end(), batch->entries.begin(), batch->entries.end());
	}
	CHECK(back == list);
	const auto ours = Protocol::PickupBatches(std::vector<Pickup>(list.begin(), list.begin() + 3), MT::kPickups);
	REQUIRE(ours.size() == 1);
	CHECK(Protocol::PeekType(ours[0]) == MT::kPickups);
}

TEST("pickups: references and bases are named by their plugin on the wire; an entry a game lacks is left out, and a batch left with none is not sent")
{
	using FormTranslate::Result;
	using FormTranslate::Way;
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "B.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp", "Extra.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);

	CHECK(FormTranslate::CarriesForms(MT::kPickups));
	CHECK(FormTranslate::CarriesForms(MT::kRemotePickups));
	CHECK(!FormTranslate::CarriesForms(MT::kAskPickups));

	// The guest took a sword of B.esp (its 01) lying in Skyrim.esm's cell, harvested a plant of Update.esm (its 02) whose
	// reference is Skyrim.esm's, and took an item of Extra.esp (its 04), which the host lacks.
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession,
		Batch({ Taken(0x00012345, 0x01000800), Harvest(0x00023456, 0x02000777), Taken(0x04000D11, SWEETROLL) }));
	REQUIRE(out.kind == Result::Kind::kChanged);
	const auto told = Protocol::DecodePickupBatch(out.packet);
	REQUIRE(told);
	REQUIRE(told->entries.size() == 3);
	CHECK(told->entries[0].base == 0x03000800);  // B.esp is the session's 03
	CHECK(told->entries[1].base == 0x01000777);  // Update.esm its 01
	CHECK(told->entries[1].kind == Pickup::kHarvested);
	CHECK(told->entries[2].ref == 0x04000D11);   // Extra.esp its 04

	// The server passes them on under the guest's number; the host lacks Extra.esp: that one is left out (counted).
	PickupBatch passed = *told;
	for (auto& entry : passed.entries) {
		entry.playerId = 2;
	}
	const auto atHost = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(passed, MT::kRemotePickups));
	REQUIRE(atHost.kind == Result::Kind::kChanged);
	CHECK(atHost.entries == 1);
	const auto heard = Protocol::DecodePickupBatch(atHost.packet);
	REQUIRE(heard);
	REQUIRE(heard->entries.size() == 2);
	CHECK(heard->entries[0].base == 0x03000800);  // the host's B.esp is 03 too
	CHECK(heard->entries[0].playerId == 2);
	CHECK(heard->entries[1].ref == 0x00023456);

	// Only what the host lacks: nothing to send.
	PickupBatch extraOnly;
	extraOnly.entries = { Pickup{ .ref = 0x04000D11, .base = SWEETROLL, .kind = Pickup::kTaken, .playerId = 2 } };
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(extraOnly, MT::kRemotePickups)).kind == Result::Kind::kDrop);
	// ... nor a base it lacks.
	extraOnly.entries[0] = Pickup{ .ref = 0x00012345, .base = 0x04000800, .kind = Pickup::kTaken, .playerId = 2 };
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(extraOnly, MT::kRemotePickups)).kind == Result::Kind::kDrop);

	// A runtime reference has no ID anywhere: left out on its way out.
	const auto runtime = FormTranslate::Translate(guestEdge, Way::kToSession, Batch({ Taken(0xFF000123), Taken(0x00012345) }));
	REQUIRE(runtime.kind == Result::Kind::kChanged);
	const auto kept = Protocol::DecodePickupBatch(runtime.packet);
	REQUIRE(kept);
	REQUIRE(kept->entries.size() == 1);
	CHECK(kept->entries[0].ref == 0x00012345);
}

// ---- the server's book --------------------------------------------------------------------------------------------

TEST("pickup book: a loose item is taken once, by its first picker; nobody is sent their own, the rest in the order taken")
{
	PickupBook book;
	Pickup     out;
	CHECK(book.Report(Taken(0x1A2B3), 1, std::nullopt, out) == PickupBook::Take::kNews);
	CHECK(out.playerId == 1);
	CHECK(out.ageHours == Pickup::AGE_UNKNOWN);
	CHECK(book.Report(Taken(0x1A2B3), 2, std::nullopt, out) == PickupBook::Take::kSame);  // both had it: the first kept
	CHECK(book.Report(Taken(0x1A2B3), 1, 5.0, out) == PickupBook::Take::kSame);
	CHECK(book.Report(Taken(0x1A2B4, DAGGER), 2, 5.0, out) == PickupBook::Take::kNews);
	CHECK(book.Report(Harvest(0x3C001), 1, 5.0, out) == PickupBook::Take::kNews);
	CHECK(book.Size() == 3);
	CHECK(book.Has(0x1A2B3));
	CHECK(!book.Has(0x1A2B5));

	const auto forThree = book.For(3, 5.0);
	REQUIRE(forThree.size() == 3);
	CHECK(forThree[0].ref == 0x1A2B3);
	CHECK(forThree[0].playerId == 1);
	CHECK(forThree[1].ref == 0x1A2B4);
	CHECK(forThree[1].base == DAGGER);
	CHECK(forThree[2].ref == 0x3C001);
	const auto forOne = book.For(1, 5.0);
	REQUIRE(forOne.size() == 1);
	CHECK(forOne[0].ref == 0x1A2B4);
	CHECK(book.For(2, 5.0).size() == 2);

	// A reference keeps the kind it came with.
	CHECK(book.Report(Harvest(0x1A2B3), 2, 9.0, out) == PickupBook::Take::kSame);
	CHECK(book.Report(Taken(0x3C001, NIRNROOT), 2, 9.0, out) == PickupBook::Take::kSame);
	CHECK(book.For(3, 5.0)[0].kind == Pickup::kTaken);

	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(book.For(3, 5.0).empty());
}

TEST("pickup book: no reference, a runtime one, no base or a kind not known is refused; a full book keeps no new one")
{
	PickupBook book{ 2 };
	Pickup     out;
	CHECK(book.Report(Taken(0), 1, std::nullopt, out) == PickupBook::Take::kRefused);
	CHECK(book.Report(Taken(0xFF000801), 1, std::nullopt, out) == PickupBook::Take::kRefused);
	CHECK(book.Report(Taken(0x1A2B3, 0), 1, std::nullopt, out) == PickupBook::Take::kRefused);
	auto odd = Taken(0x1A2B3);
	odd.kind = 9;
	CHECK(book.Report(odd, 1, std::nullopt, out) == PickupBook::Take::kRefused);
	CHECK(book.Size() == 0);

	CHECK(book.Report(Taken(0x1), 1, std::nullopt, out) == PickupBook::Take::kNews);
	CHECK(book.Report(Harvest(0x2), 1, 1.0, out) == PickupBook::Take::kNews);
	CHECK(book.Report(Taken(0x3), 1, std::nullopt, out) == PickupBook::Take::kFull);
	CHECK(book.Size() == 2);
	// What it holds still takes reports: a harvest said again later is news.
	CHECK(book.Report(Taken(0x1), 2, std::nullopt, out) == PickupBook::Take::kSame);
	CHECK(book.Report(Harvest(0x2), 2, 3.0, out) == PickupBook::Take::kNews);
}

TEST("pickup book: a harvest said again an hour of the session's clock later is news, by its new harvester; ages by the clock now")
{
	PickupBook book;
	Pickup     out;
	CHECK(book.Report(Harvest(0x3C001), 1, 10.0, out) == PickupBook::Take::kNews);
	CHECK(out.ageHours == 0.0f);
	CHECK(book.Report(Taken(0x1A2B3), 1, 10.0, out) == PickupBook::Take::kNews);
	CHECK(book.Report(Harvest(0x3C001), 2, 10.0, out) == PickupBook::Take::kSame);
	CHECK(book.Report(Harvest(0x3C001), 2, 10.0 + 0.5 / 24.0, out) == PickupBook::Take::kSame);
	CHECK(book.Report(Harvest(0x3C001), 2, std::nullopt, out) == PickupBook::Take::kSame);  // no clock: not later

	// Two days later by the session's clock.
	auto aged = book.For(3, 12.0);
	REQUIRE(aged.size() == 2);
	CHECK(aged[0].ref == 0x3C001);
	CHECK(std::abs(aged[0].ageHours - 48.0f) < 0.01f);
	CHECK(aged[1].ageHours == Pickup::AGE_UNKNOWN);  // a loose item has no age
	// A clock gone back (a load) ages it 0; no clock now, not known.
	CHECK(book.For(3, 9.0)[0].ageHours == 0.0f);
	CHECK(book.For(3, std::nullopt)[0].ageHours == Pickup::AGE_UNKNOWN);
	CHECK(book.For(3, std::numeric_limits<double>::quiet_NaN())[0].ageHours == Pickup::AGE_UNKNOWN);

	// Harvested again by player 2: its harvester now, said last.
	CHECK(book.Report(Harvest(0x3C001), 2, 12.0, out) == PickupBook::Take::kNews);
	CHECK(out.playerId == 2);
	CHECK(out.ageHours == 0.0f);
	aged = book.For(3, 12.5);
	REQUIRE(aged.size() == 2);
	CHECK(aged[1].ref == 0x3C001);
	CHECK(std::abs(aged[1].ageHours - 12.0f) < 0.01f);
	CHECK(book.For(2, 12.5).size() == 1);  // its own now
	CHECK(book.For(1, 12.5).size() == 1);  // player 1's loose item is theirs; the harvest is player 2's

	// A harvest kept with no clock is news when said with one; one said with a clock that is no number is kept with none.
	CHECK(book.Report(Harvest(0x3C002), 1, std::numeric_limits<double>::infinity(), out) == PickupBook::Take::kNews);
	CHECK(out.ageHours == Pickup::AGE_UNKNOWN);
	CHECK(book.Report(Harvest(0x3C002), 2, 1.0, out) == PickupBook::Take::kNews);
	CHECK(out.playerId == 2);
}

// ---- the server ---------------------------------------------------------------------------------------------------

TEST("server: a pickup goes to the others under its picker's number, never back to the picker; the same again is not news")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(ada);
	REQUIRE(bo);
	REQUIRE(cy);
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	(void)f.fake->Take(3);

	f.fake->Deliver(1, Batch({ Taken(0x1A2B3), Harvest(0x3C001) }));
	for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
		const auto heard = Heard(f.fake->TakeThrough(peer, Type(MT::kRemotePickups)));
		REQUIRE(heard.size() == 1);
		CHECK(!heard[0].catchUp);
		REQUIRE(heard[0].entries.size() == 2);
		CHECK(heard[0].entries[0].ref == 0x1A2B3);
		CHECK(heard[0].entries[0].playerId == ada->playerId);
		CHECK(heard[0].entries[1].kind == Pickup::kHarvested);
		CHECK(heard[0].entries[1].ageHours == Pickup::AGE_UNKNOWN);  // no clock in this session yet
	}
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());

	// Said again, by Ada or by Bo (who took it too before hearing): nothing new for anyone. A runtime reference: kept by none.
	f.fake->Deliver(1, Batch({ Taken(0x1A2B3) }));
	f.fake->Deliver(2, Batch({ Taken(0x1A2B3), Harvest(0x3C001), Taken(0xFF000801) }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 }, PeerId{ 3 } }) {
		CHECK(Heard(f.fake->Take(peer)).empty());
	}
	// One new among old ones: that one alone.
	f.fake->Deliver(2, Batch({ Taken(0x1A2B3), Taken(0x1A2B4, DAGGER) }));
	const auto news = Entries(Heard(f.fake->TakeThrough(1, Type(MT::kRemotePickups))));
	REQUIRE(news.size() == 1);
	CHECK(news[0].ref == 0x1A2B4);
	CHECK(news[0].playerId == bo->playerId);
}

TEST("server: a joiner hears every kept pickup but its own as a catch-up; a game that loaded asks and hears them again")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	std::vector<Pickup> adas;
	for (std::uint32_t i = 1; i <= 70; ++i) {
		adas.push_back(Taken(0x00100000 + i));
	}
	for (const auto& packet : Protocol::PickupBatches(adas, MT::kPickups)) {
		f.fake->Deliver(1, packet);
	}
	f.fake->Deliver(2, Batch({ Harvest(0x3C001) }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(cy);
	REQUIRE(f.fake->Settle());
	const auto caught = Heard(f.fake->Take(3));
	REQUIRE(caught.size() == 2);
	CHECK(std::ranges::all_of(caught, &PickupBatch::catchUp));
	const auto all = Entries(caught);
	REQUIRE(all.size() == 71);
	CHECK(all[0].ref == 0x00100001);
	CHECK(all[69].ref == 0x00100046);
	CHECK(all[70].ref == 0x3C001);
	CHECK(all[70].playerId == bo->playerId);
	CHECK(Heard(f.fake->Take(1)).empty());  // a joiner's welcome sends the others nothing of it

	// Bo loads a save: it asks, and hears Ada's, never its own harvest (its save has the plant as it was: Bo's to harvest).
	f.fake->Deliver(2, Ask());
	REQUIRE(f.fake->Settle());
	const auto again = Entries(Heard(f.fake->Take(2)));
	REQUIRE(again.size() == 70);
	CHECK(std::ranges::none_of(again, [](const Pickup& a_p) { return a_p.ref == 0x3C001; }));
	// An ask with more bytes is no ask.
	auto odd = Ask();
	odd.push_back(0);
	f.fake->Deliver(2, odd);
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(2)).empty());
}

TEST("server: a harvest is aged by the session's clock for a joiner; harvested again a game hour later it is the new harvester's")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));  // the clock's owner: in the longest
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	f.fake->Deliver(1, Protocol::Encode(Protocol::ClockState{ .gameHour = 9.0f, .daysPassed = 10.0f, .timeScale = 20.0f, .worldspace = 0x3C }));
	REQUIRE(f.fake->WaitFor(2, Type(MT::kRemoteClock)));
	f.fake->Deliver(1, Batch({ Harvest(0x3C001) }));
	const auto first = Entries(Heard(f.fake->TakeThrough(2, Type(MT::kRemotePickups))));
	REQUIRE(first.size() == 1);
	CHECK(first[0].ageHours == 0.0f);

	// Two game days later Cy joins: the harvest is 48 hours old.
	f.fake->Deliver(1, Protocol::Encode(Protocol::ClockState{ .gameHour = 9.0f, .daysPassed = 12.0f, .timeScale = 20.0f, .worldspace = 0x3C }));
	REQUIRE(f.fake->Settle());
	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(cy);
	REQUIRE(f.fake->Settle());
	const auto caught = Entries(Heard(f.fake->Take(3)));
	REQUIRE(caught.size() == 1);
	CHECK(std::abs(caught[0].ageHours - 48.0f) < 0.01f);
	CHECK(caught[0].playerId == ada->playerId);

	// Bo harvests it again (it grew back in Bo's world): news to Ada and Cy, Bo's now.
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Batch({ Harvest(0x3C001) }));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		const auto again = Entries(Heard(f.fake->TakeThrough(peer, Type(MT::kRemotePickups))));
		REQUIRE(again.size() == 1);
		CHECK(again[0].playerId == bo->playerId);
		CHECK(again[0].ageHours == 0.0f);
	}
	// The same hour again: not news.
	f.fake->Deliver(3, Batch({ Harvest(0x3C001) }));
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());
	CHECK(Heard(f.fake->Take(2)).empty());
	// Ada asks: Bo's harvest is not Ada's own, so Ada hears it.
	f.fake->Deliver(1, Ask());
	const auto asked = Entries(Heard(f.fake->TakeThrough(1, Type(MT::kRemotePickups))));
	REQUIRE(asked.size() == 1);
	CHECK(asked[0].playerId == bo->playerId);
}

TEST("server: past its budget a player's pickup batches are dropped, said in the log once; a new session starts with none kept")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	constexpr std::uint32_t BURST = 60;  // the budget holds 32 at once, and 8 more a second
	for (std::uint32_t i = 1; i <= BURST; ++i) {
		f.fake->Deliver(1, Batch({ Taken(0x00200000 + i) }));
	}
	REQUIRE(f.fake->Settle());
	const auto passed = Heard(f.fake->Take(2)).size();
	CHECK(passed >= 32);
	CHECK(passed < BURST);
	CHECK(f.LoggedSoon("faster than the server passes it on"));
	const auto lines = f.LogLines();
	CHECK(std::ranges::count_if(lines, [](const std::string& a_l) { return a_l.find("faster than the server passes it on") != std::string::npos; }) == 1);

	// Everyone leaves; the next player in starts a new session: nothing kept.
	f.fake->Drop(1);
	f.fake->Drop(2);
	REQUIRE(f.fake->Settle());
	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(cy);
	f.fake->Deliver(3, Ask());
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(3)).empty());
}

// ---- each game's rules --------------------------------------------------------------------------------------------

TEST("pickup rules: every loose item kind is the session's; keys, books, a quest's, a runtime reference and what is no item are not")
{
	using PickupRules::ItemKind;
	using PickupRules::Why;
	for (const auto kind : { ItemKind::kWeapon, ItemKind::kArmor, ItemKind::kAmmo, ItemKind::kPotion, ItemKind::kIngredient, ItemKind::kMisc,
			 ItemKind::kSoulGem, ItemKind::kScroll, ItemKind::kLight, ItemKind::kApparatus }) {
		CHECK(PickupRules::Takeable(kind, false, false, false) == Why::kShared);
		CHECK(PickupRules::Takeable(kind, true, false, false) == Why::kRuntime);
		CHECK(PickupRules::Takeable(kind, false, true, false) == Why::kQuest);
		CHECK(PickupRules::Takeable(kind, false, false, true) == Why::kPersistent);
	}
	// The engine's own in an inventory: persistent now, or taken while a quest held it and put down since.
	CHECK(!PickupRules::ItselfTaken(false, false));
	CHECK(PickupRules::ItselfTaken(true, false));
	CHECK(PickupRules::ItselfTaken(false, true));
	CHECK(PickupRules::ItselfTaken(true, true));
	CHECK(PickupRules::Takeable(ItemKind::kKey, false, false, false) == Why::kKey);
	CHECK(PickupRules::Takeable(ItemKind::kBook, false, false, false) == Why::kBook);
	CHECK(PickupRules::Takeable(ItemKind::kOther, false, false, false) == Why::kNotItem);
	CHECK(PickupRules::Harvestable(true, false, false) == Why::kShared);
	CHECK(PickupRules::Harvestable(false, false, false) == Why::kNotItem);
	CHECK(PickupRules::Harvestable(true, true, false) == Why::kRuntime);
	CHECK(PickupRules::Harvestable(true, false, true) == Why::kQuest);
	for (std::size_t i = 0; i < PickupRules::WHY_COUNT; ++i) {
		CHECK(std::string{ PickupRules::WhyName(static_cast<Why>(i)) } != "?");
	}
}

TEST("pickup rules: the receiver takes its own reference out, or knows it gone, parked, held or not loaded; another base, a key or a quest's stays")
{
	using PickupRules::Facts;
	using PickupRules::ItemKind;
	using PickupRules::Judged;
	using PickupRules::Verdict;
	using PickupRules::Why;
	const Facts lying{ .found = true, .base = SWEETROLL, .item = ItemKind::kPotion, .inCell = true };
	const auto  with = [&](auto a_change, const Pickup& a_entry = Taken(0x1A2B3)) {
		auto facts = lying;
		a_change(facts);
		return PickupRules::Receive(a_entry, facts, 240.0f);
	};
	const auto same = [](Facts&) {};
	CHECK((with(same) == Judged{ Verdict::kApply, Why::kShared }));
	// Disabled here is no proof it was taken (an enable parent off, a script's disable): parked and watched, never forgotten.
	CHECK((with([](Facts& a_f) { a_f.disabled = true; }) == Judged{ Verdict::kParked, Why::kShared }));
	CHECK((with([](Facts& a_f) { a_f.disabled = true; a_f.deleted = true; }) == Judged{ Verdict::kAlready, Why::kShared }));
	CHECK((with([](Facts& a_f) { a_f.deleted = true; }) == Judged{ Verdict::kAlready, Why::kShared }));
	CHECK((with([](Facts& a_f) { a_f.inCell = false; }) == Judged{ Verdict::kHeld, Why::kShared }));
	CHECK((with([](Facts& a_f) { a_f = Facts{}; }) == Judged{ Verdict::kWait, Why::kShared }));
	CHECK((with([](Facts& a_f) { a_f.base = DAGGER; }) == Judged{ Verdict::kSkip, Why::kOtherBase }));
	CHECK((with([](Facts& a_f) { a_f.item = ItemKind::kKey; }) == Judged{ Verdict::kSkip, Why::kKey }));
	CHECK((with([](Facts& a_f) { a_f.item = ItemKind::kBook; }) == Judged{ Verdict::kSkip, Why::kBook }));
	CHECK((with([](Facts& a_f) { a_f.item = ItemKind::kOther; }) == Judged{ Verdict::kSkip, Why::kNotItem }));
	CHECK((with([](Facts& a_f) { a_f.questAlias = true; }) == Judged{ Verdict::kSkip, Why::kQuest }));
	// A persistent one is itself wherever our player put it: lying here, held, or disabled by something else.
	CHECK((with([](Facts& a_f) { a_f.persistent = true; }) == Judged{ Verdict::kSkip, Why::kPersistent }));
	CHECK((with([](Facts& a_f) { a_f.persistent = true; a_f.inCell = false; }) == Judged{ Verdict::kSkip, Why::kPersistent }));
	CHECK((with([](Facts& a_f) { a_f.persistent = true; a_f.disabled = true; }) == Judged{ Verdict::kSkip, Why::kPersistent }));
	CHECK(!PickupRules::KeepAfter(Verdict::kSkip, Pickup::kTaken, false, PickupRules::Waiting::State::kWaiting));  // nor watched
	CHECK((with(same, Taken(0xFF000123)) == Judged{ Verdict::kSkip, Why::kRuntime }));
}

TEST("pickup rules: a harvest is made on a plant not harvested here; one older than this game's respawn time has grown back")
{
	using PickupRules::Facts;
	using PickupRules::Judged;
	using PickupRules::Verdict;
	using PickupRules::Why;
	const Facts plant{ .found = true, .base = NIRNROOT, .plant = true, .inCell = true };
	auto        entry = Harvest(0x3C001);
	CHECK((PickupRules::Receive(entry, plant, 240.0f) == Judged{ Verdict::kApply, Why::kShared }));
	auto harvested = plant;
	harvested.harvested = true;
	CHECK((PickupRules::Receive(entry, harvested, 240.0f) == Judged{ Verdict::kAlready, Why::kShared }));
	auto notPlant = plant;
	notPlant.plant = false;
	CHECK((PickupRules::Receive(entry, notPlant, 240.0f) == Judged{ Verdict::kSkip, Why::kNotItem }));
	auto quest = plant;
	quest.questAlias = true;
	CHECK((PickupRules::Receive(entry, quest, 240.0f) == Judged{ Verdict::kSkip, Why::kQuest }));
	CHECK((PickupRules::Receive(entry, Facts{}, 240.0f) == Judged{ Verdict::kWait, Why::kShared }));

	entry.ageHours = 239.0f;
	CHECK((PickupRules::Receive(entry, plant, 240.0f) == Judged{ Verdict::kApply, Why::kShared }));
	entry.ageHours = 240.0f;
	CHECK((PickupRules::Receive(entry, plant, 240.0f) == Judged{ Verdict::kSkip, Why::kRegrown }));
	CHECK((PickupRules::Receive(entry, plant, 0.0f) == Judged{ Verdict::kApply, Why::kShared }));  // no respawn time known
	entry.ageHours = Pickup::AGE_UNKNOWN;
	CHECK((PickupRules::Receive(entry, plant, 240.0f) == Judged{ Verdict::kApply, Why::kShared }));
	// A harvested plant's reference is never "held" (it never leaves its cell): not in a cell still harvests it.
	auto loose = plant;
	loose.inCell = false;
	CHECK((PickupRules::Receive(entry, loose, 240.0f) == Judged{ Verdict::kApply, Why::kShared }));
}

TEST("pickup rules: a harvest is read from our player's activation, before or after the harvest; one no activation explains asks for a scan")
{
	PickupRules::Harvests harvests;
	std::map<std::uint32_t, std::optional<bool>> world;  // what each reference reads now
	const auto read = [&](std::uint32_t a_ref) -> std::optional<bool> {
		const auto it = world.find(a_ref);
		return it != world.end() ? it->second : std::nullopt;
	};

	// The activation's event came before the harvest: watched until it reads harvested.
	world[0xA1] = false;
	harvests.Activated(0xA1, NIRNROOT, false, true, T0);
	auto due = harvests.Tend(T0 + 16ms, read);
	CHECK(due.refs.empty());
	CHECK(harvests.Watched() == 1);
	world[0xA1] = true;
	harvests.Harvested(NIRNROOT, T0 + 20ms);
	due = harvests.Tend(T0 + 32ms, read);
	CHECK((due.refs == std::vector<std::uint32_t>{ 0xA1 }));
	CHECK(harvests.Watched() == 0);
	due = harvests.Tend(T0 + 5s, read);  // its harvest event was taken by it: no scan
	CHECK(due.scans.empty());

	// The event came after: harvested already, and a harvest of its produce within PAIR makes it ours.
	world[0xA2] = true;
	harvests.Activated(0xA2, NIRNROOT, true, true, T0 + 10s);
	harvests.Harvested(NIRNROOT, T0 + 10s + 5ms);
	due = harvests.Tend(T0 + 10s + 16ms, read);
	CHECK((due.refs == std::vector<std::uint32_t>{ 0xA2 }));

	// Harvested before (it gives nothing, no harvest comes): not ours, forgotten after WATCH.
	world[0xA3] = true;
	harvests.Activated(0xA3, NIRNROOT, true, true, T0 + 20s);
	CHECK(harvests.Tend(T0 + 21s, read).refs.empty());
	CHECK(harvests.Watched() == 1);
	CHECK(harvests.Tend(T0 + 24s, read).refs.empty());
	CHECK(harvests.Watched() == 0);

	// Not harvested, and never: forgotten after WATCH. Gone from memory: forgotten at once.
	world[0xA4] = false;
	harvests.Activated(0xA4, NIRNROOT, false, true, T0 + 30s);
	CHECK(harvests.Tend(T0 + 34s, read).refs.empty());
	CHECK(harvests.Watched() == 0);
	harvests.Activated(0xA5, NIRNROOT, false, true, T0 + 40s);
	CHECK(harvests.Tend(T0 + 40s + 16ms, read).refs.empty());
	CHECK(harvests.Watched() == 0);

	// A plant of a leveled produce (0) pairs with whatever item the harvest names.
	world[0xA6] = true;
	harvests.Activated(0xA6, 0, true, true, T0 + 50s);
	harvests.Harvested(0x0006BC00, T0 + 50s + 10ms);
	CHECK((harvests.Tend(T0 + 50s + 16ms, read).refs == std::vector<std::uint32_t>{ 0xA6 }));

	// A harvest of a produce another plant's activation does not pair with: unexplained, so a scan (once a produce).
	world[0xA7] = true;
	harvests.Activated(0xA7, NIRNROOT, true, true, T0 + 60s);
	harvests.Harvested(0x0003AD5B, T0 + 60s);
	harvests.Harvested(0x0003AD5B, T0 + 60s + 100ms);
	harvests.Harvested(0x0004DA22, T0 + 60s + 100ms);
	due = harvests.Tend(T0 + 61s, read);
	CHECK(due.refs.empty());
	CHECK(due.scans.empty());  // within PAIR: still waiting for its activation
	due = harvests.Tend(T0 + 63s, read);
	CHECK(due.refs.empty());
	REQUIRE(due.scans.size() == 2);
	CHECK(due.scans[0] == 0x0003AD5B);
	CHECK(due.scans[1] == 0x0004DA22);
	CHECK(harvests.Tend(T0 + 64s, read).scans.empty());

	// Watched once a reference: a second activation replaces the first. Clear forgets all.
	world[0xA8] = false;
	harvests.Activated(0xA8, NIRNROOT, false, true, T0 + 70s);
	harvests.Activated(0xA8, NIRNROOT, false, true, T0 + 70s + 100ms);
	CHECK(harvests.Watched() == 1);
	harvests.Activated(0, NIRNROOT, false, true, T0 + 70s);
	CHECK(harvests.Watched() == 1);
	harvests.Clear();
	CHECK(harvests.Watched() == 0);
}

TEST("pickup rules: a mod's activation of a plant harvested long ago never takes the event of the plant it really harvests")
{
	PickupRules::Harvests harvests;
	PickupRules::Plants   plants;
	std::map<std::uint32_t, std::optional<bool>> world;
	const auto read = [&](std::uint32_t a_ref) -> std::optional<bool> {
		const auto it = world.find(a_ref);
		return it != world.end() ? it->second : std::nullopt;
	};
	// What the tick does with an activation: watched by what Plants saw of it.
	const auto activated = [&](std::uint32_t a_ref, std::uint32_t a_produce, Clock::time_point a_at) {
		return harvests.Activated(a_ref, a_produce, world[a_ref].value_or(false), plants.SeenGrowing(a_ref), a_at);
	};

	// The save's harvest (first seen harvested) and a plant seen growing. A mod that harvests in a radius activates both:
	// the old one first. The activations' events come after the harvest, so both read harvested.
	world[0xD1] = true;
	plants.Saw(0xD1, true);
	world[0xD2] = false;
	plants.Saw(0xD2, false);
	world[0xD2] = true;  // the mod's harvest
	CHECK(!activated(0xD1, NIRNROOT, T0));  // an old harvest: not watched
	CHECK(activated(0xD2, NIRNROOT, T0 + 5ms));
	CHECK(harvests.Watched() == 1);
	harvests.Harvested(NIRNROOT, T0 + 10ms);
	auto due = harvests.Tend(T0 + 16ms, read);
	CHECK((due.refs == std::vector<std::uint32_t>{ 0xD2 }));  // the plant really harvested is the one told
	CHECK(harvests.Tend(T0 + 5s, read).scans.empty());

	// The same with the real plant's event before its harvest (read growing as it came).
	world[0xD3] = false;
	plants.Saw(0xD3, false);
	CHECK(!activated(0xD1, NIRNROOT, T0 + 10s));
	CHECK(activated(0xD3, NIRNROOT, T0 + 10s + 5ms));
	world[0xD3] = true;
	harvests.Harvested(NIRNROOT, T0 + 10s + 10ms);
	due = harvests.Tend(T0 + 10s + 16ms, read);
	CHECK((due.refs == std::vector<std::uint32_t>{ 0xD3 }));
	CHECK(harvests.Tend(T0 + 15s, read).scans.empty());

	// A leveled produce (0 pairs with any harvest): the old one is still not watched, so a harvest with no activation of
	// its own goes to a scan (which reports only plants seen growing), never to the old plant.
	world[0xD4] = true;
	plants.Saw(0xD4, true);
	CHECK(!activated(0xD4, 0, T0 + 20s));
	harvests.Harvested(0x0006BC00, T0 + 20s + 10ms);
	CHECK(harvests.Tend(T0 + 20s + 16ms, read).refs.empty());
	due = harvests.Tend(T0 + 23s, read);
	CHECK(due.refs.empty());
	CHECK((due.scans == std::vector<std::uint32_t>{ 0x0006BC00 }));

	// An old plant's activation drops an earlier watch of it; a plant seen growing, harvested by the census's next look
	// before the event (not reported yet), is still watched.
	world[0xD5] = false;
	plants.Saw(0xD5, false);
	CHECK(activated(0xD5, NIRNROOT, T0 + 30s));
	world[0xD5] = true;
	plants.Saw(0xD5, true);
	CHECK(plants.SeenGrowing(0xD5));
	CHECK(activated(0xD5, NIRNROOT, T0 + 30s + 100ms));
	CHECK(harvests.Watched() == 1);
	plants.Reported(0xD5);
	CHECK(!activated(0xD5, NIRNROOT, T0 + 31s));
	CHECK(harvests.Watched() == 0);
}

TEST("pickup rules: our entries go once each, at most MAX_PICKUP_BATCH a batch, a batch every PACE; past MAX the oldest go")
{
	PickupRules::Outbox outbox;
	CHECK(!outbox.Due(T0));
	CHECK(outbox.Add(Taken(0x1)));
	CHECK(!outbox.Add(Taken(0x1)));
	CHECK(outbox.Add(Harvest(0x1)));  // another kind of the same reference
	auto told = Taken(0x2);
	told.playerId = 9;
	told.ageHours = 5.0f;
	CHECK(outbox.Add(told));
	const auto first = outbox.Due(T0);
	REQUIRE(first);
	REQUIRE(first->size() == 3);
	CHECK((*first)[2].playerId == 0);  // ours: no player, no age
	CHECK((*first)[2].ageHours == Pickup::AGE_UNKNOWN);
	CHECK(outbox.Size() == 0);

	for (std::uint32_t i = 1; i <= 100; ++i) {
		CHECK(outbox.Add(Taken(0x100 + i)));
	}
	CHECK(!outbox.Due(T0 + 100ms));  // PACE after the last batch
	const auto second = outbox.Due(T0 + PickupRules::Outbox::PACE);
	REQUIRE(second);
	CHECK(second->size() == Protocol::MAX_PICKUP_BATCH);
	CHECK(second->front().ref == 0x101);
	CHECK(!outbox.Due(T0 + PickupRules::Outbox::PACE + 1ms));
	const auto third = outbox.Due(T0 + 2 * PickupRules::Outbox::PACE);
	REQUIRE(third);
	CHECK(third->size() == 100 - Protocol::MAX_PICKUP_BATCH);
	CHECK(!outbox.Due(T0 + 10s));

	for (std::uint32_t i = 1; i <= PickupRules::Outbox::MAX + 2; ++i) {
		(void)outbox.Add(Taken(0x10000 + i));
	}
	CHECK(outbox.Size() == PickupRules::Outbox::MAX);
	CHECK(outbox.Overflow() == 2);
	CHECK(outbox.Due(T0 + 20s)->front().ref == 0x10003);
	outbox.Clear();
	CHECK(outbox.Size() == 0);
}

TEST("pickup rules: what waits for its cell is kept by reference, the newest word on each, swept round a few at a time; a full list refuses new ones")
{
	PickupRules::Waiting waiting;
	CHECK(waiting.Add(Taken(0x1)));
	CHECK(waiting.Add(Harvest(0x2)));
	CHECK(waiting.Add(Taken(0x3)));
	auto newer = Harvest(0x2);
	newer.ageHours = 12.0f;
	CHECK(waiting.Add(newer));
	CHECK(waiting.Size() == 3);
	REQUIRE(waiting.Find(0x2));
	CHECK(waiting.Find(0x2)->ageHours == 12.0f);
	CHECK(!waiting.Find(0x4));

	auto swept = waiting.Sweep(2);
	REQUIRE(swept.size() == 2);
	CHECK(swept[0].ref == 0x1);
	CHECK(swept[1].ref == 0x2);
	swept = waiting.Sweep(2);
	REQUIRE(swept.size() == 2);
	CHECK(swept[0].ref == 0x3);
	CHECK(swept[1].ref == 0x1);
	waiting.Remove(0x2);
	swept = waiting.Sweep(5);  // each once a sweep at most
	CHECK(swept.size() == 2);
	CHECK(waiting.Size() == 2);
	waiting.Clear();
	CHECK(waiting.Size() == 0);
	CHECK(waiting.Sweep(5).empty());

	for (std::uint32_t i = 1; i <= PickupRules::Waiting::MAX; ++i) {
		REQUIRE(waiting.Add(Taken(0x100000 + i)));
	}
	CHECK(!waiting.Add(Taken(0x1)));
	CHECK(waiting.Refused() == 1);
	CHECK(waiting.Add(Harvest(0x100001)));  // a newer word on one it holds still goes in
}

TEST("pickup rules: the references told or made since the welcome are known, ours apart from the session's")
{
	PickupRules::Known known;
	known.Ours(0x1);
	known.Theirs(0x2);
	CHECK(known.Has(0x1));
	CHECK(known.Has(0x2));
	CHECK(!known.Has(0x3));
	CHECK(known.IsOurs(0x1));
	CHECK(!known.IsOurs(0x2));
	CHECK(known.Size() == 2);
	known.Clear();
	CHECK(!known.Has(0x1));
}

TEST("pickup rules: a word on a reference removed and heard again is swept once a round, never twice")
{
	PickupRules::Waiting waiting;
	CHECK(waiting.Add(Taken(0x1)));
	CHECK(waiting.Add(Taken(0x2)));
	waiting.Remove(0x1);
	CHECK(waiting.Add(Taken(0x1)));  // its old place in the round is passed over
	auto swept = waiting.Sweep(10);
	REQUIRE(swept.size() == 2);
	CHECK(swept[0].ref == 0x2);
	CHECK(swept[1].ref == 0x1);
	for (int round = 0; round < 3; ++round) {
		swept = waiting.Sweep(10);
		CHECK(swept.size() == 2);
		CHECK(std::ranges::count_if(swept, [](const Pickup& a_entry) { return a_entry.ref == 0x1; }) == 1);
	}
	// Many removals and new words leave no stale places behind once a round has passed.
	for (int i = 0; i < 100; ++i) {
		waiting.Remove(0x2);
		CHECK(waiting.Add(Taken(0x2)));
	}
	swept = waiting.Sweep(1000);
	CHECK(swept.size() == 2);
	CHECK(waiting.Sweep(1000).size() == 2);
}

TEST("pickup rules: watched entries keep their state; those whose cell is loaded are swept on their own, and leave that round when it unloads")
{
	using State = PickupRules::Waiting::State;
	PickupRules::Waiting waiting;
	CHECK(waiting.Add(Taken(0x1), State::kWaiting, false));
	CHECK(waiting.Add(Taken(0x2), State::kParked, true));
	CHECK(waiting.Add(Taken(0x3), State::kMade, true));
	CHECK(waiting.Size() == 3);
	CHECK(waiting.Loaded() == 2);
	CHECK(waiting.Count(State::kWaiting) == 1);
	CHECK(waiting.Count(State::kParked) == 1);
	CHECK(waiting.Count(State::kMade) == 1);
	CHECK(waiting.StateOf(0x2) == State::kParked);
	CHECK(!waiting.StateOf(0x9));

	auto loaded = waiting.SweepLoaded(10);
	REQUIRE(loaded.size() == 2);
	CHECK(loaded[0].ref == 0x2);
	CHECK(loaded[1].ref == 0x3);
	CHECK(waiting.Sweep(10).size() == 3);  // the slow round goes round all

	// 0x2's cell unloads (a newer look says so): out of the loaded round; it loads again: back, once.
	CHECK(waiting.Add(Taken(0x2), State::kParked, false));
	CHECK(waiting.Loaded() == 1);
	loaded = waiting.SweepLoaded(10);
	REQUIRE(loaded.size() == 1);
	CHECK(loaded[0].ref == 0x3);
	CHECK(waiting.Add(Taken(0x2), State::kMade, true));
	CHECK(waiting.Add(Taken(0x2), State::kMade, true));
	loaded = waiting.SweepLoaded(10);
	CHECK(loaded.size() == 2);
	CHECK(std::ranges::count_if(loaded, [](const Pickup& a_entry) { return a_entry.ref == 0x2; }) == 1);
	CHECK(waiting.StateOf(0x2) == State::kMade);

	waiting.Remove(0x3);
	CHECK(waiting.Loaded() == 1);
	CHECK(waiting.SweepLoaded(10).size() == 1);
	waiting.Clear();
	CHECK(waiting.Loaded() == 0);
	CHECK(waiting.SweepLoaded(10).empty());
}

TEST("pickup rules: a taken reference out of this world is watched (an enable undone), one read disabled is parked, never forgotten; ours is forgotten")
{
	using PickupRules::KeepAfter;
	using PickupRules::Verdict;
	using State = PickupRules::Waiting::State;
	constexpr std::uint8_t TAKEN = Pickup::kTaken;
	constexpr std::uint8_t HARVESTED = Pickup::kHarvested;
	// Made here: a taken one is watched as made (something may enable it again); a harvest is done (a plant grows back).
	CHECK(KeepAfter(Verdict::kApply, TAKEN, false, std::nullopt) == State::kMade);
	CHECK(KeepAfter(Verdict::kApply, TAKEN, false, State::kParked) == State::kMade);
	CHECK(!KeepAfter(Verdict::kApply, HARVESTED, false, std::nullopt));
	// Disabled here when heard (the enable parent case): parked, and stays so, until it reads enabled (then kApply).
	CHECK(KeepAfter(Verdict::kParked, TAKEN, false, std::nullopt) == State::kParked);
	CHECK(KeepAfter(Verdict::kParked, TAKEN, false, State::kParked) == State::kParked);
	CHECK(KeepAfter(Verdict::kParked, TAKEN, false, State::kWaiting) == State::kParked);
	// One this game took out reads disabled on the next look: still made (an enable later is counted as undone).
	CHECK(KeepAfter(Verdict::kParked, TAKEN, false, State::kMade) == State::kMade);
	// Our player took it too: ours, never taken out of our world again.
	CHECK(!KeepAfter(Verdict::kParked, TAKEN, true, std::nullopt));
	CHECK(!KeepAfter(Verdict::kParked, TAKEN, true, State::kMade));
	// Its cell unloaded: kept as it was; new: waiting.
	CHECK(KeepAfter(Verdict::kWait, TAKEN, false, std::nullopt) == State::kWaiting);
	CHECK(KeepAfter(Verdict::kWait, TAKEN, false, State::kMade) == State::kMade);
	CHECK(KeepAfter(Verdict::kWait, TAKEN, false, State::kParked) == State::kParked);
	CHECK(KeepAfter(Verdict::kWait, HARVESTED, false, std::nullopt) == State::kWaiting);
	// Gone, held or not ours to make: forgotten.
	CHECK(!KeepAfter(Verdict::kAlready, TAKEN, false, State::kMade));
	CHECK(!KeepAfter(Verdict::kHeld, TAKEN, false, State::kParked));
	CHECK(!KeepAfter(Verdict::kSkip, TAKEN, false, State::kWaiting));
}

TEST("pickup rules: the enable-parent case: a taken item enabled after the word came is taken out, not left for a second take")
{
	// The host pulls a chain; a mechanism's outcome enables a hidden item under an enable parent; the host takes it within
	// a second. The friend's game hears the take before the outcome's enable: the item reads disabled there.
	using PickupRules::Facts;
	using PickupRules::ItemKind;
	using PickupRules::Verdict;
	using State = PickupRules::Waiting::State;
	PickupRules::Waiting waiting;
	const auto           entry = Taken(0x0004F00D);
	const Facts hidden{ .found = true, .base = SWEETROLL, .item = ItemKind::kPotion, .inCell = true, .attached = true, .disabled = true };
	auto        judged = PickupRules::Receive(entry, hidden, 240.0f);
	CHECK(judged.verdict == Verdict::kParked);
	auto keep = PickupRules::KeepAfter(judged.verdict, entry.kind, false, waiting.StateOf(entry.ref));
	REQUIRE(keep);
	CHECK(waiting.Add(entry, *keep, hidden.attached));
	// Swept while still hidden: still parked.
	REQUIRE(waiting.SweepLoaded(8).size() == 1);
	CHECK(PickupRules::Receive(entry, hidden, 240.0f).verdict == Verdict::kParked);
	// The outcome's enable arrives: the next loaded sweep reads it enabled and takes it out.
	auto shown = hidden;
	shown.disabled = false;
	const auto swept = waiting.SweepLoaded(8);
	REQUIRE(swept.size() == 1);
	judged = PickupRules::Receive(swept[0], shown, 240.0f);
	CHECK(judged.verdict == Verdict::kApply);
	keep = PickupRules::KeepAfter(judged.verdict, entry.kind, false, waiting.StateOf(entry.ref));
	CHECK(keep == State::kMade);
	CHECK(waiting.Add(entry, *keep, true));
	// Its enable parent turns it on again later: taken out again.
	CHECK(PickupRules::Receive(entry, shown, 240.0f).verdict == Verdict::kApply);
	CHECK(waiting.StateOf(entry.ref) == State::kMade);
}

TEST("pickup rules: a scan reports only a plant seen growing before: never one from the save, nor our own from before a load")
{
	PickupRules::Plants plants;
	plants.Saw(0xB1, false);  // growing as seen
	plants.Saw(0xB2, true);   // harvested already when first seen (the save's, or ours before the last load)
	CHECK(plants.SeenGrowing(0xB1));
	CHECK(!plants.SeenGrowing(0xB2));
	CHECK(!plants.SeenGrowing(0xB3));  // never seen: never reported
	plants.Reported(0xB1);             // reported (or harvested by the session's word): not again
	CHECK(!plants.SeenGrowing(0xB1));
	plants.Saw(0xB1, true);  // the census after the report: still done
	CHECK(!plants.SeenGrowing(0xB1));
	plants.Saw(0xB2, false);  // grown back here: a harvest after this one is news
	CHECK(plants.SeenGrowing(0xB2));
	plants.Saw(0, false);
	CHECK(plants.Size() == 2);
	plants.Clear();  // a load: the save's world, seen again
	CHECK(!plants.SeenGrowing(0xB2));

	for (std::uint32_t i = 1; i <= PickupRules::Plants::MAX; ++i) {
		plants.Saw(0x100000 + i, false);
	}
	CHECK(plants.Size() == PickupRules::Plants::MAX);
	CHECK(plants.Forgot() == 0);
	plants.Saw(0x1, false);  // past MAX: all forgotten (the safe side), counted
	CHECK(plants.Forgot() == 1);
	CHECK(plants.Size() == 1);
	CHECK(!plants.SeenGrowing(0x100001));
}

TEST("pickup rules: a mod's harvest read by the census before the delayed scan is still reported, once")
{
	using PlantState = PickupRules::Plants::State;
	PickupRules::Plants plants;
	// What Pickups::Scan does with a plant that reads harvested now: report it when seen growing, and mark it reported.
	const auto scan = [&](std::uint32_t a_ref) {
		if (!plants.SeenGrowing(a_ref)) {
			return false;
		}
		plants.Reported(a_ref);
		return true;
	};

	plants.Saw(0xC1, false);  // the census: growing
	CHECK(plants.StateOf(0xC1) == PlantState::kGrowing);
	plants.Saw(0xC1, true);  // a mod harvests it by script; the census 1 s later reads it harvested
	CHECK(plants.StateOf(0xC1) == PlantState::kUnreported);
	plants.Saw(0xC1, true);  // the census again (or its cell attaching) before the 2 s wait is over: not erased
	CHECK(plants.StateOf(0xC1) == PlantState::kUnreported);
	CHECK(scan(0xC1));   // the scan after the wait reports it
	CHECK(!scan(0xC1));  // and never a second time
	plants.Saw(0xC1, true);
	CHECK(!scan(0xC1));
	CHECK(plants.StateOf(0xC1) == PlantState::kDone);

	plants.Saw(0xC1, false);  // it grew back: a later harvest is news again
	CHECK(plants.StateOf(0xC1) == PlantState::kGrowing);
	plants.Saw(0xC1, true);
	CHECK(scan(0xC1));
	CHECK(!scan(0xC1));

	// The session's harvest made here before any census saw the plant: done, never reported by a scan.
	plants.Reported(0xC2);
	CHECK(plants.StateOf(0xC2) == PlantState::kDone);
	plants.Saw(0xC2, true);
	CHECK(!scan(0xC2));
	// Our own report right after the census saw it growing: done, the census after it changes nothing.
	plants.Saw(0xC3, false);
	plants.Reported(0xC3);
	plants.Saw(0xC3, true);
	CHECK(!scan(0xC3));
	CHECK(!plants.StateOf(0xC4).has_value());
}

// ---- which thing our player took ----------------------------------------------------------------------------------

using GainHeard = PickupRules::Gains::Heard;

TEST("pickup rules: a pick-up whose event names no reference is told from its call, once it is out of the world")
{
	PickupRules::Gains gains;
	gains.Begin(0x1A2B3, SWEETROLL, true);
	CHECK(gains.Gained(SWEETROLL, 0) == GainHeard::kInCall);  // 1.7.104: the event of a loose item's pick-up names nothing
	CHECK(gains.End(true) == 0x1A2B3u);
	CHECK(!gains.End(true));  // and that is all
	CHECK(gains.Gained(SWEETROLL, 0) == GainHeard::kUnnamed);
}

TEST("pickup rules: a pick-up whose event does name its reference is one take, not two")
{
	PickupRules::Gains gains;
	gains.Begin(0x1A2B3, SWEETROLL, true);
	CHECK(gains.Gained(SWEETROLL, 0x1A2B3) == GainHeard::kInCall);
	CHECK(gains.End(true) == 0x1A2B3u);
}

TEST("pickup rules: a pick-up the engine refused leaves the thing there: nothing told")
{
	PickupRules::Gains gains;
	gains.Begin(0x1A2B3, SWEETROLL, true);
	CHECK(!gains.End(false));
	CHECK(gains.Gained(SWEETROLL, 0) == GainHeard::kUnnamed);
}

TEST("pickup rules: a trader's own item, out of their chest by the same call, is no take from the world")
{
	PickupRules::Gains gains;
	gains.Begin(0x1A2B3, SWEETROLL, false);
	CHECK(gains.Gained(SWEETROLL, 0x1A2B3) == GainHeard::kInCall);
	CHECK(!gains.End(true));
}

TEST("pickup rules: with no pick-up under way a script's reference is a take by its name, its plain item is none")
{
	PickupRules::Gains gains;
	CHECK(gains.Gained(SWEETROLL, 0x1A2B3) == GainHeard::kNamed);
	CHECK(gains.Gained(SWEETROLL, 0) == GainHeard::kUnnamed);
}

TEST("pickup rules: what a script gives while a pick-up is under way is not that pick-up; one inside another keeps its own")
{
	PickupRules::Gains gains;
	gains.Begin(0x1A2B3, SWEETROLL, true);
	CHECK(gains.Gained(DAGGER, 0) == GainHeard::kUnnamed);
	CHECK(gains.Gained(DAGGER, 0x1A2B4) == GainHeard::kNamed);
	gains.Begin(0x1A2B4, DAGGER, true);
	CHECK(gains.Gained(DAGGER, 0) == GainHeard::kInCall);
	CHECK(gains.End(true) == 0x1A2B4u);
	CHECK(gains.Gained(SWEETROLL, 0) == GainHeard::kInCall);
	CHECK(gains.End(true) == 0x1A2B3u);
}

// ---- two players, one thing ---------------------------------------------------------------------------------------

TEST("server and game: two take one thing at once; the session keeps and tells the first alone, and nothing is taken from either")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(ada);
	REQUIRE(bo);
	REQUIRE(cy);
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1, 2, 3 }) {
		(void)f.fake->Take(peer);
	}
	f.fake->Deliver(1, Batch({ Taken(0x1A2B3) }));
	f.fake->Deliver(2, Batch({ Taken(0x1A2B3) }));
	REQUIRE(f.fake->Settle());
	const auto told = [&](PeerId a_peer) {
		std::vector<Pickup> out;
		for (const auto& batch : Heard(f.fake->Take(a_peer))) {
			out.insert(out.end(), batch.entries.begin(), batch.entries.end());
		}
		return out;
	};
	CHECK(told(1).empty());  // first at it
	CHECK(told(3).size() == 1u);  // a third hears of it once
	const auto bos = told(2);
	REQUIRE(bos.size() == 1u);
	// In Bo's game the reference left the world as Bo took it: deleted, or in no cell.
	using PickupRules::Facts;
	using PickupRules::ItemKind;
	using PickupRules::Verdict;
	const Facts deleted{ .found = true, .base = SWEETROLL, .item = ItemKind::kPotion, .inCell = true, .deleted = true };
	const Facts held{ .found = true, .base = SWEETROLL, .item = ItemKind::kPotion };
	const auto  onDeleted = PickupRules::Receive(bos.front(), deleted, 240.0f).verdict;
	const auto  onHeld = PickupRules::Receive(bos.front(), held, 240.0f).verdict;
	CHECK(onDeleted == Verdict::kAlready);
	CHECK(onHeld == Verdict::kHeld);
	CHECK(!PickupRules::KeepAfter(onDeleted, Pickup::kTaken, true, std::nullopt));  // nor watched for later
	CHECK(!PickupRules::KeepAfter(onHeld, Pickup::kTaken, true, std::nullopt));
}

// ---- a lost connection ----

TEST("pickups: what was told into a dying line, or taken while we were out, is told after the return, each once")
{
	const auto          T0 = Clock::now();
	PickupRules::Outbox outbox;
	(void)outbox.Book(77);
	CHECK(outbox.Add(Taken(1)));
	CHECK(outbox.Due(T0).value().size() == 1);  // long before the loss: the server has it
	const auto lost = T0 + PickupRules::Outbox::TELL_AGAIN + 5s;
	CHECK(outbox.Add(Taken(2)));
	CHECK(outbox.Due(lost - 8s).value().size() == 1);  // the server had dropped us by then
	CHECK(outbox.Add(Harvest(3)));
	outbox.LinkLost(lost);
	CHECK(outbox.Add(Taken(4)));   // while we are out
	CHECK(!outbox.Add(Taken(2)));  // to be told already
	outbox.Back();
	(void)outbox.Book(77);
	const auto told = outbox.Due(lost + 6s);
	REQUIRE(told);
	std::vector<std::uint32_t> refs;
	for (const auto& entry : *told) {
		refs.push_back(entry.ref);
	}
	CHECK((refs == std::vector<std::uint32_t>{ 2, 3, 4 }));
	CHECK(outbox.Size() == 0);
	outbox.LinkLost(lost + 7s);  // lost again at once: said once more, the server keeps one
	CHECK(outbox.Size() == 3);
	outbox.Clear();
	outbox.LinkLost(lost + 8s);
	CHECK(outbox.Size() == 0);  // another world: nothing of the one before
}

TEST("server: a pick told after a rejoin takes the item out of a friend's world; one the friend took too stays both players'")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 0xB0)));
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, Batch({ Taken(0x00012345) }));  // Ada took this one as well, while she was out
	REQUIRE(f.Join(3, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	(void)f.fake->Take(3);
	f.fake->Deliver(3, Batch({ Taken(0x00012345), Taken(0x00012346) }));
	f.fake->Deliver(3, Batch({ Taken(0x00012346) }));  // said twice
	REQUIRE(f.fake->Settle());
	const auto heard = Heard(f.fake->Take(2));
	REQUIRE(heard.size() == 1);
	REQUIRE(heard[0].entries.size() == 1);
	CHECK(heard[0].entries[0].ref == 0x00012346);
	CHECK(Heard(f.fake->Take(3)).empty());
}

TEST("pickups, the game side: the sinks and the queue go on over a lost connection, and a first join starts empty")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Pickups.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		const auto to = from == std::string::npos ? from : code.find("\n\t}\n", from);
		return to == std::string::npos ? std::string{} : code.substr(from, to - from);
	};
	CHECK(body("	void LinkLost()").contains("outbox.LinkLost("));
	CHECK(!body("	void LinkLost()").contains("active = false"));
	CHECK(body("	void Idle()").contains("TendOurs("));
	CHECK(body("	void Welcomed(").contains("if (!a_back)"));
	CHECK(body("	void AfterLoad()").contains("outbox.Clear()"));
}

TEST("pickups: after a return nothing is told before the book's id; with the same one all is, with another only what was taken since")
{
	const auto                 T0 = Clock::now();
	std::vector<std::uint32_t> refs;
	const auto                 due = [&](PickupRules::Outbox& a_outbox, Clock::time_point a_now) {
		refs.clear();
		if (const auto batch = a_outbox.Due(a_now)) {
			for (const auto& entry : *batch) {
				refs.push_back(entry.ref);
			}
		}
		return refs;
	};
	using Refs = std::vector<std::uint32_t>;
	const auto out = [&] {
		PickupRules::Outbox outbox;
		outbox.Start();
		CHECK(outbox.Book(77) == 0);  // a first join: nothing waits for it
		CHECK(outbox.Add(Taken(1)));
		CHECK((due(outbox, T0) == Refs{ 1 }));
		outbox.LinkLost(T0 + 5s);
		CHECK(outbox.Add(Taken(2)));  // while out
		outbox.Back();
		CHECK(outbox.Add(Taken(3)));  // in again
		CHECK(due(outbox, T0 + 20s).empty());
		return outbox;
	};
	{
		auto same = out();
		CHECK(same.Book(77) == 0);
		CHECK((due(same, T0 + 21s) == Refs{ 1, 2, 3 }));
	}
	{
		auto other = out();  // the host started a new game together meanwhile
		CHECK(other.Book(78) == 2);
		CHECK((due(other, T0 + 21s) == Refs{ 3 }));
		other.LinkLost(T0 + 22s);  // lost once more: what is of the new game is told again, no more
		other.Back();
		CHECK(other.Book(78) == 0);
		CHECK((due(other, T0 + 30s) == Refs{ 3 }));
	}
	{
		auto twice = out();
		twice.LinkLost(T0 + 21s);  // lost again before the id came
		twice.LinkLost(T0 + 22s);  // ... and a try that failed
		twice.Back();
		CHECK(due(twice, T0 + 23s).empty());
		CHECK(twice.Book(77) == 0);
		CHECK((due(twice, T0 + 24s) == Refs{ 1, 2, 3 }));
	}
	{
		auto loaded = out();
		loaded.Clear();  // a load before the id came: what is taken after it is of this world
		CHECK(loaded.Add(Taken(4)));
		CHECK(due(loaded, T0 + 21s).empty());
		CHECK(loaded.Book(78) == 0);
		CHECK((due(loaded, T0 + 22s) == Refs{ 4 }));
	}
	{
		PickupRules::Outbox in;  // a new game together while we are in: the old game's picks are not told to the new one at a loss
		in.Start();
		(void)in.Book(77);
		CHECK(in.Add(Taken(5)));
		CHECK((due(in, T0) == Refs{ 5 }));
		(void)in.Book(78);
		in.LinkLost(T0 + 5s);
		CHECK(in.Size() == 0);
	}
}

TEST("pickups, the game side: the outbox hears of the return and of the book's id")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	const auto at = code.find("case Protocol::MessageType::kDropBook:");
	REQUIRE(at != std::string::npos);
	CHECK(code.substr(at, code.find("break;", at) - at).contains("Pickups::Book(msg->id)"));
	const auto game = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Pickups.cpp"));
	CHECK(game.contains("outbox.Back()"));
	CHECK(game.contains("outbox.Book(a_id)"));
	CHECK(game.contains("outbox.Start()"));
}
