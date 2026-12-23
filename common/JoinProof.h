#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// The password challenge, as the sister project has it (docs/DESIGN.md, "The password"): the password never travels. The
// server sends a salt and a fresh random nonce; the joiner answers with HMAC-SHA256, under a key made from the password
// (PBKDF2-HMAC-SHA256 with that salt), of a fixed label and the nonce; the server compares in constant time. On Windows
// the system does the hashing (CNG); elsewhere (the tests, the bot and the dedicated server on macOS and Linux) a plain
// SHA-256 in JoinProof.cpp, held to the same published vectors.
// Nothing here logs, and no password, key, salt, nonce or answer may ever be logged by who uses it.
namespace JoinProof
{
	inline constexpr std::size_t NONCE_SIZE = 32;
	inline constexpr std::size_t SALT_SIZE = 16;
	inline constexpr std::size_t KEY_SIZE = 32;
	inline constexpr std::size_t PROOF_SIZE = 32;
	// The rounds of PBKDF2 a server asks for (Protocol::Challenge::rounds). Who hears an exchange can try passwords against it
	// at home, as fast as their machines go: the rounds make each try dearer, no more. A short or common password is still
	// found; only a long one nobody would guess holds. Measured: 600000 take a quarter of a second on an Apple M4 Pro, so a key is made
	// on a thread of its own (common/KeyMaker.h).
	inline constexpr std::uint32_t ROUNDS = 600000;
	// What a joiner agrees to: fewer would hand a hostile server an answer cheap to try passwords against, more would keep
	// the PC busy for it.
	inline constexpr std::uint32_t LEAST_ROUNDS = 100000;
	inline constexpr std::uint32_t MOST_ROUNDS = 3000000;
	[[nodiscard]] constexpr bool RoundsOk(std::uint32_t a_rounds) { return a_rounds >= LEAST_ROUNDS && a_rounds <= MOST_ROUNDS; }

	using Nonce = std::array<std::uint8_t, NONCE_SIZE>;
	using Salt = std::array<std::uint8_t, SALT_SIZE>;
	using Key = std::array<std::uint8_t, KEY_SIZE>;
	using Proof = std::array<std::uint8_t, PROOF_SIZE>;

	// Random bytes from the system's generator; false when it fails.
	[[nodiscard]] bool Random(std::span<std::uint8_t> a_out);

	// HMAC-SHA256 (RFC 2104 / 4231).
	[[nodiscard]] std::optional<std::array<std::uint8_t, 32>> Hmac(std::span<const std::uint8_t> a_key, std::span<const std::uint8_t> a_message);

	// PBKDF2-HMAC-SHA256 (RFC 8018), a_out.size() bytes.
	[[nodiscard]] bool Pbkdf2(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_iterations, std::span<std::uint8_t> a_out);

	// The key a password makes under a salt. Slow: never on the game's main thread or in the server's loop.
	[[nodiscard]] std::optional<Key> DeriveKey(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds);

	// The answer to a nonce: HMAC-SHA256(a_key, label + nonce).
	[[nodiscard]] std::optional<Proof> Answer(const Key& a_key, std::span<const std::uint8_t> a_nonce);

	// Whether two byte strings are the same, in a time that doesn't depend on where they differ (their sizes are not secret).
	[[nodiscard]] bool Equal(std::span<const std::uint8_t> a_a, std::span<const std::uint8_t> a_b);
}
