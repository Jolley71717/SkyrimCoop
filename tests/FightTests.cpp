#include "Test.h"

#include "SourceTree.h"
#include "game/FightRules.h"
#include "game/NpcRules.h"

#include <algorithm>
#include <string>

// What the scripts here hear of an NPC's fight, and which game's scripts lead a boss (src/game/FightRules.h).

namespace
{
	using namespace FightRules;
	constexpr std::uint32_t BOSS = 0x02003BA7;

	const auto Runs = [](Whose a_whose) { return [a_whose](std::uint32_t) { return a_whose; }; };
	const auto Fights = [](bool a_fights) { return [a_fights](std::uint32_t) { return a_fights; }; };
	const auto Stands = [](bool a_stands) { return [a_stands](std::uint32_t) { return a_stands; }; };

	std::string Packed(std::string a_text)
	{
		std::erase_if(a_text, [](unsigned char a_c) { return a_c == ' ' || a_c == '\t' || a_c == '\n' || a_c == '\r'; });
		return a_text;
	}
}

TEST("fights: an enemy of the players who begins on a friend fights the player for the scripts of the game that runs it")
{
	CHECK(TargetOf(true, true, true, false) == Target::kPlayer);
	CHECK(TargetOf(true, false, true, false) == Target::kAsIs);   // anybody else is named as the engine does
	CHECK(TargetOf(true, true, false, false) == Target::kAsIs);   // a guard, a follower, one after a friend for a crime
	CHECK(TargetOf(false, true, true, false) == Target::kAsIs);   // an end names nobody
	CHECK(TargetOf(true, true, true, true) == Target::kAsIs);     // its runner's scripts are the ones that hear it
}

TEST("fights: a script leads its NPC when it hears of the fight, of the blows and has a clock of its own")
{
	Listens boss{ .fight = true };
	boss |= Listens{ .hit = true, .update = true };  // in another state of it, or a parent's
	CHECK(Leads(boss));
	CHECK(!Leads({ .fight = true, .hit = true }));     // an ambush: sets a stage as the fight begins
	CHECK(!Leads({ .fight = true, .update = true }));
	CHECK(!Leads({ .hit = true, .update = true }));
}

TEST("fights: a boss two games put in a fight is led by the script of the one that runs him")
{
	const auto t = Clock::now();
	Book       runner;
	Book       friends;
	CHECK(runner.Heard(BOSS, true, true, false, t) == Do::kHold);  // nobody runs him yet, in either
	CHECK(friends.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(runner.Due(Runs(Whose::kNobody), Fights(true), Stands(true), t + 1s).empty());
	CHECK(runner.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 1s) == std::vector<std::uint32_t>{ BOSS });
	CHECK(friends.Due(Runs(Whose::kOther), Fights(true), Stands(true), t + 60s).empty());
	CHECK(friends.Owed(BOSS));
	// Told once, and what comes after goes straight on.
	CHECK(runner.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 2s).empty());
	CHECK(runner.Heard(BOSS, true, true, false, t + 3s) == Do::kPass);
	CHECK(runner.Heard(BOSS, false, true, false, t + 4s) == Do::kPass);
	// Its end is not heard where its beginning was not.
	CHECK(friends.Heard(BOSS, false, true, true, t + 4s) == Do::kHold);
	CHECK(!friends.Owed(BOSS));
}

TEST("fights: the runner left: the next game's script takes the boss up, and only while he fights")
{
	const auto t = Clock::now();
	Book       book;
	CHECK(book.Heard(BOSS, true, true, true, t) == Do::kHold);
	CHECK(book.Due(Runs(Whose::kOther), Fights(true), Stands(true), t + 30s).empty());
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 31s).size() == 1);
	Book over;
	CHECK(over.Heard(BOSS, true, true, true, t) == Do::kHold);
	CHECK(over.Due(Runs(Whose::kOther), Fights(false), Stands(true), t + 5s).empty());
	CHECK(over.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 6s).empty());
	// One no game ever takes is not left without its script.
	Book nobodys;
	CHECK(nobodys.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(nobodys.Due(Runs(Whose::kNobody), Fights(true), Stands(true), t + UNRUN_FOR).size() == 1);
}

TEST("fights: a boss put in his fight far from our player has his script begin as he stands here, once it is known who runs him")
{
	const auto t = Clock::now();
	Book       book;
	CHECK(book.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(book.Due(Runs(Whose::kNobody), Fights(true), Stands(false), t + UNRUN_FOR).empty());
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(false), t + 60s).empty());
	CHECK(book.Owed(BOSS));
	CHECK(book.Due(Runs(Whose::kNobody), Fights(true), Stands(true), t + 61s).empty());  // he came a moment ago: a friend may run him
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 62s) == std::vector<std::uint32_t>{ BOSS });
}
TEST("fights: a session that ends while a boss far away is still to be told: he is told as he stands here, played alone")
{
	const auto t = Clock::now();
	Book       book;
	CHECK(book.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(false), t + 1s).empty());  // BREAK: the session's last look told him wherever he was
	book.Left();
	CHECK(book.Owed(BOSS));  // BREAK: and forgot the rest
	CHECK(book.Heard(BOSS, true, true, false, t + 2s) == Do::kHold);
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(false), t + 1h).empty());
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 2h) == std::vector<std::uint32_t>{ BOSS });
	CHECK(book.Count() == 0);
	Book over;
	CHECK(over.Heard(BOSS, true, true, false, t) == Do::kHold);
	over.Left();
	CHECK(over.Due(Runs(Whose::kUs), Fights(false), Stands(false), t + 1s).empty());
	CHECK(over.Count() == 0);  // he fights no more
}

TEST("fights: a save made while a boss is still to be told keeps that, and waits for his fight to begin again")
{
	const auto t = Clock::now();
	Book       book;
	CHECK(book.Waiting().empty());
	CHECK(book.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(book.Waiting() == std::vector<std::uint32_t>{ BOSS });

	Book load;
	load.Loaded(BOSS, t);
	CHECK(load.Due(Runs(Whose::kUs), Fights(false), Stands(false), t + 1h).empty());
	CHECK(load.Owed(BOSS));
	CHECK(load.Due(Runs(Whose::kUs), Fights(false), Stands(true), t + 1h + 5s).empty());  // he has only just come
	CHECK(load.Heard(BOSS, true, true, false, t + 1h + 6s) == Do::kHold);
	CHECK(load.Due(Runs(Whose::kUs), Fights(true), Stands(true), t + 1h + 6s).size() == 1);

	Book none;
	none.Loaded(BOSS, t);
	CHECK(none.Due(Runs(Whose::kUs), Fights(false), Stands(true), t + LOADED_FOR).empty());
	CHECK(none.Count() == 0);  // he stands there and fights nobody: his next fight is told as ever
}

TEST("fights: whoever else a boss's script moves is run where the script leads him, while he fights")
{
	constexpr std::uint32_t QUEST = 0x02007C25;
	const auto              t = Clock::now();
	Book                    book;
	CHECK(book.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(!book.LeadsNow(QUEST, Fights(true)));
	CHECK(book.Due(Runs(Whose::kUs), Fights(true), Stands(true), t).size() == 1);
	book.Leads(BOSS, QUEST);
	CHECK(book.LeadsNow(QUEST, Fights(true)));
	CHECK(!book.LeadsNow(QUEST, Fights(false)));
	CHECK(!book.LeadsNow(QUEST + 1, Fights(true)));
	CHECK(book.Heard(BOSS, false, true, false, t) == Do::kPass);
	CHECK(!book.LeadsNow(QUEST, Fights(true)));
}

TEST("fights: a boss left in his other body gets this game's script, once, and only where no game leads him")
{
	constexpr std::uint32_t QUEST = 0x02007C25;
	constexpr std::uint32_t BODY = 0x0200EC1B;
	const auto              t = Clock::now();
	// The runner left while he was in that body, and his script's own one is not in a fight here.
	Book left;
	left.BodyFights(BODY, QUEST);
	CHECK(left.Owed(BODY));  // so our player's fight leaves it to its runner, its weapon out or not
	CHECK(left.DueBodies(Runs(Whose::kOther), Fights(true), t + 60s).empty());
	CHECK(left.Owed(BODY));
	CHECK(left.DueBodies(Runs(Whose::kNobody), Fights(true), t + 61s).empty());
	CHECK(left.DueBodies(Runs(Whose::kUs), Fights(true), t + 62s).empty());  // another game's script may ask for him yet
	CHECK(left.DueBodies(Runs(Whose::kOther), Fights(true), t + 63s).empty());
	CHECK(left.DueBodies(Runs(Whose::kUs), Fights(true), t + 73s).empty());  // counted anew
	CHECK(left.DueBodies(Runs(Whose::kUs), Fights(true), t + 73s + BODY_FOR) == std::vector<std::uint32_t>{ BODY });
	CHECK(!left.Owed(BODY));
	CHECK(left.LeadsNow(QUEST, Fights(true)));  // so his first body is asked for too
	CHECK(left.DueBodies(Runs(Whose::kUs), Fights(true), t + 99s).empty());
	// The session is over: at once.
	Book alone;
	alone.BodyFights(BODY, QUEST);
	CHECK(alone.DueBodies(Runs(Whose::kUs), Fights(true), t, Clock::duration::zero()).size() == 1);
	// His script began here by its own body: not told again, but that body's fight counts as his.
	Book begun;
	CHECK(begun.Heard(BOSS, true, true, false, t) == Do::kHold);
	CHECK(begun.Due(Runs(Whose::kUs), Fights(true), Stands(true), t).size() == 1);
	begun.Leads(BOSS, QUEST);
	begun.BodyFights(BODY, QUEST);
	CHECK(begun.DueBodies(Runs(Whose::kUs), Fights(true), t).empty());
	CHECK(begun.LeadsNow(QUEST, [](std::uint32_t a_id) { return a_id == BODY; }));
	Book over;
	over.BodyFights(BODY, QUEST);
	CHECK(over.DueBodies(Runs(Whose::kUs), Fights(false), t).empty());
	CHECK(over.Bodies() == 0);
}

TEST("fights: another body of a boss is the same one in the same place, not whom he calls")
{
	CHECK(OtherBody(false, true, true, true));
	CHECK(!OtherBody(true, true, true, true));
	CHECK(!OtherBody(false, false, false, true));  // Miraak's dragon
	CHECK(!OtherBody(false, true, true, false));   // Harkon himself, in his hall
}

TEST("fights: everybody else's fights are told as ever, a copy's too")
{
	Book book;
	CHECK(book.Heard(BOSS, true, false, true, Clock::now()) == Do::kPass);
	CHECK(book.Heard(BOSS, false, false, true, Clock::now()) == Do::kPass);
	CHECK(book.Heard(BOSS, false, true, false, Clock::now()) == Do::kPass);  // begun before the session
	CHECK(book.Count() == 0);
}

TEST("fights: a boss led by a script stays with his runner while he fights, whoever strikes him")
{
	using namespace NpcRules;
	const auto t = std::chrono::steady_clock::now();
	Facts      boss{ .owner = Owner::kOther, .ours = 100.0f, .nearestFriend = 100.0f, .fighting = true };
	CHECK(Decide(boss, t) == Ask::kFight);  // anybody else: the fighter's
	boss.ledThere = StaysInFight(true, true);
	CHECK(Decide(boss, t) == Ask::kNone);
	boss.ledThere = StaysInFight(true, false);  // our talk with him before it counts as a fight too: his talk is ours
	CHECK(Decide(boss, t) == Ask::kFight);
	boss.ledThere = true;
	boss.owner = Owner::kNobody;  // the runner left
	boss.unownedSince = t;
	CHECK(Decide(boss, t) == Ask::kFight);
}

TEST("fights: a blow takes nothing of an NPC nothing may hurt in its runner's game")
{
	CHECK(!BlowLands(true, false));
	CHECK(BlowLands(false, false));
	CHECK(BlowLands(true, true));  // a script's kill has its own rule
}

TEST("fights: the game's side asks these rules where it has to")
{
	const auto root = SourceTree::Root();
	if (!root) {
		return;
	}
	const auto npcs = Packed(SourceTree::Read(*root / "src/game/NpcSyncOurs.cpp"));
	const auto healths = Packed(SourceTree::Read(*root / "src/game/NpcSyncHealth.cpp"));
	const auto kills = Packed(SourceTree::Read(*root / "src/game/NpcSyncKills.cpp"));
	const auto session = Packed(SourceTree::Read(*root / "src/net/Session.cpp"));
	const auto start = Packed(SourceTree::Read(*root / "src/main.cpp"));
	const auto has = [](const std::string& a_in, std::string_view a_what) { return a_in.find(a_what) != std::string::npos; };
	CHECK(has(npcs, "facts.ledThere=facts.fighting&&!ledHere&&facts.owner==NpcRules::Owner::kOther&&FightRules::StaysInFight("));
	CHECK(has(npcs, "||ledHere;"));
	CHECK(has(healths, "FightRules::BlowLands(NativeRefusesKill(actor.get()),script)"));
	// A kill by the session's word ends what holds the copy's death back first, so its killer stays named.
	CHECK(has(healths, "EndDeferredKill(actor.get());ActionLog::Did(\"kill\",actor);KillAsSaid(actor.get(),by);"));
	CHECK(has(npcs, "EndDeferredKill(actor.get());if(tries%2==1){"));
	CHECK(has(kills, "middleHigh->unk2F8=1;"));  // no kill in our own player's name
	CHECK(has(kills, "end(a_actor,CopyHealth::SCRIPTS_HOLD);"));
	CHECK(session.find("NpcSync::Frame(") < session.find("Fights::Frame()"));
	CHECK(has(session, "Fights::Clear();"));
	const auto fights = Packed(SourceTree::Read(*root / "src/game/Fights.cpp"));
	CHECK(has(fights, "book.BodyFights(id,other.quest->GetFormID());"));
	CHECK(has(fights, "other.alias->ForceRefTo(actor);"));
	CHECK(has(fights, "due=book.Due(whose,InFight,Stands,now);"));
	CHECK(has(fights, "(session||waits.load(std::memory_order_relaxed))"));
	CHECK(has(fights, "TellDue(true);}std::scoped_lockl{lock};book.Left();"));
	CHECK(has(start, "Fights::Install();"));
	CHECK(has(start, "Fights::Alone();"));
	CHECK(has(start, "Fights::WriteCoSave(a_intf);"));
	CHECK(has(start, "Fights::ReadCoSave(a_intf,version,length);"));
	const auto first = start.find("Fights::ForgetWorld();");
	CHECK(first != std::string::npos);
	CHECK(start.find("Fights::ForgetWorld();", first + 1) != std::string::npos);  // a load, and a new game
}
