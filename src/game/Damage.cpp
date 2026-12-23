#include "game/Damage.h"

#include "DevLine.h"
#include "game/Allies.h"
#include "game/DamageRules.h"
#include "game/EffectRules.h"
#include "game/Duels.h"
#include "game/NpcSync.h"
#include "game/PlayerHits.h"
#include "game/RemotePlayers.h"
#include "game/VtableHook.h"

#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace Damage
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using DamageRules::By;
		using DamageRules::Counted;
		using DamageRules::Dealer;
		using DamageRules::On;

		// The effect changing a value on this thread now (ModifyHook), innermost last.
		struct Now
		{
			RE::ActiveEffect* effect = nullptr;
			bool              lasting = false;
			bool              recovers = false;
		};
		thread_local Now  now;
		thread_local bool onWord = false;

		// What our player took from each copy, in points, until NpcSync's next look at it.
		struct Taken
		{
			CopyHealth::OurDamage points;
			Clock::time_point     at{};
		};
		constexpr std::size_t                 MAX_COPIES = 512;
		constexpr auto                        KEPT = std::chrono::seconds{ 10 };  // not looked at for this long (it left): forgotten
		std::mutex                            lock;
		std::unordered_map<RE::FormID, Taken> taken;
		// What our player took from each NPC this game runs, in points, until NpcSync says it as its own blow (TakeOursOnRun).
		std::unordered_map<RE::FormID, Taken> takenOnRun;
		std::atomic<bool>                     counting{ false };

		// Every kind of loss seen: the times and the points. And, per actor, by dealer, for the rig (bounded).
		struct Cell
		{
			std::uint64_t times = 0;
			double        points = 0;
		};
		template <class E>
		constexpr std::size_t Size = static_cast<std::size_t>(E::kCount);
		std::array<std::array<std::array<Cell, Size<By>>, Size<On>>, Size<Dealer>> cells{};  // under lock
		constexpr std::size_t                                                      MAX_ACTORS = 256;
		// Per actor also by how each loss was judged (DamageRules::Judge, as it landed): a blow judged back (a stand-in's, a
		// friend's companion's on ours) is given back in the same call (RemotePlayers BeforeHealthDamage), so `damage on`
		// says it apart from what stands, or the rig counts it as a loss the actor never shows.
		constexpr std::size_t COUNTED = 3;  // DamageRules::Counted
		std::map<RE::FormID, std::array<std::array<std::array<Cell, Size<By>>, Size<Dealer>>, COUNTED>> perActor;  // under lock
		std::atomic<std::uint64_t>                                                 recovering{ 0 };  // losses an effect gives back as it ends
		Cell                                                                       held;             // a friend's effects' health not taken here (under lock)
		std::map<RE::FormID, Cell>                                                 heldOn;           // ... by the NPC, bounded as perActor

		// Our player's last losses, newest last (under lock): who dealt each and how, for the log when our player goes down
		// (Downed) and `damage ours`.
		struct Loss
		{
			RE::FormID        dealer = 0;  // the attacker, or the effect's caster (0: none named)
			RE::FormID        item = 0;    // the effect's spell, poison or enchantment (0: a blow)
			Dealer            from = Dealer::kNobody;
			By                by = By::kBlow;
			float             points = 0;
			float             after = 0;   // our player's health after it
			Clock::time_point at{};
		};
		constexpr std::size_t       OUR_LOSSES = 12;
		std::array<Loss, OUR_LOSSES> ourLosses{};
		std::size_t                 ourLossCount = 0;  // every one ever noted; the newest is at (count - 1) % OUR_LOSSES

		// The handles of the casters other games count for (CountedElsewhere): an effect keeps its caster's handle when the
		// stand-in is gone, or no stand-in any more (its body waits to go).
		constexpr std::size_t             MAX_CASTERS = 256;
		std::set<RE::ActorHandle::native_handle_type> casters;  // under lock
		std::atomic<bool>                 anyCasters{ false };

		bool Elsewhere(const RE::ActorHandle& a_caster)
		{
			if (!a_caster || !anyCasters.load(std::memory_order_relaxed)) {
				return false;
			}
			std::scoped_lock l{ lock };
			return casters.contains(a_caster.native_handle());
		}

		Dealer DealerOf(const RE::Actor* a_actor)
		{
			if (!a_actor) {
				return Dealer::kNobody;
			}
			if (a_actor->IsPlayerRef()) {
				return Dealer::kOurPlayer;
			}
			if (RemotePlayers::IsStandInId(a_actor->GetFormID())) {
				return Dealer::kStandIn;
			}
			if (NpcSync::OthersCopy(a_actor)) {
				return Allies::IsFriends(a_actor->GetFormID()) ? Dealer::kFriendAlly : Dealer::kCopy;
			}
			return Allies::IsOurs(a_actor->GetFormID()) ? Dealer::kOurAlly : Dealer::kRunHere;
		}

		On OnOf(const RE::Actor* a_actor)
		{
			if (a_actor->IsPlayerRef()) {
				return On::kOurPlayer;
			}
			if (RemotePlayers::IsStandInId(a_actor->GetFormID())) {
				return On::kStandIn;
			}
			if (NpcSync::OthersCopy(a_actor)) {
				return Allies::IsFriends(a_actor->GetFormID()) ? On::kFriendAlly : On::kCopy;
			}
			return Allies::IsOurs(a_actor->GetFormID()) ? On::kOurAlly : On::kRunHere;
		}

		// ValueModifierEffect::ModifyActorValue (slot 0x20): +5E7630 for a value modifier, an absorb, an accumulating, a peak
		// and a target's value modifier; +5C6C20 for a dual one (it calls the first per value) and +5E6CE0 for one with
		// conditions. Each class has its own table, so each gets its own hook.
		constexpr std::size_t MODIFY_INDEX = 0x20;
		using ModifyFn = void (*)(RE::ValueModifierEffect*, RE::Actor*, float, RE::ActorValue);
		constexpr std::size_t           EFFECT_CLASSES = 7;
		std::array<ModifyFn, EFFECT_CLASSES> originalModify{};

		// A friend's effect on an NPC we run (Effects puts it on, their stand-in its caster) changes everything it would but
		// health for good: that was taken from the copy in their game and comes as their hit (EffectRules::HoldsHealth). True
		// when the change was settled here. A dual effect's other half is done by the plain modifier's own function
		// (+5E7630), as its class does it (+5C6C20).
		template <std::size_t I>
		bool HoldHealth(RE::ValueModifierEffect* a_this, RE::Actor* a_actor, float a_value, RE::ActorValue a_which)
		{
			// On our player it is friendly fire (none takes hold otherwise): counted here, no hit comes for it.
			if (a_value >= 0.0f || !a_this || !a_actor || a_actor->IsPlayerRef()) {
				return false;
			}
			const auto caster = a_this->caster.get();
			if (caster.get() == a_actor || (!(caster && RemotePlayers::IsStandInId(caster->GetFormID())) && !Elsewhere(a_this->caster))) {
				return false;
			}
			const auto holds = [&](RE::ActorValue a_av) { return EffectRules::HoldsHealth(true, static_cast<std::int32_t>(std::to_underlying(a_av)), a_value, now.recovers); };
			const auto first = a_which == RE::ActorValue::kNone ? a_this->actorValue : a_which;
			RE::DualValueModifierEffect* dual = nullptr;
			if constexpr (I == 5) {
				dual = static_cast<RE::DualValueModifierEffect*>(a_this);
			}
			const auto second = dual ? dual->GetAdditionalActorValue() : RE::ActorValue::kNone;
			const float share = dual ? dual->GetSecondaryAVWeight() : 0.0f;
			const bool  holdsFirst = holds(first);
			const bool  holdsSecond = dual && second != RE::ActorValue::kNone && holds(second);
			if (!holdsFirst && !holdsSecond) {
				return false;
			}
			if (!holdsFirst) {
				originalModify[0](a_this, a_actor, a_value, first);
			} else if (dual && second != RE::ActorValue::kNone && !holdsSecond) {
				originalModify[0](a_this, a_actor, a_value * share, second);
			}
			const float points = (holdsFirst ? -a_value : 0.0f) + (holdsSecond ? -a_value * share : 0.0f);
			std::scoped_lock l{ lock };
			++held.times;
			held.points += points;
			if (const auto id = a_actor->GetFormID(); heldOn.size() < MAX_ACTORS || heldOn.contains(id)) {
				auto& one = heldOn[id];
				++one.times;
				one.points += points;
			}
			return true;
		}

		template <std::size_t I>
		void ModifyHook(RE::ValueModifierEffect* a_this, RE::Actor* a_actor, float a_value, RE::ActorValue a_which)
		{
			const auto before = now;
			const auto base = a_this ? a_this->GetBaseObject() : nullptr;
			const bool stream = a_this && a_this->spell && a_this->spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
			now = { .effect = a_this,
				.lasting = a_this && (a_this->duration > 0.0f || stream),
				.recovers = base && base->data.flags.all(RE::EffectSetting::EffectSettingData::Flag::kRecover) };
			if (!HoldHealth<I>(a_this, a_actor, a_value, a_which)) {
				// A friend's heal on our player: what this one change of it restored (PlayerHits), read right before and after.
				const auto missing = PlayerHits::BeforeHeal(a_this, a_actor, a_value);
				originalModify[I](a_this, a_actor, a_value, a_which);
				if (missing) {
					PlayerHits::AfterHeal(a_this, a_actor, a_value, *missing);
				}
			}
			now = before;
		}

		// Actor::HandleHealthDamage (slot 0x104, +6CC3D0): called once for each loss of health, after the value changed
		// (+6C5220), with the attacker (or none) and the final amount, and what kills an actor whose health is gone.
		constexpr std::size_t HEALTH_DAMAGE_INDEX = 0x104;
		using HealthDamageFn = void (*)(RE::Actor*, RE::Actor*, float);
		HealthDamageFn originalCharacter = nullptr;
		HealthDamageFn originalPlayer = nullptr;

		void Note(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			if (!a_this || onWord || a_damage == 0.0f || !std::isfinite(a_damage) || !counting.load(std::memory_order_relaxed)) {
				return;
			}
			RE::NiPointer<RE::Actor> caster;
			auto                     dealer = a_attacker;
			if (!dealer && now.effect) {
				caster = now.effect->caster.get();  // the engine names no attacker for an effect not flagged hostile
				dealer = caster.get();
			}
			const auto from = DealerOf(dealer);
			const auto on = OnOf(a_this);
			const auto by = !now.effect ? By::kBlow : now.lasting ? By::kLasting : By::kEffect;
			const bool recovers = now.effect && now.recovers;
			const auto counted = DamageRules::Judge(from, on, dealer && Duels::Harms(dealer->GetFormID()));
			const auto points = std::fabs(a_damage);
			const auto id = a_this->GetFormID();
			if (recovers) {
				recovering.fetch_add(1, std::memory_order_relaxed);
			}
			float after = 0.0f;
			if (on == On::kOurPlayer) {
				if (const auto values = a_this->AsActorValueOwner()) {
					after = values->GetActorValue(RE::ActorValue::kHealth);
				}
			}
			if (on == On::kOurPlayer && dealer && !recovers) {
				Duels::HurtUs(dealer->GetFormID());
			}
			std::scoped_lock l{ lock };
			if (on == On::kOurPlayer) {
				const auto spell = now.effect ? now.effect->spell : nullptr;
				ourLosses[ourLossCount % OUR_LOSSES] = { .dealer = dealer ? dealer->GetFormID() : 0,
					.item = spell ? spell->GetFormID() : 0,
					.from = from,
					.by = by,
					.points = points,
					.after = after,
					.at = Clock::now() };
				++ourLossCount;
			}
			auto&            cell = cells[static_cast<std::size_t>(from)][static_cast<std::size_t>(on)][static_cast<std::size_t>(by)];
			++cell.times;
			cell.points += points;
			if (perActor.size() < MAX_ACTORS || perActor.contains(id)) {
				auto& one = perActor[id][static_cast<std::size_t>(counted)][static_cast<std::size_t>(from)][static_cast<std::size_t>(by)];
				++one.times;
				one.points += points;
			}
			if (from == Dealer::kOurPlayer && on == On::kRunHere && !recovers && (takenOnRun.size() < MAX_COPIES || takenOnRun.contains(id))) {
				auto& ours = takenOnRun[id];
				(by == By::kBlow ? ours.points.blow : ours.points.effect) += points;
				ours.at = Clock::now();
			}
			if (DamageRules::Adds(counted, recovers) && (taken.size() < MAX_COPIES || taken.contains(id))) {
				auto& ours = taken[id];
				(by == By::kBlow ? ours.points.blow : ours.points.effect) += points;
				ours.at = Clock::now();
			}
		}

		void CharacterHook(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			Note(a_this, a_attacker, a_damage);
			originalCharacter(a_this, a_attacker, a_damage);
		}

		void PlayerHook(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			Note(a_this, a_attacker, a_damage);
			originalPlayer(a_this, a_attacker, a_damage);
		}

		template <std::size_t I>
		bool HookEffect(REL::VariantID a_vtable, std::string_view a_what)
		{
			REL::Relocation<std::uintptr_t> table{ a_vtable };
			return VtableHook::Slot<ModifyFn>(table.address(), MODIFY_INDEX, &ModifyHook<I>, originalModify[I], "Damage", a_what);
		}
	}

	bool Install()
	{
		bool effects = HookEffect<0>(RE::VTABLE_ValueModifierEffect[0], "value modifier's change");
		effects = HookEffect<1>(RE::VTABLE_AbsorbEffect[0], "absorb's change") && effects;
		effects = HookEffect<2>(RE::VTABLE_AccumulatingValueModifierEffect[0], "accumulating modifier's change") && effects;
		effects = HookEffect<3>(RE::VTABLE_PeakValueModifierEffect[0], "peak modifier's change") && effects;
		effects = HookEffect<4>(RE::VTABLE_TargetValueModifierEffect[0], "target modifier's change") && effects;
		effects = HookEffect<5>(RE::VTABLE_DualValueModifierEffect[0], "dual modifier's change") && effects;
		effects = HookEffect<6>(RE::VTABLE_ValueAndConditionsEffect[0], "conditional modifier's change") && effects;
		if (!effects) {
			logs::warn("Damage: an effect's change is not hooked: a burn the game names no attacker for is not known as our player's, and it counts as a blow");
		}
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		REL::Relocation<std::uintptr_t> character{ RE::VTABLE_Character[0] };
		if (!VtableHook::Slot<HealthDamageFn>(player.address(), HEALTH_DAMAGE_INDEX, &PlayerHook, originalPlayer, "Damage", "player's health damage")) {
			logs::warn("Damage: what our player loses is not counted (`damage`)");
		}
		counting = VtableHook::Slot<HealthDamageFn>(character.address(), HEALTH_DAMAGE_INDEX, &CharacterHook, originalCharacter, "Damage", "Character health damage");
		if (!counting) {
			logs::warn("Damage: what our player takes from a copy is not counted: each drop is judged by its hit event, and a burn after it is not sent");
		}
		return counting;
	}

	void Clear()
	{
		std::scoped_lock l{ lock };
		taken.clear();
		takenOnRun.clear();
		perActor.clear();
		heldOn.clear();
		casters.clear();
		anyCasters = false;
	}

	void CountedElsewhere(const RE::Actor* a_caster)
	{
		const auto handle = a_caster ? const_cast<RE::Actor*>(a_caster)->GetHandle() : RE::ActorHandle{};
		if (!handle) {
			return;
		}
		std::scoped_lock l{ lock };
		if (casters.size() >= MAX_CASTERS) {
			casters.clear();  // stand-ins made hundreds of times: those of old have no burn left
		}
		casters.insert(handle.native_handle());
		anyCasters = true;
	}

	std::optional<CopyHealth::OurDamage> TakeOurs(RE::FormID a_copy)
	{
		if (!counting) {
			return std::nullopt;
		}
		std::scoped_lock l{ lock };
		CopyHealth::OurDamage out;
		if (const auto it = taken.find(a_copy); it != taken.end()) {
			out = it->second.points;
			taken.erase(it);
		}
		if (!taken.empty()) {
			const auto at = Clock::now();
			std::erase_if(taken, [&](const auto& a_one) { return a_one.first != a_copy && at - a_one.second.at > KEPT; });
		}
		return out;
	}

	float TakeOursOnRun(RE::FormID a_npc)
	{
		if (!counting) {
			return 0.0f;
		}
		std::scoped_lock l{ lock };
		float out = 0.0f;
		if (const auto it = takenOnRun.find(a_npc); it != takenOnRun.end()) {
			out = it->second.points.blow + it->second.points.effect;
			takenOnRun.erase(it);
		}
		if (!takenOnRun.empty()) {
			const auto at = Clock::now();
			std::erase_if(takenOnRun, [&](const auto& a_one) { return a_one.first != a_npc && at - a_one.second.at > KEPT; });
		}
		return out;
	}

	bool InEffect()
	{
		return now.effect != nullptr;
	}

	bool InOurEffect()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		return now.effect && player && now.effect->caster == player->GetHandle();
	}

	OnWord::OnWord() :
		before(onWord)
	{
		onWord = true;
	}

	OnWord::~OnWord()
	{
		onWord = before;
	}

	std::string OurLosses(std::chrono::milliseconds a_within)
	{
		const auto       at = Clock::now();
		std::scoped_lock l{ lock };
		std::string      out;
		const auto       kept = std::min(ourLossCount, OUR_LOSSES);
		for (std::size_t i = ourLossCount - kept; i < ourLossCount; ++i) {
			const auto& one = ourLosses[i % OUR_LOSSES];
			const auto  ago = std::chrono::duration_cast<std::chrono::milliseconds>(at - one.at);
			if (ago > a_within) {
				continue;
			}
			out += std::format("{}{:.1f} by {:08X} ({} {}{}) {:.1f} s ago, health {:.1f} after", out.empty() ? "" : "; ", one.points, one.dealer, DamageRules::Name(one.from),
				DamageRules::Name(one.by), one.item != 0 ? std::format(" {:08X}", one.item) : std::string{}, static_cast<double>(ago.count()) / 1000.0, one.after);
		}
		return out.empty() ? std::string{ "none" } : out;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "ours") {
			return std::format("ours: {}", OurLosses(std::chrono::minutes{ 10 }));
		}
		std::scoped_lock l{ lock };
		if (!words.empty() && words[0] == "reset") {
			cells = {};
			perActor.clear();
			heldOn.clear();
			held = {};
			recovering = 0;
			return "counted from nothing";
		}
		if (words.size() >= 2 && words[0] == "on") {
			std::string_view text{ words[1] };
			if (text.starts_with("0x") || text.starts_with("0X")) {
				text.remove_prefix(2);
			}
			std::uint32_t id = 0;
			if (std::from_chars(text.data(), text.data() + text.size(), id, 16).ec != std::errc{}) {
				return "damage on <form id>";
			}
			std::string out = std::format("{:08X}:", id);
			if (const auto it = perActor.find(id); it != perActor.end()) {
				for (std::size_t c = 0; c < COUNTED; ++c) {
					for (std::size_t d = 0; d < Size<Dealer>; ++d) {
						for (std::size_t b = 0; b < Size<By>; ++b) {
							if (const auto& cell = it->second[c][d][b]; cell.times != 0) {
								out += std::format(" {}.{}={}/{:.1f}:{}", DamageRules::Name(static_cast<Dealer>(d)), DamageRules::Name(static_cast<By>(b)), cell.times, cell.points,
									DamageRules::Name(static_cast<DamageRules::Counted>(c)));
							}
						}
					}
				}
			} else {
				out += " nothing";
			}
			if (const auto it = heldOn.find(id); it != heldOn.end()) {
				out += std::format(" held={}/{:.1f}", it->second.times, it->second.points);
			}
			return out;
		}
		std::string out = std::format("counting={} recovering={} held={}/{:.1f}", counting ? 1 : 0, recovering.load(), held.times, held.points);
		for (std::size_t d = 0; d < Size<Dealer>; ++d) {
			for (std::size_t o = 0; o < Size<On>; ++o) {
				for (std::size_t b = 0; b < Size<By>; ++b) {
					if (const auto& cell = cells[d][o][b]; cell.times != 0) {
						const auto counted = DamageRules::Judge(static_cast<Dealer>(d), static_cast<On>(o), Duels::Any());
						out += std::format(" {}>{}.{}={}/{:.1f}:{}", DamageRules::Name(static_cast<Dealer>(d)), DamageRules::Name(static_cast<On>(o)),
							DamageRules::Name(static_cast<By>(b)), cell.times, cell.points, DamageRules::Name(counted));
					}
				}
			}
		}
		return out;
	}
}
