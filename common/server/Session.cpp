// The session itself: who is in it and by what they are known, its host's commands and rules, the names, the waiting room of a new game
// together, and its end.

#include "server/World.h"

#include "Name.h"
#include "Text.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace SessionServer
{
	std::size_t World::countPlayers()
	{
		return static_cast<std::size_t>(std::ranges::count_if(peers, [](const auto& a_entry) { return a_entry.second.joined; }));
	}

	JoinBook::Known World::knownAs(const PeerKey& a_key, std::uint64_t a_identity)
	{
		const auto account = transports[a_key.first]->Identity(a_key.second);
		return account != 0 ? Known{ account, 0 } : Known{ 0, a_identity };
	}

	// Told no again for a while, for that reason: whom the host turned away or never answered, and whoever was let go of.
	void World::pause(const JoinBook::Known& a_known, std::string_view a_reason)
	{
		const auto now = timeNow();
		std::erase_if(paused, [&](const auto& a_entry) { return a_entry.second.until <= now; });
		if (a_known != Known{} && paused.size() < 4096) {
			paused[a_known] = { now + options.askAgainAfter, a_reason };
		}
	}

	void World::endSession(std::string_view a_what, std::string_view a_why)
	{
		if (!std::exchange(over, true)) {
			Broken(a_what, a_why);
		}
	}

	bool World::saveBans()
	{
		if (options.banFile.empty()) {
			return true;
		}
		if (bans.Save(options.banFile)) {
			return true;
		}
		log("server: the ban list could not be written; it holds until the server stops");
		return false;
	}

	// Takes a player out of the session with the reason, as a leave: the others hear it.
	void World::remove(const PeerKey& a_key, bool a_banned)
	{
		const auto it = peers.find(a_key);
		letIn.erase(knownAs(a_key, it->second.identity));  // the host is asked about them again
		send(a_key, Protocol::Encode(Protocol::Removed{ a_banned }), true);
		const auto peer = std::move(it->second);
		peers.erase(it);  // what it still sends is from nobody
		left(a_key, peer, a_banned ? "banned by the host" : "removed by the host");
		transports[a_key.first]->Disconnect(a_key.second);
		players = countPlayers();
	}

	// Puts one on the ban list; none when there is nothing to know them by, or the list is full.
	const BanList::Entry* World::addBan(std::uint64_t a_account, std::uint64_t a_identity, const std::string& a_name)
	{
		const auto now = std::chrono::duration_cast<std::chrono::seconds>((options.dateNow ? options.dateNow() : std::chrono::system_clock::now()).time_since_epoch()).count();
		return bans.Add(a_account, a_identity, static_cast<std::uint64_t>(now), a_name);
	}

	// The host's own game asks (kHostCommand). Log lines name players by number and bans by alias.
	Protocol::HostResult World::hostCommand(const Protocol::HostCommand& a_command)
	{
		using Result = Protocol::HostResult;
		if (a_command.action == Protocol::HostAction::kUnban) {
			if (!bans.Remove(a_command.ban)) {
				return Result::kRefused;
			}
			log(std::format("server: ban {} lifted by the host ({} left)", BanList::AliasOf(a_command.ban), bans.Size()));
			return saveBans() ? Result::kDone : Result::kNotSaved;
		}
		const auto target = std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.joined && a_entry.second.playerId == a_command.playerId; });
		if (target == peers.end() || a_command.playerId == hostId) {
			return Result::kRefused;
		}
		const auto key = target->first;
		if (a_command.action == Protocol::HostAction::kKick) {
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kDone;
		}
		const auto entry = addBan(transports[key.first]->Identity(key.second), target->second.identity, target->second.name);
		if (!entry) {
			log(std::format("server: player {} can't be banned (nothing to know them by, or the list is full); removed", a_command.playerId));
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kNotBanned;
		}
		log(std::format("server: player {} is banned ({}; {} in the list)", a_command.playerId, entry->Alias(), bans.Size()));
		remove(key, true);
		forgetHouses(a_command.playerId);
		return saveBans() ? Result::kDone : Result::kNotSaved;
	}

	void World::onHostCommand(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (hostId == 0 || a_peer.playerId != hostId) {
			if (!a_peer.toldNoCommand) {
				a_peer.toldNoCommand = true;
				log(std::format("server: player {} is not the host, and asked for what only the host may; nothing done (said once)", a_peer.playerId));
			}
		} else if (const auto command = Protocol::DecodeHostCommand(a_data)) {
			tellHost(a_key, hostCommand(*command));
		}
	}

	void World::onRules(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (hostId == 0 || a_peer.playerId != hostId) {
			if (!a_peer.toldNoCommand) {
				a_peer.toldNoCommand = true;
				log(std::format("server: player {} is not the host, and sent rules; not taken (said once)", a_peer.playerId));
			}
		} else if (const auto said = Protocol::DecodeRules(a_data); said && *said != rules) {
			rules = *said;
			log(std::format("server: the host's rules: friendly fire {}, duels {}, {} s to be helped up, a new start with everybody down {}, menus run on {}, difficulty {}", rules.friendlyFire ? "on" : "off", rules.duels ? "allowed" : "off", rules.downSeconds, rules.groupUp ? "on" : "off", rules.menusRunOn ? "on" : "off",
				rules.difficulty == Protocol::Rules::OWN_DIFFICULTY ? std::string{ "each player's own" } : std::to_string(rules.difficulty)));
			broadcast(Protocol::Encode(rules), true, nullptr);
			if (!rules.duels) {
				tellDuels(duels.Off());
			}
		}
	}

	void World::onRoom(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		const auto type = Protocol::PeekType(a_data);
		// A new game together (common/RoomBook.h): the host opens the room and starts it, everyone says ready. Within one
		// budget; past it the word is dropped.
		if (!a_peer.roomBudget.Take(timeNow())) {
			return;
		}
		if (*type == MT::kRoomWord) {
			if (const auto word = Protocol::DecodeRoomWord(a_data); word && room.Word(a_peer.playerId, *word, a_peer.playerId == hostId)) {
				broadcast(Protocol::Encode(room.Room()), true, nullptr);
			}
		} else if (*type == MT::kRoomStart) {
			if (Protocol::DecodeRoomStart(a_data)) {
				if (const auto run = room.Start(a_peer.playerId == hostId)) {
					log(std::format("server: the host started a new game together (run {}, {} player(s))", *run, room.Size()));
					newWorld();  // everyone's world is a new one: nothing taken, opened or killed before is of it
					updateLevel();  // by who is in it still
					broadcast(Protocol::Encode(room.Room()), true, nullptr);
					broadcast(Protocol::Encode(Protocol::RoomStart{ *run }), true, nullptr);
				}
			}
		}
	}

	void World::onName(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A player's name is another now: cleaned as the hello's was, kept for who joins later, and told to the others.
		if (const auto msg = a_peer.nameBudget.Take(timeNow()) ? Protocol::DecodePlayerJoined(a_data) : std::nullopt) {
			if (auto shown = Name::Shown(msg->name, a_peer.playerId); shown != a_peer.name) {
				a_peer.name = std::move(shown);
				broadcast(Protocol::EncodeName({ a_peer.playerId, a_peer.name }), true, &a_key);
				room.Named(a_peer.playerId, a_peer.name);
				if (room.Known()) {
					broadcast(Protocol::Encode(room.Room()), true, nullptr);
				}
			}
		}
	}

	void World::onHeartbeat(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto beat = Protocol::DecodeHeartbeat(a_data); beat && a_peer.heartbeats.Take(timeNow())) {
			// Unreliable, as the heartbeat itself is sent: a resend would measure the resend, not the connection.
			send(a_key, Protocol::Encode(*beat, MT::kHeartbeatAck), false);
		}
	}
}
