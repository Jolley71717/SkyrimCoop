#include "game/EngineDelete.h"

namespace EngineDelete
{
	void Delete(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return;
		}
		a_ref->SetDelete(true);
		if (!a_ref->IsDynamicForm()) {
			return;  // a reference of a plugin's: its record in the save says it is deleted
		}
		using Flag = RE::TESForm::InGameFormFlag;
		using set_t = void(RE::TESForm*, std::uint16_t, bool);
		static REL::Relocation<set_t> setFlag{ REL::RelocationID(14506, 14664) };  // +1E6B60; SE +1955A0
		if (a_ref->inGameFormFlags.all(Flag::kRefOriginalPersistent)) {
			setFlag(a_ref, static_cast<std::uint16_t>(Flag::kRefOriginalPersistent), false);
		}
		setFlag(a_ref, static_cast<std::uint16_t>(Flag::kWantsDelete), true);
	}
}
