#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

// The session's levelled NPCs, as the server keeps them (docs/DESIGN.md, "Shared enemy rolls"): what each one was rolled
// as, for the games that meet it later, and the level each encounter zone was first met at.
//
// Every game rolls alike by itself (SharedRoll.h), so the book settles only what can differ: a game whose lists differ (a
// mod changes one in one game alone), one that can't roll our way, one that rolled at the level from before it changed.
// The server alone orders the reports as they reach it, so every game ends with the same word whatever the order they
// were sent in:
// - The first report of a reference's life stands, and a game that reports another hears which one does.
// - What the host's save already held comes before what a friend's save held, whenever it is said; and before a roll made
//   in the session if it is said within SETTLE of it (the host's save is the world, but nobody turns an NPC that others
//   have met for a while). A roll made our way comes before one made with a game's own dice, within SETTLE too.
// - A dead one keeps its roll, marked dead, so a game that meets the body later has the same body. The next life begins
//   when a game rolls it again (its cell came back to life there): the first report of that life stands, as before, and a
//   report of a life that is over changes nothing.
// Pure, but for the time it is handed: tests/SharedRollTests.cpp.
namespace RollBook
{
	using Clock = std::chrono::steady_clock;

	inline constexpr auto        SETTLE = std::chrono::seconds(10);
	inline constexpr std::size_t MAX_ROLLS = 16384;  // about three times the levelled NPCs the game's own files place
	inline constexpr std::size_t MAX_ZONES = 4096;

	enum class Taken
	{
		kNew,       // it stands: every game is told
		kReplaced,  // it stands in the place of another: every game is told, its reporter too (it may have heard the other)
		kSame,      // it is the one that stands: nothing to say
		kStands,    // another stands: the reporter is told which
		kRefused,   // it names nothing the session can (a runtime form), or the book is full
	};

	class Rolls
	{
	public:
		// a_host: from the host's game (its kRollSaved is the world's).
		Taken Take(const Protocol::Roll& a_roll, bool a_host, Clock::time_point a_now)
		{
			if (a_roll.ref == 0 || a_roll.original == 0 || a_roll.pick == 0 || FormIds::IsRuntime(a_roll.ref) || FormIds::IsRuntime(a_roll.original) ||
				FormIds::IsRuntime(a_roll.pick)) {
				return Taken::kRefused;
			}
			const auto rank = RankOf(a_roll, a_host);
			const auto found = kept.find(a_roll.ref);
			if (found == kept.end()) {
				if (kept.size() >= MAX_ROLLS) {
					return Taken::kRefused;
				}
				kept.try_emplace(a_roll.ref, Kept{ Clean(a_roll), rank, a_now });
				return Taken::kNew;
			}
			auto& entry = found->second;
			const bool dead = (entry.roll.flags & Protocol::kRollDead) != 0;
			if (dead && a_roll.life == entry.roll.life + 1) {
				entry = { Clean(a_roll), rank, a_now };
				return Taken::kNew;
			}
			if (a_roll.life != entry.roll.life) {
				return Taken::kStands;  // of a life that is over, or one that can't have begun
			}
			if (a_roll.pick == entry.roll.pick) {
				return Taken::kSame;
			}
			const bool fresh = a_now - entry.at <= SETTLE;
			const bool better = (rank == Rank::kHostSaved && entry.rank == Rank::kFriendSaved) || (rank == Rank::kHostSaved && entry.rank != Rank::kHostSaved && fresh) ||
			                    (rank == Rank::kRolled && entry.rank == Rank::kOwnDice && fresh);
			if (!better || dead) {
				return Taken::kStands;  // a body stays the one that died
			}
			entry = { Clean(a_roll), rank, a_now };
			return Taken::kReplaced;
		}

		// The session has it dead: its roll, marked so, for every game to hear. None for one the session never rolled, or
		// one it had dead already.
		std::optional<Protocol::Roll> Died(std::uint32_t a_ref)
		{
			const auto found = kept.find(a_ref);
			if (found == kept.end() || (found->second.roll.flags & Protocol::kRollDead) != 0) {
				return std::nullopt;
			}
			auto& roll = found->second.roll;
			roll.flags |= Protocol::kRollDead;
			return roll;
		}

		[[nodiscard]] const Protocol::Roll* Of(std::uint32_t a_ref) const
		{
			const auto found = kept.find(a_ref);
			return found != kept.end() ? &found->second.roll : nullptr;
		}

		[[nodiscard]] std::vector<Protocol::Roll> All() const
		{
			std::vector<Protocol::Roll> all;
			all.reserve(kept.size());
			for (const auto& [ref, entry] : kept) {
				all.push_back(entry.roll);
			}
			return all;
		}

		[[nodiscard]] std::size_t Size() const { return kept.size(); }
		void                      Clear() { kept.clear(); }

	private:
		enum class Rank
		{
			kOwnDice,
			kFriendSaved,
			kRolled,
			kHostSaved,
		};

		struct Kept
		{
			Protocol::Roll    roll;
			Rank              rank = Rank::kOwnDice;
			Clock::time_point at{};
		};

		// A game never says one is dead here (its death goes as kNpcDeaths).
		[[nodiscard]] static Protocol::Roll Clean(Protocol::Roll a_roll)
		{
			a_roll.flags &= static_cast<std::uint8_t>(~Protocol::kRollDead);
			a_roll.wait = Protocol::WAIT_UNKNOWN;  // of its game's world, asked as it came (NpcFates::MayEnd)
			return a_roll;
		}

		[[nodiscard]] static Rank RankOf(const Protocol::Roll& a_roll, bool a_host)
		{
			if (a_roll.flags & Protocol::kRollSaved) {
				return a_host ? Rank::kHostSaved : Rank::kFriendSaved;
			}
			return (a_roll.flags & Protocol::kRollOurWay) ? Rank::kRolled : Rank::kOwnDice;
		}

		std::unordered_map<std::uint32_t, Kept> kept;  // by reference, in the session's numbering
	};

	// The level of each encounter zone the session has met: the first one said stands, so a dungeon is one level however the
	// session's level moves while the players are in it (the engine locks a zone at its player's first visit alike), and
	// the zones the host's save has locked come before any other word.
	class Zones
	{
	public:
		Taken Take(const Protocol::ZoneLevel& a_zone, bool a_hostSaved)
		{
			if (a_zone.zone == 0 || a_zone.level == 0 || a_zone.level > Protocol::MAX_ROLL_LEVEL || FormIds::IsRuntime(a_zone.zone)) {
				return Taken::kRefused;
			}
			const auto found = kept.find(a_zone.zone);
			if (found == kept.end()) {
				if (kept.size() >= MAX_ZONES) {
					return Taken::kRefused;
				}
				kept.emplace(a_zone.zone, Kept{ a_zone.level, a_hostSaved });
				return Taken::kNew;
			}
			if (found->second.level == a_zone.level) {
				return Taken::kSame;
			}
			if (a_hostSaved && !found->second.hostSaved) {
				found->second = { a_zone.level, true };
				return Taken::kReplaced;
			}
			return Taken::kStands;
		}

		[[nodiscard]] std::uint16_t Of(std::uint32_t a_zone) const
		{
			const auto found = kept.find(a_zone);
			return found != kept.end() ? found->second.level : std::uint16_t{ 0 };
		}

		[[nodiscard]] std::vector<Protocol::ZoneLevel> All() const
		{
			std::vector<Protocol::ZoneLevel> all;
			all.reserve(kept.size());
			for (const auto& [zone, entry] : kept) {
				all.push_back({ zone, entry.level });
			}
			return all;
		}

		[[nodiscard]] std::size_t Size() const { return kept.size(); }
		void                      Clear() { kept.clear(); }

	private:
		struct Kept
		{
			std::uint16_t level = 0;
			bool          hostSaved = false;
		};

		std::unordered_map<std::uint32_t, Kept> kept;
	};
}
