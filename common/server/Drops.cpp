// The items players drop: offered to their dropper, lying there for everyone, taken by one, and whose world holds them when a save is loaded or
// written (common/DropStore.h). What is said is said in the order it stands in here: a game goes by it.

#include "server/World.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onReportDrop(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Offered to its dropper alone; it lies there for everyone once their game says the item left its world
		// (kClaimDrop kPlaced). A report not taken is answered with no number: the item stays its dropper's own.
		if (auto drop = Protocol::DecodeDroppedItem(a_data)) {
			const auto refuse = [&](std::string_view a_why) {
				if (a_peer.dropsRefused++ == 0) {
					log(std::format("server: an item player {} dropped is not given ({}); it stays theirs", a_peer.playerId, a_why));
				}
				auto answer = *drop;
				answer.dropId = 0;
				answer.ownerId = a_peer.playerId;
				send(a_key, Protocol::Encode(answer, MT::kDropPlaced), true);
			};
			if (!a_peer.dropBudget.Take(timeNow())) {
				refuse("dropped faster than the server takes them");
				return;
			}
			if (drop->receiverId == a_peer.playerId || !peerOf(drop->receiverId)) {
				drop->receiverId = 0;  // for nobody who is here: for anyone, as every drop is
			}
			const auto added = drops.Add(a_peer.playerId, *drop);
			switch (added.outcome) {
			case DropStore::Outcome::kAdded:
				send(a_key, Protocol::Encode(*added.drop, MT::kDropPlaced), true);
				break;
			case DropStore::Outcome::kRepeat:
				if (added.drop) {
					send(a_key, Protocol::Encode(*added.drop, MT::kDropPlaced), true);  // the offer again, or that it lies there
				}
				break;
			case DropStore::Outcome::kFull:
				refuse("the session holds as many dropped items as it keeps");
				break;
			case DropStore::Outcome::kOwnerFull:
				refuse("they have as many items lying about as one player may");
				break;
			case DropStore::Outcome::kInvalid:
				refuse("an item or a place the session can't name");
				break;
			}
		}
	}

	void World::onClaimDrop(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto claim = Protocol::DecodeClaimDrop(a_data)) {
			using C = Protocol::DropClaim;
			switch (claim->op) {
			case C::kPlaced:
				if (const auto drop = drops.Confirm(a_peer.playerId, claim->dropId)) {
					broadcast(Protocol::Encode(*drop, MT::kDropPlaced), true, nullptr);  // its dropper's game hears it too
				}
				break;
			case C::kKept:
				(void)drops.Keep(a_peer.playerId, claim->dropId);
				break;
			case C::kTake:
				// Each answer echoes the claim's number of its world (ClaimDrop::nonce): the claimer picks up only a
				// grant of a claim it made since its last load (DropRules::AnswersClaim).
				if (auto gone = drops.Take(a_peer.playerId, claim->dropId)) {
					gone->nonce = claim->nonce;
					broadcast(Protocol::Encode(*gone), true, nullptr);
					// Their own, back with them: no loan of theirs any more (their game keeps no second one of it).
					if (auto back = drops.TakenBack(claim->dropId); !back.empty()) {
						send(a_key, Protocol::Encode(Protocol::DropsSaved{ std::move(back) }), true);
					}
				} else {
					// Taken already (or never lying): the claimer alone hears who has it, so it stops asking.
					send(a_key, Protocol::Encode(Protocol::DropGone{ claim->dropId, drops.TakerOf(claim->dropId), claim->nonce }), true);
				}
				break;
			case C::kGiveBack:
				{
					const bool ended = !drops.TakenBack(claim->dropId).empty();
					for (const auto& drop : drops.GiveBack(a_peer.playerId, claim->dropId)) {
						broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
					}
					// It had come back to them and ended their loan of it, which stands again: their game let go of it.
					if (ended) {
						for (const auto& packet : Protocol::DropLists(drops.LentBy(a_peer.playerId), MT::kDropsLent)) {
							send(a_key, packet, true);
						}
					}
				}
				break;
			}
		}
	}

	// A game's record of what its world holds of the drops (a welcome, a load): the book made to agree with it, every
	// game told what changed (its own offers its world still has to it alone), then every item lying there, to it.
	void World::reconcileDrops(const PeerKey& a_key, const Peer& a_peer, const Protocol::DropRecord& a_record)
	{
		const auto result = drops.Reconcile(a_peer.playerId, a_record, dropBook);
		for (const auto& gone : result.withdrawn) {
			broadcast(Protocol::Encode(gone), true, nullptr);
		}
		for (const auto& drop : result.returned) {
			broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
		}
		for (const auto& drop : result.confirmed) {
			broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
		}
		for (const auto& gone : result.unoffered) {
			send(a_key, Protocol::Encode(gone), true);
		}
		if (result.dupRisk != 0) {
			dupRisk += result.dupRisk;
			log(std::format("server: player {}'s world holds {} item(s) another player took too (a save from before they dropped it); both keep it ({} so far)",
				a_peer.playerId, result.dupRisk, dupRisk));
		}
		if (!result.withdrawn.empty() || !result.returned.empty()) {
			log(std::format("server: player {}'s world: {} dropped item(s) are in it, {} lie there again", a_peer.playerId, result.withdrawn.size(),
				result.returned.size()));
		}
		for (const auto& drop : result.yours) {
			send(a_key, Protocol::Encode(drop, MT::kDropYours), true);
		}
		if (!result.yours.empty()) {
			log(std::format("server: {} item(s) player {} took go into their own world: it lacks them, and whose they were has left", result.yours.size(), a_peer.playerId));
		}
		for (const auto& packet : Protocol::DropLists(drops.Lying())) {
			send(a_key, packet, true);
		}
		for (const auto& packet : Protocol::DropLists(result.lent, MT::kDropsLent)) {
			send(a_key, packet, true);
		}
	}

	void World::onDropRecord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What it says is of the book it names; one of another book says only that this world holds nothing of ours.
		if (const auto record = Protocol::DecodeDropRecord(a_data)) {
			if (a_peer.dropRecordBudget.Take(timeNow())) {
				a_peer.dropRecordOwed.reset();
				a_peer.dropsSavedOwed.reset();
				reconcileDrops(a_key, a_peer, *record);
			} else {
				a_peer.dropsSavedOwed.reset();
				a_peer.dropRecordOwed = *record;  // the newest: its world is the one that counts
			}
		}
	}

	void World::dropsSaved(const Peer& a_peer, const Protocol::DropsSaved& a_saved)
	{
		// Told first, then written down: one who could not be told hears it with the taker's next save, which says all of them.
		for (const auto& [owner, ids] : drops.NewlySaved(a_peer.playerId, a_saved.ids)) {
			if (const auto to = peerOf(owner)) {
				send(*to, Protocol::Encode(Protocol::DropsSaved{ ids }), true);
			}
			(void)drops.Saved(a_peer.playerId, ids);
		}
	}

	void World::onDropsSaved(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A save of theirs holds what they took: each one's owner, if still in, need not keep it any longer.
		if (auto saved = Protocol::DecodeDropsSaved(a_data)) {
			if (a_peer.dropRecordOwed) {
				a_peer.dropsSavedOwed = std::move(*saved);  // of the world that record is of; each says all of them
			} else {
				dropsSaved(a_peer, *saved);
			}
		}
	}

	void World::owedDrops(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.dropRecordOwed && peer.dropRecordBudget.Take(now)) {
			const auto record = *std::exchange(peer.dropRecordOwed, std::nullopt);
			reconcileDrops(key, peer, record);
			if (const auto saved = std::exchange(peer.dropsSavedOwed, std::nullopt)) {
				dropsSaved(peer, *saved);
			}
		}
	}
}
