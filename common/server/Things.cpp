// The things of the world the session keeps: doors, what uses moved and switched, puzzles, things taken, traps, trigger areas, altars, loose
// objects, and the host's world's own record of them. They go to the others as they are said, and whole to who joins or loads a save.

#include "server/World.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onRefState(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Passed on to every game, the reporter's too, in the order heard: each applies the last word, so two players
		// at one door at once end on the same state. One that changes nothing goes back to the reporter alone (its
		// game counts its reports answered, src/game/RefRules.h). Every report is answered: one not taken goes back
		// to its reporter alone as kRefRefused, with why and the session's word, so its game neither waits for an echo
		// that is not coming nor takes its own report for the session's word.
		if (const auto report = Protocol::DecodeRefState(a_data)) {
			using Refusal = Protocol::RefRefusal;
			const auto refuse = [&](Refusal::Reason a_reason) { send(a_key, Protocol::Encode(Refusal::Of(*report, a_reason, refs.Find(report->refId))), true); };
			if (!a_peer.refBudget.Take(timeNow())) {
				if (a_peer.refsDropped++ == 0) {
					log(std::format("server: player {} reports doors faster than the server passes them on; the rest are answered busy", a_peer.playerId));
				}
				refuse(Refusal::kBusy);
				return;
			}
			auto       said = *report;
			said.playerId = a_peer.playerId;
			Protocol::RefState out;
			switch (refs.Report(said, out)) {
			case RefBook::Take::kNews:
				broadcast(Protocol::Encode(out, MT::kRemoteRefState), true, nullptr);
				break;
			case RefBook::Take::kSame:
				send(a_key, Protocol::Encode(out, MT::kRemoteRefState), true);
				break;
			case RefBook::Take::kFull:
				if (!std::exchange(refsFullSaid, true)) {
					log(std::format("server: the session keeps {} doors' states, its most; a new one is not kept or passed on", refs.Size()));
				}
				refuse(Refusal::kFull);
				break;
			case RefBook::Take::kRefused:
				refuse(Refusal::kRefused);
				break;
			}
		}
	}

	void World::onActivate(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Not kept: a use is an event. What it changes in the host's world is the host's save's, and a door it
		// opens is a door's state as any other.
		if (const auto use = Protocol::DecodeActivation(a_data); use && use->refId != 0 && !FormIds::IsRuntime(use->refId)) {
			if (use->kind == Protocol::Activation::kUse) {
				a_peer.heldUses.Used(use->refId, a_peer.place, timeNow());  // passed on or not: their word on it follows
			}
			if (!a_peer.actBudget.Take(timeNow())) {
				if (a_peer.actsDropped++ == 0) {
					log(std::format("server: player {} uses mechanisms faster than the server passes them on; the rest are dropped", a_peer.playerId));
				}
				return;
			}
			auto passed = *use;  // its number and the items it lends go with it
			passed.playerId = a_peer.playerId;
			if (passed.kind == Protocol::Activation::kUse) {
				a_peer.puzzleUses.Used(passed.refId, timeNow());
				puzzles.Unsay(passed.refId, a_peer.playerId);  // how its puzzle stands is not known till their word on it comes
			}
			if (passed.kind == Protocol::Activation::kTrigger) {
				if (a_peer.worldResetsOwed != 0) {
					return;  // walked into before their game heard that the host is in another world: it is none of that world's
				}
				// Kept, unlike a use: that the group set this area off, for whoever was not there.
				if (triggers.Add(passed.refId) == TriggerBook::Take::kFull && !std::exchange(triggersFullSaid, true)) {
					log(std::format("server: the session keeps {} trigger areas set off, its most; a new one is passed on but not kept", triggers.Size()));
				}
			}
			broadcast(Protocol::Encode(passed, MT::kRemoteActivate), true, &a_key);
		}
	}

	void World::onUseEffects(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What a use did in its user's game: passed on to the others, and the last word on each piece kept for who joins or
		// loads, but one a quest holds (a door it moved is a door's state, kept as any other).
		if (auto effects = Protocol::DecodeUseEffects(a_data)) {
			if (!a_peer.useEffectBudget.Take(timeNow())) {
				if (a_peer.effectsDropped++ == 0) {
					log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			effects->playerId = a_peer.playerId;
			for (const auto& effect : effects->effects) {
				if (marks.Add(effect) == UseMarkBook::Take::kFull && !std::exchange(marksFullSaid, true)) {
					log(std::format("server: the session keeps {} pieces uses switched or moved, its most; a new one is not kept", marks.Size()));
				}
			}
			broadcast(Protocol::Encode(*effects, MT::kRemoteUseEffects), true, &a_key);
		}
	}

	void World::onPieceChanges(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Kept pieces a game saw change since a use moved them: the last word follows them, for who joins or loads. What
		// is another now goes to the others: a game that has the piece loaded leaves an animation of it to its own script.
		if (const auto changes = Protocol::DecodeUseEffects(a_data)) {
			if (!a_peer.pieceBudget.Take(timeNow())) {
				if (a_peer.effectsDropped++ == 0) {
					log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::UseMark> news;
			for (const auto& change : changes->effects) {
				Protocol::UseMark now;
				if (marks.Follow(change, now); now.Says()) {
					news.push_back(std::move(now));
				}
			}
			for (const auto& packet : Protocol::UseMarkBatches(news, MT::kPieceMarks)) {
				broadcast(packet, true, &a_key);
			}
		}
	}

	void World::onPuzzles(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// How a puzzle's things stand after a player's use: kept, one group with all that were said with any of them, and that
		// group, whole, goes to the others. A puzzle's state follows a use, and the book has a fair share for each player. The host's
		// world's record fills in what the session has no word on, as its doors do.
		if (const auto said = Protocol::DecodePuzzles(a_data)) {
			if (said->record && (a_peer.playerId != hostId || hostId == 0)) {
				if (!std::exchange(a_peer.toldNotRecordHost, true)) {
					log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
				}
				return;
			}
			if (!said->record && !a_peer.puzzleBudget.Take(timeNow())) {
				if (a_peer.effectsDropped++ == 0) {
					log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			if (said->moved) {
				// What stood so has moved on with no use (a trigger, a timer, a quest): its word would undo that for who joins or
				// loads. The host's game says so of its world; another player's of a place, unless the host is in that very interior and
				// so sees for themselves. Nothing of it is taken over but that the word no longer holds.
				Protocol::Puzzles gone{ .playerId = a_peer.playerId, .moved = true };
				const auto        hostSees = [&](std::uint32_t a_cell) {
					return hostId != 0 && a_cell != 0 && std::ranges::any_of(peers, [&](const auto& a_e) { return a_e.second.joined && !a_e.second.apart && a_e.second.playerId == hostId && a_e.second.place == a_cell; });
				};
				for (const auto& part : said->group.parts) {
					const auto kept = puzzles.Kept(part.ref);
					if (a_peer.playerId != hostId && kept && hostSees(kept->cell)) {
						continue;
					}
					if (puzzles.Moved(part)) {
						gone.group.parts.push_back(part);
					}
				}
				if (!gone.group.parts.empty()) {
					broadcast(Protocol::Encode(gone, MT::kPuzzleWords), true, &a_key);
				}
				return;
			}
			if (!said->record && !a_peer.puzzleUses.Follows(said->group, timeNow())) {
				if (!std::exchange(a_peer.toldNoUse, true)) {
					log(std::format("server: player {} says how a puzzle stands with no use of it before; not kept (said once)", a_peer.playerId));
				}
				return;
			}
			Protocol::Puzzles word{ .playerId = said->record ? 0 : a_peer.playerId, .group = said->group };
			const auto        take = said->record ? puzzles.Fill(said->group) : puzzles.Add(said->group, word.group, a_peer.playerId);
			if (take == PuzzleBook::Take::kNews) {
				broadcast(Protocol::Encode(word, MT::kPuzzleWords), true, &a_key);
			} else if (take == PuzzleBook::Take::kFull && !std::exchange(puzzlesFullSaid, true)) {
				log(std::format("server: the session keeps how {} puzzles stand, its most; a new one is not kept", puzzles.Size()));
			} else if (take == PuzzleBook::Take::kTooBig) {
				log("server: a puzzle's things are more than one message holds; how it stands is not kept");
			}
		}
	}

	// Every kept door state to one game, the session's word (player id 0), in the order first reported.
	// ... and every piece uses switched or moved.
	void World::sendRefs(const PeerKey& a_to)
	{
		for (const auto& state : refs.All()) {
			send(a_to, Protocol::Encode(state, MT::kRemoteRefState), true);
		}
		for (const auto& packet : Protocol::UseMarkBatches(marks.All(), MT::kUseMarks)) {
			send(a_to, packet, true);
		}
		for (auto& group : puzzles.All()) {
			send(a_to, Protocol::Encode(Protocol::Puzzles{ .group = std::move(group) }, MT::kPuzzleWords), true);
		}
	}

	void World::onAskRefStates(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1) {
			a_peer.asksOwed = true;  // until it is answered: here, or from the loop once the budget has room
			if (a_peer.askBudget.Take(timeNow())) {
				sendRefs(a_key);
				a_peer.asksOwed = false;
			}
		}
	}

	void World::owedDoors(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.asksOwed && peer.askBudget.Take(now)) {
			sendRefs(key);
			peer.asksOwed = false;
		}
	}

	// The session clock's day now (the owner's GameDaysPassed, a report at most a few seconds old), by which a harvest is
	// dated and aged: none without a clock.
	std::optional<double> World::sessionDay()
	{
		if (!sessionClock) {
			return std::nullopt;
		}
		return static_cast<double>(sessionClock->daysPassed);
	}

	void World::onPickups(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each entry new to the session is kept and goes to the others (never back to its picker: its world has it); the
		// rest are what the session holds already. Never answered: a game paces itself well under the budget, and one past
		// it is dropped (said once, counted).
		if (const auto batch = Protocol::DecodePickupBatch(a_data)) {
			if (!a_peer.pickupBudget.Take(timeNow())) {
				if (a_peer.pickupsDropped++ == 0) {
					log(std::format("server: player {} says what it took from the world faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::Pickup> news;
			const auto                    day = sessionDay();
			for (const auto& entry : batch->entries) {
				Protocol::Pickup out;
				switch (pickups.Report(entry, a_peer.playerId, day, out)) {
				case PickupBook::Take::kNews:
					news.push_back(out);
					break;
				case PickupBook::Take::kFull:
					if (!std::exchange(pickupsFullSaid, true)) {
						log(std::format("server: the session keeps {} things taken from the world, its most; a new one is not kept or passed on", pickups.Size()));
					}
					break;
				case PickupBook::Take::kSame:
				case PickupBook::Take::kRefused:
					break;
				}
			}
			for (const auto& packet : Protocol::PickupBatches(news, MT::kRemotePickups)) {
				broadcast(packet, true, &a_key);
			}
		}
	}

	// Every kept pickup not that player's own to one game (a joiner, or one that loaded a save), each harvest aged by the
	// session's clock, marked a catch-up.
	void World::sendPickups(const PeerKey& a_to, std::uint32_t a_playerId)
	{
		for (const auto& packet : Protocol::PickupBatches(pickups.For(a_playerId, sessionDay()), MT::kRemotePickups, true)) {
			send(a_to, packet, true);
		}
	}

	void World::onAskPickups(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1) {
			a_peer.pickupAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
			if (a_peer.pickupAskBudget.Take(timeNow())) {
				sendPickups(a_key, a_peer.playerId);
				a_peer.pickupAsksOwed = false;
			}
		}
	}

	void World::owedPickups(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.pickupAsksOwed && peer.pickupAskBudget.Take(now)) {
			sendPickups(key, peer.playerId);
			peer.pickupAsksOwed = false;
		}
	}

	void World::onTraps(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each entry new to the session is kept and goes to the others (never back to its reporter: its world spent the
		// trap); the rest are what the session holds already. Never answered: a game paces itself well under the budget,
		// and one past it is dropped (said once, counted).
		if (const auto batch = Protocol::DecodeTrapBatch(a_data)) {
			if (!a_peer.trapBudget.Take(timeNow())) {
				if (a_peer.trapsDropped++ == 0) {
					log(std::format("server: player {} says what became of its traps faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::Trap> news;
			for (const auto& entry : batch->entries) {
				Protocol::Trap out;
				switch (traps.Report(entry, a_peer.playerId, out)) {
				case TrapBook::Take::kNews:
					news.push_back(out);
					break;
				case TrapBook::Take::kFull:
					if (!std::exchange(trapsFullSaid, true)) {
						log(std::format("server: the session keeps {} traps, its most; a new one is not kept or passed on", traps.Size()));
					}
					break;
				case TrapBook::Take::kSame:
				case TrapBook::Take::kRefused:
					break;
				}
			}
			for (const auto& packet : Protocol::TrapBatches(news, MT::kRemoteTraps)) {
				broadcast(packet, true, &a_key);
			}
		}
	}

	// Every kept trap not that player's own to one game (a joiner, or one that loaded a save), marked a catch-up.
	void World::sendTraps(const PeerKey& a_to, std::uint32_t a_playerId)
	{
		for (const auto& packet : Protocol::TrapBatches(traps.For(a_playerId), MT::kRemoteTraps, true)) {
			send(a_to, packet, true);
		}
	}

	void World::onAskTraps(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1) {
			a_peer.trapAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
			if (a_peer.trapAskBudget.Take(timeNow())) {
				sendTraps(a_key, a_peer.playerId);
				a_peer.trapAsksOwed = false;
			}
		}
	}

	void World::owedTraps(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.trapAsksOwed && peer.trapAskBudget.Take(now)) {
			sendTraps(key, peer.playerId);
			peer.trapAsksOwed = false;
		}
	}

	// Every trigger area set off, that player's own too: a save of theirs from before has it to walk into again, which starts it
	// for them alone (the others had it).
	void World::sendTriggers(const PeerKey& a_to)
	{
		for (const auto& packet : Protocol::TriggerBatches(triggers.All())) {
			send(a_to, packet, true);
		}
	}

	void World::onAskTriggers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1) {
			a_peer.triggerAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
			if (a_peer.triggerAskBudget.Take(timeNow())) {
				sendTriggers(a_key);
				a_peer.triggerAsksOwed = false;
			}
		}
	}

	void World::owedTriggers(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.triggerAsksOwed && peer.triggerAskBudget.Take(now)) {
			sendTriggers(key);
			peer.triggerAsksOwed = false;
		}
	}

	void World::onAltars(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What lies on each altar is kept, and goes to everyone, the sayer too: what others said at the same time is in it. One
		// that changed nothing is answered with what lies there. The host's record fills only what has no word yet.
		if (const auto batch = Protocol::DecodeAltarBatch(a_data)) {
			if (batch->record && (a_peer.playerId != hostId || hostId == 0)) {
				if (!std::exchange(a_peer.toldNotRecordHost, true)) {
					log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
				}
				return;
			}
			const bool held = std::ranges::any_of(batch->altars, &Protocol::Altar::each);
			const bool lies = batch->altars.empty() || !std::ranges::all_of(batch->altars, &Protocol::Altar::each);
			if ((held && !a_peer.heldBudget.Take(timeNow())) || (lies && !a_peer.altarBudget.Take(timeNow()))) {
				if (a_peer.altarsDropped++ == 0) {
					log(std::format("server: player {} says what lies on its altars faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::Altar> news;
			std::vector<Protocol::Altar> back;
			const auto                   answer = [&](std::uint32_t a_ref) {
                    if (const auto word = altars.Find(a_ref)) {
                        back.push_back(*word);
                    }
			};
			for (const auto& altar : batch->altars) {
				const bool used = altar.each && ((hostId != 0 && a_peer.playerId == hostId) || a_peer.heldUses.Follows(altar, a_peer.place, timeNow()));
				if (altar.each && !batch->record && !used && !std::exchange(a_peer.toldNoHeldUse, true)) {
					log(std::format("server: player {} says how {:08X} stands with no use of it before; not kept (said once)", a_peer.playerId, altar.ref));
				}
				switch (batch->record ? altars.Fill(altar, a_peer.playerId) : altars.Report(altar, a_peer.playerId, a_peer.place, used)) {
				case AltarBook::Take::kNews:
					news.push_back(*altars.Find(altar.ref));
					break;
				case AltarBook::Take::kElsewhere:
					if (!std::exchange(a_peer.toldElsewhere, true)) {
						log(std::format("server: player {} says they took something off altar {:08X}, which is not where they are; refused", a_peer.playerId, altar.ref));
					}
					answer(altar.ref);
					break;
				case AltarBook::Take::kSame:
					answer(altar.ref);
					break;
				case AltarBook::Take::kFull:
					if (!std::exchange(altarsFullSaid, true)) {
						log(std::format("server: the session keeps {} altars, its most; a new one is not kept or passed on", altars.Size()));
					}
					break;
				case AltarBook::Take::kRefused:
					break;
				}
			}
			for (const auto& packet : Protocol::AltarBatches(news, MT::kRemoteAltars)) {
				broadcast(packet, true, nullptr);
			}
			for (const auto& packet : Protocol::AltarBatches(back, MT::kRemoteAltars)) {
				send(a_key, packet, true);
			}
		}
	}

	// What lies on every altar, once the game's own changes that its world does not hold (a load took them back) are put right, and
	// what is its player's by that. The others hear of an altar that is another now.
	void World::sendAltars(const PeerKey& a_to, std::uint32_t a_player, const Protocol::AltarAsk& a_ask)
	{
		auto                         since = altars.Since(a_player, a_ask.known);
		std::vector<Protocol::Altar> news;
		for (const auto ref : since.changed) {
			news.push_back(*altars.Find(ref));
		}
		for (const auto& packet : Protocol::AltarBatches(news, MT::kRemoteAltars)) {
			broadcast(packet, true, &a_to);
		}
		if (!since.handed.empty()) {
			log(std::format("server: player {} has a world from before they took {} thing(s) off its altars: handed to them", a_player, since.handed.size()));
		}
		const Protocol::AltarBatch answer{ .ask = a_ask.ask, .session = altars.Session(), .stamp = since.stamp, .handed = std::move(since.handed) };
		for (const auto& packet : Protocol::AltarBatches(altars.All(), MT::kRemoteAltars, false, &answer)) {
			send(a_to, packet, true);
		}
	}

	void World::onAskAltars(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto ask = Protocol::DecodeAltarAsk(a_data)) {
			if (a_peer.altarAskBudget.Take(timeNow())) {
				a_peer.altarAskOwed.reset();
				sendAltars(a_key, a_peer.playerId, *ask);
			} else {
				a_peer.altarAskOwed = ask;  // the newest is answered from the loop, as the traps
			}
		}
	}

	void World::owedAltars(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.altarAskOwed && peer.altarAskBudget.Take(now)) {
			const auto ask = *std::exchange(peer.altarAskOwed, std::nullopt);
			sendAltars(key, peer.playerId, ask);
		}
	}

	void World::onHostRecord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		const auto type = Protocol::PeekType(a_data);
		// What the host's world remembers from before this session (docs/DESIGN.md, "The world's record"): it fills in
		// what the session has no word on yet, for the friends here and those who join later. Never said back: it is the
		// host's own world. No budget: only the host's game says it, and the books hold their most.
		if (a_peer.playerId != hostId || hostId == 0) {
			if (!std::exchange(a_peer.toldNotRecordHost, true)) {
				log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
			}
			return;
		}
		if (const auto now = Protocol::DecodeHostWorld(a_data)) {
			// Another character loaded, or a new game: the session's doors, traps and trigger areas were the old world's. An
			// older save of the same one keeps them (a gate stays open, so the area that opened it stays set off), and is brought to them. The host hears it back after every word passed on before it: its
			// game makes none of those (they are of the world before).
			if (hostWorld && *hostWorld != now->world) {
				log(std::format("server: the host is in another world: {} doors' states, {} traps and {} trigger areas of the last one forgotten", refs.Size(), traps.Size(), triggers.Size()));
				refs.Clear();
				refsFullSaid = false;
				traps.Clear();
				trapsFullSaid = false;
				altars.Clear();
				altarsFullSaid = false;
				triggers.Clear();
				triggersFullSaid = false;
				otherWorld = true;
				marks.Clear();
				marksFullSaid = false;
				puzzles.Clear();
				puzzlesFullSaid = false;
				broadcast(Protocol::Encode(*now), true, &a_key);
			}
			hostWorld = now->world;
			send(a_key, Protocol::Encode(*now), true);
		} else if (const auto gone = Protocol::DecodeHostForgot(a_data)) {
			for (const auto ref : gone->refs) {
				refs.Forget(ref);
				traps.Forget(ref);
				triggers.Forget(ref);
				marks.Forget(ref);
				puzzles.Forget(ref);
			}
		} else if (const auto areas = Protocol::DecodeTriggersDone(a_data); areas && *type == MT::kHostTriggers) {
			std::vector<std::uint32_t> fresh;
			for (const auto ref : areas->refs) {
				const auto take = triggers.Add(ref);
				if (take == TriggerBook::Take::kNew) {
					fresh.push_back(ref);
				} else if (take == TriggerBook::Take::kFull && !std::exchange(triggersFullSaid, true)) {
					log(std::format("server: the session keeps {} trigger areas set off, its most; one of the host's world is not kept", triggers.Size()));
				}
			}
			for (const auto& packet : Protocol::TriggerBatches(fresh)) {
				broadcast(packet, true, &a_key);
			}
		} else if (const auto moved = Protocol::DecodeUseMarks(a_data)) {
			std::vector<Protocol::UseMark> news;
			for (const auto& mark : moved->marks) {
				Protocol::UseMark out;
				const auto        take = marks.Fill(mark, out);
				if (take == UseMarkBook::Take::kNews) {
					news.push_back(std::move(out));
				} else if (take == UseMarkBook::Take::kFull && !std::exchange(marksFullSaid, true)) {
					log(std::format("server: the session keeps {} pieces uses switched or moved, its most; a new one is not kept", marks.Size()));
				}
			}
			for (const auto& packet : Protocol::UseMarkBatches(news, MT::kUseMarks)) {
				broadcast(packet, true, &a_key);
			}
		} else if (const auto batch = Protocol::DecodeHostRefs(a_data)) {
			for (const auto& state : batch->states) {
				Protocol::RefState out;
				const auto         take = refs.Fill(state, out);
				if (take == RefBook::Take::kNews) {
					out.playerId = 0;
					broadcast(Protocol::Encode(out, MT::kRemoteRefState), true, &a_key);
				} else if (take == RefBook::Take::kFull && !std::exchange(refsFullSaid, true)) {
					log(std::format("server: the session keeps {} doors' states, its most; a new one is not kept or passed on", refs.Size()));
				}
			}
		} else if (const auto spent = Protocol::DecodeTrapBatch(a_data)) {
			std::vector<Protocol::Trap> news;
			for (const auto& entry : spent->entries) {
				Protocol::Trap out;
				const auto     take = traps.Fill(entry, a_peer.playerId, out);
				if (take == TrapBook::Take::kNews) {
					news.push_back(out);
				} else if (take == TrapBook::Take::kFull && !std::exchange(trapsFullSaid, true)) {
					log(std::format("server: the session keeps {} traps, its most; a new one is not kept or passed on", traps.Size()));
				}
			}
			// Marked a catch-up: spent long ago, made quietly.
			for (const auto& packet : Protocol::TrapBatches(news, MT::kRemoteTraps, true)) {
				broadcast(packet, true, &a_key);
			}
		}
	}

	void World::onObjectHolds(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What a player holds: passed on with the holder named, unless another player holds it (that game alone hears
		// the holder's last hold, reliably, so it lets go); past the budget dropped (the next hold says it).
		if (const auto msg = Protocol::DecodeObjectHolds(a_data)) {
			const auto                       now = timeNow();
			std::vector<Protocol::ObjectHold> pass;
			for (const auto& hold : msg->holds) {
				if (!a_peer.objectHoldBudget.Take(now)) {
					continue;
				}
				const auto answer = objects.Hold(a_peer.playerId, hold, now);
				if (answer.Passes()) {
					pass.push_back(hold);
				} else if (answer.hold) {
					send(a_key, Protocol::Encode(Protocol::ObjectHolds{ .sender = answer.holder, .holds = { *answer.hold } }), true);
				}
			}
			if (!pass.empty()) {
				broadcast(Protocol::Encode(Protocol::ObjectHolds{ .sender = a_peer.playerId, .holds = std::move(pass) }), false, &a_key);
			}
		}
	}

	void World::onObjectRests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Let-gos, rests and pickups of a player's game: judged and passed on within the budget, the rest owed.
		if (const auto msg = Protocol::DecodeObjectRests(a_data); msg && !msg->full) {
			const auto                        now = timeNow();
			std::vector<Protocol::ObjectRest> due;
			for (const auto& rest : msg->rests) {
				if (!objects.Owes(a_peer.playerId) && a_peer.objectRestBudget.Take(now)) {
					due.push_back(rest);
				} else {
					objects.Owe(a_peer.playerId, rest);
				}
			}
			judgeObjectRests(a_key, a_peer, due, now);
		}
	}

	// Loose objects' rests (as many as one message holds: Protocol::ObjectRestsFit, by count and parts);
	// sender 0 is the session's word.
	void World::sendObjectRests(const PeerKey* a_to, const PeerKey* a_except, const std::vector<Protocol::ObjectRest>& a_rests, bool a_full, std::uint32_t a_sender)
	{
		for (std::size_t first = 0;;) {
			const auto end = Protocol::ObjectRestsFit(a_rests, first);
			if (end == first && !(a_full && first == 0)) {
				break;
			}
			Protocol::ObjectRests msg{ .sender = a_sender, .full = a_full && first == 0 };
			msg.rests.assign(a_rests.begin() + static_cast<std::ptrdiff_t>(first), a_rests.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
			if (end == first) {
				break;  // a full list of none: its empty first alone
			}
			first = end;
		}
	}

	// A player's let-gos and rests judged by the book (common/ObjectBook.h): those that stand go to the others (the
	// sender named), and a rest that came second is answered with the one that stands, to its game alone.
	void World::judgeObjectRests(const PeerKey& a_key, const Peer& a_peer, const std::vector<Protocol::ObjectRest>& a_rests, Clock::time_point a_now)
	{
		std::vector<Protocol::ObjectRest> pass;
		std::vector<Protocol::ObjectRest> answers;
		for (const auto& rest : a_rests) {
			const auto answer = objects.Rest(a_peer.playerId, rest, a_now);
			if (answer.Passes()) {
				pass.push_back(rest);
			} else if (answer.rest) {
				answers.push_back(*answer.rest);
			}
		}
		if (!pass.empty()) {
			sendObjectRests(nullptr, &a_key, pass, false, a_peer.playerId);
		}
		if (!answers.empty()) {
			sendObjectRests(&a_key, nullptr, answers, false);
		}
	}

	void World::owedObjects(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && objects.Owes(peer.playerId)) {
			std::vector<Protocol::ObjectRest> due;
			Protocol::ObjectRest              rest;
			while (due.size() < Protocol::MAX_OBJECT_RESTS && objects.Owes(peer.playerId) && peer.objectRestBudget.Take(now) && objects.NextOwed(peer.playerId, rest)) {
				due.push_back(rest);
			}
			if (!due.empty()) {
				try {
					judgeObjectRests(key, peer, due, now);
				} catch (...) {  // owed no more, and one may not have heard it: where all lies is told anew
					oweAgain({ Again::kRests });
					throw;
				}
			}
		}
	}
}
