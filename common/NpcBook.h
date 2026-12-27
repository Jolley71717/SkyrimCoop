#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// Who runs each NPC, as the server keeps it (docs/DESIGN.md, "NPCs"). Each NPC near a player is run by one game, its AI
// included, and shown as a copy in the others; a game asks for the ones it has loaded (kNpcClaims) and the server
// answers with who runs them (kNpcOwners). The rules are F4Multiplayer's (its docs/DESIGN.md, "Shared NPC AI"):
// - nobody runs it: the first game to ask has it;
// - a game whose player fights or talks to it takes it over, so that player's blows land on the real NPC with no wait,
//   unless it changed hands, or its runner's own player fought it, in the last TAKEOVER_COOLDOWN: two players fighting
//   one NPC leave it with the first instead of trading it, and its AI starting over, every few seconds;
// - an NPC that saw a player's crime, or a guard who is after them, goes to that player's game (kCrime): the engine books
//   the bounty, warns and arrests in the NPC's own AI (docs/DESIGN.md, "Crime and bounty"), and the crime is known there
//   alone. Its runner keeps it when its player fights it or it follows them, or while it is after its runner's player too
//   (said in the last TAKEOVER_COOLDOWN), or, a guard, while it plays a part in a scene there (kScene, said as often):
//   the scene would stand still without it; another player's fight still takes it;
// - an NPC a player's effect turns into something else goes to that player's game at once (kChange), whoever fights it or is
//   followed by it, but for such a guard in a scene;
// - a dragon a player tames goes to that player's game (kTame) as one a player changes does, and stays with it whoever fights it, as
//   long as that game has it loaded: it is never handed over in the middle of its landing or with its rider in the air. Whose it
//   is, is another book's (common/TameBook.h): once let go of, a friend's game runs it as any other, and its tamer's takes it back;
// - an NPC that follows a player goes to that player's game, unless it follows the runner's player too (two players
//   who each hired the same follower: the first keeps it). Its runner says so (kFollower) when it starts following
//   their player and every FOLLOWER_EVERY after, however the runner first got it. A runner that stops saying so, or
//   says kHave instead (it was dismissed), no longer holds it as a follower;
// - a spawn (an NPC one player's game made as it ran: a summon) is only ever its spawner's, but for a dragon a friend tames: that
//   friend's game runs it from then on under the same key (Lent), and its spawner's has it back by asking for it once it is nobody's;
// - a game lets go of an NPC it no longer has loaded, or whose player went far; a player who leaves lets go of all of
//   theirs (their spawns are gone with them).
// No game and no network here: tests/NpcTests.cpp.
namespace NpcBook
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto TAKEOVER_COOLDOWN = 5s;
	// Neither of a paired animation changes hands this long after it was passed on: the game that takes an NPC on resets it, and a
	// kill move's victim dies only by its own animation's event. The longest kill moves take about five seconds.
	inline constexpr auto PAIR_KEEPS = 8s;
	// A runner says its NPC follows its player every 15 s (src/game/NpcRules.h, FOLLOWER_EVERY). Not said for this long
	// (two missed, and some slack), it follows nobody as far as the book knows.
	inline constexpr auto FOLLOWS_LAPSE = 35s;

	enum class Outcome
	{
		kGranted,   // it is the claimant's now: everyone is told
		kKept,      // the claimant ran it already: nothing to tell
		kRefused,   // someone else runs it: the claimant is told who
		kReleased,  // nobody runs it now: everyone is told
		kIgnored,   // a release of an NPC the claimant didn't run, or a claim past MAX_NPCS: nothing to tell
		kGone,      // the claimant's own spawn, deleted by its engine: nobody runs it, and everyone is told it is gone
	};

	class Book
	{
	public:
		// a_tamer: whose the dragon is (common/TameBook.h); 0: nobody's. a_made: a spawn whose maker's game said what made it
		// (common/MadeBook.h), so no summon and no mount: a friend may tame it.
		Outcome Claim(std::uint32_t a_player, const Protocol::NpcClaim& a_claim, Clock::time_point a_now, std::uint32_t a_tamer = 0, bool a_made = false)
		{
			using Why = Protocol::ClaimWhy;
			const auto it = entries.find(a_claim.key);
			if (a_claim.why == Why::kGone && a_claim.key.IsSpawn() && a_claim.key.spawner == a_player) {
				// Its spawner's world has it no more: told even if the book had let it go already (a body its copies keep).
				if (it != entries.end()) {
					if (it->second.owner != a_player) {
						return Outcome::kIgnored;
					}
					entries.erase(it);
				}
				return Outcome::kGone;
			}
			if (a_claim.why == Why::kRelease || a_claim.why == Why::kGone) {  // kGone of no spawn of its own: a release
				if (it == entries.end() || it->second.owner != a_player) {
					return Outcome::kIgnored;
				}
				entries.erase(it);
				return Outcome::kReleased;
			}
			if (a_claim.why == Why::kLetGo || a_claim.why == Why::kStillTame) {
				return Outcome::kIgnored;  // of whose it is, not of who runs it
			}
			// A spawn is its spawner's game's alone: no other game has the NPC to run, but one whose player tames its copy.
			const bool others = a_claim.key.IsSpawn() && a_claim.key.spawner != a_player;
			const bool lent = it != entries.end() && it->second.lent;
			if (others && !(a_made && a_claim.why == Why::kTame) && !(lent && it->second.owner == a_player)) {
				return Outcome::kRefused;
			}
			if (it == entries.end()) {
				if (entries.size() >= Protocol::MAX_NPCS) {
					return Outcome::kIgnored;
				}
				entries.emplace(a_claim.key, Entry{
												 .owner = a_player,
												 .since = a_now,
												 .fought = a_claim.why == Why::kFight ? std::optional{ a_now } : std::nullopt,
												 .follows = a_claim.why == Why::kFollower ? std::optional{ a_now } : std::nullopt,
												 .sought = a_claim.why == Why::kCrime ? std::optional{ a_now } : std::nullopt,
												 .lent = others,
											 });
				return Outcome::kGranted;
			}
			auto& entry = it->second;
			if (entry.owner == a_player) {
				if (a_claim.why == Why::kFight) {
					entry.fought = a_now;
				}
				if (a_claim.why == Why::kCrime) {
					entry.sought = a_now;
				}
				if (a_claim.why == Why::kScene) {
					entry.staged = a_now;
				}
				if (a_claim.why == Why::kFollower) {
					entry.follows = a_now;
				} else if (a_claim.why == Why::kHave) {
					entry.follows.reset();  // its runner has it, no more than that: dismissed, or it never followed
				}
				return Outcome::kKept;
			}
			if (a_tamer != 0 && a_tamer == entry.owner) {
				return Outcome::kRefused;  // its tamer's, there
			}
			// In a paired animation it stays with its runner, whatever it is asked for: a kill move's victim dies by its own half alone.
			if (entry.paired && a_now - *entry.paired < PAIR_KEEPS) {
				return Outcome::kRefused;
			}
			// Its player's effect is on it and waits for this: once, and no fight or follower is worth its being lost. A guard in
			// a scene of its runner's is: the scene would stand still for good.
			if ((a_claim.why == Why::kChange || a_claim.why == Why::kTame) && (!a_claim.key.IsSpawn() || others || lent)) {
				if (entry.staged && a_now - *entry.staged < TAKEOVER_COOLDOWN) {
					return Outcome::kRefused;
				}
				entry = Entry{ .owner = a_player, .since = a_now, .fought = a_now, .follows = std::nullopt, .lent = others };
				return Outcome::kGranted;
			}
			if (lent && (!entry.fought || a_now - *entry.fought >= TAKEOVER_COOLDOWN)) {
				entry = Entry{ .owner = a_player, .since = a_now };  // its spawner's again, whose own NPC it is
				return Outcome::kGranted;
			}
			if (a_claim.key.IsSpawn() || a_now - entry.since < TAKEOVER_COOLDOWN) {
				return Outcome::kRefused;
			}
			switch (a_claim.why) {
			case Why::kFight:
				if (Follows(entry, a_now) || (entry.fought && a_now - *entry.fought < TAKEOVER_COOLDOWN)) {
					return Outcome::kRefused;
				}
				break;
			case Why::kCrime:
				if (Follows(entry, a_now) || (entry.fought && a_now - *entry.fought < TAKEOVER_COOLDOWN) ||
					(entry.sought && a_now - *entry.sought < TAKEOVER_COOLDOWN) || (entry.staged && a_now - *entry.staged < TAKEOVER_COOLDOWN)) {
					return Outcome::kRefused;
				}
				break;
			case Why::kFollower:
				if (Follows(entry, a_now)) {
					return Outcome::kRefused;
				}
				break;
			default:
				return Outcome::kRefused;
			}
			entry = Entry{
				.owner = a_player,
				.since = a_now,
				.fought = a_claim.why == Why::kFight ? std::optional{ a_now } : std::nullopt,
				.follows = a_claim.why == Why::kFollower ? std::optional{ a_now } : std::nullopt,
				.sought = a_claim.why == Why::kCrime ? std::optional{ a_now } : std::nullopt,
			};
			return Outcome::kGranted;
		}

		// Its body is up by a_player's spell (common/NpcUps.h): that game runs it from now, whoever did. False: no room for it.
		bool Give(std::uint32_t a_player, const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			if (a_player == 0 || (entries.size() >= Protocol::MAX_NPCS && !entries.contains(a_key))) {
				return false;
			}
			entries[a_key] = Entry{ .owner = a_player, .since = a_now };
			return true;
		}

		// Whether a friend's game runs a_key, a spawn of another's, since its player tamed it.
		[[nodiscard]] bool Lent(const Protocol::NpcKey& a_key) const
		{
			const auto it = entries.find(a_key);
			return it != entries.end() && it->second.lent;
		}
		// ... all of a_spawner's.
		[[nodiscard]] std::vector<Protocol::NpcKey> LentOf(std::uint32_t a_spawner) const
		{
			std::vector<Protocol::NpcKey> out;
			for (const auto& [key, entry] : entries) {
				if (entry.lent && key.spawner == a_spawner) {
					out.push_back(key);
				}
			}
			return out;
		}

		// A lent one is its runner's own spawn from now, a_to.
		void Rename(const Protocol::NpcKey& a_from, const Protocol::NpcKey& a_to)
		{
			if (auto node = entries.extract(a_from)) {
				node.key() = a_to;
				node.mapped().lent = false;
				entries.insert(std::move(node));
			}
		}

		// It is in a paired animation just passed on, on either side: with its runner until that is over. Said again meanwhile, or
		// soon after, it is held no longer: pairs without end would keep an NPC from everyone else.
		void Paired(const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			if (const auto it = entries.find(a_key); it != entries.end() && (!it->second.paired || a_now - *it->second.paired >= PAIR_KEEPS + TAKEOVER_COOLDOWN)) {
				it->second.paired = a_now;
			}
		}

		// A player left: every NPC they ran, now run by nobody (their spawns among them: gone).
		std::vector<Protocol::NpcKey> Leave(std::uint32_t a_player)
		{
			std::vector<Protocol::NpcKey> out;
			for (auto it = entries.begin(); it != entries.end();) {
				if (it->second.owner == a_player) {
					out.push_back(it->first);
					it = entries.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		[[nodiscard]] std::uint32_t Owner(const Protocol::NpcKey& a_key) const
		{
			const auto it = entries.find(a_key);
			return it == entries.end() ? 0 : it->second.owner;
		}

		[[nodiscard]] bool Runs(std::uint32_t a_player, const Protocol::NpcKey& a_key) const { return a_player != 0 && Owner(a_key) == a_player; }

		// Every NPC someone runs, for a joiner.
		[[nodiscard]] std::vector<Protocol::NpcOwner> All() const
		{
			std::vector<Protocol::NpcOwner> out;
			out.reserve(entries.size());
			for (const auto& [key, entry] : entries) {
				out.push_back({ key, entry.owner });
			}
			return out;
		}

		[[nodiscard]] std::size_t Size() const { return entries.size(); }
		void                      Clear() { entries.clear(); }

	private:
		struct Entry
		{
			std::uint32_t                    owner = 0;
			Clock::time_point                since{};   // when it came to this owner
			std::optional<Clock::time_point> fought;    // the owner's player last fought it (their game's kFight)
			std::optional<Clock::time_point> follows;   // the owner last said it follows their player (their kFollower)
			std::optional<Clock::time_point> sought;    // it was last after the owner's player for a crime (their kCrime)
			std::optional<Clock::time_point> staged;    // the owner last said it is in a scene there (their kScene)
			std::optional<Clock::time_point> paired;    // a paired animation with it in was last passed on
			bool                             lent = false;  // another player's spawn, run here since this game's player tamed it
		};

		[[nodiscard]] static bool Follows(const Entry& a_entry, Clock::time_point a_now)
		{
			return a_entry.follows && a_now - *a_entry.follows < FOLLOWS_LAPSE;
		}
		std::map<Protocol::NpcKey, Entry> entries;
	};
}
