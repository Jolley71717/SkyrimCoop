#pragma once

#include "Protocol.h"

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Two players' mods compared by plugin file name (protocol 49, kPlayerMods), for the menu's Compare mods page, a notice as
// somebody joins, and the log. Any load order is let in and form IDs are translated by plugin name (common/FormIds.h), so
// the order makes no difference; what comes from a plugin only one of the two has is left out in the other's game. After
// F4Multiplayer's src/net/ModDiff.h, which compares a joiner with the host alone. Free of the game: tests/ModDiffTests.cpp.
namespace ModDiff
{
	struct Difference
	{
		std::vector<std::string> yours;       // plugins of ours the other player lacks, in our order
		std::vector<std::string> theirs;      // plugins of theirs we lack, in their order
		std::size_t              ours = 0;    // plugins compared: ours
		std::size_t              others = 0;  // and theirs

		[[nodiscard]] std::size_t Count() const { return yours.size() + theirs.size(); }

		bool operator==(const Difference&) const = default;
	};

	// Both as hellos carry them (Protocol::ComparedLoadOrder; the light plugins' mark is no plugin). Names in any case; a
	// name twice counts once.
	[[nodiscard]] inline Difference Compare(const std::vector<std::string>& a_ours, const std::vector<std::string>& a_theirs)
	{
		using Names = std::unordered_set<std::string>;
		const auto lower = [](const std::vector<std::string>& a_order) {
			Names out;
			for (const auto& name : a_order) {
				if (!name.empty() && name != Protocol::LIGHT_PLUGINS) {
					out.insert(Protocol::LowerPluginName(name));
				}
			}
			return out;
		};
		const auto lacking = [](const std::vector<std::string>& a_order, const Names& a_have, const Names& a_lack) {
			std::vector<std::string> out;
			Names                    said;
			for (const auto& name : a_order) {
				auto key = Protocol::LowerPluginName(name);
				if (a_have.contains(key) && !a_lack.contains(key) && said.insert(std::move(key)).second) {
					out.push_back(name);
				}
			}
			return out;
		};
		const auto ours = lower(a_ours);
		const auto theirs = lower(a_theirs);
		return { .yours = lacking(a_ours, ours, theirs), .theirs = lacking(a_theirs, theirs, ours), .ours = ours.size(), .others = theirs.size() };
	}

	// What the log says of a comparison with a player: English, players by number, every plugin named (a_shown: a name as
	// the log may hold it).
	template <class Shown>
	[[nodiscard]] std::vector<std::string> LogLines(std::uint32_t a_player, const Difference& a_difference, Shown a_shown)
	{
		const auto join = [&](const std::vector<std::string>& a_names) {
			std::string out;
			for (const auto& name : a_names) {
				out += (out.empty() ? "" : ", ") + a_shown(name);
			}
			return out;
		};
		std::vector<std::string> lines{ std::format("player {} has {} plugins, we have {}: {}", a_player, a_difference.others, a_difference.ours,
			a_difference.Count() == 0 ? std::string{ "the same ones" } : std::format("{} differ", a_difference.Count())) };
		if (!a_difference.yours.empty()) {
			lines.push_back(std::format("plugins player {} lacks ({}): {}", a_player, a_difference.yours.size(), join(a_difference.yours)));
		}
		if (!a_difference.theirs.empty()) {
			lines.push_back(std::format("plugins of player {} we lack ({}): {}", a_player, a_difference.theirs.size(), join(a_difference.theirs)));
		}
		return lines;
	}
}
