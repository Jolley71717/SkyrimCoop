#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Altars that take armor or weapons, the game side (docs/DESIGN.md, "Altars that take armor or weapons"; the rules, free of the
// game, are src/game/AltarRules.h, and which references are altars src/game/AltarScripts.h). WorldObjects says when one is used,
// by our player or by a friend's stand-in; Keeps asks here what a script's run is to be told as it counts, takes or gives an item.
// What lies on each altar is kept here, said to the session after our player's use, and brought to the session's word by the
// altar's own script, run by nobody.
//
// Calls come from any thread the script engine runs on (Judge, OurUse); one lock, under which nothing of the game is called.
namespace Altars
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// A reference whose script takes armor, weapons or ammunition from its user (WorldObjects::AltarsOf).
	struct Place
	{
		std::uint32_t              ref = 0;
		std::uint32_t              via = 0;     // the reference our player uses for it (a pedestal), whose script uses this one; 0: itself
		std::vector<std::uint32_t> named;       // what it takes, of what its scripts name; none: it takes nothing we know of
		std::vector<std::string>   scripts;     // those that take it
		std::uint32_t              cell = 0;    // the interior cell it stands in, else its worldspace
	};

	// Our player uses these now, before their scripts run (the activate event's sink, any thread).
	void OurUse(std::vector<Place> a_places);
	// A friend's stand-in is about to: a_held is what the friend's game says they held.
	void FriendsUse(const std::vector<Place>& a_places, std::uint32_t a_standIn, const std::vector<Protocol::LentItem>& a_held);

	// Whether a run of a_object's script that names a_user as its user is a friend's or nobody's, though a_user is no stand-in: a
	// pedestal a friend used, our own run that brings the altar to the session's word, or one of these that a save caught halfway
	// (a stand-in is none after the load). Any thread.
	[[nodiscard]] bool NotOurs(std::uint32_t a_object, std::uint32_t a_user);
	// Whether any run may have to be answered now: GetItemCount is asked by many scripts, and of the others nothing is looked up.
	[[nodiscard]] bool Answers();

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
		std::uint32_t      object = 0;  // whose event began the run
		std::uint32_t      user = 0;    // ... and whom that names
		bool               friends = false;  // a stand-in's, or NotOurs
		RE::TESObjectREFR* on = nullptr;
		RE::TESForm*       form = nullptr;
		std::int32_t       count = 0;
	};
	struct Verdict
	{
		bool         made = true;  // the game's own call
		std::int32_t answer = 0;   // else what it is answered (kCount)
		bool         laid = false;  // kGive to our player: what was laid there before, so no gift of the altar's
	};
	// None: no altar's affair.
	[[nodiscard]] std::optional<Verdict> Judge(const Call& a_call);
	// The script event of a use, sent to the thing alone, for its scripts of these types (Held has its own runs of it). False: the
	// script engine took no call. Main thread.
	bool SendUse(RE::TESObjectREFR* a_thing, RE::TESObjectREFR* a_user, const std::vector<std::string>& a_scripts);
	// Whether a run is nobody's: what it would show is shown to nobody.
	[[nodiscard]] bool Nobodys(std::uint32_t a_stack, std::uint32_t a_object, std::uint32_t a_user);

	void Welcomed(std::uint32_t a_playerId, bool a_host);
	// From the session (kRemoteAltars).
	void Heard(const Protocol::AltarBatch& a_batch);
	// The host is in another world: the session's words were the last one's, and are asked for afresh.
	void HostWorldNew();
	void Clear();

	// Once a tick, in a session and let in; and outside one: what an altar or our player is owed is given then too.
	void Frame(const SendFn& a_send);
	void Alone();

	void BeforeLoad();
	void AfterLoad(bool a_worked);

	// The co-save: what lies on each altar, what is owed, and which altars' scripts were running for a friend or for nobody.
	inline constexpr std::uint32_t COSAVE_ALTARS = 0x4C414B53;  // "SKAL"
	inline constexpr std::uint32_t COSAVE_ALTARS_VERSION = 3;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `altars` (counts, one line), `altars <hex id>` (what lies there, what the session says does, what it owes),
	// `altars of <hex id>` (which altars a use of that reference reaches, and what they take).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
