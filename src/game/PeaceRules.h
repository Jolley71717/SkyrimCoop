#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

// The world leaves a friend's stand-in alone, and a stand-in leaves the world alone (docs/DESIGN.md, "Players"): the
// rules, free of the game (src/game/StandInPeace.h is the game's side; tests/PeaceTests.cpp).
//
// A stand-in is a plain NPC to the engine. Every actor here (a guard, a townsperson, a creature, a dragon, a horse, a
// follower, a summon: all Characters) could pick it as a combat target, start a conversation with it, gather to watch it
// or flee from it, and its harmless blows could start a fight or an assault alarm that its friend's game never had.
// None of that is its friend: their fights, talks and crimes are settled in their own game. So the engine's asking
// about a stand-in is turned away where it asks (Refused), an actor seen fighting one all the same is told to stop
// (CalmBook), and every effect anyone puts on a stand-in is refused (JudgeMagic): friends' weapons, spells and shouts
// pass through each other, as the feature plan's "friendly fire off" says, until hits on a stand-in are sent to its
// friend's game.
namespace PeaceRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- who is a stand-in, for hooks on any thread ----

	// A set of form ids the engine's hooks read with no lock, on whatever thread the engine asks on (a combat job, an AI
	// job, the main thread). One writer at a time (the stand-ins' own lock). An id in the set before and after an Assign
	// is never missing from it in between, so a hook never lets a stand-in through while the set is written.
	template <std::size_t N>
	class IdSet
	{
	public:
		[[nodiscard]] bool Contains(std::uint32_t a_id) const noexcept
		{
			if (a_id == 0) {
				return false;
			}
			for (const auto& slot : slots) {
				if (slot.load(std::memory_order_acquire) == a_id) {
					return true;
				}
			}
			return false;
		}

		// The set becomes a_ids (0s and repeats ignored). False when more than N were given: the rest are left out.
		bool Assign(std::span<const std::uint32_t> a_ids) noexcept
		{
			const auto wanted = [&](std::uint32_t a_id) { return std::find(a_ids.begin(), a_ids.end(), a_id) != a_ids.end(); };
			for (auto& slot : slots) {
				const auto id = slot.load(std::memory_order_relaxed);
				if (id != 0 && !wanted(id)) {
					slot.store(0, std::memory_order_release);
				}
			}
			bool fits = true;
			for (const auto id : a_ids) {
				if (id == 0 || Contains(id)) {
					continue;
				}
				auto empty = std::find_if(slots.begin(), slots.end(), [](const auto& a_slot) { return a_slot.load(std::memory_order_relaxed) == 0; });
				if (empty == slots.end()) {
					fits = false;
					continue;
				}
				empty->store(id, std::memory_order_release);
			}
			return fits;
		}

		// a_id added (none: 0, there already, or no room). The same one writer as Assign.
		bool Add(std::uint32_t a_id) noexcept
		{
			if (a_id == 0 || Contains(a_id)) {
				return a_id != 0;
			}
			for (auto& slot : slots) {
				if (slot.load(std::memory_order_relaxed) == 0) {
					slot.store(a_id, std::memory_order_release);
					return true;
				}
			}
			return false;
		}

		[[nodiscard]] std::size_t Count() const noexcept
		{
			return static_cast<std::size_t>(std::count_if(slots.begin(), slots.end(), [](const auto& a_slot) { return a_slot.load(std::memory_order_relaxed) != 0; }));
		}

	private:
		std::array<std::atomic<std::uint32_t>, N> slots{};
	};

	// Stand-ins here and those on their way out: one per friend, and a few leaving. Far above any session's.
	inline constexpr std::size_t MAX_WATCHED = 64;
	// The NPCs this game runs that may fight a friend's stand-in (Foe): those loaded near our player, at most.
	inline constexpr std::size_t MAX_FOES = 256;

	// Whether an NPC this game runs may fight a friend's stand-in here: an enemy of the players. Its fight with the friend
	// is this game's to run (it is ours), as its fight with our player is: it picks the stand-in as a target and turns on
	// it when the friend strikes it, and the friend's game lands its blows on the friend (PlayerHitRules::CopyBlowLands),
	// while here they pass through the stand-in (the ghost flag). Alive, hostile to the players (to our player here, which
	// is what its factions and aggression say of any player), and never a guard (a stand-in's deeds are no crime here) nor
	// one of our player's teammates (a follower), nor one that is after our player for a crime of theirs and an enemy of
	// no other player (CrimeRules::OursAlone: a friend is not blamed for it). Every other NPC still leaves stand-ins alone
	// (Refused).
	[[nodiscard]] constexpr bool Foe(bool a_alive, bool a_guard, bool a_teammate, bool a_hostileToPlayers, bool a_forOursAlone)
	{
		return a_alive && !a_guard && !a_teammate && a_hostileToPlayers && !a_forOursAlone;
	}

	// ---- a foe turned on a friend's stand-in ----

	// A foe a friend struck turns on the friend's stand-in as the engine turns an actor on a target it is ordered to attack
	// (the player's command to a follower, +763170 ID 40814, and the combat behavior's, +8AC6E0 ID 48846): after
	// Actor::StartCombat puts the stand-in on its group's target list, a fixed target selector (CombatTargetSelectorFixed,
	// built by +862A40 ID 47197; SE ID 45924) at priority TURN_PRIORITY joins its combat controller's selectors. Its
	// CombatController::UpdateTarget (+5617A0, 33236) asks them in order and takes the first pick, so it beats the
	// standard selector, whose pick (+862040 -> +8622E0) scores the group's targets by detection, distance and the target
	// it has, and kept the player it was fighting (the rig: 8 hits, the target never changed). Each update the fixed
	// selector checks its target is still on the group's list (+862AD0, 47198) and is skipped once it is not (flag 2):
	// the standard pick takes over again.
	inline constexpr std::int32_t TURN_PRIORITY = 3;  // the engine's own for an ordered attack (both callers pass 3)
	// The foes held turned at once, at most (one selector each): far above a fight's.
	inline constexpr std::size_t MAX_TURNS = 64;

	enum class Turn : std::uint8_t
	{
		kNew,      // no turn held on it: turned on the stand-in
		kAlready,  // a live turn on the same stand-in: nothing more
		kReplace,  // a turn held on another stand-in, or one the engine let go: the old one released, a new one made
		kFull,     // MAX_TURNS held: no new one (the hit still starts the fight with the stand-in)
	};

	// What a friend's hit does with the foe's turn: a_held: a turn is held on that foe; a_live: it still steers it (its
	// controller is the foe's and it is not skipped); a_sameStandIn: it is on the striker's stand-in.
	[[nodiscard]] constexpr Turn TurnOf(bool a_held, bool a_live, bool a_sameStandIn, std::size_t a_heldCount)
	{
		if (a_held) {
			return a_live && a_sameStandIn ? Turn::kAlready : Turn::kReplace;
		}
		return a_heldCount >= MAX_TURNS ? Turn::kFull : Turn::kNew;
	}

	// Whether a held turn is kept at the sweep: its foe still here, alive and a foe, and the selector still steering it
	// (its controller the foe's: the engine's controller teardown, +560370 ID 33215, unhooks its selectors, and a new fight
	// is a new controller; and not skipped). Otherwise released (its release takes it off a controller it is still on).
	[[nodiscard]] constexpr bool KeepTurn(bool a_foeHere, bool a_foe, bool a_live)
	{
		return a_foeHere && a_foe && a_live;
	}

	// ---- what the engine asks an actor's AI about another ----

	enum class Ask : std::uint8_t
	{
		kTarget,  // may it be a combat target (Actor::CheckValidTarget)
		kTalk,    // start a conversation with it (Actor::InitiateDialogue)
		kWatch,   // gather to watch it (Actor::InitiateSpectator: a brawl's crowd)
		kFlee,    // flee from it (Actor::InitiateFlee)
		kAttack,  // may it attack it at all (Actor::CanAttackActor, +68C060): asked of every member of a combat group
		          // before a target joins the group's list (CombatGroup::AddTarget, +818870, by +818D90), the one list each
		          // actor's target selector picks from (+8622E0); the way a creature's fight begins, which never asks
		          // CheckValidTarget
		kCount
	};

	[[nodiscard]] constexpr std::string_view Name(Ask a_ask)
	{
		switch (a_ask) {
		case Ask::kTarget:
			return "target";
		case Ask::kTalk:
			return "talk";
		case Ask::kWatch:
			return "watch";
		case Ask::kFlee:
			return "flee";
		case Ask::kAttack:
			return "attack";
		default:
			return "?";
		}
	}

	// Whether the engine's asking a stand-in if an actor is a valid target (slot 0xD6) is about a friend's deed. a_effectPutOn:
	// Effects is putting an effect of theirs on an NPC; a_shotsHit: a shot of theirs is hitting; both below. a_onOurPlayer
	// and a_mayHarm: it is about our player, whom that stand-in may harm now (Duels::Harms: a duel, friendly fire on).
	// Nothing but harm asks this: the three who do are AddTarget (+6D7B90), a shot's hit (+802F40) and a blast going through
	// whom it reached (+7E5A70: all but our player, whom it takes unasked); the AI's choice of a target goes by
	// CanAttackActor (+68C060). So every hostile effect of theirs is let through: one their game sent (PlayerHits), a
	// hazard's, and an explosion's own enchantment (an exploding bolt's), which no shot's hit runs in and was refused. A
	// spell's area is dealt inside its shot's hit, and an explosion's own damage asks nobody: both came through before.
	[[nodiscard]] constexpr bool FriendsDeed(bool a_effectPutOn, bool a_shotsHit, bool a_onOurPlayer, bool a_mayHarm)
	{
		return a_effectPutOn || a_shotsHit || (a_onOurPlayer && a_mayHarm);
	}

	// Whether the engine's asking a_asker's AI about a_other is turned away: a stand-in is no one's combat target, no
	// one's to talk to, watch or flee from, and asks none of that of anyone itself (its AI never runs; while the engine
	// gets it into or out of furniture its own update does run, a few seconds, and it must pick no fight then either).
	// Every other actor's asking about every other is the engine's, as it was.
	// a_friendsDeed: the asking is a friend's deed done here through their stand-in, not the stand-in's AI: let through to
	// the engine (+6C9340, ID 38560: an actor in no fight finds any target valid), when what it asks about is no stand-in.
	// - Effects is putting on an NPC we run what a friend's game dealt (their poison, their enchantment, an effect they
	//   made), that friend's stand-in named its caster. Character's AddTarget (+6D7B90) asks the caster whether its target
	//   is a valid one (CheckValidTarget, slot 0xD6) before a hostile effect takes hold: refused there, every friend's
	//   hostile effect was refused by the game (`effects` refusedByGame=).
	// - The impacts of a friend's arrow launched here from their stand-in (Shots): a projectile's impact on an actor
	//   (+802F40, ID 44218) asks its shooter the same before it makes the hit (+6CD2F0, 38627): refused there, a friend's
	//   arrow struck and never hit. What the hit takes is given back (RemotePlayers: a stand-in deals nothing here).
	// a_askerIsFoe: the asker is an NPC this game runs that may fight a stand-in (Foe): its asking whether a stand-in is a
	// combat target (kTarget) or one it may attack (kAttack) is let through; the caller passes it for those two alone. A
	// stand-in still asks nothing of anyone, and no one talks to, watches or flees from one.
	// - See FriendsDeed for what they do to our player.
	[[nodiscard]] constexpr bool Refused(bool a_askerIsStandIn, bool a_otherIsStandIn, bool a_friendsDeed = false, bool a_askerIsFoe = false)
	{
		if (a_friendsDeed && a_askerIsStandIn && !a_otherIsStandIn) {
			return false;
		}
		if (a_askerIsFoe && !a_askerIsStandIn && a_otherIsStandIn) {
			return false;
		}
		return a_askerIsStandIn || a_otherIsStandIn;
	}

	// Whether the engine's asking is one a foe is let through for (kTarget, kAttack).
	[[nodiscard]] constexpr bool FoeMayAsk(Ask a_ask)
	{
		return a_ask == Ask::kTarget || a_ask == Ask::kAttack;
	}

	// ---- a friend's companion ----

	// The engine judges an actor that is led (a teammate, or one commanded: a summon, a raised corpse) by its leader
	// (+68C170, ID 37534; SE +5E7610, 36534): it is hostile only to whoever has it or its leader in their fight, and one
	// that asks about it is answered about its leader. A friend's companion is led in its own game alone. Here its copy has
	// no leader, so it was judged by its own record: an atronach (very aggressive, neutral to all) was everybody's enemy, a
	// raised bandit still a bandit. So the engine's question about one is answered here as it would be with its leader.
	enum class Side : std::uint8_t
	{
		kOther,    // anyone else: an NPC here, of whatever game
		kOurs,     // our player, or a companion of theirs
		kStandIn,  // a friend's stand-in
		kFriends,  // a friend's companion
	};

	enum class Judged : std::uint8_t
	{
		kEngine,     // the engine's own answer
		kNo,         // no enemy
		kYes,        // an enemy
		kAsStandIn,  // the engine's answer with that friend's stand-in in the companion's place
	};

	[[nodiscard]] constexpr std::string_view Name(Judged a_judged)
	{
		switch (a_judged) {
		case Judged::kEngine:
			return "engine";
		case Judged::kNo:
			return "no";
		case Judged::kYes:
			return "yes";
		case Judged::kAsStandIn:
			return "standin";
		default:
			return "?";
		}
	}

	// Whether an actor is a comrade of one a friend's companion struck: of the same combat group, whose members are asked
	// before it takes a target, or its ally or friend by the engine's own reaction (+69CAD0; SE +5F7200: 0 neutral, 1 enemy,
	// 2 ally, 3 friend). Nobody else: a raised bandit that strikes a wolf near guards is no more the guards' to fight for it.
	[[nodiscard]] constexpr bool Comrades(bool a_sameGroup, std::uint32_t a_reaction)
	{
		return a_sameGroup || a_reaction == 2 || a_reaction == 3;
	}

	// Whether one of two is told to stop its combat: a friend's companion and one on our side, who are no enemies, in a fight
	// begun before this game knew whose the companion is. a_target: its combat target is the other. a_listed: its combat group
	// has the other among its targets, whomever it fights itself. The engine asks who may attack whom only as it puts one on
	// that list (+818870 ID 44704; SE +76A450), and the compass (+776A80 ID 41240; SE +6CFAC0) and our player's own "in combat"
	// (+779090 ID 41261; SE +6D1F80) go by the list.
	[[nodiscard]] constexpr bool Apart(Judged a_judged, Side a_against, bool a_target, bool a_listed)
	{
		return a_judged == Judged::kNo && a_against == Side::kOurs && (a_target || a_listed);
	}

	// Whether a_asker is an enemy of a_other, one of them a friend's companion. a_mayHarm: that friend and our player may harm
	// each other (Duels::Harms). a_fighting: the two, or the companion's friend and the other, are in a fight already, or the
	// companion struck the other lately: the engine's first rule, so whoever is struck may fight back, a guard angry with our
	// player alone too. Asked whether one may attack it, a companion that struck a comrade of theirs lately (Comrades) is in a
	// fight with them too, or they would keep the struck one's combat group from it. a_foe: the other is an enemy of the players, not of ours alone
	// (Foe). A stand-in has no factions, so that is asked before the stand-in is.
	[[nodiscard]] constexpr Judged JudgeCompanion(Side a_asker, Side a_other, bool a_mayHarm, bool a_fighting, bool a_foe)
	{
		if (a_asker != Side::kFriends && a_other != Side::kFriends) {
			return Judged::kEngine;
		}
		const auto against = a_asker == Side::kFriends ? a_other : a_asker;
		if (against == Side::kFriends || against == Side::kStandIn) {
			return Judged::kNo;  // the friends' own side
		}
		if (against == Side::kOurs) {
			return a_mayHarm ? Judged::kAsStandIn : Judged::kNo;
		}
		if (a_fighting) {
			return Judged::kYes;
		}
		if (a_asker == Side::kFriends) {
			return Judged::kNo;  // one that is led begins no fight of its own
		}
		return a_foe ? Judged::kYes : Judged::kAsStandIn;
	}

	// ---- the crosshair's prompt over a stand-in ----

	// Whether the game's prompt for a person is shown ("Talk"; "Pickpocket" while our player sneaks; "Search" over one that
	// lies dead or as if dead). Never over a stand-in, whichever it is: it can't be activated, so the prompt would promise
	// what never happens. The mod's own prompt there is asked for first (Trade::Offers: something given by hand; a downed friend
	// is helped up by standing beside them, DownRules::Helper), and a stand-in's name is not one. Every other person's is the game's. a_games: the game has one.
	[[nodiscard]] constexpr bool ShowsPrompt(bool a_standIn, bool a_games)
	{
		return a_games && !a_standIn;
	}

	// ---- an actor seen fighting a stand-in all the same ----

	// The sweep looks at every actor in high process this often: one whose combat target is a stand-in (a console's
	// startcombat, an engine path the hooks do not see) is told to stop fighting (Actor::StopCombat). It then picks its
	// next target the engine's way, never the stand-in, so one that is hostile to our player goes on with that fight.
	inline constexpr auto SWEEP_EVERY = 500ms;
	// One actor is told at most once each CALM_COOL; after CALM_TRIES within CALM_WINDOW it is given up on (said once)
	// for CALM_REST, then tried again: an engine path that sets the target again each time is not fought every frame.
	inline constexpr auto        CALM_COOL = 2s;
	inline constexpr std::size_t CALM_TRIES = 4;
	inline constexpr auto        CALM_WINDOW = 30s;
	inline constexpr auto        CALM_REST = 60s;
	// Actors the book keeps at most (each forgotten CALM_WINDOW after its last stop, or at the end of its rest).
	inline constexpr std::size_t CALM_MAX = 1024;

	enum class Calm : std::uint8_t
	{
		kWait,    // told lately, or given up on and resting: nothing now
		kStop,    // tell it to stop fighting
		kGiveUp,  // told CALM_TRIES times in CALM_WINDOW: given up on for CALM_REST (said once)
	};

	class CalmBook
	{
	public:
		// a_actor was seen with a stand-in as its combat target at a_now.
		Calm Seen(std::uint32_t a_actor, Clock::time_point a_now)
		{
			auto it = entries.find(a_actor);
			if (it == entries.end()) {
				if (entries.size() >= CALM_MAX) {
					Age(a_now);
					if (entries.size() >= CALM_MAX) {
						return Calm::kWait;  // the book is full of actors told within the window: this one waits for room
					}
				}
				it = entries.emplace(a_actor, Entry{}).first;
			}
			auto& entry = it->second;
			if (entry.givenUp) {
				if (a_now < entry.restUntil) {
					return Calm::kWait;
				}
				entry = {};
			}
			if (!entry.stops.empty() && a_now - entry.stops.back() < CALM_COOL) {
				return Calm::kWait;
			}
			std::erase_if(entry.stops, [&](Clock::time_point a_stop) { return a_now - a_stop >= CALM_WINDOW; });
			if (entry.stops.size() >= CALM_TRIES) {
				entry.givenUp = true;
				entry.restUntil = a_now + CALM_REST;
				entry.stops.clear();
				return Calm::kGiveUp;
			}
			entry.stops.push_back(a_now);
			return Calm::kStop;
		}

		// Actors told nothing for CALM_WINDOW, and those whose rest is over, are forgotten.
		void Age(Clock::time_point a_now)
		{
			std::erase_if(entries, [&](const auto& a_entry) {
				const auto& entry = a_entry.second;
				return entry.givenUp ? a_now >= entry.restUntil : entry.stops.empty() || a_now - entry.stops.back() >= CALM_WINDOW;
			});
		}

		void Clear() { entries.clear(); }

		[[nodiscard]] std::size_t Size() const { return entries.size(); }
		[[nodiscard]] std::size_t GivenUp() const
		{
			return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [](const auto& a_entry) { return a_entry.second.givenUp; }));
		}

	private:
		struct Entry
		{
			std::vector<Clock::time_point> stops;  // within CALM_WINDOW
			bool                           givenUp = false;
			Clock::time_point              restUntil{};
		};
		std::unordered_map<std::uint32_t, Entry> entries;
	};

	// ---- what a spell passing through a stand-in may hit (the rig's `peace line`) ----

	// A place on the ground's plane (x, y: a cast line is judged from above).
	struct Flat
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	// The rig casts at a stand-in, and weapons and spells pass through it (the ghost flag): whoever stands on the line
	// beyond it is hit instead, and in a town that is an assault on a person of this game. Whether a_at stands within
	// a_width of the line from a_from (the caster) through a_through (the stand-in), from a_width behind the caster out to
	// a_beyond past the stand-in. A stand-in on the caster's own spot (closer than 1 u): anyone within a_beyond of it.
	[[nodiscard]] inline bool OnLine(Flat a_from, Flat a_through, Flat a_at, float a_beyond, float a_width)
	{
		const float dx = a_through.x - a_from.x;
		const float dy = a_through.y - a_from.y;
		const float ax = a_at.x - a_from.x;
		const float ay = a_at.y - a_from.y;
		const float length = std::sqrt(dx * dx + dy * dy);
		if (length < 1.0f) {
			return ax * ax + ay * ay <= a_beyond * a_beyond;
		}
		const float along = (ax * dx + ay * dy) / length;  // how far along the line, from the caster
		const float aside = std::abs(ax * dy - ay * dx) / length;  // how far off it
		return along >= -a_width && along <= length + a_beyond && aside <= a_width;
	}

	// The rig's line: out to this past the stand-in (a Firebolt flies on far; a Flames cone reaches less) and this wide.
	inline constexpr float LINE_BEYOND = 3000.0f;
	inline constexpr float LINE_WIDTH = 200.0f;

	// ---- effects put on an actor ----

	enum class Magic : std::uint8_t
	{
		kLet,        // neither is a stand-in: the engine's, as it was
		kKept,       // a stand-in's own effect on itself, of a kind it shows (StandInRules::MagicKept)
		kHelps,      // a stand-in's effect that helps our player (EffectRules::HelpsPlayer: a friend's Healing Hands): given
		             // here, the one game where our player stands
		kHarms,      // a stand-in's effect that harms our player, friendly fire on: taken here, with our player's resistances
		kRefused,    // a stand-in's effect on anyone else, or one on itself it does not show: its friend's game deals it
		kRefusedOn,  // anyone's effect on a stand-in (a spell, a shout, a trap's, a hazard's, our player's heal): its
		             // friend is not here; what is meant for them is sent to their game (PlayerHits)
	};

	// a_onItself: the caster is the target; a_keptKind: StandInRules::MagicKept's verdict on the effect's kind;
	// a_helpsUs: it is on our player and helps them (EffectRules::HelpsPlayer); a_harmsUs: it is on our player, harms them, and
	// friendly fire is on (HostRules).
	[[nodiscard]] constexpr Magic JudgeMagic(bool a_casterIsStandIn, bool a_targetIsStandIn, bool a_onItself, bool a_keptKind, bool a_helpsUs = false, bool a_harmsUs = false)
	{
		if (a_casterIsStandIn && a_onItself) {
			return a_keptKind ? Magic::kKept : Magic::kRefused;
		}
		if (a_targetIsStandIn) {
			return Magic::kRefusedOn;
		}
		if (!a_casterIsStandIn) {
			return Magic::kLet;
		}
		return a_helpsUs ? Magic::kHelps : a_harmsUs ? Magic::kHarms : Magic::kRefused;
	}
}
