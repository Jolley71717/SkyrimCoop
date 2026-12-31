#include "Test.h"

#include "SourceTree.h"
#include "game/BossRules.h"
#include "game/ChangeRules.h"
#include "game/FightRules.h"
#include "game/MadeRules.h"

#include <chrono>
#include <map>
#include <string>
#include <vector>

// A boss whose script jumps him about or makes doubles of him (src/game/BossRules.h). The scripts here are made up, in the shapes
// the game's own have.

namespace
{
	using namespace BossRules;
	using namespace std::chrono_literals;
	using PexRead::Function;
	using PexRead::Instruction;
	using PexRead::Script;

	Instruction On(std::string a_name, std::string a_on, std::string a_result = "::nonevar", std::vector<std::string> a_args = {})
	{
		Instruction i{ .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		return i;
	}
	Instruction Set(std::string a_to, std::string a_from) { return { .op = PexRead::kAssign, .args = { std::move(a_to), std::move(a_from) } }; }
	Instruction Not(std::string a_to, std::string a_from) { return { .op = 10, .args = { std::move(a_to), std::move(a_from) } }; }
	Instruction Rest() { return { .op = PexRead::kCallStatic, .args = { "utility", "Wait", "::nonevar", "" } }; }
	Instruction Go(int a_by) { return { .op = PexRead::kJump, .args = { "" }, .numbers = { a_by } }; }
	Instruction Unless(std::string a_if, int a_by) { return { .op = PexRead::kJumpUnless, .args = { std::move(a_if), "" }, .numbers = { -1, a_by } }; }

	const std::vector<Instruction> JUMP{ On("SetGhost", "self"), On("Disable", "self"), Rest(), On("MoveTo", "self", "::nonevar", { "Spot" }), On("SetGhost", "self"), On("Enable", "self") };
	const std::vector<Instruction> DOUBLE{ On("PlaceActorAtMe", "Point", "::temp1", { "::Base_var", "", "" }), Set("::Double_var", "::temp1") };
	const Function                 HIT{ .name = "OnHit", .code = { On("Jump", "self") } };

	Shape Of(std::vector<Function> a_functions, std::string a_parent = "Actor")
	{
		std::map<std::string, Script> all{ { "actor", { .name = "Actor" } }, { "referencealias", { .name = "ReferenceAlias" } }, { "quest", { .name = "Quest" } } };
		all["child"] = { .name = "Child", .parent = "Boss" };
		all["boss"] = { .name = "Boss", .parent = std::move(a_parent), .variables = { { "::Double_var", "Actor" }, { "::Base_var", "ActorBase" }, { "::Refuge_var", "ObjectReference" }, { "::Spot_var", "ObjectReference" } }, .functions = std::move(a_functions) };
		return ShapeOf("child", [&](std::string_view a_n) -> const Script* { const auto it = all.find(PexRead::Lowered(a_n)); return it == all.end() ? nullptr : &it->second; });
	}
	Function Fn(std::string a_name, std::vector<Instruction> a_code) { return { .name = std::move(a_name), .locals = { { "::temp0", "Actor" }, { "::temp1", "Actor" }, { "local", "Actor" } }, .code = std::move(a_code) }; }
}

TEST("bosses: a jump is out of the world, moved and back in one function of a script that answers blows")
{
	CHECK(Of({ HIT, Fn("Jump", JUMP) }).jumps);
	CHECK(!Of({ HIT, Fn("Jump", JUMP) }).partly);
	CHECK(!Of({ Fn("Jump", JUMP) }).jumps);  // a dummy, a crowd: nobody fights it
	CHECK(!Of({ HIT, Fn("Jump", JUMP) }, "Quest").Any());
	const auto apart = Of({ HIT, Fn("Away", { On("Disable", "self"), On("MoveTo", "self") }), Fn("Back", { On("Enable", "self") }) });
	CHECK(!apart.jumps && apart.partly);  // gone until somebody has him back, maybe never
	const auto other = Of({ HIT, Fn("Jump", { On("Disable", "Friend"), On("MoveTo", "Friend"), On("Enable", "Friend") }) });
	CHECK(!other.Any() && !other.partly);
}

namespace
{
	Instruction Ghost(bool a_on, std::string a_who = "self")
	{
		auto i = On("SetGhost", std::move(a_who), "::nonevar", { "" });
		i.truths = { -1, -1, -1, static_cast<std::int8_t>(a_on ? 1 : 0) };
		return i;
	}
}

TEST("bosses: a retreat is a move as a ghost, of a script that answers blows and never takes its NPC out of the world")
{
	const Function away = Fn("Phase", { Ghost(true), Rest(), On("MoveTo", "self", "::nonevar", { "Safety" }) });
	const auto     shape = Of({ HIT, away });
	CHECK(shape.hides && !shape.jumps && !shape.partly && shape.Any());
	CHECK(!Of({ away }).Any());
	CHECK(!Of({ HIT, Fn("Phase", { Ghost(true), Ghost(false), On("MoveTo", "self") }) }).hides);  // a ghost no more
	CHECK(!Of({ HIT, Fn("Phase", { Ghost(true, "Friend"), On("MoveTo", "self") }) }).hides);
	const auto gone = Of({ HIT, Fn("Phase", { Ghost(true), On("Disable", "self"), On("MoveTo", "self") }), Fn("Back", { On("Enable", "self") }) });
	CHECK(!gone.hides && gone.partly);  // gone in one function, back in another: as it was
	for (const auto call : { Call::kMove, Call::kGhost }) {
		CHECK(Judge(shape, call, { .onOwn = true, .copy = true }) == Answer::kLeaveOut);
		CHECK(Judge(shape, call, { .onOwn = true }) == Answer::kMake);
		CHECK(Judge(shape, call, { .copy = true }) == Answer::kMake);  // another's
	}
	CHECK(Judge(shape, Call::kOut, { .onOwn = true, .copy = true }) == Answer::kMake);
	CHECK(Judge(shape, Call::kOut, { .onOwn = true }) == Answer::kMake);
}

TEST("bosses: a refuge is where he is moved out of sight by a script that moves him back in plain sight")
{
	const auto                     to = [](std::string a_where) { return On("MoveTo", "self", "::nonevar", { std::move(a_where) }); };
	const std::vector<std::string> refuge{ "::refuge_var" };
	const auto                     away = Fn("Away", { Ghost(true), to("::Refuge_var") });
	const auto                     back = Fn("Back", { Ghost(false), to("::Spot_var") });
	CHECK((Of({ HIT, away, back }).refuges == refuge));
	CHECK((Of({ HIT, Fn("Away", { Ghost(true), Set("local", "::Refuge_var"), Set("::temp0", "local"), to("::temp0") }), back }).refuges == refuge));
	CHECK((Of({ HIT, Fn("Phase", { Ghost(true), to("::Refuge_var"), Ghost(false), to("::Spot_var") }) }).refuges == refuge));
	CHECK((Of({ HIT, Fn("Away", { On("Disable", "self"), to("::Refuge_var"), On("Enable", "self") }), back }).refuges == refuge));
	CHECK((Of({ HIT, Fn("Away", { On("Disable", "self"), to("::Refuge_var"), On("Enable", "self"), to("::Spot_var") }) }).refuges == refuge));
	CHECK(Of({ HIT, away }).refuges.empty());                                             // he fights where he jumps to
	CHECK(Of({ HIT, Fn("Away", { Ghost(true), to("nowhere") }), back }).refuges.empty());  // no variable of the script's: not to be found
	CHECK(Of({ away, back }).refuges.empty());
}

TEST("bosses: one at his refuge waits as long as something can have him back, and no longer")
{
	CHECK(Patience({ .last = Last::kElsewhere, .fight = true, .toCome = true }) == MOVED_ON);  // our script has had him back already
	CHECK(!Patience({ .last = Last::kAtRefuge, .ghost = true, .fight = true }));               // his crew's wave goes on
	CHECK(!Patience({ .fight = true }));
	CHECK(!Patience({ .last = Last::kAtRefuge, .toCome = true }));  // the next area calls him
	CHECK(!Patience({ .toCome = true }));
	CHECK(Patience({ .last = Last::kAtRefuge }) == TOO_LONG);
	CHECK(Patience({ .ghost = true }) == TOO_LONG);
	CHECK(Patience({ .hides = true }) == TOO_LONG);  // loaded in the middle of a wave: his ghost is off then
	CHECK(Patience({}) == UNCALLED);  // a world where it happened before, or loaded so
}

TEST("bosses: whoever is brought out can be hit again, and is shown where our script hid him")
{
	CHECK((BroughtOut({ .last = Last::kElsewhere, .ghost = true }) == Back{ .unghost = true, .show = false }));  // a ghost by his last runner's word alone
	CHECK((BroughtOut({ .last = Last::kElsewhere }) == Back{ .unghost = false, .show = false }));
	CHECK((BroughtOut({ .last = Last::kAtRefuge, .ghost = true }) == Back{ .unghost = true, .show = true }));
	CHECK((BroughtOut({}) == Back{ .unghost = false, .show = true }));
}

TEST("bosses: his clock starts anew whenever what he waits for changes")
{
	const auto start = std::chrono::steady_clock::time_point{ 1h };
	Patient    one;
	CHECK(!one.Over(UNCALLED, start));
	CHECK(!one.Over(UNCALLED, start + 29s));
	CHECK(!one.Over(std::nullopt, start + 30s));  // a fight
	CHECK(!one.Over(UNCALLED, start + 31s));
	CHECK(!one.Over(UNCALLED, start + 60s));
	CHECK(one.Over(UNCALLED, start + 61s));
	CHECK(!one.Over(TOO_LONG, start + 62s));
	CHECK(one.Over(TOO_LONG, start + 62s + TOO_LONG));
	CHECK(!one.Over(std::nullopt, start + 24h));
}

TEST("bosses: the look goes on without a session, and only where our game runs him")
{
	const auto main = SourceTree::Read("src/main.cpp");
	const auto frame = main.find("void OnFrame()");
	CHECK(frame != std::string::npos && main.find("Bosses::Tend();", frame) != std::string::npos);
	const auto npcs = SourceTree::Read("src/game/NpcSync.cpp");
	CHECK(SourceTree::Read("src/game/NpcSyncOurs.cpp").find("(actor->IsInCombat() || Bosses::AtRefuge(actor.get()))") != std::string::npos);
	const auto runs = npcs.find("bool RunsHere(");
	CHECK(runs != std::string::npos && npcs.substr(runs, 400).find("owner != owners.end() && owner->second == ourId") != std::string::npos);
	const auto bosses = SourceTree::Read("src/game/Bosses.cpp");
	const auto look = bosses.find("void Look(");
	CHECK(look != std::string::npos && bosses.substr(look, bosses.find("\n\t\t}\n", look) - look).find("!NpcSync::RunsHere(a_actor)") != std::string::npos);
	const auto fight = bosses.find("bool OthersFight(");
	CHECK(fight != std::string::npos && bosses.find("other.get() == a_actor || other->IsPlayerRef()", fight) != std::string::npos);  // his own fight holds him no longer
	CHECK(bosses.find(".fight = OthersFight(a_actor)") != std::string::npos);
	CHECK(bosses.find("Look(actor, last, played);") != std::string::npos);  // no time passes in a menu
	const auto tend = bosses.find("void Tend()");
	CHECK(tend != std::string::npos && bosses.substr(tend, bosses.find("\n\t}\n", tend) - tend).find("active") == std::string::npos);
}

namespace
{
	Instruction Player() { return { .op = PexRead::kCallStatic, .args = { "Game", "GetPlayer", "::temp0" } }; }
	const Function CALL = Fn("Call", { On("Cast", "::Conjure_var", "::nonevar", { "self", "Point" }) });

	// One that calls helpers at the player's blow, with a_more done at a blow too.
	bool Calls(std::vector<Instruction> a_blow, Function a_call = CALL, std::vector<Function> a_more = {})
	{
		std::map<std::string, Script> all{ { "referencealias", { .name = "ReferenceAlias" } } };
		std::vector<Function>         functions{ { .name = "OnHit", .state = "Busy" }, { .name = "OnHit", .state = "Normal", .code = { On("GotoState", "self"), On("Judge", "self") } }, Fn("Judge", std::move(a_blow)), std::move(a_call) };
		functions.insert(functions.end(), a_more.begin(), a_more.end());
		all["boss"] = { .name = "Boss", .parent = "ReferenceAlias", .variables = { { "::Calling_var", "Scene" }, { "::Story_var", "Quest" } }, .functions = std::move(functions) };
		return ShapeOf("boss", [&](std::string_view a_n) -> const Script* { const auto it = all.find(PexRead::Lowered(a_n)); return it == all.end() ? nullptr : &it->second; }).calls;
	}
	const std::vector<Instruction> BLOW{ Player(), On("IsPlaying", "::Calling_var", "::temp1"), On("GetAVPercentage", "him", "::temp1", { "" }), On("Start", "::Calling_var") };
	std::vector<Instruction>       With(Instruction a_more)
	{
		auto out = BLOW;
		out.push_back(std::move(a_more));
		return out;
	}
	std::vector<Instruction> Without(std::size_t a_n)
	{
		auto out = BLOW;
		out.erase(out.begin() + static_cast<std::ptrdiff_t>(a_n));
		return out;
	}
}

TEST("bosses: one who calls helpers at the player's blow, as his health falls, is known by his script")
{
	CHECK(Calls(BLOW));
	CHECK(!Calls(Without(0)));  // whoever strikes: a friend's stand-in is heard as it is
	CHECK(!Calls(Without(2)));  // a chat at a blow
	CHECK(!Calls(Without(3)));
	CHECK(!Calls(BLOW, Fn("Call", {})));  // no spell of his
	CHECK(!Of({ HIT, Fn("Jump", JUMP) }).calls);
}

TEST("bosses: a friend's blow is given as the player's to no script that does anything else at one")
{
	CHECK(!Calls(With(On("SetStage", "::Story_var"))));
	CHECK(!Calls(With(On("Start", "::Story_var"))));  // a quest, no scene
	CHECK(!Calls(With(On("StartCombat", "him"))));
	CHECK(!Calls(With(On("SetStage", "self"))));
	CHECK(!Calls(With({ .op = PexRead::kPropSet, .args = { "Angry", "::Story_var", "" } })));
	CHECK(!Calls(With({ .op = PexRead::kPropGet, .args = { "Angry", "::Story_var", "::temp1" } })));
	CHECK(!Calls(With({ .op = PexRead::kCallStatic, .args = { "Game", "IncrementStat", "::nonevar" } })));
	CHECK(!Calls(With(On("Further", "self")), CALL, { Fn("Further", { On("SetStage", "::Story_var") }) }));  // nor in a function it calls
	CHECK(Calls(With(On("Further", "self")), CALL, { Fn("Further", {}) }));
	CHECK(!Calls(BLOW, CALL, { Fn("OnBeginState", { On("SetStage", "::Story_var") }) }));  // nor as its state changes
	CHECK(!Calls(BLOW, CALL, { Fn("OnEndState", { On("SetStage", "::Story_var") }) }));
}

TEST("bosses: a move made before its script was read is known once it is")
{
	BossRules::EarlyMoves<int> early;
	early.Note(1, "boss", 10);
	early.Note(1, "boss", 11);  // the last one counts
	early.Note(1, "other", 12);
	early.Note(2, "boss", 13);
	CHECK(early.Take(1, "boss") == 11);
	CHECK(!early.Take(1, "boss"));  // once: what he does later is noted at the time
	CHECK(early.Take(2, "boss") == 13);
	CHECK(early.Take(1, "other") == 12);
	for (std::uint32_t i = 0; i <= BossRules::EarlyMoves<int>::MOST; ++i) {
		early.Note(100 + i, "boss", static_cast<int>(i));
	}
	CHECK(!early.Take(100, "boss"));  // the oldest went
	CHECK(early.Take(101, "boss") == 1);
	early.Clear();
	CHECK(!early.Take(102, "boss"));

	const auto bosses = SourceTree::Read("src/game/Bosses.cpp");
	CHECK(bosses.find("!known || !known->refuges.empty()") != std::string::npos);
	CHECK(bosses.find("refuged.try_emplace(actor->GetFormID(), moved.value_or(RE::ObjectRefHandle{}));") != std::string::npos);
	const auto forget = bosses.find("void ForgetWorld()");
	CHECK(forget != std::string::npos && bosses.substr(forget, bosses.find("\n\t}\n", forget) - forget).find("early.Clear();") != std::string::npos);
}

TEST("bosses: a friend's blow is given as the player's where he is run, and to that script alone")
{
	const auto bosses = SourceTree::Read("src/game/Bosses.cpp");
	const auto from = bosses.find("void Struck(RE::Actor* a_actor)");
	CHECK(from != std::string::npos);
	const auto body = bosses.substr(from, bosses.find("\n\t}\n", from) - from);
	CHECK(body.find("!NpcSync::RunsHere(a_actor)") != std::string::npos);
	CHECK(body.find("!known->calls") != std::string::npos);
	CHECK(body.find("DispatchMethodCall2(script->GetHandle(), RE::BSFixedString{ type.c_str() }, \"OnHit\"") != std::string::npos);
	CHECK(SourceTree::Read("src/game/NpcSyncHealth.cpp").find("if (HitWordRules::IsStrike(hit.flags, actor->IsGhost()) && !actor->IsDead()) {") != std::string::npos);
}

TEST("bosses: a script on a quest's alias does it to whoever is in the alias")
{
	const auto get = On("GetActorRef", "self", "::temp0");
	CHECK(Of({ HIT, Fn("Jump", { get, On("Disable", "::temp0"), get, On("MoveTo", "::temp0"), get, On("Enable", "::temp0") }) }, "ReferenceAlias").jumps);
	CHECK(!Of({ HIT, Fn("Jump", { get, On("Disable", "::temp0"), get, On("MoveTo", "::temp0"), Set("::temp0", "Friend"), On("Enable", "::temp0") }) }, "ReferenceAlias").jumps);
}

TEST("bosses: doubles are placed by a script that answers blows, and kept in its own variables")
{
	const auto shape = Of({ HIT, Fn("Split", DOUBLE) });
	CHECK((shape.places && shape.bases == std::vector<std::string>{ "::base_var" } && shape.waits.empty()));
	CHECK((!Of({ Fn("Split", DOUBLE) }).places));  // an ambush
	const auto loose = Of({ HIT, Fn("Split", { DOUBLE[0], Set("local", "::temp1") }) });
	CHECK(!loose.places && loose.partly);
}

TEST("bosses: a wait that only a double ends is known, and only while one of them is none")
{
	const std::vector<Instruction> wait{ On("IsDisabled", "::Double_var", "::temp0"), Not("::temp0", "::temp0"), Unless("::temp0", 3), Rest(), Go(-4), On("SetStage", "Quest") };
	const auto                     shape = Of({ HIT, Fn("Split", DOUBLE), Fn("OnDeath", wait) });
	CHECK((shape.waits == std::vector<Wait>{ { "ondeath", { "::double_var" } } }));
	CHECK(StuckIn(shape, "OnDeath", [](const std::string& a_v) { return a_v == "::double_var"; }) != nullptr);
	CHECK(StuckIn(shape, "OnDeath", [](const std::string&) { return false; }) == nullptr);
	CHECK(StuckIn(shape, "Split", [](const std::string&) { return true; }) == nullptr);
	// one its own clock or its quest ends too goes on by itself
	const std::vector<Instruction> clock{ Unless("fighting", 6), On("IsDead", "::Double_var", "::temp0"), Unless("::temp0", 2), On("Split", "self"), Rest(), Go(-5), On("SetStage", "Quest") };
	CHECK(Of({ HIT, Fn("Split", DOUBLE), Fn("OnUpdate", clock) }).waits.empty());
}

TEST("bosses: where he is a copy the jump and the doubles are left out, where he is run they are made and told")
{
	const Shape both{ .jumps = true, .places = true };
	for (const auto call : { Call::kOut, Call::kMove, Call::kGhost, Call::kPlace }) {
		CHECK(Judge(both, call, { .onOwn = true, .copy = true }) == Answer::kLeaveOut);
		CHECK(Judge({ .partly = true }, call, { .onOwn = true, .copy = true }) == Answer::kMake);
		CHECK(Judge(both, call, { .onOwn = true }) == (call == Call::kOut ? Answer::kTell : Answer::kMake));
	}
	CHECK(Judge(both, Call::kPlace, { .copy = true }) == Answer::kLeaveOut);  // beside a mark
	CHECK(Judge(both, Call::kOut, { .copy = true }) == Answer::kMake);        // a double's, a door's
	CHECK(Judge(both, Call::kOut, { .onOwn = true, .copy = true, .ending = true }) == Answer::kMake);
	CHECK(Judge(both, Call::kOut, { .onOwn = true, .ending = true }) == Answer::kMake);
	CHECK(IsEnding("ondying") && IsEnding("OnDeath") && !IsEnding("OnUpdate"));
}

TEST("bosses: a runner that changes or crashes in the middle of a jump leaves him out of no game's world")
{
	const Shape shape{ .jumps = true };
	struct Game
	{
		bool copy = false, disabled = false;
	};
	// the call that puts him back is not one the rule can leave out, so a script always makes it
	const auto step = [&](Game& a_game, int a_step) {
		if (a_step == 0 && Judge(shape, Call::kOut, { .onOwn = true, .copy = a_game.copy }) != Answer::kLeaveOut) {
			a_game.disabled = true;
		} else if (a_step == 2) {
			a_game.disabled = false;
		}
	};
	for (int change = 0; change <= 3; ++change) {
		Game ours{}, theirs{ .copy = true };
		for (int n = 0; n < 3; ++n) {
			if (n == change) {
				std::swap(ours.copy, theirs.copy);
			}
			step(ours, n);
			step(theirs, n);
			CHECK(n == 2 || !theirs.disabled || change == 0);
		}
		CHECK(!ours.disabled && !theirs.disabled);
		Game crashed{}, left{ .copy = true };  // ours is gone for good: the other's was never out of its world
		step(crashed, 0);
		step(left, 0);
		CHECK(crashed.disabled && !left.disabled);
	}
}

TEST("bosses: a jump is held from the call on, told while he is gone, and let go of when it lasts too long")
{
	using ChangeRules::Taken;
	using Do = Taken::Do;
	Taken jump{ 10s, true };
	CHECK(jump.Look({}, 10s) == Do::kNothing);  // called, not gone yet
	CHECK(jump.Look({ .disabled = true }, 11s) == Do::kSay);
	CHECK(jump.Look({ .disabled = true }, 12s) == Do::kNothing);
	CHECK(jump.Look({}, 14s) == Do::kEnd);
	CHECK(jump.Look({ .drawn = true }, 15s) == Do::kLeave);
	Taken never{ 0s, true };
	CHECK(never.Look({}, Taken::GONE_BY + 1s) == Do::kLeave);
	Taken stays{ 0s, true };
	CHECK(stays.Look({ .disabled = true }, 1s) == Do::kSay);
	CHECK(stays.Look({ .disabled = true }, Taken::JUMP_LASTS) == Do::kNothing);
	CHECK(stays.Look({ .disabled = true }, Taken::JUMP_LASTS + 1s) == Do::kLost);
	Taken handed{ 0s, true };
	CHECK(handed.Look({ .disabled = true }, 1s) == Do::kSay);
	CHECK(handed.Look({ .ours = false, .disabled = true }, 2s) == Do::kLost);
	Taken effect{ 0s };  // an effect's is as it was
	CHECK(effect.Look({ .disabled = true }, 1s) == Do::kNothing);
}

TEST("bosses: a double its maker left behind goes, another made NPC stays")
{
	using MadeRules::LetGo;
	CHECK(MadeRules::OnLetGo({ .placed = true, .known = true, .there = true }) == LetGo::kAdopt);
	CHECK(MadeRules::OnLetGo({ .placed = true, .known = true, .there = true, .doubled = true }) == LetGo::kTakeAway);
	CHECK(MadeRules::OnLetGo({ .placed = false, .twin = true, .known = true, .there = true, .doubled = true }) == LetGo::kUnpair);  // our own NPC is never taken away
}

TEST("bosses: a spare double ages as the game is played, not in a menu")
{
	using BossRules::Aged;
	CHECK(Aged(4s, 16ms, false) == 4016ms);
	CHECK(Aged(4s, 16ms, true) == 4s);  // BREAK: a menu kept open outlived the spare, and its script waited for ever
	CHECK(Aged(4s, 1h, false) == 5s);
}

TEST("bosses: the game's side asks only of what takes him away, before anything else is asked")
{
	const auto keeps = SourceTree::Read("src/game/Keeps.cpp");
	const auto at = keeps.find("std::optional<BossRules::Call> BossCall");
	const auto body = at == std::string::npos ? std::string{} : keeps.substr(at, keeps.find("bool Judge(", at) - at);
	CHECK(body.find("kDisable") != std::string::npos && body.find("kEnable") == std::string::npos);
	CHECK(body.find("on.IsBool() && on.GetBool()") != std::string::npos);
	const auto bosses = SourceTree::Read("src/game/Bosses.cpp");
	CHECK(bosses.find("BossRules::Aged(one.age, now - sparesSeen, ui && ui->GameIsPaused())") != std::string::npos);
	const auto pex = SourceTree::Read("src/game/PexRead.h");
	CHECK(pex.find("*a_truth = truth != 0 ? 1 : 0;") != std::string::npos);
	const auto npcs = SourceTree::Read("src/game/NpcSyncOurs.cpp");
	CHECK(SourceTree::Read("src/game/NpcSyncCopies.cpp").find(".doubled = there && Bosses::IsDouble(") != std::string::npos);
	CHECK(npcs.find("Fights::Led(actor.get()) || Bosses::Shaped(actor.get())") != std::string::npos);
}
