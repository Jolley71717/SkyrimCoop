#pragma once

#include "Name.h"
#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// What a line of text chat may hold (docs/DESIGN.md, "Text chat"). A line is another player's words on this player's
// screen, so it is held to more than a name is (Name.h): it must not break its row, hide or reorder letters, leave room
// that looks like nothing, be read as markup, or be long. The game that types a line cleans it as it is typed (Clean),
// the server passes on only a line that is clean already (Passes), and each game checks again what it hears. Free of the
// game and of the server, so the tests run all of it.
namespace ChatText
{
	// Characters (code points) of a line; the wire's bytes hold that many of the widest.
	inline constexpr std::size_t MAX_CHARACTERS = 200;
	static_assert(Protocol::MAX_CHAT_TEXT == MAX_CHARACTERS * 4, "every line of MAX_CHARACTERS must fit the wire");

	// Marks that stand on the letter before them (accents typed apart) one letter may carry: more pile up over the lines
	// above. Vietnamese and Hebrew stay within it.
	inline constexpr std::size_t MAX_MARKS = 3;

	[[nodiscard]] constexpr bool Within(char32_t a_point, char32_t a_first, char32_t a_last) { return a_point >= a_first && a_point <= a_last; }

	// Every blank there is but the tab, which is a control character: each becomes a plain space.
	[[nodiscard]] constexpr bool Blank(char32_t a_point)
	{
		return a_point == U' ' || a_point == 0xA0 || a_point == 0x1680 || Within(a_point, 0x2000, 0x200A) || a_point == 0x202F || a_point == 0x205F || a_point == 0x3000;
	}

	[[nodiscard]] constexpr bool Mark(char32_t a_point)
	{
		return Within(a_point, 0x0300, 0x036F) || Within(a_point, 0x0483, 0x0489) || Within(a_point, 0x0591, 0x05BD) || Within(a_point, 0x064B, 0x065F) ||
		       Within(a_point, 0x0E34, 0x0E3A) || Within(a_point, 0x0E47, 0x0E4E) || Within(a_point, 0x1AB0, 0x1AFF) || Within(a_point, 0x1DC0, 0x1DFF) ||
		       Within(a_point, 0x20D0, 0x20FF) || Within(a_point, 0xFE20, 0xFE2F);
	}

	// Whether a character may stand in a line: what a name may hold (no control character, no line or paragraph break, no
	// < or >, no zero-width or bidirectional control), less what else shows as nothing or as no letter.
	[[nodiscard]] constexpr bool Allowed(char32_t a_point)
	{
		if (!Name::Allowed(a_point)) {
			return false;
		}
		switch (a_point) {
		case 0x00AD:  // the soft hyphen
		case 0x034F:  // the grapheme joiner
		case 0x061C:  // the Arabic letter mark, a bidirectional control outside their block
		case 0x115F:  // the Hangul fillers: letters that show nothing
		case 0x1160:
		case 0x17B4:  // Khmer vowels that show nothing
		case 0x17B5:
		case 0x2800:  // the empty Braille pattern
		case 0x3164:
		case 0xFFA0:
		case 0xFFFC:  // stands for an object that is not there
			return false;
		default:
			break;
		}
		if (Within(a_point, 0x180B, 0x180F) || Within(a_point, 0xFE00, 0xFE0F)) {
			return false;  // variation selectors (and the Mongolian vowel separator)
		}
		if (Within(a_point, 0xE000, 0xF8FF) || a_point >= 0xE0000) {
			return false;  // private use, and the tag characters: text nobody sees
		}
		if (Within(a_point, 0xFDD0, 0xFDEF) || (a_point & 0xFFFE) == 0xFFFE) {
			return false;  // no characters at all
		}
		return true;
	}

	// a_text as a line may hold it: what is not UTF-8 or not Allowed dropped, every run of blanks one space (a row of
	// them could push words to where a new line would start, under a name of the writer's choosing), none at the start, at most
	// MAX_CHARACTERS. a_typing keeps a space at the end: the next word is still to come. "" when nothing is left.
	[[nodiscard]] inline std::string Clean(std::string_view a_text, bool a_typing = false)
	{
		std::string out;
		std::size_t kept = 0;
		std::size_t marks = 0;
		for (std::size_t at = 0; at < a_text.size() && kept < MAX_CHARACTERS;) {
			const auto character = Name::Decode(a_text, at);
			if (!character) {
				++at;
				continue;
			}
			const auto bytes = a_text.substr(at, character->length);
			at += character->length;
			if (!Allowed(character->point)) {
				continue;
			}
			if (Blank(character->point)) {
				marks = 0;
				if (!out.empty() && out.back() != ' ') {
					out += ' ';
					++kept;
				}
				continue;
			}
			marks = Mark(character->point) ? marks + 1 : 0;
			if (marks > MAX_MARKS) {
				continue;
			}
			out += bytes;
			++kept;
		}
		if (!a_typing && !out.empty() && out.back() == ' ') {
			out.pop_back();
		}
		return out;
	}

	// Whether a line from the wire is one: clean as it stands, and not empty.
	[[nodiscard]] inline bool Passes(std::string_view a_text)
	{
		return !a_text.empty() && a_text.size() <= Protocol::MAX_CHAT_TEXT && Clean(a_text) == a_text;
	}

	// A text as one of the game's text fields takes it word for word: one that starts with $ is a key of the game's own
	// translation there ("$Continue" shows as "Continue", in the reader's language), so a space goes before it
	// (the translator, AE ID 84658, SE ID 82544, looks at the first character alone).
	[[nodiscard]] inline std::string Literal(std::string_view a_text)
	{
		return a_text.starts_with('$') ? " " + std::string{ a_text } : std::string{ a_text };
	}

	// A player's name in the chat: held to what a line is, "Player N" when nothing is left.
	[[nodiscard]] inline std::string ShownName(std::string_view a_name, std::uint32_t a_id)
	{
		return Literal(Name::Shown(Clean(a_name), a_id));
	}
}
