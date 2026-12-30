#pragma once

// Whether a load has to untie our player from what carries them (CartTie.h). No game here: tests/CartTieTests.cpp.
namespace CartTieRules
{
	// Our player as the world they are in is about to go for a save.
	struct Carried
	{
		bool tied = false;   // their 3D follows another reference, each frame
		bool cart = false;   // they name a cart as what carries them
		bool mount = false;  // they are on a mount
	};

	enum class Do
	{
		kNothing,
		kUntie,
	};

	// A mount's tie is the ride's own, which the game ends by itself: left alone. Any other is of the world that goes. The save that
	// is loaded has no part in this: what carries our player in it is tied by the load, after this.
	[[nodiscard]] constexpr Do AtLoad(const Carried& a_player)
	{
		return a_player.tied && (a_player.cart || !a_player.mount) ? Do::kUntie : Do::kNothing;
	}
}
