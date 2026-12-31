#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

// What of ours stays in the world through a save, kept out of it all the same (RemotePlayers::BeforeSave). Every
// friend's stand-in used to be taken out of the world just before a save (disabled, deleted a second later) and placed
// anew after it, so the friend vanished at every quicksave and autosave, and came back only once a new stand-in's 3D and
// head were built. One that can stay now does: its record of changes is dropped, and until the save is written it
// carries the engine's temporary flag, with which the engine keeps no record of a form at all, so nothing the save does
// can give it one again. Pure bookkeeping, tested without the game (tests/ThroughSaveTests.cpp).
//
// The engine (Skyrim SE 1.7.104, read in its own code):
//  - TESForm::AddChange (vtable slot 0x0A, +1E5650 for every form) calls BGSSaveLoadGame's AddChange (+616CE0, id 35576),
//    which returns at once, adding nothing, for a form whose formFlags has bit 14 (0x4000) or whose id is 0. The removal
//    of change flags (slot 0x0B, +1E56B0 -> +616E80) skips such a form the same way.
//  - BGSSaveLoadGame::SaveGame (+618260, id 35599) writes the forms its change map lists (the map at +0x330), looked up by
//    id; it does not test the bit itself. So a form already listed must be taken out of the map first:
//    BGSSaveLoadGame::RemoveChanges(form id) (+617030, id 35584) drops its entry from both maps (+0x330 and +0x338,
//    through +613850).
//  - Only the bit is set, never TESForm::SetTemporary, which would also take the form out of the forms' map (no id or
//    handle would find it).
// SKSE's kSaveGame comes on the main thread in the save's own call, before the write; no game frame runs before the
// write is done. The bit comes off as the game's call that writes the world returns (RemotePlayers::AfterSave, SaveCall.h),
// when all it saves is in memory. Where that call could not be hooked it comes off at the next frame
// (RemotePlayers::TendGraveyard), before the next save's work and before a load (RemotePlayers::ForgetStandIns): never later
// than the next frame. A stand-in the engine deletes in that window (a cell unloaded in the same frame as the save, after its
// write) stays in the forms' map under its id, freed (see KeptOutWhileDetached): the Book finds a reference again only through its handle,
// never by that id.
namespace ThroughSave
{
	// TESForm::formFlags bit 14 (see above).
	inline constexpr std::uint32_t TEMPORARY = 0x4000;

	// At most this many forms are kept through one save; past it, a stand-in goes as before (a save never waits on it).
	inline constexpr std::size_t MAX_KEPT = 256;

	// A friend's stand-in as a save comes.
	struct StandIn
	{
		bool there = false;     // its reference resolves to the stand-in and is not deleted
		bool disabled = false;  // switched off (on its way out): it goes as before
		bool anchored = false;  // in a cell
		bool seated = false;    // in furniture: the furniture is the game's, saved, and may name who sits in it
		bool riding = false;    // on a mount, or getting on one: the mount may be the game's, and name its rider
	};

	// Whether it stays in the world through the save (true), or is taken out as before (false).
	[[nodiscard]] constexpr bool Stays(const StandIn& a_standIn)
	{
		return a_standIn.there && !a_standIn.disabled && a_standIn.anchored && !a_standIn.seated && !a_standIn.riding;
	}

	// A stand-in (current, or on its way out) in a cell that is not attached: our player left it, and the game may unload it
	// at any time. The unload (+2DC620) asks only whether a reference is persistent (formFlags bit 10, +2E4AC0), and ours
	// are placed non-persistent, so it frees the actor (+64DAB0), and a change record the actor has stays in the changes:
	// the cell's next load makes it again from that record, and a save made meanwhile writes it, on the run-time copy of
	// its preset no load has (the TLA+ spec SavePath, finding F2: the frame's BeforeSave can't reach an actor no longer in
	// the world). So each frame, while its cell is detached, its change record is dropped (RemoveChanges +617030): an
	// unload takes it with nothing left of it, unless the engine gave it a record again within the same frame (an
	// AddChange after the frame's look). The frame looks: a coc ran a frame with the cell it left detached before
	// unloading it (the rig crash Retire.h tells of); an unload with no frame after the detach would still keep it with
	// the cell, as before (rig-checked).
	//
	// It never gets the temporary bit for that (the first version of F2 did, and crashed). +64DAB0 takes a deleted
	// reference out of the forms' map with +1E5D60(ref, 0), which leaves a form with bit 14 in the map (to the engine a
	// temporary form is in no map: SetTemporary +1E6260 takes it out, then sets the bit); then it sets its id to 0 with
	// TESForm::SetFormID (vtable slot 0x38, +1E6BD0), which skips the map for a form with the bit as well. The destructor's
	// own removal (+1E7910 -> +1E5D60(form, 1)) looks the form up under id 0 then, so the entry under its old id is never
	// taken out: LookupByID(old id) gives the freed actor from then on. Reading its parent cell through that crashed
	// (TESObjectCELL::IsAttached, the rig run after the first F2 change). And nothing of ours that a cell's unload may
	// delete is reached through its id: a reference is reached through its handle, which +64DAB0 and +2DC620 free before
	// the actor's last reference goes, and a handle that resolves holds the actor (NiPointer) while it is read.
	struct InCell
	{
		bool there = false;     // its reference resolves to the actor, not deleted
		bool cell = false;      // it has a parent cell
		bool attached = false;  // and that cell is attached
	};

	[[nodiscard]] constexpr bool KeptOutWhileDetached(const InCell& a_actor)
	{
		return a_actor.there && a_actor.cell && !a_actor.attached;
	}

	// The flags without the temporary bit, as they go back after the save.
	[[nodiscard]] constexpr std::uint32_t Without(std::uint32_t a_flags)
	{
		return a_flags & ~TEMPORARY;
	}

	// The forms given the temporary bit for one save, to take it off again once it is written. A form is compared by its
	// address and its id, never read through. A reference is listed with its handle as well, and found again only through
	// it (a reference deleted while it has the bit stays in the forms' map under its id, freed: see KeptOutWhileDetached).
	class Book
	{
	public:
		struct Entry
		{
			std::uint32_t id = 0;
			const void*   form = nullptr;
			std::uint32_t handle = 0;  // a reference's handle (its native value); 0: not a reference, found by its id
		};

		// The flags to write for a form about to be kept through the save, or nothing when it is not to be touched: listed
		// already (Has), the bit set already (not ours to take off later), no id, or the book full. a_flags are its
		// formFlags now, a_handle its handle when it is a reference.
		[[nodiscard]] std::optional<std::uint32_t> Keep(std::uint32_t a_id, const void* a_form, std::uint32_t a_flags, std::uint32_t a_handle = 0)
		{
			if (a_id == 0 || !a_form || (a_flags & TEMPORARY) != 0 || Has(a_form) || entries.size() >= MAX_KEPT) {
				return std::nullopt;
			}
			entries.push_back({ a_id, a_form, a_handle });
			return a_flags | TEMPORARY;
		}

		[[nodiscard]] bool Has(const void* a_form) const
		{
			return a_form && std::ranges::any_of(entries, [&](const Entry& a_entry) { return a_entry.form == a_form; });
		}

		[[nodiscard]] bool        Empty() const { return entries.empty(); }
		[[nodiscard]] std::size_t Size() const { return entries.size(); }

		// After the save: every form listed, the book emptied. a_now(entry), or a_now(id), is the form the entry names now
		// (or null): the game finds a reference through its handle, any other form by its id. Only one still the same as
		// it was listed is given back, for its bit to come off; one gone, or another in its place, is not touched.
		template <class F>
		[[nodiscard]] std::vector<Entry> TakeBack(F&& a_now)
		{
			std::vector<Entry> out;
			for (const auto& entry : entries) {
				const void* now = nullptr;
				if constexpr (std::is_invocable_v<F&, const Entry&>) {
					now = a_now(entry);
				} else {
					now = a_now(entry.id);
				}
				if (now == entry.form) {
					out.push_back(entry);
				}
			}
			entries.clear();
			return out;
		}

	private:
		std::vector<Entry> entries;
	};

	// Our stand-ins seen in a detached cell (KeptOutWhileDetached), by id only: no pointer is kept, nothing is read through
	// one. Each frame the game gives the ids it found in a detached cell (their records just dropped) and the ids of all it
	// could still reach through their handles; the watch says which are new to a detached cell, how many are attached
	// again, and how many went (the unload took them, or our graveyard did): the counters and the log.
	class DetachedWatch
	{
	public:
		struct Frame
		{
			std::vector<std::uint32_t> fresh;     // in a detached cell now, not at the last look
			std::size_t                back = 0;  // in one at the last look, attached again now
			std::size_t                gone = 0;  // in one at the last look, no longer reached
		};

		[[nodiscard]] Frame Look(const std::vector<std::uint32_t>& a_detached, const std::vector<std::uint32_t>& a_there)
		{
			const auto in = [](const std::vector<std::uint32_t>& a_ids, std::uint32_t a_id) { return std::ranges::find(a_ids, a_id) != a_ids.end(); };
			Frame      out;
			for (const auto id : ids) {
				if (in(a_detached, id)) {
					continue;
				}
				if (in(a_there, id)) {
					++out.back;
				} else {
					++out.gone;
				}
			}
			std::vector<std::uint32_t> now;
			for (const auto id : a_detached) {
				if (id == 0 || in(now, id)) {
					continue;
				}
				now.push_back(id);
				if (!in(ids, id)) {
					out.fresh.push_back(id);
				}
			}
			ids = std::move(now);
			return out;
		}

		[[nodiscard]] bool        Has(std::uint32_t a_id) const { return std::ranges::find(ids, a_id) != ids.end(); }
		[[nodiscard]] bool        Empty() const { return ids.empty(); }
		[[nodiscard]] std::size_t Size() const { return ids.size(); }
		void                      Clear() { ids.clear(); }

	private:
		std::vector<std::uint32_t> ids;
	};
}
