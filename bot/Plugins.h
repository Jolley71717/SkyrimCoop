#pragma once

// SkyrimCoopBot's load order (--plugins): the files its fake game says it loads, so that a lane can play a friend who lacks a
// Creation our game has, or has one ours lacks. Without it the bot says no files, and only our own game's content hash.
// No game or network dependency: tests/BotTests.cpp.

#include "Protocol.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BotPlugins
{
	// "Skyrim.esm;Update.esm;ccBGSSSE019-StaffofSheogorath.esl": in load order, an .esl a light one. The list as a hello
	// carries it; none for a name that is no plugin's, one said twice, or no names.
	[[nodiscard]] inline std::optional<std::vector<std::string>> Parse(std::string_view a_text)
	{
		std::vector<std::string> full;
		std::vector<std::string> light;
		std::vector<std::string> seen;
		while (!a_text.empty()) {
			const auto end = a_text.find(';');
			const auto name = a_text.substr(0, end);
			a_text = end == std::string_view::npos ? std::string_view{} : a_text.substr(end + 1);
			std::string lowered{ name };
			std::ranges::transform(lowered, lowered.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
			const bool esl = lowered.ends_with(".esl");
			if (lowered.size() < 5 || !(esl || lowered.ends_with(".esm") || lowered.ends_with(".esp")) || std::ranges::contains(seen, lowered)) {
				return std::nullopt;
			}
			seen.push_back(std::move(lowered));
			(esl ? light : full).emplace_back(name);
		}
		if (seen.empty()) {
			return std::nullopt;
		}
		return Protocol::ComparedLoadOrder(std::move(full), light);
	}
}
