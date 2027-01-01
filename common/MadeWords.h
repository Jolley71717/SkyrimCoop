#pragma once

#include "Protocol.h"

#include <charconv>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// An enchantment a player made, as the developer channel, the bot's script and the logs write it:
// <effect hex>/<magnitude>/<area>/<duration>, and + before each further effect.
namespace MadeWords
{
	[[nodiscard]] inline std::string Text(const std::vector<Protocol::MadePart>& a_made)
	{
		std::string out;
		for (const auto& part : a_made) {
			out += std::format("{}{:08X}/{}/{}/{}", out.empty() ? "" : "+", part.effect, part.magnitude, part.area, part.duration);
		}
		return out.empty() ? "none" : out;
	}

	// What makes an item that one (Protocol::ItemMarks), for the logs and the bot.
	[[nodiscard]] inline std::string MarksText(const Protocol::ItemMarks& a_marks)
	{
		return std::format("health={:.2f} ench={:08X} max={} charge={} made={} poison={:08X} poisonMade={} hits={} soul={} name={}", a_marks.health, a_marks.enchantment, a_marks.enchantmentMax,
			a_marks.charge, Text(a_marks.made), a_marks.poison, Text(a_marks.poisonMade), a_marks.poisonCount, a_marks.soul, a_marks.name.empty() ? "-" : a_marks.name);
	}

	// None for anything else, or an effect of ID 0. The limits are not looked at here (Protocol::MadeHolds).
	[[nodiscard]] inline std::optional<std::vector<Protocol::MadePart>> Read(std::string_view a_text)
	{
		std::vector<Protocol::MadePart> out;
		const auto                      number = [&](auto& a_value, char a_after, auto... a_base) {
			const auto [end, bad] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), a_value, a_base...);
			if (bad != std::errc{} || (a_after != 0 && (end == a_text.data() + a_text.size() || *end != a_after))) {
				return false;
			}
			a_text.remove_prefix(static_cast<std::size_t>(end - a_text.data()) + (a_after != 0 ? 1 : 0));
			return true;
		};
		while (true) {
			Protocol::MadePart part;
			if (!number(part.effect, '/', 16) || !number(part.magnitude, '/') || !number(part.area, '/') || !number(part.duration, 0) || part.effect == 0) {
				return std::nullopt;
			}
			out.push_back(part);
			if (a_text.empty()) {
				return out;
			}
			if (a_text.front() != '+') {
				return std::nullopt;
			}
			a_text.remove_prefix(1);
		}
	}
}
