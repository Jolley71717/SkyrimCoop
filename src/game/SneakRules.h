#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// Sneaking as two (docs/DESIGN.md, "Sneaking as two"): every NPC notices each player by that player's own sneaking,
// whoever's game runs the NPC, and a sneak attack counts for the player the real NPC has not noticed. The game's own
// formula stays; only what it reads of a friend's stand-in, and what our own player's sneak attack is told of a copy,
// comes from the game that knows. The game's side is src/game/Sneaking.cpp. No game here: tests/SneakTests.cpp.
//
// What the engine's detection job reads is ready in fixed tables of atomics (Friends, Sights): no lock, no memory taken,
// no form looked up. They are written on the main thread alone.
namespace SneakRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto LOOK_EVERY = 250ms;  // our own player, and the NPCs we run near a friend who sneaks
	inline constexpr auto SAY_AGAIN = 2000ms;  // a word on an NPC that has not changed, so one that is not said again is over
	inline constexpr auto KEEP = 5000ms;       // how long a runner's word holds
	inline constexpr int  WORTH_LEVEL = 10;    // a level this much another is said at once (the eye opens by it)
	// The engine's answer when it has nothing worked out (+6A2520), and also for an NPC too far off to notice anybody: only
	// after so many in a row is it the second.
	inline constexpr int NO_LEVEL = -1000;
	inline constexpr int SURE_AFTER = 3;

	// ---- our own player, said to the others ----

	// Whether a player's numbers changed enough to be said: by less, no NPC notices them any differently.
	[[nodiscard]] inline bool Worth(const Protocol::SneakSelf& a_was, const Protocol::SneakSelf& a_now)
	{
		const auto moved = [](float a_a, float a_b, float a_by) { return std::fabs(a_a - a_b) >= a_by; };
		return a_was.flags != a_now.flags || moved(a_was.skill, a_now.skill, 0.5f) || moved(a_was.noise, a_now.noise, 0.02f) ||
		       moved(a_was.weight, a_now.weight, 0.5f) || moved(a_was.light, a_now.light, 3.0f) || moved(a_was.lightTimes, a_now.lightTimes, 0.01f) ||
		       moved(a_was.lightPlus, a_now.lightPlus, 0.5f) || moved(a_was.moving, a_now.moving, 0.01f);
	}

	// A number as it may be said: one the game has as none is a_else.
	[[nodiscard]] inline float Sound(float a_v, float a_else)
	{
		return std::isfinite(a_v) ? std::clamp(a_v, -Protocol::SneakSelf::MOST, Protocol::SneakSelf::MOST) : a_else;
	}

	class SelfTeller
	{
	public:
		[[nodiscard]] bool Due(Clock::time_point a_now)
		{
			if (a_now < next) {
				return false;
			}
			next = a_now + LOOK_EVERY;
			return true;
		}
		// Whether to say it: the first, and each change worth it.
		[[nodiscard]] bool Say(const Protocol::SneakSelf& a_self)
		{
			if (said && !Worth(*said, a_self)) {
				return false;
			}
			said = a_self;
			return true;
		}
		void Clear() { *this = {}; }

	private:
		Clock::time_point                  next{};
		std::optional<Protocol::SneakSelf> said;
	};

	// ---- the engine's formula, asked of a friend's stand-in ----

	// What the formula is given of the one who may be noticed (+41CD90, ID 26365; SE +3BC410, ID 25812).
	struct Asked
	{
		float skill = 0;
		int   light = 0;    // less the observer's surroundings, perks of the stand-in reckoned in (it has none)
		int   blind = 0;    // of the observer: what is seen moving counts by 100 less this
		bool  unseen = false;
		float weight = 0;
		bool  moving = false;
		bool  sneaking = false;
		float noise = 0;
		bool  running = false;
		bool operator==(const Asked&) const = default;
	};

	// The same with the friend's own numbers. Their perks were reckoned in their own game, where the perks' conditions hold.
	// Whether they move and run is theirs too: the engine reads both off the stand-in's movement controller (+6AEFA0, ID
	// 37953; SE +608B30, ID 36928, and +6742A0, ID 37234; SE +5D1190, ID 36252), whose AI goes nowhere: always standing
	// still, and without moving the formula has no sound of theirs at all, however loud or heavy they are.
	// moving has no place of its own among the arguments: the formula takes it times (100 - blind) / 100, so it goes there.
	[[nodiscard]] inline Asked Theirs(const Protocol::SneakSelf& a_self, Asked a_asked)
	{
		a_asked.skill = a_self.skill;
		a_asked.light = static_cast<int>(std::lround(std::clamp(static_cast<float>(a_asked.light) * a_self.lightTimes + a_self.lightPlus, -10000.0f, 10000.0f)));
		if (a_self.moving != 1.0f) {
			a_asked.blind = 100 - static_cast<int>(std::lround(std::clamp(static_cast<float>(100 - a_asked.blind) * a_self.moving, -10000.0f, 10000.0f)));
		}
		a_asked.unseen = (a_self.flags & Protocol::SneakSelf::kUnseen) != 0;
		a_asked.weight = a_self.weight;
		a_asked.noise = a_self.noise;
		a_asked.moving = (a_self.flags & Protocol::SneakSelf::kMoving) != 0;
		a_asked.running = (a_self.flags & Protocol::SneakSelf::kRunning) != 0;
		if ((a_self.flags & Protocol::SneakSelf::kLightFoot) != 0) {
			a_asked.running = false;  // as the engine does for entry point 0F (+6A33B0)
			if (a_asked.sneaking) {
				a_asked.moving = false;
			}
		}
		return a_asked;
	}

	// The same while their states come (a_goesOn: StateBuffer has them not held). Once those stop the stand-in stands where
	// it is, and is heard as one who stands: a last word of a run does not go on for good.
	[[nodiscard]] inline Protocol::SneakSelf WhileComing(Protocol::SneakSelf a_self, bool a_goesOn)
	{
		if (!a_goesOn) {
			a_self.flags &= static_cast<std::uint8_t>(~(Protocol::SneakSelf::kMoving | Protocol::SneakSelf::kRunning));
		}
		return a_self;
	}

	// The friends' numbers by their stand-ins, for the engine's job. One writer; a reader that meets a write tries again a
	// few times and then has none, which is the engine's own answer once.
	class Friends
	{
	public:
		static constexpr std::size_t MOST = Protocol::MAX_PLAYERS;

		struct Entry
		{
			std::uint32_t       id = 0;               // the stand-in's form
			const void*         process = nullptr;    // and its process, never followed
			Protocol::SneakSelf self;
		};

		// The table becomes a_entries (at most MOST).
		void Assign(std::span<const Entry> a_entries) noexcept
		{
			for (std::size_t i = 0; i < slots.size(); ++i) {
				slots[i].Write(i < a_entries.size() ? a_entries[i] : Entry{});
			}
		}
		[[nodiscard]] std::optional<Protocol::SneakSelf> Of(std::uint32_t a_id) const noexcept
		{
			return Find([&](const Entry& a_entry) { return a_id != 0 && a_entry.id == a_id; });
		}
		[[nodiscard]] std::optional<Protocol::SneakSelf> OfProcess(const void* a_process) const noexcept
		{
			return Find([&](const Entry& a_entry) { return a_process && a_entry.process == a_process; });
		}

	private:
		struct Slot
		{
			std::atomic<std::uint32_t>        turn{ 0 };  // odd: being written
			std::atomic<std::uint32_t>        id{ 0 };
			std::atomic<const void*>          process{ nullptr };
			std::array<std::atomic<float>, 7> numbers{};
			std::atomic<std::uint8_t>         flags{ 0 };

			void Write(const Entry& a_entry) noexcept
			{
				const auto was = turn.load(std::memory_order_relaxed);
				turn.store(was + 1, std::memory_order_relaxed);
				std::atomic_thread_fence(std::memory_order_release);
				id.store(a_entry.id, std::memory_order_relaxed);
				process.store(a_entry.process, std::memory_order_relaxed);
				const auto& s = a_entry.self;
				const std::array<float, 7> from{ s.skill, s.noise, s.weight, s.light, s.lightTimes, s.lightPlus, s.moving };
				for (std::size_t i = 0; i < from.size(); ++i) {
					numbers[i].store(from[i], std::memory_order_relaxed);
				}
				flags.store(s.flags, std::memory_order_relaxed);
				turn.store(was + 2, std::memory_order_release);
			}

			[[nodiscard]] std::optional<Entry> Read() const noexcept
			{
				for (int tries = 0; tries < 4; ++tries) {
					const auto before = turn.load(std::memory_order_acquire);
					Entry      out;
					out.id = id.load(std::memory_order_relaxed);
					out.process = process.load(std::memory_order_relaxed);
					auto& s = out.self;
					const std::array<float*, 7> to{ &s.skill, &s.noise, &s.weight, &s.light, &s.lightTimes, &s.lightPlus, &s.moving };
					for (std::size_t i = 0; i < to.size(); ++i) {
						*to[i] = numbers[i].load(std::memory_order_relaxed);
					}
					s.flags = flags.load(std::memory_order_relaxed);
					std::atomic_thread_fence(std::memory_order_acquire);
					if ((before & 1) == 0 && turn.load(std::memory_order_relaxed) == before) {
						return out;
					}
				}
				return std::nullopt;
			}
		};

		template <class Is>
		[[nodiscard]] std::optional<Protocol::SneakSelf> Find(Is a_is) const noexcept
		{
			for (const auto& slot : slots) {
				if (const auto entry = slot.Read(); entry && a_is(*entry)) {
					return entry->self;
				}
			}
			return std::nullopt;
		}

		std::array<Slot, MOST> slots;
	};

	// ---- the runner: what an NPC of ours has noticed of a friend who sneaks ----

	class Watch
	{
	public:
		// a_level: the engine's answer now. The level to say, or none: nothing sure yet, or nothing new.
		[[nodiscard]] std::optional<std::int8_t> Look(std::uint32_t a_player, const Protocol::NpcKey& a_key, int a_level, Clock::time_point a_now)
		{
			auto& one = seen[{ a_player, a_key }];
			one.looked = a_now;
			one.nones = a_level == NO_LEVEL ? one.nones + 1 : 0;
			if (a_level == NO_LEVEL && one.nones < SURE_AFTER) {
				return std::nullopt;
			}
			const auto level = static_cast<std::int8_t>(std::clamp(a_level, -Protocol::MAX_SNEAK_LEVEL, Protocol::MAX_SNEAK_LEVEL));
			if (one.said && (*one.said > 0) == (level > 0) && std::abs(*one.said - level) < WORTH_LEVEL && a_now - one.saidAt < SAY_AGAIN) {
				return std::nullopt;
			}
			one.said = level;
			one.saidAt = a_now;
			return level;
		}
		// Those not looked at any more (the friend stands up or is gone, the NPC is dead or another's): begun anew.
		void Forget(Clock::time_point a_now)
		{
			std::erase_if(seen, [&](const auto& a_entry) { return a_now - a_entry.second.looked > 2 * LOOK_EVERY; });
		}
		// This friend stands up: what was said of them is over in their game (Words::Live), so all is said anew.
		void Stood(std::uint32_t a_player)
		{
			std::erase_if(seen, [&](const auto& a_entry) { return a_entry.first.first == a_player; });
		}
		void                      Clear() { seen.clear(); }
		[[nodiscard]] std::size_t Size() const { return seen.size(); }

	private:
		struct One
		{
			std::optional<std::int8_t> said;
			Clock::time_point          saidAt{};
			Clock::time_point          looked{};
			int                        nones = 0;
		};
		std::map<std::pair<std::uint32_t, Protocol::NpcKey>, One> seen;
	};

	// How long the questions of one look take, all its friends and NPCs together: said once, over the first looks at a crowd.
	class Cost
	{
	public:
		static constexpr std::size_t CROWD = 20;  // questions in one look
		static constexpr int         LOOKS = 40;  // ten seconds of them

		struct Told
		{
			std::size_t               most = 0;  // questions in one look
			std::chrono::microseconds average{};
			std::chrono::microseconds longest{};
		};

		[[nodiscard]] std::optional<Told> Took(std::size_t a_asked, std::chrono::microseconds a_time)
		{
			if (a_asked < CROWD || looks >= LOOKS) {
				return std::nullopt;
			}
			told.most = (std::max)(told.most, a_asked);
			told.longest = (std::max)(told.longest, a_time);
			sum += a_time;
			if (++looks < LOOKS) {
				return std::nullopt;
			}
			told.average = sum / LOOKS;
			return told;
		}

	private:
		int                       looks = 0;
		std::chrono::microseconds sum{};
		Told                      told;
	};

	// ---- the one who sneaks: what the runners said of their NPCs ----

	class Words
	{
	public:
		void Heard(const Protocol::SneakSeen& a_msg, Clock::time_point a_now)
		{
			for (const auto& npc : a_msg.npcs) {
				words[npc.key] = { a_msg.player, npc.level, a_now };
			}
		}
		// The words that hold: said lately, by who runs the NPC now (a_runnerOf: 0, nobody). The rest are dropped, so an NPC
		// that changed hands, or whose runner left, has none until its new runner says one. All are over once our player
		// stands up (a_sneaking): the runners look at one who sneaks only, so an old word would meet the next crouch.
		template <class RunnerOf>
		[[nodiscard]] std::vector<std::pair<Protocol::NpcKey, std::int8_t>> Live(Clock::time_point a_now, bool a_sneaking, RunnerOf a_runnerOf)
		{
			if (!a_sneaking) {
				words.clear();
			}
			std::erase_if(words, [&](const auto& a_word) {
				return a_now - a_word.second.at > KEEP || a_word.second.by == 0 || a_runnerOf(a_word.first) != a_word.second.by;
			});
			std::vector<std::pair<Protocol::NpcKey, std::int8_t>> out;
			out.reserve(words.size());
			for (const auto& [key, word] : words) {
				out.emplace_back(key, word.level);
			}
			return out;
		}
		void Clear() { words.clear(); }

	private:
		struct Word
		{
			std::uint32_t     by = 0;
			std::int8_t       level = 0;
			Clock::time_point at{};
		};
		std::map<Protocol::NpcKey, Word> words;
	};

	// The same by the copies' forms, for the engine's threads: an id and its level are one number, so never half of each.
	class Sights
	{
	public:
		static constexpr std::size_t MOST = 256;

		// The table becomes a_words (at most MOST). One that stays is never missing in between.
		void Assign(std::span<const std::pair<std::uint32_t, std::int8_t>> a_words) noexcept
		{
			const auto of = [&](std::uint32_t a_id) { return std::ranges::find(a_words, a_id, &std::pair<std::uint32_t, std::int8_t>::first); };
			for (auto& slot : slots) {
				const auto id = IdOf(slot.load(std::memory_order_relaxed));
				if (id == 0) {
					continue;
				}
				const auto it = of(id);
				slot.store(it == a_words.end() ? 0 : Pack(it->first, it->second), std::memory_order_release);
			}
			for (const auto& [id, level] : a_words) {
				if (id == 0 || Of(id)) {
					continue;
				}
				const auto empty = std::ranges::find_if(slots, [](const auto& a_slot) { return a_slot.load(std::memory_order_relaxed) == 0; });
				if (empty == slots.end()) {
					return;
				}
				empty->store(Pack(id, level), std::memory_order_release);
			}
		}
		[[nodiscard]] std::optional<int> Of(std::uint32_t a_id) const noexcept
		{
			if (a_id != 0) {
				for (const auto& slot : slots) {
					if (const auto word = slot.load(std::memory_order_acquire); IdOf(word) == a_id) {
						return static_cast<std::int8_t>(word & 0xFF);
					}
				}
			}
			return std::nullopt;
		}

	private:
		[[nodiscard]] static constexpr std::uint32_t IdOf(std::uint64_t a_word) { return static_cast<std::uint32_t>(a_word >> 32); }
		[[nodiscard]] static constexpr std::uint64_t Pack(std::uint32_t a_id, std::int8_t a_level)
		{
			return (std::uint64_t{ a_id } << 32) | static_cast<std::uint8_t>(a_level);
		}

		std::array<std::atomic<std::uint64_t>, MOST> slots{};
	};

	// ---- where a runner's word counts ----

	// Whether the copy our player strikes has noticed them, for the sneak attack: its runner's word before the copy's own.
	[[nodiscard]] constexpr int ForSneakAttack(int a_own, std::optional<int> a_word) { return a_word.value_or(a_own); }
	// For the sneak eye: whichever noticed our player more. A theft is still judged by the copy here (its own detection,
	// untouched), so the eye never says hidden while a witness here sees them.
	[[nodiscard]] constexpr int ForEye(int a_own, std::optional<int> a_word) { return a_word ? (std::max)(a_own, *a_word) : a_own; }
}
