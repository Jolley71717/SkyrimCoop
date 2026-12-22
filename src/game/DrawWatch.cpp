#include "game/DrawWatch.h"

#include "Log.h"
#include "game/DrawWatchRules.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>

// Windows' headers name GetObjectA GetObject; BGSDefaultObjectManager's GetObject is meant here.
#ifdef GetObject
#	undef GetObject
#endif

namespace DrawWatch
{
	namespace
	{
		using DrawWatchRules::Clock;
		using StandInRules::Weapon;

		constexpr auto        FORGET_AFTER = std::chrono::seconds{ 30 };  // an actor not updated that long: gone
		constexpr std::size_t MANY = 64;                                  // looked through for such when it holds more

		std::atomic<bool>                                      on{ true };
		std::mutex                                             lock;
		std::unordered_map<RE::FormID, DrawWatchRules::Watch> watches;

		// When the engine lets an equip move an actor (what Actor::OnItemEquipped asks first: +6878C0, ID 37481; SE +5E3080, ID 36482): alive,
		// not unconscious or bleeding out, not knocked down, and seated only in a saddle.
		bool Free(RE::Actor* a_actor, const RE::ActorState* a_state)
		{
			return !a_actor->IsDead() && !a_state->IsUnconscious() && a_state->GetLifeState() != RE::ACTOR_LIFE_STATE::kEssentialDown &&
			       a_state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
			       (a_state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal || a_actor->IsOnMount());
		}

		// The player's own end of a draw that took too long (+745200, ID 40447): drawn, then ActionForceEquip, which puts the graph
		// into what the hands hold; sheathed when the graph would not take it. The action is no player's own: the engine
		// does it to any actor as an equip's models come in (Actor::OnItemEquipped, +67E360, ID 37373; SE +5DA080, ID 36382).
		bool ForceEquip(RE::Actor* a_actor, RE::ActorState* a_state)
		{
			// engine-direct: the engine's own raw write of it for its player, +745200
			a_state->actorState2.weaponState = RE::WEAPON_STATE::kDrawn;
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			const auto action = objects ? objects->GetObject<RE::BGSAction>(RE::DEFAULT_OBJECT::kActionForceEquip) : nullptr;
			const std::unique_ptr<RE::TESActionData> data{ action ? RE::TESActionData::Create() : nullptr };
			if (data) {
				data->source.reset(a_actor);
				data->action = action;
				data->priority = RE::ActionInput::Priority::kQueue;
				if (data->Process()) {
					return true;
				}
			}
			// ActorState's vfunc 0x15 (+0xA8): what the draw's and the sheathe's animation events call, with whether it is
			// drawn now. CommonLib names it with no parameter.
			using func_t = void (*)(RE::ActorState*, bool);
			(*reinterpret_cast<func_t**>(a_state))[0x15](a_state, false);
			return false;
		}
	}

	bool Tend(RE::Actor* a_actor, bool a_equipping)
	{
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		if (!state) {
			return false;
		}
		const auto weapon = static_cast<Weapon>(std::to_underlying(state->GetWeaponState()));
		const auto now = Clock::now();
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
		const bool there = !a_equipping && a_actor->Is3DLoaded() && a_actor->GetAnimationGraphManager(graph) && graph;
		std::uint64_t stuck = 0;
		{
			std::scoped_lock l{ lock };
			if (watches.size() > MANY) {
				std::erase_if(watches, [&](const auto& a_entry) { return now - a_entry.second.Seen() > FORGET_AFTER; });
			}
			auto& watch = watches[a_actor->GetFormID()];
			if (!watch.Due(weapon, there, Free(a_actor, state), now)) {
				return false;
			}
			stuck = watch.stuck;
		}
		if (!on) {
			logs::info("Players: {:08X}'s {} never ended (its weapon state stays {}); left so, as asked", a_actor->GetFormID(),
				weapon == Weapon::kDrawing ? "draw" : "sheathe", std::to_underlying(weapon));
			return false;
		}
		const bool taken = ForceEquip(a_actor, state);
		if (stuck <= 3) {
			logs::info("Players: {:08X}'s {} never ended: ended as the game ends its player's ({}; its weapon state {} -> {})", a_actor->GetFormID(),
				weapon == Weapon::kDrawing ? "draw" : "sheathe", taken ? "drawn" : "its graph would not have it drawn", std::to_underlying(weapon),
				std::to_underlying(state->GetWeaponState()));
		}
		return true;
	}

	void SetOn(bool a_on) { on = a_on; }
	bool On() { return on; }

	std::uint64_t StuckOf(const RE::Actor* a_actor)
	{
		std::scoped_lock l{ lock };
		const auto       it = a_actor ? watches.find(a_actor->GetFormID()) : watches.end();
		return it == watches.end() ? 0 : it->second.stuck;
	}
}
