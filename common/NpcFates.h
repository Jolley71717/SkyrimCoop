#pragma once

#include "DeathAge.h"
#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

// NPCs' health and deaths, as the server keeps them (docs/DESIGN.md, "NPC health and deaths"). The game that runs an NPC
// (common/NpcBook.h) is the truth of both; the server:
// - sends a player's hit on a copy to the NPC's runner alone, by its own book, not the hitter's (whose may be a round
//   trip behind), and answers it itself when it can't go anywhere: nobody runs it, the hitter runs it, the session has
//   it dead (F4Multiplayer's docs/HEALTH-SYNC.md, rule 3);
// - passes on only a runner's word of its NPCs' health and deaths, and keeps the last word of each NPC run now and every
//   one dead for whoever joins after (a joiner's copy of an NPC its own save has dead is raised by that word);
// - takes one death of an NPC, its runner's: a second report of it (another game's copy dying, or the same death
//   again) is dropped, so no game kills one twice. A runner that says a dead NPC lives (raised by a spell) brings it
//   back for the session.
// - takes the death from the game that ran it a moment ago too (DEATH_GRACE): one whose NPC died there before it heard
//   that it lost it (another game's fight claim, or its own release, reached the server first). Every game hears that
//   death, that game too (its body is a copy now), and the new runner kills the NPC it has alive. What the new runner
//   says of it alive in that moment it said before it heard, and is dropped.
// No game and no network here: tests/NpcCombatTests.cpp.
namespace NpcFates
{
	// Where a hit goes: to a_runner, or answered at once with a_refused.
	struct Route
	{
		std::uint32_t                       runner = 0;
		std::optional<Protocol::HitVerdict> refused;
	};

	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// A death from the game that ran an NPC is taken this long after it let go of it or lost it: a round trip and more.
	inline constexpr auto DEATH_GRACE = 3s;

	enum class Death
	{
		kNew,      // the session's first word of it, from its runner: everyone else is told
		kLate,     // the session's first word of it, from the game that ran it a moment ago: everyone is told, that game too
		kKnown,    // dead already: dropped
		kRefused,  // from a game that does not run it (and did not a moment ago): dropped
		kOld,      // of a life that is over: its cell has brought it back since (a levelled one's next roll): dropped
	};

	enum class Health
	{
		kTaken,    // passed on
		kRevived,  // the runner says an NPC the session had dead lives: passed on, and it is dead no more
		kStale,    // the runner says alive an NPC its last runner said died a moment ago: said before it heard, dropped
		kRefused,  // from a game that does not run it: dropped
	};

	class Book
	{
	public:
		// a_runner: who runs it, by the server's NpcBook. a_up: a spell has its body up in its runner's game (NpcUps.h), to be hit
		// there though the session has it dead.
		[[nodiscard]] Route RouteHit(std::uint32_t a_hitter, std::uint32_t a_runner, const Protocol::NpcHit& a_hit, bool a_up = false) const
		{
			if (!a_up && dead.contains(a_hit.key)) {
				return { .refused = Protocol::HitVerdict::kDead };
			}
			if (a_runner == 0) {
				return { .refused = Protocol::HitVerdict::kNobody };
			}
			if (a_runner == a_hitter) {
				return { .refused = Protocol::HitVerdict::kYours };
			}
			return { .runner = a_runner };
		}

		Health Said(std::uint32_t a_sender, std::uint32_t a_runner, const Protocol::NpcHealth& a_health, Clock::time_point a_now)
		{
			if (a_sender == 0 || a_sender != a_runner) {
				return Health::kRefused;
			}
			const auto was = dead.find(a_health.key);
			if (was != dead.end() && was->second.late && a_now - was->second.at < DEATH_GRACE) {
				return Health::kStale;
			}
			unsaid.erase(a_health.key);  // its blows dealt so far are in this word
			const bool revived = was != dead.end();
			if (revived) {
				dead.erase(was);
			}
			if (said.size() < Protocol::MAX_NPCS || said.contains(a_health.key)) {
				said[a_health.key] = a_health.share;
			}
			return revived ? Health::kRevived : Health::kTaken;
		}

		// a_life: the life a levelled one is in, as the session has it (RollBook; 0 for any other). a_day: the session's day it died on
		// (DeathAge.h; none: not known, and no next life ends it).
		Death Died(std::uint32_t a_sender, std::uint32_t a_runner, const Protocol::NpcDeath& a_death, Clock::time_point a_now, std::uint32_t a_life = 0, std::optional<double> a_day = std::nullopt)
		{
			if (a_sender == 0) {
				return Death::kRefused;
			}
			if (a_death.life < a_life) {
				return Death::kOld;
			}
			bool late = false;
			if (a_sender != a_runner) {
				const auto was = lastRunner.find(a_death.key);
				late = was != lastRunner.end() && was->second.player == a_sender && a_now - was->second.at <= DEATH_GRACE;
				if (!late) {
					return Death::kRefused;
				}
			}
			if (dead.contains(a_death.key)) {
				return Death::kKnown;
			}
			unsaid.erase(a_death.key);
			said.erase(a_death.key);
			if (dead.size() < Protocol::MAX_NPCS) {
				dead.emplace(a_death.key, Fallen{ a_death, a_now, late, a_day });
			}
			return late ? Death::kLate : Death::kNew;
		}

		// a_was ran it and does no more (another game won it, or it let go of it): a death there is still taken for
		// DEATH_GRACE.
		void HandedOver(const Protocol::NpcKey& a_key, std::uint32_t a_was, Clock::time_point a_now)
		{
			std::erase_if(lastRunner, [&](const auto& a_entry) { return a_now - a_entry.second.at > DEATH_GRACE; });
			if (a_was != 0 && (lastRunner.size() < Protocol::MAX_NPCS || lastRunner.contains(a_key))) {
				lastRunner[a_key] = { a_was, a_now };
			}
		}

		// Nobody runs it now: its next runner says its own health (a dead one stays dead).
		void Released(const Protocol::NpcKey& a_key)
		{
			said.erase(a_key);
			unsaid.erase(a_key);
		}

		// A spawn its spawner's engine deleted (ClaimWhy::kGone): gone, dead or hurt, as a player's who left. Its key may
		// be its spawner's next spawn's (the engine hands its runtime form ids out again), which starts alive.
		void Gone(const Protocol::NpcKey& a_key)
		{
			said.erase(a_key);
			dead.erase(a_key);
			lastRunner.erase(a_key);
			unsaid.erase(a_key);
		}

		// Its cell brought a levelled one back in a game, in the life a_life: a death of a life before is over. False: the
		// session does not have it dead of one (it lives, or the death is of that life already): nothing changed.
		bool NextLife(const Protocol::NpcKey& a_key, std::uint32_t a_life)
		{
			const auto was = dead.find(a_key);
			if (was == dead.end() || was->second.death.life >= a_life) {
				return false;
			}
			Gone(a_key);
			return true;
		}

		// Whether the life a_life of a_key may end its death, on the session's day a_day: it has been dead as long as the engine waited
		// in the game that rolled it (a_wait). A death whose day, or a wait, nobody knows stands; so does one with none to end.
		[[nodiscard]] bool MayEnd(const Protocol::NpcKey& a_key, std::uint32_t a_life, std::optional<double> a_day, std::uint32_t a_wait) const
		{
			const auto was = dead.find(a_key);
			return was != dead.end() && was->second.death.life < a_life && was->second.day && a_day && DeathAge::Outlived((*a_day - *was->second.day) * 24.0, a_wait);
		}

		// The host's world has had it dead since a_day, before the session heard of it: that is when it died. False: not held dead of
		// that life. Never made younger.
		bool DiedBefore(const Protocol::NpcDeath& a_death, double a_day)
		{
			const auto was = dead.find(a_death.key);
			if (was == dead.end() || was->second.death.life != a_death.life) {
				return false;
			}
			was->second.day = (std::min)(was->second.day.value_or(a_day), a_day);
			return true;
		}

		// The session's death of it, as a game hears it on the day a_day; none when it lives.
		[[nodiscard]] std::optional<Protocol::NpcDeath> DeathOf(const Protocol::NpcKey& a_key, std::optional<double> a_day) const
		{
			const auto was = dead.find(a_key);
			return was != dead.end() ? std::optional{ Told(was->second, a_day) } : std::nullopt;
		}

		// A player left: their spawns are gone with them, dead or hurt, but for a_keep (run on by the game that tamed it).
		void Left(std::uint32_t a_player, const std::set<Protocol::NpcKey>& a_keep = {})
		{
			const auto theirs = [&](const auto& a_entry) { return a_entry.first.spawner == a_player && !a_keep.contains(a_entry.first); };
			std::erase_if(said, theirs);
			std::erase_if(dead, theirs);
			std::erase_if(lastRunner, [&](const auto& a_entry) { return a_entry.second.player == a_player; });
			std::erase_if(unsaid, theirs);
		}

		// It is another key's from now (common/MadeBook.h, Rename): as hurt as it was, and as dead.
		void Rename(const Protocol::NpcKey& a_from, const Protocol::NpcKey& a_to)
		{
			const auto move = [&](auto& a_in) {
				if (auto node = a_in.extract(a_from)) {
					node.key() = a_to;
					a_in.insert(std::move(node));
				}
			};
			move(said);
			move(dead);
			move(lastRunner);
			move(unsaid);
			if (const auto it = dead.find(a_to); it != dead.end()) {
				it->second.death.key = a_to;
			}
			if (const auto it = unsaid.find(a_to); it != unsaid.end()) {
				for (auto& blow : it->second) {
					blow.hit.key = a_to;
				}
			}
		}

		[[nodiscard]] bool IsDead(const Protocol::NpcKey& a_key) const { return dead.contains(a_key); }

		// Whether a_player ran a_key until a moment ago (let go of it or lost it in the last DEATH_GRACE): what it says
		// of the NPC from before it heard (a hit sent to it, answered) is still its runner's word.
		[[nodiscard]] bool RanLately(const Protocol::NpcKey& a_key, std::uint32_t a_player, Clock::time_point a_now) const
		{
			const auto was = lastRunner.find(a_key);
			return a_player != 0 && was != lastRunner.end() && was->second.player == a_player && a_now - was->second.at <= DEATH_GRACE;
		}

		// Where a runner's answer to a hit goes (kNpcHitAnswers), from a_sender, a_owner running the NPC now (0: nobody):
		// - to its hitter, from the NPC's runner or the game that ran it until a moment ago (RanLately), unless the hitter
		//   is the sender (a runner's answer for its own player's blow: nothing to tell);
		// - and passed on to the runner now as a hit of the hitter's (`passOn`), when it is the last runner's applied answer
		//   with a blow in it (`blow`, the share it dealt): that game dealt it after it lost the NPC, so its health no longer
		//   counts and the new runner, which runs the NPC from its copy's health, lacks it. Not when the new runner is the
		//   hitter, whose copy took that blow already and whose blow stands as it takes the NPC over (the TLA+ spec
		//   NpcBlow, findings F6 and F7: the old runner's answer for its own player's blow carries that blow too).
		// Anything from another game is refused: its answer would set the copy's health in the hitter's game.
		struct AnswerRoute
		{
			bool                    refused = false;
			bool                    toHitter = false;
			std::optional<Protocol::NpcHit> passOn;  // to a_owner, as a hit of answer.hitter's
		};

		[[nodiscard]] AnswerRoute RouteAnswer(std::uint32_t a_sender, std::uint32_t a_owner, const Protocol::NpcHitAnswer& a_answer, Clock::time_point a_now) const
		{
			AnswerRoute out;
			const bool  runs = a_sender != 0 && a_owner == a_sender;
			const bool  ran = !runs && RanLately(a_answer.key, a_sender, a_now);
			if (!runs && !ran) {
				out.refused = true;
				return out;
			}
			out.toHitter = a_answer.hitter != a_sender;
			if (ran && a_answer.verdict == Protocol::HitVerdict::kApplied && a_answer.blow > 0.0f && a_owner != 0 && a_owner != a_answer.hitter &&
				!dead.contains(a_answer.key)) {
				out.passOn = Protocol::NpcHit{ .key = a_answer.key, .seq = a_answer.seq, .share = a_answer.blow, .flags = a_answer.flags };
			}
			return out;
		}

		// A blow its runner dealt and answered (kApplied, `blow` the share), not yet in a health it said: kept until its next
		// word (Said), which the runner sends after its answers in the same frame. A takeover granted in between (the word
		// still on its way, then refused: the old runner's) would have the new runner run it from its copy's health, which
		// lacks the blow: TakeUnsaid hands those blows to it (the TLA+ spec NpcBlow, findings F6 and F7: the answer that
		// reaches the server before the claim; RouteAnswer's passOn is the one that comes after). Its own player's blow
		// (a_answer.hitter the runner) as any other.
		struct Unsaid
		{
			std::uint32_t    hitter = 0;
			Protocol::NpcHit hit;
			bool operator==(const Unsaid&) const = default;
		};

		void Dealt(std::uint32_t a_sender, std::uint32_t a_runner, const Protocol::NpcHitAnswer& a_answer)
		{
			if (a_sender == 0 || a_sender != a_runner || a_answer.verdict != Protocol::HitVerdict::kApplied || !(a_answer.blow > 0.0f) || dead.contains(a_answer.key)) {
				return;
			}
			if (!unsaid.contains(a_answer.key) && unsaid.size() >= Protocol::MAX_NPCS) {
				return;
			}
			auto& blows = unsaid[a_answer.key];
			if (blows.size() < Protocol::MAX_NPC_HITS) {
				blows.push_back({ a_answer.hitter, Protocol::NpcHit{ .key = a_answer.key, .seq = a_answer.seq, .share = a_answer.blow, .flags = a_answer.flags } });
			}
		}

		// a_key changed hands to a_runner: the blows its last runner dealt since its last word, for a_runner to deal as each
		// hitter's hit (kNpcHits). Not a_runner's own: its copy took that blow already, and it stands as it takes the NPC over.
		[[nodiscard]] std::vector<Unsaid> TakeUnsaid(const Protocol::NpcKey& a_key, std::uint32_t a_runner)
		{
			std::vector<Unsaid> out;
			if (const auto it = unsaid.find(a_key); it != unsaid.end()) {
				for (const auto& blow : it->second) {
					if (blow.hitter != a_runner) {
						out.push_back(blow);
					}
				}
				unsaid.erase(it);
			}
			return out;
		}

		// For a joiner: the last word of every NPC run now, and every one the session has dead.
		[[nodiscard]] std::vector<Protocol::NpcHealth> Healths() const
		{
			std::vector<Protocol::NpcHealth> out;
			out.reserve(said.size());
			for (const auto& [key, share] : said) {
				out.push_back({ key, share });
			}
			return out;
		}

		[[nodiscard]] std::vector<Protocol::NpcDeath> Dead(std::optional<double> a_day = std::nullopt) const
		{
			std::vector<Protocol::NpcDeath> out;
			out.reserve(dead.size());
			for (const auto& [key, death] : dead) {
				out.push_back(Told(death, a_day));
			}
			return out;
		}

		void Clear()
		{
			said.clear();
			dead.clear();
			lastRunner.clear();
			unsaid.clear();
		}

		// The entries it keeps in all, for a soak's log.
		[[nodiscard]] std::size_t Size() const { return said.size() + dead.size() + lastRunner.size() + unsaid.size(); }

	private:
		struct Fallen
		{
			Protocol::NpcDeath death;
			Clock::time_point  at{};
			bool               late = false;  // taken from the game that ran it a moment before (Death::kLate)
			std::optional<double> day;        // the session's day it died on
		};
		// With how long ago it was, in whole hours.
		[[nodiscard]] static Protocol::NpcDeath Told(const Fallen& a_fallen, std::optional<double> a_day)
		{
			auto       death = a_fallen.death;
			const auto hours = a_day && a_fallen.day ? (*a_day - *a_fallen.day) * 24.0 : 0.0;
			death.ago = static_cast<std::uint32_t>(std::clamp(hours, 0.0, 1.0e9));
			return death;
		}
		struct Was
		{
			std::uint32_t     player = 0;
			Clock::time_point at{};
		};

		std::map<Protocol::NpcKey, float> said;        // each NPC's runner's last word, while it is run
		std::map<Protocol::NpcKey, Fallen> dead;
		std::map<Protocol::NpcKey, Was>   lastRunner;  // who ran each NPC that changed hands in the last DEATH_GRACE
		std::map<Protocol::NpcKey, std::vector<Unsaid>> unsaid;  // each NPC's runner's blows dealt since its last word (Dealt)
	};
}
