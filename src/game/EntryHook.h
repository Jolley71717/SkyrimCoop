#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

// A function's entry made a jump to ours, its first instructions, with a jump to the rest, kept as the original. Only if
// it starts as it should: in another version of the game, or hooked by another plugin, it may not, and then nothing is
// written (false, said in the log by a_who with a_lost: what goes without the hook). a_start is whole instructions, the 5
// bytes a jump takes or more, none of which cares where it stands (nothing relative to rip). Of the trampoline (main.cpp
// gets it) a hook takes the start's size and 14 here, and 14 for the branch.
namespace EntryHook
{
	template <class Fn, std::size_t N>
	bool Hook(std::uintptr_t a_entry, const std::array<std::uint8_t, N>& a_start, Fn a_ours, Fn& a_original, std::string_view a_who, std::string_view a_what,
		std::string_view a_lost)
	{
		static_assert(N >= 5);
		if (std::memcmp(reinterpret_cast<const void*>(a_entry), a_start.data(), a_start.size()) != 0) {
			logs::warn("{}: the game's {} does not start as it should: not hooked, {}", a_who, a_what, a_lost);
			return false;
		}
		auto& trampoline = SKSE::GetTrampoline();
		// The start; jmp [rip+0]; where to.
		constexpr std::array<std::uint8_t, 6> JUMP{ 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
		const auto                            rest = a_entry + a_start.size();
		const auto gateway = static_cast<std::uint8_t*>(trampoline.allocate(a_start.size() + JUMP.size() + sizeof(rest)));
		std::memcpy(gateway, a_start.data(), a_start.size());
		std::memcpy(gateway + a_start.size(), JUMP.data(), JUMP.size());
		std::memcpy(gateway + a_start.size() + JUMP.size(), &rest, sizeof(rest));
		a_original = reinterpret_cast<Fn>(gateway);
		trampoline.write_branch<5>(a_entry, a_ours);
		logs::info("{}: hooked the {}", a_who, a_what);
		return true;
	}
}
