# TLA+ specifications of SkyrimCoop's sync logic

Small TLA+ models of the parts of the sync where games, the server and the engine take turns, checked with TLC by
`.github/workflows/tla.yml`. Each spec models what the code **does**: each action names the code it stands for
(file and function, and the engine call by its address where the engine's behaviour matters), and a violation is a
sequence of events the code allows. A finding here is a **hypothesis**: it says the code allows the sequence, not that a
game reaches it. None of them is seen in a game yet; each has a rig recipe below and is rig-checked next round. A
finding counts as real once it is reproduced in two games.

The engine's behaviour each spec leans on was read in the game's own code; the specs cite it by address (`+RVA`) and
id only.

## Running

TLC runs in CI (tla.yml: tla2tools.jar v1.7.4, checked against its sha256, Java 17). By hand, with a JDK and that jar:

```sh
export TLA2TOOLS=/path/to/tla2tools.jar
sh specs/tla/run.sh SavePath SavePath_Ride.cfg   # one model; TLC's output in specs/tla/traces/SavePath_Ride.out
sh specs/tla/runall.sh                           # every model of models.txt, each checked against what it must give
sh specs/tla/runall.sh SavePath_Ride KillLoot_KeepOut   # only those
```

`models.txt` lists every model with its time limit and what it must give: `pass`, or `violates <Invariant>` for a known
finding (TLC must still find it; one that stops violating means the code or the spec changed, and this README needs
updating with it). A `.cfg` per scenario; where a fix is suggested, a `Fix` model checks the spec with it (`Fixes`
constant) and must pass.

## The specs

| Spec | Models | Checks |
| --- | --- | --- |
| `SavePath` | One game's stand-ins through a save and a load: the frame's "gone from the world" check (an `ActorHandle`, which never names a later actor under the same id), `RemotePlayers` BeforeSave (KeepOutOfSave's temporary flag, TakeAway, the graveyard's `Tend(true)`, PutPresetBack), WriteCoSave, ForgetStandIns, AfterLoad (send out named actors, sweep preset actors), TakeFlagsOff, the graveyard's steps, rides (`Riding::Release`, `RideRules` Leave), cell unload and load (`Retire` Lost). Engine: AddChange +616CE0 skips bit 14; unload +2DC620 and +64DAB0; the form map +1E5D60. | `NoRuntimeBaseSaved`: no actor on a run-time base in a save. `NoStandInSaved`, `SavedAreNamed`: each actor a save holds is named by its co-save. `OneStandIn`: at most one live stand-in per friend. |
| `DeathLoad` | `SaveGuard`'s pick of the save a death reloads (`SaveGuardRules` ForDeath) against the engine's own reload (+7600F0, ID 40748; +7544B0, ID 40559), the save list's fill (+624B40), new games (+624840 draws an unused character id). | `DeathLoadsOwn`: a death never loads another character's save. |
| `KillLoot` | A spawn killed in the host's game (A) and its copy in the joiner's (B): the copy's death (CopyHealth), NpcSync's block lifted on death, the keep of the copy's body (`NpcRules` KeepsSpawnBody, 300 s), raise (CopyHealth revive), container menus, `LootSync` (queue, frame read, keyed by spawner via `NpcSync::KeyOf`; frame before NpcSync's), the server passing moves on, NpcSync BeforeSave taking spawn copies away. | `NoDupeAtRest`, `NoLossAtRest`: each stack once in the session at rest. `BodiesAgreeAtRest`. `NoLiveCopyActivated`: a living copy is never activated. |
| `DropSave` | One dropped item, two games, the joiner saving and loading: claims (`DropSync` TendClaims), the server's grant (`common/Drops`), `DropSync::Gone` (picked at once, or given back when the copy is gone), TendGrants (JudgeTake), BeforeSave (JudgeTakeAtSave), AfterLoad (copies, grants and claims forgotten; the session's list of what lies there kept) and the server's record reconcile (kDropRecord, `DropStore::Reconcile`). Picking up is taken as one step (the copy is out of the world once ActivateRef +2F11B0 returns, as DropSync's comment says). | `ExactlyOneAtRest`: the item is held by exactly one player or lies in the session. |
| `NpcBlow` | Who runs an NPC (the server's `NpcBook` claims, kNpcOwners), a player's blow on a copy (kNpcHits routed by `NpcFates::RouteHit`), the runner dealing it (`NpcSync::Hits`, answers before healths), the server passing answers on only from the runner or the one that ran it lately (`RanLately`) and healths only from the runner (`Said`), takeover (`NpcSync::Owners`: health.erase, blows in flight standing; `NpcBook::Claim`'s TAKEOVER_COOLDOWN taken to outlast every message of the last hand-over; its "runner's player fought it lately" refusal is not modelled), release, unanswered hits given back. 2 to 3 games. | `BlowsCount`: at rest the NPC's health is less exactly the blows dealt. `CopiesAgree`: every game shows the runner's health at rest. |
| `SeatLoop` | One copy's seat (`SitRules::Seat::Step`, run each tick by Furniture): rounds (activate, console at 2 s, 8 s rounds, 5 s gaps, 3 rounds), stalls (6 s), out of furniture (stand, quick, free). Time in 1 s steps. The engine gets it in (+7CCDB0, +7CCEA0), stalls, gets it up; optionally its own AI gets it up or sits it elsewhere. | `ActsBounded`: while its runner's sit does not change, the rule asks the engine for a few acts at most. |

Not modelled here: the foe rule of stand-ins (`StandInPeace`: IsFoe, CalmBook, TurnOn) and `QuestSync`. QuestSync does
not follow the Fallout 4 mod's shape (its server book only grows; a host reset clears it and counts resets owed to the
others, and a game's reports are dropped while one is owed), so the F4 QuestStage and JoinSync specs do not carry over;
a spec of the reset barrier is a next step.

## Results

What each model gives (CI, TLC 1.7.4, 4 workers). For a pass, the distinct states of the full search; for a violation, the
length of the trace TLC printed (the shortest it found first; it can differ from run to run with several workers):

| Model | Expected | States, or trace |
| --- | --- | --- |
| SavePath_Calm | pass | 27,317 |
| SavePath_Ride | violates NoRuntimeBaseSaved (F1) | 4 steps |
| SavePath_FixRide | pass | 173,717 |
| SavePath_Unload | violates NoRuntimeBaseSaved (F2) | 4 steps |
| SavePath_FixUnload | pass | 1,244,469 (about 10 min) |
| SavePath_Lost | pass | 476,304 |
| DeathLoad_Calm | pass | 411 |
| DeathLoad_GameAlone | violates DeathLoadsOwn (the engine's own reload, which SaveGuard fixes) | 4 steps |
| KillLoot_Calm, KillLoot_HostLoots | pass | 33; 166 |
| KillLoot_Race | violates NoDupeAtRest (design limit, DESIGN.md) | 16 steps |
| KillLoot_KeepOut | violates NoDupeAtRest (F3) | about 10 steps |
| KillLoot_SaveRace | violates NoDupeAtRest (F4) | 9 steps |
| KillLoot_Raise | violates NoLiveCopyActivated (F5) | 6 to 7 steps |
| KillLoot_Fixed | pass | 160 |
| DropSave_Calm | pass | 2,577 |
| DropSave_Load | violates ExactlyOneAtRest (F10) | 12 steps |
| DropSave_FixLoad | pass | 24,617 |
| NpcBlow_Calm | pass | 1,818 |
| NpcBlow_Three | violates BlowsCount (F6) | 15 steps |
| NpcBlow_FixThree | pass | 534 |
| NpcBlow_OwnHit | violates BlowsCount (F7) | 9 steps |
| NpcBlow_FixOwnHit | pass | 3,670 |
| SeatLoop_Calm | pass | 205 |
| SeatLoop_Eject | violates ActsBounded (F8) | about 60 steps |
| SeatLoop_FixEject | pass | 4,429 |
| SeatLoop_AIPick | violates ActsBounded (F9) | about 30 steps |
| SeatLoop_FixAIPick | pass | 116 |

## Findings

Each is a hypothesis until reproduced in two games. Rig recipes follow the rig's rules: no teleport or injected
movement; the host saves or loads only in a step about saving, with its saves backed up and restored byte for byte.

| # | Spec, model | What the code allowed | Fix (in the code; its `Fix` model passes) |
| --- | --- | --- | --- |
| F1 | SavePath, `SavePath_Ride` | A stand-in in a ride at a save is written to the save on its run-time base. | Flag it before the ride check in `Tend`. |
| F2 | SavePath, `SavePath_Unload` | A stand-in left in a cell that unloads is put by with the cell's changes, and a later save holds it on its run-time base. | Each frame, drop the change record of stand-ins and graves whose cell is detached, so its unload keeps nothing of them. |
| F3 | KillLoot, `KillLoot_KeepOut` | Takes from a spawn's copy body after its 300 s keep runs out, with the menu still open, reach nobody: a dupe. | Keep the copy while our container menu shows it. |
| F4 | KillLoot, `KillLoot_SaveRace` | A take queued in the frame a save is made is read after the copy is taken away: a dupe. | Read LootSync's queue in BeforeSave before NpcSync's. |
| F5 | KillLoot, `KillLoot_Raise` | A spawn raised again stands in the other game as a copy without its activation block. | Set the block again when the copy revives. |
| F6 | NpcBlow, `NpcBlow_Three` | With three games, a blow the old runner deals as another game takes the NPC over is never in the new runner's NPC. | The server hands the runner's dealt blows with no health since to a game that takes the NPC over, and passes on one dealt after. |
| F7 | NpcBlow, `NpcBlow_OwnHit` | The runner's own player's blow, struck as another game takes the NPC over, is lost (its health word is refused). | Said also as an applied answer of its own, handed over or passed on like F6. |
| F8 | SeatLoop, `SeatLoop_Eject` | A copy that its own AI gets up while its runner sits is put back without end (seated resets its rounds). | Rounds start over only when the runner's sit changes. |
| F9 | SeatLoop, `SeatLoop_AIPick` | A copy whose own AI keeps sitting it in other furniture while its runner stands is taken out without end. | Keep the out tries and the let-go while the runner stands. |
| F10 | DropSave, `DropSave_Load` | A grant of a claim sent just before a load is picked up after the load, while the load's record lays the item out again: a dupe. | A claim carries the world's number (one more at each load), echoed by the grant; pick up only on a grant answering a claim made since the last load. |

### F1: a stand-in in a ride is saved on its run-time base

Events (SavePath_Ride): a friend mounts a horse; its stand-in mounts. The host saves. `BeforeSave`: the stand-in can't
stay (`Stays` is false while it rides), so `TakeAway` sends it out to the graveyard; `Riding::Release` asks for a quick
dismount, not yet free. `Tend(true)`: its ride check (`!rideFree && !disabledAt`, Release not done) returns before
`KeepOutOfSave` and `PutPresetBack`, so it keeps neither the temporary flag nor its preset. The engine writes it on the
run-time copy of its preset; the co-save names it, and a load sends it out, but the save itself holds an actor on a base
no load has.

Rig recipe: host and joiner in an exterior with a horse; the joiner mounts. Back up the host's saves. While the joiner's
stand-in is mounted (or mounting), the host quicksaves. The host's log should show the graveyard's line that the actor is
still in a ride and left as it is for this save. Load that save in the host (rig step about saving): look for the actor's
missing-base warning in the log and the stand-in or a faceless actor in the world. Restore the saves byte for byte.

Fix (SavePath_FixRide passes; `RemotePlayers.cpp` Tend): in `Tend(true)`, the actor is flagged (`KeepOutOfSave`, its preset
too, or its preset given back) before the ride check returns; counted as `keptInRide`.

Rig check: `ride` step 5 (keptInRide= rises across the host's save while the stand-in rides).

### F2: a stand-in put by with an unloaded cell is saved

Events (SavePath_Unload): a stand-in stands in a cell; the host travels away and the cell unloads; the engine puts the
actor by with the cell's changes (it carries no temporary flag between saves). The host saves: the actor is not in the
world, so BeforeSave can't flag it (`Retire` says the save keeps it with the cell; the co-save names it). The save holds it
on its run-time base. What a load does with an actor whose base is missing was not read.

Rig recipe: joiner stands still in a house interior; the host walks out of the cell (no fast travel to the same cell)
until it unloads (walk on into another exterior). Back up saves, host saves, then loads that save and walks back. Watch for
the stand-in or a faceless actor in the house, and the log. Restore saves.

Fix (SavePath_FixUnload passes; `RemotePlayers.cpp` KeepDetachedOut, `ThroughSave::KeptOutWhileDetached`): each frame,
after TakeFlagsOff, every stand-in and grave whose cell is not attached has its change record removed (RemoveChanges
+617030); the unload (+2DC620, +2E4AC0) then frees it and +64DAB0 puts nothing by. Each actor is reached through its
handle; the frame keeps only ids (`ThroughSave::DetachedWatch`) for its counts, and a load lets go of them
(ForgetStandIns). The model assumes a frame runs between a cell's detach and its unload, and no record is added again
between that frame's removal and the unload (both still to be checked on the rig).

The first version of this fix gave such an actor the temporary flag until its cell was attached again, and crashed on the
rig (TESObjectCELL::IsAttached on a freed actor's cell, after a coc). In the game's code, a reference deleted while it has
the flag stays in the forms' map: +64DAB0 takes it out with +1E5D60(ref, 0), which skips a form with the flag, then sets
its id to 0 with SetFormID (+1E6BD0), which skips the map for it too, so the destructor's removal (+1E7910 ->
+1E5D60(form, 1)) looks it up under id 0. LookupByID of its old id then returns freed memory. So the flag is no longer
used for it; in the model, `flag` on a detached actor stands for "no record". The through-save flag (one frame) keeps it,
and finds references again only through their handles.

Rig check: `travel` leg 2b (the traveller's detachedKept= rises once it leaves the cell where its friend's stand-in stands).

### F3: takes after a spawn copy's keep runs out are not reported

Events (KillLoot_KeepOut): the host kills a spawned NPC; the joiner's copy dies and its block is lifted. The joiner opens
the copy's body. Its keep runs out (300 s after the death: `NpcRules::KeepsSpawnBody` asks nothing of the menu); NpcSync
takes the copy away (`copyByActor` erased). The menu stays open on the actor; the joiner takes an item. LootSync reads the
take: the holder is no longer a spawn's copy (`SpawnOf` finds no key), so it is reported to nobody. The host's body still
holds the item: two of it.

Rig recipe: the host kills a spawned NPC (a bandit) near the joiner. About 4.5 minutes after the death the joiner opens
the body and keeps the menu open past 5 minutes, then takes an item. Check the host's body: it should still hold it.

Fix (in KillLoot_Fixed; `NpcRules::KeepsSpawnBody`'s `a_inOurMenu`, from `LootSync::MenuShows`): the copy is kept
while our container menu shows it.

Rig check: `loot` spawn leg (LOOT_SPAWN_KEEP: the joiner opens the copy, holds the menu past the keep, takes one; the host's body loses it).

### F4: a take in the frame of a save is lost

Events (KillLoot_SaveRace): the joiner takes an item from a spawn's copy body and closes the menu; before LootSync's next
frame reads the take, the joiner saves: NpcSync::BeforeSave takes spawn copies away. The next frame reads the take with
no spawn behind it: not reported, a dupe. One frame wide: unlikely, listed for completeness.

Rig recipe: hard to time by hand; the joiner takes and quicksaves in one key sequence (take, close, quicksave at once),
repeated; check the host's body each time.

Fix (in KillLoot_Fixed; `main.cpp` kSaveGame, `LootSync::BeforeSave`): LootSync reads its queue before NpcSync's
BeforeSave takes copies away; what it reads goes out next frame.

Rig check: `loot` spawn leg (the joiner takes one and saves at once; the host's body loses it; readAtSave= said).

### F5: a raised spawn's copy stands without its activation block

Events (KillLoot_Raise): the host's spawn dies; the joiner's copy dies and NpcSync lifts its block (`kBlockActivate`, set
only in PlaceActor) so it can be looted. The host raises it (a necromancer's raise or reanimate); the joiner's copy
stands again, still unblocked: the joiner's player can talk to it or pickpocket it, which the copy must never allow.

Rig recipe: the host kills a spawned NPC near the joiner, then raises it (raise zombie / dead thrall on it). The joiner
activates the standing copy: a talk or pickpocket prompt is the finding.

Fix (in KillLoot_Fixed; `NpcSync.cpp` BlockActivation, `NpcRules::BlocksAgain`): the block is set again when a copy
that was opened revives (ActivateRef +2F11B0 refuses a blocked reference).

Rig check: `loot` spawn leg (the host resurrects its spawn; the joiner's copy stands and bodiesClosed= rises).

### F6: a blow dealt by the old runner is lost (three games)

Events (NpcBlow_Three): a runs the NPC. c strikes its copy; the hit goes to the server and is routed to a. b's claim is
granted (b takes over at the health its copy shows; lastRunner becomes a). a deals the blow and answers kApplied, then
says its health. The server passes the answer on to c (a ran it lately) but refuses a's health (a is not the runner). b's
NPC never takes the blow; c is told it was dealt. With two games the hitter is the new runner, whose own count holds the
blow, so this needs a third game.

Rig recipe: three games (host and two joiners). The host stands by an NPC it runs; joiner 2 fights it so it claims it;
at the moment of takeover joiner 1 strikes it. Compare the NPC's health in each game afterwards.

Fix (NpcBlow_FixThree passes; `NpcFates::RouteAnswer`, `NpcFates::Dealt` and `TakeUnsaid`, Server.cpp kNpcHitAnswers
and kNpcClaims): an applied answer carries the blow it dealt. The server keeps the runner's dealt blows until its next
health (sent after its answers in the same frame); a takeover granted before that health hands them to the new
runner as each hitter's hit (kNpcHits, after the owner change). An applied answer that arrives from the last runner
after the takeover is passed on the same way. Neither when the new runner is the hitter (its blow stands). The runner
deals them, answers and says its health as for any hit. TLC found that passing on late answers alone still loses a
blow whose answer reached the server before the claim.

Rig check: none (three games); unit tests only (`NpcFates::RouteAnswer`).

### F7: the runner's own blow at a takeover is lost

Events (NpcBlow_OwnHit): a runs the NPC and its player strikes it; a deals it and says its health. Before the server reads
that health, b's claim is granted: b runs it from the health its copy shows, without the blow; a's word is refused.

A takeover is refused while the runner's own player fought the NPC in the last 5 s (its fight claims, every
CLAIM_EVERY), so this needs the runner's player's first blow, before its fight claim reaches the server.

Rig recipe: two games; the host fights an NPC it runs while the joiner also fights it until it takes it over; watch the
health in both games around the takeover (the host's blow should show in the joiner's NPC).

Fix (NpcBlow_FixOwnHit passes; `NpcSync.cpp` SendFates, `Damage::TakeOursOnRun`): a runner also says its own
player's blow as an applied answer of its own, before its health; counted as `ownBlowsSaid`. The server hands it to a
runner that took over before that health, or passes it on if it arrives after (F6's path).

Rig check: `npccombat` leg 3b (the runner casts at its own NPC; ownBlowsSaid= rises and both show one health).

### F8: a copy put back in its seat without end

Events (SeatLoop_Eject): a copy's runner sits; the rule activates the furniture and the copy sits. Its own AI gets it up
(its package, combat or a scene); `Step` waits for it to be up and starts a round again; it sits; `seated` resets rounds,
given-up and stall to nothing. Each time, so the activate and stand repeat while the runner sits, never given up.

Rig recipe: the joiner sits in a chair near an NPC the host's player angers, or in furniture its copy's AI wants to leave
(e.g. a bed at an inn); watch the host's view of the copy for repeated sit and stand, and the log's seat counts.

Fix (SeatLoop_FixEject passes; `SitRules.h` Seat::Step): a seat ends its round; rounds start over only when the
runner's sit changes.

Rig check: `sit` (the copy's rounds stay within SIT_MAX_ROUNDS while the runner sits).

### F9: a copy taken out of other furniture without end

Events (SeatLoop_AIPick): the copy's runner stands; its own AI sits it in another furniture; the rule takes it out
(quick); once out, the out tries are reset; the AI sits it again; and so on.

Rig recipe: the joiner stands next to a bench or chair; watch the host's view of the copy for sitting and being taken
out over and over.

Fix (SeatLoop_FixAIPick passes; `SitRules.h` Seat::Step): the out tries (the stand and the quicks) and the let-go
are kept while the runner stands.

Rig check: `sit` (after the copy is up, it stays up for SIT_UP_HOLD while the runner stands).

### F10: a grant from before a load picked up after it

Events (DropSave_Load): the joiner presses Take on a dropped item (a claim goes to the server) and loads a save at once,
before the grant comes back. AfterLoad forgets its copies, grants and claims, but not the session's list of what lies
there, and sends the save's record (it lacks the take). The server reads the claim first and grants it, then the record:
the take is not in that world, so the item lies there again (`DropStore::Reconcile`, returned) and everyone hears so.
Meanwhile the joiner's game has placed a copy from its list; the grant arrives, `Gone` finds the copy and picks it up
(it asks nothing of the claims a load cleared). The joiner holds the item and it lies in the session too.

Rig recipe: the host drops an item near the joiner (back up the joiner's saves first). The joiner makes a save, then
looks at the item, presses Take and quickloads in the same moment (take, then the quickload key at once), repeated a few
times. After each load, check whether the joiner holds the item while the host still sees it lying there. Restore the
saves byte for byte.

Fix (DropSave_FixLoad passes; `DropRules::HeardGone`, ClaimDrop's and DropGone's nonce, protocol 44): a claim carries
the game's world number (one more at each load) that the grant echoes (the record's reconcile echoes 0); `Gone` picks
up only on a grant answering a claim made since the last load, and lets any other go without picking up or giving
back (the load's record settles it); counted as `staleGrants`. No claim is sent while the load's record is due.

Rig check: `drops` (the joiner takes and loads at once; it does not hold the item and the item still lies there).

## Other results

- DeathLoad: SaveGuard's pick holds (DeathLoad_Calm). DeathLoad_GameAlone shows the engine's own behaviour the guard
  fixes, kept as a check that the model sees it.
- KillLoot_Race: two players taking the same stack at once both have it; DESIGN.md states this limit.
- DropSave: with no load (DropSave_Calm), a take in flight at a save is finished by JudgeTakeAtSave and exactly one item
  stays, given the pickup is one step.
