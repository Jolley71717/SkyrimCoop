#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>

// What the hook on the game's head building needs and no game does (src/game/FaceHook.h; tests/FaceHeadsTests.cpp), after
// F4Multiplayer's src/game/FaceHeads.h.
namespace FaceHeads
{
	// A call of the game's code to hook: where it goes now (0: it is no call), and whether that is the function it should
	// call, or a plugin's code that was put in its place and is called after ours (HookTarget::JudgeCall).
	struct Site
	{
		std::uintptr_t target = 0;
		bool           good = false;
	};

	// All the calls or none: with one of them missed a head would be painted when it is built and lose it when a part is
	// changed, or the other way about.
	[[nodiscard]] inline bool HookThem(std::span<const Site> a_sites)
	{
		return !a_sites.empty() && std::ranges::all_of(a_sites, [](const Site& a_site) { return a_site.good && a_site.target != 0; });
	}

	// The layers of each copy that stands for a friend's face. Written on the main thread; read wherever the game builds a
	// head, its loading threads too. A reader holds what it found for as long as it wants it, whatever is written meanwhile.
	// A copy is known by its address and its form id: after a load the address may be another NPC's.
	template <class T>
	class Copies
	{
	public:
		using Shared = std::shared_ptr<const T>;

		void Set(const void* a_copy, std::uint32_t a_formId, T a_what)
		{
			auto       held = std::make_shared<const T>(std::move(a_what));
			const auto l = std::scoped_lock{ lock };
			copies.insert_or_assign(a_copy, Entry{ a_formId, std::move(held) });
		}

		void Clear()
		{
			const auto l = std::scoped_lock{ lock };
			copies.clear();
		}

		[[nodiscard]] Shared Find(const void* a_copy, std::uint32_t a_formId) const
		{
			const auto l = std::scoped_lock{ lock };
			const auto it = copies.find(a_copy);
			return it != copies.end() && it->second.formId == a_formId ? it->second.held : nullptr;
		}

		[[nodiscard]] std::size_t Size() const
		{
			const auto l = std::scoped_lock{ lock };
			return copies.size();
		}

	private:
		struct Entry
		{
			std::uint32_t formId = 0;
			Shared        held;
		};
		mutable std::mutex                     lock;
		std::unordered_map<const void*, Entry> copies;
	};
}
