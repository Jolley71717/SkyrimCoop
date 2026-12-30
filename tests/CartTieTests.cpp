#include "Test.h"

#include "SourceTree.h"
#include "game/CartTieRules.h"

using CartTieRules::AtLoad;
using CartTieRules::Do;

TEST("cart tie: a load unties our player from a cart, and from nothing else that carries them")
{
	CHECK(AtLoad({ .tied = true, .cart = true }) == Do::kUntie);  // on the opening's cart
	CHECK(AtLoad({ .tied = true }) == Do::kUntie);                // the cart forgotten, the tie left: by an earlier load, or at the main menu
	CHECK(AtLoad({ .tied = true, .cart = true, .mount = true }) == Do::kUntie);
	CHECK(AtLoad({ .tied = true, .mount = true }) == Do::kNothing);  // a horse's own
	CHECK(AtLoad({}) == Do::kNothing);                               // on foot
	CHECK(AtLoad({ .mount = true }) == Do::kNothing);
	CHECK(AtLoad({ .cart = true }) == Do::kNothing);  // named, not tied: nothing to take off
}

// What the save ties our player to must stand: it is tied by the load, so the untying comes before the world goes, never after.
TEST("cart tie: our player is untied as the world goes for a save, under a guard, and at no other time")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto from = main.find("void LeaveWorld()");
	REQUIRE(from != std::string::npos);
	const auto leave = main.substr(from, main.find("\n\t}\n", from) - from);
	const std::string_view turn = "GameThread::Part(\"CartTie::BeforeLoad\", [&] { CartTie::BeforeLoad(); });";
	CHECK(leave.contains(turn));
	const auto at = main.find("CartTie::BeforeLoad();");
	REQUIRE(at != std::string::npos);
	CHECK(main.find("CartTie::BeforeLoad();", at + 1) == std::string::npos);
	// By the game's own function, and nothing written by us.
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/CartTie.cpp"));
	CHECK(code.contains("REL::RelocationID(19911, 20313)"));
	CHECK(!code.contains("unk1E8 ="));
	// ... and only when the rule says so.
	CHECK(code.contains("if (CartTieRules::AtLoad(carried) == CartTieRules::Do::kNothing) {\n\t\t\treturn;\n\t\t}\n"));
	const auto asked = code.find("CartTieRules::AtLoad(carried)");
	const auto done = code.find("\t\tdetach(player);\n");
	REQUIRE(asked != std::string::npos && done != std::string::npos);
	CHECK(asked < done);
}
