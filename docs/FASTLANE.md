# The fast lane

A feature tested on one PC in a few minutes, with no second game and no rig. It runs:

- a local `SkyrimCoopServer` on 127.0.0.1 (a free port, `--loopback-only`),
- the real game you already have running, as one player, driven through its dev channel,
- `SkyrimCoopBot` as the friend, the other player, doing what its flags say (or playing back a recording).

The format of a scenario (`tools/fastlane/*.lane`) is the one F4Multiplayer's fast lane reads, kept the same on
purpose so a lane reads in either project. Its directives, the step window and the verdicts are documented in
F4Multiplayer's `docs/FASTLANE.md`; the runner here (`tools/fastlane/fastlane.ps1`) is a port of its runner. This page
says what is Skyrim's.

Which test a change needs, and the template a new lane starts from (`tools/fastlane/template.lane`), are in
[TESTING.md](TESTING.md).

```
tools\fastlane\fastlane.ps1 smoke                 # tools\fastlane\smoke.lane
tools\fastlane\fastlane.ps1 path\to\other.lane    # a scenario by its path
tools\fastlane\fastlane.ps1 smoke -NoGame         # the server and bot checks only
tools\fastlane\fastlane.ps1 smoke -Check          # read the scenario, start nothing
tools\fastlane\selftest.ps1                       # the runner against a faked game
```

## Before a run

1. Build the server and the bot: `xmake build -j 4 SkyrimCoopServer SkyrimCoopBot` (the runner uses
   `build\windows\x64\releasedbg`, or `-Mode`; `SKYRIMCOOP_FASTLANE_BIN` names another folder). A server or bot older than the
   newest source it is built from is refused (exit 2); the installed plugin's age is not looked at. The game runs the
   plugin you have installed.
2. In `SkyrimCoop.ini`, set `bDevChannel = true`. The channel is 127.0.0.1:7791, its token
   `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop_dev.token` (`SKYRIMCOOP_DEV_PORT` and
   `SKYRIMCOOP_DEV_TOKEN` name others).
3. Start the game and load a save at the place the lane's header names.
4. Run the lane. It takes the game out of any session (`session leave`), joins it to its server
   (`session join 127.0.0.1:<port>`) and waits for `session status` to say `welcomed=1`. The bot's content hash is the
   one the game said hello with (its log's `Session: said hello (N plugins, load order XXXXXXXX)`): the server takes
   the first player's load order. At the end it sends `session leave`.
   Before anything else, the way of `-GoTo` included, it asks two things of the game, and without either the lane is NOT JUDGED
   (exit 4) and the game was told to do nothing. The game's log must say `Steam: left alone (bSteam = false)`, and of no hosting
   but on this PC or over plain UDP: otherwise the user's friends on Steam could see or enter the lane's session. And `keeps awards
   off` must answer `awards=off asked=1 exit=1`: the game's one way to Steam's achievements is shut, for as long as that game
   runs. A build that has no such command (0.3.x) is taken only by a lane that says of itself, before its first step, `awards
   none -- why`: nothing in it can give an achievement. The runner refuses that word in a lane that sets a stage, a level or a
   skill, starts a quest, loads a save or begins at the main menu. Achievements are asked about again after every load, and both
   again when another game answers in the middle of the lane; a game that goes on Steam in the lane is taken out of the session
   at once, and the lane stops. `soak.ps1` begins with the same two questions (there exit 2).
   Before that it says `session here on`: whatever the lane hosts, by the menu too, is for this PC alone (127.0.0.1, no Steam
   lobby, bans in a list of their own), so nobody on the player's friends list sees it or can come in. A lane that hosts is
   not begun on an older build unless that has `bSteam = false`. `menu press to:<row id>` goes down to the row of that name.
   With the channel on, the memory guard is in too ([DESIGN.md](DESIGN.md), "The memory guard"; `sMemoryGuard` in the ini). The
   runner and `soak.ps1` ask `memguard` for it: wanted and not in, or in and seeing nothing, the run is NOT JUDGED. The soak also wants its
   counts: anything found before the start, or no count at the start or at the end, is NOT JUDGED, and a finding at the end is a FAIL. On 1.5.97,
   where there is none, set `sMemoryGuard = off`. What it finds is an error in the game's log, so a soak ends at it. A finding
   can be planted: `memguard plant twice`, `plant wrong`, `plant write`, `plant release` (what is another plugin's own when a plugin does it, done by us), `plant heap` (a block of a Character's size freed twice),
   `plant ended` (a made-up reference freed twice) or `plant listed` (one freed while a cell's list holds it, and the next made at
   its address: one finding and what came of it); the log must be red after it. `memguard dump` asks for a dump of the game as it is.
   `memguard mark` sets `frames` and `frame_us` to 0: from there they say what the guard costs the main thread in each frame.
   The lane `memguard` plays a minute in which the guard must find nothing and then plants five faults it must report.

A lane with the line `menu` before its first step starts from the game's main menu instead of a world: leave the game there,
loaded into nothing. The runner joins it to nothing; the lane does that itself, and takes `$HASH` from the game's log.
`$PORT` is the lane's server, `$LANES` the folder of the lanes (a bot's `--script`).

With no game up (or `-NoGame`) every line that needs the game is SKIP, and the summary says PARTIAL. With no game the
player's place is Riverwood's bridge in Tamriel.

Exit code: 0 every check passed (with `-NoGame`, but for the game's own), 1 a FAIL, 2 the lane did not run, checked
nothing or met a save it can't be played on (NOT JUDGED), 3 no FAIL but checks were SKIPped for want of a game. A 3 is no pass. 4: the lane
stopped half-way (STOPPED) because its scene was gone: our player died, the game loaded a save the lane did not ask for, the
set-up was not there, or the lane itself is at fault (a bot at a place our player has left, a `moveto` to nothing). Also 4: the game did not say that it leaves Steam alone and keeps achievements from the user (above). A 4 is no verdict: mend the scene or take it out. Play it once more only when it is the only proof of something the release promises. A game that is gone or no longer answers is a FAIL (1) in every
step, a set-up too.

## Checks that cannot pass on nothing

"No error in the log" and "it is over" are true too when the bot never came, the log was not read or the thing never
happened. So such a check stands on a check before it that saw the thing. The runner reads the lane for this before it
starts anything (`tools/fastlane/proof.ps1`, also with `-Check`) and refuses it, exit 2, when:

- a `none`, or a `count` that 0 lines satisfy, has no `wait until`, `has` or (for the game's log) engine check of the
  same source before it in its step;
- a field is wanted 0, `none` or `false` (or a reply's `field=0`) and no line of the lane wants that field to be
  something. Wait for `sit == 3` first, then for `sit == 0`. For what must never be so, begin the label with `never` or
  `not`, after another check of the same ref in the step;
- a `!=` has no check of the same ref before it in its step: it holds for any other value;
- a regex matches an empty line, a `$NAME` is set by no line, or the lane checks nothing;
- the same for one field of the samples: `expect samples last swimming == 0` wants an `expect samples some swimming == 1`
  before it, and a `never` wants the step's `expect rules`. `need clear` shows the ground and nobody on it, so it is no proof
  for a `none` on the game's log;
- in a lane that starts with `menu`, `$HASH` (which a bot with no `--content-hash` says too) is used before the lane has read it
  with `log`: the runner joined nothing, so it has none. `menu` shows that the game was at its main menu, so a later
  `mainMenu=0` is a check; it shows no line of the game's log;
- a `startcombat` is for somebody a line above it restrained and none let go: the engine answers "ran" and starts no fight.
  `setrestrained 0` first; `setav speedmult 1` keeps them near their place;
- a `none` of a lane of this repository looks for words no source file says: the line it watches for was renamed;
- a `console coc` names no cell of `tools/rig/places.sh`, or a `console cow` no worldspace the runner knows. The game answers
  "ran" to any name and leaves the player where they were. For a new place, look the cell up in the game's data and add its row.

As it runs, a check whose proof failed is a FAIL ("nothing to judge"), not a PASS. So are: a field that is not there, for
any operator; a `none` on the log of a game or a server that is gone; a dev command answered `error` (unless the next
line is `expect reply`), which also stops the step; a coc or cow whose place our player is not at within 60 s, the same; `expect smooth` on a stand-in that goes away, hardly moves or is read
fewer than 5 times a second; a game or a server that is down at the end. A PASS prints the line or value it judged.

What it cannot see is whether the words are the right ones: show a new check failing, on the old plugin or with the
bot's flag left out, before it counts.

## What Skyrim's runner sends

| Directive | Dev commands |
|---|---|
| `expect engine <ref> <field> ...` | `describe <ref>`: one `key=value` word a field. Actors only: of any other reference (a door, a ship, a marker) `dev pickups ref <ref>` and `expect reply` tell whether it is there and switched on |
| `expect smooth <ref> ...` | `describe <ref>` as fast as it answers, its `3dx` `3dy` |
| `expect rules <ref> <table> ...` | `describe <ref>` as fast as it answers, all its fields ([below](#expect-rules-a-bodys-states-against-a-table)) |
| `expect passes <ref> <field> <v1,v2,...> [seconds] [<field>=<value> ...]` | `describe <ref>` as fast as it answers (about once a frame): the field goes through these values, each right after the one before, with the other fields so in every reading on the way |
| `aim <ref> [tries]` | `lookat <ref> aim` (the virtual pad turns the view), then `pickinfo <ref>` until its `target=` is the ref (a thing that is no actor: the floor at it, then a little past it, `lookat <x> <y> ground`); `lookat stop` after |
| `place <ref> <x> <y> <z> <angle>` | puts it there (`console player.setpos` and `setangle` for 14, else `moveto` beside our player and `setangle`), then reads `describe <ref>` until place, height and facing are right in two looks a second apart (20 units sideways, 25 up or down, 45 degrees); not so in 5 s, it is moved once more (one who walks off is slowed first, and the answer says how far it goes in a second); still not, the check fails with what was read after each move. For a scene's set-up, before what is judged, never during it |
| `placed <ref\|'standin N'> <x> <y> <z> <angle>` | the same two looks for up to 10 s, and nobody is moved: for a friend's stand-in, which the bot places |
| `press <ref> <command...>` | `pickinfo <ref>`: the command only when the crosshair is on the ref |
| `fight <ref>[,<ref>...] <seconds> [reach <units>] until <command> <regex>` | our player fights the nearest of them that is there and alive, by the pad: `walkto` (`pathto` when that got stuck), `lookat <ref> aim`, `pad trigger r`, every fifth blow a held one, until the command's answer matches ([below](#a-fight-of-the-lanes-own)) |
| `shoot <ref>[,<ref>...] <arrows> [within <seconds>] until <command> <regex>` | `lookat <ref> aim` until the view is within 3 degrees, the trigger held 1.4 s and let go, then the command for 3 s; the drawn bow is the lane's to give |
| the game's log | `log path` once, `log flush` before each read |

`ground DX,DY DX,DY` answers with a walk over the land's own height between those offsets from the player, for a bot's
`--path`: the bot knows no ground, and a friend walking level through a hill has its stand-in dropped or put back all the
way. It knows no rocks or trees either. `need clear DX,DY DX,DY` asks the game that (`ground clear`: the engine's own rays
along the way, for a body's width, on the layer characters collide on). When something solid is met the check FAILs with "the
ground is not clear" and what it is, and the rest of the step does not run, so a rock can't look like a movement fault.
Someone standing there is given 30 s to move on. It looks once, before the walk: an animal can still run in later.
`need reply <regex>` is on the last `dev` line's answer, for what the save must be before the lane can say anything (a quest that has not
begun): when it is not so, the lane ends there as NOT JUDGED, exit 2, no fault of the mod and no pass.
`dev godmode on` and `dev godmode off` read the game's flag first and answer `godmode=1 was=0`; the console's `tgm` only toggles, so a lane
that uses it twice, or loads in between, no longer knows which it is. The runner takes god mode off again however the lane ends, after `tgm` too.
It shuts a menu the lane left open as well (a chest, the map), a failed step's too, by the pad's B: the game told to quit with a chest open can crash in its own shutdown.
When a copy was held somewhere, `dev 'ground around X,Y,Z'` with the place it stopped at names what stands about it.

**Saves.** A lane saves only as `console save SkyrimCoopLane<name>`, or has the game save by itself (`savenow quick`, `savenow auto`, `savenow on` for its autosave as our player travels, `savenow menu` as the pause menu's New Save, `savenow script` as a quest's script does; the runner puts the autosaves back with `savenow off`), which is not begun where a save of that kind lies. It is not begun while a file of that name is there, whatever its
ending and capitals, or while the folder cannot be looked at; at the end its save is moved into the run's folder, never deleted.
`need newest <save>` goes before anything that may kill our player: that save is the newest there and the game's autosaves read
as off in both ini files, or the lane stops before the death. From then on a load of any other save stops it. A save that a death
is to load is named `Save1_00000000_1_4C616E65_SkyrimCoopLane<name>_000001_20260101000000_1_1`, the shape of the game's own names:
the game reads the mark of a game with mods from the third part, and with mods loaded and no mark there it asks whether to go on
loading and waits, our player dead behind the question. A death no line meant stops the lane.

**The game's timescale.** A lane may set it (`dev console set timescale to 1`: a clock that hardly runs by itself is one it can judge).
The runner reads it before the first change and puts it back at the lane's end, however that comes; when the game does not say that it
did, the runner says so in red.

**Our player's death.** A lane whose player dies without a line that meant it is stopped (exit 4), whether or not the game then
loads: what follows would be judged with a dead player. The runner reads the game's log after each line, and the life state after
each FAIL, at each step's end and at the lane's end. `dev console player.kill` means one death. Where something else is to kill
our player (a bleed-out nobody ends), `may die -- <why>` goes before it and means one too. A death that is meant ends in its load
within its own step: our player still dead as the step ends is a FAIL and ends the lane, and one that never came gives no later
death leave.

**A step called `setup`** shows that the lane's own scene works before anything is judged. What fails in it is printed as
`NO SET-UP`, never as a FAIL, and the lane stops there (exit 4). It says that nothing of the mod was judged, not that the mod is
free of the fault: it runs in the set-up too.

**Where a bot stands.** A bot given no `--cell` and `--worldspace` stands with our player. `$CELL` `$WS` `$X` `$Y` `$Z` are read
at the join, and again before such a bot when our player is by then in another cell or worldspace, or more than a cell away
outdoors; the runner says so. While our game is in no world (its main menu) they stay. Those a lane sets itself (`set CELL 'where' ...`) stay as it set them: when they name another cell
or worldspace than our player's, the lane stops as its own fault (exit 4) with both places named. A friend who is to be
elsewhere gets `--cell` and `--worldspace`.

A `moveto` to a reference the game does not hold stops the lane the same way, the reference named: the console says "ran" and moves
nobody. One that is not persistent is there only once its cell is loaded: go to the cell first.

A ref is a form id in hex, a `$NAME`, or `name:<text>`: `describe name:<text>` names the nearest loaded actor whose
name, in lower case, holds the text, and the runner reads its `id=`. A friend's stand-in has no fixed id: a lane takes
it with `set COPY 'describe standin' 'id=([0-9A-F]{8})'`. `${NAME+80}` is a number with 80 added (`${NAME-80}` less it),
`${NAME:}` a path with `:` between its numbers, as `--do` wants them. With several friends in, `describe standin` is an error: name the
player (`describe standin 3`). A load takes every such reference away and gives its id to something else, so the runner
keeps which thing an id was (its `handle`) and a check on one that is another thing now is a FAIL that says so. A lane does
not start while our player is down or dead: they would bleed out, and the game load a save, in the middle of it.

`describe`'s fields for `expect engine` (src/DevCommands.cpp, the engine's own state, read on the main thread):

| Field | What |
|---|---|
| `id` `3d` | its form id; its 3D loaded (1 or 0) |
| `handle` | the reference's handle: another one is another reference, whatever its id |
| `x` `y` `z` `rz` | its reference's place, angle z in degrees |
| `3dx` `3dy` `3dz` | where its 3D is drawn |
| `heading` | angle z in degrees, rounded |
| `charState` `wantState` | its character controller's state (0 on the ground, 1 jumping, 2 in the air, 5 swimming) and the one Actor::Update asks for |
| `airborne` `inJumpState` `fallTime` | in the air or jumping; its graph in a jump; how long it has fallen |
| `sneaking` `sprinting` | the engine's own answers (its actor state's bits) |
| `criedAt` | when it may next cry out in pain, 0 if it never did: only the engine's cry of pain writes it (+69BC90) |
| `isInSneak` `graphSneaks` `graphSprints` | its graph's `iIsInSneak`, which the engine's SetSneaking sets, and its `IsSneaking` and `IsSprinting`, which its poses set |
| `swimming` `inWater` `submerged` `waterZ` `depth` | its swimming bit; in water; how much of it is under; the surface; how deep |
| `swimTaken` `swimRefused` `swimNone` | a friend's stand-in only: swim starts and stops asked of the engine, those it did not perform (its animations were not told), and those not performed because the game's data has no swim for that creature (wrong for a person) |
| `bodyRise` | how upright its body is drawn, pelvis to head: about 85 to 90 degrees standing, far less when it swims forward. The game poses only bodies it draws, so it is `unseen` for one out of view: `dev 'lookat <ref> aim'` first |
| `pathOff` `pathUp` | how far it is from where its path has it, across the ground and up; put back on it at 128 across. `none` when the engine is not moving it for us |
| `zSteps` | a stand-in's height through its last update: as that found it / as our part left it / after the engine's |
| `ccZ` `ccVelZ` | where its character controller has it in height, and how fast that goes up |
| `sit` `mounted` `mount` `rider` | sit or sleep state; on a horse and which; a horse's rider (`standin:<player>` for a friend) |
| `driver` | `engine` when the engine moved it this frame by its own controller, `placed` when we set its place, `none` when neither (a rider carried by its horse) |
| `placedThisFrame` `stepBy` `stepAge` `placedAge` | how the last frame moved it, and how long ago |
| `life` | its life state (0 alive, 2 dead, 7 essential down, 8 bleeding out) |
| `staggered` `staggerMag` `staggerDir` | the staggered bit the engine's stagger sets; the graph's size and way of it |
| `knock` `ragdoll` `headUp` `scripts` | its knock state (0 on its feet, 6 getting up); in the engine's ragdoll; how far its head is above its place, in units; how many scripts the game has bound to it |
| `paralysis` `paralyzed` | its Paralysis value; the engine's own bit for it |
| `day` | whether the engine goes on with it while it is not loaded (the flag we take off one that rests) |
| `invulnerable` `dragonrend` | the engine's own answer to whether anything takes health from it; its Dragonrend value |
| `aggression` `confidence` | how ready it is to fight (0 to 3; below 0 calmed) and how soon it flees (0 to 4), as the engine reckons them now, effects included |
| `minds` `mindLeft` | how many timed effects on its mind (calm, fear, fury, courage, turn undead, paralysis, Dragonrend) are in force on it, and the longest's seconds left |
| `ghost` `restrained` `mayFly` | whether blows and spells pass through it, whether its life state is restrained, and whether it may fly: what a quest can hold a dragon by |
| `essential` | the actor's essential bit, as the engine worked it out last |
| `culled` `walkThrough` `ghostBy` `disabled` | its 3D there but not drawn; other characters walk through it; whether the engine lets anything hit it (`none`: all does; `saved`: nothing, by the game's own flag, which a save keeps; `told`: nothing, with no such flag); switched off |
| `deleted` `wantsDelete` | deleted; marked for the engine to end the form as its cell lets go of it |
| `health` `healthMax` `dead` `combat` `target` | as named |
| `package` `pathing` | the AI package it runs (its form id); whether it follows a path (`none`: not loaded, or riding) |
| `scene` `commandedBy` `fade` `talking` | what the game's answer to an activation goes by too: the scene it is in; who commands it; its fade (0 none, 1 in, 2 out, 3 to 6 teleporting or going); in a talk with our player (`none`: not in high process) |
| `skyWeather` `skyOverride` `skyDefault` `skyLeaving` | our player only: the sky's weather, the one held over the climate, the climate's own, the one a change under way is leaving |

Words of this runner's own:

- `tell bot:<name> <verb ...>`: a line of the bot's script (`bot/Script.h`, no time before it), said as the lane gets there.
  The bot is started with `--live 1`; with `--relative 1` its points are offsets from where the player stood.
  The lane goes on once the bot says it did it. Use it instead of `--do` when the friend's next step hangs on what the game shows:
  a `--do` runs by the clock.
- `expect exit bot:<name> 0` waits a minute at most. A friend whose `--seconds` may run longer than that when the lane is quick
  is started with `--live 1` and told `tell bot:<name> quit` first.
- `plant names [a player's name ...]`: the real names and numbers of this PC (the Windows user and folder, the computer, the
  Steam ids and name, the addresses) go into two files beside the game's log, deleted at the end: a hang report
  (`SkyrimCoop-hang-<time>.txt`), without the Steam name, and a crash logger's log (`crash-fastlane-<time>.log`), with it.
- `expect report clean`: the newest bug report since then holds the first, says that the second is left out (a game off Steam
  doesn't know the user's Steam name), and holds none of those names. A line says kinds and
  counts, never a name (`tools/fastlane/names.ps1`). The report is deleted after it is read.

`server --host-identity <hex>` makes the bot with that `--identity` the session's host: its `rules` are then everyone's.

Not covered by any lane: the marker a stand-in walks to (`pathto`). Only that developer command makes one, never a session, so
`collect`'s `markers:` stays 0.

## The game's own files

With a game up, the runner first compares the length of every `.bsa` in its `Data` folder with what that archive's own index
needs (`tools/archives.ps1`, reading only, under a second). One that a broken download cut off is refused, exit 2: "this PC's
game files are damaged: <name>". The game opens such an archive all the same and crashes on what it reads past the end: one did,
in the engine's face loading by Riften, with and without this mod. Get the archive again, then run the lane.

## A scene of the lane's own

The game starts a random encounter (a thief, a dragon, a traveller with a quest) as the player steps into a trigger box on a
road. `cow Tamriel -4 -6`, where many lanes stand, lies inside such a box, so every arrival there started one: one evening it
was a thief whose talk stayed open over `heal`'s casts and who then killed our player in `weather`. All those quests hang on
the game's own switch, the global `WEEnabled`, and the couriers, pickpockets and mourners on `WIEventsEnabled`.

- `fastlane.ps1 <lane> -GoTo 'cow Tamriel -4 -6'`, from the main menu or the world, goes by Riverwood's inn, sets both to 0 there
  and then goes to the place. An encounter that runs already is not ended by them, so give `-GoTo` to the first lane of a game.
- `fastlane.ps1 <lane> -Quit`, for the last lane of a game: once its checks have passed the game is quit (`qqq`) with the friends still
  there, and the lane passes only if SKSE wrote of no crash and the game ended its session before it went. Windows gives a game that crashed as it ended the exit code 0 as often
  as not. SKSE writes of a crash only with `WriteMinidumps=1` under `[Debug]` in `Data\SKSE\SKSE.ini`; without it the lane fails.
  `quitsays '<text>'` before a lane's first step names a line that the game's log must have from the quit on.
- Every lane, with or without `-GoTo`, sets both to 0 before its first step and is refused (exit 2) by name when an encounter
  runs, the switch does not take, or a menu is open. The developer channel's `encounters` says which run; an older build has no
  such command, and the lane then says that it was not looked for. A build that names every quest is refused as wrong.
- The log says whom the Dialogue Menu came up with, the quests that hold them, and whether the game or this plugin shut it.
  The lane repeats those lines at its end.
- A save holds the switches, so they go back to what they were at the lane's end, and a lane saves only as
  `console save SkyrimCoopLane<name>`: a save of its own, which the runner deletes at the end. The game's own autosaves in
  between are not looked after: play on from a save of your own, never from one made while lanes ran.

## A fight of the lane's own

`fight` and `shoot` play a fight by real input, so a lane need not kill its boss by the console. Each ends, and its line says how:
the answer matches after a blow or an arrow of ours (PASS, with the blows and seconds); or it FAILS and stops the step: the time or the arrows are over, our player
died or is down, nobody of them was there and alive for 20 s, one could not be reached for 40 s (counted anew when he flies or is moved 300 units off), the view did not come onto it, the
question was refused, or the answer matched with nothing of ours before it. The stick, the view and the trigger are let go at every end.

What is ours: a blow counts when the one struck has less `health` than before the press, or is dead, in a look within the blow's time; an
arrow when the game counted one more launched (`shots`, which counts in a session only) and the answer was still no after that press
and before the count. A boss who moves on by himself is a FAIL so. A friend's blow in the same half second would count for ours. What
can also end by its own clock (Harkon's shield) wants `within`, and a check of something only the arrow does.

The question goes to the game that fights; `game ` or `game2 ` before it asks the other one: `game2 shoot <ref> 3 until 'game ref
<shield>' ' enabled=0 '`. The lane arms our player, draws the weapon and plugs the pad in first (see `harkon`). It takes a moderate
weapon where a script waits for a boss's health to pass a mark. `aim` looks 80 units above a reference's place: something much
taller, smaller or hung elsewhere can't be hit so. One who stands where no way leads is shot, not struck; one who flies about is struck where he lands, as few arrows hit him. Of several, each arrow is for
the nearest that is there and alive, and one the view did not come onto costs a draw only. The self-test plays each end against a faked game.

## The lanes

| Lane | Where to stand | What it checks |
|---|---|---|
| `template` | not to be played | the shape every new lane starts from ([TESTING.md](TESTING.md)) |
| `smoke` | anywhere | the bot, the server and the game see each other join and leave; the stand-in drawn |
| `walk` | anywhere outdoors: it goes to cell Tamriel 10,0, clear of solid things for 3500 units north and 1800 east | walk, run, strafe (`--face`), sprint and sneak: `driver=engine`, `expect smooth` |
| `slope` | anywhere outdoors: it goes to a 24 degree slope (cell Tamriel 10,-1) | a friend walking up it, facing ahead and strafing: the copy keeps up (`pathOff`) |
| `jump` | anywhere outdoors: it goes to the same cell, then to a ledge in cell Tamriel -4,-6 | a walking friend jumping every 3 s: `charState` 0, 1, 2, 0 with `driver=engine` all the way (`expect passes`), `inJumpState=0` within 2 s of the landing; one falling 2000 units lands the same way, `health=100`; one running off a ledge falls and lands with no jump |
| `swim` | anywhere: it goes to the river by `RiverwoodBridge` | `swim find` picks deep water; the stand-in's `inWater`, `swimming`, `charState=5`, `driver=placed`, `submerged`; not refused by the engine; then a friend that walks in, swims and climbs out |
| `dive` | anywhere: it goes to the river by `RiverwoodBridge` | a friend who treads water, dives and comes up, looked at: `bodyRise` upright, lying, upright; one who leaves the water for half a second lies forward again after; one behind our camera reads `unseen`; a cow in the water is asked to swim once and not counted as refused (`swimNone`) |
| `ride` | anywhere outdoors: it goes to `walk`'s place, no horse needed | `ride base` and the console make a horse; `mounted`, the horse's `rider`, still on it while the friend rides, off again |
| `ridekneel` | anywhere outdoors: it goes to `walk`'s place, no horse needed | a friend who gets off while still climbing on, then goes down: on foot again by a reset (`bIsRiding`), kneels and gets up, has the sword it drew during the climb out and swings it; after a whole ride nothing is reset; the horse stays on the ground |
| `ridedrawn` | as `ridekneel` | a friend who already rides with a sword out as somebody comes to it (joining, riding here from afar, or a horse known late): their stand-in gets on, has the sword out in the saddle, follows it away and out again, and keeps it on getting off |
| `ridehands` | as `ridekneel` | a friend who draws a bow, a spell in each hand or their fists as they get off mid-climb: their stand-in has them out after the reset; the game's log says what the graph read for each |
| `reconnect` | anywhere in the world | the line to the server is cut for half a minute and comes back: our game goes back in by itself as the same player, the friend is drawn once; cut again and left, it does not |
| `outage` | anywhere; the lane jumps to Riften | the line is cut: an item our player drops into the dead line, one dropped while out and a loose thing taken while out are all told to the friend after the return, once each, a sword picked up again before is not; cut again: a plant harvested meanwhile is told, and a save made while out, loaded after the return, leaves its dagger in our world once; cut again and the server started anew: our game does not go in, and what our player took is told to nobody |
| `reconnectdeath` | anywhere quiet | our player dies while the way to the host is tried again: by the game's own death and load, with the line back before that load, and by a down that bleeds out alone; back in once, one of us and up to the friend; a down still waiting as we come back is told again and helped |
| `startnew` | at the main menu, no save loaded | our game hosts: the waiting room, the start, its own opening up to the made character with nobody else's world in it, then out of it and the friend met, and a quest step a friend did meanwhile made in our world. The ride is played as it is (about 10 minutes) |
| `startnew-friend` | at the main menu, no save loaded | the bot hosts (`server --host-identity`): our game joins, is ready, starts its own opening, is out first and meets the host after theirs |
| `startnew-worlds` | at the main menu, no save loaded; quit the game after it | our game hosts a new game begun together; in its opening the same world's save is loaded, another world's, that one and back by the main menu, and one that says no number: only the world begun together is the session's as the opening ends, and in the other world a friend's quest step is still made after our reset. The ride is played once (about 15 minutes). Not run yet |
| `awardsblock` | at the main menu, no save loaded, with no mod's plugin on; quit the game after it | no script gives an achievement while a test plays: the block is in at the main menu, in a world and after a load, and a script's call for one that does not exist comes as far as it and no further. Not that a real one would have been given without it |
| `startnew-helgen1` to `startnew-helgen4` | at the main menu, no save loaded; one after the other the first time, then any alone | the opening played to its real end by our player's own walk (`pathto`, the pad), no stage set and nobody placed: the ride and the character; the dragon and the yard; the keep and its fights; the cave and out of it. Each part ends in a save of its own (`SkyrimCoopLaneHelgen1` to `SkyrimCoopLaneHelgen3`), which the next one loads. The runner moves that save into the run's folder at the end, so copy it (`.ess` and `.skse`) back into the saves' folder before the next part, and delete it there after the last. The difficulty is the save's; a death is STOPPED. The race menu is closed by command, and part 3 gives our player a sword by the console. Not run yet: the way points are read from the game's data, not walked |
| `othercharacter` | anywhere (it jumps to Riverwood's inn); load a save again after | our game hosts: a door a friend opened is open again after a reload of the same character's save, and stays closed in another character's (it writes and loads four saves of its own); what the friend opens after that load is opened there; a save with no world's number is the same world, unless it is another character's |
| `traps` | anywhere (it jumps to `WarehouseTraps`) | a friend's tripwire and bear trap go off here by their own scripts, once; the stand-in's own walk snaps none; ours are told |
| `record` | anywhere (it jumps to Riverwood's inn and `WarehouseTraps`); load a save again after | a door opened, one locked and a bear trap set off alone are in the save (it writes and loads its own, `SkyrimCoopLaneRecord`), and a friend who joins the session our game then hosts hears of them; after a load while hosting a door they unlocked is unlocked as we come there, and one they shut stays open as our save has it, and they are told; a piece a friend's use took away, and that came back later by itself, is told as it is now; an animation a piece plays later by itself while we are elsewhere takes the place of the use's that waits for us |
| `recordlate` | anywhere (it jumps to Riverwood's inn and `WarehouseTraps`); load a save again after | not played to its end yet: a friend's lock from before a load of ours locks nothing our save has unlocked; a door a quest locked while we were away and a friend unlocked is unlocked here after a load of ours; a door unlocked while nobody was near stays unlocked when a friend opens it, though the session has it locked; a door a friend opens in a cell due to be put back stays open past that reset, and is told to who joins later (it writes and loads two saves of its own, `SkyrimCoopLaneRecordLate` and `SkyrimCoopLaneRecordLateTwo`) |
| `keylock` | anywhere (it jumps to Riverwood's inn and `WarehouseTraps`); load a save again after | not played yet: a friend's lock that needs a key locks nothing here, near or far, nor in a save made then and loaded alone, and what we do to that door is not told to them, while a lock of our own world's is (it writes and loads a save of its own, `SkyrimCoopLaneKeyLock`) |
| `triggers` | a save whose player was never in Bleak Falls Barrow, High Gate Ruins or Folgunthur; load it again after | an area a friend walks into starts here too, once; one of ours is told; one set off while we were away starts for us alone; a gate one opens stays open; with our own game hosting, the areas set off are in its save (it writes and loads its own, `SkyrimCoopLaneTriggers`, `SkyrimCoopLaneTriggersTwo` and `SkyrimCoopLaneTriggersGate`), and one set off after that save stays set off in the session once it is loaded; a gate opened after a save stays open once that save is loaded, whoever walks in again, a friend or our player, and when the session's list comes only behind our walk |
| `pillars` | anywhere, in a game that has not opened the pillar gate of Bleak Falls Barrow; load a save after it | the pillar lever, which is furniture, works once for a friend's press, ours is told, and nobody is said to sit in it |
| `puzzle` | anywhere, in a game that has not opened the pillar gate of Bleak Falls Barrow; load a save after it | not played yet: a pillar turned while our game hosts is said with its lever, written into an older save of ours (the writing is switched on for the run), is so after a save and a load, and still turns when used (it writes and loads its own, `SkyrimCoopLanePuzzle` and `SkyrimCoopLanePuzzleAfter`) |
| `claws` | anywhere (it jumps to `BleakFallsBarrow02`) | a claw door's ring a friend turned, and the door they opened, are so here (`script <ref>`: its state), with no claw in the bag |
| `clawown` | anywhere, in a new game (the main menu first) | our player's rings and door, opened with the claw, are told; without it nothing opens |
| `drops` | anywhere (it jumps to `WarehouseBookshelves`); load the save again after | seven ingots dropped in a session and back in our world as we leave it are seven after a save and a load, a tempered, enchanted and named dagger is whole, and stolen ingots are stolen still; five dropped, taken up again and three dropped in their place while the line to the server is cut are three in the session, not five |
| `dropsaves` | anywhere (it jumps to `WarehouseBookshelves` and `RiverwoodBridge`), in a Saves folder with no save of the player's or the game's own making; load a save again after | an item our player dropped that still lies in the session is in the saves made meanwhile: whole and once outside the session, also after a second save and load, where it lay, however far our player is; in the session once, or not at all when a friend took it since; a scripted one with its script; after a fast travel no old copy of it is left at its place; after leaving and after a lost connection it is ours; in the game's own quicksave, travel autosave and pause menu save; fifty lying and twenty saves leave no reference behind, and the log says what each took |
| `dropsaved` | in a game started anew, with the saves `dropsaves` moved aside put back (its first lines say how) | the same saves read with nothing of them in memory |
| `dropslope` | anywhere (it jumps about and travels far off); load a save again after | an item our player dropped, back in our world while they are far away, lies where it lay (a slope, indoors, a village, a river) and is taken whole: from a save loaded outside the session and after leaving; loaded within the session there is one of it; where no place can be used it is in the pack |
| `dropowner` | anywhere (it jumps to Riverwood's inn and a warehouse nobody owns); load a save again after | a dropped item taken in an inn is no theft, a friend's, our own or one back after the session: the game's own theft check and who fights our player (the bounty is written down only: it read 0 after a real theft too); a stolen one stays stolen; a real theft last, so that the checks are seen to notice one |
| `founddrop` | anywhere (it jumps to `WarehouseBookshelves` and `WarehousePrefabs`), the game in English; it writes and loads a save of its own; load a save again after | what our player found in the world and dropped again is shared, also a persistent item whose own reference the engine puts back, improved meanwhile: that reference is put away and never deleted, and is back after a take, a save and a load, and as we leave; a friend takes it; an item that stays our player's own says so, one tied to an enable parent too, and a potion drunk in the open inventory does not. Only its first two steps were played, before the change: the persistent item was not shared |
| `tables` | anywhere (it jumps to `WarehouseCrafting`), with a player who knows no weapon's enchantment yet; load a save again after | a sword improved at a real grindstone, a dagger enchanted at a real arcane enchanter and an axe with both and a name of its own, each made with the pad and dropped from the inventory menu, lie in the session as they were made, and a friend takes all three. Not played yet |
| `landing` | anywhere (it jumps to a test hall), neither Dragonborn's last quest nor the flight to Skuldafn begun; it writes and loads a save of its own | a friend far away is not held by the ride to Miraak, is asked once, stays on "Not now", follows by the menu's row; a follower who stayed behind comes once our player is out; the same to Skuldafn with a quest not begun, and home from there alone after a load |
| `crossing` | anywhere (it jumps to Windhelm's docks), in a fresh world; it writes and loads a save of its own | a friend sails to Japhet's Folly: the island is switched on here with our player left where they are, they are asked and go, and come home by the menu alone, after a load, with the quest stopped |
| `crime` | anywhere, no bounty in Whiterun's hold (it jumps to Riverwood's inn); load a save again after | a theft before an NPC a friend runs: the NPC comes over to our game, the bounty is our player's, the NPC is angry with nobody else; the friend is told, and told again once it is paid; when a friend hits the NPC it stays on our player; a friend's own news leaves us without a bounty |
| `theft` | anywhere, no bounty in Whiterun's hold (it jumps to Riverwood's inn); load a save after | our player steals a thing of the inn before its people, with a friend in the session: it is taken, marked stolen, booked by the game and priced, and the friend hears whose bounty it is; then the same without a session |
| `guard` | the same (it jumps to Whiterun, by day) | a guard a friend runs stays theirs with no bounty, with a small one and while in a scene, then comes over and stops our player to talk |
| `jail` | anywhere (it jumps to Riverwood's inn, then the jail); load the save again after | our player's things are in the jail's chest and all come back; a friend hears of the jail and of the bounty's end, and of none of the things |
| `stolen` | anywhere (it jumps to Riverwood's inn); load a save again after | what a friend stole and puts into a chest is stolen in our copy and in our hands, a clean one beside it is not; put back, the friend hears which are stolen; the friend takes two as stolen, and the clean one is left |
| `wolf` | anywhere outdoors (it goes to open ground); load a save again after | a wolf our player struck fights them, and turns on the friend who hits it |
| `comrade` | anywhere, no bounty in Whiterun's hold (it jumps to Riverwood's inn); load a save again after | our stray blow on a friend's follower books no assault, nor does a friend's stand-in's on our player; on the same man, no follower any more, it does |
| `lent` | anywhere (it jumps to `BleakFallsBarrow01`); a save you can load again | an item a friend's use lent our player leaves no copy when our player stores or drops it: not in a chest, its menu open or shut, and not in a save (it writes and loads its own, `SkyrimCoopLane`); an own item stored with it stays and is told once |
| `quitaim` | anywhere, no save needed; play it with `-Quit` | one of the game's own people fights our player under the crosshair, and the quit then ends with no crash, after the crosshair was updated with nobody under it (`quitsays`) |
| `quitpair` | anywhere, no save needed; play it with `-Quit` | our player is in the middle of a kill move, and the quit then ends with no crash, after the game ended the pair (`quitsays`) |
| `quitpairtheirs` | the same | a friend's stand-in and one of the game's own people are in the middle of a kill move, and the quit then ends the same way |
| `quitpairride` | anywhere, no save needed; load one again after; play it with `-Quit` | a housecarl's mounting is cut off as our player leaves for an inn, and the quit a minute later ends with no crash, after the game ended the pair of rider and horse (`quitsays`) |
| `opening` | outdoors, in a game that came by `coc` from the main menu; play it last and quit the game | the Helgen opening stopped part-way, never completed, holds our clock no more: `clock` says `opening=0`, and the hour goes from the opening's 7 to the session's 12 |
| `chest` | anywhere (it jumps to Riverwood's inn) | a friend's take and put in a container, and ours told (`loot inv <ref>`) |
| `chestgear` | anywhere (it jumps to Riverwood's inn); empties our player's bag, writes and loads a save of its own; load a save after | a tempered, enchanted, named or poisoned dagger and brewed potions in a shared chest: the friend hears what each is and takes that very one, never a plain one in its place; theirs are made here whole; a load gives back the very thing |
| `trade` | anywhere (it jumps to Riverwood's inn, which has an owner); empties our player's bag, writes and loads a save of its own; load a save after | giving by hand: a real press on a friend opens the window with their name, a tempered, enchanted and named dagger and two ingots are theirs as it shuts and a book is back in the bag; what the friend gives is in our bag by itself; with the window up, a save has all of it as our player's, and so does a friend who leaves |
| `houses` | anywhere (it jumps to Breezehome and to Hjerim), in a save where neither is ours; it writes and loads saves of its own and ends Blood on Ice, load yours after | who may use a house's chests: a friend's chest and bookshelf open while they let everyone and not when they don't, one a quest needs until it is done; our tempered dagger comes back once as the chest closes with its menu open, and again after a save and a load; a bought house is ours, after a load too; the chest Blood on Ice needs is open until the quest is done. `house` says it all. What a friend's game does at our chests takes a second game |
| `chestrights` | anywhere (it jumps to Riverwood's inn and to Breezehome), in a save where nobody claims a container; empties our player's bag and the inn's wardrobe, writes and loads saves of its own; load a save after | who can use a container of any place: a friend's claim refuses our press and the same press opens it once they let everyone; ours from the menu sends the friend's take back until they are chosen; a save of before has no claim and the later one has it; a dagger our player made comes back once as a friend claims the container; in our own house one chest has its own rule. Passed in one real game |
| `housepick` | anywhere (it jumps to Breezehome), in a save where it is not ours, the mod's own files loaded | the friends an owner picks: a friend's chest stays shut until they choose our player and opens by the same press then; our own rule and the switch on the friend's page set in the menu, and the friend's game told each time |
| `held` | anywhere, in a save that never was in Nchardak or the Forgotten Vale (it jumps to both); it writes and loads a save of its own, load yours after | a cube a friend lays fills the pedestal here with none taken from us, and we take it out again, with a cube of our own; a gem a friend lays opens the portal here, goes back to them when we take it out; ours goes into our own socket when a friend lays theirs, and comes back out of it; a load brings a thing back to how the session has it |
| `altars` | anywhere (it jumps to Bromjunaar's sanctuary), in a save whose player never laid a mask there; it writes and loads a save of its own, load yours after | a friend's mask lies on its bust here too and ours stays with us; ours, laid, is told, and stays when a friend takes their own off their own bust; a load that undid it is told; one who took a mask and loads a save from before that, friend or ours, is handed it; a word alone is made by the bust's own script; Konahrik is there for our player after a friend took theirs. `altars` says what lies where. Played and passed, the steps `undo` and `door` too |
| `pickup` | anywhere (it jumps to Esbern's vault in Riften and to Riverwood); load a save again after | a loose thing the friend takes is out of our world, one taken in a room our player is not in as they come there; one of ours is told to the friend, once; so is a plant we harvest; of a thing both take at once each has one; a weapon off a rack that our player put down stays when a friend takes theirs |
| `stash` | anywhere (it jumps to Riverwood's inn); load the save again after | a script takes all our player carries and gives it back while a friend's game says the same of the same chest: every coin and dagger back, none of the friend's, neither told of the other's |
| `say` | near an NPC, General Subtitles on | an NPC's lines a friend hears go up in the subtitle area one at a time, stay, and come down (`talk subs`) |
| `chat` | in the world, in no menu | a friend's chat line is heard and on the HUD, ours reaches them, markup and a flood are refused, a muted friend's line is not shown, the chat page takes text (`chat`, counts only) |
| `pings` | outdoors in Tamriel, flat, nobody near (`cow Tamriel -4 -6`), no marker of our own on the map | our ping at a friend reaches their game; so does our own map marker, placed, moved, taken off and placed again (`pings mark`, `unmark`); a friend's ping and the marker on their own map are on our compass (`pings`, `markers`) and go, with the friend too; a tap, two taps, a hold and a tap on our own ping reach their game as what they mean, and the friend's words of a ping are shown here; a tap on a friend's ping answers it, and the friend's answer to ours is on its mark (not run yet); the arrow of a friend three metres above and below us is on our compass, and none at one metre; a friend's ping at a loose thing reads as loot with its name; a ping from inside a house is told and drawn nowhere |
| `talklines` | Riverwood's inn, by day, sound on, the game in English, the courier not met yet | a friend hears each line of our talks with three NPCs, the right words, in order, once each: greetings, an answer after a rejoin in the middle of the talk, and the courier's three in a row |
| `questend` | anywhere; load the save again after | a quest that fails, and one that completes, and goes off within that stage has its end in the session's record |
| `questfail` | anywhere; load the save again after | a quest a friend failed is failed here with the game's notice, and the session keeps it failed |
| `questplace` | a new character (`coc` will do) in which "Hitting the Books" was never taken; load a save again after | a quest nobody has begun, in another dungeon than the host's, is started again in the host's, once |
| `questplaceown` | the same | the game refuses the host's place: the quest runs again with its own dungeon, once, and the host is not asked to start it |
| `questplacebegun` | the same | not played yet: begun by our player, it keeps its dungeon, and the log says why |
| `questplaceheld` | the same | not played yet: our player had the quest's book in hand and got rid of it: it keeps its dungeon all the same |
| `questaway` | anywhere, in a save where the College and the Brotherhood have not begun; load it again after | stages a friend sets while our player is away: Dragonrend's words are taught, the next quests started, once, our player not moved; Knifepoint Ridge and Kilkreath Temple are open, and what a later stage switched back stays back |
| `gifts` | anywhere (it jumps to Riverwood's inn), a save in which "The Black Star", "Pieces of the Past", "The Cursed Tribe", "The Break of Dawn", "The Mind of Madness", "Waking Nightmare" and "Ill Met by Moonlight" are not begun; load it again after | the Skull of Corruption from a friend's pedestal comes to our player once, also after a second join; Volendrung lies in our world too; Dawnbreaker and the real Wabbajack come though their stages are left out here; Sinding's skin comes once, with its stage; an older save gets the Skull again, once; a world that took the other endings gets neither the Razor, the Black Star nor the skin; words and a spell a friend was taught in a talk are learned once |
| `razor` | anywhere (it jumps to Riverwood's inn, the shrine of Mehrunes Dagon and Nightcaller Temple), a save in which "Pieces of the Past" and "Waking Nightmare" are not begun; load it again after | not played yet: one Razor from a friend's end of the quest and one from the altar in our game alone, which our game takes for no object's gift; the Skull our player takes is one, and the friend hears of it |
| `gifthammer` | a save in which DA06 is not begun; load it again after | our player lays Shagrol's hammer on the altar: only Volendrung is a gift |
| `owncure` | anywhere (it jumps to Riverwood's inn); load the save again after | a friend is cured of vampirism: our vampire stays one, and their own quest for a cure stays where it was |
| `seranagift` | a new character, or a save where Serana's quest never ran; load it again after | a friend who becomes a vampire makes nobody else one |
| `curse` | anywhere, a save in which Dawnguard has not begun; load it again after | a friend lets Serana trap a part of their soul: her scene and its stage here put no curse on our player |
| `story` | a new character by `coc` from the main menu, the game quit after it | a character still in Helgen is apart and hears none of the session's quests; out of it, their story is brought through the four the session has finished to the one it is at |
| `story-start` | the same, another game | the same for a character that never played Helgen (another start), and the stewards' offer of a house begins for them |
| `story-rejoin` | the same, another game | a story quest left half way through its catch-up: after a second join it goes on once, still without its gifts |
| `scrolls` | the same, another game | a friend who joins after both Elder Scrolls a later quest needs were taken has one of each, and a second join gives no other |
| `talkwait` | Riverwood's inn, by day; load the save again after | a friend's quest step waits until our talk is over, and is made then |
| `modquests` | anywhere (it jumps to Riverwood's inn), with the test plugin in the game (`tools/testmod`); load the save again after | a mod's quests are shared by what they do; a far friend's stages in one move nobody, take no controls and no gold, and their scripts run to the end; our own do all of it |
| `creations` | anywhere (it jumps to Riverwood's inn), with the two Creations its header names; load the save again after | a real Creation's story with no journal tab is shared, and one that jails its player is that player's own: our quest, and we, stay where we were |
| `modhost` | as `modquests`, with the test plugin's rules file; load the save again after | our game the session's host: a stage the file says moves everyone warns our player and takes them along, an errand it keeps is each player's own, a job a friend started runs here with their picks |
| `modfriend` | as `modquests` | a bot the host: a quest whose version differs is ours alone, and a job and a story our player starts are asked of the host's game, then the session's |
| `oneside` | from the main menu with `-GoTo 'coc RiverwoodSleepingGiantInn'`, a world in which nobody has sworn to anyone in the civil war | the group takes one side: our player on no side takes its oath and the other's is closed, on the other side keeps the war to themselves, and is back in it when the group changes; our game the host: a friend's other oath is refused and starts nothing here, the crown is announced, the general of our side whom that friend's game says dead lives on here, the switch turns it off. Played and passed |
| `onesidedlc` | from the main menu with `-GoTo 'coc RiverwoodSleepingGiantInn'`, a world in which neither Dawnguard's nor Dragonborn's story has begun | the same in Dawnguard and in Thirsk: our player on no side is brought to the friend's, keeps both stories to themselves beside a group of the other, and as the host makes the group's choice; a friend of the other side changes nothing here. Played and passed. Harkon's lesson begins only for the one he bit (step `bitten`) |
| `friendsuse` | anywhere, in a game that has not opened Volunruud's door nor come to the Companions' blood font; load a save after it | a friend's use of Volunruud's door takes nothing of ours; a friend who drinks at the font turns alone: our race, controls and place stay, our game does not say we have beast blood, and Aela has her race and gear back; our hit with Nettlebane on a root of the Eldergleam is read for the others |
| `keeps` | anywhere (it jumps to Riverwood's inn), in a save where the quests it names have not begun; load it again after | stages a friend sets near us that would take gold, thirty nirnroots, dragon souls and our race: all kept; our own stage takes its gold; a container a script puts everything in is ours alone |
| `embassy` | anywhere (it jumps to Riverwood's inn, Whiterun and the embassy), a save in which "Diplomatic Immunity" is not begun; load it again after | what our player puts by for the embassy is kept: the friend's next stage waits while the container is open, and what comes too late goes on to the kitchen's chest, to Delphine's, or, once, into the bag when her door is locked, and what they keep there later stays; a far player's step to another town does not end the embassy; one left in the hall is brought to the friend past the doors, or set in the kitchen when nobody is, and one alone there after the group has left is set outside. Not Malborn's own scenes nor a second real game |
| `valor` | anywhere (it jumps to the Hall of Valor), a save in which "Dragonslayer" is not begun; load it again after | nobody is left in the Hall of Valor when its doors lock: one still inside is brought to the friend on the field, or set before the doors; whoever is still in Sovngarde goes home when a friend far away ends the story. Not a second real game, nor the fight and the farewell |
| `doors` | anywhere (it jumps to Solitude and Markarth), a save in which `DB09` and `DA10` are not begun; load it again after | nobody is left behind the doors a quest locks in the Emperor's tower in Solitude and the abandoned house in Markarth: our player is set before them. Nor outside of them: with a friend in the tower or without one, and with nobody but the priest in the house, using the locked door takes our player in, standing before it does not; alone in the tower without the cook, using it takes them out, and in again only once a friend is in there. Among the tower's guards and nobles, with fighting on, nobody is their enemy a minute later. Each step played once, over four starts of the game; not yet from start to end in one go. Not a second real game |
| `questfaults` | anywhere, alone (it jumps to Nilheim, Valerica's laboratory and Kilkreath), a save in which `dunNilheimQST`, `DLC1VQ04` and `DA09` are not begun; load it again after | faults of the game's own quests are mended: Telrav goes on to his camp with one guard dead, the way into the Soul Cairn is open again after its trigger, and who is shut in at Kilkreath is set down at the statue |
| `kilkreathfriend` | two real games ([below](#two-games)), `DA09` begun in neither; the first hosts | the sword of Kilkreath is taken with the pad while the friend, behind the last door, is out of the session: back in it they are set down at the statue, where the other comes down too, and the quest is over for both |
| `held071` | anywhere with `-GoTo 'coc RiverwoodSleepingGiantInn'` (it jumps to Whiterun), in a world where `C02`, `DB02` and `DLC1VQ07` never began; load a save again after | the yard behind the Companions' hall after a friend's ceremony, and Astrid's shack after a friend had her talk, give our player's controls back; and once a friend has the shack's key, our player is set before its door; in the Chantry's last hall (this step puts the quest at that stage by the console), whose end a friend had first, they can open things again a minute after its scenes |
| `leftout` | anywhere (it jumps to Riverwood's inn), a save in which "The Black Star" is not begun; load it again after | a stage left out here for a far friend does not keep our player's controls: they come back alone, and our player is not moved |
| `latescene` | anywhere (it jumps to Riverwood's inn and to Snow Veil Sanctum), a save in which "Speaking With Silence" is not begun; load it again after | a scene our player comes to 20 s after the friend plays to its end: the friend's stages neither begin it late nor end it in the middle |
| `pastscene` | the same | a player whose own quest is before that scene, joining a session past it, is brought to the quest's end without it, and the box in the ruin does not start it again |
| `scenecast` | anywhere (it jumps to the Blue Palace); a new character will do; load a save again after | not played yet, and it measures: whether a scene with a walk comes to its end when a friend's game runs the one who walks, for one that walks to the goal, one that stands still and one whose states don't come |
| `oath` | anywhere (it jumps to Nightingale Hall); a new character will do; load a save again after | a scene that takes our player's controls comes to its end with its cast split between two games: the friend leads, the friend gets no further and loses the lead to ours, our game leads and keeps the cast |
| `safe` | anywhere with `-GoTo 'coc RiverwoodSleepingGiantInn'`, in a world where `MG08` never began; load a save again after | an NPC a friend's script lets be hurt can be hurt here; the host's load of a save made after it says so to the session, and in an older save the host loads he is safe again (split off `oath`, where it was played before the host said how he stands; not played since; it writes and loads saves of its own, `SkyrimCoopLaneSafe` and three more) |
| `balcony` | anywhere with `-GoTo 'coc RiverwoodSleepingGiantInn'`, in a world where `DLC1VQ07` never began; load a save again after | not played as a lane yet (the walk was, by hand): a player whose friend was at the Chantry's balcony first finds its hall open and walks through it to the bow's pedestal, and again after a save and a load there; the fight does not begin (it writes and loads a save of its own, `SkyrimCoopLaneBalcony`) |
| `reborn` | outdoors, flat, nobody near (`cow Tamriel -4 -6`) | a horse of ours killed and deleted, and the next one the engine makes under its form id: it lives, and dies only of its own death (a summon ends the same way; the console's cast makes none here) |
| `reused` | outdoors, flat, nobody near (`cow Tamriel -4 -6`) | a friend's spawn whose form id goes to its game's next NPC: the old copy goes and a new one is placed, the old one's end said or not |
| `madeback` | outdoors, flat, nobody near (`cow Tamriel -4 -6`), autosaves off | a horse our game made, killed, then alive again by a load of a save from before: its old end is said first, the server keeps what made it, and its later end is told |
| `horses` | anywhere outdoors: it goes to `walk`'s place, no horse needed; load a save again after | each player's own horse: a friend borrows ours (out of sight here, back where they got off), our player calls it back from the menu, the friend gives it back while our player is inside Whiterun; our player borrows theirs and gives it back, and saves and loads on it. `horses` says whose each is, who has it and the last ridden one. What the friend sees takes a second game |
| `copyback` | anywhere outdoors: it goes to the plain east of Whiterun, and into the city; load a save again after | a friend's horse seen on the plain, our player away in Whiterun: ended meanwhile, no such body stands there as our player comes back, and nothing is shared as ours; alive still, it is the same copy again, once, and goes when its friend's game ends it. Played and passed |
| `horsebody` | the same place; it jumps to the plain east of Whiterun and back | a friend's dead horse: its body is there again as our player comes back, holding what it held (its rolled things the same ones), and goes when the friend's game deletes it; after a load it does not come back |
| `bodythings` | the same place (`cow Tamriel -4 -6`); it jumps to the plain east of Whiterun and to Bleak Falls Barrow; writes a save of its own; load a save after | a friend's dead made one holds the same things after a walk away and after a save; our own tempered, enchanted, named dagger is back in the bag, whole, from such a body and from a chest, also by Take All, when the friend leaves and when the session ends with the menu open |
| `leftbody` | the same place; it jumps to the plain east of Whiterun | a dead horse of ours a friend took from, deleted by the engine as our player goes away: said gone, and the take goes from the session with it |
| `bodyheap` | anywhere outdoors; load a save again after | forty skeletons made and killed on one spot: the physics asks for more room than the game's 4 MB, gets it, and the game goes on |
| `bodybow` | anywhere (it goes to `WarehouseBookshelves` itself); load a save again after | an archer's bow is laid with the body (a quiver has no body of its own and goes with the bones), a weapon the friend's game says nothing of stays where it fell and is taken from the body, once |
| `bodylay` | anywhere (it goes to `WarehouseBookshelves` itself); load a save again after | a body whose place in the friend's game is far off stays where it fell while our player looks at it, and is laid there with its weapon, the same or another, once they look away |
| `bodyreach` | outdoors, flat, nobody near (`cow Tamriel -4 -6`); load a save again after | a body our player can search is not laid where nobody could (600 units under the ground in the friend's game), and is laid by the next word of it that can be reached |
| `restrained` | anywhere (it jumps to the pit's back room), with the Creation "A Dying Wish", its quest never begun; load the save again after | five fighters a friend killed, three of them restrained by their quest as they die here: all stay dead, the quest hears of it, and the session has none of them raised |
| `restrainedown` | outdoors, flat, nobody near (`cow Tamriel -4 -6`) | a horse of ours killed, then restrained and made unconscious by the console: it stays dead, in the session too; a resurrect still raises it |
| `killess` | anywhere (it jumps to the College's hall, to Riverwood's inn, to Dragonsreach and to a test hall); load a save again after | a quest's script that takes an essential NPC's protection off and kills it is told to the game that runs it, and kills it there, in a save too; a friend's real blow, a plain script's kill and an older game's guess leave it alive, and so does the marked kill of one a running quest here holds; last, a plain blow of our player's kills one our game runs, and the friend is told it was our player |
| `raised` | anywhere (it goes to its own cell, kills two of a village and writes a save of its own); load a save again after | a dead villager a friend raises while our player searches him lies till the menu shuts, then stands here in the engine's own raised state, our blow reaches the friend's game, and a save made meanwhile and loaded without the session has him dead with all he carries, his death told to no script again; he falls when the friend's game says so; our dagger brings a kill move on a living man and none on him, whom the plain blow fells in the friend's game |
| `raisedown` | anywhere (it goes to its own cell, kills two of a village and writes a save of its own); load a save again after | a body our player raises is told to the friend, struck once, and falls without a second death; our own save made while she is up has her once, never alive; a plain blow on a body the friend has up, before a living witness, books no assault, and one on a living man before the same witness does |
| `oldkill` | anywhere (it jumps to an empty room and writes three saves of its own); load a save again after | a friend's spawn our player killed is no second murder of theirs at a save: no bounty and no fight before a witness, two saves over; a real murder before the same witness is noticed |
| `nokiller` | anywhere (it jumps to Riverwood's inn); load a save again after | a quest's kill in a friend's game is nobody's death here and in every game, a friend's real blow still theirs; ours on a copy brings no villager on our player even when an older game names them its killer, where a murder does |
| `protected` | anywhere (it jumps to Riverwood's inn); load a save again after | one only a player may kill (an Alik'r warrior) dies at the first word of a friend's kill, not at a later try; about a minute |
| `protectedblow` | anywhere (it jumps to Riverwood's inn); load a save again after | one only a player may kill, run by our game, dies of a friend's own killing blow, and is their kill; about a minute |
| `helddeath` | anywhere (it jumps to Riverwood's inn); load a save again after | one only a player may kill, whose death a script holds back, lives through a friend's killing blow and dies when the script lets go; about a minute |
| `pitout` | anywhere, with the Creation "A Dying Wish", its quest never begun; load the save again after | our player goes into its pit by the way out, as after a friend's play unlocked it, and walks out again by the door they came by (the virtual pad and the crosshair; the lever of the gate by `use`); a save made then loads with the way still open; its last step takes the wall away by hand, so a red before it is the wall and not the aim |
| `pitstory` | the same | whose quest it is: the wall stands until the quest's own stage 80, also after a save and a load where the way out's door puts who comes in; passes on 0.3.0 as well |
| `pitstuck` | the same | who went in that way, walked up to the wall and saved there, gets out after loading that save in a session |
| `talkstate` | anywhere (it jumps to Riverwood's inn) | `describe`'s `scene`, `commandedBy`, `fade` and `talking` of an NPC at rest and in a talk with our player |
| `miraakleads` | anywhere (it jumps to a test hall, then to Miraak's summit), Dragonborn's last quest not begun; load a save again after | a save made as the ride to Miraak held our player, whose end never comes, lets them go after the load; then our game leads him: a dragon that died without our player is counted, the other two die by him, a friend's blow takes his health, none does while he is a ghost, he dies and pays our player once, also after a load |
| `miraaksits` | the same | brought down by blows of an ordinary size he sits down where he dies, his own scene ends him and he pays once; in the same world loaded again, set on the rim of the summit once beaten, or with nothing there to sit on, his book rises all the same after a while, he pays, his gear lies on his body, and our player is free to go |
| `blackbook` | the same | gone to a friend in Apocrypha and out of the session at once, or in by another way than our own move, our player gets out by the book there and stands where they last stood outside, though they read no book and the books' quest never ran |
| `miraakfriend` | the same | a friend's game leads him: our player comes by the friend's ask, is not held by the friend's ride, gets the souls once, also after a load, loots him when the friend has gone, and goes home by the book to where they stood |
| `ending` | Riverwood's inn (`-GoTo 'coc RiverwoodSleepingGiantInn'`: the friend stands where the lane begins), the main story not begun; load a save again after | the farewell in Sovngarde begun together and ended by a friend far away: it holds our player at first, and lets go by itself after two minutes |
| `stuck` | anywhere (it jumps to Riverwood's inn and to Irkngthand), with the Creation "A Dying Wish"; load the save again after | a quest a friend is ahead in never leaves our player without controls: Mercer's room gives them back, saving and waiting too; controls taken by something else are left alone; "A Dying Wish" stays our own |
| `vampire` | anywhere (it jumps to Riverwood's inn) | a friend who becomes a vampire is still there and of the vampire race, of two races; as a werewolf they are one; cured, their own race again |
| `beasts` | anywhere (it jumps to Riverwood's inn); writes a save of its own; load a save after | a friend is a werewolf and themselves again with their face; a vampire lord goes up and down; an NPC changed by a friend's script is changed here, never in our save, and back; one our own game changed stays so; our player turns by the game's own power, saves and loads so, and has the whole bag after; who fought the friend fights the beast |
| `ownlord` | anywhere (it jumps to a hall with nobody in it); gives our player a vampire's race and writes a save of its own; load a save after | our player turns into a vampire lord by the game's own power, goes up and down, saves and loads as one, turns back by the game's own power, and has the same bag and the same gear on; the friend hears each |
| `looksmod` | as `racemenu`, with our own test clothes and hair in the game's folder (`tools/looksmod`) | an outfit of 18 pieces on every slot from 44 to 60 a player may use, body, hands and feet, one piece seen through, one with a heel, one with a slider, and hair of 14,000 points: each on the stand-in as on us; then a friend in clothes of a mod nobody here has, shown in the base game's |
| `racemenu` | anywhere (it jumps to Riverwood's inn), with RaceMenu and a body with its sliders; writes a save of its own; load a save after | what RaceMenu and BodySlide let a player change is on their stand-in: sliders, a picture on the skin, what the skin is drawn with, a dye, a bone, a sculpted head, clothes and body made in another shape. Each shape the stand-in is drawn with is compared with ours, point by point, with its texture and colours. First with a friend's game that sends none of it, so the comparison is seen to find the difference; then three friends at once, clothes off and on (no copies of meshes left behind), a sculpted head beside others' that must not change, and a save, which may hold nothing of any of them |
| `friendlooks` | with `-Quit`; anywhere (it jumps to Riverwood's inn), with RaceMenu, its plugins on, and a character with nothing of its own set in it; writes and loads two saves of its own | a friend has their slider, their bone's size and their picture on the skin from RaceMenu, one who comes later, after their body is built again, after a save, after our player was away and after a load too; the picture waited for their 3D, and is drawn; the game quits well with that friend here. RaceMenu's own crash at the quit of a player with bones of their own is not judged. About five minutes |
| `facepaint` | anywhere (it jumps to Riverwood's inn); writes and loads a save of its own; load a save after | a friend's face shows the picture our own game draws on ours, read back from the graphics card and compared, for two tints and after its 3D is built again on its head's first frame; then three friends at once and us, each face compared with its owner's picture, two with one skin tone: after our paint changed in the race menu, a friend's changed, everyone changed clothes, one left and came back, a save and its load |
| `facereload` | anywhere (it jumps to Riverwood's inn); writes and loads a save of its own; load a save after | the same picture on a friend after our game saved and loaded; none of it on the next friend once they left |
| `skintone` | anywhere (it jumps to Riverwood's inn); load the save again after | our player's body colour, skin tone and head parts are sent as our own game draws them: the default character, a vampire, cured |
| `goto` | anywhere (it jumps to Riverwood's bridge and to the plain west of Whiterun), the game in English; load a save again after | our player goes to a friend under water and to one on a horse, unhurt and with the controls on, and not twice in ten seconds; a friend in a place with no way out, in jail, in the air, in the opening or in a paused menu is refused, and nothing happens to our player; nor do they go while down, in combat, mounted or in a menu; asked to come before the Hall of Valor (the bot's `bring`) they are told why not |
| `prompt` | anywhere, the hands down (it jumps to the plain east of Whiterun); load the save again after | our player sneaks: a person of this game still has a prompt and opens to a pickpocket; a friend, standing and then lying, has none and opens to nothing; downed, they are still helped up by standing beside them |
| `heal` | outdoors, flat and empty (`cow Tamriel -4 -6`) | a friend's Heal Other raises our player's health, their Flames is refused; our Heal Other and Healing Hands, cast at the stand-in through the pad, reach the friend, a perk's strength with them |
| `hostrules` | anywhere (it jumps to the plain east of Whiterun), the game in English; load the save again after | the host's rules, the bot hosting: with friendly fire off a friend's blow, arrow and spell take nothing, with it on a blow takes what the friend's game says it does; our blows' strength (skill, perks) and spell reach the friend; our follower and summon, and the friend's, are spared; the same blow at Novice, Adept and Legendary takes half, once and three times; `secondsLeft` of our player down is the host's; all of it ends with the session |
| `companions` | anywhere (it jumps to the plain east of Whiterun), the game in English; load the save again after | a friend's atronach, familiar and raised body, the bot hosting with friendly fire off: enemies of our player and follower while our game does not know them for the friend's, and none once it does, a stray blow of ours included; a wolf still may fight the atronach, and so may a soldier it struck and the comrade beside him, neither of whom may for a wolf it struck |
| `report` | anywhere | the bug report, asked for by the dev channel and in the menu, holds none of this PC's real names and numbers; the message after a crash (`report crash`) is still on the HUD 13 seconds later, and gone for good once the About page was opened (the game in English) |
| `mods` | anywhere, the game in English | a friend with other mods: the notice on the HUD (`hudtext`), the log, the menu's Compare mods page |
| `removeban` | anywhere; nobody banned here before; UDP 7780 free | this game hosts: in the menu a friend is removed and comes back, is banned and turned away, after hosting again too, and is let in again |
| `askjoin` | anywhere, the game in English; UDP 7780 free | this game hosts and is asked before a player is let in: the notice on the HUD, a friend let in in the menu who comes back without a question, one whose line drops and is let in meanwhile, a stranger turned away, one banned (and the ban lifted), one never answered; about five minutes; not run yet |
| `healxp` | outdoors, flat and empty (`cow Tamriel -4 -6`); load the save again after | a friend's Heal Other is said to have restored all of itself on our wounded player and nothing at full health; ours on a friend gives Restoration experience only once their game says what it restored, and Healing Hands no more than the time they were held |
| `sneak` | anywhere, the hands down (it jumps to a test hall); load the save again after | our player's dagger on a copy is a sneak attack only when the friend's game says the NPC hasn't noticed them, and the word ends when the friend lets go of the NPC; an NPC of ours, his back to a friend who sneaks in the dark, hears them run in heavy armour, and neither standing nor creeping with a high skill; not run yet |
| `textures` | anywhere, in a game just started | long trips between Whiterun and Solitude, alone and with three friends, leave the graphics card's memory within 300 MB of what it was ([TEXTURE-LEAK.md](TEXTURE-LEAK.md)) |
| `rest` | somewhere quiet where waiting is allowed; load a save again after | a friend asks for 8 hours: nothing passes for the ask, nor for our yes, until they have rested, then our own clock moves by 8; the same from 22:00, through midnight to the next day; a refusal passes nothing; our Wait menu opened with nobody asked is shut and the mod's menu asks instead, and once agreed the Wait menu opens again by itself, the wait is made and told |
| `weather` | outdoors under Tamriel's sky | a friend's storm is our sky until it ends; following a friend's sky, our Clear Skies and Storm Call are asked of its owner and a heal on ourselves asks nothing |
| `catchup` | anywhere; load the save again after | the same use of One-Handed five levels behind the group gains half as much again (`xp gained`), a level given by the console is no use of it; a friend's combat XP gives us the host's half, less of it when we are ahead; a friend still in the opening is left out of the average |
| `stagger` | outdoors, flat, nobody near | a friend's stagger twice: `staggered` 1 then 0 by itself, its size and way; the same on an NPC, and its recoil |
| `knock` | outdoors, flat, nobody near | a friend paralysed, then pushed: `paralyzed`, `knock`, `ragdoll`, lying, and up again; an NPC paralysed, down in the same call |
| `groupdown` | anywhere, god mode off: it goes to its own hall, then to `walk`'s place; load a save again after | the whole group down: nothing with a friend on their feet or the host's switch off; a portcullis and an invisible wall that shut right behind our player are not gone back through; no fourth start in a row, a helper in the last seconds; outdoors with a friend near, with one far off, and knocked down with a follower along. Health, view, legs, things, no save and no load |
| `downride` | anywhere outdoors: it goes to `walk`'s place; load a save after | our player goes down on a horse with the whole group down: off the horse at the blow, at the new start on foot, and able to walk |
| `downlying` | outdoors on flat open ground, nobody near (`cow Tamriel -4 -6`) | our player goes down while they lie paralysed and gets up by themselves: the engine's knock state over fifteen seconds after it, and whether they walk and turn |
| `dragons` | anywhere (it jumps to Riverwood's inn, to a burial mound and to open ground); load the save again after | the wait for the next dragon, put off by either game, is one for both and for one who joins, never brought nearer and never longer than our own game's scripts would make it, and another script's shorter peace is not said; a dragon its burial mound holds is let out here by the mound's script once a friend's game that runs it says it is up; a hold that begins here later stays until the friend's game said its own held and up again, then goes at once, on the ground or free to fly as there; of two attacks in one place the one begun later is ended, theirs or ours, ours with its quest (a stand-in of the same kind: no dragon quest can be begun by the console). About five minutes. Not played yet |
| `changes` | anywhere (it jumps to Riverwood's inn); writes a save of its own; load a save after | an NPC a friend's spell turned into something is unseen in ours and seen again, also when the friend leaves meanwhile, when we go away meanwhile, and in a save made meanwhile; our spell makes an animal of an NPC a friend's game ran, the friend is told, and it comes back alive. Not played yet |
| `beyond` | anywhere (it jumps to the Soul Cairn), `DLC1VQ05` not begun; writes a save of its own; load a save after | "Beyond Death" for two: the wall before Valerica is gone once a friend's stage is past it, and our player walks through; Durnehviir, raised where nobody is, lives on his perch after our own kill, where our player hears him out and has the three words of his shout, and after one in a friend's game, where he answers; one who only died stays dead. The friend is a bot. Played on 1.7.104 only. |
| `eye` | anywhere (it jumps to the College of Winterhold), `MG07` and `MG08` not begun; writes a save of its own; load a save after | "The Eye of Magnus" for two: a far friend's stages take the wall off the College's bridge and let our staff work on the Eye; Quaranir's coming waits until our player is in the hall; the Eye and he are gone once the quest has ended. The friend is a bot. Played on 1.7.104 only. |
| `guild` | anywhere (it jumps to Nightingale Hall and Irkngthand), `TG08A` and `TG08B` not begun; a character below level 19; writes saves of its own; load a save after | the end of the Thieves Guild for two, with Karliah run here and Brynjolf by the friend: their walks are counted, the gate she opens is open here too, the armour comes once to a player the stone gave none, the flooded hall opens for one who came late, also after a load in the middle of the flood, and a drowned player is helped up. The friend is a bot. Played on 1.7.104 only. |
| `guildwalks` | anywhere (it jumps to Nightingale Hall), `TG08A` not begun; a character below level 19; writes a save of its own; load a save after | Karliah and Brynjolf run by friends on the way to the oath: a copy on its marker ends its walk here, and with both beside theirs they are counted all the same; our stone gives the armour after a friend used theirs. The friends are bots. Played on 1.7.104 only. |
| `gardener` | anywhere (it jumps to Skaal Village and into the second Black Book), Dragonborn there, `DLC2MQ05` not begun; writes a save of its own; load a save after | "The Gardener of Men" for two: the voice of the book talks with nobody far away, a player left alone before it can still answer it, the village's scene comes to its end by itself, also when the friend who led it left with Storn dead, and is not left over for a player who comes later. The friend is a bot. Every step has passed, but over several starts of the game, with the lane's own faults mended between; not yet from start to end in one go. Not a second real game |
| `bendwill` | anywhere (it jumps to Riverwood's inn), Dragonborn there; writes a save of its own; load a save after | our player's Bend Will on a man a friend's game runs makes him ours for thirty seconds and nobody's after, also when a friend's game takes him over meanwhile and in a save made meanwhile. The placed copy of a friend's own follower is left alone. Every step has been played, not yet from start to end in one go; one check was corrected and judged again on the same log |
| `shouts` | anywhere (it jumps to High Hrothgar, then to the Throat of the World), the main story's MQ105 and MQ206 not begun; load a save again after | our player's shout on somebody a friend's game runs: the first lesson (MQ105 25), three phantoms (90), Dragonrend on Alduin (MQ206 180); nothing hurts him before it, our fire does while it holds, and nothing again once it is over |
| `odahviing` | anywhere (it jumps to Dragonsreach), the main story's MQ301 not begun; load a save again after | Odahviing in a friend's game, ours switched off by stage 120, is seen here; ours, turned on the friend by their blow, fights "the player" for his quest's script (`fights`) |
| `trap` | anywhere (it jumps to Dragonsreach and Riverwood's inn), the main story's MQ301 not begun; it writes a save of its own (`SkyrimCoopLaneTrap`) and loads it at its end | Odahviing trapped in a friend's game while our player is far away, and the friend gone before the scene is over: our game ends it, he is in the trap here too, held, and the talk with him takes the main quest on. About five minutes. |
| `talks` | anywhere (it jumps to High Hrothgar), the main story's MQ302 not begun; load a save again after | a friend bargains at the peace talks, and our own world would answer otherwise: the friend's answer is made here and not ours, one scene plays, and the talks go on by it. About four minutes. |
| `harkon` | anywhere (it jumps to his hall), Dawnguard's last quest not begun; load a save again after | Harkon run by a friend's game: his script does not begin here, our blows leave him the friend's, his other body dies here on the friend's word though a script holds its death back, and let go of he is led by our script |
| `harkonend` | two real games ([below](#two-games)), Dawnguard's last quest begun in neither | Harkon fought to his end with the pad, three times at his shrine, where the friend's arrow from Auriel's Bow brings his shield down in the game that runs him; the quest's end and the opened door in both |
| `sigdis` | anywhere (it jumps to `ReachwaterRock01`), the Gauldur brothers' last quest not begun; load a save after it | Sigdis run by a friend: our script makes none of his doubles or jumps; the friend crashes in the middle of a jump: he stands here, to be hit; run by our game: three doubles, the jump told once, a double gone by the friend's blow and by our arrow, none left at his fall; our player shoots, as no way leads up to his ledges |
| `jyrik` | anywhere (it jumps to Saarthal), "Under Saarthal" not begun; load a save after it | Jyrik run by a friend: Tolfdir's scene here takes his protection off and our blow goes to his runner; the friend leaves and he fights on here; he falls by our blows, the barrier round the Eye is gone, and Tolfdir's talk sets the next stage, for the friend too |
| `mikrul` | anywhere (it jumps to Folgunthur), "Forbidden Legend" not begun; load a save after it | Mikrul run by a friend, who leaves in mid-fight: he fights on here; the friend's blow is his last and his thralls fall with him (red on 0.8.0); taking his part of the amulet sets the stage |
| `mikrulend` `jyrikend` | the same places and quest as `sigdis`, each in a world loaded anew | his brothers' last fights, run by a friend: our script makes no jump; Mikrul falls there and the story goes on here; Jyrik's friend crashes, he stands here, jumps for our arrows and falls |
| `haknir` | anywhere (it jumps to `DLC2GyldenhulBarrow01`), Haknir's quest not begun; load a save after it. `sigdis` may follow in the same game | Haknir left at his refuge by a friend who goes: he comes out within seconds, to where our own script had him; then alone, a wave of his crew's: he waits it out and his own script has him back |
| `karstaag` | anywhere (it goes to Solstheim), his quest not begun; load a save after it. May follow `haknir` and `sigdis` in the same game | a friend strikes Karstaag, whom our game runs, and our player nobody: above 80 of 100 of his health no wraith comes, below it three |
| `mercer` | anywhere (it goes to Irkngthand), his quest not begun; load a save after it | Mercer, whom the friend's game runs, is not hidden by our own script, is unseen and seen again as his runner says, and once our game runs him our script hides him and the friend is told |
| `harkonswap` | the same as `harkon` | Harkon left by his runner in his other body: this game's script is put on it, goes on, and asks for his first body |
| `minds` | anywhere (it jumps to Riverwood's inn, then to open ground); load the save again after | a friend's Calm on our NPC, and one who joins hears of it; an NPC paralysed in a friend's game is paralysed here once ours; Ice Spike's Deep Freeze with and without its perk; a fury in a friend's game shown and ended on our copy; our own Calm sent to the game that runs the NPC. Not played yet |
| `menustill` | anywhere outdoors (it goes to cell Tamriel 10,0); load the save again after | an NPC our game runs stands still for the friend while our player's journal is open, is let go of after 5 seconds, walks on in the friend's game from where he stood, and comes back the same way |
| `menuedges` | as `menustill` | the friend in a menu too, the menu shut as the NPC is let go of, the friend leaving with him, and a fight: he is run by one game, and the fight goes on |
| `downed` | outdoors, flat, nobody near; a save you can load again | a downed friend's stand-in kneels and gets up; one that fell here is replaced; one taken away is `wantsDelete`; our player goes down and is helped up, also when another co-op mod left them unkillable in their save |
| `killmove` | anywhere (it jumps to Riverwood's inn); load a save again after | kill moves both ways, begun by the dev channel or the bot: said once, played on the right two, both seen in it by the engine's own flag and against each other, let go, one death by the right hand; on our player it ends in going down, nothing lost. A victim laid down before their runner says they died lies there till then, and the one who stabs is not stopped short. Not whether the game chooses one by itself, nor how it looks |
| `killpick` | anywhere (it jumps to a test hall); load a save again after | a kill move the game picks by itself on one real blow of our player's: told to the friend on the right two, one death. Not how often the game picks one in play |
| `standkill` | anywhere (it jumps to a test hall, then to the plain east of Whiterun); load a save again after | our player's plain blow brings a kill move on a weak man and, in the same place, none on a friend's stand-in just as weak, which is a ghost here; an enemy our game runs fights a stand-in for a minute and takes none either |
| `bringnpc` | anywhere (it jumps to a test hall and to Riverwood's inn); it writes and loads a save of its own, load yours after | a friend's NPC whose own reference is far from here: a copy shows him, walks, draws, is in no save and back after it, gives way to ours, put in his place, when nobody runs him, gives way when ours comes, dies as his runner says; ours stays at home alive, and dies of the same death, counted once. A kill in a cell our player just left is told, whoever runs the NPC. Not how the change from one to the other looks, nor a real follower with a real friend |
| `npc-indoors` | anywhere (it jumps to Riverwood); it writes and loads a save of its own, load yours after | an NPC the friend's game runs goes into his house, and ours is in it too, with no copy left at the forge; a copy our player presses on stays and is the same one; the next game to run him has him where the last one did; one our game runs who goes indoors by himself stays ours while the friend stands where he was. Alvor's own day stands still meanwhile; the innkeeper's man, whose day may not be stopped, is put back when he is seen outside again. Our own save made in the session, and our world after it, have him where he was before. Not a real talk, his own walk through the door, nor a second real game |
| `scriptsave` | only on 1.5.97; anywhere (it jumps to Riverwood); the game writes a save of its own, `Save<n>_...`, moved aside; load yours after | a save a quest's script asks for, which that version writes from a call of its own: no stand-in in it, our dagger that lay in the session is, and the smith, whose day stood still in the session, goes on |
| `followers` | anywhere, with no follower of your own (it jumps to a test hall and to Riverwood); it writes and loads saves of its own, load yours after | a man a friend has can't be hired (the game's own count); hired all the same, ours waits, through a save and a load, and follows when the friend lets go; the body of our player's own follower opens to them, after a load too, and so does a second player's own; a copy shows a friend's while ours stays where he is, out of sight: not drawn, not hit, not under the crosshair, nothing of it in three saves, all he carried still his, and there as ever after his cell unloaded and a load; an enemy beside him never finds him (without that hook the game ends there); one who waits is told so anew within a fast travel off the map that saves first ("save on travel"); switched off for good when a quest says so. Not a hire in the game's own talk, nor whether one who follows comes along on that travel, a real friend's game on the other side, a hireling paid in gold, nor a quest's companion |
| `unseen` | anywhere, with no follower of your own (it jumps to Riverwood's inn); it writes and loads a save of its own, load yours after | our follower, hidden while a friend has the same one, is drawn, solid and hit again once the friend says goodbye, and after a load of a save made while he was hidden; our player's own swing takes health from him. Not how it looks, nor a real friend's game |

The bot's word for `healxp`, for `--do`: `healsback SHARE` (from then on it says each heal on it restored that share, 0 to 1; without
it the bot says nothing).

The bot's words for `sneak`: `sneakself SKILL NOISE WEIGHT LIGHT [moving|running] [unseen]` (how its character sneaks) and `seen HEX ID LEVEL|off` (how far
an NPC it runs has noticed that player, said again every 2 s until `off`).

The bot's flags for `heal` and `weather`: `--heal-player SECONDS:ID:ITEM:MAGNITUDE[:INDEX]` (its own spell on a player; ID 0 is the
first other one), `--clock WORLD:WEATHER[:HOUR]` (it says the session's clock, when it is the clock's owner: in the
session before the game; and it takes a friend's weather magic as the owner's game does), `--ask-weather
SECONDS:WORLD:WEATHER[:held|once]` and `--end-weather-at SECONDS`.

`--quest-stage HEX:STAGE:SECONDS`: that quest's stage was set in the bot's game (`queststage` in a script).
`questgift HEX STAGE ITEM [REF [FROM]]`: an object of that quest gave the bot's player that item as it set that stage; with REF, it put that reference in the bot's world.
`queststart HEX [ALIAS=HEX ...]`: that quest was started in the bot's game, with those references in its aliases; `questrun HEX [ALIAS=[L]HEX ...]`: the bot is the host and that quest runs in its game, its aliases
holding those references, or locations (`L`); `siderows [STORY=KIND=STAGE=HEX ...]` (a bot that is the host: the stories with two sides), `side STORY a|b|none [was]` (the side its own world is on), `sideask STORY [crown]` (it is about to choose); `questlooks
HEX HEX`: what a mod's quest looks like in the bot's game. `--take-starts HEX`: the bot, as the host, starts what a friend's
game started and says it as its run (HEX: the quest that is a job, 0 for none). Who the host is, a lane's server is told:
`server --host first` is the first game that joins, `server --host HEX` the player with that `--identity`.

For `catchup`: the bot's `--level N` (its character's level) and the script lines `level N [opening]` (still in Helgen) and `earnxp XP` (what its combat
skills earned); the server's `--catch-up-xp` and `--share-combat-xp`; and the dev command `xp`: the rules, our level, the
average and what is made of them, `xp mark <skill>` (its actor value, 6 One-Handed) and `xp gained [xp]`, what that skill has
gained since by the game's own count, `times=` that many times the XP given.

The bot's flags for the NPC lanes: `--watch HEX` (what an NPC does as its states say it: walks, stands with its states still
coming, jumps, is heard of no more, and who runs it), `--take-npcs 1` (it asks for a watched NPC once its runner lets it go and
has it walk on), `--release HEX:SECONDS` and `--menu FROM:TO` (its player is in a menu that pauses their game between those
seconds).

The bot's flags the lanes use beyond the old ones: `--trap`, `--take`, `--put` and `--use` (what became of a trap, a
claw door or a chest, and a mechanism used with the items it lends, each at its second: bot/Script.h), `--relative 1`
(its points are offsets from where the player stood), `--face DEGREES` (it keeps that heading whichever way it goes, so
going sideways is a strafe) and `--do SECONDS:VERB[:WORD...];...` (any lines of a script, bot/Script.h: `act` a graph
event, `react` a hit reaction on an NPC, `knock`, `down`, `help`, `ping`, `waypoint`, `nowaypoint`...). `--chat SECONDS:TEXT` types a line of the text chat. `getup` ends the sit and the knock the bot is in;
in neither it is refused, and the bot's exit code is 6, so end with `expect exit bot:<name> 0`.


The bot's part in a new game together: `--ready 1` (ready in each room it finds open), `--opening SECONDS` (apart from the
world that long once the new game starts), and in a script `apart on|off`, and `room` and `start` for a bot that hosts
(`--identity` as the server's `--host-identity`).
## A lane that starts the game itself: `rolls`

`tools/fastlane/rolls.ps1 -Bin <folder>` checks the shared enemy rolls ([DESIGN.md](DESIGN.md)). It is no lane file, because
it needs plugins of its own in the load order and two worlds in one session: it starts the game twice while the server and
the bot keep the session up. Not run in a game yet.

It writes two plugins from your own `Skyrim.esm` (`rollsplugin.cs`), puts them in `Data` and `Plugins.txt`, and takes
them out again, `Plugins.txt` byte for byte:

- `SCRolls.esp`: a cell in an encounter zone that never resets, with levelled NPCs of a list the plugin adds (with the Respawn
  flag and without), of a list of the base game, and one a running quest holds in an alias;
- `SCRollsChange.esp`: one of the base game's lists changed. Only the second game has it.

| Part | What it checks |
|---|---|
| 1 | our player is level 8 and the friend 40: the enemies are of the session's level, 24, and not all one pick |
| 2 | the session is over, the same world alone at level 8: those it made harder are of our level again; a dead one stays dead; one our player gave a coin and one a quest holds are as they were |
| 3 | a second game in the same session, a new world, level 30: the same enemies as the first met, of the plugin's list and of the list that game alone has changed |

Each pick of the plugin's list carries as much gold as its number, so `loot inv` says what was rolled in a build that has
no `rolls` command: `-Old` runs it against 0.3.0, where parts 1 and 3 are to fail. It asks the same two questions of
each game it starts (above, "Before a run"), so 0.3.0, which cannot keep achievements from the user, is stopped there now.
Before it: no game running, Steam up,
`bDevChannel = true`, `bSteam = false`, no `sPassword`, and the build of `-Bin` installed. It loads, writes and deletes no save;
an autosave the game made of the lane's worlds is named at the end.

## The soak

`tools/fastlane/soak.ps1` is the release soak ([RELEASING.md](RELEASING.md)) and uses the same parts: the local server, the
bots and the dev channel. It needs no lane file.

```
tools\fastlane\soak.ps1                       # 30 minutes, a seed of its own (printed)
tools\fastlane\soak.ps1 -Minutes 5 -Seed 42   # shorter; the same seed gives the same order
tools\fastlane\soak.ps1 -Only save,ride       # some actions only
tools\fastlane\soak.ps1 -PlanOnly -Seed 42    # what that seed would do
tools\fastlane\soak-selftest.ps1              # without the game: planted faults it must catch
```

Before it: start the game with `bDevChannel = true` and give the console `coc RiverwoodBridge` at the main menu (or load a
save of a character that may change: it gets gold and health, fights, and is saved). The run's own saves (`SCSoak_...`) are
removed at the end, autosaves that were there are put back, and no other save is touched. Nothing else may use the PC
meanwhile: frame times are judged.

Steam is off (`bSteam = false`), except in a release soak: `-Candidate` with the full 30 minutes of everything. That one is
played with Steam on, as players have it (`bSteam = true`, `bHost = false`), and with one real game and its own server only (no
`-Residents`, no `-Server`). In every run the game must host nothing and be in no lobby, looked at as it starts, all the while
and at the end. If it ever does, it is closed at once and the run is not judged; another run than a release soak is not begun
with a game that does so already. Achievements are kept from the user in every run (`keeps awards off`), asked again after each
load and at the end; a game that does not say so is not judged.

Each cycle: two to seven friends join (seven in the first, a full server), six actions are dealt from a shuffled deck of all
of them, everyone leaves (now and then one with no goodbye), and at the quiet point nothing of theirs may be left.

| Action | Seen by |
|---|---|
| `rejoin` `burst` `crash` `session` | the leaver's copy gone and a new one with 3D; all at once, several times over; a friend whose process dies; the game itself out and in |
| `ride` `swim` `fight` | `mounted`, `swimming`, wolves in combat, with a leave and a rejoin in the middle; the horse without a rider, the wolves dead and gone |
| `sit` `downleave` `loadleave` | a friend who leaves in a chair (whether it really sits and gets up is said, not judged: its fix comes after 0.3.0), on its knees and on the way down, and as our game goes in and out of the inn; back each time |
| `storm` | our game goes into the inn, some friends leave meanwhile, and as it comes back out all leave and join at once, several times over: all here again, none twice. After every cycle the cells list nothing that is gone, and what was given to the game to free was freed |
| `arrows` | every friend looses up to nine arrows at the ground at the same moment, a few times over: all fly here, none is left in the air, and the game's own count says enough of them stuck. The summary says how many, and how many while another was being added |
| `spawn` | a friend's spawns copied here, and gone when it takes them away or leaves |
| `cells` `travel` `door` `talk` | in the inn and back, fast travel and back, those who came along there and those who stayed not; a door moved by each side; a talk by each side (ours asked again for 20 s when the game refuses it: the NPC is busy; the summary counts those refusals and says what the NPC was doing) |
| `save` | a save (sometimes with a friend in the saddle) and its load: still in the session, all back, no copy out of the save |
| `down` | our player down and helped up by a friend, a friend down and up |
| `drops` `loot` | gold dropped and taken both ways, gold into a chest and out |
| `weather` `shots` | a friend's weather here and let go, the hour set, by whoever keeps the session's clock: our game, or the friend longest in it once our game has left and come back (then the weather is asked of that friend, and our sky and hour follow); a friend's arrows launched here and none left in the air |

A new horse or summon of ours that is killed for the death of the one whose form id it got (the game's log says it) is a FAIL
wherever it happens.

A check that nothing bad happened says what it looked at, and fails on nothing: every cycle must have given lines of the
game's log to look for errors in and frames to time, and each counter that is to be back at 0 must have been seen above 0
while there was something to count (a rider while a friend rode, a copy while a spawn stood there). The counters no action
holds up long enough to see (stand-ins on their way out, what waits in a queue) are not in that rule: the summary's `back
at 0 after having been above it` names the ones the run did see.

Copies of friends and of items given to the game to free (`collect` on the developer channel, `src/game/EngineDelete.h`) must all be
freed at every quiet point too, and at least one must have been given. A build from before that fix keeps them until a load:
`-CountUnfreed` only counts them (`deleted=` of `standins`), and fails if loads free none; it can never pass as a release
soak. Those left in a cell the game keeps in memory (`held=`) are only said.

Memory is judged twice. What the game uses (its working set) may not climb by the minute. What it has asked for (private
bytes) climbs in the plain game too (without the plugin as well), about 150 MB for each place or save loaded, in no session and with no friend, and does not
level off (measured over 30 loads); so that one is judged by the load. Start the game anew before a full run: 30 minutes ask
for many GB, and the run stops with under 2 GB left on the PC or under 1 GB on the graphics card
(exit 2, `NOT JUDGED`: this PC's limit, no fault of the mod and no pass; faults seen before it still fail the run). The summary
says what the game and the card had at the first look and at the last.

It writes to a folder in TEMP (its first line says which): `actions.log` (every command and what was seen), `samples.csv`
(memory, handles, frame time every 5 s), the server's, the bots' and the game's logs. When it fails it prints the last
actions and the command that runs the same order again.

With two real games (the rig), `-Residents 1` starts the server open to other PCs and waits for that many real games to
join it and stay near; the same can run on the second PC with `-Server HOST:PORT`. That adds what bots cannot: a real
friend's NPCs, quests and saves, and a second game's memory and crashes. It has not been run that way yet.
For two games start it with `tools/rig/soak.sh`, which sees to the encounters in both.

The soak wants the game's random encounters on, as in real play: it sets `WEEnabled` and `WIEventsEnabled` to 1 at its start and
after each load, reads `encounters`, and ends as `NOT JUDGED` (exit 2) when either is not 1 or the build has no such command.

The bot's part: `--live 1` takes script lines from its standard input as they come. The verbs added for the soak (`place`,
`spawn`, `despawn`, `respawn`, `drop`, `takedrops`, `help`, `down`, `up`, `door`, `weather`, `shoot`, `swing`) work in a script file
too; `bot/Script.h` lists them. The server's `--books S` logs the sizes of its books every S seconds.

## Cutting the line

`line down` and `line up`: what the game and the server send each other goes nowhere, then through again, as when a cable is
pulled. Neither is told, so each notices by itself (10 to 20 seconds). In a lane with such a line the game joins at a port of
the runner's own, which passes everything on; `$LINE` is that port, for a bot that is to be cut off too (`--server
127.0.0.1:$LINE`). The other bots join the server straight.

`restart server` kills the server and starts another with the same arguments at the same port, a new session with nobody in it.
Its lines follow the first one's in the server's log. Stop the bots that were in the first before it, and start new ones after.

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

`expect samples all|some|last <field> <op> <value>` then looks at one field through those same samples, in the same step: every
one of them (a FAIL gives the first that is not), at least one, or the last. Samples that have `none` there are left out, and
fewer than ten with a value is a FAIL. Use it to show that the thing happened, and how far a value went:

```
expect rules $COPY body 9
expect samples some swimming == 1
expect samples all pathOff <= 64
```

It judges what happens while it samples: put it after the check that sees the friend do the thing. A pass says the body
did nothing the table forbids, not that it did the thing.

## `watch`: several things, once a second

```
watch 130 'current=10 ' 'describe 00029985' 'package=\S+| x=\S+' 'quest MS06Start' 'current=\S+ ' bot:first 'heard \S+ say'
```

The runner asks each dev command once a second and keeps every match of the regex after it; of `server` or `bot:<name>` it keeps
the newest line of the step that matches. It ends at the seconds given, or when the first regex matches the reading. A reading
is shown when it differs from the one before it, and all of them stay in the run's folder (`watch-NN-<step>.txt`, with
`-KeepLogs` or on a FAIL). It judges nothing by itself: the last reading is the reply an `expect reply` after it looks at. What is kept is
trimmed, and the end is looked for in that alone: ' role=run ' never matches a kept 'role=\S+ ' (`-Check` refuses that). Keep the whole
answer, `'^.+$'`, when more than the one word is looked for.

## Two games

Two real copies of the game on this one PC, each with the mod, in one session: what the player of one does is judged on
its stand-in in the other. For private testing on this PC only.

    tools\fastlane\games.ps1 start 1 [-Dll <SkyrimCoop.dll>]
    tools\fastlane\games.ps1 start 2 [-Dll <the same>]
    (travel in each: `console cow Tamriel 10 0` and the like, until `where` answers a place)
    tools\fastlane\fastlane.ps1 twogames
    tools\fastlane\games.ps1 stop all

Hold the `game` lock, and `quiet` for the smoothness checks. `games.ps1` refuses beside a game it did not start or
beside Fallout 4, and with Steam not running. Each game has a home of its own (ini files, saves, logs, token) under
`%LOCALAPPDATA%\SkyrimCoopGames`: the user's saves are neither read nor written. What it changes in the game's folder
(SkyrimCoop.ini, SkyrimCoop.dll, a test-only plugin) is put back when the games are gone, also after a crash or a killed
script; `games.ps1 restore` does it by hand. `games-selftest.ps1` tests that with a faked game.

The game's own check for a second window of itself is answered "none" by the test-only plugin, in memory
(`twin/twin.cpp`). It is no ownership check: Steam and its checks are not touched, and if Steam refuses, stop there.

In a lane:

- `need game2`: the rest of the step needs the second game.
- `game2 dev|set|aim|press|place|placed|fight|shoot|expect ...`: that line goes to the second game. Its values and samples are its own.
- `game2` as a source: `wait until game2 '<regex>'`, `expect game2 none '<regex>'`.
- `expect together <ref> <ref in game2> <max units> [seconds]`: the two stand in the same place within the seconds.
- What proves a check about one game never proves one about the other.

A game that does not quit is ended after 60 s, with every thread's stack written to its home first (`stacks.ps1`). A game
with its sound switched off (`bEnableAudio=0`) was seen to hang so each time it was asked by `qqq`; `games.ps1` turns
the volume to 0 instead. That this quits cleanly is not yet seen.

Not yet seen in the game: `twogames.lane`. Its lines are read and tested against two faked games only. `harkonend.lane` was played with two real games.

## Gaps

- The bot sends no NPC states, so it cannot move a horse: `ride` checks that the stand-in stays on its horse while the
  friend rides, not that the horse goes with it.
- A swimmer's stand-in is placed by us each frame by design (`Water::SwimPlaced`), so `swim` expects `driver=placed`.
- `expect rules` judges its samples once it has them all, some 3 ms each on a busy PC (7 s for 40 s of samples), while the bot
  goes on. What is to hold at the end is `expect samples last`, not an `expect engine` after it: the friend may have left.
- The dev channel closes a connection quiet for 15 s, so the runner opens one idle for 10 s again before a command. A
  command that got no answer is not sent again: it may have run. Its line reads the error, and the next one gets a new
  connection.
