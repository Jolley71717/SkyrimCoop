#include "game/ControlsBack.h"

#include "game/ControlsRule.h"
#include "game/LocalPlayer.h"
#include "game/QuestSync.h"

#include <chrono>
#include <format>
#include <string>
#include <utility>

namespace ControlsBack
{
	namespace
	{
		using ControlsRule::Clock;
		using ControlsRule::ROWS;

		constexpr auto  LOOK_EVERY = std::chrono::seconds{ 1 };
		constexpr float AT_TRIGGER = 2000.0f;  // units from the trigger box's middle: a big box, and a step or two past it

		ControlsRule::Watch watch;
		Clock::time_point   nextLook{};
		std::uint32_t       given = 0;
		std::string         last = "-";
		bool                named = false;  // the quests not found were said

		bool AtTrigger(const RE::PlayerCharacter* a_player, std::uint32_t a_trigger)
		{
			const auto trigger = a_trigger != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_trigger) : nullptr;
			const auto theirs = trigger ? trigger->GetParentCell() : nullptr;
			const auto ours = a_player->GetParentCell();
			if (!theirs || !ours) {
				return false;
			}
			const bool same = theirs == ours || (!theirs->IsInteriorCell() && !ours->IsInteriorCell() && trigger->GetWorldspace() == a_player->GetWorldspace());
			return same && trigger->GetPosition().GetDistance(a_player->GetPosition()) <= AT_TRIGGER;
		}

		ControlsRule::Watch::Heres Look(const RE::PlayerCharacter* a_player)
		{
			ControlsRule::Watch::Heres heres{};
			const auto                 cell = a_player->GetParentCell();
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				const auto& row = ROWS[k];
				const auto  quest = QuestSync::StagesHere(row.quest, row.take, row.give);
				if (!quest) {
					continue;
				}
				auto& here = heres[k];
				here.running = quest->running;
				here.taken = quest->first;
				here.given = quest->second;
				here.atTrigger = AtTrigger(a_player, row.trigger);
				here.inHall = row.hall == 0 || !cell || cell->GetFormID() == row.hall;
			}
			return heres;
		}

		// Something of the game's own has our player: it is left to end first.
		bool Busy(RE::PlayerCharacter* a_player, RE::UI* a_ui)
		{
			const auto state = a_player->AsActorState();
			if (a_player->IsDead() || a_player->IsInKillMove() || (state && state->IsBleedingOut()) || a_player->GetPlayerFlags().aiControlledToPos ||
				a_player->GetPlayerFlags().aiControlledPackage) {
				return true;
			}
			if (a_ui && (a_ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) || a_ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME))) {
				return true;
			}
			const auto scene = a_player->GetCurrentScene();
			const auto quest = scene ? scene->parentQuest : nullptr;
			const std::string_view name = quest && quest->GetFormEditorID() ? quest->GetFormEditorID() : "";
			return scene && std::ranges::none_of(ROWS, [&](const ControlsRule::Row& a_row) { return a_row.quest == name; });
		}

		// The function the quests' own fragments call, Game.EnablePlayerControls (+A23FC0), with a fragment's own words: the
		// controls on (+CEFAA0, in the set a down put aside too), activating, the journal, the view. It ends nothing else:
		// a scene, an animation, a seat and the camera are not its.
		bool Give(bool a_all)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			// movement, fighting, camera, looking, sneaking, menu, activate, journal, the point of view's kind
			return vm && vm->DispatchStaticCall("Game", "EnablePlayerControls",
							 RE::MakeFunctionArguments(true, bool{ a_all }, bool{ a_all }, bool{ a_all }, bool{ a_all }, bool{ a_all }, true, bool{ a_all }, std::int32_t{ 0 }), none);
		}
	}

	void Frame()
	{
		const auto now = Clock::now();
		if (now < nextLook) {
			return;
		}
		const auto ui = RE::UI::GetSingleton();
		const auto map = RE::ControlMap::GetSingleton();
		if (!map || !LocalPlayer::InWorld() || (ui && ui->GameIsPaused())) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		if (!std::exchange(named, true)) {
			std::string none;
			for (const auto& row : ROWS) {
				if (!QuestSync::StagesHere(row.quest, row.take, row.give)) {
					none += std::format(" {}", row.quest);
				}
			}
			logs::info("Quests: watching the controls for {} stages; quests this game does not have:{}", ROWS.size(), none.empty() ? " none" : none);
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		ControlsRule::Player ours;
		ours.canMove = map->IsMovementControlsEnabled();
		ours.busy = !ours.canMove && Busy(player, ui);
		const auto back = watch.Look(ours, Look(player), now);
		if (!back) {
			return;
		}
		const auto& row = ROWS[back->row];
		const bool  asked = Give(row.all);
		++given;
		last = std::string{ row.quest };
		const auto why = back->why == ControlsRule::Why::kNotThere ?
		                     std::format("its stage {} took them for a scene our player is not at", row.take) :
		                     std::format("its stage {}, which gives them back, is done already", row.give);
		logs::warn("Quests: our player could not move for {} s: {} {}; the controls are {} ({} so far)", row.wait.count(), row.quest, why,
			asked ? "given back" : "still off, the script engine did not take the call", given);
	}

	void ForgetWorld() { watch.Forget(); }

	std::string Describe()
	{
		const auto map = RE::ControlMap::GetSingleton();
		return std::format("movement={} off={} given={} last={}", map ? (map->IsMovementControlsEnabled() ? 1 : 0) : -1,
			std::chrono::duration_cast<std::chrono::seconds>(watch.Off()).count(), given, last);
	}
}
