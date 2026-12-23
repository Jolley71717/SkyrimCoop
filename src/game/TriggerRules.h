#pragma once

#include "game/TriggerScripts.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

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
// The class is told by the scripts' own code, never by a script's or a form's name (src/game/TriggerScripts.h): a reference
// of the load order, not a trap's (src/game/Traps.h owns those), whose bound scripts answer OnTriggerEnter with something
// that changes the world and nothing that is the walker's own. A trigger that hurts, moves, pays or teaches whoever walks
// in, plays them music or answers their walk out again stays each player's own; one that only moves a quest on stays each
// game's own walk too, for the quest's stage goes to the others by itself (src/game/QuestRules.h).
//
// A shared trigger our player walks into goes to the session as a use of it (Protocol::Activation, kTrigger), and what it
// did near it is said as a mechanism use's effects are (UseRules). Each other game that has it loaded sets it off through
// its own scripts, with its own player as the one who walked in (most act for the player alone), wherever that player
// stands: nothing it does is done to them. Then it has started for the whole group, once: a player who walks in behind the
// others (GROUP_WINDOW) does not start it again. A game that did not have it loaded, or joined later, or loaded a save,
// notes that the group did it (Walks::Missed; the server keeps the list, common/TriggerBook.h): its player's own walk later
// starts it there and is not said, so nobody's gate shuts because a latecomer came through.
namespace TriggerRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr std::string_view ENTER_EVENT = "OnTriggerEnter";

	// Papyrus names are not case-sensitive (a compiled script keeps the case its author wrote).
	[[nodiscard]] constexpr bool SameName(std::string_view a_a, std::string_view a_b) { return PexRead::Same(a_a, a_b); }

	// What a reference that sent a trigger event is, as the game reads it.
	struct Facts
	{
		bool shareable = false;     // of the load order (not made as the game ran)
		bool answersEnter = false;  // a bound script of it (or a type it extends) has code for OnTriggerEnter
		std::uint32_t does = 0;     // what those scripts do, together (TriggerScripts::Does)
		bool trap = false;          // a trap this game shares (Traps::IsTrap)
	};

	enum class Class : std::uint8_t
	{
		kShared,    // set off in every game: ours said, a friend's made here, a stand-in's own walk not
		kRuntime,   // made as the game ran: no other game has it
		kNoScript,  // nothing of it answers OnTriggerEnter (an engine-only trigger: a hazard, an acoustic space)
		kTrap,      // a trap's (Traps owns it)
		kOwn,       // each game's own, by what its scripts do (TriggerScripts::Judge)
	};

	[[nodiscard]] constexpr Class Of(const Facts& a_facts)
	{
		if (!a_facts.shareable) {
			return Class::kRuntime;
		}
		if (a_facts.trap) {
			return Class::kTrap;
		}
		if (!a_facts.answersEnter) {
			return Class::kNoScript;
		}
		return TriggerScripts::Judge(a_facts.does) == TriggerScripts::Verdict::kShared ? Class::kShared : Class::kOwn;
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
		case Class::kOwn:
			return "own";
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

	// ---- our player's walks ------------------------------------------------------------------------------------------

	// Our player put into a trigger while a load is under way (a coc, a door, a save loaded: the loading screen up, our
	// player not yet in the world) did not walk in: that enter is not said, and nothing near the trigger is read, while
	// the load's cells are attached and the old ones unloaded. Its scripts have it as they would alone.
	[[nodiscard]] constexpr bool Said(bool a_shareTriggers, bool a_inWorld)
	{
		return a_shareTriggers && a_inWorld;
	}

	// Our player said into one trigger at most once in REPORT_GAP: stepping about on its edge sends an enter each time.
	// Short, for a trigger that works each time it is entered works each time in every game.
	inline constexpr auto REPORT_GAP = std::chrono::seconds(2);
	// A friend's word on a trigger our player walked into this lately crossed ours on the way: it is started here already.
	inline constexpr auto OWN_WINDOW = std::chrono::seconds(3);
	// A group walks in one behind the other: whoever comes this soon after a friend's walk started it here walks into
	// something that has started.
	inline constexpr auto        GROUP_WINDOW = std::chrono::seconds(10);
	inline constexpr std::size_t MAX_RECENT = 256;
	inline constexpr std::size_t MAX_MISSED = 8192;  // Protocol::MAX_TRIGGERS

	enum class Walk : std::uint8_t
	{
		kSay,     // sent to its scripts here, and said
		kPaced,   // ... not said: said within REPORT_GAP
		kLate,    // ... not said: the group set it off when this game did not have it
		kInGroup, // not sent to its scripts, nor said: a friend's walk started it here just now
	};

	class Walks
	{
	public:
		// Our player walked into a shared trigger now.
		[[nodiscard]] Walk Ours(std::uint32_t a_ref, Clock::time_point a_now)
		{
			Trim(a_now);
			auto& entry = entries[a_ref];
			// A quest moved on since: what the trigger's scripts ask of it may be so only now, so the walk counts.
			if (entry.made != Clock::time_point{} && a_now - entry.made < GROUP_WINDOW && questMoved <= entry.made) {
				++inGroup;
				return Walk::kInGroup;
			}
			entry.entered = a_now;
			if (missed.erase(a_ref) != 0) {
				++late;
				entry.said = a_now;  // and not said by a step on its edge either
				return Walk::kLate;
			}
			if (entry.said != Clock::time_point{} && a_now - entry.said < REPORT_GAP) {
				++paced;
				return Walk::kPaced;
			}
			entry.said = a_now;
			return Walk::kSay;
		}

		// Whether our player walked into it within OWN_WINDOW before a_now.
		[[nodiscard]] bool OursLately(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = entries.find(a_ref);
			return it != entries.end() && it->second.entered != Clock::time_point{} && it->second.entered <= a_now && a_now - it->second.entered < OWN_WINDOW;
		}

		// A friend's walk set it off here.
		void Made(std::uint32_t a_ref, Clock::time_point a_now)
		{
			Trim(a_now);
			entries[a_ref].made = a_now;
			missed.erase(a_ref);
		}

		// The group set it off, and not here.
		void Missed(std::uint32_t a_ref)
		{
			if (missed.size() < MAX_MISSED) {
				missed.insert(a_ref);
			}
		}

		void QuestMoved(Clock::time_point a_now) { questMoved = a_now; }

		void Clear()
		{
			entries.clear();
			missed.clear();
			questMoved = {};
		}
		[[nodiscard]] std::size_t Size() const { return entries.size(); }
		[[nodiscard]] std::size_t Waiting() const { return missed.size(); }

		std::uint64_t paced = 0;
		std::uint64_t late = 0;
		std::uint64_t inGroup = 0;

	private:
		struct Entry
		{
			Clock::time_point entered{};  // our player's last walk
			Clock::time_point said{};
			Clock::time_point made{};     // a friend's, set off here

			[[nodiscard]] Clock::time_point Last() const { return (std::max)({ entered, said, made }); }
		};

		void Trim(Clock::time_point a_now)
		{
			if (entries.size() < MAX_RECENT) {
				return;
			}
			std::erase_if(entries, [&](const auto& a_e) { return a_now - a_e.second.Last() >= GROUP_WINDOW; });
			while (entries.size() >= MAX_RECENT) {  // all recent: the oldest goes
				const auto oldest = std::ranges::min_element(entries, [](const auto& a_l, const auto& a_r) { return a_l.second.Last() < a_r.second.Last(); });
				entries.erase(oldest);
			}
		}

		std::unordered_map<std::uint32_t, Entry> entries;
		std::unordered_set<std::uint32_t>        missed;
		Clock::time_point                        questMoved{};
	};

	// ---- a friend's set-off, made here -----------------------------------------------------------------------------

	struct Here
	{
		bool  loaded = false;              // the trigger is here, in an attached cell, enabled, and our player in the world
		Class trigger = Class::kNoScript;  // as this game's own reference reads
		bool  ourLately = false;           // our player walked into it within OWN_WINDOW (Walks::OursLately)
	};

	enum class Verdict : std::uint8_t
	{
		kSetOff,     // sent to its scripts with our player as the one who walked in
		kAlready,    // our player walked into it as they did: started here
		kNotLoaded,  // not here now (another cell, a load under way, disabled): noted (Walks::Missed)
		kNotShared,  // not a shared trigger here (another version of a mod, a trap)
	};

	[[nodiscard]] constexpr Verdict Judge(const Here& a_here)
	{
		if (!a_here.loaded) {
			return Verdict::kNotLoaded;
		}
		if (a_here.trigger != Class::kShared) {
			return Verdict::kNotShared;
		}
		return a_here.ourLately ? Verdict::kAlready : Verdict::kSetOff;
	}

	[[nodiscard]] constexpr const char* VerdictName(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kSetOff:
			return "set off";
		case Verdict::kAlready:
			return "our player set it off lately";
		case Verdict::kNotLoaded:
			return "not loaded here";
		case Verdict::kNotShared:
			return "not a shared trigger here";
		}
		return "?";
	}
}
