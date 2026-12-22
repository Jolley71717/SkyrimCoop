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
//
// The second thing, only with SKYRIMCOOP_TWIN_CONSOLE=1 as well (games.ps1 -Console): console lines from outside, for a game
// without the mod, so what the mod does to a run can be told from what the game does. In SKSE's log folder of this game's
// home: a line written to SkyrimCoopTwin.do is run on the game's main thread, as the console would, and the file is taken
// away; SkyrimCoopTwin.state says each half second where the player is and how much each Windows heap holds.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
	constexpr char GAME_CLASS[] = "Skyrim Special Edition";

	using FindWindowFn = HWND(WINAPI*)(LPCSTR, LPCSTR);
	FindWindowFn realFindWindow = nullptr;

	using Path = char[MAX_PATH * 2];

	// A file in SKSE's log folder of this game's own home; false without one.
	bool InHome(const char* a_name, Path& a_path)
	{
		char home[MAX_PATH]{};
		if (const auto n = GetEnvironmentVariableA("USERPROFILE", home, MAX_PATH); n == 0 || n >= MAX_PATH) {
			return false;
		}
		std::snprintf(a_path, sizeof(a_path), "%s\\Documents\\My Games\\Skyrim Special Edition\\SKSE\\%s", home, a_name);
		return true;
	}

	// One line a fact, so the script can prove the check was reached.
	void Say(const char* a_line)
	{
		Path path{};
		if (!InHome("SkyrimCoopTwin.log", path)) {
			return;
		}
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

	// ---- console lines from outside (1.7.104's addresses, read in its code) ----

	std::uint8_t* const game = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));

	template <class F>
	F At(std::uintptr_t a_rva)
	{
		return reinterpret_cast<F>(game + a_rva);
	}

	// As the console's own caller does (+90C3A0): a Script (0x80 bytes, its text at +38), then +343D00 with the console's
	// compiler (1) and no target. The compiler object is empty; the text is freed by the script's destructor.
	void RunLine(const char* a_line)
	{
		const auto heap = At<void*>(0x369A810);
		const auto alloc = At<void* (*)(void*, std::uint64_t, std::uint32_t, char)>(0xCDE250);
		const auto free = At<void (*)(void*, void*, char)>(0xCDE6A0);
		const auto size = std::strlen(a_line) + 1;
		const auto script = static_cast<std::uint8_t*>(alloc(heap, 0x80, 0, 0));
		const auto text = static_cast<char*>(alloc(heap, size, 0, 0));
		if (!script || !text) {
			Say("no memory for a script");
			return;
		}
		std::memset(script, 0, 0x80);
		At<void* (*)(void*)>(0x342A40)(script);
		std::memcpy(text, a_line, size);
		*reinterpret_cast<char**>(script + 0x38) = text;
		std::uint64_t compiler[8]{};
		At<void (*)(void*, void*, int, void*)>(0x343D00)(script, compiler, 1, nullptr);
		At<void (*)(void*)>(0x342AC0)(script);
		free(heap, script, 0);
		char said[600]{};
		std::snprintf(said, sizeof(said), "ran: %s", a_line);
		Say(said);
	}

	// SKSE's interfaces, as CommonLibSSE-NG's SKSE/Impl/Stubs.h lays them out.
	struct SkseInterface
	{
		std::uint32_t skseVersion;
		std::uint32_t runtimeVersion;
		std::uint32_t editorVersion;
		std::uint32_t isEditor;
		void* (*QueryInterface)(std::uint32_t);
	};
	struct TaskInterface
	{
		std::uint32_t version;
		void (*AddTask)(void*);
	};
	struct Task
	{
		virtual void Run() = 0;
		virtual void Dispose() = 0;
	};
	TaskInterface* tasks = nullptr;

	// Written on the main thread by a Look, read by the watching thread once `looked` moved on.
	struct Place
	{
		std::uint32_t cell = 0;
		float         at[3]{};
	};
	Place             place;
	std::atomic<bool> looking = false;
	std::atomic<bool> running = false;
	std::uint32_t     looks = 0;
	char              line[512]{};

	struct Look final : Task
	{
		void Run() override
		{
			Place now;
			// the player (+31DF300): its place at +54, its cell at +60, a form's id at +14
			if (const auto player = *At<std::uint8_t**>(0x31DF300)) {
				if (const auto cell = *reinterpret_cast<std::uint8_t**>(player + 0x60)) {
					now.cell = *reinterpret_cast<std::uint32_t*>(cell + 0x14);
				}
				std::memcpy(now.at, player + 0x54, sizeof(now.at));
			}
			place = now;
			looking = false;
		}
		void Dispose() override {}
	};
	struct Line final : Task
	{
		void Run() override
		{
			RunLine(line);
			running = false;
		}
		void Dispose() override {}
	};

	void WriteState()
	{
		Path path{};
		Path half{};
		if (!InHome("SkyrimCoopTwin.state", path) || !InHome("SkyrimCoopTwin.state-new", half)) {
			return;
		}
		std::FILE* file = nullptr;
		if (fopen_s(&file, half, "w") != 0 || !file) {
			return;
		}
		std::fprintf(file, "look=%u cell=%08X x=%.0f y=%.0f z=%.0f\n", looks, place.cell, place.at[0], place.at[1], place.at[2]);
		HANDLE     heaps[256]{};
		const auto count = GetProcessHeaps(256, heaps);
		for (DWORD i = 0; i < count && i < 256; ++i) {
			HEAP_SUMMARY sum{};
			sum.cb = sizeof(sum);
			if (HeapSummary(heaps[i], 0, &sum)) {
				std::fprintf(file, "heap=%p process=%d allocated=%llu committed=%llu\n", heaps[i], heaps[i] == GetProcessHeap() ? 1 : 0,
					static_cast<unsigned long long>(sum.cbAllocated), static_cast<unsigned long long>(sum.cbCommitted));
			}
		}
		std::fclose(file);
		MoveFileExA(half, path, MOVEFILE_REPLACE_EXISTING);
	}

	DWORD WINAPI Watch(void*)
	{
		static Look look;
		static Line run;
		Path        order{};
		if (!InHome("SkyrimCoopTwin.do", order)) {
			return 0;
		}
		for (;;) {
			Sleep(500);
			if (!running) {
				std::FILE* file = nullptr;
				if (fopen_s(&file, order, "r") == 0 && file) {
					line[0] = 0;
					const bool got = std::fgets(line, sizeof(line), file) != nullptr;
					std::fclose(file);
					line[std::strcspn(line, "\r\n")] = 0;
					DeleteFileA(order);
					if (got && line[0]) {
						running = true;
						tasks->AddTask(&run);
					}
				}
			}
			// asked again only once answered: in a loading screen it is not, and `look` stands still
			if (!looking) {
				++looks;
				WriteState();
				looking = true;
				tasks->AddTask(&look);
			}
		}
	}

	void StartConsole(const SkseInterface* a_skse)
	{
		if (!a_skse || a_skse->runtimeVersion != 0x01070680) {
			Say("no console: not the game version its addresses are for");
			return;
		}
		tasks = static_cast<TaskInterface*>(a_skse->QueryInterface(4));
		if (!tasks) {
			Say("no console: SKSE gave no task interface");
			return;
		}
		if (const auto thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) {
			CloseHandle(thread);
			Say("console lines are taken from SkyrimCoopTwin.do");
		}
	}

	bool On(const char* a_name)
	{
		char       on[4]{};
		const auto n = GetEnvironmentVariableA(a_name, on, sizeof(on));
		return n == 1 && on[0] == '1';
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

	__declspec(dllexport) bool SKSEPlugin_Load(const void* a_skse)
	{
		if (On("SKYRIMCOOP_TWIN")) {
			Install();
			if (On("SKYRIMCOOP_TWIN_CONSOLE")) {
				StartConsole(static_cast<const SkseInterface*>(a_skse));
			}
		}
		return true;
	}
}
