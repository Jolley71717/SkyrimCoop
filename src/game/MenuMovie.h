#pragma once

#include <cstdint>
#include <vector>

// The menu's movie file, Data/Interface/SkyrimCoop/Menu.swf: an empty stage of 1280 by 720, which the plugin draws on
// (Menu.cpp). Skyrim shows a menu only as a movie file it loads, so there has to be one; it holds no picture, no script
// and no font. It is made here, byte by byte, rather than by a Flash program: the build writes the file (tools/menu-movie).
//
// The format: Adobe's "SWF File Format Specification", version 19. Skyrim's player runs ActionScript 2 movies.
namespace MenuMovie
{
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
