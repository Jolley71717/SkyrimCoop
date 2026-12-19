// Writes the menu's movie file (src/game/MenuMovie.h) to the path it is given. The build runs it (xmake.lua), so no
// compiled Flash file is kept in the repository.
#include "game/MenuMovie.h"

#include <cstdio>
#include <fstream>

int main(int a_count, char** a_args)
{
	if (a_count != 2) {
		std::fputs("usage: SkyrimCoopMenuMovie <file to write>\n", stderr);
		return 2;
	}
	const auto    movie = MenuMovie::Make();
	std::ofstream out{ a_args[1], std::ios::binary | std::ios::trunc };
	out.write(reinterpret_cast<const char*>(movie.data()), static_cast<std::streamsize>(movie.size()));
	out.close();
	return out ? 0 : 1;
}
