#include "game/TextureRelease.h"

#include "ActionLog.h"
#include "game/TextureReleaseRules.h"

#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <optional>
#include <span>

#include <Windows.h>

#include <dxgi1_4.h>

// The replacement (Destroy) is modified from src/main.cpp of DwemerEngineer's GOG-Leak-Fix (GPL-3.0), December 2026: written
// anew around the checks and counts here. See TextureRelease.h.

namespace TextureRelease
{
	namespace
	{
		using TextureReleaseRules::Verdict;

		// The engine's record of a texture, as its loader (+101F230) and its destroy (+100F190) read it.
		struct Record
		{
			IUnknown*     texture;  // 00
			IUnknown*     second;   // 08: an unordered view, made by +100F570 and few others; else null
			IUnknown*     view;     // 10
			std::uint64_t sizes;    // 18
			std::uint32_t users;    // 20
			std::uint32_t pad;      // 24
		};
		static_assert(sizeof(Record) == 0x28);

		constexpr std::size_t JUMP_SIZE = 5;

		Verdict                             state = Verdict::kWaiting;  // the main thread's
		std::uintptr_t                      entry = 0;
		std::array<std::uint8_t, JUMP_SIZE> ours{};
		std::optional<std::uint64_t>        marked;
		std::atomic<std::uint64_t>          freed = 0;
		std::atomic<std::uint64_t>          held = 0;

		// In place of +100F190: a user less; the last one frees the texture. Called on whatever thread lets go of it.
		void Destroy(void*, Record* a_record)
		{
			if (!TextureReleaseRules::WasLast(std::atomic_ref{ a_record->users }.fetch_sub(1))) {
				return;
			}
			ActionLog::Often("free a texture", 0u);
			held.fetch_add(TextureReleaseRules::ReleaseEach(a_record->texture, a_record->second, a_record->view), std::memory_order_relaxed);
			freed.fetch_add(1, std::memory_order_relaxed);
			RE::free(a_record);  // the engine's own heap, as +100F190 ends (+10BA70)
		}

		// The graphics memory (on the card itself) this process uses, in MB: Windows' own count, by the game's own device.
		std::optional<std::uint64_t> CardMemory()
		{
			const auto device = reinterpret_cast<IUnknown*>(RE::BSGraphics::Renderer::GetDevice());
			if (!device) {
				return std::nullopt;
			}
			std::optional<std::uint64_t> answer;
			IDXGIDevice*                 dxgi = nullptr;
			IDXGIAdapter*                adapter = nullptr;
			IDXGIAdapter3*               card = nullptr;
			if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) &&
				SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
				SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&card)))) {
				DXGI_QUERY_VIDEO_MEMORY_INFO info{};
				if (SUCCEEDED(card->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
					answer = info.CurrentUsage / (1024 * 1024);
				}
			}
			for (IUnknown* const object : { static_cast<IUnknown*>(card), static_cast<IUnknown*>(adapter), static_cast<IUnknown*>(dxgi) }) {
				if (object) {
					object->Release();
				}
			}
			return answer;
		}
	}

	void Install(bool a_on, bool a_testedGame)
	{
		if (state != Verdict::kWaiting) {
			return;
		}
		const bool theirs = ::GetModuleHandleW(TextureReleaseRules::THEIR_PLUGIN) != nullptr;
		state = TextureReleaseRules::Judge(a_on, a_testedGame, theirs, [] {
			entry = REL::RelocationID(75527, 77322).address();  // +100F190; SE +D6EC70, which has no fault and is never asked for
			return std::span{ reinterpret_cast<const std::uint8_t*>(entry), TextureReleaseRules::CODE_SIZE };
		});
		switch (state) {
		case Verdict::kOff:
			logs::info("Textures: the fix for the game's texture leak is off (bFixTextureLeak)");
			return;
		case Verdict::kOtherGame:
			logs::info("Textures: the fix for the game's texture leak is for 1.7.104 only: not used in this version");
			return;
		case Verdict::kTheirs:
			logs::info("Textures: DwemerEngineer's GOG-Leak-Fix is loaded and fixes the game's texture leak: ours stays off");
			return;
		case Verdict::kTheirsIdle:
			logs::warn("Textures: DwemerEngineer's GOG-Leak-Fix is loaded, but the game's texture destroy is unchanged: the leak is not fixed (ours stays off while that plugin is there)");
			return;
		case Verdict::kOtherCode:
			logs::warn("Textures: the game's texture destroy is already changed (by another mod?): left alone, ours stays off");
			return;
		default:
			break;
		}
		SKSE::GetTrampoline().write_branch<JUMP_SIZE>(entry, &Destroy);
		std::memcpy(ours.data(), reinterpret_cast<const void*>(entry), ours.size());
		logs::info("Textures: the game's texture leak is fixed (the fix is DwemerEngineer's, from GOG-Leak-Fix)");
	}

	void LookAgain()
	{
		if (state == Verdict::kFix && std::memcmp(ours.data(), reinterpret_cast<const void*>(entry), ours.size()) != 0) {
			state = Verdict::kTakenOver;
			logs::warn("Textures: another mod changed the game's texture destroy after our fix for its leak: ours runs only if that mod calls on");
		}
	}

	std::string Command(std::string_view a_args)
	{
		LookAgain();
		const auto now = CardMemory();
		if (a_args == "mark") {
			marked = now;
		} else if (!a_args.empty()) {
			return "error: usage: textures [mark]";
		}
		return std::format("fix={} freed={} held={} cardMB={} grewMB={}", TextureReleaseRules::Word(state), freed.load(), held.load(),
			now ? std::to_string(*now) : "none", now && marked ? std::to_string(static_cast<std::int64_t>(*now) - static_cast<std::int64_t>(*marked)) : "none");
	}
}
