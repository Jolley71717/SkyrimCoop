// Between players: duels, one who is down and the help for them, a new start with everybody down, and sleeping and waiting together.

#include "server/World.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SessionServer
{
	void World::onDuel(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto msg = Protocol::DecodeDuelSay(a_data); msg && (msg->word == Protocol::DuelWord::kStop || a_peer.duelBudget.Take(timeNow()))) {
			tellDuels(duels.Say(a_peer.playerId, *msg, timeNow(), [&](std::uint32_t a_player) {
				const auto key = peerOf(a_player);
				return rules.duels && key && !peers.at(*key).apart && !peers.at(*key).downed;
			}));
		}
	}

	// Said once: one who can't be told does not take it from the others.
	void World::tellDuels(const DuelBook::Said& a_said)
	{
		std::exception_ptr failed;
		for (const auto& [to, news] : a_said) {
			if (news.what >= Protocol::DuelWhat::kBegan) {
				log(std::format("server: duel of players {} and {}: {}", news.first, news.second, Protocol::Name(news.what)));
			}
			try {
				if (to == 0) {
					broadcast(Protocol::Encode(news), true, nullptr);
				} else if (const auto key = peerOf(to)) {
					send(*key, Protocol::Encode(news), true);
				}
			} catch (...) {
				failed = std::current_exception();
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	}

	void World::onDowned(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Its own player's down, the sender named, to the others; kept while it is on the ground, for a joiner. An up that
		// ends a kept down always goes (a friend's stand-in must not be left kneeling), and one that ends nothing is
		// dropped (the others have it up), so ups are bounded by downs; a down past the budget is dropped (said again).
		if (auto msg = Protocol::DecodeDowned(a_data)) {
			msg->player = a_peer.playerId;
			const bool up = msg->state == static_cast<std::uint8_t>(0);
			if (msg->state != 1) {
				groupDown.Up(a_peer.playerId);  // whatever becomes of the word below
			}
			if (up && !a_peer.downed) {
				return;
			}
			if (!up && !a_peer.downBudget.Take(timeNow())) {
				if (!a_peer.toldDownsDropped) {
					a_peer.toldDownsDropped = true;
					log(std::format("server: player {} says its down faster than it is passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				return;
			}
			const bool was = a_peer.downed.has_value();
			a_peer.downed = up ? std::nullopt : std::optional{ *msg };
			a_peer.downedAt = timeNow();
			if (was != a_peer.downed.has_value()) {
				log(std::format("server: player {} is {}", a_peer.playerId, up ? "up again" : msg->state == 1 ? "down, waiting for help" : "down, getting up"));
			}
			rests.Down(a_peer.playerId, !up, timeNow());
			broadcast(Protocol::Encode(*msg), true, &a_key);
			if (!up) {
				tellDuels(duels.Down(a_peer.playerId));
			}
		}
	}

	void World::onHelpUp(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A help, to the downed player alone, the helper named. Never one's own; never to a player not waiting for help
		// by the server's book (one getting up, up, or gone); within the helper's budget.
		if (const auto msg = Protocol::DecodeHelpUp(a_data)) {
			const auto to = msg->player != a_peer.playerId ? peerOf(msg->player) : std::nullopt;
			const auto target = to ? peers.find(*to) : peers.end();
			const bool waits = target != peers.end() && target->second.downed && target->second.downed->state == 1;
			if (!waits || !a_peer.helpBudget.Take(timeNow())) {
				log(std::format("server: player {}'s help for player {} dropped ({})", a_peer.playerId, msg->player,
					msg->player == a_peer.playerId ? "itself" : !to ? "no such player" : !waits ? "not waiting for help" : "too many"));
				return;
			}
			log(std::format("server: player {} helps player {} up", a_peer.playerId, msg->player));
			send(*to, Protocol::Encode(Protocol::HelpUp{ a_peer.playerId }), true);
		}
	}

	void World::onGroupDown(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Where a downed player lies and the safe spot their game knows: for the book, which counts it while they wait for
		// help. With no budget: it is one entry written over and passed on to nobody, and one dropped would be the newest,
		// the one that counts (several may come at once after a stall).
		if (const auto msg = Protocol::DecodeGroupDown(a_data); msg && msg->kind == Protocol::GroupDown::kOffer) {
			groupDown.Offer(a_peer.playerId, *msg);
		}
	}

	// Everybody down, and nobody left to help (common/GroupBook.h): each one's own game is told where they start again.
	void World::startGroupAgain(Clock::time_point a_now)
	{
		if (!rules.groupUp || std::ranges::none_of(peers, [](const auto& a_entry) { return a_entry.second.downed.has_value(); })) {
			return;
		}
		std::vector<GroupBook::Seen> seen;
		for (const auto& [key, peer] : peers) {
			if (!peer.joined || peer.apart) {
				continue;  // not of this world: no help from there
			}
			constexpr auto  AWAY = Protocol::kStatusTravelling | Protocol::kStatusInMenu;
			GroupBook::Seen one{ .player = peer.playerId, .inWorld = peer.status.has_value() };
			one.waiting = peer.downed && peer.downed->state == 1;
			one.away = !peer.downed && (!peer.status || (peer.status->flags & AWAY) != 0);
			one.dead = !peer.downed && peer.status && peer.status->health == 0 && (peer.status->flags & Protocol::kStatusTravelling) == 0;
			if (one.waiting) {
				one.left = std::chrono::seconds{ peer.downed->secondsLeft } - std::chrono::duration_cast<std::chrono::seconds>(a_now - peer.downedAt);
			}
			seen.push_back(one);
		}
		// Said once, as the duels' news.
		std::exception_ptr failed;
		for (const auto& start : groupDown.Tick(seen, a_now)) {
			if (const auto key = peerOf(start.player)) {
				log(std::format("server: everybody is down: player {} starts again {}", start.player, start.word.spot ? "at a safe spot" : "where they lie"));
				try {
					send(*key, Protocol::Encode(start.word), true);
				} catch (...) {
					failed = std::current_exception();
				}
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	}

	void World::onRest(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		const auto type = Protocol::PeekType(a_data);
		// Sleep and wait together: into the book, as this connection's player whatever the message holds; what comes of it
		// goes out from the loop (sendRests).
		{
			const auto now = timeNow();
			if (!a_peer.restBudget.Take(now)) {
				if (a_peer.restsDropped++ == 0) {
					log(std::format("server: player {} speaks of rests faster than the server takes it; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			if (*type == MT::kRestAsk) {
				if (const auto msg = Protocol::DecodeRestAsk(a_data)) {
					rests.Ask(a_peer.playerId, msg->hours, now);
				}
			} else if (*type == MT::kRestAnswer) {
				if (const auto msg = Protocol::DecodeRestAnswer(a_data)) {
					rests.Answer(a_peer.playerId, msg->ask, msg->word, now);
				}
			} else if (*type == MT::kRestSelf) {
				if (const auto msg = Protocol::DecodeRestSelf(a_data)) {
					rests.Self(a_peer.playerId, msg->block, now);
				}
			} else if (const auto msg = Protocol::DecodeRestDo(a_data)) {
				switch (msg->what) {
				case Protocol::RestDo::kBegun:
					rests.Begun(a_peer.playerId, msg->ask, now);
					break;
				case Protocol::RestDo::kDone:
					rests.Done(a_peer.playerId, msg->ask, msg->hours, now);
					break;
				default:
					rests.Passed(a_peer.playerId, msg->ask);
					break;
				}
			}
		}
	}

	// What the rest book has to say: to one player, or to everyone (the asker too). An ask's turns are in the log by number.
	void World::sendRests(Clock::time_point a_now)
	{
		using State = Protocol::RestState;
		// Said once, as the duels' news.
		std::exception_ptr failed;
		for (const auto& [to, state] : rests.Take(a_now)) {
			const auto packet = Protocol::Encode(state);
			try {
				if (to != 0) {
					if (const auto key = peerOf(to)) {
						send(*key, packet, true);
					}
				} else {
					broadcast(packet, true, nullptr);
				}
			} catch (...) {
				failed = std::current_exception();
			}
			if (state.phase == State::kPassed) {
				log(std::format("server: rest {}: {:.2f} hours passed, player {}'s of {} agreed; player {} moves the session's clock", state.ask, state.passed, state.asker,
					state.hours, state.by));
			} else if (state.phase == State::kEnded && state.end != State::kTooSoon) {
				log(std::format("server: rest {}: player {}'s ask for {} hours ended with none passed (why {}, by player {})", state.ask, state.asker, state.hours, state.end, state.by));
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	}
}
