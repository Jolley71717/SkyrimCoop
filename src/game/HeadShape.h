#pragma once

#include "ModLooks.h"

#include <optional>
#include <string>
#include <vector>

// The shape of a friend's head: every point of it moved, as a face editor's sculpting and its own sliders move it.
//
// Each part of a built head keeps the points it is drawn from beside its mesh (BSFaceGenBaseMorphExtraData, made by +438A50
// with the part), all of the face's sliders already in them. The game lays a face's expressions and speech over a copy of
// them at every update (+439970: +432840 puts them on the drawn mesh, the expressions go on top), so a face changed there
// still speaks, blinks and frowns. What is sent is how far each point is from the part's own mesh, as its file has it, with a
// fingerprint of that mesh: never the mesh. The friend's stand-in is given those points in place of its own, not on top of
// them: its sliders, its weight and a vampire's face are in them already, and none counts twice.
//
// The game's copy of a part gets points of its own (+4352C0), but a copy made of a built head shares them (+EDC740): points
// something else holds too are never written to, the stand-in is given its own first.
namespace HeadShape
{
	using Shape = std::vector<ModLooks::HeadPart>;

	// Our player's head as it is built now. a_left: parts that can't be sent. None while there is no head to read, or with no
	// face editor whose interface we know: the game's own sliders go with the face, and a friend's game works them out itself.
	[[nodiscard]] std::optional<Shape> Read(RE::Actor* a_actor, std::size_t& a_left);

	// A copy's shape from now on, for every head the game builds on it (FaceHook calls Finish with each part). Empty: none.
	// Main thread.
	void Give(const RE::TESNPC* a_copy, Shape a_shape);
	// One part of a head was built: a loading thread's or the main one's.
	void Finish(RE::NiAVObject* a_head, const RE::BGSHeadPart* a_part, const RE::TESNPC* a_npc);
	// On the head a stand-in has already, nothing built again: how many of the shape's parts it now has. None: it has no head.
	// Main thread, and only on a head that is in the world, so no loading thread is at it.
	std::optional<std::size_t> Show(RE::Actor* a_actor, const Shape& a_shape);
	// Before a load: the copies are gone.
	void Forget();

	// Developer channel, set-up of a test: our own player's face made larger or smaller by a share, as a sculpt would. How many
	// parts of the head.
	std::size_t TryOnOurs(float a_share);

	// Developer channel `modlooks`.
	[[nodiscard]] std::string Describe();
	// How a head differs from a shape: its parts with the points they should have, of those both have.
	[[nodiscard]] std::string Compare(RE::Actor* a_actor, const Shape& a_shape);
}
