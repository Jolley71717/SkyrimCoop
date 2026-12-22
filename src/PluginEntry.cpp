// The plugin's own entry point (the linker's /ENTRY, xmake.lua), in front of the C++ runtime's.
//
// When the game ends, Windows calls every DLL once more, after the game has taken its renderer, its strings and its heaps
// down (+654610, ID 36551) and after the process's other threads were killed. The runtime would then destroy each static
// of the plugin, and one that holds something of the engine's lets go of it into an engine that is gone: 0.3.0 crashed
// so at each quit after a friend's face was drawn (a static map of textures: +EF3E23 asks the renderer to free one, and
// there is none). Nothing of the plugin needs to be freed at that point, Windows takes it all back, so nothing is: what
// has to happen at a quit happens before the game's shutdown (main.cpp, OnQuit).
//
// Only the end of the process is left out. The plugin unloaded from a process that goes on is cleaned up as always. A thread_local
// does not come through here (the runtime destroys it from a callback of its own): none of ours may hold an engine object.
// tools/check-entry.ps1 looks for this entry in the built DLL; tests/ExitTests.cpp runs it in a small DLL of its own.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE, DWORD, LPVOID);  // the C++ runtime's

extern "C" __declspec(dllexport) BOOL WINAPI SkyrimCoopEntry(HINSTANCE a_module, DWORD a_reason, LPVOID a_reserved)
{
	// a_reserved is set when the process ends, and null when the DLL is unloaded (DllMain's documentation).
	if (a_reason == DLL_PROCESS_DETACH && a_reserved) {
		return TRUE;
	}
	return _DllMainCRTStartup(a_module, a_reason, a_reserved);
}
