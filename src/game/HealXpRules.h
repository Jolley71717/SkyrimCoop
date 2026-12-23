#pragma once

#include "game/EffectRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

// Restoration experience for healing a friend (docs/DESIGN.md). The game's side is src/game/PlayerHits.cpp; no game here:
// tests/HealXpTests.cpp.
//
// The game pays a heal in the effect's own update on its target: the spell's skill use, times the share of the effect that
// really restored something, times the seconds for a spell that is held. Our game refuses the heal on the friend's
// stand-in, so nothing is paid here. The heal takes hold in the friend's game, which measures what it restored (Given) and
// says it (kHealsRestored). Our game pays that, and never more than the spell could give (Earned).
//
// A heal is one numbered message of ours (PlayerHit::seq). What it restored is a share of the effect: 1 is all of a heal
// cast once. A held spell's effect is reckoned by the second, so its share is the seconds that restored something in full.
namespace HealXpRules
{
	using Clock = std::chrono::steady_clock;

	// MagicSystem::CastingType, as the game numbers it.
	inline constexpr std::uint8_t CAST_ONCE = 1;
	inline constexpr std::uint8_t CAST_HELD = 2;

	enum class Kind : std::uint8_t
	{
		kNone,  // no heal that is paid
		kOnce,  // fire and forget: paid once
		kHeld,  // concentration: paid by the second
	};

	// What an effect of a spell is: health given for good (a Recover effect, Fortify Health, takes back what it gave), by a
	// spell and not a staff or a scroll. Health as a dual effect's second value is left out: the game pays by the first
	// value alone (AE ID 35086, 35088; SE ID 34286, 34288).
	[[nodiscard]] constexpr Kind KindOf(bool a_spell, std::int32_t a_archetype, std::int32_t a_value, bool a_harmful, bool a_recovers, std::uint8_t a_casting)
	{
		if (!a_spell || a_harmful || a_recovers || a_value != EffectRules::AV_HEALTH) {
			return Kind::kNone;
		}
		if (a_archetype != EffectRules::kValueModifier && a_archetype != EffectRules::kValueAndParts && a_archetype != EffectRules::kDualValueModifier) {
			return Kind::kNone;
		}
		if (a_casting == CAST_HELD) {
			return Kind::kHeld;
		}
		return a_casting == CAST_ONCE ? Kind::kOnce : Kind::kNone;
	}

	// Whether a spell's skill use (MagicItem::GetSkillUsageData) is one the game pays by the effect's result: it says there is
	// one (none for a power or a shout), and that it is the effect's to pay (custom).
	[[nodiscard]] inline bool IsWorth(bool a_has, bool a_custom, std::int32_t a_skill, float a_points)
	{
		return a_has && a_custom && a_skill >= 0 && std::isfinite(a_points) && a_points > 0.0f;
	}

	// ---- the friend's game ----

	// Health missing by less than this is full: what is left of a rounding is no wound.
	inline constexpr float FULL_WITHIN = 0.01f;

	// The share of an effect of a_magnitude that one change of it restored. a_missing and a_after: the health our player
	// lacked right before and right after that change. a_asked: what the change was to give. Never more than was asked or
	// was missing, so what heals our player besides is not counted with it.
	[[nodiscard]] inline float ShareOf(float a_missing, float a_after, float a_asked, float a_magnitude)
	{
		if (!std::isfinite(a_missing) || !std::isfinite(a_after) || !std::isfinite(a_asked) || !std::isfinite(a_magnitude)) {
			return 0.0f;
		}
		if (a_missing < FULL_WITHIN || a_magnitude <= 0.0f) {
			return 0.0f;
		}
		const float restored = (std::min)({ a_missing - a_after, a_missing, a_asked });
		return std::clamp(restored / a_magnitude, 0.0f, 1.0f);
	}

	// Friends' heals put on our player, until what each restored is said. A heal cast once is said after its first change.
	// A held spell's messages renew one effect: its changes go to the newest, said when the next comes or its second is over.
	class Given
	{
	public:
		static constexpr auto        PIECE = std::chrono::seconds{ 1 };  // how long one message keeps a held spell's effect on
		static constexpr auto        WAIT = std::chrono::seconds{ 3 };   // a heal cast once that changed nothing till then never will
		static constexpr std::size_t MAX_OPEN = 64;

		using Key = std::pair<std::uint32_t, std::uintptr_t>;  // the effect's caster here (its handle) and the spell's effect

		struct Heal
		{
			std::uint32_t healer = 0;
			std::uint32_t run = 0;
			std::uint32_t seq = 0;
			bool          operator==(const Heal&) const = default;
		};

		struct Said
		{
			Heal  heal;
			float share = 0;
		};

		void Took(const Key& a_key, const Heal& a_heal, Kind a_kind, Clock::time_point a_now)
		{
			if (a_kind == Kind::kHeld) {
				for (auto& one : open) {
					one.over = one.over || (one.kind == Kind::kHeld && one.key == a_key);
				}
			}
			if (open.size() < MAX_OPEN) {
				open.push_back({ .key = a_key, .heal = a_heal, .kind = a_kind, .at = a_now });
			}
		}

		// The game did not take it (resisted, absorbed).
		void Refused(const Heal& a_heal)
		{
			std::erase_if(open, [&](const Open& a_one) { return a_one.heal == a_heal; });
		}

		[[nodiscard]] bool Watches(const Key& a_key) const { return std::ranges::any_of(open, [&](const Open& a_one) { return !a_one.over && a_one.key == a_key; }); }

		// A change of that effect, by what ShareOf takes. A heal cast once is paid by its first change alone, whether it gives
		// all at once or over a time: the share is of what that change was to give, and none stays none (the game's own rule:
		// AE ID 35082, 34100; SE ID 34282, 33321). A held spell's is of what it gives in a second.
		void Changed(const Key& a_key, float a_missing, float a_after, float a_asked, float a_magnitude)
		{
			const auto it = std::ranges::find_if(open, [&](const Open& a_one) { return !a_one.over && a_one.key == a_key; });
			if (it != open.end()) {
				Restored(a_key, ShareOf(a_missing, a_after, a_asked, it->kind == Kind::kOnce ? a_asked : a_magnitude));
			}
		}

		// ... which restored a_share of it (0: nothing).
		void Restored(const Key& a_key, float a_share)
		{
			const auto it = std::ranges::find_if(open, [&](const Open& a_one) { return !a_one.over && a_one.key == a_key; });
			if (it != open.end()) {
				it->share = (std::min)(it->share + a_share, 1.0f);
				it->over = it->kind == Kind::kOnce;
			}
		}

		// What is to be said now, each once. A heal that restored nothing is not said.
		[[nodiscard]] std::vector<Said> Take(Clock::time_point a_now)
		{
			std::vector<Said> out;
			std::erase_if(open, [&](const Open& a_one) {
				if (!a_one.over && a_now - a_one.at < (a_one.kind == Kind::kHeld ? Clock::duration{ PIECE } : Clock::duration{ WAIT })) {
					return false;
				}
				if (a_one.share > 0.0f) {
					out.push_back({ a_one.heal, a_one.share });
				}
				return true;
			});
			return out;
		}

		[[nodiscard]] bool Empty() const { return open.empty(); }
		void               Clear() { open.clear(); }

	private:
		struct Open
		{
			Key               key;
			Heal              heal;
			Kind              kind = Kind::kNone;
			Clock::time_point at{};
			float             share = 0;
			bool              over = false;
		};
		std::vector<Open> open;  // the oldest first
	};

	// ---- the healer's game ----

	// What all of an effect is worth: points of a skill, for each second of a held spell.
	struct Worth
	{
		std::uint32_t item = 0;
		std::int32_t  skill = -1;
		float         points = 0;
		float         share = 0;  // of an answer: what is paid for, of the effect (once) or in seconds (held)
		bool          held = false;
	};

	// Our player's heals sent to friends, until the friend's game says what each restored. Each is paid once, by its own
	// friend's word, within LATE. The held time is our game's own: from one moment the spell was put on the friend to the next
	// (each only once, however many messages or hands), and all the answers of one hold together never pay for more of it.
	class Earned
	{
	public:
		static constexpr auto        GAP = std::chrono::milliseconds{ 1000 };  // longer between two moments: let go of meanwhile. The game's are 250 ms apart, more while time is slowed
		static constexpr auto        LATE = std::chrono::seconds{ 5 };        // Given says a heal within 3 s; the rest is the line's
		static constexpr std::size_t MAX_SENT = 256;

		// A held spell's effect is on a friend at a_now.
		void Held(std::uint32_t a_friend, std::uint32_t a_item, std::uint8_t a_index, Clock::time_point a_now)
		{
			std::erase_if(holds, [&](const auto& a_one) { return a_now - a_one.second->last > GAP; });
			auto& hold = holds[{ a_friend, a_item, a_index }];
			if (!hold) {
				hold = std::make_shared<Hold>();
			} else {
				hold->most += std::chrono::duration<double>(a_now - hold->last).count();
			}
			hold->last = a_now;
		}

		// A heal sent to a friend. A held spell's (after Held) is paid from its hold.
		void Sent(std::uint32_t a_run, std::uint32_t a_seq, std::uint32_t a_friend, std::uint8_t a_index, Kind a_kind, const Worth& a_worth, Clock::time_point a_now)
		{
			std::erase_if(sent, [&](const auto& a_one) { return a_now - a_one.second.at >= LATE; });
			if (a_kind == Kind::kNone || sent.size() >= MAX_SENT) {
				return;
			}
			std::shared_ptr<Hold> hold;
			if (a_kind == Kind::kOnce) {
				hold = std::make_shared<Hold>();
				hold->most = 1.0;
			} else if (const auto it = holds.find({ a_friend, a_worth.item, a_index }); it != holds.end()) {
				hold = it->second;
			} else {
				return;
			}
			auto worth = a_worth;
			worth.held = a_kind == Kind::kHeld;
			sent.insert_or_assign({ a_run, a_seq }, One{ a_friend, worth, std::move(hold), a_now });
		}

		// A friend's word on a heal: what to pay our player (its points already by the share), or none.
		[[nodiscard]] std::optional<Worth> Answered(std::uint32_t a_friend, std::uint32_t a_run, std::uint32_t a_seq, float a_share, Clock::time_point a_now)
		{
			const auto it = sent.find({ a_run, a_seq });
			if (it == sent.end() || it->second.to != a_friend) {
				return std::nullopt;
			}
			const auto one = std::move(it->second);
			sent.erase(it);
			if (a_now - one.at >= LATE || !std::isfinite(a_share) || a_share <= 0.0f) {
				return std::nullopt;
			}
			auto& hold = *one.hold;
			hold.said += (std::min)(a_share, 1.0f);
			const double due = (std::min)(hold.said, hold.most) - hold.paid;
			if (due <= 0.0) {
				return std::nullopt;
			}
			hold.paid += due;
			return Worth{ one.worth.item, one.worth.skill, static_cast<float>(one.worth.points * due), static_cast<float>(due), one.worth.held };
		}

		[[nodiscard]] std::size_t Waiting() const { return sent.size(); }

		void Clear()
		{
			holds.clear();
			sent.clear();
		}

	private:
		// What can be paid at most, is said restored and is paid, in shares of the effect: 1 for a heal cast once, the seconds
		// held for a held one.
		struct Hold
		{
			Clock::time_point last{};
			double            most = 0;
			double            said = 0;
			double            paid = 0;
		};
		struct One
		{
			std::uint32_t         to = 0;
			Worth                 worth;
			std::shared_ptr<Hold> hold;
			Clock::time_point     at{};
		};
		std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint8_t>, std::shared_ptr<Hold>> holds;  // held now: friend, spell, effect
		std::map<std::pair<std::uint32_t, std::uint32_t>, One>                                  sent;   // by run and number
	};
}
