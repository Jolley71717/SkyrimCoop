#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FacePicture
{
	// Developer channel `faces picture`: the face tint texture our player's head is drawn with and a_standIn's, read back
	// from the graphics card, compared on the grid and both saved beside the log (SkyrimCoop_face_ours.bmp,
	// SkyrimCoop_face_friend.bmp). Main thread. same=1: the friend shows the picture we show (for a bot that sends our own
	// face back: --mirror).
	[[nodiscard]] std::string Command(RE::Actor* a_standIn);

	// `faces keep <name>`: our player's own face as our game draws it now, kept under that name (Kept).
	[[nodiscard]] std::string Keep(std::string_view a_name);

	// `faces whose`: every face here, ours and each friend's: whose kept picture it shows ("us=red p2=blue p3=other"), every
	// face material of its 3D looked at (faces=: more than one on a body is another head, "red+other" what each shows). Then
	// what no two faces may have in common: sharedMaterials=, sharedTextures=. live= counts the faces drawn with the
	// composer's own canvas instead of a texture of their own (the race menu's, +96BE70): the next face drawn shows on them.
	// Each is saved beside the log (SkyrimCoop_face_us.bmp, SkyrimCoop_face_p2.bmp...).
	[[nodiscard]] std::string Whose(const std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>>& a_standIns);
}
