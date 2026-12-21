#include "game/SaveCheck.h"

#include "game/SaveCheckRules.h"

namespace SaveCheck
{
	namespace
	{
		// The engine's own "can save now", which its save asks first (+6231F0, ID 35734; SE +587960, ID 34824): on the save
		// manager, only reading.
		bool EngineCan(RE::BGSSaveLoadManager* a_manager)
		{
			// thread: only reads: the engine's own question whether it can save, +6231F0
			using func_t = bool (*)(RE::BGSSaveLoadManager*);
			static REL::Relocation<func_t> func{ REL::RelocationID(34824, 35734) };  // +6231F0; SE +587960
			return func(a_manager);
		}

		// Whether the player is in the engine's registry of paired actors (a kill move): +6231F0 asks it with the player's
		// handle (+5503F0, ID 32808; SE +4ED8E0, ID 32054, which only reads, under the registry's own lock), on the registry
		// at ID 401100 (SE 514960).
		bool Paired(RE::PlayerCharacter* a_player)
		{
			// thread: only reads, under the registry's own lock, +5503F0
			using func_t = bool (*)(void*, std::uint32_t*);
			static REL::Relocation<void**> registry{ REL::RelocationID(514960, 401100) };  // +31DF410; SE +2EFF990
			static REL::Relocation<func_t> func{ REL::RelocationID(32054, 32808) };    // +5503F0; SE +4ED8E0
			if (!*registry) {
				return false;
			}
			std::uint32_t handle = a_player->GetHandle().native_handle();
			return func(*registry, &handle);
		}
	}

	std::string Command()
	{
		// thread: writes its own answer's lifeState, not the game's
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto manager = RE::BGSSaveLoadManager::GetSingleton();
		if (!player || !manager || !player->Is3DLoaded()) {
			return "error: not in the world";
		}
		SaveCheckRules::State s;
		s.engineCan = EngineCan(manager);
		s.lifeState = static_cast<std::uint32_t>(std::to_underlying(player->AsActorState()->GetLifeState()));
		s.savingDisabled = player->GetGameStatsData().byCharGenFlag.any(RE::PlayerCharacter::ByCharGenFlag::kDisableSaving);
		const auto vats = RE::VATS::GetSingleton();
		s.vats = vats && vats->mode != RE::VATS::VATS_MODE::kNone;
		s.mounting = player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount);
		s.paired = Paired(player);
		if (const auto camera = RE::PlayerCamera::GetSingleton()) {
			const auto& data = camera->GetRuntimeData();
			const auto  current = camera->currentState.get();
			const auto  furniture = data.cameraStates[RE::CameraStates::kFurniture].get();
			s.animatedCamera = current && current == data.cameraStates[RE::CameraStates::kAnimated].get();
			s.transitionCamera = current && current == data.cameraStates[RE::CameraStates::kPCTransition].get();
			s.furnitureCamera = furniture && current == furniture;
			for (const auto state : data.tempReturnStates) {
				s.furnitureCamera = s.furnitureCamera || (furniture && state == furniture);
			}
		}
		// the UI's own test (+1169700, ID 82077): every open menu allows saving. The ones that do not are named from the menu
		// map (registered once; its menus only read, never held), not the stack the main thread changes as menus open.
		if (const auto ui = RE::UI::GetSingleton()) {
			s.menuBlocks = ui->menuStack.size() != ui->numAllowSaving;
			for (const auto& [key, entry] : ui->menuMap) {
				const auto menu = entry.menu.get();
				if (menu && menu->OnStack() && !menu->AllowSaving()) {
					std::string name = key.c_str();
					std::ranges::replace(name, ' ', '_');
					s.menus += (s.menus.empty() ? "" : "+") + name;
				}
			}
		}
		return SaveCheckRules::Reply(s);
	}
}
