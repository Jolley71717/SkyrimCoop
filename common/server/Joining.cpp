// Who comes into the session: the hello, the password's challenge, the host's word on who may join, and the welcome.

#include "server/World.h"

#include "FormIds.h"
#include "Name.h"
#include "Text.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

namespace SessionServer
{
	// One not let in, whose own hello, wait or connection failed. Never fails.
	void World::shutOut(const PeerKey& a_key, std::string_view a_why)
	{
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
	}

	// One who may come in but for the host's word: they wait for it, or are told no at once.
	void World::askHost(const PeerKey& a_key, Peer& a_peer, const Protocol::Hello& a_hello, std::span<const std::uint8_t> a_data)
	{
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
	}

	// a_approved: the host let them in; everything else is looked at again, as it may have changed while they waited.
	// a_look: a held one whose turn it is (Peer::Held).
	void World::onHello(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved, bool a_look)
	{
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
	}

	// A hello under its own guard. Until it is let in (its password proved, the host asked) only its own connection is refused, whatever
	// fails: nobody outside the session can end it. From then on it has changed the books, and the session can't go on.
	void World::hearHello(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved, bool a_look)
	{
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
	}

	void World::heldAnswers()
	{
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
	}

	void World::noHello(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.request == 0 && !peer.held && !peer.joined && peer.connectedAt != Clock::time_point::max() && now - peer.connectedAt > options.helloTimeout) {
			peer.connectedAt = now;  // tried again after as long, should it fail
			log(std::format("server: dropped {}: no hello", transports[key.first]->Describe(key.second)));
			transports[key.first]->Disconnect(key.second);
			peer.connectedAt = Clock::time_point::max();
		}
	}

	std::map<PeerKey, Peer>::iterator World::waiter(std::uint32_t a_request)
	{
		return std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.request == a_request; });
	}

	// The host lets in one of the askers. One whose connection dropped comes in without a question once they are back.
	void World::admit(std::uint32_t a_request)
	{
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
	}

	// The host's own game answers a request (kJoinAnswer); one that is gone by now is none.
	void World::joinAnswer(const PeerKey& a_host, const Protocol::JoinAnswer& a_answer)
	{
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
	}

	// Turned off, all who wait come in, the first to ask first.
	void World::joinRule(bool a_ask)
	{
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
	}

	void World::onJoinWord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		const auto type = Protocol::PeekType(a_data);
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
	}

	// Who waits, for the host's own game: on a change, but never one list right after another, however fast somebody comes and goes.
	void World::tellRequests(Clock::time_point a_now, const Guard& step)
	{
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
	}

	void World::lateAsks(Clock::time_point now, const Guard& step)
	{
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
	}
}
