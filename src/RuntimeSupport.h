#pragma once

#include <cstdint>

// Which versions of the game the plugin runs in. No game code here, so the rule is unit-tested; main.cpp asks it
// with the version SKSE reports.
//
// One DLL for two lines of the game: the Anniversary Edition line (1.6.317 and later; 1.7.104 is the build the project
// is tested on, the one a fresh Steam install had on 2026-11-21) and the Special Edition's last build, 1.5.97, which many
// players keep for their mods. Every engine address the plugin uses names both (docs/DESIGN.md, "Both game lines"); a
// feature whose 1.5.97 code could not be matched is turned off on 1.5.97 alone (src/RuntimeFeatures.h). Older 1.5 builds
// and Skyrim VR (1.4.x) are refused with a clear line.
namespace RuntimeSupport
{
	enum class Verdict
	{
		kRefused,         // 1.5 builds before 1.5.97, 1.5.98 to 1.6.316, Skyrim VR (1.4.x), the 2011 game
		kSpecialEdition,  // 1.5.97: loads, on the Special Edition's own addresses, with a warning (experimental)
		kOlder,           // an older build of the Anniversary line: loads, with a warning in the log (experimental)
		kNewer,           // a build newer than the tested one: loads, with a warning (SKSE and the Address Library decide first)
		kSupported,       // the tested build
	};

	// 1.5.97: the last Special Edition build, the only one of its line the plugin loads in.
	inline constexpr std::uint16_t SPECIAL_EDITION[3] = { 1, 5, 97 };
	// 1.6.317: the first build of the Anniversary Edition line (the Address Library's "versionlib" files start there).
	inline constexpr std::uint16_t OLDEST[3] = { 1, 6, 317 };
	// 1.7.104: the build the project is tested on.
	inline constexpr std::uint16_t TESTED[3] = { 1, 7, 104 };

	namespace detail
	{
		constexpr int Compare(const std::uint16_t a_version[3], const std::uint16_t a_limit[3])
		{
			for (int i = 0; i < 3; ++i) {
				if (a_version[i] != a_limit[i]) {
					return a_version[i] < a_limit[i] ? -1 : 1;
				}
			}
			return 0;
		}
	}

	[[nodiscard]] constexpr Verdict Judge(std::uint16_t a_major, std::uint16_t a_minor, std::uint16_t a_patch)
	{
		const std::uint16_t version[3] = { a_major, a_minor, a_patch };
		if (detail::Compare(version, SPECIAL_EDITION) == 0) {
			return Verdict::kSpecialEdition;
		}
		if (detail::Compare(version, OLDEST) < 0) {
			return Verdict::kRefused;
		}
		const int tested = detail::Compare(version, TESTED);
		return tested < 0 ? Verdict::kOlder : tested > 0 ? Verdict::kNewer : Verdict::kSupported;
	}
}
