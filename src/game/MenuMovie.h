#pragma once

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The menu's movie file, Data/Interface/SkyrimCoop/Menu.swf: an empty stage of 1280 by 720, which the plugin draws on
// (Menu.cpp). Skyrim shows a menu only as a movie file it loads, so there has to be one; it holds no picture, no script
// and no font. It is made here, byte by byte, rather than by a Flash program: the build writes the file (tools/menu-movie).
//
// The format: Adobe's "SWF File Format Specification", version 19. Skyrim's player runs ActionScript 2 movies.
namespace MenuMovie
{
	// Why the game did not load it. A file outside the archives is found only when bInvalidateOlderFiles (Skyrim.ini,
	// [Archive]) is on as the game starts (+65DE40, read at +65E02E; SE +5B7640). It is on by itself where no ini names it.
	enum class Why : std::uint8_t
	{
		kMissing,  // no such file: installing the mod again brings it
		kKeptOut,  // it is there, and the game's setting keeps it out
		kUnknown,  // it is there and let in, and does not load: a broken file, perhaps
	};

	// a_letIn: the setting as the game has it; none: it could not be read, and is not blamed.
	[[nodiscard]] constexpr Why WhyNot(bool a_there, std::optional<bool> a_letIn)
	{
		return !a_there ? Why::kMissing : a_letIn == false ? Why::kKeptOut : Why::kUnknown;
	}

	// The line on the screen (a text's key): what the player can do about it.
	[[nodiscard]] constexpr std::string_view NoticeOf(Why a_why)
	{
		return a_why == Why::kKeptOut ? "notice.menu_kept_out" : "notice.no_menu";
	}

	// The log's line: both facts, whatever the cause.
	[[nodiscard]] inline std::string LogOf(std::string_view a_file, bool a_there, std::optional<bool> a_letIn)
	{
		const auto why = WhyNot(a_there, a_letIn);
		return std::format("{} could not be loaded: the file is {}, bInvalidateOlderFiles is {}: {}", a_file, a_there ? "there" : "not there", !a_letIn ? "not known" : *a_letIn ? "1" : "0",
			why == Why::kKeptOut ? "set it to 1 in Skyrim.ini, under [Archive]" : "install the mod again");
	}

	[[nodiscard]] inline std::vector<std::uint8_t> Make()
	{
		constexpr std::uint8_t  VERSION = 8;
		constexpr std::uint32_t WIDTH = 1280 * 20;  // in twips
		constexpr std::uint32_t HEIGHT = 720 * 20;

		std::vector<std::uint8_t> out{ 'F', 'W', 'S', VERSION, 0, 0, 0, 0 };
		// The stage's RECT: five bits that say how many bits each side takes, then left, right, top and bottom.
		constexpr int SIDE = 16;  // 25600 with its sign bit
		unsigned      bits = 0;
		int           count = 0;
		const auto    put = [&](std::uint32_t a_value, int a_bits) {
			for (int i = a_bits - 1; i >= 0; --i) {
				bits = (bits << 1 | (a_value >> i & 1)) & 0xFF;
				if (++count == 8) {
					out.push_back(static_cast<std::uint8_t>(bits));
					count = 0;
				}
			}
		};
		put(SIDE, 5);
		put(0, SIDE);
		put(WIDTH, SIDE);
		put(0, SIDE);
		put(HEIGHT, SIDE);
		while (count != 0) {
			put(0, 1);
		}
		const auto word = [&](std::uint32_t a_value) {
			out.push_back(static_cast<std::uint8_t>(a_value & 0xFF));
			out.push_back(static_cast<std::uint8_t>(a_value >> 8 & 0xFF));
		};
		word(30 << 8);      // 30 frames a second
		word(1);            // one frame
		word(69 << 6 | 4);  // FileAttributes: no network, no ActionScript 3
		word(0);
		word(0);
		word(9 << 6 | 3);  // SetBackgroundColor: black (the game shows the movie over the world, without it)
		out.insert(out.end(), 3, std::uint8_t{ 0 });
		word(1 << 6);  // ShowFrame
		word(0);       // End
		const auto size = out.size();
		for (std::size_t i = 0; i < 4; ++i) {
			out[4 + i] = static_cast<std::uint8_t>(size >> (8 * i) & 0xFF);
		}
		return out;
	}
}
