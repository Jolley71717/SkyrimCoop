#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

// Who follows whom, for friendly fire (docs/DESIGN.md, "Combat"): when a game says its player's companions, and how long
// a friend's are believed. The game's side is src/game/Allies.cpp; no game here: tests/DamageTests.cpp.
namespace AllyRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// All of them are said at each change, and again this often while there are any (a joiner hears them by it).
	inline constexpr auto SAY_EVERY = 5s;
	// A friend's not said again for this long are forgotten (their game left).
	inline constexpr auto BELIEVED = 20s;

	template <class Key>
	class Saying
	{
	public:
		[[nodiscard]] bool Due(const std::set<Key>& a_now, Clock::time_point a_at)
		{
			if (a_now == said && (a_now.empty() || (saidAt && a_at - *saidAt < SAY_EVERY))) {
				return false;
			}
			said = a_now;
			saidAt = a_at;
			return true;
		}

		void Clear()
		{
			said.clear();
			saidAt.reset();
		}

	private:
		std::set<Key>                    said;
		std::optional<Clock::time_point> saidAt;
	};

	template <class Key>
	class Friends
	{
	public:
		void Heard(std::uint32_t a_player, std::vector<Key> a_npcs, Clock::time_point a_at) { theirs[a_player] = { std::move(a_npcs), a_at }; }

		// Every friend's companion believed now, with its player.
		[[nodiscard]] std::vector<std::pair<std::uint32_t, Key>> Now(Clock::time_point a_at)
		{
			std::erase_if(theirs, [&](const auto& a_one) { return a_at - a_one.second.second >= BELIEVED; });
			std::vector<std::pair<std::uint32_t, Key>> out;
			for (const auto& [player, said] : theirs) {
				for (const auto& npc : said.first) {
					out.emplace_back(player, npc);
				}
			}
			return out;
		}

		void Clear() { theirs.clear(); }

	private:
		std::map<std::uint32_t, std::pair<std::vector<Key>, Clock::time_point>> theirs;
	};

	// A friend's companion as this game shows it: its actor here, whose it is, and that friend's stand-in (its handle; 0 while
	// none is placed here).
	struct Companion
	{
		std::uint32_t actor = 0;
		std::uint32_t player = 0;
		std::uint32_t standIn = 0;

		bool operator==(const Companion&) const = default;
	};

	// The friends' companions here, for the engine's own questions about who is whose enemy, which it asks very often and on
	// any thread. An actor that is none is told by one read, two while there are any (MayHold): no lock, no allocation, and
	// no walk but for one of them, or for an id that ends as one of theirs does. One writer, the main thread; one of them
	// before and after an Assign is never missing in between.
	template <std::size_t N>
	class Companions
	{
	public:
		[[nodiscard]] bool Any() const noexcept { return any.load(std::memory_order_acquire); }

		[[nodiscard]] bool MayHold(std::uint32_t a_actor) const noexcept
		{
			return Any() && (marks[a_actor / 64 % WORDS].load(std::memory_order_acquire) >> (a_actor % 64) & 1) != 0;
		}

		[[nodiscard]] std::optional<Companion> Of(std::uint32_t a_actor) const noexcept
		{
			if (a_actor == 0 || !MayHold(a_actor)) {
				return std::nullopt;
			}
			for (const auto& slot : slots) {
				if (slot.actor.load(std::memory_order_acquire) != a_actor) {
					continue;
				}
				const Companion out{ a_actor, slot.player.load(std::memory_order_acquire), slot.standIn.load(std::memory_order_acquire) };
				if (slot.actor.load(std::memory_order_acquire) == a_actor) {
					return out;  // (written anew meanwhile: another one's, so none here)
				}
			}
			return std::nullopt;
		}

		// They become a_all (one with no actor, and a repeat, left out). False when more than N were given.
		bool Assign(std::span<const Companion> a_all) noexcept
		{
			std::array<std::uint64_t, WORDS> wanted{};
			for (const auto& one : a_all) {
				if (one.actor != 0) {
					wanted[one.actor / 64 % WORDS] |= std::uint64_t{ 1 } << (one.actor % 64);
				}
			}
			for (std::size_t i = 0; i < WORDS; ++i) {
				marks[i].fetch_or(wanted[i], std::memory_order_release);
			}
			const auto in = [&](std::uint32_t a_actor) {
				for (const auto& one : a_all) {
					if (one.actor == a_actor) {
						return true;
					}
				}
				return false;
			};
			for (auto& slot : slots) {
				if (const auto id = slot.actor.load(std::memory_order_relaxed); id != 0 && !in(id)) {
					slot.actor.store(0, std::memory_order_release);
				}
			}
			bool fits = true;
			bool some = false;
			for (const auto& one : a_all) {
				if (one.actor == 0) {
					continue;
				}
				Slot* at = nullptr;
				for (auto& slot : slots) {
					const auto id = slot.actor.load(std::memory_order_relaxed);
					if (id == one.actor) {
						at = &slot;
						break;
					}
					if (id == 0 && !at) {
						at = &slot;
					}
				}
				if (!at) {
					fits = false;
					continue;
				}
				at->player.store(one.player, std::memory_order_release);
				at->standIn.store(one.standIn, std::memory_order_release);
				at->actor.store(one.actor, std::memory_order_release);
				some = true;
			}
			any.store(some, std::memory_order_release);
			for (std::size_t i = 0; i < WORDS; ++i) {
				marks[i].store(wanted[i], std::memory_order_release);
			}
			return fits;
		}

	private:
		static constexpr std::size_t WORDS = 16;  // 1024 marks, by an id's last ten bits: those made as the game runs follow each other
		struct Slot
		{
			std::atomic<std::uint32_t> actor{ 0 };
			std::atomic<std::uint32_t> player{ 0 };
			std::atomic<std::uint32_t> standIn{ 0 };
		};
		std::atomic<bool>                             any{ false };
		std::array<std::atomic<std::uint64_t>, WORDS> marks{};
		std::array<Slot, N>                           slots{};
	};

	// Whom a friend's companion struck here lately, for the engine's asking whether one may fight back. In its own game the
	// companion's fight says so (+68C170); its copy here is in none, its AI is off. Any thread, no lock, no allocation. The
	// oldest makes room: a fight that began needs this no more (its combat group has the target).
	template <std::size_t N>
	class Struck
	{
	public:
		static constexpr auto FOR = 10s;

		// a_handle: the struck one's handle, for its comrades to be told by (LatelyBy); 0: none of them is asked about it.
		void Note(std::uint32_t a_victim, std::uint32_t a_by, Clock::time_point a_now, std::uint32_t a_handle = 0) noexcept
		{
			if (a_victim == 0 || a_by == 0) {
				return;
			}
			const auto  pair = Pair(a_victim, a_by);
			Slot*       at = &slots[0];
			for (auto& slot : slots) {
				if (slot.pair.load(std::memory_order_acquire) == pair) {
					at = &slot;
					break;
				}
				if (slot.when.load(std::memory_order_relaxed) < at->when.load(std::memory_order_relaxed)) {
					at = &slot;
				}
			}
			at->when.store(Ticks(a_now), std::memory_order_release);
			at->handle.store(a_handle, std::memory_order_release);  // anew each time: it may have changed hands since
			at->pair.store(pair, std::memory_order_release);
		}

		[[nodiscard]] bool Lately(std::uint32_t a_victim, std::uint32_t a_by, Clock::time_point a_now) const noexcept
		{
			const auto pair = Pair(a_victim, a_by);
			for (const auto& slot : slots) {
				if (slot.pair.load(std::memory_order_acquire) == pair) {
					return Ticks(a_now) - slot.when.load(std::memory_order_acquire) < Ticks(Clock::time_point{ FOR });
				}
			}
			return false;
		}

		// Whether a_by lately struck one a_comrade(id, handle) says yes to, of those noted with a handle: the struck one's
		// comrades are asked too, for a combat group takes a target only if each of its members may attack it (+818D90, SE
		// +76A720), and one who joins is asked of each target (+818F00, SE +76A890).
		template <class Comrade>
		[[nodiscard]] bool LatelyBy(std::uint32_t a_by, Clock::time_point a_now, Comrade&& a_comrade) const
		{
			return std::ranges::any_of(slots, [&](const Slot& a_slot) {
				const auto pair = a_slot.pair.load(std::memory_order_acquire);
				const auto handle = a_slot.handle.load(std::memory_order_acquire);
				return pair != 0 && static_cast<std::uint32_t>(pair) == a_by && handle != 0 &&
				       Ticks(a_now) - a_slot.when.load(std::memory_order_acquire) < Ticks(Clock::time_point{ FOR }) && a_comrade(static_cast<std::uint32_t>(pair >> 32), handle);
			});
		}

		void Clear() noexcept
		{
			for (auto& slot : slots) {
				slot.pair.store(0, std::memory_order_release);
				slot.when.store(0, std::memory_order_release);
				slot.handle.store(0, std::memory_order_release);
			}
		}

	private:
		[[nodiscard]] static constexpr std::uint64_t Pair(std::uint32_t a_victim, std::uint32_t a_by) { return std::uint64_t{ a_victim } << 32 | a_by; }
		[[nodiscard]] static constexpr std::int64_t  Ticks(Clock::time_point a_at) { return a_at.time_since_epoch().count(); }
		struct Slot
		{
			std::atomic<std::uint64_t> pair{ 0 };
			std::atomic<std::int64_t>  when{ 0 };
			std::atomic<std::uint32_t> handle{ 0 };
		};
		std::array<Slot, N> slots{};
	};
}
