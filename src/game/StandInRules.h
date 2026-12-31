#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "TokenBucket.h"
#include "game/Gait.h"
#include "game/NpcRules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <unordered_set>
#include <vector>

// What a friend's stand-in does, holds and is let do in this game (docs/DESIGN.md, "Players"): which of a player's graph
// events go to the others and how fast, what kind of action each is (for the developer channel and the rig), what the
// stand-in is dressed in and given, how its weapon is drawn and put away (the game's own way), how it aims, and
// which of its spells' effects take hold here. A stand-in shows what its friend does; it never deals anything: its
// friend's own game deals every blow, shot and spell (a hit on a copy of an NPC goes to the NPC's runner, NpcSync), so
// one dealt here too would land twice. The game's side is src/game/RemotePlayersMagic.cpp and src/game/PlayerActions.cpp. No
// game here: tests/StandInTests.cpp.
namespace StandInRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- what kind of action an event is ----

	// Every event of a player's graph is played on their stand-in the same way; its kind is only counted, so the developer
	// channel and the rig can say which kinds of action were sent, played and turned away. The kind is read from the
	// event's name as Skyrim's character behavior names them (a mod's own events that follow the same words count the
	// same; any other is kOther, and is played all the same).
	enum class Act : std::uint8_t
	{
		kAttack,    // a swing or a stab, either hand or both (attackStart, attackStartLeftHand, attackStartDualWield)
		kPower,     // a power attack (attackPowerStartForward, ...)
		kBlock,     // raising and lowering a weapon or a shield (blockStart, blockStop)
		kBash,      // a bash, a power bash (bashStart, bashPowerStart)
		kBow,       // a bow or a crossbow drawn, aimed and let go (bowAttackStart, BowZoomStart)
		kCast,      // a spell begun or ended in a hand, both hands, a concentration spell held (BeginCastRight, CastStop)
		kShout,     // a shout or a power (BeginCastVoice, shoutStart, shoutRelease)
		kDraw,      // a weapon or a spell drawn, put away or swapped (WeapEquip, Unequip, MagicForceEquipLeft)
		kKillMove,  // a paired animation's own events
		kOther,
		kCount,
	};

	inline constexpr std::array<std::string_view, static_cast<std::size_t>(Act::kCount)> ACT_NAMES{ "attack", "power", "block", "bash", "bow", "cast", "shout",
		"draw", "killmove", "other" };

	[[nodiscard]] constexpr std::string_view ActName(Act a_act)
	{
		const auto i = static_cast<std::size_t>(a_act);
		return i < ACT_NAMES.size() ? ACT_NAMES[i] : "?";
	}

	[[nodiscard]] inline bool Has(std::string_view a_text, std::string_view a_part)
	{
		if (a_part.size() > a_text.size()) {
			return false;
		}
		for (std::size_t i = 0; i + a_part.size() <= a_text.size(); ++i) {
			if (NpcRules::SameName(a_text.substr(i, a_part.size()), a_part)) {
				return true;
			}
		}
		return false;
	}

	// ---- a hand's cast, as the game runs it ----

	// The game casts a hand's spell through that hand's magic caster, never through a graph event alone (SE 1.7.104): the
	// player's attack press asks the caster for the cast (the attack block handler +7B3FE0 / +7B1FB0, then
	// MagicCaster's request +5CA260: the caster's state 1, then ActorMagicCaster::RequestCastImpl +5BF370, which sets the
	// graph's bWantCastLeft/Right). The graph answers that with its BeginCast annotation, whose handler (+7CC870) starts
	// the charge only for a caster in state 1, and the caster itself then does the hand's actions, each picking its event
	// by Skyrim.esm's idles: its charge ActionLeft/RightAttack (StartChargeImpl +5BF420: "MLh_SpellAimedStart",
	// "MLh_SpellSelfConcentrationStart", "MLh_WardStart", "DualMagic_SpellAimedStart", ...), its ready ActionLeft/RightReady
	// ("M?h_SpellReady_Event", +5BF500), its cast ActionLeft/RightRelease ("M?h_SpellRelease_Event", +5BF5C0) and its end or
	// interruption ActionLeft/RightInterrupt ("M?h_Equipped_Event", +5BF6A0; the action table at +20B4850). So those events,
	// played bare on a stand-in whose caster was never asked, find its graph where no cast began, and it turns them all
	// away (rig: a friend's Healing held, 2 cast events and the hand's end refused both ways). A friend's cast step is
	// played on the stand-in's own caster instead, the game's way, and its own caster sends its graph the events.
	enum class CastHand : std::uint8_t
	{
		kLeft,
		kRight,
		kDual,  // both hands, one spell (the left caster, dual: Actor +6D6930)
	};

	enum class CastStep : std::uint8_t
	{
		kStart,      // the charge's event: the hand's cast was asked for
		kReady,      // a fire-and-forget spell charged, held ready
		kRelease,    // let go (fire and forget), or a held one's stream begun
		kInterrupt,  // the hand back to holding its spell: the cast ended or broken off
	};

	struct CastPlay
	{
		CastHand hand = CastHand::kLeft;
		CastStep step = CastStep::kStart;
		bool operator==(const CastPlay&) const = default;
	};

	// A friend's graph event as a hand's cast step, or none (any other event, played bare as before). Any case.
	[[nodiscard]] inline std::optional<CastPlay> CastPlayOf(std::string_view a_event)
	{
		const auto startsWith = [&](std::string_view a_part) {
			return a_part.size() <= a_event.size() && NpcRules::SameName(a_event.substr(0, a_part.size()), a_part);
		};
		const auto endsWith = [&](std::string_view a_rest, std::string_view a_part) {
			return a_part.size() <= a_rest.size() && NpcRules::SameName(a_rest.substr(a_rest.size() - a_part.size()), a_part);
		};
		CastHand         hand{};
		std::string_view rest;
		if (startsWith("MLh_")) {
			hand = CastHand::kLeft;
			rest = a_event.substr(4);
		} else if (startsWith("MRh_")) {
			hand = CastHand::kRight;
			rest = a_event.substr(4);
		} else if (startsWith("DualMagic_")) {
			// A dual cast is the left caster's: only its start is the dual's own event; it readies, releases and ends as
			// the left hand.
			rest = a_event.substr(10);
			return rest.size() > 5 && endsWith(rest, "Start") ? std::optional{ CastPlay{ CastHand::kDual, CastStep::kStart } } : std::nullopt;
		} else {
			return std::nullopt;
		}
		if (NpcRules::SameName(rest, "Equipped_Event")) {
			return CastPlay{ hand, CastStep::kInterrupt };
		}
		if (NpcRules::SameName(rest, "SpellReady_Event")) {
			return CastPlay{ hand, CastStep::kReady };
		}
		if (NpcRules::SameName(rest, "SpellRelease_Event")) {
			return CastPlay{ hand, CastStep::kRelease };
		}
		if (rest.size() > 5 && endsWith(rest, "Start")) {
			return CastPlay{ hand, CastStep::kStart };
		}
		return std::nullopt;
	}

	// A magic caster's state, the game's numbers (MagicCaster +0x30; CommonLib names few of them): asked for (1), charging
	// to ready (2), ready (3), starting its cast (4), charging a held one (5), casting (6), then its end (7 to 9).
	inline constexpr std::uint32_t kCasterNone = 0;
	inline constexpr std::uint32_t kCasterReady = 3;
	inline constexpr std::uint32_t kCasterEnding = 7;

	enum class CastDo : std::uint8_t
	{
		kAsk,        // ask its caster for the cast (+5CA260, or the dual one +6D6930)
		kCast,       // a ready fire-and-forget one let go: its caster's cast started (+5CDC00), as the player's release does
		kInterrupt,  // its caster's cast broken off (MagicCaster::InterruptCast, +5CAAE0): its caster sends the hand's end
		kShown,      // its own caster is already there or gets there by itself: played
		kWait,       // not there yet (still charging): turned away for now, tried again (ACTION_RETRY)
		kBare,       // its caster has nothing under way to take it: the event played bare on its graph, as before (its
		             // answer counted); so is any cast step of a hand that holds no spell
	};

	// What a friend's cast step does to the stand-in's caster for that hand, by its state now. A held (concentration) spell
	// goes from its charge straight into its cast (+5BF500), and the player's release breaks it off (+7B3FE0, states 5
	// and 6); a fire-and-forget one waits ready (3) for the release, which starts its cast (+5CDC00), and ends by itself
	// once cast, its caster sending the hand's end (+5BF6A0).
	[[nodiscard]] constexpr CastDo CastDoOf(CastStep a_step, std::uint32_t a_state, bool a_held)
	{
		const bool idle = a_state == kCasterNone;
		const bool before = a_state > kCasterNone && a_state < kCasterReady;  // asked, charging to ready
		const bool going = a_state >= kCasterReady && a_state <= kCasterEnding;
		switch (a_step) {
		case CastStep::kStart:
			return idle ? CastDo::kAsk : CastDo::kShown;
		case CastStep::kReady:
			return idle ? CastDo::kBare : CastDo::kShown;
		case CastStep::kRelease:
			if (a_state == kCasterReady && !a_held) {
				return CastDo::kCast;
			}
			if (before || (a_state == kCasterReady && a_held)) {
				return CastDo::kWait;
			}
			return going ? CastDo::kShown : CastDo::kBare;
		case CastStep::kInterrupt:
			// The hand is back already (its own cast ended, its own caster sent the end), a fire-and-forget cast let go
			// ends by itself, and one ending ends: shown. One broken off before it was let go, and a held one, are ended.
			return idle || a_state > kCasterEnding || (!a_held && going && a_state > kCasterReady) ? CastDo::kShown : CastDo::kInterrupt;
		}
		return CastDo::kBare;
	}

	// The most telling word first: a power bash is a bash, a bow's attack a bow's, a shout a shout (its cast is the
	// voice's), a hand's cast step a cast (CastPlayOf), a spell put in a hand a draw.
	[[nodiscard]] inline Act ActOf(std::string_view a_event)
	{
		// (a paired idle's own event begins "pa_": PairRules::RoleOf)
		if (Has(a_event, "killmove") || Has(a_event, "paired") || (a_event.size() > 3 && NpcRules::SameName(a_event.substr(0, 3), "pa_"))) {
			return Act::kKillMove;
		}
		if (Has(a_event, "voice") || Has(a_event, "shout")) {
			return Act::kShout;
		}
		if (Has(a_event, "bash")) {
			return Act::kBash;
		}
		if (Has(a_event, "attackpower")) {
			return Act::kPower;
		}
		if (Has(a_event, "bow")) {
			return Act::kBow;
		}
		if (Has(a_event, "block")) {
			return Act::kBlock;
		}
		if (CastPlayOf(a_event)) {
			return Act::kCast;  // a hand's cast step, its end ("MLh_Equipped_Event") too: not a draw
		}
		if (Has(a_event, "equip")) {
			return Act::kDraw;
		}
		if (Has(a_event, "cast") || Has(a_event, "spell")) {
			return Act::kCast;
		}
		if (Has(a_event, "attack")) {
			return Act::kAttack;
		}
		return Act::kOther;
	}
	// Whether a friend's own action is left out while their stand-in gets on a horse (RideRules::ShowsDrawn): one that draws, puts away or swaps would have the
	// weapon out under the engine's mount step. Nothing is lost: once it sits it is told to draw by what its friend has then.
	[[nodiscard]] inline bool LeavesOut(std::string_view a_event, bool a_gettingOn) { return a_gettingOn && ActOf(a_event) == Act::kDraw; }

	// How many events of each kind, said as "attack:3,power:1" (the kinds with none left out; "none" when all are).
	struct ActCounts
	{
		std::array<std::uint64_t, static_cast<std::size_t>(Act::kCount)> n{};

		void Add(Act a_act) { ++n[static_cast<std::size_t>(a_act)]; }
		void Add(std::string_view a_event) { Add(ActOf(a_event)); }
		[[nodiscard]] std::uint64_t Of(Act a_act) const { return n[static_cast<std::size_t>(a_act)]; }
		[[nodiscard]] std::uint64_t Total() const
		{
			std::uint64_t total = 0;
			for (const auto v : n) {
				total += v;
			}
			return total;
		}
		[[nodiscard]] std::string Line() const
		{
			std::string out;
			for (std::size_t i = 0; i < n.size(); ++i) {
				if (n[i] != 0) {
					out += (out.empty() ? "" : ",") + std::string{ ACT_NAMES[i] } + ":" + std::to_string(n[i]);
				}
			}
			return out.empty() ? "none" : out;
		}
	};

	// ---- our player's events, on their way out ----

	// The events our player's graph took that the others' stand-in of us plays: each one the NPC copies would play too
	// (NpcRules::Replayed: not the walk's own, which every game works out from the states, and a name a graph could
	// take), in the order heard, each with when it was heard. A budget keeps a burst from flooding the session (a mod
	// that sends its own events every frame): past it, an event is dropped and counted. Taken once a tick, at most
	// Protocol::MAX_PLAYER_ACTIONS at a time (the rest wait for the next tick).
	class Outbox
	{
	public:
		static constexpr std::size_t MAX_WAITING = 256;
		static constexpr double      BURST = 64.0;
		static constexpr double      PER_SECOND = 32.0;

		// False when it is not one to send, or it was dropped. a_stagger: a stagger's size and way (ReactionRules).
		bool Heard(std::string_view a_event, std::uint32_t a_sentMs, Clock::time_point a_now, std::optional<Protocol::Stagger> a_stagger = std::nullopt)
		{
			if (!NpcRules::Replayed(a_event)) {
				return false;
			}
			++heard;
			byAct.Add(a_event);
			if (queue.size() >= MAX_WAITING || !budget.Take(a_now)) {
				++dropped;
				return false;
			}
			queue.push_back({ a_sentMs, std::string{ a_event }, a_stagger });
			return true;
		}

		[[nodiscard]] std::vector<Protocol::PlayerAction> Take()
		{
			std::vector<Protocol::PlayerAction> out;
			while (!queue.empty() && out.size() < Protocol::MAX_PLAYER_ACTIONS) {
				out.push_back(std::move(queue.front()));
				queue.pop_front();
			}
			sent += out.size();
			return out;
		}

		// Not in a session any more (or a new one): what waits is no one's.
		void Clear() { queue.clear(); }

		[[nodiscard]] std::size_t Waiting() const { return queue.size(); }

		std::uint64_t heard = 0;
		std::uint64_t sent = 0;
		std::uint64_t dropped = 0;
		ActCounts     byAct;

	private:
		std::deque<Protocol::PlayerAction> queue;
		TokenBucket                        budget{ BURST, PER_SECOND };
	};

	// ---- what our player did, as the game shows it ----

	// What our player's actor is doing now, read from the game each tick (PlayerActions::Sample), apart from the graph
	// events the hook hears: the rig's proof that a press did something in the game, so a press the hook heard nothing of
	// is the mod's failure (the events go some way the hook does not see), not the rig's input.
	struct Doing
	{
		std::uint32_t attackState = 0;  // the actor state's melee attack state (the game's ATTACK_STATE_ENUM numbers)
		bool          power = false;    // its attack data is a power attack's
		bool          blocking = false;
		bool          castLeft = false;  // a hand's or the voice's magic caster is under way (any state but none)
		bool          castRight = false;
		bool          castVoice = false;
		float         voiceRecovery = 0.0f;  // seconds left before the voice may be used again (a shout just made)
		bool          drawn = false;
		float         stamina = 0.0f;
		float         magicka = 0.0f;
	};

	// The attack states, as the game numbers them (PlayerActions.cpp checks them against the game's at compile time).
	inline constexpr std::uint32_t kAttackNone = 0;
	inline constexpr std::uint32_t kAttackDraw = 1;
	inline constexpr std::uint32_t kAttackFollowThrough = 5;
	inline constexpr std::uint32_t kAttackBash = 6;
	inline constexpr std::uint32_t kAttackBowDraw = 8;
	inline constexpr std::uint32_t kAttackFired = 17;

	// Each kind of action the actor began (a state it was not in at the last reading), counted by kind like the events;
	// the stamina and magicka it spent (each fall from one reading to the next, added up).
	class Seen
	{
	public:
		void Sample(const Doing& a_now)
		{
			if (last) {
				const auto kindOf = [](const Doing& a_d) -> std::optional<Act> {
					if (a_d.attackState >= kAttackDraw && a_d.attackState <= kAttackFollowThrough) {
						return a_d.power ? Act::kPower : Act::kAttack;
					}
					if (a_d.attackState == kAttackBash) {
						return Act::kBash;
					}
					if (a_d.attackState >= kAttackBowDraw && a_d.attackState <= kAttackFired) {
						return Act::kBow;
					}
					return std::nullopt;
				};
				const auto was = kindOf(*last);
				const auto now = kindOf(a_now);
				if (now && now != was) {
					byAct.Add(*now);
				}
				if (a_now.blocking && !last->blocking) {
					byAct.Add(Act::kBlock);
				}
				if ((a_now.castLeft && !last->castLeft) || (a_now.castRight && !last->castRight)) {
					byAct.Add(Act::kCast);
				}
				const auto shouting = [](const Doing& a_d) { return a_d.castVoice || a_d.voiceRecovery > 0.0f; };
				if (shouting(a_now) && !shouting(*last)) {
					byAct.Add(Act::kShout);
				}
				if (a_now.drawn != last->drawn) {
					byAct.Add(Act::kDraw);
				}
				staminaSpent += (std::max)(0.0f, last->stamina - a_now.stamina);
				magickaSpent += (std::max)(0.0f, last->magicka - a_now.magicka);
			}
			last = a_now;
		}

		// Not read for a while (out of the world, a load): the next reading starts afresh.
		void Forget() { last.reset(); }

		ActCounts byAct;
		float     staminaSpent = 0.0f;
		float     magickaSpent = 0.0f;

	private:
		std::optional<Doing> last;
	};

	// ---- what a stand-in holds ----

	// What a form named for a hand, the quiver or the voice is, as RemotePlayers reads it from this game.
	struct Holdable
	{
		enum class Kind : std::uint8_t
		{
			kNothing,  // no form here by that id
			kWeapon,   // a weapon or a staff
			kSpell,    // a spell cast from a hand (not an ability, a disease, a power)
			kScroll,
			kTorch,    // a light that can be carried
			kShield,   // an armor (a shield, or any piece the game puts in a hand)
			kAmmo,
			kShout,
			kPower,  // a power, a lesser power, a voice power
			kOther,
		};
		Kind kind = Kind::kNothing;
		bool playable = true;  // its non-playable flag is not set (weapons, armor, ammunition)
		bool bound = false;    // a conjured weapon (its bound flag: Bound Sword, Bound Bow, a mod's own)
	};

	// Another player's game named it: kept only where a player could have it. In a hand: a playable weapon or staff, or a
	// conjured one (Skyrim.esm flags its bound weapons non-playable: a player has one only from its spell, and so does
	// their friend), a spell, a scroll, a torch, a playable shield. The quiver: playable ammunition, or any while a
	// conjured weapon is in a hand (a mod's conjured bow may conjure non-playable arrows of its own). The voice: a shout,
	// or a power.
	[[nodiscard]] constexpr bool KeptInHand(const Holdable& a_held)
	{
		using K = Holdable::Kind;
		switch (a_held.kind) {
		case K::kWeapon:
			return a_held.playable || a_held.bound;
		case K::kSpell:
		case K::kScroll:
		case K::kTorch:
			return true;
		case K::kShield:
			return a_held.playable;
		default:
			return false;
		}
	}

	[[nodiscard]] constexpr bool KeptInQuiver(const Holdable& a_ammo, bool a_boundInHand)
	{
		return a_ammo.kind == Holdable::Kind::kAmmo && (a_ammo.playable || a_boundInHand);
	}

	[[nodiscard]] constexpr bool KeptAsVoice(const Holdable& a_held)
	{
		return a_held.kind == Holdable::Kind::kShout || a_held.kind == Holdable::Kind::kPower;
	}

	// A stand-in's voice is not its friend's: a_wanted, as its friend's looks name it (0: none ready), is not the one it
	// has ready. Not judged when its friend's game could not name it (a_unnamed: the stand-in keeps what it has).
	[[nodiscard]] constexpr bool VoiceDrifted(std::uint32_t a_wanted, bool a_unnamed, std::uint32_t a_shown)
	{
		return !a_unnamed && a_wanted != a_shown;
	}

	// The gear a stand-in is dressed in (NpcRules::PlanGear, as a spawn's copy is: the stand-in is this game's own and
	// never saved, so it is given what it lacks): what its friend wears, holds in each hand and has for ammunition. The
	// worn items' body slots are not needed (a stand-in lacks nothing). What its friend's game could not name to this one
	// (an unnamed hand, the quiver) is kept as the stand-in holds it.
	[[nodiscard]] inline Protocol::NpcGear GearFor(const Protocol::PlayerLooks& a_looks)
	{
		Protocol::NpcGear gear;
		for (const auto& [id, slots, kind] : a_looks.worn) {
			if (id != 0 && std::ranges::none_of(gear.worn, [&](const Protocol::WornItem& a_w) { return a_w.id == id; })) {
				gear.worn.push_back({ id, 0 });
			}
		}
		gear.right = a_looks.right;
		gear.left = a_looks.left;
		gear.ammo = a_looks.ammo;
		gear.unnamed = static_cast<std::uint8_t>(a_looks.unnamed & Protocol::kAllUnnamed);
		return gear;
	}

	// ---- a worn piece this game lacks ----
	// The body slots, as the game's record numbers them: bit n is slot 30 + n.
	[[nodiscard]] constexpr std::uint32_t SlotBit(int a_slot) { return 1u << (a_slot - 30); }

	inline constexpr std::uint32_t BODY_SLOT = SlotBit(32);
	inline constexpr std::uint32_t HANDS_SLOT = SlotBit(33);
	inline constexpr std::uint32_t FEET_SLOT = SlotBit(37);

	// The slots of what is worn on a head, a neck, a finger, an arm (a shield) or a back: a body without one isn't bare.
	inline constexpr std::uint32_t ADORNMENT = SlotBit(30) | SlotBit(31) | SlotBit(35) | SlotBit(36) | SlotBit(39) | SlotBit(40) | SlotBit(41) | SlotBit(42) | SlotBit(43) |
	                                           SlotBit(44) | SlotBit(45) | SlotBit(47) | SlotBit(50) | SlotBit(51) | SlotBit(55) | SlotBit(61);

	// What a stand-in wears for the pieces its friend wears and this game lacks (id 0, their slots said): the base game's own
	// plain clothes, leather or iron, of the kind the friend's piece is, for the body, the hands and the feet, where nothing
	// this game does have covers them. An outfit in pieces may leave the body's own slot empty and cover it with several
	// others (44 to 60): any of those missing with that slot free asks for a body piece, so nobody is shown bare who isn't. A
	// missing hat, jewel or cloak is left out. Each of these pieces covers its one slot alone (Skyrim.esm), so it takes no
	// other piece's place.
	[[nodiscard]] inline std::vector<std::uint32_t> InsteadOf(std::span<const Protocol::Worn> a_worn)
	{
		struct Plain
		{
			std::uint32_t slot;
			std::uint32_t of[Protocol::Worn::kKinds];  // light, heavy, clothing
		};
		static constexpr Plain PLAIN[] = {
			{ BODY_SLOT, { 0x0003619E, 0x00012E49, 0x0001BE1A } },   // ArmorLeatherCuirass, ArmorIronCuirass, ClothesFarmClothes01
			{ HANDS_SLOT, { 0x00013921, 0x00012E46, 0x000261C1 } },  // ArmorLeatherGauntlets, ArmorIronGauntlets, ClothesFarmGloves03
			{ FEET_SLOT, { 0x00013920, 0x00012E4B, 0x0001BE1B } },   // ArmorLeatherBoots, ArmorIronBoots, ClothesFarmBoots01
		};
		std::uint32_t covered = 0;
		for (const auto& piece : a_worn) {
			covered |= piece.id != 0 ? piece.slots : 0;
		}
		std::vector<std::uint32_t> out;
		for (const auto& plain : PLAIN) {
			if ((covered & plain.slot) != 0) {
				continue;
			}
			const Protocol::Worn* missing = nullptr;
			for (const auto& piece : a_worn) {
				if (piece.id != 0 || piece.kind >= Protocol::Worn::kKinds) {
					continue;
				}
				if ((piece.slots & plain.slot) != 0) {
					missing = &piece;
					break;  // the very piece
				}
				if (!missing && plain.slot == BODY_SLOT && (piece.slots & ~(ADORNMENT | HANDS_SLOT | FEET_SLOT)) != 0) {
					missing = &piece;
				}
			}
			if (missing) {
				out.push_back(plain.of[missing->kind]);
			}
		}
		return out;
	}

	// What a change of a friend's looks takes: a new stand-in for another body (race, sex, weight: its base, a preset of
	// that race and sex, and its body are the actor's own), or the same stand-in dressed again for other gear.
	enum class Change
	{
		kSame,
		kRedress,
		kRemake,
	};

	[[nodiscard]] inline Change Compare(const Protocol::PlayerLooks& a_was, const Protocol::PlayerLooks& a_now)
	{
		if (a_was.race != a_now.race || a_was.female != a_now.female || a_was.weight != a_now.weight) {
			return Change::kRemake;
		}
		return a_was == a_now ? Change::kSame : Change::kRedress;
	}

	// The body a race is shown with: the race its stand-in is of, and the race whose character-creation preset it is made
	// from. Only the races of the character menu have presets. A race without one is made from the preset of the race it
	// takes its face from (the race record's NAM8: every vampire race names its own ordinary race there), or a Nord's, and
	// is given its own race on the copy: the engine takes an actor's race from its base (base +158), as it does for the
	// game's own vampires. A race whose head is no face of the menu's (a werewolf, a vampire lord, a mod's beast) goes on a
	// Nord's preset too, given its race and nothing of a face: the engine builds its body from the race's own skin and
	// skeleton. One that lacks those, or that this game lacks, has no body here: none, and its friend stays as they were
	// (docs/DESIGN.md, "Beast forms").
	struct Body
	{
		std::uint32_t race = 0;
		std::uint32_t preset = 0;
		bool          beast = false;  // no face, and nothing of the looks that go on a person's body

		bool operator==(const Body&) const = default;
	};

	struct RaceFacts
	{
		std::uint32_t race = 0;             // 0: none, or one this game lacks
		bool          preset = false;       // it has a preset of the friend's sex
		bool          faceHead = false;     // its head is built from face parts, as a menu character's is
		std::uint32_t faceRace = 0;         // the race it takes its face from (0: none)
		bool          faceRacePreset = false;
		bool          ownBody = false;  // a skin, a skeleton and a behavior graph of its own: an actor of it can stand
	};

	[[nodiscard]] constexpr std::optional<Body> BodyOf(const RaceFacts& a_race, std::uint32_t a_nord)
	{
		if (a_race.race == 0) {
			return std::nullopt;
		}
		if (a_race.preset) {
			return Body{ a_race.race, a_race.race };
		}
		if (!a_race.faceHead) {
			return a_race.ownBody ? std::optional{ Body{ a_race.race, a_nord, true } } : std::nullopt;
		}
		return Body{ a_race.race, a_race.faceRace != 0 && a_race.faceRacePreset ? a_race.faceRace : a_nord };
	}

	// The body a friend is shown with, whatever their race: never none, or they would be gone from the others' games.
	[[nodiscard]] constexpr Body BodyFor(const RaceFacts& a_race, const std::optional<Body>& a_was, std::uint32_t a_nord)
	{
		return BodyOf(a_race, a_nord).value_or(a_was.value_or(Body{ a_nord, a_nord }));
	}

	// A stand-in's ammunition: its friend's game counts their arrows, this one only shows them; a stand-in whose friend
	// shoots all evening is never out. Given AMMO_STOCK whenever it holds fewer than AMMO_LOW.
	inline constexpr std::int32_t AMMO_LOW = 20;
	inline constexpr std::int32_t AMMO_STOCK = 60;

	[[nodiscard]] constexpr std::int32_t AmmoToAdd(std::int32_t a_have)
	{
		return a_have < AMMO_LOW ? AMMO_STOCK - (std::max)(a_have, 0) : 0;
	}

	// ---- what a stand-in's spells do here ----

	// The kinds of magic effect (the game's EffectArchetypes::ArchetypeID numbers; RemotePlayers.cpp checks them against
	// the game's at compile time).
	enum Archetype : std::int32_t
	{
		kArchNone = -1,
		kValueModifier = 0,
		kScript = 1,
		kDualValueModifier = 5,
		kCommandSummoned = 10,
		kInvisibility = 11,
		kLight = 12,
		kDarkness = 13,
		kNightEye = 14,
		kBoundWeapon = 17,
		kSummonCreature = 18,
		kDetectLife = 19,
		kReanimate = 22,
		kValueAndParts = 31,
		kAccumulateMagnitude = 32,
		kPeakValueModifier = 34,
		kCloak = 35,
		kEtherealize = 41,
		kSpawnHazard = 40,
		kSpawnScriptedRef = 43,
	};

	// Whether an effect of a stand-in's spell (or its weapon's enchantment, or its poison, or its shout) takes hold on an
	// actor here. On anyone else: never. Its friend's game casts the real spell, and its effect on an NPC reaches that
	// NPC's runner as its friend's hit (NpcSync), so one taken here too would hurt, calm, frighten or paralyse it twice;
	// on our player it would be friendly fire nobody aimed in our game. On the stand-in itself: only what shows on it and
	// changes nothing outside it (a ward's or a flesh spell's change to its own values, invisibility, a light, night eye,
	// ethereal form, a cloak's look, which hurts nobody since its hits on others are refused here too). What makes
	// something (a summoned creature, a raised corpse, a bound weapon: its friend's game makes the real one, which is
	// shared as an NPC, or held in a hand and shown by the looks), runs a script, or moves anything is refused.
	[[nodiscard]] constexpr bool MagicKept(bool a_onItself, std::int32_t a_archetype)
	{
		if (!a_onItself) {
			return false;
		}
		switch (a_archetype) {
		case kArchNone:
		case kValueModifier:
		case kDualValueModifier:
		case kInvisibility:
		case kLight:
		case kDarkness:
		case kNightEye:
		case kDetectLife:
		case kValueAndParts:
		case kAccumulateMagnitude:
		case kPeakValueModifier:
		case kCloak:
		case kEtherealize:
			return true;
		default:
			return false;
		}
	}

	// ---- drawn or put away ----

	// An actor's weapon state, as the game keeps it (RE::WEAPON_STATE, static_asserted in RemotePlayers.cpp): what
	// Actor::DrawWeaponMagicHands and the draw and sheathe animation events move it through.
	enum class Weapon : std::uint8_t
	{
		kSheathed = 0,
		kWantToDraw = 1,
		kDrawing = 2,
		kDrawn = 3,
		kWantToSheathe = 4,
		kSheathing = 5,
	};

	// The game draws and puts away an actor's weapon, spells or fists through Actor::DrawWeaponMagicHands (read from
	// Skyrim SE 1.7.104): it asks the actor's graph for the draw or the sheathe through the game's action (ActionDraw,
	// ActionSheathe: the graph event that fits what the actor holds, a sword, a bow, a spell, its fists) and, when the
	// graph turns it away (its animation not done yet, say), leaves the actor wanting to (kWantToDraw, kWantToSheathe).
	// Actor::Update asks again at its end on every update while the actor still wants to; the no-AI update a stand-in
	// gets (UpdateNoAI) never does, so a stand-in asked once at a moment its graph was busy stayed wanting forever and
	// its graph never drew. What the game's own update would ask, if anything: draw (true), sheathe (false), nothing.
	[[nodiscard]] constexpr std::optional<bool> AskAgain(Weapon a_state)
	{
		if (a_state == Weapon::kWantToDraw) {
			return true;
		}
		if (a_state == Weapon::kWantToSheathe) {
			return false;
		}
		return std::nullopt;
	}

	// The weapon state an actor is left in by a reset of its graph (ActionResetGraph): a draw or a sheathe under way is
	// swallowed with its animation, whose end alone would set the next state, and the engine asks nothing of an actor it has
	// drawing (DrawWeaponMagicHands, +675930, ID 37279, returns at kDrawing). Seen on 0.3.1: a friend drew as they got off a
	// horse, and the stand-in stood at kDrawing for good, with no swing. So it wants to again, the state the engine gives one
	// whose graph turned the action away, and is asked again (AskAgain). One half away whose friend has it out by now
	// (a_friendDrawn; none: not known) wants to draw: told to draw while it wants to sheathe, the engine calls it drawn
	// without asking its graph. Nothing for a state no animation is owed to; one drawn is looked at later (LostDraw).
	[[nodiscard]] constexpr std::optional<Weapon> AfterReset(Weapon a_state, std::optional<bool> a_friendDrawn = std::nullopt)
	{
		if (a_state == Weapon::kDrawing) {
			return Weapon::kWantToDraw;
		}
		if (a_state == Weapon::kSheathing) {
			return a_friendDrawn.value_or(false) ? Weapon::kWantToDraw : Weapon::kWantToSheathe;
		}
		return std::nullopt;
	}

	// What LostDraw goes by. ready: any of the graph's three values for hands that are out: IsAttackReady, and for spells
	// bMLh_Ready and bMRh_Ready (the engine keeps them apart, its table of names +224BE0). busy: in something a graph is not
	// ready in though its weapon is out: an attack (an aimed bow is one: the engine's own check, +6CBAB0, reads
	// IsAttackReady only at attack state 0), an equip, a block, a stagger, a cast, down or seated.
	struct DrawnReading
	{
		Weapon state = Weapon::kSheathed;
		bool   friendDrawn = false;
		bool   ready = false;
		bool   busy = false;
	};

	// Whether a reset took from its graph a weapon its actor still counts as drawn: watched from AFTER past the reset, for
	// WITHIN of it at most, and lost once its friend has it out, the state says drawn and the graph has not been ready for
	// HOLD on end. It is told to want to draw again then, once for each reset. Written, not seen in a game.
	class LostDraw
	{
	public:
		static constexpr auto AFTER = 1500ms;
		static constexpr auto HOLD = 500ms;
		static constexpr auto WITHIN = 10s;

		enum class Do : std::uint8_t
		{
			kWatch,
			kFine,  // out in its graph, or put away by its friend, or never settled in WITHIN: no longer watched
			kLost,  // to be drawn again; no longer watched
		};

		void Begin(Clock::time_point a_now)
		{
			resetAt = a_now;
			lostSince.reset();
		}
		[[nodiscard]] bool Watching() const { return resetAt.has_value(); }
		[[nodiscard]] bool Looks(Clock::time_point a_now) const { return resetAt && a_now - *resetAt >= AFTER; }

		// Only while it Looks.
		Do Step(const DrawnReading& a_reading, Clock::time_point a_now)
		{
			if (!Looks(a_now)) {
				return Do::kWatch;
			}
			if (!a_reading.friendDrawn || a_now - *resetAt >= WITHIN) {
				return End(Do::kFine);
			}
			if (a_reading.busy || a_reading.state != Weapon::kDrawn) {
				lostSince.reset();
				return Do::kWatch;
			}
			if (a_reading.ready) {
				return End(Do::kFine);
			}
			lostSince = lostSince.value_or(a_now);
			return a_now - *lostSince < HOLD ? Do::kWatch : End(Do::kLost);
		}

	private:
		Do End(Do a_do)
		{
			resetAt.reset();
			lostSince.reset();
			return a_do;
		}

		std::optional<Clock::time_point> resetAt;
		std::optional<Clock::time_point> lostSince;
	};

	// What a stand-in still wanting to draw or put away is told on its update: its friend's wish when known (a draw
	// left wanting is turned to a sheathe when its friend put it away, and the other way; the game turns a wanted
	// sheathe into drawn at once when told to draw), else what the game's own update would ask (AskAgain). Nothing when
	// it wants nothing.
	[[nodiscard]] constexpr std::optional<bool> FinishWish(Weapon a_state, std::optional<bool> a_friendDrawn)
	{
		const auto again = AskAgain(a_state);
		return again && a_friendDrawn ? a_friendDrawn : again;
	}

	// The game puts a stand-in's weapon away on its own (rig, 2026-11-24: an Unequip event of the game's, about a second
	// after each draw, as an NPC without a fight lowers it); a stand-in's weapon state is its friend's. The game's own
	// event that would put it away is turned away while its friend has it out; this plugin's own events (its friend's
	// sheathe played, a fix) pass. Every kind: sword, bow, spells, shouts and fists all go away by these events.
	// An action its friend did that its graph turns away (a swing while its draw is still on, a cast while its hands are
	// busy) is tried again each update for this long.
	inline constexpr auto ACTION_RETRY = 1200ms;

	[[nodiscard]] constexpr bool HoldsOffSheathe(std::string_view a_event, bool a_ours, bool a_friendDrawn)
	{
		return a_friendDrawn && !a_ours && (a_event == "Unequip" || a_event == "weaponSheathe");
	}

	// The stand-ins whose friend has the weapon, spells or fists out, by form id (under a lock of the caller's: the hooks ask
	// on any thread). An id goes with its stand-in, for the engine gives it to something else after.
	class DrawnOut
	{
	public:
		void Shown(std::uint32_t a_id, bool a_drawn)
		{
			if (a_drawn) {
				ids.insert(a_id);
			} else {
				ids.erase(a_id);
			}
		}
		void               Gone(std::uint32_t a_id) { ids.erase(a_id); }
		void               Clear() { ids.clear(); }
		[[nodiscard]] bool Has(std::uint32_t a_id) const { return ids.contains(a_id); }

	private:
		std::unordered_set<std::uint32_t> ids;
	};

	// Skyrim SE 1.7.104: an actor's draw is only asked of its graph once the models of what its hands hold have loaded.
	// While an equip's model load is pending (the middle-high process's hand load ids, +0x1F8 and +0x1FA, not 0xFFFF),
	// DrawWeaponMagicHands leaves it wanting to draw without asking. Actor::OnItemEquipped (vfunc 0xB2) checks the load
	// and, once it is done, finishes the equip: the hands' 3D and graph variables, the draw, and the ids back to 0xFFFF.
	// A stand-in whose load stays pending past WAIT is given that call, no oftener than every COOL (nudges: the rig's
	// equipNudges=).
	class EquipNudge
	{
	public:
		static constexpr auto WAIT = 1s;
		static constexpr auto COOL = 1s;

		[[nodiscard]] bool Due(bool a_pending, Clock::time_point a_now)
		{
			if (!a_pending) {
				since.reset();
				return false;
			}
			if (!since) {
				since = a_now;
			}
			if (a_now - *since < WAIT || (last && a_now - *last < COOL)) {
				return false;
			}
			last = a_now;
			++nudges;
			return true;
		}

		void Reset()
		{
			since.reset();
			last.reset();
		}

		std::uint64_t nudges = 0;

	private:
		std::optional<Clock::time_point> since;
		std::optional<Clock::time_point> last;
	};

	// Drawn or put away, done or under way: where the state stands or is heading (kDrawing, kDrawn and kWantToDraw
	// toward drawn).
	[[nodiscard]] constexpr bool TowardDrawn(Weapon a_state)
	{
		return a_state == Weapon::kWantToDraw || a_state == Weapon::kDrawing || a_state == Weapon::kDrawn;
	}

	[[nodiscard]] constexpr bool Settled(Weapon a_state)
	{
		return a_state == Weapon::kDrawn || a_state == Weapon::kSheathed;
	}

	// A stand-in draws and puts away as its friend does, the game's own way: told to (DrawWeaponMagicHands) the moment
	// its friend's drawn flag and its own weapon state part (kFirst), once it holds what its friend holds (a_ready),
	// so it draws the friend's sword and not its fists; the game then finishes it (AskAgain). Its friend's own graph
	// events (WeapEquip, Unequip, a spell's) are played too, as they come: whichever its graph takes first, the
	// animation's weaponDraw or weaponSheathe event sets the state. If after that ask the state still is the other
	// one, settled, for GRACE (something put it back: a draw turned away and given up), it is told again (kAgain), no
	// sooner than COOL after the last time; those are counted (fixes: the rig's drawFixes=).
	class DrawFix
	{
	public:
		static constexpr auto GRACE = 1500ms;
		static constexpr auto COOL = 3s;

		enum class Ask : std::uint8_t
		{
			kNone,
			kFirst,  // its friend's drawn flag changed (or a new stand-in): told now
			kAgain,  // told before, and its state went back: told again
		};

		// a_wanted: its friend has it drawn; a_state: the stand-in's weapon state; a_ready: it holds what its friend does.
		[[nodiscard]] Ask Due(bool a_wanted, Weapon a_state, bool a_ready, Clock::time_point a_now)
		{
			if (!a_ready) {
				since.reset();
				return Ask::kNone;
			}
			if (TowardDrawn(a_state) == a_wanted) {
				// There, or on its way there (the game finishes a want: AskAgain), told or by its friend's own events:
				// remembered as told, so its friend's next change is told at once and not left to the grace.
				asked = a_wanted;
				since.reset();
				return Ask::kNone;
			}
			if (asked != a_wanted) {
				asked = a_wanted;
				since.reset();
				last = a_now;
				++asks;
				return Ask::kFirst;
			}
			if (!Settled(a_state)) {
				since.reset();  // sheathing while its friend draws, or the other way: told already, under way
				return Ask::kNone;
			}
			if (!since) {
				since = a_now;
			}
			if (a_now - *since < GRACE || (last && a_now - *last < COOL)) {
				return Ask::kNone;
			}
			last = a_now;
			since.reset();
			++fixes;
			return Ask::kAgain;
		}

		// A new stand-in: nothing it was told before counts (it is told its friend's state again when it is ready).
		void Reset()
		{
			asked.reset();
			since.reset();
			last.reset();
		}

		std::uint64_t asks = 0;   // told as its friend's drawn flag changed
		std::uint64_t fixes = 0;  // told again: the first time did not hold

	private:
		std::optional<bool>              asked;
		std::optional<Clock::time_point> since;
		std::optional<Clock::time_point> last;
	};

	// ---- aim ----

	// The pitch a stand-in aims at, in the game's radians (down positive, as an actor's angle x holds it): its friend's
	// while a weapon or a spell is out (a bow aimed up at a dragon, a spell down at a skeever), level otherwise (a pitch
	// on an actor that is only walking would tilt its head for nothing). Held within MAX_AIM_DEGREES.
	// In water under the surface it is the pitch its friend swims at instead, drawn or not (Gait::DivePitch, held within
	// Gait::MAX_DIVE_DEGREES): a dive shows as one.
	inline constexpr float MAX_AIM_DEGREES = 60.0f;

	[[nodiscard]] inline float AimPitch(const Protocol::PlayerState& a_state)
	{
		if (const auto dive = Gait::DivePitch(a_state)) {
			return *dive;
		}
		if ((a_state.flags & Protocol::kWeaponDrawn) == 0) {
			return 0.0f;
		}
		const float degrees = std::clamp(static_cast<float>(a_state.pitch), -MAX_AIM_DEGREES, MAX_AIM_DEGREES);
		return -degrees * std::numbers::pi_v<float> / 180.0f;
	}

	// ---- a stand-in that fell here ----

	// A stand-in deals nothing and is never hurt here (its damage nothing, its health kept full and given back in the
	// health damage hook, a ghost to weapons: "Players"), but a few paths could reach its life all the same: a script's
	// kill (the console's was seen to do nothing), a reanimating spell on its body, a bleedout a wound began before its
	// health came back, a scene's or a mod's knock-out (seen). Its friend stands, so what fell here no longer shows them: it is taken out
	// of the world at once (never moved by its friend's states again: a dead one would be dragged along as a body) and a
	// new one is placed. A paired animation it is held in (Pairs.h) ends first: the pair kills or lets go of it itself.

	// The engine's life states (ACTOR_LIFE_STATE), checked against the game's own in RemotePlayers.cpp.
	inline constexpr std::uint32_t kLifeAlive = 0;
	inline constexpr std::uint32_t kLifeDying = 1;
	inline constexpr std::uint32_t kLifeDead = 2;
	inline constexpr std::uint32_t kLifeUnconscious = 3;
	inline constexpr std::uint32_t kLifeReanimate = 4;
	inline constexpr std::uint32_t kLifeRecycle = 5;
	inline constexpr std::uint32_t kLifeRestrained = 6;
	inline constexpr std::uint32_t kLifeEssentialDown = 7;
	inline constexpr std::uint32_t kLifeBleedout = 8;

	enum class Fall : std::uint8_t
	{
		kStanding,  // alive and up (restrained too: a scene's hold, not a fall)
		kDown,      // bleeding out, an essential actor brought down, or knocked out
		kDead,      // dying, dead, raised as a thrall, or a body the engine recycles
	};

	// a_dead: the engine's own word (Actor::IsDead), which a state this list does not know may still say.
	[[nodiscard]] constexpr Fall FallOf(std::uint32_t a_lifeState, bool a_dead)
	{
		switch (a_lifeState) {
		case kLifeDying:
		case kLifeDead:
		case kLifeReanimate:
		case kLifeRecycle:
			return Fall::kDead;
		case kLifeUnconscious:
		case kLifeEssentialDown:
		case kLifeBleedout:
			return Fall::kDown;  // an essential actor down may be IsDead to the engine too: it is down, not dead
		default:
			return a_dead ? Fall::kDead : Fall::kStanding;  // alive, restrained, or a state this list does not know
		}
	}

	[[nodiscard]] constexpr std::string_view FallName(Fall a_fall)
	{
		switch (a_fall) {
		case Fall::kStanding:
			return "standing";
		case Fall::kDown:
			return "down";
		case Fall::kDead:
			return "dead";
		}
		return "?";
	}

	// When the next stand-in of a friend whose stand-in fell is placed: at once (the usual short wait), unless its
	// stand-ins keep falling (FALLS_MAX within FALLS_WINDOW: a script that kills every actor of a kind, a hazard the friend
	// stands in here), then FALLS_WAIT after the last, so the game is not made to place and take away an actor every few
	// frames. A friend is never given up on: a stand-in is placed again after the wait, every time.
	inline constexpr std::size_t FALLS_MAX = 3;
	inline constexpr auto        FALLS_WINDOW = 30s;
	inline constexpr auto        FALLS_WAIT = 10s;

	class Falls
	{
	public:
		// A stand-in fell at a_now: how much longer than usual to wait before the next is placed (zero: no longer).
		Clock::duration Fell(Clock::time_point a_now)
		{
			++total;
			while (!recent.empty() && a_now - recent.front() >= FALLS_WINDOW) {
				recent.pop_front();
			}
			recent.push_back(a_now);
			if (recent.size() >= FALLS_MAX) {
				++waits;
				return FALLS_WAIT;
			}
			return Clock::duration::zero();
		}

		std::uint64_t total = 0;  // every fall of this friend's stand-ins this session
		std::uint64_t waits = 0;  // times the next one waited FALLS_WAIT

	private:
		std::deque<Clock::time_point> recent;
	};
}
