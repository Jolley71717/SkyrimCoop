#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <source_location>
#include <string_view>

// The last things the mod did to the engine (a reference disabled, a thing given, a spell cast), with the thread, the time
// and the line of code, for the report of a crash or of the memory guard (docs/DESIGN.md, "The memory guard"). For test
// runs: off for players, when a call costs one look at a flag. Rings of a fixed size, no lock and no memory taken, so any
// thread may write and the crash report may read. What happens many times a second (a stand-in moved, an animation event)
// has a ring of its own and never pushes the rest out.
namespace ActionLog
{
	struct Entry
	{
		std::uint64_t number = 0;  // 1 for the first ever
		std::uint32_t at = 0;      // milliseconds, by the ring's clock
		std::uint32_t thread = 0;
		std::uint32_t form = 0;    // whom it was done to; 0: none
		std::uint32_t line = 0;
		const char*   what = nullptr;  // both of the program itself, never freed
		const char*   file = nullptr;
	};

	template <std::size_t N>
	class Ring
	{
	public:
		void Add(const Entry& a_entry)
		{
			const auto number = next.fetch_add(1, std::memory_order_relaxed) + 1;
			auto&      slot = slots[(number - 1) % N];
			slot.number.store(0, std::memory_order_release);  // half written: not read
			slot.at.store(a_entry.at, std::memory_order_relaxed);
			slot.thread.store(a_entry.thread, std::memory_order_relaxed);
			slot.form.store(a_entry.form, std::memory_order_relaxed);
			slot.line.store(a_entry.line, std::memory_order_relaxed);
			slot.what.store(a_entry.what, std::memory_order_relaxed);
			slot.file.store(a_entry.file, std::memory_order_relaxed);
			slot.number.store(number, std::memory_order_release);
		}

		// The last a_most, oldest first, each to a_visit. One written over meanwhile is left out.
		template <class Visit>
		void Last(std::size_t a_most, Visit&& a_visit) const
		{
			const auto end = next.load(std::memory_order_acquire);
			const auto count = (std::min)({ static_cast<std::uint64_t>(a_most), static_cast<std::uint64_t>(N), end });
			for (auto number = end - count + 1; number <= end; ++number) {
				const auto& slot = slots[(number - 1) % N];
				if (slot.number.load(std::memory_order_acquire) != number) {
					continue;
				}
				const Entry entry{ number, slot.at.load(std::memory_order_relaxed), slot.thread.load(std::memory_order_relaxed), slot.form.load(std::memory_order_relaxed),
					slot.line.load(std::memory_order_relaxed), slot.what.load(std::memory_order_relaxed), slot.file.load(std::memory_order_relaxed) };
				std::atomic_thread_fence(std::memory_order_acquire);
				if (slot.number.load(std::memory_order_relaxed) == number) {
					a_visit(entry);
				}
			}
		}

		[[nodiscard]] std::uint64_t Count() const { return next.load(std::memory_order_relaxed); }

	private:
		struct Slot
		{
			std::atomic<std::uint64_t> number{ 0 };
			std::atomic<std::uint32_t> at{ 0 };
			std::atomic<std::uint32_t> thread{ 0 };
			std::atomic<std::uint32_t> form{ 0 };
			std::atomic<std::uint32_t> line{ 0 };
			std::atomic<const char*>   what{ nullptr };
			std::atomic<const char*>   file{ nullptr };
		};

		std::atomic<std::uint64_t> next{ 0 };
		std::array<Slot, N>        slots{};
	};

	inline constinit Ring<4096>        actions;
	inline constinit Ring<1024>        often;
	inline constinit std::atomic<bool> on{ false };
	// The clock and the thread's number, set with `on` (game/MemoryGuard.cpp), so this header needs neither.
	inline constinit std::atomic<std::uint32_t (*)()> clock{ nullptr };
	inline constinit std::atomic<std::uint32_t (*)()> thread{ nullptr };

	namespace detail
	{
		template <std::size_t N>
		void Note(Ring<N>& a_ring, const char* a_what, std::uint32_t a_form, const std::source_location& a_where)
		{
			const auto time = clock.load(std::memory_order_relaxed);
			const auto who = thread.load(std::memory_order_relaxed);
			a_ring.Add({ .at = time ? time() : 0, .thread = who ? who() : 0, .form = a_form, .line = a_where.line(), .what = a_what, .file = a_where.file_name() });
		}

		template <class T>
		std::uint32_t FormOf(const T& a_form)
		{
			if constexpr (requires { a_form.GetFormID(); }) {
				return a_form.GetFormID();
			} else if constexpr (requires { a_form->GetFormID(); }) {
				return a_form ? a_form->GetFormID() : 0;
			} else {
				return static_cast<std::uint32_t>(a_form);
			}
		}
	}

	// About to do a_what (a literal) to a_form, a form or its id.
	template <class T>
	void Did(const char* a_what, const T& a_form, const std::source_location& a_where = std::source_location::current())
	{
		if (on.load(std::memory_order_relaxed)) {
			detail::Note(actions, a_what, detail::FormOf(a_form), a_where);
		}
	}

	// The same for what is done many times a second.
	template <class T>
	void Often(const char* a_what, const T& a_form, const std::source_location& a_where = std::source_location::current())
	{
		if (on.load(std::memory_order_relaxed)) {
			detail::Note(often, a_what, detail::FormOf(a_form), a_where);
		}
	}

	// One entry as a line of a report: "123 ms before, thread 4: disable 0001A2B3 (DropSync.cpp:465)".
	template <class Text>
	void Append(Text& a_text, const Entry& a_entry, std::uint32_t a_now)
	{
		a_text.Append("  ");
		a_text.AppendDec(a_now - a_entry.at);
		a_text.Append(" ms before, thread ");
		a_text.AppendDec(a_entry.thread);
		a_text.Append(": ");
		a_text.Append(a_entry.what ? std::string_view{ a_entry.what } : std::string_view{ "?" });
		if (a_entry.form != 0) {
			a_text.Append(" ");
			a_text.AppendHex(a_entry.form);
		}
		const std::string_view file = a_entry.file ? a_entry.file : "?";
		const auto             slash = file.find_last_of("/\\");
		a_text.Append(" (");
		a_text.Append(slash == std::string_view::npos ? file : file.substr(slash + 1));
		a_text.Append(":");
		a_text.AppendDec(a_entry.line);
		a_text.Append(")\n");
	}
}
