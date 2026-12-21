#include "game/MoveActions.h"

#ifdef GetObject
#	undef GetObject
#endif

namespace MoveActions
{
	namespace
	{
		// A default action tried on an actor as the engine tries its own: +6DFBC0 (ID 38949), TESActionData::Process.
		bool Try(RE::Actor* a_actor, RE::DEFAULT_OBJECT a_which)
		{
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			const auto action = objects ? objects->GetObject<RE::BGSAction>(a_which) : nullptr;
			const std::unique_ptr<RE::TESActionData> data{ action ? RE::TESActionData::Create() : nullptr };
			if (!data) {
				return false;
			}
			data->source.reset(a_actor);
			data->action = action;
			data->priority = RE::ActionInput::Priority::kTry;
			return data->Process();
		}
	}

	bool Jump(RE::Actor* a_actor)
	{
		const auto controller = a_actor ? a_actor->GetCharController() : nullptr;
		if (!controller || controller->context.currentState != RE::hkpCharacterStateType::kOnGround) {
			return false;
		}
		// The jump the player's jump button makes (JumpHandler +7B3150, ID 42423; SE +7090A0): for any other actor it
		// performs ActionJump (56) by a TESActionData, and only when that is taken gives the controller its jump
		// (+10645E0, ID 78262; SE +DBEEE0): the wanted state 1 and the height, the game's own setting times the scale.
		using Fn = void (*)(RE::Actor*);
		static REL::Relocation<Fn> jump{ REL::RelocationID(36271, 37257) };  // +675110; SE +5D1F80
		jump(a_actor);
		return controller->wantState == RE::hkpCharacterStateType::kJumping;
	}

	bool Sneak(RE::Actor* a_actor, bool a_on, bool a_force)
	{
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		if (!state) {
			return false;
		}
		// The action's idles go by the engine's own answer (IsSneaking): told already what is asked for, it would do the opposite.
		if (state->IsSneaking() == a_on) {
			SetSneaking(a_actor, !a_on);
		}
		DropSpeeds(a_actor);
		// SneakStart or SneakStop taken by an action calls SetSneaking itself (+6E2250, ID 39004), unless the actor is one it
		// leaves alone; the engine's own ways out of sneaking call it after the action too (+75A660, +759E50).
		const bool taken = Try(a_actor, RE::DEFAULT_OBJECT::kActionSneak);
		if (state->IsSneaking() != a_on && (taken || !a_on || a_force)) {
			SetSneaking(a_actor, a_on);
		}
		DropSpeeds(a_actor);
		return taken;
	}

	void SetSneaking(RE::Actor* a_actor, bool a_on)
	{
		using Fn = void (*)(RE::Actor*, bool);
		static REL::Relocation<Fn> set{ REL::RelocationID(36926, 37951) };  // +6AEE40; SE +6089E0
		set(a_actor, a_on);
	}

	bool Sprint(RE::Actor* a_actor, bool a_start)
	{
		return Try(a_actor, a_start ? RE::DEFAULT_OBJECT::kActionSprintStart : RE::DEFAULT_OBJECT::kActionSprintStop);
	}

	void DropSpeeds(RE::Actor* a_actor)
	{
		using Fn = void (*)(RE::Actor*);
		static REL::Relocation<Fn> drop{ REL::RelocationID(36585, 37592) };  // +692580; SE +5ED420
		drop(a_actor);
	}
}
