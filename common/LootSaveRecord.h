#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Our player's moves of loot that were still on their way as a save was made (docs/DESIGN.md, "The ledger"), as the co-save
// keeps them ("SKLO", src/game/LootSync.cpp): the save's world holds them, and the ledger's number does not say so. A record of
// its own beside the ledger's: a build before it leaves it out and reads the ledger as it always did.
// Kept free of the game so it can be tested (tests/LootTests.cpp).
namespace LootSaveRecord
{
	using Protocol::LootEntry;

	inline constexpr std::uint32_t VERSION = 2;  // 2: the house a move's chest is in, and whether it undoes one of before a load
	inline constexpr std::size_t   MAX_MOVES = 4096;  // LootRules::Ledger::MAX_OUT
	inline constexpr std::size_t   HEAD_BYTES = sizeof(std::uint64_t) + 3 * sizeof(std::uint32_t);
	inline constexpr std::size_t   MOVE_BYTES_1 = 6 * sizeof(std::uint32_t) + 1;
	inline constexpr std::size_t   MOVE_BYTES = MOVE_BYTES_1 + sizeof(std::uint32_t) + 1;
	inline constexpr std::size_t   MAX_BYTES = HEAD_BYTES + MAX_MOVES * MOVE_BYTES;

	struct Record
	{
		// The ledger it was written beside: with any other it says nothing.
		std::uint64_t logId = 0;
		std::uint32_t next = 1;
		// Whose moves they are (Owner): a friend who loads a copy of the save does not send them as their own.
		std::uint32_t owner = 0;
		// In the order made. Forms as the game that saved numbers them; at a spawn, the holder is its spawner's own number.
		std::vector<LootEntry> moves;

		bool operator==(const Record&) const = default;
	};

	// A player as the record names them: a short hash of the number their game says hello with (Protocol::Hello::identity, random,
	// no name, account or address), mixed with the log's id, so it is another in each session's saves. 0: they have none.
	[[nodiscard]] constexpr std::uint32_t Owner(std::uint64_t a_identity, std::uint64_t a_logId)
	{
		if (a_identity == 0) {
			return 0;
		}
		const auto mix = [](std::uint64_t a_n) {
			a_n = (a_n ^ (a_n >> 30)) * 0xBF58476D1CE4E5B9ull;
			a_n = (a_n ^ (a_n >> 27)) * 0x94D049BB133111EBull;
			return a_n ^ (a_n >> 31);
		};
		const auto hash = static_cast<std::uint32_t>(mix(mix(a_identity) ^ a_logId) >> 32);
		return hash != 0 ? hash : 1;
	}

	[[nodiscard]] inline std::vector<std::uint8_t> Write(const Record& a_record)
	{
		Protocol::Writer w;
		const auto       count = (std::min)(a_record.moves.size(), MAX_MOVES);
		w.U64(a_record.logId);
		w.U32(a_record.next);
		w.U32(a_record.owner);
		w.U32(static_cast<std::uint32_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& move = a_record.moves[i];
			w.U32(move.tag);
			w.U32(move.spawner);
			w.U32(move.holderId);
			w.U32(move.itemId);
			w.U32(move.count);
			w.U32(move.stolenFrom);
			w.U8(move.kind);
			w.U32(move.house);
			w.U8(move.undo ? 1 : 0);
		}
		return w.Data();
	}

	// What a record says, or nothing: all of it is right, or none of it is taken.
	[[nodiscard]] inline std::optional<Record> Read(std::uint32_t a_version, std::span<const std::uint8_t> a_bytes)
	{
		if (a_version == 0 || a_version > VERSION || a_bytes.size() < HEAD_BYTES || a_bytes.size() > MAX_BYTES) {
			return std::nullopt;
		}
		Protocol::Reader r{ a_bytes };
		Record           record;
		record.logId = r.U64();
		record.next = r.U32();
		record.owner = r.U32();
		const std::size_t count = r.U32();
		const std::size_t each = a_version == 1 ? MOVE_BYTES_1 : MOVE_BYTES;
		if (count > MAX_MOVES || a_bytes.size() != HEAD_BYTES + count * each) {
			return std::nullopt;
		}
		record.moves.reserve(count);
		for (std::size_t i = 0; i < count; ++i) {
			LootEntry move;
			move.tag = r.U32();
			move.spawner = r.U32();
			move.holderId = r.U32();
			move.itemId = r.U32();
			move.count = r.U32();
			move.stolenFrom = r.U32();
			move.kind = r.U8();
			if (a_version >= 2) {
				move.house = r.U32();
				const auto undo = r.U8();
				if (undo > 1) {
					return std::nullopt;
				}
				move.undo = undo == 1;
			}
			const bool counts = move.kind == LootEntry::kEmptied || (move.count != 0 && move.count <= Protocol::MAX_LOOT_COUNT);
			if (move.tag == 0 || move.kind > LootEntry::KIND_MAX || !counts) {
				return std::nullopt;
			}
			record.moves.push_back(move);
		}
		return record;
	}
}
