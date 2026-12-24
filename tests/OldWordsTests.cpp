#include "Test.h"

#include "game/OldWords.h"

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

TEST("old words: a save's character is read from the name the game gives it; any other name says nothing")
{
	CHECK(CharacterOf("Save12_0000AB01_0_4C616E65_Tamriel_000001_20260101000000_1_1") == 0xAB01u);
	CHECK(CharacterOf("Save12_0000ab01_0_4C616E65_Tamriel_000001_20260101000000_1_1.ess") == 0xAB01u);
	CHECK(CharacterOf("Quicksave0_FEDCBA98_1_4C616E65_Tamriel_000001_20260101000000_1_1") == 0xFEDCBA98u);
	CHECK(CharacterOf("Save12_00000000_0_4C616E65_Tamriel_000001_20260101000000_1_1") == 0u);
	CHECK(CharacterOf("Save12_0000AB01_0_4C616E65_My_Cell_000001_20260101000000_1_1") == 0u);  // ten parts: the game reads none
	CHECK(CharacterOf("Save12_0000AB01_0_4C616E65") == 0u);
	CHECK(CharacterOf("Save12_0000AB0X_0_4C616E65_Tamriel_000001_20260101000000_1_1") == 0u);
	CHECK(CharacterOf("Save12__0_4C616E65_Tamriel_000001_20260101000000_1_1") == 0u);
	CHECK(CharacterOf("Save12_10000AB01_0_4C616E65_Tamriel_000001_20260101000000_1_1") == 0u);
	CHECK(CharacterOf("myname") == 0u);
	CHECK(CharacterOf("") == 0u);
}

TEST("old words: another world is another character's save, both known; one not known is taken for the same")
{
	Character character;
	character.Playing(7);
	CHECK(!character.Loaded(7));
	CHECK(character.Loaded(8));
	CHECK(!character.Loaded(8));
	CHECK(!character.Loaded(0));  // a save with a name of its own
	CHECK(!character.Loaded(0));
	CHECK(!character.Loaded(8));
	// A character named while it is played is the same one still.
	Character fresh;
	fresh.Playing(0);
	fresh.Playing(9);
	CHECK(!fresh.Loaded(9));
	CHECK(fresh.Loaded(7));
}

TEST("old words: a new game is nobody's until the game gives it its id, whatever id it still says")
{
	Character character;
	character.Playing(7);
	character.New(7);
	character.Playing(7);
	CHECK(character.Ours() == 0);
	character.Playing(8);
	CHECK(character.Ours() == 8);
	CHECK(!character.Loaded(8));
	CHECK(character.Loaded(7));  // the last character's again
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

TEST("old words: a door locked again in the new world is locked at its level, though the old world's was the same")
{
	const auto at = [](std::uint8_t a_locked, std::uint8_t a_open = RefState::kNo) {
		auto word = Word(a_open, a_locked);
		word.lockLevel = 3;
		return word;
	};
	Doors doors;
	CHECK(Says(doors, at(RefState::kYes)));
	CHECK(Says(doors, at(RefState::kNo)));  // picked in the old world
	doors.NewWorld();
	CHECK(doors.Heard(at(RefState::kNo, RefState::kYes), US, false).lockLevel == RefState::LEVEL_UNKNOWN);  // opened: no word on the lock
	const auto locked = doors.Heard(at(RefState::kYes, RefState::kYes), US, false);
	CHECK(locked.locked == RefState::kYes);
	CHECK(locked.lockLevel == 3);
	doors.NewWorld();
	CHECK(!Says(doors, at(RefState::kYes, RefState::kYes)));
	// Locked on its way as the new world came: neither is made.
	Doors other;
	CHECK(Says(other, at(RefState::kNo)));
	other.NewWorld();
	CHECK(!Says(other, at(RefState::kYes), true));
	CHECK(!Says(other, at(RefState::kYes), false));
}

TEST("old words: this world's own word, told from its record, is not taken for the last world's that was the same")
{
	Doors doors;
	Traps traps;
	CHECK(Says(doors, Word(RefState::kYes)));
	CHECK(traps.Heard(0x20, 1, false));
	doors.NewWorld();
	traps.NewWorld();
	doors.Sent(Word(RefState::kYes, RefState::kUnknown, 0));  // the record of this world's save has it so too
	traps.Sent(0x20, 1);
	CHECK(Says(doors, Word(RefState::kYes, RefState::kUnknown, 0)));  // an older save of it loaded, and the words asked for
	CHECK(traps.Heard(0x20, 1, false));
}

TEST("old words: a door a friend changed is known as theirs over our loads, until we change it or are in another world")
{
	Doors words;
	const auto say = [&](std::uint32_t a_player, bool a_late = false) {
		(void)words.Heard(Protocol::RefState{ .refId = 0x10, .locked = Protocol::RefState::kNo, .playerId = a_player }, 1, a_late);
		return words.Friends(0x10);
	};
	CHECK(!say(0));  // the session again
	CHECK(!say(1));  // our own
	CHECK(!say(2, true));  // of the world before
	CHECK(say(2));
	CHECK(say(0));  // said again after our load
	words.Told(Protocol::RefState{ .refId = 0x10, .locked = Protocol::RefState::kNo });  // our record says it after the load
	CHECK(words.Friends(0x10));
	words.Sent(Protocol::RefState{ .refId = 0x10, .locked = Protocol::RefState::kYes });
	CHECK(!words.Friends(0x10));
	CHECK(say(2));
	words.NewWorld();
	CHECK(!words.Friends(0x10));
	CHECK(say(2));
	words.Clear();
	CHECK(!words.Friends(0x10));
}
