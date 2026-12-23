#pragma once

#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <utility>

// Our player's duel as our game holds it, free of the game (docs/DESIGN.md, "Duels"; src/game/Duels.h is the game's side;
// tests/DuelTests.cpp). The server says who asked and who fights; whether a blow counts is the struck player's game's.
namespace DuelRules
{
	using Clock = std::chrono::steady_clock;
	using What = Protocol::DuelWhat;

	// From the yes to the first blow that counts: the one who asked does not have the menu to close.
	inline constexpr std::chrono::seconds READY{ 3 };

	class Ours
	{
	public:
		void Heard(const Protocol::DuelNews& a_news, std::uint32_t a_us, Clock::time_point a_now)
		{
			const bool first = a_news.first == a_us, second = a_news.second == a_us;
			if (a_us == 0 || first == second) {
				return;  // others' (or nobody's)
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
				asks = asked = 0;
				with = other;
				begins = a_now + READY;
				lost = false;
				break;
			case What::kWon:
			case What::kOver:
				if (with == other) {
					with = 0;
				}
				break;
			}
		}

		// Our player went down or died: nothing more of the duel counts, before the server has said so.
		// True the first time.
		bool Lost() { return with != 0 && !std::exchange(lost, true); }

		void Clear() { *this = {}; }

		// Whether the one we fight can hurt us, and we them.
		[[nodiscard]] bool On(Clock::time_point a_now) const { return with != 0 && !lost && a_now >= begins; }
		// Whose stand-in's harm counts on our player now (0: nobody's).
		[[nodiscard]] std::uint32_t Foe(Clock::time_point a_now) const { return On(a_now) ? with : 0; }

		[[nodiscard]] std::uint32_t With() const { return with; }    // in a duel, its first seconds too
		[[nodiscard]] std::uint32_t Asks() const { return asks; }    // who waits for our answer
		[[nodiscard]] std::uint32_t Asked() const { return asked; }  // whose answer we wait for

	private:
		std::uint32_t     with = 0, asks = 0, asked = 0;
		bool              lost = false;
		Clock::time_point begins{};
	};

	// Whether harm of a friend's stand-in (its form id, 0: none) counts: with friendly fire on anyone's, else the foe's alone.
	[[nodiscard]] constexpr bool Harms(bool a_friendlyFire, std::uint32_t a_foeStandIn, std::uint32_t a_standIn)
	{
		return a_friendlyFire || (a_foeStandIn != 0 && a_standIn == a_foeStandIn);
	}
}
