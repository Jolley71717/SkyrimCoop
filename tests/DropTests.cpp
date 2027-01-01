#include "Test.h"

#include "DropStore.h"
#include "MadeWords.h"
#include "FormTranslate.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/DropRules.h"
#include "game/SaveWatch.h"
#include "game/Retire.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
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

	// An enchantment its player made: each effect by its plugin; one the host lacks, and the item is none of its.
	auto own = Item(17, 0x01000800);
	own.made = { { 0x03000802, 7.5f, 1, 2 }, { 0x0004605A, 5.0f, 0, 0 }, { 0x01000803, 1.0f, 0, 30 } };
	const auto ownOut = through(guestEdge, Way::kToSession, Protocol::Encode(own, MT::kReportDrop));
	REQUIRE(ownOut);
	const auto ownAtHost = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*ownOut, 9, 2), MT::kDropPlaced));
	REQUIRE(ownAtHost);
	CHECK(ownAtHost->base == 0x03000800);
	CHECK((ownAtHost->made == std::vector<Protocol::MadePart>{ { 0x02000802, 7.5f, 1, 2 }, { 0x0004605A, 5.0f, 0, 0 }, { 0x03000803, 1.0f, 0, 30 } }));
	own.made[1].effect = 0x04000802;
	const auto ownLacked = through(guestEdge, Way::kToSession, Protocol::Encode(own, MT::kReportDrop));
	REQUIRE(ownLacked);
	CHECK(ownLacked->base == 0x03000800);
	heard = through(hostEdge, Way::kToLocal, Protocol::Encode(Numbered(*ownLacked, 10, 2), MT::kDropPlaced));
	REQUIRE(heard);
	CHECK(heard->base == 0);
	CHECK(heard->dropId == 10);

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
	CHECK(store.GiveBack(1, id).empty());  // not theirs to give back
	const auto again = store.GiveBack(2, id);
	REQUIRE(again.size() == 1);
	CHECK(again[0].takerId == 0);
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
	CHECK(store.TakerOf(offer) == 1);  // its confirm may have been on its way
	CHECK(store.Find(theirs));
	CHECK(store.TakerOf(taken) == 1);
	CHECK(store.TakerOf(mine) == 1);  // back with them: their record says so when they come back
	// They come back with a world that never had it back (their game crashed first): it lies there again.
	const auto back = store.Reconcile(1, DropRecord{ .sessionId = 9, .made = { 2 }, .taken = { taken } }, 9);
	REQUIRE(back.returned.size() == 1);
	CHECK(back.returned[0].dropId == mine);
	CHECK(store.Find(mine));
	CHECK(store.TakerOf(taken) == 1);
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

	f.fake->Deliver(2, Protocol::Encode(DropRecord{}));
	const auto lists = ListsIn(f.fake->TakeThrough(2, Type(MT::kDropList)));
	REQUIRE(lists.size() == 1);
	CHECK(lists[0].last);
	REQUIRE(lists[0].drops.size() == 1);
	CHECK(lists[0].drops[0].dropId == id);

	// Ada loads a save from before the drop.
	f.fake->Deliver(1, Protocol::Encode(DropRecord{}));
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
	f.fake->Deliver(2, Protocol::Encode(DropRecord{}));
	const auto lists = ListsIn(f.fake->TakeThrough(2, Type(MT::kDropList)));
	REQUIRE(lists.size() == 1);
	CHECK(lists[0].drops.empty());
	f.fake->Deliver(2, Protocol::Encode(Item(61), MT::kReportDrop));
	CHECK(PlacedIn(f.fake->TakeThrough(2, Type(MT::kDropPlaced))).at(0).dropId == first + 1);
}

// ---- each game's rules --------------------------------------------------------------------------------------------

TEST("drop judge: a dropped item made at run time is given; no reference, one that others hang on, not an item, keys and books, quest items and runtime forms are not")
{
	const ItemFacts sword{ .kind = ItemKind::kWeapon, .count = 1, .named = true };
	CHECK(Judge(sword) == Givable::kYes);
	const auto with = [&](auto a_change) {
		auto facts = sword;
		a_change(facts);
		return Judge(facts);
	};
	CHECK(with([](ItemFacts& a_f) { a_f.named = false; }) == Givable::kNoReference);
	// What a plugin placed is given too (the engine drops its very reference), but not one that switches others on and off. A quest's
	// is the quest's first of all.
	CHECK(with([](ItemFacts& a_f) { a_f.switches = true; }) == Givable::kPlaced);
	CHECK(with([](ItemFacts& a_f) { a_f.switches = true; a_f.quest = true; }) == Givable::kQuest);
	// A script's DropObject on our player (a weapon rack, a mannequin, a mod placing our gear) is never given, whatever
	// the item: the script keeps that reference.
	CHECK(with([](ItemFacts& a_f) { a_f.scripted = true; }) == Givable::kScripted);
	CHECK(with([](ItemFacts& a_f) { a_f.scripted = true; a_f.quest = true; }) == Givable::kScripted);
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

TEST("drop line: every drop by hand that stays our player's own says so, but for keys, books, a script's drop, and out of a session; a potion drunk says nothing")
{
	using DropRules::StaysLine;
	for (std::size_t i = 0; i < GIVABLE_COUNT; ++i) {
		const auto why = static_cast<Givable>(i);
		const bool quiet = why == Givable::kYes || why == Givable::kNoReference || why == Givable::kScripted || why == Givable::kOwn;
		CHECK(StaysLine(why, true, true) == (quiet ? "" : why == Givable::kTooMuch ? "drops.toomuch" : "drops.own"));
		CHECK(StaysLine(why, false, true).empty());
		CHECK(StaysLine(why, true, false).empty());
	}
}

TEST("drop originals: what a plugin placed is never deleted, stands for its last drop alone, and comes back only from where it lay")
{
	using DropRules::Originals;
	CHECK(DropRules::MayDelete(0xFF000801));
	CHECK(!DropRules::MayDelete(0x00091787));
	CHECK(!DropRules::MayDelete(0xFE001801));  // a light plugin's
	const Originals::Original axe{ .ref = 0x91787, .base = 0x13980, .x = 10, .y = 20, .z = 30 };
	Originals                 held;
	held.Hold(0, axe);
	held.Hold(7, { .ref = 0xFF000801, .base = 0x13980 });  // the game's own of the moment: deleted as ever
	CHECK(held.Size() == 0);
	held.Hold(100, axe);
	REQUIRE(held.Find(100) != nullptr);
	CHECK(held.Find(100)->ref == 0x91787);
	CHECK(held.Find(101) == nullptr);
	// Taken up and dropped once more: the item of the drop before is not in two places.
	held.Hold(101, axe);
	CHECK(held.Find(100) == nullptr);
	CHECK(held.Find(101) != nullptr);
	CHECK(Originals::Still(axe, 10.5f, 20, 30));
	CHECK(!Originals::Still(axe, 10, 20, 400));  // a script, or its cell's reset, put it elsewhere
	CHECK(!Originals::Still(axe, -10, 20, 30));
	held.Forget(101);
	CHECK(held.Find(101) == nullptr);
	// Moved meanwhile, it is not the item that comes back, but it is not left switched off either: only by us, and only then.
	auto ours = axe;
	ours.byUs = true;
	CHECK(Originals::LetsGo(ours, true, false));
	CHECK(!Originals::LetsGo(axe, true, false));   // somebody else had switched it off
	CHECK(!Originals::LetsGo(ours, false, false));  // on already
	CHECK(!Originals::LetsGo(ours, true, true));    // where it lay: it is the item, or stands for one that went another way
	held.Hold(102, axe);
	held.Clear();
	CHECK(held.Size() == 0);
}

TEST("drop originals: a load into the same session finds whose reference each is by its place in the list, as the save wrote it")
{
	Record record;
	record.Bind(10);
	for (const std::uint64_t nonce : { 1, 2, 3, 4 }) {
		record.Made(nonce);
	}
	record.HeldBySave({ 3, 1 });  // named in this order, last in the list
	Record loaded;
	CHECK(loaded.NewestAt(0) == 0);
	CHECK(loaded.Load(record.Save()));
	CHECK(loaded.NewestAt(0) == 1);
	CHECK(loaded.NewestAt(1) == 3);
	CHECK(loaded.NewestAt(4) == 0);
}

TEST("drop originals, the game side: put away and never given to the graveyard, back itself from a save, a take and a leave")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		const auto tabs = a_head.substr(0, a_head.find_first_not_of('\t'));
		const auto to = from == std::string::npos ? from : code.find(std::format("\n{}}}\n", tabs), from);
		return to == std::string::npos ? std::string{} : code.substr(from, to - from);
	};
	const auto before = [](const std::string& a_body, std::string_view a_first, std::string_view a_then) {
		const auto first = a_body.find(a_first);
		const auto then = a_body.find(a_then);
		return first != std::string::npos && then != std::string::npos && first < then;
	};
	for (const std::string_view head : { "		void Bury(", "		void BuryNow(" }) {  // the only two ways in
		CHECK(before(body(head), "!DropRules::MayDelete(", "graveyard.push_back("));
	}
	std::size_t ways = 0;
	for (auto at = code.find("graveyard.push_back("); at != std::string::npos; at = code.find("graveyard.push_back(", at + 1)) {
		++ways;
	}
	CHECK(ways == 2);
	CHECK(!body("		void PutAway(").contains("SetDelete"));
	CHECK(before(body("	void Placed("), "HoldOriginal(a_drop.nonce", "BuryNow(ours"));  // known before it is out of the world
	CHECK(before(body("		void TendReturns()"), "OriginalOf(back.item.nonce)", "PlaceItem(back.item)"));
	CHECK(before(body("		void PlaceForSave()"), "OriginalOf(item.nonce)", "PlaceItem(item, "));
	CHECK(before(body("	void Gone("), "OriginalOf(drop->nonce)", "Pick(taken"));
	CHECK(body("	void AfterSave()").contains("OutAgain("));
	// A load: the world before is gone with what it had put away; the save's own are held again.
	const auto load = body("	void AfterLoad(");
	CHECK(before(load, "originals.Clear()", "HoldOriginal(record.NewestAt("));
	CHECK(load.contains("own && i < firstOurs"));  // never one of the copies to remove
	CHECK(body("	void ReadCoSave(").contains("ResolveFormID(id, now)"));  // another load order since
	CHECK(before(body("		DroppedItem Describe("), "DescribeStack(", "JudgeOriginal("));  // a quest's alias is looked at, each time
	const auto judge = body("		void JudgeOriginal(");
	CHECK(judge.contains("HasType<RE::ExtraEnableStateChildren>()"));
	CHECK(judge.contains("HasType<RE::ExtraEnableStateParent>()"));  // else each load switches it on again beside the friend's
	// Each way an item comes back lets go of its original, and nothing else forgets one.
	CHECK(body("		void HoldOriginal(").contains(".byUs = !a_ref.IsDisabled()"));
	CHECK(body("		void LetGoOfOriginal(").contains("Enable(false)"));
	CHECK(body("		void TendReturns()").contains("LetGoOfOriginal(back.item.nonce)"));
	CHECK(body("		void PlaceForSave()").contains("LetGoOfOriginal(item.nonce)"));
	CHECK(body("		void TendGrants(").contains("LetGoOfOriginal(grant.item.nonce)"));
	CHECK(body("		void FinishGrants(").contains("LetGoOfOriginal(grant.item.nonce)"));
	CHECK(code.find("originals.Forget(") == code.rfind("originals.Forget("));
	const auto tend = body("		void TendPending(");
	CHECK(before(tend, "if (facts.quest)", "reported.Sent("));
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

TEST("drop owner: the bytes of a stolen item are pinned: 0.3.0 and 0.3.1 read them as a poison with no hits, whose form is no potion there")
{
	// As their saves have it (since protocol 52 the wire's has a made enchantment after it): a stolen iron dagger, as v0.3.0's own code reads it: base 0001397E, count 1, poison 0001414D (an NPC), 0 hits.
	const std::vector<std::uint8_t> bytes{ 0x31, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x7E, 0x39, 0x01, 0x00, 0x01, 0x00,
		0x00, 0x00, 0x80, 0xBF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xBF, 0x4D, 0x41, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E,
		0x3A, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x40, 0x40, 0x00, 0x00, 0x00, 0x00 };
	DroppedItem item;
	item.nonce = 0x1122334455667788;
	item.base = 0x1397E;
	item.poison = 0x1414D;
	item.cell = 0x13A7E;
	item.x = 1;
	item.y = 2;
	item.z = 3;
	CHECK(Protocol::DropToSave(item) == bytes);
	const auto read = Protocol::DropFromSave(bytes);
	REQUIRE(read.has_value());
	CHECK(*read == item);
	CHECK(read->poisonCount == 0);  // never 1 or more: an old game would look for a potion with hits
	CHECK(Protocol::StolenFrom(*read) == 0x1414D);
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
}

TEST("a save holds our items lying in the session: only ours, only those out of our world, the unconfirmed too, and none when they could not be taken out after")
{
	DropRules::Lying       lying;
	DropRules::Unconfirmed unconfirmed;
	Record                 record;
	const auto             item = [](std::uint32_t a_id, std::uint32_t a_owner, std::uint64_t a_nonce) {
        DroppedItem drop;
        drop.dropId = a_id;
        drop.ownerId = a_owner;
        drop.nonce = a_nonce;
        drop.base = 0x1397E;
        drop.count = 1;
        return drop;
	};
	record.Bind(10);
	lying.Placed(item(1, 5, 100));
	record.Made(100);
	lying.Placed(item(2, 6, 200));  // a friend's
	lying.Placed(item(3, 5, 300));  // ours by the server's book, but it never left this world (a load before the drop)
	CHECK(unconfirmed.Swapped(item(4, 5, 400)));
	record.Made(400);
	CHECK(unconfirmed.Swapped(item(1, 5, 100)));  // heard lying already: once
	const auto held = DropRules::InSave(true, record, lying, unconfirmed, 5);
	CHECK(held.size() == 2);
	CHECK(held.front().dropId == 1);
	CHECK(held.back().dropId == 4);
	// The game's call was not found where it was read, or another plugin's hook is around ours: the save as it was before.
	CHECK(DropRules::InSave(false, record, lying, unconfirmed, 5).empty());
	CHECK(DropRules::InSave(true, record, lying, unconfirmed, 0).empty());  // in no session
}

TEST("a load keeps our items a save held anywhere but in the session they lie in, and never a copy, enabled or not")
{
	using DropRules::AtLoad;
	using DropRules::JudgeAtLoad;
	CHECK(JudgeAtLoad(true, true, false, 0, 10) == AtLoad::kKeep);     // in no session
	CHECK(JudgeAtLoad(true, true, false, 11, 10) == AtLoad::kKeep);    // in another
	CHECK(JudgeAtLoad(true, true, false, 10, 10) == AtLoad::kRemove);  // in the same: the server knows who has it
	CHECK(JudgeAtLoad(true, true, true, 0, 10) == AtLoad::kRemove);    // disabled: not as it was put into the save
	CHECK(JudgeAtLoad(false, true, true, 0, 10) == AtLoad::kRemove);   // a copy
	CHECK(JudgeAtLoad(false, true, false, 0, 10) == AtLoad::kRemove);  // a copy that went with its cell: enabled in the save
	CHECK(JudgeAtLoad(false, true, false, 11, 10) == AtLoad::kRemove);
	CHECK(JudgeAtLoad(true, false, false, 0, 10) == AtLoad::kNothing);
	CHECK(JudgeAtLoad(false, false, false, 0, 10) == AtLoad::kNothing);
}

TEST("what the co-save names: ours are those after the entry that names nothing; a list without it, as 0.3.2 writes, has none")
{
	using DropRules::FirstOurs;
	using DropRules::Named;
	CHECK(FirstOurs({}) == 0);
	const std::vector<Named> old{ { 0xFF000800, 0x1397E }, { 0xFF000801, 0xF } };
	CHECK(FirstOurs(old) == old.size());
	const std::vector<Named> both{ { 0xFF000800, 0x1397E }, { 0xFF000802, 0 }, DropRules::OURS_FROM_HERE, { 0xFF000801, 0xF } };  // the second's mod is gone
	CHECK(FirstOurs(both) == 3);
	CHECK(FirstOurs({ DropRules::OURS_FROM_HERE, { 0xFF000801, 0xF } }) == 1);
}

TEST("a copy gone with its cell is waited for while the game keeps its number, sent out when it is back, and never mistaken for what got its number since")
{
	Retire::Lost away{ 2 };
	away.Add(0xFF000801, 0x5ACE4);
	Retire::Lost::Facts now{ .idInUse = true };
	const auto          look = [&](const Retire::Lost::Body&) { return Retire::Lost::Judge(now); };
	CHECK(away.Returned(look).empty());
	CHECK(away.All().size() == 1);  // named in each save made meanwhile
	now = { .form = true, .idInUse = true, .ours = true };
	CHECK(away.Returned(look).empty());  // made again, not in its cell yet
	now.here = true;
	CHECK(away.Returned(look) == std::vector<std::uint32_t>{ 0xFF000801 });
	CHECK(away.All().empty());
	away.Add(0xFF000801, 0x5ACE4);
	now = { .form = true, .idInUse = true, .ours = false, .here = true };  // another thing's number now
	CHECK(away.Returned(look).empty());
	CHECK(away.All().empty());
	away.Add(0xFF000801, 0x5ACE4);
	now = {};  // the game let go of it
	CHECK(away.Returned(look).empty());
	CHECK(away.All().empty());
	for (std::uint32_t id = 1; id <= 3; ++id) {
		away.Add(0xFF000800 + id, 0x5ACE4);
	}
	CHECK(away.All().size() == 2);  // the bound it was made with
	away.Forget(0xFF000803);
	CHECK((away.All() == std::vector<Retire::Lost::Body>{ { 0xFF000802, 0x5ACE4 } }));
}

TEST("drop store: a drop whose confirm was on its way as its owner was cut off is remembered, and lies there again if their world lacks it")
{
	constexpr std::uint64_t S = 77;
	DropStore               store;
	const auto              id = store.Add(1, Item(10)).drop->dropId;
	CHECK(store.Left(1).empty());  // it lay nowhere: nobody is told
	CHECK(store.LyingCount() == 0);
	// Their game gave it back to its world: theirs, and not laid down.
	CHECK(store.Reconcile(1, DropRecord{ S, {}, {} }, S).returned.empty());
	CHECK(store.LyingCount() == 0);
	// They load the save made after their game took it out, in the same session: it is in no world, so it lies there.
	const auto back = store.Reconcile(1, DropRecord{ S, { 10 }, {} }, S);
	REQUIRE(back.returned.size() == 1);
	CHECK(back.returned[0].dropId == id);
}

TEST("drop record: the items a save held are told from those a friend had taken, by their places, and come back alone")
{
	Record record;
	record.Bind(9);
	record.Made(1);
	record.Bind(10);
	for (std::uint64_t nonce = 100; nonce < 105; ++nonce) {
		record.Made(nonce);
	}
	CHECK(record.Newest() == 10);
	record.HeldBySave({ 103, 101, 999 });  // 100, 102 and 104 a friend had; 999 is no drop of ours
	CHECK((record.ForSession() == DropRecord{ 10, { 100, 102, 104, 103, 101 }, {} }));
	Record loaded;
	CHECK(loaded.Load(record.Save()));
	CHECK(loaded.Newest() == 10);
	Record one;
	CHECK(one.Load(record.Save()));
	loaded.NewestBack({ 1, 0, 77 });  // both are in the loaded world; a place the record lacks is nothing
	loaded.Bind(10);
	CHECK((loaded.ForSession() == DropRecord{ 10, { 100, 102, 104 }, {} }));
	loaded.Bind(9);
	CHECK((loaded.ForSession() == DropRecord{ 9, { 1 }, {} }));  // the session before is left as it was
	one.NewestBack({ 1 });  // 103 alone came back
	one.Bind(10);
	CHECK((one.ForSession() == DropRecord{ 10, { 100, 102, 104, 101 }, {} }));
	Record none;
	none.NewestBack({ 0 });
	CHECK(none.Newest() == 0);
}

TEST("an item a save held, loaded outside its session and joined again, is ours alone; one a friend had before the save is still theirs")
{
	constexpr std::uint64_t S = 77;
	DropStore               store;
	Record                  world;
	world.Bind(S);
	const auto kept = store.Add(1, Item(10)).drop->dropId;
	const auto given = store.Add(1, Item(11)).drop->dropId;
	(void)store.Confirm(1, kept);
	(void)store.Confirm(1, given);
	world.Made(10);
	world.Made(11);
	(void)store.Take(2, given);  // a friend has the second before the save
	world.HeldBySave({ 10 });
	const auto save = world.Save();
	(void)store.Left(1);
	Record loaded;
	CHECK(loaded.Load(save));
	loaded.NewestBack({ 0 });  // the first is in our world by the load
	loaded.Bind(S);
	auto result = store.Reconcile(1, loaded.ForSession(), S);
	CHECK(result.returned.empty());  // not laid down again beside ours
	CHECK(result.dupRisk == 0);      // and the second is known to be out of our world
	CHECK(store.LyingCount() == 0);
	// The friend loads a save from before they took the second: it lies there again, and our world does not claim it.
	result = store.Reconcile(2, DropRecord{ S, {}, {} }, S);
	REQUIRE(result.returned.size() == 1);
	result = store.Reconcile(1, loaded.ForSession(), S);
	CHECK(result.withdrawn.empty());
	CHECK(store.Find(given));
	// The same save loaded in the session itself: our game removes its own, and the server lays the first down again.
	Record inside;
	CHECK(inside.Load(save));
	inside.Bind(S);
	result = store.Reconcile(1, inside.ForSession(), S);
	REQUIRE(result.returned.size() == 1);
	CHECK(result.returned[0].dropId == kept);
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
	// Ours, reported so long ago that we wait for it no more, and it never left our world: it must not lie there as well.
	CHECK(HearPlaced(5, false, false, false, true) == Offer::kKept);
	CHECK(HearPlaced(0, false, false, false, true) == Offer::kRefused);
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
	// an own five and a stolen five (whom from travels in the poison's field, with no hits left) are not the same thing
	auto stolen = five;
	stolen.poison = 0x0001414D;
	CHECK(Protocol::StolenFrom(stolen) == 0x0001414D);
	CHECK(offer(reports, 1, stolen) == Offer::kKept);
	auto fromAnother = stolen;
	fromAnother.poison = 0x00035D44;
	CHECK(!SameItem(stolen, fromAnother));
	CHECK(SameItem(stolen, stolen));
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

// An item of ours put back into our world (a save, or leaving) goes where it lay. The way before put it by our player when that
// was far: inside their body, from where the physics threw it down the slope, once 2,278 units off.
TEST("drop placing: ours go where they lay, however far: a slope, a wall, an edge, water; else the pack")
{
	Protocol::DroppedItem item;
	item.worldspace = 0x3C;
	struct Spot
	{
		float x, y, z;
	};
	for (const auto& at : { Spot{ 3121.9f, -40630.7f, 4206.2f }, Spot{ 0.0f, 0.0f, 0.0f }, Spot{ -64427.9f, 103443.2f, -8311.7f }, Spot{ 22545.2f, -37896.3f, -79.3f } }) {
		item.x = at.x;
		item.y = at.y;
		item.z = at.z;
		CHECK(DropRules::HomeOf(item, false, true) == DropRules::Home::kSpot);
		CHECK(DropRules::HomeOf(item, false, false) == DropRules::Home::kPack);  // a world this game lacks
	}
	item.cell = 0x165B5;
	item.worldspace = 0;
	CHECK(DropRules::HomeOf(item, true, false) == DropRules::Home::kSpot);
	CHECK(DropRules::HomeOf(item, false, false) == DropRules::Home::kPack);  // no such interior
	item.cell = 0;
	CHECK(DropRules::HomeOf(item, false, true) == DropRules::Home::kPack);  // it names no place
	item.worldspace = 0x3C;
	item.z = std::numeric_limits<float>::quiet_NaN();
	CHECK(DropRules::HomeOf(item, false, true) == DropRules::Home::kPack);
}

TEST("drop placing: one the co-save keeps whole comes back anywhere but in the session it lies in")
{
	CHECK(DropRules::OwedAtLoad(0, 7));
	CHECK(DropRules::OwedAtLoad(8, 7));
	CHECK(!DropRules::OwedAtLoad(7, 7));
	// The same answer as for those that lie in the save's world, so neither way loses or doubles one.
	for (const std::uint64_t session : { 0, 7, 8 }) {
		CHECK(DropRules::OwedAtLoad(session, 7) == (DropRules::JudgeAtLoad(true, true, false, session, 7) == DropRules::AtLoad::kKeep));
	}
}

TEST("drop placing: our items for a save are gathered once more should it fail, and a second failure is passed on")
{
	for (int fails = 0; fails < 3; ++fails) {
		int  tries = 0;
		int  got = 0;
		bool thrown = false;
		try {
			got = DropRules::GatheredOrAgain([&] {
				if (++tries <= fails) {
					throw std::runtime_error("planted");
				}
				return 7;
			});
		} catch (const std::exception&) {
			thrown = true;
		}
		CHECK(tries == (fails == 0 ? 1 : 2));
		CHECK(thrown == (fails == 2));
		CHECK(got == (fails == 2 ? 0 : 7));
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(SourceTree::Read(*root / "src/game/DropSync.cpp").contains("DropRules::GatheredOrAgain([] { return DropRules::InSave("));
}

// A save never goes without one of our items: placed in its world, or kept whole beside it, once each, whatever fails.
TEST("drop placing: should the placing for a save fail on its way, every one of ours is owed, once")
{
	std::vector<Protocol::DroppedItem> items(3);
	for (std::size_t i = 0; i < items.size(); ++i) {
		items[i].nonce = i + 1;
	}
	for (std::size_t at = 0; at <= items.size(); ++at) {
		std::vector<Protocol::DroppedItem> owed;
		std::size_t                        undone = 0;
		std::size_t                        placed = 0;
		bool                               thrown = false;
		try {
			DropRules::PlacedOrOwed(items, owed, [&](const std::vector<Protocol::DroppedItem>& a_items) {
				for (std::size_t i = 0; i < a_items.size(); ++i) {
					if (i == at) {
						throw std::runtime_error("planted");
					}
					if (i == 1) {
						owed.push_back(a_items[i]);  // no place for this one
					} else {
						++placed;
					}
				}
			}, [&] { ++undone; });
		} catch (const std::exception&) {
			thrown = true;
		}
		const bool failed = at < items.size();
		CHECK(thrown == failed);
		CHECK(undone == (failed ? 1u : 0u));
		REQUIRE(owed.size() == (failed ? 3u : 1u));
		CHECK(placed == (failed ? (std::min<std::size_t>)(at, 1) : 2u));
		if (failed) {
			for (std::size_t i = 0; i < owed.size(); ++i) {
				CHECK(owed[i].nonce == i + 1);
			}
		}
	}
}

TEST("drop kept: one whose turn at a load fails goes on waiting in every save, and the others have theirs")
{
	const auto item = [](std::uint64_t a_nonce) {
		Protocol::DroppedItem one;
		one.nonce = a_nonce;
		one.base = 0x1397E;
		return std::optional{ one };
	};
	const auto named = [](bool a_waits) {
		DropRules::Kept kept;
		kept.names[0] = { "Skyrim.esm", 0x1397E };
		kept.waits = a_waits;
		return kept;
	};
	std::vector<std::uint64_t>   back;
	std::vector<DropRules::Kept> waiting;
	const auto                   turn = [&](DropRules::Kept& a_kept) {
		if (a_kept.item.nonce == 2) {
			throw std::runtime_error("planted");
		}
		if (a_kept.item.nonce == 3) {
			return false;  // its mod is gone
		}
		back.push_back(a_kept.item.nonce);
		return true;
	};
	const std::vector<std::optional<Protocol::DroppedItem>> items{ item(1), item(2), item(3), std::nullopt, item(5) };
	CHECK(DropRules::EachOwed(items, { named(false), named(false), named(true), named(true), named(false) }, false, true, waiting, turn) == 1u);
	CHECK((back == std::vector<std::uint64_t>{ 1, 5 }));
	REQUIRE(waiting.size() == 2u);
	CHECK((waiting[0].item.nonce == 2u && waiting[0].waits && waiting[0].item.base == 0x1397Eu && waiting[0].names[0].plugin == "Skyrim.esm"));
	CHECK((waiting[1].item.nonce == 3u && waiting[1].waits));
	// In the session they lie in, only those that wait have a turn.
	back.clear();
	waiting.clear();
	CHECK(DropRules::EachOwed(items, { named(false), named(false), named(true), named(true), named(false) }, false, false, waiting, turn) == 0u);
	CHECK(back.empty());
	REQUIRE(waiting.size() == 1u);
	CHECK(waiting[0].item.nonce == 3u);
	// Names cut short: one without its names is taken to wait. A save of a version that wrote none says nothing of the kind.
	back.clear();
	waiting.clear();
	(void)DropRules::EachOwed(items, { named(false) }, true, false, waiting, turn);
	CHECK((back == std::vector<std::uint64_t>{ 5 }));
	CHECK(waiting.size() == 2u);
	back.clear();
	waiting.clear();
	(void)DropRules::EachOwed(items, {}, false, false, waiting, turn);
	CHECK((back.empty() && waiting.empty()));
}

TEST("drops, the game side: at a load the last world's go first, and before a save each step has a guard of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		return from == std::string::npos ? std::string{} : code.substr(from, code.find("\n\t}\n", from) - from);
	};
	const auto load = body("void AfterLoad(");
	const auto first = load.find("GameThread::Part(");
	REQUIRE(first != std::string::npos);
	for (const std::string_view gone : { "record.Clear();", "waiting.clear();", "owed.clear();", "savedOut.clear();", "returns.clear();", "saves.Clear();" }) {
		CHECK(load.find(gone) < first);
	}
	CHECK(load.find("DropRules::EachOwed(") > load.find("GameThread::Part(\"Drops: what the save names\""));
	// Before the save, on the function's own level: nothing that can throw stands between the guards and the placing.
	const auto save = body("void BeforeSave(");
	const auto place = save.find("GameThread::Part(\"Drops: ours placed for a save\", [] { PlaceForSave(); });");
	REQUIRE(place != std::string::npos);
	for (const std::string_view step : { "SaveFile(a_name)", "TendReturns();", "TendPending(", "FinishGrants(", "BaseOf(", "Bury(", "TendGraveyard(", "TendAway();" }) {
		const auto at = save.find(step);
		REQUIRE((at != std::string::npos && at < place));
		const auto line = save.rfind('\n', at) + 1;
		const auto guard = save.rfind("GameThread::Part(", at);
		CHECK(guard != std::string::npos);
		CHECK((guard > line || save.substr(line).starts_with("\t\t\t")));  // inside one, not after it
	}
}

TEST("drop pack: only a playable thing of our player's own is picked up; a stolen or an unplayable one is added")
{
	using DropRules::PackWay;
	CHECK(DropRules::PackWayOf(false, true) == PackWay::kPickUp);
	CHECK(DropRules::PackWayOf(true, true) == PackWay::kAdd);    // a pick-up would be a second theft
	CHECK(DropRules::PackWayOf(false, false) == PackWay::kAdd);  // a pick-up would leave it lying
	CHECK(DropRules::PackWayOf(true, false) == PackWay::kAdd);
}

TEST("drop pack: what another mod takes out within the same call was given all the same, and is not given again")
{
	CHECK(DropRules::WasGiven(2, 3, false, false));
	CHECK(!DropRules::WasGiven(2, 2, false, false));  // neither there nor gone from where it lay
	CHECK(DropRules::WasGiven(2, 2, true, false));    // picked up
	CHECK(DropRules::WasGiven(2, 2, false, true));    // added, and the game said so
	CHECK(DropRules::WasGiven(2, 1, false, true));
}

TEST("drop kept: a form that could not be named is not taken for none: a stolen item whose owner nobody can name never comes back as ours")
{
	const auto      find = [](const DropRules::FormName& a_name) { return a_name.local; };
	DropRules::Kept kept;
	kept.item.base = 0x1397E;
	kept.names = { DropRules::FormName{ "Skyrim.esm", 0x1397E }, {}, { "", 0x07000900 } };
	CHECK(!DropRules::ComesBack(kept, find));
	const auto back = DropRules::NamesFromBytes(DropRules::NamesToBytes({ kept }));
	REQUIRE(back.size() == 1);
	CHECK(back[0].names[2].local == 0x07000900);  // saved too
	kept.names[2] = {};
	CHECK(DropRules::ComesBack(kept, find));
}

TEST("drop kept: an item whose mod is gone waits in our saves, and comes back whole with the mod, whatever the load order is then")
{
	const std::string mod = "Inn.esp";
	bool              there = true;
	std::uint32_t     index = 0x02000000;
	const auto        find = [&](const DropRules::FormName& a_name) {
        return a_name.plugin == "Skyrim.esm" ? a_name.local : there && a_name.plugin == mod ? index | a_name.local : 0u;
	};
	// Stolen from someone of the mod.
	DropRules::Kept stolen;
	stolen.item.nonce = 9;
	stolen.item.base = 0x1397E;
	stolen.item.poison = 0x02000900;
	stolen.names = { DropRules::FormName{ "Skyrim.esm", 0x1397E }, {}, { mod, 0x900 } };
	CHECK(DropRules::ComesBack(stolen, find));
	CHECK(Protocol::StolenFrom(stolen.item) == 0x02000900);
	there = false;
	stolen.item.poison = 0;  // what SKSE makes of it
	CHECK(!DropRules::ComesBack(stolen, find));  // not as our player's own
	CHECK(stolen.item.base == 0x1397E);
	CHECK(stolen.names[2].plugin == mod);
	CHECK(stolen.names[2].local == 0x900);
	there = true;
	index = 0x05000000;
	CHECK(DropRules::ComesBack(stolen, find));
	CHECK(Protocol::StolenFrom(stolen.item) == 0x05000900);
	CHECK(OwnerOf(stolen.item, FormIs::kSomeone) == Whose::kTheirs);
	// Of the mod itself, or enchanted by it.
	for (const std::size_t which : { 0, 1 }) {
		DropRules::Kept made;
		made.item.nonce = 10;
		made.item.base = 0x1397E;
		made.names[0] = { "Skyrim.esm", 0x1397E };
		made.names[which] = { mod, 0x800 };
		there = false;
		CHECK(!DropRules::ComesBack(made, find));
		there = true;
		CHECK(DropRules::ComesBack(made, find));
		CHECK((which == 0 ? made.item.base : made.item.enchantment) == 0x05000800);
	}
	// A save of 0.3.3 has no names: as it was read.
	DropRules::Kept old;
	old.item.base = 0x1397E;
	there = false;
	CHECK(DropRules::ComesBack(old, find));
	CHECK(old.item.base == 0x1397E);
}

TEST("drop kept: the names are saved and read back, byte for byte the same; of bytes cut short, those before the cut")
{
	DropRules::Kept one;
	one.names = { DropRules::FormName{ "A.esp", 0x0102 }, {}, { "B", 0x80000003 } };
	one.waits = true;
	const auto bytes = DropRules::NamesToBytes({ one, {} });
	// A save outlives a version: whoever changes this raises DropSync::COSAVE_NAMES_VERSION.
	const std::vector<std::uint8_t> pinned{ 2, 0, 0, 0, 1, 5, 0, 'A', '.', 'e', 's', 'p', 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 'B', 3, 0, 0, 0x80,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	CHECK(bytes == pinned);
	const auto back = DropRules::NamesFromBytes(bytes);
	REQUIRE(back.size() == 2);
	CHECK(back[0].names == one.names);
	CHECK(back[0].waits);
	CHECK(!back[1].waits);
	CHECK(back[1].names[0].plugin.empty());
	// A damaged save: each item read whole keeps its names and its wait, whatever became of the ones after it.
	constexpr std::size_t FIRST = 29;  // the count and the first item
	for (std::size_t n = 0; n < bytes.size(); ++n) {
		const auto some = DropRules::NamesFromBytes(std::span{ bytes }.first(n));
		CHECK(some.size() == (n < FIRST ? 0u : 1u));
		CHECK((some.empty() || (some[0].waits && some[0].names == one.names)));
	}
	const std::vector<std::uint8_t> many{ 0xFF, 0xFF, 0xFF, 0xFF };
	CHECK(DropRules::NamesFromBytes(many).empty());
}

// The co-save keeps an item whole as the wire writes it, and a save outlives a protocol: whoever changes this layout has to
// raise DropSync::COSAVE_OWED_VERSION and go on reading the old one.
TEST("drop placing: the layout an item is kept in by a save has not changed")
{
	Protocol::DroppedItem item;
	item.nonce = 0x0102030405060708;
	item.base = 0x1397E;
	item.health = 1.5f;
	item.enchantment = 0x45D58;
	item.enchantmentMax = 800;
	item.charge = 600.0f;
	item.poison = 0x73F31;
	item.poisonCount = 2;
	item.name = "Gift";
	item.cell = 0x165B5;
	item.worldspace = 0x3C;
	item.x = 1.0f;
	item.y = 2.0f;
	item.z = -8.0f;
	item.angle = 3.0f;
	const auto bytes = Protocol::DropToSave(item);
	REQUIRE(bytes.size() == 73);  // the message's number, 67 bytes of numbers, the name's length and the name
	CHECK(bytes[9] == 0x08);    // the nonce
	CHECK(bytes[17] == 0x7E);   // the base
	CHECK(bytes[27] == 0x58);   // the enchantment
	CHECK(bytes[31] == 0x20);   // the charge it holds at most
	CHECK(bytes[44] == 4);      // the name's length
	CHECK(bytes[37] == 0x31);   // the poison
	CHECK(bytes[41] == 2);      // ... and its hits
	CHECK(bytes[49] == 0xB5);   // the cell
	CHECK(bytes[53] == 0x3C);   // the world
	const auto number = [&](std::size_t a_at) {
		float value = 0;
		std::memcpy(&value, bytes.data() + a_at, sizeof(value));
		return value;
	};
	CHECK(number(23) == 1.5f);    // the temper
	CHECK(number(33) == 600.0f);  // the charge left
	CHECK(number(57) == 1.0f);    // x
	CHECK(number(61) == 2.0f);    // y
	CHECK(number(65) == -8.0f);   // z
	CHECK(number(69) == 3.0f);    // the heading
	const auto back = Protocol::DropFromSave(bytes);
	REQUIRE(back);
	CHECK(*back == item);
	item.made = { { .effect = 0x3EB42, .magnitude = 5.0f } };  // it has a record of its own (DropRules::MadeToBytes)
	CHECK(Protocol::DropToSave(item) == bytes);
	auto longer = bytes;
	longer.push_back(0);
	CHECK(!Protocol::DropFromSave(longer));
	longer = bytes;
	longer[0] = static_cast<std::uint8_t>(Protocol::MessageType::kDropPlaced);
	CHECK(!Protocol::DropFromSave(longer));
}

// ---- an enchantment its player made ----------------------------------------------------------------------------------

namespace
{
	using Protocol::MadePart;

	// Frost and slow on a sword, as a player makes them.
	const std::vector<MadePart> FROST{ { 0x3EAEB, 20.0f, 0, 3 }, { 0x3EAEA, 15.5f, 5, 1 } };

	DroppedItem MadeItem(std::vector<MadePart> a_made = FROST)
	{
		auto item = Fancy(7);
		item.enchantment = 0;
		item.made = std::move(a_made);
		return item;
	}
	std::optional<DroppedItem> Through(const DroppedItem& a_item) { return Protocol::DecodeDroppedItem(Protocol::Encode(a_item, MT::kReportDrop)); }
}

TEST("drop made: what it does goes over whole, alone and in a list, and one past the limits is no drop")
{
	const auto item = MadeItem();
	CHECK(Through(item) == item);
	const auto list = Protocol::DecodeDropList(Protocol::Encode(Protocol::DropList{ .last = true, .drops = { Numbered(item, 1, 2), Numbered(Fancy(8), 2, 2), Numbered(item, 3, 2) } }));
	REQUIRE(list);
	REQUIRE(list->drops.size() == 3);
	CHECK(list->drops[0].made == FROST);
	CHECK(list->drops[1].made.empty());
	CHECK(list->drops[2].made == FROST);

	const auto with = [](auto a_change) {
		auto one = MadeItem();
		a_change(one);
		return Through(one).has_value();
	};
	using Protocol::MAX_MADE_AREA, Protocol::MAX_MADE_DURATION, Protocol::MAX_MADE_MAGNITUDE;
	CHECK(with([](DroppedItem& a_i) { a_i.made[1] = { 1, MAX_MADE_MAGNITUDE, MAX_MADE_AREA, MAX_MADE_DURATION }; }));
	CHECK(!with([](DroppedItem& a_i) { a_i.made[1].magnitude = MAX_MADE_MAGNITUDE + 1.0f; }));
	CHECK(!with([](DroppedItem& a_i) { a_i.made[1].magnitude = -0.5f; }));
	CHECK(!with([](DroppedItem& a_i) { a_i.made[1].area = MAX_MADE_AREA + 1; }));
	CHECK(!with([](DroppedItem& a_i) { a_i.made[1].duration = MAX_MADE_DURATION + 1; }));
	CHECK(!with([](DroppedItem& a_i) { a_i.made[1].effect = 0; }));
	CHECK(with([](DroppedItem& a_i) { a_i.made[1] = a_i.made[0]; }));  // two alike, told apart by conditions a made one has no more
	CHECK(!with([](DroppedItem& a_i) { a_i.enchantment = 0x4605A; }));    // an item has one enchantment
	CHECK(!with([](DroppedItem& a_i) { a_i.charge = Protocol::MAX_MADE_CHARGE + 1.0f; }));
	CHECK(with([](DroppedItem& a_i) { a_i.charge = Protocol::MAX_MADE_CHARGE + 1.0f; a_i.made.clear(); }));  // a plugin's may be its own

	auto many = MadeItem({});
	for (std::uint32_t i = 1; i <= Protocol::MAX_MADE_PARTS; ++i) {
		many.made.push_back({ i, 1.0f, 0, 0 });
	}
	CHECK(Through(many) == many);
	auto bytes = Protocol::Encode(many, MT::kReportDrop);
	bytes[bytes.size() - Protocol::MAX_MADE_PARTS * 16 - 1] = Protocol::MAX_MADE_PARTS + 1;
	bytes.insert(bytes.end(), bytes.end() - 16, bytes.end());
	bytes[bytes.size() - 16] = 0x77;
	CHECK(!Protocol::DecodeDroppedItem(bytes));
	const auto whole = Protocol::Encode(MadeItem(), MT::kReportDrop);
	for (std::size_t n = 0; n < whole.size(); ++n) {
		CHECK(!Protocol::DecodeDroppedItem(std::span{ whole }.first(n)));
	}
}

TEST("drop made: two are the same by what they do, exactly and in that order, as the game itself takes them for one")
{
	CHECK(DropRules::SameItem(MadeItem(), MadeItem()));
	CHECK(!DropRules::SameItem(MadeItem(), MadeItem({ FROST[1], FROST[0] })));
	const auto with = [](auto a_change) {
		auto other = FROST;
		a_change(other[1]);
		return DropRules::SameItem(MadeItem(), MadeItem(other));
	};
	CHECK(with([](MadePart&) {}));
	CHECK(!with([](MadePart& a_p) { a_p.magnitude = std::nextafter(a_p.magnitude, 100.0f); }));
	CHECK(!with([](MadePart& a_p) { a_p.duration = 2; }));
	CHECK(!with([](MadePart& a_p) { a_p.area = 6; }));
	CHECK(!with([](MadePart& a_p) { a_p.effect = 9; }));
	CHECK(!DropRules::SameItem(MadeItem(), MadeItem({ FROST[0] })));
	CHECK(!DropRules::SameItem(MadeItem(), MadeItem({})));
}

TEST("drop made: given when every effect is one the plugins put on that kind of item; past the limits it stays its owner's")
{
	using DropRules::Judge, DropRules::JudgeMade, DropRules::Givable;
	const auto known = [](std::uint32_t a_effect) { return a_effect == FROST[0].effect || a_effect == FROST[1].effect; };
	CHECK(JudgeMade(FROST, true, 400.0f, known) == DropRules::Made::kTold);
	CHECK(JudgeMade(FROST, true, -1.0f, known) == DropRules::Made::kTold);
	CHECK(JudgeMade(FROST, false, 400.0f, known) == DropRules::Made::kUntold);  // no weapon and no armor
	CHECK(JudgeMade({}, true, 400.0f, known) == DropRules::Made::kUntold);
	auto strange = FROST;
	strange[1].effect = 0x999;
	CHECK(JudgeMade(strange, true, 400.0f, known) == DropRules::Made::kUntold);
	auto strong = FROST;
	strong[0].magnitude = Protocol::MAX_MADE_MAGNITUDE * 2;
	CHECK(JudgeMade(strong, true, 400.0f, known) == DropRules::Made::kTooMuch);
	CHECK(JudgeMade(FROST, true, Protocol::MAX_MADE_CHARGE * 2, known) == DropRules::Made::kTooMuch);

	DropRules::ItemFacts sword{ .kind = DropRules::ItemKind::kWeapon, .count = 1, .named = true, .runtimeEnchantment = true };
	CHECK(Judge(sword) == Givable::kRuntime);
	sword.made = DropRules::Made::kTold;
	CHECK(Judge(sword) == Givable::kYes);
	sword.made = DropRules::Made::kTooMuch;
	CHECK(Judge(sword) == Givable::kTooMuch);
	sword.made = DropRules::Made::kTold;
	sword.runtimePoison = true;
	CHECK(Judge(sword) == Givable::kRuntime);  // the poison is still no other game's
	sword.runtimePoison = false;
	sword.quest = true;
	CHECK(Judge(sword) == Givable::kQuest);
}

TEST("drop brewed: a potion or poison its player brewed is given by what it does, any other form made in the game is not")
{
	using DropRules::Judge, DropRules::Givable;
	DropRules::ItemFacts potion{ .kind = DropRules::ItemKind::kPotion, .count = 3, .named = true, .runtimeBase = true };
	CHECK(Judge(potion) == Givable::kRuntime);
	potion.brew = DropRules::Made::kTold;
	CHECK(Judge(potion) == Givable::kYes);
	potion.brew = DropRules::Made::kTooMuch;
	CHECK(Judge(potion) == Givable::kTooMuch);
	potion.brew = DropRules::Made::kTold;
	potion.quest = true;
	CHECK(Judge(potion) == Givable::kQuest);

	// Two brews are told of by the one base form: what they do is what tells them apart, in the session and in a save.
	DroppedItem brew;
	brew.base = 0x10EA9;
	brew.count = 3;
	brew.made = { { 0x3EB15, 50.0f, 0, 0 } };
	auto weaker = brew;
	weaker.made[0].magnitude = 25.0f;
	CHECK(DropRules::SameItem(brew, brew));
	CHECK(!DropRules::SameItem(brew, weaker));
}

TEST("drop brewed: every place that looks for the placed thing looks for the brew's own form, and each one placed is counted")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) {
		std::ifstream     file{ *root / a_file, std::ios::binary };
		std::stringstream text;
		text << file.rdbuf();
		auto out = text.str();
		std::erase(out, '\r');
		return out;
	};
	const auto drops = read("src/game/DropSync.cpp");
	REQUIRE(!drops.empty());
	// Ref by the base it is told of finds no brew.
	for (const auto bad : { "Ref(it->second, drop->base)", "Ref(it->second, drop.base)", "Ref(back.copy, back.item.base)", "Ref(report.ref, report.item.base)", "BuryNow(ref, a_item.base",
			 "giving = a_item.base", ".base = drop->base, .count", "emplace_back(back.copy, back.item.base)" }) {
		CHECK(!drops.contains(bad));
	}
	const auto lost = drops.find("const bool bare = DropRules::LostMade(a_kept);");  // one that no longer says what it did is no empty potion
	REQUIRE(lost != std::string::npos);
	CHECK(drops.find("FormType::AlchemyItem", lost) < drops.find("returns.push_back(", lost));
	const auto things = read("src/game/MadeThings.cpp");
	const auto brew = things.substr((std::min)(things.find("AlchemyItem* Brew("), things.size()));
	CHECK(brew.find("i < (std::max)(a_count, 1u)") < brew.find("IncrementRef("));
	CHECK(!things.contains("DecrementRef("));  // a count too high keeps a form; one too low takes it from under somebody's potion
}

TEST("drop made: as words for the developer channel and the bot, and back")
{
	CHECK(MadeWords::Text(FROST) == "0003EAEB/20/0/3+0003EAEA/15.5/5/1");
	CHECK(MadeWords::Text({}) == "none");
	CHECK(MadeWords::Read(MadeWords::Text(FROST)) == FROST);
	for (const auto bad : { "", "none", "45D58", "1/2/3", "1/2/3/4+", "1/2/3/4/5", "0/2/3/4", "1/x/3/4", "1/2/3/4 1/2/3/4" }) {
		CHECK(!MadeWords::Read(bad));
	}
}

TEST("drop made: a save keeps what it does by its plugins' names, and an older version lets the item wait whole")
{
	bool       there = true;
	const auto find = [&](const DropRules::FormName& a_name) {
        return a_name.plugin == "Skyrim.esm" ? a_name.local : there && a_name.plugin == "Runes.esp" ? 0x06000000 | a_name.local : 0u;
	};
	DropRules::Kept own;
	own.item = MadeItem();
	own.waits = true;
	own.names = { DropRules::FormName{ "Skyrim.esm", own.item.base }, DropRules::MADE_ENCHANTMENT, { "Skyrim.esm", own.item.poison } };
	own.madeNames = { { "Skyrim.esm", FROST[0].effect }, { "Runes.esp", 0x801 } };
	DropRules::Kept plain;
	plain.item = Fancy(8);
	plain.names[0] = { "Skyrim.esm", plain.item.base };
	const std::vector both{ plain, own };
	const auto        names = DropRules::NamesToBytes(both);
	const auto        made = DropRules::MadeToBytes(both);

	const auto read = [&](std::span<const std::uint8_t> a_made) {
		auto back = DropRules::NamesFromBytes(names);
		DropRules::MadeFromBytes(a_made, back);
		for (std::size_t i = 0; i < back.size(); ++i) {  // as a load puts them together
			auto of = std::exchange(back[i].item.made, {});
			back[i].item = *Protocol::DropFromSave(Protocol::DropToSave(both[i].item));
			back[i].item.made = std::move(of);
		}
		return back;
	};
	auto back = read(made);
	REQUIRE(back.size() == 2);
	CHECK(back[0].item.made.empty());
	CHECK(DropRules::ComesBack(back[0], find));
	CHECK(DropRules::ComesBack(back[1], find));
	CHECK(back[1].item.enchantment == 0);
	REQUIRE(back[1].item.made.size() == 2);
	CHECK(back[1].item.made[0] == FROST[0]);
	CHECK((back[1].item.made[1] == MadePart{ 0x06000801, FROST[1].magnitude, FROST[1].area, FROST[1].duration }));
	there = false;  // the mod one of its effects is of is gone: it waits, and is written again as it was
	CHECK(!DropRules::ComesBack(back[1], find));
	CHECK(!DropRules::LostMade(back[1]));
	CHECK(DropRules::MadeToBytes(back) == made);
	there = true;
	CHECK(DropRules::ComesBack(back[1], find));

	auto old = DropRules::NamesFromBytes(names);  // a version, or a save, that has no such record
	const auto bare = [&](DropRules::Kept& a_kept) {  // what it did is lost: back without it, for no save will ever say it again
		a_kept.item.base = own.item.base;
		a_kept.item.charge = 40.0f;
		a_kept.item.enchantmentMax = 50;
		CHECK(DropRules::LostMade(a_kept));
		CHECK(DropRules::ComesBack(a_kept, find));
		CHECK(a_kept.item.base == own.item.base);
		CHECK(a_kept.item.enchantment == 0);
		CHECK(a_kept.item.enchantmentMax == 0);
		CHECK(a_kept.item.charge < 0.0f);
		CHECK(a_kept.item.made.empty());
	};
	bare(old[1]);
	CHECK(!DropRules::LostMade(old[0]));
	old[1].names[0] = { "Runes.esp", 0x802 };  // the item's own mod is gone too: it waits for that, and is still known to be bare then
	there = false;
	CHECK(!DropRules::ComesBack(old[1], find));
	CHECK(DropRules::LostMade(old[1]));
	there = true;
	CHECK(DropRules::ComesBack(old[1], find));
	for (std::size_t n = 0; n < made.size(); ++n) {  // cut short
		auto cut = read(std::span{ made }.first(n));
		CHECK(DropRules::ComesBack(cut[0], find));
		bare(cut[1]);
	}
	auto fewer = DropRules::NamesFromBytes(DropRules::NamesToBytes({ own }));  // not in one order with the names
	DropRules::MadeFromBytes(DropRules::MadeToBytes({ own, plain }), fewer);
	CHECK(fewer[0].item.made.empty());

	// A save outlives a version: whoever changes this raises DropSync::COSAVE_MADE_VERSION.
	DropRules::Kept one;
	one.item.made = { { 5, 1.5f, 2, 3 } };
	one.names[1] = DropRules::MADE_ENCHANTMENT;
	one.madeNames = { { "A", 0x0102 } };
	const std::vector<std::uint8_t> pinned{ static_cast<std::uint8_t>(MT::kReportDrop), 1, 0, 0, 0, 1, 1, 0, 'A', 2, 1, 0, 0, 0, 0, 0xC0, 0x3F, 2, 0, 0, 0, 3, 0, 0, 0 };
	CHECK(DropRules::MadeToBytes({ one }) == pinned);
}

// That code runs only in the game (the lane dropslope sees it there), so here it is held where it is written.
TEST("drop placing: one function for a save, for leaving and for copies, and it never asks for our player's place")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		const auto to = from == std::string::npos ? from : code.find("\n\t\t}\n", from);
		return to == std::string::npos ? std::string{} : code.substr(from, to - from);
	};
	const auto place = body("RE::TESObjectREFR* PlaceItem(");
	REQUIRE(!place.empty());
	CHECK(place.contains("CreateReferenceAtLocation(base, at,"));
	CHECK(place.contains("DropRules::HomeOf("));
	CHECK(!place.contains("PlaceObjectAtMe("));
	CHECK(!place.contains("player->GetPosition()"));
	const auto revert = code.find("void RevertCoSave()");
	REQUIRE(revert != std::string::npos);
	CHECK(code.substr(revert, code.find("\n\t}\n", revert) - revert).contains("loadedOwed.clear()"));  // one save's items never come with another
	const auto tend = body("void TendGraveyard(");
	CHECK(tend.contains("LetGoOfWorld(ref)"));  // else each save far away leaves one more in every later save
	CHECK(tend.find("LetGoOfWorld(ref)") < tend.find("EngineDelete::Delete("));
	const auto dress = body("void Dress(RE::ExtraDataList& extra");
	const auto can = dress.find("!MadeThings::Can(a_item)");
	CHECK(can < dress.find("MadeThings::Make("));  // never one this game's plugins don't have: the item is kept whole instead
	CHECK(dress.find("throw", can) < dress.find("MadeThings::Make("));
	const auto save = body("void PlaceForSave()");
	const auto leave = body("void TendReturns()");
	CHECK(save.contains("PlaceItem(item, "));
	CHECK(save.contains("owed.push_back(item)"));
	CHECK(!save.contains("GiveToPack("));  // a save never changes the pack
	CHECK(leave.contains("PlaceItem(back.item)"));
	CHECK(leave.contains("GiveToPack(back.item)"));
	// What comes back in neither way is kept in our saves, and so is one that failed three times.
	const auto pack = leave.find("GiveToPack(back.item)");
	const auto keep = leave.find("KeepWhole(back.item)");
	REQUIRE(keep != std::string::npos);
	CHECK(pack < keep);
	CHECK(leave.find("KeepWhole(back.item)", leave.find("catch (")) != std::string::npos);
	const auto give = body("bool GiveToPack(");
	CHECK(give.contains("DropRules::PackWayOf("));
	CHECK(give.contains("AddObjectToContainer("));
	CHECK(give.contains("|| !owner"));                  // from someone this game lacks: never our player's own
	CHECK(!give.contains("owner ? owner :"));
	// Handed over, it is given whatever fails after: a count that throws would have it given again.
	const auto handed = give.find("PickUpObject(ref");
	REQUIRE(handed != std::string::npos);
	const auto counted = give.find("CountOf(base)", handed);
	REQUIRE(counted != std::string::npos);
	CHECK(give.rfind("Quietly(", counted) > handed);
	CHECK(give.rfind("Quietly(", counted) != std::string::npos);
	CHECK(give.contains("DropRules::WasGiven("));
	CHECK(code.contains("Keep KeepWhole(DroppedItem& a_item) noexcept"));
	// Nothing in the loop can cost the others theirs: the room for all is there before the first is taken.
	CHECK(leave.find("waiting.reserve(") < leave.find("std::exchange(returns"));
	CHECK(leave.contains("Quietly([&] { logs::error("));
	const auto write = code.substr(code.find("void WriteOwed("), code.find("void ReadOwed(") - code.find("void WriteOwed("));
	CHECK(write.contains("auto items = waiting;"));       // in every save until it comes back
	CHECK(write.contains(": returns)"));                  // ... and what is on its way back and not there yet
	CHECK(write.contains("COSAVE_OWED, COSAVE_OWED_VERSION"));
	CHECK(write.contains("COSAVE_NAMES, COSAVE_NAMES_VERSION"));
	CHECK(write.find("COSAVE_MADE, COSAVE_MADE_VERSION") > write.find("COSAVE_NAMES, COSAVE_NAMES_VERSION"));  // read into the names
	CHECK(write.contains("COSAVE_MADE, COSAVE_MADE_VERSION"));
	const auto load = code.substr(code.find("void AfterLoad("), code.find("void NewGame()") - code.find("void AfterLoad("));
	CHECK(load.contains("waiting.clear()"));  // another save's
	CHECK(load.contains("DropRules::ComesBack("));
	CHECK(load.contains("DropRules::LostMade("));
	CHECK(leave.find("\"drops.bare\"") > leave.find("record.Unmade(back.session, back.item.nonce)"));  // said once it is back
	CHECK(code.substr(revert, code.find("\n\t}\n", revert) - revert).contains("loadedNames.clear()"));
}

// The state's lock is a plain mutex: taken again by the thread that holds it, it throws, and what asked is left undone. Seen in
// the game with a lane's own command; a player's way would lose what it was doing the same.
TEST("drops: nobody who holds the state's lock takes it again, nor calls one who does")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	constexpr std::string_view LOCK = "guard{ stateLock }";
	const auto count = [&](std::string_view a_text) {
		std::size_t n = 0;
		for (auto at = a_text.find(LOCK); at != std::string_view::npos; at = a_text.find(LOCK, at + 1)) {
			++n;
		}
		return n;
	};
	struct Holder
	{
		std::string name, body;
	};
	std::vector<Holder> holders;
	std::size_t         seen = 0;
	for (auto at = code.find("\n\t{\n"); at != std::string::npos; at = code.find("\n\t{\n", at + 1)) {
		const auto line = code.rfind('\n', at - 1) + 1;
		const auto head = code.substr(line, at - line);
		const auto open = head.find('(');
		const auto end = code.find("\n\t}\n", at);
		if (open == std::string::npos || end == std::string::npos) {
			continue;  // a namespace, not a function
		}
		const auto name = head.find_last_of(" \t*&", open) + 1;
		const auto body = code.substr(at + 3, end - at - 3);
		if (const auto n = count(body)) {
			seen += n;
			holders.push_back({ head.substr(name, open - name), body });
		}
	}
	CHECK(holders.size() > 10);
	CHECK(seen == count(code));  // every place that takes it was looked at
	std::size_t named = 0;
	for (auto at = code.find("stateLock"); at != std::string::npos; at = code.find("stateLock", at + 1)) {
		++named;
	}
	CHECK(named == seen + 1);  // its declaration, and no other way of taking it that this does not know
	for (const auto& holder : holders) {
		if (count(holder.body) != 1) {
			Test::Fail(__FILE__, __LINE__, holder.name + " takes it twice");
		}
		// Named anywhere else in the file it is called by us: by a holder, or by a helper that a holder may call.
		std::size_t calls = 0;
		for (auto at = code.find(holder.name + "("); at != std::string::npos; at = code.find(holder.name + "(", at + 1)) {
			const auto before = code[at - 1];
			const bool another = std::isalnum(static_cast<unsigned char>(before)) || before == '_' || before == '.' || before == '>' ||
			                     (before == ':' && !code.substr(0, at).ends_with("DropSync::"));  // of something else
			calls += another ? 0 : 1;
		}
		// NewGame lets go before it calls AfterLoad.
		if (calls != (holder.name == "AfterLoad" ? 2u : 1u)) {
			Test::Fail(__FILE__, __LINE__, std::format("{} takes it, and is named {} times", holder.name, calls));
		}
	}
}

// ---- whole across saves (docs/DESIGN.md "Whole across saves"): until a save of the taker's holds an item, its owner has it ----

namespace
{
	constexpr std::uint64_t BOOK = 77;

	// Player 1's item of a_nonce, lying there, taken by player 2.
	std::uint32_t Given(DropStore& a_store, std::uint64_t a_nonce)
	{
		const auto id = a_store.Add(1, Item(a_nonce)).drop->dropId;
		(void)a_store.Confirm(1, id);
		(void)a_store.Take(2, id);
		return id;
	}

	std::vector<std::uint32_t> Ids(const std::vector<DroppedItem>& a_drops)
	{
		std::vector<std::uint32_t> ids;
		for (const auto& drop : a_drops) {
			ids.push_back(drop.dropId);
		}
		return ids;
	}
	using IdList = std::vector<std::uint32_t>;

	std::vector<std::vector<std::uint8_t>> OfType(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == a_type) {
				out.push_back(packet);
			}
		}
		return out;
	}
}

TEST("store: an owner is lent what others took and no save of theirs holds; one saved is lent no more, and its owner is told once")
{
	DropStore  store;
	const auto a = Given(store, 11);
	const auto b = Given(store, 12);
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12 }, {} }, BOOK).lent) == IdList{ a, b }));
	CHECK((store.Saved(3, { a }).empty()));  // not theirs to say
	CHECK((store.Saved(2, { a, 999 }) == std::map<std::uint32_t, IdList>{ { 1, { a } } }));
	CHECK((store.Saved(2, { a }).empty()));
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12 }, {} }, BOOK).lent) == IdList{ b }));
	// Its owner's world has b again: nothing to lend.
	CHECK((store.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK).lent.empty()));
}

TEST("store: a take undone lies there again while its owner is in; once they left with it, it is theirs; once a save held it, the taker's")
{
	{
		DropStore  store;
		const auto id = Given(store, 11);
		(void)store.Saved(2, { id });
		const auto back = store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK);  // an older save
		CHECK((Ids(back.returned) == IdList{ id }));
		CHECK(back.yours.empty());
	}
	{
		DropStore  store;
		const auto id = Given(store, 11);
		CHECK(store.Left(1).empty());  // lent: their game took it back with them
		const auto back = store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK);
		CHECK(back.returned.empty());
		CHECK(back.yours.empty());
		CHECK(store.TakerOf(id) == 1);
		// Their world lacks it after all (a game that crashed, a save made while it was out): it lies there again.
		CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK).returned) == IdList{ id }));
	}
	{
		DropStore  store;
		const auto id = Given(store, 11);
		(void)store.Saved(2, { id });
		(void)store.Left(1);
		const auto back = store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK);
		CHECK(back.returned.empty());  // it would lie there with nobody to have it as the session ends
		CHECK((Ids(back.yours) == IdList{ id }));
		CHECK(store.TakerOf(id) == 2);
		CHECK((Ids(store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK).yours) == IdList{ id }));  // loaded again before it heard
		CHECK((store.Reconcile(2, DropRecord{ BOOK, {}, { id } }, BOOK).yours.empty()));
		// Its owner is in again, their world without it: a take undone now lies there.
		(void)store.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK);
		CHECK((Ids(store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK).returned) == IdList{ id }));
	}
	{
		DropStore  store;
		const auto id = Given(store, 11);
		CHECK((store.Reconcile(1, DropRecord{ BOOK, {}, {} }, BOOK).dupRisk == 1));  // its owner loaded a save from before the drop
		const auto back = store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK);
		CHECK(back.returned.empty());  // they have it already
		CHECK(back.yours.empty());
		CHECK(store.TakerOf(id) == 1);
	}
	{
		DropStore  store;
		const auto id = Given(store, 11);
		(void)store.Left(1);
		CHECK(store.GiveBack(2, id).empty());  // the owner took it back with them
		CHECK(store.LyingCount() == 0);
	}
}

TEST("record: the takes a save holds are those in it as it was written or loaded, whatever was taken since")
{
	Record record;
	record.Bind(BOOK);
	record.Took(5);
	CHECK(record.SavedTakes().empty());
	const auto bytes = record.Save();
	const auto written = record.Unsaved();
	CHECK(record.SavedTakes().empty());  // the save is not on the disk yet
	record.Took(6);
	record.MarkSaved(written);
	CHECK((record.SavedTakes() == IdList{ 5 }));
	record.Bind(0);  // the connection broke: 6 is in no save still
	CHECK(record.SavedTakes().empty());
	record.Bind(BOOK);
	CHECK((record.SavedTakes() == IdList{ 5 }));
	record.Untook(6);
	record.Took(6);
	CHECK((record.SavedTakes() == IdList{ 5 }));
	REQUIRE(record.Load(bytes));
	record.Bind(BOOK);
	CHECK((record.SavedTakes() == IdList{ 5 }));
}

TEST("lent: a save of ours holds what friends took of ours until theirs does; the server's list replaces what we had")
{
	DropRules::Lying       lying;
	DropRules::Unconfirmed unconfirmed;
	DropRules::Pledges     lent;
	Record                 record;
	record.Bind(BOOK);
	record.Made(11);
	record.Made(12);
	lent.Lent(Numbered(Item(11), 1, 5));
	lent.Lent(Numbered(Item(12), 2, 5));
	lent.Lent(Numbered(Item(13), 3, 5));  // a load gave it back to our world: the save has it as it is
	CHECK((Ids(DropRules::InSave(true, record, lying, unconfirmed, 5, lent)) == IdList{ 1, 2 }));
	CHECK(DropRules::InSave(false, record, lying, unconfirmed, 5, lent).empty());
	lent.Settled(1);
	CHECK((Ids(DropRules::InSave(true, record, lying, unconfirmed, 5, lent)) == IdList{ 2 }));
	lying.Placed(Numbered(Item(12), 2, 5));  // heard lying there again: once
	CHECK((Ids(DropRules::InSave(true, record, lying, unconfirmed, 5, lent)) == IdList{ 2 }));
	lent.Listed(DropList{ false, { Numbered(Item(11), 1, 5) } });
	CHECK(lent.All().contains(2));  // until the last packet
	lent.Listed(DropList{ true, { Numbered(Item(14), 4, 5) } });
	CHECK(lent.Size() == 2);
	CHECK(lent.All().contains(1));
	CHECK(lent.All().contains(4));
}

TEST("server: a taker's save lets the owner go of it; a load from before the take puts it into the taker's world once the owner has left")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	const auto told = OfType(f.fake->TakeThrough(2, Type(MT::kDropBook)), MT::kDropBook);
	REQUIRE(told.size() == 1);
	const auto book = Protocol::DecodeDropBook(told[0]);
	REQUIRE(book);
	f.fake->Deliver(1, Protocol::Encode(Item(71), MT::kReportDrop));
	const auto id = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
	f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
	f.fake->Deliver(2, Claim(id, DropClaim::kTake));
	(void)f.fake->TakeThrough(2, Type(MT::kDropGone));

	f.fake->Deliver(1, Protocol::Encode(DropRecord{ book->id, { 71 }, {} }));
	auto lent = OfType(f.fake->TakeThrough(1, Type(MT::kDropsLent)), MT::kDropsLent);
	REQUIRE(lent.size() == 1);
	CHECK((Ids(Protocol::DecodeDropList(lent[0])->drops) == IdList{ id }));

	f.fake->FailSend(1, Type(MT::kDropsSaved));  // the owner could not be told: the taker's next save says it again
	f.fake->Deliver(2, Protocol::Encode(Protocol::DropsSaved{ { id } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::DropsSaved{ { id } }));
	const auto saved = OfType(f.fake->TakeThrough(1, Type(MT::kDropsSaved)), MT::kDropsSaved);
	REQUIRE(saved.size() == 1);
	CHECK((*Protocol::DecodeDropsSaved(saved[0]) == Protocol::DropsSaved{ { id } }));

	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, Protocol::Encode(DropRecord{ book->id, {}, {} }));
	const auto packets = f.fake->TakeThrough(2, Type(MT::kDropList));
	CHECK(PlacedIn(packets).empty());
	const auto yours = OfType(packets, MT::kDropYours);
	REQUIRE(yours.size() == 1);
	CHECK(Protocol::DecodeDroppedItem(yours[0])->dropId == id);
}

TEST("server: the drops' book is another each time it is emptied, though the server runs on: a record of the one before says nothing")
{
	Fixture    f;
	const auto bookOf = [&](std::uint8_t a_peer) {
		const auto told = OfType(f.fake->TakeThrough(a_peer, Type(MT::kDropBook)), MT::kDropBook);
		const auto book = told.empty() ? std::nullopt : Protocol::DecodeDropBook(told.back());
		return book ? book->id : 0;
	};
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	REQUIRE(ada);
	const auto first = bookOf(1);
	CHECK(first != 0);
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(bo);
	CHECK(bookOf(2) == first);
	f.fake->Drop(1);
	f.fake->Drop(2);
	REQUIRE(f.fake->Settle());
	const auto again = f.Join(3, Fixture::MakeHello("Ada"));
	REQUIRE(again);
	CHECK(again->sessionId == ada->sessionId);
	const auto second = bookOf(3);
	CHECK(second != 0);
	CHECK(second != first);
}

TEST("drop wire: the four messages of items whole across saves read back, cut short they don't, and they are the world's")
{
	static_assert(Type(MT::kDropBook) == 232 && Type(MT::kDropsSaved) == 233 && Type(MT::kDropsLent) == 234 && Type(MT::kDropYours) == 235);
	const Protocol::DropBook   book{ 0x1122334455667788ull };
	const Protocol::DropsSaved saved{ { 1, 7, 0xFFFFFFFF } };
	CHECK(Protocol::DecodeDropBook(Protocol::Encode(book)) == book);
	CHECK((!Protocol::DecodeDropBook(Protocol::Encode(Protocol::DropBook{}))));
	CHECK(Protocol::DecodeDropsSaved(Protocol::Encode(saved)) == saved);
	const auto lent = Protocol::DropLists({ Numbered(Fancy(5), 3, 1) }, MT::kDropsLent);
	REQUIRE(lent.size() == 1);
	CHECK(Protocol::PeekType(lent[0]) == MT::kDropsLent);
	REQUIRE(Protocol::DecodeDropList(lent[0]));
	const auto yours = Protocol::Encode(Numbered(Fancy(5), 3, 1), MT::kDropYours);
	REQUIRE(Protocol::DecodeDroppedItem(yours));
	for (const auto& packet : { Protocol::Encode(book), Protocol::Encode(saved), lent[0], yours }) {
		for (std::size_t n = 0; n < packet.size(); ++n) {
			const std::span part{ packet.data(), n };
			CHECK((!Protocol::DecodeDropBook(part) && !Protocol::DecodeDropsSaved(part) && !Protocol::DecodeDropList(part) && !Protocol::DecodeDroppedItem(part)));
		}
	}
	CHECK(FormTranslate::CarriesForms(MT::kDropsLent));
	CHECK(FormTranslate::CarriesForms(MT::kDropYours));
	CHECK(!FormTranslate::CarriesForms(MT::kDropBook));
	CHECK(!FormTranslate::CarriesForms(MT::kDropsSaved));
}

TEST("drops whole, the game side: a take under way is settled as we leave, and ours with others goes back with us")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		const auto tabs = a_head.substr(0, a_head.find_first_not_of('\t'));
		const auto to = from == std::string::npos ? from : code.find(std::format("\n{}}}\n", tabs), from);
		return to == std::string::npos ? std::string{} : code.substr(from, to - from);
	};
	const auto clear = body("		void LeaveSession()");
	CHECK(body("	void Clear()").contains("LeaveSession()"));
	CHECK(clear.find("FinishGrants(") < clear.find("record.Bind(0)"));
	CHECK(clear.contains("GiveOursBack("));
	CHECK(body("	void BeforeSave(").contains("FinishGrants("));
	CHECK(body("		void GiveOursBack()").contains("lent.All()"));
	CHECK(body("	void WriteCoSave(").contains("saves.Written(record.Unsaved()"));
	CHECK(!body("	void WriteCoSave(").contains("savedDue"));
	CHECK(body("		void TendSaves(").contains("record.MarkSaved("));
	// Every give-back keeps an item of ours until it lies there again.
	std::size_t claims = 0;
	for (auto at = code.find("DropClaim::kGiveBack"); at != std::string::npos; at = code.find("DropClaim::kGiveBack", at + 1)) {
		++claims;
	}
	CHECK(claims == 1);
	CHECK(body("		void GiveBack(").contains("lent.GivenBack("));
	CHECK(body("	void Yours(").contains("record.HasTaken("));
	CHECK(body("	void Yours(").contains("returns.push_back("));  // the way that keeps one whole in our saves when it can't come back now
}

// A load can fail and leave our player in the world they were in: the save needs a mod this game lacks, and they answer No
// (+618970 says so before it touches that world, or SKSE's revert is called). What the drops keep is still that world's.
TEST("drops: a load that failed leaves the record of the world our player is still in, or items would be lost and doubled")
{
	constexpr std::uint64_t S = 77;
	// Ours (nonce 10) lies in the session, and we took a friend's (nonce 20): what each record brings about.
	const auto told = [](bool a_wiped) {
		DropStore         store;
		DropRules::Record record;
		record.Bind(S);
		const auto ours = store.Add(1, Item(10)).drop->dropId;
		record.Made(10);
		CHECK(store.Confirm(1, ours));
		const auto theirs = store.Add(2, Item(20)).drop->dropId;
		CHECK(store.Confirm(2, theirs));
		CHECK(store.Take(1, theirs));
		record.Took(theirs);
		if (a_wiped) {
			record.Clear();
			record.Bind(S);
		}
		const auto result = store.Reconcile(1, record.ForSession(), S);
		return std::pair{ result.withdrawn.size(), result.returned.size() };
	};
	CHECK((told(false) == std::pair<std::size_t, std::size_t>{ 0, 0 }));
	CHECK((told(true) == std::pair<std::size_t, std::size_t>{ 1, 1 }));  // ours gone for everyone, and the friend's lying there beside the one we have

	// That code runs only in the game, so here it is held where it is written.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("DropSync::AfterLoad(a_worked);"));
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto from = code.find("void AfterLoad(");
	REQUIRE(from != std::string::npos);
	const auto body = code.substr(from, code.find("\n\t}\n", from) - from);
	const auto failed = body.find("if (!a_worked) {");
	const auto back = body.find("return;", failed == std::string::npos ? 0 : failed);
	const auto close = body.find("\n\t\t}\n", failed == std::string::npos ? 0 : failed);
	CHECK((failed != std::string::npos && back != std::string::npos && back < close));
	// Before that return nothing goes but what was read for the save.
	const auto before = body.substr(0, back == std::string::npos ? 0 : back);
	std::size_t emptied = 0;
	for (const std::string_view word : { ".clear()", ".Clear()", ".reset()" }) {
		for (auto at = before.find(word); at != std::string::npos; at = before.find(word, at + 1)) {
			const auto name = before.find_last_of(" \t\n", at) + 1;
			++emptied;
			CHECK(before.substr(name, at - name).starts_with("loaded"));
		}
	}
	CHECK(emptied == 4);
	CHECK(!before.contains("waiting"));  // what our saves keep whole goes on being kept
	CHECK(!before.contains("exchange("));
	CHECK(!before.contains("++worldNonce"));
}

// ---- handing back, a full book, and word of a save that comes before its world ----

TEST("store: an item handed back to who dropped it is lent no more, straight or by way of a third")
{
	// Ada drops, Bo takes, Bo drops, Ada takes it back, and nobody has saved.
	DropStore  store;
	const auto first = Given(store, 11);
	const auto back = store.Add(2, Item(21)).drop->dropId;
	(void)store.Confirm(2, back);
	(void)store.Take(1, back);
	const DropRecord ada{ BOOK, { 11 }, { back } };
	CHECK((store.Reconcile(1, ada, BOOK).lent.empty()));
	CHECK((store.TakenBack(back) == IdList{ first }));
	// Bo loads a save from before the take: it is with Ada, so it does not lie there again.
	CHECK((store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK).returned.empty()));

	DropStore  round;
	const auto one = Given(round, 11);
	const auto two = round.Add(2, Item(21)).drop->dropId;
	(void)round.Confirm(2, two);
	(void)round.Take(3, two);
	const auto three = round.Add(3, Item(31)).drop->dropId;
	(void)round.Confirm(3, three);
	(void)round.Take(1, three);
	CHECK((round.TakenBack(three) == IdList{ one }));
	CHECK((round.Reconcile(1, DropRecord{ BOOK, { 11 }, { three } }, BOOK).lent.empty()));
	CHECK((Ids(round.Reconcile(2, DropRecord{ BOOK, { 21 }, { one } }, BOOK).lent) == IdList{ two }));  // Bo's own word stands
}

TEST("store: what is handed back and given up again is lent again, and another item, or less of it, is not it")
{
	{
		DropStore  store;
		const auto first = Given(store, 11);
		const auto back = store.Add(2, Item(21)).drop->dropId;
		(void)store.Confirm(2, back);
		(void)store.Take(1, back);
		CHECK((Ids(store.GiveBack(1, back)) == IdList{ back }));  // Ada's game could not pick it up
		CHECK(store.TakenBack(back).empty());
		CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK).lent) == IdList{ first }));
	}
	{
		// Ada's older save: Bo's drop lies there again, and hers is lent as before.
		DropStore  store;
		const auto first = Given(store, 11);
		const auto back = store.Add(2, Item(21)).drop->dropId;
		(void)store.Confirm(2, back);
		(void)store.Take(1, back);
		const auto told = store.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK);
		CHECK((Ids(told.lent) == IdList{ first }));
		CHECK((Ids(told.returned) == IdList{ back }));
	}
	const auto handed = [](auto a_change) {
		DropStore store;
		auto      mine = Item(11);
		mine.count = 5;
		const auto id = store.Add(1, mine).drop->dropId;
		(void)store.Confirm(1, id);
		(void)store.Take(2, id);
		auto theirs = Item(21);
		theirs.count = 5;
		a_change(theirs);
		const auto back = store.Add(2, theirs).drop->dropId;
		(void)store.Confirm(2, back);
		(void)store.Take(1, back);
		return store.TakenBack(back).size();
	};
	CHECK(handed([](DroppedItem&) {}) == 1);
	CHECK(handed([](DroppedItem& a_item) { a_item.count = 7; }) == 1);  // with some of Bo's own
	CHECK(handed([](DroppedItem& a_item) { a_item.charge = 3.0f; }) == 1);  // used meanwhile
	CHECK(handed([](DroppedItem& a_item) { a_item.count = 4; }) == 0);
	CHECK(handed([](DroppedItem& a_item) { a_item.base += 1; }) == 0);
	CHECK(handed([](DroppedItem& a_item) { a_item.health = 1.5f; }) == 0);
	CHECK(handed([](DroppedItem& a_item) { a_item.name = "Dawn"; }) == 0);
}

TEST("store: each take back ends one loan: two given and one handed back leave one lent")
{
	DropStore  store;
	const auto first = Given(store, 11);
	const auto second = Given(store, 12);
	const auto back = store.Add(2, Item(21)).drop->dropId;
	(void)store.Confirm(2, back);
	(void)store.Take(1, back);
	CHECK((store.TakenBack(back) == IdList{ second }));
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12 }, { back } }, BOOK).lent) == IdList{ first }));
}

TEST("store: a full book forgets takes that a save holds before one that is only lent")
{
	DropStore  store{ DropStore::Limits{ .lying = 8, .taken = 2, .perOwner = 8 } };
	const auto lent = Given(store, 11);
	const auto kept = Given(store, 12);
	(void)store.Saved(2, { kept });
	const auto third = Given(store, 13);
	CHECK(store.TakerOf(kept) == 0);
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12, 13 }, {} }, BOOK).lent) == IdList{ lent, third }));
	const auto fourth = Given(store, 14);  // nothing but lent ones: the oldest
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12, 13, 14 }, {} }, BOOK).lent) == IdList{ third, fourth }));
}

TEST("server: an item handed back ends the loan in its owner's game, at once")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto hand = [&](PeerId a_from, PeerId a_to, std::uint64_t a_nonce) {
		f.fake->Deliver(a_from, Protocol::Encode(Item(a_nonce), MT::kReportDrop));
		const auto id = PlacedIn(f.fake->TakeThrough(a_from, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(a_from, Claim(id, DropClaim::kPlaced));
		f.fake->Deliver(a_to, Claim(id, DropClaim::kTake));
		REQUIRE(f.fake->Settle());
		return id;
	};
	const auto first = hand(1, 2, 71);
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	(void)hand(2, 1, 72);
	const auto told = OfType(f.fake->Take(1), MT::kDropsSaved);
	REQUIRE(told.size() == 1);
	CHECK((*Protocol::DecodeDropsSaved(told[0]) == Protocol::DropsSaved{ { first } }));
}

TEST("drop made: the server passes it on as it came, and one handed back ends its owner's loan only if it does the same")
{
	for (const bool same : { true, false }) {
		Fixture f;
		REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
		REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
		f.fake->Deliver(1, Protocol::Encode(MadeItem(), MT::kReportDrop));
		const auto id = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
		CHECK(PlacedIn(f.fake->TakeThrough(2, Type(MT::kDropPlaced))).at(0).made == FROST);
		f.fake->Deliver(2, Claim(id, DropClaim::kTake));
		(void)f.fake->TakeThrough(2, Type(MT::kDropGone));

		auto back = MadeItem();
		back.nonce = 8;
		back.charge = 1.0f;  // used meanwhile
		if (!same) {
			back.made[0].magnitude = 21.0f;
		}
		f.fake->Deliver(2, Protocol::Encode(back, MT::kReportDrop));
		const auto handed = PlacedIn(f.fake->TakeThrough(2, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(2, Claim(handed, DropClaim::kPlaced));
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(1);
		f.fake->Deliver(1, Claim(handed, DropClaim::kTake));
		REQUIRE(f.fake->Settle());
		const auto ended = OfType(f.fake->Take(1), MT::kDropsSaved);
		CHECK(ended.size() == (same ? 1u : 0u));
	}
}

TEST("server: word of a save waits for the record sent before it, held back by its budget")
{
	Fixture    f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto told = OfType(f.fake->TakeThrough(2, Type(MT::kDropBook)), MT::kDropBook);
	REQUIRE(told.size() == 1);
	const auto book = Protocol::DecodeDropBook(told[0])->id;
	f.fake->Deliver(1, Protocol::Encode(Item(71), MT::kReportDrop));
	const auto id = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
	f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
	f.fake->Deliver(2, Claim(id, DropClaim::kTake));
	(void)f.fake->TakeThrough(2, Type(MT::kDropGone));
	for (int i = 0; i < 4; ++i) {  // Bo's budget for records
		f.fake->Deliver(2, Protocol::Encode(DropRecord{ book, {}, { id } }));
	}
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Protocol::Encode(DropRecord{ book, {}, {} }));  // an older save of Bo's: held back
	f.fake->Deliver(2, Protocol::Encode(Protocol::DropsSaved{ { id } }));
	const auto packets = f.fake->TakeThrough(1, Type(MT::kDropPlaced));  // the record's turn: it lies there again
	CHECK(OfType(packets, MT::kDropsSaved).empty());
	CHECK((Ids(PlacedIn(packets)) == IdList{ id }));
}

TEST("lent: one of ours we could not pick up is in our saves until it lies there again, whatever the server lists; a load ends it")
{
	DropRules::Lying       lying;
	DropRules::Unconfirmed unconfirmed;
	DropRules::Pledges     lent;
	Record                 record;
	record.Bind(BOOK);
	record.Made(11);
	lent.GivenBack(Numbered(Item(11), 1, 5));
	CHECK((Ids(DropRules::InSave(true, record, lying, unconfirmed, 5, lent)) == IdList{ 1 }));
	lent.Listed(DropList{ true, { Numbered(Item(12), 2, 5) } });
	CHECK(lent.Size() == 2);
	auto loaded = lent;
	loaded.FromLoad();
	CHECK(loaded.Size() == 1);
	CHECK(loaded.All().contains(2));
	lent.Settled(1);
	lent.Listed(DropList{ true, {} });
	CHECK(lent.Size() == 0);
}

TEST("save watch: a save counts once its file is there and new, never by its co-save, and not at all after the limit")
{
	using Watch = SaveWatch<int>;
	Watch                               watch;
	const auto                          t0 = Watch::Clock::now();
	std::map<std::string, std::int64_t> disk{ { "old.ess", 5 } };
	const auto                          stamp = [&](const std::string& a_file) { return disk.contains(a_file) ? Watch::Stamp{ disk[a_file] } : std::nullopt; };
	const auto                          save = [&](const std::string& a_file, int a_what) {
        watch.Begin(a_file, stamp(a_file));
        watch.Written(a_what, t0);
	};
	const auto check = [&](std::chrono::milliseconds a_after) { return watch.Check(t0 + a_after, stamp); };
	using List = std::vector<int>;

	save("new.ess", 1);
	save("old.ess", 2);
	CHECK(check(1s).empty());
	disk["new.ess"] = 9;
	CHECK((check(2s) == List{ 1 }));
	CHECK(check(3s).empty());  // the old file under that name is not the save
	disk["old.ess"] = 10;
	CHECK((check(4s) == List{ 2 }));
	CHECK(watch.Waiting() == 0);

	save("disk full.ess", 3);
	CHECK(check(29s).empty());
	CHECK(check(30s).empty());
	CHECK(watch.Failed() == 1);
	disk["disk full.ess"] = 11;
	CHECK(check(31s).empty());

	// Two under one name, the second made before the first is written: each needs a file of its own.
	save("quick.ess", 4);
	save("quick.ess", 5);
	disk["quick.ess"] = 20;
	CHECK((check(1s) == List{ 4 }));
	CHECK(check(2s).empty());
	disk["quick.ess"] = 21;
	CHECK((check(3s) == List{ 5 }));

	watch.Begin("refused.ess", std::nullopt);  // the game said no after kSaveGame: no co-save
	save("next.ess", 6);
	disk["refused.ess"] = disk["next.ess"] = 30;
	CHECK((check(1s) == List{ 6 }));

	save("other world.ess", 7);
	watch.Clear();
	disk["other world.ess"] = 31;
	CHECK(check(1s).empty());
}

// ---- the last rare ways of an item handed back ----

TEST("server: a take back that could not be done lends the item again, and its owner's game hears it")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto hand = [&](PeerId a_from, PeerId a_to, std::uint64_t a_nonce) {
		f.fake->Deliver(a_from, Protocol::Encode(Item(a_nonce), MT::kReportDrop));
		const auto id = PlacedIn(f.fake->TakeThrough(a_from, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(a_from, Claim(id, DropClaim::kPlaced));
		f.fake->Deliver(a_to, Claim(id, DropClaim::kTake));
		REQUIRE(f.fake->Settle());
		return id;
	};
	const auto first = hand(1, 2, 71);
	(void)f.fake->Take(2);
	const auto back = hand(2, 1, 72);
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Claim(back, DropClaim::kGiveBack));
	REQUIRE(f.fake->Settle());
	const auto told = OfType(f.fake->Take(1), MT::kDropsLent);
	REQUIRE(told.size() == 1);
	const auto lent = Protocol::DecodeDropList(told[0]);
	REQUIRE(lent);
	CHECK(lent->last);
	CHECK((Ids(lent->drops) == IdList{ first }));
	CHECK(OfType(f.fake->Take(2), MT::kDropsLent).empty());

	// A give-back that ends no loan says nothing of any.
	const auto other = hand(1, 2, 73);
	(void)f.fake->Take(2);
	f.fake->Deliver(2, Claim(other, DropClaim::kGiveBack));
	REQUIRE(f.fake->Settle());
	CHECK(OfType(f.fake->Take(1), MT::kDropsLent).empty());
	CHECK(OfType(f.fake->Take(2), MT::kDropsLent).empty());
}

TEST("store: an item handed back is in its owner's world by the drop it came back with, whatever its first taker loads")
{
	DropStore  store;
	const auto first = Given(store, 11);
	const auto back = store.Add(2, Item(21)).drop->dropId;
	(void)store.Confirm(2, back);
	(void)store.Take(1, back);
	// Bo loads a save from before the first take, then Ada one made after the take back.
	CHECK(store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK).returned.empty());
	auto older = store;
	const auto told = store.Reconcile(1, DropRecord{ BOOK, { 11 }, { back } }, BOOK);
	CHECK(told.returned.empty());
	CHECK(told.lent.empty());
	CHECK(store.LyingCount() == 0);
	// One of hers from before the take back lacks it: it lies there once.
	CHECK((Ids(older.Reconcile(1, DropRecord{ BOOK, { 11 }, {} }, BOOK).returned) == IdList{ first }));
	CHECK(older.LyingCount() == 1);
}

TEST("store: an item handed back and put into its owner's world again, its last dropper gone, is not lent as well")
{
	DropStore  store;
	const auto first = Given(store, 11);
	const auto second = Given(store, 12);
	const auto back = store.Add(2, Item(21)).drop->dropId;
	(void)store.Confirm(2, back);
	(void)store.Take(1, back);
	(void)store.Saved(1, { back });
	(void)store.Left(2);
	const auto told = store.Reconcile(1, DropRecord{ BOOK, { 11, 12 }, {} }, BOOK);  // Ada's save from before the take back
	CHECK((Ids(told.yours) == IdList{ back }));
	CHECK((Ids(told.lent) == IdList{ first }));  // of the two alike, one came back
	CHECK((Ids(store.Reconcile(1, DropRecord{ BOOK, { 11, 12 }, { back } }, BOOK).lent) == IdList{ first }));
	(void)second;
}

// ---- a lost connection ----

TEST("server: a take back that fails after the friend has left is lent again, and its owner has it once they leave")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 0xB0)));
	const auto hand = [&](PeerId a_from, PeerId a_to, std::uint64_t a_nonce) {
		f.fake->Deliver(a_from, Protocol::Encode(Item(a_nonce), MT::kReportDrop));
		const auto id = PlacedIn(f.fake->TakeThrough(a_from, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(a_from, Claim(id, DropClaim::kPlaced));
		f.fake->Deliver(a_to, Claim(id, DropClaim::kTake));
		REQUIRE(f.fake->Settle());
		return id;
	};
	const auto first = hand(1, 2, 71);
	(void)f.fake->Take(2);
	const auto back = hand(2, 1, 72);
	f.fake->Drop(2);  // Bo's game fell over, unsaved
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	f.fake->Deliver(1, Claim(back, DropClaim::kGiveBack));
	REQUIRE(f.fake->Settle());
	const auto told = OfType(f.fake->Take(1), MT::kDropsLent);
	REQUIRE(told.size() == 1);
	CHECK((Ids(Protocol::DecodeDropList(told[0])->drops) == IdList{ first }));

	DropStore  store;
	const auto one = Given(store, 11);
	const auto two = store.Add(2, Item(21)).drop->dropId;
	(void)store.Confirm(2, two);
	(void)store.Take(1, two);
	(void)store.Left(2);
	CHECK(store.GiveBack(1, two).empty());
	CHECK((Ids(store.LentBy(1)) == IdList{ one }));
	(void)store.Left(1);  // Ada's game takes it back into her world
	CHECK(store.LentBy(1).empty());
	// ... and says so when she returns: it is hers, and lies nowhere.
	const auto again = store.Reconcile(1, DropRecord{ BOOK, {}, {} }, BOOK);
	CHECK(again.lent.empty());
	CHECK(again.returned.empty());
}

TEST("server: a take granted as the taker's line was cut lies there again once they are back, and else goes home with its owner")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 0xB0)));
	f.fake->Deliver(1, Protocol::Encode(Item(71), MT::kReportDrop));
	const auto id = PlacedIn(f.fake->TakeThrough(1, Type(MT::kDropPlaced))).at(0).dropId;
	f.fake->Deliver(1, Claim(id, DropClaim::kPlaced));
	f.fake->Deliver(2, Claim(id, DropClaim::kTake));
	f.fake->Drop(2);  // the grant is not heard
	REQUIRE(f.fake->Settle());
	const auto placed = [&](PeerId a_peer) { return PlacedIn(f.fake->Take(a_peer)); };
	(void)placed(1);
	REQUIRE(f.Join(3, Fixture::MakeHello("Bo", 0xB0)));
	const auto book = Protocol::DecodeDropBook(OfType(f.fake->TakeThrough(3, Type(MT::kDropBook)), MT::kDropBook).at(0));
	REQUIRE(book);
	f.fake->Deliver(3, Protocol::Encode(DropRecord{ book->id, {}, {} }));
	REQUIRE(f.fake->Settle());
	const auto again = placed(1);
	REQUIRE(again.size() == 1);
	CHECK(again[0].dropId == id);

	DropStore  store;  // the taker never comes back: the owner's game keeps it, and has it once they leave
	const auto one = Given(store, 11);
	(void)store.Left(2);
	CHECK((Ids(store.LentBy(1)) == IdList{ one }));
}

TEST("drop rest: a drop whose report was lost, or made while we were out, waits for the return and is offered there")
{
	using DropRules::JudgeRest;
	using DropRules::Rest;
	CHECK(JudgeRest({ .there = true, .settled = true, .shared = true }) == Rest::kReport);
	CHECK(JudgeRest({ .there = true, .settled = false, .shared = true }) == Rest::kWait);
	CHECK(JudgeRest({ .there = false, .settled = true, .shared = true }) == Rest::kGone);
	CHECK(JudgeRest({ .there = true, .settled = true, .shared = false }) == Rest::kWait);  // out, or our record not sent yet
	CHECK(JudgeRest({ .there = false, .withCell = true, .linkLost = true }) == Rest::kWait);  // our player walked off meanwhile
	CHECK(JudgeRest({ .there = false, .withCell = true, .shared = true, .linkLost = true }) == Rest::kWait);
	CHECK(JudgeRest({ .there = false, .withCell = true, .shared = true }) == Rest::kGone);
	CHECK(JudgeRest({ .there = false, .withCell = false, .linkLost = true }) == Rest::kGone);  // picked up again
	CHECK(JudgeRest({ .there = true, .settled = true, .shared = true, .linkLost = true, .paced = false }) == Rest::kWait);  // the server's pace
}

TEST("server: a drop whose offer was lost with the line is offered once more under a new number, and lies there once")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 0xB0)));
	f.fake->Deliver(1, Protocol::Encode(Item(71), MT::kReportDrop));
	REQUIRE(f.fake->Settle());
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Ada", 0xADA)));
	const auto book = Protocol::DecodeDropBook(OfType(f.fake->TakeThrough(3, Type(MT::kDropBook)), MT::kDropBook).at(0));
	REQUIRE(book);
	f.fake->Deliver(3, Protocol::Encode(DropRecord{ book->id, {}, {} }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(3);
	(void)f.fake->Take(2);
	f.fake->Deliver(3, Protocol::Encode(Item(71), MT::kReportDrop));  // under its old number: nothing
	REQUIRE(f.fake->Settle());
	CHECK(PlacedIn(f.fake->Take(3)).empty());
	f.fake->Deliver(3, Protocol::Encode(Item(72), MT::kReportDrop));
	const auto offer = PlacedIn(f.fake->TakeThrough(3, Type(MT::kDropPlaced)));
	REQUIRE(offer.size() == 1);
	f.fake->Deliver(3, Claim(offer[0].dropId, DropClaim::kPlaced));
	REQUIRE(f.fake->Settle());
	CHECK(PlacedIn(f.fake->Take(2)).size() == 1);
}

TEST("drops, the game side: over a lost connection our drops wait, and a first join, a load and a give-up forget them")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/DropSync.cpp"));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = code.find(a_head);
		const auto tabs = a_head.substr(0, a_head.find_first_not_of('\t'));
		const auto to = from == std::string::npos ? from : code.find(std::format("\n{}}}\n", tabs), from);
		return to == std::string::npos ? std::string{} : code.substr(from, to - from);
	};
	CHECK(body("	void LinkLost()").contains("LeaveSession()"));
	CHECK(!body("	void LinkLost()").contains("ForgetDrops()"));
	const auto lost = body("		void LeaveSession()");
	CHECK(lost.contains("reported.Lost()"));
	CHECK(lost.contains("GiveOursBack("));
	CHECK(!lost.contains("pending.clear()"));
	CHECK(body("	void Forget()").contains("ForgetDrops()"));
	CHECK(body("		void ForgetDrops()").contains("pending.clear()"));
	CHECK(body("	void AfterLoad(").contains("pending.clear()"));
	CHECK(body("	void Welcomed(").contains("if (!a_back)"));
	CHECK(body("	void Idle()").contains("TendPending("));
	CHECK(body("		void TendPending(").contains("DropRules::JudgeRest("));
	// A take back under way keeps what it ended the loan of, until it is done.
	CHECK(body("	void Saved(").contains(".ended"));
	for (const auto* part : { "DropSync::LinkLost()", "Pickups::LinkLost()", "DropSync::Forget()", "Pickups::Forget()", "Pickups::Idle()" }) {
		CHECK(session.contains(part));
	}
}

TEST("store: a take back that fails after the friend loaded an older save lays the owner's own drop down again, once")
{
	const auto start = [](DropStore& a_store) {
		const auto one = Given(a_store, 11);  // Ada's, taken by Bo
		const auto two = a_store.Add(2, Item(21)).drop->dropId;  // dropped again by Bo
		(void)a_store.Confirm(2, two);
		(void)a_store.Take(1, two);  // granted to Ada
		(void)a_store.Reconcile(2, DropRecord{ BOOK, {}, {} }, BOOK);  // Bo loads a save from before it all
		return std::pair{ one, two };
	};
	{
		DropStore store;
		const auto [one, two] = start(store);
		const auto laid = store.GiveBack(1, two);
		CHECK((Ids(laid) == IdList{ one }));
		CHECK((Ids(store.Lying()) == IdList{ one }));
		CHECK(store.LentBy(1).empty());
	}
	{
		DropStore store;  // ... then a newer one, from after his drop: his drop lies there again, and Ada's does not beside it
		const auto [one, two] = start(store);
		(void)store.Reconcile(2, DropRecord{ BOOK, { 21 }, { one } }, BOOK);
		CHECK((Ids(store.GiveBack(1, two)) == IdList{ two }));
		CHECK((Ids(store.Lying()) == IdList{ two }));
	}
	{
		DropStore  store;  // he left instead: lent, and nothing lies there
		const auto one = Given(store, 11);
		const auto two = store.Add(2, Item(21)).drop->dropId;
		(void)store.Confirm(2, two);
		(void)store.Take(1, two);
		(void)store.Left(2);
		CHECK(store.GiveBack(1, two).empty());
		CHECK(store.Lying().empty());
		CHECK((Ids(store.LentBy(1)) == IdList{ one }));
	}
}

TEST("server: both games hear that the owner's drop lies there again after a failed take back and a friend's load")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0xADA)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 0xB0)));
	const auto hand = [&](PeerId a_from, PeerId a_to, std::uint64_t a_nonce) {
		f.fake->Deliver(a_from, Protocol::Encode(Item(a_nonce), MT::kReportDrop));
		const auto id = PlacedIn(f.fake->TakeThrough(a_from, Type(MT::kDropPlaced))).at(0).dropId;
		f.fake->Deliver(a_from, Claim(id, DropClaim::kPlaced));
		f.fake->Deliver(a_to, Claim(id, DropClaim::kTake));
		REQUIRE(f.fake->Settle());
		return id;
	};
	const auto book = Protocol::DecodeDropBook(OfType(f.fake->TakeThrough(2, Type(MT::kDropBook)), MT::kDropBook).at(0));
	REQUIRE(book);
	const auto first = hand(1, 2, 71);
	(void)f.fake->Take(2);
	const auto back = hand(2, 1, 72);
	f.fake->Deliver(2, Protocol::Encode(DropRecord{ book->id, {}, {} }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Claim(back, DropClaim::kGiveBack));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		CHECK((Ids(PlacedIn(f.fake->Take(peer))) == IdList{ first }));
	}
}
