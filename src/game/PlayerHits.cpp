#include "game/Duels.h"
#include "game/PlayerHits.h"

#include "DevLine.h"
#include "MainThread.h"
#include "Numbers.h"
#include "game/Allies.h"
#include "game/EffectRules.h"
#include "game/HealXpRules.h"
#include "game/NpcSync.h"
#include "game/PlayerHitRules.h"
#include "game/RemotePlayers.h"
#include "game/StandInPeace.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

// The rules' numbers are the game's.
static_assert(static_cast<std::uint8_t>(PlayerHitRules::Delivery::kTargetActor) == std::to_underlying(RE::MagicSystem::Delivery::kTargetActor));
static_assert(static_cast<std::uint8_t>(PlayerHitRules::Delivery::kNone) == std::to_underlying(RE::MagicSystem::Delivery::kNone));
static_assert(HealXpRules::CAST_ONCE == std::to_underlying(RE::MagicSystem::CastingType::kFireAndForget));
static_assert(HealXpRules::CAST_HELD == std::to_underlying(RE::MagicSystem::CastingType::kConcentration));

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
			bool            ours = false;  // our own player's (a heal), not an NPC's
		};
		constexpr std::size_t MAX_NOTED = 64;
		std::mutex            notedLock;
		std::vector<Noted>    noted;

		EffectRules::Repeats<RE::FormID> healRepeats;  // our player's, main thread

		// Restoration experience for heals between players (HealXpRules).
		HealXpRules::Earned earned;  // our player's heals of friends, main thread
		std::uint64_t       xpPaid = 0;    // friends' words on them that earned something (main thread, as the rest here)
		std::uint64_t       xpUnpaid = 0;  // ... that did not: no such heal, said before, late, or for time paid already
		double              xpPoints = 0;
		double              xpHeldSeconds = 0;  // of held spells, paid for
		std::string         lastXp;
		std::uint64_t       healsSaid = 0;
		std::mutex          givenLock;
		HealXpRules::Given  given;  // friends' heals on our player, under givenLock
		std::atomic<bool>   anyGiven{ false };  // whether there may be one: read by the hook with no lock

		struct Counts
		{
			std::atomic<std::uint64_t> sent{ 0 };       // our NPCs' hits on stand-ins, sent to their friends' games
			std::atomic<std::uint64_t> spared{ 0 };     // our companions' harm on a friend's stand-in: friendly fire, not sent
			std::atomic<std::uint64_t> unsent{ 0 };     // noted but not sent: the NPC or the stand-in gone, no session name, a flood
			std::atomic<std::uint64_t> healsNoted{ 0 };   // our player's own that help, on a stand-in
			std::atomic<std::uint64_t> healsSent{ 0 };    // ... sent to the friend's game
			std::atomic<std::uint64_t> healsRepeated{ 0 };  // ... said again too soon (a spell held on a friend): not sent
			std::atomic<std::uint64_t> healsUnmet{ 0 };   // ... whose conditions our player does not meet (a perk): not sent
			std::atomic<std::uint64_t> healsTaken{ 0 };   // a friend's own that helps, put on our player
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

		// Whether an effect of a_item helps the player it lands on (EffectRules::HelpsPlayer).
		bool Helps(const RE::MagicItem* a_item, const RE::EffectSetting* a_base)
		{
			return a_item && a_base &&
			       EffectRules::HelpsPlayer(static_cast<std::int32_t>(std::to_underlying(a_base->GetArchetype())), Harmful(a_base),
				       a_item->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect);
		}

		// How strong our player's own cast is over the spell's magnitude (PlayerHitRules::CasterPower), as the engine reckons
		// it: the caster's perks on the effect (ActiveEffect::AdjustForPerks, +5BAED0, SE +53DF40, asks entry point 0x1D with
		// the spell, the target and the magnitude), and a dual cast's factor (+5C1A70: of the spell's cost, for an effect whose
		// power is its magnitude). The friend's game reckons the friend's own perks as it takes the effect.
		float OurPower(RE::Actor* a_player, RE::Actor* a_target, RE::MagicItem* a_item, const RE::Effect* a_effect, bool a_dual)
		{
			const float base = a_effect->GetMagnitude();
			float       perked = base;
			RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModSpellMagnitude, a_player, a_item, a_target, &perked);
			float dual = 1.0f;
			if (a_dual && a_effect->baseEffect->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kPowerAffectsMagnitude)) {
				using DualFn = float (*)(RE::ActorValueOwner*, float);
				static const REL::Relocation<DualFn> effectiveness{ REL::RelocationID(25931, 26518) };  // +4221A0; SE +3C1700
				dual = effectiveness(a_player->AsActorValueOwner(), a_item->CalculateMagickaCost(a_player));
			}
			return PlayerHitRules::CasterPower(base, perked, dual);
		}

		// What an effect of a_item is to the healer's experience (HealXpRules::KindOf): the same in both games.
		HealXpRules::Kind HealKind(const RE::MagicItem* a_item, const RE::Effect* a_effect)
		{
			using Flag = RE::EffectSetting::EffectSettingData::Flag;
			const auto base = a_effect ? a_effect->baseEffect : nullptr;
			if (!a_item || !base) {
				return HealXpRules::Kind::kNone;
			}
			return HealXpRules::KindOf(a_item->GetFormType() == RE::FormType::Spell && a_item->GetSpellType() == RE::MagicSystem::SpellType::kSpell,
				static_cast<std::int32_t>(std::to_underlying(base->GetArchetype())), static_cast<std::int32_t>(std::to_underlying(base->data.primaryAV)), Harmful(base),
				base->data.flags.any(Flag::kRecover), static_cast<std::uint8_t>(std::to_underlying(a_item->GetCastingType())));
		}

		// The skill use the game's data gives a spell for one of its effects (MagicItem::GetSkillUsageData, slot 60; AE 11495,
		// SE 11357): its magnitude is the effect's base cost by its skill use multiplier, custom that the effect's result pays.
		// The game names the effect by its EffectItem, which an Effect begins with.
		bool SkillUse(const RE::MagicItem* a_item, RE::Effect* a_effect, RE::MagicItem::SkillUsageData& a_out)
		{
			static_assert(offsetof(RE::Effect, effectItem) == 0);
			a_out = {};
			a_out.effect = reinterpret_cast<RE::EffectItem*>(a_effect);
			a_out.skill = RE::ActorValue::kNone;
			return a_item->GetSkillUsageData(a_out);
		}

		std::optional<HealXpRules::Worth> WorthOf(const RE::MagicItem* a_item, RE::Effect* a_effect)
		{
			RE::MagicItem::SkillUsageData usage;
			const bool                    has = SkillUse(a_item, a_effect, usage);
			const auto                    skill = static_cast<std::int32_t>(std::to_underlying(usage.skill));
			if (!HealXpRules::IsWorth(has, usage.custom, skill, usage.magnitude)) {
				return std::nullopt;
			}
			return HealXpRules::Worth{ a_item->GetFormID(), skill, usage.magnitude };
		}

		// The health our player lacks (none: 0).
		float MissingHealth(const RE::Actor* a_player)
		{
			return -a_player->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth);
		}

		HealXpRules::Given::Key HealKey(const RE::ActorHandle& a_caster, const RE::Effect* a_effect)
		{
			return { a_caster.native_handle(), reinterpret_cast<std::uintptr_t>(a_effect) };
		}

		// What friends' heals restored here, said to each healer's game.
		void SayHeals(const SendFn& a_send, HealXpRules::Clock::time_point a_now)
		{
			if (!anyGiven.load(std::memory_order_relaxed)) {
				return;
			}
			std::vector<HealXpRules::Given::Said> said;
			{
				std::scoped_lock l{ givenLock };
				said = given.Take(a_now);
				anyGiven = !given.Empty();
			}
			std::map<std::pair<std::uint32_t, std::uint32_t>, Protocol::HealsRestored> byHealer;
			for (const auto& one : said) {
				auto& msg = byHealer[{ one.heal.healer, one.heal.run }];
				msg.healer = one.heal.healer;
				msg.run = one.heal.run;
				if (msg.heals.size() < Protocol::MAX_HEALS_RESTORED) {
					msg.heals.push_back({ one.heal.seq, one.share });
					++healsSaid;
				}
			}
			for (const auto& [healer, msg] : byHealer) {
				a_send(Protocol::Encode(msg), true);
			}
		}

		// Our player's use of a skill, as the game's own effect gives it: PlayerCharacter::UseSkill, of the skill, the points, the
		// spell and a word of how it was used, 0 for a heal (CommonLib's Actor::UseSkill leaves the last out).
		// By its slot, +7499E0 (AE ID 40488; SE +6A2540, ID 39413), as the game calls it: what watches every use of a skill there
		// sees this one too (a player who is behind catches up by it as well).
		void Pay(RE::PlayerCharacter* a_player, const HealXpRules::Worth& a_pay)
		{
			using UseSkillFn = void (*)(RE::PlayerCharacter*, RE::ActorValue, float, RE::TESForm*, std::uint32_t);
			constexpr std::size_t SLOT = 0xF7;
			const auto            useSkill = (*reinterpret_cast<const UseSkillFn* const*>(a_player))[SLOT];
			MainThread::Assert("PlayerHits: experience for a heal given");
			useSkill(a_player, static_cast<RE::ActorValue>(a_pay.skill), a_pay.points, RE::TESForm::LookupByID(a_pay.item), 0);
		}

		// `playerhits skill <spell hex>`: what the game says a use of the spell's first effect is worth (SkillUse),
		// beside its cost and our player's XP in that skill, so a heal of an NPC or of ourselves can be held against it.
		std::string SkillOf(std::uint32_t a_id)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto spell = RE::TESForm::LookupByID<RE::SpellItem>(a_id);
			if (!player || !spell) {
				return std::format("skill none ({:08X} is no spell here)", a_id);
			}
			const auto effect = spell->effects.empty() ? nullptr : spell->effects[0];
			const auto base = effect ? effect->baseEffect : nullptr;
			RE::MagicItem::SkillUsageData usage;
			const bool                    has = SkillUse(spell, effect, usage);
			std::string out = std::format("skill spell={:08X} has={} skill={} magnitude={:.3f} custom={} cost={:.2f} costOurs={:.2f} mult={:.3f} effectMagnitude={:.1f}", a_id, has ? 1 : 0,
				std::to_underlying(usage.skill), usage.magnitude, usage.custom ? 1 : 0, spell->CalculateMagickaCost(nullptr), spell->CalculateMagickaCost(player),
				base ? base->data.skillUsageMult : 0.0f, effect ? effect->GetMagnitude() : 0.0f);
			using Skill = RE::PlayerCharacter::PlayerSkills::Data::Skills;
			const auto skills = player->GetInfoRuntimeData().skills;
			if (skills && skills->data) {
				const auto& restoration = skills->data->skills[Skill::kRestoration];
				out += std::format(" restorationLevel={:.0f} restorationXp={:.3f}", restoration.level, restoration.xp);
			}
			return out;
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
		// inlined in the swing. The hit has one more caller on each line, a projectile's (+802F40, 44218; SE +7546B0, 43027:
		// its shooter, whom it hit, itself), hooked for a friend's arrow with friendly fire on.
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
		std::uintptr_t ShotSite()
		{
			// Both +0x90: +802FD0 - +802F40; SE +754740 - +7546B0.
			return REL::RelocationID(43027, 44218).address() + 0x90;  // +802F40; SE +7546B0
		}
		HitMeFn                  originalHitMe = nullptr;
		std::atomic<std::uint64_t> copyBlowsRefused{ 0 };  // a copy's blow on our player who it does not fight here
		std::atomic<std::uint64_t> copyBlowsLet{ 0 };      // ... on our player who it does
		std::atomic<RE::FormID>    lastRefused{ 0 };
		std::atomic<std::uint64_t> standInBlows{ 0 };  // a friend's on our player, friendly fire on
		std::atomic<std::uint64_t> standInShots{ 0 };  // ... their arrows among them
		std::mutex                                    blowsLock;
		std::map<std::uint32_t, Protocol::BlowDamage> blows;  // what each friend's blow does (theirs to say)
		std::string                                   lastBlow;  // under blowsLock

		// What a blow of a_actor's does with a hand, by the game's own reckoning for the inventory (PlayerCharacter::GetDamage,
		// +739980, AE 40253; SE +693050, 39179, through +73AC40): the weapon, its temper, the wielder's skill, the perks for
		// weapons, and kAttackDamageMult. It reads nothing an actor lacks, so a stand-in's is reckoned the same way. With no
		// weapon in the hand it gives 0: bare hands do kUnarmedDamage (+41E9B0).
		float BlowOf(RE::Actor* a_actor, bool a_left)
		{
			const auto entry = a_actor->GetEquippedEntryData(a_left);
			if (entry && entry->object && entry->object->IsWeapon()) {
				return static_cast<RE::PlayerCharacter*>(a_actor)->GetDamage(entry);
			}
			const auto values = a_actor->AsActorValueOwner();
			return values ? values->GetActorValue(RE::ActorValue::kUnarmedDamage) * values->GetActorValue(RE::ActorValue::kAttackDamageMult) : 0.0f;
		}

		// The stand-in's kAttackDamageMult for one blow of its friend's (PlayerHitRules::BlowScale). It is 1 as this is asked.
		float ScaleOf(RE::Actor* a_standIn, bool a_left, bool a_shot)
		{
			const auto  player = RemotePlayers::PlayerOf(a_standIn);
			const float own = BlowOf(a_standIn, a_left);
			std::scoped_lock l{ blowsLock };
			const auto       it = blows.find(player);
			const float      theirs = it == blows.end() ? 0.0f : a_left ? it->second.left : it->second.right;
			const float      scale = PlayerHitRules::BlowScale(theirs, own);
			lastBlow = std::format("player={} {} {} theirs={:.1f} standIns={:.1f} scale={:.3f}", player, a_shot ? "shot" : "blow", a_left ? "left" : "right", theirs, own, scale);
			return scale;
		}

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
			if (CopyBlowRefused(a_attacker, a_target, a_projectile)) {
				return;
			}
			if ((a_target && RemotePlayers::IsFigureId(a_target->GetFormID())) || (a_attacker && RemotePlayers::IsFigureId(a_attacker->GetFormID()))) {
				return;  // a figure of a friend in the opening: neither struck nor striking
			}
			const bool counts = a_attacker && a_target &&
			                    PlayerHitRules::StandInBlowCounts(RemotePlayers::IsStandInId(a_attacker->GetFormID()), a_target->IsPlayerRef(), Duels::Harms(a_attacker->GetFormID()));
			const auto values = counts ? a_attacker->AsActorValueOwner() : nullptr;
			if (values) {
				values->SetActorValue(RE::ActorValue::kAttackDamageMult, 1.0f);  // the hit is reckoned within the call (HitData::Populate, +7EFCA0; a projectile's, +7F0030)
				values->SetActorValue(RE::ActorValue::kAttackDamageMult, Numbers::Or(ScaleOf(a_attacker, a_leftHand, a_projectile != nullptr), 1.0f, "a stand-in's blow"));
				standInBlows.fetch_add(1, std::memory_order_relaxed);
				if (a_projectile) {
					standInShots.fetch_add(1, std::memory_order_relaxed);
				}
			}
			StandInPeace::Struck(a_attacker, a_target);  // before the struck one reacts, which is within the hit (+6CCC50)
			originalHitMe(a_attacker, a_target, a_projectile, a_leftHand);
			if (values) {
				values->SetActorValue(RE::ActorValue::kAttackDamageMult, 0.0f);
			}
		}

		// The call at a_site, if it is the game's call of a_hitMe (E8 and its offset), made a call of ours.
		bool HookCall(std::uintptr_t a_site, std::uintptr_t a_hitMe, std::string_view a_what)
		{
			const auto code = reinterpret_cast<const std::uint8_t*>(a_site);
			std::int32_t rel = 0;
			std::memcpy(&rel, code + 1, sizeof(rel));
			if (code[0] != 0xE8 || a_site + 5 + static_cast<std::intptr_t>(rel) != a_hitMe) {
				logs::warn("PlayerHits: the game does not call its hit as it should ({}): not hooked; a copy's swing may strike our player beside its runner's foe, or a friend's arrow do nothing with friendly fire on",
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
		all = HookCall(ShotSite(), hitMe, "a projectile's target") && all;
		if (all) {
			logs::info("PlayerHits: hooked the hits of a swing and of a projectile (a copy's blow lands only on a player it fights)");
		}
		return all;
	}

	std::optional<Protocol::BlowDamage> OurBlows()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Is3DLoaded()) {
			return std::nullopt;
		}
		const auto sound = [](float a_v) { return std::isfinite(a_v) ? std::clamp(a_v, 0.0f, Protocol::BlowDamage::MOST) : 0.0f; };
		return Protocol::BlowDamage{ .right = sound(BlowOf(player, false)), .left = sound(BlowOf(player, true)) };
	}

	void Heard(const Protocol::BlowDamage& a_blows)
	{
		std::scoped_lock l{ blowsLock };
		blows[a_blows.player] = a_blows;
	}

	void Left(std::uint32_t a_player)
	{
		std::scoped_lock l{ blowsLock };
		blows.erase(a_player);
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
		{
			std::scoped_lock l{ blowsLock };
			blows.clear();
		}
		seqs.Clear();
		healRepeats.Clear();
		ForgetWorld();
	}

	void ForgetWorld()
	{
		earned.Clear();
		std::scoped_lock l{ givenLock };
		given.Clear();
		anyGiven = false;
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
		// Our own player's (a heal), or an NPC's this game runs (or one nobody shares: the tick finds no session name for it):
		// not a stand-in, not a copy of another game's NPC.
		const bool ours = a_caster->IsPlayerRef();
		const bool runHere = !ours && !RemotePlayers::IsStandInId(a_caster->GetFormID()) && !NpcSync::OthersCopy(a_caster);
		switch (ours ? PlayerHitRules::JudgeOurs(PipeOf(a_data), Helps(a_data.magicItem, base), Harmful(base) && Duels::Harms(a_standIn->GetFormID())) :
		               PlayerHitRules::JudgeAtRunner(runHere, Allies::IsOurs(a_caster->GetFormID()), PipeOf(a_data), Harmful(base))) {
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
			.flags = static_cast<std::uint8_t>((a_data.dualCasted ? Protocol::kEffectDual : 0) | (a_data.areaTarget ? Protocol::kEffectArea : 0)),
			.ours = ours });
		if (ours && counts.healsNoted.fetch_add(1, std::memory_order_relaxed) == 0) {
			logs::info("PlayerHits: our player's {:08X} helps a friend, the first: sent to their game", a_data.magicItem->GetFormID());
		}
		return true;
	}

	bool RefusesFromCopy(RE::Actor* a_caster, const RE::MagicTarget::AddTargetData& a_data)
	{
		if (applying || !active.load(std::memory_order_relaxed) || !a_caster || a_caster->IsPlayerRef()) {
			return false;
		}
		if (!PlayerHitRules::RefusesFromCopy(NpcSync::OthersCopy(a_caster) || RemotePlayers::IsStandInId(a_caster->GetFormID()), PipeOf(a_data))) {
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
		if (!active) {
			return;
		}
		const auto now = EffectRules::Clock::now();
		SayHeals(a_send, now);
		if (taken.empty()) {
			return;
		}
		std::map<std::uint32_t, Protocol::PlayerHits> byVictim;
		for (auto& one : taken) {
			const auto caster = one.caster.get();
			const auto standIn = one.standIn.get();
			const auto key = one.ours ? std::optional{ Protocol::NpcKey{} } : caster ? NpcSync::KeyOf(caster.get()) : std::nullopt;
			const auto victim = standIn ? RemotePlayers::PlayerOf(standIn.get()) : 0;
			// Our own player's, or an NPC's the session has us run: the server passes no other (another game's word on its NPC is that game's).
			if (!caster || !key || victim == 0 || victim == ourId || (!one.ours && NpcSync::RunnerOf(*key) != ourId)) {
				counts.unsent.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			auto                              healKind = HealXpRules::Kind::kNone;
			std::optional<HealXpRules::Worth> worth;
			if (one.ours) {
				const auto form = RE::TESForm::LookupByID(one.item);
				const auto item = form ? form->As<RE::MagicItem>() : nullptr;
				const auto effect = item && one.index < item->effects.size() ? item->effects[one.index] : nullptr;
				// An effect with conditions is one its caster's perks or state allow (Heal Other's stamina asks whether the player
				// has Respite). The engine asks them where the effect runs (ActiveEffect::EvaluateConditions, +5BB470; SE +53E3E0:
				// the effect's conditions, its target, its caster), and "the player" there is the friend: asked here first, of ours.
				if (effect && effect->conditions.head && !effect->conditions.IsTrue(standIn.get(), caster.get())) {
					counts.healsUnmet.fetch_add(1, std::memory_order_relaxed);
					continue;
				}
				healKind = HealKind(item, effect);
				if (healKind == HealXpRules::Kind::kHeld) {
					earned.Held(victim, one.item, one.index, now);  // each time, sent or not: how long it is held
				}
				// A spell held on a friend is put on them again and again: said once in RESEND_AFTER, well within the effect's
				// second, which the next renews in the friend's game (+5D30D0 sets the same effect's elapsed time back).
				if (!healRepeats.Due(standIn->GetFormID(), one.item, one.index, now)) {
					counts.healsRepeated.fetch_add(1, std::memory_order_relaxed);
					continue;
				}
				if (effect && effect->baseEffect) {
					one.power *= OurPower(caster.get(), standIn.get(), item, effect, (one.flags & Protocol::kEffectDual) != 0);
				}
				if (!Protocol::IsEffectAmount(one.power)) {
					one.power = 1.0f;
				}
				if (healKind != HealXpRules::Kind::kNone) {
					worth = WorthOf(item, effect);
				}
				counts.healsSent.fetch_add(1, std::memory_order_relaxed);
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
			if (worth) {
				earned.Sent(run, nextSeq - 1, victim, one.index, healKind, *worth, now);
			}
			lastSent = std::format("#{} {:08X}[{}] by {:08X} on player {} magnitude={:.1f} power={:.2f}", nextSeq - 1, one.item, one.index, caster->GetFormID(), victim,
				one.magnitude, one.power);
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
			// The caster here: this game's copy of the NPC, or the friend's stand-in for their own spell. None loaded: not put on (AddTarget, +6D7B90, asks its caster whether
			// it is hostile to the target, and its source's reach is reckoned from it).
			const bool fromPlayer = Protocol::FromSender(hit);
			const auto caster = fromPlayer ? RemotePlayers::StandInOf(a_msg.sender) : NpcSync::ActorOf(hit.attacker);
			if (fresh && !caster) {
				counts.noCaster.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			const bool friends = caster && Allies::IsFriends(caster->GetFormID());
			const std::int32_t archetype = effect && effect->baseEffect ? static_cast<std::int32_t>(std::to_underlying(effect->baseEffect->GetArchetype())) : EffectRules::kArchNone;
			const auto verdict = PlayerHitRules::JudgeHeard(fresh, friends, effect && Harmful(effect->baseEffect), Ready(player), fromPlayer,
				effect && Helps(item, effect->baseEffect), Duels::EffectHarms(caster ? caster->GetFormID() : 0, archetype));  // a duel's Disarm takes nobody's weapon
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
			data.magnitude = Numbers::Or(hit.magnitude, 0.0f, "a spell's size on our player");
			data.power = Numbers::Or(hit.power, 1.0f, "a spell's power on our player");
			data.castingSource = static_cast<RE::MagicSystem::CastingSource>(hit.castingSource);
			data.areaTarget = (hit.flags & Protocol::kEffectArea) != 0;
			data.dualCasted = (hit.flags & Protocol::kEffectDual) != 0;
			// A friend's heal is waited for from before it is put on: the game may change our health within this call.
			const HealXpRules::Given::Heal heal{ a_msg.sender, a_msg.run, hit.seq };
			const auto                     healKind = fromPlayer ? HealKind(item, effect) : HealXpRules::Kind::kNone;
			if (healKind != HealXpRules::Kind::kNone) {
				std::scoped_lock l{ givenLock };
				given.Took(HealKey(caster->GetHandle(), effect), heal, healKind, EffectRules::Clock::now());
				anyGiven = true;
			}
			// MagicTarget::AddTarget (+6D7B90): the engine's own way on, with our player's resistances, wards and absorbs
			// (+6D7F70) and the caster's hostility check; the hook lets it through while this runs.
			applying = true;
			const bool took = target->AddTarget(data);
			applying = false;
			if (!took && healKind != HealXpRules::Kind::kNone) {
				std::scoped_lock l{ givenLock };
				given.Refused(heal);
			}
			(took ? counts.applied : counts.notTaken).fetch_add(1, std::memory_order_relaxed);
			if (took && fromPlayer && Helps(item, effect->baseEffect) && counts.healsTaken.fetch_add(1, std::memory_order_relaxed) == 0) {
				logs::info("PlayerHits: player {}'s {:08X} helps our player, the first", a_msg.sender, hit.item);
			}
			lastApplied = std::format("#{} {:08X}[{}] from player {}'s {:08X} ({:08X} here): {}", hit.seq, hit.item, hit.index, a_msg.sender, hit.attacker.id,
				caster->GetFormID(), took ? "applied" : "not taken");
		}
	}

	void Heard(const Protocol::HealsRestored& a_msg)
	{
		if (!active || a_msg.sender == ourId || a_msg.healer != ourId) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto now = HealXpRules::Clock::now();
		for (const auto& heal : a_msg.heals) {
			const auto pay = earned.Answered(a_msg.sender, a_msg.run, heal.seq, heal.share, now);
			if (!pay || !Ready(player)) {
				++xpUnpaid;
				continue;
			}
			Pay(player, *pay);
			xpPoints += pay->points;
			xpHeldSeconds += pay->held ? pay->share : 0.0;
			lastXp = std::format("{:08X} player {} share={:.3f} skill={} points={:.3f}", pay->item, a_msg.sender, heal.share, pay->skill, pay->points);
			if (++xpPaid == 1) {
				logs::info("PlayerHits: our player's {:08X} healed player {}: {:.2f} points of skill {}, the first", pay->item, a_msg.sender, pay->points, pay->skill);
			}
		}
	}

	std::optional<float> BeforeHeal(const RE::ActiveEffect* a_effect, const RE::Actor* a_actor, float a_value)
	{
		if (!anyGiven.load(std::memory_order_relaxed) || !(a_value > 0.0f) || !a_effect || !a_actor || !a_actor->IsPlayerRef()) {
			return std::nullopt;
		}
		{
			std::scoped_lock l{ givenLock };
			if (!given.Watches(HealKey(a_effect->caster, a_effect->effect))) {
				return std::nullopt;
			}
		}
		return MissingHealth(a_actor);
	}

	void AfterHeal(const RE::ActiveEffect* a_effect, const RE::Actor* a_actor, float a_value, float a_missing)
	{
		// The effect's magnitude is what it gives in all, or in each second of a held spell: a_value is its part for this change (magnitude by the update's seconds, never cut to the missing health).
		const float      after = MissingHealth(a_actor);
		std::scoped_lock l{ givenLock };
		given.Changed(HealKey(a_effect->caster, a_effect->effect), a_missing, after, a_value, a_effect->magnitude);
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "last") {
			std::scoped_lock l{ blowsLock };
			return std::format("sent: {} | applied: {} | blow: {}", lastSent.empty() ? "none" : lastSent, lastApplied.empty() ? "none" : lastApplied, lastBlow.empty() ? "none" : lastBlow);
		}
		if (!words.empty() && words[0] == "skill") {
			const auto id = words.size() == 2 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			return id ? SkillOf(*id) : std::string{ "usage: playerhits skill <spell hex>" };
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
			"noCaster={} fromCopyRefused={} standInHits={} standInBlows={} standInShots={} copyBlowsRefused={} copyBlowsLet={} lastBlowRefused={:08X} healsNoted={} healsSent={} healsRepeated={} healsUnmet={} healsTaken={} healsSaid={} xpWaiting={} xpPaid={} xpUnpaid={} xpPoints={:.3f} xpHeldSeconds={:.3f} lastXp={}",
			active ? 1 : 0, run, counts.sent.load(), counts.spared.load(), counts.unsent.load(), counts.heard.load(), counts.applied.load(), refused, counts.dupes.load(),
			counts.notTaken.load(), counts.noItem.load(), counts.friendly.load(), counts.noPlayer.load(), counts.noCaster.load(), counts.fromCopyRefused.load(), counts.standInHits.load(),
			standInBlows.load(), standInShots.load(), copyBlowsRefused.load(), copyBlowsLet.load(), lastRefused.load(), counts.healsNoted.load(), counts.healsSent.load(), counts.healsRepeated.load(), counts.healsUnmet.load(), counts.healsTaken.load(),
			healsSaid, earned.Waiting(), xpPaid, xpUnpaid, xpPoints, xpHeldSeconds, lastXp.empty() ? "none" : lastXp);
	}
}
