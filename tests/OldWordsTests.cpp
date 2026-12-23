#include "Test.h"

#include "game/OldWords.h"
#include "game/SaveGuardRules.h"

// Another character loaded, or a new game started, while hosting (docs/DESIGN.md, "Another character while hosting"): what
// the session said of the last world's doors and traps is never made in the new one (src/game/OldWords.h).

using namespace OldWords;

namespace
{
	constexpr std::uint32_t US = 1;
	constexpr std::uint32_t FRIEND = 2;

	RefState Word(std::uint8_t a_open, std::uint8_t a_locked = RefState::kUnknown, std::uint32_t a_player = FRIEND, std::uint32_t a_ref = 0x10)
	{
		return RefState{ .refId = a_ref, .open = a_open, .locked = a_locked, .playerId = a_player };
	}
	bool Says(Doors& a_doors, const RefState& a_word, bool a_late = false) { return a_doors.Heard(a_word, US, a_late).Says(); }
}

TEST("old words: a load of the same character is the same world; another's, one with no id and a new game are not")
{
	Character character;
	character.Playing(7);
	CHECK(!character.Loaded(7));
	CHECK(character.Loaded(8));
	CHECK(!character.Loaded(8));
	CHECK(character.Loaded(0));
	CHECK(character.Loaded(0));  // none on either side: can't be told
	CHECK(character.Loaded(8));
	// A character named while it is played is the same one still.
	Character fresh;
	fresh.Playing(0);
	fresh.Playing(9);
	CHECK(!fresh.Loaded(9));
}

TEST("old words: a new game is nobody's until it is named, whatever id the game still says")
{
	Character character;
	character.Playing(7);
	character.New(7);
	character.Playing(7);
	CHECK(character.Ours() == 0);
	CHECK(character.Loaded(7));  // the last character's save again: another world than the new game's
	character.New(7);
	character.Playing(7);
	character.Playing(8);
	CHECK(!character.Loaded(8));
}

TEST("old words: with no other world every word passes whole")
{
	Doors doors;
	const auto word = Word(RefState::kYes, RefState::kNo);
	CHECK(doors.Heard(word, US, false) == word);
	CHECK(doors.Heard(word, US, false) == word);  // said again after a load of the same character
	Traps traps;
	CHECK(traps.Heard(0x20, 1, false));
	CHECK(traps.Heard(0x20, 1, false));
}

TEST("old words: in another world the kept words are not made, asked for again or not")
{
	Doors doors;
	CHECK(Says(doors, Word(RefState::kYes)));
	doors.Sent(Word(RefState::kYes, RefState::kNo, 0, 0x11));
	doors.NewWorld();
	CHECK(!Says(doors, Word(RefState::kYes, RefState::kUnknown, 0)));
	CHECK(!Says(doors, Word(RefState::kYes, RefState::kNo, 0, 0x11)));  // what we said there ourselves too
	Traps traps;
	CHECK(traps.Heard(0x20, 1, false));
	traps.Sent(0x21, 1);
	traps.NewWorld();
	CHECK(!traps.Heard(0x20, 1, false));
	CHECK(!traps.Heard(0x21, 1, false));
	CHECK(traps.Heard(0x22, 1, false));  // said in the new world
}

TEST("old words: a friend's change in the new world is made, without the old world's parts the server says with it")
{
	Doors doors;
	CHECK(Says(doors, Word(RefState::kNo, RefState::kNo)));  // unlocked in the old world
	doors.NewWorld();
	const auto now = doors.Heard(Word(RefState::kYes, RefState::kNo), US, false);  // opened now: said whole
	CHECK(now.open == RefState::kYes);
	CHECK(now.locked == RefState::kUnknown);
	// Asked for again after a reload of this character: its own part comes, the old one still does not.
	const auto again = doors.Heard(Word(RefState::kYes, RefState::kNo, 0), US, false);
	CHECK(again.open == RefState::kYes);
	CHECK(again.locked == RefState::kUnknown);
	const auto locked = doors.Heard(Word(RefState::kYes, RefState::kYes), US, false);
	CHECK(locked.locked == RefState::kYes);
	auto level = Word(RefState::kYes, RefState::kYes);
	level.lockLevel = 3;
	CHECK(doors.Heard(level, US, false).lockLevel == 3);
	doors.NewWorld();
	CHECK(!Says(doors, level));
}

TEST("old words: what was on its way as the new world came is the old world's, and stays so")
{
	Doors doors;
	doors.NewWorld();
	CHECK(!Says(doors, Word(RefState::kYes), true));
	CHECK(!Says(doors, Word(RefState::kYes, RefState::kUnknown, 0), false));
	CHECK(Says(doors, Word(RefState::kNo), false));
	Traps traps;
	traps.NewWorld();
	CHECK(!traps.Heard(0x20, 1, true));
	CHECK(!traps.Heard(0x20, 1, false));
	CHECK(traps.Heard(0x20, 2, false));
}

TEST("old words: our own report of the new world is this world's, back from the server before the reset is too")
{
	Doors doors;
	CHECK(Says(doors, Word(RefState::kYes, RefState::kNo)));
	doors.NewWorld();
	doors.Sent(Word(RefState::kNo, RefState::kUnknown, 0));
	const auto back = doors.Heard(Word(RefState::kNo, RefState::kNo, US), US, true);
	CHECK(back.open == RefState::kNo);
	CHECK(back.locked == RefState::kUnknown);
	// Another report of ours from before the load, still on its way, is the old world's.
	CHECK(!Says(doors, Word(RefState::kYes, RefState::kUnknown, US, 0x11), true));
	// So is one of a door we had said something of there.
	doors.Sent(Word(RefState::kYes, RefState::kUnknown, 0, 0x12));
	doors.NewWorld();
	CHECK(!Says(doors, Word(RefState::kNo, RefState::kUnknown, US, 0x12), true));
}

TEST("old words: a new session knows nothing of the last one's worlds")
{
	Doors doors;
	CHECK(Says(doors, Word(RefState::kYes)));
	doors.NewWorld();
	doors.Clear();
	CHECK(Says(doors, Word(RefState::kYes)));
	Traps traps;
	traps.Sent(0x20, 1);
	traps.NewWorld();
	traps.Clear();
	CHECK(traps.Heard(0x20, 1, false));
}

TEST("old words: a save's name is found in the game's list with the file's ending or without")
{
	CHECK(SaveGuardRules::SameSave("Save1_AB", "Save1_AB"));
	CHECK(SaveGuardRules::SameSave("Save1_AB", "save1_ab.ESS"));
	CHECK(!SaveGuardRules::SameSave("Save1_AB", "Save1_AC.ess"));
	CHECK(!SaveGuardRules::SameSave("Save1_AB", ".ess"));
}
