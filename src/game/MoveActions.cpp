#include "game/MoveActions.h"

namespace MoveActions
{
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
}
