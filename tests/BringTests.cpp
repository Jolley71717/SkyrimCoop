#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "Settings.h"
#include "Text.h"
#include "game/BringRules.h"

#include <chrono>
#include <limits>
#include <vector>

// Bring my friends (docs/DESIGN.md, "Bring my friends"): an ask and an answer on the wire and through the server, the
// asker's place between two load orders, and the rule free of the game (src/game/BringRules.h): which refusal a friend's
// state gives, and the asker's wait between asks.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using BringRules::Answer;

	constexpr std::uint32_t TAMRIEL = 0x0000003C;
	constexpr std::uint32_t BREEZEHOME = 0x000165A3;

	Protocol::Bring AskFrom(std::uint32_t a_cell, std::uint32_t a_world, float a_x, float a_y, float a_z = 0.0f)
	{
		Protocol::Bring ask;
		ask.kind = Protocol::Bring::kAsk;
		ask.cell = a_cell;
		ask.world = a_world;
		ask.x = a_x;
		ask.y = a_y;
		ask.z = a_z;
		ask.heading = 1.5f;
		return ask;
	}

	Protocol::Bring AnswerTo(std::uint32_t a_asker, Answer a_answer)
	{
		Protocol::Bring answer;
		answer.kind = Protocol::Bring::kAnswer;
		answer.to = a_asker;
		answer.answer = static_cast<std::uint8_t>(a_answer);
		return answer;
	}

	std::vector<std::pair<Protocol::Bring, bool>> SentBrings(Fixture& a_fixture, PeerId a_peer)
	{
		std::vector<std::pair<Protocol::Bring, bool>> out;
		for (const auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kBring) {
				if (const auto msg = Protocol::DecodeBring(sent.data)) {
					out.emplace_back(*msg, sent.reliable);
				}
			}
		}
		return out;
	}
}

TEST("bring: this protocol is version 46 with brings as message type 109, which carries forms")
{
	static_assert(Protocol::VERSION >= 45);
	static_assert(static_cast<int>(MT::kBring) == 109);
	CHECK(FormTranslate::CarriesForms(MT::kBring));
	static_assert(BringRules::ANSWERS <= Protocol::BRING_ANSWERS);
}

TEST("bring: an ask and an answer go and come back as they were; a broken one is not read")
{
	auto ask = AskFrom(0, TAMRIEL, 100.0f, -200.0f, 30.0f);
	ask.from = 2;
	const auto packet = Protocol::Encode(ask);
	const auto back = Protocol::DecodeBring(packet);
	REQUIRE(back);
	CHECK(*back == ask);

	const auto answer = AnswerTo(3, Answer::kMounted);
	const auto answerBack = Protocol::DecodeBring(Protocol::Encode(answer));
	REQUIRE(answerBack);
	CHECK(*answerBack == answer);

	auto far = ask;
	far.x = std::numeric_limits<float>::infinity();
	CHECK(!Protocol::DecodeBring(Protocol::Encode(far)));
	auto turned = ask;
	turned.heading = std::numeric_limits<float>::quiet_NaN();
	CHECK(!Protocol::DecodeBring(Protocol::Encode(turned)));
	CHECK(!Protocol::DecodeBring(Protocol::Encode(AnswerTo(0, Answer::kCame))));  // an answer to no one
	auto odd = AnswerTo(3, Answer::kCame);
	odd.answer = Protocol::BRING_ANSWERS;
	CHECK(!Protocol::DecodeBring(Protocol::Encode(odd)));
	auto kind = ask;
	kind.kind = 7;
	CHECK(!Protocol::DecodeBring(Protocol::Encode(kind)));
	auto cut = packet;
	cut.pop_back();
	CHECK(!Protocol::DecodeBring(cut));
	auto longer = packet;
	longer.push_back(0);
	CHECK(!Protocol::DecodeBring(longer));
}

TEST("bring: an asker's place reaches the other game as its own IDs; a place it lacks reads nowhere")
{
	const auto host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Mine.esp", "Shared.esp" }, {});
	const auto guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Shared.esp" }, {});
	std::vector<std::string> session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper guestEdge(guest, session);

	auto translated = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, Protocol::Encode(AskFrom(0x02000900, 0, 1.0f, 2.0f)));
	REQUIRE(translated.kind == FormTranslate::Result::Kind::kChanged);
	auto in = Protocol::DecodeBring(translated.packet);
	REQUIRE(in);
	CHECK(in->cell == 0x01000900u);

	translated = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, Protocol::Encode(AskFrom(0x01000900, 0, 1.0f, 2.0f)));
	REQUIRE(translated.kind == FormTranslate::Result::Kind::kChanged);
	in = Protocol::DecodeBring(translated.packet);
	REQUIRE(in);
	CHECK(in->cell == 0u);
	CHECK(in->world == 0u);

	// An answer has no place: it passes as it is.
	const auto answer = Protocol::Encode(AnswerTo(1, Answer::kCombat));
	translated = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, answer);
	CHECK(translated.kind != FormTranslate::Result::Kind::kDrop);
	CHECK(Protocol::DecodeBring(translated.kind == FormTranslate::Result::Kind::kChanged ? translated.packet : answer));
}

TEST("server: an ask goes to the others with the asker named, not back; an answer to its asker alone; a flood is cut")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u, 3u }) {
		(void)f.fake->Take(peer);
	}

	auto ask = AskFrom(BREEZEHOME, 0, 1.0f, 2.0f);
	ask.from = 7;  // a game's word on who asked is not taken
	f.fake->Deliver(1, Protocol::Encode(ask));
	REQUIRE(f.fake->Settle());
	CHECK(SentBrings(f, 1).empty());
	for (const PeerId peer : { 2u, 3u }) {
		const auto heard = SentBrings(f, peer);
		REQUIRE(heard.size() == 1);
		CHECK(heard[0].second);
		CHECK(heard[0].first.kind == Protocol::Bring::kAsk);
		CHECK(heard[0].first.from == 1u);
		CHECK(heard[0].first.cell == BREEZEHOME);
	}

	f.fake->Deliver(2, Protocol::Encode(AnswerTo(1, Answer::kCombat)));
	REQUIRE(f.fake->Settle());
	const auto toAda = SentBrings(f, 1);
	REQUIRE(toAda.size() == 1);
	CHECK(toAda[0].second);
	CHECK(toAda[0].first.from == 2u);
	CHECK(BringRules::AnswerOf(toAda[0].first.answer) == Answer::kCombat);
	CHECK(SentBrings(f, 2).empty());
	CHECK(SentBrings(f, 3).empty());

	// An answer to oneself or to no such player goes nowhere.
	f.fake->Deliver(2, Protocol::Encode(AnswerTo(2, Answer::kCame)));
	f.fake->Deliver(2, Protocol::Encode(AnswerTo(9, Answer::kCame)));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u, 3u }) {
		CHECK(SentBrings(f, peer).empty());
	}

	for (int i = 0; i < 20; ++i) {
		f.fake->Deliver(3, Protocol::Encode(AskFrom(0, TAMRIEL, 1.0f, 2.0f)));
	}
	REQUIRE(f.fake->Settle());
	const auto flood = SentBrings(f, 1);
	CHECK(flood.size() >= 2u);
	CHECK(flood.size() < 20u);
}

TEST("bring: a friend is refused when loading, dead, down, in combat, mounted, busy, held by a scene, the place is missing, or it kills them, in that order")
{
	BringRules::State state;
	CHECK(BringRules::Refuse(state) == Answer::kCame);
	state.tooEarly = true;
	CHECK(BringRules::Refuse(state) == Answer::kStory);
	state.placeKnown = false;
	CHECK(BringRules::Refuse(state) == Answer::kPlace);
	state.controlsOff = true;
	CHECK(BringRules::Refuse(state) == Answer::kControls);
	state.seating = true;
	CHECK(BringRules::Refuse(state) == Answer::kBusy);
	state.seating = false;
	state.menu = true;
	CHECK(BringRules::Refuse(state) == Answer::kBusy);
	state.mounted = true;
	CHECK(BringRules::Refuse(state) == Answer::kMounted);
	state.combat = true;
	CHECK(BringRules::Refuse(state) == Answer::kCombat);
	state.down = true;
	CHECK(BringRules::Refuse(state) == Answer::kDown);
	state.dead = true;
	CHECK(BringRules::Refuse(state) == Answer::kDead);
	state.inWorld = false;
	CHECK(BringRules::Refuse(state) == Answer::kLoading);

	// Each refusal says why in a text the table has; coming says none.
	CHECK(BringRules::WhyText(Answer::kCame).empty());
	for (std::uint8_t i = 1; i < BringRules::ANSWERS; ++i) {
		const auto why = BringRules::WhyText(static_cast<Answer>(i));
		CHECK(!why.empty());
		CHECK(Text::GetEnglish(why) != why);
		CHECK(BringRules::AnswerName(static_cast<Answer>(i)) != "?");
	}
	CHECK(BringRules::AnswerOf(BringRules::ANSWERS) == Answer::kPlace);  // a newer version's reason
	CHECK(BringRules::AnswerOf(5) == Answer::kMounted);
}

TEST("bring: the Hall of Valor and the ground before its doors kill a player whose story isn't there yet, the rest of Sovngarde does not")
{
	using namespace BringRules;
	const auto at = [](float a_x, float a_y, bool a_done = false) { return Kills(0, SOVNGARDE, a_x, a_y, a_done); };
	CHECK(Kills(HALL_OF_VALOR, 0, 0.0f, 0.0f, false));
	CHECK(!Kills(HALL_OF_VALOR, 0, 0.0f, 0.0f, true));
	// Where the friend stood when our player died there, and the spots the Hall's doors put a player.
	for (const auto& [x, y] : { std::pair{ 64563.0f, 93543.0f }, std::pair{ 63008.0f, 93536.0f }, std::pair{ 64173.0f, 93526.0f }, std::pair{ 63392.0f, 93568.0f } }) {
		CHECK(at(x, y));
		CHECK(!at(x, y, true));
	}
	// The edge: the trigger's own corners are well inside, and it ends on three sides.
	CHECK(at(62725.0f, 93056.0f));
	CHECK(at(65032.0f, 93564.0f));
	CHECK(at(64000.0f, 92801.0f));
	CHECK(!at(64000.0f, 92799.0f));
	CHECK(at(62470.0f, 93300.0f));
	CHECK(!at(62468.0f, 93300.0f));
	CHECK(at(65287.0f, 93300.0f));
	CHECK(!at(65289.0f, 93300.0f));
	CHECK(at(64000.0f, 95000.0f));  // the doors
	// Tsun's side of the bridge, and the same numbers in another world or an interior.
	CHECK(!at(64000.0f, 85144.0f));
	CHECK(!Kills(0, TAMRIEL, 64563.0f, 93543.0f, false));
	CHECK(!Kills(BREEZEHOME, SOVNGARDE, 64563.0f, 93543.0f, false));
}

TEST("bring: the Hall is open once the stage is done and the trigger is switched off, by the stage alone where the switch isn't found")
{
	using BringRules::HallOpen;
	CHECK(HallOpen(true, false));
	CHECK(!HallOpen(true, true));  // the stage's script hasn't got to it yet
	CHECK(!HallOpen(false, true));
	CHECK(!HallOpen(false, false));
	CHECK(HallOpen(true, std::nullopt));
	CHECK(!HallOpen(false, std::nullopt));
}

TEST("bring: the asker waits 10 s between asks, none before the first, and the seconds left round up")
{
	BringRules::Cooldown cooldown;
	const auto           t = BringRules::Clock::time_point{} + 100s;
	CHECK(cooldown.Ready(t));
	CHECK(cooldown.SecondsLeft(t) == 0);
	cooldown.Start(t);
	CHECK(!cooldown.Ready(t));
	CHECK(cooldown.SecondsLeft(t) == 10);
	CHECK(cooldown.SecondsLeft(t + 500ms) == 10);
	CHECK(cooldown.SecondsLeft(t + 9100ms) == 1);
	CHECK(!cooldown.Ready(t + 9999ms));
	CHECK(cooldown.Ready(t + 10s));
	cooldown.Start(t + 12s);
	CHECK(!cooldown.Ready(t + 15s));
	cooldown.Reset();
	CHECK(cooldown.Ready(t + 15s));
}

TEST("bring: the bring key is F8 unless the ini says another; 0 is none, and a wrong number keeps it")
{
	static_assert(BringRules::DEFAULT_BRING_KEY == 0x42u);
	CHECK(Settings::Parse("").bringKey == BringRules::DEFAULT_BRING_KEY);
	CHECK(Settings::Parse("iBringKey = 34").bringKey == 34u);
	CHECK(Settings::Parse("iBringKey = 0").bringKey == 0u);
	std::vector<std::string> notes;
	CHECK(Settings::Parse("iBringKey = 300", &notes).bringKey == 0x42u);
	CHECK(notes.size() == 1u);
	const auto defaults = Settings::Parse("");
	CHECK(defaults.bringKey != defaults.menuKey);
	CHECK(defaults.bringKey != defaults.followKey);
}
