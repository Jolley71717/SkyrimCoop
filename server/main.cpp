// Standalone dedicated server: SkyrimCoopServer.exe [--port N] [--max-players N] [--password X] [--loopback-only] [--books S]
//                    [--npc-level average|highest|host|own] [--catch-up-xp 0-100] [--share-combat-xp 0-100] [--host-identity HEX]
//                    [--host first|HEX]
// --npc-level: whose level the session's levelled NPCs are rolled at (SessionLevel.h; average unless said).
// --host first|HEX: tests only: the first game to join from this machine, or (as --host-identity) the one with that identity, is the session's host.
// --books S: a line with the sizes of its books every S seconds (Server::Options::bookSizes), for a soak.
// --loopback-only: this machine only (tests and soaks): nothing from outside can reach it, and Windows asks nothing.
// --catch-up-xp and --share-combat-xp: the host's rules, percent, as iCatchUpXp and iShareCombatXp in SkyrimCoop.ini (10 and 0).
// --host-identity: the player on this machine who says this identity in their hello is the session's host, as in a game
// that hosts (the fast lane: a bot as the host): its rules, removals and bans are taken. A server without it has no host.
// From any other PC that same identity is an ordinary player, with none of the host's rights, be it the real host or not.
// Its output names no player: "player 2", a masked address.
// Exit codes: 0 stopped (Ctrl+C); 1 it could not start; 2 its options; 3 something in it failed and the session was ended (the log says what).

#include "Protocol.h"
#include "Server.h"
#include "SessionLevel.h"

#ifdef _WIN32
#	include <Windows.h>
#else
#	include <csignal>
#endif

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace
{
	std::atomic<bool> quit{ false };
	std::atomic<bool> stopped{ false };

#ifdef _WIN32
	BOOL WINAPI OnConsoleSignal(DWORD)
	{
		quit = true;
		// Closing the window ends the process as soon as this returns, so give main() time to
		// disconnect everyone cleanly (Windows allows about five seconds).
		for (int i = 0; i < 40 && !stopped; ++i) {
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		return TRUE;
	}
#else
	// Ctrl+C or a kill (SIGINT, SIGTERM): the process goes on until main() returns, so only
	// mark the end here; main() disconnects everyone and returns.
	void OnSignal(int)
	{
		quit = true;
	}
#endif

	template <class T>
	bool ParseNumber(std::string_view a_str, T& a_out, int a_base = 10)
	{
		const auto [ptr, ec] = std::from_chars(a_str.data(), a_str.data() + a_str.size(), a_out, a_base);
		return ec == std::errc{} && ptr == a_str.data() + a_str.size();
	}
}

int main(int argc, char* argv[])
{
	Server::Options options;
	options.port = Protocol::DEFAULT_PORT;

	for (int i = 1; i < argc; ++i) {
		const std::string_view arg = argv[i];
		const bool             hasValue = i + 1 < argc;
		if (arg == "--port" && hasValue && ParseNumber(argv[i + 1], options.port)) {
			++i;
		} else if (arg == "--max-players" && hasValue && ParseNumber(argv[i + 1], options.maxPlayers) && options.maxPlayers >= 1 && options.maxPlayers <= Protocol::MAX_PLAYERS) {
			++i;
		} else if (arg == "--catch-up-xp" && hasValue && ParseNumber(argv[i + 1], options.rules.catchUpXp) && options.rules.catchUpXp <= Protocol::MAX_CATCH_UP_XP) {
			++i;
		} else if (arg == "--share-combat-xp" && hasValue && ParseNumber(argv[i + 1], options.rules.shareCombatXp) &&
				   options.rules.shareCombatXp <= Protocol::MAX_SHARE_COMBAT_XP) {
			++i;
		} else if (arg == "--password" && hasValue) {
			options.password = argv[++i];
		} else if (int seconds = 0; arg == "--books" && hasValue && ParseNumber(argv[i + 1], seconds) && seconds >= 0 && seconds <= 3600) {
			options.bookSizes = std::chrono::seconds(seconds);
			++i;
		} else if (arg == "--host-identity" && hasValue && ParseNumber(argv[i + 1], options.hostIdentity, 16) && options.hostIdentity != 0) {
			++i;
		} else if (arg == "--npc-level" && hasValue && SessionLevel::Parse(argv[i + 1])) {
			options.npcLevel = *SessionLevel::Parse(argv[++i]);
		} else if (arg == "--host" && hasValue && options.hostIdentity == 0 && std::string_view{ argv[i + 1] } == "first") {
			options.hostFirst = true;
			++i;
		} else if (arg == "--host" && hasValue && ParseNumber(argv[i + 1], options.hostIdentity, 16) && options.hostIdentity != 0) {
			++i;
		} else if (arg == "--loopback-only") {
			options.udpLoopbackOnly = true;
		} else {
			std::cerr << "usage: SkyrimCoopServer [--port N] [--max-players 1-" << Protocol::MAX_PLAYERS << "] [--password X] [--loopback-only] [--books SECONDS] [--catch-up-xp 0-100] [--share-combat-xp 0-100] [--host-identity HEX] [--host first|HEX] [--npc-level average|highest|host|own]\n"
						 "--host-identity: the host is the player with that identity on this PC. From another PC the same player has no host rights.\n";
			return 2;
		}
	}

	Server server{ [](std::string_view a_line) {
		std::cout << a_line << std::endl;
	} };

	if (!server.Start(options)) {
		return 1;
	}

#ifdef _WIN32
	SetConsoleCtrlHandler(OnConsoleSignal, TRUE);
#else
	std::signal(SIGINT, OnSignal);
	std::signal(SIGTERM, OnSignal);
#endif
	std::cout << "Press Ctrl+C to stop." << std::endl;

	while (!quit && !server.Broke()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
	}

	const bool broke = server.Broke();
	server.Stop();
	if (broke) {
		std::cout << "server: it ends here (exit code 3); start it again to go on playing" << std::endl;
	}
	stopped = true;
	return broke ? 3 : 0;
}
