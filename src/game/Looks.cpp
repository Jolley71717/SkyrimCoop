#include "game/Looks.h"

#include "game/LocalPlayer.h"
#include "net/Session.h"

namespace Looks
{
	bool Watcher::Due()
	{
		const auto ui = RE::UI::GetSingleton();
		return pace.Due(LookRules::Clock::now(), LocalPlayer::InWorld() && !(ui && ui->GameIsPaused()));
	}

	bool InSession()
	{
		const auto session = Session::Now();
		return session.host || session.welcomed;
	}
}
