#include "Test.h"

#include "IniFile.h"
#include "SourceTree.h"
#include "Text.h"
#include "game/MenuModel.h"
#include "game/MenuMovie.h"

#include <format>
#include <regex>
#include <set>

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

	std::optional<Command> Select(Model& a_model, const World& a_world, std::string_view a_id)
	{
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
	const std::regex quoted{ R"re("((?:menu|value|set|notice)\.[a-z0-9_.]+)")re" };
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
	world.role = Role::kFriend;
	model.SessionChanged();
	CHECK(model.At() == Page::kMain);
	CHECK(model.Show(world).body == Text::Get("menu.joining"));
	world.welcomed = true;
	world.others = { "Serana", "Lydia" };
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

	world.others = { "Lydia" };
	CHECK(!Select(model, world, "leave"));
	CHECK(model.At() == Page::kStop);
	CHECK(!model.Press(Key::kSelect, world));  // "back" is where it starts
	CHECK(model.At() == Page::kMain);
	(void)Select(model, world, "leave");
	const auto stop = Select(model, world, "yes");
	REQUIRE(stop);
	CHECK(stop->kind == Command::Kind::kLeave);
	world.role = Role::kNone;
	model.SessionChanged();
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
	(void)Select(model, world, "set:sPassword");
	REQUIRE(model.Typing());
	model.Type("sweetroll");
	CHECK(*model.Press(Key::kSelect, world) == Asks(Command::Kind::kWrite, "sPassword", "sweetroll"));
	CHECK(has("friends") && has("address"));  // to join again
	world.role = MenuModel::Role::kFriend;    // joining: not there
	CHECK(!has("set:sPassword"));
}
