#pragma once

#include "BodyShapes.h"
#include "ModLooks.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// The shapes of what is worn (common/BodyShapes.h): our player's, read from the meshes they are drawn with, and a friend's on
// their stand-in, which gets meshes of its own for it. Our own player's meshes, the shared ones and every other actor's are
// only read. bShareBodyShapes off: nothing is said, nothing answered, nothing shown.
//
// A stand-in wears its pieces as this game's files have them at once, and takes the friend's shape when it has come. What came
// is kept while the session lasts, so a piece put on again has its shape within a moment and is not sent again. All of it is
// in memory only, and nothing of it goes into a save: a mesh is no part of one.
//
// All on the game's own thread.
namespace WornShapes
{
	// Which meshes our player is drawn with now, for everyone. Empty with the switch off.
	[[nodiscard]] std::vector<BodyShapes::Print> Ours();

	// A stand-in that is there, with what its friend said they wear: every frame, looked at ten times a second.
	void Step(std::uint32_t a_player, RE::Actor* a_standIn, const std::vector<BodyShapes::Print>& a_theirs);

	// A friend's game wants the shape of a mesh our player wears. Answered only if it has shown that it has that mesh.
	void Asked(std::uint32_t a_player, const BodyShapes::Wanted& a_wanted);

	// The shape we asked a friend for.
	void Came(std::uint32_t a_player, BodyShapes::Places&& a_places);

	struct Out
	{
		std::uint32_t        player = 0;  // whom it is for
		ModLooks::Kind       kind = ModLooks::Kind::kShapeWanted;
		ModLooks::Shared     bytes;
	};
	// What is to be sent since it was last asked.
	[[nodiscard]] std::vector<Out> TakeOut();

	// A stand-in goes; the session ends.
	void Gone(RE::Actor* a_standIn);
	void Forget();

	// Developer channel, set-up of a test: every mesh our own player wears made wider or slimmer by a share, as if its files had
	// been made with BodySlide. How many. The one thing here that touches our own player's meshes: copies of them, as a friend's.
	std::size_t TryOnOurs(float a_share);

	// The developer channel's line: how many meshes were made for stand-ins and how many of those are still there.
	[[nodiscard]] std::string Describe();
}
