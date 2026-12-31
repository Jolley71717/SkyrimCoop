#include "game/NpcSync.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/Bosses.h"
#include "game/Conversations.h"
#include "game/Crime.h"
#include "game/CopyHealth.h"
#include "game/FightRules.h"
#include "game/Fights.h"
#include "game/Followers.h"
#include "game/Horses.h"
#include "game/PairRules.h"
#include "game/Pairs.h"
#include "game/Gear.h"
#include "game/MadeRules.h"
#include "game/Marks.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/SharedRolls.h"
#include "game/SpellRules.h"
#include "game/StoryLives.h"

#include <array>
#include <atomic>
#include <charconv>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

// The NPCs our game has loaded: what each is to us, which we ask to run, and what is said of those we run (docs/DESIGN.md, "NPCs").
// Main thread; the events we send are noted by the graph's hook (NpcSync.cpp) on any.
namespace NpcSync
{
	inline namespace Parts
	{
		constexpr auto GEAR_EVERY = 1s;      // what an NPC we run wears is read this often, and sent when it changed

		bool FollowsUs(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if ((a_actor->IsPlayerTeammate() && !Followers::IsFriends(a_actor->GetFormID())) || a_actor->GetCommandingActor().get() == a_player) {
				return true;
			}
			RE::NiPointer<RE::Actor> mount;
			return a_player->GetMount(mount) && mount.get() == a_actor;
		}

		// A flyer's graph's flight values, as its copies' graphs are given them (Protocol::NpcGraph); none for an NPC whose
		// race does not fly. a_crash: it is a body that died flying and still falls.
		Protocol::NpcGraph GraphOf(RE::Actor* a_actor, NpcRules::Kind a_kind, bool a_crash)
		{
			Protocol::NpcGraph graph;
			graph.crash = a_crash;
			graph.mark = Marks::Of(a_actor);
			if (a_kind == NpcRules::Kind::kDragon) {
				graph.turnDelta = Protocol::PackGraphValue(GraphFloat(a_actor, "TurnDelta", 0.0f), Protocol::GRAPH_DELTA_SCALE);
				graph.pitchDelta = Protocol::PackGraphValue(GraphFloat(a_actor, "PitchDelta", 0.0f), Protocol::GRAPH_DELTA_SCALE);
				graph.targetSpeed = Protocol::PackGraphValue(GraphFloat(a_actor, "TargetSpeed", 0.0f), Protocol::GRAPH_SPEED_SCALE);
				const auto state = a_actor->AsActorState();
				graph.landing = !a_crash && state && state->GetFlyState() == RE::FLY_STATE::kLanding;
			}
			return graph;
		}

		NpcRules::Kind KindOf(RE::Actor* a_actor)
		{
			const auto race = a_actor->GetRace();
			const auto editorId = race ? std::string_view{ race->GetFormEditorID() ? race->GetFormEditorID() : "" } : std::string_view{};
			const bool commanded = a_actor->GetCommandingActor() != nullptr;
			const bool flies = race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies);
			const bool mount = a_actor->IsAMount() || a_actor->IsBeingRidden() || editorId.find("Horse") != std::string_view::npos;
			const bool person = race && race->HasKeywordID(ACTOR_TYPE_NPC);
			return NpcRules::KindOf(commanded, a_actor->IsPlayerTeammate(), flies, mount, person);
		}

		// What it wears and holds, as the others are told: a runtime armor as the plugin armor it was made from
		// (FormIds::Shareable), or left out with its body slots said; a runtime weapon or spell as an unnamed hand, never
		// as an empty one (the others' copies keep their own there: NpcRules::PlanGear).
		Protocol::NpcGear GearOf(RE::Actor* a_actor, const Key& a_key)
		{
			Protocol::NpcGear gear;
			gear.key = a_key;
			for (const auto& [item, data] : a_actor->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); })) {
				const auto& [count, entry] = data;
				if (count <= 0 || !entry || !entry->IsWorn()) {
					continue;
				}
				const auto slots = Gear::SlotsOf(item);
				const auto shared = FormIds::Shareable(item->GetFormID(), Gear::ArmorTemplateOf);
				if (!shared || gear.worn.size() >= Protocol::MAX_WORN) {
					gear.unnamedSlots |= slots;
				} else if (std::ranges::none_of(gear.worn, [&](const Protocol::WornItem& a_w) { return a_w.id == *shared; })) {
					gear.worn.push_back({ *shared, slots });
				}
			}
			std::ranges::sort(gear.worn);
			const auto held = [&](const RE::TESForm* a_form, std::uint8_t a_unnamedBit) -> std::uint32_t {
				if (!a_form) {
					return 0;
				}
				if (FormIds::IsRuntime(a_form->GetFormID())) {
					gear.unnamed |= a_unnamedBit;
					return 0;
				}
				return a_form->GetFormID();
			};
			const auto [right, left] = Gear::HeldObjects(a_actor);
			gear.right = held(right, Protocol::kRightUnnamed);
			gear.left = held(left, Protocol::kLeftUnnamed);
			gear.ammo = held(a_actor->GetCurrentAmmo(), Protocol::kAmmoUnnamed);
			gear.voice = held(Gear::VoiceOf(a_actor), Protocol::kVoiceUnnamed);  // the shout or power it has ready
			return gear;
		}

		// A mount of ours to share as our spawn when it is a runtime reference: ridden by ours, or our player's last horse.
		bool OurMount(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if (RiddenByOf(a_actor, a_player) == RiddenBy::kOurs) {
				return true;
			}
			const auto last = a_player ? a_player->QLastRiddenMount().get() : RE::NiPointer<RE::Actor>{};
			return last && last.get() == a_actor;
		}

		// Our spawn's end, seen later than it came (LeftSpawn::Ended).
		void EndedSince(const Key& a_key)
		{
			endedSpawns.insert(a_key);
			theDead.Ended(a_key);
			OurIdGone(a_key.id);
			if (const auto made = ourMade.find(a_key.id); made != ourMade.end() && made->second.rules.phase == MadeRules::Phase::kShared) {
				MadeRules::Again(made->second.rules);  // the server forgets what made it with the end: said again if it stands
			}
		}

		// Our spawns let go of: still somewhere, or ended with nothing under their id.
		void TendLeft()
		{
			for (const auto id : leftSpawns.Ends(
					 // its release goes first: a friend's game may keep its copy of a made one as its own by that
					 [](std::uint32_t a_id) { return Runs(Key{ a_id, ourId }); },
					 [](std::uint32_t a_id, std::uint32_t a_handle) {
						 const auto held = a_handle != 0 ? RE::TESObjectREFR::LookupByHandle(a_handle) : nullptr;
						 return held && held->GetFormID() == a_id && !held->IsDeleted();
					 },
					 [](std::uint32_t a_id) { return !FormIds::IsRuntime(a_id) || IdHeld(a_id); })) {
				EndedSince(Key{ id, ourId });
			}
		}

		// What keeps a load-order NPC this game's though its cell has left the scene (NpcRules::Held).
		NpcRules::Held HeldHere(RE::Actor* a_actor, RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			const Key  key{ a_actor->GetFormID(), 0 };
			const auto owner = owners.find(key);
			const auto npc = loaded.find(key);
			return { .followsUs = FollowsUs(a_actor, a_player),
				.runHere = owner != owners.end() && owner->second == ourId,
				.fighting = FoughtLately(key.id, a_now),
				.ridden = RiddenByOf(a_actor, a_player) == RiddenBy::kOurs,
				.inPair = (!a_actor->IsDead() && (a_actor->IsInKillMove() || Pairs::Held(a_actor))) || (npc != loaded.end() && npc->second.moveKill),
				.crashing = npc != loaded.end() && npc->second.crash.Active() };
		}

		// The actors that show friends' spawns here.
		std::set<RE::FormID> SpawnCopies()
		{
			std::set<RE::FormID> spawnCopies;
			{
				std::scoped_lock l{ copyLock };
				for (const auto& [key, copy] : copies) {
					if ((copy.spawned || copy.twin) && copy.actorId != 0) {
						spawnCopies.insert(copy.actorId);  // a twin too: our own NPC, showing a friend's
					}
				}
			}
			return spawnCopies;
		}

		// The actors in high and middle-high process, and our player's commanded actors as its own process lists them
		// (MiddleHighProcessData::commandedActors, +0x100: every summon, raised corpse and thrall the engine counts as
		// the player's), so a summon not in either process list yet is found all the same (the rig's summons were
		// in no `npcs list` after the pad's cast and the console's).
		std::vector<RE::ActorHandle> ActorsToScan(RE::ProcessLists* lists, RE::PlayerCharacter* player)
		{
			std::vector<RE::ActorHandle> scanned;
			scanned.reserve(lists->highActorHandles.size() + lists->middleHighActorHandles.size() + 8);
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				scanned.insert(scanned.end(), handles->begin(), handles->end());
			}
			std::size_t commanded = 0, commandedOutside = 0;
			if (const auto process = player->GetActorRuntimeData().currentProcess; process && process->middleHigh) {
				for (const auto& data : process->middleHigh->commandedActors) {
					++commanded;
					if (std::ranges::none_of(scanned, [&](const RE::ActorHandle& a_h) { return a_h.native_handle() == data.commandedActor.native_handle(); })) {
						++commandedOutside;
						scanned.push_back(data.commandedActor);
					}
				}
			}
			counts.ourCommanded = commanded;
			counts.ourCommandedOutside = commandedOutside;
			return scanned;
		}

		// Whether one made as this game ran, or a horse of ours, is shared as our spawn now. madeSeen: ours that nobody commands, seen loaded.
		// madeHere: ends one a friend's NPC's copy made here.
		bool SharesMade(const RE::NiPointer<RE::Actor>& actor, RE::FormID id, bool ourHorse, bool lentToUs, RE::PlayerCharacter* player, std::set<RE::FormID>& madeSeen,
			const std::function<bool(RE::Actor*)>& madeHere, Clock::time_point a_now)
		{
			// Another being under the form id of one of ours that the engine deleted since the last scan: not that one.
			// The old one goes now, as deleted, and its end is said; the next scan finds the new one.
			const auto before = loaded.find(Key{ id, ourId });
			const auto madeBefore = ourMade.find(id);
			if ((before != loaded.end() && NpcRules::Reborn(before->second.handle.get().get(), actor.get())) ||
				(madeBefore != ourMade.end() && NpcRules::Reborn(madeBefore->second.handle.get().get(), actor.get()))) {
				logs::info("NPCs: {:08X} is another NPC now, made under the form id of a spawn of ours that is gone: the old one's end first", id);
				return false;
			}
			// Another NPC than the one of ours let go of under this id: that one's end goes out this frame, before
			// anything of this one, which may not be shared yet.
			if (leftSpawns.Seen(id, actor->GetHandle().native_handle(), BaseOf(actor.get()), actor->IsDead())) {
				EndedSince(Key{ id, ourId });
			}
			// Made as this game ran: shared as our spawn when our player or an NPC we run commands it (every
			// summon, raised corpse and thrall, whoever cast it), or a horse of ours (NpcRules::SharedRuntime).
			// One nobody commands (a quest's created alias, an encounter's, a script's) is said to the server
			// with what made it first (SeeMade): shared as our spawn once it answers so, or left showing the
			// friend's NPC it is the twin of (docs/DESIGN.md, "Run-time NPCs").
			const auto commander = CommanderOf(actor.get(), player);
			if (!ourHorse && !lentToUs && !loaded.contains(Key{ id, ourId }) && !NpcRules::SharedRuntime(commander, OurMount(actor.get(), player))) {
				if (commander == NpcRules::Commander::kNobody) {
					madeSeen.insert(id);
					if (SeeMade(actor.get(), a_now) != MadeRules::Seen::kShare) {
						return false;
					}
				} else {
					// One a stand-in or another game's NPC's copy made here: ended after the loop, never shared.
					if (commander != NpcRules::Commander::kOther || !madeHere(actor.get())) {
						++counts.unshared;
					}
					return false;
				}
			} else if (commander == NpcRules::Commander::kNobody && ourMade.contains(id)) {
				madeSeen.insert(id);
				static_cast<void>(SeeMade(actor.get(), a_now));  // shared: kept, nothing to say
			}
			return true;
		}

		// One found loaded here, as it is now.
		void NoteLoaded(const Key& key, RE::FormID id, const RE::NiPointer<RE::Actor>& actor, bool deathOwed, Clock::time_point a_now)
		{
			auto& npc = loaded[key];
			const NpcRules::LeftSpawn asIs{ key.IsSpawn() ? BaseOf(actor.get()) : 0, key.IsSpawn() && actor->IsDead() };
			if (npc.id != id) {
				npc = Loaded{ .handle = actor->GetHandle(), .id = id };
			}
			npc.asLeft = asIs;
			npc.kind = KindOf(actor.get());
			npc.seen = a_now;
			if (!npc.space || NpcRules::OursHere(ReadOurs(actor.get())).drawn) {
				npc.space = SpaceNow(actor.get());  // not as it goes: one held here a while may still be listed on the other side of its door
			}
			npc.deathOwed = deathOwed;
			if (!actor->IsDead() && !Reanimated(actor.get())) {
				const auto owner = owners.find(key);
				npc.aliveUnrun = owner == owners.end() || owner->second == ourId;
				npc.life = key.IsSpawn() ? 0 : SharedRolls::AliveHere(id);
			}
		}

		// Gone from this game's loaded world: one we ran is let go of (the next scan of the others' games claims it), but for
		// one that went by itself.
		void ForgetUnseen(const std::set<Key>& found)
		{
			for (auto it = loaded.begin(); it != loaded.end();) {
				if (!found.contains(it->first)) {
					GoesAway(it->first, it->second);
					{
						std::scoped_lock l{ raiseLock };
						raises.Unloaded(it->second.id);
					}
					// Our own spawn deleted by our engine, not unloaded: a summon's end (SummonCreatureEffect::Finish +5E3540,
					// AE ID 34991, SetDelete at once for one in a lower process; for one in a high process the fade it starts,
					// +6FE170, AE ID 39456, does it as the fade ends, +6FE1F0, AE ID 39457). Its handle no longer finds it
					// once the reference is freed (its form id may be another spawn's by then), or finds it flagged deleted.
					if (it->first.IsSpawn() && it->first.spawner == ourId) {
						const auto held = it->second.handle.get();
						// One of the load order out of memory is only not loaded.
						const bool lost = !held || held->GetFormID() != it->second.id;
						if (lost ? !NpcRules::OfLoadOrder(it->first) : held->IsDeleted() || givenBack.contains(it->second.id)) {
							leftSpawns.Forget(it->second.id);
							if (Runs(it->first)) {
								deletedSpawns.insert(it->first);  // said with its release
								theDead.Ended(it->first);
								OurIdGone(it->second.id);
							} else {
								EndedSince(it->first);  // let go of, come back to and not run again (a dead horse of ours)
							}
						} else {
							leftSpawns.Leave(it->second.id, it->second.handle.native_handle(), it->second.asLeft);
						}
					}
					it = loaded.erase(it);
				} else {
					++it;
				}
			}
		}

		void Scan(Clock::time_point a_now)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player) {
				return;
			}
			std::erase_if(givenBack, [](const auto& a_one) {
				const auto actor = a_one.second.get();
				return !actor || actor->GetFormID() != a_one.first;  // its id may be another's next
			});
			const auto spawnCopies = SpawnCopies();
			std::set<RE::FormID> madeSeen;  // our run-time NPCs nobody commands, seen loaded (TendOurMade)
			std::set<Key>     found;
			std::vector<MadeOne> made;  // ended after the loop (EndMades): nothing in it changes the lists it walks
			// One a stand-in or another game's NPC's copy commands here (its own AI's conjuring, reanimating or commanding, a
			// cast the effect hook did not see) is ended: that game makes the real one (SpellRules::EndsMade).
			const auto madeHere = [&](RE::Actor* a_actor) {
				if (!Up(a_actor)) {
					return false;
				}
				const auto by = a_actor->GetCommandingActor();
				if (!by || by.get() == player) {
					return false;
				}
				const auto kind = MadeByOf(by.get());
				if (!SpellRules::EndsMade(kind)) {
					return false;
				}
				if (made.size() < Protocol::MAX_NPCS) {
					made.push_back({ a_actor->GetHandle(), a_actor->GetFormID(), by->GetHandle(), kind });
				}
				return true;
			};
			const auto scanned = ActorsToScan(lists, player);
			{
				for (const auto& handle : scanned) {
					const auto actor = handle.get();
					if (!actor || actor.get() == player || actor->IsDeleted() || actor->IsDisabled() || !actor->Is3DLoaded()) {
						continue;
					}
					const auto id = actor->GetFormID();
					if (spawnCopies.contains(id) || RemotePlayers::IsOurs(actor.get()) || RemotePlayers::IsPutBy(id)) {
						continue;  // our stand-ins and the copies we placed are no NPC of this game's, nor is one that left with its cell
					}
					if (givenBack.contains(id) || Horses::IsLent(id)) {
						continue;  // a friend's we rode, on its way out; or our own while a friend rides it: their game says that one
					}
					const bool lentToUs = borrowing && borrowing->id == id;
					const bool ourHorse = Horses::Name(actor.get());
					if (!ourHorse && Horses::IsUnseen(id)) {
						continue;  // a friend's own is seen in its place: nobody's to run here
					}
					bool deathOwed = false;
					if (!FormIds::IsRuntime(id)) {
						const auto read = ReadOurs(actor.get());
						auto       holds = HeldHere(actor.get(), player, a_now);
						if (!NpcRules::HereToRun(read, holds)) {
							const auto before = loaded.find(OwnKey(id));
							const bool dead = actor->IsDead() && !Reanimated(actor.get());
							const auto owner = owners.find(OwnKey(id));
							const bool friendRuns = owner != owners.end() && owner->second != ourId;
							holds.deathOwed = deathOwed = leftBehind.Owes(id, dead, before != loaded.end() && before->second.aliveUnrun, dead ? LastKill(id) : NpcRules::Kill{}, friendRuns, sessionDead.contains(OwnKey(id)), a_now);
							if (!NpcRules::HereToRun(read, holds)) {
								continue;  // in a cell our player left, which the engine only keeps in its buffer: let go of below
							}
						}
					}
					Key key{ id, 0 };
					if (FormIds::IsRuntime(id) || ourHorse) {
						if (!SharesMade(actor, id, ourHorse, lentToUs, player, madeSeen, madeHere, a_now)) {
							continue;
						}
						key.spawner = ourId;
					} else {
						// An NPC of the load order (a corpse of the world raised, a thrall, a commanded creature) that a
						// stand-in or another game's NPC's copy commands here: its raise or command ended after the loop,
						// never the NPC (it stays this world's, found and shared as any other).
						static_cast<void>(madeHere(actor.get()));
					}
					found.insert(key);
					NoteLoaded(key, id, actor, deathOwed, a_now);
				}
			}
			leftBehind.ScanDone();
			EndMades(made, a_now);
			TendOurMade(madeSeen, a_now);
			TendLeft();
			ForgetUnseen(found);
		}

		bool Runs(const Key& a_key)
		{
			const auto it = owners.find(a_key);
			return it != owners.end() && it->second == ourId;
		}

		// What becomes of a_actor, alive here and dead in the session, when it may be a leader of a story somebody stands apart in
		// (StoryLives.h). Asked before every kill for the session's word: the engine's kill that ignores the essential flag
		// (+6A1170), and the plain one, which knocks an essential one down each time.
		StoryLives::Word StoryWord(const Key& a_key, RE::Actor* a_actor)
		{
			if (a_key.IsSpawn() || a_actor->GetFormID() != a_key.id) {
				return StoryLives::Word::kKills;  // another's, or a copy placed for one who is elsewhere: no one of our world
			}
			const bool before = storyLeft.Has(a_key.id);
			const bool essential = EssentialNow(a_actor);
			const auto base = EssentialBase(a_actor);
			const auto word = storyLeft.Judge(a_key.id, QuestSync::StoryHolds(a_actor, essential), essential, base && base->IsEssential());
			if (before && word == StoryLives::Word::kKills) {
				logs::info("NPCs: {:08X}, dead in the session and left alive here, is protected here no more, and our player is on the group's side: the session's word counts", a_key.id);
			}
			if (word == StoryLives::Word::kLeaves && !before) {
				logs::info("NPCs: {:08X} is dead in the session and lives here: left alive, never run. A story of two sides holds it, and not everybody is on one side of it", a_key.id);
			}
			return word;
		}

		// Of the NPCs here, who was seen essential, and which copies are of a story each world has to itself: for the kill hook. Main
		// thread, not under copyLock (QuestSync::StoryHolds takes the lock of an actor's aliases).
		void NoteStory()
		{
			std::vector<std::uint32_t> story, guarded;
			if (QuestSync::AnyStoryPeople()) {
				std::vector<RE::NiPointer<RE::Actor>> shown;
				{
					std::scoped_lock l{ copyLock };
					for (const auto& [key, copy] : copies) {
						if (copy.actorId != 0 && !copy.spawned && copy.actorId == key.id) {
							if (auto actor = copy.handle.get(); actor && actor->GetFormID() == copy.actorId) {
								shown.push_back(std::move(actor));
							}
						}
					}
				}
				for (const auto& [key, npc] : loaded) {
					if (const auto actor = npc.handle.get(); actor && actor->GetFormID() == npc.id && !key.IsSpawn()) {
						static_cast<void>(QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())));  // remembered, whoever runs it
					}
				}
				for (const auto& actor : shown) {
					if (const auto hold = QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())); hold.whose == StoryLives::Whose::kWorlds) {
						story.push_back(actor->GetFormID());
						if (hold.guarded) {
							guarded.push_back(actor->GetFormID());
						}
					}
				}
			}
			static_cast<void>(storyCopyIds.Assign(story));  // (past its room: held for the runner's word, as any other)
			static_cast<void>(storyGuardedIds.Assign(guarded));
		}

		// Our copy of a_key follows its runner's crashing body (NpcRules::HoldsDeath): the session's death waits for the crash.
		bool CrashHeld(const Key& a_key, Clock::time_point a_now)
		{
			std::scoped_lock l{ copyLock };
			const auto       it = copies.find(a_key);
			return it != copies.end() && NpcRules::HoldsDeath(it->second.crashAt, it->second.flyingAt, a_now);
		}

		// The NPCs our player's open menus are about, which stay with this game however long its world stands still
		// (NpcRules::Facts::held): whom they talk with (a merchant's or a trainer's menu opens over the talk), the merchant,
		// and whose things the container menu shows (a pocket, a follower's).
		std::unordered_set<RE::FormID> HeldByMenus()
		{
			std::unordered_set<RE::FormID> out;
			if (const auto target = Conversations::TalkTarget(); target != 0) {
				out.insert(target);
			}
			if (const auto topics = RE::MenuTopicManager::GetSingleton()) {
				if (const auto speaker = topics->speaker.get()) {
					out.insert(speaker->GetFormID());
				}
			}
			const auto ui = RE::UI::GetSingleton();
			const auto add = [&](RE::RefHandle a_handle) {
				if (const auto ref = RE::TESObjectREFR::LookupByHandle(a_handle)) {
					out.insert(ref->GetFormID());
				}
			};
			if (ui && ui->IsMenuOpen(RE::BarterMenu::MENU_NAME)) {
				add(RE::BarterMenu::GetTargetRefHandle());
			}
			if (ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)) {
				add(RE::ContainerMenu::GetTargetRefHandle());
			}
			return out;
		}

		// What the session makes of one that lives or lies here, and what follows of it: a raise on purpose ends the session's death, and a spawn
		// under a dead one's form id has no part in that death.
		CopyHealth::DeadLooks LooksHere(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, bool ours, bool reanimated, Clock::time_point a_now)
		{
			bool       raisedHere = false;
			std::optional<CopyHealth::Raises::Word> word;
			{
				std::scoped_lock l{ raiseLock };
				raisedHere = raises.Look(npc.id, actor->IsDead(), reanimated, a_now);
				word = raises.Told(npc.id, actor->IsDead(), reanimated, sessionDead.contains(key), a_now);
			}
			if (word && sessionDead.contains(key)) {
				const bool shared = QuestSync::SharesQuest(word->quest);
				const bool counts = theDead.RaisedBy(key, *word, shared);
				logs::info("NPCs: {:08X} lives here by a stage of the quest {:08X} ({}){}", key.id, word->quest, word->friends ? "a friend's" : "ours",
					counts ? "" : shared ? ": not the session's raise" : ": a quest of one's own, so what was seen here tells");
				raisedHere = CopyHealth::RaisedOnPurpose(raisedHere, counts, shared);
			}
			const auto looks = CopyHealth::LookOfDead(actor->IsDead(), reanimated, ours, npc.deathSent, raisedHere);
			// Raised here on purpose (a quest's Resurrect, the console's resurrect: CopyHealth::Raises), in whichever game:
			// the session's raise. It lives here from now; this game asks to run it (as a fight) and, once it does, its
			// health says it lives, which ends the session's death in every game (the server's too) and raises its copies.
			if (raisedHere && looks == CopyHealth::DeadLooks::kSessionsRaise && sessionDead.contains(key)) {
				++counts.sessionRaises;
				logs::info("NPCs: {:08X} is dead in the session and was raised here (a script's or the console's): the session's raise{}", key.id,
					ours ? ", said now" : ", said once this game runs it");
				theDead.Rose(key);
				deadHere.Forget(npc.id);
				SharedRolls::Lives(key.id);
				health.erase(key);  // a copy's runner's death kills it here no more
				npc.deathSent = false;
				npc.reporter.Reset();
				npc.raisedUnrun = !ours;
			}
			if (theDead.Born(key, looks, ourId)) {
				logs::info("NPCs: our spawn {:08X} lives under the form id of one that died before: that death is not its own", key.id);
			}
			if (npc.raisedUnrun) {
				if (ours || actor->IsDead()) {
					npc.raisedUnrun = false;
				} else {
					NoteFight(npc.id, a_now);  // asked for until it is ours
				}
			}
			return looks;
		}

		// One the session has dead that lives here is killed. True: it is not asked for this time.
		bool KillsForSession(const Key& key, const Loaded& npc, const RE::NiPointer<RE::Actor>& actor, CopyHealth::DeadLooks looks, bool reanimated, Clock::time_point a_now)
		{
			// The session has it dead (a death said while it was not loaded here, or before we joined) and it lives
			// here: killed, not asked for (CopyHealth::KillsOnLoad: the host's game keeps its own save's word). A kill
			// that does not take is tried again, the engine's kill then the one that ignores the essential flag; one seen
			// dead here that lives again by no word of the session's (this game's respawn of its cell, a script's or the
			// console's raise in a game that does not run it) is killed again (CopyHealth::DeadHere). Never killed again:
			// - a deliberate raise in any game (CopyHealth::Raises: the engine's resurrect, or one seen dead here that
			//   rose while it stayed loaded), or a raise in the game that runs it of one it saw die while it ran it: the
			//   session's raise, which SendFates says (its health) once this game runs it, and the session has it alive
			//   again;
			// - a body a spell or an effect has up for a while (Reanimated: a thrall, a zombie): the caster's summon,
			//   looked at as the body it still is, and never run.
			// (CopyHealth::LookOfDead)
			if (theDead.Kills(key, looks, ourId == hostId)) {
				const bool alive = looks == CopyHealth::DeadLooks::kRisen;
				if (alive && StoryWord(key, actor.get()) != StoryLives::Word::kKills) {
					return true;  // our own story's: never asked for, as one given up
				}
				// A copy here its runner's death just found alive: TendCopyHealth kills it, this same frame, by whom its runner
				// said (once out of a kill move or a crash). Killed here first it would die by nobody when it was our player's.
				if (const auto copy = health.find(key); CopyHealth::LeftToCopy(alive, copy != health.end() ? &copy->second : nullptr, healthLooks)) {
					return true;
				}
				// (one in a kill move or another pair is left to it, and a copy whose runner's body crashes is left to its
				// crash, and either is killed after if it lives; meanwhile it stays here, never asked for, so nobody takes
				// over a falling body)
				if (!alive || NpcRules::KillsSessionDeadNow(actor->IsInKillMove() || Pairs::Held(actor.get()), CrashHeld(key, a_now))) {
					const auto risenBefore = deadHere.risen;
					switch (deadHere.Look(npc.id, alive, a_now)) {
					case CopyHealth::DeadDo::kKill:
						{
							++counts.killsOnLoad;
							const auto& death = sessionDead[key];
							const auto  by = RemotePlayers::StandInOf(death.killer);
							const auto  tries = deadHere.Tries(npc.id);
							if (tries == 1) {
								logs::info("NPCs: {:08X} is dead in the session (player {}'s kill) and lives here{}: killed", key.id, death.killer,
									deadHere.risen != risenBefore ? " again (it rose here after it died)" : " as it loaded");
							} else {
								logs::warn("NPCs: {:08X} is dead in the session and still lives here: killed again (try {} of {})", key.id, tries, CopyHealth::KILL_TRIES);
							}
							OnWord word;  // the session's word (a copy's kill passes the kill hook as its runner's death does)
							EndDeferredKill(actor.get());
							if (tries % 2 == 1) {
								ActionLog::Did("kill", actor);
								KillAsSaid(actor.get(), by.get());
							} else {
								ActionLog::Did("kill", actor);
								actor->KillImmediate();
							}
							break;
						}
					case CopyHealth::DeadDo::kGiveUp:
						logs::warn("NPCs: {:08X} is dead in the session but this game keeps it alive after {} kills: left alive here, never run (is it essential here only?)", key.id,
							CopyHealth::KILL_TRIES);
						break;
					case CopyHealth::DeadDo::kNothing:
						break;
					}
				}
				if (alive || reanimated) {
					return true;  // (a reanimated body is its caster's: never asked for, never run)
				}
			} else {
				deadHere.Forget(npc.id);
			}
			return false;
		}

		// A kill held here while another game ran it, which no blow explains (a script's: a quest here waits on that
		// death), and its runner never dealt: this game runs it now, so it is put on here. (Our own world's word, not the
		// session's: also for a leader of a story each world has to itself.)
		void PutOwedKill(const Key& key, const Loaded& npc, const RE::NiPointer<RE::Actor>& actor, RE::PlayerCharacter* player, Clock::time_point a_now)
		{
			if (const auto owed = OwedKill(npc.id, actor->IsDead(), a_now)) {
				logs::info("NPCs: {:08X} is ours now, and a script's kill held here while another game ran it is still owed: killed", key.id);
				if (!*owed) {
					NobodyKills(npc.id, a_now);
				}
				OnWord word;
				ActionLog::Did("kill", actor);
				actor->KillImpl(*owed ? player : nullptr, 0.0f, true, false);
			}
		}

		// All that is asked of one before it is decided whether to run it (NpcRules::Decide). held: whom an open menu of ours holds.
		NpcRules::Facts ClaimFacts(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, std::map<Key, std::uint32_t>::const_iterator owner, bool sayDeath, RE::PlayerCharacter* player,
			const std::unordered_set<RE::FormID>& held, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const std::vector<Protocol::PlayerState>& a_friends,
			std::optional<Clock::duration> a_stopped)
		{
			NpcRules::Facts facts;
			facts.owner = owner == owners.end() ? NpcRules::Owner::kNobody : owner->second == ourId ? NpcRules::Owner::kUs : NpcRules::Owner::kOther;
			if (facts.owner == NpcRules::Owner::kNobody) {
				npc.unownedSince = npc.unownedSince.value_or(a_now);
			} else {
				npc.unownedSince.reset();
			}
			facts.unownedSince = npc.unownedSince;
			facts.lastClaim = npc.lastClaim;
			facts.saidFollows = npc.saidFollows;
			const auto at = Read(actor.get());
			if (at && a_here && SameSpace(*at, *a_here)) {
				facts.ours = Distance(*at, *a_here);
			}
			for (const auto& state : a_friends) {
				if (at && SameSpace(*at, state)) {
					const auto d = Distance(*at, state);
					facts.nearestFriend = facts.nearestFriend ? (std::min)(*facts.nearestFriend, d) : d;
				}
			}
			const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
			// Not in a cell our player left: there it may have them as its target for as long as the buffer keeps it.
			if (target && target.get() == player && (key.IsSpawn() || NpcRules::OursHere(ReadOurs(actor.get())).drawn)) {
				NoteFight(npc.id, a_now);
			}
			// (or a script leads its boss here, and moves it too: one game runs both)
			const bool shaped = (actor->IsInCombat() || Bosses::AtRefuge(actor.get())) && Bosses::Shaped(actor.get());  // how far his script has come is known where he is run
			const bool ledHere = Fights::LeadsHere(actor.get()) || (shaped && facts.owner == NpcRules::Owner::kUs);
			facts.fighting = sayDeath || FoughtLately(npc.id, a_now, a_stopped) || ledHere;
			facts.ledThere = facts.fighting && !ledHere && facts.owner == NpcRules::Owner::kOther &&
							 FightRules::StaysInFight(Fights::Led(actor.get()) || Bosses::Shaped(actor.get()), Fights::Owed(npc.id) || actor->AsActorState()->IsWeaponDrawn());
			facts.sought = Crime::Concerned(npc.id);
			facts.sent = sentHere.contains(key);
			facts.staged = facts.owner == NpcRules::Owner::kUs && actor->IsGuard() && actor->GetCurrentScene() != nullptr;
			const auto ridden = RiddenByOf(actor.get(), player);
			facts.ridden = ridden == RiddenBy::kOurs;
			facts.riddenThere = ridden == RiddenBy::kTheirs;
			facts.followsUs = facts.ridden || (player && FollowsUs(actor.get(), player));
			facts.spawn = key.IsSpawn();
			facts.crashing = npc.crash.Active();
			facts.stopped = a_stopped;
			facts.held = sayDeath || held.contains(npc.id) || (a_stopped && facts.owner == NpcRules::Owner::kUs && actor->GetCurrentScene() != nullptr);
			// Our horse too, got off or not: a friend's game would have it on its own feet, and it would be gone from beside us.
			facts.held = facts.held || (a_stopped && facts.owner == NpcRules::Owner::kUs && OurMount(actor.get(), player));
			facts.cast = casts.contains(key);
			facts.inPair = !actor->IsDead() && (actor->IsInKillMove() || Pairs::Held(actor.get()));
			return facts;
		}

		// a_friends: those whose own world does not stand still (one in a menu takes no NPC over). a_stopped: how long ours has.
		void SendClaims(const SendFn& a_send, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const std::vector<Protocol::PlayerState>& a_friends,
			std::optional<Clock::duration> a_stopped)
		{
			const auto held = a_stopped ? HeldByMenus() : std::unordered_set<RE::FormID>{};
			std::size_t handedOver = 0;
			{
				std::scoped_lock l{ raiseLock };
				raises.Forget(a_now);
			}
			const auto           player = RE::PlayerCharacter::GetSingleton();
			Protocol::NpcClaims  msg;
			const auto           flush = [&] {
				if (!msg.claims.empty()) {
					counts.claims += msg.claims.size();
					a_send(Protocol::Encode(msg), true);
					msg.claims.clear();
				}
			};
			// The dialogue's speaker counts as a fight: talking takes an NPC over.
			if (const auto topics = RE::MenuTopicManager::GetSingleton()) {
				if (const auto speaker = topics->speaker.get()) {
					NoteFight(speaker->GetFormID(), a_now);
				}
			}
			for (auto& [key, npc] : loaded) {
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				const auto owner = owners.find(key);
				const bool ours = owner != owners.end() && owner->second == ourId;
				const bool reanimated = Reanimated(actor.get());
				const auto looks = LooksHere(key, npc, actor, ours, reanimated, a_now);
				if (KillsForSession(key, npc, actor, looks, reanimated, a_now)) {
					continue;
				}
				if (reanimated) {
					continue;  // the same of one the session has no death of, or whose death this game said (KillsOnLoad)
				}
				if (ours) {
					PutOwedKill(key, npc, actor, player, a_now);
				}
				// A body is nobody's to run, unless we ran it as it died (its death is ours to say), or it died here while
				// nobody ran it, after this game saw it alive this session (whoever's blow it was: our player's, an NPC's we
				// run, a trap's): then its death is this game's to say, so it is asked for as a fight and said once granted
				// (SendFates). Refused, another game runs it: a copy here, whose killing blow goes there if our player
				// killed it (CopyHealth::Seen::killedByUs), and which is raised if not. One that died here as a copy is
				// its runner's to say, never ours. One that died in a cell our player left is asked for whoever runs it.
				bool sayDeath = false;
				if (actor->IsDead() && !ours) {
					if (!NpcRules::SaysDeath(owner != owners.end(), npc.aliveUnrun, sessionDead.contains(key), npc.deathOwed)) {
						continue;
					}
					sayDeath = true;
				}
				const auto facts = ClaimFacts(key, npc, actor, owner, sayDeath, player, held, a_now, a_here, a_friends, a_stopped);
				if (facts.owner == NpcRules::Owner::kNobody && placeOwed.contains(key)) {
					continue;
				}
				const auto ask = NpcRules::Decide(facts, a_now);
				if (ask == NpcRules::Ask::kNone) {
					continue;
				}
				npc.lastClaim = a_now;
				if (ask == NpcRules::Ask::kFollower) {
					npc.saidFollows = a_now;
				} else if (ask == NpcRules::Ask::kHave || ask == NpcRules::Ask::kRelease) {
					npc.saidFollows.reset();  // the book holds it as no follower of ours after this
				}
				if (ask == NpcRules::Ask::kRelease && a_stopped) {
					++handedOver;
				}
				msg.claims.push_back({ key, NpcRules::WhyOf(ask) });
				if (msg.claims.size() >= Protocol::MAX_NPC_CLAIMS) {
					flush();
				}
			}
			flush();
			if (handedOver != 0) {
				counts.handedInMenu += handedOver;
				logs::info("NPCs: our world has stood still for {:.0f} s (a menu): {} NPC(s) near a friend let go of for their game to run", std::chrono::duration<float>(*a_stopped).count(),
					handedOver);
			}
		}

		bool WithAFriend(RE::Actor* a_actor, const std::vector<Protocol::PlayerState>& a_friends)
		{
			const auto at = a_friends.empty() ? std::nullopt : Space(a_actor);
			return at && std::ranges::any_of(a_friends, [&](const Protocol::PlayerState& a_friend) { return SameSpace(*at, a_friend); });
		}

		// The NPCs we run: their states at their rate, their gear when it changed, and their events as they came.
		void SendOurs(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends)
		{
			Protocol::NpcStates states;
			const auto          flush = [&] {
				if (!states.npcs.empty()) {
					counts.statesSent += states.npcs.size();
					a_send(Protocol::Encode(states), false);
					states.npcs.clear();
				}
			};
			std::unordered_set<RE::FormID> run;
			for (auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				run.insert(npc.id);
				if (a_now >= npc.nextGear) {
					npc.nextGear = a_now + GEAR_EVERY;
					auto gear = GearOf(actor.get(), key);
					if (gear != npc.sentGear) {
						a_send(Protocol::Encode(gear), true);
						npc.sentGear = std::move(gear);
						++counts.gearSent;
					}
				}
				// A body's place is its fall's (shared with deaths), not a walk's; but one that died flying is followed while
				// it falls and slides (NpcRules::Crash), so its copies die where it comes to rest.
				const bool dead = actor->IsDead();
				if (dead) {
					if (!npc.crash.Started() && npc.flying) {
						logs::info("NPCs: {:08X} died flying: its copies follow its body until it lies still", npc.id);
					}
					npc.crash.Died(npc.flying, a_now);
				} else {
					npc.flying = Flying(actor.get());  // each frame, not with its states: they are a second apart where no friend is
					if (npc.crash.Started()) {
						npc.crash.Reset();
					}
				}
				const bool due = a_now >= npc.nextState;
				if ((dead && !npc.crash.Active()) || !NpcRules::SendsNow(due, npc.alone, !due && npc.alone && WithAFriend(actor.get(), a_friends))) {
					continue;
				}
				auto state = Read(actor.get());
				if (!state) {
					continue;
				}
				if (dead && !npc.crash.Follow(state->x, state->y, state->z, a_now)) {
					++counts.crashes;
					logs::info("NPCs: {:08X}'s body lies still: its copies die there", npc.id);
					continue;
				}
				const auto graph = GraphOf(actor.get(), npc.kind, dead);
				if (std::exchange(npc.landing, graph.landing) != graph.landing && flightsLogged++ < FLIGHTS_LOGGED) {
					logs::info("NPCs: {:08X}, run here, {}", npc.id, graph.landing ? "lands" : npc.flying ? "lands no more, and flies" : "is down");
				}
				std::optional<float> nearest;
				const auto           consider = [&](const Protocol::PlayerState& a_player) {
					if (SameSpace(*state, a_player)) {
						const auto d = Distance(*state, a_player);
						nearest = nearest ? (std::min)(*nearest, d) : d;
					}
				};
				for (const auto& friendState : a_friends) {
					consider(friendState);
				}
				const auto every = NpcRules::SendEvery(actor->IsInCombat(), nearest, npc.crash.Active());
				npc.alone = !nearest;
				npc.nextState = NpcRules::NextState(a_now, npc.nextState, every);
				state->sequence = sequences.Next(key);
				state->sentMs = Protocol::SentMs(a_now);
				states.npcs.push_back({ key, BaseOf(actor.get()), *state, graph });
				if (states.npcs.size() >= Protocol::MAX_NPC_STATES) {
					flush();
				}
			}
			flush();

			// The events the hook heard of the ones we run, and from now on those of the ones we run now.
			std::vector<Heard> events;
			{
				std::scoped_lock l{ eventLock };
				events.swap(heard);
				runIds = std::move(run);
				recording.store(runIds.size(), std::memory_order_relaxed);
			}
			if (events.empty()) {
				return;
			}
			std::unordered_map<RE::FormID, Key> keyOf;
			for (const auto& [key, npc] : loaded) {
				keyOf.emplace(npc.id, key);
			}
			Protocol::NpcActions actions;
			for (auto& event : events) {
				const auto key = keyOf.find(event.id);
				if (key == keyOf.end() || !Runs(key->second)) {
					continue;
				}
				if (SpellRules::CastEvent(event.event)) {
					++loaded[key->second].castsSent;
				}
				pairActionsSent += PairRules::PairEvent(event.event) ? 1 : 0;  // (Pairs::EventsStay keeps them: the rig reads 0)
				actions.actions.push_back({ key->second, event.sentMs, std::move(event.event), event.stagger });
				if (actions.actions.size() >= Protocol::MAX_NPC_ACTIONS) {
					counts.actionsSent += actions.actions.size();
					a_send(Protocol::Encode(actions), true);
					actions.actions.clear();
				}
			}
			if (!actions.actions.empty()) {
				counts.actionsSent += actions.actions.size();
				a_send(Protocol::Encode(actions), true);
			}
		}
	}
}
