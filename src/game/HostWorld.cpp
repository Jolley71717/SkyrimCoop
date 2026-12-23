#include "game/HostWorld.h"

#include "game/OldWords.h"
#include "game/QuestSync.h"
#include "game/SaveGuardRules.h"

#include <optional>

namespace HostWorld
{
	namespace
	{
		OldWords::Character          character;
		bool                         host = false;
		std::optional<std::uint32_t> loading;  // the character of the save being loaded, when the game's list names it

		bool Say(bool a_other, std::string_view a_how)
		{
			if (!a_other || !host) {
				return false;
			}
			logs::info("Session: our game hosts and is in another character's world now ({}): the doors and traps the session knows are the last world's and are not made in it",
				a_how);
			return true;
		}
	}

	void Welcomed(bool a_host)
	{
		host = a_host;
	}

	void Clear()
	{
		host = false;
	}

	void Playing()
	{
		if (const auto manager = RE::BGSSaveLoadManager::GetSingleton()) {
			character.Playing(manager->currentCharacterID);
		}
	}

	void Loading(std::string_view a_save)
	{
		loading.reset();
		const auto manager = RE::BGSSaveLoadManager::GetSingleton();
		if (!manager || a_save.empty()) {
			return;
		}
		for (const auto entry : manager->saveGameList) {
			if (entry && SaveGuardRules::SameSave(entry->fileName.c_str(), a_save)) {
				loading = entry->characterID;
			}
		}
	}

	bool Loaded()
	{
		const auto manager = RE::BGSSaveLoadManager::GetSingleton();
		const auto listed = std::exchange(loading, std::nullopt);
		const auto before = character.Ours();
		const auto now = listed.value_or(manager ? manager->currentCharacterID : 0u);
		const bool other = character.Loaded(now);
		logs::info("Load: the character's id is {:08X} ({}), before it {:08X}{}", now, listed ? "from the list of saves" : "from the game", before,
			now == 0 ? ": none, taken for another character" : "");
		return Say(other, now == 0 ? "a save without a character id" : "a load");
	}

	bool New()
	{
		loading.reset();
		const auto manager = RE::BGSSaveLoadManager::GetSingleton();
		character.New(manager ? manager->currentCharacterID : 0u);
		return Say(true, "a new game");
	}

	bool Late()
	{
		return host && QuestSync::OldWorld();
	}
}
