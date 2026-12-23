#include "game/QuitCrosshair.h"

namespace QuitCrosshair
{
	void LetGo()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto pick = RE::CrosshairPickData::GetSingleton();
		if (!player || !pick) {
			logs::info("Quit: the crosshair was not updated: no {}", player ? "crosshair data" : "player");
			return;
		}
		// The flat game's three handles, one after the other: +04 target, +08 target actor, +0C grab. This build's struct is laid out
		// for VR as well, so its members are not used (as in VirtualPad.cpp). 0 is the handle of nobody (+17EBE0).
		// engine-direct: the update below reads them and no frame follows that would pick again, +757A70
		std::memset(reinterpret_cast<std::byte*>(pick) + 0x04, 0, 3 * sizeof(std::uint32_t));
		// The game's own update (+757A70, ID 40621; SE +6B0570, 39535): it looks the target's handle up, by the call SKSE hooks, and
		// tells the HUD. With no handle the lookup gives nobody, and SKSE puts that in place of whom it held.
		using UpdateFn = void (*)(RE::PlayerCharacter*);
		static const REL::Relocation<UpdateFn> update{ REL::RelocationID(39535, 40621) };  // +757A70; SE +6B0570
		update(player);
		logs::info("Quit: the crosshair was updated with nobody under it");
	}
}
