#include "JoinProof.h"

#include <vector>

#ifndef _WIN32
#include <algorithm>
#include <bit>
#include <fstream>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#endif

namespace JoinProof
{
#ifdef _WIN32
	namespace
	{
		// An open HMAC-SHA256 provider, closed at the end of its scope.
		class Provider
		{
		public:
			Provider() { ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)); }
			~Provider()
			{
				if (ok) {
					BCryptCloseAlgorithmProvider(handle, 0);
				}
			}
			Provider(const Provider&) = delete;
			Provider& operator=(const Provider&) = delete;

			[[nodiscard]] bool Ok() const { return ok; }
			[[nodiscard]] BCRYPT_ALG_HANDLE Get() const { return handle; }

		private:
			BCRYPT_ALG_HANDLE handle = nullptr;
			bool              ok = false;
		};
	}

	bool Random(std::span<std::uint8_t> a_out)
	{
		return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, a_out.data(), static_cast<ULONG>(a_out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
	}

	std::optional<std::array<std::uint8_t, 32>> Hmac(std::span<const std::uint8_t> a_key, std::span<const std::uint8_t> a_message)
	{
		Provider provider;
		if (!provider.Ok()) {
			return std::nullopt;
		}
		std::array<std::uint8_t, 32> out{};
		// An empty span has a null data(); CNG takes a pointer and a length.
		static constexpr std::uint8_t none = 0;
		const auto                    key = a_key.empty() ? &none : a_key.data();
		const auto                    message = a_message.empty() ? &none : a_message.data();
		if (!BCRYPT_SUCCESS(BCryptHash(provider.Get(), const_cast<PUCHAR>(key), static_cast<ULONG>(a_key.size()), const_cast<PUCHAR>(message), static_cast<ULONG>(a_message.size()), out.data(), static_cast<ULONG>(out.size())))) {
			return std::nullopt;
		}
		return out;
	}

	bool Pbkdf2(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_iterations, std::span<std::uint8_t> a_out)
	{
		Provider provider;
		if (!provider.Ok()) {
			return false;
		}
		static constexpr std::uint8_t none = 0;
		const auto                    password = a_password.empty() ? &none : reinterpret_cast<const std::uint8_t*>(a_password.data());
		const auto                    salt = a_salt.empty() ? &none : a_salt.data();
		return BCRYPT_SUCCESS(BCryptDeriveKeyPBKDF2(provider.Get(), const_cast<PUCHAR>(password), static_cast<ULONG>(a_password.size()), const_cast<PUCHAR>(salt), static_cast<ULONG>(a_salt.size()), a_iterations, a_out.data(), static_cast<ULONG>(a_out.size()), 0));
	}
#else
	namespace
	{
		// SHA-256 (FIPS 180-4), for where there is no CNG.
		class Sha256
		{
		public:
			void Add(std::span<const std::uint8_t> a_data)
			{
				for (const auto byte : a_data) {
					block[length++ % block.size()] = byte;
					if (length % block.size() == 0) {
						Mix();
					}
				}
			}

			[[nodiscard]] std::array<std::uint8_t, 32> Done()
			{
				const auto                  bits = length * 8;
				static constexpr std::uint8_t one = 0x80;
				static constexpr std::uint8_t zero = 0;
				Add({ &one, 1 });
				while (length % block.size() != 56) {
					Add({ &zero, 1 });
				}
				std::array<std::uint8_t, 8> size{};
				for (std::size_t i = 0; i < size.size(); ++i) {
					size[i] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
				}
				Add(size);
				std::array<std::uint8_t, 32> out{};
				for (std::size_t i = 0; i < out.size(); ++i) {
					out[i] = static_cast<std::uint8_t>(state[i / 4] >> (24 - 8 * (i % 4)));
				}
				return out;
			}

		private:
			void Mix()
			{
				static constexpr std::array<std::uint32_t, 64> K{
					0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
					0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
					0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
					0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
					0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
					0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
					0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
					0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
				};
				std::array<std::uint32_t, 64> w{};
				for (std::size_t i = 0; i < 16; ++i) {
					w[i] = static_cast<std::uint32_t>(block[4 * i]) << 24 | static_cast<std::uint32_t>(block[4 * i + 1]) << 16 |
					       static_cast<std::uint32_t>(block[4 * i + 2]) << 8 | block[4 * i + 3];
				}
				for (std::size_t i = 16; i < w.size(); ++i) {
					const auto a = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
					const auto b = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
					w[i] = w[i - 16] + a + w[i - 7] + b;
				}
				auto s = state;
				for (std::size_t i = 0; i < w.size(); ++i) {
					const auto one = s[7] + (std::rotr(s[4], 6) ^ std::rotr(s[4], 11) ^ std::rotr(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
					const auto two = (std::rotr(s[0], 2) ^ std::rotr(s[0], 13) ^ std::rotr(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
					s = { one + two, s[0], s[1], s[2], s[3] + one, s[4], s[5], s[6] };
				}
				for (std::size_t i = 0; i < state.size(); ++i) {
					state[i] += s[i];
				}
			}

			std::array<std::uint32_t, 8> state{ 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
			std::array<std::uint8_t, 64> block{};
			std::uint64_t                length = 0;
		};

		// HMAC-SHA256 under one key, its two halves begun once: PBKDF2 asks for thousands.
		class Mac
		{
		public:
			explicit Mac(std::span<const std::uint8_t> a_key)
			{
				std::array<std::uint8_t, 64> pad{};
				if (a_key.size() > pad.size()) {
					Sha256 hash;
					hash.Add(a_key);
					std::ranges::copy(hash.Done(), pad.begin());
				} else {
					std::ranges::copy(a_key, pad.begin());
				}
				for (auto& byte : pad) {
					byte ^= 0x36;
				}
				inner.Add(pad);
				for (auto& byte : pad) {
					byte ^= 0x36 ^ 0x5c;
				}
				outer.Add(pad);
			}

			[[nodiscard]] std::array<std::uint8_t, 32> Of(std::span<const std::uint8_t> a_message) const
			{
				auto in = inner;
				in.Add(a_message);
				auto out = outer;
				out.Add(in.Done());
				return out.Done();
			}

		private:
			Sha256 inner;
			Sha256 outer;
		};
	}

	bool Random(std::span<std::uint8_t> a_out)
	{
		std::ifstream source{ "/dev/urandom", std::ios::binary };
		return source.read(reinterpret_cast<char*>(a_out.data()), static_cast<std::streamsize>(a_out.size())) && source.gcount() == static_cast<std::streamsize>(a_out.size());
	}

	std::optional<std::array<std::uint8_t, 32>> Hmac(std::span<const std::uint8_t> a_key, std::span<const std::uint8_t> a_message)
	{
		return Mac{ a_key }.Of(a_message);
	}

	bool Pbkdf2(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_iterations, std::span<std::uint8_t> a_out)
	{
		const Mac mac{ { reinterpret_cast<const std::uint8_t*>(a_password.data()), a_password.size() } };
		for (std::size_t at = 0, number = 1; at < a_out.size(); at += 32, ++number) {
			std::vector<std::uint8_t> first(a_salt.begin(), a_salt.end());
			for (int shift = 24; shift >= 0; shift -= 8) {
				first.push_back(static_cast<std::uint8_t>(number >> shift));
			}
			auto last = mac.Of(first);
			auto sum = last;
			for (std::uint32_t i = 1; i < a_iterations; ++i) {
				last = mac.Of(last);
				for (std::size_t n = 0; n < sum.size(); ++n) {
					sum[n] ^= last[n];
				}
			}
			std::copy_n(sum.begin(), (std::min)(sum.size(), a_out.size() - at), a_out.begin() + static_cast<std::ptrdiff_t>(at));
		}
		return a_iterations != 0;
	}
#endif

	std::optional<Key> DeriveKey(std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds)
	{
		Key key{};
		if (!Pbkdf2(a_password, a_salt, a_rounds, key)) {
			return std::nullopt;
		}
		return key;
	}

	std::optional<Proof> Answer(const Key& a_key, std::span<const std::uint8_t> a_nonce)
	{
		static constexpr std::string_view label = "SkyrimCoop join v1";
		std::vector<std::uint8_t>         message(label.begin(), label.end());
		message.insert(message.end(), a_nonce.begin(), a_nonce.end());
		return Hmac(a_key, message);
	}

	bool Equal(std::span<const std::uint8_t> a_a, std::span<const std::uint8_t> a_b)
	{
		if (a_a.size() != a_b.size()) {
			return false;
		}
		std::uint8_t difference = 0;
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			difference |= static_cast<std::uint8_t>(a_a[i] ^ a_b[i]);
		}
		return difference == 0;
	}
}
