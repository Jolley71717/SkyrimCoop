#include "game/QuitFaces.h"

namespace QuitFaces
{
	void LetGo()
	{
		// Given a list of jobs it first makes one for each face; given none it only lets go of them all.
		using EmptyFn = void (*)(void* a_jobs);
		static const REL::Relocation<EmptyFn> empty{ REL::RelocationID(26415, 26996) };  // +43A3B0; SE +3D9320
		empty(nullptr);
		logs::info("Quit: the faces moved last were let go");
	}
}
