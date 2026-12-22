// SkyrimCoopTwin.dll: a test-only SKSE plugin that lets a second game start on this PC (docs/FASTLANE.md, "Two games").
// It is no part of the mod and is never packaged: tools/fastlane/games.ps1 builds it, puts it beside SkyrimCoop.dll for the
// start and takes it away after. It does nothing unless that script started the game (SKYRIMCOOP_TWIN=1 in its environment).
//
// Why it is needed: WinMain (+652AB0 in 1.7.104, the tested build and the only one this is for) asks FindWindowA for a
// window of the class "Skyrim Special Edition". When there is one, it brings that window to the front and returns: a
// second game quits before it has read anything. That is a rule against starting it twice by mistake, not a licence
// check: Steam's own check and SteamAPI_Init (+159E800) are elsewhere, run before and after as ever, and are not touched.
//
// What it does: the game's own import of FindWindowA, in this process's memory, answers "no such window" for that one
// class. SKSE loads plugins before WinMain. Nothing on disk changes, and the class itself may be registered twice: a
// window class belongs to its process.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
	constexpr char GAME_CLASS[] = "Skyrim Special Edition";

	using FindWindowFn = HWND(WINAPI*)(LPCSTR, LPCSTR);
	FindWindowFn realFindWindow = nullptr;

	// One line a fact into SKSE's log folder of this game's own home, so the script can prove the check was reached.
	void Say(const char* a_line)
	{
		char home[MAX_PATH]{};
		if (const auto n = GetEnvironmentVariableA("USERPROFILE", home, MAX_PATH); n == 0 || n >= MAX_PATH) {
			return;
		}
		char path[MAX_PATH * 2]{};
		std::snprintf(path, sizeof(path), "%s\\Documents\\My Games\\Skyrim Special Edition\\SKSE\\SkyrimCoopTwin.log", home);
		if (std::FILE* file = nullptr; fopen_s(&file, path, "a") == 0 && file) {
			std::fprintf(file, "%s\n", a_line);
			std::fclose(file);
		}
	}

	HWND WINAPI FindWindowHook(LPCSTR a_class, LPCSTR a_window)
	{
		const auto found = realFindWindow(a_class, a_window);
		// a class can be an atom in the low word, no string
		if (reinterpret_cast<std::uintptr_t>(a_class) > 0xFFFF && std::strcmp(a_class, GAME_CLASS) == 0) {
			Say(found ? "asked for the game's window: another game has one, answered none" : "asked for the game's window: there is none");
			return nullptr;
		}
		return found;
	}

	// The slot of a function in the exe's import table, or null.
	void** ImportOf(const char* a_dll, const char* a_name)
	{
		const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
		const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
		const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (dir.VirtualAddress == 0) {
			return nullptr;
		}
		for (auto import = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); import->Name != 0; ++import) {
			if (_stricmp(reinterpret_cast<const char*>(base + import->Name), a_dll) != 0 || import->OriginalFirstThunk == 0) {
				continue;
			}
			const auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk);
			const auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
			for (int i = 0; names[i].u1.AddressOfData != 0; ++i) {
				if (IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
					continue;
				}
				const auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
				if (std::strcmp(byName->Name, a_name) == 0) {
					return reinterpret_cast<void**>(&slots[i].u1.Function);
				}
			}
		}
		return nullptr;
	}

	void Install()
	{
		const auto slot = ImportOf("USER32.dll", "FindWindowA");
		if (!slot) {
			Say("the game does not import FindWindowA: nothing hooked");
			return;
		}
		DWORD old = 0;
		if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
			Say("the import table could not be written: nothing hooked");
			return;
		}
		realFindWindow = reinterpret_cast<FindWindowFn>(*slot);
		*slot = reinterpret_cast<void*>(&FindWindowHook);
		VirtualProtect(slot, sizeof(void*), old, &old);
		Say("hooked the game's FindWindowA");
	}

	// SKSE's plugin version data, as CommonLibSSE-NG's SKSE::PluginVersionData lays it out.
	struct VersionData
	{
		std::uint32_t dataVersion;
		std::uint32_t pluginVersion;
		char          name[256];
		char          author[256];
		char          email[252];
		std::uint32_t independenceEx;
		std::uint32_t independence;
		std::uint32_t compatible[16];
		std::uint32_t skseMinimum;
	};
	static_assert(sizeof(VersionData) == 0x350);
}

extern "C"
{
	__declspec(dllexport) extern constinit const VersionData SKSEPlugin_Version{ 1, 1, "SkyrimCoopTwin", "", "", 0, 0,
		{ 0x01070680 },  // 1.7.104, the tested build
		0 };

	__declspec(dllexport) bool SKSEPlugin_Load(const void*)
	{
		char       on[4]{};
		const auto n = GetEnvironmentVariableA("SKYRIMCOOP_TWIN", on, sizeof(on));
		if (n == 1 && on[0] == '1') {
			Install();
		}
		return true;
	}
}
