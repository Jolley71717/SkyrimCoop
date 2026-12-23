#pragma once

#include "Protocol.h"
#include "game/EffectRules.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

// Our player's duel as our game holds it, free of the game (docs/DESIGN.md, "Duels"; src/game/Duels.h is the game's side;
// tests/DuelTests.cpp). The server says who asked and who fights; whether a blow counts is the struck player's game's.
namespace DuelRules
{
	using Clock = std::chrono::steady_clock;
	using What = Protocol::DuelWhat;

	// From the yes to the first blow that counts: the one who asked does not have the menu to close.
	inline constexpr std::chrono::seconds READY{ 3 };
	// Whoever goes down this soon after the end still went down in the duel: both at once, or the last blow and a stop.
	inline constexpr std::chrono::seconds STILL{ 3 };
	// After the end the foe's harm is looked for on our player this long: a spell may land as it ends.
	inline constexpr std::chrono::seconds SETTLE{ 2 };
	// A down is the duel's only when the foe took health from our player this lately.
	inline constexpr std::chrono::seconds HURT{ 10 };

	class Ours
	{
	public:
		// False for a duel of ours that began and that our player, in this world, neither asked for nor was asked: none of ours.
		bool Heard(const Protocol::DuelNews& a_news, std::uint32_t a_us, Clock::time_point a_now)
		{
			const bool first = a_news.first == a_us, second = a_news.second == a_us;
			if (a_us == 0 || first == second) {
				return true;  // others' (or nobody's)
			}
			const auto other = first ? a_news.second : a_news.first;
			switch (a_news.what) {
			case What::kAsked:
				if (second) {
					asks = other;
				}
				break;
			case What::kWaits:
				if (first) {
					asked = other;
				}
				break;
			case What::kRefused:
			case What::kTakenBack:
			case What::kNoAnswer:
			case What::kCannot:
				(first ? asked : asks) = (first ? asked : asks) == other ? 0 : (first ? asked : asks);
				break;
			case What::kBegan:
				if (other != asks && other != asked) {
					return false;
				}
				asks = asked = 0;
				with = other;
				begins = a_now + READY;
				lost = false;
				break;
			case What::kWon:
			case What::kOver:
				if (with == other) {
					with = 0;
					if (!lost) {
						ended = a_now;  // one our player went down in, or left by a load, was over for them already
					}
				}
				break;
			}
			return true;
		}

		// Our player went down or died: nothing more of the duel counts, before the server has said so.
		// True the first time.
		bool Lost() { return with != 0 && !std::exchange(lost, true); }

		// Another world: what was asked in the last one is not answered in this one, and its duel counts no more.
		void ForgetWorld()
		{
			asks = asked = 0;
			lost = with != 0;
			ended.reset();
		}

		void Clear() { *this = {}; }

		// Whether the one we fight can hurt us, and we them.
		[[nodiscard]] bool On(Clock::time_point a_now) const { return with != 0 && !lost && a_now >= begins; }
		// Whose stand-in's harm counts on our player now (0: nobody's).
		[[nodiscard]] std::uint32_t Foe(Clock::time_point a_now) const { return On(a_now) ? with : 0; }

		// Whether our player, going down now, goes down in a duel.
		[[nodiscard]] bool Fighting(Clock::time_point a_now) const { return with != 0 ? !lost : ended && a_now - *ended < STILL; }

		[[nodiscard]] std::uint32_t With() const { return with; }    // in a duel, its first seconds too
		[[nodiscard]] std::uint32_t Asks() const { return asks; }    // who waits for our answer
		[[nodiscard]] std::uint32_t Asked() const { return asked; }  // whose answer we wait for

	private:
		std::uint32_t                    with = 0, asks = 0, asked = 0;
		bool                             lost = false;
		Clock::time_point                begins{};
		std::optional<Clock::time_point> ended;
	};

	// Whether a down now is a duel's, up by themselves and no save lost: one is on (Ours::Fighting) and its foe hurt our player
	// lately. Else two friends could agree to a duel before a fight and each have a free down in it.
	[[nodiscard]] constexpr bool DownCounts(bool a_fighting, std::optional<Clock::duration> a_sinceFoeHurtUs)
	{
		return a_fighting && a_sinceFoeHurtUs && *a_sinceFoeHurtUs < HURT;
	}

	// Whose harm is taken off our player: a poison, a fire or a paralysis of the foe's must not go on once the duel is over, or
	// once the stand-in it came from is gone.
	class Aftermath
	{
	public:
		// Each tick, with the stand-in whose harm counts now (0: none): the stand-in whose harm ends now (0: none).
		[[nodiscard]] std::uint32_t Frame(std::uint32_t a_foe, bool a_friendlyFire, Clock::time_point a_now)
		{
			if (hurts != 0 && hurts != a_foe) {
				ending = hurts;
				until = a_now + SETTLE;
			}
			hurts = a_foe;
			if (a_now >= until) {
				ending = 0;
			}
			return a_friendlyFire || ending == a_foe ? 0 : ending;
		}

		// That stand-in is taken away now, or (0) the session ends: whose harm ends with it.
		[[nodiscard]] std::uint32_t Gone(std::uint32_t a_standIn, bool a_friendlyFire)
		{
			if (hurts == 0 || (a_standIn != 0 && a_standIn != hurts)) {
				return 0;
			}
			const auto was = std::exchange(hurts, 0);
			return a_friendlyFire ? 0 : was;
		}

		// Whose harm our player may carry now, on or just over: none of it goes in a save.
		[[nodiscard]] std::array<std::uint32_t, 2> Now() const { return { hurts, ending }; }

		void Clear() { *this = {}; }

	private:
		std::uint32_t     hurts = 0, ending = 0;
		Clock::time_point until{};
	};

	// Whether harm of a friend's stand-in (its form id, 0: none) counts: with friendly fire on anyone's, else the foe's alone.
	[[nodiscard]] constexpr bool Harms(bool a_friendlyFire, std::uint32_t a_foeStandIn, std::uint32_t a_standIn)
	{
		return a_friendlyFire || (a_foeStandIn != 0 && a_standIn == a_foeStandIn);
	}

	// ... and an effect of theirs, of that kind (EffectRules::Archetype): a duel takes nobody's weapon.
	[[nodiscard]] constexpr bool EffectHarms(bool a_friendlyFire, std::uint32_t a_foeStandIn, std::uint32_t a_standIn, std::int32_t a_archetype)
	{
		return Harms(a_friendlyFire, a_foeStandIn, a_standIn) && (a_friendlyFire || a_archetype != EffectRules::kDisarm);
	}
}
