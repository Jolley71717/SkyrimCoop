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
			if (!records) {
				return;
			}
			Record(Sent{ a_peer, a_reliable, a_data.empty() ? 0 : a_data[0], a_data.size(), Hash(a_data) });
		}
		void Disconnect(PeerId a_peer) override
		{
			Record(Sent{ .peer = a_peer, .type = -1 });
			std::lock_guard lock{ mutex };
			closing.push_back(a_peer);
			closed.insert(a_peer);
		}
		void                        Close() override {}
		[[nodiscard]] std::string   Describe(PeerId a_peer) const override { return std::format("fake {}", a_peer); }
		[[nodiscard]] bool          IsLocal(PeerId a_peer) const override { return a_peer % 10 == 1; }
		[[nodiscard]] std::uint64_t Source(PeerId a_peer) const override { return 0xFA4E000000000000u + a_peer; }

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

		Session(bool a_hosted, Heard a_heard) :
			heard(std::move(a_heard)), hosted(a_hosted)
		{
			Server::Options options;
			options.udpLoopbackOnly = true;
			options.hostIdentity = a_hosted ? HOST : 0;
			options.bookSizes = 30s;
			options.pollWait = 0ms;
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

		void Join(PeerId a_peer, bool a_otherOrder = false)
		{
			const auto name = a_peer % 10;  // peer 12 is player 2 again
			auto       hello = Fixture::MakeHello(std::format("Player {}", name), name == 1 && hosted ? HOST : name);
			hello.contentHash = a_otherOrder ? 0x4321 : 0x1234;
			hello.plugins = a_otherOrder ? Protocol::ComparedLoadOrder({ "Skyrim.esm", "D.esp", "A.esp" }, { "L4.esl" }) : Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
			Connect(a_peer);
			Say(a_peer, Protocol::Encode(hello));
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
	}
}
