#pragma once

#include <string>

// Our player shut in behind a friend who went on, brought to them (docs/DESIGN.md, "Shut in at the embassy"; the rules are
// src/game/ShutInRules.h). Main thread.
namespace ShutIn
{
	// Each frame while in the session, after GoTo::Frame.
	void Frame();
	// Leaving the session, a load.
	void Clear();
	// For the developer channel.
	std::string Describe();
}
