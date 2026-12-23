#pragma once

#include "IniFile.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// The session's password in SkyrimCoop.ini: what the menu writes is protected for this Windows user on this PC, never the
// password as typed. One a player typed into the file by hand works as it stands, and is protected with the menu's next
// save. No Windows call here (DataProtection.h has it): the tests stand in for it.
namespace PasswordStore
{
	inline constexpr std::string_view KEY = "sPassword";
	inline constexpr std::string_view PREFIX = "protected:";  // then the protected bytes in hex

	// Bytes in, bytes out; nothing when it fails.
	using Cipher = std::function<std::optional<std::string>(std::string_view)>;

	struct Vault
	{
		Cipher protect;
		Cipher open;
	};

	namespace detail
	{
		inline std::string ToHex(std::string_view a_bytes)
		{
			constexpr std::string_view digits = "0123456789abcdef";
			std::string                out;
			for (const char c : a_bytes) {
				const auto byte = static_cast<std::uint8_t>(c);
				out += digits[byte >> 4];
				out += digits[byte & 0xF];
			}
			return out;
		}

		inline std::optional<std::string> FromHex(std::string_view a_hex)
		{
			const auto digit = [](char a_c) { return a_c >= '0' && a_c <= '9' ? a_c - '0' : a_c >= 'a' && a_c <= 'f' ? a_c - 'a' + 10 : -1; };
			if (a_hex.empty() || a_hex.size() % 2 != 0) {
				return std::nullopt;
			}
			std::string out;
			for (std::size_t i = 0; i < a_hex.size(); i += 2) {
				const int high = digit(a_hex[i]), low = digit(a_hex[i + 1]);
				if (high < 0 || low < 0) {
					return std::nullopt;
				}
				out += static_cast<char>(high << 4 | low);
			}
			return out;
		}
	}

	// Whether the file's value is a protected one. A password typed by hand that only begins like one is a password.
	[[nodiscard]] inline bool IsProtected(std::string_view a_value)
	{
		return a_value.starts_with(PREFIX) && detail::FromHex(a_value.substr(PREFIX.size()));
	}

	// The password the file's value stands for; nothing when it can't be opened (the file came from another PC or user).
	[[nodiscard]] inline std::optional<std::string> Read(std::string_view a_value, const Vault& a_vault)
	{
		if (!IsProtected(a_value)) {
			return std::string{ a_value };
		}
		return a_vault.open(*detail::FromHex(a_value.substr(PREFIX.size())));
	}

	// What to write for a_password; nothing when it can't be protected.
	[[nodiscard]] inline std::optional<std::string> Stored(std::string_view a_password, const Vault& a_vault)
	{
		if (a_password.empty()) {
			return std::string{};
		}
		const auto bytes = a_vault.protect(a_password);
		if (!bytes || bytes->empty()) {
			return std::nullopt;
		}
		return std::string{ PREFIX } + detail::ToHex(*bytes);
	}

	struct Change
	{
		std::string                text;    // the file from now on
		std::optional<std::string> forNow;  // a password that could not be protected: until the game closes, and not in text
	};

	// The menu's change of one setting. A password in the file that a player typed there is protected along with it.
	[[nodiscard]] inline Change Set(std::string_view a_text, std::string_view a_key, std::string_view a_value, const Vault& a_vault)
	{
		if (a_key == KEY) {
			if (const auto stored = Stored(a_value, a_vault)) {
				return { IniFile::SetValue(a_text, KEY, *stored), std::nullopt };
			}
			return { std::string{ a_text }, std::string{ a_value } };
		}
		auto text = IniFile::SetValue(a_text, a_key, a_value);
		if (const auto typed = IniFile::GetValue(text, KEY); typed && !typed->empty() && !IsProtected(*typed)) {
			if (const auto stored = Stored(*typed, a_vault)) {
				text = IniFile::SetValue(text, KEY, *stored);
			}
		}
		return { std::move(text), std::nullopt };
	}
}
