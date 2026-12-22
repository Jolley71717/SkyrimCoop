#include "game/WayBack.h"

#include "MainThread.h"
#include "game/LocalPlayer.h"
#include "game/WayBackRule.h"
#include "net/Session.h"

#include <algorithm>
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

		std::uint32_t                     lookedAt = 0;  // the cell looked at since our player came into it, in this session
		std::unordered_set<std::uint32_t> opened;
		std::uint32_t                     walls = 0;  // walls met across a way back
		std::string                       last = "-";

		WayBackRule::Point PointOf(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// Half the size of an invisible wall's box, 0 0 0 for any other shape. CommonLibSSE-NG does not have BGSPrimitive:
		// its kind is at +0x8 (1: a box, as its maker sets it, +212710) and a box's halves at +0xC, +0x10 and +0x14, which
		// its own test of a point reads (+213340, slot 3 of its vtable, AE 188233, SE 232109). The vtable is compared first,
		// so another shape, or a game version laid out otherwise, is no wall here.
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

		struct Door
		{
			WayBackRule::Point at;
			WayBackRule::Point arrival;
			std::uint32_t      id = 0;
		};

		void Look(const RE::PlayerCharacter* a_player, const RE::TESObjectCELL* a_cell)
		{
			std::vector<Door>                            doors;
			std::vector<RE::NiPointer<RE::TESObjectREFR>> boxes;
			a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				const auto base = a_ref && !a_ref->IsDeleted() ? a_ref->GetBaseObject() : nullptr;
				if (base && base->GetFormID() == COLLISION_MARKER) {
					boxes.emplace_back(a_ref);
				} else if (base && base->Is(RE::FormType::Door)) {
					// Where a door puts who comes through it is kept by the door on the other side.
					const auto teleport = a_ref->extraList.GetByType<RE::ExtraTeleport>();
					const auto mate = teleport && teleport->teleportData ? teleport->teleportData->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
					const auto back = mate ? mate->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
					if (back && back->teleportData && back->teleportData->linkedDoor.get().get() == a_ref) {
						const Door door{ PointOf(a_ref->GetPosition()), PointOf(back->teleportData->position), a_ref->GetFormID() };
						if (WayBackRule::Arrived(PointOf(a_player->GetPosition()), door.arrival)) {
							doors.push_back(door);
						}
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (const auto& door : doors) {
				for (const auto& box : boxes) {
					const auto half = HalfOf(box.get());
					if (!WayBackRule::Between(door.arrival, door.at, { PointOf(box->GetPosition()), half, box->GetAngleZ() })) {
						continue;
					}
					++walls;
					WayBackRule::Wall wall;
					wall.standing = !box->IsDisabled();
					wall.putUp = Switched(box.get());
					wall.hasParent = box->extraList.HasType(RE::ExtraDataType::kEnableStateParent);
					const auto quest = wall.standing && !wall.putUp && !wall.hasParent ? QuestNaming(box.get()) : nullptr;
					wall.questNames = quest != nullptr;
					const auto verdict = WayBackRule::Judge(wall);
					last = std::format("{:08X}", box->GetFormID());
					const auto size = std::format("{:.0f} x {:.0f} x {:.0f}", half.x * 2.0f, half.y * 2.0f, half.z * 2.0f);
					if (verdict == WayBackRule::Verdict::kOpen) {
						opened.insert(box->GetFormID());
						box->Disable();
						logs::info("Quests: our player came in by door {:08X}: the invisible wall {:08X} ({}) before it was taken away, as {} would have", door.id, box->GetFormID(), size,
							quest->GetFormEditorID() ? quest->GetFormEditorID() : "its quest");
					} else {
						logs::info("Quests: our player came in by door {:08X}: the invisible wall {:08X} ({}) before it is {}", door.id, box->GetFormID(), size, WayBackRule::Name(verdict));
					}
				}
			}
		}
	}

	void Frame()
	{
		if (!Session::Active()) {
			lookedAt = 0;  // a session begun where our player stands looks there
			return;
		}
		if (!LocalPlayer::InWorld()) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		if (!cell || !cell->IsAttached() || cell->GetFormID() == lookedAt) {
			return;
		}
		lookedAt = cell->GetFormID();
		if (cell->IsInteriorCell()) {
			MainThread::Assert("a wall before the way back");
			Look(player, cell);
		}
	}

	void ForgetWorld()
	{
		lookedAt = 0;
		opened.clear();
	}

	bool Opened(std::uint32_t a_ref) { return opened.contains(a_ref); }

	std::string Describe() { return std::format("walls={} opened={} last={}", walls, opened.size(), last); }
}
