#pragma once

#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// The ledger of loot and the moves that wait for their holder, as the co-save keeps them ("SKLT", src/game/LootSync.cpp), and
// beside it which life of its holder each is of ("SKLL"), in a record of its own: a build before it leaves that out, and reads the
// first as it always did. Kept free of the game so it can be tested (tests/LootTests.cpp).
namespace LootWaitRecord
{
	using Protocol::LootEntry;

	inline constexpr std::uint32_t VERSION = 2;  // 2: whom each move's item was stolen from
	inline constexpr std::size_t   MAX_MOVES = Protocol::MAX_LOOT_LOG;  // LootRules::Waiting::MAX_WAITING
	inline constexpr std::size_t   HEAD_BYTES = sizeof(std::uint64_t) + 2 * sizeof(std::uint32_t);
	inline constexpr std::size_t   MOVE_BYTES_1 = 5 * sizeof(std::uint32_t) + 1;
	inline constexpr std::size_t   MOVE_BYTES = MOVE_BYTES_1 + sizeof(std::uint32_t);
	inline constexpr std::size_t   MAX_BYTES = HEAD_BYTES + MAX_MOVES * MOVE_BYTES;

	struct Record
	{
		std::uint64_t          logId = 0;
		std::uint32_t          next = 1;
		std::vector<LootEntry> moves;  // forms as the game that saved numbers them; no life known (ANY_LIFE)

		bool operator==(const Record&) const = default;
	};

	[[nodiscard]] inline std::vector<std::uint8_t> Write(const Record& a_record)
	{
		Protocol::Writer w;
		w.U64(a_record.logId);
		w.U32(a_record.next);
		w.U32(static_cast<std::uint32_t>(a_record.moves.size()));
		for (const auto& move : a_record.moves) {
			w.U32(move.number);
			w.U32(move.playerId);
			w.U32(move.holderId);
			w.U32(move.itemId);
			w.U32(move.count);
			w.U8(move.kind);
			w.U32(move.stolenFrom);
		}
		return w.Data();
	}

	// What a record says, or nothing: its size is right for what it says it has, or none of it is taken.
	[[nodiscard]] inline std::optional<Record> Read(std::uint32_t a_version, std::span<const std::uint8_t> a_bytes)
	{
		if (a_version == 0 || a_version > VERSION || a_bytes.size() < HEAD_BYTES || a_bytes.size() > MAX_BYTES) {
			return std::nullopt;
		}
		Protocol::Reader r{ a_bytes };
		Record           record;
		record.logId = r.U64();
		record.next = r.U32();
		const std::size_t count = r.U32();
		if (count > MAX_MOVES || a_bytes.size() != HEAD_BYTES + count * (a_version == 1 ? MOVE_BYTES_1 : MOVE_BYTES)) {
			return std::nullopt;
		}
		record.moves.reserve(count);
		for (std::size_t i = 0; i < count; ++i) {
			LootEntry move;
			move.number = r.U32();
			move.playerId = r.U32();
			move.holderId = r.U32();
			move.itemId = r.U32();
			move.count = r.U32();
			move.kind = r.U8();
			move.stolenFrom = a_version >= 2 ? r.U32() : 0;
			move.life = LootEntry::ANY_LIFE;
			record.moves.push_back(move);
		}
		return record;
	}

	inline constexpr std::uint32_t LIVES_VERSION = 1;
	inline constexpr std::size_t   LIFE_BYTES = 2 * sizeof(std::uint32_t);

	// The lives of those moves: each one's place in that list, and its life (LootEntry::life). A move whose life is not known has none.
	// By the place and not the number: moves of two sessions' logs may wait side by side.
	[[nodiscard]] inline std::vector<std::uint8_t> WriteLives(const std::vector<LootEntry>& a_moves)
	{
		Protocol::Writer w;
		for (std::size_t i = 0; i < a_moves.size(); ++i) {
			if (a_moves[i].life != LootEntry::ANY_LIFE) {
				w.U32(static_cast<std::uint32_t>(i));
				w.U32(a_moves[i].life);
			}
		}
		return w.Data();
	}

	// Gives each of a_moves its life; a_places: where each was in the list saved (one of a plugin no longer loaded is out of it).
	// False: no such record, and nothing is changed.
	[[nodiscard]] inline bool NameLives(std::uint32_t a_version, std::span<const std::uint8_t> a_bytes, std::vector<LootEntry>& a_moves, const std::vector<std::uint32_t>& a_places)
	{
		if (a_version != LIVES_VERSION || a_bytes.size() % LIFE_BYTES != 0 || a_bytes.size() / LIFE_BYTES > MAX_MOVES || a_places.size() != a_moves.size()) {
			return false;
		}
		Protocol::Reader                                 r{ a_bytes };
		std::unordered_map<std::uint32_t, std::uint32_t> lives;
		for (std::size_t i = 0; i < a_bytes.size() / LIFE_BYTES; ++i) {
			const auto place = r.U32();
			lives[place] = r.U32();
		}
		for (std::size_t i = 0; i < a_moves.size(); ++i) {
			if (const auto it = lives.find(a_places[i]); it != lives.end()) {
				a_moves[i].life = it->second;
			}
		}
		return true;
	}
}
