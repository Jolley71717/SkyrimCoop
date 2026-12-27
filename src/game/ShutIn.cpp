#include "game/ShutIn.h"

#include "Text.h"
#include "game/Bring.h"
#include "game/BringRules.h"
#include "game/LocalPlayer.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/ShutInRules.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string>

namespace ShutIn
{
	namespace
	{
		using ShutInRules::At;
		using ShutInRules::Clock;

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 1 };

		ShutInRules::Watch watch;
		ShutInRules::Facts seen;
		Clock::time_point  looked{};
		std::uint32_t      moved = 0;
		BringRules::Answer refused = BringRules::Answer::kCame;  // the last one said in the log

		// Locked for a key our player can't have: no pick opens it.
		bool Locked(std::uint32_t a_door)
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_door);
			return door && !door->IsDisabled() && door->IsLocked() && door->GetLockLevel() == RE::LOCK_LEVEL::kRequiresKey;
		}

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		At Ours(const RE::PlayerCharacter* a_player)
		{
			const auto cell = a_player->GetParentCell();
			const auto world = a_player->GetWorldspace();
			const auto at = a_player->GetPosition();
			const bool inside = cell && cell->IsInteriorCell();
			return { .cell = inside ? cell->GetFormID() : 0, .world = !inside && world ? world->GetFormID() : 0, .x = at.x, .y = at.y, .z = at.z };
		}

		// Where the hall's front door leads, by its own marker: the front court.
		std::optional<Bring::Spot> Outside()
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(ShutInRules::FRONT);
			const auto teleport = door ? door->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
			const auto data = teleport ? teleport->teleportData : nullptr;
			if (!data) {
				return std::nullopt;
			}
			return Bring::Spot{ .world = ShutInRules::TAMRIEL, .x = data->position.x, .y = data->position.y, .z = data->position.z, .heading = data->rotation.z };
		}

		// The friend to be brought to: one past the doors; once the group has left, any.
		std::optional<RemotePlayers::Friend> FriendOut(bool a_over)
		{
			for (auto& one : RemotePlayers::Friends()) {
				if (!one.state || (one.state->flags & Protocol::kJumping) != 0) {
					continue;
				}
				const auto& state = *one.state;
				const auto  cell = state.cell ? RE::TESForm::LookupByID<RE::TESObjectCELL>(state.cell) : nullptr;
				const auto  location = cell ? cell->GetLocation() : nullptr;
				const At    at{ .cell = state.cell, .world = state.worldspace, .x = state.x, .y = state.y, .z = state.z };
				if (a_over ? !ShutInRules::PartySide(at) : ShutInRules::Beyond(at, location ? location->GetFormID() : 0)) {
					return std::move(one);
				}
			}
			return std::nullopt;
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
		const auto at = Ours(player);
		seen = { .partySide = ShutInRules::PartySide(at), .inHall = at.cell != 0 };
		if (seen.partySide) {
			const auto stages = QuestSync::StagesHere(ShutInRules::QUEST, ShutInRules::SHUTS, ShutInRules::OVER);
			seen.shut = stages && stages->first;
			seen.over = stages && stages->second;
			seen.doorLocked = Locked(ShutInRules::DOOR);
			seen.gateLocked = Locked(ShutInRules::GATE);
			seen.frontLocked = Locked(ShutInRules::FRONT);
		}
		const bool shutIn = ShutInRules::ShutIn(seen);
		const auto to = shutIn ? FriendOut(seen.over) : std::nullopt;
		const auto way = watch.Look(shutIn, seen.over, to.has_value(), now);
		if (way == ShutInRules::Way::kNone) {
			return;
		}
		std::string        how = "set outside its front door, with no friend to go to";
		BringRules::Answer answer = BringRules::Answer::kPlace;
		if (way == ShutInRules::Way::kFriend) {
			const auto& state = *to->state;
			answer = Bring::Move(to->id, { state.cell, state.worldspace, state.x, state.y, state.z, state.heading }, how);
		} else if (const auto spot = Outside()) {
			answer = Bring::MoveToSpot(*spot);
		}
		if (answer != BringRules::Answer::kCame) {
			if (answer != refused) {
				refused = answer;
				logs::info("ShutIn: our player is shut in at the embassy, and can't be brought {} yet ({})", way == ShutInRules::Way::kFriend ? std::format("to player {}", to->id) : "outside", BringRules::AnswerName(answer));
			}
			return;
		}
		refused = BringRules::Answer::kCame;
		watch.Moved(way, now);
		++moved;
		logs::info("ShutIn: our player was shut in at the embassy: {}", how);
		if (way == ShutInRules::Way::kOutside) {
			Show(std::string{ Text::Get("shutin.outside") });
			return;
		}
		auto who = RemotePlayers::NameOf(to->id);
		if (who.empty()) {
			who = std::format("Player {}", to->id);
		}
		Show(Text::Format("shutin.brought", { { "player", who } }));
	}

	void Clear()
	{
		watch.Clear();
		seen = {};
		refused = BringRules::Answer::kCame;
	}

	std::string Describe()
	{
		return std::format("shut={} over={} door={} gate={} front={} partySide={} moved={}", seen.shut ? 1 : 0, seen.over ? 1 : 0, seen.doorLocked ? 1 : 0, seen.gateLocked ? 1 : 0, seen.frontLocked ? 1 : 0, seen.partySide ? 1 : 0, moved);
	}
}
