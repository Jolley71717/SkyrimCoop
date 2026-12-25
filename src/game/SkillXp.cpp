#include "game/SkillXp.h"

#include "CatchUpXp.h"
#include "DevLine.h"
#include "MainThread.h"
#include "game/LocalPlayer.h"
#include "game/Party.h"
#include "game/SkillXpRules.h"
#include "game/VtableHook.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>

static_assert(CatchUpXp::ONE_HANDED == std::to_underlying(RE::ActorValue::kOneHanded) && CatchUpXp::ARCHERY == std::to_underlying(RE::ActorValue::kArchery));
static_assert(CatchUpXp::HEAVY_ARMOR == std::to_underlying(RE::ActorValue::kHeavyArmor) && CatchUpXp::RESTORATION == std::to_underlying(RE::ActorValue::kRestoration));
static_assert(CatchUpXp::FIRST_SKILL + CatchUpXp::SKILLS - 1 == std::to_underlying(RE::ActorValue::kEnchanting));

namespace SkillXp
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr std::size_t SLOT = 0xF7;
		constexpr auto        SHARE_EVERY = std::chrono::seconds{ 1 };

		// The player, the skill, the points, the item or spell used and a word of how it was used (0 and 0 when a script or the
		// console says it).
		using UseSkillFn = void (*)(RE::PlayerCharacter*, RE::ActorValue, float, RE::TESForm*, std::uint32_t);
		UseSkillFn original = nullptr;

		// Written by the tick, read by the hook on any thread.
		std::atomic<float> gain{ 1.0f };
		std::atomic<bool>  sharing{ false };
		// Written by the hook, read by the tick.
		std::atomic<float>         earned{ 0.0f };  // combat skill XP to be shared, as the game counts it before perks
		std::atomic<std::uint32_t> lastCombat{ 0 };  // the combat skill used last this session; 0: none
		std::atomic<std::uint64_t> uses{ 0 };
		std::atomic<std::uint64_t> raised{ 0 };
		std::atomic<std::uint32_t> lastUse{ 0 };
		std::atomic<float>         lastPoints{ 0.0f };
		std::atomic<float>         lastHanded{ 0.0f };
		// This thread is giving our player a share: the use passes as it is.
		thread_local bool giving = false;

		// The rest is the main thread's.
		bool                   hooked = false;
		bool                   active = false;
		std::uint32_t          ourId = 0;
		Protocol::SessionRules rules;
		CatchUpXp::Factors     factors;
		std::uint16_t          ourLevel = 0;
		float                  held = 0.0f;  // the others' XP waiting for our player to be in the world
		Clock::time_point      nextShare{};
		std::uint64_t          sharesSent = 0;
		std::uint64_t          sharesHeard = 0;
		std::uint64_t          sharesGiven = 0;
		std::uint32_t          givenTo = 0;
		float                  givenPoints = 0.0f;

		struct Mark
		{
			std::uint32_t         skill = 0;
			SkillXpRules::Reading at;
		};
		std::optional<Mark> mark;

		// What a use of a_skill is worth, as the game reads it (+4454E0, AE ID 27244): its actor value's skill data.
		std::optional<CatchUpXp::Use> UseOf(std::uint32_t a_skill)
		{
			if (a_skill < CatchUpXp::FIRST_SKILL || a_skill >= CatchUpXp::FIRST_SKILL + CatchUpXp::SKILLS) {
				return std::nullopt;
			}
			const auto list = RE::ActorValueList::GetSingleton();
			const auto info = list ? list->actorValues[a_skill] : nullptr;
			if (!info || !info->skill) {
				return std::nullopt;
			}
			return CatchUpXp::Use{ info->skill->useMult, info->skill->offsetMult };
		}

		void UseSkill(RE::PlayerCharacter* a_player, RE::ActorValue a_skill, float a_points, RE::TESForm* a_object, std::uint32_t a_action)
		{
			float      points = a_points;
			const auto skill = std::to_underlying(a_skill);
			if (!giving && a_points > 0.0f && std::isfinite(a_points)) {
				if (const auto use = UseOf(skill)) {
					points = CatchUpXp::Points(a_points, gain.load(std::memory_order_relaxed), *use);
					uses.fetch_add(1, std::memory_order_relaxed);
					raised.fetch_add(points > a_points ? 1 : 0, std::memory_order_relaxed);
					lastUse.store(skill, std::memory_order_relaxed);
					lastPoints.store(a_points, std::memory_order_relaxed);
					lastHanded.store(points, std::memory_order_relaxed);
					if (sharing.load(std::memory_order_relaxed) && CatchUpXp::Shared(skill, a_player && a_player->IsInCombat())) {
						lastCombat.store(skill, std::memory_order_relaxed);
						if (const auto xp = CatchUpXp::Xp(a_points, *use); xp > 0.0f && std::isfinite(xp)) {
							earned.fetch_add(xp, std::memory_order_relaxed);
						}
					}
				}
			}
			original(a_player, a_skill, points, a_object, a_action);
		}

		std::optional<SkillXpRules::Reading> Read(std::uint32_t a_skill)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto skills = player ? player->GetInfoRuntimeData().skills : nullptr;
			const auto owner = player ? player->AsActorValueOwner() : nullptr;
			if (!skills || !skills->data || !owner || a_skill < CatchUpXp::FIRST_SKILL || a_skill >= CatchUpXp::FIRST_SKILL + CatchUpXp::SKILLS) {
				return std::nullopt;
			}
			const auto& data = skills->data->skills[a_skill - CatchUpXp::FIRST_SKILL];
			return SkillXpRules::Reading{ owner->GetBaseActorValue(static_cast<RE::ActorValue>(a_skill)), data.xp, data.levelThreshold };
		}

		// Our player's share of a_xp another player earned, as use of the combat skill they used last (CatchUpXp::SkillForShare).
		void Give(RE::PlayerCharacter* a_player, float a_xp)
		{
			std::array<float, CatchUpXp::SKILLS> levels{};
			for (std::uint32_t i = 0; i < CatchUpXp::SKILLS; ++i) {
				levels[i] = a_player->AsActorValueOwner()->GetBaseActorValue(static_cast<RE::ActorValue>(CatchUpXp::FIRST_SKILL + i));
			}
			const auto skill = CatchUpXp::SkillForShare(lastCombat.load(std::memory_order_relaxed), levels);
			const auto use = UseOf(skill);
			const auto points = use ? CatchUpXp::SharedPoints(a_xp, rules.shareCombatXp, factors.share, *use) : 0.0f;
			if (!(points > 0.0f)) {
				return;
			}
			MainThread::Assert("SkillXp: a share of a friend's combat XP given");
			// Through the slot, not our original: a plugin that hooked it after us sees this use as any other. No item and no word
			// of how, as the console's AdvancePCSkill passes it (+35D110).
			const auto fn = (*reinterpret_cast<const UseSkillFn* const*>(a_player))[SLOT];
			giving = true;
			fn(a_player, static_cast<RE::ActorValue>(skill), points, nullptr, 0);
			giving = false;
			givenTo = skill;
			givenPoints = points;
			if (++sharesGiven == 1) {
				logs::info("XP: a friend's combat earned our player {:.1f} points of skill {}, the first share", points, skill);
			}
		}
	}

	bool Install()
	{
		const auto code = reinterpret_cast<const std::uint8_t*>(REL::RelocationID(39413, 40488).address());  // +7499E0; SE +6A2540
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			logs::warn("XP: no player yet: not hooked, no catch-up XP and no shared combat XP in this game");
			return false;
		}
		// Where this version's player keeps the skills, as the library reads them (Read above): the game's code must agree.
		const auto skills = reinterpret_cast<std::uintptr_t>(&player->GetInfoRuntimeData().skills) - reinterpret_cast<std::uintptr_t>(player);
		if (const auto at = SkillXpRules::Differs({ code, SkillXpRules::CODE_SIZE }, skills)) {
			logs::warn("XP: the game's use of a skill is not as it should be (byte {} is {:02X}): not hooked, no catch-up XP and no shared combat XP in this game", *at,
				code[*at]);
			return false;
		}
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };  // +19296C0; SE +16635E0
		hooked = VtableHook::Slot(vtable.address(), SLOT, &UseSkill, original, "XP", "player's use of a skill");
		return hooked;
	}

	void Started(std::uint32_t a_ourId, const Protocol::SessionRules& a_rules)
	{
		Clear();
		ourId = a_ourId;
		rules = a_rules;
		active = true;
		sharing = hooked && rules.shareCombatXp != 0;
		logs::info("XP: the host's rules: {}% more skill XP for each level behind the average, {}% of friends' combat skill XP{}", rules.catchUpXp, rules.shareCombatXp,
			hooked ? "" : " (not in this game: its use of a skill is not hooked)");
	}

	void Clear()
	{
		active = false;
		sharing = false;
		gain = 1.0f;
		ourId = 0;
		rules = {};
		factors = {};
		ourLevel = 0;
		nextShare = {};
		ForgetWorld();
	}

	void ForgetWorld()
	{
		earned = 0.0f;
		lastCombat = 0;
		held = 0.0f;
		mark.reset();
	}

	void Frame(const SendFn& a_send)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!active || !hooked || !player || !LocalPlayer::InWorld()) {
			return;
		}
		ourLevel = player->GetLevel();
		auto levels = Party::Levels();
		levels.push_back(ourLevel);
		const auto now = CatchUpXp::Of(rules.catchUpXp, ourLevel, levels);
		if (now != factors) {
			if (CatchUpXp::Percent(now) != CatchUpXp::Percent(factors)) {
				logs::info("XP: level {}, the players' average {}: our skills earn x{:.2f}, our share of friends' combat XP x{:.2f}", ourLevel, now.average, now.ownGain, now.share);
			}
			factors = now;
			gain = now.ownGain;
		}
		if (const auto at = Clock::now(); at >= nextShare) {
			nextShare = at + SHARE_EVERY;
			if (const auto xp = (std::min)(earned.exchange(0.0f), Protocol::MAX_SHARED_XP); xp > 0.0f) {
				a_send(Protocol::Encode(Protocol::SkillShare{ 0, xp }), true);
				++sharesSent;
			}
		}
		if (held > 0.0f && !player->IsDead()) {
			Give(player, std::exchange(held, 0.0f));
		}
	}

	void Heard(const Protocol::SkillShare& a_msg)
	{
		if (!active || a_msg.player == ourId || rules.shareCombatXp == 0) {
			return;
		}
		++sharesHeard;
		held = (std::min)(held + a_msg.xp, Protocol::MAX_SHARED_XP);
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.size() == 2 && words[0] == "mark") {
			const auto skill = DevLine::Number(words[1]);
			const auto at = skill && *skill < 0x100 ? Read(static_cast<std::uint32_t>(*skill)) : std::nullopt;
			if (!at) {
				return "error: xp mark wants a skill's actor value (6 One-Handed to 23 Enchanting), our player in the world";
			}
			mark = Mark{ static_cast<std::uint32_t>(*skill), *at };
			return std::format("marked skill={} level={:.0f} xp={:.2f} next={:.2f}", mark->skill, at->level, at->xp, at->threshold);
		}
		if (!words.empty() && words.size() <= 2 && words[0] == "gained") {
			if (!mark) {
				return "error: nothing marked (xp mark <skill>)";
			}
			const auto at = Read(mark->skill);
			const auto gained = at ? SkillXpRules::Gained(mark->at, *at) : std::nullopt;
			if (!gained) {
				return std::format("error: skill {} went down, or up by more than a level, since it was marked", mark->skill);
			}
			std::string out = std::format("skill={} gained={:.2f} levels={}", mark->skill, gained->xp, gained->levels);
			if (words.size() == 2) {
				float      of = 0.0f;
				const auto end = words[1].data() + words[1].size();
				if (const auto [stop, bad] = std::from_chars(words[1].data(), end, of); bad != std::errc{} || stop != end || !(of > 0.0f)) {
					return "error: xp gained wants an amount of XP above 0 to hold it against";
				}
				out += std::format(" times={:.2f}", gained->xp / of);
			}
			return out;
		}
		if (!words.empty()) {
			return "error: xp [mark <skill> | gained [xp]]";
		}
		return std::format(
			"xp hooked={} active={} catchUp={} shareCombat={} level={} average={} behind={} gain={:.2f} share={:.2f} uses={} raised={} lastUse={} points={:.2f} handed={:.2f} "
			"lastCombat={} sharesSent={} sharesHeard={} sharesGiven={} givenTo={} givenPoints={:.2f}",
			hooked ? 1 : 0, active ? 1 : 0, rules.catchUpXp, rules.shareCombatXp, ourLevel, factors.average, factors.behind, factors.ownGain, factors.share, uses.load(), raised.load(),
			lastUse.load(), lastPoints.load(), lastHanded.load(), lastCombat.load(), sharesSent, sharesHeard, sharesGiven, givenTo, givenPoints);
	}
}
