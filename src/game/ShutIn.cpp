#include "game/ShutIn.h"

#include "Text.h"
#include "game/Bring.h"
#include "game/BringRules.h"
#include "game/ControlsBack.h"
#include "game/LocalPlayer.h"
#include "game/Looks.h"
#include "game/QuestMends.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/ShutInRules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ShutIn
{
	namespace
	{
		using ShutInRules::At;
		using ShutInRules::Clock;
		using ShutInRules::Row;
		using ShutInRules::ROWS;
		using ShutInRules::Told;
		using ShutInRules::Way;

		std::array<ShutInRules::Watch, ROWS.size()> watches;
		std::array<ShutInRules::Facts, ROWS.size()> seen;
		Looks::Watcher                              looks{ std::chrono::seconds{ 1 } };
		std::uint32_t                               moved = 0;
		BringRules::Answer                          refused = BringRules::Answer::kCame;  // the last one said in the log

		// Locked for a key our player hasn't got: no pick opens it.
		bool Locked(std::uint32_t a_door)
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_door);
			if (!door || door->IsDisabled() || !door->IsLocked() || door->GetLockLevel() != RE::LOCK_LEVEL::kRequiresKey) {
				return false;
			}
			const auto lock = door->GetLock();
			const auto key = lock ? lock->key : nullptr;
			return !key || RE::PlayerCharacter::GetSingleton()->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == key; }).empty();
		}

		// Whether the key of that door lies in our player's cell: by itself, or on a body.
		bool KeyHere(std::uint32_t a_door)
		{
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_door);
			const auto lock = door ? door->GetLock() : nullptr;
			const auto key = lock ? lock->key : nullptr;
			const auto cell = RE::PlayerCharacter::GetSingleton()->GetParentCell();
			if (!key || !cell) {
				return false;
			}
			std::vector<RE::NiPointer<RE::TESObjectREFR>> found;  // looked into once the cell's own lock is let go
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && !a_ref->IsDisabled() && !a_ref->IsDeleted() && !a_ref->IsPlayerRef()) {
					const auto body = a_ref->As<RE::Actor>();
					if (a_ref->GetBaseObject() == key || (body && body->IsDead())) {
						found.emplace_back(a_ref);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return std::ranges::any_of(found, [&](const auto& a_ref) {
				return a_ref->GetBaseObject() == key || !a_ref->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == key; }).empty();
			});
		}

		// The id of a row's thing in this load order; 0 when its plugin is not here.
		std::uint32_t IdOf(const Row& a_row, std::uint32_t a_id)
		{
			if (!a_row.plugin || a_id == 0) {
				return a_id;
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupFormID(a_id, a_row.plugin) : 0;
		}

		// A place as a row asks about it: a cell of the row's plugin without its place in the load order, any other cell as none of the row's.
		At For(const Row& a_row, At a_at)
		{
			if (a_row.plugin && a_at.cell != 0) {
				const auto local = a_at.cell & 0x00FFFFFF;
				a_at.cell = IdOf(a_row, local) == a_at.cell ? local : 0xFFFFFFFF;
			}
			return a_at;
		}

		bool Done(const char* a_quest, std::uint16_t a_stage)
		{
			const auto stages = a_stage != 0 ? QuestSync::StagesHere(a_quest, a_stage, a_stage) : std::nullopt;
			return stages && stages->first;
		}

		// Whether what the row's stage takes away is (Row::gone).
		bool Gone(const Row& a_row)
		{
			const auto thing = a_row.gone != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(IdOf(a_row, a_row.gone)) : nullptr;
			return thing && thing->IsDisabled();
		}

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		At PlaceOf(const RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref->GetParentCell();
			const auto world = a_ref->GetWorldspace();
			const auto at = a_ref->GetPosition();
			const bool inside = cell && cell->IsInteriorCell();
			return { .cell = inside ? cell->GetFormID() : 0, .world = !inside && world ? world->GetFormID() : 0, .x = at.x, .y = at.y, .z = at.z };
		}

		ShutInRules::Facts Read(const Row& a_row, const At& a_at)
		{
			ShutInRules::Facts out{ .inside = a_row.inside(For(a_row, a_at)) };
			if (out.inside) {
				out.shut = Done(a_row.quest, a_row.shuts) || Gone(a_row);
				out.over = Done(a_row.quest, a_row.over);
				out.locked = std::ranges::all_of(a_row.locks, [&](std::uint32_t a_door) { return a_door == 0 || Locked(IdOf(a_row, a_door)); });
				out.keyHere = a_row.keyOnBody && out.shut && out.locked && KeyHere(IdOf(a_row, a_row.locks[0]));
				out.proven = a_row.proof[0] == 0 || std::ranges::any_of(a_row.proof, [&](std::uint16_t a_stage) { return Done(a_row.quest, a_stage); });
				out.changed = a_row.own && out.shut && out.locked && QuestMends::Stands(*a_row.own) != QuestMendRules::Answer::kStands;  // its trigger and the crystal's stand are forms only while the cell is loaded: asked again until they are
			}
			return out;
		}

		// Where our player is put with no friend to go to.
		std::optional<Bring::Spot> AloneTo(const Row& a_row)
		{
			if (a_row.door != 0) {
				const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(IdOf(a_row, a_row.door));
				const auto teleport = door ? door->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
				const auto data = teleport ? teleport->teleportData : nullptr;
				return data ? std::optional{ Bring::Spot{ .world = a_row.world, .x = data->position.x, .y = data->position.y, .z = data->position.z, .heading = data->rotation.z } } : std::nullopt;
			}
			if (a_row.marker != 0) {
				const auto marker = RE::TESForm::LookupByID<RE::TESObjectREFR>(IdOf(a_row, a_row.marker));
				if (!marker) {
					return std::nullopt;
				}
				const auto at = PlaceOf(marker);
				return Bring::Spot{ .cell = at.cell, .world = at.world, .x = at.x, .y = at.y, .z = at.z, .heading = marker->GetAngleZ() };
			}
			return Bring::Spot{ .cell = IdOf(a_row, a_row.spot.cell), .world = a_row.spot.world, .x = a_row.spot.x, .y = a_row.spot.y, .z = a_row.spot.z };
		}

		Bring::Spot SpotOf(const RemotePlayers::Friend& a_friend)
		{
			const auto& state = *a_friend.state;
			return { state.cell, state.worldspace, state.x, state.y, state.z, state.heading };
		}

		// Whether a friend is there with whom our player may still have something to do (Row::waits).
		bool Waits(const Row& a_row)
		{
			return a_row.waits && std::ranges::any_of(RemotePlayers::Friends(), [&](const RemotePlayers::Friend& a_friend) {
				return a_friend.state && a_row.waits(For(a_row, { .cell = a_friend.state->cell, .world = a_friend.state->worldspace }));
			});
		}

		// The friend to be brought to. One in a place our player can't be brought to for good is passed over.
		std::optional<RemotePlayers::Friend> FriendOut(const Row& a_row)
		{
			if (!a_row.friendOut) {
				return std::nullopt;
			}
			for (auto& one : RemotePlayers::Friends()) {
				if (!one.state || (one.state->flags & Protocol::kJumping) != 0) {
					continue;
				}
				const auto& state = *one.state;
				const auto  cell = state.cell ? RE::TESForm::LookupByID<RE::TESObjectCELL>(state.cell) : nullptr;
				const auto  location = cell ? cell->GetLocation() : nullptr;
				const At    at{ .cell = state.cell, .world = state.worldspace, .x = state.x, .y = state.y, .z = state.z };
				if (a_row.friendOut(For(a_row, at), location ? location->GetFormID() : 0) && Bring::Reachable(one.id, SpotOf(one))) {
					return std::move(one);
				}
			}
			return std::nullopt;
		}

		std::string Line(Told a_told)
		{
			// each named in full: a test looks for the texts the code asks for
			switch (a_told) {
			case Told::kKitchen:
				return std::string{ Text::Get("shutin.kitchen") };
			case Told::kValor:
				return std::string{ Text::Get("shutin.valor") };
			case Told::kHome:
				return std::string{ Text::Get("shutin.home") };
			case Told::kTower:
				return std::string{ Text::Get("shutin.tower") };
			case Told::kHouse:
				return std::string{ Text::Get("shutin.house") };
			case Told::kHall:
				return std::string{ Text::Get("shutin.hall") };
			case Told::kOutside:
				break;
			}
			return std::string{ Text::Get("shutin.outside") };
		}

		void Look(const Row& a_row, ShutInRules::Watch& a_watch, const ShutInRules::Facts& a_seen, Clock::time_point a_now)
		{
			const bool shutIn = ShutInRules::ShutIn(a_seen);
			const auto to = shutIn ? FriendOut(a_row) : std::nullopt;
			const auto way = a_watch.Look(shutIn, a_seen.proven, to.has_value(), a_now, shutIn && Waits(a_row), RE::PlayerCharacter::GetSingleton()->IsInCombat());
			if (way == Way::kNone) {
				return;
			}
			std::string        how = "put past its doors, with no friend to go to";
			BringRules::Answer answer = BringRules::Answer::kPlace;
			if (way == Way::kFriend) {
				answer = Bring::Move(to->id, SpotOf(*to), how);
			} else if (const auto spot = AloneTo(a_row)) {
				answer = Bring::MoveToSpot(*spot);
			}
			if (answer != BringRules::Answer::kCame) {
				if (answer != refused) {
					refused = answer;
					logs::info("ShutIn: our player is shut in at {} ({} {}), and can't be brought {} yet ({})", a_row.spotName, a_row.quest, a_row.shuts,
						way == Way::kFriend ? std::format("to player {}", to->id) : "out", BringRules::AnswerName(answer));
				}
				return;
			}
			refused = BringRules::Answer::kCame;
			a_watch.Moved(way, a_now);
			++moved;
			logs::info("ShutIn: our player was shut in at {} ({} {}): {}", a_row.spotName, a_row.quest, a_row.shuts, how);
			if (way == Way::kAlone) {
				if (a_row.controls) {
					ControlsBack::GiveAll();
					if (const auto sky = RE::Sky::GetSingleton()) {
						sky->ReleaseWeatherOverride();  // as that stage does: the weather there would stay on
					}
				}
				Show(Line(a_row.told));
				return;
			}
			auto who = RemotePlayers::NameOf(to->id);
			if (who.empty()) {
				who = std::format("Player {}", to->id);
			}
			Show(Text::Format("shutin.brought", { { "player", who } }));
		}

		// ---- shut out: ShutInRules::DOORS ----

		std::atomic<RE::FormID> pressed{ 0 };  // one side of those doors, used by our player and not looked at yet
		std::uint32_t           letIn = 0;
		std::uint32_t           letOut = 0;
		std::string_view        lastAnswer = "none";

		// Our player's use of a door is sent before the door looks at its lock, and also where its activation is blocked, as this tower's
		// is (TESObjectREFR::ActivateRef, +2F11B0, ID 19796). Any lock may be held here: it is only noted.
		class DoorSink final : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				if (a_event && a_event->objectActivated && a_event->actionRef && a_event->actionRef->IsPlayerRef() && ShutInRules::DoorOf(a_event->objectActivated->GetFormID())) {
					pressed = a_event->objectActivated->GetFormID();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		DoorSink doorSink;

		// Whether the one that alias holds is alive in that room. The cell of one who is not loaded is the one the game saves them in.
		bool ThereAlive(const RE::TESQuest* a_quest, std::uint32_t a_alias, std::uint32_t a_room)
		{
			const auto ref = a_quest->GetAliasedRef(a_alias).get();
			const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
			if (!actor || actor->IsDead() || actor->IsDisabled() || actor->IsDeleted()) {
				return false;
			}
			const auto loaded = actor->GetParentCell();
			const auto cell = loaded ? loaded : actor->GetSaveParentCell();
			return cell && cell->GetFormID() == a_room;
		}

		// Whether our player had a row's talk themselves (OwnTalk): the number their own talk sets in the quest's script.
		std::optional<bool> Talked(const RE::TESQuest* a_quest, const ShutInRules::OwnTalk& a_talk)
		{
			using namespace RE::BSScript;
			const auto                  vm = a_talk.script ? Internal::VirtualMachine::GetSingleton() : nullptr;
			const auto                  policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto                  handle = policy ? policy->GetHandleForObject(a_quest->GetFormType(), a_quest) : 0;
			RE::BSTSmartPointer<Object> object;
			if (!policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_talk.script, object) || !object) {
				return std::nullopt;
			}
			const auto value = object->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_talk.property).c_str() });  // an auto property's own variable
			return value && value->IsInt() ? std::optional{ value->GetSInt() != 0 } : std::nullopt;
		}

		void LookAtDoor(const ShutInRules::Door& a_door, RE::FormID a_used)
		{
			const bool out = a_used == a_door.inner;
			const auto door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_used);
			const auto teleport = door ? door->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
			const auto data = teleport ? teleport->teleportData : nullptr;
			const auto other = data ? data->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_door.quest);
			const auto stages = QuestSync::StagesHere(a_door.quest, a_door.shuts, a_door.over);
			if (!other || !quest || !stages) {
				return;
			}
			const auto here = PlaceOf(door);
			const auto there = PlaceOf(other.get());
			const auto room = (out ? here : there).cell;
			const auto world = (out ? there : here).world;
			const auto done = [&](std::uint16_t a_stage) { return Done(a_door.quest, a_stage); };

			ShutInRules::DoorFacts facts{ .running = stages->running, .shut = stages->first || stages->current >= a_door.shuts, .over = stages->second, .locked = room != 0 && Locked(a_used), .uproar = done(a_door.uproar) };
			for (const auto& one : RemotePlayers::Friends()) {
				if (!one.state) {
					facts.friendNear = facts.friendLost = true;
					continue;
				}
				facts.friendIn = facts.friendIn || one.state->cell == room;
				facts.friendNear = facts.friendNear || (one.state->cell == 0 && one.state->worldspace == world);
			}
			facts.needed = ShutInRules::Needed(a_door, done, [&](std::uint32_t a_alias) { return ThereAlive(quest, a_alias, room); });
			facts.wantsTalk = ShutInRules::WantsTalk(a_door, done);
			facts.talked = Talked(quest, a_door.talk);

			const auto through = out ? (ShutInRules::JudgeOut(facts) ? ShutInRules::Through::kYes : ShutInRules::Through::kNotOurs) : ShutInRules::JudgeIn(facts);
			switch (through) {
			case ShutInRules::Through::kNotOurs:
				return;
			case ShutInRules::Through::kUproar:
				lastAnswer = ShutInRules::ThroughName(through);
				Show(std::string{ Text::Get("shutin.uproar") });
				break;
			case ShutInRules::Through::kNobody:
				lastAnswer = ShutInRules::ThroughName(through);
				Show(std::string{ Text::Get("shutin.nobody") });
				break;
			case ShutInRules::Through::kYes:
				if (const auto answer = Bring::MoveToSpot({ .cell = there.cell, .world = there.world, .x = data->position.x, .y = data->position.y, .z = data->position.z, .heading = data->rotation.z }); answer != BringRules::Answer::kCame) {
					lastAnswer = BringRules::AnswerName(answer);
					Show(Text::Format("crossing.cant", { { "why", Text::Get(BringRules::WhyText(answer)) } }));
				} else if (out) {
					lastAnswer = "let out";
					++letOut;
					Show(std::string{ Text::Get("shutin.let_out") });
				} else {
					lastAnswer = ShutInRules::ThroughName(through);
					++letIn;
					Show(std::string{ Text::Get("shutin.inside") });
				}
				break;
			}
			logs::info("ShutIn: our player used the locked door of {} ({}, stage {}): {} (friend in there {}, the quest's people {}, their own talk {})", a_door.spotName, a_door.quest, stages->current, lastAnswer,
				facts.friendIn ? 1 : 0, facts.needed ? 1 : 0, !facts.wantsTalk ? "not asked" : !facts.talked ? "unknown" : *facts.talked ? "had" : "missing");
		}
	}

	void Install()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESActivateEvent>(&doorSink);
		}
	}

	void Frame()
	{
		const auto used = pressed.exchange(0);  // each frame, not at the looks: our player stands at the door and waits
		if (const auto door = ShutInRules::DoorOf(used); door && LocalPlayer::InWorld()) {
			LookAtDoor(*door, used);
		}
		if (!looks.Due()) {
			return;
		}
		const auto now = looks.Played();
		const auto at = PlaceOf(RE::PlayerCharacter::GetSingleton());
		for (std::size_t k = 0; k < ROWS.size(); ++k) {
			seen[k] = Read(ROWS[k], at);
			Look(ROWS[k], watches[k], seen[k], now);
		}
	}

	void ForgetWorld()
	{
		watches = {};
		seen = {};
		pressed = 0;
		looks.Soon();
		refused = BringRules::Answer::kCame;
	}

	std::string Describe()
	{
		std::string out = std::format("moved={} letIn={} letOut={} door=\"{}\"", moved, letIn, letOut, lastAnswer);
		for (std::size_t k = 0; k < ROWS.size(); ++k) {
			const auto& one = seen[k];
			out += std::format(" {}:{} shut={} over={} inside={} locked={} proven={} key={}", ROWS[k].quest, ROWS[k].shuts, one.shut ? 1 : 0, one.over ? 1 : 0, one.inside ? 1 : 0, one.locked ? 1 : 0, one.proven ? 1 : 0, one.keyHere ? 1 : 0);
		}
		return out;
	}
}
