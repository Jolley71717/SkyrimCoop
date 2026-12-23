#include "BodyShapes.h"
#include "ModLooks.h"
#include "ServerFixture.h"
#include "Test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace
{
	using BodyShapes::Point;
	using Kind = ModLooks::Kind;
	using MT = Protocol::MessageType;

	constexpr std::size_t STRIDE = 28;  // place and one more (16), texture place (4), normal (4), tangent (4)

	// A flat square in the ground plane, two triangles, its fourth and fifth vertex at one place (a seam in the texture).
	struct Square
	{
		std::vector<std::uint8_t>  bytes = std::vector<std::uint8_t>(5 * STRIDE);
		std::vector<std::uint16_t> triangles{ 0, 1, 2, 3, 4, 0 };
		std::vector<Point>         points{ { 0, 0, 0 }, { 10, 0, 0 }, { 10, 10, 0 }, { 10, 10, 0 }, { 0, 10, 0 } };

		Square()
		{
			for (std::size_t i = 0; i < 5; ++i) {
				auto* const vertex = bytes.data() + i * STRIDE;
				std::memcpy(vertex, points[i].data(), 12);
				const float third = 0.0f;  // of (0, 1, 0)
				std::memcpy(vertex + 12, &third, 4);
				vertex[16] = static_cast<std::uint8_t>(i);
				const std::uint8_t normal[4]{ 128, 128, 255, 255 };   // up
				const std::uint8_t tangent[4]{ 255, 128, 128, 128 };  // along x
				std::memcpy(vertex + 20, normal, 4);
				std::memcpy(vertex + 24, tangent, 4);
			}
		}
		BodyShapes::Vertices Vertices() { return { .bytes = bytes, .stride = STRIDE, .normal = 20, .tangent = 24 }; }
		[[nodiscard]] int    Byte(std::size_t a_vertex, std::size_t a_at) const { return bytes[a_vertex * STRIDE + a_at]; }
	};

	bool Near(int a_one, int a_other) { return std::abs(a_one - a_other) <= 2; }

	BodyShapes::Places Body(std::size_t a_points)
	{
		BodyShapes::Places places{ .mesh = 11, .shape = 22 };
		for (std::size_t i = 0; i < a_points; ++i) {
			places.points.push_back({ static_cast<float>(i % 60) - 30.0f, static_cast<float>(i % 17), static_cast<float>(i % 120) });
		}
		return places;
	}

	void Say(Fixture& a_f, PeerId a_peer, std::uint32_t a_to, Kind a_kind, ModLooks::Bytes a_bytes)
	{
		ModLooks::Outbox out;
		out.Put(a_to, a_kind, std::make_shared<const ModLooks::Bytes>(std::move(a_bytes)));
		while (const auto part = out.Next()) {
			a_f.fake->Deliver(a_peer, Protocol::Encode(*part));
		}
	}

	// The next whole run a_peer is sent: whose it is, of what kind, the bytes.
	std::tuple<std::uint32_t, Kind, ModLooks::Bytes> NextRun(Fixture& a_f, PeerId a_peer)
	{
		std::array<ModLooks::Assembler, Protocol::MOD_LOOK_KINDS> in;
		for (;;) {
			const auto packet = a_f.fake->WaitFor(a_peer, static_cast<std::uint8_t>(MT::kModLook));
			REQUIRE(packet);
			const auto part = Protocol::DecodeModLookPart(*packet);
			REQUIRE(part);
			if (auto whole = in[static_cast<std::size_t>(part->kind)].Add(*part)) {
				return { part->player, part->kind, std::move(*whole) };
			}
		}
	}

	std::size_t PartsQueued(Fixture& a_f, PeerId a_peer)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_f.fake->Take(a_peer), [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kModLook; }));
	}
}

TEST("body shapes: what is worn, what is asked for and the places read back, and what does not hold is refused")
{
	const std::vector<BodyShapes::Print> prints{ { .who = 1, .mesh = 2, .shape = 3, .points = 4 }, { .who = 9, .mesh = 2, .shape = 5, .points = 0xFFFF } };
	CHECK(BodyShapes::DecodePrints(BodyShapes::EncodePrints(prints)) == prints);
	CHECK(ModLooks::Valid(Kind::kShapes, BodyShapes::EncodePrints(prints)));
	CHECK(ModLooks::Valid(Kind::kShapes, BodyShapes::EncodePrints({})));
	CHECK(!ModLooks::Valid(Kind::kShapes, BodyShapes::EncodePrints({ prints[1], prints[0] })));
	CHECK(!ModLooks::Valid(Kind::kShapes, BodyShapes::EncodePrints({ { .who = 1 } })));  // no vertices
	CHECK(BodyShapes::EncodePrints(std::vector<BodyShapes::Print>(BodyShapes::MAX_PRINTS)).size() == ModLooks::MaxSize(Kind::kShapes));

	const BodyShapes::Wanted wanted{ .who = 1, .shape = 2, .proof = 3 };
	auto                     asked = BodyShapes::EncodeWanted(wanted);
	CHECK(BodyShapes::DecodeWanted(asked) == wanted);
	asked.pop_back();
	CHECK(!ModLooks::Valid(Kind::kShapeWanted, asked));

	const auto body = Body(BodyShapes::MAX_POINTS);
	const auto bytes = BodyShapes::EncodePlaces(body);
	CHECK(bytes.size() == ModLooks::MaxSize(Kind::kShapePlaces));
	const auto read = BodyShapes::DecodePlaces(bytes);
	REQUIRE(read);
	CHECK(read->mesh == body.mesh);
	CHECK(read->shape == body.shape);
	REQUIRE(read->points.size() == body.points.size());
	float most = 0.0f;
	for (std::size_t i = 0; i < body.points.size(); ++i) {
		for (std::size_t axis = 0; axis < 3; ++axis) {
			most = (std::max)(most, std::fabs(read->points[i][axis] - body.points[i][axis]));
		}
	}
	CHECK(most < 0.004f);

	CHECK(!BodyShapes::DecodePlaces(BodyShapes::EncodePlaces(Body(0))));
	auto far = Body(3);
	far.points[1][2] = 1500.0f;
	CHECK(!BodyShapes::DecodePlaces(BodyShapes::EncodePlaces(far)));
	auto cut = bytes;
	cut.pop_back();
	CHECK(!BodyShapes::DecodePlaces(cut));
	auto endless = BodyShapes::EncodePlaces(Body(3));
	const float infinity = std::numeric_limits<float>::infinity();
	std::memcpy(endless.data() + 18, &infinity, 4);  // the step
	CHECK(!BodyShapes::DecodePlaces(endless));
}

TEST("body shapes: only a shape of the same mesh within reach of ours fits")
{
	const auto ours = Body(50).points;
	auto       theirs = ours;
	theirs[7][2] += 12.0f;
	CHECK(BodyShapes::Fits(ours, theirs));
	theirs[7][2] = ours[7][2] + BodyShapes::MAX_MOVE + 1.0f;
	CHECK(!BodyShapes::Fits(ours, theirs));
	theirs = ours;
	theirs.pop_back();
	CHECK(!BodyShapes::Fits(ours, theirs));
	theirs = ours;
	theirs[3][0] = std::numeric_limits<float>::quiet_NaN();
	CHECK(!BodyShapes::Fits(ours, theirs));
}

TEST("body shapes: a mesh's fingerprints tell triangles and texture places apart, and the proof is not the one said")
{
	const std::vector<std::uint16_t> triangles{ 0, 1, 2, 2, 1, 3 };
	const std::vector<std::uint32_t> places{ 5, 6, 7, 8 };
	const auto                       said = BodyShapes::MeshOf(BodyShapes::Which::kSaid, triangles, places);
	CHECK(said == BodyShapes::MeshOf(BodyShapes::Which::kSaid, triangles, places));
	CHECK(said != BodyShapes::MeshOf(BodyShapes::Which::kProof, triangles, places));
	auto otherTriangles = triangles;
	std::swap(otherTriangles[0], otherTriangles[1]);
	CHECK(said != BodyShapes::MeshOf(BodyShapes::Which::kSaid, otherTriangles, places));
	auto otherPlaces = places;
	otherPlaces[3] = 9;
	CHECK(said != BodyShapes::MeshOf(BodyShapes::Which::kSaid, triangles, otherPlaces));

	auto points = Body(9).points;
	const auto shape = BodyShapes::ShapeOf(points);
	points[4][1] += 0.05f;
	CHECK(shape != BodyShapes::ShapeOf(points));
}

TEST("body shapes: a mesh takes the places, its light turns with it, and nothing else of it changes")
{
	Square flat;
	auto   same = flat;
	BodyShapes::Reshape(same.Vertices(), same.triangles, same.points);
	CHECK(same.bytes == flat.bytes);  // no change of shape, none at all

	// Stood up around the x axis: what faced up faces against y, both sides of the seam too; what ran along y runs up.
	auto               stood = flat;
	std::vector<Point> up;
	for (const auto& p : flat.points) {
		up.push_back({ p[0], 0.0f, p[1] });
	}
	BodyShapes::Reshape(stood.Vertices(), stood.triangles, up);
	CHECK(BodyShapes::PointsOf(stood.Vertices()) == up);
	for (std::size_t i = 0; i < 5; ++i) {
		CHECK(Near(stood.Byte(i, 20), 128));
		CHECK(Near(stood.Byte(i, 21), 0));
		CHECK(Near(stood.Byte(i, 22), 128));
		CHECK(Near(stood.Byte(i, 24), 255));  // along x still
		CHECK(Near(stood.Byte(i, 23), 128));  // the third direction's y ...
		CHECK(Near(stood.Byte(i, 27), 255));  // ... and z
		CHECK(stood.Byte(i, 16) == static_cast<int>(i));
	}

	// A mesh of another size, or a triangle that names no vertex: nothing written past it.
	auto other = flat;
	BodyShapes::Reshape(other.Vertices(), other.triangles, std::span{ up }.first(4));
	CHECK(other.bytes == flat.bytes);
	const std::vector<std::uint16_t> wild{ 0, 1, 900 };
	BodyShapes::Reshape(other.Vertices(), wild, up);
	CHECK(BodyShapes::PointsOf(other.Vertices()) == up);
}

TEST("body shapes: where two pieces of a mesh meet at a seam, both are lit as one surface")
{
	// Only the second triangle is lifted at its far corner: the vertices at the seam turn alike on both sides.
	Square flat;
	auto   points = flat.points;
	points[4][2] = 6.0f;
	BodyShapes::Reshape(flat.Vertices(), flat.triangles, points);
	CHECK(flat.Byte(2, 20) != 128);  // the first triangle's own corner there did not move
	for (std::size_t at = 20; at < 28; ++at) {
		CHECK(flat.Byte(2, at) == flat.Byte(3, at));
	}
}

TEST("body shapes: what is passed on goes one whole run after the other, and what waits is counted")
{
	ModLooks::Outbox out;
	const auto       big = std::make_shared<const ModLooks::Bytes>(BodyShapes::EncodePlaces(Body(2000)));
	const auto       small = std::make_shared<const ModLooks::Bytes>(BodyShapes::EncodePlaces(Body(3)));
	out.Put(7, Kind::kShapePlaces, big);
	REQUIRE(out.Next());
	out.Put(2, Kind::kShapePlaces, small);
	out.Put(7, Kind::kShapePlaces, small);
	CHECK(out.Waiting() == big->size() + 2 * small->size());
	ModLooks::Assembler                                 in;
	std::vector<std::pair<std::uint32_t, std::size_t>>  whole;
	ModLooks::Outbox                                    again;
	again.Put(7, Kind::kShapePlaces, big);
	REQUIRE(!in.Add(*again.Next()));  // the part already gone
	while (const auto part = out.Next()) {
		if (const auto run = in.Add(*part)) {
			whole.emplace_back(part->player, run->size());
		}
	}
	CHECK((whole == std::vector<std::pair<std::uint32_t, std::size_t>>{ { 7u, big->size() }, { 2u, small->size() }, { 7u, small->size() } }));
	CHECK(out.Waiting() == 0u);
	out.Put(2, Kind::kShapePlaces, small);
	out.Put(3, Kind::kShapePlaces, small);
	out.Forget(2);
	CHECK(out.Waiting() == small->size());
}

TEST("body shapes server: a shape goes to the one who asked, to nobody else and to nobody who joins later")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	const std::vector<BodyShapes::Print> prints{ { .who = 1, .mesh = 11, .shape = 22, .points = 2000 } };
	Say(f, 1, 0, Kind::kShapes, BodyShapes::EncodePrints(prints));
	CHECK((NextRun(f, 2) == std::tuple{ 1u, Kind::kShapes, BodyShapes::EncodePrints(prints) }));
	CHECK((NextRun(f, 3) == std::tuple{ 1u, Kind::kShapes, BodyShapes::EncodePrints(prints) }));

	const auto wanted = BodyShapes::EncodeWanted({ .who = 1, .shape = 22, .proof = 33 });
	Say(f, 2, 1, Kind::kShapeWanted, wanted);
	CHECK((NextRun(f, 1) == std::tuple{ 2u, Kind::kShapeWanted, wanted }));  // whose wish it is, as the server knows it
	const auto places = BodyShapes::EncodePlaces(Body(2000));
	Say(f, 1, 2, Kind::kShapePlaces, places);
	CHECK((NextRun(f, 2) == std::tuple{ 1u, Kind::kShapePlaces, places }));

	auto broken = places;
	broken.pop_back();
	Say(f, 1, 2, Kind::kShapePlaces, broken);
	Say(f, 1, 1, Kind::kShapePlaces, places);   // to themself
	Say(f, 1, 99, Kind::kShapePlaces, places);  // to nobody
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	CHECK((NextRun(f, 4) == std::tuple{ 1u, Kind::kShapes, BodyShapes::EncodePrints(prints) }));
	// These go after anything of their kind that was put in before them, so what comes first is all there was.
	const auto last = BodyShapes::EncodePlaces(Body(5));
	for (const std::uint32_t to : { 1u, 3u, 4u }) {
		Say(f, 2, to, Kind::kShapePlaces, last);
	}
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 }, PeerId{ 4 } }) {
		CHECK((NextRun(f, peer) == std::tuple{ 2u, Kind::kShapePlaces, last }));
	}
	Say(f, 1, 2, Kind::kShapePlaces, last);
	CHECK((NextRun(f, 2) == std::tuple{ 1u, Kind::kShapePlaces, last }));
}
