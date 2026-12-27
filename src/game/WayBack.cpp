#include "game/WayBack.h"

#include "ActionLog.h"
#include "MainThread.h"
#include "game/LocalPlayer.h"
#include "game/WayBackRule.h"
#include "net/Session.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <string>
#include <unordered_set>
#include <vector>

#undef GetObject  // windows.h names it GetObjectA

namespace WayBack
{
	namespace
	{
		constexpr RE::FormID COLLISION_MARKER = 0x21;  // Skyrim.esm's CollisionMarker: every invisible wall's base

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 1 };

		std::uint32_t                     inCell = 0;          // the cell our player is in, 0 after a load
		bool                              wasOutside = false;  // and that it is outdoors
		std::chrono::steady_clock::time_point nextLook{};
		std::unordered_set<std::uint32_t> opened;
		std::uint32_t                     walls = 0;  // walls met across a way back
		std::string                       last = "-";

		WayBackRule::Point PointOf(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// Half the size of an invisible wall's box, 0 0 0 for any other shape. CommonLibSSE-NG does not have BGSPrimitive:
		// its kind is at +0x8 (1: a box, as its maker sets it, +212710) and a box's halves at +0xC, +0x10 and +0x14, which
		// its own test of a point reads (+213340, slot 3 of its vtable, AE 188233, SE 232109). The vtable is compared first,
		// so another shape is no wall here; 1.5.97 has the same layout (+1C16B0).
		WayBackRule::Point HalfOf(const RE::TESObjectREFR* a_ref)
		{
			const auto extra = a_ref->extraList.GetByType<RE::ExtraPrimitive>();
			const auto at = extra ? reinterpret_cast<const std::byte*>(extra->primitive) : nullptr;
			if (!at || *reinterpret_cast<const std::uintptr_t*>(at) != RE::VTABLE_BGSPrimitiveBox[0].address()) {
				return {};
			}
			std::uint32_t kind = 0;
			float         half[3]{};
			std::memcpy(&kind, at + 0x8, sizeof(kind));
			std::memcpy(half, at + 0xC, sizeof(half));
			const bool sane = kind == 1 && std::ranges::all_of(half, [](float a_f) { return a_f > 0.0f && a_f < 100000.0f; });
			return sane ? WayBackRule::Point{ half[0], half[1], half[2] } : WayBackRule::Point{};
		}

		// Whether a reference was switched on or off since the data was made. Its flag alone does not say so: the engine keeps
		// "disabled" in the very bit the record starts it off with. Enabling and disabling both mark the form's flags as
		// changed, for the save (AE +1E6480, SE +194EC0), and the map of changes says so (BGSSaveLoadGame::GetChange, AE 35577, SE
		// 34655 +57B920: the form's entry in it holds the flag). Taken for changed when the map is not there.
		bool Switched(RE::TESObjectREFR* a_ref)
		{
			const auto saves = RE::BGSSaveLoadGame::GetSingleton();
			return !saves || saves->GetChange(a_ref, static_cast<std::uint32_t>(RE::TESForm::ChangeFlags::kFlags));
		}

		bool Holds(const RE::BSScript::Variable& a_value, RE::VMHandle a_handle)
		{
			if (a_value.IsObject()) {
				const auto object = a_value.GetObject();
				return object && object->GetHandle() == a_handle;
			}
			if (a_value.IsObjectArray()) {
				const auto array = a_value.GetArray();
				return array && std::ranges::any_of(*array, [&](const RE::BSScript::Variable& a_one) { return a_one.IsObject() && Holds(a_one, a_handle); });
			}
			return false;
		}

		// The quest that names a_ref: an alias it fills with that very reference, or a variable of its own script (a property a
		// stage's fragment disables). Asked only of a wall that stands across a way back, which is hardly ever.
		RE::TESQuest* QuestNaming(RE::TESObjectREFR* a_ref)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!data || !policy) {
				return nullptr;
			}
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (!quest) {
					continue;
				}
				for (const auto alias : quest->aliases) {
					if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && alias->fillType == RE::BGSBaseAlias::FILL_TYPE::kForced &&
						static_cast<const RE::BGSRefAlias*>(alias)->fillData.forced.forcedRef.get().get() == a_ref) {
						return quest;
					}
				}
				if (handle == policy->EmptyHandle()) {
					continue;
				}
				const auto          mine = policy->GetHandleForObject(quest->GetFormType(), quest);
				RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
				const auto          it = vm->attachedScripts.find(mine);
				if (it == vm->attachedScripts.end()) {
					continue;
				}
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					const auto vars = type ? type->GetVariableIter() : nullptr;
					for (std::uint32_t i = 0; vars && i < type->GetNumVariables(); ++i) {
						const auto value = object->GetVariable(vars[i].name);
						if (value && Holds(*value, handle)) {
							return quest;
						}
					}
				}
			}
			return nullptr;
		}

		// An invisible wall across the way back to a load door of the cell our player is in.
		struct Across
		{
			RE::ObjectRefHandle door;
			RE::ObjectRefHandle box;
			WayBackRule::Point  arrival;
			WayBackRule::Point  at;     // the door's place
			WayBackRule::Point  half;
			float               meets = 0.0f;  // how far along the way back the wall is met
			bool                cameBy = false;  // our player was seen to come in by that door from outside
			bool                judged = false;
		};
		std::vector<Across> across;  // of the cell looked at: nearly always none

		// The other side of a load door that leads back to it.
		RE::NiPointer<RE::TESObjectREFR> MateOf(RE::TESObjectREFR* a_door)
		{
			const auto teleport = a_door->extraList.GetByType<RE::ExtraTeleport>();
			return teleport && teleport->teleportData ? teleport->teleportData->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
		}

		// Our player has been in the interior a_mate stands in: the engine gives a cell the time it was left (ExtraDetachTime)
		// as it lets go of it, and a save keeps it (AE +2BE610 over +169820; the change flag 0x40000000, CHANGE_CELL_DETACHTIME).
		// An interior is loaded for our player's visit: the exceptions are a reset, which writes another value (WasLeft), and the
		// game's own preloading of the rooms next door (bPreloadLinkedInteriors), off unless someone sets it. Outdoors the time
		// would say only that they passed by.
		bool BeenInside(const RE::TESObjectREFR* a_mate)
		{
			const auto cell = a_mate->GetParentCell();
			const auto left = cell && cell->IsInteriorCell() ? cell->extraList.GetByType<RE::ExtraDetachTime>() : nullptr;
			return left && WayBackRule::WasLeft(left->time);
		}

		void ReadCell(const RE::PlayerCharacter* a_player, const RE::TESObjectCELL* a_cell, bool a_fromOutside)
		{
			across.clear();
			std::vector<Across>                           doors;
			std::vector<RE::NiPointer<RE::TESObjectREFR>> boxes;
			a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				const auto base = a_ref && !a_ref->IsDeleted() ? a_ref->GetBaseObject() : nullptr;
				if (base && base->GetFormID() == COLLISION_MARKER) {
					boxes.emplace_back(a_ref);
				} else if (base && base->Is(RE::FormType::Door)) {
					// Where a door puts who comes through it is kept by the door on the other side.
					const auto mate = MateOf(a_ref);
					const auto back = mate ? mate->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
					if (back && back->teleportData && back->teleportData->linkedDoor.get().get() == a_ref) {
						Across door;
						door.door = a_ref->GetHandle();
						door.arrival = PointOf(back->teleportData->position);
						door.at = PointOf(a_ref->GetPosition());
						door.cameBy = a_fromOutside && mate->GetWorldspace() && WayBackRule::Arrived(PointOf(a_player->GetPosition()), door.arrival);
						doors.push_back(door);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (const auto& box : boxes) {
				const auto half = HalfOf(box.get());
				for (auto door : doors) {
					if (const auto meets = WayBackRule::Meets(door.arrival, door.at, { PointOf(box->GetPosition()), half, box->GetAngleZ() })) {
						door.box = box->GetHandle();
						door.half = half;
						door.meets = *meets;
						across.push_back(door);
					}
				}
			}
			walls += static_cast<std::uint32_t>(across.size());
		}

		void Look(const RE::PlayerCharacter* a_player)
		{
			for (auto& wall : across) {
				if (wall.judged || !WayBackRule::Before(PointOf(a_player->GetPosition()), wall.arrival, wall.at, wall.meets)) {
					continue;
				}
				wall.judged = true;  // once each time our player is in the cell
				const auto door = wall.door.get();
				const auto box = wall.box.get();
				const auto mate = door ? MateOf(door.get()) : nullptr;
				if (!box || !mate) {
					continue;
				}
				const auto        layer = box->extraList.GetByType<RE::ExtraCollisionData>();
				WayBackRule::Wall read;
				read.doorShown = !door->IsDisabled() && !mate->IsDisabled();
				read.beenThere = wall.cameBy || BeenInside(mate.get());
				read.stopsBodies = !layer || !layer->collisionData || static_cast<std::uint32_t>(layer->collisionData->layer) != WayBackRule::NAVCUT_LAYER;
				read.standing = !box->IsDisabled();
				read.putUp = Switched(box.get());
				read.hasParent = box->extraList.HasType(RE::ExtraDataType::kEnableStateParent);
				read.hasChildren = box->extraList.HasType(RE::ExtraDataType::kEnableStateChildren);
				read.questNames = true;
				const auto quest = WayBackRule::Judge(read) == WayBackRule::Verdict::kOpen ? QuestNaming(box.get()) : nullptr;  // the dear question last
				read.questNames = quest != nullptr;
				const auto verdict = WayBackRule::Judge(read);
				last = std::format("{:08X}", box->GetFormID());
				const auto size = std::format("{:.0f} x {:.0f} x {:.0f}", wall.half.x * 2.0f, wall.half.y * 2.0f, wall.half.z * 2.0f);
				if (verdict == WayBackRule::Verdict::kOpen) {
					opened.insert(box->GetFormID());
					ActionLog::Did("disable", box);
					box->Disable();
					logs::info("Quests: the invisible wall {:08X} ({}) between our player and door {:08X}, behind which they have been, was taken away; quest {} names it", box->GetFormID(), size,
						door->GetFormID(), quest->GetFormEditorID() ? quest->GetFormEditorID() : "?");
				} else {
					logs::info("Quests: the invisible wall {:08X} ({}) between our player and door {:08X} is {}", box->GetFormID(), size, door->GetFormID(), WayBackRule::Name(verdict));
				}
			}
		}
	}

	void Frame()
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		if (!cell || !cell->IsAttached()) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		if (const auto id = cell->GetFormID(); id != inCell) {
			const bool fromOutside = inCell != 0 && wasOutside;  // 0: a load, where our player stood already
			inCell = id;
			wasOutside = !cell->IsInteriorCell();
			across.clear();
			if (!wasOutside) {
				ReadCell(player, cell, fromOutside);
			}
			nextLook = now;
		}
		if (across.empty() || now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		const auto session = Session::Now();
		if (!session.host && !session.welcomed) {
			for (auto& wall : across) {
				wall.judged = false;  // a session begun later looks again
			}
			return;  // on our own, or a join that has not been let in: nothing is changed
		}
		MainThread::Assert("a wall before the way back");
		Look(player);
	}

	void ForgetWorld()
	{
		inCell = 0;
		wasOutside = false;
		across.clear();
		opened.clear();
	}

	bool Opened(std::uint32_t a_ref) { return opened.contains(a_ref); }

	std::string Describe() { return std::format("walls={} opened={} last={}", walls, opened.size(), last); }
}
