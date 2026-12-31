#include "Test.h"

#include "SourceTree.h"
#include "game/HitWordRules.h"

#include <algorithm>
#include <string>

// A friend's blow is heard by the scripts of the game that runs the NPC, once (src/game/HitWordRules.h).

namespace
{
	using namespace HitWordRules;
	constexpr std::uint32_t NPC = 0x000AB6FF;
	constexpr std::uint32_t OTHER = 0x000A6842;
	constexpr std::uint32_t FRIEND = 0xFF000801;
	constexpr std::uint32_t THIRD = 0xFF000802;
	const Blow              BLOW{ NPC, FRIEND, Protocol::kHitPower };
}

TEST("hit words: a friend's blow no swing here made is told, once, as it was")
{
	const auto t = Clock::now();
	Book       book;
	book.Landed(BLOW, t);
	CHECK(book.Due(t + 500ms).empty());  // their stand-in may still strike
	CHECK(book.Due(t + TOGETHER) == std::vector<Blow>{ BLOW });
	CHECK(book.Due(t + 10s).empty());
}

TEST("hit words: a blow the engine reported here itself is never told again, whichever came first")
{
	const auto t = Clock::now();
	Book       after;
	after.Landed(BLOW, t);
	after.Reported(NPC, FRIEND, true, t + 150ms);
	CHECK(after.Due(t + 10s).empty());
	Book before;
	before.Reported(NPC, FRIEND, true, t);
	before.Landed(BLOW, t + 150ms);
	CHECK(before.Due(t + 10s).empty());
}

TEST("hit words: of two quick blows of which one was reported, the other is told")
{
	const auto t = Clock::now();
	Book       book;
	book.Landed(BLOW, t);
	book.Landed(BLOW, t + 300ms);
	book.Reported(NPC, FRIEND, true, t + 400ms);
	CHECK(book.Due(t + 10s).size() == 1);
	// ... and one report counts for one blow, the first word being here already or not
	Book early;
	early.Reported(NPC, FRIEND, true, t);
	early.Landed(BLOW, t + 100ms);
	early.Landed(BLOW, t + 400ms);
	CHECK(early.Due(t + 10s).size() == 1);
}

TEST("hit words: two reports of one swing, and one of what is on the blade, are no second blow")
{
	const auto t = Clock::now();
	Book       book;
	book.Landed(BLOW, t);
	book.Reported(NPC, FRIEND, true, t + 100ms);
	book.Reported(NPC, FRIEND, true, t + 110ms);
	book.Reported(NPC, FRIEND, false, t + 200ms);  // the enchantment's
	book.Landed(BLOW, t + 400ms);
	CHECK(book.Due(t + 10s).size() == 1);
}

TEST("hit words: another's swing, a swing at another and an old one say nothing of the blow")
{
	const auto t = Clock::now();
	Book       book;
	book.Reported(NPC, FRIEND, true, t - 5s);
	book.Landed(BLOW, t);
	book.Reported(NPC, THIRD, true, t + 100ms);
	book.Reported(OTHER, FRIEND, true, t + 200ms);
	CHECK(book.Due(t + 10s) == std::vector<Blow>{ BLOW });
	book.Landed(BLOW, t + 11s);
	book.Clear();
	CHECK(book.Due(t + 20s).empty());
}

TEST("hit words: magic, a script's kill, a kill move and a blow through a ghost are no blows to tell")
{
	CHECK(IsBlow(0, false));
	CHECK(IsBlow(Protocol::kHitPower | Protocol::kHitSneak | Protocol::kHitBash | Protocol::kHitKilling, false));
	CHECK(!IsBlow(Protocol::kHitSpell, false));
	CHECK(!IsBlow(Protocol::kHitScript | Protocol::kHitKilling, false));
	CHECK(!IsBlow(Protocol::kHitKillMove | Protocol::kHitKilling, false));
	CHECK(!IsBlow(0, true));
	CHECK(IsStrike(0, false));
	CHECK(IsStrike(Protocol::kHitSpell, false));  // a mage's too
	CHECK(!IsStrike(Protocol::kHitScript, false));
	CHECK(!IsStrike(Protocol::kHitKillMove, false));
	CHECK(!IsStrike(0, true));
}

TEST("hit words: a moment later the dead are told nothing, nor one another game runs by now")
{
	CHECK(StillTold(false, false));
	CHECK(!StillTold(true, false));
	CHECK(!StillTold(false, true));
	CHECK(SourceTree::Read("src/game/HitWord.cpp").find("HitWordRules::StillTold(npc->IsDead(), NpcSync::OthersCopy(npc))") != std::string::npos);
}

TEST("hit words: the blow that kills is told before it does, magic too, and no kill that is no blow")
{
	CHECK(ToldAsItKills(Protocol::kHitKilling, false));
	CHECK(ToldAsItKills(Protocol::kHitKilling | Protocol::kHitPower, false));
	CHECK(ToldAsItKills(Protocol::kHitKilling | Protocol::kHitSpell, false));
	CHECK(!ToldAsItKills(Protocol::kHitKilling | Protocol::kHitScript, false));
	CHECK(!ToldAsItKills(Protocol::kHitKilling | Protocol::kHitKillMove, false));
	CHECK(!ToldAsItKills(Protocol::kHitKilling, true));
	const auto npcs = SourceTree::Read("src/game/NpcSyncHealth.cpp");
	const auto hits = npcs.find("void Hits(const Protocol::NpcHits& a_msg)");
	const auto told = npcs.find("HitWord::Kills(actor.get(), by, hit.flags);", hits);
	const auto kill = npcs.find("actor->KillImpl(theirs ? by : nullptr, damage, true, false);", hits);
	CHECK(hits != std::string::npos && told != std::string::npos && kill != std::string::npos && told < kill);
	const auto once = npcs.find("if (!told) {", kill);  // left alive by it, his scripts do not hear of it twice
	const auto landed = npcs.find("HitWord::Landed(actor.get(), by, hit.flags);", hits);
	CHECK(npcs.find("told = HitWord::Kills(", hits) != std::string::npos && once != std::string::npos && landed != std::string::npos && once < landed && landed - once < 120);
	const auto word = SourceTree::Read("src/game/HitWord.cpp");
	const auto kills = word.find("bool Kills(RE::Actor* a_npc");
	CHECK(kills != std::string::npos && word.find("Give(a_npc, a_attacker, a_flags);", kills) != std::string::npos);
}

TEST("hit words: the game's side notes a friend's blow where it took effect, and tells the script machine alone")
{
	const auto npcs = SourceTree::Read("src/game/NpcSyncHealth.cpp");
	const auto word = SourceTree::Read("src/game/HitWord.cpp");
	const auto hits = npcs.find("void Hits(const Protocol::NpcHits& a_msg)");
	const auto taken = npcs.find("DamageHealth(actor.get(), damage);", hits);
	const auto noted = npcs.find("HitWord::Landed(actor.get(), by, hit.flags);", hits);
	CHECK(hits != std::string::npos && taken != std::string::npos && noted != std::string::npos && taken < noted);
	CHECK(word.find("static_cast<RE::BSTEventSink<RE::TESHitEvent>*>(vm)->ProcessEvent") != std::string::npos);
	CHECK(word.find("SendEvent") == std::string::npos);
	const auto session = SourceTree::Read("src/net/Session.cpp");
	CHECK(session.find("HitWord::Started()") != std::string::npos && session.find("HitWord::Frame()") != std::string::npos && session.find("HitWord::Clear()") != std::string::npos);
	const auto main = SourceTree::Read("src/main.cpp");
	std::size_t loads = 0, words = 0;
	for (auto at = main.find("Fights::ForgetWorld();"); at != std::string::npos; at = main.find("Fights::ForgetWorld();", at + 1)) {
		++loads;
	}
	for (auto at = main.find("HitWord::ForgetWorld();"); at != std::string::npos; at = main.find("HitWord::ForgetWorld();", at + 1)) {
		++words;
	}
	CHECK(loads == words && words != 0);  // a load leaves none of the old world's blows, and the word goes on
}
