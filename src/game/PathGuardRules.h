#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

// What the guard for a rider without a path (src/game/PathGuard.h) decides, with nothing of the game in it: whether the
// code around the call is the code it was made for, and whether a call goes on to the game. Tests: tests/PathGuardTests.cpp.
namespace PathGuardRules
{
	// The travel procedure around the call: before it, the stored path is copied (null too) and handed over with the actor;
	// after it, a false answer is kept, on which the function lets go of its copy and returns. The same bytes in 1.7.104
	// (+489647, the call at +48965F) and 1.5.97 (+4279AB, the call at +4279C3). The call's own five are judged apart
	// (HookTarget::JudgeCall): another plugin may have hooked the same call.
	inline constexpr std::array<std::uint8_t, 24> BEFORE{
		0x49, 0x8B, 0x45, 0x00,  // mov rax, [r13]: the stored path
		0x48, 0x89, 0x45, 0xB7,  // mov [rbp-49h], rax
		0x48, 0x85, 0xC0,        // test rax, rax
		0x74, 0x04,              // je past the count
		0xF0, 0xFF, 0x40, 0x08,  // lock inc dword [rax+8]
		0x48, 0x8D, 0x55, 0xB7,  // lea rdx, [rbp-49h]
		0x49, 0x8B, 0xCE,        // mov rcx, r14: the actor
	};
	inline constexpr std::size_t                 CALL = 5;
	inline constexpr std::uintptr_t              SITE_AE = 0x28F;  // the call, from the procedure's start (+4893D0)
	inline constexpr std::uintptr_t              SITE_SE = 0x293;  // ... in 1.5.97 (+427730)
	inline constexpr std::array<std::uint8_t, 5> AFTER{
		0x84, 0xC0,        // test al, al
		0x0F, 0x94, 0xC3,  // sete bl
	};

	// a_code: from BEFORE's first byte.
	[[nodiscard]] inline bool RightPlace(const std::array<std::uint8_t, BEFORE.size() + CALL + AFTER.size()>& a_code)
	{
		return std::memcmp(a_code.data(), BEFORE.data(), BEFORE.size()) == 0 &&
		       std::memcmp(a_code.data() + BEFORE.size() + CALL, AFTER.data(), AFTER.size()) == 0;
	}

	// The call with a path goes to a_game as it came. Without one a_game is never called: a_stopped is told, and the answer is
	// the game's own for a path it does not take.
	template <class Actor, class Path, class Game, class Stopped>
	[[nodiscard]] bool Hand(Actor* a_actor, Path** a_path, Game&& a_game, Stopped&& a_stopped)
	{
		if (*a_path) {
			return a_game(a_actor, a_path);
		}
		a_stopped(a_actor);
		return false;
	}
}
