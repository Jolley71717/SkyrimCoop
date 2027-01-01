#include "Test.h"

#include "IniFile.h"
#include "Name.h"
#include "SourceTree.h"
#include "Text.h"
#include "game/MenuModel.h"
#include "game/MenuMovie.h"

#include <filesystem>
#include <format>
#include <map>
#include <regex>
#include <set>
#include <sstream>

// The mod's menu without the game (src/game/MenuModel.h, MenuRows.h): every page is walked through, every setting has
// its place in it, and the movie file it needs is the one the code makes.

namespace
{
	using MenuModel::Command;
	using MenuModel::Key;
	using MenuModel::Model;
	using MenuModel::Page;
	using MenuModel::Role;
	using MenuModel::World;

	const MenuModel::Row* RowOf(const MenuModel::View& a_view, std::string_view a_id)
	{
		const auto it = std::ranges::find(a_view.rows, a_id, &MenuModel::Row::id);
		return it == a_view.rows.end() ? nullptr : &*it;
	}

	// Moves to a row with the arrow key, as a player does; false when there is none.
	bool GoTo(Model& a_model, const World& a_world, std::string_view a_id)
	{
		for (std::size_t i = 0; i < 64; ++i) {
			const auto view = a_model.Show(a_world);
			if (view.rows.at(view.focus).id == a_id) {
				return true;
			}
			(void)a_model.Press(Key::kDown, a_world);
		}
		return false;
	}

	// Goes to a row and chooses it, taking their time: no key right after the one that brought the page.
	std::optional<Command> Select(Model& a_model, const World& a_world, std::string_view a_id)
	{
		a_model.Unhurried();
		return GoTo(a_model, a_world, a_id) ? a_model.Press(Key::kSelect, a_world) : std::nullopt;
	}

	Command Asks(Command::Kind a_kind, std::string a_key, std::string a_value)
	{
		return { .kind = a_kind, .key = std::move(a_key), .value = std::move(a_value) };
	}

	World Playing()
	{
		World world;
		world.inWorld = true;
		world.steam = true;
		return world;
	}
}

TEST("menu rows: the difficulty page offers each player's own and every difficulty the ini knows, in the game's order")
{
	const auto options = MenuRows::Options(*MenuRows::Find("sDifficulty"));
	REQUIRE(options.size() == Settings::DIFFICULTIES.size() + 1);
	CHECK(options[0].value == "own");
	for (std::size_t at = 0; at < Settings::DIFFICULTIES.size(); ++at) {
		CHECK(options[at + 1].value == Settings::DIFFICULTIES[at]);
	}
}

TEST("menu: every setting the ini has is a row, is set elsewhere in the menu, or is for test machines only")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto            code = SourceTree::Read(*root / "src" / "Settings.h");
	const std::regex      read{ R"re(GetValue\(a_text, "([A-Za-z]+)"\))re" };
	std::set<std::string> keys;
	for (auto it = std::sregex_iterator(code.begin(), code.end(), read); it != std::sregex_iterator(); ++it) {
		keys.insert((*it)[1].str());
	}
	CHECK(keys.size() >= 14u);
	const auto ini = SourceTree::Read(*root / "dist" / "SkyrimCoop.ini");
	for (const auto& key : keys) {
		const int places = (MenuRows::Find(key) != nullptr) + (std::ranges::find(MenuRows::ELSEWHERE, key) != MenuRows::ELSEWHERE.end()) +
		                   (std::ranges::find(MenuRows::INI_ONLY, key) != MenuRows::INI_ONLY.end());
		if (places != 1) {
			Test::Fail(__FILE__, __LINE__, std::format("{} has {} places in the menu (src/game/MenuRows.h)", key, places));
		}
		if (!IniFile::GetValue(ini, key)) {
			Test::Fail(__FILE__, __LINE__, std::format("dist/SkyrimCoop.ini lacks {}", key));
		}
	}
	CHECK(keys.size() == MenuRows::ROWS.size() + MenuRows::ELSEWHERE.size() + MenuRows::INI_ONLY.size());
}

TEST("menu: every text a row or a page asks for is there")
{
	const auto known = [](std::string_view a_key) { return std::ranges::any_of(Text::English(), [&](const auto& a_entry) { return a_entry.key == a_key; }); };
	for (const auto& row : MenuRows::ROWS) {
		CHECK(known(row.name));
		CHECK(known(row.what));
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const std::regex quoted{ R"re("((?:menu|value|set|notice|chat|players|rest)\.[a-z0-9_.]+)")re" };
	std::size_t      found = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		if (name == "src/TextEnglish.h") {
			continue;
		}
		for (auto it = std::sregex_iterator(code.begin(), code.end(), quoted); it != std::sregex_iterator(); ++it) {
			++found;
			if (!known((*it)[1].str())) {
				Test::Fail(__FILE__, __LINE__, std::format("{} asks for '{}', which src/TextEnglish.h lacks", name, (*it)[1].str()));
			}
		}
	}
	CHECK(found > 60u);
}

TEST("menu: the most players runs from 2 to the protocol's sixteen, ten and sixteen among them")
{
	const auto row = MenuRows::Find("iMaxPlayers");
	REQUIRE(row != nullptr);
	const auto options = MenuRows::Options(*row);
	REQUIRE(options.size() == Protocol::MAX_PLAYERS - 1);
	static_assert(Protocol::MAX_PLAYERS >= 16);
	CHECK(options.front().value == "2");
	CHECK(options.back().value == std::to_string(Protocol::MAX_PLAYERS));
	CHECK(std::ranges::any_of(options, [](const auto& a_option) { return a_option.value == "10"; }));
	CHECK(std::ranges::any_of(options, [](const auto& a_option) { return a_option.value == "16"; }));
}

TEST("menu: each choice goes round all its options both ways, and each is a value the ini takes")
{
	for (const auto& row : MenuRows::ROWS) {
		const auto options = MenuRows::Options(row);
		if (row.kind != MenuRows::Kind::kChoice && row.kind != MenuRows::Kind::kList) {
			CHECK(options.empty());
			continue;
		}
		REQUIRE(options.size() >= 2u);
		for (const auto& option : options) {
			std::vector<std::string> notes;
			const auto               values = Settings::Parse(std::format("{} = {}\n", row.key, option.value), &notes);
			CHECK(notes.empty());
			CHECK(MenuRows::Value(row.key, values) == option.value);
			CHECK(!option.label.empty());
		}
		if (row.kind != MenuRows::Kind::kChoice) {
			continue;
		}
		Model model;
		auto  world = Playing();
		(void)Select(model, world, "settings");
		REQUIRE(GoTo(model, world, "set:" + std::string{ row.key }));
		const auto  first = MenuRows::Value(row.key, world.settings);
		std::string ini;
		for (const auto way : { Key::kRight, Key::kLeft }) {
			std::set<std::string> seen;
			for (std::size_t i = 0; i < options.size(); ++i) {
				const auto command = model.Press(way, world);
				REQUIRE(command);
				CHECK(command->kind == Command::Kind::kWrite && command->key == row.key);
				seen.insert(command->value);
				ini = IniFile::SetValue(ini, command->key, command->value);
				world.settings = Settings::Parse(ini);
			}
			CHECK(seen.size() == options.size());
			CHECK(MenuRows::Value(row.key, world.settings) == first);
		}
	}
}

TEST("menu: a percent the ini has and the menu does not offer is shown as one, and a press goes to the next offered")
{
	struct Case
	{
		const char* ini;
		const char* row;
		const char* shown;
		const char* right;
		const char* left;
	};
	for (const auto& at : { Case{ "iCatchUpXp = 25", "set:iCatchUpXp", "25 %", "30", "20" }, Case{ "iCatchUpXp = 3", "set:iCatchUpXp", "3 %", "5", "0" },
			 Case{ "iCatchUpXp = 80", "set:iCatchUpXp", "80 %", "0", "50" },  // above them all: round to the first
			 Case{ "iShareCombatXp = 60", "set:iShareCombatXp", "60 %", "75", "50" }, Case{ "iCatchUpXp = 30", "set:iCatchUpXp", "30 %", "50", "20" },
			 Case{ "iCatchUpXp = 0", "set:iCatchUpXp", "", "5", "50" } }) {
		World world;
		world.settings = Settings::Parse(at.ini);
		for (const auto way : { Key::kRight, Key::kLeft }) {
			Model model;
			(void)Select(model, world, "settings");
			REQUIRE(RowOf(model.Show(world), at.row));
			CHECK(RowOf(model.Show(world), at.row)->value == (*at.shown ? std::string{ at.shown } : Text::Get("value.off")));
			REQUIRE(GoTo(model, world, at.row));
			const auto command = model.Press(way, world);
			REQUIRE(command);
			CHECK(command->value == (way == Key::kRight ? at.right : at.left));
		}
	}
}

TEST("menu: hosting needs a save, joining a friend needs Steam")
{
	Model model;
	World world;
	auto  view = model.Show(world);
	CHECK(!RowOf(view, "host")->enabled);
	CHECK(!RowOf(view, "friends")->enabled);
	CHECK(RowOf(view, "address")->enabled);
	CHECK(view.body == Text::Get("menu.no_save"));
	CHECK(!Select(model, world, "host"));
	CHECK(!Select(model, world, "friends"));
	CHECK(model.At() == Page::kMain);

	world = Playing();
	const auto host = Select(model, world, "host");
	REQUIRE(host);
	CHECK(host->kind == Command::Kind::kHost);
}

TEST("menu: while a lost session is tried again, one row stops it, whether a try is under way or not")
{
	for (const auto role : { Role::kNone, Role::kFriend }) {
		Model model;
		auto  world = Playing();
		world.role = role;
		world.trying = true;
		const auto view = model.Show(world);
		CHECK(view.body == Text::Get("menu.trying"));
		CHECK(!RowOf(view, "host"));
		CHECK(!RowOf(view, "friends"));
		REQUIRE(RowOf(view, "leave"));
		CHECK(RowOf(view, "leave")->label == Text::Get("menu.stop_trying"));
		const auto stop = Select(model, world, "leave");
		REQUIRE(stop);
		CHECK(stop->kind == Command::Kind::kLeave);
	}
}

TEST("menu: a friend who hosts is found and joined")
{
	Model model;
	auto  world = Playing();
	const auto look = Select(model, world, "friends");
	REQUIRE(look);
	CHECK(look->kind == Command::Kind::kLookForFriends);
	CHECK(model.At() == Page::kFriends);
	CHECK(model.Show(world).body == Text::Get("menu.looking"));
	world.looked = true;
	CHECK(model.Show(world).body == Text::Get("menu.no_friends"));
	world.friends = { { "Lydia", 11 }, { "Serana", 22 } };
	const auto view = model.Show(world);
	CHECK(view.body.empty());
	CHECK(RowOf(view, "friend:1")->label == "Serana");
	CHECK(RowOf(view, "friend:1")->personal);
	const auto join = Select(model, world, "friend:1");
	REQUIRE(join);
	CHECK(join->kind == Command::Kind::kJoinFriend && join->lobby == 22u);
	CHECK(model.At() == Page::kMain);
	world.role = Role::kFriend;
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == Page::kMain);
	CHECK(model.Show(world).body == Text::Get("menu.joining"));
	world.welcomed = true;
	world.others = { { 2, "Serana" }, { 3, "Lydia" } };
	world.pingMs = 31;
	const auto body = model.Show(world).body;
	CHECK(body.find("31") != std::string::npos);
	CHECK(body.find("Serana, Lydia") != std::string::npos);
	CHECK(Select(model, world, "leave")->kind == Command::Kind::kLeave);
}

TEST("menu: stopping a game friends are in asks first, with No under the player's finger")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kHost;
	world.welcomed = true;
	CHECK(!RowOf(model.Show(world), "invite")->enabled);  // the lobby is not open yet
	world.lobby = true;
	CHECK(Select(model, world, "invite")->kind == Command::Kind::kInvite);
	CHECK(Select(model, world, "leave")->kind == Command::Kind::kLeave);  // nobody is there: no question

	world.others = { { 2, "Lydia" } };
	CHECK(!Select(model, world, "leave"));
	CHECK(model.At() == Page::kStop);
	CHECK(!model.Press(Key::kSelect, world));  // the second press of two is no answer
	CHECK(model.At() == Page::kStop);
	model.Unhurried();
	CHECK(!model.Press(Key::kSelect, world));  // "back" is where it starts
	CHECK(model.At() == Page::kMain);
	(void)Select(model, world, "leave");
	const auto stop = Select(model, world, "yes");
	REQUIRE(stop);
	CHECK(stop->kind == Command::Kind::kLeave);
	world.role = Role::kNone;
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == Page::kMain);
}

TEST("menu: an address is typed, corrected and joined, and one left empty is not")
{
	Model model;
	auto  world = Playing();
	CHECK(!Select(model, world, "address"));
	REQUIRE(model.Typing());
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.Typing());
	CHECK(RowOf(model.Show(world), "address")->what == Text::Get("menu.wrong"));
	model.Type(" host.example:77801\r\n");
	CHECK(!model.Press(Key::kErase, world));
	CHECK(RowOf(model.Show(world), "address")->value == " host.example:7780_");
	CHECK(!model.Press(Key::kDown, world));  // the arrows do nothing while typing
	const auto join = model.Press(Key::kSelect, world);
	REQUIRE(join);
	CHECK(*join == Asks(Command::Kind::kJoinAddress, "sServerAddress", "host.example:7780"));
	CHECK(!model.Typing());

	world.settings.serverAddress = "host.example";
	(void)Select(model, world, "address");
	CHECK(RowOf(model.Show(world), "address")->value == "host.example_");
	CHECK(!model.Press(Key::kBack, world));  // Esc drops what was typed, not the menu
	CHECK(!model.Typing());
	CHECK(model.Press(Key::kBack, world)->kind == Command::Kind::kClose);
}

TEST("menu: a password is seen only while it is typed")
{
	Model model;
	auto  world = Playing();
	world.settings.password = "sweetroll";
	(void)Select(model, world, "settings");
	const auto shown = model.Show(world);
	CHECK(RowOf(shown, "set:sPassword")->value == Text::Get("value.set"));
	CHECK(!RowOf(shown, "set:sPassword")->personal);  // "Set" gives nothing away
	for (const auto& row : shown.rows) {
		CHECK(row.value.find("sweetroll") == std::string::npos);
	}
	(void)Select(model, world, "set:sPassword");
	REQUIRE(model.Typing());
	CHECK(RowOf(model.Show(world), "set:sPassword")->value == "sweetroll_");
	CHECK(RowOf(model.Show(world), "set:sPassword")->personal);
	for (int i = 0; i < 20; ++i) {
		(void)model.Press(Key::kErase, world);
	}
	CHECK(*model.Press(Key::kSelect, world) == Asks(Command::Kind::kWrite, "sPassword", ""));  // none again
}

TEST("menu: what is typed fits the setting")
{
	CHECK(MenuRows::Typed("iPort", "7780") == "7780");
	CHECK(MenuRows::Typed("iPort", " 0081 ") == "81");
	CHECK(!MenuRows::Typed("iPort", ""));
	CHECK(!MenuRows::Typed("iPort", "0"));
	CHECK(!MenuRows::Typed("iPort", "65536"));
	CHECK(!MenuRows::Typed("sPassword", std::string(65, 'x')));
	CHECK(MenuRows::Typed("sPassword", std::string(64, 'x')));

	Model model;
	auto  world = Playing();
	(void)Select(model, world, "settings");
	(void)Select(model, world, "set:iPort");
	for (int i = 0; i < 4; ++i) {
		(void)model.Press(Key::kErase, world);
	}
	model.Type("9a9 999 9");
	CHECK(RowOf(model.Show(world), "set:iPort")->value == "99999_");  // digits only, and no more than a port has
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(RowOf(model.Show(world), "set:iPort")->what == Text::Get("menu.wrong"));

	// A letter of more than one byte goes as one, and is never cut in half by the limit.
	(void)model.Press(Key::kBack, world);
	(void)Select(model, world, "set:sPassword");
	model.Type(std::string(63, 'x') + "é");
	(void)model.Press(Key::kErase, world);
	model.Type("é");
	CHECK(RowOf(model.Show(world), "set:sPassword")->value == std::string(62, 'x') + "é_");
	(void)model.Press(Key::kErase, world);
	CHECK(RowOf(model.Show(world), "set:sPassword")->value == std::string(62, 'x') + "_");
}

TEST("menu: a name is the character's, Steam's, or typed")
{
	Model model;
	auto  world = Playing();
	(void)Select(model, world, "settings");
	(void)Select(model, world, "set:sPlayerName");
	CHECK(model.At() == Page::kOptions);
	CHECK(RowOf(model.Show(world), "option:character")->value == Text::Get("value.chosen"));
	CHECK(*Select(model, world, "option:") == Asks(Command::Kind::kWrite, "sPlayerName", ""));
	CHECK(model.At() == Page::kSettings);

	(void)Select(model, world, "set:sPlayerName");
	(void)Select(model, world, "type");
	model.Type("Ysolda");
	CHECK(*model.Press(Key::kSelect, world) == Asks(Command::Kind::kWrite, "sPlayerName", "Ysolda"));
	CHECK(model.At() == Page::kSettings);
	world.settings.playerName = "Ysolda";
	CHECK(RowOf(model.Show(world), "set:sPlayerName")->value == "Ysolda");
	CHECK(RowOf(model.Show(world), "set:sPlayerName")->personal);
}

TEST("menu: the language list has every language the mod ships, in its own words")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::set<std::string> files;
	for (const auto& entry : std::filesystem::directory_iterator{ *root / "dist" / "lang" }) {
		files.insert(entry.path().stem().string());
	}
	std::set<std::string> listed;
	for (const auto& [code, name] : MenuRows::LANGUAGES) {
		listed.insert(std::string{ code });
	}
	CHECK(files == listed);

	// In a Russian game there are more than the page shows at once, so the list moves with the player.
	Text::SetGameLanguage("ru");
	Model model;
	auto  world = Playing();
	(void)Select(model, world, "settings");
	(void)Select(model, world, "set:sLanguage");
	CHECK(model.Show(world).top == 0u);
	(void)model.Press(Key::kUp, world);  // round to the end
	auto view = model.Show(world);
	CHECK(view.focus == view.rows.size() - 1);
	CHECK(view.top == view.rows.size() - MenuModel::ROWS_SHOWN);
	model.Scroll(-100, world);
	view = model.Show(world);
	CHECK(view.top == 0u);
	CHECK(view.focus == MenuModel::ROWS_SHOWN - 1);
	const auto pick = model.Click(3, world);
	REQUIRE(pick);
	CHECK(pick->value == "de");
	Text::SetGameLanguage("en");
}

TEST("menu: a language the game's font has no letters for is not offered")
{
	const auto offers = [](std::string_view a_game, std::string_view a_code) {
		Text::SetGameLanguage(std::string{ a_game });
		const bool found = MenuRows::OptionOf(MenuRows::Options(*MenuRows::Find("sLanguage")), a_code) >= 0;
		Text::SetGameLanguage("en");
		return found;
	};
	CHECK(offers("en", "de"));
	CHECK(!offers("en", "pl"));
	CHECK(offers("pl", "pl"));
	CHECK(!offers("en", "ru"));
	CHECK(!offers("en", "ja"));
	CHECK(!offers("en", "zh-cn"));
	CHECK(offers("ru", "uk"));
	CHECK(!offers("ru", "ja"));
	CHECK(offers("ja", "ja"));
	CHECK(offers("zh-tw", "zh-cn"));
	CHECK(offers("ja", "en"));
}

TEST("menu: the menu key is the next key pressed, but none the menu itself needs")
{
	Model model{ [](std::uint32_t a_code) { return a_code == 0x3B ? std::string{ "F1" } : std::string{}; } };
	auto  world = Playing();
	(void)Select(model, world, "settings");
	CHECK(RowOf(model.Show(world), "set:iKeyMenu")->value == "F1");
	(void)Select(model, world, "set:iKeyMenu");
	REQUIRE(model.WaitingForKey());
	for (const std::uint32_t taken : { 0x00u, 0x01u, 0x1Cu, 0xC8u, 0xD0u, 0x100u }) {
		CHECK(!model.Pressed(taken));
	}
	CHECK(!model.Press(Key::kDown, world));
	CHECK(model.WaitingForKey());
	CHECK(*model.Pressed(0x44) == Asks(Command::Kind::kWrite, "iKeyMenu", "68"));
	CHECK(!model.WaitingForKey());
	world.settings.menuKey = 68;
	CHECK(RowOf(model.Show(world), "set:iKeyMenu")->value == "68");  // no name: its number
	(void)Select(model, world, "set:iKeyMenu");
	CHECK(!model.Press(Key::kBack, world));  // Esc gives up
	CHECK(!model.WaitingForKey());
	CHECK(model.At() == Page::kSettings);
	CHECK(model.Press(Key::kClose, world)->kind == Command::Kind::kClose);
}

TEST("menu: each key setting waits for its own key and writes its own setting")
{
	Model model;
	auto  world = Playing();
	(void)Select(model, world, "settings");
	world.settings.chatKey = 20;
	CHECK(MenuRows::Value("iChatKey", world.settings) == "20");
	world.settings.pingKey = 48;
	world.settings.showPings = false;
	CHECK(MenuRows::Value("iPingKey", world.settings) == "48");
	CHECK(MenuRows::Value("bShowPings", world.settings) != MenuRows::Value("bShowWaypoints", world.settings));
	world.settings.showWaypoints = false;
	CHECK(MenuRows::Value("bShowPings", world.settings) == MenuRows::Value("bShowWaypoints", world.settings));
	CHECK(MenuRows::Value("bShareWaypoint", world.settings) != MenuRows::Value("bShowWaypoints", world.settings));
	world.settings.shareWaypoint = false;
	CHECK(MenuRows::Value("bShareWaypoint", world.settings) == MenuRows::Value("bShowWaypoints", world.settings));
	(void)Select(model, world, "set:iFollowKey");
	CHECK(RowOf(model.Show(world), "set:iFollowKey")->value == "...");
	CHECK(RowOf(model.Show(world), "set:iKeyMenu")->value == "59");
	CHECK(*model.Pressed(0x42) == Asks(Command::Kind::kWrite, "iFollowKey", "66"));
	CHECK(!model.WaitingForKey());
}

TEST("menu: every page leads back to the first, and from there out")
{
	Model model;
	auto  world = Playing();
	for (const std::string_view into : { "friends", "settings" }) {
		(void)Select(model, world, into);
		CHECK(model.At() != Page::kMain);
		CHECK(!Select(model, world, "back"));
		CHECK(model.At() == Page::kMain);
	}
	(void)Select(model, world, "settings");
	(void)Select(model, world, "set:sLanguage");
	CHECK(!model.Press(Key::kBack, world));
	CHECK(model.At() == Page::kSettings);
	CHECK(model.Show(world).rows.at(model.Show(world).focus).id == "set:sLanguage");  // where the player was
	model.Open();
	CHECK(model.At() == Page::kMain);
	CHECK(Select(model, world, "close")->kind == Command::Kind::kClose);
}

TEST("menu: the mouse finds its row on any shape of screen")
{
	using namespace MenuModel::Layout;
	CHECK(MenuModel::RowAt(WIDTH / 2, ROWS_TOP) == std::size_t{ 0 });
	CHECK(MenuModel::RowAt(WIDTH / 2, ROWS_TOP + ROW * 2 + 1) == std::size_t{ 2 });
	CHECK(!MenuModel::RowAt(WIDTH / 2, ROWS_TOP - 1));
	CHECK(!MenuModel::RowAt(WIDTH / 2, ROWS_TOP + ROW * MenuModel::ROWS_SHOWN));
	CHECK(!MenuModel::RowAt(LEFT - 1, ROWS_TOP + 1));
	for (const auto& [width, height] : { std::pair{ 1280.0f, 720.0f }, { 2560.0f, 1440.0f }, { 3440.0f, 1440.0f }, { 1280.0f, 1024.0f } }) {
		const auto [x, y] = MenuModel::OnStage(width / 2, height / 2, width, height);
		CHECK(std::abs(x - WIDTH / 2) < 0.01f && std::abs(y - HEIGHT / 2) < 0.01f);
	}
	const auto [left, top] = MenuModel::OnStage(440, 0, 3440, 1440);  // an ultrawide screen has the stage in its middle
	CHECK(std::abs(left) < 0.01f && std::abs(top) < 0.01f);
	CHECK(MenuModel::OnStage(5, 5, 0, 0).first < 0);

	Model model;
	auto  world = Playing();
	model.Point(2, world);
	CHECK(model.Show(world).focus == 2u);
	model.Point(40, world);  // past the last row
	CHECK(model.Show(world).focus == 2u);
	CHECK(!model.Click(40, world));
	CHECK(model.Click(0, world)->kind == Command::Kind::kHost);
}

TEST("menu: the rows and all around them fit the panel")
{
	using namespace MenuModel::Layout;
	static_assert(ROWS_TOP + ROW * MenuModel::ROWS_SHOWN + 14 + 76 <= BOTTOM - 32);
	static_assert(LEFT + RIGHT == WIDTH);
	static_assert(TOP + BOTTOM == HEIGHT);
	Test::Checked();  // by the compiler
}

TEST("menu: a page's text of many lines is shown whole, clear of the notice and of the rows")
{
	using namespace MenuModel::Layout;
	const auto fit = [](int a_lines, int a_noticeLines) {
		const auto high = [&](int a_size) { return static_cast<float>(a_lines * a_size) * 1.25f; };
		return FitHead(high, static_cast<float>(a_noticeLines * 16) * 1.25f);
	};
	CHECK((fit(1, 0) == Head{}));
	CHECK((fit(2, 2) == Head{}));
	// The host's page for one whose connection was lost has four lines, and five in some languages.
	CHECK(fit(4, 0).size == 18);
	CHECK(fit(5, 0).size == 16);
	CHECK(fit(4, 1).size == 16);
	for (int lines = 1; lines <= 5; ++lines) {
		for (int notice = 0; notice <= 2; ++notice) {
			const auto head = fit(lines, notice);
			const auto noticeHigh = notice == 0 ? 0.0f : (std::min)(static_cast<float>(notice * 16) * 1.25f + FIELD_MARGIN, NOTICE_HEIGHT);
			if (lines <= 3 || lines + notice <= 5) {  // four lines and a notice of two are too much
				CHECK(head.body >= static_cast<float>(lines * head.size) * 1.25f + FIELD_MARGIN);
			}
			if (notice != 0 && head.body > BODY_HEIGHT) {
				CHECK(BODY_TOP + head.body <= head.noticeTop);
			}
			CHECK(BODY_TOP + head.body <= HEAD_END);
			CHECK(head.noticeTop + noticeHigh <= HEAD_END + 0.01f);
		}
	}
	// More than any size has room for: cut above the notice, never over it.
	const auto cut = fit(30, 2);
	CHECK(cut.size == 14);
	CHECK(BODY_TOP + cut.body <= cut.noticeTop);
	CHECK(cut.noticeTop + NOTICE_HEIGHT <= HEAD_END);
}

TEST("menu: Compare mods lists each player, and the plugins only one of two has")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kFriend;
	world.welcomed = true;
	model.Open();
	CHECK(!RowOf(model.Show(world), "mods"));  // nobody to compare with
	const auto diff = std::make_shared<const ModDiff::Difference>(ModDiff::Compare({ "Skyrim.esm", "Mine.esp" }, { "Skyrim.esm", "Theirs.esp" }));
	const auto same = std::make_shared<const ModDiff::Difference>(ModDiff::Compare({ "Skyrim.esm" }, { "skyrim.esm" }));
	world.others = { { 1, "Host", same }, { 3, "Lydia", diff }, { 4, "Unknown", nullptr } };
	CHECK(!Select(model, world, "mods"));
	REQUIRE(model.At() == Page::kMods);
	const auto page = model.Show(world);
	REQUIRE(RowOf(page, "mods:1") && RowOf(page, "mods:3") && RowOf(page, "mods:4"));
	CHECK(!RowOf(page, "mods:1")->enabled);  // the same: nothing to list
	CHECK(!RowOf(page, "mods:4")->enabled);
	CHECK(RowOf(page, "mods:3")->value == "different: 2");
	CHECK(!Select(model, world, "mods:3"));
	REQUIRE(model.At() == Page::kModsOf);
	auto list = model.Show(world);
	REQUIRE(list.rows.size() == 3u);
	CHECK(list.rows[0].label == "Theirs.esp" && list.rows[0].value == "only them");
	CHECK(list.rows[1].label == "Mine.esp" && list.rows[1].value == "only you");
	CHECK(!Select(model, world, "mod:0"));  // a row to read: nothing happens
	CHECK(model.At() == Page::kModsOf);
	world.others.erase(world.others.begin() + 1);  // they left: an empty list, no other player's
	CHECK(model.Show(world).rows.size() == 1u);
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == Page::kMain);
}

TEST("menu: a very long list of mods is cut, and says how many are left")
{
	std::vector<std::string> ours, theirs;
	for (int i = 0; i < 150; ++i) {
		ours.push_back(std::format("Ours{}.esp", i));
		theirs.push_back(std::format("Theirs{}.esp", i));
	}
	Model model;
	auto  world = Playing();
	world.role = Role::kHost;
	world.welcomed = true;
	world.others = { { 2, "Lydia", std::make_shared<const ModDiff::Difference>(ModDiff::Compare(ours, theirs)) } };
	(void)Select(model, world, "mods");
	(void)Select(model, world, "mods:2");
	const auto view = model.Show(world);
	REQUIRE(view.rows.size() == MenuModel::MODS_LISTED + 2);
	CHECK(view.rows[MenuModel::MODS_LISTED].label == "And 100 more");
}

TEST("menu: a friend's page lets them at our houses' chests only while those are for friends we choose")
{
	auto world = Playing();
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 3, "Lydia" } };
	for (const auto rule : { Protocol::HouseRule::kSession, Protocol::HouseRule::kEveryone, Protocol::HouseRule::kChosen, Protocol::HouseRule::kOwner }) {
		Model model;
		model.Open();
		world.settings.houses = rule;
		CHECK(!Select(model, world, "players"));
		CHECK(!Select(model, world, "player:3"));
		CHECK((RowOf(model.Show(world), "housefriend") != nullptr) == (rule == Protocol::HouseRule::kChosen));
		if (rule == Protocol::HouseRule::kChosen) {
			const auto command = Select(model, world, "housefriend");
			REQUIRE(command);
			CHECK(command->kind == Command::Kind::kHouseFriend);
			CHECK(command->id == 3);
		}
	}
}

TEST("menu: who can use the container opened last is chosen under the houses' rule, and one that can't be says why")
{
	using ClaimRules::Can;
	using ClaimRules::Rule;
	auto world = Playing();
	world.others = { { 3, "Lydia" } };
	Model model;
	model.Open();
	CHECK(!Select(model, world, "settings"));
	CHECK(RowOf(model.Show(world), "chest") == nullptr);  // none opened in this world
	world.chest = { .id = 0x1A332, .name = "Barrel", .can = Can::kYes };
	const auto rows = model.Show(world).rows;
	const auto at = std::ranges::find(rows, "chest", &MenuModel::Row::id);
	REQUIRE(at != rows.end());
	CHECK((at - 1)->id == "set:sHouses");
	CHECK(at->label == "Who can use Barrel");
	CHECK(at->value == "Everyone");
	CHECK(at->enabled);
	const auto command = Select(model, world, "chest");
	REQUIRE(command);
	CHECK(command->kind == Command::Kind::kChestRule);
	CHECK(command->id == 0x1A332u);
	CHECK(command->value == "chosen");
	const auto what = [&] { return RowOf(model.Show(world), "chest")->what; };
	const auto plain = what();
	world.chest.refills = true;
	CHECK(what() != plain);
	for (const auto can : { Can::kQuest, Can::kTheirs, Can::kFull }) {
		world.chest.can = can;
		world.chest.owner = "Ada";
		CHECK(!RowOf(model.Show(world), "chest")->enabled);
		CHECK(what().contains("Ada") == (can == Can::kTheirs));
	}
	// Claimed by another too (of another session): ours to change, and not to give up, and the page says why.
	world.chest.can = Can::kBoth;
	world.chest.rule = Rule::kOwner;
	CHECK(RowOf(model.Show(world), "chest")->enabled);
	CHECK(what().contains("Ada"));
	const auto both = Select(model, world, "chest");
	REQUIRE(both);
	CHECK(both->value == "chosen");
	// A claim for the friends chosen brings their choice to their page, whatever the houses' rule is.
	world.role = Role::kFriend;  // in a session: the players' page is there only then
	world.welcomed = true;
	Model friends;
	friends.Open();
	CHECK(!Select(friends, world, "players"));
	CHECK(!Select(friends, world, "player:3"));
	REQUIRE(RowOf(friends.Show(world), "mute") != nullptr);  // on their page
	CHECK(RowOf(friends.Show(world), "housefriend") == nullptr);
	world.chosenChests = true;
	CHECK(RowOf(friends.Show(world), "housefriend") != nullptr);
}

TEST("menu: a duel is asked for, answered and stopped, by a friend too, and only when the host allows them")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" }, { 3, "Lydia" } };
	model.Open();
	CHECK(!Select(model, world, "players"));
	CHECK(!Select(model, world, "player:3"));
	CHECK(RowOf(model.Show(world), "mute"));
	CHECK(!RowOf(model.Show(world), "duel:ask"));
	world.duels = true;
	model.Open();
	CHECK(!Select(model, world, "players"));
	CHECK(!RowOf(model.Show(world), "bans"));  // the host's alone
	CHECK(!Select(model, world, "player:3"));
	CHECK(!RowOf(model.Show(world), "kick"));
	CHECK(!RowOf(model.Show(world), "ban"));
	const auto is = [&](std::string_view a_row, Command::Kind a_kind, std::uint64_t a_id) {
		const auto command = Select(model, world, a_row);
		CHECK((command && *command == Command{ .kind = a_kind, .id = a_id }));
	};
	is("duel:ask", Command::Kind::kDuelAsk, 3);
	CHECK(model.At() == Page::kPlayers);
	world.duelAsked = 3;
	CHECK(!Select(model, world, "player:3"));
	CHECK(!RowOf(model.Show(world), "duel:ask"));
	is("duel:stop", Command::Kind::kDuelStop, 0);
	world.duelAsked = 0;
	model.Open();
	world.duelAsks = 1;
	CHECK(RowOf(model.Show(world), "duelasked")->value == "Host");
	CHECK(!Select(model, world, "duelasked"));
	CHECK(model.Show(world).body == "Host");
	CHECK(RowOf(model.Show(world), "duel:no"));
	is("duel:yes", Command::Kind::kDuelYes, 1);
	CHECK(model.At() == Page::kMain);
	CHECK(!Select(model, world, "duelasked"));
	is("duel:no", Command::Kind::kDuelNo, 1);
	world.duelAsks = 0;
	world.duelWith = 1;
	CHECK(!RowOf(model.Show(world), "duelasked"));
	is("duel:stop", Command::Kind::kDuelStop, 0);
	CHECK(model.At() == Page::kMain);
	CHECK(!Select(model, world, "players"));
	CHECK(!Select(model, world, "player:3"));
	CHECK(!RowOf(model.Show(world), "duel:ask")->enabled);  // one at a time
}

TEST("menu: a friend's page takes our player to them")
{
	Model model;
	auto  world = Playing();
	world.now += std::chrono::hours{ 1 };
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" }, { 3, "Lydia" } };
	model.Open();
	(void)Select(model, world, "players");
	(void)Select(model, world, "player:3");
	const auto page = model;
	const auto view = model.Show(world);
	const auto row = RowOf(view, "goto");
	REQUIRE(row);
	CHECK(row->label == "Go to Lydia");
	CHECK(row->personal);  // the developer channel leaves the name out
	CHECK(row->enabled);
	const Command go{ .kind = Command::Kind::kGoTo, .id = 3 };
	const auto    gone = Select(model, world, "goto");
	CHECK((gone && *gone == go));

	// Not from the main menu, nor out of our own opening.
	model = page;
	world.apart = true;
	CHECK(!RowOf(model.Show(world), "goto")->enabled);
	world.apart = false;
	world.inWorld = false;
	CHECK(!RowOf(model.Show(world), "goto")->enabled);
}

TEST("menu: the second click of a double click on a friend does not take our player to them")
{
	Model model;
	auto  world = Playing();
	world.now += std::chrono::hours{ 1 };
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" }, { 3, "Lydia" } };
	model.Open();
	(void)Select(model, world, "players");
	world.now += std::chrono::seconds{ 1 };
	(void)model.Show(world);
	world.now += MenuModel::SETTLE;
	REQUIRE(!model.Click(1, world));
	REQUIRE(model.At() == Page::kPlayer);
	REQUIRE(model.Show(world).rows[1].id == "goto");
	CHECK(!model.Click(1, world));
	world.now += MenuModel::SETTLE;
	CHECK(model.Click(1, world));
}

TEST("menu: the host's Players page removes, bans and unbans; a friend's does not")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" }, { 3, "Lydia" }, { 4, "Serana" } };
	model.Open();
	CHECK(!Select(model, world, "players"));
	CHECK(!RowOf(model.Show(world), "bans"));
	CHECK(!Select(model, world, "player:4"));
	CHECK(!RowOf(model.Show(world), "kick"));
	CHECK(!RowOf(model.Show(world), "ban"));
	model.Open();
	world.role = Role::kHost;
	world.others = { { 3, "Lydia" }, { 4, "Serana" } };
	CHECK(!Select(model, world, "players"));
	REQUIRE(model.At() == Page::kPlayers);
	CHECK(!RowOf(model.Show(world), "bans")->enabled);  // nobody is banned
	CHECK(!Select(model, world, "player:4"));
	REQUIRE(model.At() == Page::kPlayer);
	CHECK(model.Show(world).body == "Serana");
	world.others = { { 4, "Serana" } };  // Lydia left meanwhile: it is still Serana's page
	CHECK(!Select(model, world, "kick"));
	const auto kick = Select(model, world, "yes:kick");
	REQUIRE(kick);
	CHECK(kick->kind == Command::Kind::kKick);
	CHECK(kick->id == 4u);
	CHECK(model.At() == Page::kPlayers);
	(void)Select(model, world, "player:4");
	CHECK(!Select(model, world, "ban"));
	const auto ban = Select(model, world, "yes:ban");
	REQUIRE(ban);
	CHECK(ban->kind == Command::Kind::kBan);
	CHECK(ban->id == 4u);
	(void)Select(model, world, "player:4");
	world.others.clear();
	CHECK(model.Show(world).rows.size() == 1u);  // they left: nothing but the way back
	CHECK(!Select(model, world, "back"));
	world.bans = { { 0x51, "Serana", "2026-12-22" }, { 0x52, "~3fa2c1", "2026-12-01" } };
	CHECK(!Select(model, world, "bans"));
	REQUIRE(model.At() == Page::kBans);
	const auto unban = Select(model, world, "unban:1");
	REQUIRE(unban);
	CHECK(unban->kind == Command::Kind::kUnban);
	CHECK(unban->id == 0x52u);
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == Page::kMain);
}

TEST("menu: removing and banning ask first, with No under the player's finger, and say who goes and what then")
{
	for (const std::string what : { "kick", "ban" }) {
		Model model;
		auto  world = Playing();
		world.now += std::chrono::hours{ 1 };
		world.role = Role::kHost;
		world.welcomed = true;
		world.others = { { 3, "Lydia" }, { 4, "Serana" } };
		(void)Select(model, world, "players");
		(void)Select(model, world, "player:4");
		CHECK(!Select(model, world, what));
		REQUIRE(model.At() == Page::kSure);
		const auto view = model.Show(world);
		REQUIRE(view.rows.size() == 2u);
		CHECK(view.rows[0].id == "yes:" + what);
		CHECK(view.rows[view.focus].id == "back");
		CHECK(view.title == Text::Get("menu." + what));
		CHECK(view.body == Text::Format("menu." + what + ".ask", { { "name", "Serana" }, { "bans", Text::Get("menu.bans") } }));
		CHECK(view.body.find("Serana") != std::string::npos);
		CHECK(view.body.find('{') == std::string::npos);
		CHECK((view.body.find(Text::Get("menu.bans")) != std::string::npos) == (what == "ban"));
		// The second press of two is no answer; a later one is a No, and nobody goes.
		for (const auto passed : { std::chrono::milliseconds{ 0 }, MenuModel::SETTLE - std::chrono::milliseconds{ 1 } }) {
			auto soon = world;
			soon.now += passed;
			CHECK(!model.Press(Key::kSelect, soon));
			CHECK(!model.Click(1, soon));
			CHECK(model.At() == Page::kSure);
		}
		world.now += MenuModel::SETTLE;
		CHECK(!model.Press(Key::kSelect, world));
		CHECK(model.At() == Page::kPlayer);
		// Yes answers half a second after the page came, to a click and to Enter.
		CHECK(!Select(model, world, what));
		const auto asked = model;
		for (const bool click : { false, true }) {
			model = asked;
			const auto yes = [&] { return click ? model.Click(0, world) : model.Press(Key::kSelect, world); };
			const auto start = world.now;
			(void)model.Show(world);
			// Asked for without the helper's patience: the page came this moment.
			(void)model.Press(Key::kBack, world);
			CHECK(!model.Press(Key::kSelect, world));
			world.now += MenuModel::SETTLE;
			CHECK(!model.Press(Key::kSelect, world));
			REQUIRE(model.At() == Page::kSure);
			if (!click) {
				(void)model.Press(Key::kUp, world);
			}
			CHECK(!yes());
			world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
			CHECK(!yes());
			REQUIRE(model.At() == Page::kSure);
			// Lydia leaves meanwhile: it is still Serana who is asked about.
			world.others = { { 4, "Serana" } };
			world.now += std::chrono::milliseconds{ 1 };
			const auto done = yes();
			REQUIRE(done);
			CHECK(done->kind == (what == "kick" ? Command::Kind::kKick : Command::Kind::kBan));
			CHECK(done->id == 4u);
			CHECK(model.At() == Page::kPlayers);
			world.others = { { 3, "Lydia" }, { 4, "Serana" } };
			world.now = start;
		}
		// They leave by themselves: nothing but the way back. And with the session the question is over.
		model = asked;
		world.others = { { 3, "Lydia" } };
		const auto gone = model.Show(world);
		REQUIRE(gone.rows.size() == 1u);
		CHECK(gone.rows[0].id == "back");
		CHECK(gone.body.empty());
		model = asked;
		(void)model.SessionChanged(world.now);
		CHECK(model.At() == Page::kMain);
	}
}

TEST("menu: the questions before removing and banning name the player and fit three lines in every language")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t languages = 0;
	for (const auto& file : std::filesystem::directory_iterator{ *root / "dist" / "lang" }) {
		std::map<std::string, std::string> texts;
		std::istringstream                 lines{ SourceTree::Read(file.path()) };
		for (std::string line; std::getline(lines, line);) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (const auto at = line.find(" = "); at != std::string::npos) {
				texts[line.substr(0, at)] = line.substr(at + 3);
			}
		}
		++languages;
		for (const std::string key : { "menu.kick.ask", "menu.ban.ask" }) {
			const auto& text = texts[key];
			CHECK(text.find("{name}") != std::string::npos);
			CHECK((text.find("{bans}") != std::string::npos) == (key == "menu.ban.ask"));
			// As wide as the letters are, a sign of Chinese or Japanese for two; the placeholders for the longest name and the
			// page's own. About 75 fit a line of the page.
			std::size_t wide = Name::MAX_CHARACTERS + texts["menu.bans"].size();
			for (const char c : text) {
				const auto byte = static_cast<unsigned char>(c);
				wide += byte >= 0xE3 ? 2 : (byte & 0xC0) == 0x80 ? 0 : 1;
			}
			CHECK(wide <= 3u * 75u);
		}
	}
	CHECK(languages == 14u);
}

TEST("menu: each Spanish has one word of its own for a ban")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto spain = SourceTree::Read(*root / "dist" / "lang" / "es.txt");
	const auto mexico = SourceTree::Read(*root / "dist" / "lang" / "es-mx.txt");
	CHECK(spain.find("quitar el veto") != std::string::npos);
	CHECK(spain.find("bloque") == std::string::npos);
	CHECK(mexico.find("quitar el bloqueo") != std::string::npos);
	CHECK(mexico.find("veto") == std::string::npos);
}

TEST("menu: a session that ends under a page leaves the first page deaf to the key that was meant for it")
{
	for (const bool click : { false, true }) {
		Model model;
		auto  world = Playing();
		world.now += std::chrono::hours{ 1 };
		world.role = Role::kHost;
		world.welcomed = true;
		world.others = { { 4, "Serana" } };
		(void)Select(model, world, "players");
		REQUIRE(model.At() == Page::kPlayers);
		world.now += MenuModel::SETTLE;
		(void)model.Show(world);
		world.role = Role::kNone;
		world.welcomed = false;
		world.others.clear();
		(void)model.SessionChanged(world.now);
		REQUIRE(model.At() == Page::kMain);
		REQUIRE(GoTo(model, world, "host"));
		const auto at = model.Show(world).focus;
		const auto press = [&] { return click ? model.Click(at, world) : model.Press(Key::kSelect, world); };
		CHECK(!press());
		world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
		CHECK(!press());
		CHECK(model.At() == Page::kMain);
		world.now += std::chrono::milliseconds{ 1 };
		const auto went = press();
		CHECK((went || model.At() != Page::kMain));
	}
}

TEST("menu: the host answers each player who wants to join, and sees who vouches for them")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kHost;
	world.welcomed = true;
	CHECK(!RowOf(model.Show(world), "requests"));
	world.requests = { { 5, "Lydia", "skyrim_fan", true }, { 6, "Serana", "", false }, { 9, "Farkas", "", true } };
	const auto row = *RowOf(model.Show(world), "requests");
	CHECK(row.value == "3");
	CHECK(!Select(model, world, "requests"));
	REQUIRE(model.At() == Page::kRequests);
	const auto list = model.Show(world);
	CHECK(RowOf(list, "request:5")->value == "skyrim_fan");
	CHECK(RowOf(list, "request:6")->value == Text::Get("menu.request.by_address"));
	CHECK(RowOf(list, "request:5")->personal);
	const auto body = [&](std::string_view a_row) {
		(void)Select(model, world, a_row);
		REQUIRE(model.At() == Page::kRequest);
		const auto text = model.Show(world).body;
		(void)Select(model, world, "back");
		return text;
	};
	CHECK(body("request:5") == "Lydia\n" + Text::Format("menu.request.steam", { { "name", "skyrim_fan" } }));
	CHECK(body("request:6") == "Serana\n" + Text::Get("menu.request.address"));
	CHECK(body("request:9") == "Farkas\n" + Text::Get("menu.request.steam_unnamed"));
	world.requests[0].steamFriend = true;
	CHECK(body("request:5") == "Lydia\n" + Text::Format("menu.request.steam", { { "name", "skyrim_fan" } }) + "\n" + Text::Get("menu.request.friend"));
	world.requests[0].steamFriend = false;
	CHECK(body("request:5").ends_with("\n" + Text::Get("menu.request.not_friend")));
	world.requests[0].away = true;
	CHECK(RowOf(model.Show(world), "request:5")->value == Text::Get("menu.request.away"));
	CHECK(body("request:5").ends_with("\n" + Text::Get("menu.request.not_friend") + "\n" + Text::Get("menu.request.away.what")));
	world.requests[0].away = false;

	for (const auto& [id, kind] : { std::pair{ "letin", Command::Kind::kLetIn }, { "turnaway", Command::Kind::kTurnAway }, { "banasker", Command::Kind::kBanAsker } }) {
		(void)Select(model, world, "request:6");
		const auto answer = Select(model, world, id);
		REQUIRE(answer);
		CHECK(answer->kind == kind);
		CHECK(answer->id == 6u);
		CHECK(model.At() == Page::kRequests);
	}
	(void)Select(model, world, "request:6");
	world.requests.erase(world.requests.begin());  // another one gave up: it is still Serana's page
	CHECK(model.Show(world).body.starts_with("Serana"));
	world.requests.clear();
	CHECK(model.Show(world).rows.size() == 1u);  // she gave up too: nothing but the way back
	CHECK(model.Show(world).body.empty());
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == Page::kMain);
}

TEST("menu: one who joins is told that the host is asked")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kFriend;
	CHECK(model.Show(world).body == Text::Get("menu.joining"));
	world.waiting = true;
	CHECK(model.Show(world).body == Text::Get("menu.waiting"));
	CHECK(RowOf(model.Show(world), "leave"));
	world.welcomed = true;
	CHECK(model.Show(world).body != Text::Get("menu.waiting"));
}

TEST("menu: every page has a name for the developer channel")
{
	std::set<std::string_view> names;
	for (int page = 0; page <= static_cast<int>(MenuModel::LAST_PAGE); ++page) {
		const auto name = MenuModel::PageName(static_cast<Page>(page));
		CHECK(name != "unknown");
		CHECK(names.insert(name).second);
	}
}

TEST("menu: a setting that counts only at the next start leaves the running game as it is")
{
	Settings::Values running;
	auto             saved = Settings::Parse("bHost = true\nbSteam = false\nbDevChannel = true\niDevChannelPort = 7800\nsPassword = sweetroll\niMaxPlayers = 8\n");
	const auto       now = Settings::AtRun(saved, running);
	for (const auto& row : MenuRows::ROWS) {
		if (row.applies == MenuRows::Applies::kNextStart) {
			CHECK(MenuRows::Value(row.key, now) == MenuRows::Value(row.key, running));
		} else {
			CHECK(MenuRows::Value(row.key, now) == MenuRows::Value(row.key, saved));
		}
	}
	CHECK(!now.devChannel);
	CHECK(now.devChannelPort == running.devChannelPort);
}

TEST("menu: the movie is a whole file with nothing but a stage in it")
{
	const auto movie = MenuMovie::Make();
	REQUIRE(movie.size() > 21u);
	CHECK(movie[0] == 'F' && movie[1] == 'W' && movie[2] == 'S');
	CHECK(movie.size() == (movie[4] | movie[5] << 8u | movie[6] << 16u | static_cast<unsigned>(movie[7]) << 24u));
	// After the header (8), the stage's size (5 + 4 * 16 bits: 9), the rate and the frame count: tags to the end.
	std::vector<unsigned> tags;
	std::size_t           at = 8 + 9 + 4;
	while (at + 2 <= movie.size()) {
		const unsigned tag = movie[at] | movie[at + 1] << 8u;
		tags.push_back(tag >> 6);
		at += 2 + (tag & 0x3F);
	}
	CHECK(at == movie.size());
	const std::vector<unsigned> want{ 69, 9, 1, 0 };  // FileAttributes, SetBackgroundColor, ShowFrame, End
	CHECK(tags == want);
}

TEST("menu: About shows the version and writes a bug report, and says how the last one went")
{
	Model model;
	auto  world = Playing();
	world.version = "0.4.0";
	CHECK(RowOf(model.Show(world), "about"));
	CHECK(!Select(model, world, "about"));
	CHECK(model.At() == Page::kAbout);
	auto view = model.Show(world);
	CHECK(view.title == Text::Get("menu.about"));
	CHECK(view.body == Text::Format("menu.about.body", { { "version", "0.4.0" } }));
	CHECK(view.body.find("0.4.0") != std::string::npos);
	CHECK(RowOf(view, "report")->enabled);
	const auto report = Select(model, world, "report");
	REQUIRE(report);
	CHECK(report->kind == Command::Kind::kReport);
	CHECK(model.At() == Page::kAbout);  // stays, so the result shows when it is written

	world.report = "SkyrimCoop-report-2026-11-29_10-15-00.txt";
	CHECK(model.Show(world).body.find(world.report) != std::string::npos);
	world.report.clear();
	world.reportFailed = true;
	CHECK(model.Show(world).body.ends_with(Text::Get("menu.report_failed")));

	CHECK(!Select(model, world, "back"));
	CHECK(model.At() == Page::kMain);
}


TEST("menu: a friend turned away for the password finds it on the first page, and types it there")
{
	CHECK(Text::IsWrongPassword("Wrong password."));
	CHECK(!Text::IsWrongPassword("The game is full (4 players)."));
	MenuModel::World world;
	world.steam = true;
	Model model;
	const auto has = [&](std::string_view a_id) { const auto view = model.Show(world); return std::ranges::find(view.rows, a_id, &MenuModel::Row::id) != view.rows.end(); };
	CHECK(!has("set:sPassword"));
	world.wrongPassword = true;
	REQUIRE(has("set:sPassword"));
	world.now += MenuModel::SETTLE;
	(void)Select(model, world, "set:sPassword");
	REQUIRE(model.Typing());
	model.Type("sweetroll");
	CHECK(*model.Press(Key::kSelect, world) == Asks(Command::Kind::kWrite, "sPassword", "sweetroll"));
	CHECK(has("friends") && has("address"));  // to join again
	world.role = MenuModel::Role::kFriend;    // joining: not there
	CHECK(!has("set:sPassword"));
}

namespace
{
	std::string On(Model& a_model, const World& a_world)
	{
		const auto view = a_model.Show(a_world);
		return view.rows.at(view.focus).id;
	}

	// The host, on Lydia's page while she asks for a duel.
	World Asked(Model& a_model)
	{
		auto world = Playing();
		world.now = MenuModel::World{}.now + std::chrono::hours{ 1 };
		world.role = Role::kHost;
		world.welcomed = true;
		world.duels = true;
		world.others = { { 2, "Lydia" }, { 3, "Serana" } };
		world.duelAsks = 2;
		a_model.Open();
		(void)Select(a_model, world, "players");
		(void)Select(a_model, world, "player:2");
		return world;
	}
}

TEST("menu: when a duel's ask runs out, the player stays on the row they were on, and Enter on No never removes anybody")
{
	for (const std::string row : { "duel:yes", "duel:no", "mute", "kick", "ban", "back" }) {
		for (const bool seen : { false, true }) {  // whether the change was drawn before the key came
			Model model;
			auto  world = Asked(model);
			REQUIRE(GoTo(model, world, row));
			model.Unhurried();
			world.duelAsks = 0;
			const bool gone = row.starts_with("duel:");
			if (seen) {
				CHECK(On(model, world) == (gone ? "back" : row));
			}
			const auto command = model.Press(Key::kSelect, world);
			if (gone) {
				CHECK(!command);
				CHECK(model.At() == Page::kPlayer);  // nor does it go back: the key was for the row that is gone
				CHECK(On(model, world) == "back");
				world.now += MenuModel::SETTLE;
				CHECK(!model.Press(Key::kSelect, world));
				CHECK(model.At() == Page::kPlayers);
			} else if (row == "kick" || row == "ban" || row == "mute") {
				CHECK(command.has_value() == (row == "mute"));
				CHECK(model.At() == (row == "mute" ? Page::kPlayer : Page::kSure));
				CHECK(model.Show(world).title == Text::Get(row == "mute" ? "menu.players" : "menu." + row));
			}
		}
	}
}

TEST("menu: a row that does something else now is another row")
{
	Model model;
	auto  world = Asked(model);
	world.duelAsks = 0;
	world.duelAsked = 2;
	REQUIRE(GoTo(model, world, "duel:stop"));  // take it back
	world.duelAsked = 0;
	world.duelWith = 2;  // she said yes: it gives the fight up now
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(On(model, world) == "back");

	world.duelWith = 0;
	world.duelAsks = 2;
	model.Open();
	REQUIRE(GoTo(model, world, "duelasked"));
	world.duelAsks = 3;
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.At() == Page::kMain);
	CHECK(On(model, world) == "settings");

	model.Open();
	world.rest = { .answerable = true, .ours = true };
	REQUIRE(GoTo(model, world, "rest_no"));
	world.rest.ours = false;
	CHECK(!model.Press(Key::kSelect, world));

	model.Open();
	world.trying = true;
	REQUIRE(GoTo(model, world, "leave"));
	world.trying = false;
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.At() == Page::kMain);
}

TEST("menu: in the lists of players, bans, friends and requests the player stays with the one they were on")
{
	Model model;
	auto  world = Asked(model);
	world.bans = { { 11, "Aela", "" }, { 12, "Farkas", "" }, { 13, "Vilkas", "" } };
	world.requests = { { .number = 5, .name = "Aela" }, { .number = 6, .name = "Farkas" } };
	world.friends = { { "Aela", 21 }, { "Farkas", 22 } };

	model.Open();
	(void)Select(model, world, "players");
	REQUIRE(GoTo(model, world, "player:3"));
	world.others = { { 3, "Serana" }, { 4, "Uthgerd" } };
	CHECK(On(model, world) == "player:3");
	world.others = { { 4, "Uthgerd" } };
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.At() == Page::kPlayers);
	CHECK(On(model, world) == "back");

	(void)Select(model, world, "bans");
	REQUIRE(GoTo(model, world, "unban:1"));
	model.Unhurried();
	world.bans.erase(world.bans.begin());
	const auto unban = model.Press(Key::kSelect, world);
	REQUIRE(unban);
	CHECK(unban->id == 12u);
	world.bans.erase(world.bans.begin());
	CHECK(!model.Press(Key::kSelect, world));

	model.Open();
	(void)Select(model, world, "requests");
	REQUIRE(GoTo(model, world, "request:6"));
	world.requests.erase(world.requests.begin());
	(void)model.Press(Key::kSelect, world);
	CHECK(model.At() == Page::kRequest);
	REQUIRE(GoTo(model, world, "turnaway"));
	world.requests.clear();
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(On(model, world) == "back");

	world.role = Role::kNone;
	model.Open();
	(void)Select(model, world, "friends");
	REQUIRE(GoTo(model, world, "friend:1"));
	world.friends.erase(world.friends.begin());
	const auto join = model.Press(Key::kSelect, world);
	REQUIRE(join);
	CHECK(join->lobby == 22u);
}

TEST("menu: a click just as the rows move counts only for the row that was there, and a key the player moves with ends the wait")
{
	Model model;
	auto  world = Asked(model);
	const auto rows = model.Show(world).rows;
	const auto no = static_cast<std::size_t>(std::ranges::find(rows, "duel:no", &MenuModel::Row::id) - rows.begin());
	world.duelAsks = 0;  // where No was is Remove now
	REQUIRE(model.Show(world).rows.at(no).id == "kick");
	CHECK(!model.Click(no, world));
	CHECK(model.Show(world).rows.at(0).id == "mute");
	CHECK(model.Click(0, world));  // it hasn't moved
	world.now += MenuModel::SETTLE;
	CHECK(!model.Click(no, world));
	CHECK(model.At() == Page::kSure);

	world = Asked(model);
	REQUIRE(GoTo(model, world, "duel:no"));
	world.duelAsks = 0;
	CHECK(On(model, world) == "back");
	(void)model.Press(Key::kUp, world);
	model.Unhurried();
	CHECK(!model.Press(Key::kSelect, world));  // they went there themselves
	CHECK(model.At() == Page::kSure);
	CHECK(model.Show(world).title == Text::Get("menu.ban"));
}

TEST("menu: friends who arrive after the page came up get the mark, unless the player has touched it, and Enter waits for them to be seen")
{
	World world;
	world.steam = true;
	world.now += std::chrono::hours{ 1 };
	Model model;
	(void)Select(model, world, "friends");
	CHECK(On(model, world) == "again");
	const auto touched = model;

	world.friends = { { "Aela", 21 } };
	CHECK(!model.Press(Key::kSelect, world));  // meant for "Look again"
	auto drawn = touched;
	CHECK(On(drawn, world) == "friend:0");
	world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
	CHECK(!drawn.Press(Key::kSelect, world));
	world.now += std::chrono::milliseconds{ 1 };
	auto join = drawn.Press(Key::kSelect, world);
	REQUIRE(join);
	CHECK(join->lobby == 21u);

	// Another one above her: not somebody the player has seen.
	auto more = touched;
	CHECK(On(more, world) == "friend:0");
	world.now += MenuModel::SETTLE;
	world.friends = { { "Farkas", 22 }, { "Aela", 21 } };
	CHECK(!more.Press(Key::kSelect, world));

	// They went to a row, or pointed at one: they stay on it.
	world.friends.clear();
	for (const bool mouse : { false, true }) {
		world.now += MenuModel::SETTLE;
		auto moved = touched;
		if (mouse) {
			moved.Point(0, world);
		} else {
			(void)moved.Press(Key::kDown, world);
			(void)moved.Press(Key::kUp, world);
		}
		auto later = world;
		later.friends = { { "Aela", 21 } };
		CHECK(On(moved, later) == "again");
	}
}

TEST("menu: on a page nobody has touched the mark never moves onto a row that ends something or sends somebody away")
{
	Model model;
	auto  world = Asked(model);
	CHECK(On(model, world) == "mute");
	world.duelAsks = 0;
	CHECK(On(model, world) == "mute");
	world.others.clear();
	CHECK(On(model, world) == "back");

	// The first page comes up while nobody plays together yet; then a session's first row is the one that leaves it.
	World alone;
	alone.inWorld = true;
	alone.now += std::chrono::hours{ 1 };
	model.Open();
	REQUIRE(On(model, alone) == "host");
	auto with = alone;
	with.trying = true;
	REQUIRE(model.Show(with).rows.at(0).id == "leave");
	CHECK(On(model, with) == "settings");
	CHECK(!model.Press(Key::kSelect, with));
}

TEST("menu: the mouse moved a little as the rows move doesn't take the mark to what came under it")
{
	Model model;
	auto  world = Asked(model);
	const auto rows = model.Show(world).rows;
	const auto kick = static_cast<std::size_t>(std::ranges::find(rows, "kick", &MenuModel::Row::id) - rows.begin());
	model.Point(kick, world);
	CHECK(On(model, world) == "kick");
	world.duelAsks = 0;  // two rows become one: where Remove was is Ban now
	REQUIRE(model.Show(world).rows.at(kick).id == "ban");
	model.Point(kick, world);
	CHECK(On(model, world) == "kick");
	world.now += MenuModel::SETTLE;
	model.Point(kick, world);
	CHECK(On(model, world) == "ban");
}

TEST("menu: two changes within half a second, back to the row before, still don't take a click")
{
	Model model;
	auto  world = Asked(model);
	(void)model.Show(world);
	const std::size_t place = 3;  // No, then Remove, then No
	const auto        ms = [](int a_count) { return std::chrono::milliseconds{ a_count }; };
	world.now += ms(1000);
	(void)model.Show(world);
	world.duelAsks = 0;
	REQUIRE(model.Show(world).rows.at(place).id == "kick");
	world.now += ms(300);
	world.duelAsks = 2;
	REQUIRE(model.Show(world).rows.at(place).id == "duel:no");
	world.now += ms(300);
	CHECK(!model.Click(place, world));  // Remove was there 300 ms ago
	world.now += ms(200);
	CHECK(model.Click(place, world));
}

TEST("menu: on a long page a click is for the row drawn at that place on the screen, also after the wheel")
{
	Model model;
	World world;
	world.steam = true;
	world.now += std::chrono::hours{ 1 };
	for (std::uint64_t i = 1; i <= 20; ++i) {
		world.friends.push_back({ "Friend", i });
	}
	(void)Select(model, world, "friends");
	(void)model.Show(world);
	model.Scroll(6, world);
	(void)model.Show(world);
	auto scrolled = model;
	const auto join = scrolled.Click(1, world);  // the wheel is the player's own: no wait
	REQUIRE(join);
	CHECK(join->lobby == 8u);

	// The first friend goes, and with the mark in the middle of the screen every row there moves up a place.
	model.Point(5, world);
	world.friends.erase(world.friends.begin());
	auto notDrawn = model;
	CHECK(!notDrawn.Click(1, world));
	(void)model.Show(world);
	CHECK(!model.Click(1, world));
	// The wheel in between doesn't make it a row the player had seen there.
	model.Scroll(1, world);
	CHECK(!model.Click(1, world));
	world.now += MenuModel::SETTLE;
	CHECK(model.Click(1, world));
}

TEST("menu: the mark is moved only onto rows that are named for it, so never onto one nobody has thought about")
{
	CHECK(!Model::TakesMark("a row of a later version"));
	CHECK(!Model::TakesMark(""));
	CHECK(!Model::TakesMark("set:iMaxPlayers"));
	for (const auto* id : { "mute", "host", "together", "room", "begin", "bring", "set:sPassword", "again", "back", "friend:0", "member:0", "player:2", "request:1", "mods:2", "mod:0" }) {
		CHECK(Model::TakesMark(id));
		CHECK(!Model::Ends(id));
	}
}

TEST("menu: our own horse is called back only while a friend rides it")
{
	Model model;
	auto  world = Playing();
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" } };
	model.Open();
	CHECK(!RowOf(model.Show(world), "horse"));
	world.horseLent = true;
	const auto command = Select(model, world, "horse");
	CHECK((command && *command == Command{ .kind = Command::Kind::kHorseBack }));
}

TEST("menu: the way to where a quest took a friend, and home from there, is on the first page, in a session or alone")
{
	Model model;
	auto  world = Playing();
	world.now += std::chrono::hours{ 1 };
	model.Open();
	CHECK(!RowOf(model.Show(world), "cross"));
	world.crossing = { .leave = true, .place = "Japhet's Folly" };  // alone, no session at all
	REQUIRE(RowOf(model.Show(world), "cross"));
	CHECK(RowOf(model.Show(world), "cross")->label == "Leave Japhet's Folly");
	CHECK(RowOf(model.Show(world), "cross")->enabled);
	const Command cross{ .kind = Command::Kind::kCross };
	const auto    home = Select(model, world, "cross");
	CHECK((home && *home == cross));

	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 1, "Host" }, { 3, "Lydia" } };
	world.crossing = { .go = true, .place = "Japhet's Folly", .who = "Lydia" };
	model.Open();
	CHECK(RowOf(model.Show(world), "cross")->label == "Go to Japhet's Folly");
	(void)Select(model, world, "players");
	(void)Select(model, world, "player:3");
	CHECK(RowOf(model.Show(world), "cross"));  // beside "Go to Lydia", which can't reach them there
}

TEST("menu: the question whether to go after a friend begins on no, and a key pressed as it comes up does nothing")
{
	Model model;
	auto  world = Playing();
	world.now += std::chrono::hours{ 1 };
	world.role = Role::kFriend;
	world.welcomed = true;
	world.others = { { 3, "Lydia" } };
	world.crossing = { .go = true, .place = "Japhet's Folly", .who = "Lydia" };
	model.OpenCrossing();
	const auto view = model.Show(world);
	REQUIRE(view.rows.size() == 2);
	CHECK(view.rows[0].id == "cross");
	CHECK(view.rows[view.focus].id == "stay");
	CHECK(view.body.contains("Lydia"));
	CHECK(Model::Waits("cross"));
	const Command close{ .kind = Command::Kind::kClose };
	const auto    no = Select(model, world, "stay");
	CHECK((no && *no == close));

	world.crossing.landing = true;
	world.crossing.later = true;  // far behind the friend: said in the question, and asked all the same
	model.OpenCrossing();
	const auto later = model.Show(world);
	REQUIRE(later.rows.size() == 2);
	CHECK(later.rows[later.focus].id == "stay");
	CHECK(later.body != view.body);
	CHECK(later.body.contains("Lydia"));
	CHECK(later.rows[0].what != view.rows[0].what);  // no follower comes along
	world.crossing.book = true;
	CHECK(model.Show(world).rows[0].what != later.rows[0].what);

	world.crossing = { .leave = true, .place = "Japhet's Folly" };  // the way home, for who has no key for the menu
	model.OpenCrossing();
	const auto home = model.Show(world);
	REQUIRE(home.rows.size() == 2);
	CHECK(home.rows[0].label == "Leave Japhet's Folly");
	CHECK(home.rows[home.focus].id == "stay");
	CHECK(!home.body.empty());
}

TEST("menu: every row of every page is known to end something or not to")
{
	// The rows a double click may land on. One that ends something, or sends somebody away, goes in Model::Ends instead.
	const std::set<std::string> others{ "host", "together", "friends", "address", "room", "bring", "invite", "duelasked", "players", "requests", "chat", "mods",
		"settings", "about", "close", "rest", "rest_yes", "rest_too", "hours:", "back", "friend:", "again", "say", "report", "player:", "bans", "mute", "housefriend", "chest", "goto", "horse", "cross", "stay", "duel:yes",
		"duel:ask", "request:", "letin", "mods:", "mod:", "mod:more", "member:", "start", "ready", "begin", "option:", "type", "set:" };
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "MenuModel.h"));
	const auto from = code.find("std::vector<Row> Rows(const World& a_world) const");
	REQUIRE(from != std::string::npos);
	const auto rows = code.substr(from, code.find("\n\t\t}\n", from) - from);
	// However a row is made there: add(...), push_back({ ... }), or by name.
	const std::regex      made{ R"re((\badd\(|\bpush_back\(|\bemplace_back\()\s*(?:Row)?\s*(?:\{\s*(?:\.id\s*=\s*)?)?(?:std::string\{\s*)?(?:"([^"]*)")?)re" };
	std::set<std::string> ids;
	std::size_t           unnamed = 0;
	for (auto it = std::sregex_iterator(rows.begin(), rows.end(), made); it != std::sregex_iterator(); ++it) {
		if ((*it)[2].matched) {
			ids.insert((*it)[2].str());
		} else {
			++unnamed;
		}
	}
	CHECK(unnamed == 1u);  // add's own
	CHECK(ids.size() > 40u);
	for (const auto& id : ids) {
		if (Model::Ends(id) == others.contains(id)) {
			Test::Fail(__FILE__, __LINE__, std::format("the row '{}' is in {}: Model::Ends, or this test's list", id, Model::Ends(id) ? "both" : "neither"));
		}
	}
	for (const auto& id : others) {
		if (!ids.contains(id)) {
			Test::Fail(__FILE__, __LINE__, std::format("no page has the row '{}' any more", id));
		}
	}
}

TEST("menu: the second click of a double click removes, bans and ends nothing on the page that has just opened")
{
	World world = Playing();
	world.role = Role::kHost;
	world.welcomed = true;
	world.duels = true;
	world.now += std::chrono::hours{ 1 };
	for (std::uint32_t id = 2; id <= 6; ++id) {
		world.others.push_back({ .id = id, .name = std::format("Friend {}", id) });
	}
	const auto place = [&](Model& a_model, std::string_view a_id) {
		const auto rows = a_model.Show(world).rows;
		const auto it = std::ranges::find(rows, a_id, &MenuModel::Row::id);
		REQUIRE(it != rows.end());
		return static_cast<std::size_t>(it - rows.begin());
	};
	Model list;
	(void)Select(list, world, "players");
	const auto opened = world.now;
	for (const auto& [name, row] : { std::pair{ "player:5", "kick" }, std::pair{ "player:6", "ban" } }) {
		world.now = opened;
		auto       model = list;
		const auto at = place(model, name);
		REQUIRE(!model.Click(at, world));
		REQUIRE(model.At() == Page::kPlayer);
		REQUIRE(place(model, row) == at);
		CHECK(!model.Click(at, world));
		world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
		CHECK(!model.Click(at, world));
		CHECK(model.At() == Page::kPlayer);
		// Another row there answers at once ...
		auto       other = model;
		const auto mute = other.Click(place(other, "mute"), world);
		REQUIRE(mute);
		CHECK(mute->kind == Command::Kind::kMute);
		// ... and this one half a second after the page came.
		world.now += std::chrono::milliseconds{ 1 };
		CHECK(!model.Click(at, world));
		CHECK(model.At() == Page::kSure);
	}
	// A page left by a click is another page too: Back, and what is in its place on the one before.
	world.now = opened;
	Model back;
	(void)Select(back, world, "players");
	world.others.resize(1);
	world.duels = false;
	(void)back.Show(world);
	world.now += MenuModel::SETTLE;
	const auto at = place(back, "back");
	REQUIRE(!back.Click(at, world));
	REQUIRE(back.At() == Page::kMain);
	REQUIRE(place(back, "leave") == at);
	CHECK(!back.Click(at, world));
	CHECK(back.At() == Page::kMain);
	world.now += MenuModel::SETTLE;
	(void)back.Click(at, world);
	CHECK(back.At() == Page::kStop);
}

TEST("menu: a double click or an Enter pressed twice lets nobody in, lifts no ban and ends nothing")
{
	World world = Playing();
	world.role = Role::kHost;
	world.welcomed = true;
	world.now += std::chrono::hours{ 1 };
	world.requests = { { .number = 5, .name = "Aela" } };
	world.bans = { { 11, "Aela", "" }, { 12, "Farkas", "" } };
	world.duels = true;
	world.others = { { 2, "Lydia" } };
	const auto place = [&](Model& a_model, std::string_view a_id) {
		const auto rows = a_model.Show(world).rows;
		const auto it = std::ranges::find(rows, a_id, &MenuModel::Row::id);
		REQUIRE(it != rows.end());
		return static_cast<std::size_t>(it - rows.begin());
	};
	struct Case
	{
		std::vector<std::string> way;   // to the page before
		std::string              open;  // the row that brings the page
		std::string              row;   // the one the second press is on
		Command::Kind            kind;
	};
	const auto start = world.now;
	for (const auto& at : { Case{ { "requests" }, "request:5", "letin", Command::Kind::kLetIn }, Case{ { "requests" }, "request:5", "turnaway", Command::Kind::kTurnAway },
			 Case{ { "requests" }, "request:5", "banasker", Command::Kind::kBanAsker }, Case{ { "players" }, "bans", "unban:0", Command::Kind::kUnban },
			 Case{ { "players" }, "bans", "unban:1", Command::Kind::kUnban }, Case{ {}, "leave", "yes", Command::Kind::kLeave } }) {
		for (const bool openedByClick : { false, true }) {
			for (const bool click : { false, true }) {
				world.now = start;
				Model model;
				for (const auto& row : at.way) {
					(void)Select(model, world, row);
				}
				REQUIRE(GoTo(model, world, at.open));
				world.now += MenuModel::SETTLE;
				const auto before = model.At();
				CHECK(!(openedByClick ? model.Click(place(model, at.open), world) : model.Press(Key::kSelect, world)));
				REQUIRE(model.At() != before);
				const auto page = model.At();
				if (!click) {
					REQUIRE(GoTo(model, world, at.row));
				}
				const auto press = [&] { return click ? model.Click(place(model, at.row), world) : model.Press(Key::kSelect, world); };
				CHECK(!press());
				world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
				CHECK(!press());
				CHECK(model.At() == page);
				world.now += std::chrono::milliseconds{ 1 };
				const auto done = press();
				REQUIRE(done);
				CHECK(done->kind == at.kind);
			}
		}
	}
}

TEST("menu: after a friend was picked to join, nothing on the first page answers for half a second")
{
	for (const bool inWorld : { false, true }) {
		for (const bool click : { false, true }) {
			World world = Playing();
			world.inWorld = inWorld;
			world.now += std::chrono::hours{ 1 };
			world.friends = { { "Aela", 21 }, { "Farkas", 22 } };
			Model list;
			(void)Select(list, world, "friends");
			(void)list.Show(world);
			world.now += MenuModel::SETTLE;
			const auto join = click ? list.Click(0, world) : list.Press(Key::kSelect, world);
			REQUIRE(join);
			CHECK((join->kind == Command::Kind::kJoinFriend && join->lobby == 21u));
			REQUIRE(list.At() == Page::kMain);
			world.asking = true;
			const auto joined = world.now;
			for (std::size_t row = 0; row < list.Show(world).rows.size(); ++row) {
				world.now = joined;
				auto       model = list;
				const auto id = model.Show(world).rows[row].id;
				if (!click) {
					REQUIRE(GoTo(model, world, id));
				}
				const auto press = [&] { return click ? model.Click(row, world) : model.Press(Key::kSelect, world); };
				CHECK(!press());
				world.now += MenuModel::SETTLE - std::chrono::milliseconds{ 1 };
				CHECK(!press());
				CHECK(model.At() == Page::kMain);
				CHECK(!model.Typing());
				world.now += std::chrono::milliseconds{ 1 };
				const bool enabled = model.Show(world).rows[row].enabled;
				CHECK((press() || model.At() != Page::kMain || model.Typing()) == enabled);
			}
		}
	}
}

TEST("menu: the first page says in a session what the ping key does, by its name, and not when there is no key or no one shares the world")
{
	Model model{ [](std::uint32_t a_code) { return a_code == 47 ? std::string{ "V" } : std::string{}; } };
	auto world = Playing();
	world.settings.pingKey = 47;
	const auto line = Text::Format("menu.pings", { { "key", "V" } });
	CHECK(line.find("V") != std::string::npos);
	const auto says = [&] { return model.Show(world).body.find(line) != std::string::npos; };
	CHECK(!says());  // in no session
	world.role = Role::kFriend;
	world.welcomed = true;
	CHECK(says());
	world.role = Role::kHost;
	CHECK(says());
	world.apart = true;
	CHECK(!says());
	world.apart = false;
	world.settings.pingKey = 0;
	CHECK(model.Show(world).body.find(Text::Format("menu.pings", { { "key", Text::Get("value.none") } })) == std::string::npos);
}

TEST("menu: when its movie does not load, the line on the screen and the log name the cause: no file, or the game's setting")
{
	using MenuMovie::LogOf;
	using MenuMovie::NoticeOf;
	using MenuMovie::Why;
	using MenuMovie::WhyNot;
	CHECK(WhyNot(false, true) == Why::kMissing);
	CHECK(WhyNot(false, false) == Why::kMissing);  // the setting alone would not bring it back
	CHECK(WhyNot(false, std::nullopt) == Why::kMissing);
	CHECK(WhyNot(true, false) == Why::kKeptOut);
	CHECK(WhyNot(true, true) == Why::kUnknown);
	CHECK(WhyNot(true, std::nullopt) == Why::kUnknown);
	CHECK(NoticeOf(Why::kMissing) == "notice.no_menu");
	CHECK(NoticeOf(Why::kKeptOut) == "notice.menu_kept_out");
	CHECK(NoticeOf(Why::kUnknown) == "notice.no_menu");
	CHECK(LogOf("M.swf", true, false) == "M.swf could not be loaded: the file is there, bInvalidateOlderFiles is 0: set it to 1 in Skyrim.ini, under [Archive]");
	CHECK(LogOf("M.swf", false, true) == "M.swf could not be loaded: the file is not there, bInvalidateOlderFiles is 1: install the mod again");
	CHECK(LogOf("M.swf", false, false) == "M.swf could not be loaded: the file is not there, bInvalidateOlderFiles is 0: install the mod again");
	CHECK(LogOf("M.swf", true, std::nullopt).find("bInvalidateOlderFiles is not known") != std::string::npos);

	// The player is told the setting as they have to write it, in every language.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t languages = 0;
	for (const auto& file : std::filesystem::directory_iterator{ *root / "dist" / "lang" }) {
		const auto text = SourceTree::Read(file.path());
		const auto at = text.find("notice.menu_kept_out = ");
		REQUIRE(at != std::string::npos);
		const auto line = text.substr(at, text.find('\n', at) - at);
		for (const auto word : { "SkyrimCoop", "Skyrim.ini", "[Archive]", "bInvalidateOlderFiles=1" }) {
			if (line.find(word) == std::string::npos) {
				Test::Fail(__FILE__, __LINE__, std::format("{}: notice.menu_kept_out lacks {}", file.path().filename().string(), word));
			}
		}
		++languages;
	}
	CHECK(languages == 14);

	// and the menu asks for both facts and says what they mean
	const auto code = SourceTree::Read(*root / "src" / "game" / "Menu.cpp");
	CHECK(code.find("GetSetting(\"bInvalidateOlderFiles:Archive\")") != std::string::npos);
	CHECK(code.find("MenuMovie::NoticeOf(MenuMovie::WhyNot(there, letIn))") != std::string::npos);
	CHECK(code.find("MenuMovie::LogOf(file, there, letIn)") != std::string::npos);
}
