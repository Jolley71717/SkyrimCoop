#pragma once

#include "Protocol.h"

#include <chrono>
#include <compare>
#include <concepts>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

// Who rides what, as the server keeps it (docs/DESIGN.md, "Riding"). Each game says its own player's ride and the rides
// of the NPCs it runs (kRides) whenever one changes; the server passes on a player's only from that player's game and an
// NPC's only from its runner's, each change once (the same ride again from the same game is not passed on; from a new
// runner it is, that runner named), and gives a joiner every ride the session has. A player who leaves takes every ride their game said with them: the others hear each one end.
// Past a sender's budget a change is still kept and owed (Owe): the server's loop passes the newest of it on once the
// budget has room, so an end of a ride is never lost. The same book keeps who is in what furniture (kSits,
// common/SitBook.h): a sit is said, passed on, owed and ended as a ride is.
// A game lets go of an NPC before it says that NPC's ride ended, and by then the ride is not its to say. So the ride of an
// NPC let go of (Left) waits LEFT_WAIT for whoever runs it next, the same game too, to say it anew (counted
// again from the moment that game has it: Granted), and then ends (Overdue); a deleted one's ends at once (Gone).
// No game and no network here: tests/RideTests.cpp, tests/SitTests.cpp.
namespace RideBook
{
	using Clock = std::chrono::steady_clock;
	// As long as the games keep a rider in its saddle while its runner changes (src/game/RideRules.h, HANDOVER_WAIT).
	inline constexpr std::chrono::milliseconds LEFT_WAIT{ 3000 };

	// Who rides (or sits): a player (npc none), or an NPC (player 0).
	struct Rider
	{
		std::uint32_t   player = 0;
		Protocol::NpcKey npc;
		auto operator<=>(const Rider&) const = default;
	};

	// Item: Protocol::Ride or Protocol::Sit (each names a player or an NPC rider, and whether it is on).
	template <class Item>
	[[nodiscard]] Rider RiderOf(const Item& a_item)
	{
		return a_item.player != 0 ? Rider{ a_item.player, {} } : Rider{ 0, a_item.rider };
	}

	// The end of a rider's ride (or sit), as passed on: it names the rider and nothing else.
	template <class Item>
	[[nodiscard]] Item EndOf(const Rider& a_rider)
	{
		Item out{};
		out.player = a_rider.player;
		out.rider = a_rider.npc;
		out.on = false;
		return out;
	}

	[[nodiscard]] inline Protocol::Ride Off(const Rider& a_rider) { return EndOf<Protocol::Ride>(a_rider); }

	[[nodiscard]] inline bool Holds(const Protocol::Ride& a_ride) { return Protocol::RideHolds(a_ride); }
	[[nodiscard]] inline bool Holds(const Protocol::Sit& a_sit) { return Protocol::SitHolds(a_sit); }

	template <class Item>
	class BookOf
	{
	public:
		// The rides a_sender's game says, of which those it may say (its own player's; an NPC's when a_runs(that NPC):
		// it runs it) and that change what the book holds are kept and returned, to pass on. A ride that ends one the book
		// does not hold changes nothing (nobody was told it began).
		template <class Runs>
		std::vector<Item> Take(std::uint32_t a_sender, const std::vector<Item>& a_rides, Runs&& a_runs)
		{
			std::vector<Item> out;
			for (const auto& ride : a_rides) {
				if (a_sender == 0 || !Holds(ride) || (ride.player != 0 ? ride.player != a_sender : !a_runs(ride.rider))) {
					++refused;
					continue;
				}
				const auto rider = RiderOf(ride);
				const auto held = rides.find(rider);
				const bool waited = left.erase(rider) != 0;  // its runner's word of it now: it waits for none
				if (ride.on) {
					// The same ride from the same game is no change. From another game it is: the NPC was handed to that
					// game (its runner now), so the book holds it as that game's (a leave of the old runner does not end
					// it) and every other game, the old runner's too, hears it with its new sender. Nor is it the
					// same once its NPC was let go of: said anew.
					if (!waited && held != rides.end() && held->second.ride == ride && held->second.sender == a_sender) {
						continue;
					}
					rides[rider] = Held{ ride, a_sender };
					out.push_back(ride);
				} else {
					if (held == rides.end()) {
						continue;
					}
					rides.erase(held);
					out.push_back(EndOf<Item>(rider));
				}
			}
			return out;
		}

		// Whether anybody rides a_mount, which a_runner's game runs: a player rides what their own game runs (their game takes it as
		// they mount), so another player's word on it doesn't count.
		[[nodiscard]] bool Mounted(const Protocol::NpcKey& a_mount, std::uint32_t a_runner) const
			requires std::same_as<Item, Protocol::Ride>
		{
			return std::ranges::any_of(rides, [&](const auto& a_e) { return a_e.second.ride.mount == a_mount && (a_e.first.player == 0 || a_e.first.player == a_runner); });
		}

		// ... and whether that player does.
		[[nodiscard]] bool On(std::uint32_t a_player, const Protocol::NpcKey& a_mount) const
			requires std::same_as<Item, Protocol::Ride>
		{
			const auto it = rides.find(Rider{ a_player, {} });
			return a_player != 0 && it != rides.end() && it->second.ride.mount == a_mount;
		}

		// Every ride the session has now, for a joiner.
		[[nodiscard]] std::vector<Item> All() const
		{
			std::vector<Item> out;
			out.reserve(rides.size());
			for (const auto& [rider, held] : rides) {
				out.push_back(held.ride);
			}
			return out;
		}

		// A player left: every ride their game said ends (their own, and those of the NPCs it ran), returned to pass on.
		std::vector<Item> Leave(std::uint32_t a_player)
		{
			std::vector<Item> out;
			for (auto it = rides.begin(); it != rides.end();) {
				if (it->second.sender == a_player || it->first.player == a_player) {
					out.push_back(EndOf<Item>(it->first));
					it = rides.erase(it);
				} else {
					++it;
				}
			}
			owed.erase(a_player);
			return out;
		}

		// Nobody runs a_npc now: its ride, if any, waits to be said anew.
		void Left(const Protocol::NpcKey& a_npc, Clock::time_point a_now)
		{
			if (const Rider rider{ 0, a_npc }; rides.contains(rider)) {
				left.try_emplace(rider, a_now);
			}
		}

		// Someone runs a_npc now: a ride that waits has the whole wait again, for its runner's word.
		void Granted(const Protocol::NpcKey& a_npc, Clock::time_point a_now)
		{
			if (const auto it = left.find(Rider{ 0, a_npc }); it != left.end()) {
				it->second = a_now;
			}
		}

		// The rides that waited a_wait for that and were not said: they end, returned to pass on.
		std::vector<Item> Overdue(Clock::time_point a_now, Clock::duration a_wait)
		{
			std::vector<Item> out;
			for (auto it = left.begin(); it != left.end();) {
				if (a_now - it->second < a_wait) {
					++it;
					continue;
				}
				End(it->first, out);
				it = left.erase(it);
			}
			return out;
		}

		// a_npc is deleted: its ride ends now, returned to pass on.
		std::vector<Item> Gone(const Protocol::NpcKey& a_npc)
		{
			const Rider       rider{ 0, a_npc };
			std::vector<Item> out;
			End(rider, out);
			return out;
		}

		// A mount is another key's from now (common/MadeBook.h, Rename): its riders are on it still.
		void Rename(const Protocol::NpcKey& a_from, const Protocol::NpcKey& a_to)
			requires std::same_as<Item, Protocol::Ride>
		{
			for (auto& [rider, held] : rides) {
				if (held.ride.mount == a_from) {
					held.ride.mount = a_to;
				}
			}
		}

		// A change of a_sender's held back by its budget: its newest state goes later (Owed).
		void Owe(std::uint32_t a_sender, const Item& a_ride) { owed[a_sender].insert(RiderOf(a_ride)); }

		[[nodiscard]] bool Owes(std::uint32_t a_sender) const
		{
			const auto it = owed.find(a_sender);
			return it != owed.end() && !it->second.empty();
		}

		// The newest state of one ride a_sender owes (taken off what it owes): the ride held, or its end. None owed: false.
		bool NextOwed(std::uint32_t a_sender, Item& a_out)
		{
			const auto it = owed.find(a_sender);
			if (it == owed.end() || it->second.empty()) {
				return false;
			}
			const auto rider = *it->second.begin();
			it->second.erase(it->second.begin());
			const auto held = rides.find(rider);
			a_out = held != rides.end() ? held->second.ride : EndOf<Item>(rider);
			return true;
		}

		// A new session: nothing of the last one's rides.
		void Clear()
		{
			rides.clear();
			left.clear();
			owed.clear();
		}

		[[nodiscard]] std::size_t Count() const { return rides.size(); }
		[[nodiscard]] std::uint64_t Refused() const { return refused; }

	private:
		// A ride the server ends itself; a change of it still owed is told by that end.
		void End(const Rider& a_rider, std::vector<Item>& a_out)
		{
			if (rides.erase(a_rider) != 0) {
				a_out.push_back(EndOf<Item>(a_rider));
			}
			for (auto& [sender, riders] : owed) {
				riders.erase(a_rider);
			}
		}

		struct Held
		{
			Item          ride;
			std::uint32_t sender = 0;
		};
		std::map<Rider, Held>                        rides;
		std::map<Rider, Clock::time_point>           left;  // whose NPC was let go of, and when
		std::map<std::uint32_t, std::set<Rider>>     owed;
		std::uint64_t                                refused = 0;
	};

	using Book = BookOf<Protocol::Ride>;
}
