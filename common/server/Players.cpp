// What a player is like and does, passed on to the others and kept for whoever joins later: state, looks, face, looks from mods, status, events
// of the body, sneaking, waypoint and the map; and what they say: chat and pings.

#include "server/World.h"

#include "ChatText.h"
#include "ModLooks.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onPlayerState(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto state = Protocol::DecodePlayerState(a_data)) {
			// Older than the last one passed on (the state channel can reorder): dropped. The difference is
			// taken as signed, so the sequence may wrap.
			if (a_peer.anyState && static_cast<std::int32_t>(state->sequence - a_peer.lastSequence) <= 0) {
				return;
			}
			a_peer.anyState = true;
			a_peer.lastSequence = state->sequence;
			a_peer.place = state->cell != 0 ? state->cell : state->worldspace;
			broadcast(Protocol::Encode(Protocol::RemoteState{ a_peer.playerId, *state }), false, &a_key);
		}
	}

	void World::onPlayerLooks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Kept for whoever joins later, and passed on to those there now. Reliable, and on the reliable channel, so
		// it comes after the join it belongs to.
		if (auto looks = Protocol::DecodePlayerLooks(a_data)) {
			if (a_peer.looks && *a_peer.looks == *looks) {
				return;  // the same again: nothing for the others, and no budget spent
			}
			a_peer.looks = std::move(*looks);
			a_peer.looksOwed = true;  // until the others have it: now, or the newest once the budget allows
			if (a_peer.looksBudget.Take(timeNow())) {
				broadcast(Protocol::Encode(Protocol::RemoteLooks{ a_peer.playerId, *a_peer.looks }), true, &a_key);
				a_peer.looksOwed = false;
			}
		}
	}

	void World::owedLooks(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.looksOwed && peer.looks && peer.looksBudget.Take(now)) {
			broadcast(Protocol::Encode(Protocol::RemoteLooks{ peer.playerId, *peer.looks }), true, &key);
			peer.looksOwed = false;
		}
	}

	void World::onPlayerFace(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// As the looks: kept for whoever joins later, passed on to those there now, the same again ignored.
		if (auto face = Protocol::DecodePlayerFace(a_data)) {
			if (a_peer.face && *a_peer.face == *face) {
				return;
			}
			a_peer.face = std::move(*face);
			a_peer.faceOwed = true;  // until the others have it: now, or the newest once the budget allows
			if (a_peer.faceBudget.Take(timeNow())) {
				broadcast(Protocol::Encode(Protocol::RemoteFace{ a_peer.playerId, *a_peer.face }), true, &a_key);
				a_peer.faceOwed = false;
			}
		}
	}

	void World::owedFace(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.faceOwed && peer.face && peer.faceBudget.Take(now)) {
			broadcast(Protocol::Encode(Protocol::RemoteFace{ peer.playerId, *peer.face }), true, &key);
			peer.faceOwed = false;
		}
	}

	void World::onModLook(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// As the face, but in parts: a run is kept and passed on once it is whole and reads; one that does not is dropped
		// whole, and what was kept before stays.
		if (const auto part = Protocol::DecodeModLookPart(a_data)) {
			const auto kind = static_cast<std::size_t>(part->kind);
			auto&      in = a_peer.modLooksIn[kind];
			if (!a_peer.modLookBudget.Take(timeNow())) {
				in.Reset();
				if (!std::exchange(a_peer.toldModLooksDropped, true)) {
					log(std::format("server: player {} sends looks from mods too fast: dropped", a_peer.playerId));
				}
				return;
			}
			auto whole = in.Add(*part);
			if (ModLooks::PassedOn(part->kind)) {
				// To the one game it is for, and not kept: gone once sent.
				const auto to = std::ranges::find_if(peers, [&](const auto& a_other) { return a_other.second.joined && !a_other.second.apart && a_other.second.playerId == part->player; });
				if (whole && ModLooks::Valid(part->kind, *whole) && to != peers.end() && to->first != a_key && to->second.modLooksOut.Waiting() + whole->size() <= MAX_PASSED_ON) {
					to->second.modLooksOut.Put(a_peer.playerId, part->kind, std::make_shared<const ModLooks::Bytes>(std::move(*whole)));
				}
				return;
			}
			if (!whole || !ModLooks::Valid(part->kind, *whole) || (a_peer.modLooks[kind] && *a_peer.modLooks[kind] == *whole)) {
				return;
			}
			a_peer.modLooks[kind] = std::make_shared<const ModLooks::Bytes>(std::move(*whole));
			for (auto& [key, peer] : peers) {
				if (peer.joined && !peer.apart && key != a_key) {
					peer.modLooksOut.Put(a_peer.playerId, part->kind, a_peer.modLooks[kind]);
				}
			}
		}
	}

	void World::owedModLooks(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		while (peer.joined && !peer.modLooksOut.Empty() && peer.modLookPace.Take(now)) {
			send(key, Protocol::Encode(*peer.modLooksOut.Next()), true);
		}
	}

	void World::onPlayerStatus(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// As the face: kept for whoever joins later, passed on to those there now, the same again ignored.
		if (const auto status = Protocol::DecodePlayerStatus(a_data)) {
			if (a_peer.status && *a_peer.status == *status) {
				return;
			}
			a_peer.status = *status;
			a_peer.statusOwed = true;  // until the others have it: now, or the newest once the budget allows
			if (a_peer.statusBudget.Take(timeNow())) {
				broadcast(Protocol::Encode(Protocol::RemoteStatus{ a_peer.playerId, *a_peer.status }), true, &a_key);
				a_peer.statusOwed = false;
			}
		}
	}

	void World::owedStatus(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.statusOwed && peer.status && peer.statusBudget.Take(now)) {
			broadcast(Protocol::Encode(Protocol::RemoteStatus{ peer.playerId, *peer.status }), true, &key);
			peer.statusOwed = false;
		}
	}

	void World::onPlayerActions(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the sender named, each event within the sender's budget.
		if (auto msg = Protocol::DecodePlayerActions(a_data)) {
			const auto now = timeNow();
			const auto before = msg->actions.size();
			std::erase_if(msg->actions, [&](const Protocol::PlayerAction&) { return !a_peer.actionBudget.Take(now); });
			if (msg->actions.size() < before && !a_peer.toldActionsDropped) {
				a_peer.toldActionsDropped = true;
				log(std::format("server: player {} sends graph events faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			if (!msg->actions.empty()) {
				broadcast(Protocol::Encode(Protocol::RemoteActions{ a_peer.playerId, std::move(msg->actions) }), true, &a_key);
			}
		}
	}

	void World::onSneakSelf(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the player named, and kept for whoever joins later.
		if (auto msg = Protocol::DecodeSneakSelf(a_data)) {
			msg->player = a_peer.playerId;
			a_peer.sneaks = *msg;
			a_peer.sneakOwed = true;  // as the looks
			if (a_peer.sneakBudget.Take(timeNow())) {
				broadcast(Protocol::Encode(*msg), true, &a_key);
				a_peer.sneakOwed = false;
			}
		}
	}

	void World::owedSneaking(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.sneakOwed && peer.sneaks && peer.sneakBudget.Take(now)) {
			broadcast(Protocol::Encode(*peer.sneaks), true, &key);
			peer.sneakOwed = false;
		}
	}

	void World::onSneakSeen(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Only an NPC's runner knows what it has noticed, by the server's own book; to the one who sneaks alone.
		if (auto msg = Protocol::DecodeSneakSeen(a_data); msg && msg->player != a_peer.playerId) {
			const auto to = peerOf(msg->player);
			const auto now = timeNow();
			std::erase_if(msg->npcs, [&](const Protocol::SneakSight& a_npc) {
				return npcs.Owner(a_npc.key) != a_peer.playerId || fates.IsDead(a_npc.key) || !a_peer.sneakSeenBudget.Take(now);
			});
			if (to && !msg->npcs.empty()) {
				msg->player = a_peer.playerId;
				send(*to, Protocol::Encode(*msg), true);
			}
		}
	}

	void World::onWaypoint(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// As the status: kept for whoever joins later, passed on to those there now, the same again ignored.
		if (auto point = Protocol::DecodeWaypoint(a_data)) {
			point->playerId = a_peer.playerId;
			if (a_peer.waypoint == *point || (a_peer.waypoint.worldspace == 0 && point->worldspace == 0)) {
				return;
			}
			a_peer.waypoint = *point;
			a_peer.waypointOwed = true;  // as the looks
			if (a_peer.waypointBudget.Take(timeNow())) {
				broadcast(Protocol::Encode(a_peer.waypoint), true, &a_key);
				a_peer.waypointOwed = false;
			}
		}
	}

	void World::owedWaypoint(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.waypointOwed && peer.waypointBudget.Take(now)) {
			broadcast(Protocol::Encode(peer.waypoint), true, &key);
			peer.waypointOwed = false;
		}
	}

	void World::onMapMarkers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Markers a player discovered (MapBook.h): what is new to the session goes to the others with the finder
		// named, at most twice a marker (seen, then discovered) whoever sends it; the same again passes nothing.
		if (const auto msg = Protocol::DecodeMapMarkers(a_data)) {
			if (auto gained = mapBook.Take(msg->markers); !gained.empty()) {
				broadcast(Protocol::Encode(Protocol::MapMarkers{ a_peer.playerId, std::move(gained) }), true, &a_key);
			}
		}
	}

	void World::onChat(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Never kept (a joiner hears what is said after it joined), and never in the log, not even its length. It goes to
		// its sender too: all games have the lines in one order, and the sender sees that theirs was passed on.
		if (const auto said = Protocol::DecodeChatSay(a_data)) {
			const auto now = timeNow();
			const bool room = a_peer.chatBudget.Take(now);  // a line that breaks the rules costs as much
			if (room && ChatText::Passes(said->text)) {
				broadcast(Protocol::Encode(Protocol::ChatLine{ a_peer.playerId, said->text }), true, nullptr);
				return;
			}
			if (!room && a_peer.chatsTooFast++ == 0) {
				log(std::format("server: player {} sends chat lines faster than the server passes them on; refused (counted after this)", a_peer.playerId));
			}
			if (room && a_peer.chatsNotAllowed++ == 0) {
				log(std::format("server: player {} sent a chat line that breaks the rules for one; refused (counted after this)", a_peer.playerId));
			}
			if (a_peer.chatRefusalBudget.Take(now)) {
				const auto why = room ? Protocol::ChatRefusal::kNotAllowed : Protocol::ChatRefusal::kTooFast;
				send(a_key, Protocol::Encode(Protocol::ChatRefusal{ said->number, why }), true);
			}
		}
	}

	void World::onPing(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Something a player points out: to the others with the player named, within its budget. One in a place the
		// session can't name is nowhere for anyone.
		a_peer.pingPassed = false;  // what is said next is of this one
		if (auto ping = Protocol::DecodePing(a_data); ping && (ping->cell != 0 || ping->worldspace != 0)) {
			if (!a_peer.pingBudget.Take(timeNow())) {
				if (a_peer.pingsDropped++ == 0) {
					log(std::format("server: player {} pings faster than the server passes them on; the rest are dropped", a_peer.playerId));
				}
				return;
			}
			ping->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*ping), true, &a_key);
			a_peer.pingPassed = true;
			a_peer.pingAnswered.clear();
		}
	}

	void World::onPingWord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (auto answer = Protocol::DecodePingWord(a_data); answer && answer->about != 0) {
			// To somebody else's ping, once for each that is up. It goes to its sender too, whose game shows it only then: one that
			// crosses with that ping's end, or with their next one, reads the same on every screen.
			const auto to = answer->about != a_peer.playerId ? peerOf(answer->about) : std::nullopt;
			const auto pinger = to ? peers.find(*to) : peers.end();
			if (pinger == peers.end() || !pinger->second.pingPassed || pinger->second.pingAnswered.contains(a_peer.playerId) || !a_peer.pingWordBudget.Take(timeNow())) {
				return;
			}
			pinger->second.pingAnswered.insert(a_peer.playerId);
			answer->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*answer), true, nullptr);
			return;
		}
		if (auto said = Protocol::DecodePingWord(a_data); said && said->word != Protocol::PingWord::kPassedOn && a_peer.pingPassed && a_peer.pingWordBudget.Take(timeNow())) {
			said->playerId = a_peer.playerId;
			a_peer.pingPassed = said->word != Protocol::PingWord::kGone;
			broadcast(Protocol::Encode(*said), true, &a_key);
		}
	}
}
