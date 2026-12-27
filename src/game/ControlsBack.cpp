#include "game/ControlsBack.h"

#include "game/ControlsRule.h"
#include "game/LocalPlayer.h"
#include "game/QuestSync.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace ControlsBack
{
	using namespace std::string_literals;

	namespace
	{
		using ControlsRule::Clock;
		using ControlsRule::ROWS;

		constexpr auto  LOOK_EVERY = std::chrono::seconds{ 1 };
		constexpr float AT_TRIGGER = 2000.0f;  // units from the trigger box's middle: a big box, and a step or two past it

		std::mutex          lock;  // watch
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

		bool AtSpot(const RE::PlayerCharacter* a_player, const ControlsRule::Spot& a_spot)
		{
			const auto cell = a_player->GetParentCell();
			const auto world = a_player->GetWorldspace();
			const bool there = a_spot.space != 0 && cell && (cell->IsInteriorCell() ? cell->GetFormID() == a_spot.space : world && world->GetFormID() == a_spot.space);
			return there && a_player->GetPosition().GetDistance({ a_spot.x, a_spot.y, a_spot.z }) <= a_spot.reach;
		}

		// A scene of the quest plays in this game (BGSScene::isPlaying, as Scene.IsPlaying answers).
		bool ScenePlays(std::string_view a_quest)
		{
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_quest);
			return quest && std::ranges::any_of(quest->scenes, [](const RE::BGSScene* a_scene) { return a_scene && a_scene->isPlaying; });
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
				here.past = row.past != 0 && quest->current >= row.past;
				here.atTrigger = AtTrigger(a_player, row.trigger) || AtSpot(a_player, row.spot);
				here.inHall = row.hall == 0 || !cell || cell->GetFormID() == row.hall;
				here.scene = ScenePlays(row.quest);
				here.current = quest->current;
			}
			return heres;
		}

		// Something of the game's own has our player: it is left to end first.
		bool Busy(RE::PlayerCharacter* a_player, RE::UI* a_ui)
		{
			const auto state = a_player->AsActorState();
			if (a_player->IsDead() || a_player->IsInKillMove() || (state && state->IsBleedingOut())) {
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

		// The game moves our player itself, or fades the screen. The fader menu is always open: it says itself whether a fade goes on
		// (its byte 0x38, asked at +92BF20).
		bool Moved(RE::PlayerCharacter* a_player, RE::UI* a_ui)
		{
			const auto fader = a_ui ? a_ui->GetMenu<RE::FaderMenu>() : nullptr;
			return a_player->GetPlayerFlags().aiControlledToPos || a_player->GetPlayerFlags().aiControlledPackage || (fader && fader->GetRuntimeData().isActive);
		}

		bool Seated(RE::PlayerCharacter* a_player)
		{
			const auto state = a_player->AsActorState();
			return a_player->IsOnMount() || (state && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal);
		}

		bool Call(const char* a_function, RE::BSScript::IFunctionArguments* a_arguments)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm && vm->DispatchStaticCall("Game", a_function, a_arguments, none);
		}

		// The functions the quests' own fragments call. Game.EnablePlayerControls (+A23FC0), with a fragment's own words: the
		// controls on (+CEFAA0, in the set a down put aside too), activating, the journal, the view. It ends nothing else:
		// a scene, an animation, a seat and the camera are not its. Game.SetInChargen gives saving and waiting back, only for
		// a quest whose taking stage took them (the Elder Scroll's vision and a beast's change use the same two flags).
		bool Give(const ControlsRule::Row& a_row)
		{
			const bool all = a_row.all;
			// movement, fighting, camera, looking, sneaking, menu, activate, journal, the point of view's kind
			const bool asked = Call("EnablePlayerControls",
				RE::MakeFunctionArguments(true, bool{ all }, bool{ all }, bool{ all }, bool{ all }, bool{ all }, true, bool{ all }, std::int32_t{ 0 }));
			return (!a_row.saving || Call("SetInChargen", RE::MakeFunctionArguments(false, false, false))) && asked;
		}
	}

	void GiveAll()
	{
		(void)Give(ControlsRule::Row{});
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
		ours.moved = !ours.canMove && Moved(player, ui);
		ours.seated = !ours.canMove && Seated(player);
		const auto heres = Look(player);
		const auto back = [&] {
			std::lock_guard guard{ lock };
			return watch.Look(ours, heres, now);
		}();
		if (!back) {
			return;
		}
		const auto& row = ROWS[back->row];
		if (back->why == ControlsRule::Why::kGivenUp) {
			logs::warn("Quests: our player still cannot move: the controls {} took were given back {} times for nothing; left alone until they have been on for {} s",
				row.quest, ControlsRule::MOST_TRIES, ControlsRule::LASTING.count());
			return;
		}
		const bool asked = Give(row);
		++given;
		last = std::string{ row.quest };
		const auto why = back->why == ControlsRule::Why::kNotThere ?
		                     std::format("its stage {} took them for a scene our player is not at", row.take) :
		                 back->why == ControlsRule::Why::kSceneOver ?
		                     std::format("{} took them, and nothing of its scene goes on here any more", row.take != 0 ? std::format("its stage {}", row.take) : "its trigger"s) :
		                 back->why == ControlsRule::Why::kPassed ?
		                     std::format("its stage {}, which gives them back, was left out here and the quest is past it", row.give) :
		                     std::format("its stage {}, which gives them back, is done already", row.give);
		logs::warn("Quests: our player could not move for {} s: {} {}; the controls are {} ({} so far)", row.wait.count(), row.quest, why,
			asked ? (row.saving ? "given back, saving and waiting too" : "given back") : "still off, the script engine did not take the call", given);
	}

	void ForgetWorld()
	{
		std::lock_guard guard{ lock };
		watch.Forget();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		const auto bytes = [] {
			std::lock_guard guard{ lock };
			return watch.Save();
		}();
		if (!bytes.empty() && (!a_intf->OpenRecord(COSAVE_CONTROLS, COSAVE_CONTROLS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size())))) {
			logs::warn("Co-save: could not write which quest holds our player's controls");
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t   MOST = 4096;
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_CONTROLS_VERSION && a_length <= MOST) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		std::lock_guard guard{ lock };
		if (bytes.empty() || !watch.Load(bytes)) {
			logs::warn("Co-save: which quest held our player's controls can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		logs::info("Co-save: a quest held our player's controls as this was saved; should it not give them back, we do");
	}

	std::string Describe()
	{
		const auto map = RE::ControlMap::GetSingleton();
		const auto player = RE::PlayerCharacter::GetSingleton();
		using Flag = RE::PlayerCharacter::ByCharGenFlag;
		const auto held = [&](Flag a_flag) { return player && player->GetGameStatsData().byCharGenFlag.any(a_flag) ? 0 : 1; };
		std::lock_guard guard{ lock };
		return std::format("movement={} saving={} waiting={} off={} given={} last={}", map ? (map->IsMovementControlsEnabled() ? 1 : 0) : -1, held(Flag::kDisableSaving), held(Flag::kDisableWaiting),
			std::chrono::duration_cast<std::chrono::seconds>(watch.Off()).count(), given, last);
	}
}
