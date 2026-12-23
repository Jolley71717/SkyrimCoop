#include "Test.h"

#include "SourceTree.h"

#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>

// The calls that put the rules of a friend's NPC shown by a copy (src/game/NpcRules.h, "One of ours that is elsewhere") to work:
// code that only runs in the game, so it is checked where it is written. Each rule has its own test in NpcTests.cpp; this says
// that the game's side asks it, in the function that has to.

namespace
{
	// The body of the function whose definition begins with a_head, blanks left out; an exception when there is not exactly one.
	std::string Body(std::string_view a_code, std::string_view a_head)
	{
		std::string found;
		int         times = 0;
		for (auto at = a_code.find(a_head); at != std::string_view::npos; at = a_code.find(a_head, at + 1)) {
			const auto open = a_code.find_first_of(";{", at + a_head.size());
			if (open == std::string_view::npos || a_code[open] == ';') {
				continue;  // declared only
			}
			++times;
			int depth = 0;
			for (auto i = open; i < a_code.size(); ++i) {
				depth += a_code[i] == '{' ? 1 : a_code[i] == '}' ? -1 : 0;
				if (std::isspace(static_cast<unsigned char>(a_code[i])) == 0) {
					found += a_code[i];
				}
				if (depth == 0) {
					break;
				}
			}
		}
		if (times != 1) {
			throw std::runtime_error(std::to_string(times) + " of " + std::string{ a_head });
		}
		return found;
	}

	struct Call
	{
		std::string_view in;    // the function, as its definition begins
		std::string_view what;  // what stands in it, without blanks
	};
	constexpr Call CALLS[]{
		{ "NpcRules::OursRead ReadOurs(", ".attached=on&&cell->IsAttached()" },
		{ "NpcRules::OursRead ReadOurs(", ".attaching=on&&cell->cellState==RE::TESObjectCELL::CellState::kAttaching" },
		{ "NpcRules::OursRead ReadOurs(", ".overHere=on&&!cell->IsAttached()&&OverHere(a_actor,cell)" },
		{ "NpcRules::Held HeldHere(", ".followsUs=FollowsUs(a_actor,a_player)" },
		{ "NpcRules::Held HeldHere(", ".runHere=owner!=owners.end()&&owner->second==ourId" },
		{ "NpcRules::Held HeldHere(", ".fighting=FoughtLately(key.id,a_now)" },
		{ "NpcRules::Held HeldHere(", ".ridden=RiddenByOf(a_actor,a_player)==RiddenBy::kOurs" },
		{ "NpcRules::Held HeldHere(", "Pairs::Held(a_actor)" },
		{ "NpcRules::Held HeldHere(", "crash.Active()" },
		{ "void Scan(", "HereToRun(read,holds)){constautobefore" },
		{ "void Scan(", "HereToRun(read,holds)){continue;" },
		{ "void Scan(", "holds.deathOwed=deathOwed=leftBehind.Owes(" },
		{ "void KillHook(", "NoteKill(a_this,a_attacker,killingOnWord||move!=PairRules::Whose::kNone);" },
		{ "void Scan(", "LastKill(id)" },
		{ "void Scan(", "friendRuns=owner!=owners.end()&&owner->second!=ourId;" },
		{ "void NoteKill(", "kill.ours=!killingOnWord&&player&&(a_attacker==player||" },
		{ "void NoteKill(", "kill.noBlow=!a_word&&NoBlowBefore(a_this);" },
		{ "bool NoBlowBefore(", "returnstd::isfinite(health)&&health>0.0f&&!a_this->IsInKillMove();" },
		// Nobody's kill is noted before a placed copy's kill, which returns.
		{ "void KillHook(", "nobodys.Add(a_this->GetFormID(),Clock::now());}}if(a_this&&placedCopyIds.Contains(a_this->GetFormID())" },
		// What a script's kill still owes goes from one actor that shows the NPC to the next.
		{ "void TakeAwaySpawn(", "held.Away(a_copy.actorId,{a_key.id,a_key.spawner});}CopyHealth::IdGone(a_copy.actorId," },
		{ "void Scan(", "npc.deathOwed=deathOwed;" },
		{ "void Scan(", "leftBehind.ScanDone();" },
		{ "void SendClaims(", "NpcRules::SaysDeath(owner!=owners.end(),npc.aliveUnrun,sessionDead.contains(key),npc.deathOwed)" },
		{ "void TendCopies(", "autoread=ReadOurs(found);" },
		{ "void TendCopies(", "ours=NpcRules::OursHere(read);if(scriptsHooked&&othersRun&&!ours.dead&&Followers::Apart(key.id)){" },
		{ "void TendCopies(", "constautoby=NpcRules::WhoShows(ours,keepBody,othersRun&&Changes::Told(key));" },
		{ "void TendCopyHealth(", "if(!one.key.IsSpawn()){copy.ShownBy(one.id);}" },
		{ "void KillHook(", "KillPlaced(a_this,a_attacker," },
		{ "void KillPlaced(", "NpcRules::DeadCountKept(before[i],*count)" },
		{ "RE::BSEventNotifyControl ScriptsHook(", "if(made&&!NpcRules::TakesScripts(placing,placedCopyIds.Contains(made->GetFormID()))){" },
		{ "bool Install()", "scriptsHooked=VtableHook::Slot<ScriptsFn>(RE::VTABLE_SkyrimVM[SCRIPTS_SINK].address(),1,&ScriptsHook," },
	};
}

TEST("npc wiring: the game's side asks the rules of a friend's NPC whose own is elsewhere, each where it has to")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp"));
	for (const auto& call : CALLS) {
		Test::Checked();
		if (!Body(code, call.in).contains(call.what)) {
			Test::Fail(__FILE__, __LINE__, std::string{ call.in } + " has no " + std::string{ call.what });
		}
	}
}

TEST("npc wiring: a call that is gone, or stands in another function, is seen")
{
	constexpr std::string_view code = "void One();\nvoid One()\n{\n\tif (a) {\n\t\tcall (x);\n\t}\n}\nvoid Two()\n{\n\tother(x);\n}\n";
	CHECK(Body(code, "void One(").contains("call(x);"));
	CHECK(!Body(code, "void One(").contains("other(x);"));
	CHECK(!Body(code, "void Two(").contains("call(x);"));
	bool missing = false;
	try {
		(void)Body(code, "void Three(");
	} catch (const std::runtime_error&) {
		missing = true;
	}
	CHECK(missing);
}
