#pragma once

#include <string>
#include <vector>

// A friend's face drawn by the game itself, as it draws our own player's: skin tone, make-up, war paint, dirt.
//
// The game finishes each part of a head it builds in +433120 (id 26838; SE +3D2A60, id 26259). For the face it makes a
// blank texture, puts it on the face's material and has it drawn from a list of tint layers (the composer, +43C530) for our
// own player, or, with bUseFaceGenPreprocessedHeads off, for any NPC. That setting is on in every game: an NPC's face comes
// from a file made beforehand. Our copies of a preset have no such file, so their face stayed blank (the missing face
// texture). The hook is on the two calls of that function, +4330CD (every part of a new head) and +43D58E (one part
// changed): the game's own runs, then a copy's blank texture and its friend's layers go to the composer. The setting is
// never touched, and no other NPC's head is.
//
// RaceMenu jumps from the function's first bytes to its own (RegenerateHead_Hooked), so a call reaches it as before.
// Heads are built on the game's loading threads and on the main one: the layers are handed over under a lock (FaceHeads.h).
namespace FaceHook
{
	// One tint layer as the composer takes it. The texture belongs to a race's record and stays for the game run.
	struct Layer
	{
		RE::TESTexture*    texture = nullptr;
		RE::Color          color{};
		float              alpha = 0.0f;
		RE::TintMask::Type type{};
	};

	// Once, at kDataLoaded, before any head is built. False: one of the calls is not what it should be, nothing is hooked
	// (said in the log), and a friend's face gets one colour (Face::Tint).
	bool Install();
	[[nodiscard]] bool Installed();

	// A copy's layers from now on, lowest first, at most the composer's 16 (FaceRules::PaintedLayers). None: it is given one
	// colour. Main thread, before a head is built on it.
	void Give(const RE::TESNPC* a_copy, std::vector<Layer> a_layers);
	// Before a load: the copies are gone.
	void Forget();

	// Each frame, on the main thread. The composer draws every face on one canvas and copies it from there. While the race
	// menu changes our player's paint, our face shows that canvas itself, not a copy (+96BE70, "Player face tint"), and keeps
	// it until our head is built again: a friend's face drawn then would show on us. Ours is drawn on it again after.
	void Frame();

	// Whether a texture is one the hook had drawn for that copy.
	[[nodiscard]] bool DrawnFor(const RE::NiSourceTexture* a_texture, const RE::TESNPC* a_copy);

	// Developer channel `faces`: hooked, faces drawn, and on which threads.
	[[nodiscard]] std::string Describe();
}
