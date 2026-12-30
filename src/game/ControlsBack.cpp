#include "game/ControlsBack.h"

#include "game/ControlsRule.h"
#include "game/GameThread.h"
#include "game/Looks.h"
#include "game/NewGame.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <initializer_list>
#include <mutex>
#include <optional>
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

		constexpr float AT_TRIGGER = 2000.0f;  // units from the trigger box's middle: a big box, and a step or two past it

		std::mutex          lock;  // watch, net, sceneClock, shared, foreign
		ControlsRule::Watch watch;
		ControlsRule::Net   net;
		ControlsRule::SceneClock sceneClock;
		bool                shared = false;    // this world is in a session, or was
		std::string         foreign;           // the plugin that is not the game's own whose script took the controls
		bool                games = false;     // a script took them, and none of another plugin's
		Clock::time_point   takenAt{};         // by the clock, not of play: a script says it from its own thread, and none runs in a menu
		Looks::Watcher      looks{ std::chrono::seconds{ 1 } };
		std::uint32_t       given = 0;
		std::string         last = "-";
		std::string         holds = "-";  // what holds them now, for the dev command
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
		// How far it is: its phase; nothing when none plays.
		std::optional<std::uint32_t> SceneOf(const RE::TESQuest* a_quest)
		{
			if (a_quest) {
				for (const auto* scene : a_quest->scenes) {
					if (scene && scene->isPlaying) {
						return scene->currentPhaseIndex;
					}
				}
			}
			return std::nullopt;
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
				const auto phase = SceneOf(RE::TESForm::LookupByEditorID<RE::TESQuest>(row.quest));
				here.scene = phase.has_value();
				here.phase = phase.value_or(0);
				here.current = quest->current;
			}
			return heres;
		}

		// Every scene that plays in this game, and its phase.
		ControlsRule::SceneClock::Playing ScenesThatPlay()
		{
			ControlsRule::SceneClock::Playing out;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto* quest : data->GetFormArray<RE::TESQuest>()) {
					if (!quest || !QuestFlags::Runs(*quest)) {
						continue;
					}
					for (const auto* scene : quest->scenes) {
						if (scene && scene->isPlaying) {
							out.emplace(scene->GetFormID(), scene->currentPhaseIndex);
						}
					}
				}
			}
			return out;
		}

		// Every scene of these quests, for ControlsRule::SceneClock.
		std::vector<std::uint32_t> ScenesOf(std::initializer_list<const char*> a_quests)
		{
			std::vector<std::uint32_t> out;
			for (const auto* name : a_quests) {
				if (const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(name)) {
					for (const auto* scene : quest->scenes) {
						if (scene) {
							out.push_back(scene->GetFormID());
						}
					}
				}
			}
			return out;
		}

		// The quests that run and have come to a stage, for the log: one of them took the controls.
		std::string Running()
		{
			std::string out;
			const auto  data = RE::TESDataHandler::GetSingleton();
			int         left = 40;
			if (data) {
				for (const auto* quest : data->GetFormArray<RE::TESQuest>()) {
					if (quest && QuestFlags::Runs(*quest) && quest->currentStage != 0 && left-- > 0) {
						const std::string_view name = quest->GetFormEditorID() ? quest->GetFormEditorID() : "";
						out += std::format(" {}:{}", name.empty() ? std::format("{:08X}", quest->GetFormID()) : std::string{ name }, quest->currentStage);
					}
				}
			}
			return out;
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

		// Read from the engine at each look (ControlsRule::Acts).
		bool CanAct(RE::PlayerCharacter* a_player, const RE::ControlMap& a_map)
		{
			const auto         controls = RE::PlayerControls::GetSingleton();
			const auto         handler = controls ? controls->GetActivateHandler() : nullptr;
			ControlsRule::Acts acts{ .map = a_map.IsActivateControlsEnabled(), .handler = !handler || !handler->disabled };
			const auto         target = !acts.handler && a_player ? a_player->AsMagicTarget() : nullptr;
			if (const auto list = target ? target->GetActiveEffectList() : nullptr) {
				using Archetype = RE::EffectArchetypes::ArchetypeID;
				for (auto* live : *list) {
					const auto effect = live ? live->GetBaseObject() : nullptr;
					acts.werewolf = acts.werewolf || (effect && effect->HasArchetype(Archetype::kWerewolf));
					acts.lord = acts.lord || (effect && effect->HasArchetype(Archetype::kVampireLord));
				}
			}
			return ControlsRule::CanAct(acts);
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
		const auto map = RE::ControlMap::GetSingleton();
		if (!looks.Due() || !map) {
			return;
		}
		const auto now = looks.Played();
		const auto ui = RE::UI::GetSingleton();
		if (!std::exchange(named, true)) {
			std::string none;
			for (const auto& row : ROWS) {
				if (!QuestSync::StagesHere(row.quest, row.take, row.give)) {
					none += std::format(" {}", row.quest);
				}
			}
			logs::info("Quests: watching the controls for {} stages; quests this game does not have:{}", ROWS.size(), none.empty() ? " none" : none);
		}
		const bool inSession = Looks::InSession();
		const auto player = RE::PlayerCharacter::GetSingleton();
		ControlsRule::Player ours;
		ours.canMove = map->IsMovementControlsEnabled();
		ours.busy = !ours.canMove && Busy(player, ui);
		ours.moved = !ours.canMove && Moved(player, ui);
		ours.seated = !ours.canMove && Seated(player);
		const auto heres = Look(player);
		const auto playing = ScenesThatPlay();
		bool       scenes = false;
		const auto back = [&] {
			std::lock_guard guard{ lock };
			scenes = sceneClock.GoesOn(playing, now);  // each time, for how long each has stood
			return watch.Look(ours, heres, now);
		}();
		if (!back) {
			ControlsRule::Net::Now all{ .canMove = ours.canMove, .canAct = CanAct(player, *map) };
			const auto             temple = QuestSync::StagesHere("DLC1_BF_DunTempleQST", 700, 810);
			all.takes = temple && temple->first;
			if (!all.canMove || !all.canAct) {
				const auto chantry = QuestSync::StagesHere("DLC1VQ07", 135, 135);
				all.gives = chantry && chantry->first;
				all.busy = Busy(player, ui) || NewGame::InOpening();
				const bool moved = Moved(player, ui);
				const bool seated = Seated(player);
				const auto hall = ScenesOf({ "DLC1_BF_DunTempleQST", "DLC1VQ07" });
				all.held = moved || seated || scenes;
				std::string by = std::format("{}{}{}", all.busy ? "busy," : "", moved ? "moved," : "", seated ? "seated," : "");
				{
					std::lock_guard guard{ lock };
					all.there = moved || seated || sceneClock.GoesOn(hall);
					for (const auto scene : sceneClock.Going()) {
						by += std::format("{:08X},", scene);
					}
				}
				for (std::size_t k = 0; k < ROWS.size(); ++k) {
					if (ControlsRule::Holds(ROWS[k], heres[k])) {
						all.held = true;
						by += std::format("{},", ROWS[k].quest);
					}
				}
				std::lock_guard guard{ lock };
				holds = by.empty() ? "-" : by;
			} else {
				std::lock_guard guard{ lock };
				holds = "-";
			}
			std::string taker;
			const auto  what = [&] {
				std::lock_guard guard{ lock };
				shared = shared || inSession;
				if (all.canMove && all.canAct && Clock::now() - takenAt > ControlsRule::JUST_TAKEN) {
					foreign.clear();  // it gave them back
					games = false;
				}
				all.shared = shared;
				all.foreign = !foreign.empty();
				all.games = games && foreign.empty();
				taker = foreign;
				return net.Look(all, now);
			}();
			if (what == ControlsRule::Net::Do::kLeave) {
				logs::info("Quests: our player's controls are off, and are left alone until they have been on for {} s: {}", ControlsRule::LASTING.count(),
					taker.empty() ? "they went again, or never came, when they were given back" : std::format("a script of {} took them", taker));
			}
			if (what == ControlsRule::Net::Do::kGive) {
				GiveAll();
				++given;
				last = "-";
				logs::warn("Quests: our player's controls were off for long (movement {}, activating {}) and nothing to be seen holds them: given back ({} so far). Quests that run:{}",
					all.canMove ? "on" : "off", all.canAct ? "on" : "off", given, Running());
			}
			return;
		}
		{
			std::lock_guard guard{ lock };
			net.Given();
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
		net.Forget();
		sceneClock.Forget();
		shared = false;
		foreign.clear();
		games = false;
	}

	void Taken(std::string a_plugin)
	{
		std::lock_guard guard{ lock };
		takenAt = Clock::now();
		games = true;
		if (!a_plugin.empty()) {
			foreign = std::move(a_plugin);
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::uint8_t world = 0;
		const auto   bytes = [&] {
			std::lock_guard guard{ lock };
			world = static_cast<std::uint8_t>((shared ? 1 : 0) | (net.Left() ? 2 : 0));
			return watch.Save();
		}();
		if (world != 0 && (!a_intf->OpenRecord(COSAVE_SHARED, COSAVE_SHARED_VERSION) || !a_intf->WriteRecordData(&world, 1))) {
			logs::warn("Co-save: could not write whether this world was in a session");
			GameThread::SaveFailed();
		}
		if (!bytes.empty() && (!a_intf->OpenRecord(COSAVE_CONTROLS, COSAVE_CONTROLS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size())))) {
			logs::warn("Co-save: could not write which quest holds our player's controls");
			GameThread::SaveFailed();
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

	void WasShared()
	{
		std::lock_guard guard{ lock };
		shared = true;
	}

	void ReadShared(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::uint8_t world = 0;
		if (a_version != COSAVE_SHARED_VERSION || a_length != 1 || a_intf->ReadRecordData(&world, 1) != 1) {
			logs::warn("Co-save: whether this world was in a session can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::lock_guard guard{ lock };
		shared = (world & 1) != 0;
		net.Loaded((world & 2) != 0);
	}

	std::string Describe()
	{
		const auto map = RE::ControlMap::GetSingleton();
		const auto player = RE::PlayerCharacter::GetSingleton();
		using Flag = RE::PlayerCharacter::ByCharGenFlag;
		const auto held = [&](Flag a_flag) { return player && player->GetGameStatsData().byCharGenFlag.any(a_flag) ? 0 : 1; };
		const int  acts = map && player ? (CanAct(player, *map) ? 1 : 0) : -1;
		std::lock_guard guard{ lock };
		return std::format("movement={} saving={} waiting={} off={} given={} last={} activating={} holds={}", map ? (map->IsMovementControlsEnabled() ? 1 : 0) : -1, held(Flag::kDisableSaving), held(Flag::kDisableWaiting),
			std::chrono::duration_cast<std::chrono::seconds>(watch.Off()).count(), given, last, acts, holds);
	}
}
