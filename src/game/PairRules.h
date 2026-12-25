#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

// Kill moves and every other paired animation (docs/DESIGN.md, "Kill moves and paired animations"): the rules, free of
// the game (src/game/Pairs.h is the game's side; tests/PairTests.cpp).
//
// A paired animation is one idle the engine plays on two actors together, the second placed against the first and both
// halves in step: every kill move (each weapon's, a sneak kill, an unarmed one, a bow's bash, a creature's: a wolf's, a
// bear's, a sabre cat's, a troll's, a draugr's, a dragon's bite-and-throw; a werewolf's, a vampire lord's) and a vampire's
// feeding. Played as two actors' graph events it would come apart: the second actor's half is the engine's, chosen and
// placed by the pairing, and neither half's own events mean anything on one actor alone. So the class is said as one:
// - Said: the game that runs the actor that begins one (its player, an NPC it runs: a follower, a creature, a dragon, a
//   summon) says it once (Outbox), naming the other actor as the session names it, the idle by its record and its
//   animation event (a reader that lacks the record, a mod's kill move, finds it by the event: EventIndex), whether it
//   is a kill, and where it began. The game knows one began by the attacker's graph taking a paired idle's event
//   (RoleOf: the idles' events begin "pa_"; a kill move's hold "KillMove"); an actor its kill move flag says is in one,
//   whose event was never heard, is said by the idle its process played last only when that idle is fresh (it changed
//   since its flag was last down: an old pair's idle stays an actor's until its next idle), it is not held by a friend's
//   pair, and the other actor does not look like the attacker too (JudgeByFlag).
// - Not played twice: an actor in a pair (its kill move flag, a paired event lately, or held by one here) sends none of
//   its graph's events to the others as actions while it lasts; each game plays the whole pair itself.
// - Played: at the sender's moment plus the stand-in delay (Inbox), on the actors that show both sides here, when Judge
//   says so: the attacker a friend's stand-in or a copy (never our player or an NPC this game runs: its own game says
//   those), the victim a stand-in, a copy, or an NPC this game runs only when the pair kills it (the hit that kills it
//   reaches this game too, as a friend's hit on an NPC it runs); never our player. Both alive, neither in a pair here,
//   near each other and near where it began. The game it began in has chosen it already, by the idle's conditions (what is
//   in each hand, the race, and on most a throw of the dice, GetRandomPercent): they are not asked again here, where the
//   dice would refuse every other one.
// - Held: while the pair plays here its two actors are not placed by the update hooks and the engine's own update runs
//   for them (its pairing places them), from the play until both are out of it (Hold), at least MIN_HOLD and at most
//   MAX_HOLD; a pair that never took (neither in it by TAKE_WITHIN) is let go at once. The same for a pair the engine
//   plays here on one of ours with a copy (the copy victim of our player's sneak kill, of our follower's kill move, or
//   one handed over mid-move): the copy is held by the same rules, and its runner's actions meanwhile dropped. A friend's
//   pair that would hold more than MAX_HELD actors is not played (Full).
// - The death: the move kills its victim as it ends, and the engine deals that kill from its task queue, after the kill
//   move's flag is down and with the victim's health untouched, so by itself it looks like a script's kill. KillMoves
//   remembers whose move each victim was in: one of ours kills its victim here (a copy's runner is told so), a friend's
//   played here on a copy leaves the death to the runner's word, on an NPC this game runs it is that NPC's death (NpcSync's
//   kill hook).
namespace PairRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto  STALE = 2s;           // a friend's pair that waited longer is dropped: it is over there
	inline constexpr auto  SAY_AGAIN = 3s;       // one attacker's pair on one victim is said once in this long
	inline constexpr auto  FLAG_GRACE = 300ms;   // an attacker in a kill move with no event heard is said by its idle after
	// An attacker's pair event is heard before the engine names its victim: the graph hook runs ahead of the event's handler
	// (+6E2250 at 1.7.104, ID 38048 +63D0F0 at 1.5.97), which on a "pa_Kill" event marks the victim in a kill move with the
	// attacker as its killer (SetInKillMove, +6CC740 / ID 37659 +6280D0: Actor::myKiller). One with no partner yet is asked
	// again each tick this long before it is not said.
	inline constexpr auto  PARTNER_WAIT = 1s;
	inline constexpr auto  EVENT_HOLD = 4s;      // an actor whose graph took a paired event keeps its events this long
	inline constexpr auto  MIN_HOLD = 500ms;     // a pair played here holds its actors at least this long
	inline constexpr auto  TRY_FOR = 1s;          // a friend's pair the engine would not play is tried again each tick this long
	inline constexpr auto  TAKE_WITHIN = 1500ms;  // ... and lets them go when neither is in it by then
	// ... and at most this long. The engine itself ends a kill move that found no end after fKillMoveMaxDuration (10 s in
	// the game's data, counted in the game's time: +728EC0), so its flag falls first; the longest take about five.
	inline constexpr auto  MAX_HOLD = 11s;
	// ... or this long for one of ours with a copy: our kill camera slows this game's time, so those ten seconds take longer.
	inline constexpr auto  MAX_OWN_HOLD = 45s;
	inline constexpr auto  KILL_AFTER = 2s;      // the kill of a kill move comes at most this long after both are out of it
	// ... or this long once its victim was laid down in it (Knocks::StayDown), its attacker still in it: that one plays the move
	// out, half a second as a rule; one cut off in it is let go of.
	inline constexpr auto  LAID_HOLD = 4s;
	inline constexpr auto  FEED_HOLD = 6s;       // a pair that kills no one has no flag to end by: held this long
	inline constexpr float REACH = 400.0f;       // u: the attacker shown here is this near where it began
	inline constexpr float PAIR_REACH = 300.0f;  // u: the victim shown here is this near the attacker,
	inline constexpr float BODY = 60.0f;         // u: ... two people being this far across; a bigger body (a dragon, a mammoth)
	inline constexpr float MORE_REACH = 900.0f;  // u: ... reaches further by what it is more, at most this (MoreReach)
	inline constexpr std::size_t MAX_HELD = 16;  // actors held by pairs at once (eight pairs)

	// ---- which events are a pair's ----

	enum class Role : std::uint8_t
	{
		kNone,      // no pair's event
		kAttacker,  // the idle's own event, on the actor that begins it ("pa_KillMove1HMDecap")
		kVictim,    // the event the engine sends the other actor ("KillMove1HMDecap", "PairedKillTarget")
		kEnd,       // the pair's end ("PairEnd", "PairedStop", "KillMoveEnd")
	};

	[[nodiscard]] inline std::string Lower(std::string_view a_text)
	{
		std::string out(a_text.size(), '\0');
		std::ranges::transform(a_text, out.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
		return out;
	}

	// Whether an event heard with no partner yet is asked again (PARTNER_WAIT).
	[[nodiscard]] inline bool PartnerWaits(Clock::time_point a_heard, Clock::time_point a_now)
	{
		return a_now - a_heard < PARTNER_WAIT;
	}

	// Whether a graph event (lower case) is getting on or off a mount, or riding one: "pa_HorseEnter" is a paired idle's
	// event (the rider and the horse), but each game's engine seats a rider itself (Riding; NpcRules::MountEvent), so it
	// is never a pair to say. The rig saw the ride step's mount said as a pair (attacker the horse, victim the rider) and
	// refused noIdle on the other side. Names that, less a "pa_", start with "horse", or hold "mount" or "dragonrid", and
	// are no kill move (a kill move's name holds "killmove", whoever it is done from).
	[[nodiscard]] inline bool MountName(std::string_view a_lower)
	{
		if (a_lower.find("killmove") != std::string_view::npos) {
			return false;
		}
		if (a_lower.starts_with("pa_")) {
			a_lower.remove_prefix(3);
		}
		return a_lower.starts_with("horse") || a_lower.find("mount") != std::string_view::npos || a_lower.find("dragonrid") != std::string_view::npos;
	}

	// What part of a pair an event of an actor's graph is, by its name in any case: the paired idles' events begin "pa_"
	// (Skyrim's behavior names every paired idle so, and mods' follow it), a kill move's name holds "killmove", and the
	// engine's own pairing events begin "paired" or "pair".
	[[nodiscard]] inline Role RoleOf(std::string_view a_event)
	{
		if (a_event.empty() || a_event.size() > Protocol::MAX_EVENT_NAME) {
			return Role::kNone;
		}
		const auto name = Lower(a_event);
		if (MountName(name)) {
			return Role::kNone;
		}
		if (name == "pairend" || name == "pairedstop" || name == "killmoveend" || name == "pairedend") {
			return Role::kEnd;
		}
		// The engine names the other actor's event itself: the attacker's without its "pa_" (+54F980), so the victim of
		// "pa_KillMove1HMDecap" takes "KillMove1HMDecap". Every kill move idle of the game's data but one is a "pa_".
		if (name == "pairedkilltarget" || name.starts_with("pairedtarget") || name.starts_with("killmove")) {
			return Role::kVictim;
		}
		if (name.starts_with("pa_") || name.find("killmove") != std::string::npos || name.starts_with("paired")) {
			return Role::kAttacker;
		}
		return Role::kNone;
	}

	[[nodiscard]] inline bool PairEvent(std::string_view a_event)
	{
		return RoleOf(a_event) != Role::kNone;
	}

	// Whether an actor's graph events stay in this game now: it is in a kill move (its flag), its graph took a pair's
	// event within EVENT_HOLD, or a pair played here holds it. Its game plays the whole pair (each game plays its own).
	[[nodiscard]] inline bool EventsStayHere(bool a_inKillMove, std::optional<Clock::time_point> a_lastPairEvent, bool a_heldHere, Clock::time_point a_now)
	{
		return a_inKillMove || a_heldHere || (a_lastPairEvent && a_now - *a_lastPairEvent <= EVENT_HOLD);
	}

	// What kind of pair it is, for the counts: a kill move, a sneak kill, or one that kills no one (a feeding).
	enum class Kind : std::uint8_t
	{
		kKill,
		kSneak,
		kOther,
		kCount,
	};
	inline constexpr std::array<std::string_view, static_cast<std::size_t>(Kind::kCount)> KIND_NAMES{ "kill", "sneak", "other" };

	[[nodiscard]] constexpr Kind KindOf(std::uint8_t a_flags)
	{
		if ((a_flags & Protocol::kPairKill) == 0) {
			return Kind::kOther;
		}
		return (a_flags & Protocol::kPairSneak) != 0 ? Kind::kSneak : Kind::kKill;
	}

	[[nodiscard]] constexpr std::string_view NameOf(Kind a_kind)
	{
		const auto i = static_cast<std::size_t>(a_kind);
		return i < KIND_NAMES.size() ? KIND_NAMES[i] : "?";
	}

	struct KindCounts
	{
		std::array<std::uint64_t, static_cast<std::size_t>(Kind::kCount)> n{};

		void Add(Kind a_kind) { ++n[static_cast<std::size_t>(a_kind)]; }
		[[nodiscard]] std::uint64_t Of(Kind a_kind) const { return n[static_cast<std::size_t>(a_kind)]; }
		[[nodiscard]] std::uint64_t Total() const { return n[0] + n[1] + n[2]; }
		// "kill:2,other:1"; "none" when there are none.
		[[nodiscard]] std::string Line() const
		{
			std::string out;
			for (std::size_t i = 0; i < n.size(); ++i) {
				if (n[i] != 0) {
					out += (out.empty() ? "" : ",") + std::string{ KIND_NAMES[i] } + ":" + std::to_string(n[i]);
				}
			}
			return out.empty() ? "none" : out;
		}
	};

	// ---- saying ours ----

	// A side as an ordered key (a map's).
	[[nodiscard]] inline auto SideKey(const Protocol::PairSide& a_side)
	{
		return std::tuple{ a_side.player, a_side.npc.id, a_side.npc.spawner };
	}

	// Each attacker's pair said once: the same attacker on the same victim again within SAY_AGAIN is the same pair (its
	// events and its flag both tell it, a frame apart); on another victim it is another pair.
	class Outbox
	{
	public:
		// True when a_pair is to be said (and it is kept to be sent); false when it was said already.
		bool Say(const Protocol::Pair& a_pair, Clock::time_point a_now)
		{
			const auto key = SideKey(a_pair.attacker);
			if (const auto it = last.find(key); it != last.end() && it->second.victim == a_pair.victim && a_now - it->second.at < SAY_AGAIN) {
				++coalesced;
				return false;
			}
			last[key] = { a_pair.victim, a_now };
			victims[SideKey(a_pair.victim)] = a_now;
			if (queue.size() >= MAX_QUEUED) {
				++dropped;
				return false;
			}
			queue.push_back(a_pair);
			++said;
			return true;
		}

		// Whether the attacker said a pair within SAY_AGAIN (its flag poll does not say it again by its idle).
		[[nodiscard]] bool SaidLately(const Protocol::PairSide& a_attacker, Clock::time_point a_now) const
		{
			const auto it = last.find(SideKey(a_attacker));
			return it != last.end() && a_now - it->second.at < SAY_AGAIN;
		}

		// Whether a_side was the victim of a pair said within SAY_AGAIN (its own kill move flag is the victim's, not a pair of
		// its own).
		[[nodiscard]] bool VictimLately(const Protocol::PairSide& a_side, Clock::time_point a_now) const
		{
			const auto it = victims.find(SideKey(a_side));
			return it != victims.end() && a_now - it->second < SAY_AGAIN;
		}

		// What is to be sent, in messages of at most MAX_PAIRS.
		[[nodiscard]] std::vector<Protocol::Pairs> Take()
		{
			std::vector<Protocol::Pairs> out;
			while (!queue.empty()) {
				Protocol::Pairs msg;
				while (!queue.empty() && msg.pairs.size() < Protocol::MAX_PAIRS) {
					msg.pairs.push_back(std::move(queue.front()));
					queue.pop_front();
				}
				out.push_back(std::move(msg));
			}
			return out;
		}

		// Forgets attackers said longer ago than SAY_AGAIN (a fight's NPCs come and go).
		void Prune(Clock::time_point a_now)
		{
			std::erase_if(last, [&](const auto& a_entry) { return a_now - a_entry.second.at >= SAY_AGAIN; });
			std::erase_if(victims, [&](const auto& a_entry) { return a_now - a_entry.second >= SAY_AGAIN; });
		}

		void Clear()
		{
			last.clear();
			victims.clear();
			queue.clear();
		}

		std::uint64_t said = 0;
		std::uint64_t coalesced = 0;
		std::uint64_t dropped = 0;

	private:
		static constexpr std::size_t MAX_QUEUED = 64;
		struct Said
		{
			Protocol::PairSide victim;
			Clock::time_point  at;
		};
		std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, Said> last;
		std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, Clock::time_point> victims;
		std::deque<Protocol::Pair>                                             queue;
	};

	// An attacker found by its kill move flag alone (no event of its heard), judged by the idle its process played last.
	// That idle stays the actor's until its next one, so it can be an old pair's: a player who did a kill move minutes ago
	// and is now a draugr's victim still names that kill move's idle. So it is said only when:
	// - it is not held by a pair played here (then it is in a friend's pair, not one of its own);
	// - its last idle is a pair's attacker idle;
	// - that idle is fresh: it changed since its flag was last down (IdleMemory; one never seen with its flag down is not
	//   known fresh);
	// - the other actor's last idle is not the same one (both naming it, neither can be told the attacker: the engine may
	//   give the victim the idle too);
	// - the other actor is not itself in a kill move with a pair's attacker idle that may be fresh (two that each look
	//   like the attacker: neither is said). An actor of ours whose idle is stale is no rival, so the order the actors are
	//   judged in never changes who is said.
	struct FlagSide
	{
		std::uint32_t       idle = 0;  // the idle its process played last (0: none)
		std::string_view    event;     // that idle's animation event
		bool                inKillMove = false;
		std::optional<bool> fresh;         // ours: its idle changed since its flag was last down; none: not ours (not known)
		bool                held = false;  // held by a pair played here
	};

	enum class ByFlag : std::uint8_t
	{
		kSay,
		kNotPaired,  // its last idle is no pair's (it is the victim, or its idle is not known)
		kAmbiguous,  // both name the same idle, or the other looks like the attacker too
		kStale,      // its pair's idle is an old one (it did not change since its flag was last down)
		kHeld,       // a pair played here holds it: a friend's pair
	};

	[[nodiscard]] inline ByFlag JudgeByFlag(const FlagSide& a_own, const FlagSide& a_other)
	{
		if (a_own.held) {
			return ByFlag::kHeld;
		}
		if (a_own.idle == 0 || RoleOf(a_own.event) != Role::kAttacker) {
			return ByFlag::kNotPaired;
		}
		if (a_own.fresh != true) {
			return ByFlag::kStale;
		}
		if (a_other.idle == a_own.idle) {
			return ByFlag::kAmbiguous;
		}
		if (a_other.inKillMove && a_other.idle != 0 && RoleOf(a_other.event) == Role::kAttacker && a_other.fresh != false) {
			return ByFlag::kAmbiguous;
		}
		return ByFlag::kSay;
	}

	// Each of ours' idle at rest, for JudgeByFlag's freshness: the idle it had when its kill move flag last fell (or when it
	// was first seen with it down), and any idle it took since that is no pair's (a pair's idle taken while the flag is
	// still down is the one about to begin: not taken as at rest). Its idle is fresh when it is not that one.
	class IdleMemory
	{
	public:
		// Once a tick for each of ours: its kill move flag, its last idle and whether that idle is a pair's attacker idle.
		void Note(std::uint32_t a_id, bool a_inKillMove, std::uint32_t a_idle, bool a_pairIdle)
		{
			auto& one = rest[a_id];
			if (!a_inKillMove && (!one.known || one.wasUp || !a_pairIdle)) {
				one.idle = a_idle;
				one.known = true;
			}
			one.wasUp = a_inKillMove;
		}

		// Whether a_idle is not the one a_id had at rest (false when it was never seen at rest).
		[[nodiscard]] bool Fresh(std::uint32_t a_id, std::uint32_t a_idle) const
		{
			const auto it = rest.find(a_id);
			return it != rest.end() && it->second.known && it->second.idle != a_idle;
		}

		// Forgets each actor a_gone says is no longer ours.
		template <class Gone>
		void Forget(Gone a_gone)
		{
			std::erase_if(rest, [&](const auto& a_entry) { return a_gone(a_entry.first); });
		}

		void Clear() { rest.clear(); }
		[[nodiscard]] std::size_t Size() const { return rest.size(); }

	private:
		struct Rest
		{
			std::uint32_t idle = 0;
			bool          known = false;
			bool          wasUp = false;
		};
		std::unordered_map<std::uint32_t, Rest> rest;
	};

	// ---- finding an idle by its event ----

	// The load order's paired idles by their animation event, in any case: a pair whose record this game lacks (a mod's,
	// or 0 on the wire) is played by the first idle (lowest id) with that event.
	class EventIndex
	{
	public:
		void Add(std::string_view a_event, std::uint32_t a_id)
		{
			if (a_id == 0 || a_event.empty()) {
				return;
			}
			auto [it, fresh] = ids.try_emplace(Lower(a_event), a_id);
			if (!fresh && a_id < it->second) {
				it->second = a_id;
			}
		}

		[[nodiscard]] std::optional<std::uint32_t> Find(std::string_view a_event) const
		{
			const auto it = ids.find(Lower(a_event));
			return it != ids.end() ? std::optional{ it->second } : std::nullopt;
		}

		[[nodiscard]] std::size_t Size() const { return ids.size(); }
		void Clear() { ids.clear(); }

	private:
		std::unordered_map<std::string, std::uint32_t> ids;
	};

	// ---- playing a friend's ----

	// A friend's pairs, each due when the actors that show it are drawn at the moment it began (the stand-ins' delay
	// behind); one that waited longer than STALE is dropped.
	class Inbox
	{
	public:
		static constexpr std::size_t MAX = 32;

		void Push(const Protocol::Pair& a_pair, std::uint32_t a_sender, std::optional<Clock::time_point> a_at, Clock::time_point a_now)
		{
			const auto at = (std::min)(a_at.value_or(a_now), a_now + STALE);  // a clock read wrong never holds the queue up
			const auto pos = std::upper_bound(queue.begin(), queue.end(), at, [](Clock::time_point a_t, const Entry& a_e) { return a_t < a_e.at; });
			queue.insert(pos, Entry{ at, a_sender, a_pair });
			while (queue.size() > MAX) {
				queue.pop_front();
				++dropped;
			}
		}

		struct Due
		{
			std::uint32_t  sender = 0;
			Protocol::Pair pair;
		};

		// The pairs due when their actors are drawn at a_drawn (now less the delay), in their order.
		[[nodiscard]] std::vector<Due> Take(Clock::time_point a_drawn)
		{
			std::vector<Due> out;
			while (!queue.empty() && queue.front().at <= a_drawn) {
				if (a_drawn - queue.front().at > STALE) {
					++late;
				} else {
					out.push_back({ queue.front().sender, std::move(queue.front().pair) });
				}
				queue.pop_front();
			}
			return out;
		}

		// A player left: their pairs go.
		void Forget(std::uint32_t a_sender)
		{
			std::erase_if(queue, [&](const Entry& a_e) { return a_e.sender == a_sender; });
		}

		void Clear() { queue.clear(); }
		[[nodiscard]] std::size_t Size() const { return queue.size(); }

		std::uint64_t late = 0;
		std::uint64_t dropped = 0;

	private:
		struct Entry
		{
			Clock::time_point at;
			std::uint32_t     sender = 0;
			Protocol::Pair    pair;
		};
		std::deque<Entry> queue;
	};

	// What shows a side of a pair here.
	enum class Shown : std::uint8_t
	{
		kNone,       // nothing here (not loaded, no stand-in, no copy)
		kOurPlayer,  // our player
		kStandIn,    // a friend's stand-in
		kCopy,       // a copy of an NPC another game runs
		kRunHere,    // an NPC this game runs
	};

	// The engine's own yes to a kill move of one actor on another (+6C9200: the next blow would kill), kept or refused. On a friend's
	// stand-in it is refused, whoever strikes: an NPC of ours may fight one (PeaceRules::Foe), and no blow here kills their player.
	// So it is on a body a spell in another game has up (a_raisedElsewhere), whoever's: no kill here puts it down, its caster's game
	// does, and the engine stops the attacker of a pair whose victim is let out of it alive (+54F110). The plain blow is sent there.
	[[nodiscard]] constexpr bool MayPickKill(bool a_engineSays, bool a_victimStandIn, bool a_raisedElsewhere, bool a_weAsk)
	{
		return a_engineSays && ((!a_victimStandIn && !a_raisedElsewhere) || a_weAsk);  // a_weAsk: a pair this mod plays itself, whose idle's conditions ask the same
	}

	struct Facts
	{
		Shown attacker = Shown::kNone;
		Shown victim = Shown::kNone;
		bool  attackerAlive = true;
		bool  victimAlive = true;
		bool  attackerBusy = false;  // already in a pair (a kill move, or held by one here), or in furniture or a saddle
		bool  victimBusy = false;
		bool  victimEssential = false;  // kept from dying: the engine never picks a kill move on one (+674030)
		float apart = 0.0f;           // u: between the two actors here
		float more = 0.0f;            // u: how much further their bodies reach than two people's (MoreReach)
		float drift = 0.0f;           // u: the attacker here from where the pair began
		bool  kill = false;           // the pair kills its victim (Protocol::kPairKill)
		bool  idleFound = false;      // the idle, by its record or its event
		bool  full = false;           // no room left to hold both actors (MAX_HELD)
	};

	enum class Verdict : std::uint8_t
	{
		kPlay,
		kNoAttacker,
		kNoVictim,
		kAttackerOurs,    // our player or an NPC we run: our game says its own (the sender's book was behind)
		kVictimOurPlayer, // never: our player's fights are our game's
		kVictimOurs,      // an NPC we run, in a pair that does not kill it: its own AI is this game's
		kDead,
		kBusy,
		kFar,
		kNoIdle,
		kFull,            // MAX_HELD actors held already: not played, rather than played unheld and pulled apart by its states
		kEssential,       // an NPC we run that is essential here: a move that kills it would leave it lying in its pose, alive
		kCount,
	};
	inline constexpr std::array<std::string_view, static_cast<std::size_t>(Verdict::kCount)> VERDICT_NAMES{ "play", "noAttacker", "noVictim", "attackerOurs",
		"victimOurPlayer", "victimOurs", "dead", "busy", "far", "noIdle", "full", "essential" };

	[[nodiscard]] constexpr std::string_view NameOf(Verdict a_verdict)
	{
		const auto i = static_cast<std::size_t>(a_verdict);
		return i < VERDICT_NAMES.size() ? VERDICT_NAMES[i] : "?";
	}

	// How much further than two people's two bodies reach, by the half width or length of each (the engine's bounds).
	[[nodiscard]] inline float MoreReach(float a_attackerHalf, float a_victimHalf)
	{
		const auto more = [](float a_half) { return std::isfinite(a_half) ? (std::max)(a_half - BODY, 0.0f) : 0.0f; };
		return (std::min)(more(a_attackerHalf) + more(a_victimHalf), MORE_REACH);
	}

	[[nodiscard]] inline Verdict Judge(const Facts& a_facts)
	{
		if (a_facts.attacker == Shown::kNone) {
			return Verdict::kNoAttacker;
		}
		if (a_facts.attacker == Shown::kOurPlayer || a_facts.attacker == Shown::kRunHere) {
			return Verdict::kAttackerOurs;
		}
		if (a_facts.victim == Shown::kNone) {
			return Verdict::kNoVictim;
		}
		if (a_facts.victim == Shown::kOurPlayer) {
			return Verdict::kVictimOurPlayer;
		}
		if (a_facts.victim == Shown::kRunHere && !a_facts.kill) {
			return Verdict::kVictimOurs;
		}
		if (!a_facts.attackerAlive || !a_facts.victimAlive) {
			return Verdict::kDead;
		}
		if (a_facts.victim == Shown::kRunHere && a_facts.victimEssential) {
			return Verdict::kEssential;
		}
		if (a_facts.attackerBusy || a_facts.victimBusy) {
			return Verdict::kBusy;
		}
		if (!(a_facts.apart <= PAIR_REACH + a_facts.more) || !(a_facts.drift <= REACH)) {
			return Verdict::kFar;
		}
		if (!a_facts.idleFound) {
			return Verdict::kNoIdle;
		}
		if (a_facts.full) {
			return Verdict::kFull;
		}
		return Verdict::kPlay;
	}

	struct VerdictCounts
	{
		std::array<std::uint64_t, static_cast<std::size_t>(Verdict::kCount)> n{};

		void Add(Verdict a_verdict) { ++n[static_cast<std::size_t>(a_verdict)]; }
		[[nodiscard]] std::uint64_t Of(Verdict a_verdict) const { return n[static_cast<std::size_t>(a_verdict)]; }
		// The refusals only ("far:1,dead:2"); "none" when there were none.
		[[nodiscard]] std::string Refused() const
		{
			std::string out;
			for (std::size_t i = 1; i < n.size(); ++i) {
				if (n[i] != 0) {
					out += (out.empty() ? "" : ",") + std::string{ VERDICT_NAMES[i] } + ":" + std::to_string(n[i]);
				}
			}
			return out.empty() ? "none" : out;
		}
	};

	// ---- holding a pair played here ----

	enum class Hold : std::uint8_t
	{
		kHold,    // still playing: not placed, the engine's update
		kEnded,   // both out of it: placed by their states again
		kNoTake,  // neither was ever in it: the play did not take
		kGaveUp,  // MAX_HOLD (MAX_OWN_HOLD) passed
		kCut,     // LAID_HOLD passed since its victim was laid down in it
	};

	// Whether a graph event the engine sends the attacker of a friend's kill move played here is kept from it: its victim is laid
	// down in the move (Knocks::StayDown), which takes that one's graph out of its clip. The engine then ends the pair for the other
	// (+54F110, ID 32797; SE +4EC870): "PairedStop", unless one of the two is dead. Ours is as good as dead, but alive to the engine:
	// the attacker would be stopped short of the clip's KillMoveEnd, and stand there with its kill move flag up.
	[[nodiscard]] inline bool KeptFromAttacker(std::string_view a_event, bool a_victimLaid) { return a_victimLaid && Lower(a_event) == "pairedstop"; }

	// ---- whose kill move a kill is ----

	// The kill a kill move ends in comes after it: the move's end (KillMoveEnd, +7CE420 to +6CC840) asks for the victim's
	// kill by the attacker the engine marked, clears the kill move flag at once, and the kill is dealt later from the
	// engine's task queue (+6779C0, +668030), the victim's health as it was before the move. So whose move each victim was in
	// is kept: seen while it is held for the pair or in it, and for KILL_AFTER more. Any thread asks: the caller locks.
	enum class Whose : std::uint8_t
	{
		kNone,     // no kill move's kill
		kOurs,     // our player's, or that of an NPC this game runs
		kFriends,  // a friend's pair played here
	};

	// Whether the copy such a kill was held on stays down until its runner's word (Knocks::StayDown): a friend's alone. Ours
	// on a friend's companion was no kill (friendly fire is off): it gets up.
	[[nodiscard]] constexpr bool StaysDown(Whose a_whose) { return a_whose == Whose::kFriends; }

	// Whether that copy is laid down now. In a friend's pair at once: "PairedStop" is kept from its attacker (KeptFromAttacker). In
	// one of ours (a body a friend has up: a mod or a script began it, MayPickKill) only once its attacker is out of the move, or
	// they would be stopped short in it, the flag up; our longest hold is the longest wait.
	[[nodiscard]] constexpr bool LaysNow(bool a_ours, bool a_attackerIn, Clock::duration a_waited) { return !a_ours || !a_attackerIn || a_waited >= MAX_OWN_HOLD; }

	// Whether a kill of this pair's victim is still its move's: the victim is in it (its flag), or was laid down in it, its flag down
	// since. Such a one's graph can ask for its kill once more as the pair is let go (KillMoveEnd, +6CC840, ID 38614): the friend's
	// move's again, held here, never a script's that its runner would be told of.
	[[nodiscard]] constexpr bool StillItsMove(bool a_kill, bool a_victimIn, bool a_victimLaid) { return a_kill && (a_victimIn || a_victimLaid); }

	class KillMoves
	{
	public:
		void Seen(std::uint32_t a_victim, std::uint32_t a_attacker, bool a_ours, Clock::time_point a_now) { moves[a_victim] = { a_attacker, a_ours, a_now }; }

		// Whose kill move a kill of a_victim by a_attacker is.
		[[nodiscard]] Whose Of(std::uint32_t a_victim, std::uint32_t a_attacker, Clock::time_point a_now) const
		{
			const auto it = moves.find(a_victim);
			if (it == moves.end() || a_attacker == 0 || it->second.attacker != a_attacker || a_now - it->second.at > KILL_AFTER) {
				return Whose::kNone;
			}
			return it->second.ours ? Whose::kOurs : Whose::kFriends;
		}

		void Forget(Clock::time_point a_now)
		{
			std::erase_if(moves, [&](const auto& a_entry) { return a_now - a_entry.second.at > KILL_AFTER; });
		}

		void Clear() { moves.clear(); }
		[[nodiscard]] std::size_t Size() const { return moves.size(); }

	private:
		struct Move
		{
			std::uint32_t     attacker = 0;
			bool              ours = false;
			Clock::time_point at{};
		};
		std::unordered_map<std::uint32_t, Move> moves;
	};

	// Whose kill move an NPC we run was in last: whom the engine named its killer while it was in it. Each move is asked anew: one
	// that outlived a player's move and then begins its own (an attacker is in a kill move too, and has no killer) is not theirs.
	class MoveOwner
	{
	public:
		static constexpr auto HOLD = 3s;  // the kill can come this long after the move's flag went

		void Seen(bool a_in, std::optional<std::uint32_t> a_named, Clock::time_point a_now)
		{
			if (a_in) {
				if (!in) {
					whose.reset();
				}
				if (a_named) {
					whose = a_named;
				}
				at = a_now;
			}
			in = a_in;
		}

		[[nodiscard]] std::optional<std::uint32_t> Whose(Clock::time_point a_now) const { return whose && a_now - at <= HOLD ? whose : std::nullopt; }

	private:
		std::optional<std::uint32_t> whose;
		Clock::time_point            at{};
		bool                         in = false;
	};

	// How far apart the two of a pair are while both are in it: at its first sight, a second in, and at its last. The first is only
	// where they stood; the engine draws them together from there, so the later two say whether the move is played body to body.
	struct Apart
	{
		static constexpr auto LATER = 1s;

		float first = -1.0f;
		float later = -1.0f;
		float last = -1.0f;

		void Seen(float a_units, Clock::duration a_since)
		{
			if (first < 0.0f) {
				first = a_units;
			}
			if (later < 0.0f && a_since >= LATER) {
				later = a_units;
			}
			last = a_units;
		}

		[[nodiscard]] std::string Text() const
		{
			const auto units = [](float a_units) { return a_units < 0.0f ? std::string{ "-" } : std::format("{:.0f}", a_units); };
			return units(first) + "/" + units(later) + "/" + units(last);
		}
	};

	// What was heard of the engine while it was asked to play a pair (Pairs.cpp's hooks), and which of its checks said no.
	struct Asked
	{
		bool          heard = true;    // the begin is hooked: without it only a want of room is known
		bool          began = false;   // the pair's begin came to its check of place (+54E170)
		std::uint32_t clips = 0;       // ... with this many clips in it: one an actor, in the actor's own graph
		bool          placed = false;  // ... and that check said yes
		bool          noRoom = false;  // ... or no, for want of room
		bool          cold = false;    // a clip of it was not in memory: asked for
		std::string   turnedAway;      // "<who> <event>": an event of it an actor's graph did not take
	};

	[[nodiscard]] inline std::string WhyNot(const Asked& a_asked)
	{
		if (!a_asked.heard) {
			return a_asked.noRoom ? "no room there" : "why is not known, the begin of a pair is not hooked";
		}
		if (!a_asked.began) {
			return a_asked.turnedAway.empty() ? "it did not begin: refused of the attacker, or one of them is in a pair already" : "not taken as a pair, the graph's no to " + a_asked.turnedAway;
		}
		if (a_asked.noRoom && !a_asked.placed) {
			return "no room there";
		}
		if (a_asked.clips < 2) {
			return "one of them has no clip of it, or is down or dead";
		}
		if (!a_asked.placed) {
			return a_asked.cold ? "a clip of it not loaded yet" : "no place found for the one against the other";
		}
		return a_asked.turnedAway.empty() ? "after its place was found" : "the graph's no to " + a_asked.turnedAway;
	}

	// The clips of pairs asked for here that were not in memory. The engine asks for the file as a pair begins and, when the pair
	// cannot begin without it, gives it up at once (+BE8630, +BE8940), so asked again each tick it never comes. Each is held by a
	// count of our own from the first time, until CLIP_HOLD after it was last asked for.
	inline constexpr auto        CLIP_HOLD = 5s;
	inline constexpr auto        COLD_FOR = 2s;  // a friend's pair waiting for its clip is tried this long, not TRY_FOR
	inline constexpr std::size_t MAX_CLIPS = 16;

	class ClipHolds
	{
	public:
		using File = std::array<std::uint32_t, 3>;  // the engine's name of an animation file

		// True: held from now, a count of it to be taken. False: held already (for longer now), or too many.
		bool Hold(const File& a_file, Clock::time_point a_now)
		{
			if (const auto it = std::ranges::find(held, a_file, &Entry::file); it != held.end()) {
				it->until = a_now + CLIP_HOLD;
				return false;
			}
			if (held.size() >= MAX_CLIPS) {
				return false;
			}
			held.push_back({ a_file, a_now + CLIP_HOLD });
			return true;
		}

		// Those over (a_all: every one), each to be given back once.
		[[nodiscard]] std::vector<File> Take(Clock::time_point a_now, bool a_all)
		{
			std::vector<File> out;
			std::erase_if(held, [&](const Entry& a_entry) {
				if (!a_all && a_now < a_entry.until) {
					return false;
				}
				out.push_back(a_entry.file);
				return true;
			});
			return out;
		}

	private:
		struct Entry
		{
			File              file{};
			Clock::time_point until{};
		};
		std::vector<Entry> held;
	};

	// Whether a friend's pair the engine would not play at a_since is given up now.
	[[nodiscard]] constexpr bool GivesUp(Clock::time_point a_since, bool a_cold, Clock::time_point a_now) { return a_now - a_since >= (a_cold ? COLD_FOR : TRY_FOR); }

	// The two actors of a friend's pair being played here, whose place in it the engine is not to refuse for a wall or a table:
	// the game the pair began in found the room, and here a body can stand a little elsewhere (RoomHook, Pairs.cpp). By the
	// address of their body in the physics world, only compared, never read; for as long as a pair may take to begin.
	class RoomLent
	{
	public:
		void Lend(std::uintptr_t a_body, Clock::time_point a_now)
		{
			if (a_body == 0) {
				return;
			}
			auto at = std::ranges::find(lent, a_body, &Entry::body);
			if (at == lent.end()) {
				at = std::ranges::min_element(lent, {}, &Entry::until);  // a free one, else the one that ends first
			}
			*at = { a_body, a_now + TAKE_WITHIN };
		}

		[[nodiscard]] bool Has(std::uintptr_t a_body, Clock::time_point a_now) const
		{
			return a_body != 0 && std::ranges::any_of(lent, [&](const Entry& a_entry) { return a_entry.body == a_body && a_now < a_entry.until; });
		}

		void Clear() { lent = {}; }

	private:
		struct Entry
		{
			std::uintptr_t    body = 0;
			Clock::time_point until{};
		};
		std::array<Entry, MAX_HELD> lent{};
	};

	// What becomes of a kill here of one that another game runs, or of a friend's stand-in, when it is a kill move's.
	enum class MoveKill : std::uint8_t
	{
		kNotOne,     // no kill move's: judged as any other kill
		kDies,       // ours on a copy: it dies in the move, and its runner is told
		kHeld,       // a friend's on a copy: its runner's word kills it, and nothing is owed
		kStandIn,    // a stand-in's, whoever's: never; their player's game says what became of them
	};

	[[nodiscard]] constexpr MoveKill OnMoveKill(Whose a_whose, bool a_standIn, bool a_friendsCompanion)
	{
		if (a_whose == Whose::kNone) {
			return MoveKill::kNotOne;
		}
		if (a_standIn) {
			return MoveKill::kStandIn;
		}
		return a_whose == Whose::kOurs && !a_friendsCompanion ? MoveKill::kDies : MoveKill::kHeld;
	}

	// A friend's killing blow on an NPC we run, come while their kill move still plays here on it: the move kills it at its
	// end, and it is killed here only when the move did not, LATE_KILL after both were let go. Past LATE_FOR more it is let
	// be: another game ran it meanwhile (this game answered the blow, so the server gave it that game).
	inline constexpr auto LATE_KILL = 500ms;
	inline constexpr auto LATE_FOR = 5s;

	// When it is killed here if the move does not do it: put off for as long as it is held in the move.
	[[nodiscard]] constexpr Clock::time_point LateKillAt(Clock::time_point a_at, bool a_held, Clock::time_point a_now) { return a_held ? a_now + LATE_KILL : a_at; }

	enum class Late : std::uint8_t
	{
		kWait,   // the move may still do it: nothing is said of its health
		kKill,   // it outlived the move: killed now
		kLetBe,  // dead of it, essential here, or too late
	};

	[[nodiscard]] constexpr Late LateKill(Clock::time_point a_at, bool a_dead, bool a_essential, Clock::time_point a_now)
	{
		if (a_dead) {
			return Late::kLetBe;
		}
		if (a_now < a_at) {
			return Late::kWait;
		}
		return a_essential || a_now - a_at >= LATE_FOR ? Late::kLetBe : Late::kKill;
	}

	// A kill move of ours on a copy whose attacker is out of it while its victim, alive, is still in it: the two halves end
	// together, so this long after the victim's was cut off and will not end (the engine lets its flag go after ten seconds only).
	inline constexpr auto LEFT_ALONE = 2s;

	// ... and for this long at least it was cut off, not a tick behind (two flags the engine drops by its own timer, one after the other).
	inline constexpr auto CUT_OFF = 250ms;

	// How long the victim of a move was in it after its attacker was out, alive: kept when it is out too, begun anew when the
	// attacker is in it again.
	class Alone
	{
	public:
		void Seen(bool a_attackerIn, bool a_victimIn, bool a_victimDead, Clock::time_point a_now)
		{
			if (a_attackerIn) {
				attackerSeen = true;
				since.reset();
				lasted = {};
			} else if (attackerSeen && a_victimIn && !a_victimDead) {
				since = since.value_or(a_now);
				lasted = a_now - *since;
			}
		}

		[[nodiscard]] Clock::duration For() const { return lasted; }

	private:
		bool                             attackerSeen = false;
		std::optional<Clock::time_point> since;
		Clock::duration                  lasted{};
	};

	// Whether the victim of a pair of ours, let go now, is still owed its death: its attacker played the move out and it was cut off
	// in it. Not of a move broken off for both: the engine lets that victim live (its flag's timer only drops the flag, +728EC0,
	// ID 40050, and a stopped pair asks for no kill, +54F110). Nor when the attacker died in it, or on a friend's companion.
	[[nodiscard]] constexpr bool OwesKill(bool a_ours, bool a_kill, Clock::duration a_alone, bool a_attackerDead, bool a_friendsCompanion)
	{
		return a_ours && a_kill && a_alone >= CUT_OFF && !a_attackerDead && !a_friendsCompanion;
	}

	// One pair played here, from its play: a_in, whether either actor is in it now (a kill move's flag; for a pair that
	// kills no one there is none, and it is held FEED_HOLD); a_took, whether either was ever seen in it; a_ours: one of ours
	// with a copy, which our own kill camera may slow (MAX_OWN_HOLD); a_laidAt: when its victim was laid down in it, if it was.
	[[nodiscard]] inline Hold HoldStep(Clock::time_point a_since, Clock::time_point a_now, bool a_kill, bool a_in, bool a_took, bool a_ours = false,
		std::optional<Clock::time_point> a_laidAt = std::nullopt)
	{
		const auto age = a_now - a_since;
		if (!a_kill) {
			return age >= FEED_HOLD ? Hold::kEnded : Hold::kHold;
		}
		if (age >= (a_ours ? MAX_OWN_HOLD : MAX_HOLD)) {
			return Hold::kGaveUp;
		}
		if (a_in && a_laidAt && a_now - *a_laidAt >= LAID_HOLD) {
			return Hold::kCut;
		}
		if (!a_took && !a_in) {
			return age >= TAKE_WITHIN ? Hold::kNoTake : Hold::kHold;
		}
		if (!a_in && age >= MIN_HOLD) {
			return Hold::kEnded;
		}
		return Hold::kHold;
	}
}
