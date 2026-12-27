#pragma once

#include "Protocol.h"
#include "game/StandInRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

// A friend shown in our own opening (docs/DESIGN.md, "Friends in the opening"): a figure that touches nothing. When it may
// be drawn, where in the cart it sits, and how long a word of its player stands. No game here: tests/GhostTests.cpp.
namespace GhostRules
{
	using Clock = std::chrono::steady_clock;

	// No word of that player for this long: their figure goes. A game says where its player is once a second at least.
	inline constexpr auto SILENT_AFTER = std::chrono::seconds{ 5 };
	inline constexpr auto SAY_EVERY = std::chrono::seconds{ 1 };
	// Who the player is (race, sex, clothes): said again now and then, for a game that came into its opening later.
	inline constexpr auto LOOKS_EVERY = std::chrono::seconds{ 5 };

	struct Vec
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		bool  operator==(const Vec&) const = default;
	};

	[[nodiscard]] inline float Flat(const Vec& a, const Vec& b) { return std::hypot(a.x - b.x, a.y - b.y); }

	// ---- where a friend is ----

	// Where our player is in the opening, by MQ101's stage: 75 opens the race menu, 80 follows it (the block, the dragon); 200
	// is set inside the keep, whichever way it was entered; 500 is the bridge that falls, the cave's beginning; 900 the way out,
	// from where the opening runs on under the sky until its quest stops.
	[[nodiscard]] constexpr std::uint8_t PlaceAt(bool a_onCart, std::uint16_t a_stage)
	{
		using Part = Protocol::OpeningPart;
		return a_onCart ? Part::kRiding :
			a_stage >= 75 && a_stage < 80   ? Part::kMaking :
			a_stage >= 200 && a_stage < 500 ? Part::kKeep :
			a_stage >= 500 && a_stage < 900 ? Part::kCave :
			a_stage >= 900                  ? Part::kOutside :
											  Part::kOnFoot;
	}

	// The line for a place a friend has come to, by its text's key; empty: none is told. a_farthest: the farthest place told of
	// them, or on the way to it: each comes once, also when a save or a lost word brings an earlier place again.
	[[nodiscard]] constexpr std::string_view News(std::uint8_t a_place, std::uint8_t& a_farthest)
	{
		using Part = Protocol::OpeningPart;
		if (a_place <= a_farthest || a_place > Part::kCave) {
			return {};
		}
		a_farthest = a_place;
		return a_place == Part::kMaking ? "apart.making" : a_place == Part::kKeep ? "apart.keep" : a_place == Part::kCave ? "apart.cave" : "";
	}

	// ---- on foot ----

	// Where a figure walks as its friend does: from the keep to the end of the opening. Up to there each game's own scenes
	// place its player, and there is nothing to walk beside.
	[[nodiscard]] constexpr bool WalksAt(std::uint8_t a_place)
	{
		using Part = Protocol::OpeningPart;
		return a_place == Part::kKeep || a_place == Part::kCave || a_place == Part::kOutside;
	}
	// How often our player's place is said: as in the shared world where a figure walks by it, else for the line alone.
	[[nodiscard]] constexpr Clock::duration StatesEvery(std::uint8_t a_place)
	{
		return WalksAt(a_place) ? Clock::duration{ std::chrono::milliseconds{ 1000 / Protocol::STATES_PER_SECOND } } : Clock::duration{ SAY_EVERY };
	}

	inline constexpr float REACH = 4000.0f;   // further off no figure is made: walls stand between, but for the largest cavern
	inline constexpr float STAYS = 4400.0f;   // and one that stands goes only past this
	inline constexpr float STOREY = 600.0f;   // up or down
	inline constexpr float STOREY_STAYS = 700.0f;

	// Whether a friend on foot is shown. The two need not have come the same way: with Ralof or with Hadvar they begin in rooms
	// of their own, with walls between, and each is seen once their ways meet. Whom the other fights or walks with is not here.
	[[nodiscard]] inline bool WalksHere(std::uint8_t a_ours, std::uint8_t a_theirs, bool a_sameSpace, const Vec& a_us, const Vec& a_them, bool a_stands)
	{
		return WalksAt(a_ours) && a_ours == a_theirs && a_sameSpace && Flat(a_us, a_them) <= (a_stands ? STAYS : REACH) &&
		       std::abs(a_us.z - a_them.z) <= (a_stands ? STOREY_STAYS : STOREY);
	}

	// Nothing keeps two apart who walk into each other: a figure this near our eyes is seen through, then not at all.
	inline constexpr float NEAR_GONE = 45.0f;
	inline constexpr float NEAR_FULL = 110.0f;
	[[nodiscard]] inline float NearAlpha(float a_distance)
	{
		return std::isfinite(a_distance) ? (std::clamp)((a_distance - NEAR_GONE) / (NEAR_FULL - NEAR_GONE), 0.0f, 1.0f) : 0.0f;
	}
	// How far it is from our eyes or our player, whichever is nearer: one on another floor is far.
	inline constexpr float TALL = 150.0f;
	[[nodiscard]] inline float NearestOf(const Vec& a_figure, const Vec& a_us, const Vec& a_eyes)
	{
		const auto from = [&](const Vec& a_at) { return a_at.z > a_figure.z + TALL || a_at.z < a_figure.z - TALL ? REACH : Flat(a_figure, a_at); };
		return (std::min)(from(a_us), from(a_eyes));
	}

	// A figure waits this long for its friend's face, which comes with their looks or a little after: else it would be made
	// with another's, and again with theirs.
	inline constexpr auto FACE_WITHIN = std::chrono::seconds{ 3 };
	[[nodiscard]] constexpr bool MayPlace(bool a_looks, bool a_face, Clock::duration a_known)
	{
		return a_looks && (a_face || a_known >= FACE_WITHIN);
	}

	// A figure whose friend is not heard any more goes in this time, rather than stand there until it is taken away.
	inline constexpr auto QUIET_FOR = std::chrono::milliseconds{ 2000 };
	inline constexpr auto FADES_IN = std::chrono::milliseconds{ 1000 };
	[[nodiscard]] inline float QuietAlpha(Clock::duration a_since)
	{
		const std::chrono::duration<float> past = a_since - QUIET_FOR;
		return (std::clamp)(1.0f - past / std::chrono::duration<float>{ FADES_IN }, 0.0f, 1.0f);
	}

	// What of a friend's doings a figure shows: a weapon out or away, a swing, a guard raised. What the engine makes of a blow
	// is refused at its hit frame (RemotePlayers). Not shown at all: a bow's shot, a spell and a shout, which make things of
	// their own in the world; a stagger; two actors in one move; and any event whose name says none of these.
	[[nodiscard]] inline bool Plays(std::string_view a_event, bool a_stagger)
	{
		using StandInRules::Act;
		const auto act = StandInRules::ActOf(a_event);
		return !a_stagger && (act == Act::kAttack || act == Act::kPower || act == Act::kBlock || act == Act::kBash || act == Act::kDraw);
	}

	// ---- all of it again, for one who has none of it ----

	// The server keeps nothing of an opening, so what is said on a change alone (the face, what mods add) is said again for a
	// friend heard for the first time, and as one comes to where our player is. A little apart, however many come.
	class Again
	{
	public:
		static constexpr auto APART = std::chrono::seconds{ 3 };

		// A word of a friend: where they are, and our player.
		void Heard(std::uint32_t a_player, std::uint8_t a_place, std::uint8_t a_ours)
		{
			const auto [it, first] = places.try_emplace(a_player, a_place);
			owed = owed || first || (it->second != a_place && a_place == a_ours);
			it->second = a_place;
		}
		void Left(std::uint32_t a_player) { places.erase(a_player); }
		// Our player has come to another place: those who are there may never have been near.
		void Moved() { owed = owed || !places.empty(); }

		[[nodiscard]] bool Due(Clock::time_point a_now)
		{
			if (!owed || (last && a_now - *last < APART)) {
				return false;
			}
			owed = false;
			last = a_now;
			return true;
		}

	private:
		std::map<std::uint32_t, std::uint8_t> places;
		std::optional<Clock::time_point>      last;
		bool                                  owed = false;
	};

	// ---- from the figure to the friend ----

	// As our own opening ends, a figure that stands stays where it is until its friend's own stand-in is drawn, and goes in that
	// same frame; one whose friend is not here yet goes as any that is not heard (QuietAlpha).
	[[nodiscard]] constexpr bool StaysAfter(bool a_friendDrawn, Clock::duration a_since)
	{
		return !a_friendDrawn && a_since < QUIET_FOR + FADES_IN;
	}

	// Whether a figure stays past the end of our own opening: from the frame it ends in, through the wait for the server's
	// answer (ApartRules::Door is shut until then), and on in the shared world. a_inWorld: our player is in a world now.
	[[nodiscard]] constexpr bool StaysPastEnd(bool a_onFoot, bool a_inWorld, bool a_friendDrawn, Clock::duration a_since)
	{
		return a_onFoot && a_inWorld && StaysAfter(a_friendDrawn, a_since);
	}

	// ---- never drawn solid ----

	// What its 3D is found to be, each frame. The engine sets an actor's body up in the physics world in one function alone
	// (Actor::InitHavok), which a figure's is turned away from (RemotePlayers); this is the look at whether that held.
	struct Body
	{
		const void*   root = nullptr;      // its 3D; none: not loaded
		bool          controller = false;  // it has a character controller, which walks into others
		std::uint32_t open = 0;            // its rigid bodies in the physics world that collide
		[[nodiscard]] bool IsSolid() const { return root && (controller || open != 0); }
	};

	class Solid
	{
	public:
		// Whether its body lets it be drawn in this frame. Never on the frame its 3D is new: that one was not looked at yet, and
		// is not placed or posed either. Never while anything of it is solid.
		[[nodiscard]] bool MayDraw(const Body& a_body)
		{
			const bool solid = a_body.IsSolid();
			const bool fresh = a_body.root && a_body.root != root;
			// New 3D is drawn until it is told not to be, so it counts from its first look.
			if (solid && (drawn || fresh)) {
				++solidFrames;
			}
			builds += fresh ? 1 : 0;
			root = a_body.root;
			drawn = root && !fresh && !solid;
			return drawn;
		}
		// It is left undrawn for another reason in this frame (not seated yet).
		void Undrawn() { drawn = false; }

		[[nodiscard]] std::uint64_t SolidFrames() const { return solidFrames; }  // 0, or the figure touched something
		[[nodiscard]] std::uint64_t Builds() const { return builds; }            // how often its 3D was new

	private:
		const void*   root = nullptr;
		bool          drawn = false;
		std::uint64_t solidFrames = 0;
		std::uint64_t builds = 0;
	};

	// ---- a seat ----

	// All who ride a cart have their root at the cart's own; the seat is in the animation (REFRSyncController, +305230). So a
	// place in the cart is where a rider's hips are in their root's frame.
	inline constexpr float SEAT = 45.0f;        // between the hips of two who sit side by side
	inline constexpr float BENCH = 25.0f;       // hips this near a bench's line are on it
	inline constexpr float FROM_ROOT = 20.0f;   // a sitter's hips are further than this from their root, a standing one's are over it
	inline constexpr float STEP = 5.0f;
	inline constexpr float OFF_SEAT = 20.0f;  // its hips further than this from its place: it is not on it, and not drawn
	inline constexpr float EDGE = 40.0f;      // hips stay this far inside the cart's ends
	inline constexpr float AHEAD = 20.0f;     // hips further than this before ours: in our view as the cart drives

	[[nodiscard]] inline bool Sits(const Vec& a_hips) { return std::hypot(a_hips.x, a_hips.y) >= FROM_ROOT; }

	// Where a figure's root goes in the cart's frame, turned about the cart's height by turn (radians), and its hips then.
	struct Seat
	{
		Vec   offset;
		float turn = 0.0f;
		Vec   hips;
		bool  operator==(const Seat&) const = default;
	};

	[[nodiscard]] inline Vec Turned(const Vec& a_at, float a_turn)
	{
		const float c = std::cos(a_turn), s = std::sin(a_turn);
		return { a_at.x * c - a_at.y * s, a_at.x * s + a_at.y * c, a_at.z };
	}

	// A free place for one who sits with their hips at a_own (which is our player's own seat: the same pose) beside those at
	// a_taken: on our player's bench, or on the one across facing back. At most a seat past the last who sits on that bench,
	// inside the cart (a_from to a_to along it, driving toward a_to). First one that leaves the view ahead free, then the one with the
	// most room to everybody, then the nearest to our player. None: the cart is full, and the friend is not shown.
	[[nodiscard]] inline std::optional<Seat> FreeSeat(const Vec& a_own, std::span<const Vec> a_taken, float a_from, float a_to)
	{
		std::optional<Seat> best;
		std::tuple<bool, float, float> bestRank;
		for (const bool across : { false, true }) {
			const float side = across ? -a_own.x : a_own.x;
			float       low = a_own.y, high = a_own.y;
			bool        used = !across;
			for (const auto& at : a_taken) {
				if (std::abs(at.x - side) <= BENCH) {
					low = used ? (std::min)(low, at.y) : at.y;
					high = used ? (std::max)(high, at.y) : at.y;
					used = true;
				}
			}
			if (!used) {
				continue;  // nobody sits there: no bench is known of
			}
			const int steps = static_cast<int>((high - low + 2.0f * SEAT) / STEP + 0.5f);
			for (int i = 0; i <= steps; ++i) {
				const Vec  hips{ side, low - SEAT + STEP * static_cast<float>(i), a_own.z };
				const auto tooNear = [&](const Vec& a_at) { return Flat(hips, a_at) < SEAT - 0.01f; };
				if (hips.y < a_from + EDGE || hips.y > a_to - EDGE || tooNear(a_own) || std::ranges::any_of(a_taken, tooNear)) {
					continue;
				}
				const float away = Flat(hips, a_own);
				float       room = away;
				for (const auto& at : a_taken) {
					room = (std::min)(room, Flat(hips, at));
				}
				if (const std::tuple rank{ hips.y > a_own.y + AHEAD, -room, away }; !best || rank < bestRank) {
					const float turn = across ? 3.14159265f : 0.0f;
					const auto  own = Turned(a_own, turn);
					best = Seat{ { hips.x - own.x, hips.y - own.y, 0.0f }, turn, hips };
					bestRank = rank;
				}
			}
		}
		return best;
	}
}
