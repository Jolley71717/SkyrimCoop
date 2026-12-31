#include "Test.h"

#include "SourceTree.h"

#include "game/PictureRules.h"

// When RaceMenu is asked to lay pictures on a friend's stand-in and to take them off (src/game/PictureRules.h).

namespace
{
	struct Actor
	{
		bool parts = false;  // what it wears is there
		bool root = false;   // and its 3D, as our thread sees it
	};

	// RaceMenu's list and shapes as skee64 0.5.0.0 keeps them. Each step for one on the list goes through the worn parts and uses the
	// root without a look: a crash when the parts are there and the root is not.
	struct Overlays
	{
		void Step(const Actor* a_actor)
		{
			if (listed) {
				crashed |= a_actor->parts && !a_actor->root;
				++steps;
			}
		}
		void Add(Actor* a_actor, bool a_now)
		{
			listed = true;
			a_now ? Step(a_actor) : void(later = a_actor);
		}
		void Erase(Actor* a_actor, bool a_now)
		{
			a_now ? Step(a_actor) : void(later = a_actor);
			listed = false;
		}
		void NextFrame()
		{
			if (later) {
				Step(later);
				later = nullptr;
			}
		}

		bool   listed = false;
		bool   crashed = false;
		int    steps = 0;
		Actor* later = nullptr;
	};
}

TEST("pictures: laid at once on a character with its 3D")
{
	Overlays               racemenu;
	Actor                  actor{ .parts = true, .root = true };
	PictureRules::Pictures pictures;
	CHECK(pictures.Lay(racemenu, &actor, actor.root));
	CHECK(racemenu.listed);
	CHECK(racemenu.steps == 1);
	CHECK(!pictures.Waits());
	CHECK(!pictures.Tend(racemenu, &actor, actor.root));  // once
	CHECK(racemenu.steps == 1);
	CHECK(!racemenu.crashed);
}

TEST("pictures: with the worn parts there and no 3D yet they wait, and are laid once when it comes")
{
	Overlays               racemenu;
	Actor                  actor{ .parts = true };
	PictureRules::Pictures pictures;
	CHECK(!pictures.Lay(racemenu, &actor, actor.root));
	for (int frame = 0; frame < 5; ++frame) {
		CHECK(!pictures.Tend(racemenu, &actor, actor.root));
		racemenu.NextFrame();
	}
	CHECK(pictures.Waits());
	CHECK(!racemenu.listed);  // RaceMenu knows nothing of it yet
	actor.root = true;
	CHECK(pictures.Tend(racemenu, &actor, actor.root));
	CHECK(!pictures.Tend(racemenu, &actor, actor.root));
	CHECK(racemenu.listed);
	CHECK(racemenu.steps == 1);
	CHECK(!racemenu.crashed);
}

TEST("pictures: taken off while the character is built again, RaceMenu forgets it and touches nothing")
{
	Overlays               racemenu;
	Actor                  actor{ .parts = true, .root = true };
	PictureRules::Pictures pictures;
	pictures.Lay(racemenu, &actor, actor.root);
	actor.root = false;
	pictures.TakeOff(racemenu, &actor, actor.root);
	racemenu.NextFrame();
	CHECK(!racemenu.listed);
	CHECK(racemenu.steps == 1);  // the laying only
	CHECK(!racemenu.crashed);
}

TEST("pictures: taken off with its 3D there they go at once, and those that waited wait no more")
{
	Overlays               racemenu;
	Actor                  actor{ .parts = true, .root = true };
	PictureRules::Pictures pictures;
	pictures.Lay(racemenu, &actor, actor.root);
	pictures.TakeOff(racemenu, &actor, actor.root);
	CHECK(racemenu.steps == 2);
	CHECK(!racemenu.listed);

	actor.root = false;
	pictures.Lay(racemenu, &actor, actor.root);
	pictures.TakeOff(racemenu, &actor, actor.root);
	actor.root = true;
	CHECK(!pictures.Waits());
	CHECK(!pictures.Tend(racemenu, &actor, actor.root));
	CHECK(!racemenu.listed);
	CHECK(!racemenu.crashed);
}

// Code that only runs in the game, checked where it is written.
TEST("pictures: RaceMenu is asked for a stand-in's only through the rule, and those that wait are looked at every frame")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto racemenu = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RaceMenu.cpp"));
	CHECK(racemenu.contains("a_pictures.Lay(*overlays, a_actor, a_actor->Is3DLoaded())"));
	CHECK(racemenu.contains("a_given.pictures.TakeOff(*overlays, a_actor, a_actor->Is3DLoaded());"));
	CHECK(racemenu.contains("(HasPictures(actor.get()) ? 1 : 0)"));  // at a save: its own list goes into the save, not only what the pictures are drawn with
	CHECK(!racemenu.contains("overlays->Add(a_actor"));
	CHECK(!racemenu.contains("overlays->Erase("));

	const auto players = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RemotePlayersLeaving.cpp"));
	const auto tend = players.find("void TendGraveyard()");
	REQUIRE(tend != std::string::npos);
	const auto again = players.find("RaceMenu::AfterSave();", tend);
	const auto waits = players.find("RaceMenu::Tend();", tend);
	CHECK(again < waits);
	CHECK(waits < players.find("EngineDelete::Tick();", tend));
}
