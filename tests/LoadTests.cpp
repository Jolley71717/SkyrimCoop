#include "Test.h"

#include "SourceTree.h"
#include "game/LoadRules.h"

#include <algorithm>
#include <format>
#include <regex>
#include <set>
#include <span>

// A load can be refused with our player still in their world: the save needs a mod this game lacks, and they answer No.
// SKSE says "about to load" before the game has decided. What a load undoes must wait until the game takes the world.

namespace
{
	// Where a module may be told that the world goes or that another is here. Nowhere else: SKSE's messages come for a refused load too.
	constexpr std::string_view TOLD_IN[]{ "void LeaveWorld()", "void NewWorld(", "void LoadedWorld(", "void OnRevert(" };

	// A function's body in main.cpp: up to the closing brace at its own depth (one tab).
	std::string Body(const std::string& a_code, std::string_view a_head)
	{
		const auto from = a_code.find(a_head);
		if (from == std::string::npos) {
			return {};
		}
		return a_code.substr(from, a_code.find("\n\t}\n", from) - from);
	}

	std::vector<std::string> Told(const std::string& a_code)
	{
		static const std::regex  call{ R"((\w+)::(AfterLoad|BeforeLoad|NewGame|ForgetWorld|ForgetStandIns|WorldGone)\()" };
		std::vector<std::string> found;
		for (auto it = std::sregex_iterator(a_code.begin(), a_code.end(), call); it != std::sregex_iterator(); ++it) {
			found.push_back((*it)[1].str() + "::" + (*it)[2].str());
		}
		return found;
	}
}

TEST("load: no module is told that the world goes, or that another is here, straight from SKSE's messages")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	auto       messages = Told(Body(main, "void OnSKSEMessage("));
	for (const auto& name : messages) {
		Test::Fail(__FILE__, __LINE__, name + " is called in OnSKSEMessage, which hears of a refused load too: call it in LeaveWorld or LoadedWorld");
	}
	// Under the two messages of a load, only these are called at all, whatever a module's function is named.
	const auto body = Body(main, "void OnSKSEMessage(");
	for (const std::string_view message : { "kPreLoadGame:", "kPostLoadGame:" }) {
		const auto from = body.find(message);
		REQUIRE(from != std::string::npos);
		const auto part = body.substr(from, body.find("\n\t\t\tbreak;", from) - from);
		static const std::regex  module{ R"((\w+)::\w+\()" };
		std::size_t              calls = 0;
		for (auto it = std::sregex_iterator(part.begin(), part.end(), module); it != std::sregex_iterator(); ++it) {
			++calls;
			const auto name = (*it)[1].str();
			if (name != "logs" && name != "PlayerCharacter" && name != "LoadCall" && name != "HangWatch") {  // the hang watch times the load, a refused one too
				Test::Fail(__FILE__, __LINE__, it->str() + "...) is called under " + std::string{ message } + ", for a refused load too");
			}
		}
		CHECK(calls > 0);
	}
	// Every other place is one of those above, or the main menu's own (WatchNewWorld).
	std::size_t known = messages.size() + Told(Body(main, "void WatchNewWorld()")).size();
	for (const auto head : TOLD_IN) {
		const auto told = Told(Body(main, head));
		CHECK(told.size() > 3);  // found, and what it was
		known += told.size();
	}
	CHECK(known == Told(main).size());
}

namespace
{
	// The lists kept by hand of what each module does when, and the names a module gives a function that belongs on one. So a
	// module with such a function that its list does not call fails here.
	struct List
	{
		std::string_view what;
		std::string_view file;
		std::string_view head;   // where the list is; none: anywhere in that file
		std::string_view tail;   // how it ends: the closing brace at its depth
		std::string_view names;  // of the functions, as a regular expression; "A|B": either will do for one module
	};
	constexpr List LISTS[]{
		{ "the world is left for a load", "src/main.cpp", "void LeaveWorld()", "\n\t}\n", "BeforeLoad" },
		{ "the world is left for a load", "src/main.cpp", "void LeaveWorld()", "\n\t}\n", "ForgetWorld|ForgetStandIns" },
		{ "a load is over", "src/main.cpp", "void LoadedWorld(", "\n\t}\n", "AfterLoad" },
		{ "a load is over", "src/main.cpp", "void LoadedWorld(", "\n\t}\n", "Loaded" },
		{ "a new game begins", "src/main.cpp", "void NewWorld(", "\n\t}\n", "ForgetWorld|ForgetStandIns" },
		{ "a new game begins", "src/main.cpp", "void NewWorld(", "\n\t}\n", "AfterLoad|NewGame" },
		{ "the game is reset", "src/main.cpp", "void OnRevert(", "\n\t}\n", "ForgetWorld|ForgetStandIns" },
		{ "the game is reset", "src/main.cpp", "void OnRevert(", "\n\t}\n", "RevertCoSave" },
		{ "a save is made", "src/main.cpp", "void OnSKSEMessage(", "\n\t}\n", "BeforeSave" },
		{ "a session's world is entered", "src/net/Session.cpp", "void EnterWorld(", "\n\t\t}\n", "Started|Welcomed" },
		{ "a session's world is entered", "src/net/Session.cpp", "void EnterWorld(", "\n\t\t}\n", "Joined|PlayerJoined" },
		{ "a session's world is left", "src/net/Session.cpp", "void LeaveWorld(", "\n\t\t}\n", "Clear" },
		{ "another player is gone", "src/net/Session.cpp", "void OtherGone(", "\n\t\t}\n", "Left|PlayerLeft" },
		{ "a frame", "src/main.cpp", "void OnFrame()", "\n\t}\n", "Frame|Tick|Tend" },  // with the session's: FRAME
	};

	// The functions that make a frame of a session or without one, besides main's: what each calls is looked for in their bodies alone.
	constexpr std::pair<std::string_view, std::string_view> FRAME[]{
		{ "\tvoid Frame()\n", "\n\t}\n" },
		{ "\t\tvoid AloneInOurWorld()\n", "\n\t\t}\n" },
	};

	// Not on its list on purpose: who calls it instead, or nobody and why.
	struct Apart
	{
		std::string_view what;
		std::string_view function;
		std::string_view caller;  // the file that does; none: nobody
	};
	constexpr Apart APART[]{
		{ "a new game begins", "RemotePlayers::AfterLoad", "" },  // looks for stand-ins a save brought back
		{ "a new game begins", "Crossings::AfterLoad", "" },      // waits for what a save of an older version says
		{ "a session's world is entered", "Chat::Welcomed", "src/net/Session.cpp" },     // the session's, not its world's: also from one's own opening
		{ "a session's world is entered", "NewGame::Welcomed", "src/net/Session.cpp" },  // so too
		{ "a session's world is left", "Chat::Clear", "src/net/Session.cpp" },           // with the session (EndNow)
		{ "a session's world is left", "NewGame::Clear", "src/net/Session.cpp" },
		{ "a session's world is left", "Houses::Clear", "src/net/Session.cpp" },
		{ "a session's world is left", "OpeningGhosts::Clear", "src/net/Session.cpp" },
		{ "a session's world is left", "ActorEngine::Clear", "src/game/RemotePlayers.cpp" },  // a module's own part
		{ "a session's world is left", "PuzzleStates::Clear", "src/game/WorldObjects.cpp" },
		{ "a session's world is left", "SafeSpots::Clear", "src/game/Downed.cpp" },
		{ "a session's world is left", "BeastBlood::Clear", "src/game/Keeps.cpp" },
		{ "another player is gone", "OpeningGhosts::Left", "src/net/Session.cpp" },  // out of their opening, or out of the session
		{ "another player is gone", "BeastBlood::Left", "src/game/Keeps.cpp" },      // a quest left out, no player
		{ "a save is made", "RaceMenu::BeforeSave", "src/game/RemotePlayersLeaving.cpp" },
		{ "a frame", "BeastBlood::Tick", "src/game/QuestSync.cpp" },
		{ "a frame", "CellLists::Tick", "src/game/RemotePlayersLeaving.cpp" },
		{ "a frame", "EngineDelete::Tick", "src/game/RemotePlayersLeaving.cpp" },
		{ "a frame", "RaceMenu::Tend", "src/game/RemotePlayersLeaving.cpp" },
		{ "a frame", "FaceHook::Frame", "src/game/RemotePlayers.cpp" },
	};

	std::string Source(const std::filesystem::path& a_root, std::string_view a_file)
	{
		return SourceTree::WithoutComments(SourceTree::Read(a_root / a_file));
	}

	bool Calls(const std::string& a_code, const std::string& a_function)
	{
		for (auto at = a_code.find(a_function + "("); at != std::string::npos; at = a_code.find(a_function + "(", at + 1)) {
			if (at != 0 && !std::isalnum(static_cast<unsigned char>(a_code[at - 1])) && a_code[at - 1] != ':' && a_code[at - 1] != '"') {
				return true;
			}
		}
		return false;
	}

	// Each module's header: its name and its code. A module's rules (DuelRules, RollRules) are told by their module.
	template <class Look>
	void EachModule(const std::filesystem::path& a_root, Look a_look)
	{
		for (const auto& entry : std::filesystem::directory_iterator(a_root / "src/game")) {
			const auto module = entry.path().stem().string();
			if (entry.path().extension() == ".h" && !module.ends_with("Rules") && !module.ends_with("Rule")) {
				a_look(module, SourceTree::WithoutComments(SourceTree::Read(entry.path())));
			}
		}
	}

	std::vector<std::string> Declared(const std::string& a_header, const std::string& a_line)
	{
		const std::regex         line{ "(?:^|\n)\t" + a_line };  // one tab: the module's own, no class's
		std::vector<std::string> out;
		for (auto it = std::sregex_iterator(a_header.begin(), a_header.end(), line); it != std::sregex_iterator(); ++it) {
			out.push_back((*it)[1].str());
		}
		return out;
	}
}

TEST("lists: every module with something to do at a load, a new game, a save, a session's ends or a frame is on that list")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::set<std::string> apart;
	for (const auto& list : LISTS) {
		auto code = Source(*root, list.file);
		const auto from = code.find(list.head);
		REQUIRE(from != std::string::npos);
		auto body = code.substr(from, code.find(list.tail, from) - from);
		if (list.what == "a frame") {
			const auto session = Source(*root, "src/net/Session.cpp");
			for (const auto& [head, tail] : FRAME) {
				const auto at = session.find(head);
				REQUIRE(at != std::string::npos);
				body += session.substr(at, session.find(tail, at) - at);
			}
		}
		std::size_t seen = 0;
		EachModule(*root, [&](const std::string& a_module, const std::string& a_header) {
			const auto names = Declared(a_header, "(?:\\[\\[nodiscard\\]\\] )?[\\w:<>]+ (" + std::string{ list.names } + ")\\(");
			if (names.empty()) {
				return;
			}
			++seen;
			const bool called = std::ranges::any_of(names, [&](const std::string& a_name) { return Calls(body, a_module + "::" + a_name); });
			const auto one = std::ranges::find_if(APART, [&](const Apart& a_one) {
				return a_one.what == list.what && std::ranges::any_of(names, [&](const std::string& a_name) { return a_one.function == a_module + "::" + a_name; });
			});
			if (one != std::end(APART)) {
				apart.insert(std::string{ one->what } + one->function.data());
				if (called) {
					Test::Fail(__FILE__, __LINE__, std::format("{} is on the list for when {}: no longer apart from it", one->function, list.what));
				} else if (!one->caller.empty() && !Calls(Source(*root, one->caller), std::string{ one->function })) {
					Test::Fail(__FILE__, __LINE__, std::format("{} is not called in {}, which was to do it when {}", one->function, one->caller, list.what));
				}
			} else if (!called) {
				Test::Fail(__FILE__, __LINE__, std::format("{}::{} is not called when {} ({}, {})", a_module, names.front(), list.what, list.file, list.head));
			}
		});
		CHECK(seen != 0);
	}
	CHECK(apart.size() == std::size(APART));
}

namespace
{
	// A module that runs each frame may hold something of the session or of the world. The test above sees one whose header has a clean-up
	// that is not called; this one sees one that has none: it says here why it needs none. Not asked for a save: there nearly every
	// module would only say that it writes nothing into the world.
	constexpr unsigned LEFT = 1;  // the session left: Session.cpp, LeaveWorld and EndNow
	constexpr unsigned LOAD = 2;  // a load: main.cpp, LeaveWorld, LoadedWorld and OnRevert
	struct OffList
	{
		std::string_view module;
		unsigned         lists;  // the ones it is not on
		std::string_view why;
	};
	constexpr std::string_view OWN_WORLD = "of our own world, in a session or not: a load and the reset clear it";
	constexpr std::string_view DEVELOPER = "the developer channel's or the log's: nothing of the session or the world";
	constexpr OffList          OFF_LISTS[]{
		{ "Allies", LOAD, "who follows whom is looked up afresh twice a second; which are the friends' is their games' word, and stays" },
		{ "Bring", LOAD, "a friend's ask is answered in the next frame, by where our player is then" },
		{ "BugReport", LEFT | LOAD, DEVELOPER },
		{ "Chat", LOAD, "the session's lines, whatever the world" },
		{ "ControlsBack", LEFT, OWN_WORLD },
		{ "Crossings", LEFT, OWN_WORLD },
		{ "DevCommands", LEFT | LOAD, DEVELOPER },
		{ "FriendMarkers", LOAD, "drawn afresh each frame from the friends there are" },
		{ "GoTo", LOAD, "whom to go to is asked in our menu and done in the first frame after it; the doors it knows are the load order's" },
		{ "GuildEnd", LEFT, OWN_WORLD },
		{ "HelpBoxes", LEFT | LOAD, DEVELOPER },
		{ "HostRules", LOAD, "the session's rules; the difficulty is written by the engine from our player's setting at each load, and by us after it" },
		{ "HouseChests", LEFT, "what our player has in others' houses is our own world's record: it goes on without the session" },
		{ "Keeps", LEFT, "what each quest gave our player is our own world's record; whose a stage is, is forgotten after 30 s" },
		{ "MainThread", LEFT | LOAD, "what other threads hand over is done in the next frame" },
		{ "Menu", LEFT | LOAD, "our menu's page, made from what is true at the moment" },
		{ "OutOfSight", LEFT | LOAD, "Followers, Horses and NpcSync say whom it hides, and take them off it on both lists; OpeningGhosts its figures" },
		{ "PathTo", LEFT, DEVELOPER },
		{ "PlayerActions", LOAD, "what our player did since the last frame: sent in each, and what it looks at is forgotten while they are not drawn" },
		{ "PutBy", LEFT, OWN_WORLD },
		{ "PuzzleStates", LEFT | LOAD, "WorldObjects clears it, and is on both" },
		{ "QuestMends", LEFT, OWN_WORLD },
		{ "Reactions", LOAD, "an NPC's stagger or flinch, sent in the next frame; the times it keeps are under a second" },
		{ "ShutIn", LEFT, OWN_WORLD },
		{ "Sneaking", LOAD, "nothing it writes stays: a runner's word holds 5 s, and only of an NPC that runs there still" },
		{ "StandInPeace", LOAD, "no turn of the old world steers one of the new (the engine takes its controller off it), and it is let go of at the next look with a friend here; a blow counts 10 s" },
		{ "Steam", LEFT | LOAD, "lobbies and invites, which outlive a session; EndNow leaves the lobby" },
		{ "SteamProbe", LEFT | LOAD, DEVELOPER },
		{ "TextShow", LEFT | LOAD, DEVELOPER },
		{ "Trade", LEFT, "its frame goes on without a session: what is in its window is our player's again as it shuts" },
		{ "TravelTogether", LOAD, "a friend's trip, for as long as it is offered: our player follows it by a key, from where they are then" },
		{ "VirtualPad", LEFT | LOAD, DEVELOPER },
		{ "Water", LEFT | LOAD, "for the rig: our player in the water, forgotten while they are not drawn" },
		{ "WayBack", LEFT, OWN_WORLD },
	};

	std::set<std::string> PartsIn(const std::string& a_code)
	{
		static const std::regex part{ R"re(GameThread::(?:Session)?Part\("(\w+)::)re" };
		std::set<std::string>   out;
		for (auto it = std::sregex_iterator(a_code.begin(), a_code.end(), part); it != std::sregex_iterator(); ++it) {
			out.insert((*it)[1].str());
		}
		return out;
	}

	// What is wrong: a module on neither its list nor in a_off, and what a_off says that is so no more.
	std::string OffTheLists(const std::set<std::string>& a_frame, const std::set<std::string>& a_left, const std::set<std::string>& a_load, std::span<const OffList> a_off)
	{
		std::string wrong;
		for (const auto& module : a_frame) {
			const auto     entry = std::ranges::find(a_off, module, &OffList::module);
			const unsigned excused = entry == a_off.end() ? 0u : entry->lists;
			const auto     look = [&](unsigned a_list, bool a_on, std::string_view a_when) {
				if (!a_on && (excused & a_list) == 0) {
					wrong += module + " runs each frame and lets go of nothing " + std::string{ a_when } + ": say why in OFF_LISTS; ";
				} else if (a_on && (excused & a_list) != 0) {
					wrong += module + " has its turn " + std::string{ a_when } + " now: take that out of OFF_LISTS; ";
				}
			};
			look(LEFT, a_left.contains(module), "as the session is left");
			look(LOAD, a_load.contains(module), "at a load");
		}
		for (const auto& entry : a_off) {
			if (!a_frame.contains(std::string{ entry.module })) {
				wrong += std::string{ entry.module } + " runs in no frame any more: take it out of OFF_LISTS; ";
			}
		}
		return wrong;
	}
}

TEST("lists: a module that runs each frame has its turn when the session is left and at a load, or says here why not")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = Source(*root, "src/main.cpp");
	const auto session = Source(*root, "src/net/Session.cpp");
	const auto between = [&](const std::string& a_code, std::string_view a_head, std::string_view a_tail) {
		const auto from = a_code.find(a_head);
		REQUIRE(from != std::string::npos);
		return a_code.substr(from, a_code.find(a_tail, from) - from);
	};
	auto frame = Body(main, "void OnFrame()");
	for (const auto& [head, tail] : FRAME) {
		frame += between(session, head, tail);
	}
	auto parts = PartsIn(frame);
	parts.erase("Session");  // whose lists these are
	CHECK(parts.size() > 70);
	const auto left = PartsIn(between(session, "void LeaveWorld(bool", "\n\t\t}\n") + between(session, "void EndNow(std::string_view a_why, bool a_intoLobby)\n", "\n\t\t}\n"));
	const auto load = PartsIn(Body(main, "void LeaveWorld()") + Body(main, "void LoadedWorld(") + Body(main, "void OnRevert("));
	if (const auto wrong = OffTheLists(parts, left, load, OFF_LISTS); !wrong.empty()) {
		Test::Fail(__FILE__, __LINE__, wrong);
	}

	// Each of the four is seen: on no list, on one, on one after all, and gone.
	constexpr OffList off[]{ { "B", LEFT, "" }, { "C", LOAD, "" }, { "D", LEFT, "" } };
	const auto        wrong = OffTheLists({ "A", "B", "C" }, { "C" }, { "C" }, off);
	CHECK(wrong.contains("A runs each frame and lets go of nothing as the session is left"));
	CHECK(wrong.contains("A runs each frame and lets go of nothing at a load"));
	CHECK((wrong.contains("B runs each frame and lets go of nothing at a load") && !wrong.contains("B runs each frame and lets go of nothing as the")));
	CHECK(wrong.contains("C has its turn at a load now"));
	CHECK(wrong.contains("D runs in no frame any more"));
}

TEST("lists: every record of the co-save is written, read by its tag and forgotten")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto  main = Source(*root, "src/main.cpp");
	const auto  save = Body(main, "void OnSave(");
	const auto  load = Body(main, "void OnLoad(");
	std::size_t tags = 0;
	std::size_t reads = 0;
	EachModule(*root, [&](const std::string& a_module, const std::string& a_header) {
		for (const auto& name : Declared(a_header, "(?:bool|void) (\\w+)\\(SKSE::SerializationInterface\\*")) {
			const bool writes = name.starts_with("Write");
			reads += writes ? 0 : 1;
			if (!Calls(writes ? save : load, a_module + "::" + name)) {
				Test::Fail(__FILE__, __LINE__, std::format("{}::{} is not called as a save is {}", a_module, name, writes ? "written" : "read"));
			}
		}
		for (const auto& tag : Declared(a_header, "inline constexpr std::uint32_t (COSAVE_\\w+) =")) {
			if (tag.ends_with("_VERSION")) {
				continue;
			}
			++tags;
			if (!load.contains("type == " + a_module + "::" + tag + ")")) {
				Test::Fail(__FILE__, __LINE__, std::format("{}::{} is written and never read", a_module, tag));
			}
		}
	});
	CHECK(tags > 20);
	CHECK(reads == tags);
	// Each is read under a guard of its own, so one that fails costs the ones after it nothing.
	const auto each = load.find("while (a_intf->GetNextRecordInfo(type, version, length)) {\n\t\t\tReadRecord(type, [&] {\n");
	REQUIRE(each != std::string::npos);
	const auto end = load.find("\n\t\t\t});\n", each);
	CHECK(load.substr(0, each).find("ReadCoSave") == std::string::npos);
	CHECK(load.substr((std::min)(end, load.size())).find("::") == std::string::npos);
	const auto one = Body(main, "void ReadRecord(");
	CHECK(one.contains("} catch (const std::exception& e) {"));
	CHECK(one.contains("} catch (...) {"));
}

// A reader that fails on its way, or whose record is short, leaves what costs nobody a thing: that is taken first.
TEST("lists: what a reader of the co-save takes for true before it has read to the end")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto first = [&](const char* a_file, const char* a_head, std::string_view a_safe) {
		const auto body = Body(Source(*root, a_file), a_head);
		const auto safe = body.find(a_safe);
		const auto read = body.find("ReadRecordData(");
		if (safe == std::string::npos || read == std::string::npos || safe > read) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: {} is not said before anything is read", a_file, a_safe));
		}
	};
	first("src/game/LootSync.cpp", "void ReadCoSave(", "loadedUnread = true;");
	first("src/game/LootSync.cpp", "void ReadCoSaveOut(", "loadedOutThere = true;");
	first("src/game/DropSync.cpp", "void ReadNames(", "loadedNamesShort = true;");
	first("src/game/SharedRolls.cpp", "void ReadGiftsCoSave(", "book.TouchedAre({}, true);");
	first("src/game/QuestGifts.cpp", "void ReadCoSave(", "recordLost = true;");
	first("src/game/HouseChests.cpp", "void ReadOwed(", "toPlayer.clear();");
	// ... and what is written is made whole before its record is opened.
	const auto drops = Source(*root, "src/game/DropSync.cpp");
	const auto owed = Body(drops, "void WriteOwed(");
	const auto opened = owed.find("Write(a_intf, COSAVE_OWED");
	REQUIRE(opened != std::string::npos);
	for (const std::string_view made : { "Protocol::DropToSave(", "DropRules::NamesToBytes(", "DropRules::MadeToBytes(" }) {
		CHECK(owed.find(made) < opened);
		CHECK(owed.find(made, opened) == std::string::npos);
	}
	const auto record = Body(drops, "void WriteCoSave(");
	CHECK(record.find("record.Save()") < record.find("Write(a_intf, COSAVE_DROPS"));
	const auto whole = record.find("if (whole) {");
	REQUIRE(whole != std::string::npos);
	CHECK(record.find("saves.Written(") > whole);  // friends let go of nothing this save may lack
}

TEST("load: one the game refuses leaves the world, and nothing is done after it")
{
	LoadRules::Watch load;
	CHECK(!load.Asked("Save1", false, true));  // about to load: the game may refuse yet
	CHECK(load.Loading());
	CHECK(load.End(false) == LoadRules::Ended::kKept);
	CHECK(!load.Loading());
}

TEST("load: one that works leaves the world once, as the game empties it, and the refused one before it changes nothing of that")
{
	LoadRules::Watch load;
	(void)load.Asked("Refused", true, true);
	(void)load.End(false);
	CHECK(!load.Asked("Save2", false, true));
	CHECK(!load.Left());
	CHECK(load.Leaves());
	CHECK(load.Left());
	CHECK(!load.Leaves());
	CHECK(load.Name() == "Save2");
	CHECK(!load.Died());
	CHECK(load.End(true) == LoadRules::Ended::kLoaded);
	(void)load.Asked("Save3", false, true);
	CHECK(load.End(false) == LoadRules::Ended::kKept);  // the world left for Save2 is not Save3's doing
}

TEST("load: with the game's own word of it not heard, the world is left at SKSE's, and a failed load says so")
{
	LoadRules::Watch load;
	CHECK(load.Asked("Save1", true, false));
	CHECK(load.Died());
	CHECK(!load.Leaves());
	CHECK(load.End(false) == LoadRules::Ended::kBroken);
	CHECK(load.Asked("Save2", false, false));
	CHECK(load.End(true) == LoadRules::Ended::kLoaded);
}

TEST("load: main leaves the world as the game empties it, and tells nobody of a load that was refused")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("LoadCall::Install([] {\n\t\t\tif (load.Leaves()) {\n\t\t\t\tLeaveWorld();\n\t\t\t}\n\t\t});"));
	const auto messages = Body(main, "void OnSKSEMessage(");
	CHECK(messages.contains("if (load.Asked(MessageText(a_msg), died, LoadCall::Installed())) {\n\t\t\t\t\tLeaveWorld();\n\t\t\t\t}"));
	CHECK(messages.contains("switch (load.End(a_msg->data != nullptr)) {"));
	CHECK(messages.contains("\t\t\t\tLoadedWorld(true);\n\t\t\t\tbreak;"));
	CHECK(messages.contains("case LoadRules::Ended::kBroken:\n\t\t\t\tLoadedWorld(false);\n\t\t\t\tbreak;"));
	const auto count = [&](std::string_view a_call) {
		std::size_t found = 0;
		for (auto at = main.find(a_call); at != std::string::npos; at = main.find(a_call, at + 1)) {
			++found;
		}
		return found;
	};
	CHECK(count("LeaveWorld()") == 3);   // itself and the two above
	CHECK(count("LoadedWorld(") == 3);
}
