// The players' own horses: whose each is, and who has borrowed one (common/HorseBook.h).

#include "server/World.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <utility>

namespace SessionServer
{
	void World::onHorses(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto msg = Protocol::DecodeHorses(a_data)) {
			a_peer.horsesAnew = a_peer.horsesAnew || msg->anew;
			if (!a_peer.horseBudget.Take(timeNow()) || !horses.Say(a_peer.playerId, msg->ids, std::exchange(a_peer.horsesAnew, false), msg->keeps)) {
				return;
			}
			tellHorses();
		}
	}

	void World::onHorseAsk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// The book first, then the answer: a borrower who hears yes knows it as theirs. Giving back waits for no budget.
		if (const auto msg = Protocol::DecodeHorseAsk(a_data); msg && (msg->GivesBack() || a_peer.horseBudget.Take(timeNow()))) {
			if (msg->GivesBack()) {
				if (horses.Back(a_peer.playerId)) {
					broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, nullptr);
				}
				return;
			}
			if (msg->owner == a_peer.playerId && horses.CallBack({ msg->owner, msg->id }, timeNow() + options.horseCalledWait)) {
				tellHorses();
			}
			const auto all = rides.All();
			const bool ownerOn = std::ranges::any_of(all, [&](const Protocol::Ride& a_ride) {
				return a_ride.player == msg->owner && a_ride.mount == Protocol::NpcKey{ .id = msg->id, .spawner = msg->owner };
			});
			const auto before = horses.Entries();
			const auto word = horses.Ask(a_peer.playerId, { msg->owner, msg->id }, ownerOn, timeNow());
			if (auto now = horses.Entries(); now != before) {
				broadcast(Protocol::Encode(Protocol::HorseOwners{ std::move(now) }), true, nullptr);
			}
			send(a_key, Protocol::Encode(Protocol::HorseAnswer{ msg->owner, msg->id, word }), true);
		}
	}

	// The book of horses to everyone, then those: also when somebody could not be told of the book, as they sit on a horse that is no more.
	void World::tellHorses()
	{
		std::exception_ptr failed;
		try {
			broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, nullptr);
		} catch (...) {
			failed = std::current_exception();
		}
		tellLoansEnded();
		if (failed) {
			std::rethrow_exception(failed);
		}
	}

	// To each whose loan of a horse ended from outside that it did.
	void World::tellLoansEnded()
	{
		// Said once: one who can't be told does not take it from the others.
		std::exception_ptr failed;
		for (const auto& [horse, by] : horses.TakeEnded()) {
			for (const auto& [key, peer] : peers) {
				if (peer.joined && peer.playerId == by) {
					try {
						send(key, Protocol::Encode(Protocol::HorseAnswer{ horse.owner, horse.id, Protocol::HorseWord::kEnded }), true);
					} catch (...) {
						failed = std::current_exception();
					}
				}
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	}

	// Their horses go with them at once, and one they had borrowed goes back.
	void World::partHorses(const PeerKey& a_key, const Peer& a_peer)
	{
		if (horses.Left(a_peer.playerId)) {
			broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, &a_key);
		}
	}

	void World::tendHorses(Clock::time_point now)
	{
		if (horses.AnyLent()) {
			const auto all = rides.All();
			if (horses.Tick(now, options.horseWait, [&](std::uint32_t a_by) {
					return std::ranges::any_of(all, [&](const Protocol::Ride& a_ride) { return a_ride.player == a_by && a_ride.mount.spawner == a_by; });
				})) {
				tellHorses();
			}
		}
	}
}
