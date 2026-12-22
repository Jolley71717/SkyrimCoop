#include "Test.h"

#include "DropStore.h"
#include "FormTranslate.h"
#include "ServerFixture.h"
#include "game/DropRules.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Items given by dropping them (docs/DESIGN.md, "Dropped items"): the messages (common/Protocol.h), their form IDs on the
// wire (common/FormTranslate.h), the server's book (common/DropStore.h) and its handling (common/Server.cpp), and each
// game's rules (src/game/DropRules.h). What reads and changes the game itself (src/game/DropSync.cpp) is tested in a game
// only: tools/rig/steps/drops.sh.

using Protocol::ClaimDrop;
using Protocol::DropClaim;
using Protocol::DropGone;
using Protocol::DropList;
using Protocol::DroppedItem;
using Protocol::DropRecord;
using namespace DropRules;

namespace
{
	using MT = Protocol::MessageType;
	using namespace std::chrono_literals;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	// An iron dagger at rest in an interior cell, as its dropper's game reports it.
	DroppedItem Item(std::uint64_t a_nonce, std::uint32_t a_base = 0x1397E, std::uint32_t a_count = 1)
	{
		DroppedItem item;
		item.nonce = a_nonce;
		item.base = a_base;
		item.count = a_count;
		item.cell = 0x0001A332;
		item.x = 120.0f;
		item.y = -40.5f;
		item.z = 8.0f;
		item.angle = 1.25f;
		return item;
	}

	// A tempered, enchanted, poisoned, renamed one, outdoors.
	DroppedItem Fancy(std::uint64_t a_nonce)
	{
		auto item = Item(a_nonce, 0x0001359D);
		item.health = 1.6f;
		item.enchantment = 0x0004605A;
		item.enchantmentMax = 800;
		item.charge = 412.5f;
		item.poison = 0x0003A5A4;
		item.poisonCount = 3;
		item.name = "Old Friend";
		item.cell = 0;
		item.worldspace = 0x3C;
		item.x = 20000.0f;
		item.y = -60000.0f;
		item.z = -3000.0f;
		return item;
	}

	DroppedItem Numbered(DroppedItem a_item, std::uint32_t a_id, std::uint32_t a_owner)
	{
		a_item.dropId = a_id;
		a_item.ownerId = a_owner;
		return a_item;
	}

	std::vector<DroppedItem> PlacedIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<DroppedItem> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kDropPlaced) {
				if (const auto drop = Protocol::DecodeDroppedItem(packet)) {
					out.push_back(*drop);
				}
			}
		}
		return out;
	}

	std::vector<DropGone> GoneIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<DropGone> out;
		for (const auto& packet : a_packets) {
			if (const auto gone = Protocol::DecodeDropGone(packet)) {
				out.push_back(*gone);
			}
		}
		return out;
	}

	std::vector<DropList> ListsIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<DropList> out;
		for (const auto& packet : a_packets) {
			if (const auto list = Protocol::DecodeDropList(packet)) {
				out.push_back(*list);
			}
		}
		return out;
	}

	std::vector<std::uint8_t> Claim(std::uint32_t a_id, DropClaim a_op) { return Protocol::Encode(ClaimDrop{ a_id, a_op }); }

	const Clock::time_point T0 = Clock::time_point{} + 1h;
}

// ---- the messages -------------------------------------------------------------------------------------------------

TEST("drops: a dropped item goes there and back as it was, as a report and as placed; its extras and its place with it")
{
	CHECK(Protocol::VERSION >= 11);
	for (const auto type : { MT::kReportDrop, MT::kDropPlaced }) {
		for (const auto& item : { Numbered(Item(7, 0x1397E, 25), 3, 2), Numbered(Fancy(0xFFFFFFFFFFFFFFFFull), 9, 1) }) {
			const auto packet = Protocol::Encode(item, type);
			CHECK(Protocol::PeekType(packet) == type);
			const auto back = Protocol::DecodeDroppedItem(packet);
			REQUIRE(back);
			CHECK(*back == item);
		}
	}
	auto soul = Item(5, 0x0002E4E2);
	soul.soul = Protocol::MAX_SOUL;
	CHECK(Protocol::DecodeDroppedItem(Protocol::Encode(soul, MT::kReportDrop)) == soul);
	// The server's own field never goes on the wire.
	auto taken = Numbered(Item(5), 1, 1);
	taken.takerId = 4;
	CHECK(Protocol::DecodeDroppedItem(Protocol::Encode(taken, MT::kDropPlaced))->takerId == 0);
	// Not a drop's type.
	CHECK(!Protocol::DecodeDroppedItem(Protocol::Encode(ClaimDrop{ 1, DropClaim::kTake })));
}

TEST("drops: an item no game could place is none: no nonce, no count or too many, a soul past the grand, a bad amount, out of the world")
{
	const auto refused = [](auto a_change) {
		auto item = Item(1);
		a_change(item);
		return !Protocol::DecodeDroppedItem(Protocol::Encode(item, MT::kReportDrop));
	};
	CHECK(refused([](DroppedItem& a_i) { a_i.nonce = 0; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.count = 0; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.soul = Protocol::MAX_SOUL + 1; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.health = -2.0f; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.charge = std::numeric_limits<float>::quiet_NaN(); }));
	CHECK(refused([](DroppedItem& a_i) { a_i.x = 1.0e9f; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.angle = std::numeric_limits<float>::infinity(); }));
	CHECK(refused([](DroppedItem& a_i) { a_i.angle = 500.0f; }));
	// A count past the most is written as the most; a base of 0 is read (a game that lacks the item).
	auto many = Item(1);
	many.count = Protocol::MAX_DROP_COUNT + 10;
	CHECK(Protocol::DecodeDroppedItem(Protocol::Encode(many, MT::kReportDrop))->count == Protocol::MAX_DROP_COUNT);
	CHECK(!refused([](DroppedItem& a_i) { a_i.base = 0; }));
	// Cut short, or a byte too many.
	auto packet = Protocol::Encode(Item(1), MT::kReportDrop);
	packet.pop_back();
	CHECK(!Protocol::DecodeDroppedItem(packet));
	packet = Protocol::Encode(Item(1), MT::kReportDrop);
	packet.push_back(0);
	CHECK(!Protocol::DecodeDroppedItem(packet));
}

TEST("drops: claims, gone and records go there and back; a claim of no drop or no known kind, and gone of no drop, are none")
{
	for (const auto op : { DropClaim::kTake, DropClaim::kGiveBack, DropClaim::kPlaced, DropClaim::kKept }) {
		CHECK((Protocol::DecodeClaimDrop(Protocol::Encode(ClaimDrop{ 77, op })) == ClaimDrop{ 77, op }));
	}
	CHECK(!Protocol::DecodeClaimDrop(Protocol::Encode(ClaimDrop{ 0, DropClaim::kTake })));
	auto bad = Protocol::Encode(ClaimDrop{ 3, DropClaim::kTake });
	bad[5] = 4;  // type, drop, then the kind
	CHECK(!Protocol::DecodeClaimDrop(bad));

	CHECK((Protocol::DecodeDropGone(Protocol::Encode(DropGone{ 5, 2 })) == DropGone{ 5, 2 }));
	CHECK((Protocol::DecodeDropGone(Protocol::Encode(DropGone{ 5, 0 })) == DropGone{ 5, 0 }));
	CHECK(!Protocol::DecodeDropGone(Protocol::Encode(DropGone{ 0, 2 })));
	// Protocol 44: a take's number of its world, and the grant's echo of it.
	CHECK((Protocol::DecodeClaimDrop(Protocol::Encode(ClaimDrop{ 77, DropClaim::kTake, 9 })) == ClaimDrop{ 77, DropClaim::kTake, 9 }));
	CHECK((Protocol::DecodeDropGone(Protocol::Encode(DropGone{ 5, 2, 9 })) == DropGone{ 5, 2, 9 }));
	auto longer = Protocol::Encode(DropGone{ 5, 2, 9 });
	longer.push_back(0);
	CHECK(!Protocol::DecodeDropGone(longer));

	const DropRecord record{ .sessionId = 0x1122334455667788ull, .made = { 1, 0xFFFFFFFFFFFFFFFFull }, .taken = { 4, 9, 12 } };
	CHECK(Protocol::DecodeDropRecord(Protocol::Encode(record)) == record);
	CHECK(Protocol::DecodeDropRecord(Protocol::Encode(DropRecord{})) == DropRecord{});
	// Past the most, the newest are kept.
	DropRecord big;
	for (std::uint32_t i = 1; i <= Protocol::MAX_DROP_RECORD + 5; ++i) {
		big.made.push_back(i);
		big.taken.push_back(i);
	}
	const auto back = Protocol::DecodeDropRecord(Protocol::Encode(big));
	REQUIRE(back);
	REQUIRE(back->made.size() == Protocol::MAX_DROP_RECORD);
	CHECK(back->made.front() == 6);
	CHECK(back->taken.back() == Protocol::MAX_DROP_RECORD + 5);
}

TEST("drops: a list goes in packets of MAX_DROPS_PER_PACKET, the last marked; none is one empty last packet; a drop with no number is none")
{
	CHECK(ListsIn(Protocol::DropLists({})).size() == 1);
	CHECK((ListsIn(Protocol::DropLists({})).front() == DropList{ true, {} }));
	std::vector<DroppedItem> drops;
	for (std::uint32_t i = 1; i <= Protocol::MAX_DROPS_PER_PACKET + 1; ++i) {
		drops.push_back(Numbered(Item(i), i, 1));
	}
	auto lists = ListsIn(Protocol::DropLists(drops));
	REQUIRE(lists.size() == 2);
	CHECK(!lists[0].last);
	CHECK(lists[0].drops.size() == Protocol::MAX_DROPS_PER_PACKET);
	CHECK(lists[1].last);
	REQUIRE(lists[1].drops.size() == 1);
	CHECK(lists[1].drops[0] == drops.back());
	drops.pop_back();
	lists = ListsIn(Protocol::DropLists(drops));
	REQUIRE(lists.size() == 1);
	CHECK(lists[0].last);
	CHECK(!Protocol::DecodeDropList(Protocol::Encode(DropList{ true, { Item(1) } })));  // no drop ID
}

TEST("drops: the item, its enchantment, its poison and its place are named by their plugin on the wire; one a game lacks is base 0, a place it lacks is nowhere")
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
	// The drop a packet is once through an edge (as it was when nothing changed).
	const auto through = [](const FormIds::Mapper& a_edge, Way a_way, const std::vector<std::uint8_t>& a_packet) -> std::optional<DroppedItem> {
		const auto out = FormTranslate::Translate(a_edge, a_way, a_packet);
		switch (out.kind) {
		case Result::Kind::kSame:
			return Protocol::DecodeDroppedItem(a_packet);
		case Result::Kind::kChanged:
			return Protocol::DecodeDroppedItem(out.packet);
		case Result::Kind::kDrop:
			break;
		}
		return std::nullopt;
	};

	CHECK(FormTranslate::CarriesForms(MT::kReportDrop));
	CHECK(FormTranslate::CarriesForms(MT::kDropPlaced));
	CHECK(FormTranslate::CarriesForms(MT::kDropList));
	CHECK(!FormTranslate::CarriesForms(MT::kClaimDrop));
	CHECK(!FormTranslate::CarriesForms(MT::kDropGone));
	CHECK(!FormTranslate::CarriesForms(MT::kDropRecord));

	// The guest drops a sword of B.esp (its 01), enchanted by A.esp's enchantment (its 03), in a cell of B.esp.
	auto sword = Item(11, 0x01000800);
	sword.enchantment = 0x03000801;
	sword.poison = 0x0003A5A4;
	sword.cell = 0x01000D62;
	const auto out = through(guestEdge, Way::kToSession, Protocol::Encode(sword, MT::kReportDrop));
	REQUIRE(out);
	CHECK(out->base == 0x03000800);         // B.esp is the session's 03
	CHECK(out->enchantment == 0x02000801);  // A.esp its 02
	CHECK(out->poison == 0x0003A5A4);
	CHECK(out->cell == 0x03000D62);
	CHECK(out->nonce == 11);
	const auto atHost = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*out, 4, 2), MT::kDropPlaced));
	REQUIRE(atHost);
	CHECK(atHost->base == 0x03000800);
	CHECK(atHost->enchantment == 0x02000801);
	CHECK(atHost->cell == 0x03000D62);
	CHECK(atHost->dropId == 4);

	// Whom it was stolen from is named by its plugin too: someone of B.esp.
	auto stolen = Item(16, 0x01000800);
	stolen.poison = 0x01000900;
	const auto stolenOut = through(guestEdge, Way::kToSession, Protocol::Encode(stolen, MT::kReportDrop));
	REQUIRE(stolenOut);
	const auto stolenAtHost = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*stolenOut, 7, 2), MT::kDropPlaced));
	REQUIRE(stolenAtHost);
	CHECK(Protocol::StolenFrom(*stolenAtHost) == 0x03000900);
	stolen.poison = 0x04000900;  // someone of Extra.esp, which the host lacks: no copy there
	const auto lacked = through(guestEdge, Way::kToSession, Protocol::Encode(stolen, MT::kReportDrop));
	REQUIRE(lacked);
	const auto lackedAtHost = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*lacked, 8, 2), MT::kDropPlaced));
	REQUIRE(lackedAtHost);
	CHECK(lackedAtHost->base == 0);

	// An item of Extra.esp, or one enchanted by it: the host lacks it, so its base is 0 there (no copy), the drop still
	// known (it hears who takes it).
	const auto extra = through(guestEdge, Way::kToSession, Protocol::Encode(Item(12, 0x04000800), MT::kReportDrop));
	REQUIRE(extra);
	CHECK(extra->base == 0x04000800);
	auto heard = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*extra, 5, 2), MT::kDropPlaced));
	REQUIRE(heard);
	CHECK(heard->base == 0);
	CHECK(heard->dropId == 5);
	auto charmed = Item(13, 0x01000800);
	charmed.enchantment = 0x04000801;
	const auto charmedOut = through(guestEdge, Way::kToSession, Protocol::Encode(charmed, MT::kReportDrop));
	REQUIRE(charmedOut);
	CHECK(charmedOut->base == 0x03000800);
	heard = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*charmedOut, 6, 2), MT::kDropPlaced));
	REQUIRE(heard);
	CHECK(heard->base == 0);

	// A runtime base, enchantment or poison has no ID anywhere: base 0 on its way out (the server refuses it).
	for (const auto& runtime : { Item(14, 0xFF000123), [] {
			 auto i = Item(15);
			 i.poison = 0xFF000124;
			 return i;
		 }() }) {
		const auto told = through(guestEdge, Way::kToSession, Protocol::Encode(runtime, MT::kReportDrop));
		REQUIRE(told);
		CHECK(told->base == 0);
	}

	// A cell the host lacks: nowhere (placed by none).
	auto lost = *out;
	lost.cell = 0x04000D62;
	const auto nowhere = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(lost, 7, 2), MT::kDropPlaced));
	REQUIRE(nowhere);
	CHECK(nowhere->cell == 0);
	CHECK(nowhere->worldspace == 0);

	// A list keeps every drop, each mapped.
	const auto list = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(DropList{ true, { Numbered(lost, 7, 2), Numbered(*extra, 8, 2) } }));
	REQUIRE(list.kind == Result::Kind::kChanged);
	const auto listed = Protocol::DecodeDropList(list.packet);
	REQUIRE(listed);
	REQUIRE(listed->drops.size() == 2);
	CHECK(listed->drops[0].cell == 0);
	CHECK(listed->drops[0].base == 0x03000800);
	CHECK(listed->drops[1].base == 0);
	CHECK(listed->drops[1].dropId == 8);
	CHECK(listed->last);
}

// ---- the server's book --------------------------------------------------------------------------------------------

TEST("drop store: a drop is an offer to its dropper until they confirm it; then it lies there, and the first to take it has it")
{
	DropStore store;
	const auto added = store.Add(1, Item(50));
	REQUIRE(added.outcome == DropStore::Outcome::kAdded);
	REQUIRE(added.drop);
	const auto id = added.drop->dropId;
	CHECK(id == 1);
	CHECK(added.drop->ownerId == 1);
	CHECK(store.OfferCount() == 1);
	CHECK(store.Lying().empty());
	CHECK(!store.Take(2, id));          // an offer is never taken
	CHECK(!store.Confirm(2, id));       // nor confirmed by another
	const auto lying = store.Confirm(1, id);
	REQUIRE(lying);
	CHECK(lying->dropId == id);
	CHECK(store.Lying().size() == 1);
	CHECK((store.Take(2, id) == DropGone{ id, 2 }));
	CHECK(!store.Take(1, id));          // too late
	CHECK(store.TakerOf(id) == 2);
	CHECK(store.Lying().empty());
	CHECK(!store.GiveBack(1, id));      // not theirs to give back
	const auto again = store.GiveBack(2, id);
	REQUIRE(again);
	CHECK(again->takerId == 0);
	CHECK(store.Find(id));
	CHECK((store.Take(1, id) == DropGone{ id, 1 }));
}

TEST("drop store: the same report again is the one kept; a drop picked up again is no offer; none with no nonce, base, owner or place")
{
	DropStore store;
	const auto first = store.Add(1, Item(5));
	const auto repeat = store.Add(1, Item(5));
	CHECK(repeat.outcome == DropStore::Outcome::kRepeat);
	REQUIRE(repeat.drop);
	CHECK(repeat.drop->dropId == first.drop->dropId);
	CHECK(!repeat.lying);
	CHECK(store.Add(2, Item(5)).outcome == DropStore::Outcome::kAdded);  // another player's own number
	CHECK(store.Keep(1, first.drop->dropId));
	CHECK(!store.Keep(1, first.drop->dropId));
	CHECK(store.OfferCount() == 1);
	auto nowhere = Item(6);
	nowhere.cell = 0;
	CHECK(store.Add(1, nowhere).outcome == DropStore::Outcome::kInvalid);
	CHECK(store.Add(1, Item(0)).outcome == DropStore::Outcome::kInvalid);
	CHECK(store.Add(1, Item(7, 0)).outcome == DropStore::Outcome::kInvalid);
	CHECK(store.Add(0, Item(7)).outcome == DropStore::Outcome::kInvalid);
	// Lying already, or taken: a repeat, with nothing to answer for a taken one.
	const auto second = store.Add(1, Item(8));
	(void)store.Confirm(1, second.drop->dropId);
	CHECK(store.Add(1, Item(8)).lying);
	(void)store.Take(2, second.drop->dropId);
	const auto gone = store.Add(1, Item(8));
	CHECK(gone.outcome == DropStore::Outcome::kRepeat);
	CHECK(!gone.drop);
}

TEST("drop store: a session holds at most Limits::lying, a player Limits::perOwner; past those a drop is refused, never an old one dropped")
{
	DropStore store({ .lying = 4, .taken = 2, .perOwner = 3 });
	for (std::uint64_t i = 1; i <= 3; ++i) {
		CHECK(store.Add(1, Item(i)).outcome == DropStore::Outcome::kAdded);
	}
	CHECK(store.Add(1, Item(4)).outcome == DropStore::Outcome::kOwnerFull);
	CHECK(store.Add(2, Item(4)).outcome == DropStore::Outcome::kAdded);
	CHECK(store.Add(2, Item(5)).outcome == DropStore::Outcome::kFull);
	// Taken ones are remembered up to Limits::taken, the oldest going first.
	for (std::uint32_t id = 1; id <= 4; ++id) {
		(void)store.Confirm(id == 4 ? 2 : 1, id);
		CHECK(store.Take(3, id));
	}
	CHECK(store.TakenCount() == 2);
	CHECK(store.TakerOf(1) == 0);
	CHECK(store.TakerOf(4) == 3);
}


TEST("drop store: a player who leaves takes their offers and their drops lying with them; others' drops, and what they took, stay")
{
	DropStore  store;
	const auto offer = store.Add(1, Item(1)).drop->dropId;
	const auto mine = store.Add(1, Item(2)).drop->dropId;
	const auto theirs = store.Add(2, Item(3)).drop->dropId;
	const auto taken = store.Add(2, Item(4)).drop->dropId;
	(void)store.Confirm(1, mine);
	(void)store.Confirm(2, theirs);
	(void)store.Confirm(2, taken);
	(void)store.Take(1, taken);
	const auto gone = store.Left(1);
	REQUIRE(gone.size() == 1);
	CHECK((gone[0] == DropGone{ mine, 0 }));
	CHECK(store.OfferCount() == 0);
	CHECK(!store.Find(offer));
	CHECK(store.Find(theirs));
	CHECK(store.TakerOf(taken) == 1);
	CHECK(store.TakerOf(mine) == 1);  // back with them: their record says so when they come back
	CHECK(store.TakerOf(offer) == 1);
	// They come back with a world that never had it back (their game crashed first): it lies there again.
	const auto back = store.Reconcile(1, DropRecord{ .sessionId = 9, .made = { 2 }, .taken = { taken } }, 9);
	REQUIRE(back.returned.size() == 1);
	CHECK(back.returned[0].dropId == mine);
	CHECK(store.Find(mine));
	CHECK(store.TakerOf(taken) == 1);
	// ... and a save made while the server had not heard yet that their game took the offered one out of its world: so does that.
	const auto late = store.Reconcile(1, DropRecord{ .sessionId = 9, .made = { 1, 2 }, .taken = { taken } }, 9);
	REQUIRE(late.returned.size() == 1);
	CHECK(late.returned[0].dropId == offer);
}

TEST("drop store: a record makes the book agree with a world: what it holds is its player's, what the book had them hold but it lacks lies there again")
{
	constexpr std::uint64_t S = 77;
	DropStore               store;
	const auto              id = store.Add(1, Item(10)).drop->dropId;
	(void)store.Confirm(1, id);
	// The world after the drop: nothing changes.
	auto result = store.Reconcile(1, DropRecord{ S, { 10 }, {} }, S);
	CHECK(result.withdrawn.empty());
	CHECK(result.returned.empty());
	CHECK(store.Find(id));
	// A save from before the drop: the item is in that world again, so it lies nowhere.
	result = store.Reconcile(1, DropRecord{ S, {}, {} }, S);
	REQUIRE(result.withdrawn.size() == 1);
	CHECK((result.withdrawn[0] == DropGone{ id, 0 }));
	CHECK(!store.Find(id));
	// The later save again: it lies there again.
	result = store.Reconcile(1, DropRecord{ S, { 10 }, {} }, S);
	REQUIRE(result.returned.size() == 1);
	CHECK(store.Find(id));
	// Bo takes it, then loads a save from before taking it: it lies there again; from after, it is theirs.
	(void)store.Take(2, id);
	result = store.Reconcile(2, DropRecord{ S, {}, {} }, S);
	REQUIRE(result.returned.size() == 1);
	result = store.Reconcile(2, DropRecord{ S, {}, { id } }, S);
	REQUIRE(result.withdrawn.size() == 1);
	CHECK((result.withdrawn[0] == DropGone{ id, 2 }));
	CHECK(store.TakerOf(id) == 2);
	// Ada loads a save from before dropping it: both worlds have it (counted), and the book leaves it with Bo.
	result = store.Reconcile(1, DropRecord{ S, {}, {} }, S);
	CHECK(result.dupRisk == 1);
	CHECK(store.TakerOf(id) == 2);
	// A record of another session (or none) holds none of this one's transfers: Ada's own drop is in that world.
	const auto other = store.Add(1, Item(11)).drop->dropId;
	(void)store.Confirm(1, other);
	result = store.Reconcile(1, DropRecord{ S + 1, { 11 }, {} }, S);
	REQUIRE(result.withdrawn.size() == 1);
	CHECK(result.withdrawn[0].dropId == other);
}

TEST("drop store: a record settles a player's offers: one their world took out lies there now, one it still has goes, to them alone")
{
	constexpr std::uint64_t S = 5;
	DropStore               store;
	const auto              out = store.Add(1, Item(20)).drop->dropId;
	const auto              in = store.Add(1, Item(21)).drop->dropId;
	const auto              bo = store.Add(2, Item(22)).drop->dropId;
	const auto              result = store.Reconcile(1, DropRecord{ S, { 20 }, {} }, S);
	REQUIRE(result.confirmed.size() == 1);
	CHECK(result.confirmed[0].dropId == out);
	REQUIRE(result.unoffered.size() == 1);
	CHECK((result.unoffered[0] == DropGone{ in, 0 }));
	CHECK(store.Find(out));
	CHECK(!store.Find(in));
	CHECK(store.OfferCount() == 1);  // Bo's: not Ada's to settle
	CHECK(!store.Find(bo));
}

TEST("drop store: a new session empties the book, and its numbers go on from where they were")
{
	DropStore  store;
	const auto first = store.Add(1, Item(1)).drop->dropId;
	(void)store.Confirm(1, first);
	store.Clear();
	CHECK(store.Lying().empty());
	CHECK(store.TakerOf(first) == 0);
	CHECK(store.Add(1, Item(1)).drop->dropId == first + 1);
}

// ---- the server ---------------------------------------------------------------------------------------------------

TEST("server: a drop is offered to its dropper alone, lies there for all once confirmed, and two takes at once give it to one")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	f.fake->Deliver(1, Protocol::Encode(Item(31, 0x1397E, 3), MT::kReportDrop));
	const auto offer = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced)));
	REQUIRE(offer.size() == 1);
	const auto id = offer[0].dropId;
	CHECK(id != 0);
	CHECK(offer[0].ownerId == ada->playerId);
	CHECK(offer[0].nonce == 31);
	CHECK(offer[0].count == 3);
	REQUIRE(f.fake->Settle());
	CHECK(PlacedIn(f.fake->Take(2)).empty());

	f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		const auto placed = PlacedIn(f.fake->TakeThrough(peer, Type(MT::kDropPlaced)));
		REQUIRE(placed.size() == 1);
		CHECK(placed[0].dropId == id);
		CHECK(placed[0].x == offer[0].x);
	}

	f.fake->Deliver(2, Claim(id, DropClaim::kTake));
	f.fake->Deliver(1, Claim(id, DropClaim::kTake));
	REQUIRE(f.fake->Settle());
	const auto toAda = GoneIn(f.fake->Take(1));
	const auto toBo = GoneIn(f.fake->Take(2));
	REQUIRE(toBo.size() == 1);
	CHECK((toBo[0] == DropGone{ id, bo->playerId }));
	REQUIRE(toAda.size() == 2);  // everyone's, and the answer to Ada's own claim
	for (const auto& gone : toAda) {
		CHECK((gone == DropGone{ id, bo->playerId }));
	}

	// Bo's game could not finish it: it lies there again for anyone.
	f.fake->Deliver(2, Claim(id, DropClaim::kGiveBack));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		CHECK(PlacedIn(f.fake->TakeThrough(peer, Type(MT::kDropPlaced))).size() == 1);
	}

	// Ada leaves with it lying there: it goes with her (her game puts it back in her world).
	f.fake->Drop(1);
	const auto gone = GoneIn(f.fake->TakeThrough(2, Type(MT::kDropGone)));
	REQUIRE(gone.size() == 1);
	CHECK((gone[0] == DropGone{ id, 0 }));
	CHECK(f.LoggedSoon("went with them"));
}

TEST("server: a record is answered with what lies there; a world that has its drop again takes it back from everyone")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	CHECK(ada->sessionId == bo->sessionId);
	f.fake->Deliver(1, Protocol::Encode(Item(41), MT::kReportDrop));
	const auto id = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
	f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
	(void)f.fake->TakeThrough(1, Type(MT::kDropPlaced));
	(void)f.fake->TakeThrough(2, Type(MT::kDropPlaced));

	f.fake->Deliver(2, Protocol::Encode(DropRecord{ bo->sessionId, {}, {} }));
	const auto lists = ListsIn(f.fake->TakeThrough(2, Type(MT::kDropList)));
	REQUIRE(lists.size() == 1);
	CHECK(lists[0].last);
	REQUIRE(lists[0].drops.size() == 1);
	CHECK(lists[0].drops[0].dropId == id);

	// Ada loads a save from before the drop.
	f.fake->Deliver(1, Protocol::Encode(DropRecord{ ada->sessionId, {}, {} }));
	const auto packets = f.fake->TakeThrough(1, Type(MT::kDropList));
	CHECK((GoneIn(packets) == std::vector<DropGone>{ DropGone{ id, 0 } }));
	REQUIRE(ListsIn(packets).size() == 1);
	CHECK(ListsIn(packets)[0].drops.empty());
	CHECK((GoneIn(f.fake->TakeThrough(2, Type(MT::kDropGone))) == std::vector<DropGone>{ DropGone{ id, 0 } }));
}

TEST("server: a drop it can't take is answered with no number, its dropper's own still: one it can't name, and one past the budget")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	f.fake->Deliver(1, Protocol::Encode(Item(51, 0), MT::kReportDrop));
	const auto refused = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced)));
	REQUIRE(refused.size() == 1);
	CHECK(refused[0].dropId == 0);
	CHECK(refused[0].ownerId == ada->playerId);
	CHECK(refused[0].nonce == 51);
	CHECK(f.LoggedSoon("an item or a place the session can't name"));

	constexpr std::uint64_t BURST = 60;  // the budget holds 32 at once, and 4 more a second
	for (std::uint64_t i = 1; i <= BURST; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Item(100 + i), MT::kReportDrop));
	}
	REQUIRE(f.fake->Settle());
	const auto answers = PlacedIn(f.fake->Take(2));
	CHECK(answers.size() == BURST);
	const auto none = std::ranges::count_if(answers, [](const DroppedItem& a_d) { return a_d.dropId == 0; });
	CHECK(none > 0);
	CHECK(static_cast<std::uint64_t>(none) <= BURST - 32);
	CHECK(f.LoggedSoon("dropped faster than the server takes them"));
	CHECK(PlacedIn(f.fake->Take(1)).empty());  // offers and refusals are the dropper's alone
}

TEST("server: a new session starts with nothing lying there, its drops numbered on from the last")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	REQUIRE(ada);
	f.fake->Deliver(1, Protocol::Encode(Item(61), MT::kReportDrop));
	const auto first = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
	f.fake->Deliver(1, Claim(first, DropClaim::kPlaced));
	(void)f.fake->TakeThrough(1, Type(MT::kDropPlaced));
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));  // the first player in again: a new session
	REQUIRE(bo);
	f.fake->Deliver(2, Protocol::Encode(DropRecord{ bo->sessionId, {}, {} }));
	const auto lists = ListsIn(f.fake->TakeThrough(2, Type(MT::kDropList)));
	REQUIRE(lists.size() == 1);
	CHECK(lists[0].drops.empty());
	f.fake->Deliver(2, Protocol::Encode(Item(61), MT::kReportDrop));
	CHECK(PlacedIn(f.fake->TakeThrough(2, Type(MT::kDropPlaced))).at(0).dropId == first + 1);
}

// ---- each game's rules --------------------------------------------------------------------------------------------

TEST("drop judge: a dropped item made at run time is given; no reference, a plugin's own, not an item, keys and books, quest items and runtime forms are not")
{
	const ItemFacts sword{ .kind = ItemKind::kWeapon, .count = 1, .named = true, .created = true };
	CHECK(Judge(sword) == Givable::kYes);
	const auto with = [&](auto a_change) {
		auto facts = sword;
		a_change(facts);
		return Judge(facts);
	};
	CHECK(with([](ItemFacts& a_f) { a_f.named = false; }) == Givable::kNoReference);
	CHECK(with([](ItemFacts& a_f) { a_f.created = false; }) == Givable::kPlaced);
	// A script's DropObject on our player (a weapon rack, a mannequin, a mod placing our gear) is never given, whatever
	// the item: the script keeps that reference.
	CHECK(with([](ItemFacts& a_f) { a_f.scripted = true; }) == Givable::kScripted);
	CHECK(with([](ItemFacts& a_f) { a_f.scripted = true; a_f.created = false; }) == Givable::kScripted);
	CHECK(with([](ItemFacts& a_f) { a_f.scripted = true; a_f.kind = ItemKind::kArmor; }) == Givable::kScripted);
	CHECK(with([](ItemFacts& a_f) { a_f.kind = ItemKind::kOther; }) == Givable::kNotItem);
	CHECK(with([](ItemFacts& a_f) { a_f.kind = ItemKind::kKey; }) == Givable::kOwn);
	CHECK(with([](ItemFacts& a_f) { a_f.kind = ItemKind::kBook; }) == Givable::kOwn);
	CHECK(with([](ItemFacts& a_f) { a_f.quest = true; }) == Givable::kQuest);
	CHECK(with([](ItemFacts& a_f) { a_f.runtimeBase = true; }) == Givable::kRuntime);
	CHECK(with([](ItemFacts& a_f) { a_f.runtimeEnchantment = true; }) == Givable::kRuntime);
	CHECK(with([](ItemFacts& a_f) { a_f.runtimePoison = true; }) == Givable::kRuntime);
	// Stolen: given, unless whom from can't be said to the others.
	CHECK(with([](ItemFacts& a_f) { a_f.stolen = true; }) == Givable::kYes);
	CHECK(with([](ItemFacts& a_f) { a_f.poisoned = true; }) == Givable::kYes);
	CHECK(with([](ItemFacts& a_f) { a_f.stolen = true; a_f.ownerUntold = true; }) == Givable::kOwner);
	CHECK(with([](ItemFacts& a_f) { a_f.stolen = true; a_f.poisoned = true; }) == Givable::kOwner);
	CHECK(with([](ItemFacts& a_f) { a_f.count = 0; }) == Givable::kCount);
	CHECK(with([](ItemFacts& a_f) { a_f.count = Protocol::MAX_DROP_COUNT + 1; }) == Givable::kCount);
	// Every kind a player carries, judged by its type, a mod's as the game's.
	for (const auto kind : { ItemKind::kArmor, ItemKind::kAmmo, ItemKind::kPotion, ItemKind::kIngredient, ItemKind::kMisc, ItemKind::kSoulGem,
			 ItemKind::kScroll, ItemKind::kLight, ItemKind::kApparatus }) {
		CHECK(with([&](ItemFacts& a_f) { a_f.kind = kind; }) == Givable::kYes);
	}
	for (std::size_t i = 0; i < GIVABLE_COUNT; ++i) {
		CHECK(std::string{ GivableName(static_cast<Givable>(i)) } != "?");
	}
}

TEST("drop owner: a copy is its own game's player's, or whoever's it was stolen from, over the wire; from someone this game lacks it is nobody's to place")
{
	constexpr std::uint32_t INN = 0x35D44;
	DroppedItem             item;
	item.nonce = 1;
	item.base = 0x1397E;
	CHECK(Protocol::StolenFrom(item) == 0);
	CHECK(OwnerOf(item, FormIs::kNone) == Whose::kOurs);  // never none: that is the place's owner
	item.poison = 0x3A5A4;
	item.poisonCount = 2;
	CHECK(Protocol::StolenFrom(item) == 0);
	CHECK(OwnerOf(item, FormIs::kNone) == Whose::kOurs);
	item.poison = INN;  // as DropSync's Describe says it
	item.poisonCount = 0;
	const auto read = Protocol::DecodeDroppedItem(Protocol::Encode(item, MT::kReportDrop));
	REQUIRE(read.has_value());
	CHECK(Protocol::StolenFrom(*read) == INN);
	CHECK(OwnerOf(*read, FormIs::kSomeone) == Whose::kTheirs);
	CHECK(OwnerOf(*read, FormIs::kNone) == Whose::kUnknown);
	CHECK(OwnerOf(*read, FormIs::kOther) == Whose::kUnknown);
	CHECK(OwnerOf(*read, FormIs::kPotion) == Whose::kOurs);  // 0.3.0's poison with no hits left
}

TEST("drop rest: an item is at rest once still for STILL_FOR, no sooner than MIN_WAIT, and at MAX_WAIT wherever it is")
{
	CHECK(!Settled(1s, 1s));
	CHECK(Settled(MIN_WAIT, STILL_FOR));
	CHECK(!Settled(MIN_WAIT, STILL_FOR - 1ms));
	CHECK(!Settled(4s, 0ms));
	CHECK(Settled(MAX_WAIT, 0ms));
}

TEST("drop copy: placed near our player in the same place, removed past REMOVE_PAST or elsewhere, never one this game lacks")
{
	CHECK(Want(true, true, 100.0f, false) == CopyWant::kPlace);
	CHECK(Want(true, true, PLACE_WITHIN, false) == CopyWant::kPlace);
	CHECK(Want(true, true, PLACE_WITHIN + 1.0f, false) == CopyWant::kKeep);
	CHECK(Want(true, false, 100.0f, false) == CopyWant::kKeep);
	CHECK(Want(true, true, REMOVE_PAST - 1.0f, true) == CopyWant::kKeep);  // the gap: no placing and removing every frame
	CHECK(Want(true, true, REMOVE_PAST + 1.0f, true) == CopyWant::kRemove);
	CHECK(Want(true, false, 0.0f, true) == CopyWant::kRemove);
	CHECK(Want(false, true, 0.0f, false) == CopyWant::kKeep);
	CHECK(Want(false, true, 0.0f, true) == CopyWant::kRemove);
}

TEST("drop claims: one per item until answered or CLAIM_RETRY passes, at most MAX_OUT at once")
{
	Claims claims;
	CHECK(!claims.Start(0, T0));
	CHECK(claims.Start(1, T0));
	CHECK(!claims.Start(1, T0 + 1s));
	CHECK(claims.Start(1, T0 + Claims::CLAIM_RETRY));
	CHECK(claims.Answered(1));
	CHECK(!claims.Answered(1));
	CHECK(claims.Start(1, T0));
	for (std::uint32_t id = 2; id <= Claims::MAX_OUT; ++id) {
		CHECK(claims.Start(id, T0));
	}
	CHECK(!claims.Start(100, T0));
	CHECK(claims.Size() == Claims::MAX_OUT);
	CHECK(claims.Waiting(2));
	claims.Clear();
	CHECK(claims.Size() == 0);
}

TEST("drop grants: picked up only as the answer to a claim of ours made in this world; one from before a load, or the record's, is not (TLA+ DropSave F10)")
{
	// Our world's number is 2 (one load since the first). A grant of our claim of this world, waiting or ended by a
	// grant to another first (given back, then granted to us): picked up.
	CHECK(AnswersClaim({ .toUs = true, .nonce = 2, .ourNonce = 2 }));
	CHECK(EndsClaim({ .toUs = true, .nonce = 2, .ourNonce = 2 }));
	// The grant of a claim made before the load (it reached the server first): not picked up, and a claim made since
	// still waits for its own answer.
	CHECK(!AnswersClaim({ .toUs = true, .nonce = 1, .ourNonce = 2 }));
	CHECK(!EndsClaim({ .toUs = true, .nonce = 1, .ourNonce = 2 }));
	// The record's reconcile names us with no claim's number: our world has the take already.
	CHECK(!AnswersClaim({ .toUs = true, .nonce = 0, .ourNonce = 2 }));
	// Gone to another (or back to its owner): never ours, and our claim of it ends.
	CHECK(!AnswersClaim({ .toUs = false, .nonce = 2, .ourNonce = 2 }));
	CHECK(EndsClaim({ .toUs = false, .nonce = 2, .ourNonce = 2 }));
	CHECK(EndsClaim({ .toUs = false, .nonce = 0, .ourNonce = 2 }));
}

TEST("drop take: done once the copy left the world and the count rose; picked up again while it lies there, given back after TAKE_TRIES")
{
	TakeFacts take{ .copyInWorld = false, .before = 2, .now = 5, .count = 3, .tries = 1, .sinceTry = 0ms, .sinceGone = 0ms };
	CHECK(JudgeTake(take) == TakeState::kDone);
	take.now = 4;
	CHECK(JudgeTake(take) == TakeState::kWait);
	take.sinceGone = TAKE_SETTLE;
	CHECK(JudgeTake(take) == TakeState::kUnsure);
	take = TakeFacts{ .copyInWorld = true, .before = 0, .now = 0, .count = 1, .tries = 1, .sinceTry = 100ms, .sinceGone = std::nullopt };
	CHECK(JudgeTake(take) == TakeState::kWait);
	take.sinceTry = TAKE_RETRY_EVERY;
	CHECK(JudgeTake(take) == TakeState::kRetry);
	take.tries = TAKE_TRIES;
	CHECK(JudgeTake(take) == TakeState::kGiveBack);
}

TEST("drop take at a save: the copy out of the world is recorded taken; the copy still lying there is given back, whatever the tries and the count")
{
	TakeFacts take{ .copyInWorld = false, .before = 2, .now = 2, .count = 3, .tries = 1, .sinceTry = 0ms, .sinceGone = std::nullopt };
	CHECK(JudgeTakeAtSave(take) == SaveTake::kTook);  // the count not risen yet: still ours, as kUnsure keeps it
	take.now = 5;
	CHECK(JudgeTakeAtSave(take) == SaveTake::kTook);
	take = TakeFacts{ .copyInWorld = true, .before = 0, .now = 0, .count = 1, .tries = 1, .sinceTry = 0ms, .sinceGone = std::nullopt };
	CHECK(JudgeTakeAtSave(take) == SaveTake::kGiveBack);  // never left waiting for the next frame: the save would hold it
	take.tries = TAKE_TRIES;
	CHECK(JudgeTakeAtSave(take) == SaveTake::kGiveBack);
}

TEST("drop unconfirmed: ours taken out of our world wait for the server, at most MAX; those never heard of go back in drop order")
{
	Unconfirmed waiting;
	for (std::uint32_t id = 1; id <= Unconfirmed::MAX; ++id) {
		CHECK(waiting.Swapped(Numbered(Item(id), id, 1)));
	}
	CHECK(!waiting.Swapped(Numbered(Item(999), 999, 1)));
	CHECK(waiting.Swapped(Numbered(Item(5), 5, 1)));  // one it has already
	CHECK(waiting.Heard(3));
	CHECK(!waiting.Heard(3));
	CHECK(!waiting.Waiting(3));
	const auto back = waiting.TakeAll();
	CHECK(back.size() == Unconfirmed::MAX - 1);
	CHECK(back.front().dropId == 1);
	CHECK(back.back().dropId == Unconfirmed::MAX);
	CHECK(waiting.Size() == 0);
}

TEST("drop record: kept per session, the newest last; nothing kept outside a session; saved and read back; bytes that can't be read are none")
{
	Record record;
	record.Made(1);  // in no session: nothing kept
	CHECK(record.Empty());
	record.Bind(10);
	record.Made(100);
	record.Made(100);
	record.Took(7);
	CHECK(record.HasMade(100));
	CHECK(record.HasTaken(7));
	CHECK((record.ForSession() == DropRecord{ 10, { 100 }, { 7 } }));
	record.Bind(20);
	record.Took(8);
	CHECK((record.ForSession() == DropRecord{ 20, {}, { 8 } }));
	record.Bind(10);  // back to the first: it is the newest now
	record.Unmade(100);
	record.Untook(7);
	CHECK((record.ForSession() == DropRecord{ 10, {}, {} }));
	record.Made(101);

	const auto bytes = record.Save();
	Record     loaded;
	CHECK(loaded.Load(bytes));
	CHECK(loaded.Sessions() == 2);
	CHECK(loaded.Current() == 0);  // bound again by its welcome
	loaded.Bind(10);
	CHECK((loaded.ForSession() == DropRecord{ 10, { 101 }, {} }));
	loaded.Bind(20);
	CHECK((loaded.ForSession() == DropRecord{ 20, {}, { 8 } }));
	CHECK(loaded.Save().size() == bytes.size());

	auto broken = bytes;
	broken.pop_back();
	CHECK(!loaded.Load(broken));
	CHECK(loaded.Empty());
	broken = bytes;
	broken.push_back(0);
	CHECK(!loaded.Load(broken));
	broken = bytes;
	broken[0] = 9;  // another version
	CHECK(!loaded.Load(broken));
	CHECK(!loaded.Load({}));

	// Past MAX_SESSIONS the oldest goes.
	Record many;
	for (std::uint64_t s = 1; s <= Record::MAX_SESSIONS + 2; ++s) {
		many.Bind(s);
		many.Took(static_cast<std::uint32_t>(s));
	}
	CHECK(many.Sessions() == Record::MAX_SESSIONS);
	many.Bind(1);
	CHECK((many.ForSession() == DropRecord{ 1, {}, {} }));

	// Sessions nothing was dropped in push out none that has something.
	Record quiet;
	quiet.Bind(1);
	quiet.Took(7);
	for (std::uint64_t s = 2; s <= Record::MAX_SESSIONS + 3; ++s) {
		quiet.Bind(s);
	}
	quiet.Bind(1);
	CHECK(quiet.HasTaken(7));
}

TEST("drop record: an item given back after we left is unmade in the session it left in, so a rejoin or a later save does not lay it down again")
{
	constexpr std::uint64_t S = 0x5E55;
	Record                  record;
	record.Bind(S);
	record.Made(40);  // our 4 gold swapped for the session's copy
	record.Made(41);
	record.Bind(0);  // we left: bound to no session
	record.Unmade(40);  // ... so the plain call keeps nothing, and the session's entry still has it out
	record.Bind(S);
	CHECK(record.HasMade(40));
	record.Bind(0);
	record.Unmade(S, 40);  // given back to our world: unmade where it was made
	record.Unmade(S + 1, 41);  // another session's entry, not kept: nothing
	record.Unmade(0, 41);
	CHECK(!record.Empty());
	const auto saved = record.Save();  // a save made after leaving
	record.Bind(S);  // the same identity joins again: the same session
	CHECK((record.ForSession() == DropRecord{ S, { 41 }, {} }));
	Record loaded;
	CHECK(loaded.Load(saved));
	loaded.Bind(S);
	CHECK((loaded.ForSession() == DropRecord{ S, { 41 }, {} }));

	// The server's half: it remembered the drop as the leaver's as they left; their record, sent on the rejoin, says their
	// world holds it again, so it does not lie there again.
	DropStore  store;
	const auto added = store.Add(1, Item(40, 0xF, 4));
	REQUIRE(added.drop);
	const auto id = added.drop->dropId;
	REQUIRE(store.Confirm(1, id));
	CHECK(store.Left(1).size() == 1);
	CHECK(store.TakerOf(id) == 1);
	auto result = store.Reconcile(1, record.ForSession(), S);
	CHECK(result.returned.empty());
	CHECK(store.LyingCount() == 0);
	// Without the fix (the nonce still out in the session's entry) it lay there again: both in the leaver's world and
	// lying in the session.
	DropStore before;
	const auto again = before.Add(1, Item(40, 0xF, 4));
	REQUIRE(again.drop);
	REQUIRE(before.Confirm(1, again.drop->dropId));
	before.Left(1);
	result = before.Reconcile(1, DropRecord{ S, { 40, 41 }, {} }, S);
	CHECK(result.returned.size() == 1);
}

// ---- our items out in a session, in a save (DropRules::ItemsToKeep, SettleLoaded, SaveKept) ----------------------------------

namespace
{
	constexpr std::uint32_t US = 1;
	constexpr std::uint32_t FRIEND = 2;
	constexpr std::uint64_t EVENING = 0x5E55;  // one run of a server
	constexpr std::uint64_t ANOTHER = 0x5E56;  // the next one

	// One player's game as src/game/DropSync does it, its world a list of the nonces lying there as our player's own items; the
	// session's side is the server's own book.
	struct SavingGame
	{
		struct Save
		{
			std::vector<std::uint64_t> world;
			std::vector<std::uint8_t>  record;
			std::vector<std::uint8_t>  kept;
		};

		std::vector<std::uint64_t> world;
		Record                     record;
		Lying                      lying;
		Unconfirmed                unconfirmed;
		std::vector<KeptItem>      returns;    // on their way back into our world
		Held                       entrusted;  // the session's to settle
		std::uint64_t              session = 0;

		[[nodiscard]] std::size_t Own(std::uint64_t a_nonce) const { return static_cast<std::size_t>(std::ranges::count(world, a_nonce)); }

		void Join(DropStore& a_store, std::uint64_t a_session)
		{
			lying.Clear();
			session = a_session;
			record.Bind(a_session);
			Tell(a_store);
		}
		// A tick in the world gives back what is due first; only then the record goes, and the list that answers it comes.
		void Tell(DropStore& a_store)
		{
			Tick();
			(void)a_store.Reconcile(US, record.ForSession(), session);
			entrusted.Told(T0);
			for (const auto& drop : a_store.Lying()) {
				lying.Listed(drop);
				entrusted.Heard(drop.dropId);
			}
			(void)lying.EndList();
			entrusted.Listed();
			(void)entrusted.Settle(T0 + Held::ANSWER_WAIT);
		}
		void Tick()
		{
			for (auto& back : std::exchange(returns, {})) {
				world.push_back(back.item.nonce);
				record.Unmade(back.session, back.item.nonce);
			}
		}
		// Our player drops an item, and the session has it.
		std::uint32_t Drop(DropStore& a_store, std::uint64_t a_nonce)
		{
			const auto added = a_store.Add(US, Item(a_nonce));
			const auto id = added.drop ? added.drop->dropId : 0;
			unconfirmed.Swapped(Numbered(Item(a_nonce), id, US));
			record.Made(a_nonce);
			lying.Placed(Numbered(Item(a_nonce), id, US));
			(void)a_store.Confirm(US, id);
			unconfirmed.Heard(id);
			return id;
		}
		[[nodiscard]] Save MakeSave() const
		{
			auto others = returns;
			others.insert(others.end(), entrusted.All().begin(), entrusted.All().end());
			return { world, record.Save(), SaveKept(ItemsToKeep(record, lying, unconfirmed, session != 0 ? US : 0, others)) };
		}
		void Load(const Save& a_save)
		{
			world = a_save.world;
			unconfirmed.Clear();
			CHECK(record.Load(a_save.record));
			const auto kept = LoadKept(a_save.kept);
			CHECK(kept.has_value());
			auto settled = SettleLoaded(kept.value_or(std::vector<KeptItem>{}), session);
			returns = std::move(settled.toWorld);
			entrusted.Clear();
			for (auto& item : settled.toSession) {
				entrusted.Add(std::move(item));
			}
			if (session != 0) {
				record.Bind(session);
			}
		}
		// The game is closed, or its session is over, with no save made after.
		void Quit(DropStore& a_store)
		{
			(void)a_store.Left(US);
			*this = {};
		}
	};
}

TEST("drops in a save: an item out in the session when the save was made is back in our world when that save is played alone, once")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	game.Drop(store, 41);
	CHECK(game.Own(41) == 0);  // in our world no more: the session's copy stands for it
	const auto save = game.MakeSave();
	game.Quit(store);
	game.Load(save);
	game.Tick();
	CHECK(game.Own(41) == 1);
	game.Tick();
	CHECK(game.Own(41) == 1);
	// A save made then has it as any item of the world, and keeps none for a later load.
	const auto after = game.MakeSave();
	CHECK(LoadKept(after.kept)->empty());
	game.Load(after);
	game.Tick();
	CHECK(game.Own(41) == 1);
}

TEST("drops in a save: loaded, then hosted anew: back once, and nothing of it lies in the new session")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	game.Drop(store, 41);
	const auto save = game.MakeSave();
	game.Quit(store);
	// Loaded, the new session's welcome before the first tick in the world.
	game.Load(save);
	DropStore next;
	game.Join(next, ANOTHER);
	CHECK(game.Own(41) == 1);
	CHECK(next.LyingCount() == 0);
	// Loaded with the new session on already: it is not that session's either.
	game.Load(save);
	game.Tell(next);
	CHECK(game.Own(41) == 1);
	CHECK(next.LyingCount() == 0);
}

TEST("drops in a save: loaded alone, then the same session joined again while it runs: back in our world and not lying there too")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	game.Drop(store, 41);
	const auto save = game.MakeSave();
	game.Quit(store);
	game.Load(save);
	game.Tick();
	CHECK(!game.record.Save().empty());
	game.Join(store, EVENING);
	CHECK(game.Own(41) == 1);
	CHECK(store.LyingCount() == 0);
	// The same with the join before the first tick in the world.
	game.Quit(store);
	game.Load(save);
	game.Join(store, EVENING);
	CHECK(game.Own(41) == 1);
	CHECK(store.LyingCount() == 0);
}

TEST("drops in a save: loaded within the session it was made in: the session has it, our world does not, whatever was loaded between")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	const auto before = game.MakeSave();
	const auto id = game.Drop(store, 41);
	const auto save = game.MakeSave();
	game.Load(save);
	CHECK(game.returns.empty());
	// A save made, or the session ended, before the session answers still has it.
	CHECK(LoadKept(game.MakeSave().kept)->size() == 1);
	CHECK(game.entrusted.All().size() == 1);
	game.Tell(store);
	CHECK(game.Own(41) == 0);
	CHECK(store.LyingCount() == 1);
	// An older save, which has it in the world (its nonce not made there), and this one again: laid down again by the session.
	game.Load(before);
	game.Tell(store);
	CHECK(store.LyingCount() == 0);
	CHECK(LoadKept(game.MakeSave().kept)->empty());
	game.Load(save);
	game.Tell(store);
	CHECK(game.Own(41) == 0);
	CHECK(store.LyingCount() == 1);
	// Taken by a friend after the save: theirs in that session.
	REQUIRE(store.Take(FRIEND, id));
	game.Load(save);
	game.Tell(store);
	CHECK(game.Own(41) == 0);
	CHECK(store.LyingCount() == 0);
	CHECK(LoadKept(game.MakeSave().kept)->empty());
}

TEST("drops in a save: saved again after a load with nothing played between, the item is still in one of the two, once")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	game.Drop(store, 41);
	const auto save = game.MakeSave();
	game.Quit(store);
	game.Load(save);
	const auto again = game.MakeSave();  // before the first tick in the world
	CHECK(again.world.empty());
	CHECK(LoadKept(again.kept)->size() == 1);
	game.Quit(store);
	game.Load(again);
	game.Tick();
	CHECK(game.Own(41) == 1);
}

TEST("drops in a save: two saves of one session loaded one after the other each give back their own, and none of the other's")
{
	DropStore  store;
	SavingGame game;
	game.Join(store, EVENING);
	game.Drop(store, 41);
	const auto first = game.MakeSave();
	game.Drop(store, 42);
	const auto second = game.MakeSave();
	game.Quit(store);
	for (int i = 0; i < 2; ++i) {
		game.Load(first);
		game.Tick();
		CHECK(game.Own(41) == 1);
		CHECK(game.Own(42) == 0);
		game.Load(second);
		CHECK(game.returns.size() == 2);
		game.Tick();
		CHECK(game.Own(41) == 1);
		CHECK(game.Own(42) == 1);
	}
}

TEST("drops in a save: only ours, let go of by this world, and not taken: a friend's, a taken one and one the loaded save still has are not kept")
{
	Record      record;
	Lying       lying;
	Unconfirmed unconfirmed;
	record.Bind(EVENING);
	record.Made(1);
	record.Made(2);
	record.Made(3);
	lying.Placed(Numbered(Item(1), 11, US));
	lying.Placed(Numbered(Item(2), 12, US));
	lying.Placed(Numbered(Item(9), 19, FRIEND));
	lying.Placed(Numbered(Item(4), 14, US));  // not made in this world: a save from before its drop was loaded
	unconfirmed.Swapped(Numbered(Item(3), 13, US));
	unconfirmed.Swapped(Numbered(Item(1), 11, US));  // lying as well: once
	const std::vector<KeptItem> others{ { ANOTHER, Item(7) }, { EVENING, Item(2) } };
	const auto nonces = [&] {
		std::vector<std::uint64_t> out;
		for (const auto& kept : ItemsToKeep(record, lying, unconfirmed, US, others)) {
			out.push_back(kept.item.nonce);
			CHECK(kept.session == (kept.item.nonce == 7 ? ANOTHER : EVENING));
		}
		return out;
	};
	CHECK((nonces() == std::vector<std::uint64_t>{ 1, 2, 3, 7 }));
	lying.Gone(11);  // a friend took it, and we heard
	unconfirmed.Heard(11);
	CHECK((nonces() == std::vector<std::uint64_t>{ 2, 3, 7 }));
	CHECK(ItemsToKeep(record, lying, unconfirmed, 0, others).size() == 2);  // in no session: those on their way back alone
}

TEST("server: an empty server's next player begins a session under a new id, as its book of drops is cleared; a friend still in keeps it")
{
	Fixture    f;
	const auto first = f.Join(1, Fixture::MakeHello("Ada", 77));
	const auto friendly = f.Join(2, Fixture::MakeHello("Bo", 78));
	REQUIRE(first && friendly);
	f.fake->Drop(1);
	CHECK(f.LoggedSoon("server: player 1 left"));
	const auto back = f.Join(3, Fixture::MakeHello("Ada", 77));
	REQUIRE(back);
	CHECK(back->playerId == 1);
	CHECK(back->sessionId == first->sessionId);
	f.fake->Drop(2);
	CHECK(f.LoggedSoon("server: player 2 left"));
	f.fake->Drop(3);
	const auto leavings = [&] {
		const auto lines = f.LogLines();
		return std::ranges::count_if(lines, [](const std::string& a_line) { return a_line.find("server: player 1 left") != std::string::npos; });
	};
	for (int i = 0; i < 6000 && leavings() < 2; ++i) {
		std::this_thread::sleep_for(5ms);
	}
	CHECK(leavings() == 2);
	const auto anew = f.Join(4, Fixture::MakeHello("Ada", 77));
	REQUIRE(anew);
	CHECK(anew->playerId == 1);
	CHECK(anew->sessionId != 0);
	CHECK(anew->sessionId != first->sessionId);  // or a save's items out in the first are left to a book that forgot them
}

TEST("drops in a save: an item only the session can place is held until it says where it is, or its list has had time to and lacks it")
{
	Held held;
	held.Add({ EVENING, Numbered(Item(1), 11, US) });
	held.Add({ EVENING, Numbered(Item(2), 12, US) });
	held.Add({ EVENING, Numbered(Item(3), 13, US) });
	held.Gone(11, US, US);  // granted to us: a claim from before the load, and the item is not in this world
	held.Gone(11, 0, US);   // gone to nobody: withdrawn for a load before this one
	held.Gone(99, FRIEND, US);
	CHECK(held.All().size() == 3);
	held.Heard(12);  // it lies there
	CHECK(held.All().size() == 2);
	held.Add({ EVENING, Numbered(Item(5), 15, US) });
	held.Gone(15, FRIEND, US);  // a friend has it
	CHECK(held.All().size() == 2);
	held.Listed();  // the answer to nothing we asked
	CHECK(held.Settle(T0 + 1h).empty());
	held.Told(T0);
	CHECK(held.Settle(T0 + 1h).empty());  // no list since
	held.Listed();
	CHECK(held.Settle(T0 + Held::ANSWER_WAIT - 1ms).empty());  // maybe the answer to our record before
	CHECK(held.All().size() == 2);
	held.Told(T0 + 2s);  // another load: another answer to wait for
	CHECK(held.Settle(T0 + 1h).empty());
	held.Listed();
	CHECK(held.Settle(T0 + 2s + Held::ANSWER_WAIT).size() == 2);
	CHECK(held.All().empty());
	held.Add({ EVENING, Item(4) });
	CHECK(held.TakeAll().size() == 1);
	CHECK(held.All().empty());
}

TEST("drops in a save: the bytes hold the whole item and its session; any that can't be read hold none; the drops' record is as 0.3.0 wrote it")
{
	auto fancy = Numbered(Fancy(5), 21, US);
	fancy.soul = Protocol::MAX_SOUL;
	const std::vector<KeptItem> items{ { EVENING, fancy }, { ANOTHER, Numbered(Item(6, 0xF, 300), 22, US) } };
	const auto                  bytes = SaveKept(items);
	const auto                  read = LoadKept(bytes);
	REQUIRE(read);
	CHECK(*read == items);
	for (std::size_t n = 0; n < bytes.size(); ++n) {
		CHECK(!LoadKept(std::span{ bytes }.first(n)));
	}
	auto broken = bytes;
	broken.push_back(0);
	CHECK(!LoadKept(broken));
	broken = bytes;
	broken[0] = 9;  // another version
	CHECK(!LoadKept(broken));
	const auto refused = [&](auto a_change) {
		auto item = fancy;
		a_change(item);
		return !LoadKept(SaveKept(std::vector<KeptItem>{ { EVENING, item } }));
	};
	CHECK(refused([](DroppedItem& a_i) { a_i.nonce = 0; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.base = 0; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.count = 0; }));
	CHECK(refused([](DroppedItem& a_i) { a_i.x = std::numeric_limits<float>::quiet_NaN(); }));

	// The record 0.3.0 reads and writes, byte for byte (version 1, one session, one made, one taken).
	Record record;
	record.Bind(0x0102030405060708);
	record.Made(0x1112131415161718);
	record.Took(0x21222324);
	const std::vector<std::uint8_t> as030{ 1, 0, 1, 0, 8, 7, 6, 5, 4, 3, 2, 1, 1, 0, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 1, 0, 0x24, 0x23, 0x22, 0x21 };
	CHECK(record.Save() == as030);
}

TEST("drop lying: a list replaces what this game heard once its last packet comes; one placed while it comes stays")
{
	Lying lying;
	lying.Placed(Numbered(Item(1), 1, 1));
	lying.Placed(Numbered(Item(2), 2, 2));
	lying.Placed(Numbered(Item(3), 3, 1));
	CHECK(lying.Size() == 3);
	CHECK(lying.OwnedBy(1).size() == 2);
	CHECK(lying.Gone(2));
	CHECK(!lying.Gone(2));
	lying.Listed(Numbered(Item(1), 1, 1));
	lying.Placed(Numbered(Item(4), 4, 2));  // heard while the list comes
	const auto gone = lying.EndList();
	CHECK(gone == std::vector<std::uint32_t>{ 3 });
	CHECK(lying.Find(1));
	CHECK(lying.Find(4));
	CHECK(!lying.Find(3));
	lying.BeginList();
	CHECK(lying.EndList().size() == 2);  // an empty list: nothing lies there
	CHECK(lying.Size() == 0);
}

TEST("drop offer: ours waiting is swapped while it lies where it came to rest, kept when picked up first; refused stays ours; any other lies there")
{
	CHECK(HearPlaced(5, true, true, true) == Offer::kSwap);
	CHECK(HearPlaced(5, true, true, false) == Offer::kKept);
	CHECK(HearPlaced(0, true, true, true) == Offer::kRefused);
	CHECK(HearPlaced(5, true, false, true) == Offer::kLies);  // ours, confirmed: as everyone hears it
	CHECK(HearPlaced(5, false, false, false) == Offer::kLies);
	CHECK(HearPlaced(0, false, false, false) == Offer::kRefused);
}

TEST("drop offer: 5 dropped and picked up before their offer, 3 dropped that get the same ID: the offer of the 5 takes none of the 3")
{
	constexpr std::uint32_t REF = 0xFF000DF5;
	const auto              five = Item(1, 0x0000000F, 5);
	const auto              three = Item(0, 0x0000000F, 3);  // as the reference is read when the offer comes
	const auto              offer = [](const Reports& a_reports, std::uint64_t a_nonce, const std::optional<DroppedItem>& a_there) {
		const auto mine = a_reports.Find(a_nonce);
		return HearPlaced(7, mine != nullptr, mine != nullptr, mine && Reports::StillThere(*mine, a_there));
	};
	// all of it between two ticks: only what lies there tells
	Reports reports;
	CHECK(reports.Sent(REF, five, T0));
	CHECK(offer(reports, 1, five) == Offer::kSwap);  // still the 5, wherever they rolled
	CHECK(offer(reports, 1, three) == Offer::kKept);
	CHECK(offer(reports, 1, std::nullopt) == Offer::kKept);
	// the 3 named first, and another 5 (which nothing else tells from the first)
	reports.Named(REF + 1);
	CHECK(offer(reports, 1, five) == Offer::kSwap);
	reports.Named(REF);
	CHECK(offer(reports, 1, three) == Offer::kKept);
	CHECK(offer(reports, 1, five) == Offer::kKept);
	// the new drop's own report under the same ID is swapped by its own offer
	auto again = five;
	again.nonce = 2;
	CHECK(reports.Sent(REF, again, T0 + 2s));
	CHECK(offer(reports, 1, five) == Offer::kKept);
	CHECK(offer(reports, 2, five) == Offer::kSwap);
	// a tick saw the ID free: whatever has it later is not ours
	reports.ForgetGone([](std::uint32_t) { return true; });
	CHECK(offer(reports, 2, five) == Offer::kSwap);
	reports.ForgetGone([](std::uint32_t) { return false; });
	CHECK(offer(reports, 2, five) == Offer::kKept);
}

TEST("drop reports: the same thing is every part of the item but its place and its drop; at most MAX wait, and none past FORGET")
{
	const auto fancy = Fancy(1);
	auto       moved = fancy;
	moved.nonce = 9;
	moved.dropId = 4;
	moved.ownerId = 2;
	moved.cell = 0x1234;
	moved.worldspace = 0;
	moved.x += 50.0f;
	moved.angle = 0.0f;
	CHECK(SameItem(fancy, moved));
	const auto other = [&](auto a_change) {
		auto item = fancy;
		a_change(item);
		return !SameItem(fancy, item);
	};
	CHECK(other([](DroppedItem& a_i) { ++a_i.base; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.count; }));
	CHECK(other([](DroppedItem& a_i) { a_i.health = 1.1f; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.enchantment; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.enchantmentMax; }));
	CHECK(other([](DroppedItem& a_i) { a_i.charge = 1.0f; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.poison; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.poisonCount; }));
	CHECK(other([](DroppedItem& a_i) { ++a_i.soul; }));
	CHECK(other([](DroppedItem& a_i) { a_i.name += "x"; }));

	Reports reports;
	for (std::uint32_t i = 0; i < Reports::MAX; ++i) {
		CHECK(reports.Sent(0xFF000100 + i, Item(100 + i), T0 + std::chrono::seconds(i < 2 ? 0 : 1)));
	}
	CHECK(!reports.Sent(0xFF000999, Item(999), T0));
	CHECK(!reports.Contains(999));
	reports.Named(0xFF000102);
	std::unordered_set<std::uint32_t> known;
	reports.AddTo(known);
	CHECK(known.size() == Reports::MAX - 1);
	CHECK(!known.contains(0xFF000102));
	CHECK(reports.Expire(T0 + Reports::FORGET) == 2);
	CHECK(reports.Size() == Reports::MAX - 2);
	reports.Answered(102);
	CHECK(reports.Find(102) == nullptr);
	CHECK(reports.Find(103) != nullptr);
}

namespace
{
	constexpr std::uint32_t GOLD = 0x0000000F;
	constexpr std::uint32_t DAGGER = 0x0001397E;

	Naming::Event Dropped(std::uint32_t a_base, std::uint32_t a_count, Clock::time_point a_at, std::uint32_t a_ref = 0, bool a_late = false)
	{
		return { .ref = a_ref, .base = a_base, .count = a_count, .byPlayer = true, .late = a_late, .at = a_at };
	}
}

TEST("drop naming: a lent item dropped by hand leaves only the player's own of the stack, and none waits past a save")
{
	CHECK(Naming::Stays(1, 1) == 0);
	CHECK(Naming::Stays(3, 1) == 2);
	CHECK(Naming::Stays(2, 0) == 2);
	CHECK(Naming::Stays(1, 2) == 0);

	Naming naming;
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0)));
	CHECK(!naming.SaveHoldsLent(false));  // their own drop may wait
	CHECK(naming.SaveHoldsLent(true));    // one the tick has not read
	auto lent = Dropped(DAGGER, 1, T0);
	lent.lent = 1;
	CHECK(naming.AddEvent(lent));
	CHECK(naming.SaveHoldsLent(false));  // read, waiting for its call
	CHECK(naming.Take(T0).empty());
	const auto named = naming.Take(T0 + Naming::CALL_WAIT);  // as a save takes it: at once
	REQUIRE(named.size() == 2);
	CHECK(named[1].event.lent == 1);
	CHECK(!naming.SaveHoldsLent(false));
}

TEST("drop naming: an event that names its reference is named by it (in the sink, or late on the tick); a call of that reference goes to no other event")
{
	Naming naming;
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0, 0xFF000900)));
	CHECK(naming.AddEvent(Dropped(DAGGER, 1, T0, 0xFF000901, true)));
	naming.AddCall(0xFF000900, GOLD, 7, T0);
	auto out = naming.Take(T0);
	REQUIRE(out.size() == 2);
	CHECK(out[0].by == NamedBy::kEvent);
	CHECK(out[0].event.ref == 0xFF000900);
	CHECK(out[1].by == NamedBy::kLate);
	CHECK(out[1].event.ref == 0xFF000901);
	CHECK(naming.Calls() == 0);
	// a second event of the same item, with none named: the first's reference is never its
	naming.AddCall(0xFF000900, GOLD, 7, T0);
	CHECK(naming.Calls() == 0);
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0)));
	out = naming.Take(T0 + Naming::CALL_WAIT);
	REQUIRE(out.size() == 1);
	CHECK(out[0].by == NamedBy::kSearch);
	CHECK(out[0].event.ref == 0);
}

TEST("drop naming: an event with no reference takes our drop call's, of its item and count first, else of its item; another item's call is not its")
{
	Naming naming;
	naming.AddCall(0xFF000A00, DAGGER, 1, T0);
	naming.AddCall(0xFF000A01, GOLD, 3, T0);
	naming.AddCall(0xFF000A02, GOLD, 7, T0);
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0)));
	CHECK(naming.AddEvent(Dropped(GOLD, 5, T0)));  // a count no call has: the oldest call of gold
	auto out = naming.Take(T0);
	REQUIRE(out.size() == 2);
	CHECK(out[0].by == NamedBy::kCall);
	CHECK(out[0].event.ref == 0xFF000A02);
	CHECK(out[0].event.byPlayer);
	CHECK(out[1].by == NamedBy::kCall);
	CHECK(out[1].event.ref == 0xFF000A01);
	CHECK(naming.Calls() == 1);  // the dagger's, for no event of gold
	// the event sent before its call (another order of the engine's): it waits CALL_WAIT for it
	CHECK(naming.AddEvent(Dropped(DAGGER, 1, T0 + 1s)));
	naming.AddCall(0xFF000A03, GOLD, 2, T0 + 1s);
	out = naming.Take(T0 + 1s);
	REQUIRE(out.size() == 1);
	CHECK(out[0].event.ref == 0xFF000A00);
}

TEST("drop naming: an event no call names waits CALL_WAIT, then is the caller's to search; a call no event takes is forgotten after CALL_KEEP")
{
	Naming naming;
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0)));
	CHECK(naming.Take(T0).empty());
	CHECK(naming.Take(T0 + Naming::CALL_WAIT - 1ms).empty());
	CHECK(naming.Waiting() == 1);
	naming.AddCall(0xFF000B00, GOLD, 7, T0 + 100ms);  // its call came in time
	auto out = naming.Take(T0 + 200ms);
	REQUIRE(out.size() == 1);
	CHECK(out[0].by == NamedBy::kCall);
	CHECK(naming.AddEvent(Dropped(GOLD, 7, T0 + 1s)));
	out = naming.Take(T0 + 1s + Naming::CALL_WAIT);
	REQUIRE(out.size() == 1);
	CHECK(out[0].by == NamedBy::kSearch);
	CHECK(naming.Waiting() == 0);
	// a call alone (a drop whose event never came): kept CALL_KEEP, then forgotten; a later event does not take it
	naming.AddCall(0xFF000B01, DAGGER, 1, T0 + 2s);
	CHECK(naming.Take(T0 + 2s + Naming::CALL_KEEP - 1ms).empty());
	CHECK(naming.Calls() == 1);
	CHECK(naming.Take(T0 + 2s + Naming::CALL_KEEP).empty());
	CHECK(naming.Calls() == 0);
	CHECK(naming.Forgotten() == 1);
	CHECK(naming.AddEvent(Dropped(DAGGER, 1, T0 + 5s)));
	out = naming.Take(T0 + 5s + Naming::CALL_WAIT);
	REQUIRE(out.size() == 1);
	CHECK(out[0].by == NamedBy::kSearch);
	// none, or no item, is never kept
	naming.AddCall(0, GOLD, 1, T0);
	naming.AddCall(0xFF000B02, 0, 1, T0);
	CHECK(naming.Calls() == 0);
	CHECK(!naming.AddEvent(Dropped(0, 1, T0)));
}

TEST("drop naming: the search finds the newest reference made at run time of the item and count, in the world and in reach, that no one knows")
{
	Naming naming;
	const std::unordered_set<std::uint32_t> known{ 0xFF000C05 };
	std::vector<Naming::Found> around{
		{ .ref = 0xFF000C01, .base = GOLD, .count = 7, .runtime = true, .inWorld = true, .distance = 90.0f },
		{ .ref = 0xFF000C02, .base = GOLD, .count = 7, .runtime = true, .inWorld = true, .distance = 300.0f },  // newer, further: still it
		{ .ref = 0x0003A100, .base = GOLD, .count = 7, .runtime = false, .inWorld = true, .distance = 10.0f },  // a plugin's
		{ .ref = 0xFF000C03, .base = GOLD, .count = 6, .runtime = true, .inWorld = true, .distance = 10.0f },   // another count
		{ .ref = 0xFF000C04, .base = GOLD, .count = 7, .runtime = true, .inWorld = false, .distance = 10.0f },  // disabled
		{ .ref = 0xFF000C05, .base = GOLD, .count = 7, .runtime = true, .inWorld = true, .distance = 10.0f },   // known
		{ .ref = 0xFF000C06, .base = GOLD, .count = 7, .runtime = true, .inWorld = true, .distance = Naming::SEARCH_RADIUS + 1.0f },
		{ .ref = 0xFF000C07, .base = DAGGER, .count = 7, .runtime = true, .inWorld = true, .distance = 10.0f },
	};
	CHECK(naming.Search(around, GOLD, 7, known) == std::optional<std::uint32_t>{ 0xFF000C02 });
	naming.Gave(0xFF000C02);  // named: never again
	CHECK(naming.Search(around, GOLD, 7, known) == std::optional<std::uint32_t>{ 0xFF000C01 });
	CHECK(naming.Search(around, GOLD, 6, known) == std::optional<std::uint32_t>{ 0xFF000C03 });
	CHECK(naming.Search(around, GOLD, 0, known) == std::optional<std::uint32_t>{ 0xFF000C03 });  // no count known: any
	CHECK(!naming.Search(around, GOLD, 8, known));
	CHECK(!naming.Search(around, 0x0001359D, 1, known));
	CHECK(!naming.Search({}, GOLD, 7, known));
}

TEST("drop naming: an ID whose item is gone names the next item the game gives it to, by the call and by the search; one still there never does")
{
	Naming                                naming;
	std::unordered_set<std::uint32_t>     world{ 0xFF000DF5, 0xFF000DF6 };
	const auto                            exists = [&](std::uint32_t a_ref) { return world.contains(a_ref); };
	const std::vector<Naming::Found>      around{ { .ref = 0xFF000DF6, .base = GOLD, .count = 3, .runtime = true, .inWorld = true, .distance = 40.0f } };
	const std::unordered_set<std::uint32_t> none;
	CHECK(naming.AddEvent(Dropped(DAGGER, 1, T0)));
	naming.AddCall(0xFF000DF5, DAGGER, 1, T0);
	auto out = naming.Take(T0);
	REQUIRE(out.size() == 1);
	naming.Gave(0xFF000DF6);
	// both still in the world: named once, never again
	naming.ForgetGone(exists);
	naming.AddCall(0xFF000DF5, DAGGER, 1, T0 + 1s);
	CHECK(naming.Calls() == 0);
	CHECK(!naming.Search(around, GOLD, 3, none));
	// swapped for the session's copies and deleted; then the game gives both IDs out again
	world.clear();
	naming.ForgetGone(exists);
	world = { 0xFF000DF5, 0xFF000DF6 };
	naming.ForgetGone(exists);
	CHECK(naming.AddEvent(Dropped(DAGGER, 1, T0 + 14s)));
	naming.AddCall(0xFF000DF5, DAGGER, 1, T0 + 14s);
	out = naming.Take(T0 + 14s);
	REQUIRE(out.size() == 1);
	CHECK(out[0].by == NamedBy::kCall);
	CHECK(out[0].event.ref == 0xFF000DF5);
	CHECK(naming.Search(around, GOLD, 3, none) == std::optional<std::uint32_t>{ 0xFF000DF6 });
	// named again: held again, and the oldest still goes first past MAX_RECENT
	naming.AddCall(0xFF000DF5, DAGGER, 1, T0 + 15s);
	CHECK(naming.Calls() == 0);
	for (std::uint32_t i = 0; i < Naming::MAX_RECENT; ++i) {
		naming.Gave(0xFF003000 + i);
	}
	naming.AddCall(0xFF000DF5, DAGGER, 1, T0 + 16s);
	CHECK(naming.Calls() == 1);
	naming.AddCall(0xFF003000, DAGGER, 1, T0 + 16s);
	CHECK(naming.Calls() == 1);
}

TEST("drop naming: at most MAX_EVENTS wait; past MAX_CALLS the oldest call goes; a clear forgets both but not what was named")
{
	Naming naming;
	for (std::size_t i = 0; i < Naming::MAX_EVENTS; ++i) {
		CHECK(naming.AddEvent(Dropped(GOLD, 1, T0)));
	}
	CHECK(!naming.AddEvent(Dropped(GOLD, 1, T0)));
	for (std::uint32_t i = 0; i <= Naming::MAX_CALLS; ++i) {
		naming.AddCall(0xFF001000 + i, DAGGER, 1, T0);
	}
	CHECK(naming.Calls() == Naming::MAX_CALLS);
	CHECK(naming.Forgotten() == 1);
	naming.Gave(0xFF002000);
	naming.Clear();
	CHECK(naming.Waiting() == 0);
	CHECK(naming.Calls() == 0);
	naming.AddCall(0xFF002000, GOLD, 1, T0);
	CHECK(naming.Calls() == 0);
}
