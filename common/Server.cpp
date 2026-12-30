#include "Server.h"

#include "server/World.h"

#include "EnetTransport.h"
#include "Redact.h"
#include "ServerVital.h"
#include "Text.h"

#include <algorithm>
#include <exception>
#include <format>
#include <optional>
#include <utility>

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
	// What fails stays where it fails (docs/DESIGN.md, "What fails in the server"): one message, one timed step of one player, one
	// connection. Without some of them the session can't go on (common/ServerVital.h): it ends in good order.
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
		case MT::kClock: onClock(a_key, a_peer, a_data); break;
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
		case MT::kTrip: onTrip(a_key, a_peer, a_data); break;
		case MT::kRoomWord:
		case MT::kRoomStart:
			onRoom(a_key, a_peer, a_data);
			break;
		case MT::kName: onName(a_key, a_peer, a_data); break;
		case MT::kApart: onApart(a_key, a_peer, a_data); break;
		case MT::kBring: onBring(a_key, a_peer, a_data); break;
		case MT::kOpening: onOpening(a_key, a_peer, a_data); break;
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
		case MT::kSkillShare: onSkillShare(a_key, a_peer, a_data); break;
		case MT::kHealsRestored: onHealsRestored(a_key, a_peer, a_data); break;
		case MT::kSlowTimes: onSlowTime(a_key, a_peer, a_data); break;
		case MT::kPairs: onPairs(a_key, a_peer, a_data); break;
		case MT::kDowned: onDowned(a_key, a_peer, a_data); break;
		case MT::kGroupDown: onGroupDown(a_key, a_peer, a_data); break;
		case MT::kHelpUp: onHelpUp(a_key, a_peer, a_data); break;
		case MT::kKnocks: onKnocks(a_key, a_peer, a_data); break;
		case MT::kCrimeNews: onCrimeNews(a_key, a_peer, a_data); break;
		case MT::kWeatherAsk: onWeatherAsk(a_key, a_peer, a_data); break;
		case MT::kRestAsk:
		case MT::kRestAnswer:
		case MT::kRestSelf:
		case MT::kRestDo:
			onRest(a_key, a_peer, a_data);
			break;
		case MT::kTalk: onTalk(a_key, a_peer, a_data); break;
		case MT::kChat: onChat(a_key, a_peer, a_data); break;
		case MT::kLine: onLine(a_key, a_peer, a_data); break;
		case MT::kRules: onRules(a_key, a_peer, a_data); break;
		case MT::kDuel: onDuel(a_key, a_peer, a_data); break;
		case MT::kBlowDamage: onBlowDamage(a_key, a_peer, a_data); break;
		case MT::kHostCommand: onHostCommand(a_key, a_peer, a_data); break;
		case MT::kJoinRule:
		case MT::kJoinAnswer:
			onJoinWord(a_key, a_peer, a_data);
			break;
		case MT::kHeartbeat: onHeartbeat(a_key, a_peer, a_data); break;
		default:
			// A message only the server sends, or one this version does not know. Said once for each connection.
			if (!a_peer.toldUnknown) {
				a_peer.toldUnknown = true;
				log(std::format("server: player {} sent message type {}, which the server does not take", a_peer.playerId, static_cast<unsigned>(*type)));
			}
			break;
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
		step("answers", Step::kLeftOut, [&] { heldAnswers(); });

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
			stepOf(key, "owed clock", [&] { owedClock(key, peer, now); });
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
			step("no hello", Step::kLeftOut, [&] { noHello(key, peer, now); });
		}
		step("asks nobody answered", Step::kLeftOut, [&] { lateAsks(now, step); });
		step("who waits", Step::kLeftOut, [&] { tellRequests(now, step); });
	}
}
