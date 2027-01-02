#include "game/HostRules.h"

#include "Text.h"

#include <atomic>
#include <format>
#include <optional>

namespace HostRules
{
	namespace
	{
		std::atomic<bool>          friendlyFire{ false };
		std::atomic<bool>          duels{ false };
		std::atomic<std::uint16_t> downSeconds{ Protocol::Rules{}.downSeconds };
		std::atomic<bool>          groupUp{ Protocol::Rules{}.groupUp };
		std::atomic<bool>          menusRunOn{ false };  // on by the host's word alone, so never outside a session
		std::uint8_t               difficulty = Protocol::Rules::OWN_DIFFICULTY;  // main thread
		bool                       difficultySet = false;                         // the field holds ours
		std::uint64_t              difficultySets = 0;

		std::optional<std::int32_t> OwnDifficulty()
		{
			const auto prefs = RE::INIPrefSettingCollection::GetSingleton();
			const auto setting = prefs ? prefs->GetSetting("iDifficulty:GamePlay") : nullptr;
			return setting ? std::optional{ setting->GetInteger() } : std::nullopt;
		}

		void OwnBack()
		{
			if (!difficultySet) {
				return;
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto own = OwnDifficulty();
			if (!player || !own) {
				logs::warn("HostRules: the player's own difficulty can't be read: it comes back at the next load");
			} else {
				player->GetGameStatsData().difficulty = *own;
				logs::info("HostRules: our player's own difficulty again ({})", *own);
			}
			difficultySet = false;
		}
	}

	void Heard(const Protocol::Rules& a_rules)
	{
		if (friendlyFire.exchange(a_rules.friendlyFire) != a_rules.friendlyFire) {
			const auto notice = a_rules.friendlyFire ? Text::Get("notice.friendly_fire_on") : Text::Get("notice.friendly_fire_off");
			RE::SendHUDMessage::ShowHUDMessage(notice.c_str());
		}
		if (duels.exchange(a_rules.duels) != a_rules.duels) {
			const auto notice = Text::Get(a_rules.duels ? "notice.duels_on" : "notice.duels_off");
			RE::SendHUDMessage::ShowHUDMessage(notice.c_str());
		}
		downSeconds = a_rules.downSeconds;
		groupUp = a_rules.groupUp;
		menusRunOn = a_rules.menusRunOn;
		difficulty = a_rules.difficulty;
		if (difficulty == Protocol::Rules::OWN_DIFFICULTY) {
			OwnBack();
		}
		logs::info("HostRules: {}", Describe());
	}

	void Frame()
	{
		if (difficulty == Protocol::Rules::OWN_DIFFICULTY) {
			return;
		}
		if (const auto player = RE::PlayerCharacter::GetSingleton()) {
			if (auto& now = player->GetGameStatsData().difficulty; now != difficulty) {
				now = difficulty;
				++difficultySets;
			}
			difficultySet = true;
		}
	}

	void Clear()
	{
		friendlyFire = false;
		duels = false;
		downSeconds = Protocol::Rules{}.downSeconds;
		groupUp = Protocol::Rules{}.groupUp;
		menusRunOn = false;
		difficulty = Protocol::Rules::OWN_DIFFICULTY;
		OwnBack();
	}

	bool FriendlyFire()
	{
		return friendlyFire.load(std::memory_order_relaxed);
	}

	bool Duels()
	{
		return duels.load(std::memory_order_relaxed);
	}

	bool GroupUp()
	{
		return groupUp.load(std::memory_order_relaxed);
	}

	bool MenusRunOn()
	{
		return menusRunOn.load(std::memory_order_relaxed);
	}

	std::chrono::seconds DownFor()
	{
		return std::chrono::seconds{ downSeconds.load(std::memory_order_relaxed) };
	}

	std::string Describe()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto own = OwnDifficulty();
		return std::format("friendlyFire={} downSeconds={} difficulty={} playing={} ownDifficulty={} sets={} duels={} groupUp={} menusRunOn={}", FriendlyFire() ? 1 : 0, DownFor().count(),
			difficulty == Protocol::Rules::OWN_DIFFICULTY ? std::string{ "own" } : std::to_string(difficulty),
			player ? std::to_string(player->GetGameStatsData().difficulty) : std::string{ "none" }, own ? std::to_string(*own) : std::string{ "unknown" }, difficultySets, Duels() ? 1 : 0, GroupUp() ? 1 : 0, MenusRunOn() ? 1 : 0);
	}
}
