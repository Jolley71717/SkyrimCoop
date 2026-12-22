#pragma once

#include <string>
#include <string_view>

// The game's random encounters, for the developer channel only: a test's scene is its own only while no traveller, thief or
// dragon the game rolls walks into it. A trigger box on the road (its script WETriggerScript) sends a story event as the player
// steps in; the story manager's nodes for it, the base game's and Dragonborn's, all want the game's own global WEEnabled to be
// 1. Those for the smaller world events (couriers, thieves, a kill's mourners) want WIEventsEnabled. Set to 0 in the console,
// nothing new starts; what runs already runs on. Main thread.
namespace Encounters
{
	// `encounters`: one line, key=value. switch=<WEEnabled's value> running=<the encounter quests that run now, by editor ID> of=<how
	// many the nodes hold>, eventSwitch= events= ofEvents= the same for WIEventsEnabled, talk=<whom the Dialogue Menu is open with>.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
