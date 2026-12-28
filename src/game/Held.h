#pragma once

#include "HeldRules.h"
#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Things that hold an item for whoever uses them, the game side (docs/DESIGN.md, "Things that hold an item"; the rules, free of the
// game, are src/game/HeldRules.h, and which things those are src/game/HeldScripts.h). WorldObjects says when our player uses one (a
// friend's use runs none of its scripts here: the session's word brings what it did); Keeps asks here what a script's run is to be told as it counts, takes or gives. How each stands is
// kept here, said to the session after our player's use, and brought to the session's word by the thing's own script, run once
// more with our player as its user: many of these scripts heed nobody else.
//
// Judge, Own, Shows and the uses come from any thread the script engine runs on; one lock, under which nothing of the game is called.
namespace Held
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	struct Place
	{
		std::uint32_t              ref = 0;
		std::uint32_t              cell = 0;  // the interior cell it stands in, else its worldspace
		std::vector<std::uint32_t> bases;     // what it may hold
		bool                       certain = false;  // certain references, which every world has of its own
		std::vector<std::string>   scripts;
		std::optional<bool>        full;  // by the state its script is in now (HeldScripts::StandsOf); none: that says nothing
		bool                       busy = false;  // its script has such states, and is in none of them now: in the middle of a use
	};

	// Before the thing's script runs: our player's use.
	void OurUse(Place a_place);
	// Whether that use, begun at a_at, left the thing other than it was (HeldRules::Kept). None: not known yet.
	[[nodiscard]] std::optional<bool> Kept(std::uint32_t a_ref, std::chrono::steady_clock::time_point a_at);

	// The first word of a friend's use that handed the item straight back (HeldRules::Passes): the thing's own script is run here as well.
	// Main thread. False: not here, or known already.
	bool HandedBack(std::uint32_t a_ref, std::uint32_t a_player, std::uint32_t a_seq);
	// ... and one from before our player came here, of which the last animation is kept.
	[[nodiscard]] HeldRules::Passes::Late LateWord(std::uint32_t a_ref, std::string_view a_event, std::optional<std::pair<std::string_view, std::chrono::steady_clock::time_point>> a_played);
	// Whether such a run is due or watched for: the animations sent are read meanwhile.
	[[nodiscard]] bool Passing();

	// Whether a run of ours may have to be answered now: GetItemCount is asked by many scripts, and of the others nothing is looked up.
	[[nodiscard]] bool Answers();
	// Whether a stack is a run of ours, begun for the session's word and not by our player's use.
	[[nodiscard]] bool Own(std::uint32_t a_stack, std::uint32_t a_object, std::uint32_t a_user);
	// Whether a message such a run shows is shown: never a box, and a line in the corner only once something of our player's moved.
	[[nodiscard]] bool Shows(std::uint32_t a_stack, bool a_box);  // of one of ours (Own)

	enum class Act : std::uint8_t
	{
		kCount,  // ObjectReference.GetItemCount
		kTake,   // ObjectReference.RemoveItem
		kGive,   // ObjectReference.AddItem
	};
	struct Call
	{
		Act                act = Act::kCount;
		std::uint32_t      stack = 0;
		std::uint32_t      object = 0;       // whose event began the run
		std::uint32_t      user = 0;         // ... and whom that names
		bool               friends = false;  // a stand-in's
		RE::TESObjectREFR* on = nullptr;
		RE::TESForm*       form = nullptr;
	};
	struct Verdict
	{
		bool         made = true;  // the game's own call
		std::int32_t answer = 0;   // else what it is answered (kCount)
	};
	// None: no such thing's affair.
	[[nodiscard]] std::optional<Verdict> Judge(const Call& a_call);

	void Welcomed(std::uint32_t a_playerId, bool a_host);
	// From the session (kRemoteAltars), what Altars takes of it: an answer to an older ask is none.
	void Heard(const Protocol::AltarBatch& a_batch);
	void HostWorldNew();
	void Clear();

	// Main thread, once a tick, in a session and let in; and outside one.
	void Frame(const SendFn& a_send);
	void Alone();

	void BeforeLoad();
	void AfterLoad(bool a_worked);

	// The co-save: how each thing stands (HeldRules::Each::Save).
	inline constexpr std::uint32_t COSAVE_HELD = 0x44484B53;  // "SKHD"
	inline constexpr std::uint32_t COSAVE_HELD_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `held` (counts, one line), `held <hex id>` (what it may hold, how it stands here and in the session), `held all`
	// (every placed thing with a script bound now that the rule takes in, each with its script, in the log; how many, in the answer).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
