#pragma once

#include "Protocol.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Which references a plugin file has, by its record headers alone. For FarHolders: whether one that is not in memory is in
// the load order's files at all. Pure: the bytes come through Read, so this is unit-tested without a game.
namespace PluginRecords
{
	// a_count bytes at a_at into a_to; false past the end or when they can't be read.
	using Read = std::function<bool(std::uint64_t a_at, void* a_to, std::size_t a_count)>;

	// A reference by the plugin it is from and the number that plugin gave it.
	struct Name
	{
		std::string   plugin;  // Protocol::LowerPluginName
		std::uint32_t local = 0;

		auto operator<=>(const Name&) const = default;
	};

	// What the files say of a reference: the last file that has it has the say.
	enum class Said : std::uint8_t
	{
		kNothing,  // no file has it
		kThere,
		kDeleted,
	};
	using Wanted = std::map<Name, Said>;

	namespace Detail
	{
		constexpr std::size_t   HEADER = 24;  // a record's: type, size, flags, id, 8 more; a group's: GRUP, size with this, label, kind, 8 more
		constexpr std::uint32_t DELETED = 0x20;
		constexpr std::uint32_t MAX_FIELDS = 1u << 20;  // a file header's fields are at most this long: its masters' names

		struct Header
		{
			char          type[4]{};
			std::uint32_t size = 0;
			std::uint32_t flags = 0;  // a group's label
			std::uint32_t id = 0;     // a group's kind
			std::uint32_t rest[2]{};

			[[nodiscard]] bool Is(std::string_view a_type) const { return std::string_view{ type, 4 } == a_type; }
		};
		static_assert(sizeof(Header) == HEADER);

		// The masters a file header's fields name, in order; none when they don't add up.
		[[nodiscard]] inline std::optional<std::vector<std::string>> Masters(const std::vector<char>& a_fields)
		{
			std::vector<std::string> out;
			std::size_t              at = 0;
			std::uint32_t            longer = 0;  // the next field's size, when it is too long for its own (XXXX)
			while (at != a_fields.size()) {
				if (a_fields.size() - at < 6) {
					return std::nullopt;
				}
				std::uint16_t own = 0;
				std::memcpy(&own, a_fields.data() + at + 4, sizeof(own));
				const std::size_t      size = longer != 0 ? std::exchange(longer, 0) : own;
				const std::string_view type{ a_fields.data() + at, 4 };
				at += 6;
				if (a_fields.size() - at < size) {
					return std::nullopt;
				}
				if (type == "MAST") {
					const std::string_view name{ a_fields.data() + at, size };
					out.push_back(Protocol::LowerPluginName(name.substr(0, name.find('\0'))));
				}
				if (type == "XXXX") {
					if (size != sizeof(longer)) {
						return std::nullopt;
					}
					std::memcpy(&longer, a_fields.data() + at, sizeof(longer));
				}
				at += size;
			}
			return longer == 0 ? std::optional{ std::move(out) } : std::nullopt;
		}
	}

	// Looks through one file, a_plugin of a_length bytes, for the wanted ones: called for each file in load order. False when
	// it can't be read to its end as a plugin: nothing may be concluded then.
	[[nodiscard]] inline bool Look(std::string_view a_plugin, std::uint64_t a_length, const Read& a_read, Wanted& a_wanted)
	{
		using namespace Detail;
		Header file;
		if (a_length < HEADER || !a_read(0, &file, HEADER) || !file.Is("TES4") || file.size > MAX_FIELDS || file.size > a_length - HEADER) {
			return false;
		}
		std::vector<char> fields(file.size);
		if (file.size != 0 && !a_read(HEADER, fields.data(), fields.size())) {
			return false;
		}
		auto names = Masters(fields);
		if (!names) {
			return false;
		}
		names->push_back(Protocol::LowerPluginName(a_plugin));  // an id past the masters is the file's own

		// By the number each has in this file; a file that knows none of their plugins has none of them.
		std::map<std::uint32_t, Said*> here;
		for (auto& [name, said] : a_wanted) {
			for (std::size_t i = 0; i < names->size(); ++i) {
				if ((*names)[i] == name.plugin) {
					here.emplace(static_cast<std::uint32_t>(i) << 24 | (name.local & 0xFFFFFF), &said);
				}
			}
		}
		if (here.empty()) {
			return true;
		}
		const auto own = static_cast<std::uint32_t>(names->size() - 1);
		for (std::uint64_t at = HEADER + file.size; at != a_length;) {
			Header one;
			if (a_length - at < HEADER || !a_read(at, &one, HEADER)) {
				return false;
			}
			if (one.Is("GRUP")) {
				if (one.size < HEADER || one.size > a_length - at) {
					return false;
				}
				// References are in the cells' and the worlds' groups alone; those are walked into, down to the last.
				const std::string_view label{ reinterpret_cast<const char*>(&one.flags), 4 };
				at += one.id == 0 && label != "CELL" && label != "WRLD" ? one.size : HEADER;
				continue;
			}
			if (one.size > a_length - at - HEADER) {
				return false;
			}
			const auto top = (one.id >> 24) < own ? one.id >> 24 : own;  // the game takes any higher one for the file's own
			if (const auto it = here.find(top << 24 | (one.id & 0xFFFFFF)); it != here.end()) {
				*it->second = (one.flags & DELETED) != 0 ? Said::kDeleted : Said::kThere;
			}
			at += HEADER + one.size;
		}
		return true;
	}
}
