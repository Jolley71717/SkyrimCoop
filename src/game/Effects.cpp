#include "game/Effects.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/ChangeRules.h"
#include "game/Changes.h"
#include "game/Damage.h"
#include "game/EffectRules.h"
#include "game/Followers.h"
#include "game/MindRules.h"
#include "game/Minds.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/VtableHook.h"

#include <array>
#include <atomic>
#include <charconv>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

// The rules' numbers are the game's.
static_assert(EffectRules::kSlowTime == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kSlowTime));
static_assert(EffectRules::kStagger == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kStagger));
static_assert(EffectRules::kParalysis == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kParalysis));
static_assert(EffectRules::kVampireLord == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kVampireLord));
static_assert(EffectRules::kAbsorb == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kAbsorb));
static_assert(EffectRules::AV_HEALTH == std::to_underlying(RE::ActorValue::kHealth));
static_assert(MindRules::OF_SELF == std::to_underlying(RE::CONDITIONITEMOBJECT::kSelf));
static_assert(MindRules::OF_TARGET == std::to_underlying(RE::CONDITIONITEMOBJECT::kTarget));
static_assert(MindRules::OF_REFERENCE == std::to_underlying(RE::CONDITIONITEMOBJECT::kRef));
static_assert(MindRules::IS_DUAL_CASTING == std::to_underlying(RE::FUNCTION_DATA::FunctionID::kIsDualCasting));
static_assert(Protocol::MAX_CASTING_SOURCE == std::to_underlying(RE::MagicSystem::CastingSource::kInstant));
static_assert(Protocol::MAX_CASTING_TYPE == std::to_underlying(RE::MagicSystem::CastingType::kScroll));
static_assert(Protocol::MAX_SPELL_TYPE == std::to_underlying(RE::MagicSystem::SpellType::kScroll));

namespace Effects
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		std::atomic<bool> active{ false };
		std::uint32_t     ourId = 0;
		thread_local bool applying = false;

		// What the hook noted (any thread), for the next tick to send.
		struct Noted
		{
			RE::FormID    target = 0;  // the copy's actor here
			std::uint32_t item = 0;
			std::uint8_t  index = 0;
			std::uint32_t source = 0;
			float         magnitude = 0;
			float         plain = 0;  // ... as the cast gave it, a level without our player's perks (LevelOf)
			float         power = 1;
			std::uint8_t  castingSource = 0;
			std::uint8_t  flags = 0;
			std::int32_t  archetype = EffectRules::kArchNone;
			EffectRules::Route route = EffectRules::Route::kRunner;
			// Of an item the player made (no other game has it): what it is made of.
			std::uint32_t madeOf = 0;  // its magic effect; 0: not made
			std::uint32_t seconds = 0;
			std::uint32_t area = 0;
			std::uint8_t  type = 0;
			std::uint8_t  casting = 0;
			std::uint32_t base = 0;        // its magic effect, for the copy's scripts (Tell)
		};
		std::vector<std::pair<Noted, Clock::time_point>> taking;  // main thread: until when

		// A look the hook noted.
		struct NotedLook
		{
			RE::FormID    target = 0;
			std::uint32_t base = 0;
			float         seconds = 0;
			std::uint8_t  flags = 0;
		};
		std::mutex                       notedLock;
		std::vector<Noted>               noted;
		std::optional<Protocol::SlowTime> slowNoted;
		constexpr std::size_t            MAX_NOTED = 128;
		// Held back with its conditions not met: put on nowhere, only told. A list of its own (under notedLock), so that a flood of
		// them leaves the others their room.
		struct NotedFail
		{
			RE::FormID    target = 0;
			std::uint32_t base = 0;
		};
		std::vector<NotedFail>           fails;
		constexpr std::size_t            MAX_FAILS = 32;
		std::vector<NotedLook>           looksNoted;  // under notedLock, as the book of them
		EffectRules::LookBook            lookBook;

		// The spells made here to put on what friends' own enchantments and poisons do (a form made as the game runs, never
		// in a save's list of spells known). An effect in force points at its spell, so one is never changed or freed.
		using MadeKey = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint8_t, std::uint8_t>;  // effect, seconds, area, type, casting
		std::map<MadeKey, RE::SpellItem*> madeSpells;  // main thread
		constexpr std::size_t             MAX_MADE_SPELLS = 256;

		EffectRules::Repeats<RE::FormID> repeats;  // main thread
		MindRules::Levels                levels;   // main thread
		EffectRules::ToldBook<Protocol::NpcKey> toldOf;  // main thread

		struct Counts
		{
			// Ours: held back (refused here) and sent, by route; noted but not sent (no key, not another game's now,
			// repeats); refused by the server's budget is the server's to say.
			std::uint64_t heldBack = 0, both = 0, sent = 0, noKey = 0, notOthers = 0, repeats = 0, overflow = 0, noIndex = 0, notWon = 0;
			// Ours whose conditions ask of our player: met here, and not; put on here, the NPC ours by the time they went.
			std::uint64_t met = 0, notMet = 0, crossed = 0;
			// Ours held back from a copy whose scripts were told of it here.
			std::uint64_t told = 0, toldBefore = 0;  // ... and told once more, had it not been left out
			// Theirs: put on, refused by the game, and why not put on.
			std::uint64_t heard = 0, applied = 0, refusedByGame = 0, notOurs = 0, noActor = 0, dead = 0, noItem = 0, noStandIn = 0;
			// What players made: ours sent, theirs put on, and no more room for another kind of it.
			std::uint64_t madeSent = 0, madeApplied = 0, madeFull = 0;
			// Looks: ours said; theirs heard, shown, and not (not here, the effect itself is, nothing to show).
			std::uint64_t looksSent = 0, looksHeard = 0, looksShown = 0, looksNotHere = 0, looksOurs = 0, looksNone = 0;
			// Slow Time: ours sent; theirs shared, too far, elsewhere, refused.
			std::uint64_t slowSent = 0, slowHeard = 0, slowShared = 0, slowFar = 0, slowElsewhere = 0, slowRefused = 0;
		};
		Counts counts;
		std::array<std::atomic<std::uint64_t>, 48> heldByKind{};  // our effects held back here, by archetype (0-46)
		std::array<std::uint64_t, 48>              appliedByKind{};
		std::string                                lastSent;
		std::string                                lastApplied;
		std::string                                lastTold;

		std::size_t KindSlot(std::int32_t a_archetype)
		{
			return a_archetype >= 0 && a_archetype < 47 ? static_cast<std::size_t>(a_archetype) : 47;
		}

		std::string Hex(std::uint32_t a_id) { return std::format("{:08X}", a_id); }

		// Which of its item's effects a_effect is (none: not one of them).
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

		std::uint8_t FlagsOf(const RE::MagicTarget::AddTargetData& a_data)
		{
			return static_cast<std::uint8_t>((a_data.dualCasted ? Protocol::kEffectDual : 0) | (a_data.areaTarget ? Protocol::kEffectArea : 0));
		}

		// The effect a message names, in this game (none: an item or an index it lacks).
		std::pair<RE::MagicItem*, RE::Effect*> EffectOf(std::uint32_t a_item, std::uint8_t a_index)
		{
			const auto form = RE::TESForm::LookupByID(a_item);
			const auto item = form ? form->As<RE::MagicItem>() : nullptr;
			if (!item || a_index >= item->effects.size() || !item->effects[a_index] || !item->effects[a_index]->baseEffect) {
				return { nullptr, nullptr };
			}
			return { item, item->effects[a_index] };
		}

		std::int32_t ValueOf(RE::ActorValue a_value) { return static_cast<std::int32_t>(std::to_underlying(a_value)); }

		EffectRules::Route RouteOf(const RE::EffectSetting* a_base, std::int32_t a_archetype)
		{
			using Flag = RE::EffectSetting::EffectSettingData::Flag;
			if (!a_base) {
				return EffectRules::OnCopy(a_archetype, -1);
			}
			const bool dual = a_archetype == EffectRules::kDualValueModifier;
			return EffectRules::OnCopy(a_archetype, ValueOf(a_base->data.primaryAV),
				{ .second = dual ? ValueOf(a_base->data.secondaryAV) : -1, .harms = a_base->data.flags.any(Flag::kDetrimental, Flag::kHostile), .recovers = a_base->data.flags.all(Flag::kRecover) });
		}

		bool HasLook(const RE::EffectSetting* a_base) { return a_base && (a_base->data.effectShader || a_base->data.hitEffectArt); }

		// The item a friend's own enchantment or poison is put on by: made here, of that one magic effect.
		std::pair<RE::MagicItem*, RE::Effect*> SpellFor(const Protocol::MadeEffect& a_effect)
		{
			const auto form = RE::TESForm::LookupByID(a_effect.base);
			const auto base = form ? form->As<RE::EffectSetting>() : nullptr;
			if (!base) {
				return { nullptr, nullptr };
			}
			const MadeKey key{ a_effect.base, a_effect.seconds, a_effect.area, a_effect.type, a_effect.casting };
			if (const auto it = madeSpells.find(key); it != madeSpells.end()) {
				return { it->second, it->second->effects[0] };
			}
			if (madeSpells.size() >= MAX_MADE_SPELLS) {
				++counts.madeFull;
				return { nullptr, nullptr };
			}
			const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::SpellItem>();
			const auto spell = factory ? factory->Create() : nullptr;
			if (!spell) {
				return { nullptr, nullptr };
			}
			const auto effect = new RE::Effect();
			effect->effectItem.magnitude = Numbers::Or(a_effect.magnitude, 0.0f, "a made spell's size");
			effect->effectItem.duration = a_effect.seconds;
			effect->effectItem.area = a_effect.area;
			effect->baseEffect = base;
			spell->effects.push_back(effect);
			spell->avEffectSetting = base;
			spell->hostileCount = base->IsHostile() ? 1 : 0;
			spell->data.spellType = static_cast<RE::MagicSystem::SpellType>(a_effect.type);
			spell->data.castingType = static_cast<RE::MagicSystem::CastingType>(a_effect.casting);
			spell->data.delivery = RE::MagicSystem::Delivery::kTouch;
			// No ward or spell absorption takes an enchantment or a poison.
			spell->data.flags.set(RE::SpellItem::SpellFlag::kNoAbsorb);
			madeSpells.emplace(key, spell);
			return { spell, effect };
		}

		// Puts an effect on a_target as the game would have, the hook letting it through (Applying).
		// The script engine's sink of an effect put on (+9DD260; SE +927620), which AddTarget reaches inside Apply: nothing is handed
		// on for an effect whose scripts have been told already (EffectRules::ToldBook).
		using ToldFn = RE::BSEventNotifyControl (*)(void*, const RE::TESMagicEffectApplyEvent*, RE::BSTEventSource<RE::TESMagicEffectApplyEvent>*);
		constexpr std::size_t   EFFECT_SINK = 21;  // which of SkyrimVM's vtables: 19917B0 (SE 16CDFD0)
		ToldFn                  originalTold = nullptr;
		thread_local RE::FormID toldBase = 0;  // while Apply puts one on: its magic effect, told already

		RE::BSEventNotifyControl ToldHook(void* a_this, const RE::TESMagicEffectApplyEvent* a_event, RE::BSTEventSource<RE::TESMagicEffectApplyEvent>* a_source)
		{
			if (toldBase != 0 && a_event && a_event->magicEffect == toldBase && a_event->caster && a_event->caster->IsPlayerRef()) {
				toldBase = 0;
				++counts.toldBefore;
				return RE::BSEventNotifyControl::kContinue;
			}
			return originalTold(a_this, a_event, a_source);
		}

		class ToldAlready
		{
		public:
			explicit ToldAlready(RE::FormID a_base) { toldBase = a_base; }
			~ToldAlready() { toldBase = 0; }
			ToldAlready(const ToldAlready&) = delete;
			ToldAlready& operator=(const ToldAlready&) = delete;
		};

		bool Apply(RE::Actor* a_target, RE::Actor* a_caster, RE::MagicItem* a_item, RE::Effect* a_effect, std::uint32_t a_source, float a_magnitude, float a_power,
			std::uint8_t a_castingSource, std::uint8_t a_flags)
		{
			const auto target = a_target->AsMagicTarget();
			if (!target) {
				return false;
			}
			RE::MagicTarget::AddTargetData data{};
			data.caster = a_caster;
			data.magicItem = a_item;
			data.effect = a_effect;
			const auto sourceForm = a_source != 0 ? RE::TESForm::LookupByID(a_source) : nullptr;
			data.source = sourceForm ? sourceForm->As<RE::TESBoundObject>() : nullptr;
			data.postCreationCallback = nullptr;
			data.resultsCollector = nullptr;
			// An area's effect pushes from where it went off: the caster here (a cone's, a shout's, from its mouth).
			data.explosionPoint = a_caster ? a_caster->GetPosition() : a_target->GetPosition();
			data.magnitude = Numbers::Or(a_magnitude, 0.0f, "an effect's size");
			data.power = Numbers::Or(a_power, 1.0f, "an effect's power");
			data.castingSource = static_cast<RE::MagicSystem::CastingSource>(a_castingSource);
			data.areaTarget = (a_flags & Protocol::kEffectArea) != 0;
			data.dualCasted = (a_flags & Protocol::kEffectDual) != 0;
			if (a_caster && !a_caster->IsPlayerRef()) {
				Damage::CountedElsewhere(a_caster);
			}
			const bool                 met = (a_flags & Protocol::kEffectMet) != 0;
			const Minds::ConditionsMet judged{ met };
			applying = true;
			const bool took = target->AddTarget(data);
			applying = false;
			if (took && met && a_effect->conditions.head) {
				// Asked each second as well (ActiveEffect::EvaluateConditions, +5BB470; SE +53E3E0), of the stand-in: never true.
				if (const auto list = target->GetActiveEffectList()) {
					for (auto* live : *list) {
						if (live && live->spell == a_item && live->effect == a_effect) {
							live->conditionStatus = RE::ActiveEffect::ConditionStatus::kNA;
						}
					}
				}
			}
			return took;
		}

		// ---- conditions that ask of the caster (MindRules::AsksCaster) ----

		void Gather(const RE::TESCondition& a_conditions, std::vector<MindRules::Condition>& a_out)
		{
			for (auto item = a_conditions.head; item; item = item->next) {
				const auto of = item->data.runOnRef.get();
				a_out.push_back({ .object = std::to_underlying(item->data.object.get()),
					.swapped = item->data.flags.swapTarget,
					.ofPlayer = of && of->IsPlayerRef(),
					.function = static_cast<std::int32_t>(std::to_underlying(item->data.functionData.function.get())) });
			}
		}

		enum class Judged
		{
			kThere,   // nothing in them asks of our player: its runner's game asks them
			kMet,
			kNotMet,
		};

		// Whether an effect takes hold on a_target by its own conditions, asked here.
		bool Holds(const RE::Effect* a_effect, RE::Actor* a_target, RE::Actor* a_caster)
		{
			const auto holds = [&](const RE::TESCondition& a_conditions) { return !a_conditions.head || a_conditions.IsTrue(a_target, a_caster); };
			return holds(a_effect->baseEffect->conditions) && holds(a_effect->conditions);
		}

		// The conditions of an effect of our player's, asked here when they ask something of our player.
		Judged JudgeConditions(const RE::Effect* a_effect, RE::Actor* a_target, RE::Actor* a_caster)
		{
			std::vector<MindRules::Condition> asked;
			Gather(a_effect->baseEffect->conditions, asked);
			Gather(a_effect->conditions, asked);
			if (!MindRules::AsksCaster(asked)) {
				return Judged::kThere;
			}
			return Holds(a_effect, a_target, a_caster) ? Judged::kMet : Judged::kNotMet;
		}

		// The highest level our player's calm, fear or fury works on: the spell's, with their perks (Animage, Rage and the like;
		// the check, AE +5BA950, asks entry point 0x1D of its caster, which there is a stand-in with no perks).
		float LevelOf(RE::Actor* a_caster, RE::Actor* a_target, RE::MagicItem* a_item, float a_level)
		{
			float level = a_level;
			RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModSpellMagnitude, a_caster, a_item, a_target, &level);
			return Protocol::IsEffectAmount(level) ? level : a_level;
		}

		bool SameSpace(RE::Actor* a_a, RE::Actor* a_b)
		{
			const auto worldA = a_a->GetWorldspace();
			const auto worldB = a_b->GetWorldspace();
			if (worldA || worldB) {
				return worldA == worldB;
			}
			return a_a->GetParentCell() && a_a->GetParentCell() == a_b->GetParentCell();
		}
	}

	void Install()
	{
		if (!VtableHook::Slot<ToldFn>(RE::VTABLE_SkyrimVM[EFFECT_SINK].address(), 1, &ToldHook, originalTold, "Effects", "script machine's word of an effect")) {
			logs::warn("Effects: an effect of ours whose NPC became ours on the way is told to its scripts twice");
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		active = true;
	}

	void Clear()
	{
		active = false;
		ourId = 0;
		{
			std::scoped_lock l{ notedLock };
			noted.clear();
			fails.clear();
			slowNoted.reset();
			looksNoted.clear();
			taking.clear();
			lookBook.Clear();
		}
		repeats.Clear();
		levels.Clear();
		toldOf.Clear();
	}

	bool Applying()
	{
		return applying;
	}

	bool Forwards(RE::Actor* a_caster, RE::Actor* a_target, const RE::MagicTarget::AddTargetData& a_data, std::int32_t a_archetype)
	{
		if (applying || !active.load(std::memory_order_relaxed) || !a_caster || !a_target || a_caster == a_target || !a_caster->IsPlayerRef() || !NpcSync::OthersCopy(a_target)) {
			return false;
		}
		const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
		auto route = RouteOf(base, a_archetype);
		if (route == EffectRules::Route::kHere) {
			return false;
		}
		if (EffectRules::TakesNpc(a_archetype, a_data.magnitude, Changes::NamesCreature(base), FormIds::IsRuntime(a_target->GetFormID()), a_target->GetCurrentScene() != nullptr)) {
			route = EffectRules::Route::kTake;
		}
		// Bend Will wins a person over for the player of the game it takes hold in: ours, or it is lost, never the friend who runs them.
		const bool wins = Changes::WinsOver(base);
		if (wins) {
			route = EffectRules::Route::kTake;
		}
		// Of a spell, enchantment or poison our player made (a run-time form): no other game has it, so it goes as what it is
		// made of. A magic effect made as the game ran (none of the game's own) can't be named at all: taken here.
		const bool madeHere = a_data.magicItem && FormIds::IsRuntime(a_data.magicItem->GetFormID());
		if (madeHere && (!base || FormIds::IsRuntime(base->GetFormID()))) {
			return false;
		}
		const auto index = IndexOf(a_data.magicItem, a_data.effect);
		const auto judged = index && base ? JudgeConditions(a_data.effect, a_target, a_caster) : Judged::kThere;
		const auto magnitude = index && base && MindRules::LevelCapped(a_archetype) ? LevelOf(a_caster, a_target, a_data.magicItem, a_data.magnitude) : a_data.magnitude;
		const bool holds = !wins || Holds(a_data.effect, a_target, a_caster);
		std::scoped_lock l{ notedLock };
		if (judged == Judged::kNotMet || !holds) {
			++counts.notMet;  // nowhere: here the game's own check says the same
			if ((route == EffectRules::Route::kRunner || wins) && fails.size() < MAX_FAILS) {
				// The engine tells the scripts before it asks the conditions (+5D1DA0).
				fails.push_back({ .target = a_target->GetFormID(), .base = base->GetFormID() });
			}
			return route != EffectRules::Route::kBoth;
		}
		counts.met += judged == Judged::kMet ? 1 : 0;
		if (wins && EffectRules::WinOver(true, holds, EffectRules::WonFree(false, FormIds::IsRuntime(a_target->GetFormID()), a_target->GetCurrentScene() != nullptr), index.has_value() && !madeHere,
						noted.size() < MAX_NOTED) == EffectRules::Win::kNowhere) {
			++counts.notWon;  // whose follower they are is asked in Frame: the list is the main thread's
			return true;
		}
		if (!index) {
			++counts.noIndex;  // an effect not of the item it came with: taken here, as before
			return false;
		}
		if (noted.size() >= MAX_NOTED) {
			++counts.overflow;
			return false;  // a flood in one tick: the rest are taken here, as before
		}
		noted.push_back({ .target = a_target->GetFormID(),
			.item = a_data.magicItem->GetFormID(),
			.index = *index,
			.source = a_data.source ? a_data.source->GetFormID() : 0,
			.magnitude = magnitude,
			.plain = a_data.magnitude,
			.power = a_data.power,
			.castingSource = static_cast<std::uint8_t>(std::to_underlying(a_data.castingSource)),
			.flags = static_cast<std::uint8_t>(FlagsOf(a_data) | (judged == Judged::kMet ? Protocol::kEffectMet : 0)),
			.archetype = a_archetype,
			.route = route,
			.base = base ? base->GetFormID() : 0 });
		if (madeHere) {
			auto& one = noted.back();
			one.madeOf = base->GetFormID();
			one.seconds = (std::min)(a_data.effect->effectItem.duration, Protocol::MAX_EFFECT_SECONDS);
			one.area = (std::min)(a_data.effect->effectItem.area, Protocol::MAX_EFFECT_AREA);
			one.type = static_cast<std::uint8_t>(std::to_underlying(a_data.magicItem->GetSpellType()));
			one.casting = static_cast<std::uint8_t>(std::to_underlying(a_data.magicItem->GetCastingType()));
		}
		if (route != EffectRules::Route::kBoth) {
			heldByKind[KindSlot(a_archetype)].fetch_add(1, std::memory_order_relaxed);
			++counts.heldBack;
			return true;
		}
		++counts.both;
		return false;
	}

	namespace
	{
		void NoteLookOn(RE::Actor* a_target, const RE::EffectSetting* a_base, float a_seconds, std::uint8_t a_flags)
		{
			const auto seconds = EffectRules::LookSeconds(a_seconds, Protocol::MAX_LOOK_SECONDS);
			std::scoped_lock l{ notedLock };
			if (looksNoted.size() < MAX_NOTED && lookBook.Due(a_target->GetFormID(), a_base->GetFormID(), seconds, Clock::now())) {
				looksNoted.push_back({ a_target->GetFormID(), a_base->GetFormID(), seconds, a_flags });
			}
		}
	}

	void NoteLook(RE::MagicTarget* a_target, const RE::MagicTarget::AddTargetData& a_data)
	{
		const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
		if (applying || !active.load(std::memory_order_relaxed) || !a_target || !HasLook(base) || FormIds::IsRuntime(base->GetFormID())) {
			return;
		}
		const auto ref = a_target->MagicTargetIsActor() ? a_target->GetTargetStatsObject() : nullptr;
		const auto target = ref && ref->IsActor() ? static_cast<RE::Actor*>(ref) : nullptr;
		const auto caster = a_data.caster && a_data.caster->IsActor() ? static_cast<RE::Actor*>(a_data.caster) : nullptr;
		// A player's own on themselves shows on their stand-in as it casts (StandInRules::MagicKept). An NPC's on an NPC shows
		// in each game by its own copies.
		if (!target || target == caster || RemotePlayers::IsStandInId(target->GetFormID()) || (!target->IsPlayerRef() && !(caster && caster->IsPlayerRef()))) {
			return;
		}
		const bool runnerHas = !target->IsPlayerRef() && NpcSync::OthersCopy(target) &&
		                       RouteOf(base, static_cast<std::int32_t>(std::to_underlying(base->GetArchetype()))) != EffectRules::Route::kHere;
		NoteLookOn(target, base, static_cast<float>(a_data.effect->effectItem.duration), runnerHas ? Protocol::kLookRunnerHas : 0);
	}

	void NoteSelf(RE::Actor* a_caster, const RE::MagicTarget::AddTargetData& a_data, std::int32_t a_archetype)
	{
		// The shout's own Slow Time alone (a voice power's), not a perk's, a potion's or a mod's (EffectRules::SharedWithPlayers).
		const auto spell = a_data.magicItem ? a_data.magicItem->As<RE::SpellItem>() : nullptr;
		const bool fromShout = spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower;
		if (applying || !active.load(std::memory_order_relaxed) || !a_caster || !a_caster->IsPlayerRef() || !EffectRules::SharedWithPlayers(a_archetype, fromShout)) {
			return;
		}
		const auto index = IndexOf(a_data.magicItem, a_data.effect);
		if (!index) {
			return;
		}
		std::scoped_lock l{ notedLock };
		slowNoted = Protocol::SlowTime{ .item = a_data.magicItem->GetFormID(), .index = *index, .magnitude = a_data.magnitude, .power = a_data.power };
	}

	namespace
	{
		// A friend's effect put on here shows here; one their game held back from its copy (a push, a paralysis) shows nowhere
		// else yet: said to the others. A calm, a fear or a fury needs none: the copies hold the effect itself (Minds.h).
		void SayLookOf(RE::Actor* a_actor, const RE::Effect* a_effect)
		{
			const auto base = a_effect->baseEffect;
			const auto kind = static_cast<std::int32_t>(std::to_underlying(base->GetArchetype()));
			const auto value = ValueOf(base->data.primaryAV);
			const auto seconds = static_cast<float>(a_effect->effectItem.duration);
			if (HasLook(base) && RouteOf(base, kind) == EffectRules::Route::kRunner &&
				(MindRules::Paralyses(kind, value) || !MindRules::Carried(kind, value, seconds, false))) {
				NoteLookOn(a_actor, base, seconds, 0);
			}
		}

		// Tells the scripts here (OnMagicEffectApply) of an effect of our player's held back from this copy, as the engine's
		// AddTarget does as it begins (+5D1DA0; SE +553750): the same event from the same source, with the real player
		// as its caster. The script engine's sink (+9DD260; SE +927620) hands it to the scripts of the NPC and of the aliases it is in.
		void Tell(RE::Actor* a_actor, std::uint32_t a_base)
		{
			const auto events = RE::ScriptEventSourceHolder::GetSingleton();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!events || !player || a_base == 0) {
				return;
			}
			RE::TESMagicEffectApplyEvent event{};
			event.target.reset(a_actor);
			event.caster.reset(player);
			event.magicEffect = a_base;
			events->SendEvent(&event);
			++counts.told;
			lastTold = std::format("{:08X} on {:08X}", a_base, a_actor->GetFormID());
		}

		void AppliedHere(RE::Actor* a_actor, const RE::Effect* a_effect)
		{
			++counts.crossed;
			++appliedByKind[KindSlot(static_cast<std::int32_t>(std::to_underlying(a_effect->baseEffect->GetArchetype())))];
			SayLookOf(a_actor, a_effect);
		}

		// Our player's own effect held back from a copy that is our own game's NPC by now (it took it over as its player
		// fought it): put on here, as it would have been. One taken here too when it hit (kBoth) has done its part.
		void Crossed(RE::Actor* a_actor, const Noted& a_one)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto [item, one] = EffectOf(a_one.item, a_one.index);
			if (a_one.route == EffectRules::Route::kBoth || !player || !item || a_actor->IsDead()) {
				++counts.notOthers;
				return;
			}
			if (Apply(a_actor, player, item, one, a_one.source, a_one.plain, a_one.power, a_one.castingSource, a_one.flags)) {
				AppliedHere(a_actor, one);
			} else {
				++counts.refusedByGame;
			}
		}
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		std::vector<Noted>               ours;
		std::vector<NotedFail>            onlyTold;
		std::optional<Protocol::SlowTime> slow;
		std::vector<NotedLook>            looks;
		{
			std::scoped_lock l{ notedLock };
			ours.swap(noted);
			onlyTold.swap(fails);
			looks.swap(looksNoted);
			slow.swap(slowNoted);
		}
		const auto now = Clock::now();
		if (slow && !FormIds::IsRuntime(slow->item)) {
			a_send(Protocol::Encode(*slow), true);
			++counts.slowSent;
			logs::info("Effects: our Slow Time ({:08X} #{}, rate {:.2f}) said, for the players near to share", slow->item, slow->index, slow->magnitude);
		}
		Protocol::Looks shown;
		for (const auto& look : looks) {
			const auto     actor = RE::TESForm::LookupByID<RE::Actor>(look.target);
			Protocol::Look one{ .base = look.base, .seconds = look.seconds, .flags = look.flags };
			if (!actor) {
				continue;
			}
			if (actor->IsPlayerRef()) {
				one.player = ourId;
			} else if (const auto key = NpcSync::KeyOf(actor)) {
				one.key = *key;
			} else {
				continue;  // no NPC the others have
			}
			shown.looks.push_back(one);
			if (shown.looks.size() >= Protocol::MAX_LOOKS) {
				break;  // a flood in one tick: the next of each comes with its burn
			}
		}
		if (!shown.looks.empty()) {
			counts.looksSent += shown.looks.size();
			a_send(Protocol::Encode(shown), false);
		}
		Protocol::MadeEffects made;
		const auto            flushMade = [&] {
			if (!made.effects.empty()) {
				counts.madeSent += made.effects.size();
				a_send(Protocol::Encode(made), true);
				made.effects.clear();
			}
		};
		Protocol::NpcEffects msg;
		const auto           flush = [&] {
			if (!msg.effects.empty()) {
				counts.sent += msg.effects.size();
				a_send(Protocol::Encode(msg), true);
				msg.effects.clear();
			}
		};
		// Those that waited for their NPC to be ours.
		std::erase_if(taking, [&](const auto& a_one) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_one.first.target);
			if (actor && NpcSync::RunnerOf({ a_one.first.target, 0 }) == ourId) {
				Crossed(actor, a_one.first);
				return true;
			}
			if (now >= a_one.second) {
				logs::info("Effects: {:08X} #{} on {:08X} is lost: the NPC did not become ours", a_one.first.item, a_one.first.index, a_one.first.target);
				return true;
			}
			return false;
		});
		for (const auto& one : onlyTold) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(one.target);
			const auto key = actor ? NpcSync::KeyOf(actor) : std::nullopt;
			if (key && EffectRules::TellsScripts(EffectRules::Route::kRunner, NpcSync::RunnerOf(*key), ourId, actor->IsDead())) {
				Tell(actor, one.base);
			}
		}
		for (const auto& one : ours) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(one.target);
			const auto key = actor ? NpcSync::KeyOf(actor) : std::nullopt;
			if (!key) {
				++counts.noKey;
				continue;
			}
			const auto runner = NpcSync::RunnerOf(*key);
			if (EffectRules::TellsScripts(one.route, runner, ourId, actor->IsDead())) {
				Tell(actor, one.base);
				toldOf.Told(*key, one.base, now);
			}
			if (Changes::WinsOver(RE::TESForm::LookupByID<RE::EffectSetting>(one.base)) && !EffectRules::WonFree(Followers::IsFriends(key->id), key->IsSpawn(), actor->GetCurrentScene() != nullptr)) {
				++counts.notWon;
				logs::info("Effects: {:08X} is not won over: a friend's follower, or in a scene", key->id);
				continue;
			}
			if (one.route == EffectRules::Route::kTake && runner != ourId) {
				if (taking.size() < MAX_NOTED) {
					Protocol::NpcClaims claim;
					claim.claims.push_back({ *key, Protocol::ClaimWhy::kChange });
					a_send(Protocol::Encode(claim), true);
					taking.emplace_back(one, now + ChangeRules::TAKE_WAIT);
				}
				continue;
			}
			if (runner == 0) {
				++counts.notOthers;  // nobody's since the hook asked: what was refused here is lost (said in the counts)
				continue;
			}
			if (runner == ourId) {
				Crossed(actor, one);
				continue;
			}
			if (!repeats.Due(one.target, one.item, one.index, now)) {
				++counts.repeats;
				continue;
			}
			lastSent = std::format("{:08X} #{} (kind {}, {}{}) on {:08X} (runner player {})", one.madeOf != 0 ? one.madeOf : one.item, one.index, one.archetype,
				EffectRules::RouteName(one.route), one.madeOf != 0 ? ", made" : "", key->id, runner);
			if (one.madeOf != 0) {
				if (MindRules::LevelCapped(one.archetype)) {
					levels.Sent(*key, one.madeOf, MindRules::Levels::MADE, one.plain, now);
				}
				made.effects.push_back({ .key = *key,
					.base = one.madeOf,
					.source = FormIds::IsRuntime(one.source) ? 0 : one.source,
					.magnitude = Protocol::IsEffectAmount(one.magnitude) ? one.magnitude : 0.0f,
					.power = Protocol::IsEffectAmount(one.power) ? one.power : 1.0f,
					.seconds = one.seconds,
					.area = one.area,
					.type = (std::min)(one.type, Protocol::MAX_SPELL_TYPE),
					.casting = (std::min)(one.casting, Protocol::MAX_CASTING_TYPE),
					.castingSource = (std::min)(one.castingSource, Protocol::MAX_CASTING_SOURCE),
					.flags = one.flags });
				if (made.effects.size() >= Protocol::MAX_NPC_EFFECTS) {
					flushMade();
				}
				continue;
			}
			if (MindRules::LevelCapped(one.archetype)) {
				levels.Sent(*key, one.item, one.index, one.plain, now);
			}
			msg.effects.push_back({ .key = *key,
				.item = one.item,
				.index = one.index,
				.source = one.source,
				.magnitude = Protocol::IsEffectAmount(one.magnitude) ? one.magnitude : 0.0f,
				.power = Protocol::IsEffectAmount(one.power) ? one.power : 1.0f,
				.castingSource = (std::min)(one.castingSource, Protocol::MAX_CASTING_SOURCE),
				.flags = one.flags });
			if (msg.effects.size() >= Protocol::MAX_NPC_EFFECTS) {
				flush();
			}
		}
		flush();
		flushMade();
	}

	namespace
	{
		// The NPC we run a friend's effect is for, or none with why not counted.
		RE::NiPointer<RE::Actor> OursFor(const Protocol::NpcKey& a_key, bool a_standIn)
		{
			++counts.heard;
			if (NpcSync::RunnerOf(a_key) != ourId) {
				++counts.notOurs;  // handed over meanwhile: its new runner's copy was hit, not its NPC
				return nullptr;
			}
			auto actor = NpcSync::ActorOf(a_key);
			if (!actor || actor->IsDisabled() || !actor->Is3DLoaded()) {
				++counts.noActor;
				return nullptr;
			}
			if (actor->IsDead()) {
				++counts.dead;
				return nullptr;
			}
			if (!a_standIn) {
				++counts.noStandIn;  // no caster to blame here (its player's stand-in is not placed): not put on
				return nullptr;
			}
			return actor;
		}

		// Our own effect the server sent back: the NPC was ours by the time it got there. One our copy took too (kBoth) has
		// done its part, its health with it.
		bool TakenAlready(const RE::EffectSetting* a_base)
		{
			return RouteOf(a_base, static_cast<std::int32_t>(std::to_underlying(a_base->GetArchetype()))) != EffectRules::Route::kRunner;
		}

		RE::NiPointer<RE::Actor> CasterOf(std::uint32_t a_player)
		{
			return a_player == ourId ? RE::NiPointer<RE::Actor>{ RE::PlayerCharacter::GetSingleton() } : RemotePlayers::StandInOf(a_player);
		}
	}

	std::pair<RE::MagicItem*, RE::Effect*> ItemOf(const Protocol::MindEffect& a_effect)
	{
		if (a_effect.item != 0) {
			return EffectOf(a_effect.item, a_effect.index);
		}
		return SpellFor(Protocol::MadeEffect{ .base = a_effect.base,
			.magnitude = a_effect.magnitude,
			.seconds = static_cast<std::uint32_t>(std::lround(a_effect.seconds)),
			.area = a_effect.area,
			.type = a_effect.type,
			.casting = a_effect.casting });
	}

	void Heard(const Protocol::MadeEffects& a_msg)
	{
		if (!active) {
			return;
		}
		const auto standIn = CasterOf(a_msg.caster);
		for (const auto& effect : a_msg.effects) {
			const auto actor = OursFor(effect.key, standIn != nullptr);
			if (!actor) {
				continue;
			}
			const auto [item, one] = SpellFor(effect);
			if (!item) {
				++counts.noItem;
				continue;
			}
			if (a_msg.caster == ourId && TakenAlready(one->baseEffect)) {
				continue;
			}
			const auto plain = a_msg.caster == ourId ? levels.Plain(effect.key, effect.base, MindRules::Levels::MADE, Clock::now()) : std::nullopt;
			const ToldAlready told{ a_msg.caster == ourId && toldOf.Back(effect.key, effect.base, Clock::now()) ? effect.base : 0 };
			if (Apply(actor.get(), standIn.get(), item, one, effect.source, plain.value_or(effect.magnitude), effect.power, effect.castingSource, effect.flags)) {
				++counts.applied;
				++counts.madeApplied;
				const auto kind = static_cast<std::int32_t>(std::to_underlying(one->baseEffect->GetArchetype()));
				++appliedByKind[KindSlot(kind)];
				SayLookOf(actor.get(), one);
				NpcSync::FriendsEffect(effect.key, a_msg.caster);  // theirs at its death, as a hit of theirs is (its killer)
				lastApplied = std::format("{:08X} made (kind {}) on {:08X} from player {}", effect.base, kind, actor->GetFormID(), a_msg.caster);
			} else {
				++counts.refusedByGame;
			}
		}
	}

	void Heard(const Protocol::Looks& a_msg)
	{
		if (!active || a_msg.sender == ourId) {
			return;
		}
		for (const auto& look : a_msg.looks) {
			++counts.looksHeard;
			if (look.player == 0 && (look.flags & Protocol::kLookRunnerHas) != 0 && NpcSync::RunnerOf(look.key) == ourId) {
				++counts.looksOurs;  // the effect itself is put on our NPC, and shows by itself
				continue;
			}
			const auto actor = look.player != 0 ? RemotePlayers::StandInOf(look.player) : NpcSync::ActorOf(look.key);
			if (!actor || actor->IsPlayerRef() || actor->IsDisabled() || !actor->Is3DLoaded()) {
				++counts.looksNotHere;
				continue;
			}
			const auto form = RE::TESForm::LookupByID(look.base);
			const auto base = form ? form->As<RE::EffectSetting>() : nullptr;
			if (!HasLook(base)) {
				++counts.looksNone;
				continue;
			}
			// What the engine's own effect shows as it takes hold (its hit shader and its hit art), with nothing behind it
			// (+2F7420, ID 19872; +36D190, ID 22769: a model or a shader on the actor for a time, no magic effect).
			if (base->data.effectShader) {
				actor->ApplyEffectShader(base->data.effectShader, look.seconds);
			}
			if (base->data.hitEffectArt) {
				actor->ApplyArtObject(base->data.hitEffectArt, look.seconds);
			}
			++counts.looksShown;
		}
	}

	void Heard(const Protocol::NpcEffects& a_msg)
	{
		if (!active) {
			return;
		}
		const auto standIn = CasterOf(a_msg.caster);
		for (const auto& effect : a_msg.effects) {
			const auto actor = OursFor(effect.key, standIn != nullptr);
			if (!actor) {
				continue;
			}
			const auto [item, one] = EffectOf(effect.item, effect.index);
			if (!item) {
				++counts.noItem;
				continue;
			}
			if (a_msg.caster == ourId && TakenAlready(one->baseEffect)) {
				continue;
			}
			// Our own come back: the engine asks our player's perks itself.
			const auto plain = a_msg.caster == ourId ? levels.Plain(effect.key, effect.item, effect.index, Clock::now()) : std::nullopt;
			const auto        base = one->baseEffect->GetFormID();
			const ToldAlready told{ a_msg.caster == ourId && toldOf.Back(effect.key, base, Clock::now()) ? base : 0 };
			if (Apply(actor.get(), standIn.get(), item, one, effect.source, plain.value_or(effect.magnitude), effect.power, effect.castingSource, effect.flags)) {
				++counts.applied;
				const auto kind = static_cast<std::int32_t>(std::to_underlying(one->baseEffect->GetArchetype()));
				++appliedByKind[KindSlot(kind)];
				SayLookOf(actor.get(), one);
				NpcSync::FriendsEffect(effect.key, a_msg.caster);  // theirs at its death, as a hit of theirs is (its killer)
				lastApplied = std::format("{:08X} #{} (kind {}) on {:08X} from player {}", effect.item, effect.index, kind, actor->GetFormID(), a_msg.caster);
			} else {
				++counts.refusedByGame;  // resisted, absorbed, a ward, an immune NPC: the game's own say
			}
		}
	}

	void Heard(const Protocol::SlowTime& a_msg)
	{
		if (!active || a_msg.player == ourId) {
			return;
		}
		++counts.slowHeard;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto standIn = RemotePlayers::StandInOf(a_msg.player);
		if (!player || !standIn) {
			++counts.slowElsewhere;
			return;
		}
		const bool same = SameSpace(player, standIn.get());
		const auto distance = same ? std::optional{ player->GetPosition().GetDistance(standIn->GetPosition()) } : std::nullopt;
		if (!EffectRules::SharesSlowTime(same, distance)) {
			++(same ? counts.slowFar : counts.slowElsewhere);
			logs::info("Effects: player {}'s Slow Time not shared: {}", a_msg.player, same ? std::format("{:.0f} u away", *distance) : std::string{ "elsewhere" });
			return;
		}
		const auto [item, one] = EffectOf(a_msg.item, a_msg.index);
		if (!item || static_cast<std::int32_t>(std::to_underlying(one->baseEffect->GetArchetype())) != EffectRules::kSlowTime) {
			++counts.slowRefused;
			return;
		}
		if (Apply(player, player, item, one, 0, a_msg.magnitude, a_msg.power, static_cast<std::uint8_t>(std::to_underlying(RE::MagicSystem::CastingSource::kOther)), 0)) {
			++counts.slowShared;
			logs::info("Effects: player {}'s Slow Time shared: the world slows here too (rate {:.2f})", a_msg.player, a_msg.magnitude);
		} else {
			++counts.slowRefused;
		}
	}

	namespace
	{
		std::optional<std::uint32_t> Number(std::string_view a_text, int a_base)
		{
			std::uint32_t out = 0;
			const auto    end = a_text.data() + a_text.size();
			const auto    read = std::from_chars(a_text.data(), end, out, a_base);
			return read.ec == std::errc{} && read.ptr == end ? std::optional{ out } : std::nullopt;
		}

		// `effects poison ...`: poisons the weapon in our player's right hand, for one blow, as the game's own menu does
		// (InventoryEntryData's poisoning, +22A1C0, ID 16024: a weapon already poisoned keeps its own). With `made`, a
		// poison of our player's own, of that one effect, made as the alchemy table makes it (+63F320, ID 36168).
		std::string PoisonCommand(const std::vector<std::string_view>& a_words)
		{
			constexpr auto USAGE = "error: usage: effects poison <poison hex> | effects poison made <magic effect hex> <magnitude> <seconds>";
			const auto     player = RE::PlayerCharacter::GetSingleton();
			const bool     made = a_words.size() == 5 && a_words[1] == "made";
			if (!player || (!made && a_words.size() != 2)) {
				return USAGE;
			}
			const auto id = Number(a_words[made ? 2 : 1], 16);
			const auto form = id ? RE::TESForm::LookupByID(*id) : nullptr;
			const auto entry = player->GetEquippedEntryData(false);
			if (!form) {
				return "refused: no such form";
			}
			if (!entry || !entry->object || !entry->object->IsWeapon() || !entry->extraLists || entry->extraLists->empty()) {
				return "refused: no weapon in the right hand";
			}
			if (entry->IsPoisoned()) {
				return "refused: poisoned already";
			}
			if (!made) {
				const auto poison = form->As<RE::AlchemyItem>();
				if (!poison || !poison->IsPoison()) {
					return "refused: no poison";
				}
				entry->PoisonObject(poison, 1);
				return std::format("poisoned={} poison={:08X}", entry->IsPoisoned() ? 1 : 0, poison->GetFormID());
			}
			const auto base = form->As<RE::EffectSetting>();
			const auto magnitude = Number(a_words[3], 10);
			const auto seconds = Number(a_words[4], 10);
			const auto manager = RE::BGSCreatedObjectManager::GetSingleton();
			if (!base || !magnitude || !seconds || !manager) {
				return USAGE;
			}
			RE::BSTArray<RE::Effect> effects;
			auto&                    effect = effects.emplace_back();
			effect.effectItem.magnitude = Numbers::Or(static_cast<float>(*magnitude), 0.0f, "a test's effect's size");
			effect.effectItem.duration = *seconds;
			effect.effectItem.area = 0;
			effect.baseEffect = base;
			// Counted by the engine's own manager, which its own kind of pointer tells (the weapon holds it after).
			RE::CreatedObjPtr<RE::AlchemyItem> poison;
			manager->AddPoison(reinterpret_cast<RE::BSTSmartPointer<RE::AlchemyItem>&>(poison), effects);
			if (!poison) {
				return "refused: not made";
			}
			entry->PoisonObject(poison.get(), 1);
			return std::format("poisoned={} poison={:08X} made=1", entry->IsPoisoned() ? 1 : 0, poison->GetFormID());
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "poison") {
			return PoisonCommand(words);
		}
		if (!words.empty() && words[0] == "last") {
			return std::format("sent: {} | put on: {} | told: {}", lastSent.empty() ? "none" : lastSent, lastApplied.empty() ? "none" : lastApplied, lastTold.empty() ? "none" : lastTold);
		}
		std::string held;
		std::string applied;
		for (std::size_t i = 0; i < heldByKind.size(); ++i) {
			if (const auto n = heldByKind[i].load(std::memory_order_relaxed)) {
				held += std::format("{}{}:{}", held.empty() ? "" : ",", i == 47 ? std::string{ "other" } : std::to_string(i), n);
			}
			if (appliedByKind[i]) {
				applied += std::format("{}{}:{}", applied.empty() ? "" : ",", i == 47 ? std::string{ "other" } : std::to_string(i), appliedByKind[i]);
			}
		}
		// The hook's counts are written under notedLock (any thread), the rest on the main thread, as this runs.
		std::size_t waiting = 0;
		Counts      c;
		{
			std::scoped_lock l{ notedLock };
			waiting = noted.size();
			c = counts;
		}
		return std::format(
			"active={} ours: heldBack={} both={} sent={} noKey={} notOthers={} repeats={} overflow={} noIndex={} notWon={} waiting={} byKind={} | theirs: heard={} applied={} refusedByGame={} "
			"notOurs={} noActor={} dead={} noItem={} noStandIn={} byKind={} | slowTime: sent={} heard={} shared={} far={} elsewhere={} refused={} | made: sent={} applied={} full={} | "
			"looks: sent={} heard={} shown={} notHere={} ours={} none={} | conditions: met={} notMet={} | crossed={} | told={} toldBefore={}",
			active ? 1 : 0, c.heldBack, c.both, c.sent, c.noKey, c.notOthers, c.repeats, c.overflow, c.noIndex, c.notWon, waiting, held.empty() ? "none" : held, c.heard, c.applied,
			c.refusedByGame, c.notOurs, c.noActor, c.dead, c.noItem, c.noStandIn, applied.empty() ? "none" : applied, c.slowSent, c.slowHeard, c.slowShared, c.slowFar, c.slowElsewhere,
			c.slowRefused, c.madeSent, c.madeApplied, c.madeFull, c.looksSent, c.looksHeard, c.looksShown, c.looksNotHere, c.looksOurs, c.looksNone, c.met, c.notMet, c.crossed, c.told, c.toldBefore);
	}
}
