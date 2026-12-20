#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

// Seats for any number of riders in vehicles that have a fixed number of their own (docs/DESIGN.md, "Start new with
// friends", "Seats for everyone"): Helgen's carts at the opening, a carriage's bench on a fast travel, a mod's boat. A
// vehicle here is a reference riders are attached to with Actor::SetVehicle (+6ABC00 ID 37903: the rider's 3D is hung
// under the vehicle's, +304CF0, keeping the place it had relative to the vehicle then), so a seat is just a place in the
// vehicle's own frame: no furniture marker is needed, and the vehicle's own riders (its scene's actors) keep theirs.
// The free seats are read from the vehicle's bounds (its base object's, as the game's data has them) less the places its
// own riders sit at; riders past every vehicle's seats ride in extra vehicles of the first one's shape behind it (a
// convoy: planned here, placed by the game side). Every game plans every rider of the run in player id order, so a friend
// has the same seat in every game; each game leaves its own player out (it sits in its vanilla seat). No game here:
// tests/RoomTests.cpp.
namespace SeatRules
{
	struct Spot
	{
		float x = 0, y = 0, z = 0;  // in the vehicle's frame: x to its right, y ahead, z up (game units)
		friend bool operator==(const Spot&, const Spot&) = default;
	};

	struct Bounds
	{
		Spot min, max;
	};

	// Two riders' seats are at least this far apart (an actor's collision capsule is about 40 units across).
	inline constexpr float SEAT_GAP = 40.0f;
	// Seats are kept this far in from the vehicle's sides, front and back.
	inline constexpr float EDGE = 20.0f;
	// A seat this near (side to side and front to back) one of the vehicle's own riders is theirs.
	inline constexpr float CLEAR = 30.0f;
	// And none within this of one (across the bed's floor): a sitter's capsule and knees reach about this far out of its
	// place, so a stand-in nearer shoves it (and the vehicle) and the two face each other and chatter.
	inline constexpr float RIDER_CLEAR = 60.0f;

	struct Vehicle
	{
		std::uint32_t     id = 0;  // the game's reference (for the game side; never compared here)
		Bounds            bounds;
		std::vector<Spot> riders;  // where its own riders are, in its frame (the driver, the scene's passengers, our player)
		// Our player's place, when it rides this vehicle (also among riders): every game's player sits in the same
		// vanilla seat, so the seats are given across from it first, the same in every game.
		std::optional<Spot> ours;
	};

	// The height a vehicle's riders sit at: its own riders' (their middle), else half way up its bounds.
	[[nodiscard]] inline float SeatHeight(const Vehicle& a_vehicle)
	{
		if (!a_vehicle.riders.empty()) {
			float sum = 0;
			for (const auto& rider : a_vehicle.riders) {
				sum += rider.z;
			}
			return sum / static_cast<float>(a_vehicle.riders.size());
		}
		return (a_vehicle.bounds.min.z + a_vehicle.bounds.max.z) / 2;
	}

	// Places along one side of the bed, a_gap apart and centred, inside [a_min + EDGE, a_max - EDGE].
	[[nodiscard]] inline std::vector<float> Lanes(float a_min, float a_max)
	{
		const float lo = a_min + EDGE;
		const float hi = a_max - EDGE;
		if (!(hi >= lo)) {
			return { (a_min + a_max) / 2 };
		}
		const auto  count = static_cast<std::size_t>(std::floor((hi - lo) / SEAT_GAP)) + 1;
		const float used = static_cast<float>(count - 1) * SEAT_GAP;
		const float first = lo + (hi - lo - used) / 2;
		std::vector<float> out;
		for (std::size_t i = 0; i < count; ++i) {
			out.push_back(first + static_cast<float>(i) * SEAT_GAP);
		}
		return out;
	}

	// A vehicle's free seats, in the order they are given: from the back row forward, each row from the middle out (the
	// middle first, then right and left alternately), so the first riders sit in the bed and the later ones nearer its
	// sides. None within CLEAR of its own riders, nor within RIDER_CLEAR of one across the floor. With two riders or more
	// the seats keep to where they sit (from a gap behind the hindmost to the foremost: the bed, not the yoke and horse
	// the bounds also hold). With our player aboard (ours), the seats across from it come first: the far side of the
	// bed from our player, the rows nearest it first, the bench side (out from the middle) first.
	[[nodiscard]] inline std::vector<Spot> Seats(const Vehicle& a_vehicle)
	{
		const auto& box = a_vehicle.bounds;
		const auto  rows = Lanes(box.min.y, box.max.y);
		auto        lanes = Lanes(box.min.x, box.max.x);
		const float middle = (box.min.x + box.max.x) / 2;
		std::ranges::stable_sort(lanes, [&](float a_a, float a_b) {
			const auto da = std::fabs(a_a - middle), db = std::fabs(a_b - middle);
			return da != db ? da < db : a_a > a_b;
		});
		float front = box.max.y, back = box.min.y;
		if (a_vehicle.riders.size() >= 2) {
			const auto [lo, hi] = std::ranges::minmax(a_vehicle.riders, {}, &Spot::y);
			back = lo.y - SEAT_GAP;
			front = hi.y;
		}
		const float       z = SeatHeight(a_vehicle);
		std::vector<Spot> out;
		for (const float y : rows) {
			if (y < back || y > front) {
				continue;
			}
			for (const float x : lanes) {
				const bool taken = std::ranges::any_of(a_vehicle.riders, [&](const Spot& a_rider) {
					return (std::fabs(a_rider.x - x) < CLEAR && std::fabs(a_rider.y - y) < CLEAR) || std::hypot(a_rider.x - x, a_rider.y - y) < RIDER_CLEAR;
				});
				if (!taken) {
					out.push_back({ x, y, z });
				}
			}
		}
		if (a_vehicle.ours) {
			const auto& ours = *a_vehicle.ours;
			const float side = ours.x - middle;
			std::ranges::stable_sort(out, [&](const Spot& a_a, const Spot& a_b) {
				const auto sameA = side != 0.0f && (a_a.x - middle) * side > 0.0f;
				const auto sameB = side != 0.0f && (a_b.x - middle) * side > 0.0f;
				if (sameA != sameB) {
					return !sameA;
				}
				const auto ya = std::fabs(a_a.y - ours.y), yb = std::fabs(a_b.y - ours.y);
				if (ya != yb) {
					return ya < yb;
				}
				return std::fabs(a_a.x - middle) > std::fabs(a_b.x - middle);
			});
		}
		return out;
	}

	// Where one rider goes: a vehicle (its index in the list), or the a_convoy-th extra vehicle behind (vehicle none).
	struct Place
	{
		std::uint32_t              rider = 0;
		std::optional<std::size_t> vehicle;
		std::size_t                convoy = 0;  // vehicle none: which extra vehicle, from 0
		Spot                       spot;
		friend bool operator==(const Place&, const Place&) = default;
	};

	struct Plan
	{
		std::vector<Place> places;  // in rider order
		std::size_t        convoys = 0;  // extra vehicles needed

		[[nodiscard]] const Place* Of(std::uint32_t a_rider) const
		{
			const auto it = std::ranges::find(places, a_rider, &Place::rider);
			return it == places.end() ? nullptr : &*it;
		}
	};

	// Seats every rider (player ids; repeats and 0 ignored), lowest id first: the vehicles' free seats in their order, then
	// extra vehicles shaped as the first (its bounds, with no riders of its own but its driver's place, a_convoyDriver).
	// No vehicles: nobody seated (the game leaves them as they are).
	[[nodiscard]] inline Plan Seat(const std::vector<Vehicle>& a_vehicles, std::vector<std::uint32_t> a_riders, std::optional<Spot> a_convoyDriver = std::nullopt)
	{
		std::erase(a_riders, 0u);
		std::ranges::sort(a_riders);
		const auto [first, last] = std::ranges::unique(a_riders);
		a_riders.erase(first, last);
		Plan plan;
		if (a_vehicles.empty()) {
			return plan;
		}
		std::vector<std::pair<std::size_t, Spot>> free;
		for (std::size_t v = 0; v < a_vehicles.size(); ++v) {
			for (const auto& seat : Seats(a_vehicles[v])) {
				free.emplace_back(v, seat);
			}
		}
		Vehicle convoyShape{ 0, a_vehicles.front().bounds, {} };
		if (a_convoyDriver) {
			convoyShape.riders.push_back(*a_convoyDriver);
		}
		auto convoySeats = Seats(convoyShape);
		for (auto& seat : convoySeats) {
			seat.z = SeatHeight(a_vehicles.front());  // they sit as high as the first vehicle's riders
		}
		std::size_t next = 0;
		for (const auto rider : a_riders) {
			if (next < free.size()) {
				plan.places.push_back({ rider, free[next].first, 0, free[next].second });
			} else {
				const auto beyond = next - free.size();
				const auto per = (std::max<std::size_t>)(convoySeats.size(), 1);
				const auto convoy = beyond / per;
				const auto spot = convoySeats.empty() ? Spot{} : convoySeats[beyond % per];
				plan.places.push_back({ rider, std::nullopt, convoy, spot });
				plan.convoys = convoy + 1;
			}
			++next;
		}
		return plan;
	}

	// How many riders the vehicles seat without a convoy.
	[[nodiscard]] inline std::size_t Capacity(const std::vector<Vehicle>& a_vehicles)
	{
		std::size_t out = 0;
		for (const auto& vehicle : a_vehicles) {
			out += Seats(vehicle).size();
		}
		return out;
	}

	// A spot in a vehicle's frame, in the world: the vehicle at a_origin turned a_heading (radians, the game's: clockwise
	// from north, so its y axis points along (sin, cos)).
	[[nodiscard]] inline Spot ToWorld(const Spot& a_local, const Spot& a_origin, float a_heading)
	{
		const float s = std::sin(a_heading), c = std::cos(a_heading);
		return { a_origin.x + a_local.x * c + a_local.y * s, a_origin.y - a_local.x * s + a_local.y * c, a_origin.z + a_local.z };
	}

	// And back: a world place in the vehicle's frame.
	[[nodiscard]] inline Spot ToLocal(const Spot& a_world, const Spot& a_origin, float a_heading)
	{
		const float s = std::sin(a_heading), c = std::cos(a_heading);
		const float dx = a_world.x - a_origin.x, dy = a_world.y - a_origin.y;
		return { dx * c - dy * s, dx * s + dy * c, a_world.z - a_origin.z };
	}

	// Where the a_index-th extra vehicle stands, in the first vehicle's frame: in a line behind it, a vehicle's length and a
	// gap apart.
	[[nodiscard]] inline Spot ConvoyPlace(const Bounds& a_first, std::size_t a_index)
	{
		const float length = a_first.max.y - a_first.min.y;
		return { 0, -(length + 2 * SEAT_GAP) * static_cast<float>(a_index + 1), 0 };
	}
}
