#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "RestBook.h"
#include "ServerFixture.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <random>
#include <vector>

// Sleep and wait together (docs/DESIGN.md): the messages, the server's book of who asks and who agreed, and the server
// passing it on. The game's side of the rules: tests/RestRulesTests.cpp.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using State = Protocol::RestState;
	using Word = Protocol::RestWord;
	using Block = Protocol::RestBlock;
	using Do = Protocol::RestDo;

	// A book with players 1 to a_count in it, player 1's game the clock's owner, driven by a clock of its own.
	struct Book
	{
		RestBook                    book;
		RestBook::Clock::time_point now{ 1h };
		std::uint32_t               owner = 1;

		explicit Book(std::uint32_t a_count)
		{
			for (std::uint32_t id = 1; id <= a_count; ++id) {
				book.Joined(id, now);
			}
			(void)Take();
		}

		std::vector<RestBook::Out> Take()
		{
			book.Tick(owner, now);
			return book.Take(now);
		}

		// The last state said to everyone.
		std::optional<State> Said()
		{
			std::optional<State> last;
			for (auto& out : Take()) {
				if (out.to == 0) {
					last = std::move(out.state);
				}
			}
			return last;
		}

		void Free(std::uint32_t a_count)
		{
			for (std::uint32_t id = 1; id <= a_count; ++id) {
				book.Self(id, Block::kFree, now);
			}
		}

		// Player 2 asked, everyone of a_count agreed and is free: open. The ask's number.
		std::uint32_t Open(std::uint32_t a_count, std::uint8_t a_hours = 8)
		{
			book.Ask(2, a_hours, now);
			const auto asked = Said();
			REQUIRE(asked);
			Free(a_count);
			for (std::uint32_t id = 1; id <= a_count; ++id) {
				if (id != 2) {
					book.Answer(id, asked->ask, Word::kYes, now);
				}
			}
			const auto open = Said();
			REQUIRE(open);
			REQUIRE(open->phase == State::kOpen);
			return asked->ask;
		}
	};

	State Example()
	{
		return State{ .ask = 3, .asker = 2, .hours = 8, .phase = State::kAsking, .by = 1, .seconds = 42, .players = { { 1, Word::kYes, Block::kFight }, { 2, Word::kYesRest, Block::kFree } } };
	}
}

TEST("rest: each message comes back as it was sent, and carries no form")
{
	CHECK(Protocol::DecodeRestAsk(Protocol::Encode(Protocol::RestAsk{ 24 })) == Protocol::RestAsk{ 24 });
	const Protocol::RestAnswer answer{ 7, Word::kYesRest };
	CHECK(Protocol::DecodeRestAnswer(Protocol::Encode(answer)) == answer);
	CHECK(Protocol::DecodeRestSelf(Protocol::Encode(Protocol::RestSelf{ Block::kDown })) == Protocol::RestSelf{ Block::kDown });
	const Do done{ 7, Do::kDone, 6.5f };
	CHECK(Protocol::DecodeRestDo(Protocol::Encode(done)) == done);
	const auto state = Example();
	CHECK(Protocol::DecodeRestState(Protocol::Encode(state)) == state);
	auto passed = Example();
	passed.phase = State::kPassed;
	passed.passed = 7.5f;
	CHECK(Protocol::DecodeRestState(Protocol::Encode(passed)) == passed);

	auto full = Example();
	full.players.assign(Protocol::MAX_PLAYERS, { 5, Word::kYes, Block::kFree });
	CHECK(Protocol::Encode(full).size() == Protocol::MAX_REST_STATE_SIZE);
	for (const auto type : { MT::kRestAsk, MT::kRestAnswer, MT::kRestSelf, MT::kRestDo, MT::kRestState }) {
		CHECK(!FormTranslate::CarriesForms(type));
	}
	CHECK(static_cast<int>(MT::kRestAsk) == 200);
	CHECK(static_cast<int>(MT::kRestState) == 204);
}

TEST("rest: hours past a day, no number, an unknown word or a state that does not hold are refused")
{
	CHECK(!Protocol::DecodeRestAsk(Protocol::Encode(Protocol::RestAsk{ 0 })));
	CHECK(!Protocol::DecodeRestAsk(Protocol::Encode(Protocol::RestAsk{ 25 })));
	CHECK(!Protocol::DecodeRestAnswer(Protocol::Encode(Protocol::RestAnswer{ 0, Word::kYes })));
	CHECK(!Protocol::DecodeRestAnswer(Protocol::Encode(Protocol::RestAnswer{ 1, Word::kNone })));
	CHECK(!Protocol::DecodeRestAnswer(Protocol::Encode(Protocol::RestAnswer{ 1, static_cast<Word>(4) })));
	CHECK(!Protocol::DecodeRestSelf(Protocol::Encode(Protocol::RestSelf{ Block::kUnknown })));
	for (const float hours : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -1.0f }) {
		CHECK(!Protocol::DecodeRestDo(Protocol::Encode(Do{ 1, Do::kDone, hours })));
	}
	CHECK(!Protocol::DecodeRestDo(Protocol::Encode(Do{ 1, Do::kBegun, 2.0f })));
	CHECK(!Protocol::DecodeRestDo(Protocol::Encode(Do{ 1, 3, 0.0f })));

	const auto refused = [](auto&& a_change) {
		auto state = Example();
		a_change(state);
		return !Protocol::DecodeRestState(Protocol::Encode(state));
	};
	CHECK(refused([](State& a_s) { a_s.hours = 25; }));
	CHECK(refused([](State& a_s) { a_s.asker = 0; }));
	CHECK(refused([](State& a_s) { a_s.phase = 5; }));
	CHECK(refused([](State& a_s) { a_s.end = State::kRefused; }));  // an end, and not ended
	CHECK(refused([](State& a_s) { a_s.passed = 3.0f; }));          // hours passed, and not over
	CHECK(refused([](State& a_s) { a_s.phase = State::kPassed; a_s.passed = 9.0f; }));  // more than agreed
	CHECK(refused([](State& a_s) { a_s.phase = State::kPassed; a_s.passed = std::numeric_limits<float>::quiet_NaN(); }));
	CHECK(refused([](State& a_s) { a_s.ask = 0; }));
	CHECK(refused([](State& a_s) { a_s.players[0].player = 0; }));

	// Cut anywhere, or any bytes: refused or read, never past the end.
	const auto whole = Protocol::Encode(Example());
	for (std::size_t size = 0; size < whole.size(); ++size) {
		CHECK(!Protocol::DecodeRestState(std::span{ whole }.first(size)));
	}
	std::mt19937 random{ 146 };
	for (int i = 0; i < 20000; ++i) {
		std::vector<std::uint8_t> bytes(random() % 80);
		for (auto& byte : bytes) {
			byte = static_cast<std::uint8_t>(random() % 12);
		}
		if (const auto state = Protocol::DecodeRestState(bytes)) {
			CHECK(state->hours >= 1 && state->hours <= 24 && state->passed <= 24.0f);
		}
		(void)Protocol::DecodeRestDo(bytes);
	}
}

TEST("rest book: the hours open only once every player has agreed and is free")
{
	Book b{ 3 };
	b.book.Ask(2, 8, b.now);
	auto said = b.Said();
	REQUIRE(said);
	CHECK(said->phase == State::kAsking);
	CHECK(said->asker == 2);
	CHECK(said->hours == 8);
	REQUIRE(said->players.size() == 3u);
	CHECK(said->players[1].word == Word::kYesRest);  // who asks has said yes
	CHECK(said->players[0].word == Word::kNone);
	const auto ask = said->ask;
	b.Free(3);
	b.book.Answer(1, ask, Word::kYes, b.now);
	CHECK(b.Said()->phase == State::kAsking);  // player 3 has not answered
	b.book.Self(3, Block::kFight, b.now);
	b.book.Answer(3, ask, Word::kYes, b.now);
	said = b.Said();
	CHECK(said->phase == State::kAsking);  // agreed, and in a fight
	CHECK(said->players[2].block == Block::kFight);
	b.book.Self(3, Block::kFree, b.now);
	CHECK(b.Said()->phase == State::kOpen);
	b.book.Self(1, Block::kTalk, b.now);
	CHECK(b.Said()->phase == State::kAsking);  // closed again: nobody began
	CHECK(!b.Said());                          // nothing new, nothing said
}

TEST("rest book: a game that never said it is free is waited for")
{
	Book b{ 2 };
	b.book.Ask(2, 8, b.now);
	b.book.Self(2, Block::kFree, b.now);
	b.book.Answer(1, b.Said()->ask, Word::kYes, b.now);
	const auto said = b.Said();
	CHECK(said->phase == State::kAsking);
	CHECK(said->players[0].block == Block::kUnknown);
}

TEST("rest book: a game gone quiet, as on a loading screen, is not taken for free")
{
	Book b{ 2 };
	(void)b.Open(2);
	b.now += RestBook::SELF_LASTS - 1s;
	b.book.Self(2, Block::kFree, b.now);
	CHECK(!b.Said());
	b.now += 1s;
	const auto said = b.Said();
	REQUIRE(said);
	CHECK(said->phase == State::kAsking);
	CHECK(said->players[0].block == Block::kUnknown);
	CHECK(said->players[1].block == Block::kFree);
	b.book.Self(1, Block::kFree, b.now);
	CHECK(b.Said()->phase == State::kOpen);
}

TEST("rest book: a refusal ends the ask at once, silence ends it in time, and neither passes an hour")
{
	Book b{ 3 };
	b.book.Ask(2, 8, b.now);
	b.book.Answer(3, b.Said()->ask, Word::kNo, b.now);
	auto said = b.Said();
	REQUIRE(said);
	CHECK(said->phase == State::kEnded);
	CHECK(said->end == State::kRefused);
	CHECK(said->by == 3);
	CHECK(!b.book.Stands());

	Book quiet{ 2 };
	quiet.book.Ask(2, 8, quiet.now);
	CHECK(quiet.Said()->seconds == 60);
	quiet.now += RestBook::ANSWER_WITHIN - 1s;
	CHECK(!quiet.Said());
	quiet.now += 1s;
	said = quiet.Said();
	REQUIRE(said);
	CHECK(said->end == State::kNoAnswer);
}

TEST("rest book: who asks can give it up, and when they leave it ends; another who leaves is not waited for")
{
	Book b{ 3 };
	b.book.Ask(2, 8, b.now);
	b.book.Answer(2, b.Said()->ask, Word::kNo, b.now);
	CHECK(b.Said()->end == State::kGivenUp);

	Book gone{ 3 };
	gone.book.Ask(2, 8, gone.now);
	gone.book.Left(2, gone.now);
	auto said = gone.Said();
	CHECK(said->end == State::kLeft);
	CHECK(said->by == 2);

	Book less{ 3 };
	less.book.Ask(2, 8, less.now);
	less.Free(3);
	less.book.Answer(1, less.Said()->ask, Word::kYes, less.now);
	less.book.Left(3, less.now);
	said = less.Said();
	CHECK(said->phase == State::kOpen);
	CHECK(said->players.size() == 2u);
}

TEST("rest book: a joiner is asked too while nobody rests yet, and only told once the hours run")
{
	Book b{ 2 };
	const auto ask = b.Open(2);
	b.now += 80s;
	b.book.Joined(3, b.now);
	auto said = b.Said();
	CHECK(said->phase == State::kAsking);  // closed again: they have not agreed
	CHECK(said->seconds >= 60);            // and have the time to
	b.Free(3);
	b.book.Answer(3, ask, Word::kYes, b.now);
	CHECK(b.Said()->phase == State::kOpen);

	b.book.Begun(2, ask, b.now);
	b.book.Joined(4, b.now);
	said = b.Said();
	CHECK(said->phase == State::kResting);
	CHECK(said->players.size() == 4u);
	b.book.Done(2, ask, 8.0f, b.now);
	CHECK(b.Said()->phase == State::kPassed);

	// One who came while a menu was up that is shut again with nothing passed: asked after all, with the time to answer.
	Book       c{ 2 };
	const auto other = c.Open(2);
	c.now += RestBook::BEGIN_WITHIN - 5s;
	c.Free(2);
	c.book.Begun(2, other, c.now);
	c.book.Joined(3, c.now);
	c.book.Done(2, other, 0.0f, c.now);
	said = c.Said();
	CHECK(said->phase == State::kAsking);
	CHECK(said->seconds == 60);
	c.book.Self(3, Block::kFree, c.now);
	c.book.Answer(3, other, Word::kYesRest, c.now);
	CHECK(c.Said()->phase == State::kOpen);
	c.book.Begun(3, other, c.now);
	CHECK(c.Said()->phase == State::kResting);
}

TEST("rest book: a shorter rest that ends last takes nothing from the longest")
{
	Book b{ 2 };
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.Free(2);
	b.book.Answer(1, ask, Word::kYesRest, b.now);
	b.book.Begun(1, ask, b.now);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 8.0f, b.now);
	b.book.Done(1, ask, 3.0f, b.now);
	CHECK(b.Said()->passed == 8.0f);
}

TEST("rest book: the hours that pass are the longest rest, never more than the ones agreed, and the clock's owner moves them")
{
	Book b{ 3 };
	b.owner = 3;
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.Free(3);
	b.book.Answer(1, ask, Word::kYesRest, b.now);
	b.book.Answer(3, ask, Word::kYes, b.now);
	CHECK(b.Said()->phase == State::kOpen);
	b.book.Begun(3, ask, b.now);  // agreed, but does not rest: not theirs to begin
	CHECK(!b.Said());
	b.book.Begun(2, ask, b.now);
	b.book.Begun(1, ask, b.now);
	CHECK(b.Said()->phase == State::kResting);
	b.book.Done(3, ask, 8.0f, b.now);  // nor to end
	b.book.Done(1, ask, 3.0f, b.now);
	CHECK(b.Said()->phase == State::kResting);
	b.book.Done(2, ask, 1000.0f, b.now);
	const auto said = b.Said();
	REQUIRE(said);
	CHECK(said->phase == State::kPassed);
	CHECK(said->passed == 8.0f);
	CHECK(said->by == 3);
	CHECK(b.book.Owes() == 3u);
	b.book.Done(2, ask, 8.0f, b.now);  // said twice: passed once
	CHECK(!b.Said());
	b.book.Passed(1, ask);  // not the owner's word
	CHECK(b.book.Owes() == 3u);
	b.book.Passed(3, ask);
	CHECK(!b.book.Owes());
}

TEST("rest book: nobody begins before everyone agreed, but one told so a moment ago may")
{
	Book b{ 2 };
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 8.0f, b.now);
	CHECK(!b.Said());
	b.Free(2);
	b.book.Answer(1, ask, Word::kYes, b.now);
	CHECK(b.Said()->phase == State::kOpen);
	b.book.Self(1, Block::kFight, b.now);
	CHECK(b.Said()->phase == State::kAsking);
	b.now += RestBook::BEGIN_GRACE;
	b.book.Begun(2, ask, b.now);
	CHECK(!b.Said());
	b.book.Self(1, Block::kFree, b.now);
	b.book.Self(1, Block::kFight, b.now);
	b.now += RestBook::BEGIN_GRACE - 1s;
	b.book.Begun(2, ask, b.now);
	CHECK(b.Said()->phase == State::kResting);
	b.book.Answer(1, ask, Word::kNo, b.now);  // the hours run: too late for a no
	CHECK(!b.Said());
}

TEST("rest book: a menu opened and shut again passes nothing, and may be opened again")
{
	Book       b{ 2 };
	const auto ask = b.Open(2);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 0.0f, b.now);
	CHECK(b.Said()->phase == State::kOpen);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 5.0f, b.now);
	CHECK(b.Said()->passed == 5.0f);

	Book       idle{ 2 };
	(void)idle.Open(2);
	idle.now += RestBook::BEGIN_WITHIN;
	CHECK(idle.Said()->end == State::kUnused);
}

TEST("rest book: every step ends in time, whatever a game does")
{
	// A rest that never ends.
	Book       b{ 2 };
	const auto ask = b.Open(2);
	b.book.Begun(2, ask, b.now);
	CHECK(b.Said()->phase == State::kResting);
	b.now += RestBook::REST_WITHIN;
	CHECK(b.Said()->end == State::kUnused);
	// The rester leaves the session in the middle.
	Book       left{ 2 };
	const auto second = left.Open(2);
	left.book.Begun(2, second, left.now);
	left.book.Left(2, left.now);
	CHECK(left.Said()->end == State::kUnused);
	// A joiner after a joiner cannot keep it standing.
	Book many{ 2 };
	many.book.Ask(2, 8, many.now);
	for (int i = 0; i < 20; ++i) {
		many.now += 20s;
		many.book.Left(3, many.now);
		many.book.Joined(3, many.now);
		(void)many.Take();
	}
	CHECK(!many.book.Stands());
	// Nor can one who is free, then not, then free.
	Book blink{ 2 };
	blink.book.Ask(2, 8, blink.now);
	blink.book.Self(2, Block::kFree, blink.now);
	blink.book.Answer(1, blink.Said()->ask, Word::kYes, blink.now);
	for (int i = 0; i < 100; ++i) {
		blink.now += 1s;
		blink.book.Self(2, Block::kFree, blink.now);
		blink.book.Self(1, i % 2 == 0 ? Block::kFree : Block::kMenu, blink.now);
		(void)blink.Take();
	}
	CHECK(!blink.book.Stands());
}

TEST("rest book: a rest has its full time, however late in the ask it began")
{
	Book b{ 2 };
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.now += 59s;
	b.book.Joined(3, b.now);
	b.now += 59s;
	b.book.Joined(4, b.now);
	b.now += 59s;
	b.Free(4);
	for (const auto id : { 1u, 3u, 4u }) {
		b.book.Answer(id, ask, Word::kYes, b.now);
	}
	b.now += RestBook::BEGIN_WITHIN - 5s;
	b.Free(4);
	CHECK(b.Said()->phase == State::kOpen);  // 262 seconds after the ask
	b.book.Begun(2, ask, b.now);
	CHECK(b.Said()->seconds == 180);
	b.now += RestBook::REST_WITHIN - 1s;
	(void)b.Take();
	CHECK(b.book.Stands());
	b.book.Done(2, ask, 8.0f, b.now);
	CHECK(b.Said()->passed == 8.0f);
}

TEST("rest book: the first ask given up costs no wait, the next does until hours have passed")
{
	Book       b{ 2 };
	const auto giveUp = [&] {
		b.book.Ask(2, 8, b.now);
		const auto said = b.Said();
		if (!said) {
			return false;
		}
		b.book.Answer(2, said->ask, Word::kNo, b.now);
		CHECK(b.Said()->end == State::kGivenUp);
		return true;
	};
	CHECK(giveUp());
	CHECK(giveUp());
	CHECK(!giveUp());
	b.now += RestBook::AGAIN_FIRST;
	const auto ask = b.Open(2);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 1.0f, b.now);
	(void)b.Take();
	b.book.Passed(1, ask);
	CHECK(giveUp());
	CHECK(giveUp());

	// Refused first: then giving one up is no way round the wait.
	Book c{ 2 };
	c.book.Ask(2, 8, c.now);
	c.book.Answer(1, c.Said()->ask, Word::kNo, c.now);
	(void)c.Take();
	c.now += RestBook::AGAIN_FIRST;
	c.book.Ask(2, 8, c.now);
	c.book.Answer(2, c.Said()->ask, Word::kNo, c.now);
	(void)c.Take();
	c.book.Ask(2, 8, c.now);
	const auto put = c.Take();
	REQUIRE(put.size() == 1u);
	CHECK(put.front().state.end == State::kTooSoon);
	CHECK(put.front().state.seconds == 60);
}

TEST("rest book: another who said they rest too is waited for a moment only")
{
	Book b{ 2 };
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.Free(2);
	b.book.Answer(1, ask, Word::kYesRest, b.now);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 8.0f, b.now);
	CHECK(b.Said()->phase == State::kResting);
	b.now += RestBook::JOIN_WITHIN;
	CHECK(b.Said()->phase == State::kPassed);  // quiet or not: the hours ran
}

TEST("rest book: one who comes back while hours run is not waited for, and as the clock's owner takes over the hours owed")
{
	Book b{ 3 };
	b.book.Left(1, b.now);  // the host, in their own opening
	b.owner = 2;
	b.book.Ask(2, 8, b.now);
	const auto asked = b.Said();
	REQUIRE(asked);
	b.book.Self(2, Block::kFree, b.now);
	b.book.Self(3, Block::kFree, b.now);
	b.book.Answer(3, asked->ask, Word::kYes, b.now);
	const auto open = b.Said();
	REQUIRE(open);
	REQUIRE(open->phase == State::kOpen);
	b.book.Begun(2, asked->ask, b.now);
	b.book.Joined(1, b.now);  // back, with no word on the ask
	const auto resting = b.Said();
	REQUIRE(resting);
	CHECK(resting->phase == State::kResting);
	CHECK(resting->players.size() == 3u);
	b.book.Done(2, asked->ask, 8.0f, b.now);
	const auto passed = b.Said();
	REQUIRE(passed);
	CHECK(passed->phase == State::kPassed);
	CHECK(passed->passed == 8.0f);
	CHECK(passed->by == 2u);
	b.owner = 1;  // the host's game keeps the clock again, before the hours were moved
	const auto out = b.Take();
	REQUIRE(out.size() == 1u);
	CHECK(out[0].to == 1u);
	CHECK(out[0].state.passed == 8.0f);
	CHECK(out[0].state.by == 1u);
	b.book.Passed(2, asked->ask);  // too late: no longer theirs to move
	CHECK(b.book.Owes());
	b.book.Passed(1, asked->ask);
	CHECK(!b.book.Owes());
}

TEST("rest book: a second ask joins the first when its hours suffice, and never replaces it")
{
	Book b{ 3 };
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.book.Ask(3, 4, b.now);  // would agree to 4, not to 8
	CHECK(!b.Said());
	b.book.Ask(3, 8, b.now);
	const auto said = b.Said();
	REQUIRE(said);
	CHECK(said->ask == ask);
	CHECK(said->asker == 2);
	CHECK(said->players[2].word == Word::kYesRest);
	b.book.Answer(1, ask + 1, Word::kYes, b.now);  // an answer to another ask is none to this one
	CHECK(!b.Said());
}

TEST("rest book: asking again and again is put off, longer each time, and an agreement clears it")
{
	Book b{ 2 };
	auto wait = [&]() -> int {
		b.book.Ask(2, 8, b.now);
		const auto out = b.Take();
		if (out.empty() || out.front().state.end != State::kTooSoon) {
			return 0;
		}
		CHECK(out.size() == 1u);
		CHECK(out.front().to == 2u);  // to who asks alone
		return out.front().state.seconds;
	};
	const auto refuse = [&] {
		CHECK(wait() == 0);
		CHECK(b.book.Stands());
		b.book.Answer(2, 0xFFFFFFFF, Word::kNo, b.now);
		b.book.Left(1, b.now);
		b.book.Joined(1, b.now);
		b.now += RestBook::ASK_MOST;
		(void)b.Take();
		CHECK(!b.book.Stands());
	};
	refuse();
	CHECK(wait() == 30);
	b.now += 30s;
	refuse();
	CHECK(wait() == 60);
	b.now += 60s;
	for (int i = 0; i < 12; ++i) {
		refuse();
		b.now += RestBook::AGAIN_MOST;
	}
	refuse();
	CHECK(wait() == 600);
	// Leaving and coming back as the same player clears nothing.
	b.book.Left(2, b.now);
	b.book.Joined(2, b.now);
	CHECK(wait() == 600);
	// The other player may ask meanwhile.
	b.book.Ask(1, 1, b.now);
	CHECK(b.Said()->asker == 1);

	Book good{ 2 };
	good.book.Ask(2, 8, good.now);
	good.book.Answer(1, good.Said()->ask, Word::kNo, good.now);
	good.now += RestBook::AGAIN_FIRST;
	const auto ask = good.Open(2);
	good.book.Begun(2, ask, good.now);
	good.book.Done(2, ask, 8.0f, good.now);
	good.book.Passed(1, ask);
	(void)good.Take();
	good.book.Passed(1, ask);
	good.book.Ask(2, 8, good.now);
	auto last = good.Said();
	CHECK(last->phase == State::kAsking);
	good.book.Answer(1, last->ask, Word::kNo, good.now);
	good.book.Ask(2, 8, good.now);
	CHECK(good.Take().back().state.seconds == 30);  // from the beginning again, not a minute
}

TEST("rest book: no new ask before the last hours have passed; a new clock owner takes them over once")
{
	Book       b{ 3 };
	const auto ask = b.Open(3);
	b.book.Begun(2, ask, b.now);
	b.book.Done(2, ask, 8.0f, b.now);
	CHECK(b.Said()->by == 1);
	b.book.Ask(3, 8, b.now);
	auto out = b.Take();
	REQUIRE(out.size() == 1u);
	CHECK(out[0].state.end == State::kTooSoon);
	b.book.Left(1, b.now);
	b.owner = 2;
	out = b.Take();
	REQUIRE(out.size() == 1u);
	CHECK(out[0].to == 2u);
	CHECK(out[0].state.phase == State::kPassed);
	CHECK(out[0].state.by == 2);
	CHECK(b.Take().empty());
	b.now += RestBook::PASS_WITHIN;
	CHECK(b.Take().empty());
	CHECK(!b.book.Owes());
}

TEST("rest book: a player the server knows is down keeps the hours from passing, whatever their game says")
{
	Book b{ 2 };
	b.book.Down(1, true, b.now);  // before the ask
	b.book.Ask(2, 8, b.now);
	const auto ask = b.Said()->ask;
	b.Free(2);
	b.book.Answer(1, ask, Word::kYes, b.now);
	const auto said = b.Said();
	CHECK(said->phase == State::kAsking);
	CHECK(said->players[0].block == Block::kDown);
	b.book.Down(1, false, b.now);
	CHECK(b.Said()->phase == State::kOpen);
}

namespace
{
	std::vector<State> StatesTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<State> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kRestState) {
				CHECK(sent.reliable);
				if (auto state = Protocol::DecodeRestState(sent.data)) {
					out.push_back(*state);
				}
			}
		}
		return out;
	}

	// What a_peer has heard once the server has done with everything given it (its loop says states a turn later).
	std::optional<State> LastTo(Fixture& a_f, PeerId a_peer, std::uint8_t a_phase)
	{
		std::optional<State> last;
		for (int i = 0; i < 200; ++i) {
			CHECK(a_f.fake->Settle());
			for (auto& state : StatesTo(a_f, a_peer)) {
				last = std::move(state);
			}
			if (last && last->phase == a_phase) {
				break;
			}
			std::this_thread::sleep_for(5ms);
		}
		return last;
	}
}

TEST("rest: over the server, everyone hears the ask, agrees, and the clock's owner is told the hours")
{
	Fixture f;
	const auto host = f.Join(1, Fixture::MakeHello("Ada"));
	const auto other = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(host && other);
	f.fake->Deliver(2, Protocol::Encode(Protocol::RestAsk{ 8 }));
	const auto asked = LastTo(f, 1, State::kAsking);
	REQUIRE(asked);
	CHECK(asked->asker == other->playerId);
	f.fake->Deliver(1, Protocol::Encode(Protocol::RestSelf{ Block::kFree }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RestSelf{ Block::kFree }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RestAnswer{ asked->ask, Word::kYes }));  // no answer for another
	f.fake->Deliver(1, Protocol::Encode(Protocol::RestAnswer{ asked->ask, Word::kYes }));
	const auto open = LastTo(f, 2, State::kOpen);
	REQUIRE(open);
	CHECK(open->phase == State::kOpen);
	f.fake->Deliver(2, Protocol::Encode(Do{ asked->ask, Do::kBegun, 0.0f }));
	f.fake->Deliver(2, Protocol::Encode(Do{ asked->ask, Do::kDone, 8.02f }));
	const auto passed = LastTo(f, 1, State::kPassed);
	REQUIRE(passed);
	CHECK(passed->phase == State::kPassed);
	CHECK(passed->passed == 8.0f);
	CHECK(passed->by == host->playerId);
	CHECK(f.LoggedSoon("8.00 hours passed"));
}

TEST("rest: over the server, a down keeps them waiting, a leaver ends their ask, and a flood is dropped")
{
	Fixture f;
	const auto host = f.Join(1, Fixture::MakeHello("Ada"));
	const auto other = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(host && other);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 60 }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RestAsk{ 8 }));
	const auto asked = LastTo(f, 1, State::kAsking);
	REQUIRE(asked);
	REQUIRE(asked->players.size() == 2u);
	CHECK(asked->players[0].block == Block::kDown);
	for (int i = 0; i < 200; ++i) {
		f.fake->Deliver(1, Protocol::Encode(Protocol::RestSelf{ i % 2 == 0 ? Block::kFree : Block::kFight }));
	}
	CHECK(f.LoggedSoon("speaks of rests faster than the server takes it"));
	f.fake->Drop(2);
	const auto ended = LastTo(f, 1, State::kEnded);
	REQUIRE(ended);
	CHECK(ended->end == State::kLeft);
}
