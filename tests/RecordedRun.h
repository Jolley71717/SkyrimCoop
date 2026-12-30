#pragma once

// A whole session played to the server turn by turn, the same each time: the clock stands still but where the run moves it, the random
// numbers are always the same ones, and the server gets the next batch of messages only once it is done with the last one. What it
// sent (to whom, how, every byte) and what it logged, in order, is the run's record: tests/RecordedRunTests.cpp compares it with the
// one kept in tests/recorded/, so that code moved from place to place is seen to do what it did. tools/server-bench plays it too.

#include "ProtocolSamples.h"
#include "ServerFixture.h"
#include "../tools/fuzz/Scenarios.h"

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace RecordedRun
{
	using namespace std::chrono_literals;
	using Bytes = std::vector<std::uint8_t>;
	using MT = Protocol::MessageType;

	inline constexpr std::uint64_t FNV = 0xCBF29CE484222325ull;
	inline std::uint64_t           Hash(std::span<const std::uint8_t> a_bytes, std::uint64_t a_from = FNV)
	{
		const auto* at = a_bytes.data();
		for (const auto* const end = at + a_bytes.size(); at != end; ++at) {
			a_from = (a_from ^ *at) * 0x100000001B3ull;
		}
		return a_from;
	}

	// What the server did: a message sent, a connection closed, or a line of its log.
	struct Sent
	{
		PeerId        peer = 0;
		bool          reliable = false;
		int           type = 0;  // -1: the connection was closed
		std::size_t   size = 0;
		std::uint64_t hash = 0;
	};
	using Event = std::variant<Sent, std::string>;

	inline std::string Said(const Event& a_event)
	{
		if (const auto* const line = std::get_if<std::string>(&a_event)) {
			return "log " + *line;
		}
		const auto& sent = std::get<Sent>(a_event);
		return sent.type < 0 ? std::format("close {}", sent.peer) : std::format("send {} {} type {} size {} {:016x}", sent.peer, sent.reliable ? "reliable" : "unreliable", sent.type, sent.size, sent.hash);
	}

	// Blocks the server's thread in Poll until the run gives it the next batch. What the server does is kept only if a_records: the
	// bench takes the server's time, not the record's.
	class Stepped final : public ServerTransport
	{
	public:
		explicit Stepped(bool a_records) :
			records(a_records)
		{}

		// --- the run's side ---
		void Give(std::vector<TransportEvent> a_batch)
		{
			{
				std::lock_guard lock{ mutex };
				batch = std::move(a_batch);
				given = true;
			}
			changed.notify_all();
		}
		// Whether the server sent or closed anything since this was last asked. (The bench keeps no events.)
		[[nodiscard]] bool TakeDid() { return did.exchange(false); }
		// The last challenge sent to a_peer, whole.
		[[nodiscard]] Bytes TakeChallenge(PeerId a_peer)
		{
			std::lock_guard lock{ mutex };
			return std::exchange(challenges[a_peer], {});
		}
		// Until the server is done with what it was given and has come back. False: it did not in time.
		[[nodiscard]] bool WaitIdle()
		{
			std::unique_lock lock{ mutex };
			return changed.wait_for(lock, 60s, [&] { return waiting && !given; });
		}
		void LetGo()  // before the server is stopped
		{
			{
				std::lock_guard lock{ mutex };
				letGo = true;
			}
			changed.notify_all();
		}
		void Record(Event a_event)
		{
			std::lock_guard lock{ mutex };
			if (records && !letGo) {
				events.push_back(std::move(a_event));
			}
		}
		[[nodiscard]] std::vector<Event> TakeEvents()
		{
			std::lock_guard lock{ mutex };
			return std::exchange(events, {});
		}
		[[nodiscard]] std::set<PeerId> TakeClosed()
		{
			std::lock_guard lock{ mutex };
			return std::exchange(closed, {});
		}

		// --- the server's side ---
		void Poll(std::vector<TransportEvent>& a_out, int) override
		{
			std::unique_lock lock{ mutex };
			waiting = true;
			changed.notify_all();
			changed.wait(lock, [&] { return given || letGo; });
			waiting = false;
			given = false;
			for (const auto peer : closing) {
				a_out.push_back({ TransportEvent::Type::kDisconnect, peer, {} });
			}
			closing.clear();
			for (auto& event : batch) {
				a_out.push_back(std::move(event));
			}
			batch.clear();
		}
		void Send(PeerId a_peer, std::span<const std::uint8_t> a_data, bool a_reliable) override
		{
			did = true;
			if (!a_data.empty() && a_data[0] == static_cast<std::uint8_t>(MT::kChallenge)) {
				std::lock_guard lock{ mutex };
				challenges[a_peer].assign(a_data.begin(), a_data.end());
			}
			if (!records) {
				return;
			}
			Record(Sent{ a_peer, a_reliable, a_data.empty() ? 0 : a_data[0], a_data.size(), Hash(a_data) });
		}
		void Disconnect(PeerId a_peer) override
		{
			did = true;
			Record(Sent{ .peer = a_peer, .type = -1 });
			std::lock_guard lock{ mutex };
			closing.push_back(a_peer);
			closed.insert(a_peer);
		}
		void                        Close() override {}
		[[nodiscard]] std::string   Describe(PeerId a_peer) const override { return std::format("fake {}", a_peer); }
		[[nodiscard]] bool          IsLocal(PeerId a_peer) const override { return a_peer % 10 == 1; }
		[[nodiscard]] std::uint64_t Source(PeerId a_peer) const override { return 0xFA4E000000000000u + (a_peer / 10 == 4 ? 40 : a_peer); }  // the forties: one house
		[[nodiscard]] std::uint64_t Identity(PeerId a_peer) const override { return a_peer / 10 == 3 ? 0x0110000100000000u + a_peer : 0; }  // the thirties: with an account

	private:
		const bool                  records;
		std::mutex                  mutex;
		std::condition_variable     changed;
		std::vector<TransportEvent> batch;
		std::vector<Event>          events;
		std::vector<PeerId>         closing;
		std::set<PeerId>            closed;
		bool                        given = false;
		bool                        waiting = false;
		bool                        letGo = false;
		std::atomic<bool>           did{ false };
		std::map<PeerId, Bytes>     challenges;
	};

	// One turn of the server: what it was given, in words, and all it did with it.
	struct Turn
	{
		std::string        name;
		std::vector<Event> events;

		[[nodiscard]] std::uint64_t Sum() const
		{
			auto       sum = FNV;
			const auto number = [&](std::uint64_t a_value) {
				std::array<std::uint8_t, 8> bytes{};
				for (std::size_t i = 0; i < bytes.size(); ++i) {
					bytes[i] = static_cast<std::uint8_t>(a_value >> (8 * i));
				}
				sum = Hash(bytes, sum);
			};
			for (const auto& event : events) {
				if (const auto* const line = std::get_if<std::string>(&event)) {
					sum = Hash({ reinterpret_cast<const std::uint8_t*>(line->data()), line->size() }, sum);
					number(line->size());
				} else {
					const auto& sent = std::get<Sent>(event);
					number(sent.peer * 2 + (sent.reliable ? 1 : 0));
					number(static_cast<std::uint64_t>(sent.type + 1));
					number(sent.size);
					number(sent.hash);
				}
			}
			return sum;
		}
	};

	class Session
	{
	public:
		using Heard = std::function<void(Turn)>;

		static constexpr std::uint64_t HOST = 0x1122334455667788ull;

		Session(bool a_hosted, Heard a_heard, Server::Options options = {}) :
			heard(std::move(a_heard)), hosted(a_hosted)
		{
			options.udpLoopbackOnly = true;
			options.hostIdentity = a_hosted ? HOST : 0;
			options.bookSizes = 30s;
			options.pollWait = 0ms;
			options.passwordRounds = 50;  // as in ServerFixture.h
			options.timeNow = [this] { return std::chrono::steady_clock::time_point{ 1'000'000s } + std::chrono::milliseconds{ passed.load() }; };
			options.dateNow = [this] { return std::chrono::system_clock::time_point{ 1'700'000'000s } + std::chrono::milliseconds{ passed.load() }; };
			options.randomBytes = [this](std::span<std::uint8_t> a_out) {
				for (auto& byte : a_out) {
					byte = static_cast<std::uint8_t>(numbers());
				}
				return true;
			};
			std::random_device random;
			for (int attempt = 0; attempt < 50 && !stepped; ++attempt) {
				options.port = static_cast<std::uint16_t>(40000 + random() % 20000);
				auto       transport = std::make_unique<Stepped>(heard != nullptr);
				const auto raw = transport.get();
				says = raw;
				std::vector<std::unique_ptr<ServerTransport>> extra;
				extra.push_back(std::move(transport));
				if (server.Start(options, std::move(extra))) {
					stepped = raw;
				}
			}
			REQUIRE(stepped);
			REQUIRE(stepped->WaitIdle());
			(void)stepped->TakeEvents();  // the port it got
		}
		~Session()
		{
			if (stepped) {
				stepped->LetGo();
			}
			says = nullptr;  // Stop logs once more, after its transports are gone
			server.Stop();
		}
		Session(const Session&) = delete;
		Session& operator=(const Session&) = delete;

		void Say(PeerId a_peer, Bytes a_packet) { batch.push_back({ TransportEvent::Type::kPacket, a_peer, std::move(a_packet) }); }
		void Connect(PeerId a_peer) { batch.push_back({ TransportEvent::Type::kConnect, a_peer, {} }); }
		void Leave(PeerId a_peer, bool a_goodbye) { batch.push_back({ TransportEvent::Type::kDisconnect, a_peer, {}, a_goodbye }); }

		// The server hears what was said since the last turn, after a_time has passed.
		void Next(std::string a_name, std::chrono::milliseconds a_time = 10ms)
		{
			passed += a_time.count();
			stepped->Give(std::exchange(batch, {}));
			REQUIRE(stepped->WaitIdle());
			if (heard) {
				heard({ std::move(a_name), stepped->TakeEvents() });
			}
		}

		// As Next, but on until the server has answered: the password's key is made beside its loop, in no set number of turns. No time
		// passes in them, and they count as one.
		void NextAnswered(std::string a_name)
		{
			passed += 10;
			(void)stepped->TakeDid();
			stepped->Give(std::exchange(batch, {}));
			REQUIRE(stepped->WaitIdle());
			for (const auto until = std::chrono::steady_clock::now() + 60s; !stepped->TakeDid();) {
				REQUIRE(std::chrono::steady_clock::now() < until);
				std::this_thread::sleep_for(1ms);
				stepped->Give({});
				REQUIRE(stepped->WaitIdle());
			}
			if (heard) {
				heard({ std::move(a_name), stepped->TakeEvents() });
			}
		}

		// The hello of player a_name.
		static Protocol::Hello Greeting(std::uint32_t a_name, std::uint64_t a_identity, bool a_otherOrder = false)
		{
			auto hello = Fixture::MakeHello(std::format("Player {}", a_name), a_identity);
			hello.contentHash = a_otherOrder ? 0x4321 : 0x1234;
			hello.plugins = a_otherOrder ? Protocol::ComparedLoadOrder({ "Skyrim.esm", "D.esp", "A.esp" }, { "L4.esl" }) : Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
			return hello;
		}

		// a_peer comes to a session with a password and answers its challenge under a_password. a_waits: it is not looked at yet.
		void Knock(PeerId a_peer, const Protocol::Hello& a_hello, std::string_view a_password, bool a_waits = false)
		{
			Connect(a_peer);
			Say(a_peer, Protocol::Encode(a_hello));
			Next(std::format("{} knocks", a_peer));
			const auto challenge = Protocol::DecodeChallenge(stepped->TakeChallenge(a_peer));
			REQUIRE(challenge);
			Say(a_peer, Fixture::Proved(a_hello, *challenge, a_password));
			if (a_waits) {
				Next(std::format("{} answers and waits", a_peer));
			} else {
				NextAnswered(std::format("{} answers", a_peer));
			}
		}

		void Join(PeerId a_peer, bool a_otherOrder = false)
		{
			const auto name = a_peer % 10;  // peer 12 is player 2 again
			Connect(a_peer);
			Say(a_peer, Protocol::Encode(Greeting(name, name == 1 && hosted ? HOST : name, a_otherOrder)));
			Next(std::format("{} joins", a_peer));
			Protocol::HouseClaim claim;
			claim.houses = { ProtocolSamples::CELL + name };
			Say(a_peer, Protocol::Encode(claim));
			Next(std::format("{}'s house", a_peer));
			(void)stepped->TakeClosed();
		}

		// a_peer hears of the session again, whatever the last message made of it: back in its world, a load answered.
		void Back(PeerId a_peer)
		{
			Say(a_peer, Protocol::Encode(Protocol::Apart{ 0, false, ++apart }));
			for (int i = 0; i < 2; ++i) {
				Say(a_peer, { Fixture::Type(MT::kQuestResetSeen) });
			}
		}
		[[nodiscard]] bool Lost(PeerId a_peer)
		{
			lost.merge(stepped->TakeClosed());
			return lost.erase(a_peer) != 0;
		}
		[[nodiscard]] std::size_t Players() const { return server.Players(); }

	private:
		Heard                       heard;
		bool                        hosted;
		std::atomic<std::int64_t>   passed{ 0 };
		std::mt19937                numbers{ 1 };  // the server's thread alone
		std::atomic<Stepped*>       says{ nullptr };
		Stepped*                    stepped = nullptr;
		std::vector<TransportEvent> batch;
		std::set<PeerId>            lost;
		std::uint32_t               apart = 100;
		Server                      server{ [this](std::string_view a_line) {
			if (const auto to = heard ? says.load() : nullptr) {
				to->Record(std::string{ a_line });
			}
		} };
	};

	inline constexpr int PAST_ITS_BUDGET = 700;

	// What counts only once something else is so (a call to answer, a player who is down, an NPC of the sender's own), and then past its
	// budget: each time another, as one said again as it was is not passed on.
	inline void PastWhatCounts(Session& a_session)
	{
		using namespace Protocol;
		using ProtocolSamples::BASE, ProtocolSamples::CELL, ProtocolSamples::QUEST, ProtocolSamples::REF;
		const auto often = [&](const char* a_name, PeerId a_peer, int a_times, const auto& a_make) {
			for (int i = 0; i < a_times; ++i) {
				a_session.Say(a_peer, a_make(i));
			}
			a_session.Next(std::format("{} often {}", a_peer, a_name));
		};
		const auto one = [&](const char* a_name, PeerId a_peer, Bytes a_packet) {
			a_session.Say(a_peer, std::move(a_packet));
			a_session.Next(std::format("{} {}", a_peer, a_name));
		};
		const auto npc = [](int a_number) { return NpcKey{ 0x0001D200u + static_cast<std::uint32_t>(a_number), 0 }; };
		const auto claims = [&](int a_from, int a_to, ClaimWhy a_why) {
			NpcClaims out;
			for (int i = a_from; i < a_to; ++i) {
				out.claims.push_back({ npc(i), a_why });
			}
			return Encode(out);
		};

		a_session.Connect(4);
		one("has the host's identity", 4, Encode(Session::Greeting(4, Session::HOST)));

		one("opens the room", 1, Encode(RoomWord{ true, false }));
		often("ready, or not", 2, 20, [](int a_i) { return Encode(RoomWord{ false, a_i % 2 == 0 }); });
		one("shuts the room", 1, Encode(RoomWord{ false, false }));
		often("another name", 2, 10, [](int a_i) { return EncodeName({ 0, std::format("Name {}", a_i) }); });
		often("an answer to a call", 2, 20, [](int a_i) { return Encode(Bring{ .kind = Bring::kAnswer, .to = 1, .answer = static_cast<std::uint8_t>(a_i % 2) }); });

		one("points", 2, Encode(Ping{ .kind = PingKind::kThing, .target = REF, .worldspace = ProtocolSamples::WORLD, .x = 1000.0f }));
		often("a word on its own ping", 2, 10, [](int a_i) { return Encode(PingWord{ .word = static_cast<std::uint8_t>(1 + a_i % 2) }); });

		// Two in their openings, in two places: where one is goes to the other only now and then.
		for (const PeerId peer : { 2u, 3u }) {
			one("goes apart", peer, Encode(Apart{ 0, true, 1 }));
		}
		const auto part = [](std::uint8_t a_place, int a_i) {
			return Encode(OpeningPart{ 0, a_place, Encode(ProtocolSamples::State(static_cast<std::uint32_t>(a_i + 1), 1000.0f + static_cast<float>(a_i))) });
		};
		one("is in the keep", 3, part(OpeningPart::kKeep, 0));
		often("a place in its opening", 2, 10, [&](int a_i) { return part(OpeningPart::kOnFoot, a_i); });
		for (const PeerId peer : { 2u, 3u }) {
			a_session.Back(peer);
			a_session.Next("back", 20s);
		}

		one("runs some", 1, claims(0, 12, ClaimWhy::kHave));
		one("changes them", 2, claims(0, 12, ClaimWhy::kChange));
		one("runs one", 2, claims(20, 21, ClaimWhy::kHave));
		often("a line said near it", 2, 15, [&](int a_i) {
			return Encode(Line{ .speakerKind = Line::kNear, .speaker = npc(20).id, .seq = static_cast<std::uint32_t>(a_i + 1), .text = "Halt." }, MT::kLine);
		});
		often("what its own sees", 2, 520, [&](int a_i) { return Encode(SneakSeen{ 1, { { npc(20), static_cast<std::int8_t>(a_i % 100) } } }); });
		often("a line of its own", 2, 25, [](int a_i) {
			return Encode(Line{ .speakerKind = Line::kTalker, .seq = static_cast<std::uint32_t>(a_i + 1), .text = "Yes." }, MT::kLine);
		});

		one("uses it", 2, Encode(Activation{ REF, 0, 1, {}, Activation::kUse }, MT::kActivate));
		often("a puzzle", 2, 25, [](int a_i) {
			return Encode(Puzzles{ .group = { { { REF, CELL, { { "Pillar", "", { PuzzleValue::Of("turn", std::int32_t{ a_i }) } } } } } } }, MT::kPuzzles);
		});
		const auto piece = [](int a_i) { return UseEffects{ .seq = static_cast<std::uint32_t>(a_i + 1), .mechanism = REF, .effects = { { .ref = REF, .what = a_i % 2 == 0 ? UseEffect::kDisable : UseEffect::kEnable, .cell = CELL } } }; };
		one("moves a piece", 2, Encode(piece(0), MT::kUseEffects));
		often("that piece again", 2, 200, [&](int a_i) { return Encode(piece(a_i + 1), MT::kPieceChanges); });
		often("something else picked up", 2, 40, [](int a_i) {
			return Encode(PickupBatch{ false, { { .ref = REF + 0x100 + static_cast<std::uint32_t>(a_i), .base = BASE } } }, MT::kPickups);
		});

		often("shared XP", 2, 10, [](int a_i) { return Encode(SkillShare{ 0, 1.0f + static_cast<float>(a_i) }); });
		one("is down", 3, Encode(Downed{ 0, 1, 45, 100 }));
		often("a help", 2, 8, [](int) { return Encode(HelpUp{ 3 }); });

		// Each story's side can be asked for once: a dozen stories, and everybody on no side yet.
		SideRows rows{ true, {} };
		for (std::uint8_t story = 0; story < 12; ++story) {
			rows.marks.push_back({ story, SideMark::kCommitA, 200, QUEST + 0x100u + story });
		}
		one("says the stories", 1, Encode(rows));
		for (const PeerId peer : { 1u, 2u }) {
			one("is on no side", peer, Encode(OwnSides{ 1, true, {} }));
		}
		often("which side", 2, 12, [](int a_i) { return Encode(SideAsk{ 0, static_cast<std::uint8_t>(a_i), false }); });
		often("another run", 1, 600, [](int a_i) { return Encode(QuestRun{ .questId = QUEST, .run = static_cast<std::uint32_t>(a_i + 1), .flags = QuestRun::kFresh }, MT::kQuestRun); });
		QuestBatch world;
		world.entries.push_back({ QUEST + 0x200u, QuestEntry::kStage, 10, 0 });
		often("its world's quests", 1, 1100, [&](int) { return Encode(world, MT::kQuestWorld); });

		// One a turn, as nothing but the log's line of the first one dropped tells how many there were.
		for (int i = 0; i < 20; ++i) {
			a_session.Say(2, Encode(RestAsk{ 8 }));
			a_session.Next("2 asks for a rest", 0ms);
		}
	}

	// Who is let in and who is not, at a session with a password: its host's game (which has proved more), one with the right password,
	// and every refusal a hello can meet but those named in RecordedRunTests.cpp.
	inline void AtTheDoor(const Session::Heard& a_heard)
	{
		using namespace Protocol;
		constexpr std::string_view PASSWORD = "open sesame", WRONG = "open barley";
		Server::Options            options;
		options.password = PASSWORD;
		options.hostToken.assign(CHALLENGE_PROOF_SIZE, 0x5A);
		options.maxPlayers = 3;
		Session    session{ true, a_heard, options };
		const auto say = [&](const char* a_name, PeerId a_peer, Bytes a_packet, std::chrono::milliseconds a_time = 10ms) {
			session.Say(a_peer, std::move(a_packet));
			session.Next(std::format("{} {}", a_peer, a_name), a_time);
		};
		const auto time = [&](std::chrono::milliseconds a_time) { session.Next("time", a_time); };
		const auto hello = [](std::uint32_t a_name) { return Session::Greeting(a_name, a_name); };

		auto host = Session::Greeting(1, Session::HOST);
		host.proof = options.hostToken;
		session.Connect(1);
		say("comes, the host", 1, Encode(host));
		session.Knock(2, hello(2), PASSWORD);

		session.Connect(3);
		say("says a hello nobody can read", 3, { Fixture::Type(MT::kHello) });
		auto other = hello(4);
		other.magic ^= 1;
		session.Connect(4);
		say("is of another mod", 4, Encode(other));
		session.Connect(5);
		say("has the host's identity", 5, Encode(Session::Greeting(5, Session::HOST)));
		session.Connect(6);
		for (int i = 0; i <= Server::Options::MAX_CHALLENGES; ++i) {
			say("asks for a challenge", 6, Encode(hello(6)));
		}
		other = hello(7);
		other.contentHash = 0x4321;
		other.plugins.clear();
		session.Knock(7, other, PASSWORD);
		session.Connect(13);
		time(10ms);
		time(12s);  // says nothing

		// Known by an account: banned, and it is so on another connection and with another file of its own.
		session.Knock(30, hello(30), PASSWORD);
		say("bans the third", 1, Encode(HostCommand{ HostAction::kBan, 3, 0 }));
		time(1s);
		session.Connect(30);
		say("is back", 30, Encode(hello(35)));

		session.Knock(8, hello(8), PASSWORD);
		session.Knock(9, hello(9), PASSWORD);  // one too many
		session.Knock(12, hello(2), PASSWORD);  // the second player on a new connection
		session.Leave(8, true);
		time(10ms);

		say("wants to be asked", 1, Encode(JoinRule{ true }));
		session.Knock(33, hello(33), PASSWORD);
		time(2s);
		say("turns the first away", 1, Encode(JoinAnswer{ 1, JoinVerdict::kTurnAway }));
		time(2s);
		session.Knock(33, hello(33), PASSWORD);  // a moment ago
		session.Knock(14, hello(14), PASSWORD);
		time(2s);
		session.Knock(15, hello(14), PASSWORD);  // the same player: the connection before waits no more
		time(121s);  // no answer
		session.Knock(16, hello(16), PASSWORD);
		time(2s);
		say("lets the third in", 1, Encode(JoinAnswer{ 3, JoinVerdict::kLetIn }));
		say("wants to be asked no more", 1, Encode(JoinRule{ false }));
		session.Leave(16, true);
		time(10ms);

		// Wrong passwords from one house: free at first, then a wait after each, and only so many who wait.
		for (PeerId peer = 42; peer <= 46; ++peer) {
			session.Knock(peer, hello(peer), WRONG);
		}
		session.Knock(47, hello(47), PASSWORD, true);
		session.Knock(48, hello(48), WRONG, true);
		session.Knock(49, hello(49), PASSWORD, true);
		session.Knock(42, hello(42), PASSWORD);  // no place to wait
		for (int i = 0; i < 6; ++i) {
			time(1s);
		}
	}

	// The session: every message once from each of three, what counts only one after another, every message past its budget, players
	// who leave, are lost, come back and are sent away, and a long time in which nobody says anything.
	inline void Play(const Session::Heard& a_heard, int a_burst = PAST_ITS_BUDGET)
	{
		static const auto samples = ProtocolSamples::Samples();
		const auto        type = [](const auto& a_sample) { return static_cast<MT>(a_sample.packet[0]); };
		const auto        everything = [&](Session& a_session, PeerId a_peer, const char* a_when) {
			for (const auto& sample : samples) {
				if (type(sample) == MT::kHello) {
					continue;
				}
				a_session.Say(a_peer, sample.packet);
				a_session.Next(std::format("{} {} {}", a_peer, a_when, sample.name));
				a_session.Back(a_peer);
				a_session.Next("back", 500ms);
				for (PeerId peer = 1; peer <= 3; ++peer) {
					if (a_session.Lost(peer)) {
						a_session.Join(peer);
					}
				}
			}
		};
		const auto idle = [](Session& a_session, int a_turns, std::chrono::milliseconds a_time) {
			for (int i = 0; i < a_turns; ++i) {
				a_session.Next("time", a_time);
			}
		};
		{
			Session session{ true, a_heard };
			for (PeerId peer = 1; peer <= 3; ++peer) {
				session.Join(peer, peer == 3);
			}
			for (PeerId peer = 1; peer <= 3; ++peer) {
				everything(session, peer, "once");
			}
			for (const auto& scenario : Scenarios::All()) {
				if (scenario.setup != 0) {
					continue;
				}
				session.Connect(4);
				for (const auto& [peer, packet] : scenario.steps) {
					if (peer == 0) {
						session.Next(scenario.name + ": time", 500ms * packet[0]);
					} else {
						session.Say(static_cast<PeerId>(peer), packet);
						session.Next(scenario.name);
					}
				}
				session.Leave(4, false);
				for (PeerId peer = 1; peer <= 3; ++peer) {
					session.Back(peer);
				}
				session.Next(scenario.name + ": over", 10s);
			}
			for (const PeerId peer : { 2u, 1u }) {
				for (const auto& sample : samples) {
					if (type(sample) == MT::kHello || type(sample) == MT::kHostCommand) {
						continue;
					}
					for (int i = 0; i < a_burst; ++i) {
						session.Say(peer, sample.packet);
					}
					session.Next(std::format("{} often {}", peer, sample.name));
					for (int i = 0; i < 3; ++i) {  // the budgets have a little again: what is owed
						session.Say(peer, sample.packet);
						session.Next("a little later", 300ms);
					}
					session.Back(peer);
					session.Next("back", 20s);
				}
			}
			for (const PeerId peer : { 2u, 1u }) {
				for (const auto& sample : samples) {
					if (type(sample) == MT::kHello || type(sample) == MT::kHostCommand) {
						continue;
					}
					// Each with a byte or two of it another: one said again as it was is not passed on, whatever its budget.
					for (int i = 0; i < a_burst && sample.packet.size() > 1; ++i) {
						auto       packet = sample.packet;
						const auto most = packet.size() - 1;
						const auto at = static_cast<std::size_t>(i) % most;
						packet[1 + at] ^= static_cast<std::uint8_t>(1 + static_cast<std::size_t>(i) / most);
						session.Say(peer, std::move(packet));
					}
					session.Next(std::format("{} often {}, changed", peer, sample.name));
					session.Back(peer);
					session.Next("back", 20s);
					for (PeerId other = 1; other <= 3; ++other) {
						if (session.Lost(other)) {
							session.Join(other);
						}
					}
				}
			}
			session.Leave(3, true);
			session.Next("3 says goodbye");
			idle(session, 5, 2s);
			session.Join(13, true);
			session.Leave(2, false);
			session.Next("2 is lost");
			idle(session, 5, 2s);
			session.Join(12);
			session.Say(1, Protocol::Encode(Protocol::HostCommand{ Protocol::HostAction::kKick, 3, 0 }));
			session.Next("3 is sent away");
			idle(session, 2, 1s);
			session.Join(23);
			session.Leave(1, false);
			session.Next("the host is lost");
			idle(session, 5, 2s);
			session.Join(11);
			idle(session, 120, 5s);
			for (const PeerId peer : { 11u, 12u, 23u }) {
				session.Leave(peer, true);
				session.Next(std::format("{} leaves at the end", peer));
			}
			idle(session, 3, 60s);
		}
		{
			Session session{ false, a_heard };
			for (PeerId peer = 1; peer <= 3; ++peer) {
				session.Join(peer);
			}
			for (const auto& scenario : Scenarios::All()) {
				if (scenario.setup == Scenarios::kNobodyHosts) {
					for (const auto& [peer, packet] : scenario.steps) {
						session.Say(static_cast<PeerId>(peer), packet);
						session.Next(scenario.name);
					}
				}
			}
			everything(session, 1, "with no host");
			session.Leave(1, true);
			session.Next("1 says goodbye");
			idle(session, 20, 5s);
		}
		{
			Server::Options options;
			options.rules.shareCombatXp = 50;
			Session session{ true, a_heard, options };
			for (PeerId peer = 1; peer <= 3; ++peer) {
				session.Join(peer);
			}
			PastWhatCounts(session);
			idle(session, 5, 5s);
		}
		AtTheDoor(a_heard);
	}
}
