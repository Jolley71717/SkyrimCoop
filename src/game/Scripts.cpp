#include "game/Scripts.h"

#include <format>

namespace Scripts
{
	namespace
	{
		RE::BSScript::Variable* Own(const Bound& a_script, std::string_view a_property)
		{
			return a_script ? a_script->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_property).c_str() }) : nullptr;
		}

		bool Assign(Bound& a_script, const char* a_property, RE::BSScript::Variable& a_value)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			return vm && a_script && vm->SetPropertyValue(a_script, a_property, a_value);
		}
	}

	Bound Of(RE::VMHandle a_handle, const char* a_script)
	{
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		Bound      out;
		if (!policy || !a_script || a_handle == policy->EmptyHandle() || !vm->FindBoundObject(a_handle, a_script, out)) {
			out.reset();
		}
		return out;
	}

	Bound Of(const RE::TESForm* a_form, const char* a_script)
	{
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		return a_form && policy ? Of(policy->GetHandleForObject(a_form->GetFormType(), a_form), a_script) : Bound{};
	}

	const RE::BSScript::Variable* Value(const Bound& a_script, std::string_view a_property) { return Own(a_script, a_property); }

	std::optional<bool> Flag(const Bound& a_script, std::string_view a_property)
	{
		const auto value = Own(a_script, a_property);
		return value && value->IsBool() ? std::optional{ value->GetBool() } : std::nullopt;
	}

	std::optional<std::int32_t> Number(const Bound& a_script, std::string_view a_property)
	{
		const auto value = Own(a_script, a_property);
		return value && value->IsInt() ? std::optional{ value->GetSInt() } : std::nullopt;
	}

	bool Set(Bound& a_script, const char* a_property, bool a_value)
	{
		RE::BSScript::Variable value;
		value.SetBool(a_value);
		return Assign(a_script, a_property, value);
	}

	bool Set(Bound& a_script, const char* a_property, std::int32_t a_value)
	{
		RE::BSScript::Variable value;
		value.SetSInt(a_value);
		return Assign(a_script, a_property, value);
	}

	bool SetAtOnce(const Bound& a_script, std::string_view a_property, std::int32_t a_value, std::string_view a_why)
	{
		const auto value = Own(a_script, a_property);
		if (!value || !value->IsInt()) {
			return false;
		}
		value->SetSInt(a_value);
		logs::info("Scripts: {} is {} at once: {}", a_property, a_value, a_why);
		return true;
	}
}
