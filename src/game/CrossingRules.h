#pragma once

#include "game/BringRules.h"
#include "game/GoRules.h"
#include "game/PexRead.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A quest that takes its player to a place no road leads to (docs/DESIGN.md, "A quest's crossing"), free of the game
// (tests/CrossingTests.cpp); the game's side is src/game/Crossings.cpp.
//
// "Rise in the East" sails to Japhet's Folly by a function of the quest's own script, which a talk calls: it moves the player
// there, switches the ship and the people there on, and sets a stage; another brings them home. A friend's stage is made here
// without that function, so the island stayed empty here and nobody could follow. So such a function is found by what it does
// (ShapesOf); a friend's stage has it run here once for the world, with our player and theirs left where they are; and our
// player may cross by themselves, there while one of the group is there, and home whenever the quest does not bring them.
//
// The way home is the part that must never fail: whoever it is refused to for good is stuck (WayHome, Refuse).
namespace CrossingRules
{
	using Seconds = std::chrono::duration<double>;
	using GoRules::Place;

	// ---- found by its shape ----

	// A function of a quest's own script that moves the player to a marker it holds and sets a stage of its own quest.
	struct Shape
	{
		std::string              function;
		std::uint16_t            stage = 0;
		std::string              marker;    // the variable that holds where it puts the player
		std::vector<std::string> switches;  // the variables of what it switches on
		std::vector<std::string> along;     // ... of whom else it moves: the way home is the talk of one of these

		friend bool operator==(const Shape&, const Shape&) = default;
	};

	[[nodiscard]] inline bool Named(std::string_view a_name, std::initializer_list<std::string_view> a_names)
	{
		return std::ranges::any_of(a_names, [&](std::string_view a_one) { return PexRead::Same(a_one, a_name); });
	}

	[[nodiscard]] inline std::optional<Shape> ShapeOf(const PexRead::Function& a_function)
	{
		// a stage's own fragment is the engine's to run, and what it moves is asked about there (StageMoves.h); an event is the game's
		if (!a_function.params.empty() || !a_function.state.empty() || PexRead::Starts(a_function.name, "Fragment_") ||
			Named(a_function.name, { "OnInit", "OnUpdate", "OnUpdateGameTime", "OnReset", "OnPlayerLoadGame" })) {
			return std::nullopt;
		}
		std::set<std::string>              player;  // what holds the player now
		std::map<std::string, std::string> from;    // what holds a variable's reference now, and which variable's
		const auto put = [&](const std::string& a_to, bool a_player, const std::string& a_from) {
			const auto to = PexRead::Lowered(a_to);
			player.erase(to);
			from.erase(to);
			if (a_player) {
				player.insert(to);
			} else if (!a_from.empty()) {
				from[to] = a_from;
			}
		};
		const auto is = [&](const std::string& a_what) { return player.contains(PexRead::Lowered(a_what)); };
		const auto source = [&](const std::string& a_what) {
			const auto it = from.find(PexRead::Lowered(a_what));
			return it != from.end() ? it->second : a_what.starts_with("::") && !PexRead::Starts(a_what, "::temp") && !PexRead::Same(a_what, "::nonevar") ? a_what : std::string{};
		};
		Shape out{ .function = a_function.name };
		int   moves = 0;
		int   stages = 0;
		for (const auto& i : a_function.code) {
			if (i.op == PexRead::kCallStatic && i.args.size() >= 3) {
				put(i.args[2], Named(i.args[0], { "Game" }) && Named(i.args[1], { "GetPlayer" }), {});
			} else if ((i.op == PexRead::kAssign || i.op == PexRead::kCast) && i.args.size() >= 2) {
				put(i.args[0], is(i.args[1]), source(i.args[1]));
			} else if (i.op == PexRead::kCallMethod && i.args.size() >= 3) {
				const auto& on = i.args[1];
				if (Named(i.args[0], { "MoveTo" }) && is(on)) {
					++moves;
					out.marker = i.args.size() > 3 ? source(i.args[3]) : std::string{};
				} else if (Named(i.args[0], { "MoveTo" })) {
					if (auto who = source(on); !who.empty() && std::ranges::find(out.along, who) == out.along.end()) {
						out.along.push_back(std::move(who));
					}
				} else if (Named(i.args[0], { "Enable", "EnableNoWait" }) && !is(on)) {
					if (auto what = source(on); !what.empty()) {
						out.switches.push_back(std::move(what));
					}
				} else if (Named(i.args[0], { "SetStage", "SetCurrentStageID" }) && Named(on, { "self" })) {
					++stages;
					const auto stage = i.numbers.size() > 3 ? i.numbers[3] : -1;
					out.stage = stage > 0 && stage <= 0xFFFF ? static_cast<std::uint16_t>(stage) : 0;
				}
				put(i.args[2], false, Named(i.args[0], { "GetReference", "GetRef", "GetActorReference", "GetActorRef" }) ? source(on) : std::string{});
			}
		}
		return moves == 1 && stages == 1 && out.stage != 0 && !out.marker.empty() ? std::optional{ std::move(out) } : std::nullopt;
	}

	[[nodiscard]] inline std::vector<Shape> ShapesOf(const PexRead::Script& a_script)
	{
		std::vector<Shape> out;
		for (const auto& function : a_script.functions) {
			if (auto one = ShapeOf(function)) {
				out.push_back(std::move(*one));
			}
		}
		std::ranges::sort(out, {}, &Shape::stage);
		return out;
	}

	// ---- what is known of each ----

	struct Spot
	{
		Place place;
		float x = 0.0f, y = 0.0f, z = 0.0f;
		float heading = 0.0f;

		[[nodiscard]] bool Known() const { return place != Place{}; }
		friend bool        operator==(const Spot&, const Spot&) = default;
	};

	enum class Part : std::uint8_t
	{
		kNone,  // its stage was never set
		kOwed,  // a friend's stage: the function is to run here for the world
		kRun,   // it ran here, for the world or for our own player
	};

	struct Leg
	{
		std::uint16_t stage = 0;
		Part          part = Part::kNone;
		bool          known = false;  // its script was read: what is below
		bool          away = false;   // where it leads has no way out
		std::uint32_t marker = 0;
		Spot          at;             // where the marker stands, kept for the day it is gone
		std::string   function;

		friend bool operator==(const Leg&, const Leg&) = default;
	};

	struct Crossing
	{
		std::uint32_t    quest = 0;
		std::vector<Leg> legs;            // by stage
		bool             sailed = false;  // our own player went there by the quest itself, which is to bring them home
		Spot             back;            // where our player stood as they left

		friend bool operator==(const Crossing&, const Crossing&) = default;

		[[nodiscard]] const Leg* Out() const
		{
			const auto it = std::ranges::find_if(legs, [](const Leg& a_one) { return a_one.known && a_one.away; });
			return it != legs.end() ? &*it : nullptr;
		}
		[[nodiscard]] const Leg* Home() const
		{
			const auto out = Out();
			const auto it = out ? std::ranges::find_if(legs, [&](const Leg& a_one) { return a_one.known && !a_one.away && a_one.stage > out->stage; }) : legs.end();
			return it != legs.end() ? &*it : nullptr;
		}
	};

	// ---- who may cross ----

	struct Now
	{
		bool there = false;       // our player is where it leads, or in a place that only leads back there
		bool groupThere = false;  // ... another of the session's players is
		bool runs = false;        // the quest runs here
		bool homeDone = false;    // the stage of its way home is done here
		bool carried = false;     // one whom its way home takes along, and who is none of our player's own, is there and alive
	};

	// There: once the world has its ship, as long as one of the group is there and the quest has not brought them home.
	[[nodiscard]] inline bool MayGo(const Crossing& a_one, const Now& a_now)
	{
		const auto out = a_one.Out();
		return out && out->part == Part::kRun && !a_now.there && a_now.groupThere && !a_now.homeDone;
	}

	// Home: whenever our player is there, but for one whom the quest took there and can still bring home: it runs, and whoever sails is
	// there to be talked to.
	[[nodiscard]] inline bool MayLeave(const Crossing& a_one, const Now& a_now)
	{
		return a_one.Out() && a_now.there && (!a_one.sailed || !a_now.runs || a_now.homeDone || !a_now.carried);
	}
	inline constexpr Seconds CARRIER_LATE{ 60.0 };  // whoever sails comes a little after our player: gone for this long is gone

	// Whether a quest's scripts are read: each that runs here, and all there are for a player found where there is no way out. They may
	// have been brought there with the quest never begun in their world.
	[[nodiscard]] constexpr bool MustRead(bool a_runs, bool a_shutIn) { return a_runs || a_shutIn; }

	// Who comes along with our player: on the way home everybody of theirs who is there, one told to wait too, as nobody could fetch
	// them later; on the way there not one who was told to wait.
	[[nodiscard]] constexpr bool ComesAlong(bool a_home, bool a_waits) { return a_home || !a_waits; }

	// Where the way home leads, the first that this game has: the quest's marker where it stands now, where it stood, where our
	// player left from, any place they know that has a way out (a_any). a_has: whether this game has that place.
	[[nodiscard]] inline std::optional<Spot> WayHome(const Crossing& a_one, const std::optional<Spot>& a_marker, const std::optional<Spot>& a_any,
		const std::function<bool(const Place&)>& a_has)
	{
		const auto home = a_one.Home();
		for (const auto& spot : { a_marker.value_or(Spot{}), home ? home->at : Spot{}, a_one.back, a_any.value_or(Spot{}) }) {
			if (spot.Known() && a_has(spot.place)) {
				return spot;
			}
		}
		return std::nullopt;
	}

	// What may keep our player there for a while never does for good.
	inline constexpr Seconds KEPT_MOST{ 120.0 };
	inline constexpr float   REACH = 2048.0f;  // an enemy farther off than this does not hold them

	struct Kept
	{
		bool    enemyNear = false;  // one who fights our player is within REACH
		Seconds fight{ 0 };         // how long our player has been in combat without a break
		Seconds held{ 0 };          // ... without their controls, or on their way into or out of a seat
	};

	// Whether the way home is refused, and why. By Bring's rule, but a fight counts only while an enemy is near and for
	// KEPT_MOST at most, and so do controls taken away and a seat. What they carry does not count.
	[[nodiscard]] constexpr BringRules::Answer Refuse(BringRules::State a_state, const Kept& a_kept)
	{
		if (!a_kept.enemyNear || a_kept.fight >= KEPT_MOST) {
			a_state.combat = false;
		}
		if (a_kept.held >= KEPT_MOST) {
			a_state.controlsOff = false;
			a_state.seating = false;
		}
		a_state.tooEarly = false;
		return BringRules::Refuse(a_state);
	}

	// ---- the landings: a quest that carries its player on a dragon's back ----

	// The ride ends where no road leads, and the quest moves its rider alone: by the flight itself, or by the stage's own fragment,
	// which is made only for who stood near. So a friend's stage opens the same question and the same row, and the place is a
	// marker of the game's own. Nothing has to run for the world: the stages do that.
	struct Landing
	{
		std::string_view quest;
		std::uint16_t    stage = 0;   // they have landed
		std::uint16_t    before = 0;  // a quest short of this one stands far behind it in the story
		std::uint16_t    over = 0;    // nothing of it goes on there any more
		std::string_view plugin;
		std::uint32_t    marker = 0;
		float            within = 0.0f;  // so far about the marker is there; 0: its whole world, and what only leads back to it
		bool             home = false;   // the menu leads home; else the quest does, for whoever is there
	};
	inline constexpr std::array LANDINGS{
		// Odahviing's flight. The marker 60 puts its rider at. Nothing leads out but the portal at its end
		Landing{ "MQ303", 60, 40, 300, "Skyrim.esm", 0x0004DE49, 0.0f, true },
		// The ride to Miraak. The marker by the temple where the game itself puts a player who opens his book again in the middle of
		// the fight (DLC2MQ06's own property for that): the rest of that world is other books'. His book leads home
		Landing{ "DLC2MQ06", 350, 300, 600, "Dragonborn.esm", 0x0001FEB5, 9000.0f, false },
	};

	[[nodiscard]] constexpr const Landing* LandingOf(std::string_view a_quest)
	{
		for (const auto& one : LANDINGS) {
			if (PexRead::Same(one.quest, a_quest)) {
				return &one;
			}
		}
		return nullptr;
	}

	struct LandNow
	{
		bool there = false;       // our player is
		bool groupThere = false;  // another of the session's players is
		bool offered = false;     // a friend was heard to land, in this world
		bool reached = false;     // the landing is done here, or the quest is past it
		bool runs = false;
		bool over = false;
		bool brought = false;     // our player came by a move of the mod's, or was taken along by a friend's stage
	};

	// There: to a friend; and alone too while their own quest goes on there, as nothing else would ever take them there again.
	[[nodiscard]] constexpr bool MayGo(const Landing& a_one, const LandNow& a_now)
	{
		if (a_now.there || a_now.over) {
			return false;
		}
		return (a_now.groupThere && (a_one.within == 0.0f || a_now.offered || a_now.reached)) || (a_now.reached && a_now.runs);
	}
	// Home: whoever did not fly there by themselves, whatever the quest and the session do; and those too once it is over.
	[[nodiscard]] constexpr bool MayLeave(const Landing& a_one, const LandNow& a_now)
	{
		return a_one.home && a_now.there && (a_now.brought || !a_now.runs || a_now.over);
	}

	// Our player's followers who stayed behind as the mod moved them there. One who was not told to wait is never dismissed by the
	// follower quest for being far (only a waiting one's three days are counted), but nothing of the game brings them from
	// anywhere either, and no way home but the menu's puts our player back where they stood. So they are kept in the co-save,
	// and fetched once our player is anywhere with a way out.
	enum class Left : std::uint8_t
	{
		kKeep,    // not now
		kFetch,
		kForget,  // here already, or no longer to be fetched
	};
	inline constexpr Seconds FETCH_AFTER{ 5.0 };

	struct LeftNow
	{
		bool ours = false;      // alive, enabled, and our player's follower still
		bool friends = false;   // a friend has the same one now: ours waits, and follows again once they let go
		bool waits = false;     // told to wait since
		bool here = false;      // loaded, in our player's place
		bool out = false;       // our player is where a way leads out, and at none of the landings, for FETCH_AFTER
		bool free = false;      // ... up, on foot, in no fight, talk or menu
	};

	[[nodiscard]] constexpr Left OfLeft(const LeftNow& a_now)
	{
		if (!a_now.out) {
			return Left::kKeep;
		}
		if (!a_now.ours) {
			return Left::kForget;
		}
		if (a_now.friends) {
			return Left::kKeep;
		}
		if (a_now.waits || a_now.here) {
			return Left::kForget;
		}
		return a_now.free ? Left::kFetch : Left::kKeep;
	}

	// ---- the offer ----

	inline constexpr float   OFFER_NEAR = 3000.0f;
	inline constexpr Seconds OFFER_WAITS{ 60.0 };

	enum class Offer : std::uint8_t
	{
		kWait,
		kAsk,   // a question
		kTell,  // a line on the screen
	};

	// a_near: our player stands by where the friend left from. a_busy: a fight, a talk, a menu.
	[[nodiscard]] constexpr Offer Offers(bool a_near, bool a_busy, Seconds a_waited)
	{
		return !a_near ? Offer::kTell : !a_busy ? Offer::kAsk : a_waited >= OFFER_WAITS ? Offer::kTell : Offer::kWait;
	}

	[[nodiscard]] inline bool Near(const Spot& a_ours, const Spot& a_theirs)
	{
		const float x = a_ours.x - a_theirs.x, y = a_ours.y - a_theirs.y, z = a_ours.z - a_theirs.z;
		return a_ours.Known() && a_ours.place == a_theirs.place && x * x + y * y + z * z <= OFFER_NEAR * OFFER_NEAR;
	}

	// Where each friend stood last before the place they are in now: the quest moves its player first and sets the stage after.
	class Leavings
	{
	public:
		void Look(std::uint32_t a_player, const Spot& a_at)
		{
			if (!a_at.Known()) {
				return;
			}
			auto& one = players[a_player];
			if (one.first.Known() && one.first.place != a_at.place) {
				one.second = one.first;
			}
			one.first = a_at;
		}
		// Before a_there: where they stand, unless they are there already.
		[[nodiscard]] Spot Before(std::uint32_t a_player, const Place& a_there) const
		{
			const auto it = players.find(a_player);
			return it == players.end() ? Spot{} : it->second.first.place == a_there ? it->second.second : it->second.first;
		}
		void Clear() { players.clear(); }

	private:
		std::map<std::uint32_t, std::pair<Spot, Spot>> players;
	};

	// ---- what a run for the world may move ----

	enum class Move : std::uint8_t
	{
		kMade,
		kNever,  // our player, or one of theirs
		kLater,  // who is in a fight: once it is over
	};
	[[nodiscard]] constexpr Move MayMove(bool a_player, bool a_teammate, bool a_fights)
	{
		return a_player || a_teammate ? Move::kNever : a_fights ? Move::kLater : Move::kMade;
	}

	// ---- the world's record ----

	class Book
	{
	public:
		static constexpr std::size_t MOST = 64;
		static constexpr std::size_t MOST_LEFT = 32;
		static constexpr std::size_t MOST_LEGS = 8;
		static constexpr std::size_t MOST_NAME = 128;

		[[nodiscard]] const std::map<std::uint32_t, Crossing>& All() const { return all; }
		[[nodiscard]] const Crossing* Find(std::uint32_t a_quest) const
		{
			const auto it = all.find(a_quest);
			return it != all.end() ? &it->second : nullptr;
		}

		// A friend's stage is made here. Until its script is read it may be any stage.
		void Made(std::uint32_t a_quest, std::uint16_t a_stage)
		{
			if (const auto leg = LegOf(a_quest, a_stage); leg && leg->part == Part::kNone) {
				leg->part = Part::kOwed;
			}
		}
		// Our own player's run of it moved them and set the stage. a_from: where they stood.
		void Ours(std::uint32_t a_quest, std::uint16_t a_stage, const Spot& a_from)
		{
			if (const auto leg = LegOf(a_quest, a_stage)) {
				leg->part = Part::kRun;
				own[a_quest][a_stage] = a_from;
				Settle(a_quest);
			}
		}
		// Its scripts were read, and these are all its legs: whatever else was noted is none.
		void Learned(std::uint32_t a_quest, const std::vector<Leg>& a_legs)
		{
			const auto it = all.find(a_quest);
			if (a_legs.empty()) {
				if (it != all.end() && std::ranges::none_of(it->second.legs, &Leg::known)) {
					all.erase(it);  // one that was known stays: its plugin's script may be gone, and our player there
				}
				own.erase(a_quest);
				return;
			}
			if (it == all.end() && all.size() >= MOST) {
				return;
			}
			auto& one = all[a_quest];
			one.quest = a_quest;
			std::vector<Leg> legs;
			for (const auto& read : a_legs) {
				if (legs.size() == MOST_LEGS) {
					break;
				}
				auto       leg = read;
				const auto had = std::ranges::find(one.legs, read.stage, &Leg::stage);
				leg.known = true;
				leg.part = had != one.legs.end() ? had->part : Part::kNone;
				if (had != one.legs.end() && had->known && !leg.at.Known()) {  // the marker is gone meanwhile
					leg.at = had->at;
					leg.away = had->away;
					leg.marker = had->marker;
				}
				legs.push_back(std::move(leg));
			}
			std::ranges::sort(legs, {}, &Leg::stage);
			one.legs = std::move(legs);
			Settle(a_quest);
		}
		// A world that got its stages from a version that did not do this: a_done(stage), and a_off(stage): all that its function
		// switches on is off still. From the first such leg on, every later one that is done is owed too. No sign: nothing.
		void Older(std::uint32_t a_quest, const std::function<bool(std::uint16_t)>& a_done, const std::function<bool(std::uint16_t)>& a_off)
		{
			const auto it = all.find(a_quest);
			if (it == all.end()) {
				return;
			}
			bool owed = false;
			for (auto& leg : it->second.legs) {
				if (leg.known && leg.part == Part::kNone && a_done(leg.stage) && (owed || a_off(leg.stage))) {
					leg.part = Part::kOwed;
					owed = true;
				}
			}
		}

		// The next to be run for the world, each quest's in the order of its stages.
		[[nodiscard]] std::optional<std::pair<std::uint32_t, Leg>> Next() const
		{
			for (const auto& [quest, one] : all) {
				const auto leg = std::ranges::find(one.legs, Part::kOwed, &Leg::part);
				if (leg != one.legs.end() && leg->known && one.Out()) {  // only a quest that takes its player where there is no way out
					return std::pair{ quest, *leg };
				}
			}
			return std::nullopt;
		}
		void Ran(std::uint32_t a_quest, std::uint16_t a_stage)
		{
			if (const auto it = all.find(a_quest); it != all.end()) {
				for (auto& leg : it->second.legs) {
					if (leg.stage == a_stage) {
						leg.part = Part::kRun;
					}
				}
			}
		}
		// Whether a run that begins with that function is ours for the world: the game itself comes to it from a talk only.
		[[nodiscard]] bool IsLeg(std::uint32_t a_quest, std::string_view a_function) const
		{
			const auto one = Find(a_quest);
			return one && !a_function.empty() && std::ranges::any_of(one->legs, [&](const Leg& a_leg) { return a_leg.known && PexRead::Same(a_leg.function, a_function); });
		}

		// A landing (LANDINGS): the one leg of its quest, with nothing to run.
		void Land(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_marker, const Spot& a_at)
		{
			if (!a_at.Known() || (!all.contains(a_quest) && all.size() >= MOST)) {
				return;
			}
			auto& one = all[a_quest];
			one.quest = a_quest;
			one.legs = { Leg{ .stage = a_stage, .part = Part::kRun, .known = true, .away = true, .marker = a_marker, .at = a_at } };
		}

		// Our player crosses by themselves.
		void Went(std::uint32_t a_quest, const Spot& a_from)
		{
			if (const auto it = all.find(a_quest); it != all.end()) {
				it->second.back = a_from;
				it->second.sailed = false;
			}
		}

		// Followers of our player's who stayed behind (OfLeft), by the reference's id.
		void Leave(const std::set<std::uint32_t>& a_who)
		{
			for (const auto id : a_who) {
				if (id != 0 && left.size() < MOST_LEFT) {
					left.insert(id);
				}
			}
		}
		void                                         Settled(std::uint32_t a_who) { left.erase(a_who); }
		[[nodiscard]] const std::set<std::uint32_t>& LeftBehind() const { return left; }

		void Clear()
		{
			all.clear();
			own.clear();
			left.clear();
		}

		// ---- the co-save: numbers of four bytes, the lowest first ----

		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint8_t> out;
			const auto                put = [&](std::uint32_t a_n) {
                for (int i = 0; i < 4; ++i) {
                    out.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
                }
			};
			const auto spot = [&](const Spot& a_spot) {
				put(a_spot.place.cell);
				put(a_spot.place.world);
				for (const float f : { a_spot.x, a_spot.y, a_spot.z, a_spot.heading }) {
					put(std::bit_cast<std::uint32_t>(f));
				}
			};
			put(static_cast<std::uint32_t>(all.size()));
			for (const auto& [quest, one] : all) {
				put(quest);
				put(one.sailed ? 1 : 0);
				spot(one.back);
				put(static_cast<std::uint32_t>(one.legs.size()));
				for (const auto& leg : one.legs) {
					put(leg.stage);
					put(static_cast<std::uint32_t>(leg.part) | (leg.known ? 0x100u : 0u) | (leg.away ? 0x200u : 0u));
					put(leg.marker);
					spot(leg.at);
					const auto length = (std::min)(leg.function.size(), MOST_NAME);
					put(static_cast<std::uint32_t>(length));
					out.insert(out.end(), leg.function.begin(), leg.function.begin() + static_cast<std::ptrdiff_t>(length));
				}
			}
			if (!left.empty()) {  // after all else, and only when there are any: an older version stops before it
				put(static_cast<std::uint32_t>(left.size()));
				for (const auto who : left) {
					put(who);
				}
			}
			return out;
		}

		// a_now: a saved form id as it is now, 0 for one that is gone. False: not whole, and the book is empty.
		[[nodiscard]] bool Load(const std::vector<std::uint8_t>& a_bytes, const std::function<std::uint32_t(std::uint32_t)>& a_now)
		{
			Clear();
			std::size_t at = 0;
			bool        whole = true;
			const auto  get = [&]() -> std::uint32_t {
                if (a_bytes.size() - at < 4) {
                    whole = false;
                    return 0;
                }
                std::uint32_t n = 0;
                for (int i = 0; i < 4; ++i) {
                    n |= static_cast<std::uint32_t>(a_bytes[at++]) << (8 * i);
                }
                return n;
			};
			const auto id = [&](std::uint32_t a_saved) { return a_saved != 0 ? a_now(a_saved) : 0u; };
			const auto spot = [&] {
				Spot out;
				out.place.cell = id(get());
				out.place.world = id(get());
				for (float* f : { &out.x, &out.y, &out.z, &out.heading }) {
					*f = std::bit_cast<float>(get());
				}
				const auto sane = [](float a_f) { return a_f > -1.0e7f && a_f < 1.0e7f; };  // false for no number too
				return sane(out.x) && sane(out.y) && sane(out.z) && sane(out.heading) ? out : Spot{};
			};
			std::map<std::uint32_t, Crossing> read;
			const auto                        count = get();
			whole = whole && count <= MOST;
			for (std::uint32_t i = 0; whole && i < count; ++i) {
				Crossing one;
				one.quest = id(get());
				one.sailed = get() != 0;
				one.back = spot();
				const auto legs = get();
				whole = whole && legs <= MOST_LEGS;
				for (std::uint32_t k = 0; whole && k < legs; ++k) {
					Leg leg;
					leg.stage = static_cast<std::uint16_t>(get());
					const auto flags = get();
					leg.part = (flags & 0xFF) <= static_cast<std::uint32_t>(Part::kRun) ? static_cast<Part>(flags & 0xFF) : Part::kNone;
					leg.known = (flags & 0x100) != 0;
					leg.away = (flags & 0x200) != 0;
					leg.marker = id(get());
					leg.at = spot();
					const auto length = get();
					whole = whole && length <= MOST_NAME && a_bytes.size() - at >= length;
					if (whole) {
						leg.function.assign(a_bytes.begin() + static_cast<std::ptrdiff_t>(at), a_bytes.begin() + static_cast<std::ptrdiff_t>(at + length));
						at += length;
						one.legs.push_back(std::move(leg));
					}
				}
				if (whole && one.quest != 0) {
					read[one.quest] = std::move(one);
				}
			}
			std::set<std::uint32_t> behind;
			if (whole && at < a_bytes.size()) {
				const auto many = get();
				whole = whole && many <= MOST_LEFT;
				for (std::uint32_t i = 0; whole && i < many; ++i) {
					behind.insert(id(get()));
				}
				behind.erase(0);
			}
			if (whole) {
				all = std::move(read);
				left = std::move(behind);
			}
			return whole;
		}

	private:
		Leg* LegOf(std::uint32_t a_quest, std::uint16_t a_stage)
		{
			if (a_stage == 0 || (!all.contains(a_quest) && all.size() >= MOST)) {
				return nullptr;
			}
			auto& one = all[a_quest];
			one.quest = a_quest;
			if (const auto it = std::ranges::find(one.legs, a_stage, &Leg::stage); it != one.legs.end()) {
				return &*it;
			}
			if (std::ranges::any_of(one.legs, &Leg::known) || one.legs.size() >= MOST_LEGS) {
				return nullptr;  // its legs are known, and this is none
			}
			const auto where = std::ranges::upper_bound(one.legs, a_stage, {}, &Leg::stage);
			return &*one.legs.insert(where, Leg{ .stage = a_stage });
		}
		// Which of our own player's runs took them there, now that it is known which leg leads there.
		void Settle(std::uint32_t a_quest)
		{
			const auto runs = own.find(a_quest);
			auto&      one = all[a_quest];
			if (runs == own.end() || std::ranges::none_of(one.legs, &Leg::known)) {
				return;
			}
			for (const auto& [stage, from] : runs->second) {
				const auto leg = std::ranges::find(one.legs, stage, &Leg::stage);
				if (leg != one.legs.end()) {
					one.sailed = leg->away;
					if (leg->away) {
						one.back = from;
					}
				}
			}
			own.erase(runs);
		}

		std::set<std::uint32_t>                                left;
		std::map<std::uint32_t, Crossing>                      all;
		std::map<std::uint32_t, std::map<std::uint16_t, Spot>> own;  // our own player's runs, until the scripts are read
	};
}
