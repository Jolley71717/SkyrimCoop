#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

// The server's book of items players gave each other by dropping them (Protocol::DroppedItem, docs/DESIGN.md "Dropped
// items"): what lies in the session for anyone to take, and what was taken by whom. The server is what decides who gets
// an item: a take is granted to the first player who asks while it lies there, and to nobody after, so two players
// pressing Take at once can't both have it. Each game takes an item only once its grant comes (src/game/DropSync).
//
// A new drop is an offer at first, to its dropper's game alone: it lies there for the others only once that game says it
// has taken the item it dropped out of its world (Confirm), so nobody can take an item that is still in its dropper's
// world. An offer is never taken or listed, and goes when its dropper picked the item up again (Keep) or leaves (Left).
//
// What a game's save holds is the other half: a save from before a player dropped something has it again, and a save
// from before they took something lacks it. Each game says what its world holds after its welcome and after every load
// (Protocol::DropRecord), and Reconcile makes the book agree with it: what that world holds (an item it took, or its own
// drop it never took out of its world) is that player's, lying nowhere; what the book had them hold but their world
// lacks lies there again. The one case left is an item two worlds hold, as when someone else took a drop and its owner
// loads a save from before dropping it: both have it then (counted, dupRisk).
//
// A take is its owner's too until a save of the taker's holds it (Saved; docs/DESIGN.md "Whole across saves"): their game keeps
// it meanwhile (Reconciled::lent) and takes it back as they leave. Handed back, by a drop of the taker's or round by
// others, it is with its owner, and lent no more (Back).
//
// A player who leaves takes their drops still lying with them (Left): each is withdrawn for everyone, and their game
// puts it back in its world as it leaves the session (the server has no file of its own to keep them in past the
// session; the host's game is the server, so they would be lost with it).
//
// Ported from the sister project's DropStore, without its session file and its characters' keys. Kept free of the
// server's loop so it can be tested.
class DropStore
{
public:
	struct Limits
	{
		std::size_t lying = 1024;                       // items lying in the session (and offered) at once
		std::size_t taken = Protocol::MAX_DROP_RECORD;  // takes remembered (for a taker's reload); the oldest go first
		std::size_t perOwner = 256;                     // items one player's game may have lying at once
	};

	enum class Outcome : std::uint8_t
	{
		kAdded,
		kRepeat,     // the same drop reported again (its nonce): the one kept is the answer
		kFull,       // the session has Limits::lying
		kOwnerFull,  // this player has Limits::perOwner lying
		kInvalid,    // no nonce, no base, nowhere
	};

	struct Added
	{
		Outcome                              outcome = Outcome::kInvalid;
		std::optional<Protocol::DroppedItem> drop;  // as kept: kAdded, and kRepeat of one offered or lying
		bool                                 lying = false;  // kRepeat: it lies there already (not an offer)
	};

	// What a game's record changed (Reconcile).
	struct Reconciled
	{
		std::vector<Protocol::DropGone>    withdrawn;  // lying no more: in this player's world (takerId 0: their own, back with them)
		std::vector<Protocol::DroppedItem> returned;   // not with their taker: lying there again
		std::vector<Protocol::DroppedItem> confirmed;  // their offers their world took out after all: lying there now
		std::vector<Protocol::DropGone>    unoffered;  // their offers their world still has: gone (for them alone to hear)
		std::vector<Protocol::DroppedItem> yours;      // not in their world, which had it last, and its owner is gone: theirs, to be put there
		std::vector<Protocol::DroppedItem> lent;       // their own, with others, whose saves don't hold them yet: every one, for their game to keep
		std::size_t                        dupRisk = 0;  // their world holds one someone else holds too
	};

	DropStore() = default;
	explicit DropStore(const Limits& a_limits) :
		limits(a_limits)
	{}

	// A player's drop (a_item as their game reported it; its ids are set here): an offer to them until they Confirm it.
	Added Add(std::uint32_t a_owner, Protocol::DroppedItem a_item)
	{
		if (a_item.nonce == 0 || a_item.base == 0 || a_owner == 0 || (a_item.cell == 0 && a_item.worldspace == 0)) {
			return {};
		}
		for (const auto* book : { &offers, &lying }) {
			for (const auto& [id, drop] : *book) {
				if (drop.ownerId == a_owner && drop.nonce == a_item.nonce) {
					return { Outcome::kRepeat, drop, book == &lying };
				}
			}
		}
		for (const auto& [id, row] : taken) {
			if (row.drop.ownerId == a_owner && row.drop.nonce == a_item.nonce) {
				return { Outcome::kRepeat, std::nullopt, false };  // taken already: nothing to answer
			}
		}
		if (lying.size() + offers.size() >= limits.lying) {
			return { Outcome::kFull, std::nullopt, false };
		}
		if (LyingOf(a_owner) >= limits.perOwner) {
			return { Outcome::kOwnerFull, std::nullopt, false };
		}
		a_item.dropId = nextId++;
		a_item.ownerId = a_owner;
		a_item.takerId = 0;
		offers.emplace(a_item.dropId, a_item);
		return { Outcome::kAdded, a_item, false };
	}

	// a_owner's game took the item it dropped out of its world: the offer lies there for anyone now (to be told to all).
	std::optional<Protocol::DroppedItem> Confirm(std::uint32_t a_owner, std::uint32_t a_dropId)
	{
		const auto it = offers.find(a_dropId);
		if (it == offers.end() || it->second.ownerId != a_owner) {
			return std::nullopt;
		}
		auto drop = std::move(it->second);
		offers.erase(it);
		lying[drop.dropId] = drop;
		return drop;
	}

	// a_owner's player picked the item up again before the offer came: it never lay there.
	bool Keep(std::uint32_t a_owner, std::uint32_t a_dropId)
	{
		const auto it = offers.find(a_dropId);
		if (it == offers.end() || it->second.ownerId != a_owner) {
			return false;
		}
		offers.erase(it);
		return true;
	}

	// a_player's game asks to take the item: granted while it lies there, to whoever asks first (never an offer).
	std::optional<Protocol::DropGone> Take(std::uint32_t a_player, std::uint32_t a_dropId)
	{
		const auto it = lying.find(a_dropId);
		if (it == lying.end() || a_player == 0) {
			return std::nullopt;
		}
		auto drop = std::move(it->second);
		lying.erase(it);
		drop.takerId = a_player;
		Back(drop);
		Remember(std::move(drop));
		return Protocol::DropGone{ a_dropId, a_player };
	}

	// a_player's game could not finish a take granted to it: what lies there again by it. None: it is with its owner, who left.
	// Loans of a_player's that the take ended stand again either way (LentBy): an owner whose game fell over unsaved has nothing
	// of it, and one who left properly has it too, a double that is the lesser evil.
	std::vector<Protocol::DroppedItem> GiveBack(std::uint32_t a_player, std::uint32_t a_dropId)
	{
		const auto it = taken.find(a_dropId);
		if (it == taken.end() || it->second.drop.takerId != a_player) {
			return {};
		}
		if (!Undo(it->second)) {
			// Their own drop that this one was, theirs again by it alone (the friend loaded a save from before they took it): with
			// this take back undone no world has it, so it lies there again. Not in NotBack: as Lay calls it, this one lies.
			std::vector<std::uint32_t> theirs;
			for (const auto& [id, row] : taken) {
				if (row.backBy == a_dropId && row.drop.ownerId == a_player && row.drop.takerId == a_player) {
					theirs.push_back(id);
				}
			}
			NotBack(a_dropId, a_player);
			std::vector<Protocol::DroppedItem> laid;
			for (const auto id : theirs) {
				if (const auto own = taken.find(id); own != taken.end()) {
					laid.push_back(*Lay(own));
				}
			}
			return laid;
		}
		return { *Lay(it) };
	}

	// a_owner left the session: their offers go (their game gives those items back to its world as it leaves), and so do
	// their drops still lying (an offer's confirm may have been on its way as the connection went), each remembered as theirs (their game puts it back in its world as it leaves; a record of a
	// world that lacks it after all, a game that crashed first, lays it down again). The drops withdrawn, for everyone.
	std::vector<Protocol::DropGone> Left(std::uint32_t a_owner)
	{
		for (auto it = offers.begin(); it != offers.end();) {
			if (it->second.ownerId != a_owner) {
				++it;
				continue;
			}
			auto drop = std::move(it->second);
			it = offers.erase(it);
			drop.takerId = a_owner;
			Remember(std::move(drop));  // it lay nowhere: nobody is told
		}
		std::vector<Protocol::DropGone> out;
		for (auto it = lying.begin(); it != lying.end();) {
			if (it->second.ownerId != a_owner) {
				++it;
				continue;
			}
			auto drop = std::move(it->second);
			it = lying.erase(it);
			drop.takerId = a_owner;
			out.push_back({ drop.dropId, 0 });
			Remember(std::move(drop));
		}
		// Theirs that others took: what no save of the taker's held, their game kept and takes back with it. One of whom we
		// heard no record since they were gone before is as it was then.
		for (auto& [id, row] : taken) {
			if (row.drop.ownerId == a_owner && row.drop.takerId != a_owner && !row.ownerGone) {
				row.ownerGone = true;
				row.ownerHas = row.ownerHas || !row.saved;
			}
		}
		return out;
	}

	// What a_player's world holds (their game's DropRecord) against the book, in session a_session (see the class).
	Reconciled Reconcile(std::uint32_t a_player, const Protocol::DropRecord& a_record, std::uint64_t a_session)
	{
		Reconciled out;
		// A record of another session (or none) is of a save from before this one: it holds none of its transfers.
		const bool                              ours = a_record.sessionId == a_session && a_session != 0;
		const std::unordered_set<std::uint64_t> made = ours ? std::unordered_set<std::uint64_t>(a_record.made.begin(), a_record.made.end()) :
		                                                      std::unordered_set<std::uint64_t>{};
		const std::unordered_set<std::uint32_t> took = ours ? std::unordered_set<std::uint32_t>(a_record.taken.begin(), a_record.taken.end()) :
		                                                      std::unordered_set<std::uint32_t>{};
		// Whether the player's world holds the item: one they took, or their own that never left it.
		const auto holds = [&](const Protocol::DroppedItem& a_drop) {
			return took.contains(a_drop.dropId) || (a_drop.ownerId == a_player && !made.contains(a_drop.nonce));
		};
		// Their offers: one their world took out (a confirm lost with a load) lies there now; one it still has goes.
		for (auto it = offers.begin(); it != offers.end();) {
			if (it->second.ownerId != a_player) {
				++it;
				continue;
			}
			auto drop = std::move(it->second);
			it = offers.erase(it);
			if (made.contains(drop.nonce)) {
				lying[drop.dropId] = drop;
				out.confirmed.push_back(std::move(drop));
			} else {
				out.unoffered.push_back({ drop.dropId, 0 });
			}
		}
		for (auto it = lying.begin(); it != lying.end();) {
			if (!holds(it->second)) {
				++it;
				continue;
			}
			// In their world, so it lies nowhere: their own is back with them (gone for everyone, no taker), and one they
			// took is theirs (as everyone heard when they took it).
			auto       drop = std::move(it->second);
			const bool own = !took.contains(drop.dropId);
			it = lying.erase(it);
			drop.takerId = a_player;
			out.withdrawn.push_back({ drop.dropId, own ? 0 : a_player });
			Remember(std::move(drop));
		}
		for (auto it = taken.begin(); it != taken.end();) {
			auto&      row = it->second;
			// ... by the drop it came back to them with, too: then its first taker's world is not asked (Back).
			const bool back = row.drop.ownerId == a_player && row.backBy != 0 && took.contains(row.backBy);
			const bool here = holds(row.drop) || (back && row.drop.takerId == a_player);
			// Not in the world of the player the book says has it: it lies there again for anyone, or see Undo.
			if (row.drop.takerId == a_player && !here) {
				if (Undo(row)) {
					out.returned.push_back(*Lay(it++));
					continue;
				}
				if (row.drop.takerId == a_player) {
					out.yours.push_back(row.drop);
				}
			} else if (row.drop.takerId != a_player) {
				if (here) {
					++out.dupRisk;  // in their world and in the holder's too
				}
				if (row.drop.ownerId == a_player) {
					row.ownerGone = false;
					row.ownerHas = here || back;
					if (!row.ownerHas && !row.saved) {
						out.lent.push_back(row.drop);
					}
				}
			}
			++it;
		}
		// One that had come back to them, and is put into their world again, is lent no more either.
		for (const auto& drop : out.yours) {
			for (auto& [id, row] : taken) {
				if (row.backBy == drop.dropId && row.drop.ownerId == a_player) {
					row.ownerHas = true;
					std::erase_if(out.lent, [&](const auto& a_lent) { return a_lent.dropId == row.drop.dropId; });
				}
			}
		}
		return out;
	}

	// a_owner's items that others have and no save of theirs holds: every one, for their game to keep (Reconciled::lent).
	[[nodiscard]] std::vector<Protocol::DroppedItem> LentBy(std::uint32_t a_owner) const
	{
		std::vector<Protocol::DroppedItem> out;
		for (const auto& [id, row] : taken) {
			if (row.drop.ownerId == a_owner && row.drop.takerId != a_owner && !row.ownerHas && !row.saved) {
				out.push_back(row.drop);
			}
		}
		return out;
	}

	// What Saved would say, with nothing written down yet.
	[[nodiscard]] std::map<std::uint32_t, std::vector<std::uint32_t>> NewlySaved(std::uint32_t a_player, const std::vector<std::uint32_t>& a_ids) const
	{
		std::map<std::uint32_t, std::vector<std::uint32_t>> news;
		for (const auto id : a_ids) {
			if (const auto it = taken.find(id); it != taken.end() && it->second.drop.takerId == a_player && it->second.drop.ownerId != a_player && !it->second.saved) {
				news[it->second.drop.ownerId].push_back(id);
			}
		}
		return news;
	}

	// A save of a_player's holds these drops they took: each one's owner need not keep it any longer (by owner, those news to us).
	std::map<std::uint32_t, std::vector<std::uint32_t>> Saved(std::uint32_t a_player, const std::vector<std::uint32_t>& a_ids)
	{
		std::map<std::uint32_t, std::vector<std::uint32_t>> news;
		for (const auto id : a_ids) {
			const auto it = taken.find(id);
			if (it != taken.end() && it->second.drop.takerId == a_player && it->second.drop.ownerId != a_player && !std::exchange(it->second.saved, true)) {
				news[it->second.drop.ownerId].push_back(id);
			}
		}
		return news;
	}

	// The drops of its taker's own that came back to them with a_dropId, which they just took: lent no more (Back).
	[[nodiscard]] std::vector<std::uint32_t> TakenBack(std::uint32_t a_dropId) const
	{
		std::vector<std::uint32_t> ids;
		const auto                 taker = TakerOf(a_dropId);
		for (const auto& [id, row] : taken) {
			if (taker != 0 && row.backBy == a_dropId && row.drop.ownerId == taker) {
				ids.push_back(id);
			}
		}
		return ids;
	}

	// What lies in the session now, in the order it was dropped.
	[[nodiscard]] std::vector<Protocol::DroppedItem> Lying() const
	{
		std::vector<Protocol::DroppedItem> out;
		out.reserve(lying.size());
		for (const auto& [id, drop] : lying) {
			out.push_back(drop);
		}
		return out;
	}

	[[nodiscard]] const Protocol::DroppedItem* Find(std::uint32_t a_dropId) const
	{
		const auto it = lying.find(a_dropId);
		return it != lying.end() ? &it->second : nullptr;
	}

	// Who has it (0: nobody remembered as having it).
	[[nodiscard]] std::uint32_t TakerOf(std::uint32_t a_dropId) const
	{
		const auto it = taken.find(a_dropId);
		return it == taken.end() ? 0 : it->second.drop.takerId;
	}

	[[nodiscard]] std::size_t LyingCount() const { return lying.size(); }
	[[nodiscard]] std::size_t TakenCount() const { return taken.size(); }
	[[nodiscard]] std::size_t OfferCount() const { return offers.size(); }

	// What a_owner has lying there or offered.
	[[nodiscard]] std::size_t LyingOf(std::uint32_t a_owner) const
	{
		const auto of = [&](const auto& a_entry) { return a_entry.second.ownerId == a_owner; };
		return static_cast<std::size_t>(std::ranges::count_if(lying, of) + std::ranges::count_if(offers, of));
	}

	// A new session (nobody was in): everything goes. The numbers go on from where they were, so a record of the session
	// before names no drop of this one; the server gives the book a new id too (kDropBook).
	void Clear()
	{
		offers.clear();
		lying.clear();
		taken.clear();
	}

private:
	using Book = std::map<std::uint32_t, Protocol::DroppedItem>;

	// An item taken, as the book knows of the three worlds it may be in.
	struct Row
	{
		Protocol::DroppedItem drop;
		bool                  saved = false;      // a save of the taker's holds it
		bool                  ownerGone = false;  // its owner left since (or is in again and has not said what their world holds)
		bool                  ownerHas = false;   // its owner's world has it: they took it back as they left, or loaded an older save
		std::uint32_t         backBy = 0;         // the drop it came back to its owner with, or was handed on with on that way
	};

	// The taker's world lacks it after all. True: it is to lie there again. False: its owner has it (the row is theirs now), or
	// they left without it, and it stays the taker's: lying there, it would be in no world once the session is over.
	static bool Undo(Row& a_row)
	{
		a_row.saved = false;
		if (a_row.drop.ownerId == a_row.drop.takerId) {
			return true;
		}
		if (a_row.ownerHas) {
			a_row.drop.takerId = a_row.drop.ownerId;
			return false;
		}
		return !a_row.ownerGone;
	}

	// A taken item lies there again (under its own id: every game's record names it so).
	std::optional<Protocol::DroppedItem> Lay(std::map<std::uint32_t, Row>::iterator a_taken)
	{
		auto drop = std::move(a_taken->second.drop);
		taken.erase(a_taken);
		const auto taker = std::exchange(drop.takerId, 0);
		NotBack(drop.dropId, taker);
		lying[drop.dropId] = drop;
		return drop;
	}

	// What a_dropId had brought back to a_taker is not back after all.
	void NotBack(std::uint32_t a_dropId, std::uint32_t a_taker)
	{
		for (auto& [id, row] : taken) {
			if (row.backBy == a_dropId) {
				row.backBy = 0;
				row.ownerHas = row.ownerHas && row.drop.ownerId != a_taker;
			}
		}
	}

	// a_new is a_old again, all of it, as far as a drop can tell: a stack may have grown, and what use changes (a charge, a
	// poison) may differ. Two alike can't be told apart, and need not be.
	static bool Same(const Protocol::DroppedItem& a_old, const Protocol::DroppedItem& a_new)
	{
		return a_old.base == a_new.base && a_old.count <= a_new.count && std::abs(a_old.health - a_new.health) < 0.005f && a_old.enchantment == a_new.enchantment &&
		       a_old.enchantmentMax == a_new.enchantmentMax && a_old.soul == a_new.soul && a_old.name == a_new.name &&
		       a_old.made == a_new.made;
	}

	// a_drop goes to its taker. Where its dropper had it from that same player, straight or by others in between, the item is
	// back with its owner: what they lent of it, as much as came back, the newest first, is lent no more.
	void Back(const Protocol::DroppedItem& a_drop)
	{
		if (a_drop.takerId == a_drop.ownerId) {
			return;
		}
		std::unordered_set<std::uint32_t> seen;
		// How a_who came by the item before a_before: the newest way that leads to the taker, marked; what it was of theirs.
		const auto trace = [&](const auto& a_self, std::uint32_t a_who, std::uint32_t a_before, std::uint32_t a_left) -> std::uint32_t {
			for (auto it = std::make_reverse_iterator(taken.lower_bound(a_before)); it != taken.rend(); ++it) {
				auto& [id, row] = *it;
				if (row.drop.takerId != a_who || row.drop.ownerId == a_who || row.backBy != 0 || !Same(row.drop, a_drop) || row.drop.count > a_left ||
					!seen.insert(id).second) {
					continue;
				}
				if (row.drop.ownerId != a_drop.takerId) {
					if (const auto count = a_self(a_self, row.drop.ownerId, id, a_left)) {
						row.backBy = a_drop.dropId;
						return count;
					}
				} else if (!row.saved && !row.ownerHas) {
					row.backBy = a_drop.dropId;
					row.ownerHas = true;
					return row.drop.count;
				}
			}
			return 0;
		};
		for (auto left = a_drop.count; left != 0;) {
			seen.clear();
			const auto count = trace(trace, a_drop.ownerId, a_drop.dropId, left);
			if (count == 0) {
				break;
			}
			left -= count;
		}
	}

	void Remember(Protocol::DroppedItem a_drop)
	{
		while (!taken.empty() && taken.size() >= limits.taken) {
			// The oldest its owner need not keep: its taker's reload no longer brings it back. Then the oldest.
			const auto done = std::ranges::find_if(taken, [](const auto& a_entry) {
				const auto& row = a_entry.second;
				return row.saved || row.ownerHas || row.drop.ownerId == row.drop.takerId;
			});
			taken.erase(done != taken.end() ? done : taken.begin());
		}
		const auto id = a_drop.dropId;
		taken[id] = Row{ .drop = std::move(a_drop) };
	}

	Limits        limits;
	Book          offers;  // not confirmed by their dropper yet: lying nowhere
	Book          lying;
	std::map<std::uint32_t, Row> taken;
	std::uint32_t nextId = 1;
};
