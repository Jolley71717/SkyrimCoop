// The session's clock and its weather: whose game says them, and what the others may ask of it.

#include "server/World.h"

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <utility>

namespace SessionServer
{
	// Whose clock is the session's: the host's game while it is in, else the player in the session longest (a dedicated
	// server's session, or the host gone or apart), the lower player id on a tie; 0 with nobody in. As the sister project's.
	std::uint32_t World::clockOwner()
	{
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
	}

	void World::onClock(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Every game says its clock; only the owner's is the session's (kept, and passed on to the others). The
		// others' are read and dropped, said once for each connection: a friend's wait, sleep or console never moves
		// anyone else's time, and their game is brought back to the owner's.
		if (auto said = Protocol::DecodeClockState(a_data)) {
			if (const auto owner = clockOwner(); a_peer.playerId != owner) {
				if (!std::exchange(a_peer.toldNotClockOwner, true)) {
					log(std::format("server: player {} does not keep the session's clock (player {} does): its clock is not passed on", a_peer.playerId, owner));
				}
				return;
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
	}

	void World::owedClock(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.clockOwed && sessionClock && sessionClock->playerId == peer.playerId && peer.clockBudget.Take(now)) {
			broadcast(Protocol::Encode(*sessionClock, MT::kRemoteClock), true, &key);
			peer.clockOwed = false;
		}
	}

	void World::onWeatherAsk(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A friend's weather magic goes to the clock owner alone, whose game sets it (its sky is the session's). The
		// owner's own magic is its own weather, said by its clock: an ask from it is dropped (logged once).
		if (auto ask = Protocol::DecodeWeatherAsk(a_data)) {
			const auto owner = clockOwner();
			if (owner == 0 || a_peer.playerId == owner) {
				if (!std::exchange(a_peer.toldOwnAsk, true)) {
					log(owner == 0 ? std::format("server: player {} asked for a weather with no clock owner in the session: dropped", a_peer.playerId)
					                : std::format("server: player {} asked for a weather while keeping the session's clock itself: dropped", a_peer.playerId));
				}
				return;
			}
			if (!ask->release && !a_peer.weatherAskBudget.Take(timeNow())) {
				return;  // past the budget: a later ask (or the release) says the rest
			}
			ask->playerId = a_peer.playerId;
			for (const auto& [key, peer] : peers) {
				if (peer.joined && peer.playerId == owner) {
					send(key, Protocol::Encode(*ask, MT::kRemoteWeatherAsk), true);
					break;
				}
			}
		}
	}
}
