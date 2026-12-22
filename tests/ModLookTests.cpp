#include "pch.h"

#include "FormTranslate.h"
#include "ModLooks.h"
#include "ServerFixture.h"
#include "Test.h"

#include <limits>

// What looks mods add to a character (common/ModLooks.h): the runs of bytes, their parts, and the server that keeps them.

using MT = Protocol::MessageType;
using Kind = Protocol::ModLookKind;

namespace
{
	std::vector<ModLooks::Slider> Body(std::size_t a_count = 3)
	{
		std::vector<ModLooks::Slider> sliders;
		for (std::size_t i = 0; i < a_count; ++i) {
			sliders.push_back({ std::format("Slider{:05}", i), 0.25f + static_cast<float>(i % 7) });
		}
		return sliders;
	}

	// a_bytes' parts as a game sends them.
	std::vector<Protocol::ModLookPart> Parts(ModLooks::Bytes a_bytes, std::uint32_t a_player = 0)
	{
		ModLooks::Outbox out;
		out.Put(a_player, Kind::kSliders, std::make_shared<const ModLooks::Bytes>(std::move(a_bytes)));
		std::vector<Protocol::ModLookPart> parts;
		while (auto part = out.Next()) {
			parts.push_back(std::move(*part));
		}
		return parts;
	}

	void Say(Fixture& a_f, PeerId a_peer, const std::vector<ModLooks::Slider>& a_sliders)
	{
		for (const auto& part : Parts(ModLooks::EncodeSliders(a_sliders))) {
			a_f.fake->Deliver(a_peer, Protocol::Encode(part));
		}
	}

	// The next whole body a_peer is sent, and whose it is.
	std::pair<std::uint32_t, std::vector<ModLooks::Slider>> NextBody(Fixture& a_f, PeerId a_peer)
	{
		ModLooks::Assembler in;
		for (;;) {
			const auto packet = a_f.fake->WaitFor(a_peer, static_cast<std::uint8_t>(MT::kModLook));
			REQUIRE(packet);
			const auto part = Protocol::DecodeModLookPart(*packet);
			REQUIRE(part);
			if (const auto whole = in.Add(*part)) {
				const auto sliders = ModLooks::DecodeSliders(*whole);
				REQUIRE(sliders);
				return { part->player, *sliders };
			}
		}
	}

	std::size_t PartsQueued(Fixture& a_f, PeerId a_peer)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_f.fake->Take(a_peer), [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kModLook; }));
	}
}

TEST("mod looks: sliders read back as written, and an empty body does")
{
	const auto body = Body(40);
	CHECK(ModLooks::DecodeSliders(ModLooks::EncodeSliders(body)) == body);
	CHECK(ModLooks::DecodeSliders(ModLooks::EncodeSliders({})) == std::vector<ModLooks::Slider>{});
	CHECK(ModLooks::Valid(Kind::kSliders, ModLooks::EncodeSliders(body)));
}

TEST("mod looks: only sliders that change the body and can be sent go, each once, by name")
{
	std::size_t left = 99;
	const auto  sent = ModLooks::Sendable({ { "Waist", 0.5f }, { "Arms", -1.0f }, { "Legs", 0.0f }, { "Waist", 0.5f }, { "", 1.0f },
											  { "Far", 1000.0f }, { "Odd", std::numeric_limits<float>::quiet_NaN() }, { std::string(256, 'a'), 1.0f } },
		 left);
	CHECK(sent == std::vector<ModLooks::Slider>({ { "Arms", -1.0f }, { "Waist", 0.5f } }));
	CHECK(left == 4u);
	CHECK(ModLooks::DecodeSliders(ModLooks::EncodeSliders(sent)) == sent);

	auto many = Body(ModLooks::MAX_SLIDERS + 2);
	for (auto& slider : many) {
		slider.name.resize(ModLooks::MAX_SLIDER_NAME, 'x');  // the longest names, the most of them: still within the kind's size
	}
	const auto most = ModLooks::EncodeSliders(ModLooks::Sendable(many, left));
	CHECK(left == 2u);
	CHECK(most.size() == ModLooks::MaxSize(Kind::kSliders));
	CHECK(ModLooks::Valid(Kind::kSliders, most));
}

TEST("mod looks: a body is the same but for what a sum of floats loses")
{
	CHECK(ModLooks::SameBody({ { "Arms", 0.3f } }, { { "Arms", 0.1f + 0.2f } }));
	CHECK(!ModLooks::SameBody({ { "Arms", 0.3f } }, { { "Arms", 0.31f } }));
	CHECK(!ModLooks::SameBody({ { "Arms", 0.3f } }, { { "Legs", 0.3f } }));
	CHECK(!ModLooks::SameBody({ { "Arms", 0.3f } }, {}));
}

TEST("mod looks: sliders that do not hold are refused whole")
{
	const auto refused = [](std::vector<ModLooks::Slider> a_sliders) { return !ModLooks::DecodeSliders(ModLooks::EncodeSliders(a_sliders)); };
	CHECK(!refused({ { "Arms", 1.0f }, { "Waist", 1.0f } }));
	CHECK(refused({ { "Waist", 1.0f }, { "Arms", 1.0f } }));  // out of order
	CHECK(refused({ { "Arms", 1.0f }, { "Arms", 2.0f } }));   // twice
	CHECK(refused({ { "", 1.0f } }));
	CHECK(refused({ { "Arms", 0.0f } }));
	CHECK(refused({ { "Arms", 100.5f } }));
	CHECK(refused({ { "Arms", std::numeric_limits<float>::infinity() } }));
	CHECK(refused({ { "Arms", std::numeric_limits<float>::quiet_NaN() } }));
	CHECK(refused({ { "Arm\xC3\xA9", 1.0f } }));

	auto bytes = ModLooks::EncodeSliders(Body());
	bytes.push_back(0);
	CHECK(!ModLooks::Valid(Kind::kSliders, bytes));  // bytes left over
	bytes.resize(bytes.size() - 2);
	CHECK(!ModLooks::Valid(Kind::kSliders, bytes));  // cut short
	CHECK(!ModLooks::Valid(Kind::kSliders, {}));
	Protocol::Writer w;
	w.U16(static_cast<std::uint16_t>(ModLooks::MAX_SLIDERS + 1));
	CHECK(!ModLooks::Valid(Kind::kSliders, w.Data()));
}

TEST("mod looks protocol: a part reads back as written, as message 111, and carries no forms")
{
	static_assert(Protocol::VERSION >= 49);
	static_assert(static_cast<std::uint8_t>(MT::kModLook) == 111);
	CHECK(!FormTranslate::CarriesForms(MT::kModLook));
	Protocol::ModLookPart part{ .player = 7, .kind = Kind::kSliders, .index = 2, .count = 3, .bytes = { 1, 2, 3 } };
	CHECK(Protocol::DecodeModLookPart(Protocol::Encode(part)) == part);
	part.bytes.assign(Protocol::MAX_MOD_LOOK_PART, 9);
	CHECK(Protocol::DecodeModLookPart(Protocol::Encode(part)) == part);

	auto bytes = Protocol::Encode(part);
	bytes.push_back(0);
	CHECK(!Protocol::DecodeModLookPart(bytes));
	bytes.resize(bytes.size() - 2);
	CHECK(!Protocol::DecodeModLookPart(bytes));
	part.index = 3;  // past the count
	CHECK(!Protocol::DecodeModLookPart(Protocol::Encode(part)));
	part.index = part.count = 0;
	CHECK(!Protocol::DecodeModLookPart(Protocol::Encode(part)));
	bytes = Protocol::Encode(Protocol::ModLookPart{});
	bytes[5] = Protocol::MOD_LOOK_KINDS;  // a kind this version does not know
	CHECK(!Protocol::DecodeModLookPart(bytes));
}

TEST("mod looks: a run is put together from its parts in order, and only whole")
{
	const auto run = ModLooks::EncodeSliders(Body(1000));
	const auto parts = Parts(run);
	REQUIRE(parts.size() >= 3u);
	CHECK(parts.size() == ModLooks::PartsOf(run.size()));

	ModLooks::Assembler in;
	for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
		CHECK(!in.Add(parts[i]));
	}
	CHECK(in.Add(parts.back()) == run);
	CHECK(in.Held() == 0u);

	// One left out: nothing comes of the rest, and nothing is held.
	CHECK(!in.Add(parts[0]));
	CHECK(!in.Add(parts[2]));
	CHECK(in.Held() == 0u);
	CHECK(!in.Add(parts.back()));

	// A new start in the middle: the new run alone.
	CHECK(!in.Add(parts[0]));
	const auto small = ModLooks::EncodeSliders(Body(2));
	CHECK(in.Add(Parts(small)[0]) == small);

	// A part short of full that is not the last, another count in the middle, or a count past the kind's size.
	auto odd = parts[0];
	odd.bytes.pop_back();
	CHECK(!in.Add(odd));
	CHECK(in.Held() == 0u);
	CHECK(!in.Add(parts[0]));
	odd = parts[1];
	++odd.count;
	CHECK(!in.Add(odd));
	CHECK(in.Held() == 0u);
	odd = parts[0];
	odd.count = 0xFFFF;
	CHECK(!in.Add(odd));
	CHECK(in.Held() == 0u);
}

TEST("mod looks: a newer run takes the place of one not finished, and one who left is sent no more of")
{
	const auto       big = std::make_shared<const ModLooks::Bytes>(ModLooks::EncodeSliders(Body(1000)));
	const auto       small = std::make_shared<const ModLooks::Bytes>(ModLooks::EncodeSliders(Body(1)));
	ModLooks::Outbox out;
	out.Put(4, Kind::kSliders, big);
	REQUIRE(out.Next());
	out.Put(4, Kind::kSliders, small);
	const auto part = out.Next();
	REQUIRE(part);
	CHECK(part->player == 4u);
	CHECK(part->index == 0);
	CHECK(part->count == 1);
	CHECK(part->bytes == *small);
	CHECK(out.Empty());

	out.Put(4, Kind::kSliders, big);
	out.Put(5, Kind::kSliders, small);
	out.Forget(4);
	const auto other = out.Next();
	REQUIRE(other);
	CHECK(other->player == 5u);
	CHECK(!out.Next());
}

TEST("mod looks: ours goes once it holds still, once, and never while an editor is open")
{
	const auto       none = ModLooks::EncodeSliders({});
	const auto       one = ModLooks::EncodeSliders(Body(1));
	const auto       two = ModLooks::EncodeSliders(Body(2));
	ModLooks::Settle settle;
	CHECK(!settle.Next(none, false));
	CHECK(settle.Next(none, false) == none);  // nothing in it: said too
	CHECK(!settle.Next(one, false));
	CHECK(settle.Next(one, false) == one);
	CHECK(!settle.Next(one, false));
	CHECK(!settle.Next(two, true));
	CHECK(!settle.Next(two, true));
	CHECK(!settle.Next(two, false));
	CHECK(settle.Next(two, false) == two);
	CHECK(!settle.Next(none, false));
	CHECK(settle.Next(none, false) == none);  // had something: that it is gone is said
	settle.Reset();
	CHECK(!settle.Next(none, false));
	CHECK(settle.Next(none, false) == none);  // a new connection: said again
}

TEST("mod looks server: a body goes to the others and to a late joiner, whole, its player named")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto body = Body(1000);  // several parts
	Say(f, 1, body);
	CHECK((NextBody(f, 2) == std::pair{ 1u, body }));

	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	CHECK((NextBody(f, 3) == std::pair{ 1u, body }));

	// The same again is not passed on; a new one is, and takes the kept one's place.
	Say(f, 1, body);
	Say(f, 1, Body(2));
	CHECK((NextBody(f, 2) == std::pair{ 1u, Body(2) }));
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	CHECK((NextBody(f, 4) == std::pair{ 1u, Body(2) }));
	CHECK(PartsQueued(f, 1) == 0u);  // never back to its own player
}

TEST("mod looks server: a run that does not hold is dropped, and the one kept before stays")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	Say(f, 1, Body(3));
	CHECK((NextBody(f, 2) == std::pair{ 1u, Body(3) }));

	Say(f, 1, { { "Waist", 1.0f }, { "Arms", 1.0f } });  // out of order
	auto parts = Parts(ModLooks::EncodeSliders(Body(1000)));
	parts.erase(parts.begin() + 1);  // a part missing
	for (const auto& part : parts) {
		f.fake->Deliver(1, Protocol::Encode(part));
	}
	REQUIRE(f.fake->Settle());
	Say(f, 1, Body(4));  // in the same connection, after them: only this comes
	CHECK((NextBody(f, 2) == std::pair{ 1u, Body(4) }));
}

TEST("mod looks server: parts go out at their own pace, and what else is said goes between them")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto body = Body(4000);
	REQUIRE(ModLooks::PartsOf(ModLooks::EncodeSliders(body).size()) >= 16u);
	(void)f.fake->Take(2);  // what they were told at their own welcome
	Say(f, 1, body);
	REQUIRE(f.fake->WaitFor(2, static_cast<std::uint8_t>(MT::kModLook)));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));  // while the parts go
	bool        heard = false;  // of the one who joined
	std::size_t after = 0;      // parts that came after it
	for (bool last = false; !last;) {
		const auto packets = f.fake->TakeThrough(2, static_cast<std::uint8_t>(MT::kModLook));
		REQUIRE(!packets.empty());
		for (const auto& packet : packets) {
			heard = heard || Protocol::PeekType(packet) == MT::kPlayerJoined;
		}
		const auto part = Protocol::DecodeModLookPart(packets.back());
		REQUIRE(part);
		after += heard ? 1 : 0;
		last = part->index + 1 == part->count;
	}
	CHECK(heard);
	CHECK(after >= 2u);
}
