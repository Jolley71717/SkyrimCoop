#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// Rewriting one "key = value" line of an ini file (the plugin's settings file) without touching
// anything else: comments, blank lines, the other keys and the line endings all stay as they
// were, so a file the player edited by hand reads the same afterwards. Pure text in, text out:
// the game plugin reads and writes the file, the tests check the text.
namespace IniFile
{
	namespace detail
	{
		inline std::string_view Trim(std::string_view a_str)
		{
			const auto first = a_str.find_first_not_of(" \t\r");
			if (first == std::string_view::npos) {
				return {};
			}
			const auto last = a_str.find_last_not_of(" \t\r");
			return a_str.substr(first, last - first + 1);
		}

		// The key of a "key = value" line; empty for comments, headers and blank lines.
		inline std::string_view KeyOf(std::string_view a_line)
		{
			const auto view = Trim(a_line);
			if (view.empty() || view.front() == '#' || view.front() == ';' || view.front() == '[') {
				return {};
			}
			const auto eq = view.find('=');
			return eq == std::string_view::npos ? std::string_view{} : Trim(view.substr(0, eq));
		}
	}

	// The value of the first "a_key = ..." line, or nothing. a_ignoreCase is for the game's own ini files (Skyrim.ini and
	// the others read keys without regard to case); the plugin's own keys match exactly. A leading UTF-8 byte order mark is ignored.
	[[nodiscard]] inline std::optional<std::string> GetValue(std::string_view a_text, std::string_view a_key, bool a_ignoreCase = false)
	{
		if (a_text.starts_with("\xEF\xBB\xBF")) {
			a_text.remove_prefix(3);
		}
		const auto same = [&](std::string_view a_a, std::string_view a_b) {
			return a_a.size() == a_b.size() && std::ranges::equal(a_a, a_b, [&](char a_x, char a_y) {
				return a_ignoreCase ? std::tolower(static_cast<unsigned char>(a_x)) == std::tolower(static_cast<unsigned char>(a_y)) : a_x == a_y;
			});
		};
		for (std::size_t start = 0; start < a_text.size();) {
			const auto newline = a_text.find('\n', start);
			const auto end = newline == std::string_view::npos ? a_text.size() : newline + 1;
			const auto line = detail::Trim(a_text.substr(start, (newline == std::string_view::npos ? end : newline) - start));
			start = end;
			if (same(detail::KeyOf(line), a_key)) {
				return std::string{ detail::Trim(line.substr(line.find('=') + 1)) };
			}
		}
		return std::nullopt;
	}

	// Returns a_text with the first "a_key = ..." line replaced by "a_key = a_value" (keys match
	// exactly, as the plugin reads them). A key the file doesn't have is appended at the end. The
	// file's own line ending (CRLF or LF) is kept.
	[[nodiscard]] inline std::string SetValue(std::string_view a_text, std::string_view a_key, std::string_view a_value)
	{
		const std::string_view eol = a_text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
		// an empty value as the shipped file has it: no space after the "="
		const std::string      line = std::string{ a_key } + (a_value.empty() ? " =" : " = ") + std::string{ a_value };

		std::string out;
		out.reserve(a_text.size() + line.size() + eol.size());
		bool replaced = false;
		for (std::size_t start = 0; start < a_text.size();) {
			const auto newline = a_text.find('\n', start);
			const auto end = newline == std::string_view::npos ? a_text.size() : newline + 1;
			const auto current = a_text.substr(start, end - start);
			if (!replaced && detail::KeyOf(current) == a_key) {
				out += line;
				if (newline != std::string_view::npos) {
					out += current.ends_with("\r\n") ? "\r\n" : "\n";
				}
				replaced = true;
			} else {
				out += current;
			}
			start = end;
		}
		if (!replaced) {
			if (!out.empty() && !out.ends_with('\n')) {
				out += eol;
			}
			out += line;
			out += eol;
		}
		return out;
	}

	// What reading a file gave.
	enum class Found
	{
		Read,        // its bytes
		Absent,      // there is no file by that name
		Unreadable,  // there is one (or something else by that name) and it can't be read now
	};

	struct FileText
	{
		Found       what = Found::Absent;
		std::string text;
	};

	// The bytes of the file at a_path, telling a file that is not there from one that can't be read now (another
	// program holds it open, it is a folder, the disk fails) or that could only be read in part (a locked range): code
	// that reads a file, changes it and writes it back must not take either for an empty file, or what it writes
	// replaces everything the file held.
	[[nodiscard]] inline FileText ReadText(const std::filesystem::path& a_path)
	{
		std::error_code error;
		const bool      there = std::filesystem::exists(a_path, error);
		if (error) {
			return { Found::Unreadable, {} };
		}
		if (!there) {
			return { Found::Absent, {} };
		}
		// Something else by that name (a folder) is not a file to read: some systems open one and fail on the read.
		if (!std::filesystem::is_regular_file(a_path, error) || error) {
			return { Found::Unreadable, {} };
		}
		std::string text;
		try {
			std::ifstream in{ a_path, std::ios::binary };
			if (!in) {
				return { Found::Unreadable, {} };
			}
			text.assign(std::istreambuf_iterator<char>{ in }, std::istreambuf_iterator<char>{});
		} catch (const std::ios_base::failure&) {
			return { Found::Unreadable, {} };
		}
		// A read that stops early looks like the end of the file: the size says whether it was.
		if (const auto size = std::filesystem::file_size(a_path, error); error || size != text.size()) {
			return { Found::Unreadable, {} };
		}
		return { Found::Read, std::move(text) };
	}
}
