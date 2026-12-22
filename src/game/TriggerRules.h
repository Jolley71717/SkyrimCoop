#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>

// Trigger areas (docs/DESIGN.md, "Trigger areas"). Kept free of the game so every rule is tested
// (tests/TriggerTests.cpp); src/game/WorldObjects.cpp reads the game and makes what these decide.
//
// A trigger volume is a reference with a box or a sphere the engine watches (its primitive's phantom). Each frame the
// engine collects what overlaps it and, for each reference newly in it, sends TESTriggerEnterEvent {the trigger, the
// reference} (+4066C0, through the event source at ScriptEventSourceHolder+0x1028); the script machine's sink of that
// event (+9E01A0, SkyrimVM+0x160) sends the Papyrus event OnTriggerEnter(akActionRef) to the trigger's scripts, and its
// sinks of TESTriggerEvent (+9E0000, OnTrigger, every frame while inside) and TESTriggerLeaveEvent (+9E0340,
// OnTriggerLeave) the same way. So it is sent for any reference, a friend's stand-in included, and what it does is the
// script's: most quest triggers act only for the player (akActionRef == Game.GetPlayer()), so in the friend's game the
// scene, the ambush or the stage it starts happened, and in ours, where only their stand-in walked in, nothing did.
//
// The class is told by what the engine keeps, never by a script's or a form's name: a reference that sent a trigger
// event and whose bound scripts answer OnTriggerEnter (a function of that name in a script's own type or a type it
// extends, in its empty state or a named one), of the load order (no runtime reference), and not a trap's (src/game/
// Traps.h owns those: pressure plates and tripwires each game's own, or the trap's word). So a mod's trigger is shared as
// the base game's are. A shared trigger our player walks into goes to the session as a use of it (Protocol::Activation,
// kTrigger) and what it did near it is said as a mechanism use's effects are (UseRules); each other game sets it off
// through the trigger's own scripts (OnTriggerEnter sent to them as the engine sends it), with its own player as the one
// who walked in when that player is near the trigger, else with the friend's stand-in (a script that answers anyone
// still does what it did), and never when its own player walked in lately (it did it here by itself). A friend's
// stand-in's own walk sets off no shared trigger here (its three Papyrus events are not sent), so a trigger has one
// source, the friend's word, and a script that answers anyone does not run twice.
namespace TriggerRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr std::string_view ENTER_EVENT = "OnTriggerEnter";

	// Papyrus names are not case-sensitive (a compiled script keeps the case its author wrote).
	[[nodiscard]] constexpr bool SameName(std::string_view a_a, std::string_view a_b)
	{
		if (a_a.size() != a_b.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			const auto l = a_a[i] >= 'A' && a_a[i] <= 'Z' ? static_cast<char>(a_a[i] - 'A' + 'a') : a_a[i];
			const auto r = a_b[i] >= 'A' && a_b[i] <= 'Z' ? static_cast<char>(a_b[i] - 'A' + 'a') : a_b[i];
			if (l != r) {
				return false;
			}
		}
		return true;
	}

	// What a reference that sent a trigger event is, as the game reads it.
	struct Facts
	{
		bool shareable = false;     // of the load order (not made as the game ran)
		bool answersEnter = false;  // a bound script of it (or a type it extends) has an OnTriggerEnter
		bool trap = false;          // a trap this game shares (Traps::IsTrap)
	};

	enum class Class : std::uint8_t
	{
		kShared,    // set off in every game: ours said, a friend's made here, a stand-in's own walk not
		kRuntime,   // made as the game ran: no other game has it
		kNoScript,  // nothing of it answers OnTriggerEnter (an engine-only trigger: a hazard, an acoustic space)
		kTrap,      // a trap's (Traps owns it)
	};

	[[nodiscard]] constexpr Class Of(const Facts& a_facts)
	{
		if (!a_facts.shareable) {
			return Class::kRuntime;
		}
		if (a_facts.trap) {
			return Class::kTrap;
		}
		return a_facts.answersEnter ? Class::kShared : Class::kNoScript;
	}

	[[nodiscard]] constexpr const char* ClassName(Class a_class)
	{
		switch (a_class) {
		case Class::kShared:
			return "shared";
		case Class::kRuntime:
			return "runtime";
		case Class::kNoScript:
			return "noscript";
		case Class::kTrap:
			return "trap";
		}
		return "?";
	}

	// A friend's stand-in's own trigger event here (enter, inside, leave) is not sent to the trigger's scripts when the
	// trigger is shared (the friend's word sets it off: Judge) or is a trap this game shares (a bear trap's or a
	// tripwire's own OnTriggerEnter: the friend's game, where its player walked in, tells it and the word sets it off
	// here, Traps.cpp). A stand-in walking into a bear trap here snapped it with our player beside it (58 u), and the
	// snap was told as ours (TrapRules::Watch: our player nearer), the 9e4870e gate's traps FAIL. Any other reference's,
	// or any other trigger's (a pressure plate, a trap that sets itself again: each game's own), is sent.
	// The trap's holds whatever bShareTriggers says: traps are shared with it off too (the players' default), and the
	// friend's walk was snapping them here as our player's.
	[[nodiscard]] constexpr bool DropStandInEvent(bool a_standIn, Class a_class, bool a_shareTriggers)
	{
		return a_standIn && (a_class == Class::kTrap || (a_class == Class::kShared && a_shareTriggers));
	}

	// ---- our player's set-offs -------------------------------------------------------------------------------------

	// Our player said into one trigger at most once in REPORT_GAP: stepping in and out on its edge sends an enter each
	// time, and a script that does its work once (most) needs one.
	inline constexpr auto REPORT_GAP = std::chrono::seconds(10);
	// A friend's word on a trigger our player walked into this lately is ours already: the engine set it off here.
	inline constexpr auto OWN_WINDOW = std::chrono::seconds(10);
	inline constexpr std::size_t MAX_RECENT = 256;

	// Our player put into a trigger while a load is under way (a coc, a door, a save loaded: the loading screen up, our
	// player not yet in the world) did not walk in: that enter is not said, and nothing near the trigger is read, while
	// the load's cells are attached and the old ones unloaded. Only bShareTriggers on asks (its sink reads nothing else).
	[[nodiscard]] constexpr bool Said(bool a_shareTriggers, bool a_inWorld)
	{
		return a_shareTriggers && a_inWorld;
	}

	// When our player last walked into each trigger (the engine's enter event, whether said or not).
	class Recent
	{
	public:
		// Our player walked in now: true when it is to be said (none said of it within REPORT_GAP).
		bool Entered(std::uint32_t a_ref, Clock::time_point a_now)
		{
			Trim(a_now);
			auto& entry = entries[a_ref];
			entry.entered = a_now;
			if (entry.said != Clock::time_point{} && a_now - entry.said < REPORT_GAP) {
				++paced;
				return false;
			}
			entry.said = a_now;
			return true;
		}

		// Whether our player walked into it within OWN_WINDOW before a_now.
		[[nodiscard]] bool OursLately(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = entries.find(a_ref);
			return it != entries.end() && it->second.entered <= a_now && a_now - it->second.entered < OWN_WINDOW;
		}

		void                      Clear() { entries.clear(); }
		[[nodiscard]] std::size_t Size() const { return entries.size(); }

		std::uint64_t paced = 0;  // enters not said (within REPORT_GAP of the last said)

	private:
		struct Entry
		{
			Clock::time_point entered{};
			Clock::time_point said{};
		};

		void Trim(Clock::time_point a_now)
		{
			if (entries.size() < MAX_RECENT) {
				return;
			}
			std::erase_if(entries, [&](const auto& a_e) { return a_now - a_e.second.entered >= (std::max)(Clock::duration{ REPORT_GAP }, Clock::duration{ OWN_WINDOW }); });
			while (entries.size() >= MAX_RECENT) {  // all recent: the oldest goes
				const auto oldest = std::ranges::min_element(entries, [](const auto& a_l, const auto& a_r) { return a_l.second.entered < a_r.second.entered; });
				entries.erase(oldest);
			}
		}

		std::unordered_map<std::uint32_t, Entry> entries;
	};

	// ---- a friend's set-off, made here -----------------------------------------------------------------------------

	// Our player this near the trigger (same cell or worldspace) is set off with it as the one who walked in: they are
	// there together, and a quest's trigger acts for the player (its scene, its ambush, its stage). Further, the friend's
	// stand-in walks in (a script that answers anyone acts; one for the player alone does nothing, as nobody of ours is
	// there to see it). About a room's width: a script that acts on who walked in (moves, hurts or shows them something)
	// acts on a player who stood near it, not in it.
	inline constexpr float NEAR_ENOUGH = 1024.0f;

	struct Here
	{
		bool  loaded = false;              // the trigger is here, in an attached cell, enabled
		Class trigger = Class::kNoScript;  // as this game's own reference reads
		float ourDistance = -1.0f;         // our player from it; below 0: another cell or worldspace
		bool  ourLately = false;           // our player walked into it within OWN_WINDOW (Recent::OursLately)
		bool  standIn = false;             // the friend's stand-in is placed here
	};

	enum class Verdict : std::uint8_t
	{
		kOurPlayer,  // sent to its scripts with our player as the one who walked in
		kStandIn,    // ... with the friend's stand-in
		kAlready,    // our player walked into it lately: the engine set it off here
		kNotLoaded,  // not here (another cell, a plugin this game lacks, disabled)
		kNotShared,  // not a shared trigger here (another version of a mod, a trap)
		kNobody,     // our player far and no stand-in placed: nobody here to have walked in
	};

	[[nodiscard]] constexpr Verdict Judge(const Here& a_here)
	{
		if (!a_here.loaded) {
			return Verdict::kNotLoaded;
		}
		if (a_here.trigger != Class::kShared) {
			return Verdict::kNotShared;
		}
		if (a_here.ourLately) {
			return Verdict::kAlready;
		}
		if (a_here.ourDistance >= 0.0f && a_here.ourDistance <= NEAR_ENOUGH) {
			return Verdict::kOurPlayer;
		}
		return a_here.standIn ? Verdict::kStandIn : Verdict::kNobody;
	}

	[[nodiscard]] constexpr const char* VerdictName(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kOurPlayer:
			return "set off with our player";
		case Verdict::kStandIn:
			return "set off with their stand-in";
		case Verdict::kAlready:
			return "our player set it off lately";
		case Verdict::kNotLoaded:
			return "not loaded here";
		case Verdict::kNotShared:
			return "not a shared trigger here";
		case Verdict::kNobody:
			return "our player far and no stand-in placed";
		}
		return "?";
	}
}
