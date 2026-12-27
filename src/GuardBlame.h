#pragma once

#include "PoolRules.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Which of the memory guard's findings is another plugin's own affair, so that it is said and counted but fails no lane and
// no soak (docs/DESIGN.md, "The memory guard"). By what was seen of the block alone, never by a plugin's name. Whatever is
// missing or unclear leaves the finding an error. Nothing here touches the game or Windows, so it is unit tested.
namespace GuardBlame
{
	struct Seen
	{
		PoolRules::Finding                what = PoolRules::Finding::kNone;
		bool                              closing = false;    // found after the game's quit began
		bool                              released = false;   // all that changed is a count, released once too often (PoolGuard::Report)
		bool                              plugins = false;    // the nearest caller of both is a file of SKSE's plugins folder (OfPlugins)
		bool                              reference = false;  // a reference is known at the block, so the mod may have acted on it
		std::uint32_t                     madeThread = 0;     // 0: not known
		std::uint32_t                     freedThread = 0;
		std::span<const std::string_view> made;  // the modules of its maker's callers, nearest first; "" for no module
		std::span<const std::string_view> freed;
	};

	[[nodiscard]] constexpr bool Same(std::string_view a_one, std::string_view a_other)
	{
		constexpr auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
		return std::ranges::equal(a_one, a_other, {}, low, low);
	}

	// The C and C++ runtimes' own modules: they make and free for whoever called them.
	[[nodiscard]] constexpr bool Runtime(std::string_view a_module)
	{
		constexpr std::string_view NAMES[] = { "ucrtbase.dll", "msvcrt.dll", "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll" };
		return std::ranges::any_of(NAMES, [&](std::string_view a_name) { return Same(a_module, a_name); });
	}

	// The nearest caller outside the game (its allocator is in there) and the runtimes, by its place. None: no other, or one of
	// no module stands before it.
	[[nodiscard]] constexpr std::optional<std::size_t> NearestAt(std::span<const std::string_view> a_callers, std::string_view a_game)
	{
		for (std::size_t i = 0; i < a_callers.size(); ++i) {
			if (!Same(a_callers[i], a_game) && !Runtime(a_callers[i])) {
				return a_callers[i].empty() ? std::nullopt : std::optional{ i };
			}
		}
		return std::nullopt;
	}
	[[nodiscard]] constexpr std::optional<std::string_view> Nearest(std::span<const std::string_view> a_callers, std::string_view a_game)
	{
		const auto at = NearestAt(a_callers, a_game);
		return at ? std::optional{ a_callers[*at] } : std::nullopt;
	}

	// Whether a module's file lies in SKSE's plugins folder, wherever a mod manager keeps that: so it is neither the game, SKSE nor
	// Windows.
	[[nodiscard]] constexpr bool OfPlugins(std::wstring_view a_path)
	{
		constexpr std::wstring_view FOLDER = L"\\skse\\plugins";
		const auto                  slash = a_path.find_last_of(L'\\');
		if (slash == std::wstring_view::npos || slash < FOLDER.size()) {
			return false;
		}
		constexpr auto low = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c; };
		return std::ranges::equal(a_path.substr(slash - FOLDER.size(), FOLDER.size()), FOLDER, {}, low, low);
	}

	// The plugin that made and freed a block written to after its free, with nobody else in it: neither us nor a reference of the
	// game's.
	[[nodiscard]] constexpr std::optional<std::string_view> Owner(const Seen& a_seen, std::string_view a_game, std::string_view a_ours)
	{
		const auto ours = [&](std::string_view a_module) { return Same(a_module, a_ours); };
		if (a_seen.what != PoolRules::Finding::kWrittenAfterFree || a_seen.reference || a_game.empty() || a_ours.empty()) {
			return std::nullopt;
		}
		if (a_seen.madeThread == 0 || a_seen.madeThread != a_seen.freedThread) {
			return std::nullopt;
		}
		if (std::ranges::any_of(a_seen.made, ours) || std::ranges::any_of(a_seen.freed, ours)) {
			return std::nullopt;
		}
		const auto made = Nearest(a_seen.made, a_game);
		const auto freed = Nearest(a_seen.freed, a_game);
		return made && freed && Same(*made, *freed) ? made : std::nullopt;
	}

	struct Verdict
	{
		std::string_view module;            // the plugin's whose own affair it is
		bool             released = false;  // by the shape of the write, at any time; else as the game closed
	};

	// Whose own affair it is; none: an error. a_game and a_ours: the names of the game's module and of ours.
	// At any time, one shape: a plugin's own counted thing, made and freed by it on one thread, that is let go of once more after
	// its free, every caller of both known. As the game closes: any write to what one plugin made and freed.
	[[nodiscard]] constexpr std::optional<Verdict> Other(const Seen& a_seen, std::string_view a_game, std::string_view a_ours)
	{
		const auto owner = Owner(a_seen, a_game, a_ours);
		if (!owner) {
			return std::nullopt;
		}
		const auto unknown = [](std::string_view a_module) { return a_module.empty(); };
		if (a_seen.released && a_seen.plugins && std::ranges::none_of(a_seen.made, unknown) && std::ranges::none_of(a_seen.freed, unknown)) {
			return Verdict{ *owner, true };
		}
		return a_seen.closing ? std::optional{ Verdict{ *owner, false } } : std::nullopt;
	}

	// How many of each plugin there were. The first few are written out, so many of one kind leave the log and its limits alone.
	class Book
	{
	public:
		static constexpr std::uint64_t WHOLE = 3;

		std::uint64_t Add(std::string_view a_module)
		{
			const std::scoped_lock l{ lock };
			const auto             it = std::ranges::find_if(plugins, [&](const Plugin& a_plugin) { return Same(a_plugin.module, a_module); });
			return ++(it != plugins.end() ? *it : plugins.emplace_back(std::string{ a_module })).count;
		}
		// Whether the count is said at this one: as the writing out ends, and then ever more seldom.
		[[nodiscard]] static constexpr bool Counted(std::uint64_t a_number)
		{
			if (a_number == WHOLE + 1) {
				return true;
			}
			while (a_number >= 10 && a_number % 10 == 0) {
				a_number /= 10;
			}
			return a_number == 1;
		}
		[[nodiscard]] std::uint64_t All() const
		{
			const std::scoped_lock l{ lock };
			std::uint64_t          all = 0;
			for (const auto& plugin : plugins) {
				all += plugin.count;
			}
			return all;
		}
		// "a.dll:3,b.dll:1"; "none".
		[[nodiscard]] std::string Names() const
		{
			const std::scoped_lock l{ lock };
			std::string            names;
			for (const auto& plugin : plugins) {
				names += (names.empty() ? "" : ",") + plugin.module + ":" + std::to_string(plugin.count);
			}
			std::ranges::replace(names, ' ', '_');  // one word of memguard's line
			return names.empty() ? "none" : names;
		}

	private:
		struct Plugin
		{
			std::string   module;
			std::uint64_t count = 0;
		};
		mutable std::mutex  lock;
		std::vector<Plugin> plugins;
	};
}
