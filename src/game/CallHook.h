#pragma once

#include "game/EntryHook.h"
#include "game/HookTarget.h"

#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// Calls inside one of the game's functions made calls of ours, found by what they call rather than by a fixed offset, so
// one rule serves every version of the game the function's id is known in. A call another plugin has already made its own
// is chained to: ours goes first, that plugin's hook after it, as it goes on to the game's. Where the calls are not the
// number that was read in the game's code, nothing is written and the log says so, with the names of the plugins met.
// Of the trampoline (main.cpp gets it) each call takes 14 bytes.
namespace CallHook
{
	namespace detail
	{
		struct Memory
		{
			MEMORY_BASIC_INFORMATION info{};
			bool                     queried = false;

			explicit Memory(std::uintptr_t a_at) { queried = a_at != 0 && ::VirtualQuery(reinterpret_cast<const void*>(a_at), &info, sizeof(info)) != 0; }

			[[nodiscard]] bool Code() const { return queried && HookTarget::Executable(info.State, info.Protect); }
			[[nodiscard]] bool Game() const { return queried && info.AllocationBase == ::GetModuleHandleW(nullptr); }
		};

		inline std::uintptr_t ReadPointer(std::uintptr_t a_at)
		{
			const Memory   memory{ a_at };
			std::uintptr_t value = 0;
			if (memory.queried && memory.info.State == HookTarget::MEM_COMMITTED && (memory.info.Protect & (HookTarget::PAGE_NO_ACCESS | HookTarget::PAGE_GUARDED)) == 0) {
				std::memcpy(&value, reinterpret_cast<const void*>(a_at), sizeof(value));
			}
			return value;
		}

		// Where a_at, which is code, jumps on to; 0: it is no jump.
		inline std::uintptr_t Onward(std::uintptr_t a_at)
		{
			if (!Memory{ a_at }.Code()) {
				return 0;
			}
			std::uint8_t code[6]{};
			std::memcpy(code, reinterpret_cast<const void*>(a_at), sizeof(code));
			return HookTarget::JumpTarget(a_at, code, ReadPointer);
		}
	}

	// The module a hook's target is in, by its file's name, followed through the jumps a trampoline makes; never its folder.
	inline std::string OwnerOf(std::uintptr_t a_target)
	{
		for (int step = 0; step < 4; ++step) {
			const detail::Memory memory{ a_target };
			char                 path[MAX_PATH]{};
			const auto           length = memory.queried ? ::GetModuleFileNameA(static_cast<HMODULE>(memory.info.AllocationBase), path, MAX_PATH) : 0;
			if (length > 0) {
				return std::string{ HookTarget::FileName(std::string_view{ path, length }) };
			}
			const auto next = detail::Onward(a_target);
			if (next == 0) {
				break;
			}
			a_target = next;
		}
		return "an unnamed module";
	}

	// How long the game's function at a_function is, by the image's own table of functions; one laid out in several pieces
	// that follow each other is taken whole. 0: the table has none that begins there.
	inline std::size_t SizeOf(std::uintptr_t a_function)
	{
		DWORD64    image = 0;
		const auto first = ::RtlLookupFunctionEntry(a_function, &image, nullptr);
		if (!first || image + first->BeginAddress != a_function) {
			return 0;
		}
		auto end = first->EndAddress;
		while (const auto next = ::RtlLookupFunctionEntry(image + end, &image, nullptr)) {
			const bool chained = (*reinterpret_cast<const std::uint8_t*>(image + next->UnwindData) >> 3 & UNW_FLAG_CHAININFO) != 0;
			if (next->BeginAddress != end || !chained) {
				break;
			}
			end = next->EndAddress;
		}
		return image + end - a_function;
	}

	// The one call of a_first in the game's function that is followed by one of a_second (HookTarget::FindCallsBefore); 0:
	// none, or more than one.
	inline std::uintptr_t OnlyCallBefore(std::uintptr_t a_function, std::uintptr_t a_first, std::uintptr_t a_second, std::size_t a_within)
	{
		std::vector<std::uint8_t> code(SizeOf(a_function));
		std::memcpy(code.data(), reinterpret_cast<const void*>(a_function), code.size());
		const auto found = HookTarget::FindCallsBefore(a_function, code, a_first, a_second, a_within);
		return found.size() == 1 ? a_function + found[0] : 0;
	}

	// Where the game's function calls a_expected: at a_at, where it was read, or, when that place is no call of it nor
	// another plugin's, at the only call of it the function makes (an older build has it elsewhere). a_at when neither is
	// so: the caller judges the place as before, and refuses it.
	inline std::uintptr_t Where(std::uintptr_t a_function, std::size_t a_at, std::uintptr_t a_expected)
	{
		std::uint8_t call[5]{};
		std::memcpy(call, reinterpret_cast<const void*>(a_function + a_at), sizeof(call));
		const auto           target = HookTarget::CallTarget(a_function + a_at, call);
		const detail::Memory memory{ target };
		if (target == a_expected || (memory.Code() && !memory.Game())) {
			return a_function + a_at;
		}
		std::vector<std::uint8_t> code(SizeOf(a_function));
		std::memcpy(code.data(), reinterpret_cast<const void*>(a_function), code.size());
		const auto found = HookTarget::FindCalls(a_function, code, [&](std::uintptr_t a_target) { return a_target == a_expected; });
		if (found.size() != 1) {
			return a_function + a_at;
		}
		logs::info("Hooks: a call read at +{:X} of game+{:X} is at +{:X} in this version", a_at, a_function - REL::Module::get().base(), found[0]);
		return a_function + found[0];
	}

	struct Site
	{
		std::uintptr_t at = 0;
		std::uintptr_t target = 0;  // what it calls now: the game's function, a jump to it, or another plugin's hook
	};

	// The a_wanted calls of a_expected in the a_size bytes at a_function; none (said in the log) when they are not there.
	// Nothing is written.
	inline std::vector<Site> Find(std::uintptr_t a_function, std::size_t a_size, std::uintptr_t a_expected, std::size_t a_wanted, std::string_view a_who,
		std::string_view a_what)
	{
		std::vector<std::uint8_t> code(a_size);
		std::memcpy(code.data(), reinterpret_cast<const void*>(a_function), a_size);
		const auto targetOf = [&](std::size_t a_at) {
			std::int32_t rel = 0;
			std::memcpy(&rel, code.data() + a_at + 1, sizeof(rel));
			return a_function + a_at + 5 + static_cast<std::intptr_t>(rel);
		};
		const auto toGame = [&](std::uintptr_t a_target) {
			return a_target == a_expected || (detail::Memory{ a_target }.Game() && detail::Onward(a_target) == a_expected);
		};
		const auto toOther = [&](std::uintptr_t a_target) {
			const detail::Memory memory{ a_target };
			return memory.Code() && !memory.Game();
		};
		const auto  exact = HookTarget::FindCalls(a_function, code, toGame);
		const auto  chained = HookTarget::FindCalls(a_function, code, toOther);
		std::string owners;
		for (const auto at : chained) {
			owners += std::format("{}{}", owners.empty() ? "" : ", ", OwnerOf(targetOf(at)));
		}
		std::vector<Site> sites;
		for (const auto at : HookTarget::ChooseCalls(exact, chained, a_wanted)) {
			sites.push_back({ a_function + at, targetOf(at) });
		}
		if (sites.empty()) {
			logs::warn("{}: {}: the game's code is not as it was read ({} of {} calls found{}{}): not hooked", a_who, a_what, exact.size(), a_wanted,
				owners.empty() ? "" : "; other plugins in it: ", owners);
		} else if (exact.size() != a_wanted) {
			logs::info("{}: {}: chained to another plugin's hook ({})", a_who, a_what, owners);
		}
		return sites;
	}

	template <class Fn>
	void Write(const Site& a_site, Fn a_ours, Fn& a_original)
	{
		a_original = reinterpret_cast<Fn>(a_site.target);  // before the call changes: another thread may make it at once
		SKSE::GetTrampoline().write_call<5>(a_site.at, a_ours);
	}

	// A function's entry made a jump to ours: as EntryHook::Hook when it starts as a_start says; when another plugin has
	// made it a jump first, ours goes on to that plugin's hook. Of the trampoline: the start's size and 28.
	template <class Fn, std::size_t N>
	bool Entry(std::uintptr_t a_entry, const std::array<std::uint8_t, N>& a_start, Fn a_ours, Fn& a_original, std::string_view a_who, std::string_view a_what,
		std::string_view a_lost)
	{
		const auto onward = detail::Onward(a_entry);
		if (onward != 0 && detail::Memory{ onward }.Code() && !detail::Memory{ onward }.Game()) {
			a_original = reinterpret_cast<Fn>(onward);
			SKSE::GetTrampoline().write_branch<5>(a_entry, a_ours);
			logs::info("{}: hooked the {}, chained to another plugin's hook ({})", a_who, a_what, OwnerOf(onward));
			return true;
		}
		return EntryHook::Hook(a_entry, a_start, a_ours, a_original, a_who, a_what, a_lost);
	}
}
