#include "game/PutBy.h"

#include "Text.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/PutByRules.h"
#include "game/QuestSync.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

namespace PutBy
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using PutByRules::To;

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 1 };

		struct Kept
		{
			PutByRules::Mover mover;
			PutByRules::Facts seen;
			bool              saidGaveUp = false;
		};

		std::array<Kept, LootRules::LENT.size()> kept;
		Clock::time_point                        looked{};
		std::uint32_t                            moves = 0;

		// Things in it, without quest items: the engine leaves those behind in such a move.
		std::uint32_t Things(RE::TESObjectREFR* a_ref)
		{
			std::uint32_t things = 0;
			if (a_ref) {
				for (const auto& [object, value] : a_ref->GetInventory()) {
					if (object && value.first > 0 && !(value.second && value.second->IsQuestObject())) {
						things += static_cast<std::uint32_t>(value.first);
					}
				}
			}
			return things;
		}

		bool Barred(RE::PlayerCharacter* a_player, std::uint32_t a_door)
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_door);
			const auto lock = door ? door->GetLock() : nullptr;
			if (!lock || !lock->IsLocked()) {
				return false;
			}
			const auto key = lock->key;
			return !key || a_player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == key; }).empty();
		}

		const char* Name(To a_to) { return a_to == To::kChest ? "chest" : a_to == To::kHome ? "home" : a_to == To::kBag ? "bag" : "none"; }

		void Say(To a_to)
		{
			// each named in full: a test looks for the texts the code asks for
			const auto text = a_to == To::kChest ? Text::Get("putby.chest") : a_to == To::kHome ? Text::Get("putby.home") : Text::Get("putby.bag");
			RE::SendHUDMessage::ShowHUDMessage(std::string{ text }.c_str());
		}
	}

	void Frame()
	{
		const auto now = Clock::now();
		if (now - looked < LOOK_EVERY || !LocalPlayer::InWorld()) {
			return;
		}
		looked = now;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto ui = RE::UI::GetSingleton();
		for (std::size_t k = 0; k < kept.size(); ++k) {
			const auto& row = LootRules::LENT[k];
			auto&       one = kept[k];
			const auto  stages = QuestSync::StagesHere(row.quest, row.emptied, row.done);
			if (!stages || (!stages->first && !stages->second)) {
				one.mover.Clear();
				one.seen = {};
				continue;
			}
			const auto holder = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.holder);
			const auto chest = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.chest);
			const auto home = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.home);
			if (!holder || !chest || !home) {
				continue;  // a mod took one away
			}
			const auto place = player->GetCurrentLocation();
			const bool done = stages->second && !(place && place->GetFormID() == PutByRules::CHESTS_PLACE);
			one.seen = {
				.emptied = stages->first,
				.done = done,
				.container = ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME),
				.barred = done && Barred(player, PutByRules::HOMES_DOOR),
				.cutOff = done && Barred(player, PutByRules::CHESTS_DOOR),
				.held = Things(holder),
				.chest = Things(chest),
				.home = Things(home),
			};
			const auto look = one.mover.Next(one.seen, now);
			if (look.moved != To::kNone) {
				logs::info("Quests: what our player put by for {} is moved ({})", row.quest, Name(look.moved));
				Say(look.moved);
			}
			if (one.mover.GaveUp() && !std::exchange(one.saidGaveUp, true)) {
				logs::warn("Quests: {} thing(s) stay where our player can't get at them, put by in {:08X} for {}: moved {} times for nothing", PutByRules::Lost(one.seen), row.holder, row.quest, PutByRules::TRIES);
			}
			if (look.move == To::kNone) {
				continue;
			}
			const auto to = look.move == To::kChest ? chest : look.move == To::kHome ? home : static_cast<RE::TESObjectREFR*>(player);
			bool       asked = one.seen.held == 0 || Keeps::MoveAll(holder, to);
			if (look.move == To::kBag && one.seen.home != 0) {
				asked = Keeps::MoveAll(home, to) && asked;
			}
			const bool fromChest = look.move != To::kChest && one.seen.cutOff && one.seen.chest != 0;
			if (fromChest) {
				asked = Keeps::MoveAll(chest, to) && asked;
			}
			++moves;
			logs::info("Quests: {} thing(s) our player put by for {} lie in {:08X}, which its stage {} emptied before, and {} in {:08X}, which they can't go back to: to {} ({:08X}){}", one.seen.held, row.quest, row.holder,
				row.emptied, fromChest ? one.seen.chest : 0, row.chest, Name(look.move), to->GetFormID(), asked ? "" : "; the script engine did not take the call");
		}
	}

	void ForgetWorld()
	{
		kept = {};
		looked = {};
	}

	std::string Describe()
	{
		std::string out = std::format("moves={}", moves);
		for (std::size_t k = 0; k < kept.size(); ++k) {
			const auto& seen = kept[k].seen;
			out += std::format(" {} emptied={} done={} held={} chest={} home={} barred={} cutOff={}", LootRules::LENT[k].quest, seen.emptied ? 1 : 0, seen.done ? 1 : 0, seen.held, seen.chest, seen.home, seen.barred ? 1 : 0, seen.cutOff ? 1 : 0);
		}
		return out;
	}
}
