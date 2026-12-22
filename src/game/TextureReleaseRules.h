#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// What the texture fix (src/game/TextureRelease.h) decides, with nothing of the game or the mod in it: whether the code in
// memory is the one function it is for, and the releases a texture gets. Tests: tests/TextureReleaseTests.cpp.
namespace TextureReleaseRules
{
	// The engine's texture destroy in 1.7.104 (+100F190, ID 77322), from its first byte to its last: read as a whole, since
	// a hook of another mod may sit anywhere in it. Its hash, not its bytes: 64-bit FNV-1a. Nothing in it changes with where
	// the game is loaded (its one jump out is relative, within the game's image).
	inline constexpr std::size_t   CODE_SIZE = 0x93;
	inline constexpr std::uint64_t CODE_HASH = 0xDA22B7607A13F416;

	// DwemerEngineer's plugin with the same fix (https://www.nexusmods.com/skyrimspecialedition/mods/169302). With it loaded
	// ours stays off.
	inline constexpr auto THEIR_PLUGIN = L"GOG-Leak-Fix.dll";

	[[nodiscard]] constexpr std::uint64_t Hash(std::span<const std::uint8_t> a_bytes)
	{
		std::uint64_t hash = 0xCBF29CE484222325;
		for (const auto byte : a_bytes) {
			hash = (hash ^ byte) * 0x100000001B3;
		}
		return hash;
	}

	enum class Verdict
	{
		kWaiting,    // not decided yet
		kFix,        // the tested game, its function as it left the factory
		kOff,        // the player turned it off
		kOtherGame,  // another version: not read there, so not touched
		kTheirs,     // the other plugin that fixes this is loaded, and the function is changed: by it
		kTheirsIdle, // it is loaded, and the function is still the game's own: nobody fixes it, and ours stays off all the same
		kOtherCode,  // the tested game, but not its code there: another mod's change, most likely
		kTakenOver,  // ours was in place, and another mod changed the same spot later: ours runs only if that mod calls on
	};

	// The word the developer channel says (`textures`: fix=).
	[[nodiscard]] constexpr std::string_view Word(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kWaiting:
			return "waiting";
		case Verdict::kFix:
			return "on";
		case Verdict::kOff:
			return "off";
		case Verdict::kOtherGame:
			return "othergame";
		case Verdict::kTheirs:
			return "theirs";
		case Verdict::kTheirsIdle:
			return "theirsidle";
		case Verdict::kOtherCode:
			return "othercode";
		case Verdict::kTakenOver:
			return "takenover";
		}
		return "unknown";
	}

	// a_code is looked at only in the tested game: in another version the id may name another function, or none.
	template <class Code>
	[[nodiscard]] constexpr Verdict Judge(bool a_on, bool a_testedGame, bool a_theirsLoaded, Code&& a_code, std::uint64_t a_hash = CODE_HASH, std::size_t a_size = CODE_SIZE)
	{
		if (!a_on) {
			return Verdict::kOff;
		}
		if (!a_testedGame) {
			return Verdict::kOtherGame;
		}
		const std::span<const std::uint8_t> code = a_code();
		const bool                          games = code.size() == a_size && Hash(code) == a_hash;
		if (a_theirsLoaded) {
			return games ? Verdict::kTheirsIdle : Verdict::kTheirs;
		}
		return games ? Verdict::kFix : Verdict::kOtherCode;
	}

	// A user of a texture lets go of it: the last one (the count was 1) frees it. The engine's own test, +100F190 and
	// 1.5.97's +D6EC70 alike.
	[[nodiscard]] constexpr bool WasLast(std::uint32_t a_usersBefore)
	{
		return a_usersBefore == 1;
	}

	// Each object once: the view, the texture, the second slot (an unordered view). A record holds one reference to each
	// object in it, and this gives that one back, as 1.5.97's destroy (+D6EC70, ID 75527) does. 1.7.104's then releases all
	// three again, a reference it does not hold: that is the fault, and there is no second release here, so none can come
	// after an object's last. Not even with a reference left after the first: that one is somebody else's.
	// The answer: how many objects somebody else still holds.
	template <class Object>
	std::uint32_t ReleaseEach(Object* a_texture, Object* a_second, Object* a_view)
	{
		std::uint32_t held = 0;
		for (auto* const object : { a_view, a_texture, a_second }) {
			if (object && object->Release() > 0) {
				++held;
			}
		}
		return held;
	}
}
