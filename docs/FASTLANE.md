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

A lane with the line `menu` before its first step starts from the game's main menu instead of a world: leave the game there,
loaded into nothing. The runner joins it to nothing; the lane does that itself, and takes `$HASH` from the game's log.
`$PORT` is the lane's server, `$LANES` the folder of the lanes (a bot's `--script`).

With no game up (or `-NoGame`) every line that needs the game is SKIP, and the summary says so. With no game the
player's place is Riverwood's bridge in Tamriel.

## What Skyrim's runner sends

| Directive | Dev commands |
|---|---|
| `expect engine <ref> <field> ...` | `describe <ref>`: one `key=value` word a field |
| `expect smooth <ref> ...` | `describe <ref>` as fast as it answers, its `3dx` `3dy` |
| `expect rules <ref> <table> ...` | `describe <ref>` as fast as it answers, all its fields ([below](#expect-rules-a-bodys-states-against-a-table)) |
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
| `health` `healthMax` `dead` `combat` `target` | as named |

## The lanes

| Lane | Where to stand | What it checks |
|---|---|---|
| `smoke` | anywhere | the bot, the server and the game see each other join and leave; the stand-in drawn |
| `walk` | outdoors, 2000 units clear north and east (`cow Tamriel -4 -6` is open plain) | walk, run, strafe (`--face`), sprint and sneak: `driver=engine`, `expect smooth` |
| `jump` | outdoors, flat | a walking friend jumping every 3 s: `airborne` 1 then 0, `driver=engine` after landing, never stuck in a jump |
| `swim` | by the river in Riverwood (`coc RiverwoodBridge`) | `swim find` picks deep water; the stand-in's `inWater`, `swimming`, `charState=5`, `driver=placed`, `submerged` |
| `ride` | outdoors, a horse of the load order near (Whiterun's stables) | `ride order` and the console bring a horse; `mounted`, the horse's `rider`, still on it while the friend rides, off again |
| `startnew` | at the main menu, no save loaded | our game hosts: the waiting room, the start, its own opening up to the made character with nobody else's world in it, then out of it and the friend met. The ride is played as it is (about 10 minutes) |
| `startnew-friend` | at the main menu, no save loaded | the bot hosts (`server --host-identity`): our game joins, is ready, starts its own opening, is out first and meets the host after theirs |

The bot's flags the lanes use beyond the old ones: `--relative 1` (its points are offsets from where the player
stood) and `--face DEGREES` (it keeps that heading whichever way it goes, so going sideways is a strafe).

The bot's part in a new game together: `--ready 1` (ready in each room it finds open), `--opening SECONDS` (apart from the
world that long once the new game starts), and in a script `apart on|off`, and `room` and `start` for a bot that hosts
(`--identity` as the server's `--host-identity`).

## `expect rules`: a body's states against a table

```
expect rules <ref> <table> [seconds] [skip <rule>]...
expect rules $COPY body 10
expect rules name:lydia body 10 skip 'placed on land'
```

The runner reads `describe <ref>` for that long (10 s unless said), one at a time as fast as the dev channel answers. Each
is run by the game's next tick, so that is once a frame at most. Nothing else of the lane runs meanwhile; the bot goes on.
The samples are kept in the run's folder (`samples-NN-<step>-<table>.txt`, a time and `describe`'s answer a line), which
stays on a FAIL or with `-KeepLogs`.

- **Table**: a word the runner looks up (`$RULE_TABLES` in `fastlane.ps1`). `body` is `specs/tla/BodyTable.tla`, judged by
  `tools/tla/tracecheck.ps1`. Another table needs an entry there and a check with the same answers, no new format.
- **Skip**: one rule by its name, quoted when it has blanks; may repeat. `tools\tla\tracecheck.ps1 -Rules` lists them. A
  copy of an NPC is placed by us every frame, so it needs `skip 'placed on land'`.
- `-Check` refuses a lane that names a table or a rule there is not.

| Result | When | What it says |
|---|---|---|
| PASS | every sample is allowed | the number of samples, each rule skipped, each rule not judged as `describe` lacked its field |
| FAIL | the table refuses a sample | the rule, the time of the first one refused, the values in the sample before it and in it |
| FAIL | no samples | how many readings, and the last answer |
| FAIL | samples too sparse to judge | the hole (more than 500 ms, at the end too), or how far apart half of them are (more than 100 ms) |
| SKIP | no game | |

It judges what happens while it samples: put it after the check that sees the friend do the thing. A pass says the body
did nothing the table forbids, not that it did the thing.

## Gaps

- The bot sends no NPC states, so it cannot move a horse: `ride` checks that the stand-in stays on its horse while the
  friend rides, not that the horse goes with it.
- A swimmer's stand-in is placed by us each frame by design (`Water::SwimPlaced`), so `swim` expects `driver=placed`.
- The dev channel closes a connection quiet for 15 s; the runner opens it again once, so a command that timed out
  may have run twice.
