#pragma once

#include "Protocol.h"
#include "game/Altars.h"
#include "game/Held.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace PexRead
{
	struct Script;
}

// Doors, locks and mechanisms in a session (docs/DESIGN.md, "Doors, locks and mechanisms"; the rules, free of the game,
// are src/game/RefRules.h). The game's own events say what changed: a door or gate opened or closed
// (TESOpenCloseEvent), a lock changed (TESLockChangedEvent: picked, unlocked with a key, locked by a script), our
// player used something (TESActivateEvent). Each is read on the next frame and reported if the session doesn't know it
// yet; the session's word on each reference is applied here where it reads otherwise, at once when the reference is
// loaded and once it loads otherwise; a friend's use of a mechanism is made here by their stand-in.
//
// From the tick only (GameThread), except the event sinks, which only queue. The tick is not yet the game's main thread
// (GameThread.h): the game writes made here are counted when they are made off it (`refs`: offmain=).
namespace WorldObjects
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// At kDataLoaded: the event sinks. False when the game's event source is not there (said in the log).
	bool Install();

	// A script's compiled code by its type (none: it can't be read), read once and kept: what it hands out stays. Any thread, but
	// it may read a file: OnReader has a_do run on the thread that reads them.
	[[nodiscard]] const PexRead::Script* ScriptFile(std::string_view a_type);
	void                                 OnReader(std::function<void()> a_do);

	// The session let us in as a_playerId: what this game knew of the last session's doors is forgotten.
	void Welcomed(std::uint32_t a_playerId);

	// Once a tick while in a session and let in: reports what changed here, applies the session's words that waited,
	// and asks for every kept word again after a load. a_send sends one packet on the reliable channel.
	void Frame(const SendFn& a_send);

	// Once a tick outside a session: the doors and locks that change here go into the world's record (WorldRecord), nothing else.
	void Alone();

	// The host's own record's words this world does not have yet (WorldRecord): applied once their references load.
	void Owed(const std::vector<Protocol::RefState>& a_states);
	// The host's own record's words, told to the session just now: this world's (OldWords.h).
	void Said(const std::vector<Protocol::RefState>& a_states);
	// Of the host's doors its record is about to tell: those that read otherwise now (a quest locked one while our player was
	// elsewhere), as they read. The open state is read only of one with its 3D; one not in memory is left out.
	[[nodiscard]] std::vector<Protocol::RefState> AsTheyAre(const std::vector<Protocol::RefState>& a_states);
	// ... and of the pieces its record tells: those in memory that read switched otherwise, that part alone.
	[[nodiscard]] std::vector<Protocol::UseMark> AsTheyAre(const std::vector<Protocol::UseMark>& a_marks);
	// Doors our game put back as they were made, the server told: the session has no word on them, so the next change is news.
	void Forgotten(const std::vector<std::uint32_t>& a_refs);
	// The host is in another world: the session's words were the last one's, and are asked for afresh.
	void HostWorldNew();

	// From the session: its word on a reference (kRemoteRefState), and a friend's use of a mechanism (kRemoteActivate).
	void Heard(const Protocol::RefState& a_state);
	void Used(const Protocol::Activation& a_use);
	// The trigger areas the group set off while this game was not there (kTriggersDone: at the join, after a load; the host's own
	// game hears the session's after its reset, and waits for those its save lacks).
	void HeardTriggers(const Protocol::TriggersDone& a_done);
	// The host's own game: its reset came back (kQuestReset). What it heard of trigger areas before is of its world before.
	void HostReset();
	// ... and what a friend's use did in their game (kRemoteUseEffects): made here where our stand-in's use did not
	// (docs/DESIGN.md, "What a use did"; the rules are src/game/UseRules.h).
	void HeardEffects(const Protocol::UseEffects& a_effects);
	// ... and the last word on pieces uses switched or moved (kUseMarks, or the host's own record's owed ones): made here
	// quietly, now or once each is loaded, where this world does not have it already.
	// a_followed: pieces that changed later in a friend's game (kPieceMarks); an animation of one loaded here is its own script's.
	void HeardMarks(const Protocol::UseMarks& a_marks, bool a_followed = false);

	// Whether our player holds a_base on loan for a friend's use now (UseRules::Loans): a script's move of it is the friend's
	// own move, which their game says, and getting it is no reward. Any thread.
	[[nodiscard]] bool LentToUs(std::uint32_t a_base);
	// Main thread: what that thing does from now on is no effect of our player's use of it (UseRules::Capture::End).
	void EndUse(std::uint32_t a_ref);

	// Whether a script's run that a friend's stand-in began may take a_form from our player: an item, a reference of one, or a
	// list of them, none of it of a kind that is never lent (UseRules::MayTakeOurs). Any thread.
	[[nodiscard]] bool FriendsUseMayTake(const RE::TESForm* a_form);

	// The altars a use of a_ref reaches (docs/DESIGN.md, "Altars that take armor or weapons"): itself, when a script of its own
	// takes armor, weapons or ammunition from its user, and the references its use passes on to, by the game's own list or by its
	// link: those are named with none taken too, as a run of theirs names a_ref as its user. Any thread.
	[[nodiscard]] std::vector<Altars::Place> AltarsOf(RE::TESObjectREFR* a_ref);
	// ... a_ref alone.
	[[nodiscard]] Altars::Place AltarOf(RE::TESObjectREFR* a_ref);

	// What a_ref holds for whoever uses it (docs/DESIGN.md, "Things that hold an item"), by its own scripts; none: nothing. Any thread.
	[[nodiscard]] std::optional<Held::Place> HeldAt(RE::TESObjectREFR* a_ref);
	// Every placed thing with a script bound now that holds something. For the developer channel: it reads many scripts.
	[[nodiscard]] std::vector<Held::Place> HeldThings();

	// a_count of a_base left our player's inventory (the container event's sinks, any thread): how many of them were their
	// own, which the session hears of as it does of any move of our player's, and how many were lent, which it never does
	// (UseRules::Loans::Left; a_byHand: a menu our player moved it in was open). PutByUs also sees to the lent ones in the
	// holder they went into; what lies on the ground is DropSync's, which clears it (own and lent: LeftByUs).
	struct LeftUs
	{
		std::uint32_t own = 0;
		std::uint32_t lent = 0;
	};
	[[nodiscard]] LeftUs        LeftByUs(std::uint32_t a_base, std::uint32_t a_count, bool a_byHand);
	[[nodiscard]] std::uint32_t PutByUs(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count, bool a_byHand);
	// ... and a_count taken out of a_holder: less the lent ones our player had put there by hand (on loan again).
	[[nodiscard]] std::uint32_t TakenByUs(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count);
	// Whether the item leaving our player on this thread now is a loan being taken back: no move of theirs at all.
	[[nodiscard]] bool TakingBack();

	// SKSE's kSaveGame, before the game writes the save (and before the stand-ins are taken out): the items lent for
	// friends' uses are taken back.
	void BeforeSave();

	// Reads compiled scripts from their files on the thread that reads ahead, one behind another and behind what the areas around
	// our player need: a_each is called there with each one (none: it could not be read), which is not kept,
	// and the milliseconds it took.
	void ReadScripts(std::vector<std::string> a_types, std::function<void(const std::string&, const PexRead::Script*, double)> a_each);

	// From the session: a report of ours it did not take (kRefRefused). It is no longer out; a busy one goes again.
	void Refused(const Protocol::RefRefusal& a_refusal);

	// A save was loaded or a new game started: its doors are as that world has them, so every word of the session is
	// asked for again and applied in full. a_other: our game hosts and this is another world (WorldRecord.h):
	// the session's words are the last world's, not asked for and never made in this one.
	void AfterLoad(bool a_other);

	// The session ended.
	void Clear();

	// Developer channel: `refs` (counts), `refs near [radius [kind]]` (this class's loaded references near our player), `refs
	// refuse <on|off>` (friends' uses refused here, the rig's stand-in for a script that does nothing for a stand-in), `ref
	// <hex id>` (one reference), `use <hex id>` (our player uses it, as the activate key does).
	[[nodiscard]] std::string Command(std::string_view a_args);
	[[nodiscard]] std::string One(std::string_view a_args);
	[[nodiscard]] std::string Use(std::string_view a_args);
	// `script <hex id>`: the Papyrus scripts bound to it, each one's state and whole-number and true/false variables. A quest's own
	// too, those on its aliases, and what each of its aliases holds. `script asleep <word>`: the runs of the script engine that
	// wait (a Wait, a move) in a function whose name, or its script's, has that word in it.
	[[nodiscard]] std::string Scripts(std::string_view a_args);
	// `anims <hex id>`: the animation events read on it lately (a friend's use's made here marked *), the last one.
	[[nodiscard]] std::string Anims(std::string_view a_args);
	// `enables <hex id> [radius]`: the references near it a use's effect can enable or disable, and which are disabled.
	[[nodiscard]] std::string Enables(std::string_view a_args);
}
