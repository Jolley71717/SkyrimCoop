#pragma once

#include "JoinProof.h"
#include "KeyMaker.h"
#include "Protocol.h"
#include "HorseBook.h"
#include "PuzzleBook.h"
#include "RideBook.h"
#include "Transport.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The session server: lets players in (same mod version, same load order, the host's password), tells them about
// each other and passes each player's state on to the rest. Runs on its own thread; used by the standalone
// SkyrimCoopServer.exe and, once the game side exists, by the game plugin when a player hosts.
//
// This is the first, small server. The shared world (kills, loot, doors, quests, who runs which NPC) is what
// docs/PLAN.md's later phases add to it.
class Server
{
public:
	struct Options
	{
		std::uint16_t port = Protocol::DEFAULT_PORT;
		std::size_t   maxPlayers = 4;  // at most Protocol::MAX_PLAYERS
		std::string   password;        // empty = no password

		// What the host set for everyone in the session (catch-up XP, shared combat XP): every welcome says it.
		Protocol::SessionRules rules;
		Protocol::HouseRule    houses = Protocol::HouseRule::kEveryone;  // who may use a house's chests where its owner set nothing
		std::chrono::milliseconds houseGrace{ 10'000 };  // a move at one just closed still counts for this long (tests: none)

		// Accept UDP connections only from this machine (the host's own game), e.g. when friends
		// connect through Steam instead.
		bool udpLoopbackOnly = false;

		// The Hello::identity of the game this server runs in (0: none, a dedicated server). That game,
		// connecting from this machine, is the host: every welcome names it. Any other connection from this
		// machine (a bot, a tunnel to another PC) is an ordinary player.
		std::uint64_t hostIdentity = 0;
		// ... and what only that game knows: random bytes made as it began to host, given in its hello (Hello::proof). The identity
		// is a file, and a friend may have a copy of it. Empty (a server of its own, tests): the
		// identity on this machine alone tells, and from another it is an ordinary player's. Never logged.
		std::vector<std::uint8_t> hostToken;
		// ... or the first game that joins from this machine, and it again when it comes back (the fast lane's: its game
		// connects to a server of its own, whose host nobody would be).
		bool hostFirst = false;

		// Where the host's bans are kept (common/BanList.h); empty: they hold only until the server stops.
		std::filesystem::path banFile;

		// The host is asked before a player is let in (kJoinRule changes it while the server runs). A dedicated server has no
		// host to ask, and lets in as ever.
		bool askToJoin = false;
		// One who waits for the host's answer this long is turned away, told that none came. Tests shorten it.
		std::chrono::milliseconds answerTimeout{ 120000 };
		// One the host turned away, or never answered, is told no again for this long without the host being asked. Tests shorten it.
		std::chrono::milliseconds askAgainAfter{ 60000 };
		// One who waits and drops out keeps their place in the host's list this long. Tests shorten it.
		std::chrono::milliseconds rememberAsker{ 60000 };
		// The host's game hears of a change in who waits no more often than this. Tests shorten it.
		std::chrono::milliseconds requestsEvery{ 1000 };

		// A connection that has not said hello after this long is dropped. Tests shorten it.
		std::chrono::milliseconds helloTimeout{ 10000 };
		// The password's rounds, said in each challenge (JoinProof::ROUNDS). Tests take fewer.
		std::uint32_t passwordRounds = JoinProof::ROUNDS;
		// The first wait after wrong passwords from one place (GuessPace). Tests shorten it.
		std::chrono::milliseconds guessWait{ 1000 };
		// Answers from one place that wait their turn after its wrong ones: the oldest. Each holds a connection.
		static constexpr int MAX_WAITING_ANSWERS = 3;
		// Makes the password's key (none: JoinProof::DeriveKey). Tests let it fail.
		KeyMaker::Derive deriveKey;
		// Challenges one connection may be sent: one, and a few for an answer that came too late or a password just changed.
		static constexpr int MAX_CHALLENGES = 4;

		// Whose level the session's levelled NPCs are rolled at (SessionLevel.h; sNpcLevel, --npc-level).
		Protocol::NpcLevelRule npcLevel = Protocol::NpcLevelRule::kAverage;

		// How long the ride or sit of an NPC its game let go of waits to be said anew. Tests change it.
		std::chrono::milliseconds rideWait = RideBook::LEFT_WAIT;
		std::size_t               puzzlesEach = PuzzleBook::MAX_EACH;  // one player's share of the book of puzzles. Tests make it smaller.
		std::chrono::milliseconds horseWait = HorseBook::IDLE_WAIT;  // a lent horse nobody is on goes back after this
		std::chrono::milliseconds horseCalledWait = HorseBook::CALLED_WAIT;  // one called back isn't lent to the same friend before this

		// How often the server logs the sizes of its books ("server: books players=... npcs=..."); 0: never. The soak
		// (tools/fastlane/soak.ps1) reads them: a book that only grows is a leak.
		std::chrono::seconds bookSizes{ 0 };

		// The time and the random numbers the server goes by (none: the system's). Tests set them, so that a run can be the same again
		// (tests/RecordedRun.h). Asked in the server's thread alone.
		std::function<std::chrono::steady_clock::time_point()> timeNow;
		std::function<std::chrono::system_clock::time_point()> dateNow;      // the day a ban was made
		std::function<bool(std::span<std::uint8_t>)>           randomBytes;  // false: it has none
		// How long the loop waits for the UDP port before it looks at the other transports. Tests that step the server wait for nothing.
		std::chrono::milliseconds pollWait{ 5 };
	};

	using LogFn = std::function<void(std::string_view)>;

	// a_log is called from the server thread (and from Start). Its lines name no player: "player 2", a masked
	// address or an alias (common/Redact.h), and each has been through Redact::Scrub.
	explicit Server(LogFn a_log);
	~Server();

	Server(const Server&) = delete;
	Server& operator=(const Server&) = delete;

	// Binds the UDP port and starts the server thread. Players can also arrive through any extra
	// transports (e.g. Steam). Returns false if the port can't be bound.
	bool Start(const Options& a_options, std::vector<std::unique_ptr<ServerTransport>> a_extraTransports = {});
	// Drops every connection and stops the server thread.
	void Stop();

	// The session was ended because something in the server failed (said in the log): everybody's connection is closed, or is just
	// being. Running until Stop all the same. Any thread.
	[[nodiscard]] bool Broke() const { return broke; }
	[[nodiscard]] bool Running() const { return running; }
	// Players in the session right now. Any thread.
	[[nodiscard]] std::size_t Players() const { return players; }
	// The password asked of whoever joins from now on (empty: none). Those in stay in. Any thread.
	void SetPassword(std::string a_password);

private:
	void Run();    // the thread: Serve, and the end in good order
	void Serve();  // the session, until it is stopped or can't go on
	void Broken(std::string_view a_what, std::string_view a_why) noexcept;

	LogFn                                         log;
	Options                                       options;
	std::mutex                                    passwordLock;  // options.password, which the host may change while it runs
	std::vector<std::unique_ptr<ServerTransport>> transports;
	std::thread                                   thread;
	std::atomic<bool>                             running{ false };
	std::atomic<bool>                             broke{ false };
	std::atomic<bool>                             stopRequested{ false };
	std::atomic<std::size_t>                      players{ 0 };
};
