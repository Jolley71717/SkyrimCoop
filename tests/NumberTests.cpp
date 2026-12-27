// No number that is none (NaN) or endless comes off the wire or goes into the engine (common/Numbers.h).

#include "Hostile.h"
#include "SourceTree.h"
#include "Test.h"

#include "Numbers.h"
#include "game/EngineDrive.h"
#include "game/TurnTarget.h"

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace
{
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();
	constexpr std::array BAD{ NONE, ENDLESS, -ENDLESS };

	// Where a_packet's decoder reads a float, as places in the packet.
	std::set<std::size_t> FloatsOf(const ProtocolSamples::Sample& a_sample)
	{
		std::vector<const std::uint8_t*> found;
		Protocol::Reader::floatReads = &found;
		const bool read = a_sample.decode(a_sample.packet);
		Protocol::Reader::floatReads = nullptr;
		CHECK(read);
		std::set<std::size_t> out;
		const auto            begin = a_sample.packet.data();
		for (const auto at : found) {
			if (at >= begin && at < begin + a_sample.packet.size()) {
				out.insert(static_cast<std::size_t>(at - begin));
			}
		}
		return out;
	}

	using Vec = EngineDrive::Vec;

	// How the engine's bow aim leads a target, in our own words (TurnTarget.h): the time to where it will be, by where it
	// will be after that time, up to ten rounds or until two agree to 0.05 s.
	Vec Lead(const Vec& a_own, const Vec& a_target, const Vec& a_velocity, float a_arrow)
	{
		Vec   at = a_target;
		float last = 0.0f;
		for (int i = 0; i < 10; ++i) {
			const float time = (at - a_own).Length() / a_arrow;
			if (std::abs(time - last) < 0.05f) {
				break;
			}
			at = a_target + a_velocity * time;
			last = time;
		}
		return at;
	}

	float Heading(const Vec& a_way) { return std::atan(a_way.x / a_way.y); }
}

TEST("numbers: a message with a float that is no number is refused, whichever message and whichever float")
{
	std::size_t with = 0, floats = 0;
	for (const auto& sample : Hostile::Samples()) {
		if (sample.bare) {
			continue;
		}
		const auto places = FloatsOf(sample);
		with += places.empty() ? 0 : 1;
		floats += places.size();
		for (const auto at : places) {
			for (const float bad : BAD) {
				auto packet = sample.packet;
				std::memcpy(packet.data() + at, &bad, sizeof(bad));
				Test::Checked();
				if (sample.decode(packet)) {
					Test::Fail(__FILE__, __LINE__, std::format("{}: read with {} in the float at byte {}", sample.name, bad, at));
				}
			}
		}
	}
	Test::Print("  %zu floats in %zu messages\n", floats, with);
	CHECK(with >= 25);
	CHECK(floats >= 100);
}

TEST("numbers: a float comes off the wire one way only, so a new message has the check")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const std::regex another{ R"((Read|bit_cast|start_lifetime_as)<\s*(const\s+)?(float|double)\s*>|reinterpret_cast<\s*(const\s+)?(float|double)\s*\*\s*>)" };
	std::size_t      ways = 0;
	for (const auto& [file, code] : SourceTree::Code(*root, "common")) {
		for (std::sregex_iterator it{ code.begin(), code.end(), another }, end; it != end; ++it) {
			++ways;
			if (file != "common/Protocol.h" || it->str() != "Read<float>") {
				Test::Fail(__FILE__, __LINE__, file + ": " + it->str() + " reads a float past Reader::F32's check");
			}
		}
	}
	CHECK(ways == 1);
	for (const float bad : BAD) {
		Protocol::Writer w;
		w.F32(bad);
		w.F32(1.0f);
		Protocol::Reader r{ w.Data() };
		CHECK(r.F32() == 0.0f);
		CHECK(!r.Ok());
		CHECK(r.F32() == 0.0f);
	}
}

TEST("numbers: every number of ours the engine is given passes the gate first")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	// The engine's functions and fields that take a float of ours. The gate stands in the same statement, or in the few
	// lines before it (Numbers::Good over all of a pose at once).
	const std::regex write{ R"((->|\.)(SetPosition|SetAngle|SetHeading|SetPositionAndRotation|SetLinearVelocity(Impl)?|SetAngularVelocity|SetGraphVariableFloat|KnockExplosion|SetActorValue|RestoreActorValue|ModActorValue|SetScale)\()"
							R"(|(->|\.)(fallStartHeight|fallTime|linearVelocity|height|weight|charge|data\.angle\.[xyz]|(gameHour|gameDaysPassed|timeScale|global|next)->value|effectItem\.magnitude|elapsedSeconds) = )"
							R"(|(a_effect->duration|data\.(power|scale|magnitude)|next->value|global->value|rd\.velocity|\*a_translation|\*a_rotation) = |\bdrive\.Set\(|new RE::ExtraHealth\(|Projectile::ProjectileRot\{|CreateReferenceAtLocation\()" };
	// Nothing of ours in it: numbers written out, or none.
	const std::regex plain{ R"((, |= |\()(\{\}|RE::hkVector4\{ 0\.0f \}|a_wait \? 1\.0f : 0\.0f|-?\d+\.\d+f)\)?;)" };
	// What only looks like one: our own records (a message's field, not the engine's).
	const std::regex ours{ R"(^\s*(|shot|item|kind|marks|face|looks|one|own|out|ours|state|slot|msg)\.)" };
	std::size_t      found = 0;
	for (const auto& [file, code] : SourceTree::Code(*root, "src/game")) {
		if (!file.ends_with(".cpp")) {
			continue;
		}
		std::vector<std::string> lines;
		std::istringstream       text{ code };
		for (std::string line; std::getline(text, line);) {
			lines.push_back(line);
		}
		for (std::size_t i = 0; i < lines.size(); ++i) {
			if (!std::regex_search(lines[i], write) || std::regex_search(lines[i], plain) || std::regex_search(lines[i], ours)) {
				continue;
			}
			++found;
			bool gated = false;
			for (std::size_t back = 0; back <= 12 && back <= i && !gated; ++back) {
				// A line of its own gate, or an earlier check of the whole; another write's own Or or Point says nothing of this one.
				gated = lines[i - back].contains(back == 0 ? "Numbers::" : "Numbers::Good(");
			}
			Test::Checked();
			if (!gated) {
				Test::Fail(file.c_str(), static_cast<int>(i + 1), "a number goes into the engine past the gate: " + lines[i]);
			}
		}
	}
	Test::Print("  %zu engine writes\n", found);
	CHECK(found >= 45);
}

TEST("numbers: the gate keeps the last good value, whole, and tells the log once of each field")
{
	static std::vector<std::string> told;
	told.clear();
	const auto before = Numbers::say.exchange([](std::string_view a_field) { told.emplace_back(a_field); });
	for (const float bad : BAD) {
		CHECK(Numbers::Or(bad, 3.0f, "a test's turn") == 3.0f);
		CHECK(Numbers::Or(bad, bad, "a test's turn") == 0.0f);
		const auto kept = Numbers::Point(Vec{ 1.0f, bad, 2.0f }, Vec{ 7.0f, 8.0f, 9.0f }, "a test's place");
		CHECK(kept.x == 7.0f && kept.y == 8.0f && kept.z == 9.0f);
		const auto none = Numbers::Point(Vec{ bad, 1.0f, 2.0f }, Vec{ 7.0f, bad, 9.0f }, "a test's place");
		CHECK(none.x == 7.0f && none.y == 0.0f && none.z == 9.0f);
	}
	CHECK(Numbers::Or(5.0f, 3.0f, "never said") == 5.0f);
	Numbers::say = before;
	const std::vector<std::string> once{ "a test's turn", "a test's place" };
	CHECK(told == once);
}

TEST("numbers: a bow's aim ahead of a target the engine moves madly runs away, and is not passed on")
{
	const Vec   own{ 6061.0f, -14499.0f, -5035.0f }, dragon{ 1526.0f, -20169.0f, -2252.0f };
	const float arrow = 2655.0f;
	// As read in a game that stood still: the dragon's copy's step of 3,144 units in 0.023 s was its speed.
	const Vec  mad{ 34460.0f, -118381.0f, 59041.0f };
	const auto away = Lead(own, dragon, mad, arrow);
	CHECK(!TurnTarget::Holds({ 2, away.x, away.y, away.z, 0.0f, 0.1f }));
	CHECK(!TurnTarget::Holds({ 3, away.x, away.y, away.z, 0.0f, 0.1f }));
	CHECK(away.Length() > 1.0e15f);
	// Others beside it had numbers yet, and no place in any world.
	CHECK(!TurnTarget::Holds({ 2, 5.389e15f, -1.8436e16f, 1.9208e16f, 0.0f, 0.1f }));
	CHECK(!TurnTarget::InWorld(0.0f, 0.0f, -2.0e6f, "a test's point"));
	CHECK(TurnTarget::InWorld(-230000.0f, 190000.0f, 40000.0f, "a test's point"));
	// Somewhat faster yet, or a slower arrow: endless, and the heading, NaN, is in no circle.
	const auto endless = Lead(own, dragon, mad * 4.0f, arrow);
	CHECK(endless.x == ENDLESS && endless.y == -ENDLESS && endless.z == ENDLESS);
	CHECK(std::isnan(Heading(endless - own)));
	CHECK(!TurnTarget::Holds({ 2, endless.x, endless.y, endless.z, 0.0f, 0.1f }));
	// By its path's speed, as it is given now, there is a point, and a heading.
	const auto near = Lead(own, dragon, { 900.0f, -1500.0f, 300.0f }, arrow);
	CHECK(TurnTarget::Holds({ 2, near.x, near.y, near.z, 0.0f, 0.1f }));
	CHECK(std::isfinite(Heading(near - own)));
	// The fastest any path is let go never makes it endless, for the slowest arrow too.
	const auto most = EngineDrive::Bounded(mad);
	CHECK(std::abs(most.Length() - EngineDrive::MOST_SPEED) < 1.0f);
	CHECK(Lead(own, dragon, most, arrow * 0.35f).IsFinite());
}

TEST("numbers: an actor that is placed has its path's speed, whichever way it faces")
{
	const Vec   way{ 900.0f, -1500.0f, 400.0f };
	const float dt = 0.023f;
	for (const float heading : { 0.0f, 0.7f, 3.0f, 5.16f }) {
		for (const float pitch : { -0.6f, -0.2385f, 0.0f, 0.4f }) {
			const auto step = EngineDrive::PlacedStep(way, heading, pitch, true, dt);
			CHECK(std::abs(EngineDrive::SpeedOf(step, dt) - way.Length()) < 1.0f);
			// Back as the engine turns it for a flyer: the pitch, then the heading.
			const float y = step.y * std::cos(pitch) + step.z * std::sin(pitch);
			const float z = step.z * std::cos(pitch) - step.y * std::sin(pitch);
			const auto  back = EngineDrive::ToWorld({ step.x, y, z }, heading) * (1.0f / dt);
			CHECK((back - way).Length() < 1.0f);
			const auto ground = EngineDrive::PlacedStep(way, heading, pitch, false, dt);
			CHECK(ground.z == 0.0f);
			CHECK((EngineDrive::ToWorld(ground, heading) * (1.0f / dt) - Vec{ way.x, way.y, 0.0f }).Length() < 1.0f);
		}
	}
	// Which way a flyer's step goes in the engine: read in a game, the dragon's own step and the speed it became.
	const Vec   seen{ 34460.0f, -118381.0f, 59041.0f };
	const Vec   own{ -2040.6f, -1659.5f, 1722.6f };
	const float c = std::cos(-0.2385f), s = std::sin(-0.2385f);
	const auto  turned = EngineDrive::ToWorld({ own.x, own.y * c + own.z * s, own.z * c - own.y * s }, 5.1619f);
	CHECK(turned.Dot(seen) / (turned.Length() * seen.Length()) > 0.995f);
	for (const float bad : BAD) {
		CHECK(EngineDrive::PlacedStep({ bad, 1.0f, 1.0f }, 0.0f, 0.0f, true, dt).Length() == 0.0f);
		CHECK(EngineDrive::PlacedStep(way, bad, 0.0f, true, dt).Length() == 0.0f);
		CHECK(EngineDrive::PlacedStep(way, 0.0f, bad, true, dt).Length() == 0.0f);
		CHECK(EngineDrive::PlacedStep(way, 0.0f, 0.0f, true, bad).Length() == 0.0f);
		CHECK(!(EngineDrive::SpeedOf({ bad, 0.0f, 0.0f }, dt) <= EngineDrive::MOST_SPEED));
		CHECK(!(EngineDrive::SpeedOf({ 0.0f, bad, 0.0f }, 0.0f) <= EngineDrive::MOST_SPEED));
	}
	CHECK(EngineDrive::PlacedStep(way, 0.0f, 0.0f, true, 0.0f).Length() == 0.0f);
	CHECK(EngineDrive::SpeedOf(way, 0.0f) == 0.0f);
	CHECK(EngineDrive::SpeedOf(way * 1000.0f, dt) > EngineDrive::MOST_SPEED);
}

TEST("numbers: of what an actor is to turn to, only what its mode reads is looked at")
{
	for (const float bad : BAD) {
		CHECK(TurnTarget::Holds({ 0, bad, bad, bad, bad, bad }));
		CHECK(TurnTarget::Holds({ 1, bad, bad, bad, 1.0f, 0.1f }));
		CHECK(!TurnTarget::Holds({ 1, 0.0f, 0.0f, 0.0f, bad, 0.1f }));
		for (const int mode : { 2, 3 }) {
			CHECK(TurnTarget::Holds({ mode, 1.0f, 2.0f, 3.0f, bad, 0.1f }));
			CHECK(!TurnTarget::Holds({ mode, bad, 2.0f, 3.0f, 0.0f, 0.1f }));
			CHECK(!TurnTarget::Holds({ mode, 1.0f, bad, 3.0f, 0.0f, 0.1f }));
			CHECK(!TurnTarget::Holds({ mode, 1.0f, 2.0f, bad, 0.0f, 0.1f }));
		}
	}
}

TEST("numbers: the engine's turn target and each actor's step pass by our hooks")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "ActorEngine.cpp"));
	CHECK(code.contains("if (!a_target || TurnTarget::Holds(*a_target)) {\n				originalTurn(a_state, a_target, a_first, a_second);"));
	CHECK(code.contains("RE::VTABLE_MovementAgentActorState[TURN_VTABLE]"));
	CHECK(code.contains("Slot<TurnFn>(turn.address(), TURN_INDEX, &TurnHook, originalTurn"));
	const auto game = code.find("originalModify(a_this, a_delta, a_translation, a_rotation);");
	const auto path = code.find("table.Take(a_this,");
	const auto placed = code.find("PlacedStep(a_this, slot, a_delta, *a_translation);");
	CHECK(game < path && path < placed && placed != std::string::npos);
	CHECK(code.contains("Slot<AimFn>(aim.address(), AIM_INDEX, &AimHook, originalAim"));
	// Whoever is placed frame by frame says how fast its path goes.
	CHECK(SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp").contains("ActorEngine::NotePlaced(a_actor, velocity);"));
	CHECK(SourceTree::Read(*root / "src" / "game" / "RemotePlayers.cpp").contains("ActorEngine::NotePlaced(a_this, velocity);"));
	CHECK(code.contains("Numbers::say = "));
}
