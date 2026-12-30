#include "Test.h"

#include "FormIds.h"
#include "Protocol.h"
#include "game/CopyBack.h"
#include "game/HorseRules.h"
#include "game/LootRules.h"
#include "game/NpcRules.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

// NpcRules::WhatToPlace against the code it was taken from (src/game/NpcPlaceOld.inl, its text as it was), over every
// combination of what is asked. The names that code uses for the game stand here for one made-up moment.

using namespace std::chrono_literals;

namespace
{
	namespace Moment
	{
		using Clock = std::chrono::steady_clock;
		using Key = ::Protocol::NpcKey;

		// Where something is, as far as the old code asks.
		struct Place
		{
			bool                 overLoaded = false;
			std::optional<float> from;
		};
		namespace Protocol
		{
			using PlayerState = Place;
		}
		namespace StateBuffer
		{
			struct Sampled
			{
				Place state;
			};
		}
		struct Actor
		{
			bool               dead = false;
			[[nodiscard]] bool IsDead() const { return dead; }
		};
		struct Copy
		{
			struct Snapshot
			{
				Clock::time_point stamp;
			};
			struct Buffer
			{
				struct
				{
					std::optional<Snapshot> last;
					[[nodiscard]] bool      empty() const { return !last; }
					[[nodiscard]] Snapshot  back() const { return *last; }
				} snapshots;
			} buffer;
			std::uint32_t                    base = 0;
			std::uint32_t                    leftId = 0;
			std::optional<Clock::time_point> comesSince;
			std::optional<Place>             bodyAt;
			Clock::time_point                placeAfter;
			Clock::time_point                placedAt;
			bool                             bodyBack = false;
			bool                             takenUp = false;
		};
		struct Showing
		{
			Actor*         actor = nullptr;
			NpcRules::Ours ours;
			bool           changed = false;
		};
		struct Work
		{
			Key           key;
			bool          place = false;
			bool          body = false;
			std::uint32_t base = 0;
			Place         at;
		};
		struct DueWork
		{
			std::vector<Work> work;
			std::size_t       placing = 0;
		};

		constexpr std::uint32_t LEFT = 0xFF000900;  // the copy that left with its cell

		bool scriptsHooked = false;
		bool baseIsNpc = false;

		struct Told
		{
			bool               dead = false;
			[[nodiscard]] bool RunnerDead() const { return dead; }
		};
		struct
		{
			std::optional<std::pair<Key, Told>>       one;
			[[nodiscard]] const std::pair<Key, Told>* find(const Key&) const { return one ? &*one : nullptr; }
			[[nodiscard]] const std::pair<Key, Told>* end() const { return nullptr; }
		} health;
		struct
		{
			bool               has = false;
			[[nodiscard]] bool contains(const Key&) const { return has; }
		} theirMade;
		namespace RemotePlayers
		{
			bool IsPutBy(std::uint32_t a_id) { return a_id == LEFT; }
		}
		namespace RE
		{
			struct TESNPC
			{};
			struct TESForm
			{
				template <class T = TESForm>
				static const T* LookupByID(std::uint32_t a_id)
				{
					static const T form{};
					return a_id == LEFT || baseIsNpc ? &form : nullptr;
				}
			};
		}
		bool                 OverLoadedCell(const Place& a_at) { return a_at.overLoaded; }
		std::optional<float> FromUs(const std::optional<Place>& a_at, const std::optional<Place>&) { return a_at ? a_at->from : std::nullopt; }

#include "game/NpcPlaceOld.inl"
	}

	using NpcRules::Mode;
	using NpcRules::PlaceFacts;
	using NpcRules::Placing;
	using HorseRules::CopyIs;

	// All that is asked, before anything is concluded from it.
	struct World
	{
		CopyIs     horseIs = CopyIs::kShown;
		bool       runnerDead = false;
		bool       toldAlive = false;  // its runner's word is here and says it lives (else there is none)
		bool       dead = false;       // the actor that shows it
		bool       theirs = false;     // a friend's game made it
		PlaceFacts facts;              // want and bodyLies are worked out (Complete)
	};

	void Complete(World& a_world)
	{
		auto& f = a_world.facts;
		f.want = a_world.horseIs == CopyIs::kShown && NpcRules::PlacesLiving(f.mode == Mode::kMirror && f.hasBase, f.bodyOwed, a_world.runnerDead);
		f.horseHeld = a_world.horseIs == CopyIs::kHeld;
		f.bodyLies = f.here && a_world.dead && a_world.theirs;
	}

	Placing Before(const World& a_world)
	{
		using namespace Moment;
		const auto& f = a_world.facts;
		const auto  now = Clock::time_point{ 1h };
		const Key   key{ f.loadOrder ? 0x00012345u : 0xFF000801u, f.spawn ? 1u : 0u };
		scriptsHooked = f.scriptsHooked;
		baseIsNpc = f.made;
		health.one.reset();
		if (a_world.runnerDead || a_world.toldAlive) {
			health.one.emplace(key, Told{ a_world.runnerDead });
		}
		theirMade.has = a_world.theirs;
		Actor actor{ a_world.dead };
		Copy  copy;
		copy.base = f.hasBase ? 0x00013000 : 0;
		copy.leftId = f.comesBack ? LEFT : 0;
		copy.placeAfter = f.mayPlace ? now : now + 1ms;
		copy.placedAt = now - f.placedFor;
		copy.bodyBack = f.bodyBack;
		copy.takenUp = f.takenUp;
		if (f.bodyOwed) {
			copy.bodyAt = Place{ f.bodyOverLoaded, f.bodyFrom };
		}
		if (f.sinceState) {
			copy.buffer.snapshots.last = Copy::Snapshot{ now - *f.sinceState };
		}
		const Showing showing{ f.here ? &actor : nullptr, { .coming = f.oursComing }, f.changed };
		const std::optional<StateBuffer::Sampled> sample = StateBuffer::Sampled{ Place{ f.overLoaded, 0.0f } };
		const std::optional<Place> here = Place{};
		LootRules::SpawnBook::Cut cutShort;
		cutShort.all = f.cutShort;
		return OldPlaces::Answer(key, copy, sample, a_world.horseIs, f.mode, f.keepBody, now, here, cutShort, showing, f.placing);
	}

	// A rule that is blind to one fact, and what it then says wrongly. Each has to be caught by the comparison: else the
	// combinations below never let that fact decide.
	struct Blind
	{
		const char* to;
		void (*alter)(PlaceFacts&);
		Placing says;
		bool    caught = false;
	};
	std::vector<Blind> Blinds()
	{
		using F = PlaceFacts;
		return {
			{ "want", [](F& f) { f.want = true; }, Placing::kPlace },
			{ "here", [](F& f) { f.here = false; }, Placing::kPlace },
			{ "mayPlace", [](F& f) { f.mayPlace = true; }, Placing::kPlace },
			{ "spawn", [](F& f) { f.spawn = true; }, Placing::kPlace },
			{ "loadOrder", [](F& f) { f.loadOrder = false; }, Placing::kPlace },
			{ "comesBack", [](F& f) { f.comesBack = false; }, Placing::kPlace },
			{ "made", [](F& f) { f.made = true; }, Placing::kPlace },
			{ "changed", [](F& f) { f.changed = false; }, Placing::kPlace },
			{ "oursComing", [](F& f) { f.oursComing = false; }, Placing::kPlace },
			{ "placing", [](F& f) { f.placing = 0; }, Placing::kPlace },
			{ "scriptsHooked", [](F& f) { f.scriptsHooked = true; }, Placing::kPlace },
			{ "overLoaded", [](F& f) { f.overLoaded = true; }, Placing::kPlace },

			{ "want", [](F& f) { f.want = false; }, Placing::kPlaceBody },
			{ "here", [](F& f) { f.here = false; }, Placing::kPlaceBody },
			{ "bodyOwed", [](F& f) { f.bodyOwed = true; }, Placing::kPlaceBody },
			{ "cutShort", [](F& f) { f.cutShort = false; }, Placing::kPlaceBody },
			{ "hasBase", [](F& f) { f.hasBase = true; }, Placing::kPlaceBody },
			{ "changed", [](F& f) { f.changed = false; }, Placing::kPlaceBody },
			{ "oursComing", [](F& f) { f.oursComing = false; }, Placing::kPlaceBody },
			{ "mayPlace", [](F& f) { f.mayPlace = true; }, Placing::kPlaceBody },
			{ "scriptsHooked", [](F& f) { f.scriptsHooked = true; }, Placing::kPlaceBody },
			{ "placing", [](F& f) { f.placing = 0; }, Placing::kPlaceBody },
			{ "bodyFrom", [](F& f) { f.bodyFrom = 0.0f; }, Placing::kPlaceBody },
			{ "bodyOverLoaded", [](F& f) { f.bodyOverLoaded = true; }, Placing::kPlaceBody },

			{ "want", [](F& f) { f.want = false; }, Placing::kForgetBody },
			{ "bodyOwed", [](F& f) { f.bodyOwed = true; }, Placing::kForgetBody },
			{ "spawn", [](F& f) { f.spawn = true; }, Placing::kForgetBody },
			{ "cutShort", [](F& f) { f.cutShort = true; }, Placing::kForgetBody },

			{ "want", [](F& f) { f.want = false; }, Placing::kTakeAway },
			{ "here", [](F& f) { f.here = true; }, Placing::kTakeAway },
			{ "cutShort", [](F& f) { f.cutShort = false; }, Placing::kTakeAway },
			{ "keepBody", [](F& f) { f.keepBody = false; }, Placing::kTakeAway },
			{ "bodyLies", [](F& f) { f.bodyLies = false; }, Placing::kTakeAway },
			{ "horseHeld", [](F& f) { f.horseHeld = false; }, Placing::kTakeAway },
			{ "sinceState", [](F& f) { f.sinceState.reset(); }, Placing::kTakeAway },
			{ "spawn", [](F& f) { f.spawn = true; }, Placing::kTakeAway },
			{ "mode", [](F& f) { f.mode = Mode::kFar; }, Placing::kTakeAway },
			{ "placedFor", [](F& f) { f.placedFor = 1h; }, Placing::kTakeAway },
			{ "bodyBack", [](F& f) { f.bodyBack = false; }, Placing::kTakeAway },
			{ "takenUp", [](F& f) { f.takenUp = false; }, Placing::kTakeAway },
		};
	}

	std::string Describe(const PlaceFacts& f)
	{
		return std::format("want {} spawn {} loadOrder {} mode {} here {} held {} hooked {} mayPlace {} placing {} made {} over {} changed {} coming {} comes {} owed {} base {} cut {} "
						   "from {} bodyOver {} keep {} lies {} since {} placedFor {} back {} takenUp {}",
			f.want, f.spawn, f.loadOrder, NpcRules::ModeName(f.mode), f.here, f.horseHeld, f.scriptsHooked, f.mayPlace, f.placing, f.made, f.overLoaded, f.changed, f.oursComing,
			f.comesBack, f.bodyOwed, f.hasBase, f.cutShort, f.bodyFrom.value_or(-1.0f), f.bodyOverLoaded, f.keepBody, f.bodyLies,
			f.sinceState ? std::chrono::duration_cast<std::chrono::milliseconds>(*f.sinceState).count() : -1,
			std::chrono::duration_cast<std::chrono::milliseconds>(f.placedFor).count(), f.bodyBack, f.takenUp);
	}

	struct Compared
	{
		std::vector<Blind>           blinds = Blinds();
		std::array<std::uint64_t, 5> answers{};
		std::uint64_t                different = 0;

		void One(World& a_world)
		{
			Complete(a_world);
			const auto before = Before(a_world);
			const auto now = NpcRules::WhatToPlace(a_world.facts);
			++answers[static_cast<std::size_t>(before)];
			if (now != before && ++different <= 5) {
				Test::Fail(__FILE__, __LINE__, std::format("before \"{}\", now \"{}\": {}", NpcRules::PlacingName(before), NpcRules::PlacingName(now), Describe(a_world.facts)));
			}
			for (auto& blind : blinds) {
				if (!blind.caught && before != blind.says) {
					auto facts = a_world.facts;
					blind.alter(facts);
					blind.caught = NpcRules::WhatToPlace(facts) == blind.says;
				}
			}
		}
	};

	// The next yes or no out of a number that counts through all of them.
	struct Bits
	{
		std::uint64_t left;
		bool          Next()
		{
			const bool bit = (left & 1) != 0;
			left >>= 1;
			return bit;
		}
		std::size_t Of(std::size_t a_count)
		{
			const auto which = left % a_count;
			left /= a_count;
			return static_cast<std::size_t>(which);
		}
	};

	constexpr std::array HORSES{ CopyIs::kShown, CopyIs::kHeld, CopyIs::kGone };
	constexpr std::array MODES{ Mode::kMirror, Mode::kSilent, Mode::kElsewhere, Mode::kFar, Mode::kTalking };
	// At the edges of the times and of the distance, on both sides.
	const std::array<std::optional<NpcRules::Clock::duration>, 3> SINCE{ std::nullopt, NpcRules::PLACED_WAITS - 1ms, NpcRules::PLACED_WAITS };
	constexpr std::array<NpcRules::Clock::duration, 4>            PLACED_FOR{ NpcRules::SPAWN_LEAVE_AFTER - 1ms, NpcRules::SPAWN_LEAVE_AFTER,
		NpcRules::BODY_BACK_WAIT - 1ms, NpcRules::BODY_BACK_WAIT };
	const std::array<std::optional<float>, 3>                     FROM{ std::nullopt, NpcRules::BODY_PLACED_WITHIN, std::nextafter(NpcRules::BODY_PLACED_WITHIN, 1.0e9f) };

	// What both halves below go through.
	void Common(World& a_world, Bits& a_bits)
	{
		auto& f = a_world.facts;
		a_world.horseIs = HORSES[a_bits.Of(HORSES.size())];
		f.mode = MODES[a_bits.Of(MODES.size())];
		f.hasBase = a_bits.Next();
		f.bodyOwed = a_bits.Next();
		a_world.runnerDead = a_bits.Next();
		f.spawn = a_bits.Next();
		f.loadOrder = a_bits.Next();
		f.cutShort = a_bits.Next();
	}
	constexpr std::uint64_t COMMON = 3 * 5 * (1 << 6);

	void ToPlace(World& a_world, Bits& a_bits)
	{
		auto& f = a_world.facts;
		f.scriptsHooked = a_bits.Next();
		f.mayPlace = a_bits.Next();
		f.made = a_bits.Next();
		f.overLoaded = a_bits.Next();
		f.changed = a_bits.Next();
		f.oursComing = a_bits.Next();
		f.comesBack = a_bits.Next();
		f.bodyOverLoaded = a_bits.Next();
		f.bodyFrom = FROM[a_bits.Of(FROM.size())];
		f.placing = NpcRules::PLACED_A_TICK - a_bits.Of(2);
	}
	constexpr std::uint64_t TO_PLACE = (1 << 8) * 3 * 2;

	void ToTakeAway(World& a_world, Bits& a_bits)
	{
		auto& f = a_world.facts;
		a_world.dead = a_bits.Next();
		a_world.theirs = a_bits.Next();
		f.keepBody = a_bits.Next();
		f.bodyBack = a_bits.Next();
		f.takenUp = a_bits.Next();
		f.sinceState = SINCE[a_bits.Of(SINCE.size())];
		f.placedFor = PLACED_FOR[a_bits.Of(PLACED_FOR.size())];
	}
	constexpr std::uint64_t TO_TAKE_AWAY = (1 << 5) * 3 * 4;
}

// All together would be about 1.1 thousand million. With no actor nothing can be taken away, and with one nothing can be placed:
// each half goes through every combination of its own facts, and the other half's are drawn, to be seen if they counted after all.
TEST("npc place: the rule says what the code it was taken from said, over every combination, and no fact is asked in vain")
{
	Compared         compared;
	std::mt19937_64  drawn{ 20 };
	World            world;
	world.facts.here = false;
	for (std::uint64_t i = 0; i < COMMON * TO_PLACE; ++i) {
		Bits bits{ i };
		Common(world, bits);
		ToPlace(world, bits);
		Bits others{ drawn() };
		world.toldAlive = others.Next();
		ToTakeAway(world, others);
		compared.One(world);
	}
	world.facts.here = true;
	for (std::uint64_t i = 0; i < COMMON * TO_TAKE_AWAY; ++i) {
		Bits bits{ i };
		Common(world, bits);
		ToTakeAway(world, bits);
		Bits others{ drawn() };
		world.toldAlive = others.Next();
		ToPlace(world, others);
		compared.One(world);
	}
	CHECK(compared.different == 0);
	for (const auto count : compared.answers) {
		CHECK(count > 0);  // each of the five answers came up
	}
	for (const auto& blind : compared.blinds) {
		Test::Checked();
		if (!blind.caught) {
			Test::Fail(__FILE__, __LINE__, std::format("a rule that says \"{}\" whatever {} is was not noticed", NpcRules::PlacingName(blind.says), blind.to));
		}
	}
}
