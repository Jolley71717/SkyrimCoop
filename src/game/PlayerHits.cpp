#include "game/PlayerHits.h"

#include "DevLine.h"
#include "MainThread.h"
#include "game/Allies.h"
#include "game/NpcSync.h"
#include "game/PlayerHitRules.h"
#include "game/RemotePlayers.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

// The rules' numbers are the game's.
static_assert(static_cast<std::uint8_t>(PlayerHitRules::Delivery::kTargetActor) == std::to_underlying(RE::MagicSystem::Delivery::kTargetActor));
static_assert(static_cast<std::uint8_t>(PlayerHitRules::Delivery::kNone) == std::to_underlying(RE::MagicSystem::Delivery::kNone));

namespace PlayerHits
{
	namespace
	{
		std::atomic<bool> active{ false };
		std::uint32_t     ourId = 0;   // main thread
		std::uint32_t     run = 0;     // this run's number (main thread)
		std::uint32_t     nextSeq = 1;  // main thread
		thread_local bool applying = false;

		// What the hook noted on a stand-in, for the next tick (any thread, under notedLock).
		struct Noted
		{
			RE::ActorHandle caster;
			RE::ActorHandle standIn;
			std::uint32_t   item = 0;
			std::uint8_t    index = 0;
			std::uint32_t   source = 0;
			float           magnitude = 0;
			float           power = 1;
			std::uint8_t    castingSource = 0;
			std::uint8_t    flags = 0;
		};
		constexpr std::size_t MAX_NOTED = 64;
		std::mutex            notedLock;
		std::vector<Noted>    noted;

		struct Counts
		{
			std::atomic<std::uint64_t> sent{ 0 };       // our NPCs' hits on stand-ins, sent to their friends' games
			std::atomic<std::uint64_t> spared{ 0 };     // our companions' harm on a friend's stand-in: friendly fire, not sent
			std::atomic<std::uint64_t> unsent{ 0 };     // noted but not sent: the NPC or the stand-in gone, no session name, a flood
			std::atomic<std::uint64_t> heard{ 0 };
			std::atomic<std::uint64_t> applied{ 0 };
			std::atomic<std::uint64_t> notTaken{ 0 };   // the game's own refusal (resisted, absorbed, a ward, not hostile to us)
			std::atomic<std::uint64_t> noItem{ 0 };     // an item or an effect index this game lacks
			std::atomic<std::uint64_t> dupes{ 0 };
			std::atomic<std::uint64_t> friendly{ 0 };
			std::atomic<std::uint64_t> noPlayer{ 0 };
			std::atomic<std::uint64_t> noCaster{ 0 };       // this game has no copy of the NPC loaded to be its caster
			std::atomic<std::uint64_t> fromCopyRefused{ 0 };  // a copy's target-actor effect on our player: its runner sends it
			std::atomic<std::uint64_t> standInHits{ 0 };      // hits the game reported on friends' stand-ins here, refused
		};
		Counts counts;

		PlayerHitRules::SeqBook seqs;  // main thread
		std::string             lastSent;     // main thread
		std::string             lastApplied;  // main thread

		bool Harmful(const RE::EffectSetting* a_base)
		{
			using Flag = RE::EffectSetting::EffectSettingData::Flag;
			return a_base && a_base->data.flags.any(Flag::kHostile, Flag::kDetrimental);
		}

		PlayerHitRules::Pipe PipeOf(const RE::MagicTarget::AddTargetData& a_data)
		{
			const auto item = a_data.magicItem;
			if (!item) {
				return PlayerHitRules::Pipe::kVictim;
			}
			return PlayerHitRules::PipeOf(static_cast<std::uint8_t>(std::to_underlying(item->GetDelivery())),
				item->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect);
		}

		std::optional<std::uint8_t> IndexOf(const RE::MagicItem* a_item, const RE::Effect* a_effect)
		{
			if (!a_item || !a_effect) {
				return std::nullopt;
			}
			for (std::uint32_t i = 0; i < a_item->effects.size() && i < 0xFF; ++i) {
				if (a_item->effects[i] == a_effect) {
					return static_cast<std::uint8_t>(i);
				}
			}
			return std::nullopt;
		}

		bool Ready(RE::PlayerCharacter* a_player)
		{
			return a_player && a_player->Get3D() && !a_player->IsDead() && a_player->GetParentCell();
		}

		// ---- a copy's melee blow lands only on a player it fights here (PlayerHitRules::CopyBlowLands) ----
		// The engine's melee swing hit (+6CBEE0, AE 38603) calls the actor's hit on a target (+6CD2F0, AE 38627: attacker,
		// target, projectile (none for a blow), left hand) twice: for the extra targets a sweep perk adds (+6CC2EA) and for
		// the one the swing found (+6CC33A). Both calls are ours, the game's called after for every blow but a copy's on our
		// player that does not fight them. Shots and spells are not these calls: a copy launches its runner's at its aim.
		// SE (1.5.97): the swing is +627930 (37650) and the hit +628C20 (37673), the same arguments. The swing's own call of
		// the hit is at +0x38B (+627CBB); the sweep's extra targets are a function of their own there (+62B870, 37689,
		// which the swing calls at +0x374 just before), its call of the hit at +0xDD (+62B94D). AE has that function
		// inlined in the swing. The hit has one more caller on each line, not a blow's (SE +754740, AE +802FD0).
		using HitMeFn = void (*)(RE::Actor*, RE::Actor*, RE::Projectile*, bool);
		std::uintptr_t SweepSite()
		{
			// AE: in the swing (+6CC2EA - +6CBEE0); SE: in the sweep's own function (+62B94D - +62B870).
			return REL::RelocationID(37689, 38603).address() + (REL::Module::IsSE() ? 0xDD : 0x40A);  // +6CBEE0; SE +62B870
		}
		std::uintptr_t SwingSite()
		{
			// +6CC33A - +6CBEE0; SE +627CBB - +627930.
			return REL::RelocationID(37650, 38603).address() + (REL::Module::IsSE() ? 0x38B : 0x45A);  // +6CBEE0; SE +627930
		}
		HitMeFn                  originalHitMe = nullptr;
		std::atomic<std::uint64_t> copyBlowsRefused{ 0 };  // a copy's blow on our player who it does not fight here
		std::atomic<std::uint64_t> copyBlowsLet{ 0 };      // ... on our player who it does
		std::atomic<RE::FormID>    lastRefused{ 0 };

		bool CopyBlowRefused(RE::Actor* a_attacker, RE::Actor* a_target, RE::Projectile* a_projectile)
		{
			if (a_projectile || !a_attacker || !a_target || !a_target->IsPlayerRef() || a_attacker->IsPlayerRef() || !NpcSync::OthersCopy(a_attacker)) {
				return false;
			}
			const auto target = a_attacker->GetActorRuntimeData().currentCombatTarget.get();
			if (PlayerHitRules::CopyBlowLands(a_attacker->IsHostileToActor(a_target), NpcSync::StruckByUs(a_attacker->GetFormID()), target && target.get() == a_target)) {
				copyBlowsLet.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (copyBlowsRefused.fetch_add(1, std::memory_order_relaxed) == 0) {
				logs::info("PlayerHits: a blow of {:08X}, a copy of another game's NPC, on our player who it does not fight here: refused (its runner's fight is not ours)",
					a_attacker->GetFormID());
			}
			lastRefused = a_attacker->GetFormID();
			return true;
		}

		void HitMe(RE::Actor* a_attacker, RE::Actor* a_target, RE::Projectile* a_projectile, bool a_leftHand)
		{
			MainThread::Saw(MainThread::Hook::kMelee);
			if (CopyBlowRefused(a_attacker, a_target, a_projectile)) {
				return;
			}
			originalHitMe(a_attacker, a_target, a_projectile, a_leftHand);
		}

		// The call at a_site, if it is the game's call of a_hitMe (E8 and its offset), made a call of ours.
		bool HookCall(std::uintptr_t a_site, std::uintptr_t a_hitMe, std::string_view a_what)
		{
			const auto code = reinterpret_cast<const std::uint8_t*>(a_site);
			std::int32_t rel = 0;
			std::memcpy(&rel, code + 1, sizeof(rel));
			if (code[0] != 0xE8 || a_site + 5 + static_cast<std::intptr_t>(rel) != a_hitMe) {
				logs::warn("PlayerHits: the game's melee swing does not call its hit as it should ({}): not hooked, a copy's swing may strike our player beside its runner's foe",
					a_what);
				return false;
			}
			SKSE::GetTrampoline().write_call<5>(a_site, &HitMe);
			return true;
		}
	}

	bool Install()
	{
		const auto hitMe = REL::RelocationID(37673, 38627).address();  // +6CD2F0; SE +628C20
		originalHitMe = reinterpret_cast<HitMeFn>(hitMe);
		bool all = HookCall(SweepSite(), hitMe, "a sweep's extra target");
		all = HookCall(SwingSite(), hitMe, "the swing's target") && all;
		if (all) {
			logs::info("PlayerHits: hooked the melee swing's hits (a copy's blow lands only on a player it fights)");
		}
		return all;
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		run = static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
		nextSeq = 1;
		active = true;
	}

	void Clear()
	{
		active = false;
		ourId = 0;
		{
			std::scoped_lock l{ notedLock };
			noted.clear();
		}
		seqs.Clear();
	}

	bool Applying()
	{
		return applying;
	}

	bool NoteOnStandIn(RE::Actor* a_caster, RE::Actor* a_standIn, const RE::MagicTarget::AddTargetData& a_data)
	{
		if (applying || !active.load(std::memory_order_relaxed) || !a_caster || !a_standIn || a_caster == a_standIn) {
			return false;
		}
		const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
		// An NPC this game runs (or one nobody shares: the tick finds no session name for it): not our player, not a stand-in,
		// not a copy of another game's NPC.
		const bool runHere = !a_caster->IsPlayerRef() && !RemotePlayers::IsStandInId(a_caster->GetFormID()) && !NpcSync::OthersCopy(a_caster);
		switch (PlayerHitRules::JudgeAtRunner(runHere, Allies::IsOurs(a_caster->GetFormID()), PipeOf(a_data), Harmful(base))) {
		case PlayerHitRules::AtRunner::kNotOurs:
			return false;
		case PlayerHitRules::AtRunner::kSpared:
			counts.spared.fetch_add(1, std::memory_order_relaxed);
			return false;
		case PlayerHitRules::AtRunner::kSend:
			break;
		}
		const auto index = IndexOf(a_data.magicItem, a_data.effect);
		std::scoped_lock l{ notedLock };
		if (!index || noted.size() >= MAX_NOTED) {
			counts.unsent.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		noted.push_back({ .caster = a_caster->GetHandle(),
			.standIn = a_standIn->GetHandle(),
			.item = a_data.magicItem->GetFormID(),
			.index = *index,
			.source = a_data.source ? a_data.source->GetFormID() : 0,
			.magnitude = a_data.magnitude,
			.power = a_data.power,
			.castingSource = static_cast<std::uint8_t>(std::to_underlying(a_data.castingSource)),
			.flags = static_cast<std::uint8_t>((a_data.dualCasted ? Protocol::kEffectDual : 0) | (a_data.areaTarget ? Protocol::kEffectArea : 0)) });
		return true;
	}

	bool RefusesFromCopy(RE::Actor* a_caster, const RE::MagicTarget::AddTargetData& a_data)
	{
		if (applying || !active.load(std::memory_order_relaxed) || !a_caster || a_caster->IsPlayerRef()) {
			return false;
		}
		if (!PlayerHitRules::RefusesFromCopy(NpcSync::OthersCopy(a_caster), PipeOf(a_data))) {
			return false;
		}
		counts.fromCopyRefused.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	void CountStandInHit()
	{
		counts.standInHits.fetch_add(1, std::memory_order_relaxed);
	}

	void Frame(const SendFn& a_send)
	{
		std::vector<Noted> taken;
		{
			std::scoped_lock l{ notedLock };
			taken.swap(noted);
		}
		if (taken.empty() || !active) {
			return;
		}
		std::map<std::uint32_t, Protocol::PlayerHits> byVictim;
		for (const auto& one : taken) {
			const auto caster = one.caster.get();
			const auto standIn = one.standIn.get();
			const auto key = caster ? NpcSync::KeyOf(caster.get()) : std::nullopt;
			const auto victim = standIn ? RemotePlayers::PlayerOf(standIn.get()) : 0;
			// Only an NPC the session has us run: the server passes no other (another game's word on its NPC is that game's).
			if (!key || victim == 0 || victim == ourId || NpcSync::RunnerOf(*key) != ourId) {
				counts.unsent.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			auto& msg = byVictim[victim];
			if (msg.hits.size() >= Protocol::MAX_PLAYER_HITS) {
				counts.unsent.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			msg.victim = victim;
			msg.run = run;
			msg.hits.push_back({ .seq = nextSeq++,
				.attacker = *key,
				.item = one.item,
				.index = one.index,
				.source = one.source,
				.magnitude = one.magnitude,
				.power = one.power,
				.castingSource = one.castingSource,
				.flags = one.flags });
			lastSent = std::format("#{} {:08X}[{}] by {:08X} on player {}", nextSeq - 1, one.item, one.index, caster->GetFormID(), victim);
		}
		for (auto& [victim, msg] : byVictim) {
			counts.sent.fetch_add(msg.hits.size(), std::memory_order_relaxed);
			a_send(Protocol::Encode(msg), true);
		}
	}

	void Heard(const Protocol::PlayerHits& a_msg)
	{
		if (!MainThread::Allowed("Hits: a friend's hits on us")) { return; }
		if (!active || a_msg.sender == ourId || a_msg.victim != ourId) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		for (const auto& hit : a_msg.hits) {
			counts.heard.fetch_add(1, std::memory_order_relaxed);
			const bool fresh = seqs.Fresh(a_msg.sender, a_msg.run, hit.seq);
			const auto form = RE::TESForm::LookupByID(hit.item);
			const auto item = form ? form->As<RE::MagicItem>() : nullptr;
			const auto effect = item && hit.index < item->effects.size() ? item->effects[hit.index] : nullptr;
			if (fresh && (!effect || !effect->baseEffect)) {
				counts.noItem.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			// The caster here: this game's copy of the NPC. None loaded: not put on (AddTarget, +6D7B90, asks its caster whether
			// it is hostile to the target, and its source's reach is reckoned from it).
			const auto caster = NpcSync::ActorOf(hit.attacker);
			if (fresh && !caster) {
				counts.noCaster.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			const bool friends = caster && Allies::IsFriends(caster->GetFormID());
			const auto verdict = PlayerHitRules::JudgeHeard(fresh, friends, effect && Harmful(effect->baseEffect), Ready(player));
			if (verdict == PlayerHitRules::Heard::kDupe) {
				counts.dupes.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (verdict == PlayerHitRules::Heard::kFriendly) {
				counts.friendly.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (verdict == PlayerHitRules::Heard::kNoPlayer) {
				counts.noPlayer.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			const auto target = player->AsMagicTarget();
			if (!target) {
				counts.noPlayer.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			RE::MagicTarget::AddTargetData data{};
			data.caster = caster.get();
			data.magicItem = item;
			data.effect = effect;
			const auto sourceForm = hit.source != 0 ? RE::TESForm::LookupByID(hit.source) : nullptr;
			data.source = sourceForm ? sourceForm->As<RE::TESBoundObject>() : nullptr;
			data.explosionPoint = caster->GetPosition();
			data.magnitude = hit.magnitude;
			data.power = hit.power;
			data.castingSource = static_cast<RE::MagicSystem::CastingSource>(hit.castingSource);
			data.areaTarget = (hit.flags & Protocol::kEffectArea) != 0;
			data.dualCasted = (hit.flags & Protocol::kEffectDual) != 0;
			// MagicTarget::AddTarget (+6D7B90): the engine's own way on, with our player's resistances, wards and absorbs
			// (+6D7F70) and the caster's hostility check; the hook lets it through while this runs.
			applying = true;
			const bool took = target->AddTarget(data);
			applying = false;
			(took ? counts.applied : counts.notTaken).fetch_add(1, std::memory_order_relaxed);
			lastApplied = std::format("#{} {:08X}[{}] from player {}'s {:08X} ({:08X} here): {}", hit.seq, hit.item, hit.index, a_msg.sender, hit.attacker.id,
				caster->GetFormID(), took ? "applied" : "not taken");
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "last") {
			return std::format("sent: {} | applied: {}", lastSent.empty() ? "none" : lastSent, lastApplied.empty() ? "none" : lastApplied);
		}
		if (!words.empty() && words[0] == "find") {
			// The lowest-id spell delivered to a target actor whose first effect takes health: what an NPC's script casts at
			// a player. None in the load order: none.
			const auto data = RE::TESDataHandler::GetSingleton();
			RE::SpellItem* found = nullptr;
			if (data) {
				for (const auto spell : data->GetFormArray<RE::SpellItem>()) {
					if (!spell || spell->GetDelivery() != RE::MagicSystem::Delivery::kTargetActor || spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell ||
						spell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget || spell->effects.empty()) {
						continue;
					}
					const auto first = spell->effects[0];
					const auto base = first ? first->baseEffect : nullptr;
					if (!base || base->GetArchetype() != RE::EffectArchetypes::ArchetypeID::kValueModifier || base->data.primaryAV != RE::ActorValue::kHealth || !Harmful(base) ||
						first->effectItem.magnitude <= 0.0f) {
						continue;
					}
					if (!found || spell->GetFormID() < found->GetFormID()) {
						found = spell;
					}
				}
			}
			return found ? std::format("spell={:08X} magnitude={:.1f}", found->GetFormID(), found->effects[0]->effectItem.magnitude) : std::string{ "spell=none" };
		}
		const auto refused = counts.friendly.load() + counts.noPlayer.load() + counts.notTaken.load() + counts.noItem.load() + counts.noCaster.load();
		return std::format(
			"playerHits active={} run={:08X} sent={} spared={} unsent={} heard={} applied={} refused={} dupes={} notTaken={} noItem={} friendly={} noPlayer={} "
			"noCaster={} fromCopyRefused={} standInHits={} copyBlowsRefused={} copyBlowsLet={} lastBlowRefused={:08X}",
			active ? 1 : 0, run, counts.sent.load(), counts.spared.load(), counts.unsent.load(), counts.heard.load(), counts.applied.load(), refused, counts.dupes.load(),
			counts.notTaken.load(), counts.noItem.load(), counts.friendly.load(), counts.noPlayer.load(), counts.noCaster.load(), counts.fromCopyRefused.load(), counts.standInHits.load(),
			copyBlowsRefused.load(), copyBlowsLet.load(), lastRefused.load());
	}
}
