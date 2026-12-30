#include "game/CartTie.h"

#include "game/CartTieRules.h"

#include <string_view>

namespace CartTie
{
	namespace
	{
		using DetachFn = void (*)(RE::TESObjectREFR*);

		// The controller by which a reference follows another, as the game looks for it (+EEB7A0), but by its type's name.
		bool Tied(const RE::NiAVObject* a_root)
		{
			for (auto one = a_root ? a_root->controllers.get() : nullptr; one; one = one->GetNext()) {
				const auto type = one->GetRTTI();
				if (type && type->GetName() && std::string_view{ type->GetName() } == "REFRSyncController") {
					return true;
				}
			}
			return false;
		}
	}

	void BeforeLoad()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		// Both of our player's 3D roots are tied, and untied, together.
		const auto                  cart = player->GetActorRuntimeData().unk1E8;
		const CartTieRules::Carried carried{ .tied = Tied(player->Get3D(false)) || Tied(player->Get3D(true)), .cart = cart != 0, .mount = player->IsOnMount() };
		if (CartTieRules::AtLoad(carried) == CartTieRules::Do::kNothing) {
			return;
		}
		static REL::Relocation<DetachFn> detach{ REL::RelocationID(19911, 20313) };  // +304FD0; SE +2AAE00
		detach(player);
		logs::info("Load: our player was tied to what carried them ({}): untied before the world goes{}", carried.cart ? "a cart" : "no cart named",
			Tied(player->Get3D(false)) || Tied(player->Get3D(true)) ? ", BUT IS STILL" : "");
	}
}
