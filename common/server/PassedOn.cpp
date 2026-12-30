// What a player's game says that goes on to the others and into no book: trips, brings, openings, news of crimes, shared experience, slow
// time and what its blows do (the last is kept with the player, for whoever joins).

#include "server/World.h"

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onTrip(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A player's trip: to the others with the traveller named, within its budget.
		if (auto trip = Protocol::DecodeTrip(a_data)) {
			if (!a_peer.tripBudget.Take(timeNow())) {
				if (a_peer.tripsDropped++ == 0) {
					log(std::format("server: player {} sent trips past their budget; those are dropped", a_peer.playerId));
				}
				return;
			}
			trip->traveller = a_peer.playerId;
			broadcast(Protocol::Encode(*trip), true, &a_key);
		}
	}

	void World::onBring(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Bring my friends: an ask to the others, an answer to its asker alone (never to the sender itself), the sender
		// named, within its budget, as a trip is passed on.
		if (auto msg = Protocol::DecodeBring(a_data)) {
			const bool ask = msg->kind == Protocol::Bring::kAsk;
			const auto to = ask || msg->to == a_peer.playerId ? std::nullopt : peerOf(msg->to);
			if (!ask && !to) {
				return;
			}
			if (!(ask ? a_peer.bringAskBudget : a_peer.bringAnswerBudget).Take(timeNow())) {
				if (a_peer.bringsDropped++ == 0) {
					log(std::format("server: player {} sent brings past their budget; those are dropped", a_peer.playerId));
				}
				return;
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
	}

	void World::onOpening(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Between games in their own openings alone, and never kept: who is in the world neither says nor hears it.
		if (auto part = Protocol::DecodeOpeningPart(a_data); part && a_peer.apart) {
			const auto now = timeNow();
			const auto type = Protocol::PeekType(part->said).value_or(MT::kOpening);
			const auto kind = ApartRules::CarriedAt(type, part->said.size());
			if (!kind || !a_peer.openingBudgets[*kind].Take(now)) {
				if (a_peer.openingsDropped++ == 0) {
					log(std::format("server: player {} says more of their opening than the server passes on; the rest is dropped", a_peer.playerId));
				}
				return;
			}
			if (type == MT::kPlayerActions) {
				// A stagger is what a blow did to them: of the fight in their own game, and nobody else's.
				auto acts = Protocol::DecodePlayerActions(part->said);
				std::erase_if(acts->actions, [](const Protocol::PlayerAction& a_act) { return a_act.stagger.has_value(); });
				if (acts->actions.empty()) {
					return;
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
	}

	void World::onSkillShare(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the player named, only while the host shares it.
		if (auto msg = Protocol::DecodeSkillShare(a_data); msg && options.rules.shareCombatXp != 0) {
			if (!a_peer.skillShareBudget.Take(timeNow())) {
				if (!std::exchange(a_peer.toldSkillSharesDropped, true)) {
					log(std::format("server: player {} sends shared XP faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
				}
				return;
			}
			msg->player = a_peer.playerId;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onSlowTime(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the player named (each game judges whether its player is near enough to share it).
		if (auto msg = Protocol::DecodeSlowTime(a_data); msg && a_peer.slowTimeBudget.Take(timeNow())) {
			msg->player = a_peer.playerId;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onCrimeNews(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A player's bounty or jail, to the others for a notice, whose it is named by the server. Never kept: it is news,
		// and the bounty itself is in that player's own game alone.
		if (auto msg = Protocol::DecodeCrimeNews(a_data)) {
			if (!a_peer.crimeBudget.Take(timeNow())) {
				return;
			}
			msg->player = a_peer.playerId;
			broadcast(Protocol::Encode(*msg, MT::kRemoteCrimeNews), true, &a_key);
		}
	}

	void World::onBlowDamage(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the player named, and kept for whoever joins later.
		if (auto msg = Protocol::DecodeBlowDamage(a_data); msg && a_peer.blowBudget.Take(timeNow())) {
			msg->player = a_peer.playerId;
			a_peer.blows = *msg;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}
}
