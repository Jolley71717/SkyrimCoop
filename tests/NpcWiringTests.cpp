#include "Test.h"

#include "SourceTree.h"

#include <cctype>
#include <filesystem>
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
		{ "void TakeAwaySpawn(", "HeldIdGone(a_copy.actorId,a_copy.OldBody()?nullptr:&a_key);" },
		{ "void HeldIdGone(", "if(a_key){held.Away(a_id,{a_key->id,a_key->spawner});}CopyHealth::IdGone(a_id," },
		{ "void NoteLoaded(", "npc.deathOwed=deathOwed;" },
		{ "void Scan(", "leftBehind.ScanDone();" },
		// One place for each NPC (src/game/PlaceRules.h).
		{ "void ForgetUnseen(", "if(!found.contains(it->first)){GoesAway(it->first,it->second);" },
		{ "void Frame(", "TendPlaces(now,here);Scan(now);TendAway(a_send,now,friends);" },
		{ "void Frame(", "if(!loaded.contains(key)&&!away.contains(key)&&" },
		{ "void States(", "if(newer&&!npc.key.IsSpawn()&&(places.size()<Protocol::MAX_NPCS||places.contains(npc.key))){places[npc.key].Said(npc.state,a_msg.runner,now,hours);}" },
		{ "NpcRules::Facts ClaimFacts(", "facts.sent=sentHere.contains(key);" },
		{ "bool FreeToGo(", "!Followers::IsFollower(a_key.id)" },
		{ "bool FreeToGo(", "!a_actor->IsDead()" },
		{ "bool FreeToGo(", "!a_actor->IsInCombat()&&!a_actor->AsActorState()->IsBleedingOut()" },
		{ "bool QuestSends(", "std::ranges::find(*a_one->instancedPackages,package)" },
		{ "void TendPlaces(", "!(facts.host&&hostMoves++>=PlaceRules::HOST_FOLLOWS)&&PutAndNote(own,at,*facts.ours,facts.host)){" },
		{ "void TendHomes(", "WakeLoaded();if(active||homes.homes.empty()){return;}" },
		{ "void WakeLoaded(", "stops.GiveBack([](RE::FormIDa_id){constautoactor=RE::TESForm::LookupByID<RE::Actor>(a_id);if(!actor){returnfalse;}" },
		{ "void ReadStops(", "for(constautoid:*read){stops.Owe(id);}" },
		{ "void WriteCoSave(", "stopped=stops.ForSave(restAgain);" },
		{ "bool Awake(", "returnstops.ByUs(a_actor->GetFormID())||" },
		{ "bool MayStop(", ".byRecord=a_actor->inGameFormFlags.all(RE::TESForm::InGameFormFlag::kRefOriginalPersistent)," },
		{ "bool PutAndNote(", "constboolawake=Awake(a_actor);" },
		{ "void SetRest(", "||(a_rest&&!mayRest)){return;}" },
		{ "void SetRest(", "stops.GoesOn(a_id,actor!=nullptr);}elseif(actor&&MayStop(actor)){" },
		{ "void TendPlaces(", "if(own&&facts.owner==PlaceRules::Owner::kOther&&MovedAsCopy(key)){std::scoped_lockl{homesLock};homes.Stands(key.id,*facts.ours);}" },
		{ "void TendPlaces(", "if(word.StoryMoved(facts.owner,facts.ours,stage,a_now)){" },
		{ "void TendPlaces(", "facts.ledElsewhere=facts.host&&Scenes::LedElsewhere(own);" },
		{ "void TendHomes(", "facts.directed=QuestSends(own);" },
		{ "void TendHomes(", "facts.free=!talk&&FreeToGo(Key{id,0},own,now);" },
		{ "void WriteCoSave(", "PlaceRules::WriteHomes(homes.homes)" },
		{ "void TendPlaces(", "SetRest(key.id,own,word.Rests(facts.owner,!stands.on||stands.has3D||stands.attached||stands.attaching," },
		{ "void WakeHomes(", "WakeAll();" },
		{ "void Clear(", "WakeHomes();" },
		{ "void ForgetWorld(", "WakeHomes();" },
		{ "void WakeForSave(", "rested.insert(stops.Now().begin(),stops.Now().end());}WakeAll();std::scoped_lockl{stopsLock};restAgain=std::move(rested);" },
		{ "void BeforeSave(", "WakeForSave();" },
		{ "void Frame(", "RestAgain();" },
		{ "void RestAgain(", "again.swap(restAgain);}for(constautoid:again){SetRest(id,nullptr,true);}" },
		{ "void RevertCoSave(", "homes.homes.clear();" },
		{ "void RevertCoSave(", "stops.Forget();" },
		{ "void ForgetWorld(", "PlacesWorldGone();" },
		{ "void Clear(", "ClearPlaces();" },
		{ "void PlacesWorldGone(", "word.World(owner!=owners.end()&&owner->second!=ourId);" },
		{ "void TendPlaces(", "if(!MovedAsCopy(key)&&" },
		{ "void TendPlaces(", "else{placeOwed.insert(key);}" },
		{ "void SendClaims(", "if(facts.owner==NpcRules::Owner::kNobody&&placeOwed.contains(key)){continue;}constautoask=" },
		{ "bool FreeToGo(", "!a_actor->IsDisabled()" },
		{ "void TendCopies(", "NpcRules::TalksWithUs(actor&&actor==talkingWith,key.IsSpawn(),copy.spawned)" },
		{ "void TendCopies(", "if(nobody&&copy.spawned&&!key.IsSpawn()&&!keepBody&&NpcRules::OursHere(" },
		{ "void SendClaims(", "NpcRules::SaysDeath(owner!=owners.end(),npc.aliveUnrun,sessionDead.contains(key),npc.deathOwed)" },
		{ "void ShowsOfLoadOrder(", "autoread=ReadOurs(found);" },
		{ "void ShowsOfLoadOrder(", "ours=NpcRules::OursHere(read);if(scriptsHooked&&othersRun&&!ours.dead&&Followers::Apart(key.id)){" },
		{ "void ShowsOfLoadOrder(", "constautoby=NpcRules::WhoShows(ours,keepBody,othersRun&&(Changes::Told(key)||unseen));" },
		// A player's own horse, whatever the same reference is in the other worlds (docs/DESIGN.md, "Your own horse").
		{ "void ShowsOfLoadOrder(", "if(unseen||Horses::Named(key.id)){ours={};}" },
		{ "RE::Actor* ShowsSpawn(", "if(actor&&copy.spawned&&NpcRules::OfLoadOrder(key)){horsesNear.insert(key.id);}" },
		{ "void TendCopies(", "Horses::KeepUnseen(horsesNear);" },
		{ "void PlaceCopy(", "constboolbare=NpcRules::OfLoadOrder(job.key)||job.body;" },
		{ "void NoteCopyIds(", "constboolplaced=copy.spawned&&(NpcRules::OfLoadOrder(key)||copy.asBody);" },
		{ "void Scan(", "constboollentToUs=borrowing&&borrowing->id==id;constboolourHorse=Horses::Name(actor.get());if(!ourHorse&&Horses::IsUnseen(id)){continue;}" },
		{ "void Scan(", "if(FormIds::IsRuntime(id)||ourHorse){" },
		// Borrowing: ours isn't run here while a friend rides it, one given back is nobody's and said gone, the one lent to us is ours to say.
		{ "void Scan(", "if(givenBack.contains(id)||Horses::IsLent(id)){continue;}" },
		{ "bool SharesMade(", "if(!ourHorse&&!lentToUs&&!loaded.contains(Key{id,ourId})&&" },
		{ "void ForgetUnseen(", "held->IsDeleted()||givenBack.contains(it->second.id)" },
		{ "void TendCopies(", "constautohorseIs=key.IsSpawn()?HorseRules::CopyWhile(Horses::LentTo(key),ourId):HorseRules::CopyIs::kShown;" },
		{ "void PlaceOrTakeAway(", "constboolwant=horseIs==HorseRules::CopyIs::kShown&&NpcRules::PlacesLiving(" },
		{ "bool LetMadeGo(", ".known=!Horses::Friends(key)&&" },
		{ "void TendCopyHealth(", "if(!one.key.IsSpawn()){copy.ShownBy(one.id);}" },
		{ "void KillHook(", "KillPlaced(a_this,a_attacker," },
		{ "void KillPlaced(", "NpcRules::DeadCountKept(before[i],*count)" },
		{ "RE::BSEventNotifyControl ScriptsHook(", "if(made&&!NpcRules::TakesScripts(placing,placedCopyIds.Contains(made->GetFormID())||RemotePlayers::MadeAgainBare(made->GetFormID()))){" },
		// A spawn's end, ours and a friend's: what was on its mind is not the next one's under its key.
		{ "void OurIdGone(", "Minds::SpawnGone({a_id,ourId});" },
		{ "void EndedSince(", "OurIdGone(a_key.id);" },
		{ "void TendOurMade(", "if(gone){theDead.Ended(Key{it->first,ourId});OurIdGone(it->first);}" },
		{ "void ForgetUnseen(", "deletedSpawns.insert(it->first);theDead.Ended(it->first);OurIdGone(it->second.id);" },
		{ "void Owners(", "for(constauto&key:a_msg.gone){if(key.spawner==ourId){continue;}health.erase(key);Minds::SpawnGone(key);" },
		{ "void Mades(", "Minds::SpawnGone(made.key);LootSync::SpawnGone(made.key);" },
		{ "bool Install()", "scriptsHooked=VtableHook::Slot<ScriptsFn>(RE::VTABLE_SkyrimVM[SCRIPTS_SINK].address(),1,&ScriptsHook," },
	};
}

TEST("npc wiring: the game's side asks the rules of a friend's NPC whose own is elsewhere, each where it has to")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::string code;  // every file of NpcSync's: which of them a function stands in is not asked
	for (const auto& entry : std::filesystem::directory_iterator(*root / "src" / "game")) {
		if (entry.path().extension() == ".cpp" && entry.path().stem().string().starts_with("NpcSync")) {
			code += SourceTree::WithoutComments(SourceTree::Read(entry.path()));
		}
	}
	for (const auto& call : CALLS) {
		Test::Checked();
		if (!Body(code, call.in).contains(call.what)) {
			Test::Fail(__FILE__, __LINE__, std::string{ call.in } + " has no " + std::string{ call.what });
		}
	}
	CHECK(!Body(code, "void ReadCoSave(").contains("stops.Owe("));  // a home says nothing of a day we stopped: SKNS does
	const auto file = [&](const char* a_name) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_name)); };
	// Whom scripts let be hurt: the host's words go with each reset it sends, load or not, and a friend's calls with what they were of.
	CHECK(Body(file("QuestSync.cpp"), "void Frame(").contains("Protocol::QuestReset{},false));++resetsOut;Guards::ResetSent();"));
	CHECK(Body(file("Guards.cpp"), "void ResetSent(").contains("words.NewWorld(true);"));
	CHECK(Body(file("Guards.cpp"), "void HostReset(").contains("calls.clear();"));
	const auto scenes = file("Scenes.cpp");
	CHECK(Body(scenes, "void Heard(").contains("if(active){elsewhere.Heard(a_msg.scene,a_msg.what);}"));
	CHECK(Body(scenes, "void Clear(").contains("elsewhere.Clear();"));
}

TEST("npc wiring: the old text of a rule is asked in a build for testing alone")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::istringstream text{ SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp") + SourceTree::Read(*root / "src" / "game" / "NpcSyncCopies.cpp") };
	bool               inside = false;
	int                uses = 0;
	for (std::string line; std::getline(text, line);) {
		if (line.starts_with("#ifdef SKYRIMCOOP_COMPARE_RULES")) {
			inside = true;
		} else if (line.starts_with("#endif") || line.starts_with("#else")) {
			inside = false;
		} else if (line.contains("NpcPlaceOld") || line.contains("OldPlaces::") || line.contains("ComparePlaces(")) {
			++uses;
			CHECK(inside);
		}
	}
	CHECK(uses == 3);
	CHECK(SourceTree::Read(*root / "xmake.lua").contains("option(\"compare_rules\")\n    set_default(false)"));
	CHECK(SourceTree::Read(*root / "tools" / "package.ps1").contains(" --compare_rules=n "));
}

TEST("held wiring: what a thing that holds an item does near it is no use's effect, nor its state a puzzle piece's")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto world = read("WorldObjects.cpp");
	CHECK(Body(world, "void ReadUse(").contains("if(held){Held::OurUse(std::move(*held));}a_event.baseline=EnableReads(a_ref);"));
	const auto look = Body(world, "void Look(");
	CHECK(look.contains("constboolholds=a_event.holds||held;if(!holds){PuzzleStates::Used(a_event.ref);}"));
	CHECK(look.contains("capture.Begin(use.seq,a_event.ref,at,holds?UseRules::Capture::Tells::kWaits:UseRules::Capture::Tells::kYes);"));
	CHECK(Body(world, "void DecideHeld(").contains("capture.Decide(use.seq,!*kept)"));
	// A friend's use reaches none of its scripts that hold: theirs is not run for one who has nothing to lay here.
	const auto use = Body(world, "void Use(const Protocol::Activation& a_use, std::optional<Clock::time_point> a_heldSince)");
	const auto stops = use.find("if(constautoheld=HeldAt(ref)){");
	REQUIRE(stops != std::string::npos);
	CHECK(stops < use.find("ref->ActivateRef(standIn"));
	// What its item switches by a link (a portal's door) is no kept piece's.
	CHECK(Body(world, "Protocol::UseMark TryMark(").contains("Protocol::UseEffect::kDisable)||HeldLink(ref)){cant(a_mark);"));
	CHECK(Body(world, "void FollowPieces(").contains("if(HeldLink(ref)){"));
	CHECK(Body(read("PuzzleStates.cpp"), "bool May(").contains("&&!WorldObjects::HeldAt(a_ref);"));
	CHECK(Body(read("Held.cpp"), "void Begin(").contains("if(!Loaded(ref)||AtItsDoor(ref)){return;}"));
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
	CHECK(friends.contains("a_this->SetPosition(Numbers::Point(RE::NiPoint3{at.x,at.y,at.z},a_this->GetPosition(),\"astand-in'splace\"),true);ActorEngine::NotePlaced(a_this,velocity);a_this->SetHeading(Numbers::Angle(heading,"));
	CHECK(friends.contains("if(constautoleft=handBack.Took()){Pairs::NoteHandBack(a_this,*left);}"));
	CHECK(friends.contains("if(walks&&handBack.Low(ActorEngine::ToVec(a_this->GetPosition()),at,height==EngineDrive::Height::kGround,Clock::now())){Pairs::NoteLifted(a_this,at.z-a_this->GetPositionZ());ActorEngine::Release(a_this,body);}"));
	// The way back is one body's: the next stand-in starts without it.
	CHECK(Body(read("RemotePlayersLeaving.cpp"), "void TakeAway(std::uint32_t").contains("a_remote.handBack={};"));
	CHECK(Body(read("RemotePlayersLeaving.cpp"), "void ForgetStandIns(").contains("remote.handBack={};"));
	const auto npcs = read("NpcSync.cpp");
	const auto drawing = Body(npcs, "bool TakeDrawing(");
	const auto put = Body(npcs, "void PutCopy(");
	CHECK(drawing.contains("left=copy.handBack.Took();"));
	CHECK(Body(npcs, "bool UpdateCopy(").contains("if(left){Pairs::NoteHandBack(a_actor,*left);}"));
	CHECK(Body(npcs, "void DropActions(").contains("if(Pairs::Held(a_actor)){it->second.handBack.Held();}"));
	CHECK(drawing.contains("place=copy.handBack.Next("));
	CHECK(put.contains("a_actor->SetPosition(Numbers::Point(RE::NiPoint3{sample->state.x+place.off.x,sample->state.y+place.off.y,sample->state.z+place.off.z},a_actor->GetPosition(),"));
	CHECK(put.contains("a_actor->SetHeading(Numbers::Angle(heading,"));
}

TEST("house wiring: whose the houses are is said anew each time our game comes into the session's world")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto enters = Body(SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "net" / "Session.cpp")), "void EnterWorld(");
	CHECK(enters.contains("Houses::Joined();"));
	CHECK(enters.contains("HouseChests::Joined();"));
}

TEST("altar wiring: a load, a new world, the host's world and the co-save all reach what lies on altars")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file)); };
	const auto session = read("net/Session.cpp");
	CHECK(Body(session, "void EnterWorld(").contains("Altars::Welcomed(playerId,playerId==hostId);"));
	CHECK(Body(session, "void LeaveWorld(").contains("Altars::Clear();"));
	CHECK(session.contains("Altars::HostWorldNew();"));
	const auto main = read("main.cpp");
	CHECK(Body(main, "void LoadedWorld(").contains("Altars::AfterLoad(a_worked);"));
	const auto fresh = Body(main, "void NewWorld(");
	const auto emptied = fresh.find("Altars::RevertCoSave();");
	REQUIRE(emptied != std::string::npos);
	CHECK(fresh.find("Altars::AfterLoad(true);", emptied) != std::string::npos);  // none was read, so none is there
	CHECK(Body(main, "void OnSave(").contains("Altars::WriteCoSave(a_intf);"));
	CHECK(Body(main, "void OnRevert(").contains("Altars::RevertCoSave();"));
	CHECK(main.contains("Altars::BeforeLoad();"));
	CHECK(main.contains("Altars::ReadCoSave(a_intf, version, length);"));
}

TEST("altar wiring: runs a save caught halfway go on as nobody's, a load is told of, and one thing given in nobody's run is handed over itself")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto altars = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "Altars.cpp"));
	CHECK(Body(altars, "void WriteCoSave(").contains("UnderWay(Clock::now())"));
	CHECK(Body(altars, "void ReadCoSave(").contains("going=std::move(way);"));
	const auto after = Body(altars, "void AfterLoad(");
	const auto caught = after.find("std::exchange(going,{})");
	const auto forgets = after.find("ForgetRuns();");
	REQUIRE((caught != std::string::npos && forgets != std::string::npos));
	CHECK(caught < forgets);
	const auto begins = after.find("passed.Begin(one.altar,one.user,now);");
	REQUIRE(begins != std::string::npos);
	CHECK(forgets < begins);
	CHECK(after.contains("uses.Begin(one.altar,one.user,named,held,true);"));
	CHECK(after.contains("laid.LeaveSession(active);"));
	CHECK(after.contains("laid.Restore(before);"));
	CHECK(Body(altars, "void Welcomed(").contains("laid.Join(a_host);"));
	// what is heard and what is said is the rules' to decide, which the unit tests' random orders play
	const auto heard = Body(altars, "void Heard(");
	const auto hears = heard.find("AltarRules::HearWhole(laid,a_batch,ourId,");
	REQUIRE(hears != std::string::npos);
	CHECK(hears < heard.find("AltarRules::Given(a_one.base,gear,a_one.count);count!=0"));
	CHECK(heard.contains("if(!heard){return;}"));
	CHECK(heard.contains("toHand.push_back({a_one.base,count});"));
	const auto frame = Body(altars, "void Frame(");
	CHECK(frame.contains("says=laid.Say();"));
	CHECK(frame.contains("a_send(Protocol::Encode(*says.ask));"));
	CHECK(Body(altars, "std::optional<Verdict> Judge(").contains("if(nobody&&a_call.act==Act::kGive){for(constautoref:RefsOf(a_call.form)){toHand.push_back({ref,1});"));
	CHECK(Body(altars, "void GiveBack(").contains("thing?Keeps::HandOver(thing):Keeps::Hand(base,a_one.count,nullptr)"));
	CHECK(Body(altars, "void Settle(").contains("GiveBack(a_now);"));
}

TEST("altar wiring: a friend's use is told to the altars before the stand-in makes it, and an altar's run is judged before our player's gear is")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto use = Body(read("WorldObjects.cpp"), "void Use(const Protocol::Activation& a_use");
	const auto told = use.find("Altars::FriendsUse(AltarsOf(ref),standIn->GetFormID(),a_use.lent);");
	REQUIRE(told != std::string::npos);
	CHECK(told < use.find("ref->ActivateRef(standIn"));
	const auto keeps = read("Keeps.cpp");
	CHECK(keeps.contains("\"GetItemCount\", Act::kCountItem"));
	CHECK(Body(keeps, "bool FriendsRun(").contains("Altars::NotOurs(a_origin.giver,a_origin.by);"));
	const auto judge = Body(keeps, "bool Judge(");
	const auto asks = judge.find("Altars::Judge(call)");
	REQUIRE(asks != std::string::npos);
	CHECK(asks < judge.find("!FriendsUseTakes("));
}

// HouseChests::Frame comes before LootSync::Frame, which tells it of a menu that came up: until then nothing is shut.
TEST("house wiring: a chest that opens is judged by its own opening, never by the one before")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto chests = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "HouseChests.cpp"));
	CHECK(chests.contains(".unread = watch.Chest() != a_open || LootSync::MenuUnread()"));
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

TEST("stand-in wiring: a change of body or face keeps the old one standing for the next, and a race's own put-away is held off")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto code = read("RemotePlayers.cpp");
	const auto graph = read("RemotePlayersGraph.cpp");
	const auto leaving = read("RemotePlayersLeaving.cpp");
	const auto parts = read("RemotePlayersParts.h");
	CHECK(Body(code, "void Looked(").contains("TakeAway(a_playerId,remote,\"theirbodychanged\",true);"));
	CHECK(Body(parts, "bool FaceStep(").contains("a_goes(\"theirfacechanged\");returntrue;"));
	CHECK(code.contains("[&](std::string_view a_why) { TakeAway(id, remote, a_why, true); }"));
	CHECK(Body(leaving, "void TakeAway(").contains("grave.standsFor=a_id;"));
	CHECK(Body(leaving, "void TakeAway(").contains("a_replaced?Clock::duration::zero():"));
	CHECK(Body(leaving, "void Tend(").contains("constboolstands=!a_grave.disabledAt&&StandsStill(a_grave,a_save,now);if(!stands||!attached){LooksGo(a_grave,actor.get());}"));
	CHECK(Body(leaving, "void Tend(").contains(".stands=stands,"));
	// It keeps its looks and its hands up while it stands, and RaceMenu keeps nothing of it after.
	CHECK(Body(leaving, "void TakeAway(").contains("if(!stands){RaceMenu::Forget(actor.get());}"));
	CHECK(Body(leaving, "void TakeAway(").contains("if(!stands){std::scoped_lockheld{drawnLock};drawnIds.Gone(a_remote.standInId);}"));
	CHECK(Body(leaving, "void TakeAway(").contains("grave.looks=true;"));
	CHECK(Body(leaving, "void LooksGo(").contains("RaceMenu::Forget(a_actor);"));
	const auto quits = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	CHECK(quits.find("RemotePlayers::ReplacedLooksGo();") < quits.find("RaceMenu::AtQuit(RemotePlayers::StandIns());"));
	CHECK(quits.contains("RaceMenu::AtQuit(RemotePlayers::StandIns());"));
	CHECK(Body(leaving, "void ReplacedLooksGo(").contains("LooksGo(grave,grave.actor.get().get());"));
	CHECK(Body(leaving, "void LooksGo(").contains("drawnIds.Gone(a_grave.id);"));
	CHECK(Body(leaving, "bool StandsStill(").contains("!a_save&&Retire::Stands(swap)"));  // none stands into a save
	// The next one is not faded in, and the old one stands until it was to be seen for some ticks in a row.
	CHECK(Body(leaving, "bool StandsStill(").contains("seen=next&&Retire::NextSeen({.has3D=next->Is3DLoaded(),.dressed=it->second.dressed,.process=process&&process->high,.fadingIn=FadingIn(next.get()),});a_grave.nextTicks=seen?a_grave.nextTicks+1:0;"));
	CHECK(Body(leaving, "bool FadingIn(").contains("returnstate==State::kIn||state==State::kTeleportIn;"));
	const auto place = Body(code, "void Place(");
	const auto unfaded = place.find("a_grave.standsFor==a_id;})){actor->formFlags|=RE::TESForm::RecordFlags::kDisableFade;");
	const auto placed = place.find("CellLists::PlaceActor(base)");
	CHECK(placed != std::string::npos);
	CHECK(unfaded != std::string::npos);
	CHECK(placed < unfaded);
	// A copy's weapon stays out too, as its runner has it: the word goes with its legs' values, before it is told to put it away.
	CHECK(Body(graph, "bool ActionHook(").contains("a_data->source&&KeptOut(a_data)){returnfalse;}"));
	CHECK(Body(graph, "bool KeptOut(").contains("if(ownCalls!=0||copies.load(std::memory_order_relaxed)==0||!IsSheathe(a_data->action)){returnfalse;}"));
	CHECK(Body(graph, "bool KeptOut(").contains("!drive.Drawn(actor,actor->GetFormID(),Clock::now())){returnfalse;}"));
	const auto npcs = Body(read("NpcSync.cpp"), "bool UpdateCopy(");
	CHECK(npcs.contains("DriveLegs(a_actor,{.speed=step.speed,.direction=step.direction,.drawn=runnerDrawn});"));
	const auto told = npcs.find("legs.drawn=runnerDrawn;RemotePlayers::DriveLegs(a_actor,legs);");
	CHECK(told != std::string::npos);
	CHECK(told < npcs.find("DrawAsRunner(a_actor,key,runnerDrawn,now);"));
	CHECK(Body(graph, "bool ActionHook(").contains("if(ours&&ownCalls==0&&IsSheathe(a_data->action)&&RemotePlayers::FriendDrawn(actor->GetFormID()).value_or(false)){"));
	CHECK(Body(read("Face.cpp"), "Ours OurHead(").contains("ownHead.Judged(raceId,faceRace,out.head)"));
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

TEST("keeps wiring: every way a script takes from our player asks first whether a friend's use began it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "Keeps.cpp"));
	for (const auto one : { "\"RemoveItem\", Act::kTakeItem", "\"RemoveAllItems\", Act::kTakeAll", "\"DropObject\", Act::kDrop" }) {
		CHECK(code.contains(one));
	}
	const auto judge = Body(code, "bool Judge(");
	const auto asks = judge.find("(a_asked.act==Act::kTakeItem||a_asked.act==Act::kTakeAll||a_asked.act==Act::kDrop)&&!FriendsUseTakes(");
	REQUIRE(asks != std::string::npos);
	CHECK(asks < judge.find("if(origin.quest==0)"));  // before an object's run is let through as nobody's
	const auto takes = Body(code, "bool FriendsUseTakes(");
	CHECK(takes.contains("if(!FriendsRun(a_origin,a_stack)||!ours)"));
	CHECK(Body(code, "bool FriendsRun(").contains("RemotePlayers::IsStandInId(a_origin.by)"));
	CHECK(judge.contains("a_answer=origin.object?FriendsBox(origin,a_stack.stackID,*frame):std::nullopt;return!a_answer;"));  // a box: its one button, or none of them
	// a run left open does nothing more: asked before the altars, the gifts, the stages and what follows
	const auto open = judge.find("if(a_asked.act!=Act::kCountItem&&LeftOpen(origin,a_stack.stackID,a_asked)){returnfalse;}");
	REQUIRE(open != std::string::npos);
	for (const auto later : { "Altars::Judge(call)", "QuestGifts::Set(", "if(a_asked.act==Act::kStartScene){", "JudgeHold(", "marks.Stage(", "Act::kCharacter" }) {
		CHECK((judge.find(later) != std::string::npos && open < judge.find(later)));
	}
	CHECK(judge.contains("if((a_asked.act==Act::kEnable||a_asked.act==Act::kDisable)&&anyOpen&&LeftOpen(OriginOf(a_stack),a_stack.stackID,a_asked)){returnfalse;}"));
	// whose run it is, for all that is judged by it: no way past a friend's use
	CHECK(!judge.contains("WhoseIs(origin)==KeepRules::Whose::kOurs"));
	CHECK(Body(code, "KeepRules::By WhoseRun(").contains("returnFriendsRun(a_origin,a_stack)?KeepRules::ByFriendsUse(Beside(a_origin.giver)):KeepRules::By{};"));
	CHECK(Body(code, "bool JudgeHold(").contains("constboolaway=a_origin.object?FriendsRun(a_origin,a_stack):WhoseIs(a_origin).away;"));
	// a talk's gold, race or change of being makes what it teaches ours alone
	std::size_t alone = 0;
	for (auto at = judge.find("QuestGifts::OursAlone("); at != std::string::npos; at = judge.find("QuestGifts::OursAlone(", at + 1)) {
		++alone;
	}
	CHECK(alone == 3);
	// the font: its bar to our vampire lord, and its night, which is told to who mends the rest
	CHECK(judge.contains("BeastBloodRules::BarsOurLord(FriendsRun(from,a_stack.stackID),global->GetFormID(),barred)"));
	CHECK(judge.contains("BeastBlood::Left(QuestName(quest->GetFormID()));returnfalse;"));
	CHECK(Body(code, "void RevertCoSave()").contains("BeastBlood::Clear();"));
	// who has not been at the embassy does not say they have left it
	CHECK(judge.contains("if(QuestSync::LeftNothing(quest,stage,origin.function,FirstForm(a_stack))){"));
	CHECK(Body(code, "Origin OriginOf(").contains("out.line=true;out.quest=topic"));
	CHECK(Body(code, "KeepRules::By WhoseIs(").contains("marks.Of(a_origin.line,a_origin.scene,a_origin.quest,a_origin.function)"));
	// what lay there and was picked up is gone: never asked for again
	const auto quests = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(Body(quests, "void StepSwitches(").contains("if(ref&&ref->IsDeleted()){returntrue;}"));
	CHECK(Body(quests, "void PayOwed(").contains("!ref->IsDeleted()&&ref->IsDisabled()==row.on"));
	const auto use = Body(SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "WorldObjects.cpp")), "void Use(const Protocol::Activation& a_use");
	const auto ready = use.find("Keeps::BeforeUse();");
	REQUIRE(ready != std::string::npos);
	CHECK(ready < use.find("ref->ActivateRef(standIn"));
	CHECK(takes.contains("WorldObjects::FriendsUseMayTake(what)"));
	// a lever that is furniture gets its use sent, once, and is never activated by the stand-in
	CHECK(use.contains("facts.pressed?SendTo(ref,\"OnActivate\"sv,standIn):ref->ActivateRef(standIn,0,nullptr,0,false)"));
	CHECK(use.contains("childStarts.Pressed(ref->GetFormID());"));
	const auto may = Body(SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "WorldObjects.cpp")), "bool FriendsUseMayTake(");
	CHECK(may.contains("UseRules::MayTakeOurs(true,"));
	CHECK(may.contains("std::ranges::all_of(list->forms,may)"));
}

TEST("use wiring: whether a use's word is kept is asked in one place")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto text = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "WorldObjects.cpp"));
	std::size_t asked = 0;
	for (auto at = text.find("QuestHolds("); at != std::string::npos; at = text.find("QuestHolds(", at + 1)) {
		++asked;
	}
	CHECK(asked == 2);  // what it is, and Unkept
	const auto unkept = Body(text, "bool Unkept(");
	CHECK(unkept.contains("return!row||!QuestSync::RunsWithNone(row->quest,row->ends);"));
}

TEST("copy back wiring: a copy gone with its cell is put by, never scanned as ours, taken up again or sent out as it is back")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto npcs = read("NpcSync.cpp") + read("NpcSyncCopies.cpp") + read("NpcSyncOurs.cpp");
	const auto away = Body(npcs, "void TakeAwaySpawn(");
	// Only one the game says has ended is let go of; the id it asks after is the copy's, by the engine's own two questions.
	CHECK(away.contains(".held=IdHeld(a_copy.actorId)})==CopyBack::Went::kEnded){"));
	CHECK(away.contains("}else{RemotePlayers::PutBy(a_copy.actorId,a_copy.placedBase,bare);a_copy.leftId=a_copy.actorId;"));
	// One placed without scripts is made again without them, whichever way it went with its cell.
	CHECK(away.contains("constboolbare=NpcRules::OfLoadOrder(a_key)||a_copy.asBody;"));
	CHECK(away.find("constboolbare=") < away.find("a_copy.asBody=false;"));
	CHECK(away.contains("RemotePlayers::TakeOut(actor.get(),a_copy.placedAt,bare);"));
	CHECK(npcs.contains("copy.takenUp = copy.takenUp && !mirror;"));
	// Whether one is placed or taken away is NpcRules::WhatToPlace's (NpcPlaceTests.cpp): it is told of the wait, and of one that comes back.
	const auto places = Body(npcs, "void PlaceOrTakeAway(");
	for (const auto fact : { ".want=want,", ".here=actor!=nullptr,", ".mayPlace=a_now>=copy.placeAfter,", ".comesBack=comes,", ".bodyBack=copy.bodyBack,", ".takenUp=copy.takenUp,",
			 "constautowhat=NpcRules::WhatToPlace(facts);", "switch(what){" }) {
		CHECK(places.contains(fact));
	}
	CHECK(npcs.contains("RemotePlayers::TakeOut(actor, a_now, bare);"));
	CHECK(!npcs.contains("RemotePlayers::TakeOut(actor, a_now);"));  // one just placed: it says whether with scripts
	// A far one placed at its runner's is moved into the cell under it as soon as that may be, not asked once.
	CHECK(npcs.contains("it->second.cellOwed = waits;"));
	CHECK(npcs.contains("if (copy.cellOwed && a_now >= copy.nextCellCheck) {"));
	CHECK(npcs.contains("(it->second.mirror || it->second.cellOwed)"));
	CHECK(Body(npcs, "void Scan(").contains("||RemotePlayers::IsPutBy(id)){continue;"));
	CHECK(Body(read("NpcSyncParts.h"), "void NoBody(").contains("leftId=0;"));  // its key another NPC's, or another world
	CHECK(Body(npcs, "void ForgetWorld(").contains("copy.NoBody();"));
	CHECK(npcs.contains("copy.leftId = 0;"));
	const auto up = Body(npcs, "bool TakeUp(");
	const auto judged = up.find("if(then!=CopyBack::Then::kTakeUp){returnfalse;}");
	REQUIRE(judged != std::string::npos);
	CHECK(up.find("copy.leftId=0;") < judged);
	for (const auto done : { "BlockActivation(a_actor);", "copy.actorId=id;", "copy.takenUp=true;" }) {
		const auto at = up.find(done);
		CHECK(at != std::string::npos);  // one that is not there is after everything, too
		CHECK(judged < at);
	}
	const auto leaving = read("RemotePlayersLeaving.cpp");
	const auto back = Body(leaving, "void SendOutReturned(");
	CHECK(Body(leaving, "Retire::Lost::Look LookAtLost(").contains(".cellLoading=cell&&!cell->IsAttached(),"));
	CHECK(Body(leaving, "void AfterLoad(").contains(":std::views::reverse(namedByLoad)){"));
	// Nothing is looked at during a load.
	CHECK(back.starts_with("{if(!LocalPlayer::InWorld()){return;}"));
	CHECK(back.contains("NoteBare();"));
	CHECK(back.find("bareIds.Contains(id)") < back.find("NoteBare();"));
	CHECK(Body(leaving, "void Tend(").contains("Remember(a_grave.id,a_grave.base,a_grave.bare);"));
	CHECK(Body(leaving, "void SendOut(").contains(".bare=a_bare"));
	CHECK(Body(leaving, "void ForgetStandIns(").contains("bareIds.Assign({});lost.Clear();"));
	CHECK(Body(leaving, "void Remember(").contains("if(constautodropped=lost.Add(a_id,a_base,a_bare)){logs::warn("));
	CHECK(Body(leaving, "void BeforeSave(").contains("Retire::NameWithLost(takenForSave,lost.All())"));
	const auto recell = Body(read("CellKeep.cpp"), "std::optional<Moved> Recell(");
	const auto settled = recell.find("if(!CellRules::MayMove(parent->IsAttached(),CellLists::AttachedTicks(parent),CellLists::AttachedTicks(under))){");
	REQUIRE(settled != std::string::npos);
	CHECK(recell.contains("MoveInto("));
	CHECK(recell.contains("*a_waits=true;"));
	CHECK(settled < recell.find("MoveInto("));
	const auto asked = back.find("if(NpcSync::TakeUp(actor)){continue;}");
	REQUIRE(asked != std::string::npos);
	CHECK(back.contains("SendOut(actor,Clock::now(),bareIds.Contains(id));"));
	CHECK(asked < back.find("SendOut(actor,Clock::now(),"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	CHECK(main.find("RemotePlayers::SendOutReturned();") < main.find("Session::Frame();"));  // before the scan
}

TEST("peace wiring: both of the engine's questions are answered for a friend's companion, and a blow of one is noted before the struck one reacts")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto peace = read("StandInPeace.cpp");
	CHECK(Body(peace, "bool CanAttack(").ends_with("returnAnswer(a_this,a_target,false,&CanAttack,originalCanAttack);}"));
	CHECK(Body(peace, "bool IsHostile(").contains("returnAnswer(a_this,a_target,true,originalIsHostile,originalIsHostile);"));
	// Two actors neither of whom is one cost the look at the marks, and nothing before it.
	CHECK(Body(peace, "bool Answer(").starts_with("{if(!a_asker||!a_other||a_asker==a_other||!Allies::MayBeFriends(a_asker->GetFormID(),a_other->GetFormID())){returna_original(a_asker,a_other);}"));
	CHECK(Body(peace, "Meeting Meet(").contains("(a_groups||a_one!=a_asker)&&a_one->IsCombatTarget(a_foe)"));
	CHECK(Body(peace, "Meeting Meet(").contains("standIn&&Duels::Harms(standIn->GetFormID()),fighting,foe)"));
	// The comrades of one struck may attack it, for his group asks each of them; nobody is its enemy for that.
	CHECK(Body(peace, "Meeting Meet(").contains("||(!a_groups&&!asker&&ComradeStruck(a_asker,theirs.actor,now))||"));
	CHECK(Body(peace, "bool ComradeStruck(").contains("returnPeaceRules::Comrades(group&&group==victim->GetCombatGroup(),reaction(a_asker,victim.get(),false));"));
	CHECK(Body(peace, "void Struck(").contains("NpcSync::OthersCopy(a_target)?0u:a_target->GetHandle().native_handle()"));
	// With no stand-in here nobody is kept as the players' enemy, and a fight between a companion and our side still ends.
	const auto frame = Body(peace, "void Frame(");
	const auto alone = frame.find("if(!RemotePlayers::AnyStandIn()){");
	REQUIRE(alone != std::string::npos);
	const auto without = frame.substr(alone, frame.find("return;", alone) - alone);
	CHECK(without.contains("foes.Assign({});foesNow=0;"));
	CHECK(without.contains("if(Allies::AnyFriends()){") && without.contains("StopApart(apart,now);"));
	// Its list of targets counts, not its target alone, and every one of ours is asked about, our player too.
	CHECK(Body(peace, "bool FightsAFriend(").contains("target.get()==a_other,a_actor->IsCombatTarget(a_other));"));
	const auto seen = Body(peace, "std::vector<Fighter> FightersOfStandIns(");
	CHECK(seen.contains("std::ranges::copy_if(ours,std::back_inserter(*a_apart),[&](constauto&a_one){returnfightsOne(a_one,theirs);});ours.emplace_back(player);"));
	CHECK(seen.contains("std::ranges::copy_if(theirs,std::back_inserter(*a_apart),[&](constauto&a_one){returnfightsOne(a_one,ours);});"));
	// Their friend's stand-in is what they are judged by: looked for as soon as it is placed.
	CHECK(read("RemotePlayers.cpp").contains("a_remote.aim = 0.0f;\n\t\t\t}\n\t\t\tAllies::LookSoon();"));
	CHECK(Body(read("PlayerHits.cpp"), "void HitMe(").contains("StandInPeace::Struck(a_attacker,a_target);originalHitMe("));
	// A cloak is tried on everybody near: it struck one only if its effect's own conditions hold.
	const auto magic = read("RemotePlayersMagic.cpp");
	CHECK(Body(magic, "bool LetMagic(").contains("if(harmful&&caster&&target&&Allies::IsFriends(caster->GetFormID())&&EffectHolds(*a_data.effect,target,caster)){StandInPeace::Struck(caster,target);}"));
	CHECK(Body(magic, "bool EffectHolds(").contains("holds(a_effect.baseEffect->conditions))&&holds(a_effect.conditions);"));
	CHECK(Body(read("NpcSyncRaised.cpp"), "void Raised(").contains("Allies::LookSoon();"));
	CHECK(Body(read("Allies.cpp"), "void Frame(").contains(".player=friendId,.standIn=standIn?standIn->GetHandle().native_handle():0u"));
}

TEST("figure wiring: what is said of a friend's opening reaches their figure alone, never their stand-in in the shared world")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const std::filesystem::path& a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / a_file)); };
	// The session hands it to the openings' side and to nobody else.
	const auto session = read(std::filesystem::path{ "net" } / "Session.cpp");
	const auto begin = session.find("case Protocol::MessageType::kOpening:");
	REQUIRE(begin != std::string::npos);
	const auto heard = session.substr(begin, session.find("break;", begin) - begin);
	CHECK(heard.contains("OpeningGhosts::Heard(*msg)"));
	CHECK(!heard.contains("RemotePlayers::"));
	// And that side knows none of the ways into a stand-in.
	const auto openings = read(std::filesystem::path{ "game" } / "OpeningGhosts.cpp");
	for (const auto way : { "Moved(", "Looked(", "Faced(", "ModLooked(", "Acted(", "Joined(", "Renamed(" }) {
		CHECK(!openings.contains(std::string{ "RemotePlayers::" } + way));
	}
	// Each of a figure's own ways keeps to the figures' book.
	const auto friends = read(std::filesystem::path{ "game" } / "RemotePlayers.cpp");
	const auto figures = read(std::filesystem::path{ "game" } / "RemotePlayersFigures.cpp");
	for (const auto head : { "void FigureMoved(", "bool FigureLooked(", "void FigureFaced(", "void FigureModLooked(", "void FigureActed(", "Remote& FigureOf(", "RE::Actor* PlaceFigure(",
			 "bool TendFigure(", "void ForgetFigure(", "bool WalkFigure(" }) {
		const auto body = Body(figures, head);
		CHECK(!body.contains("players"));
		CHECK(!body.contains("byActor"));
	}
	// It is not named to the session's other parts as a friend's stand-in is.
	CHECK(!Body(friends, "RE::NiPointer<RE::Actor> StandInOf(").contains("figures"));
}

TEST("figure wiring: a figure's swing is no blow, no stagger, no noise, and nobody detects it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto figures = read("RemotePlayersFigures.cpp");
	const auto leaving = read("RemotePlayersLeaving.cpp");
	// The blow: the engine's strike, whose noise is made in it, is reached only for one that is no figure.
	CHECK(Body(figures, "bool HitFrameHook(").contains("if(!RefusesBlow(a_actor)){returnoriginalHitFrame("));
	CHECK(Body(figures, "bool AnticipateHook(").contains("returnRefusesBlow(a_actor)||originalAnticipate("));
	CHECK(Body(figures, "bool ArrowHook(").contains("returnRefusesBlow(a_actor)||originalArrow("));
	CHECK(Body(figures, "RefusesBlow(RE::Actor* a_actor)").contains("!ghostIds.Contains(a_actor->GetFormID())"));
	CHECK(Body(figures, "bool FiguresReady(").contains("GhostsReady()&&blowsHooked"));
	CHECK(Body(figures, "RE::Actor* PlaceFigure(").contains("if(!FiguresReady()"));
	// The stagger: only what GhostRules::Plays lets through is kept, and never one's size.
	const auto acted = Body(figures, "void FigureActed(");
	CHECK(acted.contains("if(GhostRules::Plays(action.event,action.stagger.has_value()))"));
	CHECK(acted.contains("NpcRules::Event{action.event,std::nullopt}"));
	// The detection: every figure that stands is among those nobody sees or hears, before it is tended.
	const auto openings = read("OpeningGhosts.cpp");
	CHECK(Body(openings, "void PublishIds(").contains("OutOfSight::KeepDrawn(ids);"));
	CHECK(Body(openings, "void Place(").contains("PublishIds();"));
	CHECK(Body(read("OutOfSight.cpp"), "DetectionHook(").contains("(a_this&&Has(a_this->GetFormID()))||(a_other&&Has(a_other->GetFormID()))"));
	// And no save holds one, nor the copy of a preset it stands on.
	CHECK(Body(leaving, "void BeforeSave(").contains("if(KeepOutOfSave(actor)&&(!preset||KeepOutOfSave(base))){"));
}

TEST("figure wiring: a figure's weapon stays out as its friend's does, and only a swing its graph took is counted")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto friends = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RemotePlayers.cpp"));
	const auto figures = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RemotePlayersFigures.cpp"));
	const auto looks = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RemotePlayersLooks.cpp"));
	// What holds the engine's sheathe off asks one book: a figure's own update writes in it as a stand-in's does.
	CHECK(Body(looks, "void NoteDrawn(").contains("drawnIds.Shown(a_actor->GetFormID(),a_drawn);"));
	CHECK(Body(friends, "void UpdateHook(").contains("NoteDrawn(a_this,drawn);"));
	const auto walk = Body(figures, "bool WalkFigure(");
	CHECK(walk.contains("constbooldrawn=(to.flags&Protocol::kWeaponDrawn)!=0;"));
	CHECK(walk.contains("NoteDrawn(a_this,drawn);"));
	CHECK(Body(figures, "void GhostGoes(").contains("drawnIds.Gone(a_id);"));  // its id is given to something else after
	const auto played = walk.find("std::erase_if(actions,[&](constauto&a_action){return!Reactions::Play(a_this,a_action);});");
	REQUIRE(played != std::string::npos);
	CHECK(walk.find("played.Add(action.name);") > played);
}

TEST("figure wiring: a figure still standing in the shared world is nobody there: not shared, not pinged, not struck")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto friends = read("RemotePlayers.cpp");
	// The scan of the NPCs passes over whatever is ours: a figure left out of that would be said to the friends as an NPC made here.
	CHECK(Body(friends, "bool IsOurs(").contains("||ghosts.contains(actor)"));
	CHECK(read("NpcSyncOurs.cpp").contains("RemotePlayers::IsOurs(actor.get()) || RemotePlayers::IsPutBy(id)"));
	const auto pings = read("Pings.cpp");
	CHECK(Body(pings, "bool ShowsNobody(").contains("RemotePlayers::IsOurs(actor)&&RemotePlayers::PlayerOf(actor)==0"));
	CHECK(Body(pings, "ActorsNear(const RE::Actor*").contains("!ShowsNobody(a_actor.get())"));
	CHECK(Body(pings, "Look LookedAt(").contains("!ShowsNobody(target.get())"));
	const auto hit = Body(read("PlayerHits.cpp"), "void HitMe(");
	CHECK(hit.find("IsFigureId(a_target->GetFormID())") < hit.find("originalHitMe("));
	// Who is near, for the rest, the trips, the ways to a friend and the compass: the friends' own book, which holds no figure.
	for (const auto head : { "std::vector<Friend> Friends(", "RE::NiPointer<RE::Actor>>> StandIns(", "std::uint32_t PlayerOf(", "FriendStates(", "std::string NameOf(", "std::size_t Count(" }) {
		CHECK(!Body(friends, head).contains("figures"));
		CHECK(!Body(friends, head).contains("ghosts"));
	}
}

TEST("figure wiring: nothing of a figure stays past a load, the main menu or the game's end")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto openings = read("OpeningGhosts.cpp");
	const auto leaving = read("RemotePlayersLeaving.cpp");
	const auto forgotten = Body(openings, "void ForgetWorld(");
	CHECK(forgotten.contains("Record(false);"));
	CHECK(forgotten.contains("PublishIds();"));
	const auto standIns = Body(leaving, "void ForgetStandIns(");
	CHECK(standIns.contains("for(auto&[id,figure]:figures){forget(figure);}"));
	CHECK(standIns.contains("walkers.clear();"));
	CHECK(standIns.contains("ghosts.clear();"));
	// Out of the world, by a door, a load or the menu: in the opening and after it.
	CHECK(Body(openings, "void Frame(").contains("inWorld=ours&&LocalPlayer::InWorld();if(!inWorld||!NewGame::InOpening()){"));
	CHECK(Body(openings, "void After(").contains("GhostRules::StaysPastEnd(figure.way==Way::kFoot,inWorld,seen,"));
	// The opening's last frames, before the server has answered, go by the same rule: else none is left for After.
	CHECK(Body(openings, "void Frame(").contains("GhostRules::StaysPastEnd(figure.way==Way::kFoot,inWorld,false,"));
	// What RaceMenu keeps of one is taken back before the game ends, as a stand-in's is.
	CHECK(Body(leaving, "void ReplacedLooksGo(").contains("figures"));
}
