#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The waiting room of a new game together and the gathering points of its run, as the server keeps them (docs/DESIGN.md,
// "Start new with friends"). The host's game opens the room from the main menu; every player in the session is in it and
// says whether they are ready; the host starts it once every other player is ready, and every game starts its own new
// game at that word. The players in the room then are the run. Each game says when it reaches a gathering point of the
// opening (a point is a number from the game's data: src/game/GatherRules.h); the point is let go once every player of
// the run still in the session is there (one word for every game: each lets go on it, a game that gets there later
// at once), or once the host lets it go, or once it waited GIVE_UP from its first arrival: then those not there drop
// out of the run's holds, and each goes on alone when it gets there. A player who leaves is no longer waited for.
// No game content here: the server knows points only by number. No game and no network: tests/RoomTests.cpp.
namespace RoomBook
{
	using Clock = std::chrono::steady_clock;

	// How long a held point waits for those not there before it lets go without them.
	inline constexpr std::chrono::seconds GIVE_UP{ 300 };

	class Book
	{
	public:
		// A player came into the session (in the room while it is open and not started: not one of a started run).
		void Joined(std::uint32_t a_player, std::string a_name, bool a_host)
		{
			members[a_player] = Member{ std::move(a_name), false, a_host };
		}

		// A player left: out of the room and of the run. The points they were waited at that are now complete are returned,
		// let go.
		std::vector<Protocol::GatherState> Left(std::uint32_t a_player)
		{
			members.erase(a_player);
			runners.erase(a_player);
			dropped.erase(a_player);
			std::vector<Protocol::GatherState> out;
			for (auto& [id, point] : points) {
				point.arrived.erase(a_player);
				if (!point.released && Complete(point)) {
					point.released = true;
					out.push_back(StateOf(id, point));
				}
			}
			if (members.empty()) {
				*this = Book{};
			}
			return out;
		}

		// A game's word on the room. Open only from the host (a_host), and never once started; ready from anyone in it.
		// True when the room changed (everyone hears it).
		bool Word(std::uint32_t a_player, const Protocol::RoomWord& a_word, bool a_host)
		{
			const auto it = members.find(a_player);
			if (it == members.end() || started) {
				return false;
			}
			bool changed = false;
			if (a_host && a_word.open != open) {
				open = a_word.open;
				changed = true;
				if (!open) {
					for (auto& [id, member] : members) {
						member.ready = false;
					}
				}
			}
			if (open && it->second.ready != a_word.ready) {
				it->second.ready = a_word.ready;
				changed = true;
			}
			return changed;
		}

		// The host may start: the room is open, not started, and every other player in it is ready.
		[[nodiscard]] bool CanStart() const
		{
			return open && !started && std::ranges::all_of(members, [](const auto& a_entry) { return a_entry.second.host || a_entry.second.ready; });
		}

		// The host's start: the run's number, or none when it can't start (CanStart) or a_host is not the host.
		std::optional<std::uint32_t> Start(bool a_host)
		{
			if (!a_host || !CanStart()) {
				return std::nullopt;
			}
			started = true;
			run = ++lastRun;
			runners.clear();
			dropped.clear();
			for (const auto& [id, member] : members) {
				runners.insert(id);
			}
			points.clear();
			return run;
		}

		// A game reached a point of the run: its state now, for everyone (released when it was the last one waited for),
		// or none when it is not of the run (another run's word, a player who was not in the room, a point let go already:
		// then its state goes to the sender alone, Late).
		std::optional<Protocol::GatherState> Arrive(std::uint32_t a_player, const Protocol::GatherArrived& a_arrived, Clock::time_point a_now)
		{
			if (!started || a_arrived.run != run || !runners.contains(a_player)) {
				return std::nullopt;
			}
			auto& point = points[a_arrived.point];
			if (point.released) {
				return std::nullopt;
			}
			if (point.arrived.empty()) {
				point.firstAt = a_now;
			}
			if (!point.arrived.insert(a_player).second || dropped.contains(a_player)) {
				return std::nullopt;  // said again: nothing changed; or one let go without: they go on alone (Alone)
			}
			point.released = Complete(point);
			return StateOf(a_arrived.point, point);
		}

		// A point's state as it stands (for a game that said it late, or joined the run's session later), none if no one
		// reached it.
		[[nodiscard]] std::optional<Protocol::GatherState> State(std::uint8_t a_point) const
		{
			const auto it = points.find(a_point);
			if (!started || it == points.end()) {
				return std::nullopt;
			}
			return StateOf(a_point, it->second);
		}

		// Whether the run's points let go without a_player (they go on alone wherever they get to).
		[[nodiscard]] bool Dropped(std::uint32_t a_player) const { return started && dropped.contains(a_player); }

		// A point's state for a player let go without, to them alone: let go for them, whoever else is still waited for.
		[[nodiscard]] std::optional<Protocol::GatherState> Alone(std::uint8_t a_point) const
		{
			auto state = State(a_point);
			if (state) {
				state->released = true;
			}
			return state;
		}

		// The host lets a held point go now (a_host: the word is the host's): those of the run not there drop out of its
		// holds. None when it is not the host's, not this run's, or the point is not held (nobody there, or let go).
		std::optional<Protocol::GatherState> LetGo(bool a_host, const Protocol::GatherLetGo& a_word)
		{
			if (!a_host || !started || a_word.run != run) {
				return std::nullopt;
			}
			const auto it = points.find(a_word.point);
			if (it == points.end() || it->second.released || it->second.arrived.empty()) {
				return std::nullopt;
			}
			return Release(it->first, it->second);
		}

		// Every held point that waited GIVE_UP from its first arrival, let go now without those not there.
		std::vector<Protocol::GatherState> Tick(Clock::time_point a_now)
		{
			std::vector<Protocol::GatherState> out;
			for (auto& [id, point] : points) {
				if (!point.released && !point.arrived.empty() && a_now - point.firstAt >= GIVE_UP) {
					out.push_back(Release(id, point));
				}
			}
			return out;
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

		[[nodiscard]] bool Open() const { return open; }
		[[nodiscard]] bool Started() const { return started; }
		[[nodiscard]] std::uint32_t Run() const { return started ? run : 0; }
		[[nodiscard]] std::size_t Runners() const { return runners.size(); }

	private:
		struct Member
		{
			std::string name;
			bool        ready = false;
			bool        host = false;
		};
		struct Point
		{
			std::set<std::uint32_t> arrived;
			bool                    released = false;
			Clock::time_point       firstAt{};
		};

		// Every player of the run still in the session and not let go without is there.
		[[nodiscard]] bool Complete(const Point& a_point) const
		{
			return !a_point.arrived.empty() &&
			       std::ranges::all_of(runners, [&](std::uint32_t a_id) { return dropped.contains(a_id) || a_point.arrived.contains(a_id); });
		}

		// Let go now: those of the run not there are let go without, at this point and every later one.
		Protocol::GatherState Release(std::uint8_t a_id, Point& a_point)
		{
			for (const auto id : runners) {
				if (!a_point.arrived.contains(id)) {
					dropped.insert(id);
				}
			}
			a_point.released = true;
			return StateOf(a_id, a_point);
		}

		[[nodiscard]] Protocol::GatherState StateOf(std::uint8_t a_id, const Point& a_point) const
		{
			return { run, a_id, a_point.released, { a_point.arrived.begin(), a_point.arrived.end() }, { dropped.begin(), dropped.end() } };
		}

		std::map<std::uint32_t, Member> members;
		std::set<std::uint32_t>         runners;
		std::set<std::uint32_t>         dropped;
		std::map<std::uint8_t, Point>   points;
		bool                            open = false;
		bool                            started = false;
		std::uint32_t                   run = 0;
		std::uint32_t                   lastRun = 0;
	};
}
