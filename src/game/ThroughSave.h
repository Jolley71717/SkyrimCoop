#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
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
// write is done. The bit comes off at the next frame (RemotePlayers::TendGraveyard), before the next save's work and
// before a load (RemotePlayers::ForgetStandIns): never later than the next frame.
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
	// are placed non-persistent, so it frees the actor (+64DAB0), and the actor's change record stays in the changes: the
	// cell's next load makes it again from that record, and a save made meanwhile writes it, on the run-time copy of its
	// preset no load has (the TLA+ spec SavePath, finding F2: the frame's BeforeSave can't flag an actor no longer in the
	// world). So while its cell is detached it carries the temporary bit and has no record (the engine's AddChange +616CE0
	// adds none for a form with the bit, RemoveChanges +617030 drops the one it has): an unload takes it with nothing left
	// of it, and the bit comes off once its cell is attached again. The frame looks: a coc ran a frame with the cell it
	// left detached before unloading it (the rig crash Retire.h tells of); an unload with no frame after the detach would
	// still keep it with the cell, as before (rig-checked next round).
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
	// address and its id, never read through.
	class Book
	{
	public:
		struct Entry
		{
			std::uint32_t id = 0;
			const void*   form = nullptr;
		};

		// The flags to write for a form about to be kept through the save, or nothing when it is not to be touched: listed
		// already (Has), the bit set already (not ours to take off later), no id, or the book full. a_flags are its
		// formFlags now.
		[[nodiscard]] std::optional<std::uint32_t> Keep(std::uint32_t a_id, const void* a_form, std::uint32_t a_flags)
		{
			if (a_id == 0 || !a_form || (a_flags & TEMPORARY) != 0 || Has(a_form) || entries.size() >= MAX_KEPT) {
				return std::nullopt;
			}
			entries.push_back({ a_id, a_form });
			return a_flags | TEMPORARY;
		}

		[[nodiscard]] bool Has(const void* a_form) const
		{
			return a_form && std::ranges::any_of(entries, [&](const Entry& a_entry) { return a_entry.form == a_form; });
		}

		[[nodiscard]] bool        Empty() const { return entries.empty(); }
		[[nodiscard]] std::size_t Size() const { return entries.size(); }

		// Some of the forms listed, the rest kept: each one a_let(form) says goes is given back (for its bit to come off),
		// each one no longer the same form under its id is dropped (gone: the engine freed it), and both leave the book.
		// a_now(id) is the form under the id now (or null).
		struct Released
		{
			std::vector<Entry> back;
			std::vector<Entry> gone;
		};
		template <class F, class L>
		[[nodiscard]] Released TakeBackIf(F&& a_now, L&& a_let)
		{
			Released out;
			std::erase_if(entries, [&](const Entry& a_entry) {
				if (a_now(a_entry.id) != a_entry.form) {
					out.gone.push_back(a_entry);
					return true;
				}
				if (a_let(a_entry.form)) {
					out.back.push_back(a_entry);
					return true;
				}
				return false;
			});
			return out;
		}

		// After the save: every form listed, the book emptied. a_now(id) is the form under the id now (or null): only one
		// still the same as it was listed is given back, for its bit to come off; one gone, or another under its id, is
		// not touched.
		template <class F>
		[[nodiscard]] std::vector<Entry> TakeBack(F&& a_now)
		{
			std::vector<Entry> out;
			for (const auto& entry : entries) {
				if (a_now(entry.id) == entry.form) {
					out.push_back(entry);
				}
			}
			entries.clear();
			return out;
		}

	private:
		std::vector<Entry> entries;
	};
}
