#include "Test.h"

#include "game/HelpBoxRules.h"

#include <vector>

// The developer channel's `boxes` without the game (src/game/HelpBoxRules.h): which open menus the rig may close, and
// the reply its state guard reads.

namespace
{
	using HelpBoxRules::Open;
}

TEST("help boxes: a tutorial box is closed; a message box, a book and the lock are not, and are named as left open")
{
	CHECK(HelpBoxRules::Closable("Tutorial Menu"));
	CHECK(!HelpBoxRules::Closable("MessageBoxMenu"));
	CHECK(!HelpBoxRules::Closable("Book Menu"));
	CHECK(!HelpBoxRules::Closable("Lockpicking Menu"));
	CHECK(!HelpBoxRules::Closable("HUD Menu"));
	CHECK(!HelpBoxRules::Closable("Tutorial_Menu"));  // the game's name, not `where`'s word for it
}

TEST("help boxes: the reply names what is closed and what holds input still, in `where`'s words")
{
	const std::vector<Open> open{ { "HUD Menu", false }, { "Tutorial Menu", true } };
	CHECK(HelpBoxRules::Reply(open, true, false) == "closed=Tutorial_Menu left=none tutorials=off");
	CHECK(HelpBoxRules::Reply(open, false, true) == "closable=Tutorial_Menu left=none tutorials=on");

	const std::vector<Open> both{ { "HUD Menu", false }, { "MessageBoxMenu", true }, { "Tutorial Menu", true } };
	CHECK(HelpBoxRules::Reply(both, true, std::nullopt) == "closed=Tutorial_Menu left=MessageBoxMenu tutorials=?");

	const std::vector<Open> none{ { "HUD Menu", false } };
	CHECK(HelpBoxRules::Reply(none, true, false) == "closed=none left=none tutorials=off");
	CHECK(HelpBoxRules::Reply({}, false, false) == "closable=none left=none tutorials=off");

	const std::vector<Open> book{ { "Book Menu", true }, { "Lockpicking Menu", true } };
	CHECK(HelpBoxRules::Reply(book, true, false) == "closed=none left=Book_Menu,Lockpicking_Menu tutorials=off");
}
