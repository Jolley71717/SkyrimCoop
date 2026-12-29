#include "Test.h"

#include "AltarBook.h"
#include "Protocol.h"
#include "SourceTree.h"
#include "game/HeldRules.h"
#include "game/HeldScripts.h"
#include "game/PexRead.h"
#include "game/UseRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <variant>
#include <vector>

// Things that hold an item (docs/DESIGN.md, "Things that hold an item"): which they are, by their compiled scripts
// (src/game/HeldScripts.h), and those every world has its own item for (src/game/HeldRules.h, common/AltarBook.h). The scripts
// here are made up, in the shapes the game's own have.

using namespace std::chrono_literals;
using PexRead::Function;
using PexRead::Instruction;
using PexRead::Script;

namespace
{
	using Paths = std::set<HeldScripts::Path>;

	Instruction Method(std::string a_name, std::string a_on, std::string a_result = "::NoneVar", std::vector<std::string> a_args = {})
	{
		Instruction i{ .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		return i;
	}
	Instruction Player(std::string a_result) { return { .op = PexRead::kCallStatic, .args = { "Game", "GetPlayer", std::move(a_result) } }; }
	Instruction Set(std::string a_to, std::string a_from) { return { .op = PexRead::kAssign, .args = { std::move(a_to), std::move(a_from) } }; }
	Instruction Cast(std::string a_to, std::string a_from) { return { .op = PexRead::kCast, .args = { std::move(a_to), std::move(a_from) } }; }
	Instruction At(std::string a_to, std::string a_array) { return { .op = PexRead::kArrayGet, .args = { std::move(a_to), std::move(a_array), "i" } }; }
	Instruction Get(std::string a_name, std::string a_on, std::string a_result) { return { .op = PexRead::kPropGet, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } }; }
	Function    Code(std::string a_name, std::vector<Instruction> a_code, std::string a_state = {})
	{
		return { .name = std::move(a_name), .state = std::move(a_state), .params = { { "akActionRef", "ObjectReference" } },
			.locals = { { "::temp0", "Actor" }, { "::temp1", "Form" }, { "::temp2", "CubeCounter" }, { "local", "Form" } }, .code = std::move(a_code) };
	}
	std::vector<Instruction> TakesFromPlayer(const std::string& a_what) { return { Player("::temp0"), Method("RemoveItem", "::temp0", "::NoneVar", { a_what, "1", "False", "None" }) }; }
	std::vector<Instruction> GivesToPlayer(const std::string& a_what) { return { Player("::temp0"), Method("AddItem", "::temp0", "::NoneVar", { a_what, "1", "False" }) }; }

	// Made up after the game's own, their variables declared as those are: the quest that counts the cubes as any quest.
	std::map<std::string, Script> Scripts(std::vector<Function> a_functions, std::vector<Function> a_counter = {})
	{
		std::map<std::string, Script> scripts;
		const auto                    add = [&](Script a_script) { scripts[PexRead::Lowered(a_script.name)] = std::move(a_script); };
		add({ .name = "Form" });
		add({ .name = "Quest", .parent = "Form", .functions = { { .name = "SetStage" } } });
		add({ .name = "ObjectReference", .parent = "Form", .functions = { { .name = "RemoveItem" }, { .name = "AddItem" }, { .name = "GetBaseObject" }, { .name = "OnActivate" } } });
		add({ .name = "Actor", .parent = "ObjectReference" });
		add({ .name = "CubeCounter", .parent = "Quest", .variables = { { "::Cubes_var", "ObjectReference[]" }, { "::Purse_var", "MiscObject" } }, .functions = std::move(a_counter) });
		add({ .name = "ModHolder", .parent = "ObjectReference",
			.variables = { { "::Gem_var", "MiscObject" }, { "::Gold_var", "MiscObject" }, { "::Purse_var", "MiscObject" }, { "::Key_var", "ObjectReference" }, { "::Counter_var", "Quest" }, { "::Typed_var", "CubeCounter" }, { "::Lost_var", "NoSuchScript" }, { "placed", "MiscObject" }, { "mine", "Form" } },
			.functions = std::move(a_functions) });
		return scripts;
	}
	HeldScripts::Lookup In(const std::map<std::string, Script>& a_scripts)
	{
		return [&a_scripts](std::string_view a_name) -> const Script* {
			const auto it = a_scripts.find(PexRead::Lowered(a_name));
			return it == a_scripts.end() ? nullptr : &it->second;
		};
	}
	Paths Of(std::vector<Function> a_functions, std::vector<Function> a_counter = {})
	{
		const auto scripts = Scripts(std::move(a_functions), std::move(a_counter));
		Paths      out;
		for (auto& path : HeldScripts::Of("MODholder", In(scripts))) {
			out.insert(std::move(path));
		}
		return out;
	}
	const Paths GEM{ { "::gem_var" } };
	const Paths CUBES{ { "::counter_var#cubecounter", "::cubes_var" } };  // on the counter's script, of those on that quest
	const Paths TYPED{ { "::typed_var", "::cubes_var" } };
}

TEST("held scripts: a thing holds what its use takes from the player and what a use gives them back")
{
	CHECK(Of({ Code("OnActivate", TakesFromPlayer("::Gem_var"), "empty"), Code("OnActivate", GivesToPlayer("::Gem_var"), "full") }) == GEM);
	CHECK(Of({ Code("OnActivate", TakesFromPlayer("::Gem_var")) }).empty());  // an altar that keeps it
	CHECK(Of({ Code("OnActivate", GivesToPlayer("::Gem_var")) }).empty());    // a thing that has one to give
	CHECK(Of({ Code("OnActivate", TakesFromPlayer("::Gem_var")), Code("OnLoad", GivesToPlayer("::Gem_var")) }).empty());  // no use's doing
	CHECK(Of({}).empty());
}

TEST("held scripts: a purse taken for the gold in it is held by nothing")
{
	auto open = TakesFromPlayer("::Purse_var");
	for (auto& i : GivesToPlayer("::Gold_var")) {
		open.push_back(i);
	}
	CHECK(Of({ Code("OnActivate", open) }).empty());
	// ... nor one the script finds as it runs
	auto self = std::vector<Instruction>{ Method("GetWornForm", "self", "mine") };
	for (const auto& more : { TakesFromPlayer("mine"), GivesToPlayer("mine") }) {
		self.insert(self.end(), more.begin(), more.end());
	}
	CHECK(Of({ Code("OnActivate", self) }).empty());
}

TEST("held scripts: what was laid is known through the variable it is remembered in, and through a reference's kind")
{
	auto lay = TakesFromPlayer("::Gem_var");
	lay.push_back(Set("placed", "::Gem_var"));
	CHECK(Of({ Code("OnActivate", lay, "empty"), Code("OnActivate", GivesToPlayer("placed"), "full") }) == GEM);
	auto back = std::vector<Instruction>{ Method("GetBaseObject", "::Key_var", "local") };
	for (const auto& i : GivesToPlayer("local")) {
		back.push_back(i);
	}
	CHECK((Of({ Code("OnActivate", TakesFromPlayer("::Key_var"), "empty"), Code("OnActivate", back, "full") }) == Paths{ { "::key_var" } }));
}

TEST("held scripts: a pedestal whose cubes another script counts holds that script's cubes")
{
	const std::vector<Function> pedestal{ Code("OnActivate", { Method("Insert", "self") }, "empty"), Code("Insert", { Cast("::temp2", "::Counter_var"), Method("TakeACube", "::temp2") }),
		Code("OnActivate", { Cast("::temp2", "::Counter_var"), Method("GiveACube", "::temp2") }, "full") };
	auto                        take = std::vector<Instruction>{ At("::temp1", "::Cubes_var") };
	auto                        give = take;
	for (const auto& i : TakesFromPlayer("::temp1")) {
		take.push_back(i);
	}
	for (const auto& i : GivesToPlayer("::temp1")) {
		give.push_back(i);
	}
	CHECK(Of(pedestal, { Code("TakeACube", take), Code("GiveACube", give) }) == CUBES);
	CHECK(Of(pedestal, { Code("TakeACube", take), Code("GiveACube", GivesToPlayer("::Purse_var")) }).empty());
	CHECK(Of({ pedestal[0], pedestal[1] }, { Code("TakeACube", take), Code("GiveACube", give) }).empty());  // no use of it gives one
	// ... declared as what it is; and cast to what it extends, which takes nothing from it
	const std::vector<Function> typed{ Code("OnActivate", { Method("TakeACube", "::Typed_var") }, "empty"), Code("OnActivate", { Method("GiveACube", "::Typed_var") }, "full") };
	CHECK(Of(typed, { Code("TakeACube", take), Code("GiveACube", give) }) == TYPED);
	auto up = Code("OnActivate", { Cast("local", "::Typed_var"), Method("TakeACube", "local"), Method("GiveACube", "local") });
	CHECK(Of({ up }, { Code("TakeACube", take), Code("GiveACube", give) }) == TYPED);
	// the array read through the property of the other script, by a use of its own
	auto afar = std::vector<Instruction>{ Cast("::temp2", "::Counter_var"), Get("Cubes", "::temp2", "local"), At("::temp1", "local") };
	auto back = afar;
	for (const auto& i : TakesFromPlayer("::temp1")) {
		afar.push_back(i);
	}
	for (const auto& i : GivesToPlayer("::temp1")) {
		back.push_back(i);
	}
	CHECK(Of({ Code("OnActivate", afar, "empty"), Code("OnActivate", back, "full") }) == CUBES);
	CHECK(Of({ Code("OnActivate", { Method("TakeACube", "::Lost_var"), Method("GiveACube", "::Lost_var") }) }).empty());  // a script that is not there
}

TEST("held scripts: the state a script is in says how the thing stands, where one of them only gives")
{
	const auto stands = [](std::vector<Function> a_functions) {
		const auto scripts = Scripts(std::move(a_functions));
		return HeldScripts::StandsOf("ModHolder", In(scripts));
	};
	const HeldScripts::States both{ { "empty", false }, { "full", true } };
	CHECK(stands({ Code("OnActivate", TakesFromPlayer("::Gem_var"), "Empty"), Code("OnActivate", GivesToPlayer("::Gem_var"), "Full"), Code("OnActivate", {}, "Busy") }) == both);
	// one that may hand it straight back is empty where it takes
	auto handsBack = TakesFromPlayer("::Gem_var");
	for (const auto& i : GivesToPlayer("::Gem_var")) {
		handsBack.push_back(i);
	}
	CHECK(stands({ Code("OnActivate", handsBack, "Empty"), Code("OnActivate", GivesToPlayer("::Gem_var"), "Full") }) == both);
	// no states of the kind: nothing to go by
	CHECK(stands({ Code("OnActivate", handsBack) }).empty());
	CHECK(stands({ Code("OnActivate", TakesFromPlayer("::Gem_var"), "Empty") }).empty());  // it holds nothing
	CHECK((HeldScripts::StepOf("::a_var#b") == std::pair<std::string, std::string>{ "::a_var", "b" }));
	CHECK((HeldScripts::StepOf("::a_var") == std::pair<std::string, std::string>{ "::a_var", "" }));
}

namespace
{
	using HeldRules::Answers;
	using HeldRules::Each;
	using HeldRules::Run;
	using HeldRules::Who;
	using Clock = HeldRules::Clock;

	constexpr std::uint32_t CUBE = 0x5C, PLACE = 0x99;
	const Clock::time_point T0{ 100h };

	Protocol::Altar Word(std::uint32_t a_ref, bool a_full, std::uint32_t a_turn)
	{
		Protocol::Altar out{ .ref = a_ref, .each = true, .turn = a_turn };
		if (a_full) {
			out.things.push_back({ CUBE, 1 });
		}
		return out;
	}

	// Pedestals as Nchardak has them, one script for all: the cubes are certain references, each in the player's bag or not. An empty
	// one takes the first the player has; a full one gives the first they have not.
	constexpr std::size_t PEDESTALS = 3;
	constexpr int         CUBES_THERE = 5;
	// ... or, of a kind (a_certain false), a socket for one of the gems the player has any number of.
	struct Hall
	{
		std::array<bool, CUBES_THERE> bag{};
		std::array<bool, PEDESTALS>   full{};
		std::array<bool, PEDESTALS>   own{};  // filled out of this bag
		bool                          certain = true;

		[[nodiscard]] int Bag() const { return static_cast<int>(std::ranges::count(bag, true)); }
		[[nodiscard]] int All() const { return Bag() + static_cast<int>(std::ranges::count(full, true)); }
		[[nodiscard]] int Own() const { return Bag() + static_cast<int>(std::ranges::count(own, true)); }

		// a_run: ours, for the session's word; none: the player's own use.
		void Use(Each& a_book, std::size_t a_at, std::optional<Run> a_run, Clock::time_point a_now)
		{
			std::optional<Answers> told;
			if (a_run) {
				told.emplace(*a_run);
			}
			const auto asks = [&](bool a_one, int a_truth) {
				const auto say = told ? told->Count(true, a_one, static_cast<std::uint32_t>(Bag())) : Answers::Answer{};
				return say.does == Answers::Do::kSay ? static_cast<int>(say.count) : a_truth;
			};
			const auto ref = static_cast<std::uint32_t>(0x100 + a_at);
			const auto who = a_run ? Who::kNobody : Who::kOurs;
			bool       real = true;
			if (!full[a_at]) {
				if (asks(false, Bag()) <= 0) {
					return;
				}
				if (told) {
					real = told->Take(true, static_cast<std::uint32_t>(Bag())).does == Answers::Do::kGame;
				}
				if (real) {
					*std::ranges::find(bag, true) = false;
				}
				a_book.Moved(ref, CUBE, PLACE, true, real, who, a_now);
				full[a_at] = true;
				own[a_at] = real;
				return;
			}
			const bool ours = a_book.GivesUs(ref, certain);
			real = told ? told->Give(true, ours).does == Answers::Do::kGame : ours;
			if (real) {
				if (const auto one = std::ranges::find(bag, false); one != bag.end()) {  // the first they have not
					*one = true;
				}
			}
			a_book.Moved(ref, CUBE, PLACE, false, false, who, a_now);
			full[a_at] = false;
			own[a_at] = false;
		}
	};

	// A session of worlds that each have their own cubes.
	struct Halls
	{
		struct World
		{
			Hall                      hall;
			std::vector<std::uint8_t> book;
			int                       given = 0;
		};
		struct Game
		{
			World                                   world;
			Each                                    each;
			std::deque<Protocol::Altar>             down;
			std::optional<World>                    save;
			bool                                    in = false;
		};
		AltarBook         server;
		std::vector<Game> games;
		Clock::time_point now = T0;

		std::size_t Adds(int a_cubes, bool a_certain = true)
		{
			auto& game = games.emplace_back();
			for (int i = 0; i < a_cubes; ++i) {
				game.world.hall.bag[static_cast<std::size_t>(i)] = true;
			}
			game.world.hall.certain = a_certain;
			game.world.given = a_cubes;
			Saves(games.size() - 1);
			Joins(games.size() - 1);
			return games.size() - 1;
		}
		void Joins(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.in = true;
			game.each.Session(true);
			for (const auto& word : server.All()) {
				game.each.Heard(word, false, true, now);
			}
		}
		void Leaves(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.in = false;
			game.down.clear();
			game.each.Session(false);
		}
		void Saves(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.world.book = game.each.Save();
			game.save = game.world;
		}
		void Loads(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.world = *game.save;
			game.each.Clear();
			CHECK(game.each.Load(game.world.book, [](std::uint32_t a_id) { return a_id; }));
			game.down.clear();
			if (game.in) {
				Joins(a_who);
			}
		}
		void Uses(std::size_t a_who, std::size_t a_at)
		{
			auto& game = games[a_who];
			game.world.hall.Use(game.each, a_at, std::nullopt, now);
		}
		void Tells(std::size_t a_who)
		{
			for (const auto& said : games[a_who].each.Say(now)) {
				if (!games[a_who].in) {
					continue;
				}
				CHECK(server.Report(said, static_cast<std::uint32_t>(a_who + 1), PLACE, true) == AltarBook::Take::kNews);
				for (auto& game : games) {
					if (game.in) {
						game.down.push_back(*server.Find(said.ref));
					}
				}
			}
		}
		void Hears(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (!game.down.empty()) {
				const auto word = game.down.front();
				game.down.pop_front();
				game.each.Heard(word, word.playerId == a_who + 1, false, now);
			}
		}
		void Runs(std::size_t a_who)
		{
			auto& game = games[a_who];
			for (const auto ref : game.each.Open()) {
				const auto run = *game.each.Owes(ref);
				game.each.Tried(ref);
				const auto before = game.world.hall.full[ref - 0x100];
				game.world.hall.Use(game.each, ref - 0x100, run, now);
				game.each.Ran(ref, run, before != game.world.hall.full[ref - 0x100]);
			}
		}
		void Settles()
		{
			for (int i = 0; i < 40; ++i) {
				now += HeldRules::SETTLE;
				for (std::size_t who = 0; who < games.size(); ++who) {
					Tells(who);
					Hears(who);
					Runs(who);
				}
			}
		}
	};
}

TEST("held: a cube a friend lays goes out of every world's own bag, and any of them takes it back")
{
	Halls group;
	group.Adds(3);
	group.Adds(3);
	group.Uses(0, 1);
	group.Settles();
	for (const auto& game : group.games) {
		CHECK(game.world.hall.full[1]);
		CHECK(game.world.hall.Bag() == 2);
	}
	group.Uses(1, 1);
	group.Settles();
	for (const auto& game : group.games) {
		CHECK(!game.world.hall.full[1]);
		CHECK(game.world.hall.Bag() == 3);
	}
}

TEST("held: a player with no cube has the pedestal filled all the same, and takes one out of it")
{
	Halls group;
	group.Adds(1);
	group.Adds(0);
	group.Uses(0, 0);
	group.Settles();
	CHECK(group.games[1].world.hall.full[0]);
	group.Uses(1, 0);
	group.Settles();
	CHECK(group.games[0].world.hall.Bag() == 1);
	CHECK(group.games[1].world.hall.Bag() == 1);
}

TEST("held: a pedestal that was full from the start is emptied everywhere, though nobody saw it filled")
{
	Halls group;
	group.Adds(0);
	group.Adds(0);
	for (auto& game : group.games) {
		game.world.hall.full[2] = true;
	}
	group.Uses(0, 2);
	group.Settles();
	CHECK(!group.games[1].world.hall.full[2]);
	CHECK(group.games[1].world.hall.Bag() == 1);
	const auto late = group.Adds(2);
	group.Settles();
	CHECK(!group.games[late].world.hall.full[2]);  // told of nothing, an empty one does nothing
	CHECK(group.games[late].world.hall.Bag() == 2);
}

TEST("held: a pedestal that hands the cube straight back is no news, nor is one laid and taken again at once")
{
	Each each;
	each.Session(true);
	each.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0);
	CHECK(each.Say(T0 + 1s).empty());  // it may be on its way back
	each.Moved(0x100, CUBE, PLACE, false, true, Who::kOurs, T0 + 2s);
	CHECK(each.Say(T0 + 20s).empty());
	each.Moved(0x101, CUBE, PLACE, true, true, Who::kOurs, T0);
	const auto said = each.Say(T0 + 20s);
	REQUIRE(said.size() == 1);
	CHECK(said[0].ref == 0x101);
	CHECK(said[0].each);
	CHECK(said[0].things.size() == 1);
	CHECK(each.Say(T0 + 40s).empty());
}

TEST("held: while our player is at a thing no run of ours comes between, and one that does nothing is not run for ever")
{
	Each each;
	each.Session(true);
	each.Heard(Word(0x100, true, 1), false, false, T0);
	REQUIRE(each.Owes(0x100));
	CHECK((*each.Owes(0x100) == Run{ CUBE, 1 }));
	each.Moved(0x100, CUBE, PLACE, false, true, Who::kOurs, T0);
	CHECK(!each.Owes(0x100));
	(void)each.Say(T0 + 10s);
	for (int i = 0; i < HeldRules::MOST_TRIES; ++i) {
		REQUIRE(each.Owes(0x100));
		each.Tried(0x100);
	}
	CHECK(!each.Owes(0x100));
	each.Heard(Word(0x100, true, 2), false, false, T0);
	CHECK(each.Owes(0x100));  // a new word tries again
	each.Heard(Word(0x100, false, 1), false, false, T0);
	CHECK(each.WordOf(0x100) == true);  // an older one says nothing
}

TEST("held: a friend's filling of one that is full here means that something else emptied theirs: ours is looked at anew")
{
	Hall hall;
	hall.bag = { true, true };
	Each each;
	each.Session(true);
	hall.Use(each, 0, std::nullopt, T0);
	(void)each.Say(T0 + 10s);
	each.Heard(Word(0x100, true, 1), true, false, T0 + 10s);
	hall.full[0] = false;  // a scene's doing, in every world, unseen
	each.Heard(Word(0x100, true, 2), false, false, T0 + 10min);
	const auto run = each.Owes(0x100);
	REQUIRE(run);
	hall.Use(each, 0, run, T0 + 10min);
	CHECK(hall.full[0]);
	CHECK(!each.Owes(0x100));
	// ... but not when both filled theirs in the same moment
	each.Heard(Word(0x100, false, 3), false, false, T0 + 11min);
	each.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0 + 11min);
	(void)each.Say(T0 + 11min + 5s);
	each.Heard(Word(0x100, true, 4), true, false, T0 + 11min + 6s);
	each.Heard(Word(0x100, true, 5), false, false, T0 + 11min + 7s);
	CHECK(each.Full(0x100) == true);
	CHECK(!each.Owes(0x100));
	each.Heard(Word(0x100, true, 6), false, false, T0 + 21min);
	CHECK(!each.Full(0x100));
}

TEST("held: a friend's gem that is looked at anew is still the friend's, after a save and a load too")
{
	Each each;
	each.Session(true);
	each.Heard(Word(0x100, true, 1), false, false, T0);
	each.Moved(0x100, CUBE, PLACE, true, false, Who::kNobody, T0);  // laid here for them, with none of ours
	CHECK(!each.GivesUs(0x100, false));
	each.Heard(Word(0x100, true, 2), false, false, T0 + 10min);
	CHECK(!each.Full(0x100));
	CHECK(!each.GivesUs(0x100, false));
	Each loaded;
	REQUIRE(loaded.Load(each.Save(), [](std::uint32_t a_id) { return a_id; }));
	CHECK(!loaded.Full(0x100));
	CHECK(!loaded.GivesUs(0x100, false));
	each.Moved(0x100, CUBE, PLACE, false, false, Who::kNobody, T0 + 10min);
	CHECK(each.GivesUs(0x100, false));  // out: what lies there next is as it comes
	// ... and what was ours there is ours
	each.Moved(0x101, CUBE, PLACE, true, true, Who::kOurs, T0);
	(void)each.Say(T0 + 10s);
	each.Heard(Word(0x101, true, 1), true, false, T0 + 10s);
	each.Heard(Word(0x101, true, 2), false, false, T0 + 10min);
	CHECK(!each.Full(0x101));
	CHECK(each.GivesUs(0x101, false));
}

TEST("held: a run of ours answers with the word alone, and moves nothing of our player's but the thing itself")
{
	using Do = Answers::Do;
	const auto says = [](std::uint32_t a_count) { return Answers::Answer{ Do::kSay, a_count }; };
	Answers    lay{ { CUBE, 1 } };
	CHECK((lay.Count(true, false, 3) == says(1)));   // three in the bag, and no box asks which
	CHECK((lay.Count(false, false, 3) == says(0)));  // another gem is no choice
	CHECK(lay.Count(true, true, 3).does == Do::kGame);  // which of them: the truth
	CHECK((lay.Take(false, 3) == says(0)));
	CHECK(lay.Take(true, 3).does == Do::kGame);
	CHECK(lay.Count(true, false, 2).does == Do::kGame);  // what is left, for the quest's line
	CHECK((lay.Take(true, 2) == says(0)));               // one, not two
	CHECK(lay.Give(true, true).does == Do::kGame);       // and handed straight back, it is theirs again
	Answers none{ { CUBE, 1 } };
	CHECK((none.Count(true, true, 0) == says(1)));
	CHECK((none.Take(true, 0) == says(1)));
	CHECK((none.Give(true, true) == says(1)));  // a door's pedestal hands it straight back: no cube comes of one they never had
	for (const std::uint32_t has : { 0, 3 }) {  // for a friend's use that kept nothing: the bag is never touched
		Answers told{ { CUBE, 1 }, true };
		CHECK((told.Count(true, false, has) == says(1)));
		CHECK((told.Take(false, has) == says(0)));
		CHECK((told.Take(true, has) == says(1)));
		CHECK((told.Give(true, true) == says(1)));
		CHECK((told.Give(false, true) == says(0)));
		CHECK(told.Told());
	}
	Answers empty{ Run{} };
	CHECK((empty.Count(true, false, 3) == says(0)));
	CHECK((empty.Take(true, 0) == says(0)));
	CHECK((empty.Give(false, true) == says(0)));
	CHECK(empty.Give(true, true).does == Do::kGame);
	// one that asks for the very key, and not how many: it lays it truly, for the next run to give it back
	Answers asks{ Run{} };
	CHECK(asks.Count(true, true, 1).does == Do::kGame);
	CHECK(asks.Take(true, 1).does == Do::kGame);
	CHECK(asks.Moved());
	Answers friends{ Run{} };
	CHECK((friends.Give(true, false) == says(1)));  // a friend's gem: it is in their own game
}

TEST("held: a friend's gem taken out is the friend's again, and whoever takes it has none too many")
{
	Halls group;
	group.Adds(1, false);
	group.Adds(0, false);
	group.Uses(0, 0);
	group.Settles();
	CHECK(group.games[0].world.hall.Bag() == 0);
	CHECK(group.games[1].world.hall.full[0]);
	group.Uses(1, 0);
	group.Settles();
	CHECK(group.games[0].world.hall.Bag() == 1);
	CHECK(group.games[1].world.hall.Bag() == 0);
	CHECK(!group.games[0].world.hall.full[0]);
	// ... and who laid it was gone meanwhile
	group.Uses(0, 0);
	group.Settles();
	group.Leaves(0);
	group.Uses(1, 0);
	group.Settles();
	CHECK(group.games[0].world.hall.All() == 1);
	group.Joins(0);
	group.Settles();
	CHECK(group.games[0].world.hall.Bag() == 1);
}

TEST("held: a gem whose owner is away when it is taken out is in their own world once, whatever save they come back with")
{
	const auto one = [](const Halls& a_group, std::size_t a_who, int a_bag) {
		const auto& hall = a_group.games[a_who].world.hall;
		return hall.Bag() == a_bag && hall.Own() == 1 && !hall.full[0];
	};
	for (const bool before : { true, false }) {  // the save they load: from before they laid it, or after
		Halls group;
		group.Adds(1, false);
		group.Adds(0, false);
		if (before) {
			group.Saves(0);
		}
		group.Uses(0, 0);
		group.Settles();
		if (!before) {
			group.Saves(0);
		}
		group.Leaves(0);
		group.Uses(1, 0);  // nobody is kept from it
		group.Settles();
		CHECK(!group.games[1].world.hall.full[0]);
		CHECK(group.games[1].world.hall.Bag() == 0);
		group.Loads(0);
		group.Joins(0);
		group.Settles();
		CHECK(one(group, 0, 1));
	}
	// Loaded in the session, after it came back.
	Halls group;
	group.Adds(1, false);
	group.Adds(0, false);
	group.Uses(0, 0);
	group.Settles();
	group.Saves(0);
	group.Uses(1, 0);
	group.Settles();
	CHECK(one(group, 0, 1));
	group.Loads(0);
	group.Settles();
	CHECK(one(group, 0, 1));
}

TEST("held: a gem whose owner never comes back holds nobody up, and stays in the owner's own world")
{
	Halls group;
	group.Adds(1, false);
	group.Adds(1, false);
	group.Adds(0, false);
	group.Uses(0, 0);
	group.Settles();
	group.Leaves(0);
	group.Uses(1, 0);
	group.Settles();
	group.Uses(1, 0);  // their own
	group.Settles();
	CHECK(group.games[1].world.hall.own[0]);
	CHECK(group.games[2].world.hall.full[0]);
	CHECK(group.games[0].world.hall.Own() == 1);
	CHECK(group.games[0].world.hall.full[0]);
	group.Uses(0, 0);  // alone, in their own world
	CHECK(group.games[0].world.hall.Bag() == 1);
}

TEST("held: two who take a gem out at once leave the socket empty for all, and the gem with who laid it")
{
	Halls group;
	group.Adds(1, false);
	group.Adds(0, false);
	group.Adds(0, false);
	group.Uses(0, 0);
	group.Settles();
	group.Uses(1, 0);
	group.Uses(2, 0);
	group.Settles();
	CHECK(group.games[0].world.hall.Bag() == 1);
	CHECK(group.games[1].world.hall.Bag() == 0);
	CHECK(group.games[2].world.hall.Bag() == 0);
	for (const auto& game : group.games) {
		CHECK(!game.world.hall.full[0]);
	}
}

TEST("held: another gem in the socket than the session's is taken out first, and one gem changed for another is news")
{
	constexpr std::uint32_t GREEN = CUBE + 1;
	const auto              word = [](std::uint32_t a_base, std::uint32_t a_turn) {
        return Protocol::Altar{ .ref = 0x100, .playerId = 2, .things = { { a_base, 1 } }, .cell = PLACE, .each = true, .turn = a_turn };
	};
	Each book;
	book.Session(true);
	book.Moved(0x100, CUBE, PLACE, true, true, Who::kNobody, T0);  // ours, from before this session
	book.Heard(word(GREEN, 1), false, true, T0);
	CHECK(book.LaidBy(0x100) == 2);
	CHECK((book.Owes(0x100) == std::optional{ Run{} }));
	CHECK(book.GivesUs(0x100, false));
	book.Moved(0x100, CUBE, PLACE, false, false, Who::kNobody, T0);
	CHECK((book.Owes(0x100) == std::optional{ Run{ GREEN, 1 } }));
	book.Moved(0x100, GREEN, PLACE, true, false, Who::kNobody, T0);
	CHECK(!book.Owes(0x100));
	CHECK(!book.GivesUs(0x100, false));

	// Our player takes the green one out and lays the blue one before the first is told.
	book.Moved(0x100, GREEN, PLACE, false, false, Who::kOurs, T0);
	book.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0 + 1s);
	const auto said = book.Say(T0 + 1s + HeldRules::SETTLE);
	REQUIRE(said.size() == 1);
	REQUIRE(said[0].things.size() == 1);
	CHECK(said[0].things[0].base == CUBE);
	// ... and the same one laid again is none.
	book.Heard(word(CUBE, 2), true, false, T0 + 6s);
	book.Moved(0x100, CUBE, PLACE, false, false, Who::kOurs, T0 + 7s);
	book.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0 + 8s);
	CHECK(book.Say(T0 + 8s + HeldRules::SETTLE).empty());
}

TEST("held: a friend's gem stays the friend's while it isn't known whether it lies there still, over a save too")
{
	const auto word = Protocol::Altar{ .ref = 0x100, .playerId = 2, .things = { { CUBE, 1 } }, .cell = PLACE, .each = true, .turn = 1 };
	const auto again = [&](bool a_own) {
		Each each;
		each.Session(true);
		each.Heard(word, false, false, T0);
		each.Moved(0x100, CUBE, PLACE, true, a_own, Who::kNobody, T0);
		auto next = word;
		next.turn = 2;  // laid anew: something had emptied it there
		each.Heard(next, false, false, T0 + 60s);
		return each;
	};
	auto theirs = again(false);
	REQUIRE(!theirs.Full(0x100));
	CHECK(!theirs.GivesUs(0x100, false));
	CHECK(theirs.GivesUs(0x100, true));  // a certain thing comes to whoever takes it
	CHECK(again(true).GivesUs(0x100, false));

	const auto same = [](std::uint32_t a_id) { return a_id; };
	Each       loaded;
	REQUIRE(loaded.Load(theirs.Save(), same));
	CHECK(!loaded.Full(0x100));
	CHECK(!loaded.GivesUs(0x100, false));
	theirs.Began(0x100, *theirs.Owes(0x100));  // ... and in the middle of the run that asks after it
	REQUIRE(loaded.Load(theirs.Save(), same));
	CHECK(!loaded.GivesUs(0x100, false));

	// Known again: laid out of our player's bag, or found empty.
	loaded.Moved(0x100, CUBE, PLACE, false, false, Who::kNobody, T0);
	loaded.Moved(0x100, CUBE, PLACE, true, true, Who::kNobody, T0);
	CHECK(loaded.GivesUs(0x100, false));
	theirs.Ran(0x100, Run{}, false);
	CHECK(theirs.Full(0x100) == false);
	CHECK(theirs.GivesUs(0x100, false));
}

TEST("held: our player's own gem is theirs still when the save fell into a run of ours for it, after a friend filled theirs again")
{
	const auto word = Protocol::Altar{ .ref = 0x100, .playerId = 2, .things = { { CUBE, 1 } }, .cell = PLACE, .each = true, .turn = 1 };
	const auto same = [](std::uint32_t a_id) { return a_id; };
	for (const bool own : { true, false }) {
		Each each;
		each.Session(true);
		each.Heard(word, false, false, T0);
		each.Moved(0x100, CUBE, PLACE, true, own, Who::kNobody, T0);
		auto next = word;
		next.turn = 2;
		each.Heard(next, false, false, T0 + 60s);
		REQUIRE(!each.Full(0x100));
		each.Began(0x100, *each.Owes(0x100));
		Each loaded;
		REQUIRE(loaded.Load(each.Save(), same));
		loaded.Found(0x100, CUBE, true);  // it lies there still, seen before the run goes on
		CHECK(loaded.Full(0x100) == true);
		CHECK(loaded.GivesUs(0x100, false) == own);
		each.Found(0x100, CUBE, true);  // as with no load between
		CHECK(each.GivesUs(0x100, false) == own);
	}
}

TEST("held: each way a thing stands is read from a save as it was written, and one this build does not know is left out")
{
	const auto same = [](std::uint32_t a_id) { return a_id; };
	const auto read = [&](std::uint8_t a_how) {
		std::vector<std::uint8_t> bytes{ 1, 0, 0, 0 };
		for (const std::uint32_t n : { std::uint32_t{ 0x100 }, CUBE, PLACE, std::uint32_t{ a_how } }) {
			for (int i = 0; i < 4; ++i) {
				bytes.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
			}
		}
		Each each;
		CHECK(each.Load(bytes, same));
		return each;
	};
	CHECK(read(0).Full(0x100) == false);
	CHECK(read(1).Full(0x100) == true);
	CHECK(!read(1).GivesUs(0x100, false));
	CHECK(read(2).Full(0x100) == true);
	CHECK(read(2).GivesUs(0x100, false));
	CHECK((!read(3).Full(0x100) && read(3).GivesUs(0x100, false)));
	CHECK((!read(4).Full(0x100) && !read(4).GivesUs(0x100, false)));
	CHECK((!read(5).Full(0x100) && !read(5).GivesUs(0x100, false)));
	CHECK((!read(6).Full(0x100) && read(6).GivesUs(0x100, false)));
	for (const std::uint8_t how : { 3, 4, 5, 6 }) {
		CHECK(read(how).Save().back() == 0);
		CHECK(read(how).Save()[16] == how);
	}
	CHECK(read(5).Size() == 1);
	CHECK(read(6).Size() == 1);
	CHECK((!read(7).Full(0x100) && read(7).Save()[16] == 7));
	CHECK(read(8).Size() == 0);
	CHECK(read(255).Size() == 0);
}

TEST("held: whatever two or three players lay, take, leave, load and join late, no world has fewer cubes than the quest gave it, nor a gem more or less than it had, and all stand alike")
{
	std::mt19937 dice{ 53 };
	const auto   roll = [&](std::size_t a_n) { return static_cast<std::size_t>(dice() % a_n); };
	for (int round = 0; round < 800; ++round) {
		const bool certain = round % 2 == 0;
		const auto whole = [&](const Halls::World& a_world) { return certain ? a_world.hall.All() >= a_world.given : a_world.hall.Own() == a_world.given; };
		Halls      group;
		group.Adds(static_cast<int>(roll(4)), certain);
		group.Adds(static_cast<int>(roll(4)), certain);
		for (int step = 0; step < 60; ++step) {
			const auto who = roll(group.games.size());
			switch (roll(12)) {
			case 0:
				group.Saves(who);
				break;
			case 1:
				group.Loads(who);
				break;
			case 2:
				group.games[who].in ? group.Leaves(who) : group.Joins(who);
				break;
			case 3:
				if (group.games.size() < 3 && step > 20) {
					group.Adds(static_cast<int>(roll(4)), certain);
				}
				break;
			case 4:
			case 5:
				group.Runs(who);
				break;
			case 6:
			case 7:
				group.Tells(who);
				break;
			case 8:
			case 9:
				group.Hears(who);
				break;
			default:
				group.Uses(who, roll(PEDESTALS));
				break;
			}
			group.now += std::chrono::seconds(roll(6));
			for (const auto& game : group.games) {
				REQUIRE(whole(game.world));
			}
		}
		for (std::size_t who = 0; who < group.games.size(); ++who) {
			if (!group.games[who].in) {
				group.Joins(who);
			}
		}
		group.Settles();
		for (const auto& game : group.games) {
			REQUIRE(whole(game.world));
			for (std::size_t at = 0; at < PEDESTALS; ++at) {
				const auto word = group.server.Find(static_cast<std::uint32_t>(0x100 + at));
				REQUIRE(!word || game.world.hall.full[at] == !word->things.empty());
			}
		}
	}
}

TEST("held: a save keeps how each stands, and a form this load order lacks is let go of")
{
	Each each;
	each.Moved(0x100, CUBE, PLACE, true, true, Who::kNobody, T0);
	each.Moved(0x101, CUBE, PLACE, false, true, Who::kNobody, T0);
	const auto bytes = each.Save();
	Each       other;
	REQUIRE(other.Load(bytes, [](std::uint32_t a_id) { return a_id == 0x101 ? 0u : a_id + 0x1000; }));
	CHECK(other.Size() == 1);
	CHECK(other.Full(0x1100) == true);
	auto cut = bytes;
	cut.pop_back();
	CHECK(!other.Load(cut, [](std::uint32_t a_id) { return a_id; }));
	CHECK(!other.Load({}, [](std::uint32_t a_id) { return a_id; }));
	CHECK(other.Full(0x1100) == true);
}

TEST("altar book: a thing every world has its own of is as its last user left it, nobody's, and never handed to anyone")
{
	AltarBook  book;
	const auto says = [](bool a_full) {
		Protocol::Altar out{ .ref = 0x100, .cell = PLACE, .each = true };
		if (a_full) {
			out.things.push_back({ CUBE, 1 });
		}
		return out;
	};
	CHECK(book.Report(says(false), 1, 0, true) == AltarBook::Take::kNews);  // emptied, though nobody spoke of it: it was full from the start
	CHECK(book.Report(says(true), 2, 0, true) == AltarBook::Take::kNews);
	CHECK(book.Report(says(true), 1, 0, true) == AltarBook::Take::kNews);  // filled anew
	REQUIRE(book.Find(0x100));
	CHECK(book.Find(0x100)->turn == 3);
	CHECK(book.Find(0x100)->playerId == 1);
	CHECK(book.Fill(says(false), 1) == AltarBook::Take::kSame);
	const auto since = book.Since(1, {});
	CHECK(since.handed.empty());
	CHECK(since.changed.empty());
	CHECK(book.Find(0x100)->things.size() == 1);
	CHECK(book.Report({ .ref = 0x100, .cell = PLACE, .stamp = 1, .took = { { CUBE, 1, 0, 1, 0 } } }, 1, PLACE, true) == AltarBook::Take::kRefused);
	auto two = says(true);
	two.things.push_back({ CUBE + 1, 1 });
	CHECK(book.Report(two, 1, PLACE, true) == AltarBook::Take::kRefused);
	auto elsewhere = says(false);
	elsewhere.cell = PLACE + 1;
	CHECK(book.Report(elsewhere, 1, PLACE + 1, true) == AltarBook::Take::kRefused);  // it stands where it stood
}

TEST("altar book: the word on such a thing follows a use of its sayer's, and altars and these each have room of their own")
{
	const auto each = [](std::uint32_t a_ref) { return Protocol::Altar{ .ref = a_ref, .things = { { CUBE, 1 } }, .cell = PLACE, .each = true }; };
	const auto altar = [](std::uint32_t a_ref) { return Protocol::Altar{ .ref = a_ref, .things = { { CUBE, 1 } }, .cell = PLACE, .stamp = 1 }; };
	AltarBook  book{ 1, 1, 2 };
	CHECK(book.Report(each(0x100), 1, PLACE) == AltarBook::Take::kRefused);
	CHECK(book.Size() == 0);
	CHECK(book.Report(each(0x100), 1, PLACE, true) == AltarBook::Take::kNews);
	CHECK(book.Report(each(0x101), 1, PLACE, true) == AltarBook::Take::kNews);
	CHECK(book.Report(each(0x102), 1, PLACE, true) == AltarBook::Take::kFull);
	CHECK(book.Report(altar(0x200), 1, PLACE) == AltarBook::Take::kNews);
	CHECK(book.Report(altar(0x201), 1, PLACE) == AltarBook::Take::kFull);
	CHECK(book.Report(each(0x101), 1, PLACE, true) == AltarBook::Take::kNews);
	book.Clear();
	CHECK(book.Report(each(0x103), 1, PLACE, true) == AltarBook::Take::kNews);

	HeldUses uses;
	uses.Used(0x100, PLACE, T0);
	CHECK(uses.Follows(each(0x100), PLACE, T0 + 4s));
	CHECK(uses.Follows(each(0x100), PLACE + 1, T0 + 4s));    // through a door right after
	CHECK(uses.Follows(each(0x100), PLACE + 1, T0 + 4min));  // a slow script
	CHECK(!uses.Follows(each(0x100), PLACE, T0 + 6min));
	CHECK(!uses.Follows(each(0x101), PLACE, T0 + 4s));
	uses.Used(0x101, PLACE + 1, T0);  // the server had not heard yet that they came in
	CHECK(uses.Follows(each(0x101), PLACE, T0 + 4s));
	CHECK(!uses.Follows(each(0x101), PLACE + 1, T0 + 4s));
	for (std::uint32_t i = 0; i < HeldUses::MOST; ++i) {
		uses.Used(0x1000 + i, PLACE, T0 + 10s);
	}
	CHECK(uses.Follows(each(0x1000 + HeldUses::MOST - 1), PLACE, T0 + 14s));  // the newest are kept
}

TEST("held: a use that hands the item straight back kept nothing, and one that lays or takes it is over a moment after")
{
	HeldRules::Kept kept;
	CHECK(!kept.Of(0x100, T0, T0 + 1s));  // nothing moved yet
	CHECK(kept.Of(0x100, T0, T0 + HeldRules::SETTLE) == false);
	kept.Moved(0x100, 7, true, T0);
	CHECK(!kept.Of(0x100, T0, T0 + 1s));
	kept.Moved(0x100, 7, false, T0 + 1500ms);
	CHECK(kept.Of(0x100, T0, T0 + 1500ms) == false);  // at once: the door opens for the others too
	kept.Moved(0x101, 8, true, T0);
	CHECK(!kept.Of(0x101, T0, T0 + 3s));
	CHECK(kept.Of(0x101, T0, T0 + HeldRules::SETTLE) == true);
	// Laid and taken again by a second use: the script did both ways' work in this world alone.
	kept.Moved(0x102, 9, true, T0);
	kept.Moved(0x102, 10, false, T0 + 2s);
	CHECK(!kept.Of(0x102, T0, T0 + 3s));
	CHECK(kept.Of(0x102, T0, T0 + 2s + HeldRules::SETTLE) == true);
	CHECK(kept.Of(0x101, T0 + 1min, T0 + 2min) == false);  // an older use's move is not this one's
}

TEST("held: what a script was only told it took is not given back in truth after a load, once")
{
	const auto same = [](std::uint32_t a_id) { return a_id; };
	Each       each;
	each.Told(0x100, CUBE, PLACE, true);
	Each loaded;
	REQUIRE(loaded.Load(each.Save(), same));
	CHECK(loaded.GivesTold(0x100));
	CHECK(!loaded.GivesTold(0x100));  // the next is our player's own
	each.Told(0x100, CUBE, PLACE, false);
	CHECK(!each.GivesTold(0x100));
	CHECK(each.Size() == 0);  // and nothing is known of the thing for it
	Each used;  // our player lays their own there later: that comes back to them
	used.Told(0x100, CUBE, PLACE, true);
	used.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0);
	CHECK(!used.GivesTold(0x100));
}

TEST("held: a friend's use handed the item back when the thing itself moved, and a refused one that something moved near did not")
{
	using Effect = Protocol::UseEffect;
	const Effect own{ .ref = 0x10, .event = "Forward" };
	const Effect other{ .ref = 0x11, .event = "Forward" };
	const Effect shown{ .ref = 0x10, .what = Effect::kEnable };
	CHECK(HeldRules::HandedBack({ .playerId = 2, .seq = 7, .mechanism = 0x10, .effects = { other, own } }));
	CHECK(!HeldRules::HandedBack({ .playerId = 2, .seq = 7, .mechanism = 0x10, .effects = { other, shown } }));
	CHECK(!HeldRules::HandedBack({ .playerId = 2, .seq = 7, .mechanism = 0x10 }));
	const auto word = SourceTree::Read("src/game/WorldObjects.cpp");
	CHECK(word.find("RefRules::Shareable(a_effects.mechanism) && HeldRules::HandedBack(a_effects) ?") != std::string::npos);
	const auto held = SourceTree::Read("src/game/Held.cpp");
	CHECK(held.find("\"for a friend's use that kept nothing\", a_now, true);") != std::string::npos);
	CHECK(held.find("a_call.act == Act::kGive && each.GivesTold(a_place.ref)") != std::string::npos);
}

TEST("held: a friend's use that handed the item straight back is made here once, by the thing's own script, and two of them one after the other")
{
	HeldRules::Passes passes;
	const auto        rests = [](std::uint32_t) { return true; };
	using Due = std::vector<std::uint32_t>;
	CHECK(!passes.Any());
	CHECK(passes.Heard(0x10, 2, 7));
	CHECK(!passes.Heard(0x10, 2, 7));  // the same use's next effects
	CHECK(passes.Heard(0x10, 3, 7));   // another player's
	CHECK(!passes.Heard(0, 2, 8));
	CHECK(passes.Any());
	CHECK(passes.Take([](std::uint32_t) { return false; }).empty());  // our player is at it
	CHECK((passes.Take(rests) == Due{ 0x10 }));                        // back and forth: one run, and then the other
	CHECK((passes.Take(rests) == Due{ 0x10 }));
	CHECK(passes.Take(rests).empty());
	passes.Again(0x10);
	CHECK((passes.Take(rests) == Due{ 0x10 }));
	for (std::uint32_t seq = 20; seq < 40; ++seq) {
		(void)passes.Heard(0x10, 2, seq);
	}
	std::size_t runs = 0;
	while (!passes.Take(rests).empty()) {
		++runs;
	}
	CHECK(runs == HeldRules::Passes::MOST_WAITING);
	(void)passes.Heard(0x10, 2, 50);
	passes.Clear();
	CHECK(!passes.Any());
}

TEST("held: a friend's use that kept nothing runs the script at once, and touches nothing in our bag, not a cube lent for that very use")
{
	using Do = HeldRules::Answers::Do;
	using Answer = HeldRules::Answers::Answer;
	HeldRules::Answers told{ { 0x20, 1 }, true };
	CHECK((told.Count(true, false, 1) == Answer{ Do::kSay, 1 }));
	CHECK((told.Take(true, 1) == Answer{ Do::kSay, 1 }));  // one there, on loan: not taken
	CHECK((told.Give(true, true) == Answer{ Do::kSay, 1 }));  // and none given
	const auto held = SourceTree::WithoutComments(SourceTree::Read("src/game/Held.cpp"));
	const auto pass = held.find("void Pass(");
	const auto begin = held.find("void Begin(");
	REQUIRE(pass != std::string::npos && begin != std::string::npos && begin < pass);
	const auto passes = held.substr(pass, held.find("void EraseBusy(", pass) - pass);
	CHECK(!passes.contains("LentToUs"));  // a loan lasts ten seconds, and is no matter of this run's
	CHECK(passes.contains("if (place->busy || !quiet.May(a_ref, place->full.has_value(), a_now)) {"));
	const auto ends = passes.find("WorldObjects::EndUse(a_ref);");
	CHECK(ends < passes.find("Send(ref"));
	CHECK(held.substr(begin, pass - begin).contains("LentToUs"));  // a run that may move what is in the bag waits for it still
	CHECK(held.contains("quiet.Hush(a_place.ref, now + QUIET, now + BEGINS);"));
}

TEST("held: after our own player's use a friend's is made as soon as the thing's state says that it rests; one that can't say waits its time out")
{
	HeldRules::Quiet quiet;
	CHECK(quiet.May(0x10, false, T0));
	quiet.Hush(0x10, T0 + 10s, T0 + 2s);
	CHECK(quiet.Has(0x10) && !quiet.Over(0x10, T0 + 9s) && quiet.Over(0x10, T0 + 10s));
	CHECK(!quiet.Soon(0x10, T0 + 1s) && !quiet.May(0x10, true, T0 + 1s));  // our use's script may not have begun
	CHECK(quiet.May(0x10, true, T0 + 2s));
	CHECK(!quiet.May(0x10, false, T0 + 9s) && quiet.May(0x10, false, T0 + 10s));
	quiet.Hush(0x10, T0 + 3s, T0 + 3s);  // looked at, and busy: again in a moment, and nothing of the ten seconds is lost
	CHECK(!quiet.Soon(0x10, T0 + 2s) && quiet.May(0x10, true, T0 + 3s) && !quiet.Over(0x10, T0 + 9s));
	quiet.Look(T0 + 9s);
	CHECK(quiet.Has(0x10));
	quiet.Look(T0 + 10s);
	CHECK(!quiet.Has(0x10));
}

TEST("held: what our run for a friend's use does is not said as our player's use of the same thing just before")
{
	UseRules::Capture capture;
	using Tells = UseRules::Capture::Tells;
	capture.Begin(5, 0x10, T0, Tells::kWaits);  // pressed without a cube
	capture.Begin(6, 0x11, T0);
	CHECK(capture.Add(5, 0x10, Protocol::UseEffect::kAnim, "Forward", T0 + 1s));
	capture.End(0x10, T0 + 3s);
	CHECK(!capture.Add(5, 0x10, Protocol::UseEffect::kAnim, "Forward", T0 + 3s));  // a friend's game would run its script for it, and shut the door
	CHECK(capture.Add(6, 0x11, Protocol::UseEffect::kAnim, "Forward", T0 + 3s));   // another thing's
	CHECK(capture.Watched(T0 + 3s).size() == 1);
	CHECK(capture.Decide(5, true).size() == 1);  // what it did before is said still
	capture.End(0x11, T0 + 60s);
	CHECK(capture.Watched(T0 + 10s).empty());  // never made longer
}

TEST("held: of a use from before our player came the script is run till it ends as the last word says, twice at most")
{
	using Late = HeldRules::Passes::Late;
	using Played = std::optional<std::pair<std::string_view, Clock::time_point>>;
	const auto rests = [](std::uint32_t) { return true; };
	const auto run = [&](HeldRules::Passes& a_passes) { return a_passes.Take(rests).size() == 1; };

	HeldRules::Passes once;
	CHECK(once.Word(0x10, "Forward", Played{ { "Forward", T0 - 1s } }, true, T0) == Late::kWait);  // played before: not this run's
	CHECK(once.Word(0x10, "Forward", {}, true, T0) == Late::kWait);                               // due still
	CHECK(run(once));
	CHECK(!run(once));
	CHECK(once.Word(0x10, "Forward", {}, false, T0 + 1s) == Late::kWait);  // under way
	CHECK(once.Word(0x10, "Forward", Played{ { "Forward", T0 - 1s } }, false, T0 + 1s) == Late::kWait);  // what it played before the run is no sign of it
	CHECK(!run(once));
	CHECK(once.Word(0x10, "Forward", Played{ { "Forward", T0 + 1s } }, false, T0 + 2s) == Late::kMade);
	CHECK(!once.Any());

	HeldRules::Passes back;  // opened and shut again before we came: ours was never opened
	CHECK(back.Word(0x10, "Backward", {}, true, T0) == Late::kWait);
	CHECK(run(back));
	CHECK(back.Word(0x10, "Backward", Played{ { "Forward", T0 + 1s } }, true, T0 + 5s) == Late::kWait);
	CHECK(run(back));
	CHECK(back.Word(0x10, "Backward", Played{ { "Backward", T0 + 6s } }, true, T0 + 9s) == Late::kMade);

	HeldRules::Passes never;  // its script does nothing: the word is played as any other piece's is
	CHECK(never.Word(0x10, "Forward", {}, true, T0) == Late::kWait);
	CHECK(run(never));
	CHECK(never.Word(0x10, "Forward", {}, true, T0 + 5s) == Late::kWait);
	CHECK(run(never));
	CHECK(never.Word(0x10, "Forward", {}, true, T0 + 9s) == Late::kPlay);
	CHECK(!never.Any());
}

TEST("held: while a thing's script is in the middle of a use nothing is decided or said, for a minute at most")
{
	HeldRules::Kept kept;
	CHECK(!kept.Of(0x100, T0, T0 + 20s, true));  // a box asks which gem
	kept.Moved(0x100, 7, true, T0 + 21s);
	CHECK(!kept.Of(0x100, T0, T0 + 22s, false));
	CHECK(kept.Of(0x100, T0, T0 + 21s + HeldRules::SETTLE, false) == true);
	kept.Moved(0x101, 8, true, T0);  // a slow game: it hands the cube back only now
	CHECK(!kept.Of(0x101, T0, T0 + 9s, true));
	kept.Moved(0x101, 8, false, T0 + 10s);
	CHECK(kept.Of(0x101, T0, T0 + 10s, false) == false);
	CHECK(kept.Of(0x102, T0, T0 + HeldRules::MOST_BUSY, true) == false);  // stuck there

	Each each;
	each.Session(true);
	each.Moved(0x100, CUBE, PLACE, false, false, Who::kNobody, T0);
	each.Moved(0x100, CUBE, PLACE, true, true, Who::kOurs, T0);
	const std::vector<std::uint32_t> busy{ 0x100 };
	CHECK(each.InUse() == busy);
	CHECK(each.Say(T0 + 9s, false, busy).empty());
	CHECK(each.InUse() == busy);
	Each back = each;
	CHECK(each.Say(T0 + 9s, false).size() == 1);
	CHECK(each.InUse().empty());
	back.Moved(0x100, CUBE, PLACE, false, false, Who::kOurs, T0 + 10s);
	CHECK(back.Say(T0 + 20s, false).empty());  // handed back: nobody hears of it
	CHECK(back.InUse().empty());
}

TEST("held: what a quest's scene fills or empties with no item moved is seen, never undone, and said by the host")
{
	Each each;
	each.Session(true);
	each.Moved(0x100, CUBE, PLACE, false, false, Who::kNobody, T0);
	each.Heard(Word(0x100, false, 3), false, false, T0);
	each.Found(0x100, CUBE, true);
	CHECK(each.Full(0x100) == true);
	CHECK(each.GivesUs(0x100, false));
	CHECK(!each.Owes(0x100));  // the session's older word doesn't empty it again
	Each other = each;
	const auto said = each.Say(T0 + 1s, true);
	REQUIRE(said.size() == 1);
	CHECK(said[0].things.size() == 1);
	CHECK(each.Say(T0 + 2s, true).empty());
	CHECK(other.Say(T0 + 1s, false).empty());
	other.Heard(Word(0x100, true, 4), false, false, T0 + 1s);
	CHECK(!other.Owes(0x100));

	// How it stands was not known: the word goes, and a friend's gem in it stays the friend's.
	Each late;
	late.Session(true);
	late.Heard(Word(0x100, true, 1), false, true, T0);
	late.Found(0x100, CUBE, false);
	CHECK(late.Owes(0x100));
	late.Moved(0x100, CUBE, PLACE, true, false, Who::kNobody, T0);
	late.Found(0x100, CUBE, true);
	CHECK(!late.GivesUs(0x100, false));
	late.Heard(Word(0x100, true, 2), false, false, T0 + 10min);  // filled anew: it had been empty there
	CHECK(!late.Full(0x100));
	late.Found(0x100, CUBE, true);
	CHECK(!late.GivesUs(0x100, false));
	CHECK(!late.Owes(0x100));
	// While our player is at it nothing is read into its state.
	late.Moved(0x100, CUBE, PLACE, false, false, Who::kOurs, T0 + 11min);
	late.Found(0x100, CUBE, true);
	CHECK(late.Full(0x100) == false);
}

TEST("held: a save made in the middle of a run of ours goes on after its load, and what it lays for a friend stays the friend's")
{
	Each each;
	each.Session(true);
	each.Heard(Protocol::Altar{ .ref = 0x100, .playerId = 2, .things = { { CUBE, 1 } }, .cell = PLACE, .each = true, .turn = 1 }, false, false, T0);
	const auto run = each.Owes(0x100);
	REQUIRE(run);
	each.Began(0x100, *run);
	Each       loaded;
	const auto same = [](std::uint32_t a_id) { return a_id; };
	REQUIRE(loaded.Load(each.Save(), same));
	REQUIRE(loaded.Knows(0x100));
	CHECK(!loaded.Full(0x100));
	loaded.Moved(0x100, CUBE, PLACE, true, false, Who::kOurs, T0);  // the run in the save, with no gem in our player's bag
	CHECK(!loaded.GivesUs(0x100, false));
	// Over, with nothing laid: not known, as before, and not saved.
	each.Ran(0x100, *run, false);
	REQUIRE(loaded.Load(each.Save(), same));
	CHECK(!loaded.Knows(0x100));
	// One nobody noted (laid before there was a note of it, or there from the start) is this world's own.
	CHECK(loaded.GivesUs(0x100, false));
}
