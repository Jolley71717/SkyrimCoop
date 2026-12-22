#include "Test.h"

// What the plugin's statics do when the game ends (src/PluginEntry.cpp): nothing. A small DLL (tests/exit/ExitProbe.cpp) with
// the plugin's entry point and a static that says when it is destroyed is loaded into a process of its own.

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>

#	include <cstdlib>
#	include <filesystem>
#	include <string>

namespace
{
	// Whether the probe's static was destroyed: the DLL unloaded first, or still in when the process ends.
	bool Destroyed(bool a_unloaded)
	{
		wchar_t exe[MAX_PATH]{};
		REQUIRE(GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0);
		const auto dll = std::filesystem::path{ exe }.parent_path() / "SkyrimCoopExitProbe.dll";
		const auto mark = std::filesystem::temp_directory_path() / ("SkyrimCoopExitProbe-" + std::to_string(GetCurrentProcessId()) + ".txt");
		std::filesystem::remove(mark);
		REQUIRE(std::filesystem::exists(dll));

		SetEnvironmentVariableW(L"SKYRIMCOOP_EXIT_PROBE", mark.c_str());
		std::wstring         line = L"\"" + std::wstring{ exe } + L"\" " + (a_unloaded ? L"--exit-probe-unload" : L"--exit-probe") + L" \"" + dll.wstring() + L"\"";
		STARTUPINFOW         start{ .cb = sizeof(start) };
		PROCESS_INFORMATION  process{};
		const bool           ran = CreateProcessW(exe, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process) != 0;
		SetEnvironmentVariableW(L"SKYRIMCOOP_EXIT_PROBE", nullptr);
		REQUIRE(ran);
		const bool ended = WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0;
		DWORD      code = 1;
		GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		REQUIRE(ended);
		REQUIRE(code == 0);  // main.cpp: the DLL was loaded (and unloaded, when asked)
		return std::filesystem::remove(mark);
	}
}

TEST("process end: a static of the plugin is not destroyed after the game is gone")
{
	CHECK(Destroyed(true));  // unloaded from a process that goes on: it is, so the probe can tell
	CHECK(!Destroyed(false));
}
#endif
