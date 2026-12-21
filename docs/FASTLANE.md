# The fast lane

A feature tested on one PC in a few minutes, with no second game and no rig. It runs:

- a local `SkyrimCoopServer` on 127.0.0.1 (a free port, `--loopback-only`),
- the real game you already have running, as one player, driven through its dev channel,
- `SkyrimCoopBot` as the friend, the other player, doing what its flags say (or playing back a recording).

The format of a scenario (`tools/fastlane/*.lane`) is the one F4Multiplayer's fast lane reads, kept the same on
purpose so a lane reads in either project. Its directives, the step window and the verdicts are documented in
F4Multiplayer's `docs/FASTLANE.md`; the runner here (`tools/fastlane/fastlane.ps1`) is a port of its runner. This page
says what is Skyrim's.

```
tools\fastlane\fastlane.ps1 smoke                 # tools\fastlane\smoke.lane
tools\fastlane\fastlane.ps1 path\to\other.lane    # a scenario by its path
tools\fastlane\fastlane.ps1 smoke -NoGame         # the server and bot checks only
tools\fastlane\fastlane.ps1 smoke -Check          # read the scenario, start nothing
tools\fastlane\selftest.ps1                       # the runner against a faked game
```

## Before a run

1. Build the server and the bot: `xmake build -j 4 SkyrimCoopServer SkyrimCoopBot` (the runner uses
   `build\windows\x64\releasedbg`, or `-Mode`; `SKYRIMCOOP_FASTLANE_BIN` names another folder). The game runs the
   plugin you have installed.
2. In `SkyrimCoop.ini`, set `bDevChannel = true`. The channel is 127.0.0.1:7791, its token
   `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop_dev.token` (`SKYRIMCOOP_DEV_PORT` and
   `SKYRIMCOOP_DEV_TOKEN` name others).
3. Start the game and load a save at the place the lane's header names.
4. Run the lane. It takes the game out of any session (`session leave`), joins it to its server
   (`session join 127.0.0.1:<port>`) and waits for `session status` to say `welcomed=1`. The bot's content hash is the
   one the game said hello with (its log's `Session: said hello (N plugins, load order XXXXXXXX)`): the server takes
   the first player's load order. At the end it sends `session leave`.

With no game up (or `-NoGame`) every line that needs the game is SKIP, and the summary says so. With no game the
player's place is Riverwood's bridge in Tamriel.

## What Skyrim's runner sends

| Directive | Dev commands |
|---|---|
| `expect engine <ref> <field> ...` | `describe <ref>`: one `key=value` word a field |
| `expect smooth <ref> ...` | `describe <ref>` as fast as it answers, its `3dx` `3dy` |
| `aim <ref> [tries]` | `lookat <ref> aim` (the virtual pad turns the view), then `pickinfo <ref>` until its `target=` is the ref; `lookat stop` after |
| `press <ref> <command...>` | `pickinfo <ref>`: the command only when the crosshair is on the ref |
| the game's log | `log path` once, `log flush` before each read |

`ground DX,DY DX,DY` answers with a walk over the land's own height between those offsets from the player, for a bot's
`--path`: the bot knows no ground, and a friend walking level through a hill has its stand-in dropped or put back all the
way. It knows no rocks or trees either: pick open ground.

A ref is a form id in hex, a `$NAME`, or `name:<text>`: `describe name:<text>` names the nearest loaded actor whose
name, in lower case, holds the text, and the runner reads its `id=`. A friend's stand-in has no fixed id: a lane takes
it with `set COPY 'describe standin' 'id=([0-9A-F]{8})'`.

`describe`'s fields for `expect engine` (src/DevCommands.cpp, the engine's own state, read on the main thread):

| Field | What |
|---|---|
| `id` `3d` | its form id; its 3D loaded (1 or 0) |
| `x` `y` `z` `rz` | its reference's place, angle z in degrees |
| `3dx` `3dy` `3dz` | where its 3D is drawn |
| `heading` | angle z in degrees, rounded |
| `charState` `wantState` | its character controller's state (0 on the ground, 1 jumping, 2 in the air, 5 swimming) and the one Actor::Update asks for |
| `airborne` `inJumpState` `fallTime` | in the air or jumping; its graph in a jump; how long it has fallen |
| `swimming` `inWater` `submerged` `waterZ` `depth` | its swimming bit; in water; how much of it is under; the surface; how deep |
| `sit` `mounted` `mount` `rider` | sit or sleep state; on a horse and which; a horse's rider (`standin:<player>` for a friend) |
| `driver` | `engine` when the engine moved it this frame by its own controller, `placed` when we set its place, `none` when neither (a rider carried by its horse) |
| `placedThisFrame` `stepBy` `stepAge` `placedAge` | how the last frame moved it, and how long ago |
| `life` | its life state (0 alive, 2 dead, 7 essential down, 8 bleeding out) |
| `staggered` `staggerMag` `staggerDir` | the staggered bit the engine's stagger sets; the graph's size and way of it |
| `knock` `ragdoll` `headUp` | its knock state (0 on its feet, 6 getting up); in the engine's ragdoll; how far its head is above its place, in units |
| `paralysis` `paralyzed` | its Paralysis value; the engine's own bit for it |
| `essential` | the actor's essential bit, as the engine worked it out last |
| `deleted` `wantsDelete` | deleted; marked for the engine to end the form as its cell lets go of it |
| `health` `healthMax` `dead` `combat` `target` | as named |

## The lanes

| Lane | Where to stand | What it checks |
|---|---|---|
| `smoke` | anywhere | the bot, the server and the game see each other join and leave; the stand-in drawn |
| `walk` | outdoors, 2000 units clear north and east (`cow Tamriel -4 -6` is open plain) | walk, run, strafe (`--face`), sprint and sneak: `driver=engine`, `expect smooth` |
| `jump` | outdoors, flat | a walking friend jumping every 3 s: `airborne` 1 then 0, `driver=engine` after landing, never stuck in a jump |
| `swim` | by the river in Riverwood (`coc RiverwoodBridge`) | `swim find` picks deep water; the stand-in's `inWater`, `swimming`, `charState=5`, `driver=placed`, `submerged` |
| `ride` | outdoors, a horse of the load order near (Whiterun's stables) | `ride order` and the console bring a horse; `mounted`, the horse's `rider`, still on it while the friend rides, off again |
| `stagger` | outdoors, flat, nobody near | a friend's stagger twice: `staggered` 1 then 0 by itself, its size and way; a blocked hit and a recoil taken as the engine's actions; the same on an NPC |
| `knock` | outdoors, flat, nobody near | a friend paralysed, then pushed: `paralyzed`, `knock`, `ragdoll`, lying, and up again; an NPC paralysed, down in the same call |
| `downed` | outdoors, flat, nobody near; a save you can load again | a downed friend's stand-in kneels and gets up; one killed is replaced; one taken away is `wantsDelete`; our player goes down and is helped up |

The bot's flags the lanes use beyond the old ones: `--relative 1` (its points are offsets from where the player
stood), `--face DEGREES` (it keeps that heading whichever way it goes, so going sideways is a strafe) and `--do
SECONDS:VERB[:WORD...];...` (any lines of a script, `bot/Script.h`: `act` a graph event, `react` a hit reaction on an
NPC, `knock`, `getup`, `down`, `help`).

## Proposed: `expect trace`

Not in the runner: the lane format is shared with F4Multiplayer, so both projects have to agree on it first.

```
expect trace <ref> body [seconds] [skip <rule>[, <rule>]]
expect trace $COPY body 10
expect trace name:lydia body 10 skip placed on land
```

The runner samples `describe <ref>` as fast as it answers for that long (10 s unless said), as `expect smooth` does, and
writes a line a sample: the time, then the fields. It hands the file to the project's checker for `body` (here
`tools/tla/tracecheck.ps1`), and reads the exit code and the last line: 0 is PASS, 1 is FAIL with that line (the first
sample not allowed, and why), 2 is FAIL as unreadable. The recording is kept beside the lane's log on a FAIL. The rules
that could not be judged are printed, never counted as passed. `body` names the table, so another can be added. A project
with no checker for the name answers SKIP. It only sees what happens while it samples, so the bot must already be doing
the thing: put it after the `waitfor` that sees the friend move.

## Gaps

- The bot sends no NPC states, so it cannot move a horse: `ride` checks that the stand-in stays on its horse while the
  friend rides, not that the horse goes with it.
- A swimmer's stand-in is placed by us each frame by design (`Water::SwimPlaced`), so `swim` expects `driver=placed`.
- The dev channel closes a connection quiet for 15 s; the runner opens it again once, so a command that timed out
  may have run twice.
