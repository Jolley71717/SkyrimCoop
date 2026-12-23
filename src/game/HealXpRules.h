#pragma once

#include "game/EffectRules.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

// Which of our player's heals of a friend healed them, so that each can earn Restoration experience once (docs/DESIGN.md,
// "Healing a friend"). The game's side is src/game/PlayerHits.cpp; no game here: tests/HealXpTests.cpp.
//
// The heal takes hold in the friend's game; ours refuses it on the stand-in, which is kept at full health besides, so the
// game sees nothing healed here. What our game does hear is the friend's health in their status (Party, percent; said on a
// change of 5 or onto 0 or 100). A heal sent to a friend who was hurt, and their health said higher soon after, is one that
// did something.
//
// Nothing is given yet: how the game reckons the points of a heal is not read from its code (docs/DESIGN.md says what is
// missing). These are the parts that hold whatever the answer is; PlayerHits counts what they find.
namespace HealXpRules
{
	using Clock = std::chrono::steady_clock;

	// Whether an effect our player put on a friend is a heal by a spell of their own: health given for good (a Recover effect,
	// Fortify Health, takes back what it gave), by a known spell and not a staff or a scroll. Followers' and NPCs' never come
	// here (PlayerHits' `ours`).
	[[nodiscard]] constexpr bool IsHeal(bool a_ownSpell, std::int32_t a_archetype, std::int32_t a_first, std::int32_t a_second, bool a_harmful, bool a_recovers)
	{
		if (!a_ownSpell || a_harmful || a_recovers) {
			return false;
		}
		switch (a_archetype) {
		case EffectRules::kValueModifier:
		case EffectRules::kValueAndParts:
			return a_first == EffectRules::AV_HEALTH;
		case EffectRules::kDualValueModifier:
			return a_first == EffectRules::AV_HEALTH || a_second == EffectRules::AV_HEALTH;
		default:
			return false;
		}
	}

	// Heals sent and not yet seen to have healed, one entry a friend. A rise is one heal's, whatever number of heals was sent
	// for it (a spell held on a friend is sent four times a second), and ends the wait: the next heal sent begins another, so
	// no heal is found twice. Their own regeneration, or another's heal in the same time, is not told from ours.
	class Book
	{
	public:
		// From the heal's way to the friend to their status back: at most every 250 ms, and a slow line.
		static constexpr auto        WAIT = std::chrono::seconds{ 3 };
		static constexpr std::size_t MAX_FRIENDS = 64;

		struct Healed
		{
			std::uint32_t item = 0;     // the heal sent last before it
			std::uint8_t  percent = 0;  // how far their health rose, as they said it
			bool          operator==(const Healed&) const = default;
		};

		// A heal sent to a_friend, whose health is a_health percent (none: not known). One at full health is not waited for.
		// Said comes first with that same health, so a rise an earlier heal is waited for is found before this one begins its own.
		void Sent(std::uint32_t a_friend, std::uint32_t a_item, std::optional<std::uint8_t> a_health, Clock::time_point a_now)
		{
			if (!a_health || *a_health >= 100) {
				return;
			}
			if (waits.contains(a_friend) || waits.size() < MAX_FRIENDS) {
				waits.insert_or_assign(a_friend, Wait{ a_item, *a_health, a_now + WAIT });
			}
		}

		// a_friend's health as it is now said. What a heal did, once; none while nothing is waited for or nothing rose.
		[[nodiscard]] std::optional<Healed> Said(std::uint32_t a_friend, std::optional<std::uint8_t> a_health, Clock::time_point a_now)
		{
			const auto it = waits.find(a_friend);
			if (it == waits.end()) {
				return std::nullopt;
			}
			if (!a_health || a_now >= it->second.until) {
				waits.erase(it);
				return std::nullopt;
			}
			if (*a_health <= it->second.from) {
				it->second.from = *a_health;  // hurt again before the heal came: it rises from there
				return std::nullopt;
			}
			const Healed healed{ it->second.item, static_cast<std::uint8_t>(*a_health - it->second.from) };
			waits.erase(it);
			return healed;
		}

		[[nodiscard]] std::vector<std::uint32_t> Waiting() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [id, wait] : waits) {
				out.push_back(id);
			}
			return out;
		}

		void Clear() { waits.clear(); }

	private:
		struct Wait
		{
			std::uint32_t     item = 0;
			std::uint8_t      from = 0;
			Clock::time_point until{};
		};
		std::map<std::uint32_t, Wait> waits;
	};
}
