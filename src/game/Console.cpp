#include "game/Console.h"

#include "ConsoleTarget.h"
#include "MainThread.h"

namespace Console
{
	std::string Run(std::string_view a_command, bool a_tellRefused)
	{
		if (!MainThread::Allowed("Console: a command run")) { return "asked off the game's main thread"; }
		// "<ref id>.<command>" runs on that reference. The compiler, given no target, ignores the prefix and runs
		// nothing, so the reference is looked up here and passed as the target (src/ConsoleTarget.h).
		const auto         split = ConsoleTarget::SplitTarget(a_command);
		RE::TESObjectREFR* target = nullptr;
		if (split.id != 0) {
			target = RE::TESForm::LookupByID<RE::TESObjectREFR>(split.id);
			if (!target) {
				return std::format("no reference {:08X}", split.id);
			}
		}

		const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::Script>();
		const auto script = factory ? factory->Create() : nullptr;
		if (!script) {
			logs::warn("Console: the game made no script to run a command in");
			return "the game could not run it";
		}
		script->SetCommand(split.id != 0 ? split.command : a_command);
		script->CompileAndRun(target);
		// A command the compiler refuses (a missing parameter, an object it cannot find) is never run: the game says why
		// only in its console ("Missing parameter %s.  Compiled script not saved!", +34A130 from the parsers +347AC0 and
		// +349870). The compile (+34A280, called by CompileAndRun +343D00 through +347930) clears the header's
		// isCompiled first and sets it only when the whole command compiled, so a refusal is told here, not "ran".
		const bool compiled = script->header.isCompiled;
		delete script;
		if (!compiled && a_tellRefused) {
			logs::info("Console: the game refused the command: it did not compile (its console says why)");
			return "the game refused it: it did not compile (a missing or unknown parameter: see its console)";
		}
		return {};
	}
}
