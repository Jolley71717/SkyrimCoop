#include "Server.h"

#include "server/World.h"

#include "EnetTransport.h"
#include "FormIds.h"
#include "Name.h"
#include "Redact.h"
#include "ServerVital.h"
#include "Text.h"

#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <format>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// Where the tests put a failure in and the bench takes the time (tests/CountedServer.h, tools/server-bench): nothing at all in the
// server that ships.
#ifndef SERVER_PROBE
#	define SERVER_PROBE(...)
#endif

namespace
{
	// How a joiner's load order differs from the session's table, for the log: counts only. A plugin's name is the
	// player's own business (a host can name one after themselves), and the plugins that differ are named in each game's
	// own log (src/net/Session.cpp), where they are that player's. Names are looked up, not searched for: each list may
	// hold thousands (Protocol::MAX_PLUGINS), and any game that connects can send one.
	std::string LoadOrderDifference(const std::vector<std::string>& a_table, const std::vector<std::string>& a_joiner)
	{
		const auto table = FormIds::Table::Of(a_table);
		const auto joiner = FormIds::Table::Of(a_joiner);
		const auto missing = [](const FormIds::Table& a_from, const FormIds::Table& a_in) {
			std::size_t count = 0;
			for (const auto* kind : { &a_from.full, &a_from.light }) {
				count += static_cast<std::size_t>(std::ranges::count_if(*kind, [&](const std::string& a_name) { return !a_in.Find(a_name); }));
			}
			return count;
		};
		const auto theirs = missing(joiner, table);
		const auto lacking = missing(table, joiner);
		if (theirs == 0 && lacking == 0) {
			return "the same plugins, in another order";
		}
		return std::format("{} plugins the session has not, {} of the session's it lacks", theirs, lacking);
	}
}

// Every line goes through Redact::Scrub. The lines name players by number and mask addresses already, but a
// transport's description or a plugin's name (a host can name one after a SteamID64) is not the server's to vouch
// for, and the dedicated server prints its lines as they come.
Server::Server(LogFn a_log) :
	log([a_log = std::move(a_log)](std::string_view a_line) {
		try {
			a_log(Redact::Scrub(a_line));
		} catch (...) {  // a line that is not written is no reason to stop
		}
	})
{}

Server::~Server()
{
	Stop();
}

bool Server::Start(const Options& a_options, std::vector<std::unique_ptr<ServerTransport>> a_extraTransports)
{
	if (running && !broke) {
		return true;
	}
	Stop();  // one that broke down: its thread is over, or about to be

	options = a_options;
	options.maxPlayers = std::clamp<std::size_t>(options.maxPlayers, 1, Protocol::MAX_PLAYERS);

	// Allow a couple of extra connections so full servers can still send a rejection, and those who wait for the host.
	std::string error;
	auto        enet = EnetServerTransport::Create(options.port, options.maxPlayers + 2 + (options.hostIdentity != 0 ? Protocol::MAX_JOIN_WAITING : 0),
		options.udpLoopbackOnly, error);
	if (!enet) {
		log("server: " + error);
		return false;
	}
	transports.clear();
	transports.push_back(std::move(enet));
	for (auto& transport : a_extraTransports) {
		transports.push_back(std::move(transport));
	}

	stopRequested = false;
	broke = false;
	players = 0;
	try {
		SERVER_PROBE("start");
		thread = std::thread([this] { Run(); });
	} catch (...) {
		transports.clear();
		log("server: its thread could not be started: " + SessionServer::Why());
		return false;
	}
	running = true;
	log(std::format("server: listening on UDP port {}{} (max {} players, {} transports, protocol {}{})", options.port,
		options.udpLoopbackOnly ? " (this machine only)" : "", options.maxPlayers, transports.size(), Protocol::VERSION,
		options.password.empty() ? "" : ", password set"));
	return true;
}

void Server::Stop()
{
	if (!running) {
		return;
	}
	stopRequested = true;
	if (thread.joinable()) {
		thread.join();
	}
	transports.clear();
	players = 0;
	running = false;
	log("server: stopped");
}

void Server::SetPassword(std::string a_password)
{
	std::scoped_lock l{ passwordLock };
	if (options.password != a_password) {
		options.password = std::move(a_password);
		log(options.password.empty() ? "server: no password is asked from now on" : "server: a new password is asked of whoever joins from now on");
	}
}

void Server::Broken(std::string_view a_what, std::string_view a_why) noexcept
{
	try {
		log(std::format("server: the session is ended, as it can't go on: {} failed: {}", a_what, a_why));
	} catch (...) {  // no memory for the line
	}
	broke = true;
}

// The thread. Whatever fails in it, it ends here: the connections are closed, which tells everybody that the session is over, and
// whoever started the server sees it broke down (Broke).
void Server::Run()
{
	try {
		SessionServer::World world{ log, options, passwordLock, transports, stopRequested, players, [this](std::string_view a_what, std::string_view a_why) { Broken(a_what, a_why); } };
		world.Serve();
	} catch (...) {
		Broken("the server", SessionServer::Why());
	}
	for (const auto& transport : transports) {
		try {
			transport->Close();
		} catch (...) {
			log("server: a transport could not be closed");
		}
	}
}

void SessionServer::World::Serve()
{
	const auto countPlayers = [&] {
		return static_cast<std::size_t>(std::ranges::count_if(peers, [](const auto& a_entry) { return a_entry.second.joined; }));
	};
	const auto knownAs = [&](const PeerKey& a_key, std::uint64_t a_identity) {
		const auto account = transports[a_key.first]->Identity(a_key.second);
		return account != 0 ? Known{ account, 0 } : Known{ 0, a_identity };
	};
	// Told no again for a while, for that reason: whom the host turned away or never answered, and whoever was let go of.
	const auto pause = [&](const Known& a_known, std::string_view a_reason) {
		const auto now = timeNow();
		std::erase_if(paused, [&](const auto& a_entry) { return a_entry.second.until <= now; });
		if (a_known != Known{} && paused.size() < 4096) {
			paused[a_known] = { now + options.askAgainAfter, a_reason };
		}
	};
	constexpr std::string_view KEPT_FAILING = "reject.kept_failing";
	// What fails stays where it fails (docs/DESIGN.md, "What fails in the server"): one message, one timed step of one player, one
	// connection. Without some of them the session can't go on (common/ServerVital.h): it ends in good order.
	using ServerVital::Step;
	const auto endSession = [&](std::string_view a_what, std::string_view a_why) {
		if (!std::exchange(over, true)) {
			Broken(a_what, a_why);
		}
	};
	const auto step = [&](std::string_view a_name, Step a_step, auto&& a_run) {
		if (over) {
			return;
		}
		try {
			SERVER_PROBE(a_name);
			a_run();
		} catch (...) {
			const auto why = Why();
			if (a_step == Step::kEnds) {
				endSession(a_name, why);
				return;
			}
			try {
				const auto what = failures.Failed(a_name, timeNow(), a_step == Step::kLasting);
				if (what == TickRules::Do::kSay) {
					log(std::format("server: {} failed and is left out: {} (said once; the rest goes on)", a_name, why));
				} else if (what == TickRules::Do::kEnd) {
					endSession(a_name, why);
				}
			} catch (...) {  // no memory for the words
			}
		}
	};
	// A timed step of one player's. One whose steps go on failing loses the connection, and the session goes on: that is whoever could
	// not be told, or else the player whose step it is.
	const auto stepOf = [&](const PeerKey& a_key, std::string_view a_name, auto&& a_run) {
		if (over) {
			return;
		}
		unheard.reset();
		try {
			SERVER_PROBE(a_name);
			a_run();
		} catch (...) {
			const auto why = Why();
			const auto it = peers.find(unheard.value_or(a_key));
			if (it == peers.end() || it->second.letGo) {
				return;
			}
			auto& [key, peer] = *it;
			try {
				const auto what = peer.failures.Failed(a_name, timeNow(), true);
				if (what == TickRules::Do::kSay) {
					log(std::format("server: {} failed and is left out: {} (player {}; said once, the rest goes on)", a_name, why, peer.playerId));
				}
				if (what != TickRules::Do::kEnd) {
					return;
				}
				log(std::format("server: player {} loses the connection, as {} goes on failing: {}", peer.playerId, a_name, why));
			} catch (...) {  // no memory for the words
				return;
			}
			if (hostId != 0 && peer.playerId == hostId) {  // the session is its game's own
				endSession(a_name, why);
				return;
			}
			peer.letGo = true;
			try {  // told why, so its game does not try to get back in; should even that fail, it hears it with its next hello
				pause(knownAs(key, peer.identity), KEPT_FAILING);
				send(key, Protocol::Encode(Protocol::Reject{ Text::GetEnglish(KEPT_FAILING) }), true);
			} catch (...) {
			}
			try {
				transports[key.first]->Disconnect(key.second);  // its kDisconnect event takes them out of the session
			} catch (...) {
				endSession("closing a connection", Why());
			}
		}
	};
	// One not let in, whose own hello, wait or connection failed. Never fails.
	const auto shutOut = [&](const PeerKey& a_key, std::string_view a_why) {
		if (const auto it = peers.find(a_key); it != peers.end()) {
			it->second.held.reset();
			if (it->second.request != 0) {
				askers.Gone(it->second.request, timeNow());
				requestsChanged = true;
			}
		}
		std::string reason;
		try {
			reason = Text::GetEnglish("reject.no_answer");
			log(std::format("server: a connection not let in failed and is left out: {}", a_why));
		} catch (...) {
		}
		refuse(a_key, std::move(reason), "something failed as it was looked at");
	};

	// What a player holds of the session's world goes with them: as they leave the session, or their game goes apart.
	const auto leaveWorld = [&](const PeerKey& a_key, const Peer& a_peer, bool a_goodbye = false) {
		// The NPC they talked with is free for the others.
		(void)talks.Left(a_peer.playerId);
		// Their drops still lying go with them: their game puts each back in its world as it leaves the session.
		const auto withdrawn = drops.Left(a_peer.playerId);
		for (const auto& gone : withdrawn) {
			broadcast(Protocol::Encode(gone), true, &a_key);
		}
		if (!withdrawn.empty()) {
			log(std::format("server: {} item(s) player {} dropped went with them", withdrawn.size(), a_peer.playerId));
		}
		// The dead their spells had up lie again, before they are nobody's.
		sendDowns(ups.Left(a_peer.playerId), a_peer.playerId, Protocol::UpEnd::kLeft, &a_key);
		scenesLost(scenes.Leave(a_peer.playerId), &a_key);
		guards.Left(a_peer.playerId);
		// The NPCs their game ran are nobody's now: the games that have them loaded claim them again. Their spawns go.
		if (const auto released = npcs.Leave(a_peer.playerId); !released.empty()) {
			Protocol::NpcOwners told;
			for (const auto& key : released) {
				told.owners.push_back({ key, 0 });
				npcGear.erase(key);
				npcHovers.erase(key);
				endChange(key);
				fates.Released(key);
				rides.Left(key, timeNow());
				sits.Left(key, timeNow());
			}
			broadcast(Protocol::Encode(told), true, &a_key);
			log(std::format("server: the {} NPC(s) player {} ran are nobody's now", released.size(), a_peer.playerId));
		}
		// What their game made goes from the book: a friend's game that shows one keeps its copy as its own (their twin of it
		// was its own all along) and says it again as its made NPC.
		if (const auto gone = made.Leave(a_peer.playerId); !gone.empty()) {
			log(std::format("server: the {} NPC(s) player {}'s game made are no longer shared from it", gone.size(), a_peer.playerId));
		}
		fates.Left(a_peer.playerId);
		minds.Leave(a_peer.playerId);
		dragons.Leave(a_peer.playerId);
		// What their scripts made of NPCs is over with their world; a game whose own scripts did the same says it again.
		std::erase_if(npcRaces, [&](const auto& a_npc) {
			if (a_npc.first.spawner != a_peer.playerId && a_npc.second.by != a_peer.playerId) {
				return false;
			}
			broadcast(Protocol::Encode(Protocol::NpcRace{ .key = a_npc.first }), true, &a_key);
			return true;
		});
		std::erase_if(npcHovers, [&](const auto& a_npc) { return a_npc.spawner == a_peer.playerId; });
		// Their ride, and those of the NPCs their game ran, end: the others get the riders off.
		if (auto ended = rides.Leave(a_peer.playerId); !ended.empty()) {
			sendRides(nullptr, &a_key, std::move(ended), false);
		}
		// And whatever furniture they and their NPCs were in: the others stand them up.
		if (auto ended = sits.Leave(a_peer.playerId); !ended.empty()) {
			sendSits(nullptr, &a_key, std::move(ended), false);
		}
		// What they held or threw is nobody's now (the others' games end a hold that stops coming).
		objects.Leave(a_peer.playerId);
		bodies.Leave(a_peer.playerId);
		chests.Left(a_peer.playerId);
		houseHeldLeft = houseHeld.Left(a_peer.playerId) || houseHeldLeft;
		partFollowers(a_key, a_peer, a_goodbye);
		sides.Left(a_peer.playerId);
		groupDown.Up(a_peer.playerId);
		partHorses(a_key, a_peer);
		rests.Left(a_peer.playerId, timeNow());  // their yes is not waited for any more, and their own ask ends
		updateLevel(a_peer.playerId);
	};
	// A joined player is gone: the others hear it.
	const auto left = [&](const PeerKey& a_key, const Peer& a_peer, std::string_view a_why, bool a_goodbye = false) {
		log(std::format("server: player {} left ({})", a_peer.playerId, a_why));
		tellDuels(duels.Left(a_peer.playerId));  // before the others forget them: the notice has their name
		broadcast(Protocol::Encode(Protocol::PlayerLeft{ a_peer.playerId }), true, &a_key);
		for (auto& [key, peer] : peers) {
			peer.modLooksOut.Forget(a_peer.playerId);
		}
		room.Left(a_peer.playerId);
		if (room.Known()) {
			broadcast(Protocol::Encode(room.Room()), true, &a_key);
		}
		if (a_peer.playerId == hostId) {
			hostId = 0;  // the rules stay: the session goes on as it was played
			saidRequests = {};  // it comes back with no list
			requestsChanged = true;
			nextSaid = {};
		}
		if (!a_peer.apart) {
			leaveWorld(a_key, a_peer, a_goodbye);  // one apart holds nothing of it
		} else if (a_goodbye) {
			partFollowers(a_key, a_peer, true);  // but their followers, kept since they went apart
		}
	};

	// Whose clock is the session's: the host's game while it is in, else the player in the session longest (a dedicated
	// server's session, or the host gone or apart), the lower player id on a tie; 0 with nobody in. As the sister project's.
	const auto clockOwner = [&]() -> std::uint32_t {
		const Peer* longest = nullptr;
		for (const auto& [key, peer] : peers) {
			if (!peer.joined || peer.apart) {
				continue;
			}
			if (hostId != 0 && peer.playerId == hostId) {
				return hostId;
			}
			if (!longest || peer.joinedAt < longest->joinedAt || (peer.joinedAt == longest->joinedAt && peer.playerId < longest->playerId)) {
				longest = &peer;
			}
		}
		return longest ? longest->playerId : 0;
	};

	// Nothing kept of any world: a session's first player came in, or everyone starts a new game together.
	const auto newWorld = [&] {
		refs.Clear();
		refsFullSaid = false;
		quests.Clear();        // the quests
		questsFullSaid = false;
		questRuns.Clear();     // their runs
		questRunsFullSaid = false;
		gifts.Clear();         // what their objects gave
		giftsFullSaid = false;
		prints.Clear();        // what they look like
		printsFullSaid = false;
		coopRules.clear();     // and how they are judged
		sides.Clear();         // and which side it was on
		sessionClock.reset();  // its clock was another world's
		sessionDays.Clear();
		dragonWait = {};       // as was its wait for a dragon
		minds.Clear();         // and what was on its NPCs' minds
		dragons = {};          // and its dragon attacks
		loot.Restart((std::uint64_t{ random() } << 32) | random());  // its loot, under a new log id
		lootFullSaid = false;
		houses.Clear();        // and who owned a house in it
		houseHeld.Clear();
		chests.Clear();
		housesLeft.clear();
		drops.Clear();         // what lay about in it (its numbers go on), under a new book's id
		dropBook = (std::uint64_t{ random() } << 32) | random() | 1;
		broadcast(Protocol::Encode(Protocol::DropBook{ dropBook }), true, nullptr);
		npcRaces.clear();      // what its NPCs had become
		npcHovers.clear();
		npcsChanged.clear();   // nor which of them were something else
		scenes.Clear();        // nor who led its scenes
		guards.Clear();        // nor whom its scripts let be hurt
		for (const auto& up : ups.All()) {
			sendDowns({ up.key }, up.player, Protocol::UpEnd::kLeft, nullptr);
		}
		ups.Clear();           // nor whom a spell had up in it
		fates.Clear();         // the deaths and wounds of the last one are not this one's
		rides.Clear();         // nor its rides
		sits.Clear();          // nor who sat where
		objects.Clear();       // nor where its loose objects lay
		bodies.Clear();        // nor how its dead lie
		talks.Clear();         // nor who talked with whom
		pickups.Clear();       // nor what was taken from its world
		pickupsFullSaid = false;
		traps.Clear();         // nor what became of its traps
		altars.Clear();        // nor what lay on its altars
		altarsFullSaid = false;
		trapsFullSaid = false;
		triggers.Clear();      // nor the areas walked into
		triggersFullSaid = false;
		marks.Clear();         // nor what uses switched and moved in it
		marksFullSaid = false;
		puzzles.Clear();       // nor how its puzzles stood
		puzzlesFullSaid = false;
		hostWorld.reset();     // nor which world the host was in
		otherWorld = false;
		if (!followers.All().empty()) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{}), true, nullptr);  // the games still in it would keep the old word
		}
		followers = {};        // nor whose its followers were
		if (!horses.Entries().empty()) {
			broadcast(Protocol::Encode(Protocol::HorseOwners{}), true, nullptr);
		}
		horses = {};           // ... and its horses
		rests.NewWorld(timeNow());  // nor who would sleep in it: an ask ends for all, and who is in the new one may ask at once
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart) {
				rests.Joined(peer.playerId, timeNow());
			}
		}
		mapBook = {};          // nor the places found in it
		sessionLevel = 0;      // nor its enemies: their level, and what they were rolled as
		rolls.Clear();
		zoneLevels.Clear();
		rollsFullSaid = false;
	};

	// The session's world, all of it, to one game: a joiner's after its welcome, or one that was apart and is back.
	const auto sendWorld = [&](const PeerKey& a_key, Peer& a_peer) {
		send(a_key, Protocol::Encode(Protocol::PingWord{ .word = Protocol::PingWord::kPassedOn }), true);  // so its game says what its pings mean
		a_peer.housesSaid.clear();
		tellRights(a_key, a_peer);  // before anything of a chest
		send(a_key, Protocol::Encode(Protocol::DropBook{ dropBook }), true);  // its game's record of drops is of this book
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart && key != a_key) {
				if (peer.looks) {
					send(a_key, Protocol::Encode(Protocol::RemoteLooks{ peer.playerId, *peer.looks }), true);
				}
				if (peer.blows) {
					send(a_key, Protocol::Encode(*peer.blows), true);
				}
				if (peer.sneaks) {
					send(a_key, Protocol::Encode(*peer.sneaks), true);
				}
				if (peer.face) {
					send(a_key, Protocol::Encode(Protocol::RemoteFace{ peer.playerId, *peer.face }), true);
				}
				if (peer.status) {
					send(a_key, Protocol::Encode(Protocol::RemoteStatus{ peer.playerId, *peer.status }), true);
				}
				if (peer.hovers) {
					send(a_key, Protocol::Encode(Protocol::Hover{ .player = peer.playerId, .hovers = true }), true);
				}
				if (peer.waypoint.worldspace != 0) {
					send(a_key, Protocol::Encode(peer.waypoint), true);
				}
				for (std::size_t kind = 0; kind < peer.modLooks.size(); ++kind) {
					a_peer.modLooksOut.Put(peer.playerId, static_cast<Protocol::ModLookKind>(kind), peer.modLooks[kind]);
				}
			}
		}
		// The session's enemies, after the players and before anything that could bring one into the joiner's world: the level
		// (always: its game rolls its own until it hears one), the zones' and what each NPC was rolled as.
		send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
		for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
			send(a_key, packet, true);
		}
		for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
			send(a_key, packet, true);
		}
		// The session's doors, after the players: what was opened, closed, locked and picked before they came.
		sendRefs(a_key);
		for (const auto& packet : Protocol::PlanBatches(prints.All())) {
			send(a_key, packet, true);  // ... and what its mods' quests look like: ahead of what was done in them
		}
		if (!coopRules.empty()) {
			for (const auto& packet : Protocol::RuleBatches(coopRules)) {
				send(a_key, packet, true);  // ... and how the host's rules files have them judged
			}
		}
		if (!sides.Marks().empty()) {
			for (const auto& packet : Protocol::SideRowBatches(sides.Marks())) {
				send(a_key, packet, true);  // ... and which of them have two sides: its game says its own before it makes anything of them
			}
		}
		sendQuests(a_key);  // ... and its quests: the stages done, the objectives, the ends
		sendPickups(a_key, a_peer.playerId);  // ... and what the others took from the world (theirs is in their world)
		sendTraps(a_key, a_peer.playerId);    // ... and the traps the others set off or disarmed
		sendTriggers(a_key);                  // ... and the trigger areas the group walked into
		// ... and its clock, while the game that said it still owns it (a report is at most a few seconds old)
		if (sessionClock && sessionClock->playerId != a_peer.playerId && sessionClock->playerId == clockOwner()) {
			send(a_key, Protocol::Encode(*sessionClock, MT::kRemoteClock), true);
		}
		// What made each NPC the games made as they ran (a full list first, in the order heard, so the joiner's own made
		// NPCs are told apart from them), then who runs each NPC (a full list; a game forgets what it knew at each
		// welcome), and their gear. Nothing when there are none: there is nothing to forget.
		sendMade(a_key);
		if (auto all = followers.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ std::move(all) }), true);
		}
		if (auto all = horses.Entries(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ std::move(all) }), true);
		}
		if (auto all = npcs.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = std::move(all) }), true);
		}
		for (const auto& [npc, gear] : npcGear) {
			send(a_key, Protocol::Encode(gear), true);
		}
		for (const auto& [npc, form] : npcRaces) {
			send(a_key, Protocol::Encode(Protocol::NpcRace{ .key = npc, .race = form.race }), true);
		}
		for (const auto& npc : npcHovers) {
			if (npcs.Owner(npc) != 0) {
				send(a_key, Protocol::Encode(Protocol::Hover{ .key = npc, .hovers = true }), true);
			}
		}
		for (const auto& npc : npcsChanged) {
			send(a_key, Protocol::Encode(Protocol::NpcChanged{ .key = npc, .changed = true }), true);
		}
		for (const auto& word : guards.All()) {
			send(a_key, Protocol::Encode(word), true);
		}
		// The health of the NPCs run now and those the session has dead (NpcFates.h): a joiner's copies show them so (one
		// its save has dead is raised), and its game kills the dead ones it has alive. Nothing when there are none.
		if (auto said = fates.Healths(); !said.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcHealths{ .npcs = std::move(said) }), true);
		}
		sendDead(a_key, a_peer);
		// What is on the NPCs' minds, with what is left of each (after the owners: who runs an NPC goes on with it).
		for (const auto& packet : Protocol::MindMessages(minds.All(timeNow()))) {
			send(a_key, packet, true);
		}
		for (std::size_t at = 0; at < dragons.All().size(); at += Protocol::MAX_DRAGON_ATTACKS) {
			const auto begin = dragons.All().begin() + static_cast<std::ptrdiff_t>(at);
			const auto count = (std::min)(dragons.All().size() - at, Protocol::MAX_DRAGON_ATTACKS);
			send(a_key, Protocol::Encode(Protocol::DragonAttacks{ .attacks = { begin, begin + static_cast<std::ptrdiff_t>(count) } }), true);
		}
		// And the wait for the next: a host's game says it for each who joins, a dedicated server has none.
		if (const auto left = dragonWait.Left(); left && hostId == 0) {
			send(a_key, Protocol::Encode(*left), true);
		}
		// Who rides what (after the owners: an NPC rider's ride is read against its runner).
		if (auto all = rides.All(); !all.empty()) {
			sendRides(&a_key, nullptr, std::move(all), true);
		}
		// Who is in what furniture (after the owners, as the rides).
		if (auto all = sits.All(); !all.empty()) {
			sendSits(&a_key, nullptr, std::move(all), true);
		}
		// Who is down now (a joiner's game kneels their stand-ins and may help them up).
		for (const auto& [key, other] : peers) {
			if (other.joined && key != a_key && other.downed) {
				send(a_key, Protocol::Encode(*other.downed), true);
			}
		}
		// The map markers the session found, as the session's (finder 0: no notice of who found each).
		for (auto& part : mapBook.All()) {
			send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
		}
		// Where the session's loose objects came to rest (the session's word: sender 0).
		if (auto all = objects.All(); !all.empty()) {
			sendObjectRests(&a_key, nullptr, all, true);
		}
		// How its dead lie (after the deaths: a copy is laid once it is dead).
		if (auto all = deadBodies(); !all.empty()) {
			sendBodies(a_key, std::move(all), true);
		}
		rests.Joined(a_peer.playerId, timeNow());  // an ask that stands is theirs to answer too: said to them with the loop's next word
	};

	const auto saveBans = [&] {
		if (options.banFile.empty()) {
			return true;
		}
		if (bans.Save(options.banFile)) {
			return true;
		}
		log("server: the ban list could not be written; it holds until the server stops");
		return false;
	};
	// Takes a player out of the session with the reason, as a leave: the others hear it.
	const auto remove = [&](const PeerKey& a_key, bool a_banned) {
		const auto it = peers.find(a_key);
		letIn.erase(knownAs(a_key, it->second.identity));  // the host is asked about them again
		send(a_key, Protocol::Encode(Protocol::Removed{ a_banned }), true);
		const auto peer = std::move(it->second);
		peers.erase(it);  // what it still sends is from nobody
		left(a_key, peer, a_banned ? "banned by the host" : "removed by the host");
		transports[a_key.first]->Disconnect(a_key.second);
		players = countPlayers();
	};
	// Puts one on the ban list; none when there is nothing to know them by, or the list is full.
	const auto addBan = [&](std::uint64_t a_account, std::uint64_t a_identity, const std::string& a_name) {
		const auto now = std::chrono::duration_cast<std::chrono::seconds>((options.dateNow ? options.dateNow() : std::chrono::system_clock::now()).time_since_epoch()).count();
		return bans.Add(a_account, a_identity, static_cast<std::uint64_t>(now), a_name);
	};

	// The host's own game asks (kHostCommand). Log lines name players by number and bans by alias.
	const auto hostCommand = [&](const Protocol::HostCommand& a_command) {
		using Result = Protocol::HostResult;
		if (a_command.action == Protocol::HostAction::kUnban) {
			if (!bans.Remove(a_command.ban)) {
				return Result::kRefused;
			}
			log(std::format("server: ban {} lifted by the host ({} left)", BanList::AliasOf(a_command.ban), bans.Size()));
			return saveBans() ? Result::kDone : Result::kNotSaved;
		}
		const auto target = std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.joined && a_entry.second.playerId == a_command.playerId; });
		if (target == peers.end() || a_command.playerId == hostId) {
			return Result::kRefused;
		}
		const auto key = target->first;
		if (a_command.action == Protocol::HostAction::kKick) {
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kDone;
		}
		const auto entry = addBan(transports[key.first]->Identity(key.second), target->second.identity, target->second.name);
		if (!entry) {
			log(std::format("server: player {} can't be banned (nothing to know them by, or the list is full); removed", a_command.playerId));
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kNotBanned;
		}
		log(std::format("server: player {} is banned ({}; {} in the list)", a_command.playerId, entry->Alias(), bans.Size()));
		remove(key, true);
		forgetHouses(a_command.playerId);
		return saveBans() ? Result::kDone : Result::kNotSaved;
	};

	// One who may come in but for the host's word: they wait for it, or are told no at once.
	const auto askHost = [&](const PeerKey& a_key, Peer& a_peer, const Protocol::Hello& a_hello, std::span<const std::uint8_t> a_data) {
		const auto now = timeNow();
		const auto known = knownAs(a_key, a_hello.identity);
		if (const auto it = paused.find(known); it != paused.end() && it->second.until > now) {
			refuse(a_key, Text::GetEnglish(it->second.reason), "the host turned them away, or did not answer, a moment ago");
			return;
		}
		// The same player on a new connection: the old one, which may be dead, waits no more. Their place in the list is the same.
		if (known != Known{}) {
			const auto older = std::ranges::find_if(peers, [&](const auto& a_entry) {
				return a_entry.second.request != 0 && a_entry.first != a_key && knownAs(a_entry.first, a_entry.second.identity) == known;
			});
			if (older != peers.end()) {
				refuse(older->first, Text::GetEnglish("reject.elsewhere"), "asked to join again on a new connection");
			}
		}
		const auto asker = askers.Ask(known, transports[a_key.first]->Identity(a_key.second), a_hello.identity, a_hello.name, now);
		if (!asker) {
			refuse(a_key, Text::GetEnglish("reject.many_waiting"), "too many wait for the host's answer");
			return;
		}
		a_peer.request = asker->number;
		a_peer.hello.assign(a_data.begin(), a_data.end());
		a_peer.identity = a_hello.identity;
		send(a_key, Protocol::EncodeJoinWait(), true);
		requestsChanged = true;
		log(std::format("server: {} waits for the host's answer (request {})", transports[a_key.first]->Describe(a_key.second), a_peer.request));
	};

	// a_approved: the host let them in; everything else is looked at again, as it may have changed while they waited.
	// a_look: a held one whose turn it is (Peer::Held).
	const auto onHello = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false) {
		if (a_peer.joined || a_peer.refused || a_peer.request != 0 || a_peer.held) {
			return;
		}
		const auto hello = Protocol::DecodeHello(a_data);
		if (!hello) {
			refuse(a_key, Text::GetEnglish("reject.unreadable"), "a hello that could not be read");
			return;
		}
		if (hello->magic != Protocol::MAGIC) {
			refuse(a_key, Text::GetEnglish("reject.not_this_mod"), "not this mod's hello");
			return;
		}
		if (hello->version != Protocol::VERSION) {
			refuse(a_key, Text::FormatSent("reject.version", { { "you", hello->version }, { "host", Protocol::VERSION } }),
				std::format("protocol {} (ours is {})", hello->version, Protocol::VERSION));
			return;
		}
		// Before the password: a banned player is not told whether theirs is right.
		const bool firstHost = options.hostFirst && options.hostIdentity == 0 && hello->identity != 0 && transports[a_key.first]->IsLocal(a_key.second);  // tests: from its joining on
		const bool isHost = firstHost || (options.hostIdentity != 0 && hello->identity == options.hostIdentity && transports[a_key.first]->IsLocal(a_key.second) &&
		                                      (options.hostToken.empty() || JoinProof::Equal(options.hostToken, hello->proof)));
		if (const auto ban = isHost ? nullptr : bans.Find(transports[a_key.first]->Identity(a_key.second), hello->identity)) {
			refuse(a_key, Text::GetEnglish("reject.banned"), std::format("banned ({})", ban->Alias()));
			return;
		}
		// The host's identity from any other game, on a server a game runs: a copy of its file. It would take the host's place, and
		// with it end the session. A server of its own can't tell: there it may be the host, on another PC today, and is an
		// ordinary player.
		if (!isHost && !options.hostToken.empty() && options.hostIdentity != 0 && hello->identity == options.hostIdentity) {
			refuse(a_key, Text::GetSent("reject.host_identity"), "it has the host's identity, and is not the host's game");
			return;
		}
		if (const auto it = isHost ? paused.end() : paused.find(knownAs(a_key, hello->identity)); it != paused.end() && it->second.reason == KEPT_FAILING && it->second.until > timeNow()) {
			refuse(a_key, Text::GetEnglish(KEPT_FAILING), "what the session had for them went on failing a moment ago");
			return;
		}
		const auto password = passwordNow();
		if (!password.empty() && !(isHost && !options.hostToken.empty())) {  // the server's own game has proved more
			if (salted) {
				wantKey(password);
			}
			const bool answers = a_peer.nonce && !hello->proof.empty();
			if (salted && !answers && !a_approved) {
				// Said nothing of it yet, or an answer to no nonce of ours: asked (the time for a hello begins again with the first challenge only).
				if (a_peer.challenges >= Server::Options::MAX_CHALLENGES) {
					refuse(a_key, Text::GetEnglish("reject.unreadable"), "it asks for one challenge after another");
					return;
				}
				if (JoinProof::Nonce fresh{}; randomBytes(fresh)) {
					// The answer goes out from the game's frame, which a loading screen holds up: its time begins with the first challenge.
					if (a_peer.challenges++ == 0) {
						a_peer.connectedAt = timeNow();
					}
					a_peer.nonce = fresh;
					send(a_key, Protocol::Encode(Protocol::Challenge{ options.passwordRounds, { joinSalt.begin(), joinSalt.end() }, { fresh.begin(), fresh.end() } }), true);
					return;
				}
				log("server: the system gave no random numbers for the password's challenge");
				refuse(a_key, Text::GetEnglish("reject.no_answer"), "the password can't be asked for");
				return;
			}
			// Looked at from the loop, in turn, once the key is there.
			if (salted && (!a_look || !joinKey.Ready())) {
				a_peer.held = Peer::Held{ ++heldSoFar, { a_data.begin(), a_data.end() }, a_approved };
				return;
			}
			const auto& key = joinKey.Get();
			if (!key) {
				log(salted ? "server: the password's key could not be made; nobody can join until it is, and it is tried again with the next to ask" :
				             "server: the system gave no random numbers for the password's salt as this server started: nobody can join with a password until it is started anew");
				refuse(a_key, Text::GetEnglish("reject.no_answer"), "the password can't be checked");
				joinKey.Failed();
				return;
			}
			// One nonce, one answer.
			if (const auto nonce = std::exchange(a_peer.nonce, std::nullopt); key && nonce && answers) {
				const auto under = [&](const JoinProof::Key& a_under) {
					const auto right = JoinProof::Answer(a_under, *nonce);
					return right && JoinProof::Equal(*right, hello->proof);
				};
				if (under(*key)) {
					a_peer.proved = key;
				} else if (keyBefore && under(*keyBefore)) {
					// The host has just changed it: refused, and no guess.
				} else if (guesses.Wrong(transports[a_key.first]->Source(a_key.second), timeNow())) {
					log(std::format("server: {} wrong passwords from where {} comes from: answers from there are looked at one at a time, with a wait after each wrong one",
						GuessPace::FREE, transports[a_key.first]->Describe(a_key.second)));
				}
			}
			// One the host let in proved the password as they asked: it may be another by now.
			if (!key || !a_peer.proved || !JoinProof::Equal(*a_peer.proved, *key)) {
				refuse(a_key, Text::GetEnglish("reject.password"), "wrong password");
				return;
			}
		}
		// Someone coming back while their old connection still stands (it has not timed out yet) takes its place.
		std::optional<PeerKey> replaced;
		if (hello->identity != 0) {
			for (const auto& [key, peer] : peers) {
				if (peer.joined && peer.identity == hello->identity) {
					replaced = key;
					break;
				}
			}
		}
		// Not the host's own, in the session from this machine: its place goes to no other (a server of its own, see above).
		if (replaced && !isHost && hostId != 0 && peers.at(*replaced).playerId == hostId) {
			refuse(a_key, Text::GetEnglish("reject.elsewhere"), "it has the host's identity, and the host is in");
			return;
		}
		if (!replaced && countPlayers() >= options.maxPlayers) {
			refuse(a_key, Text::FormatEnglish("reject.full", { { "n", options.maxPlayers } }), "the session is full");
			return;
		}
		const bool othersIn = countPlayers() > (replaced ? 1u : 0u);
		const bool otherOrder = othersIn && sessionHash && *sessionHash != hello->contentHash;
		if (otherOrder && (sessionTable.empty() || hello->plugins.empty())) {
			refuse(a_key, Text::GetEnglish("reject.mods"), "another load order, and no list of it to translate by");
			return;
		}
		const auto known = knownAs(a_key, hello->identity);
		if (askToJoin && !isHost && !a_approved && !letIn.contains(known)) {
			askHost(a_key, a_peer, *hello, a_data);
			return;
		}
		if (!isHost && known != Known{} && letIn.size() < 4096) {
			letIn.insert(known);
		}

		entering = true;
		if (replaced) {
			const auto old = peers.find(*replaced);
			left(*replaced, old->second, "joined again on a new connection");
			// Still there to hear it, it is another game with this player's identity: told why, it does not come back to do
			// the same to this one. A connection that is dead hears nothing.
			send(*replaced, Protocol::Encode(Protocol::Reject{ Text::GetEnglish("reject.elsewhere") }), true);
			transports[replaced->first]->Disconnect(replaced->second);
			peers.erase(old);
		}
		if (!othersIn) {
			sessionHash = hello->contentHash;
			sessionTable.clear();  // the first player's load order numbers the new session
			newWorld();            // ... and everything kept of the old one was numbered by it
			rules = {};            // ... and its host's rules
			duels.Clear();
			groupDown.Clear();
		} else if (otherOrder) {
			// Not their name, and no player number yet: where they come from (masked) says which joiner it was.
			log(std::format("server: {} has another load order ({}); its form IDs are translated by plugin name", transports[a_key.first]->Describe(a_key.second),
				LoadOrderDifference(sessionTable, hello->plugins)));
		}
		// Their plugins the table lacks get places after the rest of their kind (an ID it gave stays what it was). The
		// players already in hear the grown table first, on the reliable channel, ahead of anything numbered by it; the
		// joiner hears it before the welcome. A state on the state channel can still come before it: one that names a
		// place of a plugin new to the table reads as nowhere there, once.
		if (const auto added = FormIds::Extend(sessionTable, hello->plugins); added != 0) {
			log(std::format("server: the session's plugin table has {} plugins ({} new)", FormIds::Table::Of(sessionTable).Size(), added));
			if (othersIn) {
				broadcast(Protocol::Encode(Protocol::PluginTable{ sessionTable }), true, &a_key);
			}
		}
		if (!sessionTable.empty()) {
			send(a_key, Protocol::Encode(Protocol::PluginTable{ sessionTable }), true);
		}

		// a_peer is still valid: std::map keeps its other entries where they are.
		if (const auto known = hello->identity != 0 ? knownIds.find(hello->identity) : knownIds.end(); known != knownIds.end()) {
			a_peer.playerId = known->second;
		} else {
			a_peer.playerId = nextPlayerId++;
			if (hello->identity != 0 && knownIds.size() < 4096) {
				knownIds.emplace(hello->identity, a_peer.playerId);
			}
		}
		a_peer.joined = true;
		a_peer.identity = hello->identity;
		a_peer.name = Name::Shown(hello->name, a_peer.playerId);
		a_peer.anyState = false;
		a_peer.plugins = hello->plugins;
		a_peer.joinedAt = timeNow();
		a_peer.clockOwed = false;
		if (firstHost) {
			options.hostIdentity = hello->identity;
		}
		if (isHost) {
			hostId = a_peer.playerId;
		}

		send(a_key, Protocol::Encode(Protocol::Welcome{ a_peer.playerId, sessionId, hostId, options.rules }), true);
		for (const auto& [key, peer] : peers) {
			if (peer.joined && key != a_key) {
				send(a_key, Protocol::Encode(Protocol::PlayerJoined{ peer.playerId, peer.name }), true);
				if (!peer.plugins.empty()) {
					send(a_key, Protocol::Encode(Protocol::PlayerMods{ peer.playerId, peer.plugins }), true);
				}
				if (peer.apart) {
					send(a_key, Protocol::Encode(Protocol::Apart{ .playerId = peer.playerId, .on = true }), true);
				}
			}
		}
		send(a_key, Protocol::Encode(rules), true);  // the host's rules
		sendWorld(a_key, a_peer);
		broadcast(Protocol::Encode(Protocol::PlayerJoined{ a_peer.playerId, a_peer.name }), true, &a_key);
		if (!a_peer.plugins.empty()) {
			broadcast(Protocol::Encode(Protocol::PlayerMods{ a_peer.playerId, a_peer.plugins }), true, &a_key);
		}
		if (isHost) {
			tellHost(a_key, Protocol::HostResult::kNone);
		}
		// In the waiting room. Everyone hears the room while it is open or started; else nothing is said of it (a game
		// knows none till told: closed and empty).
		room.Joined(a_peer.playerId, a_peer.name, a_peer.playerId == hostId);
		if (room.Known()) {
			broadcast(Protocol::Encode(room.Room()), true, nullptr);
		}
		players = countPlayers();
		log(std::format("server: player {} joined from {}{} ({} in the session)", a_peer.playerId, transports[a_key.first]->Describe(a_key.second),
			a_peer.playerId == hostId ? ", the host" : "", countPlayers()));
	};

	// A hello under its own guard. Until it is let in (its password proved, the host asked) only its own connection is refused, whatever
	// fails: nobody outside the session can end it. From then on it has changed the books, and the session can't go on.
	const auto hearHello = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false) {
		if (over) {
			return;
		}
		entering = false;
		try {
			SERVER_PROBE("hello");
			onHello(a_key, a_peer, a_data, a_approved, a_look);
		} catch (...) {
			const auto why = Why();
			if (entering) {
				endSession("a player's joining", why);
			} else {
				shutOut(a_key, why);
			}
		}
	};

	const auto waiter = [&](std::uint32_t a_request) {
		return std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.request == a_request; });
	};
	// The host lets in one of the askers. One whose connection dropped comes in without a question once they are back.
	const auto admit = [&](std::uint32_t a_request) {
		const auto known = askers.Find(a_request)->known;
		askers.Forget(a_request);
		requestsChanged = true;
		const auto it = waiter(a_request);
		if (it == peers.end()) {
			if (known != Known{} && letIn.size() < 4096) {
				letIn.insert(known);
			}
			return;
		}
		const auto key = it->first;  // not a reference into the map: a joiner can take the place of another connection
		const auto hello = std::exchange(it->second.hello, {});
		it->second.request = 0;
		it->second.connectedAt = timeNow();
		hearHello(key, it->second, hello, true);
	};
	// The host's own game answers a request (kJoinAnswer); one that is gone by now is none.
	const auto joinAnswer = [&](const PeerKey& a_host, const Protocol::JoinAnswer& a_answer) {
		const auto found = askers.Find(a_answer.number);
		if (!found) {
			return;
		}
		if (a_answer.verdict == Protocol::JoinVerdict::kLetIn) {
			log(std::format("server: the host lets in request {}", a_answer.number));
			admit(a_answer.number);
			return;
		}
		const auto asker = *found;
		askers.Forget(asker.number);
		requestsChanged = true;
		const auto turnAway = [&](std::string_view a_reason, const std::string& a_logged) {
			if (const auto it = waiter(asker.number); it != peers.end()) {
				refuse(it->first, Text::GetEnglish(a_reason), a_logged);
			} else {
				log(std::format("server: request {}, whose connection dropped: {}", asker.number, a_logged));
			}
		};
		if (a_answer.verdict == Protocol::JoinVerdict::kBan) {
			if (const auto entry = addBan(asker.account, asker.identity, asker.name)) {
				turnAway("reject.banned", std::format("banned by the host ({}; {} in the list)", entry->Alias(), bans.Size()));
				tellHost(a_host, saveBans() ? Protocol::HostResult::kDone : Protocol::HostResult::kNotSaved);
				return;
			}
			tellHost(a_host, Protocol::HostResult::kNotBanned);
		}
		pause(asker.known, "reject.refused");
		turnAway("reject.refused", "turned away by the host");
	};
	// Turned off, all who wait come in, the first to ask first.
	const auto joinRule = [&](bool a_ask) {
		if (a_ask == askToJoin || options.hostIdentity == 0) {
			return;
		}
		askToJoin = a_ask;
		log(a_ask ? "server: the host is asked before a player is let in" : "server: players are let in without asking the host");
		if (!a_ask) {
			std::vector<std::uint32_t> waiting;
			for (const auto& asker : askers.All()) {
				waiting.push_back(asker.number);
			}
			for (const auto request : waiting) {
				// One who is not there was not let in by the host: asked about again, should the host want that again.
				if (waiter(request) != peers.end()) {
					admit(request);
				} else {
					askers.Forget(request);
				}
			}
			requestsChanged = true;
		}
	};
	// Who waits, for the host's own game: on a change, but never one list right after another, however fast somebody comes and goes.
	const auto tellRequests = [&](Clock::time_point a_now) {
		const auto host = hostId != 0 && a_now >= nextSaid && (requestsChanged || a_now >= nextRequests) ? peerOf(hostId) : std::nullopt;
		if (!host) {
			return;
		}
		requestsChanged = false;
		nextRequests = a_now + std::chrono::seconds(1);
		for (const auto& [key, peer] : peers) {
			if (const auto asker = peer.request != 0 ? askers.Find(peer.request) : nullptr; asker && asker->account != 0) {
				step("an asker's account", Step::kLeftOut, [&] {
					auto account = transports[key.first]->Account(key.second);
					asker->accountName = Name::Sanitize(account.name);
					asker->steamFriend = account.steamFriend;
				});
			}
		}
		Protocol::JoinRequests now;
		for (const auto& asker : askers.All()) {
			now.requests.push_back({ asker.number, asker.name, asker.accountName, asker.account != 0, asker.steamFriend, asker.gone.has_value() });
		}
		if (now != saidRequests) {
			send(*host, Protocol::Encode(now), true);
			saidRequests = std::move(now);
			nextSaid = a_now + options.requestsEvery;
		}
	};

	const auto onPacket = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data) {
		const auto type = Protocol::PeekType(a_data);
		if (!type) {
			return;
		}
		if (*type == MT::kHello) {
			hearHello(a_key, a_peer, a_data);
			return;
		}
		if (!a_peer.joined) {
			return;  // nothing is heard from a connection before its hello
		}
		if (a_peer.apart && !ApartRules::OfTheSession(*type)) {
			return;  // of its own opening, or said before it: none of it is the session's world
		}
		switch (*type) {
		case MT::kPlayerState: onPlayerState(a_key, a_peer, a_data); break;
		case MT::kPlayerLooks: onPlayerLooks(a_key, a_peer, a_data); break;
		case MT::kRefState: onRefState(a_key, a_peer, a_data); break;
		case MT::kActivate: onActivate(a_key, a_peer, a_data); break;
		case MT::kUseEffects: onUseEffects(a_key, a_peer, a_data); break;
		case MT::kPieceChanges: onPieceChanges(a_key, a_peer, a_data); break;
		case MT::kPuzzles: onPuzzles(a_key, a_peer, a_data); break;
		case MT::kPickups: onPickups(a_key, a_peer, a_data); break;
		case MT::kAskPickups: onAskPickups(a_key, a_peer, a_data); break;
		case MT::kTraps: onTraps(a_key, a_peer, a_data); break;
		case MT::kAltars: onAltars(a_key, a_peer, a_data); break;
		case MT::kAskAltars: onAskAltars(a_key, a_peer, a_data); break;
		case MT::kAskTriggers: onAskTriggers(a_key, a_peer, a_data); break;
		case MT::kHostWorld:
		case MT::kHostForgot:
		case MT::kHostRefs:
		case MT::kHostTraps:
		case MT::kHostTriggers:
		case MT::kHostMarks:
			onHostRecord(a_key, a_peer, a_data);
			break;
		case MT::kAskTraps: onAskTraps(a_key, a_peer, a_data); break;
		case MT::kAskRefStates: onAskRefStates(a_key, a_peer, a_data); break;
		case MT::kQuests:
		case MT::kQuestWorld:
			onQuests(a_key, a_peer, a_data);
			break;
		case MT::kQuestPlan: onQuestPlan(a_key, a_peer, a_data); break;
		case MT::kQuestRules: onQuestRules(a_key, a_peer, a_data); break;
		case MT::kSideRows: onSideRows(a_key, a_peer, a_data); break;
		case MT::kOwnSides: onOwnSides(a_key, a_peer, a_data); break;
		case MT::kSideAsk: onSideAsk(a_key, a_peer, a_data); break;
		case MT::kAskQuests: onAskQuests(a_key, a_peer, a_data); break;
		case MT::kQuestReset: onQuestReset(a_key, a_peer, a_data); break;
		case MT::kQuestResetSeen: onQuestResetSeen(a_key, a_peer, a_data); break;
		case MT::kQuestRun: onQuestRun(a_key, a_peer, a_data); break;
		case MT::kFriendRun: onFriendRun(a_key, a_peer, a_data); break;
		case MT::kFriendRunAnswer: onFriendRunAnswer(a_key, a_peer, a_data); break;
		case MT::kQuestReward: onQuestReward(a_key, a_peer, a_data); break;
		case MT::kQuestGifts: onQuestGifts(a_key, a_peer, a_data); break;
		case MT::kClock:
			// Every game says its clock; only the owner's is the session's (kept, and passed on to the others). The
			// others' are read and dropped, said once for each connection: a friend's wait, sleep or console never moves
			// anyone else's time, and their game is brought back to the owner's.
			if (auto said = Protocol::DecodeClockState(a_data)) {
				if (const auto owner = clockOwner(); a_peer.playerId != owner) {
					if (!std::exchange(a_peer.toldNotClockOwner, true)) {
						log(std::format("server: player {} does not keep the session's clock (player {} does): its clock is not passed on", a_peer.playerId, owner));
					}
					break;
				}
				said->playerId = a_peer.playerId;
				sessionClock = *said;
				sessionDays.Heard(said->playerId, said->daysPassed);
				dragonWait.Clock(said->playerId, said->daysPassed);
				a_peer.clockOwed = true;  // until the others have it: now, or the newest once the budget allows
				if (a_peer.clockBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(*said, MT::kRemoteClock), true, &a_key);
					a_peer.clockOwed = false;
				}
			}
			break;
		case MT::kLoot: onLoot(a_key, a_peer, a_data); break;
		case MT::kHouses: onHouses(a_key, a_peer, a_data); break;
		case MT::kHouseChests: onHouseChests(a_key, a_peer, a_data); break;
		case MT::kHouseDefault: onHouseDefault(a_key, a_peer, a_data); break;
		case MT::kAskLoot: onAskLoot(a_key, a_peer, a_data); break;
		case MT::kReportDrop: onReportDrop(a_key, a_peer, a_data); break;
		case MT::kClaimDrop: onClaimDrop(a_key, a_peer, a_data); break;
		case MT::kDropRecord: onDropRecord(a_key, a_peer, a_data); break;
		case MT::kDropsSaved: onDropsSaved(a_key, a_peer, a_data); break;
		case MT::kPlayerFace: onPlayerFace(a_key, a_peer, a_data); break;
		case MT::kModLook: onModLook(a_key, a_peer, a_data); break;
		case MT::kPlayerStatus: onPlayerStatus(a_key, a_peer, a_data); break;
		case MT::kMapMarkers: onMapMarkers(a_key, a_peer, a_data); break;
		case MT::kTrip:
			// A player's trip: to the others with the traveller named, within its budget.
			if (auto trip = Protocol::DecodeTrip(a_data)) {
				if (!a_peer.tripBudget.Take(timeNow())) {
					if (a_peer.tripsDropped++ == 0) {
						log(std::format("server: player {} sent trips past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				trip->traveller = a_peer.playerId;
				broadcast(Protocol::Encode(*trip), true, &a_key);
			}
			break;
		case MT::kRoomWord:
		case MT::kRoomStart:
			// A new game together (common/RoomBook.h): the host opens the room and starts it, everyone says ready. Within one
			// budget; past it the word is dropped.
			if (!a_peer.roomBudget.Take(timeNow())) {
				break;
			}
			if (*type == MT::kRoomWord) {
				if (const auto word = Protocol::DecodeRoomWord(a_data); word && room.Word(a_peer.playerId, *word, a_peer.playerId == hostId)) {
					broadcast(Protocol::Encode(room.Room()), true, nullptr);
				}
			} else if (*type == MT::kRoomStart) {
				if (Protocol::DecodeRoomStart(a_data)) {
					if (const auto run = room.Start(a_peer.playerId == hostId)) {
						log(std::format("server: the host started a new game together (run {}, {} player(s))", *run, room.Size()));
						newWorld();  // everyone's world is a new one: nothing taken, opened or killed before is of it
						updateLevel();  // by who is in it still
						broadcast(Protocol::Encode(room.Room()), true, nullptr);
						broadcast(Protocol::Encode(Protocol::RoomStart{ *run }), true, nullptr);
					}
				}
			}
			break;
		case MT::kName:
			// A player's name is another now: cleaned as the hello's was, kept for who joins later, and told to the others.
			if (const auto msg = a_peer.nameBudget.Take(timeNow()) ? Protocol::DecodePlayerJoined(a_data) : std::nullopt) {
				if (auto shown = Name::Shown(msg->name, a_peer.playerId); shown != a_peer.name) {
					a_peer.name = std::move(shown);
					broadcast(Protocol::EncodeName({ a_peer.playerId, a_peer.name }), true, &a_key);
					room.Named(a_peer.playerId, a_peer.name);
					if (room.Known()) {
						broadcast(Protocol::Encode(room.Room()), true, nullptr);
					}
				}
			}
			break;
		case MT::kApart:
			// A game goes apart for its player's own opening, or is back (common/ApartRules.h). Going, it takes what it held of
			// the world with it, as a player who leaves does; back, it is sent the world as a joiner is. Each word is
			// answered to its game with its turn (the answer to "back" comes before the world), the others hear a change.
			if (const auto word = Protocol::DecodeApart(a_data)) {
				const bool changed = word->on != a_peer.apart;
				const auto said = Protocol::Encode(Protocol::Apart{ a_peer.playerId, word->on, word->turn });
				if (word->on) {
					if (changed) {
						log(std::format("server: player {} plays their own opening: apart from the world until it is over", a_peer.playerId));
						tellDuels(duels.Left(a_peer.playerId));  // while the others still show them, and they still hear it
						a_peer.apart = true;
						a_peer.openingPlace.reset();
						broadcast(said, true, &a_key);
						for (auto& [key, peer] : peers) {
							peer.modLooksOut.Forget(a_peer.playerId);
						}
						leaveWorld(a_key, a_peer);
						// Said afresh as it comes back, as after a welcome.
						a_peer.looks.reset();
						a_peer.face.reset();
						a_peer.status.reset();
						a_peer.downed.reset();
						a_peer.blows.reset();
						a_peer.sneaks.reset();
						a_peer.sneakOwed = false;
						a_peer.hovers = false;
						a_peer.waypoint = {};
						a_peer.pingPassed = false;
						a_peer.modLooks = {};
						a_peer.modLooksIn = {};
						a_peer.modLooksOut.Clear();
						a_peer.rollLevel = 0;
						a_peer.looksOwed = a_peer.faceOwed = a_peer.statusOwed = a_peer.waypointOwed = false;
						a_peer.asksOwed = a_peer.pickupAsksOwed = a_peer.trapAsksOwed = a_peer.triggerAsksOwed = a_peer.questAsksOwed = a_peer.clockOwed = false;
						a_peer.lootAskOwed.reset();
						a_peer.altarAskOwed.reset();
						a_peer.housesOwed.reset();
						a_peer.housesHeard = false;
						a_peer.dropRecordOwed.reset();
						a_peer.dropsSavedOwed.reset();
						a_peer.questResetsOwed = a_peer.worldResetsOwed = 0;
					}
					send(a_key, said, true);
				} else {
					a_peer.apart = false;
					send(a_key, said, true);
					if (changed) {
						log(std::format("server: player {}'s opening is over: in the world with the others", a_peer.playerId));
						broadcast(said, true, &a_key);
						sendWorld(a_key, a_peer);
					}
				}
			}
			break;
		case MT::kBring:
			// Bring my friends: an ask to the others, an answer to its asker alone (never to the sender itself), the sender
			// named, within its budget, as a trip is passed on.
			if (auto msg = Protocol::DecodeBring(a_data)) {
				const bool ask = msg->kind == Protocol::Bring::kAsk;
				const auto to = ask || msg->to == a_peer.playerId ? std::nullopt : peerOf(msg->to);
				if (!ask && !to) {
					break;
				}
				if (!(ask ? a_peer.bringAskBudget : a_peer.bringAnswerBudget).Take(timeNow())) {
					if (a_peer.bringsDropped++ == 0) {
						log(std::format("server: player {} sent brings past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				msg->from = a_peer.playerId;
				if (ask) {
					msg->to = 0;
					log(std::format("server: player {} asks the others to come to them", a_peer.playerId));
					broadcast(Protocol::Encode(*msg), true, &a_key);
				} else {
					send(*to, Protocol::Encode(*msg), true);
				}
			}
			break;
		case MT::kOpening:
			// Between games in their own openings alone, and never kept: who is in the world neither says nor hears it.
			if (auto part = Protocol::DecodeOpeningPart(a_data); part && a_peer.apart) {
				const auto now = timeNow();
				const auto type = Protocol::PeekType(part->said).value_or(MT::kOpening);
				const auto kind = ApartRules::CarriedAt(type, part->said.size());
				if (!kind || !a_peer.openingBudgets[*kind].Take(now)) {
					if (a_peer.openingsDropped++ == 0) {
						log(std::format("server: player {} says more of their opening than the server passes on; the rest is dropped", a_peer.playerId));
					}
					break;
				}
				if (type == MT::kPlayerActions) {
					// A stagger is what a blow did to them: of the fight in their own game, and nobody else's.
					auto acts = Protocol::DecodePlayerActions(part->said);
					std::erase_if(acts->actions, [](const Protocol::PlayerAction& a_act) { return a_act.stagger.has_value(); });
					if (acts->actions.empty()) {
						break;
					}
					part->said = Protocol::Encode(*acts);
				}
				a_peer.openingPlace = part->place;
				part->playerId = a_peer.playerId;
				const auto packet = Protocol::Encode(*part);
				const bool where = type == MT::kPlayerState && a_peer.openingWhere.Take(now);
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.apart && key != a_key && ApartRules::GoesTo(type, part->place, peer.openingPlace, where)) {
						send(key, packet, ApartRules::CARRIED[*kind].reliable);  // as the message it carries goes
					}
				}
			}
			break;
		case MT::kPing: onPing(a_key, a_peer, a_data); break;
		case MT::kPingWord: onPingWord(a_key, a_peer, a_data); break;
		case MT::kWaypoint: onWaypoint(a_key, a_peer, a_data); break;
		case MT::kNpcClaims: onNpcClaims(a_key, a_peer, a_data); break;
		case MT::kNpcStates: onNpcStates(a_key, a_peer, a_data); break;
		case MT::kNpcMades: onNpcMades(a_key, a_peer, a_data); break;
		case MT::kNpcMadeAnswers:
			break;  // the server's own word: never taken from a game
		case MT::kNpcActions: onNpcActions(a_key, a_peer, a_data); break;
		case MT::kNpcGear: onNpcGear(a_key, a_peer, a_data); break;
		case MT::kNpcHits: onNpcHits(a_key, a_peer, a_data); break;
		case MT::kNpcReactions: onNpcReactions(a_key, a_peer, a_data); break;
		case MT::kSneakSelf: onSneakSelf(a_key, a_peer, a_data); break;
		case MT::kSneakSeen: onSneakSeen(a_key, a_peer, a_data); break;
		case MT::kNpcHitAnswers: onNpcHitAnswers(a_key, a_peer, a_data); break;
		case MT::kNpcHealths: onNpcHealths(a_key, a_peer, a_data); break;
		case MT::kNpcDeaths: onNpcDeaths(a_key, a_peer, a_data); break;
		case MT::kMyLevel: onMyLevel(a_key, a_peer, a_data); break;
		case MT::kZoneLevels: onZoneLevels(a_key, a_peer, a_data); break;
		case MT::kRolls: onRolls(a_key, a_peer, a_data); break;
		case MT::kPlayerActions: onPlayerActions(a_key, a_peer, a_data); break;
		case MT::kRides: onRides(a_key, a_peer, a_data); break;
		case MT::kSits: onSits(a_key, a_peer, a_data); break;
		case MT::kObjectHolds: onObjectHolds(a_key, a_peer, a_data); break;
		case MT::kObjectRests: onObjectRests(a_key, a_peer, a_data); break;
		case MT::kAskObjectRests: onAskObjectRests(a_key, a_peer, a_data); break;
		case MT::kBodies: onBodies(a_key, a_peer, a_data); break;
		case MT::kShots: onShots(a_key, a_peer, a_data); break;
		case MT::kNpcEffects: onNpcEffects(a_key, a_peer, a_data); break;
		case MT::kMadeEffects: onMadeEffects(a_key, a_peer, a_data); break;
		case MT::kNpcUp: onNpcUp(a_key, a_peer, a_data); break;
		case MT::kNpcChanged: onNpcChanged(a_key, a_peer, a_data); break;
		case MT::kScene: onScene(a_key, a_peer, a_data); break;
		case MT::kNpcGuard: onNpcGuard(a_key, a_peer, a_data); break;
		case MT::kNpcMinds: onNpcMinds(a_key, a_peer, a_data); break;
		case MT::kDragonAttacks: onDragonAttacks(a_key, a_peer, a_data); break;
		case MT::kDragonWait: onDragonWait(a_key, a_peer, a_data); break;
		case MT::kDragonsUp: onDragonsUp(a_key, a_peer, a_data); break;
		case MT::kLooks: onLooks(a_key, a_peer, a_data); break;
		case MT::kHover: onHover(a_key, a_peer, a_data); break;
		case MT::kNpcRace: onNpcRace(a_key, a_peer, a_data); break;
		case MT::kAllies: onAllies(a_key, a_peer, a_data); break;
		case MT::kFollowers: onFollowers(a_key, a_peer, a_data); break;
		case MT::kHorses: onHorses(a_key, a_peer, a_data); break;
		case MT::kHorseAsk: onHorseAsk(a_key, a_peer, a_data); break;
		case MT::kPlayerHits: onPlayerHits(a_key, a_peer, a_data); break;
		case MT::kSkillShare:
			// To the others, the player named, only while the host shares it.
			if (auto msg = Protocol::DecodeSkillShare(a_data); msg && options.rules.shareCombatXp != 0) {
				if (!a_peer.skillShareBudget.Take(timeNow())) {
					if (!std::exchange(a_peer.toldSkillSharesDropped, true)) {
						log(std::format("server: player {} sends shared XP faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
					}
					break;
				}
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;

		case MT::kHealsRestored: onHealsRestored(a_key, a_peer, a_data); break;
		case MT::kSlowTimes:
			// To the others, the player named (each game judges whether its player is near enough to share it).
			if (auto msg = Protocol::DecodeSlowTime(a_data); msg && a_peer.slowTimeBudget.Take(timeNow())) {
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kPairs: onPairs(a_key, a_peer, a_data); break;
		case MT::kDowned: onDowned(a_key, a_peer, a_data); break;
		case MT::kGroupDown: onGroupDown(a_key, a_peer, a_data); break;
		case MT::kHelpUp: onHelpUp(a_key, a_peer, a_data); break;
		case MT::kKnocks: onKnocks(a_key, a_peer, a_data); break;
		case MT::kCrimeNews:
			// A player's bounty or jail, to the others for a notice, whose it is named by the server. Never kept: it is news,
			// and the bounty itself is in that player's own game alone.
			if (auto msg = Protocol::DecodeCrimeNews(a_data)) {
				if (!a_peer.crimeBudget.Take(timeNow())) {
					break;
				}
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg, MT::kRemoteCrimeNews), true, &a_key);
			}
			break;
		case MT::kWeatherAsk:
			// A friend's weather magic goes to the clock owner alone, whose game sets it (its sky is the session's). The
			// owner's own magic is its own weather, said by its clock: an ask from it is dropped (logged once).
			if (auto ask = Protocol::DecodeWeatherAsk(a_data)) {
				const auto owner = clockOwner();
				if (owner == 0 || a_peer.playerId == owner) {
					if (!std::exchange(a_peer.toldOwnAsk, true)) {
						log(owner == 0 ? std::format("server: player {} asked for a weather with no clock owner in the session: dropped", a_peer.playerId)
						                : std::format("server: player {} asked for a weather while keeping the session's clock itself: dropped", a_peer.playerId));
					}
					break;
				}
				if (!ask->release && !a_peer.weatherAskBudget.Take(timeNow())) {
					break;  // past the budget: a later ask (or the release) says the rest
				}
				ask->playerId = a_peer.playerId;
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.playerId == owner) {
						send(key, Protocol::Encode(*ask, MT::kRemoteWeatherAsk), true);
						break;
					}
				}
			}
			break;
		case MT::kRestAsk:
		case MT::kRestAnswer:
		case MT::kRestSelf:
		case MT::kRestDo:
			onRest(a_key, a_peer, a_data);
			break;
		case MT::kTalk: onTalk(a_key, a_peer, a_data); break;
		case MT::kChat: onChat(a_key, a_peer, a_data); break;
		case MT::kLine: onLine(a_key, a_peer, a_data); break;
		case MT::kRules:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and sent rules; not taken (said once)", a_peer.playerId));
				}
			} else if (const auto said = Protocol::DecodeRules(a_data); said && *said != rules) {
				rules = *said;
				log(std::format("server: the host's rules: friendly fire {}, duels {}, {} s to be helped up, a new start with everybody down {}, difficulty {}", rules.friendlyFire ? "on" : "off", rules.duels ? "allowed" : "off", rules.downSeconds, rules.groupUp ? "on" : "off",
					rules.difficulty == Protocol::Rules::OWN_DIFFICULTY ? std::string{ "each player's own" } : std::to_string(rules.difficulty)));
				broadcast(Protocol::Encode(rules), true, nullptr);
				if (!rules.duels) {
					tellDuels(duels.Off());
				}
			}
			break;
		case MT::kDuel: onDuel(a_key, a_peer, a_data); break;
		case MT::kBlowDamage:
			// To the others, the player named, and kept for whoever joins later.
			if (auto msg = Protocol::DecodeBlowDamage(a_data); msg && a_peer.blowBudget.Take(timeNow())) {
				msg->player = a_peer.playerId;
				a_peer.blows = *msg;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kHostCommand:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and asked for what only the host may; nothing done (said once)", a_peer.playerId));
				}
			} else if (const auto command = Protocol::DecodeHostCommand(a_data)) {
				tellHost(a_key, hostCommand(*command));
			}
			break;
		case MT::kJoinRule:
		case MT::kJoinAnswer:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and spoke for them on who joins; nothing done (said once)", a_peer.playerId));
				}
			} else if (const auto rule = *type == MT::kJoinRule ? Protocol::DecodeJoinRule(a_data) : std::nullopt) {
				joinRule(rule->ask);
			} else if (const auto answer = *type == MT::kJoinAnswer ? Protocol::DecodeJoinAnswer(a_data) : std::nullopt) {
				joinAnswer(a_key, *answer);
			}
			break;
		case MT::kHeartbeat:
			if (const auto beat = Protocol::DecodeHeartbeat(a_data); beat && a_peer.heartbeats.Take(timeNow())) {
				// Unreliable, as the heartbeat itself is sent: a resend would measure the resend, not the connection.
				send(a_key, Protocol::Encode(*beat, MT::kHeartbeatAck), false);
			}
			break;
		default:
			// A message only the server sends, or one this version does not know. Said once for each connection.
			if (!a_peer.toldUnknown) {
				a_peer.toldUnknown = true;
				log(std::format("server: player {} sent message type {}, which the server does not take", a_peer.playerId, static_cast<unsigned>(*type)));
			}
			break;
		}
	};

	// What the books say of a_what, to one game, as one that joins hears it.
	const auto sayAgain = [&](const PeerKey& a_key, const Peer& a_peer, Again a_what) {
		switch (a_what) {
		case Again::kMade:
			sendMade(a_key);
			break;
		case Again::kOwners:
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = npcs.All() }), true);
			break;
		case Again::kDead:
			sendDead(a_key, a_peer);
			break;
		case Again::kLevels:
			send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
			for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
				send(a_key, packet, true);
			}
			for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
				send(a_key, packet, true);
			}
			break;
		case Again::kRefs:
			sendRefs(a_key);
			break;
		case Again::kTriggers:
			sendTriggers(a_key);
			break;
		case Again::kPickups:
			sendPickups(a_key, a_peer.playerId);
			break;
		case Again::kTraps:
			sendTraps(a_key, a_peer.playerId);
			break;
		case Again::kRests:
			sendObjectRests(&a_key, nullptr, objects.All(), true);
			sendBodies(a_key, deadBodies(), true);
			break;
		case Again::kFollowers:
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true);
			break;
		case Again::kHorses:
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true);
			break;
		case Again::kMarks:
			for (auto& part : mapBook.All()) {
				send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
			}
			break;
		case Again::kRoom:
			send(a_key, Protocol::Encode(room.Room()), true);
			break;
		case Again::kDowns:
			for (const auto& [key, other] : peers) {
				if (other.joined && !other.apart && key != a_key) {
					send(a_key, Protocol::Encode(other.downed.value_or(Protocol::Downed{ .player = other.playerId })), true);
				}
			}
			break;
		case Again::kCount:
			break;
		}
	};
	const auto oweAgain = [&](std::initializer_list<Again> a_what) {
		for (auto& [key, peer] : peers) {
			for (const auto what : a_what) {
				peer.againOwed[static_cast<std::size_t>(what)] = peer.joined && !peer.apart;  // one apart hears it all as it comes back
			}
		}
	};
	// After a message left out that may have changed a book with a game not told (ServerVital::After::kToldAgain): what is told
	// anew, to all of them, from the loop.
	const auto tellAgain = [&](MT a_type) {
		switch (a_type) {
		case MT::kNpcMades:
			oweAgain({ Again::kMade, Again::kOwners });
			break;
		case MT::kNpcClaims:
			oweAgain({ Again::kOwners });
			break;
		case MT::kScene:  // its cast's runners; who leads it goes to the games that ask, and a leader unheard for a while leads no more
			oweAgain({ Again::kOwners });
			break;
		case MT::kNpcUp:
			oweAgain({ Again::kOwners, Again::kDead });
			break;
		case MT::kNpcDeaths:
			oweAgain({ Again::kDead });
			break;
		case MT::kMyLevel:
		case MT::kZoneLevels:
		case MT::kRolls:
			oweAgain({ Again::kLevels });
			break;
		case MT::kRefState:
		case MT::kUseEffects:
		case MT::kPieceChanges:
		case MT::kPuzzles:
			oweAgain({ Again::kRefs });
			break;
		case MT::kActivate:
			oweAgain({ Again::kTriggers });
			break;
		case MT::kPickups:
			oweAgain({ Again::kPickups });
			break;
		case MT::kTraps:
			oweAgain({ Again::kTraps });
			break;
		case MT::kObjectRests:
		case MT::kBodies:
			oweAgain({ Again::kRests });
			break;
		case MT::kFollowers:
			oweAgain({ Again::kFollowers });
			break;
		case MT::kHorses:
		case MT::kHorseAsk:
			oweAgain({ Again::kHorses });
			break;
		case MT::kMapMarkers:
			oweAgain({ Again::kMarks });
			break;
		case MT::kRoomWord:
			oweAgain({ Again::kRoom });
			break;
		case MT::kDowned:
			oweAgain({ Again::kDowns });
			step("duels", Step::kLasting, [&] {  // of one who is down, over all the same
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.downed) {
						tellDuels(duels.Down(peer.playerId));
					}
				}
			});
			break;
		default:
			break;
		}
	};

	// What a transport said happened.
	const auto onEvent = [&](const PeerKey& key, TransportEvent& event) {
		switch (event.type) {
		case TransportEvent::Type::kConnect:
			peers[key] = Peer{ .connectedAt = timeNow() };
			break;
		case TransportEvent::Type::kDisconnect:
			if (const auto it = peers.find(key); it != peers.end()) {
				const auto peer = std::move(it->second);
				peers.erase(it);
				if (peer.request != 0) {
					askers.Gone(peer.request, timeNow());
					requestsChanged = true;
				}
				if (peer.joined) {
					left(key, peer, event.goodbye ? "said goodbye" : "disconnected", event.goodbye);
					players = countPlayers();
				}
			}
			break;
		case TransportEvent::Type::kPacket:
			if (const auto it = peers.find(key); it != peers.end()) {
				onPacket(key, it->second, event.data);
			}
			break;
		}
	};
	// The same under its own guard.
	const auto hearEvent = [&](const PeerKey& a_key, TransportEvent& a_event) {
		const auto from = peers.find(a_key);
		const bool in = from != peers.end() && from->second.joined;
		const auto type = a_event.type == TransportEvent::Type::kPacket ? Protocol::PeekType(a_event.data) : std::nullopt;
		try {
			SERVER_PROBE("message", type ? static_cast<int>(*type) : -1);
			onEvent(a_key, a_event);
		} catch (...) {
			const auto why = Why();
			if (!in) {
				shutOut(a_key, why);
			} else if (!type) {
				endSession("a player's leaving", why);  // what they held may still be theirs in the books
			} else if (const auto after = ServerVital::Of(*type); after == ServerVital::After::kEnds) {
				endSession(std::format("message {}", static_cast<unsigned>(*type)), why);
			} else {
				if (skipped.Failed(static_cast<std::uint32_t>(*type)).log) {
					log(std::format("server: message {} failed and is left out: {} (said once for its kind)", static_cast<unsigned>(*type), why));
				}
				if (after == ServerVital::After::kToldAgain) {
					tellAgain(*type);
				}
			}
		}
	};

	auto                        nextBookSizes = timeNow();
	std::vector<TransportEvent> events;
	while (!stopRequested && !over) {
		step("scenes", Step::kLasting, [&] { scenesLost(scenes.Lapsed(timeNow()), nullptr); });
		step("followers", Step::kLasting, [&] {
			if (followers.Lapse(timeNow())) {
				broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, nullptr);
			}
		});
		step("book sizes", Step::kLeftOut, [&] {
			if (options.bookSizes.count() > 0 && timeNow() >= nextBookSizes) {
				nextBookSizes = timeNow() + options.bookSizes;
				log(std::format("server: books players={} connections={} identities={} refs={} npcs={} gear={} fates={} rides={} talks={} loot={} "
								"drops={} offers={} dropsTaken={} quests={} questEntries={} questRuns={} objects={} moves={} bodies={} pickups={} traps={} altars={} triggers={} map={} made={} rolls={} zones={} sits={}",
					countPlayers(), peers.size(), knownIds.size(), refs.Size(), npcs.Size(), npcGear.size(), fates.Size(), rides.Count(), talks.Size(), loot.Size(),
					drops.LyingCount(), drops.OfferCount(), drops.TakenCount(), quests.Quests(), quests.Entries(), questRuns.Quests(), objects.Places(), objects.Moves(),
					bodies.Size(), pickups.Size(), traps.Size(), altars.Size(), triggers.Size(), mapBook.Size(), made.Size(), rolls.Size(), zoneLevels.Size(), sits.Count()));
			}
		});
		for (std::size_t index = 0; index < transports.size(); ++index) {
			events.clear();
			// Only the first transport waits (a few ms, so the thread does not spin); the others are asked in passing.
			std::optional<std::string> broken;
			try {
				transports[index]->Poll(events, index == 0 ? static_cast<int>(options.pollWait.count()) : 0);
			} catch (...) {
				broken = Why();
			}
			for (auto& event : events) {
				if (over) {
					break;
				}
				hearEvent({ index, event.peer }, event);
			}
			if (broken) {  // what it read before that has been heard
				endSession("reading a transport", *broken);
			}
			if (over) {
				break;
			}
		}

		// The answers to the password's challenge, the oldest first. From one place that guessed wrong too often, one at a time.
		step("answers", Step::kLeftOut, [&] {
			if (std::vector<std::pair<std::uint64_t, PeerKey>> turns; std::ranges::any_of(peers, [](const auto& a_entry) { return a_entry.second.held.has_value(); }) && joinKey.Ready()) {
				for (const auto& [key, peer] : peers) {
					if (peer.held) {
						turns.emplace_back(peer.held->number, key);
					}
				}
				std::ranges::sort(turns);
				std::map<std::uint64_t, int> waits;  // by where they come from
				for (const auto& [number, key] : turns) {
					const auto it = peers.find(key);  // a joiner can take the place of another connection
					if (it == peers.end() || !it->second.held) {
						continue;
					}
					try {
						const auto source = transports[key.first]->Source(key.second);
						if (!it->second.held->approved && !guesses.MayLook(source, timeNow())) {
							// A few wait; more would hold every free connection for one who guesses.
							if (++waits[source] > Server::Options::MAX_WAITING_ANSWERS) {
								it->second.held.reset();
								refuse(key, Text::GetEnglish("reject.many_waiting"), "too many answers from there wait for their turn");
							}
						} else {
							const auto held = *std::exchange(it->second.held, std::nullopt);
							hearHello(key, it->second, held.hello, held.approved, true);
						}
					} catch (...) {  // no longer first in the row: the others get their turn
						shutOut(key, Why());
					}
				}
			}
		});

		// A connection that never says hello holds one of the few spare slots: dropped after a while. Its kDisconnect
		// event removes it; until then it is not asked again. And looks and faces held back by the budget go once it has
		// room.
		const auto now = timeNow();
		step("rest", Step::kLasting, [&] {
			rests.Tick(clockOwner(), now);
			sendRests(now);
		});
		step("duels", Step::kLasting, [&] { tellDuels(duels.Tick(timeNow())); });
		step("group down", Step::kLasting, [&] { startGroupAgain(now); });
		step("horses", Step::kLasting, [&] { tendHorses(now); });
		// The rides and sits of NPCs let go of that nobody said anew (RideBook.h).
		step("rides", Step::kLasting, [&] { sendRides(nullptr, nullptr, rides.Overdue(now, options.rideWait), false); });
		step("sits", Step::kLasting, [&] { sendSits(nullptr, nullptr, sits.Overdue(now, options.rideWait), false); });
		step("houses", Step::kEnds, [&] {
			if (std::exchange(houseHeldLeft, false)) {
				tellHouses();
			}
		});
		for (auto& [key, peer] : peers) {
			stepOf(key, "owed looks", [&] { owedLooks(key, peer, now); });
			stepOf(key, "owed doors", [&] { owedDoors(key, peer, now); });
			stepOf(key, "owed pickups", [&] { owedPickups(key, peer, now); });
			stepOf(key, "owed triggers", [&] { owedTriggers(key, peer, now); });
			step("owed altars", Step::kEnds, [&] { owedAltars(key, peer, now); });
			stepOf(key, "owed traps", [&] { owedTraps(key, peer, now); });
			stepOf(key, "owed clock", [&] {
				if (peer.joined && peer.clockOwed && sessionClock && sessionClock->playerId == peer.playerId && peer.clockBudget.Take(now)) {
					broadcast(Protocol::Encode(*sessionClock, MT::kRemoteClock), true, &key);
					peer.clockOwed = false;
				}
			});
			step("owed quests", Step::kEnds, [&] { owedQuests(key, peer, now); });
			step("owed loot", Step::kEnds, [&] { owedLoot(key, peer, now); });
			step("owed houses", Step::kEnds, [&] { owedHouses(key, peer, now); });
			step("owed drops", Step::kEnds, [&] { owedDrops(key, peer, now); });
			stepOf(key, "owed face", [&] { owedFace(key, peer, now); });
			stepOf(key, "telling the books again", [&] {
				for (std::size_t i = 0; i < AGAINS && peer.joined && !peer.apart; ++i) {
					if (peer.againOwed[i] && now >= peer.againNext[i]) {
						peer.againNext[i] = now + std::chrono::seconds(1);  // should it fail
						sayAgain(key, peer, static_cast<Again>(i));
						peer.againOwed[i] = false;
						peer.againNext[i] = now + AGAIN_EVERY;
					}
				}
			});
			stepOf(key, "owed mod looks", [&] { owedModLooks(key, peer, now); });
			stepOf(key, "owed sneaking", [&] { owedSneaking(key, peer, now); });
			stepOf(key, "owed status", [&] { owedStatus(key, peer, now); });
			stepOf(key, "owed waypoint", [&] { owedWaypoint(key, peer, now); });
			stepOf(key, "owed rides", [&] { owedRides(key, peer, now); });
			stepOf(key, "owed sits", [&] { owedSits(key, peer, now); });
			stepOf(key, "owed objects", [&] { owedObjects(key, peer, now); });
			stepOf(key, "owed bodies", [&] { owedBodies(key, peer, now); });
			step("no hello", Step::kLeftOut, [&] {
				if (peer.request == 0 && !peer.held && !peer.joined && peer.connectedAt != Clock::time_point::max() && now - peer.connectedAt > options.helloTimeout) {
					peer.connectedAt = now;  // tried again after as long, should it fail
					log(std::format("server: dropped {}: no hello", transports[key.first]->Describe(key.second)));
					transports[key.first]->Disconnect(key.second);
					peer.connectedAt = Clock::time_point::max();
				}
			});
		}
		step("asks nobody answered", Step::kLeftOut, [&] {
			for (const auto& late : askers.Tick(now, options.answerTimeout, options.rememberAsker)) {
				step("an ask nobody answered", Step::kLeftOut, [&] {
					if (!late.gone) {
						pause(late.known, "reject.no_answer");  // one who lost the connection meanwhile is asked about afresh when back
					}
					if (const auto it = waiter(late.number); it != peers.end()) {
						refuse(it->first, Text::GetEnglish("reject.no_answer"), "the host did not answer in time");
					}
				});
			}
		});
		step("who waits", Step::kLeftOut, [&] { tellRequests(now); });
	}
}
