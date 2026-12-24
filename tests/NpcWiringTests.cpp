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
		// A spawn's end, ours and a friend's: what was on its mind is not the next one's under its key.
		{ "void OurIdGone(", "Minds::SpawnGone({a_id,ourId});" },
		{ "void EndedSince(", "OurIdGone(a_key.id);" },
		{ "void TendOurMade(", "if(gone){theDead.Ended(Key{it->first,ourId});OurIdGone(it->first);}" },
		{ "void Scan(", "deletedSpawns.insert(it->first);theDead.Ended(it->first);OurIdGone(it->second.id);" },
		{ "void Owners(", "for(constauto&key:a_msg.gone){if(key.spawner==ourId){continue;}health.erase(key);Minds::SpawnGone(key);" },
		{ "void Mades(", "Minds::SpawnGone(made.key);LootSync::SpawnGone(made.key);" },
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

TEST("pair wiring: a stand-in and a copy a kill move had are handed back where it left them, not put in place")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto friends = Body(read("RemotePlayers.cpp"), "void UpdateHook(");
	CHECK(friends.contains("if(Pairs::Held(a_this)){handBack.Held();}"));
	CHECK(friends.contains("handBack=remote.handBack;"));
	CHECK(friends.contains("player->second.handBack=handBack;"));
	CHECK(friends.contains("ActorEngine::Move(a_this,{at,velocity,heading,height}"));
	CHECK(friends.contains("a_this->SetPosition({at.x,at.y,at.z},true);ActorEngine::NotePlaced(a_this);a_this->SetHeading(heading);"));
	CHECK(friends.contains("if(constautoleft=handBack.Took()){Pairs::NoteHandBack(a_this,*left);}"));
	CHECK(friends.contains("if(walks&&handBack.Low(ActorEngine::ToVec(a_this->GetPosition()),at,height==EngineDrive::Height::kGround,Clock::now())){Pairs::NoteLifted(a_this,at.z-a_this->GetPositionZ());ActorEngine::Release(a_this,body);}"));
	// The way back is one body's: the next stand-in starts without it.
	CHECK(Body(read("RemotePlayers.cpp"), "void TakeAway(std::uint32_t").contains("a_remote.handBack={};"));
	CHECK(Body(read("RemotePlayers.cpp"), "void ForgetStandIns(").contains("remote.handBack={};"));
	const auto copies = Body(read("NpcSync.cpp"), "bool UpdateCopy(");
	CHECK(copies.contains("left=copy.handBack.Took();"));
	CHECK(copies.contains("if(left){Pairs::NoteHandBack(a_actor,*left);}"));
	CHECK(copies.contains("if(Pairs::Held(a_actor)){it->second.handBack.Held();}"));
	CHECK(copies.contains("place=copy.handBack.Next("));
	CHECK(copies.contains("a_actor->SetPosition({sample->state.x+place.off.x,sample->state.y+place.off.y,sample->state.z+place.off.z},true);"));
	CHECK(copies.contains("a_actor->SetHeading(heading);"));
}

TEST("npc wiring: a player who left takes what was on their spawns' minds along")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file)); };
	CHECK(Body(read("net/Session.cpp"), "void OtherGone(").contains("Minds::Left(a_id);"));
	const auto minds = read("game/Minds.cpp");
	CHECK(Body(minds, "void Left(").contains("a_entry.first.IsSpawn()&&a_entry.first.spawner==a_player"));
	CHECK(Body(minds, "void SpawnGone(").contains("npcs.erase(a_key);"));
}

TEST("npc wiring: whether an effect of the mind takes a strength is told by this game's own data")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto minds = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "Minds.cpp"));
	CHECK(Body(minds, "std::optional<Protocol::MindEffect> Bound(").contains("own.strengthless=base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoMagnitude);returnMindRules::Bounded("));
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

TEST("peace wiring: a stand-in's target check lets each of a friend's deeds through: on an NPC, a shot's hit, and what may harm our player")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	CHECK(Body(read("StandInPeace.cpp"), "bool CheckTarget(").contains("deed=PeaceRules::FriendsDeed(Effects::Applying(),Shots::InImpactOf(a_this),a_target.IsPlayerRef(),a_this&&Duels::Harms(a_this->GetFormID()));if(Turned(Ask::kTarget,a_this,&a_target,deed)){returnfalse;}"));
	CHECK(Body(read("PlayerHits.cpp"), "void Heard(const Protocol::PlayerHits&").contains("Duels::EffectHarms(caster?caster->GetFormID():0,archetype)"));
	// PlayerHits says so for as long as the engine puts the friend's spell on our player, and no longer.
	CHECK(Body(read("PlayerHits.cpp"), "void Heard(const Protocol::PlayerHits&").contains("applying=true;constbooltook=target->AddTarget(data);applying=false;"));
}
