#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// The moves of smithed, enchanted, brewed and other marked things (LootEntry::marks) out of the two lists the co-save keeps beside
// the ledger: the ones that wait for their holder (LootWaitRecord.h) and our player's still on their way (LootSaveRecord.h). Each
// list has a record of this kind of its own, and leaves those moves out: a build before protocol 54 would read them as moves of
// plain things, and take or make plain ones. Kept free of the game so it can be tested (tests/LootTests.cpp).
namespace LootMarksRecord
{
	using Protocol::LootEntry;

	inline constexpr std::uint32_t VERSION = 1;
	inline constexpr std::size_t   MAX_MOVES = Protocol::MAX_LOOT_LOG;
	inline constexpr std::size_t   MAX_MOVE_BYTES = 1024;  // (a name and two lists of effects at their longest are about 500)
	inline constexpr std::size_t   MAX_BYTES = sizeof(std::uint32_t) + MAX_MOVES * MAX_MOVE_BYTES;

	struct Marked
	{
		std::uint32_t before = 0;  // how many plain moves of the list come before it
		LootEntry     move;

		bool operator==(const Marked&) const = default;
	};

	struct Lists
	{
		std::vector<LootEntry> plain;
		std::vector<Marked>    marked;

		bool operator==(const Lists&) const = default;
	};

	[[nodiscard]] inline Lists Split(std::span<const LootEntry> a_moves)
	{
		Lists lists;
		for (const auto& move : a_moves) {
			if (move.marks.Plain()) {
				lists.plain.push_back(move);
			} else {
				lists.marked.push_back({ static_cast<std::uint32_t>(lists.plain.size()), move });
			}
		}
		return lists;
	}

	// The whole list again, in its order. a_places: where each of a_plain was in the plain list saved (one of a plugin no longer
	// loaded is out of it).
	[[nodiscard]] inline std::vector<LootEntry> Join(const std::vector<LootEntry>& a_plain, const std::vector<std::uint32_t>& a_places, const std::vector<Marked>& a_marked)
	{
		std::vector<LootEntry> moves;
		moves.reserve(a_plain.size() + a_marked.size());
		std::size_t at = 0;
		for (const auto& one : a_marked) {
			for (; at < a_plain.size() && at < a_places.size() && a_places[at] < one.before; ++at) {
				moves.push_back(a_plain[at]);
			}
			moves.push_back(one.move);
		}
		moves.insert(moves.end(), a_plain.begin() + static_cast<std::ptrdiff_t>(at), a_plain.end());
		return moves;
	}

	[[nodiscard]] inline std::vector<std::uint8_t> Write(std::span<const Marked> a_marked)
	{
		Protocol::Writer w;
		const auto       count = (std::min)(a_marked.size(), MAX_MOVES);
		w.U32(static_cast<std::uint32_t>(count));
		for (const auto& [before, move] : a_marked.first(count)) {
			w.U32(before);
			w.U32(move.number);
			w.U32(move.playerId);
			w.U32(move.tag);
			w.U32(move.spawner);
			w.U32(move.holderId);
			w.U32(move.itemId);
			w.U32(move.count);
			w.U32(move.stolenFrom);
			w.U32(move.house);
			w.U32(move.life);
			w.U8(static_cast<std::uint8_t>((move.undo ? 1 : 0) | (move.back ? 2 : 0)));
			w.U8(move.kind);
			Protocol::WriteMarks(w, move.marks);
		}
		return w.Data();
	}

	// What a record says, or nothing: all of it is right, or none of it is taken.
	[[nodiscard]] inline std::optional<std::vector<Marked>> Read(std::uint32_t a_version, std::span<const std::uint8_t> a_bytes)
	{
		if (a_version != VERSION || a_bytes.size() > MAX_BYTES) {
			return std::nullopt;
		}
		Protocol::Reader    r{ a_bytes };
		const std::size_t   count = r.U32();
		std::vector<Marked> out;
		if (!r.Ok() || count > MAX_MOVES) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < count; ++i) {
			Marked one;
			auto&  move = one.move;
			one.before = r.U32();
			move.number = r.U32();
			move.playerId = r.U32();
			move.tag = r.U32();
			move.spawner = r.U32();
			move.holderId = r.U32();
			move.itemId = r.U32();
			move.count = r.U32();
			move.stolenFrom = r.U32();
			move.house = r.U32();
			move.life = r.U32();
			const auto how = r.U8();
			move.undo = (how & 1) != 0;
			move.back = (how & 2) != 0;
			move.kind = r.U8();
			if (!Protocol::ReadMarks(r, move.marks) || how > 3 || move.marks.Plain() || !Protocol::LootMoveReadable(move)) {
				return std::nullopt;
			}
			out.push_back(std::move(one));
		}
		return r.AtEnd() ? std::optional{ std::move(out) } : std::nullopt;
	}
}
