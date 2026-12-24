#pragma once

#include "ModLooks.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// RaceMenu, when a game has it (docs/DESIGN.md, "Players": "Looks from mods"): what it keeps of our player's looks beyond
// the game's own, read through the interfaces it offers other plugins, and a friend's put on their stand-in the same way.
// Only an interface that answers with a version checked here is used; without one, nothing is read and what friends send
// is kept but not shown. Main thread.
//
// RaceMenu saves what it holds of any actor in its own co-save. So nothing of a stand-in may be with it while a save is
// written: BeforeSave takes it all back, AfterSave gives it again.
namespace RaceMenu
{
	// At SKSE's kPostPostLoad, once RaceMenu listens: asks it for its interfaces. Says in the log what answered.
	void Connect();

	// The body's sliders, by name, each the value RaceMenu makes of all who set it (its own menu, a mod that hands out
	// bodies). None without the interface.
	[[nodiscard]] std::optional<std::vector<ModLooks::Slider>> ReadSliders(RE::Actor* a_actor);

	// Gives a stand-in its friend's sliders, in place of any another mod gave it here, and has its body built with them when
	// its 3D is loaded (one loaded later is built with them by RaceMenu). False without the interface.
	bool ShowSliders(RE::Actor* a_actor, const std::vector<ModLooks::Slider>& a_sliders);

	// Whether a stand-in still has the sliders it was given (true for one given none): another mod may set its own.
	[[nodiscard]] bool SlidersHold(RE::Actor* a_actor);

	// Whether it is here, with an interface we know.
	[[nodiscard]] bool Here();

	// The pictures laid over the skin that are drawn (a picture of its own, not see-through). a_left: how many of those can't
	// go (a texture's path no other game could use, a value out of range). None without the interfaces.
	[[nodiscard]] std::optional<std::vector<ModLooks::Overlay>> ReadOverlays(RE::Actor* a_actor, std::size_t& a_left);

	// Lays a friend's over their stand-in's skin, in place of any it had. One this game has no texture for, or no slot (its own
	// RaceMenu settings say how many each place has), is left out. How many of them are here; none without the interfaces. For a
	// stand-in whose 3D is not there yet they wait for it (PictureRules.h).
	std::optional<std::size_t> ShowOverlays(RE::Actor* a_actor, const std::vector<ModLooks::Overlay>& a_overlays);

	// What the makers of bones' changes made of an actor's third-person bones, a piece of armour's own with them
	// (ModLooks::Sendable leaves those out). None without the interface.
	[[nodiscard]] std::optional<std::vector<ModLooks::Bone>> ReadBones(RE::Actor* a_actor);

	// A friend's on their stand-in, in place of those it was given before; what armour it wears does stays. False: no interface.
	bool ShowBones(RE::Actor* a_actor, const std::vector<ModLooks::Bone>& a_bones);

	// What an actor's skin is drawn with, third person's. None without the interface. a_left: how many of it can't be sent.
	[[nodiscard]] std::optional<std::vector<ModLooks::Skin>> ReadSkins(RE::Actor* a_actor, std::size_t& a_left);

	// A friend's on their stand-in, in place of what it was given before; a texture that isn't here is left out. None: no
	// interface; true: some of what it wore is no more, which only a body built again shows.
	std::optional<bool> ShowSkins(RE::Actor* a_actor, const std::vector<ModLooks::Skin>& a_skins);

	// The dyes of the armour an actor wears. None without the interface. a_left: how many layers can't be sent.
	[[nodiscard]] std::optional<std::vector<ModLooks::Dye>> ReadDyes(RE::Actor* a_actor, std::size_t& a_left);

	// A friend's on the pieces of theirs that their stand-in wears now, and off those they are no more on: asked again and
	// again, since a piece may come on later than its dyes. True: a piece's dyes changed, which only a body built again shows.
	bool ShowDyes(RE::Actor* a_actor, const std::vector<ModLooks::Dye>& a_dyes);

	// The bodies and clothes of an actor made with its sliders again, from what RaceMenu keeps of them unshaped (WornShapes
	// changed that).
	void Reshape(RE::Actor* a_actor);

	// Before a stand-in goes: RaceMenu keeps nothing of it.
	void Forget(RE::Actor* a_actor);

	// The game ends with these still here: the same for each. Our own player's looks are not touched, and may be saved.
	void AtQuit(std::span<const std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>> a_standIns);

	// Around a save (above). AfterSave is asked every frame, and does nothing when nothing was taken back.
	void BeforeSave();
	void AfterSave();

	// Whether an actor is on RaceMenu's own list of those with pictures.
	[[nodiscard]] bool HasPictures(RE::Actor* a_actor);

	// Every frame: pictures that waited for a stand-in's 3D.
	void Tend();

	// A load: RaceMenu drops all it holds, and the stand-ins go with the world.
	void ForgetAll();

	// Developer channel, set-up of a test: one thing set on our own player as RaceMenu's menu or a mod would (LooksTry.h).
	[[nodiscard]] std::string TryOnOurs(std::span<const std::string_view> a_words);

	// The developer channel's line: what answered, our sliders, how many stand-ins have theirs.
	[[nodiscard]] std::string Describe();
}
