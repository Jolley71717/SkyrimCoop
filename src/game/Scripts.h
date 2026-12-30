#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

// A script the game has bound to one of its forms, and its properties: the one place that finds, reads and writes them.
namespace Scripts
{
	using Bound = RE::BSTSmartPointer<RE::BSScript::Object>;

	// None: the form has no such script here (a mod's version of it), or there is no script engine yet.
	[[nodiscard]] Bound Of(const RE::TESForm* a_form, const char* a_script);
	[[nodiscard]] Bound Of(RE::VMHandle a_handle, const char* a_script);  // an alias's

	// An auto property's own variable. None: it has no such property, or it is of another kind.
	[[nodiscard]] const RE::BSScript::Variable* Value(const Bound& a_script, std::string_view a_property);
	[[nodiscard]] std::optional<bool>           Flag(const Bound& a_script, std::string_view a_property);
	[[nodiscard]] std::optional<std::int32_t>   Number(const Bound& a_script, std::string_view a_property);

	// Set through the script engine, as a script's own assignment is: it checks the kind, and reads so at a later look only.
	// False: the script engine did not take it.
	bool Set(Bound& a_script, const char* a_property, bool a_value);
	bool Set(Bound& a_script, const char* a_property, std::int32_t a_value);

	// Written into the variable itself, which reads so at once: only where a later look is too late, and a_why says why, for the log.
	// False: it has no such number.
	bool SetAtOnce(const Bound& a_script, std::string_view a_property, std::int32_t a_value, std::string_view a_why);
}
