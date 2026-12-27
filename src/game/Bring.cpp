#include "game/Apocrypha.h"
#include "game/Bring.h"

#include "ActionLog.h"
#include "Config.h"
#include "Text.h"
#include "game/BringRules.h"
#include "game/Crossings.h"
#include "game/LocalPlayer.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/TravelRules.h"

#include <array>
#include <atomic>
#include <deque>
#include <format>
#include <map>

namespace Bring
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Answer = BringRules::Answer;

		std::atomic<bool>             keyPressed{ false };  // the bring key, since the last frame
		std::atomic<bool>             asked{ false };       // the menu's row or the dev channel, since the last frame
		bool                          installed = false;
		BringRules::Cooldown          cooldown;
		std::deque<Protocol::Bring>   asksHeard;  // friends' asks, answered next frame (with the send there)
		std::uint64_t                 asksSent = 0;
		std::uint64_t                 asksWaited = 0;  // presses inside the cooldown
		std::uint64_t                 asksAlone = 0;   // presses with no friend in the session
		std::uint64_t                 heard = 0;       // friends' asks heard
		std::uint64_t                 went = 0;        // ... that moved our player
		std::map<Answer, std::uint64_t> refusedHere;    // ... that we refused, by reason
		std::uint64_t                 came = 0;        // friends' answers to our asks: came
		std::map<Answer, std::uint64_t> refusedThere;   // ... refused, by reason
		std::string                   last = "none";   // the last thing done, for the dev channel

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		std::string Who(std::uint32_t a_playerId)
		{
			auto name = RemotePlayers::NameOf(a_playerId);
			return name.empty() ? std::format("Player {}", a_playerId) : name;
		}

		class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto key = Config::Get().bringKey;
				for (auto event = a_event ? *a_event : nullptr; key != 0 && event; event = event->next) {
					if (event->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || event->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					const auto button = event->AsButtonEvent();
					if (button && button->GetIDCode() == key && button->IsDown()) {
						keyPressed = true;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// A menu our player is in: one that pauses the game (the inventory, the map, the journal, a container, barter,
		// the favorites, lockpicking, the console, a message box: UI's numPausesGame), or one that does not but holds the player:
		// a conversation, and crafting (a forge, an alchemy table: its menu has no pause flag, +916040).
		bool InMenu()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui) {
				return false;
			}
			return ui->GameIsPaused() || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) || ui->IsMenuOpen(RE::CraftingMenu::MENU_NAME);
		}

		// The engine's move of a reference into a cell or worldspace at a spot (SE 1.7.104 +A5D370, what the console's and
		// Papyrus' MoveTo end in; CommonLibSSE-NG keeps it private, as CellKeep.cpp calls it). For the player it does not
		// place them at once: it queues the move (the world when one is given, else the interior cell) through +743E50,
		// the same queue Game.FastTravel fills, so the game loads the place behind its loading screen.
		void MoveInto(RE::TESObjectREFR* a_ref, RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_world, const RE::NiPoint3& a_position, const RE::NiPoint3& a_angle)
		{
			using func_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };  // +A5D370; SE +9AE5C0
			func(a_ref, RE::ObjectRefHandle{}, a_cell, a_world, Numbers::Point(a_position, a_ref->GetPosition(), "where our player goes"), Numbers::Turn(a_angle, RE::NiPoint3{}, "the way our player faces there"));
		}

		// The asker's stand-in in our game, when it is in the world here (loaded, in a cell, not being taken out).
		RE::NiPointer<RE::Actor> StandInHere(std::uint32_t a_asker)
		{
			auto standIn = RemotePlayers::StandInOf(a_asker);
			if (!standIn || !standIn->Is3DLoaded() || !standIn->GetParentCell() || standIn->IsDisabled() || standIn->IsMarkedForDeletion()) {
				return {};
			}
			return standIn;
		}

		// The friend's place from the spot, as this game has it (FormTranslate gave both 0 for a place we lack).
		struct Place
		{
			RE::TESObjectCELL*  cell = nullptr;   // inside
			RE::TESWorldSpace*  world = nullptr;  // outside
		};
		std::optional<Place> PlaceOf(const Spot& a_ask)
		{
			Place place;
			if (a_ask.world != 0) {
				place.world = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_ask.world);
				return place.world ? std::optional{ place } : std::nullopt;
			}
			place.cell = a_ask.cell ? RE::TESForm::LookupByID<RE::TESObjectCELL>(a_ask.cell) : nullptr;
			return place.cell && place.cell->IsInteriorCell() ? std::optional{ place } : std::nullopt;
		}

		// Whether the place we'd really arrive at (beside the stand-in when there is one, else the spot) kills our player by our own
		// story (BringRules::Kills).
		bool TooEarly(const Spot& a_spot, const RE::Actor* a_standIn)
		{
			Spot at = a_spot;
			if (a_standIn) {
				const auto cell = a_standIn->GetParentCell();
				const auto world = a_standIn->GetWorldspace();
				const auto pos = a_standIn->GetPosition();
				const bool inside = cell && cell->IsInteriorCell();
				at = { .cell = inside ? cell->GetFormID() : 0, .world = !inside && world ? world->GetFormID() : 0, .x = pos.x, .y = pos.y, .z = pos.z };
			}
			if (!BringRules::Kills(at.cell, at.world, at.x, at.y, false)) {
				return false;  // the quest and the switch are looked at only there
			}
			const auto stages = QuestSync::StagesHere(BringRules::HALL_QUEST, BringRules::HALL_STAGE, BringRules::HALL_STAGE);
			const auto trigger = RE::TESForm::LookupByID<RE::TESObjectREFR>(BringRules::HALL_SWITCH);
			return BringRules::Kills(at.cell, at.world, at.x, at.y,
				BringRules::HallOpen(stages && stages->first, trigger ? std::optional{ !trigger->IsDisabled() } : std::nullopt));
		}

		// Our player as the ask finds them. What the game's own fast travel checks (PlayerCharacter's can-fast-travel,
		// SE 1.7.104 +744320) was read for the model: its mount (+6D32C0), enemies near (+785B30), guards after the
		// player (+77E960), carrying too much (+685FC0), taking damage (+5D18B0), the fast travel controls (the
		// player's byte +0xBE9 bit 0x10), in the air (+6747F0). A moveto is not a fast travel, so the rule keeps the
		// ones that would hurt a move here (combat, a mount) and adds what a moveto would break (dead, down, a menu, a
		// conversation, a seat, a scene's held controls).
		BringRules::State Read(RE::PlayerCharacter* a_player, const Spot& a_spot, const RE::Actor* a_standIn)
		{
			BringRules::State state;
			state.inWorld = LocalPlayer::InWorld();
			state.dead = a_player->IsDead();
			const auto actorState = a_player->AsActorState();
			state.down = actorState && actorState->IsBleedingOut();
			state.combat = a_player->IsInCombat();
			state.mounted = a_player->IsOnMount();
			if (actorState) {
				using Sit = RE::SIT_SLEEP_STATE;
				const auto sit = actorState->GetSitSleepState();
				state.seating = sit == Sit::kWantToSit || sit == Sit::kWaitingForSitAnim || sit == Sit::kWantToStand || sit == Sit::kWantToSleep ||
				                sit == Sit::kWaitingForSleepAnim || sit == Sit::kWantToWake;
			}
			state.menu = InMenu();
			const auto controls = RE::ControlMap::GetSingleton();
			state.controlsOff = controls && !controls->IsMovementControlsEnabled();
			state.placeKnown = a_standIn || PlaceOf(a_spot).has_value();
			state.tooEarly = TooEarly(a_spot, a_standIn);
			return state;
		}

		// A friend's ask: our player goes to the asker (next to their stand-in here, else to their place), or we say why
		// not to them and to our player.
		void AnswerAsk(const Protocol::Bring& a_ask, const SendFn& a_send)
		{
			++heard;
			const auto who = Who(a_ask.from);
			const auto answer = Move(a_ask.from, { a_ask.cell, a_ask.world, a_ask.x, a_ask.y, a_ask.z, a_ask.heading }, last);
			if (answer == Answer::kCame) {
				++went;
				logs::info("Bring: player {} asked us to come: {}", a_ask.from, last);
				Show(Text::Format("bring.going", { { "player", who } }));
			} else {
				++refusedHere[answer];
				last = std::format("refused player {} ({})", a_ask.from, BringRules::AnswerName(answer));
				logs::info("Bring: player {} asked us to come; refused ({})", a_ask.from, BringRules::AnswerName(answer));
				if (answer != Answer::kLoading) {
					Show(Text::Format("bring.cant_you", { { "player", who }, { "why", Text::Get(BringRules::WhyText(answer)) } }));
				}
			}
			Protocol::Bring reply;
			reply.kind = Protocol::Bring::kAnswer;
			reply.to = a_ask.from;
			reply.answer = static_cast<std::uint8_t>(answer);
			a_send(Protocol::Encode(reply), true);
		}

		// Our ask, when the key or the menu asked for one: to every other player, with where we stand.
		void SendAsk(RE::PlayerCharacter* a_player, const SendFn& a_send)
		{
			const auto now = Clock::now();
			const auto friends = RemotePlayers::Friends().size();
			if (friends == 0) {
				++asksAlone;
				Show(Text::Get("bring.none"));
				return;
			}
			if (!cooldown.Ready(now)) {
				++asksWaited;
				Show(Text::Format("bring.wait", { { "seconds", std::to_string(cooldown.SecondsLeft(now)) } }));
				return;
			}
			const auto cell = a_player->GetParentCell();
			if (!cell) {
				return;
			}
			const bool inside = cell->IsInteriorCell();
			const auto world = a_player->GetWorldspace();
			const auto at = a_player->GetPosition();
			Protocol::Bring ask;
			ask.kind = Protocol::Bring::kAsk;
			ask.cell = inside ? cell->GetFormID() : 0;
			ask.world = inside || !world ? 0 : world->GetFormID();
			ask.x = at.x;
			ask.y = at.y;
			ask.z = at.z;
			ask.heading = a_player->GetAngleZ();
			if (!Protocol::BringHolds(ask)) {
				return;
			}
			cooldown.Start(now);
			++asksSent;
			last = std::format("asked {} friends from {:08X}/{:08X}", friends, ask.cell, ask.world);
			logs::info("Bring: asking {} friends to come to us ({:08X}/{:08X})", friends, ask.cell, ask.world);
			Show(friends == 1 ? Text::Get("bring.asking_one") : Text::Format("bring.asking", { { "count", std::to_string(friends) } }));
			a_send(Protocol::Encode(ask), true);
		}
	}

	BringRules::State Ours(const Spot& a_spot)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		return player ? Read(player, a_spot, nullptr) : BringRules::State{ .inWorld = false };
	}

	Answer Move(std::uint32_t a_friend, const Spot& a_spot, std::string& a_how)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return Answer::kLoading;
		}
		const auto standIn = StandInHere(a_friend);
		const auto answer = BringRules::Refuse(Read(player, a_spot, standIn.get()));
		if (answer != Answer::kCame) {
			return answer;
		}
		Apocrypha::BeforeMove();
		Crossings::BeforeMove(a_spot.cell, a_spot.world, a_spot.x, a_spot.y);
		if (standIn) {
			ActionLog::Did("move to a reference", player);
			player->MoveTo(standIn.get());  // the console's player.moveto <stand-in>
			a_how = std::format("went to player {} (by their stand-in {:08X})", a_friend, standIn->GetFormID());
			return Answer::kCame;
		}
		const auto moved = MoveToSpot(a_spot);
		if (moved == Answer::kCame) {
			a_how = std::format("went to player {} (to {:08X}/{:08X})", a_friend, a_spot.cell, a_spot.world);
		}
		return moved;
	}

	bool Reachable(std::uint32_t a_friend, const Spot& a_spot)
	{
		const auto standIn = StandInHere(a_friend);
		return (standIn || PlaceOf(a_spot)) && !TooEarly(a_spot, standIn.get());
	}

	Answer MoveToSpot(const Spot& a_spot)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return Answer::kLoading;
		}
		if (const auto answer = BringRules::Refuse(Read(player, a_spot, nullptr)); answer != Answer::kCame) {
			return answer;
		}
		const auto place = PlaceOf(a_spot);
		if (!place) {
			return Answer::kPlace;
		}
		MoveInto(player, place->cell, place->world, RE::NiPoint3{ a_spot.x, a_spot.y, a_spot.z }, RE::NiPoint3{ 0.0f, 0.0f, a_spot.heading });
		return Answer::kCame;
	}

	void Install()
	{
		const auto input = RE::BSInputDeviceManager::GetSingleton();
		if (!input) {
			logs::warn("Bring: no input manager: the bring key does nothing (the menu's row and dev `bring` still work)");
			return;
		}
		static KeySink sink;
		input->AddEventSink(&sink);
		installed = true;
		logs::info("Bring: the bring key is {}", Config::Get().bringKey == 0 ? std::string{ "off" } : TravelRules::KeyName(Config::Get().bringKey));
	}

	void Ask()
	{
		asked = true;
	}

	void Frame(const SendFn& a_send)
	{
		while (!asksHeard.empty()) {
			const auto ask = asksHeard.front();
			asksHeard.pop_front();
			AnswerAsk(ask, a_send);
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto ui = RE::UI::GetSingleton();
		// The key typed into the console, or pressed on a loading screen, is no ask.
		const bool key = keyPressed.exchange(false) && !(ui && ui->IsMenuOpen(RE::Console::MENU_NAME));
		const bool menu = asked.exchange(false);
		if ((key || menu) && player && LocalPlayer::InWorld()) {
			SendAsk(player, a_send);
		}
	}

	void Heard(const Protocol::Bring& a_msg)
	{
		if (a_msg.kind == Protocol::Bring::kAsk) {
			if (asksHeard.size() < 8) {
				asksHeard.push_back(a_msg);
			}
			return;
		}
		const auto answer = BringRules::AnswerOf(a_msg.answer);
		const auto who = Who(a_msg.from);
		if (answer == Answer::kCame) {
			++came;
			Show(Text::Format("bring.coming", { { "player", who } }));
		} else {
			++refusedThere[answer];
			Show(Text::Format("bring.cant_them", { { "player", who }, { "why", Text::Get(BringRules::WhyText(answer)) } }));
		}
		logs::info("Bring: player {} answered our ask: {}", a_msg.from, BringRules::AnswerName(answer));
	}

	void MoveOurs(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_world, const RE::NiPoint3& a_position, float a_heading)
	{
		MoveInto(a_player, a_cell, a_world, a_position, RE::NiPoint3{ 0.0f, 0.0f, a_heading });
	}

	void Clear()
	{
		asksHeard.clear();
		keyPressed = false;
		asked = false;
		cooldown.Reset();
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args.empty()) {
			Ask();
			return "bring asked (taken next frame)";
		}
		if (a_args != "status") {
			return "error: usage: bring [status]";
		}
		const auto list = [](const std::map<Answer, std::uint64_t>& a_counts) {
			std::string out;
			for (const auto& [why, count] : a_counts) {
				out += std::format(" {}={}", BringRules::AnswerName(why), count);
			}
			return out.empty() ? std::string{ " none" } : out;
		};
		const auto now = Clock::now();
		return std::format("key={} installed={} asked={} waited={} alone={} cooldown={}s came={} refused:{} | heard={} went={} refusedHere:{} | last={}",
			TravelRules::KeyName(Config::Get().bringKey), installed ? 1 : 0, asksSent, asksWaited, asksAlone, cooldown.SecondsLeft(now), came,
			list(refusedThere), heard, went, list(refusedHere), last);
	}
}
