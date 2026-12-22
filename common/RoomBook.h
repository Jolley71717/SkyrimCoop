#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

// The waiting room of a new game together, as the server keeps it (docs/DESIGN.md, "Start new with friends"). The host's
// game opens the room from the main menu; every player in the session is in it and says whether they are ready; the host
// starts it once every other player is ready, and every game of the room starts its own new game at that word. The room
// is shut then: each player's opening is their own, and nobody is waited for or held. The host may open another one later
// in the same session (back at the main menu). No game and no network: tests/RoomTests.cpp.
namespace RoomBook
{
	class Book
	{
	public:
		void Joined(std::uint32_t a_player, std::string a_name, bool a_host)
		{
			members[a_player] = Member{ std::move(a_name), false, a_host };
		}

		// A player's new name (Protocol::MessageType::kName).
		void Named(std::uint32_t a_player, std::string a_name)
		{
			if (const auto it = members.find(a_player); it != members.end()) {
				it->second.name = std::move(a_name);
			}
		}

		// The host gone, the room is shut: nobody else can start it.
		void Left(std::uint32_t a_player)
		{
			const auto it = members.find(a_player);
			if (it == members.end()) {
				return;
			}
			if (it->second.host) {
				Shut();
			}
			members.erase(it);
		}

		// A game's word on the room. Open only from the host (a_host): opened after a start it is a new room; ready from
		// anyone in it while it is open. True when the room changed (everyone hears it).
		bool Word(std::uint32_t a_player, const Protocol::RoomWord& a_word, bool a_host)
		{
			const auto it = members.find(a_player);
			if (it == members.end()) {
				return false;
			}
			bool changed = false;
			if (a_host && a_word.open != open) {
				Shut();
				open = a_word.open;
				started = false;
				changed = true;
			}
			if (open && it->second.ready != a_word.ready) {
				it->second.ready = a_word.ready;
				changed = true;
			}
			return changed;
		}

		// The host may start: the room is open and every other player in it is ready.
		[[nodiscard]] bool CanStart() const
		{
			return open && std::ranges::all_of(members, [](const auto& a_entry) { return a_entry.second.host || a_entry.second.ready; });
		}

		// The host's start: the run's number, or none when it can't start (CanStart) or a_host is not the host.
		std::optional<std::uint32_t> Start(bool a_host)
		{
			if (!a_host || !CanStart()) {
				return std::nullopt;
			}
			Shut();
			started = true;
			return ++run;
		}

		// The room as everyone hears it, the members in player id order.
		[[nodiscard]] Protocol::Room Room() const
		{
			Protocol::Room out{ .open = open, .started = started, .run = started ? run : 0 };
			for (const auto& [id, member] : members) {
				out.members.push_back({ id, member.ready, member.host, member.name });
			}
			return out;
		}

		// Someone may hear of it: open, or started (a joiner then may begin their own opening too).
		[[nodiscard]] bool Known() const { return open || started; }
		[[nodiscard]] std::size_t Size() const { return members.size(); }

	private:
		struct Member
		{
			std::string name;
			bool        ready = false;
			bool        host = false;
		};

		void Shut()
		{
			open = false;
			for (auto& [id, member] : members) {
				member.ready = false;
			}
		}

		std::map<std::uint32_t, Member> members;
		bool                            open = false;
		bool                            started = false;
		std::uint32_t                   run = 0;
	};
}
