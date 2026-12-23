#pragma once

#include "game/RefRules.h"
#include "game/TriggerScripts.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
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
// starts it there and is not said, and what it moves goes back to the session's word after (RefRules::Settle::Late), so
// nobody's gate shuts because a latecomer came through, theirs neither.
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
		std::uint32_t aliasDoes = 0;  // ... and what the scripts of the quest aliases it is in now do: a set-off is relayed to them too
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
		// An alias's script that sets a stage would set it in every game by the set-off, past the care the quests' own sharing
		// takes with it (a stage that takes everything the player carries): that area stays each game's own.
		if ((a_facts.aliasDoes & TriggerScripts::kStage) != 0) {
			return Class::kOwn;
		}
		return TriggerScripts::Judge(a_facts.does | a_facts.aliasDoes) == TriggerScripts::Verdict::kShared ? Class::kShared : Class::kOwn;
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

	// When an enter of our player's is said. One while the loading screen is up is not said then, and nothing near the
	// trigger is read, while the load's cells are attached and the old ones unloaded; its scripts have it as they would
	// alone. A door, a journey or a coc that ends in a trigger area is a walk into it all the same, and is said once our
	// player is in the world. A save loaded (or a new game) that has them stand in one is not: they were in it.
	enum class Telling : std::uint8_t
	{
		kNow,
		kOnArrival,
		kNever,
	};
	[[nodiscard]] constexpr Telling Said(bool a_shareTriggers, bool a_inWorld, bool a_newWorld)
	{
		return !a_shareTriggers ? Telling::kNever : a_inWorld ? Telling::kNow : a_newWorld ? Telling::kNever : Telling::kOnArrival;
	}

	// Our player said into one trigger at most once in REPORT_GAP: stepping about on its edge sends an enter each time.
	// Short, for a trigger that works each time it is entered works each time in every game.
	inline constexpr auto REPORT_GAP = std::chrono::seconds(2);
	// A friend's word on a trigger our player walked into this lately crossed ours on the way: it is started here already.
	inline constexpr auto OWN_WINDOW = std::chrono::seconds(3);
	// A group walks in one behind the other: whoever comes this soon after a friend's walk started it here walks into
	// something that has started.
	inline constexpr auto        GROUP_WINDOW = std::chrono::seconds(10);
	// By then a friend's walk made here has run its scripts: one that still stands in the state it was in, and would have
	// left it, did nothing for our player (they were in a fight, a level short).
	inline constexpr auto        RUN_BY = std::chrono::seconds(1);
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
		// Our player walked into a shared trigger now; a_state: the state its scripts stand in (empty: none that tells).
		[[nodiscard]] Walk Ours(std::uint32_t a_ref, Clock::time_point a_now, std::string_view a_state = {})
		{
			Trim(a_now);
			auto& entry = entries[a_ref];
			// A quest moved on since: what the trigger's scripts ask of it may be so only now, so the walk counts. So does
			// one into scripts the friend's walk did not move.
			const bool untouched = !a_state.empty() && a_state == entry.state && a_now - entry.made >= RUN_BY;
			if (entry.made != Clock::time_point{} && a_now - entry.made < GROUP_WINDOW && questMoved <= entry.made && !untouched) {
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

		// A friend's walk set it off here, its scripts in a_state as it did (Ours). True: the group had set it off before
		// without us (Missed), so this start is a late one here, as our own walk's would be (Sent).
		bool Made(std::uint32_t a_ref, Clock::time_point a_now, std::string_view a_state = {})
		{
			Trim(a_now);
			auto& entry = entries[a_ref];
			entry.made = a_now;
			entry.state = a_state;
			return missed.erase(a_ref) != 0;
		}

		// It did not after all: the script machine took no event.
		void Unmade(std::uint32_t a_ref)
		{
			if (const auto it = entries.find(a_ref); it != entries.end()) {
				it->second.made = {};
			}
		}

		// The group set it off, and not here.
		void Missed(std::uint32_t a_ref)
		{
			if (missed.size() < MAX_MISSED) {
				missed.insert(a_ref);
			}
		}

		// The host is in another world (kHostWorld): what the group set off in the one before is there to walk into.
		void NewWorld() { missed.clear(); }

		// In the host's own game, its reset back from the server: what it heard of areas before is of its world before.
		// a_notHere: those its save remembers the group set off that this world has not had yet (WorldRecord::AreasNotHere).
		// Those the session has besides follow (WorldRecord::HeardAreas).
		void HostReset(std::span<const std::uint32_t> a_notHere)
		{
			missed.clear();
			for (const auto ref : a_notHere) {
				Missed(ref);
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
			std::string       state;      // ... and the state its scripts stood in then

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
		bool  stage = false;               // its scripts set a quest's stage as well (TriggerScripts::kStage)
		bool  friendNear = false;          // the friend who walked in is near our player (QuestSync::FriendNear)
	};

	enum class Verdict : std::uint8_t
	{
		kSetOff,     // sent to its scripts with our player as the one who walked in
		kAlready,    // our player walked into it as they did: started here
		kNotLoaded,  // not here now (another cell, a load under way, disabled): noted (Walks::Missed)
		kNotShared,  // not a shared trigger here (another version of a mod, a trap)
		kFar,        // it sets a stage too, and the friend is far: noted as kNotLoaded, and the stage goes the quests' way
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
		// A stage may move whoever is there or play them a scene, so the quests' sharing holds such a one back from a player far
		// from its doer (QuestRules, "a stage that moves the player"); a set-off would make it here at once.
		return a_here.stage && !a_here.friendNear ? Verdict::kFar : Verdict::kSetOff;
	}

	// Whether the group's set-off is kept for our player's own walk (Walks::Missed): it was not made here for where they are.
	[[nodiscard]] constexpr bool Keeps(Verdict a_verdict) { return a_verdict == Verdict::kNotLoaded || a_verdict == Verdict::kFar; }

	// Whether it has started in this world now (what the host's record keeps: WorldRecord::SetOff). a_sent: the script machine
	// took the event.
	[[nodiscard]] constexpr bool StartedHere(Verdict a_verdict, bool a_sent) { return !Keeps(a_verdict) && (a_verdict != Verdict::kSetOff || a_sent); }

	// A friend's walk was to be set off here, and the script machine took the event or not. Its scripts run a moment from now,
	// as a lever's do: a gate they flip must not be found moved by the friend's word on it already, nor what they do be said
	// back (RefRules::Settle). a_late (Walks::Made): the group had moved what it moves before, and the session's word on that
	// was made here, so our scripts, running for the first time, may flip an open gate shut: it goes back to that word
	// (Settle::Late), as after our own late walk. When the script machine took none, our player's own walk is no walk behind theirs.
	inline void Sent(Walks& a_walks, RefRules::Settle& a_settle, std::uint32_t a_ref, Clock::time_point a_now, bool a_sent, bool a_late)
	{
		if (a_sent && a_late) {
			a_settle.Late(a_now);
		} else if (a_sent) {
			a_settle.Used(a_now);
		} else {
			a_walks.Unmade(a_ref);
		}
	}

	// The host's own game, the session's list just heard after a load (Protocol::kTriggersDone): our player walked into one of
	// a_listed while the list was on its way, so that walk was said as the group's first and was not. Its scripts may flip a gate
	// the group has open: it settles as our late walk does. All that is listed is asked about, not only what this world has not
	// had: that walk is in its record already. Not for a friend's game: a list it asked for may hold its own first walk.
	// How many there were.
	inline std::size_t Crossed(const Walks& a_walks, RefRules::Settle& a_settle, std::span<const std::uint32_t> a_listed, Clock::time_point a_now)
	{
		const auto crossed = static_cast<std::size_t>(std::ranges::count_if(a_listed, [&](std::uint32_t a_ref) { return a_walks.OursLately(a_ref, a_now); }));
		if (crossed != 0) {
			a_settle.Late(a_now);
		}
		return crossed;
	}

	// Why a friend's walk is not even judged here; nullptr when it is.
	[[nodiscard]] constexpr const char* Refuses(bool a_shareTriggers, bool a_awaitsReset)
	{
		return !a_shareTriggers ? "off (bShareTriggers)" :
		       a_awaitsReset    ? "of the world before our load" :  // the host's: said before the server heard that its world is a new one
		                          nullptr;
	}

	// Whether a game asks for the areas set off after a load. Not the host's: its reset is still to come
	// (QuestSync::Frame), so the list it would get may be the old world's. The server sends it the list after that reset.
	[[nodiscard]] constexpr bool AsksAfterLoad(bool a_hostsWorld) { return !a_hostsWorld; }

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
		case Verdict::kFar:
			return "it sets a quest's stage and they are far from ours";
		}
		return "?";
	}
}
