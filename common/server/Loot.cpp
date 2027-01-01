// The moves of loot in the order the session has them (common/LootLog.h), and the houses: who owns which, whom they let at its chests, and who
// therefore hears of a move there (common/HouseBook.h). What is said is said in the order it stands in here: a game goes by it.

#include "server/World.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onLoot(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each move the log takes is numbered and goes to every game, the reporter's too, with who made it; the rest go
		// back to the reporter alone (kLootAnswer), each with why: every move is answered, so a game never waits for
		// an echo that is not coming. A batch past the budget is answered busy, all of it.
		if (const auto batch = Protocol::DecodeLootBatch(a_data)) {
			using E = Protocol::LootEntry;
			std::vector<E> news;
			std::vector<E> answers;
			if (!a_peer.lootBudget.Take(timeNow())) {
				if (a_peer.lootDropped++ == 0) {
					log(std::format("server: player {} reports loot faster than the server passes it on; the rest is answered busy", a_peer.playerId));
				}
				for (auto e : batch->entries) {
					e.answer = E::kBusy;
					answers.push_back(e);
				}
			} else {
				for (auto e : batch->entries) {
					E    out;
					auto answer = e;
					if (e.spawner == 0 && houses.Owns(a_peer.playerId, e.house)) {
						chests.Say(a_peer.playerId, e.holderId, e.house);
					}
					// At a chest of a house whose owner doesn't let them in: not taken, but for the undoing of what they did there
					// themselves, which brings back what they took and takes out again what they put in, and has their own copy right. (Their game closes the chest; this is a move of just then, or a game that doesn't.)
					const auto now = timeNow();
					const bool undoes = e.undo && e.spawner == 0 && (e.kind == E::kPut || e.kind == E::kTake);
					const auto undone = undoes ? loot.UndoneBy(a_peer.playerId, e) : LootLog::Undoes{};
					// A container somebody claims goes by that claim, whatever house its maker's game names: they may not have heard of it yet.
					const Houses::Place place{ e.house, e.spawner == 0 ? e.holderId : 0 };
					const bool closed = !houses.Takes(a_peer.playerId, place, now);
					const bool returns = undoes && undone.all > 0;
					// What a player made and had put there goes back to them as the chest closes (LootEntry::back), out of every copy.
					// Their game's word is taken for it: the put may be another session's, which this log doesn't have.
					const bool back = e.back && e.kind == E::kTake && !e.marks.Plain() && e.spawner == 0;
					if (closed && back) {
						// taken
					} else if (closed && returns) {
						e.count = static_cast<std::uint32_t>((std::min)(std::int64_t{ e.count }, undone.all));
					} else if (closed) {
						if (!std::exchange(a_peer.toldClosed, true)) {
							log(std::format("server: player {} moved something at a chest that is closed to them; not taken (said once)", a_peer.playerId));
						}
						answer.answer = E::kClosed;
						answers.push_back(answer);
						continue;
					}
					auto notFor = !back ? houses.NotFor(a_peer.playerId, place, now, e.undo) : std::vector<std::uint32_t>{};
					for (const auto& [player, house] : e.spawner == 0 ? chests.Others(e.holderId, e.house) : std::vector<std::pair<std::uint32_t, std::uint32_t>>{}) {
						const auto theirs = houses.NotFor(a_peer.playerId, { house, e.holderId }, now, e.undo);
						if (std::ranges::find(theirs, player) != theirs.end() && std::ranges::find(notFor, player) == notFor.end()) {
							notFor.push_back(player);
						}
					}
					for (const auto& [player, heard] : undone.heard) {
						// Their copy never saw what this undoes. Or only some of it: a take of the whole would cost them things of
						// their own there, so they keep that bit, there twice rather than lost.
						if ((heard <= 0 || (e.kind == E::kTake && heard < std::int64_t{ e.count })) && std::ranges::find(notFor, player) == notFor.end()) {
							notFor.push_back(player);
						}
					}
					switch (loot.Report(e, a_peer.playerId, out, std::move(notFor))) {
					case LootLog::Take::kNews:
						news.push_back(out);
						continue;
					case LootLog::Take::kFull:
						if (!std::exchange(lootFullSaid, true)) {
							log(std::format("server: the session keeps {} moves of loot, its most; a new one is not kept or passed on", loot.Size()));
						}
						answer.answer = E::kFull;
						break;
					case LootLog::Take::kRefused:
						answer.answer = E::kRefused;
						break;
					}
					answers.push_back(answer);
				}
			}
			if (!news.empty()) {
				for (const auto& [key, peer] : peers) {
					// An owner who doesn't let them in never hears of it. One whose houses aren't known yet hears of it in the catch-up it asks for after it has said them.
					if (!peer.joined || peer.apart || !peer.housesHeard) {
						continue;
					}
					auto theirs = news;
					std::erase_if(theirs, [&](const E& a_e) { return !loot.Hears(peer.playerId, a_e.number); });
					loot.Told(peer.playerId);
					for (const auto& packet : Protocol::LootBatches(theirs, MT::kRemoteLoot)) {
						send(key, packet, true);
					}
				}
			}
			for (const auto& packet : Protocol::LootBatches(answers, MT::kLootAnswer)) {
				send(a_key, packet, true);
			}
		}
	}

	// The moves from a game's ledger on (its world holds the ones before), as a catch-up named by its ask, then the log's
	// id and next number: the game makes the catch-up's moves its world lacks (a load took them from its world, its own
	// among them), and takes the moves passed on after it as they come.
	void World::sendLoot(const PeerKey& a_to, std::uint32_t a_player, const Protocol::LootAsk& a_ask)
	{
		const auto start = loot.StartFor(a_ask.logId, a_ask.from);
		for (const auto& packet : Protocol::LootBatches(loot.For(a_player, start), MT::kRemoteLoot, a_ask.ask)) {
			send(a_to, packet, true);
		}
		send(a_to, Protocol::Encode(Protocol::LootCaughtUp{ .ask = a_ask.ask, .logId = loot.Id(), .from = start, .next = loot.Next() }), true);
		loot.Told(a_player);
	}

	void World::onAskLoot(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto ask = Protocol::DecodeLootAsk(a_data)) {
			// Not before it has said its player's houses: what others did there meanwhile may be none of theirs (sayHouses).
			if (a_peer.housesHeard && !a_peer.housesOwed && a_peer.lootAskBudget.Take(timeNow())) {
				a_peer.lootAskOwed.reset();
				sendLoot(a_key, a_peer.playerId, *ask);
			} else {
				// Answered from the loop once the budget has room. A newer ask replaces one owed: the game asked again for
				// a world since replaced, and goes by the answer to its newest ask alone (LootAsk::ask).
				a_peer.lootAskOwed = *ask;

			}
		}
	}

	void World::owedLoot(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.lootAskOwed && peer.housesHeard && !peer.housesOwed && peer.lootAskBudget.Take(now)) {
			const auto ask = *std::exchange(peer.lootAskOwed, std::nullopt);
			sendLoot(key, peer.playerId, ask);
		}
	}

	void World::onHouses(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto claim = Protocol::DecodeHouseClaim(a_data)) {
			if (a_peer.houseBudget.Take(timeNow())) {
				a_peer.housesOwed.reset();
				sayHouses(a_peer, *claim);
			} else {
				a_peer.housesOwed = *claim;  // the newest counts, once the budget allows
			}
		}
	}

	void World::sayHouses(Peer& a_peer, const Protocol::HouseClaim& a_claim)
	{
		a_peer.housesHeard = true;
		const auto own = [&] {
			const auto owner = houses.Of(a_peer.playerId);
			return owner ? owner->houses : std::set<std::uint32_t>{};
		};
		const auto claims = [&] {
			const auto owner = houses.Of(a_peer.playerId);
			return owner ? owner->claims : std::map<std::uint32_t, Houses::Book::Claim>{};
		};
		const auto was = own();
		const auto claimed = claims();
		const auto refused = houses.Refused();
		Houses::Book::Owner said{ a_peer.name, { a_claim.houses.begin(), a_claim.houses.end() }, a_claim.rule, { a_claim.chosen.begin(), a_claim.chosen.end() }, {} };
		for (const auto& one : a_claim.claims) {
			said.claims[one.chest] = { .house = one.house, .rule = one.rule, .fresh = one.fresh };
		}
		const auto notTaken = std::exchange(a_peer.claimsRefused, {});
		const bool changed = houses.Say(a_peer.playerId, std::move(said), timeNow(), &a_peer.claimsRefused);
		if (refused == 0 && houses.Refused() != 0) {
			log(std::format("server: {} players own houses in this session, its most; player {}'s chests stay open to all (said once)", Houses::Book::MAX_OWNERS, a_peer.playerId));
		}
		const auto now = own();
		for (const auto house : was) {
			if (!now.contains(house)) {
				leaves(a_peer.playerId, house);
				chests.Lost(a_peer.playerId, house);
			}
		}
		for (const auto& [chest, claim] : claimed) {
			if (!claims().contains(chest)) {
				leaves(a_peer.playerId, chest);
				if (houses.Owns(a_peer.playerId, claim.house)) {
					chests.Say(a_peer.playerId, chest, claim.house);  // it goes by its house's rule again, whatever a move of just now names
				}
			}
		}
		// A house theirs from now on: what was taken from its chests while the session didn't know that is not taken from their own
		// copy, if their rule shuts its maker out (Houses::BeforeOwner). (Their game asks for the moves it lacks only after this word.)
		// So with a claim of the save they are on. Not with one made just now: what others did there until then is done in their copy too.
		std::size_t withheld = 0;
		const auto  withhold = [&](std::uint32_t a_what, auto a_at) {
			const auto          left = housesLeft.find({ a_peer.playerId, a_what });
			Houses::BeforeOwner before;
			withheld += loot.Withhold(a_peer.playerId, left != housesLeft.end() ? left->second : 1, [&](const Protocol::LootEntry& a_move) {
				return a_move.spawner == 0 && a_at(a_move) && !houses.LetsIn(a_peer.playerId, a_move.playerId, { a_move.house, a_move.holderId }) && before.Withholds(a_move);
			});
		};
		for (const auto house : now) {
			if (!was.contains(house)) {
				withhold(house, [&](const Protocol::LootEntry& a_move) { return a_move.house != 0 ? a_move.house == house : chests.In(a_move.holderId, house); });
				housesLeft.erase(std::pair{ a_peer.playerId, house });
			}
		}
		for (const auto& [chest, claim] : claims()) {
			if (!claimed.contains(chest)) {
				if (!claim.fresh) {
					withhold(chest, [&](const Protocol::LootEntry& a_move) { return a_move.holderId == chest; });
				}
				housesLeft.erase(std::pair{ a_peer.playerId, chest });
			}
		}
		if (withheld != 0) {
			log(std::format("server: {} move(s) at the chests of player {}'s houses, made by others before their game said the houses are theirs, are kept out of their copies", withheld, a_peer.playerId));
		}
		if (changed) {
			log(std::format("server: player {} owns {} houses, their chests' rule {} with {} chosen", a_peer.playerId, a_claim.houses.size(), static_cast<unsigned>(a_claim.rule), a_claim.chosen.size()));
		}
		if (const auto are = claims(); are != claimed || !a_peer.claimsRefused.empty()) {
			log(std::format("server: player {} claims {} container(s), {} refused", a_peer.playerId, are.size(), a_peer.claimsRefused.size()));
		}
		if (houseHeld.Say(a_peer.playerId, a_claim.held) || changed || a_peer.claimsRefused != notTaken) {
			tellHouses();
		}
	}

	void World::leaves(std::uint32_t a_player, std::uint32_t a_what)
	{
		if (housesLeft.size() < MAX_HOUSES_LEFT || housesLeft.contains({ a_player, a_what })) {
			housesLeft[{ a_player, a_what }] = loot.Next();
		}
	}

	void World::owedHouses(const PeerKey&, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && !peer.apart && peer.housesOwed && peer.houseBudget.Take(now)) {
			sayHouses(peer, *std::exchange(peer.housesOwed, std::nullopt));
		}
	}

	void World::onHouseChests(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto list = Protocol::DecodeHouseChestList(a_data); list && a_peer.houseBudget.Take(timeNow()) && houses.Owns(a_peer.playerId, list->house)) {
			for (const auto chest : list->chests) {
				chests.Say(a_peer.playerId, chest, list->house);
			}
		}
	}

	void World::onHouseDefault(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (hostId == 0 || a_peer.playerId != hostId) {
			if (!a_peer.toldNoCommand) {
				a_peer.toldNoCommand = true;
				log(std::format("server: player {} is not the host, and set a rule of the session; nothing done (said once)", a_peer.playerId));
			}
		} else if (const auto rule = Protocol::DecodeHouseDefault(a_data)) {
			if (houses.SetDefault(rule->rule, timeNow())) {
				log(std::format("server: the chests of an owner who set nothing are now {}", rule->rule == Protocol::HouseRule::kOwner ? "their own" : "everyone's"));
				tellHouses();
			}
		}
	}

	// To each game what its player may of the houses, when it is news to it (kHouseRights).
	void World::tellRights(const PeerKey& a_key, Peer& a_peer)
	{
		Protocol::HouseRights rights{ .session = houses.Default() };
		if (const auto own = houses.Of(a_peer.playerId)) {
			rights.rule = own->rule;
			rights.chosen.assign(own->chosen.begin(), own->chosen.end());
		}
		for (auto& [house, owner] : houses.ClosedTo(a_peer.playerId)) {
			rights.closed.push_back({ house, std::move(owner) });
		}
		rights.held = houseHeld.All();
		rights.claimed = houses.Claimed(a_peer.playerId);
		rights.refused = a_peer.claimsRefused;
		auto packet = Protocol::Encode(rights);
		if (packet != a_peer.housesSaid) {
			send(a_key, packet, true);
			a_peer.housesSaid = std::move(packet);
		}
	}

	void World::tellHouses()
	{
		for (auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart) {
				tellRights(key, peer);
			}
		}
	}

	// One the host sent away: the chests of their houses are nobody's again, and so is what they claimed, until they are back and say so.
	void World::forgetHouses(std::uint32_t a_player)
	{
		const auto owner = houses.Of(a_player);
		if (!owner) {
			return;
		}
		auto were = owner->houses;
		for (const auto& [chest, claim] : owner->claims) {
			were.insert(chest);
		}
		(void)houses.Say(a_player, {}, timeNow());
		chests.Left(a_player);
		for (const auto what : were) {
			leaves(a_player, what);
		}
		tellHouses();
	}
}
