#pragma once

#include <string>

namespace FacePicture
{
	// Developer channel `faces picture`: the face tint texture our player's head is drawn with and a_standIn's, read back
	// from the graphics card, compared on the grid and both saved beside the log (SkyrimCoop_face_ours.bmp,
	// SkyrimCoop_face_friend.bmp). Main thread. same=1: the friend shows the picture we show (for a bot that sends our own
	// face back: --mirror).
	[[nodiscard]] std::string Command(RE::Actor* a_standIn);
}
