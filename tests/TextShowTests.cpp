#include "Test.h"

#include "SourceTree.h"
#include "Text.h"
#include "game/TextShowRules.h"

#include <chrono>
#include <string>
#include <vector>

// The developer channel's way to put any text on the screen for a picture (src/game/TextShowRules.h), and a notice that is
// kept (Text::Note), without the game.

namespace
{
	using namespace std::chrono_literals;
	using TextShowRules::Step;
	using Kind = Step::Kind;

	const TextShowRules::Clock::time_point START{ 1000s };

	struct English
	{
		English() { Text::Use("en", {}); }
		~English() { Text::Use("en", {}); }
	};

	std::optional<std::vector<Step>> Steps(std::vector<std::string_view> a_words)
	{
		std::string wrong;
		return TextShowRules::Steps(a_words, wrong);
	}
}

TEST("text: a notice that is kept is read in the language the player reads by then")
{
	const English english;
	const Text::Note plain{ "notice.lost" };
	const Text::Note port{ "notice.port", { { "port", 7777 } } };
	const Text::Note opening{ "notice.lost_opening", {}, { { "join", "menu.join" } } };
	const auto       refused = Text::Note::Refusal(Text::GetEnglish("reject.password"));
	const auto       foreign = Text::Note::Refusal("Come back tomorrow.");
	CHECK(plain.Now() == Text::GetEnglish("notice.lost"));
	CHECK(opening.Now().find(Text::GetEnglish("menu.join")) != std::string::npos);
	Text::Use("de", Text::Parse("notice.lost = Weg.\nnotice.port = Port {port}?\nnotice.lost_opening = Siehe {join}.\nmenu.join = Beitreten\nreject.password = Falsch.\n"));
	CHECK(plain.Now() == "Weg.");
	CHECK(port.Now() == "Port 7777?");
	CHECK(opening.Now() == "Siehe Beitreten.");
	CHECK(refused.Now() == "Falsch.");
	CHECK(foreign.Now() == "Come back tomorrow.");  // a changed server's: as it came
	CHECK(Text::Note{}.Empty());
	CHECK(Text::Note{}.Now().empty());
	CHECK(!plain.Empty());
	CHECK(!refused.Empty());
}

TEST("texts: every text can be shown, with a value in each of its placeholders, in every language")
{
	const English english;
	const auto    root = SourceTree::Root();
	REQUIRE(root);
	for (const std::string code : { "en", "en-gb", "de", "es", "es-mx", "fr", "it", "ja", "pl", "pt-br", "ru", "uk", "zh-cn", "zh-tw" }) {
		const auto file = SourceTree::Read(*root / "dist" / "lang" / (code + ".txt"));
		REQUIRE(!file.empty());
		Text::Use(code, Text::Parse(file));
		for (const auto& entry : Text::English()) {
			const auto line = TextShowRules::Line(entry.key);
			CHECK(!line.empty());
			CHECK(line.find('{') == std::string::npos);
		}
	}
}

TEST("texts: the letters of a language are each there once, without plain English's and the Chinese signs")
{
	const English english;
	Text::Table   plain;
	for (const auto& entry : Text::English()) {
		plain[std::string{ entry.key }] = "plain";
	}
	const auto only = [&](std::string a_text) {
		plain["menu.host"] = std::move(a_text);
		Text::Use("xx", plain);
		std::string all;
		for (const auto& line : TextShowRules::Letters()) {
			all += line;
		}
		return all;
	};
	CHECK(only("abc").empty());
	CHECK(only("\xE2\x80\x9E\xC3\xBC\xE2\x80\x9C \xC3\xBC\xE2\x80\x93\xD0\xB6") == "\xC3\xBC \xD0\xB6 \xE2\x80\x93 \xE2\x80\x9C \xE2\x80\x9E ");
	CHECK(only("\xE4\xBD\xA0\xE3\x80\x82\xE2\x80\xA6") == "\xE2\x80\xA6 \xE3\x80\x82 ");
}

TEST("texts: what is asked for is a key, a group of them, the letters or a language, and nothing else")
{
	CHECK((*Steps({ "lang:GERMAN", "letters", "chat.you" }) == std::vector<Step>{ { Kind::kLanguage, "de" }, { Kind::kLetters, "" }, { Kind::kText, "chat.you" } }));
	const auto notices = Steps({ "notice.*" });
	REQUIRE(notices.has_value());
	CHECK(notices->size() > 20u);
	for (const auto& step : *notices) {
		CHECK(step.word.starts_with("notice."));
	}
	std::string wrong;
	CHECK(!TextShowRules::Steps({ "chat.you", "chat.yuo" }, wrong));
	CHECK(wrong == "chat.yuo");
	CHECK(!Steps({ "nothing.*" }));
	CHECK(!Steps({ "lang:../secret" }));
	CHECK(!Steps({ "lang:" }));
}

TEST("texts: one comes after another with the pause between, and the player's own language once, after the last")
{
	TextShowRules::Show show;
	CHECK(!show.Done(START));
	show.Start(*Steps({ "lang:de", "chat.you", "lang:pl", "ping.you" }), 5s);
	CHECK(show.Next(START)->word == "de");
	CHECK(show.Next(START)->word == "chat.you");
	CHECK(!show.Next(START + 4s));
	CHECK(!show.Done(START + 4s));
	CHECK(show.Next(START + 5s)->word == "pl");
	CHECK(show.Next(START + 5s)->word == "ping.you");
	CHECK(show.Left() == 0u);
	CHECK(!show.Done(START + 9s));  // the last one is still on the screen
	CHECK(show.Done(START + 10s));
	CHECK(!show.Done(START + 11s));
	show.Start(*Steps({ "chat.you", "ping.you" }), 5s);
	CHECK(show.Next(START)->word == "chat.you");
	show.Stop();
	CHECK(!show.Next(START + 9s));
	CHECK(show.Done(START + 1s));
}

TEST("menu page: both pages that need more than three lines come up, with a notice and without")
{
	const English english;
	for (const std::string name : { "lost", "opening" }) {
		REQUIRE(TextShowRules::IsPage(name));
		for (const std::string notice : { "", "notice.steam_down" }) {
			const TextShowRules::Page page{ name, notice };
			MenuModel::Model          model;
			REQUIRE(TextShowRules::Walk(model, page));
			const auto view = model.Show(TextShowRules::World(page));
			CHECK(view.page == (name == "lost" ? MenuModel::Page::kRequest : MenuModel::Page::kMain));
			CHECK(std::ranges::count(view.body, '\n') == 3);
			CHECK(view.notice == (notice.empty() ? std::string{} : Text::Get(notice)));
		}
	}
	CHECK(!TextShowRules::IsPage("main"));
}

TEST("menu page: nothing chosen on a made-up page is done, and closing the menu ends it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::Read(*root / "src" / "game" / "Menu.cpp");
	const auto carries = code.find("void Do(const MenuModel::Command&");
	const auto stops = code.find("if (staged && a_command.kind != Kind::kClose) {", carries);
	REQUIRE(carries != std::string::npos);
	REQUIRE(stops != std::string::npos);
	CHECK(stops < code.find("switch (a_command.kind)", carries));
	const auto closed = code.find("void Closed(std::string_view");
	CHECK(code.find("staged.reset();", closed) < code.find("void Hide()", closed));
}
