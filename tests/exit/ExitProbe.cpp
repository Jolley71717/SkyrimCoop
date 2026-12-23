// A DLL with a static that says when it is destroyed, for tests/ExitTests.cpp: it is linked with the plugin's entry point
// (src/PluginEntry.cpp), as the plugin is. The static writes the file SKYRIMCOOP_EXIT_PROBE names.
#include <cstdio>
#include <cstdlib>

namespace
{
	struct Kept
	{
		Kept()
		{
			if (std::size_t size = 0; getenv_s(&size, file, "SKYRIMCOOP_EXIT_PROBE") != 0 || size == 0) {
				file[0] = '\0';
			}
		}

		~Kept()
		{
			std::FILE* out = nullptr;
			if (file[0] && fopen_s(&out, file, "w") == 0 && out) {
				std::fputs("destroyed", out);
				std::fclose(out);
			}
		}

		char file[1024]{};
	};

	Kept kept;
}
