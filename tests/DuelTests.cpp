#include "Test.h"

#include "DuelBook.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/DuelRules.h"

// Duels (docs/DESIGN.md, "Duels"): who asked and who fights (common/DuelBook.h), what our game makes of it
// (src/game/DuelRules.h), and both through the server.

namespace
{
	using namespace std::chrono_literals;
	using DuelRules::Harms;
	using DuelRules::Ours;
	using MT = Protocol::MessageType;
	using News = Protocol::DuelNews;
	using Said = DuelBook::Said;
	using What = Protocol::DuelWhat;
	using Word = Protocol::DuelWord;

	constexpr std::uint32_t ANN = 1, BOB = 2, CAROL = 3;

	const auto ANYONE = [](std::uint32_t) { return true; };
	const auto T0 = DuelBook::Clock::time_point{} + 1h;

	Said Tell(DuelBook& a_book, std::uint32_t a_from, Word a_word, std::uint32_t a_player = 0, DuelBook::Clock::time_point a_now = T0)
	{
		return a_book.Say(a_from, { a_word, a_player }, a_now, ANYONE);
	}

	// Ann and Bob fight.
	DuelBook Fighting()
	{
		DuelBook book;
		(void)Tell(book, ANN, Word::kAsk, BOB);
		(void)Tell(book, BOB, Word::kYes, ANN);
		REQUIRE(book.Fights(ANN));
		REQUIRE(book.Fights(BOB));
		return book;
	}

	std::optional<News> Next(Fixture& a_f, PeerId a_peer, std::chrono::milliseconds a_within = 2000ms)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kDuelNews), a_within);
		return packet ? Protocol::DecodeDuelNews(*packet) : std::nullopt;
	}

	void Send(Fixture& a_f, PeerId a_peer, Word a_word, std::uint32_t a_player = 0)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::DuelSay{ a_word, a_player }));
	}
}

TEST("duels: one asks, the other says yes, and everyone hears that it began")
{
	DuelBook book;
	CHECK((Tell(book, ANN, Word::kAsk, BOB) == Said{ { BOB, { What::kAsked, ANN, BOB } }, { ANN, { What::kWaits, ANN, BOB } } }));
	CHECK(!book.Fights(ANN));
	CHECK(Tell(book, ANN, Word::kAsk, BOB).empty());     // asked already
	CHECK(Tell(book, CAROL, Word::kYes, ANN).empty());   // not hers to answer
	CHECK(Tell(book, ANN, Word::kYes, BOB).empty());     // nor Ann's own question
	CHECK(Tell(book, BOB, Word::kYes, CAROL).empty());   // Carol asked nothing
	CHECK((Tell(book, BOB, Word::kYes, ANN) == Said{ { 0, { What::kBegan, ANN, BOB } } }));
	CHECK(book.Fights(ANN));
	CHECK(book.Fights(BOB));
	CHECK(Tell(book, BOB, Word::kYes, ANN).empty());
}

TEST("duels: two who ask each other fight")
{
	DuelBook book;
	(void)Tell(book, ANN, Word::kAsk, BOB);
	CHECK((Tell(book, BOB, Word::kAsk, ANN) == Said{ { 0, { What::kBegan, ANN, BOB } } }));
}

TEST("duels: a no is told, and the same question waits before it is asked again")
{
	DuelBook book;
	(void)Tell(book, ANN, Word::kAsk, BOB);
	CHECK((Tell(book, BOB, Word::kNo, ANN) == Said{ { ANN, { What::kRefused, ANN, BOB } } }));
	CHECK(Tell(book, BOB, Word::kYes, ANN).empty());  // too late
	CHECK((Tell(book, ANN, Word::kAsk, BOB, T0 + 29s) == Said{ { ANN, { What::kCannot, ANN, BOB } } }));
	CHECK(Tell(book, CAROL, Word::kAsk, BOB, T0 + 1s).size() == 2u);  // another's is another question
	(void)Tell(book, CAROL, Word::kStop);
	CHECK(Tell(book, ANN, Word::kAsk, BOB, T0 + 30s).size() == 2u);
}

TEST("duels: a question nobody answers ends for both, and can't be answered after")
{
	DuelBook book;
	(void)Tell(book, ANN, Word::kAsk, BOB);
	CHECK(book.Tick(T0 + 29s).empty());
	CHECK((book.Tick(T0 + 30s) == Said{ { ANN, { What::kNoAnswer, ANN, BOB } }, { BOB, { What::kNoAnswer, ANN, BOB } } }));
	CHECK(book.Tick(T0 + 31s).empty());
	CHECK(Tell(book, BOB, Word::kYes, ANN).empty());
	CHECK((Tell(book, ANN, Word::kAsk, BOB, T0 + 40s) == Said{ { ANN, { What::kCannot, ANN, BOB } } }));
	(void)book.Tick(T0 + 60s);
	CHECK(Tell(book, ANN, Word::kAsk, BOB, T0 + 60s).size() == 2u);
}

TEST("duels: nobody asks themself, one who fights, one who is asked already, or one who can't")
{
	auto       book = Fighting();
	const auto cannot = [](std::uint32_t a_asker, std::uint32_t a_asked) { return Said{ { a_asker, { What::kCannot, a_asker, a_asked } } }; };
	CHECK(Tell(book, CAROL, Word::kAsk, CAROL) == cannot(CAROL, CAROL));
	CHECK(Tell(book, CAROL, Word::kAsk, ANN) == cannot(CAROL, ANN));
	CHECK(Tell(book, ANN, Word::kAsk, CAROL) == cannot(ANN, CAROL));
	DuelBook other;
	(void)Tell(other, ANN, Word::kAsk, BOB);
	CHECK(Tell(other, CAROL, Word::kAsk, BOB) == cannot(CAROL, BOB));
	DuelBook down;
	CHECK(down.Say(ANN, { Word::kAsk, BOB }, T0, [](std::uint32_t a_player) { return a_player != BOB; }) == cannot(ANN, BOB));
	CHECK(down.Say(BOB, { Word::kAsk, ANN }, T0, [](std::uint32_t a_player) { return a_player != BOB; }) == cannot(BOB, ANN));
	// Down, or not allowed any more, by the time of the yes.
	(void)Tell(down, ANN, Word::kAsk, BOB);
	CHECK((down.Say(BOB, { Word::kYes, ANN }, T0, [](std::uint32_t a_player) { return a_player != ANN; }) ==
		   Said{ { ANN, { What::kCannot, ANN, BOB } }, { BOB, { What::kTakenBack, ANN, BOB } } }));
	CHECK(!down.Fights(ANN));
	CHECK(Tell(down, BOB, Word::kYes, ANN).empty());
}

TEST("duels: another question takes the last one back, and so does a stop")
{
	DuelBook book;
	(void)Tell(book, ANN, Word::kAsk, BOB);
	CHECK((Tell(book, ANN, Word::kAsk, CAROL) ==
		   Said{ { BOB, { What::kTakenBack, ANN, BOB } }, { ANN, { What::kTakenBack, ANN, BOB } }, { CAROL, { What::kAsked, ANN, CAROL } }, { ANN, { What::kWaits, ANN, CAROL } } }));
	CHECK(Tell(book, BOB, Word::kYes, ANN).empty());
	CHECK((Tell(book, ANN, Word::kStop) == Said{ { CAROL, { What::kTakenBack, ANN, CAROL } }, { ANN, { What::kTakenBack, ANN, CAROL } } }));
	CHECK(Tell(book, CAROL, Word::kYes, ANN).empty());
	// Neither is asked again at once: a question taken back over and over is a question over and over.
	for (const auto who : { BOB, CAROL }) {
		CHECK((Tell(book, ANN, Word::kAsk, who, T0 + 29s) == Said{ { ANN, { What::kCannot, ANN, who } } }));
	}
	CHECK(Tell(book, ANN, Word::kAsk, CAROL, T0 + 30s).size() == 2u);
}

TEST("duels: a question that ends with no word of the asker's can be asked again at once")
{
	DuelBook book;
	(void)Tell(book, ANN, Word::kAsk, BOB);
	(void)book.Off();
	CHECK(Tell(book, ANN, Word::kAsk, BOB).size() == 2u);
}

TEST("duels: one that begins ends what both had asked others, and what others asked them")
{
	DuelBook book;
	(void)Tell(book, CAROL, Word::kAsk, ANN);
	(void)Tell(book, ANN, Word::kAsk, BOB);
	CHECK((Tell(book, BOB, Word::kYes, ANN) ==
		   Said{ { CAROL, { What::kCannot, CAROL, ANN } }, { ANN, { What::kTakenBack, CAROL, ANN } }, { 0, { What::kBegan, ANN, BOB } } }));
}

TEST("duels: the one who goes down loses; nothing else ends with a winner")
{
	auto book = Fighting();
	CHECK(book.Down(CAROL).empty());
	CHECK((book.Down(ANN) == Said{ { 0, { What::kWon, BOB, ANN } } }));
	CHECK(book.Down(BOB).empty());  // both at once: the first word counts
	CHECK(!book.Fights(BOB));
	book = Fighting();
	CHECK((book.Down(BOB) == Said{ { 0, { What::kWon, ANN, BOB } } }));
	for (const auto who : { ANN, BOB }) {
		book = Fighting();
		CHECK((Tell(book, who, Word::kStop) == Said{ { 0, { What::kOver, ANN, BOB } } }));
		CHECK(!book.Fights(ANN));
		book = Fighting();
		CHECK((book.Left(who) == Said{ { 0, { What::kOver, ANN, BOB } } }));
		CHECK(!book.Fights(ANN));
	}
	book = Fighting();
	(void)Tell(book, CAROL, Word::kAsk, 4);
	CHECK((book.Off() == Said{ { 4, { What::kTakenBack, CAROL, 4 } }, { CAROL, { What::kTakenBack, CAROL, 4 } }, { 0, { What::kOver, ANN, BOB } } }));
	CHECK(book.Off().empty());
}

TEST("duels: our game lets the foe's harm count from three seconds after it began to its end, and nobody else's")
{
	Ours ours;
	ours.Heard({ What::kAsked, ANN, BOB }, BOB, T0);
	CHECK(ours.Asks() == ANN);
	ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0);
	CHECK(ours.Asks() == 0u);
	CHECK(ours.With() == ANN);
	CHECK(ours.Foe(T0 + 2999ms) == 0u);
	CHECK(ours.Foe(T0 + 3s) == ANN);
	ours.Heard({ What::kOver, ANN, CAROL }, BOB, T0);  // not ours
	ours.Heard({ What::kBegan, CAROL, 4 }, BOB, T0);
	CHECK(ours.Foe(T0 + 3s) == ANN);
	ours.Heard({ What::kWon, BOB, ANN }, BOB, T0);
	CHECK(ours.With() == 0u);
	CHECK(ours.Foe(T0 + 3s) == 0u);
}

TEST("duels: once our player is down nothing more counts, before the server has said so; the next duel counts again")
{
	Ours ours;
	CHECK(!ours.Lost());  // no duel
	ours.Heard({ What::kWaits, ANN, BOB }, ANN, T0);
	ours.Heard({ What::kBegan, ANN, BOB }, ANN, T0);
	CHECK(ours.Foe(T0 + 3s) == BOB);
	CHECK(ours.Lost());
	CHECK(!ours.Lost());  // said once
	CHECK(ours.Foe(T0 + 3s) == 0u);
	ours.Heard({ What::kWon, BOB, ANN }, ANN, T0);
	ours.Heard({ What::kAsked, BOB, ANN }, ANN, T0 + 60s);
	ours.Heard({ What::kBegan, BOB, ANN }, ANN, T0 + 60s);
	CHECK(ours.Foe(T0 + 63s) == BOB);
	ours.Clear();
	CHECK(ours.With() == 0u);
}

TEST("duels: our game knows whose answer is waited for, and forgets a question however it ends")
{
	for (const auto end : { What::kRefused, What::kTakenBack, What::kNoAnswer, What::kCannot }) {
		Ours ours;
		ours.Heard({ What::kWaits, ANN, BOB }, ANN, T0);
		CHECK(ours.Asked() == BOB);
		ours.Heard({ end, ANN, CAROL }, ANN, T0);  // another question's end
		CHECK(ours.Asked() == BOB);
		ours.Heard({ end, ANN, BOB }, ANN, T0);
		CHECK(ours.Asked() == 0u);
	}
	Ours asked;
	asked.Heard({ What::kAsked, ANN, BOB }, BOB, T0);
	asked.Heard({ What::kTakenBack, ANN, BOB }, BOB, T0);
	CHECK(asked.Asks() == 0u);
}

TEST("duels: one that began counts only with who asked our player, or was asked, in this world")
{
	Ours ours;
	CHECK(!ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0));  // out of nowhere
	CHECK(ours.With() == 0u);
	ours.Heard({ What::kAsked, CAROL, BOB }, BOB, T0);
	CHECK(!ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0));  // another's
	CHECK(ours.Heard({ What::kBegan, ANN, CAROL }, BOB, T0));  // others': nothing of ours to refuse
	CHECK(ours.With() == 0u);
	ours.ForgetWorld();
	CHECK(ours.Asks() == 0u);
	CHECK(!ours.Heard({ What::kBegan, CAROL, BOB }, BOB, T0));  // said yes to before the load
	ours.Heard({ What::kWaits, BOB, ANN }, BOB, T0);
	ours.ForgetWorld();
	CHECK(ours.Asked() == 0u);
	CHECK(!ours.Heard({ What::kBegan, BOB, ANN }, BOB, T0));
	CHECK(ours.Foe(T0 + 3s) == 0u);
}

TEST("duels: a load ends the harm of the one that is on, and a down after it is no duel's")
{
	Ours ours;
	ours.Heard({ What::kAsked, ANN, BOB }, BOB, T0);
	CHECK(ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0));
	CHECK(ours.Foe(T0 + 3s) == ANN);
	ours.ForgetWorld();
	CHECK(ours.Foe(T0 + 3s) == 0u);
	CHECK(!ours.Fighting(T0 + 3s));
	ours.Heard({ What::kOver, ANN, BOB }, BOB, T0 + 4s);
	CHECK(ours.With() == 0u);
}

TEST("duels: a down is a duel's from the yes to a moment after the end")
{
	Ours ours;
	CHECK(!ours.Fighting(T0));
	ours.Heard({ What::kAsked, ANN, BOB }, BOB, T0);
	CHECK(!ours.Fighting(T0));
	ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0);
	CHECK(ours.Fighting(T0));  // the server has them fight already
	CHECK(ours.Fighting(T0 + 600s));
	ours.Heard({ What::kWon, BOB, ANN }, BOB, T0 + 600s);  // both went down: theirs was heard first
	CHECK(ours.Fighting(T0 + 602s));
	CHECK(!ours.Fighting(T0 + 603s));
}

TEST("duels: one lost already, by a down or a load, leaves no moment after its end")
{
	Ours ours;
	ours.Heard({ What::kAsked, ANN, BOB }, BOB, T0);
	ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0);
	ours.ForgetWorld();
	ours.Heard({ What::kOver, ANN, BOB }, BOB, T0 + 4s);  // the server's word on the last world's
	CHECK(!ours.Fighting(T0 + 4s));
	ours.Heard({ What::kAsked, ANN, BOB }, BOB, T0 + 60s);
	ours.Heard({ What::kBegan, ANN, BOB }, BOB, T0 + 60s);
	CHECK(ours.Fighting(T0 + 60s));
	CHECK(ours.Lost());
	ours.Heard({ What::kWon, ANN, BOB }, BOB, T0 + 64s);
	CHECK(!ours.Fighting(T0 + 64s));
}

TEST("duels: a down is the duel's only when its foe hurt our player lately")
{
	CHECK(DuelRules::DownCounts(true, 0s));
	CHECK(DuelRules::DownCounts(true, 9999ms));
	CHECK(!DuelRules::DownCounts(true, 10s));           // a dragon's, with a duel agreed to before it
	CHECK(!DuelRules::DownCounts(true, std::nullopt));  // the foe never touched them
	CHECK(!DuelRules::DownCounts(false, 0s));
}

TEST("duels: a save ends the harm of the foe's stand-in, and of the one just over")
{
	constexpr std::uint32_t FOE = 0xFF000801, AGAIN = 0xFF000802;
	DuelRules::Aftermath    after;
	CHECK((after.Now() == std::array<std::uint32_t, 2>{ 0, 0 }));
	(void)after.Frame(FOE, false, T0);
	CHECK((after.Now() == std::array<std::uint32_t, 2>{ FOE, 0 }));
	(void)after.Frame(AGAIN, false, T0 + 1s);
	CHECK((after.Now() == std::array<std::uint32_t, 2>{ AGAIN, FOE }));
}

TEST("duels: the save ends the foe's harm before the stand-ins are seen to, and the counted losses say who hurt us")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t saves = 0, hurts = 0;
	for (const auto& [file, text] : SourceTree::Code(*root, "src")) {
		if (const auto ends = text.find("Duels::BeforeSave();"); ends != std::string::npos) {
			++saves;
			CHECK(text.find("RemotePlayers::BeforeSave();") != std::string::npos);
			CHECK(ends < text.find("RemotePlayers::BeforeSave();"));
		}
		hurts += text.find("Duels::HurtUs(dealer->GetFormID());") != std::string::npos ? 1 : 0;
	}
	CHECK(saves == 1u);
	CHECK(hurts == 1u);
}

TEST("duels: what still burns of the foe's is taken off at the end, for a moment, and never with friendly fire on")
{
	constexpr std::uint32_t FOE = 0xFF000801, AGAIN = 0xFF000802;
	DuelRules::Aftermath after;
	CHECK(after.Frame(0, false, T0) == 0u);
	CHECK(after.Frame(FOE, false, T0) == 0u);
	CHECK(after.Frame(FOE, false, T0 + 60s) == 0u);
	CHECK(after.Frame(0, false, T0 + 61s) == FOE);
	CHECK(after.Frame(0, false, T0 + 62s) == FOE);  // one that landed as it ended
	CHECK(after.Frame(0, false, T0 + 63s) == 0u);
	// The foe's stand-in placed anew in the middle of it: the old one's.
	(void)after.Frame(FOE, false, T0 + 70s);
	CHECK(after.Frame(AGAIN, false, T0 + 71s) == FOE);
	CHECK(after.Frame(0, false, T0 + 72s) == AGAIN);
	// Friendly fire on: theirs burns on, as everyone's does.
	DuelRules::Aftermath fire;
	(void)fire.Frame(FOE, true, T0);
	CHECK(fire.Frame(0, true, T0) == 0u);
}

TEST("duels: what the foe's stand-in left goes with it, and with the session")
{
	constexpr std::uint32_t FOE = 0xFF000801, OTHER = 0xFF000802;
	DuelRules::Aftermath after;
	CHECK(after.Gone(FOE, false) == 0u);  // never hurt us
	(void)after.Frame(FOE, false, T0);
	CHECK(after.Gone(OTHER, false) == 0u);
	CHECK(after.Gone(FOE, false) == FOE);
	CHECK(after.Gone(FOE, false) == 0u);
	(void)after.Frame(FOE, false, T0);
	CHECK(after.Gone(0, false) == FOE);
	(void)after.Frame(FOE, true, T0);
	CHECK(after.Gone(FOE, true) == 0u);
}

TEST("duels: nobody's weapon is taken in one")
{
	constexpr std::uint32_t FOE = 0xFF000801;
	CHECK(DuelRules::EffectHarms(false, FOE, FOE, EffectRules::kValueModifier));
	CHECK(DuelRules::EffectHarms(false, FOE, FOE, EffectRules::kParalysis));
	CHECK(!DuelRules::EffectHarms(false, FOE, FOE, EffectRules::kDisarm));
	CHECK(!DuelRules::EffectHarms(false, FOE, 0xFF000802, EffectRules::kValueModifier));
	CHECK(DuelRules::EffectHarms(true, 0, FOE, EffectRules::kDisarm));  // friendly fire is what it was
}

TEST("duels: harm counts from the foe's stand-in alone, or from any with friendly fire on")
{
	CHECK(Harms(false, 0xFF000801, 0xFF000801));
	CHECK(!Harms(false, 0xFF000801, 0xFF000802));
	CHECK(!Harms(false, 0, 0xFF000802));
	CHECK(!Harms(false, 0, 0));
	CHECK(Harms(true, 0, 0xFF000802));
}

TEST("duels: every place that lets a friend's harm count asks whose it is")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t asked = 0, landing = 0, goes = 0;
	for (const auto& [file, text] : SourceTree::Code(*root, "src")) {
		for (auto at = text.find("Duels::Harms("); at != std::string::npos; at = text.find("Duels::Harms(", at + 1)) {
			++asked;
		}
		landing += text.find("Duels::EffectHarms(") != std::string::npos ? 1 : 0;
		goes += text.find("Duels::StandInGoes(") != std::string::npos ? 1 : 0;
		if (file.find("HostRules") == std::string::npos && file.find("Duels.cpp") == std::string::npos) {
			CHECK(text.find("HostRules::FriendlyFire()") == std::string::npos);
		}
	}
	CHECK(asked == 6u);  // the sixth: whether a friend's companion may be an enemy (StandInPeace)
	CHECK(landing == 2u);  // an effect landing: one put on here by its own game's stand-in, and one a friend's game sent
	CHECK(goes == 1u);     // and a stand-in on its way out
}

TEST("duels: the messages come back as they went, and nothing else is read")
{
	const Protocol::DuelSay say{ Word::kYes, 7 };
	CHECK(Protocol::DecodeDuelSay(Protocol::Encode(say)) == say);
	const News news{ What::kWon, 7, 8 };
	CHECK(Protocol::DecodeDuelNews(Protocol::Encode(news)) == news);
	for (const int wrong : { 0, 5 }) {
		auto packet = Protocol::Encode(say);
		packet[1] = static_cast<std::uint8_t>(wrong);
		CHECK(!Protocol::DecodeDuelSay(packet));
	}
	for (const int wrong : { 0, 10 }) {
		auto packet = Protocol::Encode(news);
		packet[1] = static_cast<std::uint8_t>(wrong);
		CHECK(!Protocol::DecodeDuelNews(packet));
	}
	auto longer = Protocol::Encode(news);
	longer.push_back(0);
	CHECK(!Protocol::DecodeDuelNews(longer));
	auto more = Protocol::Encode(say);
	more.push_back(0);
	CHECK(!Protocol::DecodeDuelSay(more));
}

TEST("duels: through the server, only when the host allows them, to its end by a down, a stop, the rules or a leave")
{
	Server::Options options;
	options.hostIdentity = 0xB075;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Ann", 0xB075));
	const auto bob = f.Join(2, Fixture::MakeHello("Bob", 0xB0B));
	const auto carol = f.Join(3, Fixture::MakeHello("Carol", 0xCA));
	REQUIRE(host);
	REQUIRE(bob);
	REQUIRE(carol);
	const auto a = host->playerId, b = bob->playerId, c = carol->playerId;
	const auto is = [&](PeerId a_peer, What a_what, std::uint32_t a_first, std::uint32_t a_second) {
		const auto news = Next(f, a_peer);
		CHECK(news);
		if (news) {
			CHECK((*news == News{ a_what, a_first, a_second }));
		}
	};
	Send(f, 2, Word::kAsk, a);
	is(2, What::kCannot, b, a);  // the host's rules allow none
	const Protocol::Rules rules{ .duels = true };
	f.fake->Deliver(1, Protocol::Encode(rules));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRules)));
	Send(f, 2, Word::kAsk, 99);
	is(2, What::kCannot, b, 99);  // nobody
	const auto begin = [&] {
		Send(f, 2, Word::kAsk, a);
		is(1, What::kAsked, b, a);
		is(2, What::kWaits, b, a);
		CHECK(!Next(f, 3, 60ms));  // no one else's business
		Send(f, 1, Word::kYes, b);
		for (const PeerId peer : { 1, 2, 3 }) {
			is(peer, What::kBegan, b, a);
		}
	};
	begin();
	f.fake->Deliver(1, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 45 }));
	for (const PeerId peer : { 1, 2, 3 }) {
		is(peer, What::kWon, b, a);
	}
	Send(f, 3, Word::kAsk, a);
	is(3, What::kCannot, c, a);  // down
	f.fake->Deliver(1, Protocol::Encode(Protocol::Downed{ .state = 0 }));
	begin();
	Send(f, 1, Word::kStop);
	for (const PeerId peer : { 1, 2, 3 }) {
		is(peer, What::kOver, b, a);
	}
	begin();
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rules{}));
	is(2, What::kOver, b, a);
	is(1, What::kOver, b, a);
	is(3, What::kOver, b, a);
	f.fake->Deliver(1, Protocol::Encode(rules));
	begin();
	f.fake->Drop(2);
	is(1, What::kOver, b, a);
	is(3, What::kOver, b, a);
}
