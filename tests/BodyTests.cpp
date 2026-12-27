#include "SourceTree.h"
#include "Test.h"

#include "BodyBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/BodyRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

// Bodies of the dead (docs/DESIGN.md, "Bodies"): falls and rests on the wire, the server's book of them, and the game's
// rules: bone names, the bones sent, settling, laying a copy, and what waits.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Body = Protocol::Body;
	using Bone = Protocol::Bone;
	using Kind = Protocol::BodyKind;
	using Steady = std::chrono::steady_clock;
	using BodyBook::Verdict;

	constexpr Protocol::NpcKey SOLDIER{ 0x00012345, 0 };
	constexpr Protocol::NpcKey INNKEEPER{ 0x00012346, 0 };
	constexpr std::uint32_t    CELL = 0x0001C0DE;
	constexpr std::uint32_t    TAMRIEL = 0x0000003C;

	Bone BoneAt(std::string_view a_name, float a_x, float a_y = -2000.0f, float a_z = 64.0f)
	{
		Bone bone;
		bone.name = BodyRules::NameHash(a_name);
		bone.x = a_x;
		bone.y = a_y;
		bone.z = a_z;
		const auto s = std::sin(0.2f);
		bone.rot = { 0.0f, 0.0f, s, std::cos(0.2f) };
		return bone;
	}

	std::vector<Bone> Skeleton(float a_x = 1000.0f)
	{
		return { BoneAt("NPC Pelvis [Pelv]", a_x), BoneAt("NPC Spine [Spn0]", a_x + 10.0f), BoneAt("NPC Head [Head]", a_x + 40.0f),
			BoneAt("NPC L Thigh [LThg]", a_x - 10.0f, -1990.0f), BoneAt("NPC R Thigh [RThg]", a_x - 10.0f, -2010.0f) };
	}

	Body Rest(Protocol::NpcKey a_key = SOLDIER, float a_x = 1000.0f)
	{
		auto body = BodyRules::RestOf(a_key, CELL, 0, { a_x, -2000.0f, 60.0f }, Skeleton(a_x));
		REQUIRE(body);
		return *body;
	}

	Body Fall(Protocol::NpcKey a_key = SOLDIER)
	{
		return BodyRules::FallOf(a_key, CELL, 0, { 1000.0f, -2000.0f, 60.0f }, { 200.0f, -50.0f, 300.0f });
	}

	using Names = std::vector<std::string>;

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

	std::vector<Protocol::Bodies> BodiesTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<Protocol::Bodies> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kBodies) {
				CHECK(sent.reliable);
				if (auto msg = Protocol::DecodeBodies(sent.data)) {
					out.push_back(std::move(*msg));
				}
			}
		}
		return out;
	}
}

// ---- the message ----

TEST("body protocol: falls and rests read back as written, as message 69 of protocol 19, and carry forms")
{
	static_assert(static_cast<int>(MT::kBodies) == 69);
	static_assert(Protocol::VERSION >= 19);
	auto outside = Rest(INNKEEPER);
	outside.cell = 0;
	outside.worldspace = TAMRIEL;
	const Protocol::Bodies bodies{ .sender = 2, .full = true, .bodies = { Fall(), Rest(), outside } };
	CHECK(Protocol::DecodeBodies(Protocol::Encode(bodies)) == bodies);
	CHECK(Protocol::PeekType(Protocol::Encode(bodies)) == MT::kBodies);
	CHECK(Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{})) == Protocol::Bodies{});
	CHECK(FormTranslate::CarriesForms(MT::kBodies));

	// A fall's bones and a rest's velocity, left in by the caller, are not written.
	auto fallWithBones = Fall();
	fallWithBones.bones = Skeleton();
	auto restMoving = Rest();
	restMoving.vx = 10.0f;
	const auto read = Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{ .bodies = { fallWithBones, restMoving } }));
	REQUIRE(read);
	CHECK(read->bodies[0].bones.empty());
	CHECK(read->bodies[0].vx == 200.0f);
	CHECK(read->bodies[1].vx == 0.0f);
	CHECK(read->bodies[1].bones == Skeleton());
}

TEST("body protocol: the longest fits; no NPC, a bad kind, no bones, a bone unnamed or far off, too many, a fall too fast or a bad count are refused")
{
	Protocol::Bodies many;
	for (std::uint32_t i = 0; i < Protocol::MAX_BODIES; ++i) {
		auto body = Rest({ 0x00100000 + i, 0 });
		body.bones.clear();
		for (std::uint32_t b = 0; b < Protocol::MAX_BONES; ++b) {
			body.bones.push_back(BoneAt("bone " + std::to_string(b), 1000.0f + static_cast<float>(b)));
		}
		many.bodies.push_back(body);
	}
	CHECK(Protocol::Encode(many).size() == Protocol::MAX_BODIES_SIZE);
	CHECK(Protocol::DecodeBodies(Protocol::Encode(many)) == many);

	auto noNpc = Rest();
	noNpc.key = {};
	CHECK(!Protocol::BodyHolds(noNpc));
	auto noBones = Rest();
	noBones.bones.clear();
	CHECK(!Protocol::BodyHolds(noBones));
	auto unnamed = Rest();
	unnamed.bones[1].name = 0;
	CHECK(!Protocol::BodyHolds(unnamed));
	auto farBone = Rest();
	farBone.bones[2].x += Protocol::MAX_BONE_REACH + 100.0f;
	CHECK(!Protocol::BodyHolds(farBone));
	CHECK(!Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{ .bodies = { farBone } })));
	auto badTurn = Rest();
	badTurn.bones[0].rot = { 0.0f, 0.0f, 0.0f, 0.0f };
	CHECK(!Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{ .bodies = { badTurn } })));
	auto tooFast = Fall();
	tooFast.vz = Protocol::MAX_OBJECT_SPEED * 2.0f;
	CHECK(!Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{ .bodies = { tooFast } })));
	CHECK(Protocol::BodyHolds(BodyRules::FallOf(SOLDIER, CELL, 0, {}, { 0.0f, 0.0f, Protocol::MAX_OBJECT_SPEED * 2.0f })));  // the builder caps it

	constexpr std::size_t FIRST = 1 + 4 + 1 + 1;  // type, sender, full, count
	auto badKind = Protocol::Encode(Protocol::Bodies{ .bodies = { Fall() } });
	badKind[FIRST + 8] = Protocol::BODY_KIND_COUNT;
	CHECK(!Protocol::DecodeBodies(badKind));
	auto badFull = Protocol::Encode(Protocol::Bodies{ .bodies = { Fall() } });
	badFull[5] = 2;
	CHECK(!Protocol::DecodeBodies(badFull));
	auto tooMany = Protocol::Encode(Protocol::Bodies{});
	tooMany[6] = static_cast<std::uint8_t>(Protocol::MAX_BODIES + 1);
	CHECK(!Protocol::DecodeBodies(tooMany));
	auto tooManyBones = Protocol::Encode(Protocol::Bodies{ .bodies = { Fall() } });
	tooManyBones.back() = static_cast<std::uint8_t>(Protocol::MAX_BONES + 1);
	CHECK(!Protocol::DecodeBodies(tooManyBones));
	auto shortOne = Protocol::Encode(Protocol::Bodies{ .bodies = { Rest() } });
	shortOne.pop_back();
	CHECK(!Protocol::DecodeBodies(shortOne));
	auto longOne = Protocol::Encode(Protocol::Bodies{ .bodies = { Rest() } });
	longOne.push_back(0);
	CHECK(!Protocol::DecodeBodies(longOne));
}

TEST("body form translate: an NPC, cell or worldspace the reader lacks leaves the body out; bone names are kept")
{
	const Edges         e;
	const std::uint32_t ofB = 0x03000ABC;
	const std::uint32_t ofExtra = 0x04000ABC;
	const std::uint32_t inGuest = 0x01000ABC;

	auto inBCell = Rest({ ofB, 0 });
	inBCell.cell = ofB;
	auto inExtraCell = Rest();
	inExtraCell.cell = ofExtra;
	const auto read = Protocol::DecodeBodies(e.HostToGuest(Protocol::Encode(Protocol::Bodies{ .sender = 1, .bodies = { inBCell, Rest({ ofExtra, 0 }), inExtraCell, Fall() } })));
	REQUIRE(read);
	auto expected = Rest({ inGuest, 0 });
	expected.cell = inGuest;
	CHECK(read->bodies == std::vector<Body>({ expected, Fall() }));
}

// ---- the server's book ----

TEST("body book: only the runner's word (or anyone's while nobody runs it), only of the dead; a fall passes, a rest is kept; the raised are forgotten; the oldest go past MAX_KEPT")
{
	BodyBook::Book book;
	const auto     t = Steady::now();
	CHECK(book.Take(0, Rest(), true, true, t) == Verdict::kRefused);
	auto noNpc = Rest();
	noNpc.key = {};
	CHECK(book.Take(1, noNpc, true, true, t) == Verdict::kRefused);
	CHECK(book.Take(2, Rest(), false, true, t) == Verdict::kNotRun);
	CHECK(book.Take(1, Rest(), true, false, t) == Verdict::kAlive);
	CHECK(book.Take(1, Fall(), true, true, t) == Verdict::kPass);
	CHECK(book.Size() == 0u);
	CHECK(book.Take(1, Rest(), true, true, t) == Verdict::kPass);
	CHECK(book.Take(1, Rest(SOLDIER, 1200.0f), true, true, t + 1s) == Verdict::kPass);  // laid again: the newest stands
	CHECK(book.Take(2, Rest(INNKEEPER), true, true, t + 2s) == Verdict::kPass);
	CHECK(book.Size() == 2u);
	const auto all = book.All([](const Protocol::NpcKey&) { return true; });
	REQUIRE(all.size() == 2u);
	CHECK(all[0] == Rest(SOLDIER, 1200.0f));
	CHECK(all[1] == Rest(INNKEEPER));
	// Raised and killed again: its fall drops where it lay before.
	CHECK(book.Take(2, Fall(INNKEEPER), true, true, t + 3s) == Verdict::kPass);
	CHECK(book.Size() == 1u);
	CHECK(book.Take(2, Rest(INNKEEPER), true, true, t + 4s) == Verdict::kPass);
	// The innkeeper is raised: never sent again.
	CHECK(book.All([](const Protocol::NpcKey& a_key) { return a_key == SOLDIER; }) == std::vector<Body>({ Rest(SOLDIER, 1200.0f) }));
	CHECK(book.Size() == 1u);

	for (std::uint32_t i = 0; i < BodyBook::MAX_KEPT; ++i) {
		(void)book.Take(1, Rest({ 0x00200000 + i, 0 }), true, true, t + 10s + std::chrono::milliseconds(i));
	}
	CHECK(book.Size() == BodyBook::MAX_KEPT);
	CHECK(book.counts.forgotten == 1u);
	CHECK(book.All([](const Protocol::NpcKey& a_key) { return a_key == SOLDIER; }).empty());  // the soldier went first
	book.Clear();
	CHECK(book.Size() == 0u);
}

TEST("body book: the game that said a fall may say its rest after the NPC changed hands, until that rest; a leaver's word goes; owed bodies come back in order, the oldest dropped past MAX_OWED")
{
	BodyBook::Book book;
	const auto     t = Steady::now();
	CHECK(!book.FellBy(SOLDIER, 1));
	CHECK(book.Take(1, Fall(), true, true, t) == Verdict::kPass);
	CHECK(book.FellBy(SOLDIER, 1));
	CHECK(!book.FellBy(SOLDIER, 2));
	CHECK(!book.FellBy(SOLDIER, 0));
	CHECK(book.Take(1, Rest(), true, true, t + 1s) == Verdict::kPass);
	CHECK(!book.FellBy(SOLDIER, 1));  // said: the next is the runner's again
	CHECK(book.Take(2, Fall(INNKEEPER), true, true, t) == Verdict::kPass);
	CHECK(book.Take(2, Fall(INNKEEPER), false, true, t) == Verdict::kNotRun);  // refused falls are not remembered
	book.Leave(2);
	CHECK(!book.FellBy(INNKEEPER, 2));

	for (std::uint32_t i = 0; i < BodyBook::MAX_KEPT + 3; ++i) {
		(void)book.Take(1, Fall({ 0x00400000 + i, 0 }), true, true, t + std::chrono::milliseconds(i));
	}
	CHECK(!book.FellBy({ 0x00400000, 0 }, 1));  // the oldest went
	CHECK(book.FellBy({ 0x00400000 + BodyBook::MAX_KEPT + 2, 0 }, 1));

	CHECK(!book.Owes(1));
	for (std::uint32_t i = 0; i < BodyBook::MAX_OWED + 2; ++i) {
		book.Owe(1, Rest({ 0x00500000 + i, 0 }));
	}
	CHECK(book.counts.owedDropped == 2u);
	Body next;
	REQUIRE(book.NextOwed(1, next));
	CHECK((next.key == Protocol::NpcKey{ 0x00500002, 0 }));
	CHECK(!book.NextOwed(2, next));
	book.Leave(1);
	CHECK(!book.Owes(1));
	book.Owe(1, Rest());
	book.Clear();
	CHECK(!book.Owes(1));
}

TEST("body book: an NPC that is no more takes its rest and its faller's word with it, and no other's")
{
	BodyBook::Book book;
	const auto     t = Steady::now();
	REQUIRE(book.Take(1, Rest(), true, true, t) == Verdict::kPass);
	REQUIRE(book.Take(1, Rest(INNKEEPER), true, true, t) == Verdict::kPass);
	book.Forget(SOLDIER);
	const auto left = book.All([](const Protocol::NpcKey&) { return true; });
	REQUIRE(left.size() == 1u);
	CHECK(left[0].key == INNKEEPER);
	REQUIRE(book.Take(1, Fall(), true, true, t) == Verdict::kPass);
	REQUIRE(book.FellBy(SOLDIER, 1));
	book.Forget(SOLDIER);
	CHECK(!book.FellBy(SOLDIER, 1));
}

TEST("body server: a runner's fall and rest go to the others with its sender named; another game's, or an alive NPC's, do not; joiners and askers get every body")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { SOLDIER, Protocol::ClaimWhy::kHave }, { INNKEEPER, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { SOLDIER, 0, 0 } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Bo does not run the soldier; nobody has the innkeeper dead.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Bodies{ .bodies = { Fall(), Rest() } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { Rest(INNKEEPER) } }));
	REQUIRE(f.fake->Settle());
	CHECK(BodiesTo(f, 1).empty());
	CHECK(BodiesTo(f, 2).empty());

	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .sender = 99, .bodies = { Fall() } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { Rest() } }));
	REQUIRE(f.fake->Settle());
	CHECK(BodiesTo(f, 1).empty());
	const auto toBo = BodiesTo(f, 2);
	REQUIRE(toBo.size() == 2u);
	CHECK(toBo[0].sender == 1u);
	CHECK(toBo[0].bodies == std::vector<Body>({ Fall() }));
	CHECK(toBo[1].bodies == std::vector<Body>({ Rest() }));

	// A full message from a game is never passed on.
	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .full = true, .bodies = { Rest() } }));
	REQUIRE(f.fake->Settle());
	CHECK(BodiesTo(f, 2).empty());

	// Cy joins: the soldier's body, as the session's full list; asked again after a load, the same.
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto toCy = BodiesTo(f, 3);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].full);
	CHECK(toCy[0].sender == 0u);
	CHECK(toCy[0].bodies == std::vector<Body>({ Rest() }));
	f.fake->Deliver(3, Protocol::EncodeAskObjectRests());
	REQUIRE(f.fake->Settle());
	const auto again = BodiesTo(f, 3);
	REQUIRE(again.size() == 1u);
	CHECK(again[0].full);
	CHECK(again[0].bodies.size() == 1u);
}

TEST("body server: a spawn let go of, then gone, takes its body's place with it: a joiner hears none for the next one under its id, dead too")
{
	Fixture f;
	AllIn(f, 1);
	const Protocol::NpcKey spawn{ 0xFF000D80, 1 };
	const auto             claim = [&](Protocol::ClaimWhy a_why) { return Protocol::Encode(Protocol::NpcClaims{ .claims = { { spawn, a_why } } }); };
	const auto             dies = [&] {
		f.fake->Deliver(1, claim(Protocol::ClaimWhy::kHave));
		f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { spawn, 0, 0 } } }));
		REQUIRE(f.fake->Settle());
	};
	// a body that stays, to show the joiner hears bodies at all
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { SOLDIER, Protocol::ClaimWhy::kHave } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { SOLDIER, 0, 0 } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { Rest() } }));
	REQUIRE(f.fake->Settle());
	dies();
	f.fake->Deliver(1, Protocol::Encode(Protocol::Bodies{ .bodies = { Rest(spawn) } }));
	f.fake->Deliver(1, claim(Protocol::ClaimWhy::kRelease));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	const auto before = BodiesTo(f, 2);
	REQUIRE(before.size() == 1u);
	CHECK(before[0].bodies == std::vector<Body>({ Rest(), Rest(spawn) }));  // only let go of: it lies there

	f.fake->Deliver(1, claim(Protocol::ClaimWhy::kGone));
	REQUIRE(f.fake->Settle());
	dies();
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto after = BodiesTo(f, 3);
	REQUIRE(after.size() == 1u);
	CHECK(after[0].bodies == std::vector<Body>({ Rest() }));
}

// ---- the game's rules ----

TEST("body names: a hash of the node's name whatever its case, never 0; different bones differ")
{
	static_assert(BodyRules::NameHash("NPC Pelvis [Pelv]") == BodyRules::NameHash("npc pelvis [pelv]"));
	CHECK(BodyRules::NameHash("NPC Pelvis [Pelv]") != BodyRules::NameHash("NPC Spine [Spn0]"));
	CHECK(BodyRules::NameHash("") != 0u);
	CHECK(BodyRules::NameHash("NPC Head [Head]") != 0u);
}

TEST("body bones: a body is sent whole or not at all: none for more than MAX_BONES, a bone unnamed, not finite or named twice")
{
	CHECK(BodyRules::Whole(Skeleton()) == Skeleton());
	std::vector<Bone> big;
	for (std::uint32_t b = 0; b < Protocol::MAX_BONES; ++b) {
		big.push_back(BoneAt("bone " + std::to_string(b), 1000.0f));
	}
	CHECK(BodyRules::Whole(big));  // a dragon's: every bone
	big.push_back(BoneAt("one more", 1000.0f));
	CHECK(!BodyRules::Whole(big));
	auto twice = Skeleton();
	twice.push_back(BoneAt("NPC Spine [Spn0]", 1500.0f));
	CHECK(!BodyRules::Whole(twice));
	auto nan = Skeleton();
	nan[2].y = std::nanf("");
	CHECK(!BodyRules::Whole(nan));
	auto unnamed = Skeleton();
	unnamed[1].name = 0;
	CHECK(!BodyRules::Whole(unnamed));
	CHECK(!BodyRules::Whole({}));

	CHECK(!BodyRules::RestOf(SOLDIER, CELL, 0, { 1000.0f, 0.0f, 0.0f }, {}));  // no bones: nothing said
	CHECK(!BodyRules::RestOf(SOLDIER, CELL, 0, { 1000.0f, -2000.0f, 0.0f }, twice));
	CHECK(!BodyRules::RestOf(SOLDIER, CELL, 0, { 1000.0f + 2.0f * Protocol::MAX_BONE_REACH, -2000.0f, 0.0f }, Skeleton()));
	const auto rest = BodyRules::RestOf(SOLDIER, CELL, 0, { 1000.0f, -2000.0f, 0.0f }, Skeleton());
	REQUIRE(rest);
	CHECK(rest->bones == Skeleton());
}

TEST("body bones: a copy is laid only when every ragdoll bone it has is named once in the rest; a rest may name bones it lacks")
{
	const auto there = Skeleton(2000.0f);
	CHECK(BodyRules::LaysWhole(Skeleton(), there));
	auto fewer = Skeleton();
	fewer.pop_back();
	CHECK(BodyRules::LaysWhole(fewer, there));  // the other game's skeleton has a bone this one lacks
	auto more = Skeleton();
	more.push_back(BoneAt("NPC Tail1 [Tal1]", 1000.0f));
	CHECK(!BodyRules::LaysWhole(more, there));  // its tail would be left where it lies
	auto twiceHere = Skeleton();
	twiceHere.push_back(twiceHere.front());
	CHECK(!BodyRules::LaysWhole(twiceHere, there));
	auto twiceThere = there;
	twiceThere.push_back(there.front());
	CHECK(!BodyRules::LaysWhole(Skeleton(), twiceThere));
	CHECK(!BodyRules::LaysWhole({}, there));
}

namespace
{
	// The bodies found below an actor's root: a skeleton's, and what it carries among them.
	using BodyRules::Part;
	struct Found
	{
		Bone bone;
		Part part = Part::kRagdoll;
	};
	std::vector<Found> FoundWith(float a_x, const std::vector<std::string_view>& a_carried, Part a_bones = Part::kRagdoll)
	{
		std::vector<Found> found;
		for (const auto& bone : Skeleton(a_x)) {
			found.push_back({ bone, a_bones });
		}
		for (const auto carried : a_carried) {
			found.insert(found.begin() + 2, { BoneAt(carried, a_x), Part::kHung });
		}
		return found;
	}
	std::vector<Bone> JustBones(const std::vector<Found>& a_found)
	{
		std::vector<Bone> bones;
		for (const auto& one : a_found) {
			bones.push_back(one.bone);
		}
		return bones;
	}
	std::vector<Bone> Ragdoll(std::vector<Found> a_found)
	{
		BodyRules::KeepRagdoll(a_found);
		return JustBones(a_found);
	}
	std::vector<Bone> Said(std::vector<Found> a_found)
	{
		BodyRules::KeepSaid(a_found);
		return JustBones(a_found);
	}
}

TEST("body bones: what a body carries is not of its ragdoll: the same man is laid with a weapon named otherwise in each game")
{
	const auto bodies = [](float a_x, std::string_view a_carried) {
		return Ragdoll(FoundWith(a_x, a_carried.empty() ? std::vector<std::string_view>{} : std::vector{ a_carried }));
	};
	const auto runner = bodies(2000.0f, "Weapon  (0001397E)");
	CHECK(runner == Skeleton(2000.0f));
	CHECK(BodyRules::LaysWhole(bodies(1000.0f, "Weapon  (0500197E)"), runner));   // a mod's, elsewhere in the load order
	CHECK(BodyRules::LaysWhole(bodies(1000.0f, "Weapon  (00013790)"), runner));  // another weapon worn
	CHECK(BodyRules::LaysWhole(bodies(1000.0f, "Weapon  (0001397E)"), bodies(2000.0f, "")));  // the runner's dropped his
	CHECK(bodies(1000.0f, "Weapon  (0001397E)").size() == Skeleton().size());
}

TEST("body bones: the runner says what a body carries too, so 0.3.2, which looks for its weapon in the rest, still lays it")
{
	const auto dagger = std::string_view{ "Weapon  (0001397E)" };
	const auto old = JustBones(FoundWith(1000.0f, { dagger }));  // what 0.3.2 finds there: every body
	const auto said = Said(FoundWith(2000.0f, { dagger }));
	CHECK(said == JustBones(FoundWith(2000.0f, { dagger })));
	CHECK(BodyRules::LaysWhole(old, said));
	CHECK(BodyRules::LaysWhole(Ragdoll(FoundWith(1000.0f, {})), said));  // and this one, whatever its copy carries
	CHECK(BodyRules::Whole(said));
}

TEST("body bones: a carried thing never keeps a body from being said: one of a name with another, or too many, is left out")
{
	const auto dagger = std::string_view{ "Weapon  (0001397E)" };
	const auto twoAlike = Said(FoundWith(2000.0f, { dagger, dagger }));
	CHECK(twoAlike == Skeleton(2000.0f));
	CHECK(BodyRules::Whole(twoAlike));
	const auto oneMore = Said(FoundWith(2000.0f, { dagger, "Quiver  (0001397D)", dagger }));
	CHECK(oneMore.size() == Skeleton().size() + 1);  // the quiver is still said
	// A ragdoll of as many bones as a message holds, and a weapon.
	std::vector<Found> many;
	for (std::size_t i = 0; i < Protocol::MAX_BONES; ++i) {
		many.push_back({ BoneAt("Bone" + std::to_string(i), 1000.0f) });
	}
	const auto ragdoll = JustBones(many);
	many.push_back({ BoneAt(dagger, 1000.0f), Part::kHung });
	CHECK(Said(many) == ragdoll);
	CHECK(BodyRules::Whole(Said(many)));
}

TEST("body bones: a skeleton with no blended body keeps every one; one all blended loses none")
{
	const auto plain = FoundWith(1000.0f, {}, Part::kPlain);
	CHECK(Ragdoll(plain) == Skeleton());
	CHECK(Said(plain) == Skeleton());
	auto twice = plain;
	twice.push_back(twice.front());
	CHECK(Said(twice).size() == twice.size());  // not said in part: Whole refuses it
	CHECK(!BodyRules::Whole(Said(twice)));
	const auto armed = FoundWith(1000.0f, { "Weapon  (0001397E)" }, Part::kPlain);
	CHECK(Ragdoll(armed) == Skeleton());  // its weapon is known all the same
	// The bone colossus of a Creation: its race's own skeleton, 21 bodies, every one blended.
	std::vector<Found> colossus;
	for (int i = 0; i < 21; ++i) {
		colossus.push_back({ BoneAt("Colossus" + std::to_string(i), 1000.0f) });
	}
	CHECK(Ragdoll(colossus) == JustBones(colossus));
	CHECK(Ragdoll({}).empty());
	CHECK(Said({}).empty());
}

TEST("body bones: a skeleton with a plain bone above blended ones keeps its plain bones; a carried thing's second body is none")
{
	auto mixed = FoundWith(1000.0f, { "Weapon  (0001397E)" });
	mixed.front().part = Part::kPlainBone;
	mixed.back().part = Part::kPlain;  // another of its plain bones, with none below it
	CHECK(Ragdoll(mixed) == Skeleton());
	auto quiver = FoundWith(1000.0f, { "Quiver  (0001397D)" });
	quiver.push_back({ BoneAt("ArrowQuiver", 1000.0f), Part::kPlain });  // the game's own: its mesh has two bodies, the engine changes the first
	CHECK(Ragdoll(quiver) == Skeleton());
	CHECK(Said(quiver).size() == quiver.size());
}

TEST("body bones: a carried thing outside the world is not said, and the body is; a bone out there keeps it from being said")
{
	auto found = FoundWith(2000.0f, { "Weapon  (0001397E)" });
	const auto dagger = std::ranges::find_if(found, [](const Found& a_one) { return a_one.part == Part::kHung; });
	for (const auto axis : { &Bone::x, &Bone::y, &Bone::z }) {
		const auto was = dagger->bone;
		dagger->bone.*axis = 2.0e7f;
		CHECK(Said(found) == Skeleton(2000.0f));
		CHECK(BodyRules::Whole(Said(found)));
		dagger->bone = was;
	}
	CHECK(Said(found).size() == found.size());
	found.front().bone.x = 2.0e7f;
	CHECK(!BodyRules::Whole(Said(found)));
}

TEST("body bones: what a copy carries is laid with it: where the rest says the thing of its name lies, else where another does")
{
	const auto dagger = std::string_view{ "Weapon  (0001397E)" };
	const auto quiver = std::string_view{ "Quiver  (0001397D)" };
	const auto rest = [](std::vector<Bone> a_carried) {
		auto bones = Skeleton(2000.0f);
		bones.insert(bones.begin() + 1, a_carried.begin(), a_carried.end());
		return bones;
	};
	const auto theirs = BoneAt(dagger, 2050.0f);
	const auto theirQuiver = BoneAt(quiver, 2060.0f);
	const auto here = Skeleton(1000.0f);
	using Places = std::vector<std::optional<Bone>>;
	// The same dagger in both games, as 0.3.2 lays it: at its own place in the rest, whatever the order.
	CHECK((BodyRules::PlacesOf({ BoneAt(dagger, 1000.0f) }, here, rest({ theirs })) == Places{ theirs }));
	CHECK((BodyRules::PlacesOf({ BoneAt(dagger, 1000.0f), BoneAt(quiver, 1000.0f) }, here, rest({ theirQuiver, theirs })) == Places{ theirs, theirQuiver }));
	// Named otherwise, or another weapon: where the runner's lies; the one named keeps its own place.
	CHECK((BodyRules::PlacesOf({ BoneAt("Weapon  (0500197E)", 1000.0f) }, here, rest({ theirs })) == Places{ theirs }));
	CHECK((BodyRules::PlacesOf({ BoneAt("Weapon  (00013790)", 1000.0f), BoneAt(quiver, 1000.0f) }, here, rest({ theirQuiver, theirs })) == Places{ theirs, theirQuiver }));
	// Nothing said of it: left where it is, never at a bone's place, and the body is laid all the same.
	CHECK((BodyRules::PlacesOf({ BoneAt(dagger, 1000.0f) }, here, rest({})) == Places{ std::nullopt }));
	CHECK((BodyRules::PlacesOf({ BoneAt(dagger, 1000.0f), BoneAt("Weapon  (00013790)", 1000.0f) }, here, rest({ theirs })) == Places{ theirs, std::nullopt }));
	CHECK(BodyRules::LaysWhole(here, rest({})));
	CHECK((BodyRules::PlacesOf({}, here, rest({ theirs })).empty()));
	// A body that lies near enough is laid for its weapon that does not, as 0.3.2 does; not for one the rest does not name.
	const auto near = Skeleton(2010.0f);
	CHECK(!BodyRules::NeedsLaying(near, { BoneAt(dagger, 2060.0f) }, rest({ theirs })));
	CHECK(BodyRules::NeedsLaying(near, { BoneAt(dagger, 2050.0f + 170.0f) }, rest({ theirs })));
	CHECK(!BodyRules::NeedsLaying(near, { BoneAt("Weapon  (00013790)", 2050.0f + 170.0f) }, rest({ theirs })));
	CHECK(BodyRules::NeedsLaying(here, {}, rest({ theirs })));
	CHECK(!BodyRules::NeedsLaying({ BoneAt("Other", 2010.0f) }, { BoneAt(dagger, 2220.0f) }, rest({ theirs })));  // no bone in common
	// Farther than a report may move a thing.
	CHECK((BodyRules::PlacesOf({ BoneAt(dagger, 2050.0f + ObjectRules::WRITE_JUMP + 10.0f) }, here, rest({ theirs })) == Places{ std::nullopt }));
}

TEST("body bones: a laying gone wrong puts each carried thing back where it lay before anything was moved")
{
	const auto dagger = std::string_view{ "Weapon  (0001397E)" };
	const auto quiver = std::string_view{ "Quiver  (0001397D)" };
	using Places = std::vector<std::optional<Bone>>;
	const auto was = BoneAt(dagger, 1000.0f);
	const auto wasToo = BoneAt(dagger, 1100.0f);
	const auto now = BoneAt(dagger, 1250.0f);
	const auto newOne = BoneAt(quiver, 1260.0f);
	CHECK((BodyRules::BackOf({ now }, { was }) == Places{ was }));
	CHECK((BodyRules::BackOf({ newOne, now }, { was }) == Places{ newOne, was }));  // not there before: where it is
	CHECK((BodyRules::BackOf({ now, now }, { was, wasToo }) == Places{ was, wasToo }));
	CHECK((BodyRules::BackOf({}, { was }).empty()));
}

TEST("body bones: why a body is not laid whole names the case and the bone")
{
	using BodyRules::Fit;
	const auto there = Skeleton(2000.0f);
	CHECK(BodyRules::FitOf(Skeleton(), there).fit == Fit::kWhole);
	CHECK(BodyRules::FitOf({}, there).fit == Fit::kNoBones);
	auto more = Skeleton();
	more.push_back(BoneAt("NPC Tail1 [Tal1]", 1000.0f));
	CHECK(BodyRules::FitOf(more, there).fit == Fit::kNotInRest);
	CHECK(BodyRules::FitOf(more, there).name == BodyRules::NameHash("NPC Tail1 [Tal1]"));
	auto twice = Skeleton();
	twice.push_back(twice.back());
	CHECK(BodyRules::FitOf(twice, there).fit == Fit::kTwiceHere);
	CHECK(BodyRules::FitOf(twice, there).name == twice.back().name);
	CHECK(BodyRules::FitOf(Skeleton(), twice).fit == Fit::kTwiceInRest);
	CHECK(BodyRules::FitOf(Skeleton(), twice).name == twice.back().name);
}

namespace
{
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();
	// A bone with a broken pose, each way it can be.
	std::vector<Bone> BrokenWays(const Bone& a_bone)
	{
		std::vector<Bone> ways;
		for (const auto axis : { &Bone::x, &Bone::y, &Bone::z }) {
			for (const auto value : { NONE, ENDLESS, -ENDLESS, 2.0e7f }) {
				ways.push_back(a_bone);
				ways.back().*axis = value;
			}
		}
		for (const auto w : { NONE, ENDLESS, 0.0f, 3.0f }) {
			ways.push_back(a_bone);
			ways.back().rot = { 0.0f, 0.0f, 0.0f, w };
		}
		return ways;
	}
}

TEST("body bones: a copy with a broken bone is not laid at all, never without that bone")
{
	using BodyRules::Fit;
	const auto there = Skeleton(2000.0f);
	for (const std::size_t at : { std::size_t{ 0 }, Skeleton().size() - 1 }) {
		for (const auto& broken : BrokenWays(Skeleton()[at])) {
			auto here = Skeleton();
			here[at] = broken;
			CHECK(BodyRules::FitOf(here, there).fit == Fit::kBrokenHere);
			CHECK(BodyRules::FitOf(here, there).name == broken.name);
			CHECK(!BodyRules::LaysWhole(here, there));
			CHECK(BodyRules::NeedsLaying(here, there));  // however near the rest of it lies: refused and said, not taken for well laid
			CHECK(BodyRules::NeedsLaying(here, Skeleton()));
		}
	}
	// Far from the rest of its body, but a place all the same: laid with every other.
	auto stretched = Skeleton();
	stretched.back().x += 3000.0f;
	CHECK(BodyRules::LaysWhole(stretched, there));
	CHECK(BodyRules::NeedsLaying(stretched, Skeleton()));
}

TEST("body bones: a broken rotation read from physics stays broken; one a little off is brought to length 1")
{
	for (const auto& broken : BrokenWays(Skeleton().front())) {
		auto bone = broken;
		bone.rot = BodyRules::RotationOf(broken.rot);
		CHECK(BodyRules::Broken(bone));
	}
	const auto off = BodyRules::RotationOf({ 0.0f, 0.0f, 0.6f * 1.01f, 0.8f * 1.01f });
	CHECK(std::fabs(off.z - 0.6f) < 0.0001f);
	CHECK(std::fabs(off.w - 0.8f) < 0.0001f);
}

TEST("body bones: a rest with a broken or far bone is refused whole, as it is made and as it is heard")
{
	auto far = Rest().bones[1];
	far.x += Protocol::MAX_BONE_REACH + 100.0f;
	auto ways = BrokenWays(Rest().bones[1]);
	ways.push_back(far);
	for (const auto& broken : ways) {
		auto rest = Rest();
		rest.bones[1] = broken;
		CHECK(!Protocol::DecodeBodies(Protocol::Encode(Protocol::Bodies{ .bodies = { rest } })));
		CHECK(!BodyRules::RestOf(rest.key, rest.cell, rest.worldspace, { rest.x, rest.y, rest.z }, rest.bones));
	}
}

TEST("body bones: a carried thing with a broken pose is not said, and the body is; with a broken bone of its own it is not")
{
	for (const auto& broken : BrokenWays(BoneAt("Weapon Iron Dagger (0001397E)", 1000.0f))) {
		auto found = FoundWith(1000.0f, { "Weapon Iron Dagger (0001397E)" });
		std::ranges::find_if(found, [](const Found& a_one) { return a_one.part == Part::kHung; })->bone = broken;
		CHECK(Said(found) == Skeleton());
	}
	for (const auto& broken : BrokenWays(Skeleton().front())) {
		auto found = FoundWith(1000.0f, {});
		found.front().bone = broken;
		CHECK(Said(found).size() == found.size());
		CHECK(!BodyRules::Whole(Said(found)));
	}
}

TEST("body bones: a broken thing a copy carries is left alone and its body is laid; a broken bone stays in the ragdoll and refuses the whole")
{
	const auto there = Skeleton(2000.0f);
	for (const auto& broken : BrokenWays(BoneAt("Weapon Iron Dagger (0001397E)", 0.0f))) {
		auto found = FoundWith(0.0f, { "QUIVER (0001397D)", "Weapon Iron Dagger (0001397E)" });  // the dagger is found first
		std::ranges::find_if(found, [](const Found& a_one) { return a_one.part == Part::kHung; })->bone = broken;
		const auto parted = BodyRules::PartedOf(found);
		CHECK(JustBones(parted.ragdoll) == Skeleton(0.0f));
		REQUIRE(parted.carried.size() == 1u);  // the whole one is still laid
		CHECK(parted.carried.front().bone.name != broken.name);
		CHECK(BodyRules::LaysWhole(JustBones(parted.ragdoll), there));
		CHECK(!BodyRules::NeedsLaying(JustBones(parted.ragdoll), JustBones(parted.carried), Skeleton(0.0f)));  // a body that lies well is not laid for it
	}
	for (const auto& broken : BrokenWays(Skeleton().front())) {
		auto found = FoundWith(0.0f, { "Weapon Iron Dagger (0001397E)" });
		found.front().bone = broken;
		const auto parted = BodyRules::PartedOf(found);
		CHECK(parted.ragdoll.size() == Skeleton().size());
		CHECK(BodyRules::FitOf(JustBones(parted.ragdoll), there).fit == BodyRules::Fit::kBrokenHere);
		CHECK(!BodyRules::ReadsBack(JustBones(parted.ragdoll), 1, Skeleton().size(), 1));
	}
}

TEST("body bones: a laying reads back right only with every bone there and whole, and no carried thing lost")
{
	const auto whole = Skeleton();
	CHECK(BodyRules::ReadsBack(whole, 2, whole.size(), 2));
	CHECK(BodyRules::ReadsBack(whole, 3, whole.size(), 2));  // one that was broken before reads well again
	CHECK(!BodyRules::ReadsBack(whole, 1, whole.size(), 2));
	CHECK(!BodyRules::ReadsBack(whole, 2, whole.size() + 1, 2));
}

TEST("body laying: a copy more than CORPSE_SLACK off is laid; a closer one, or one with no bone named in both, is left")
{
	const auto there = Skeleton(1000.0f);
	CHECK(!BodyRules::NeedsLaying(Skeleton(1000.0f + BodyRules::CORPSE_SLACK - 1.0f), there));
	CHECK(BodyRules::NeedsLaying(Skeleton(1000.0f + BodyRules::CORPSE_SLACK + 1.0f), there));
	auto oneLimb = Skeleton(1000.0f);
	oneLimb[4].z += 200.0f;  // a leg left up a slope
	CHECK(BodyRules::NeedsLaying(oneLimb, there));
	CHECK(!BodyRules::NeedsLaying({ BoneAt("other", 5000.0f) }, there));
	CHECK(!BodyRules::Farthest({}, there));
	CHECK(*BodyRules::Farthest(Skeleton(1010.0f), there) == 10.0f);
}

TEST("body laying: never seen to jump: it waits while in view, but for one nobody can reach whose runner's can be; one that can be reached here and not there is left")
{
	using L = BodyRules::Laying;
	int        askedHere = 0;
	const auto laying = [&](bool a_seen, bool a_here, bool a_there) {
		return BodyRules::LayingOf(
			a_seen, [&] { return ++askedHere, a_here; }, [&] { return a_there; });
	};
	CHECK(laying(false, true, true) == L::kLay);
	CHECK(laying(false, false, true) == L::kLay);
	CHECK(askedHere == 0);  // out of view and in reach there: where it lies here makes no difference
	CHECK(laying(false, false, false) == L::kLay);
	CHECK(laying(true, true, true) == L::kWait);
	CHECK(laying(true, false, false) == L::kWait);  // out of reach either way: nothing gained by a jump
	CHECK(laying(true, false, true) == L::kLay);
	CHECK(laying(false, true, false) == L::kLeave);  // its loot would go out of reach
	CHECK(laying(true, true, false) == L::kLeave);
}

TEST("body laying: one left because nobody could search it where its runner's lies is judged anew by the next rest heard of it, and laid by one in reach")
{
	BodyRules::Waiting waiting;
	const auto         dead = [](const Protocol::NpcKey&) { return true; };
	const float        through = 5000.0f;  // through the floor there
	int                laid = 0, left = 0;
	const auto         look = [&](const Body& a_body) {
		const auto what = BodyRules::LayingOf(
			false, [] { return true; }, [&] { return a_body.x != through; });
		laid += what == BodyRules::Laying::kLay ? 1 : 0;
		left += what == BodyRules::Laying::kLeave ? 1 : 0;
		return what != BodyRules::Laying::kWait;
	};
	waiting.Rest(Rest(SOLDIER, through));
	(void)waiting.TryRests(dead, look);
	(void)waiting.TryRests(dead, look);
	CHECK(left == 1);  // once, and not looked at again
	CHECK(laid == 0);
	CHECK(!waiting.HasRest(SOLDIER));
	waiting.Rest(Rest(SOLDIER, 1300.0f));
	(void)waiting.TryRests(dead, look);
	CHECK(left == 1);
	CHECK(laid == 1);
}

TEST("body laying: a body is reached from the floor within the activation reach, not from over it when it fell through")
{
	const auto near = [](const BodyRules::Vec& a_a, const BodyRules::Vec& a_b) { return ObjectRules::Distance(a_a, a_b) < 0.01f; };
	const BodyRules::Floor floor{ { 0.0f, 0.0f, 100.0f }, { 1000.0f, 0.0f, 100.0f }, { 0.0f, 1000.0f, 100.0f } };
	CHECK(near(BodyRules::Nearest(floor, { 200.0f, 200.0f, 130.0f }), { 200.0f, 200.0f, 100.0f }));  // in the middle of it, far from every corner
	CHECK(near(BodyRules::Nearest(floor, { 300.0f, -50.0f, 100.0f }), { 300.0f, 0.0f, 100.0f }));    // beside a side
	CHECK(near(BodyRules::Nearest(floor, { 1200.0f, -10.0f, 100.0f }), { 1000.0f, 0.0f, 100.0f }));  // past a corner
	CHECK(BodyRules::Reached(floor, { 200.0f, 200.0f, 110.0f }, 180.0f));
	CHECK(BodyRules::Reached(floor, { 300.0f, -170.0f, 90.0f }, 180.0f));
	CHECK(!BodyRules::Reached(floor, { 300.0f, -190.0f, 100.0f }, 180.0f));
	CHECK(BodyRules::Reached(floor, { 200.0f, 200.0f, 100.0f - BodyRules::UNDER_FLOOR }, 180.0f));
	CHECK(!BodyRules::Reached(floor, { 200.0f, 200.0f, 99.0f - BodyRules::UNDER_FLOOR }, 180.0f));
	// a piece with no area has sides still
	CHECK(near(BodyRules::Nearest({ { 0.0f, 0.0f, 0.0f }, { 10.0f, 0.0f, 0.0f }, { 20.0f, 0.0f, 0.0f } }, { 5.0f, 5.0f, 0.0f }), { 5.0f, 0.0f, 0.0f }));
}

TEST("body laying: a floor outside the box round the bones is skipped, one that reaches into it is not")
{
	const auto  bones = Skeleton(1000.0f);
	const auto  box = BodyRules::BoxOf(bones, 180.0f);
	const auto  p = BodyRules::At(bones.front());
	const float x = p.x, y = p.y, z = p.z;
	const auto  floor = [&](float a_dx, float a_dy, float a_dz) {
		return BodyRules::Floor{ { x + a_dx, y + a_dy, z + a_dz }, { x + a_dx + 10.0f, y + a_dy, z + a_dz }, { x + a_dx, y + a_dy + 10.0f, z + a_dz } };
	};
	CHECK(!BodyRules::Outside(box, floor(0.0f, 0.0f, 0.0f)));
	CHECK(!BodyRules::Outside(box, floor(-179.0f, 0.0f, 0.0f)));
	CHECK(BodyRules::Outside(box, floor(-5000.0f, 0.0f, 0.0f)));
	CHECK(BodyRules::Outside(box, floor(5000.0f, 0.0f, 0.0f)));
	CHECK(BodyRules::Outside(box, floor(0.0f, -5000.0f, 0.0f)));
	CHECK(BodyRules::Outside(box, floor(0.0f, 0.0f, 5000.0f)));
	// A great piece with every corner far off lies round the body all the same.
	CHECK(!BodyRules::Outside(box, BodyRules::Floor{ { x - 9000.0f, y - 9000.0f, z }, { x + 9000.0f, y - 9000.0f, z }, { x, y + 9000.0f, z } }));
}

TEST("body laying: a body in deep water is reached by swimming, one under the bed or over the water is not")
{
	CHECK(BodyRules::Swum(-500.0f, 0.0f, -510.0f));
	CHECK(BodyRules::Swum(-500.0f, 0.0f, std::nullopt));  // inside, the bed's height is not known
	CHECK(!BodyRules::Swum(-600.0f, 0.0f, -510.0f));      // fell through the bed
	CHECK(!BodyRules::Swum(10.0f, 0.0f, -510.0f));
	CHECK(!BodyRules::Swum(-500.0f, std::nullopt, -510.0f));
}

TEST("body laying: one moved here since it came to rest is left, one still falling or only settling is not")
{
	using State = BodyRules::Lying::State;
	const auto       t0 = Steady::now();
	BodyRules::Lying lying;
	CHECK(lying.Look(Skeleton(0.0f), t0) == State::kFalling);
	CHECK(lying.Look(Skeleton(400.0f), t0 + 500ms) == State::kFalling);  // its own fall, however far
	CHECK(lying.Look(Skeleton(401.0f), t0 + 1s) == State::kFalling);
	CHECK(lying.Look(Skeleton(401.0f), t0 + 1500ms) == State::kAtRest);
	CHECK(lying.Look(Skeleton(450.0f), t0 + 2s) == State::kAtRest);  // nudged
	CHECK(lying.Look(Skeleton(400.0f + BodyRules::CORPSE_SLACK + 1.0f), t0 + 3s) == State::kMoved);
	BodyRules::Lying slides;
	CHECK(slides.Look(Skeleton(0.0f), t0) == State::kFalling);
	CHECK(slides.Look(Skeleton(500.0f), t0 + BodyRules::GIVE_UP) == State::kAtRest);  // for ever: taken as it is then
}

TEST("body laying: whether a body can be reached is asked again only once it moved")
{
	BodyRules::Asked asked;
	int              times = 0;
	const auto       ask = [&] { return ++times == 1; };
	CHECK(asked.Of(Skeleton(0.0f), ask));
	CHECK(asked.Of(Skeleton(1.0f), ask));
	CHECK(times == 1);
	CHECK(!asked.Of(Skeleton(10.0f), ask));
	CHECK(!asked.Of(Skeleton(10.5f), ask));
	CHECK(times == 2);
}

TEST("body settle: at rest once no bone moved MOVE_EPSILON for STILL_FOR, never before MIN_FALL; a body that slides for ever is given up on")
{
	const auto        t = Steady::now();
	BodyRules::Settle settle{ Skeleton(1000.0f), t };
	CHECK(!settle.Look(Skeleton(1040.0f), true, t + 250ms));
	CHECK(!settle.Look(Skeleton(1060.0f), true, t + 500ms));
	CHECK(!settle.Look(Skeleton(1061.0f), true, t + 1000ms));  // under MOVE_EPSILON
	CHECK(settle.Look(Skeleton(1061.5f), true, t + 1500ms));
	CHECK(!settle.GaveUp());
	CHECK(settle.Bones() == Skeleton(1060.0f));

	BodyRules::Settle lying{ Skeleton(), t };
	CHECK(!lying.Look(Skeleton(), true, t + 250ms));
	CHECK(lying.Look(Skeleton(), true, t + BodyRules::STILL_FOR));

	BodyRules::Settle sliding{ Skeleton(), t };
	bool rested = false;
	for (int i = 1; i <= 60 && !rested; ++i) {
		rested = sliding.Look(Skeleton(1000.0f + 5.0f * static_cast<float>(i)), true, t + std::chrono::milliseconds(250 * i));
	}
	CHECK(rested);
	CHECK(sliding.GaveUp());

	// A bone that comes or goes (its 3D changed) is a move.
	BodyRules::Settle changing{ Skeleton(), t };
	auto              fewer = Skeleton();
	fewer.pop_back();
	CHECK(!changing.Look(fewer, true, t + 900ms));
	CHECK(!changing.Look(fewer, true, t + 1500ms));
	CHECK(changing.Look(fewer, true, t + 1900ms));
}

TEST("body waiting: the newest rest of each body waits until laid; a fall waits FALL_WAIT for its death; at most MAX_WAITING rests")
{
	const auto         t = Steady::now();
	BodyRules::Waiting waiting;
	waiting.Rest(Rest());
	waiting.Rest(Rest(SOLDIER, 1300.0f));
	waiting.Rest(Rest(INNKEEPER));
	CHECK(waiting.Rests() == 2u);
	float      laidAt = 0.0f;
	const auto layOnlySoldier = [&](const Body& a_body) {
		if (a_body.key == SOLDIER) {
			laidAt = a_body.x;
			return true;
		}
		return false;
	};
	CHECK(waiting.TryRests([](const Protocol::NpcKey&) { return true; }, layOnlySoldier) == 1u);
	CHECK(laidAt == 1300.0f);
	CHECK(waiting.HasRest(INNKEEPER));

	waiting.Fall(Fall(), t);
	waiting.Fall(Fall(INNKEEPER), t);
	const auto pushOnlyInnkeeper = [](const Body& a_body) { return a_body.key == INNKEEPER; };
	CHECK(waiting.TryFalls(t + 1s, pushOnlyInnkeeper) == 1u);
	CHECK(waiting.Falls() == 1u);
	const auto pushNone = [](const Body&) { return false; };
	CHECK(waiting.TryFalls(t + BodyRules::FALL_WAIT, pushNone) == 0u);
	CHECK(waiting.Falls() == 0u);
	CHECK(waiting.late == 1u);

	CHECK(waiting.Rests() == 0u);  // the innkeeper fell again: its old rest went
	waiting.Rest(Rest(INNKEEPER));
	waiting.Forget(INNKEEPER);
	CHECK(waiting.Rests() == 0u);
	for (std::uint32_t i = 0; i < BodyRules::MAX_WAITING + 2; ++i) {
		waiting.Rest(Rest({ 0x00300000 + i, 0 }));
	}
	CHECK(waiting.Rests() == BodyRules::MAX_WAITING);
	CHECK(waiting.refused == 2u);
	waiting.Clear();
	CHECK(waiting.Rests() == 0u);

	// A fall's velocity is capped and finite.
	const auto capped = BodyRules::Capped({ 0.0f, 0.0f, 3.0f * Protocol::MAX_OBJECT_SPEED });
	CHECK(std::fabs(capped.z - Protocol::MAX_OBJECT_SPEED) < 0.5f);
	CHECK(BodyRules::Capped({ std::nanf(""), 0.0f, 0.0f }) == BodyRules::Vec{});
}

TEST("body settle: a dead one its animation still has, however still, is not at rest; its rest counts from its ragdoll, and GIVE_UP still ends it")
{
	const auto        t = Steady::now();
	BodyRules::Settle held{ Skeleton(), t };
	for (int i = 1; i <= 12; ++i) {
		CHECK(!held.Look(Skeleton(), false, t + std::chrono::milliseconds(250 * i)));  // three seconds held still in a move's clip
	}
	CHECK(!held.Look(Skeleton(30.0f), true, t + 3250ms));
	CHECK(!held.Look(Skeleton(30.0f), true, t + 4s));
	CHECK(held.Look(Skeleton(30.0f), true, t + 4250ms));
	CHECK(!held.GaveUp());
	CHECK(held.Bones() == Skeleton(30.0f));

	BodyRules::Settle never{ Skeleton(), t };  // no ragdoll ever comes
	CHECK(!never.Look(Skeleton(), false, t + BodyRules::GIVE_UP - 250ms));
	CHECK(never.Look(Skeleton(), false, t + BodyRules::GIVE_UP));
	CHECK(never.GaveUp());
}

TEST("body down: a copy is laid once out of its pair and in its ragdoll for DEAD_FOR; one whose ragdoll never comes after GIVE_UP; alive again it begins anew")
{
	const auto      t = Steady::now();
	BodyRules::Down plain;
	CHECK(!plain.Look(true, false, true, t));
	CHECK(!plain.Look(true, false, true, t + BodyRules::DEAD_FOR - 1ms));
	CHECK(plain.Look(true, false, true, t + BodyRules::DEAD_FOR));

	BodyRules::Down moved;  // dead in a friend's kill move, its attacker playing on for four seconds
	for (int i = 0; i <= 8; ++i) {
		CHECK(!moved.Look(true, true, i > 4, t + std::chrono::milliseconds(500 * i)));
	}
	CHECK(!moved.Look(true, false, true, t + 4500ms));
	CHECK(!moved.Look(true, false, true, t + 6s));
	CHECK(moved.Look(true, false, true, t + 4500ms + BodyRules::DEAD_FOR));

	BodyRules::Down late;  // its death animation first
	CHECK(!late.Look(true, false, false, t));
	CHECK(!late.Look(true, false, false, t + 3s));
	CHECK(!late.Look(true, false, true, t + 4s));
	CHECK(late.Look(true, false, true, t + 4s + BodyRules::DEAD_FOR));

	BodyRules::Down never;
	CHECK(!never.Look(true, false, false, t));
	CHECK(!never.Look(true, false, false, t + BodyRules::GIVE_UP));
	CHECK(never.Look(true, false, false, t + BodyRules::GIVE_UP + BodyRules::DEAD_FOR));

	CHECK(!plain.Look(false, false, false, t + 20s));
	CHECK(!plain.Look(true, false, true, t + 21s));
	CHECK(plain.Look(true, false, true, t + 21s + BodyRules::DEAD_FOR));
}

TEST("body waiting: a rest goes with the life it is of: an NPC the session had dead and has alive again is not laid there when it dies next")
{
	BodyRules::Waiting waiting;
	bool               dead = false;
	int                asked = 0;
	const auto         isDead = [&](const Protocol::NpcKey&) { return dead; };
	const auto         notYet = [&](const Body&) { return ++asked, false; };
	waiting.Rest(Rest());
	CHECK(waiting.TryRests(isDead, notYet) == 0u);  // its death not heard yet: it waits
	CHECK(waiting.HasRest(SOLDIER));
	dead = true;
	CHECK(waiting.TryRests(isDead, notYet) == 0u);
	CHECK(waiting.HasRest(SOLDIER));
	CHECK(asked == 2);
	dead = false;  // its next life
	CHECK(waiting.TryRests(isDead, notYet) == 0u);
	CHECK(!waiting.HasRest(SOLDIER));
	CHECK(waiting.risen == 1u);
	CHECK(asked == 2);
	waiting.Rest(Rest(SOLDIER, 1300.0f));  // and that one's body is its own
	dead = true;
	CHECK(waiting.TryRests(isDead, [](const Body& a_body) { return a_body.x == 1300.0f; }) == 1u);
}

TEST("body beside: a limb that settled otherwise is named, and keeps its lengths; a body moved whole is in its place; one pulled apart is stretched")
{
	const auto bone = [](std::uint32_t a_name, float a_x, float a_z) {
		Protocol::Bone out;
		out.name = a_name;
		out.x = a_x;
		out.z = a_z;
		return out;
	};
	const std::vector<std::pair<std::uint32_t, std::uint32_t>> joints{ { 2, 1 }, { 3, 2 } };  // 1 the pelvis, 2 on it, 3 on 2
	const std::vector<Protocol::Bone> there{ bone(1, 0.0f, 0.0f), bone(2, 30.0f, 0.0f), bone(3, 30.0f, 20.0f) };
	const auto near = [](float a_one, float a_other) { return std::abs(a_one - a_other) < 0.01f; };

	const auto moved = BodyRules::BesideOf({ bone(1, 750.0f, 5.0f), bone(2, 780.0f, 5.0f), bone(3, 780.0f, 25.0f) }, there, 1, joints);
	CHECK((near(moved.way.x, 750.0f) && near(moved.way.z, 5.0f)));
	CHECK(moved.furthest == 0u);
	CHECK((near(moved.off, 0.0f) && near(moved.stretch, 0.0f)));

	const auto settled = BodyRules::BesideOf({ bone(1, 750.0f, 0.0f), bone(2, 780.0f, 0.0f), bone(3, 800.0f, 0.0f) }, there, 1, joints);  // it fell over sideways
	CHECK(settled.furthest == 3u);
	CHECK(near(settled.off, std::hypot(20.0f, 20.0f)));
	CHECK(near(settled.stretch, 0.0f));

	const auto torn = BodyRules::BesideOf({ bone(1, 750.0f, 0.0f), bone(2, 780.0f, 0.0f), bone(3, 780.0f, 60.0f) }, there, 1, joints);
	CHECK(torn.furthest == 3u);
	CHECK(near(torn.stretch, 40.0f));
	CHECK(torn.joints == joints.size());

	CHECK(BodyRules::BesideOf({ bone(1, 0.0f, 0.0f), bone(2, 30.0f, 9.0f), bone(3, 30.0f, 23.0f) }, there, 1, joints).furthest == 2u);  // the furthest, not the last
	CHECK(BodyRules::BesideOf(there, there, 9, joints).furthest == 0u);  // no such root: nothing is said
	// No joint in both: the length differs by nothing, but nothing was compared.
	CHECK(BodyRules::BesideOf(there, there, 1, {}).joints == 0u);
	CHECK(BodyRules::BesideOf(there, there, 1, { { 2, 9 } }).joints == 0u);
}

TEST("body down: in the game, one its pair holds or not in its ragdoll is not laid, nor said at rest, and a rest is asked whether the session has it dead")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("const bool inPair = Pairs::Held(actor.get());"));
	CHECK(has("if (!down[a_rest.key].Look(true, inPair, Ragdolling("));
	CHECK(has("&& !Pairs::Held(actor.get());"));
	CHECK(has("settle.Look(JustBones(bones), falls, a_now)"));
	CHECK(has("if (laying == BodyRules::Laying::kLeave) {\n\t\t\t\t++counts.outOfReach;"));
	CHECK(has("waiting.TryRests(NpcSync::DeadInSession,"));
	CHECK(has("bool DeadInSession(const Protocol::NpcKey& a_key) { return sessionDead.contains(a_key); }"));
}

TEST("body bones: in the game, a broken bone is counted and kept, and refuses the push and the read-back too")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("one.bone.rot = BodyRules::RotationOf("));
	CHECK(has("counts.badPoses += std::ranges::count_if(found,"));
	CHECK(has("if (BodyRules::AnyBroken(JustBones(bones))) {\n\t\t\t\tlogs::info("));
	CHECK(has("return BodyRules::PartedOf(BonesOf(a_actor, Take::kAll));"));
	CHECK(has("!BodyRules::ReadsBack(JustBones(after.ragdoll), after.carried.size(), fresh.size(), carried.size())"));
}

TEST("body laying: from as far off as a pose is written, and from any depth under it")
{
	const BodyRules::Vec there{ 3659.0f, -14693.0f, -5341.0f };
	CHECK(BodyRules::MayLay({ 7830.0f, -14633.0f, -4866.0f }, there));   // seen in a game: where the engine put one that fell
	CHECK(BodyRules::MayLay({ 3676.0f, -14776.0f, -21652.0f }, there));  // seen in a game: as it fell
	CHECK(BodyRules::MayLay({ 3676.0f, -14776.0f, -900000.0f }, there));
	CHECK(!BodyRules::MayLay({ 3676.0f, -14776.0f, 9000.0f }, there));
	CHECK(!BodyRules::MayLay({ 23676.0f, -14776.0f, -21652.0f }, there));
	const float nan = std::numeric_limits<float>::quiet_NaN();
	CHECK(!BodyRules::MayLay({ nan, 0.0f, 0.0f }, there));
	CHECK(!BodyRules::MayLay({ 0.0f, 0.0f, 0.0f }, { 0.0f, nan, 0.0f }));
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::Read(*root / "src" / "game" / "Bodies.cpp");
	CHECK(code.contains("!BodyRules::MayLay(At(actor.get()), there)"));
	CHECK(code.contains("!BodyRules::MayLay(BodyRules::At(one.bone), BodyRules::At(*to))"));
}
