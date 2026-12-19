#pragma once

#include <algorithm>
#include <charconv>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The developer channel's text protocol (DevChannel.cpp), without the sockets: lines in, a command and its
// arguments out, the token compared. No game and no Windows here, so it is unit-tested.
//
// Carried from F4Multiplayer's src/DevChannel.cpp (commit 1d29178b1), where these pieces sit inside the socket loop.
namespace DevLine
{
	inline constexpr std::size_t MAX_LINE = 4096;

	// Bytes as they arrive (a recv's worth at a time) in, whole lines out: without the "\n", a "\r" before it
	// dropped, empty lines skipped. A line longer than MAX_LINE with no end in sight makes the buffer give up
	// (Overflowed), and the channel then closes that client.
	class LineBuffer
	{
	public:
		void Append(std::string_view a_bytes) { buffer.append(a_bytes); }

		// The next whole line, if one is there.
		std::optional<std::string> Next()
		{
			for (;;) {
				const auto newline = buffer.find('\n');
				if (newline == std::string::npos) {
					return std::nullopt;
				}
				auto line = buffer.substr(0, newline);
				buffer.erase(0, newline + 1);
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				if (!line.empty()) {
					return line;
				}
			}
		}

		[[nodiscard]] bool Overflowed() const { return buffer.size() > MAX_LINE && buffer.find('\n') == std::string::npos; }

	private:
		std::string buffer;
	};

	struct Command
	{
		std::string_view name;
		std::string_view args;  // everything after the first space ("" with none)
	};

	[[nodiscard]] inline Command Split(std::string_view a_line)
	{
		const auto space = a_line.find(' ');
		if (space == std::string_view::npos) {
			return { a_line, {} };
		}
		return { a_line.substr(0, space), a_line.substr(space + 1) };
	}

	// The arguments, split on spaces (runs of spaces count as one).
	[[nodiscard]] inline std::vector<std::string_view> Words(std::string_view a_args)
	{
		std::vector<std::string_view> words;
		std::size_t                   at = 0;
		while (at < a_args.size()) {
			const auto start = a_args.find_first_not_of(' ', at);
			if (start == std::string_view::npos) {
				break;
			}
			const auto end = a_args.find(' ', start);
			words.push_back(a_args.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
			at = end == std::string_view::npos ? a_args.size() : end;
		}
		return words;
	}

	// "auth <token>" with the right token. The comparison takes as long whatever the candidate holds, so the time
	// a reply takes says nothing about how much of a guess was right.
	[[nodiscard]] inline bool Authorises(std::string_view a_line, std::string_view a_token)
	{
		constexpr std::string_view PREFIX = "auth ";
		if (a_token.empty() || !a_line.starts_with(PREFIX)) {
			return false;
		}
		const auto candidate = a_line.substr(PREFIX.size());
		if (candidate.size() != a_token.size()) {
			return false;
		}
		unsigned char diff = 0;
		for (std::size_t i = 0; i < a_token.size(); ++i) {
			diff |= static_cast<unsigned char>(a_token[i] ^ candidate[i]);
		}
		return diff == 0;
	}

	// A whole decimal number (a lobby id, a count), or nothing.
	[[nodiscard]] inline std::optional<std::uint64_t> Number(std::string_view a_text)
	{
		std::uint64_t value = 0;
		const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value);
		if (a_text.empty() || error != std::errc{} || end != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// A form id in hex, "0x" before it or not (1 to 8 digits), or nothing.
	[[nodiscard]] inline std::optional<std::uint32_t> Hex(std::string_view a_text)
	{
		if (a_text.starts_with("0x") || a_text.starts_with("0X")) {
			a_text.remove_prefix(2);
		}
		std::uint32_t value = 0;
		const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value, 16);
		if (a_text.empty() || a_text.size() > 8 || error != std::errc{} || end != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// ---- describe (src/DevCommands.cpp): one actor as the loaded game has it, for the rig's mirror check ------------

	// What `describe` is asked about: our player, a friend's stand-in (by their player id; 0: the first there is), or
	// any reference by its form id.
	struct DescribeTarget
	{
		enum class Kind
		{
			kPlayer,
			kStandIn,
			kForm,
		};
		Kind          kind = Kind::kPlayer;
		std::uint32_t value = 0;
		bool operator==(const DescribeTarget&) const = default;
	};

	// "player" | "standin [N]" | "<hex form id>"; nothing for anything else.
	[[nodiscard]] inline std::optional<DescribeTarget> DescribeArgs(std::string_view a_args)
	{
		const auto words = Words(a_args);
		if (words.size() == 1 && words[0] == "player") {
			return DescribeTarget{ DescribeTarget::Kind::kPlayer, 0 };
		}
		if (!words.empty() && words.size() <= 2 && words[0] == "standin") {
			if (words.size() == 1) {
				return DescribeTarget{ DescribeTarget::Kind::kStandIn, 0 };
			}
			const auto id = Number(words[1]);
			if (!id || *id == 0 || *id > 0xFFFFFFFFull) {
				return std::nullopt;
			}
			return DescribeTarget{ DescribeTarget::Kind::kStandIn, static_cast<std::uint32_t>(*id) };
		}
		if (words.size() == 1) {
			if (const auto id = Hex(words[0]); id && *id != 0) {
				return DescribeTarget{ DescribeTarget::Kind::kForm, *id };
			}
		}
		return std::nullopt;
	}

	// One value of a key=value field: one word (a space is '_'), "none" for nothing.
	[[nodiscard]] inline std::string Value(std::string_view a_text)
	{
		if (a_text.empty()) {
			return "none";
		}
		std::string out{ a_text };
		for (auto& c : out) {
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				c = '_';
			}
		}
		return out;
	}

	// A form as the same text in every game whatever its load order: its plugin's file name and its id in that file
	// ("Skyrim.esm:012E49"; a light plugin's id is its last three digits), "FF:<id>" for one made as the game ran
	// (its id is that game's own), "none" for no form. a_light: its plugin is a light one (ids FE xxx yyy).
	[[nodiscard]] inline std::string FormToken(std::string_view a_file, std::uint32_t a_formId, bool a_light)
	{
		constexpr char DIGITS[] = "0123456789ABCDEF";
		const auto     hex = [&](std::uint32_t a_value, int a_digits) {
			std::string out(static_cast<std::size_t>(a_digits), '0');
			for (int i = a_digits - 1; i >= 0; --i, a_value >>= 4) {
				out[static_cast<std::size_t>(i)] = DIGITS[a_value & 0xF];
			}
			return out;
		};
		if (a_formId == 0) {
			return "none";
		}
		if ((a_formId >> 24) == 0xFF) {
			return "FF:" + hex(a_formId, 8);
		}
		if (a_file.empty()) {
			return "?:" + hex(a_formId, 8);  // no file known: the id as this game has it
		}
		return Value(a_file) + ":" + (a_light ? hex(a_formId & 0xFFF, 3) : hex(a_formId & 0xFFFFFF, 6));
	}

	// Form tokens as one value: sorted, each once, joined by ',' ("none" for none), so two games' lists compare as text.
	[[nodiscard]] inline std::string TokenList(std::vector<std::string> a_tokens)
	{
		std::erase(a_tokens, std::string{ "none" });
		std::ranges::sort(a_tokens);
		const auto [first, last] = std::ranges::unique(a_tokens);
		a_tokens.erase(first, last);
		std::string out;
		for (const auto& token : a_tokens) {
			out += (out.empty() ? "" : ",") + token;
		}
		return out.empty() ? "none" : out;
	}

	// Fields as the developer channel's one line: "key=value key=value" (each value one word, Value). The rig splits it
	// into one key=value line each to diff two games' (tools/rig/steps/mirror.sh).
	[[nodiscard]] inline std::string Fields(const std::vector<std::pair<std::string, std::string>>& a_fields)
	{
		std::string out;
		for (const auto& [key, value] : a_fields) {
			out += (out.empty() ? "" : " ") + key + "=" + Value(value);
		}
		return out;
	}
}
