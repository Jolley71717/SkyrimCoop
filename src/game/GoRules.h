#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

// Go to a friend (docs/DESIGN.md, "Go to a friend"): the rules with no game in them. The game's side is src/game/GoTo.cpp;
// tests/GoTests.cpp. What would stop our own player is Bring's rule (BringRules::Refuse), and so is the wait between two.
namespace GoRules
{
	// Why a friend can't be gone to now.
	enum class Why : std::uint8_t
	{
		kNone = 0,
		kAway = 1,     // where they are is not known, a load is taking them from there, or their world stands still
		kOpening = 2,  // in the game's opening, theirs alone
		kAir = 3,      // in the air, or on a mount that flies or that this game doesn't know: whoever arrives there falls
		kClosed = 4,   // a prison's cell; or no way out of there, and our player isn't there already: a place their own story may not have opened
	};

	struct Friend
	{
		bool                known = true;  // their game has said where they are
		bool                travelling = false;
		bool                stopped = false;  // a menu that pauses their game
		bool                opening = false;
		bool                inAir = false;
		bool                mounted = false;
		std::optional<bool> mountFlies;  // none: this game doesn't know what they ride
		bool                jailed = false;    // in jail (InJail): whoever arrives there is locked in too, wherever they came from
		bool                closed = false;    // no way out known from where they are
		bool                together = false;  // our own player is in that very interior or world already
	};

	// The first that holds, in this order. The opening comes first: a friend apart in theirs has no place here either.
	[[nodiscard]] constexpr Why Reach(const Friend& a_friend)
	{
		if (a_friend.opening) {
			return Why::kOpening;
		}
		if (!a_friend.known || a_friend.travelling || a_friend.stopped) {
			return Why::kAway;
		}
		if (a_friend.jailed || (a_friend.closed && !a_friend.together)) {
			return Why::kClosed;
		}
		if (a_friend.inAir || (a_friend.mounted && a_friend.mountFlies.value_or(true))) {
			return Why::kAir;
		}
		return Why::kNone;
	}

	[[nodiscard]] constexpr std::string_view WhyName(Why a_why)
	{
		switch (a_why) {
		case Why::kNone:
			return "none";
		case Why::kAway:
			return "away";
		case Why::kOpening:
			return "opening";
		case Why::kAir:
			return "air";
		case Why::kClosed:
			return "closed";
		}
		return "?";
	}

	// The text key of the reason (go.why.*); none for kNone.
	[[nodiscard]] constexpr std::string_view WhyText(Why a_why)
	{
		switch (a_why) {
		case Why::kAway:
			return "go.why.away";
		case Why::kOpening:
			return "go.why.opening";
		case Why::kAir:
			return "go.why.air";
		case Why::kClosed:
			return "go.why.closed";
		case Why::kNone:
			break;
		}
		return {};
	}

	// An interior (its cell), or a worldspace; the other is 0.
	struct Place
	{
		std::uint32_t cell = 0;
		std::uint32_t world = 0;

		auto operator<=>(const Place&) const = default;
	};

	// Whether the game lets a player fast travel from a place. The two flags read opposite ways: a world allows it unless it
	// says no (a_worldCant), an interior only when it says yes (a_cellCan), which hardly any does.
	[[nodiscard]] constexpr bool Travels(bool a_interior, bool a_cellCan, bool a_worldCant)
	{
		return a_interior ? a_cellCan : !a_worldCant;
	}

	// So many places looked at with no end: a dungeon that big is taken to have a way out.
	inline constexpr std::size_t MOST_PLACES = 256;

	// Whether whoever stands at a_from can leave: from there, door by door, to a place the game lets a player fast travel
	// from. a_travel(place): whether it does. a_next(place): where the load doors there that can be used now lead.
	template <class Travel, class Next>
	[[nodiscard]] bool WayOut(const Place& a_from, const Travel& a_travel, const Next& a_next)
	{
		std::set<Place>    seen{ a_from };
		std::vector<Place> left{ a_from };
		while (!left.empty()) {
			const auto at = left.back();
			left.pop_back();
			if (a_travel(at) || seen.size() > MOST_PLACES) {
				return true;
			}
			for (const Place& next : a_next(at)) {
				if (seen.insert(next).second) {
					left.push_back(next);
				}
			}
		}
		return false;
	}

	// Whether whoever stands at a_from can come to a_to, and nowhere else the game lets them travel from: a cave on an island with no
	// way off it. The two flags as for WayOut.
	template <class Travel, class Next>
	[[nodiscard]] bool LeadsBackTo(const Place& a_from, const Place& a_to, const Travel& a_travel, const Next& a_next)
	{
		if (a_from == a_to) {
			return a_from != Place{};
		}
		bool       comes = false;
		const bool out = WayOut(a_from, a_travel, [&](const Place& a_at) {
			auto next = a_next(a_at);
			for (const Place& one : next) {
				comes = comes || one == a_to;
			}
			return next;
		});
		return comes && !out;
	}

	// The spot where a hold puts its prisoners, in its prison's interior (the engine's PrisonMarker). A friend this near one is in
	// the cell, or at its bars.
	struct Spot
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};
	inline constexpr float JAIL_NEAR = 512.0f;

	// Whether a friend at a_at in an interior is in jail. a_jail: its location is marked as one (LocTypeJail): then all of it is,
	// since the cells can lie far from the marker, behind locked gates (Cidhna Mine). Four holds' jails lack the mark: there it
	// is the ground by the marker, of a_markers, that interior's.
	[[nodiscard]] constexpr bool InJail(const Spot& a_at, std::span<const Spot> a_markers, bool a_jail)
	{
		if (a_jail) {
			return true;
		}
		for (const auto& marker : a_markers) {
			const float dx = a_at.x - marker.x, dy = a_at.y - marker.y, dz = a_at.z - marker.z;
			if (dx * dx + dy * dy + dz * dz < JAIL_NEAR * JAIL_NEAR) {
				return true;
			}
		}
		return false;
	}
}
