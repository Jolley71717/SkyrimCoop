#pragma once

// What the hostile tests share: the samples (ProtocolSamples.h) and how they are broken, the same way in every run.

#include "ProtocolSamples.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace Hostile
{
	using ProtocolSamples::Bytes;

	inline constexpr std::uint32_t SEED = 20261224;

	inline const std::vector<ProtocolSamples::Sample>& Samples()
	{
		static const auto samples = ProtocolSamples::Samples();
		return samples;
	}

	// The random numbers a sample is broken by: its own, so another sample beside it changes nothing.
	inline std::minstd_rand RandomFor(std::string_view a_name)
	{
		std::uint32_t seed = SEED;
		for (const char c : a_name) {
			seed = seed * 31 + static_cast<unsigned char>(c);
		}
		return std::minstd_rand{ seed };
	}

	inline std::string Hex(const Bytes& a_packet)
	{
		std::string out;
		for (std::size_t i = 0; i < a_packet.size() && i < 200; ++i) {
			out += std::format("{:02x}", a_packet[i]);
		}
		return out + (a_packet.size() > 200 ? "..." : "");
	}

	// a_packet as something broken: its type stays, or it would be another sample's turn.
	inline Bytes Broken(Bytes a_packet, std::minstd_rand& a_random)
	{
		const auto below = [&](std::size_t a_n) { return static_cast<std::size_t>(a_random()) % a_n; };
		const auto put = [&](std::initializer_list<std::uint8_t> a_bytes) {
			if (a_packet.size() > a_bytes.size()) {
				std::ranges::copy(a_bytes, a_packet.begin() + static_cast<std::ptrdiff_t>(1 + below(a_packet.size() - a_bytes.size())));
			}
		};
		for (auto times = 1 + below(3); times > 0; --times) {
			switch (below(9)) {
			case 0:  // a bit
				if (a_packet.size() > 1) {
					a_packet[1 + below(a_packet.size() - 1)] ^= static_cast<std::uint8_t>(1u << below(8));
				}
				break;
			case 1:  // any byte
				put({ static_cast<std::uint8_t>(a_random() >> 8) });
				break;
			case 2:  // cut short
				a_packet.resize(1 + below(a_packet.size()));
				break;
			case 3:  // too long
				for (auto more = 1 + below(40); more > 0; --more) {
					a_packet.push_back(static_cast<std::uint8_t>(a_random() >> 8));
				}
				break;
			case 4:  // a count or a length past all there is
				put({ 0xFF, 0xFF });
				break;
			case 5:  // not a number
				put({ 0x00, 0x00, 0xC0, 0x7F });
				break;
			case 6:  // infinite, either way
				put({ 0x00, 0x00, 0x80, static_cast<std::uint8_t>(below(2) == 0 ? 0x7F : 0xFF) });
				break;
			case 7:  // no UTF-8, and an end of a text inside it
				put({ 0xC3, 0x28, 0x00 });
				break;
			default:  // the greatest number there is
				put({ 0xFF, 0xFF, 0xFF, 0xFF });
				break;
			}
		}
		return a_packet;
	}
}
