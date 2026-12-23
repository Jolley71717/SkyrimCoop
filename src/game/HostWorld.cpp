#include "game/HostWorld.h"

#include "game/OldWords.h"
#include "game/QuestSync.h"

#include <utility>

namespace HostWorld
{
	namespace
	{
		OldWords::Character character;
		OldWords::Late      late;
		bool                host = false;
		std::uint32_t       loading = 0;  // the character of the save being loaded, by its name (0: not known)

		std::uint32_t GameSays()
		{
			const auto manager = RE::BGSSaveLoadManager::GetSingleton();
			return manager ? manager->currentCharacterID : 0u;
		}

		bool Say(bool a_other, std::string_view a_how)
		{
			if (!a_other || !host) {
				return false;
			}
			late.NewWorld();
			logs::info("Session: our game hosts and is in another character's world now ({}): the doors and traps the session knows are the last world's and are not made in it",
				a_how);
			return true;
		}
	}

	void Welcomed(bool a_host)
	{
		host = a_host;
		late.Clear();
	}

	void Clear()
	{
		host = false;
		late.Clear();
	}

	void Playing()
	{
		character.Playing(GameSays());
		late.Tick(QuestSync::OldWorld());
	}

	void Loading(std::string_view a_save)
	{
		loading = OldWords::CharacterOf(a_save);
	}

	bool Loaded(bool a_worked)
	{
		// The game's own current id is the last character's still as SKSE says the load is done: the save's name has the new one.
		const auto now = std::exchange(loading, 0u);
		if (!a_worked) {
			return false;  // failed, or answered No as content is missing: no other world came
		}
		const auto before = character.Ours();
		const bool other = character.Loaded(now);
		logs::info("Load: the save is of character {:08X}, before it {:08X}{}", now, before, now == 0 || before == 0 ? " (0: not known, taken for the same)" : "");
		return Say(other, "a load");
	}

	bool New()
	{
		loading = 0;
		character.New(GameSays());
		return Say(true, "a new game");
	}

	bool Late()
	{
		return late.Is(host && QuestSync::OldWorld());
	}
}
