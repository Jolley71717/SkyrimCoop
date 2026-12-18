#include "game/PlayerHits.h"

#include "DevLine.h"
#include "game/Allies.h"
#include "game/NpcSync.h"
#include "game/PlayerHitRules.h"
#include "game/RemotePlayers.h"

#include <atomic>
#include <chrono>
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
			"noCaster={} fromCopyRefused={} standInHits={}",
			active ? 1 : 0, run, counts.sent.load(), counts.spared.load(), counts.unsent.load(), counts.heard.load(), counts.applied.load(), refused, counts.dupes.load(),
			counts.notTaken.load(), counts.noItem.load(), counts.friendly.load(), counts.noPlayer.load(), counts.noCaster.load(), counts.fromCopyRefused.load(), counts.standInHits.load());
	}
}
