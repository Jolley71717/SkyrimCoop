# Testing

Testing rules 2. The same file is meant for SkyrimCoop and F4Multiplayer (F4Multiplayer's copy is *planned*). Whoever changes a rule raises the number, after the others have agreed. *Planned* marks what does not exist yet, *unconfirmed* what was not found in the code.

On one day 111 of 139 results that were not a plain pass were the test's own fault or could not be explained. So prove as much as possible without the game, and prove the scene before judging the mod.

## 1. Which test

First ask what the change touches. A system it does not touch gets no test of its own: the release covers it, with its gate and its one 30-minute soak ([RELEASING.md](RELEASING.md)).

| Change | Cheapest proof | One real game when | Two real games when |
|---|---|---|---|
| Nothing in this part since the last release | none | never by itself | never by itself |
| Text, docs, a tool | read it; the tool's self-test | no | no |
| A rule free of the game (who may, who owns, what is saved) | unit test; with a planted fault where a hole does harm (2.1) | the rule rests on an engine answer nobody has seen | no |
| Server, protocol, order of messages | unit test with the real server and a fake transport; a forced order for races; a model where many orders exist | what the game does with the message is new | the other player's game must answer it |
| A struct offset, a table, a function that only reads what it is given | read the game's code, then a direct check (2.2; Fallout 4 only so far) | the function needs a loaded world | no |
| An engine setting on one thing: lock, cell reset time, difficulty factor, spell condition, ghost flag, crime knowledge, quest flag | engine check (2.3, *planned*); until then a short lane | until that check exists | no |
| Small change to behaviour in the game | one single test of that part | the cheaper kinds can't show it | what the other player sees changed, and a scripted friend can't show it |
| New feature | unit tests, then one real game test, once | always, once | two worlds have to agree |
| Could lose gear, harm a save, leave a player stuck, crash | as its kind, and always proven once in the form that would show the harm | nearly always | the harm needs two games |

- Test once. A green check is not repeated on a later build unless the code it covers changed.
- A timing fault gets a test that forces the order, not many repeats.
- A test that fails through its own fault is mended or taken out, not run again until it is green.
- After a change to a release candidate: the gate on the new zip, and only the plans the change touches. More tests, fewer tests, repeats, or holding a release for testing need the maintainer's yes. Until that yes comes, these rules hold as they stand.
- AI paths, detection, the crosshair, kill move animation, getting up, 3D, saving and loading, and anything between two games do not suit 2.2 or 2.3. They need a lane or a rig plan.

*Planned:* a table and a command that prints which tests a range of commits touches.

- Columns: source path, hook, unit tests, engine checks, lanes, why; for generated rows also the commit they were recorded at and the lines that ran.
- Rows are generated from what each lane or plan really runs, where that can be had, in one file per lane or plan. Rows written by hand only add to them.
- If the file changed since a row was recorded, the row still counts and is shown as old.
- A test whose own text names the changed file or system is always picked.
- A changed line that nothing runs is printed as a missing test. A source file missing from the table is red, never "no tests".

## 2. Templates

Every lane and rig plan answers these questions at its top. A unit test needs only its name and, where it guards against harm, its BREAK.

| Part | Question |
|---|---|
| CLAIM | What is true for a player if this is green? One sentence. |
| COVERS | Which part of the mod: file or rule? |
| ENGINE | What in the game makes it true, and how is that known: read in its code, read in its data, or seen in a game? "I think" is not enough to start. |
| SCENE | Who stands where, on what ground? Held how, alive how, loaded and in sight how? |
| HAPPENED | What shows that the action took place, before its result is judged? |
| CHECK | What is judged? The engine's own state, where it has the answer. |
| ELSE | What else gives the same result, and which line rules it out? |
| BREAK | What shows that this can turn red? Take the cheap way: a run on the last release that still had the fault, or a planted fault in a unit test plus a check that the judging line can say no. No second game run just for this. |
| BACK | What does it leave behind, and what puts it back? |

### 2.1 Unit test, and a planted fault where a hole does harm

```cpp
TEST("duels: a question alone is no fight, a yes makes it one")   // the group name comes first
{
	DuelBook book;
	REQUIRE(!book.Say(ANN, { Word::kAsk, BOB }, T0, ANYONE).empty());  // the question was taken
	CHECK(!book.Fights(ANN));                                          // what the name says
	(void)book.Say(BOB, { Word::kYes, ANN }, T0 + 1s, ANYONE);
	CHECK(book.Fights(ANN));                                           // the same reading can say yes
}
```

- The test program takes one argument and runs every test whose name *contains* it, so begin the name with its group. A change states the filter and the test names.
- `CHECK` and `REQUIRE` take one argument. A comma inside `{ }` splits it: use parentheses, `CHECK((x == std::vector{ 1, 2 }))`.
- `REQUIRE` guards what the rest stands on and ends only its own test. A bare `*` or `->` on nothing can end the whole run, and the tests after it never ran. SkyrimCoop has `MUST(x)` for that.
- Time is passed in (`T0 + 5s`), never slept. Random input prints its seed.
- What runs on one system only sits behind a platform guard, and the skip is printed. No test found is red.

Helpers. Both: `Fixture` in `tests/ServerFixture.h` (a real server: `Join`, `MakeHello`, `Logged`, `LoggedSoon`; SkyrimCoop also `Refused` and `JoinWith` a password), `FakeTransport` (connect, drop, deliver, take; `Settle` waits until the server has handled everything), `Test::TempPath`, `Test::Print` (a line a crash does not lose), `SourceTree` (reads the repository's own files). F4Multiplayer: `tests/sim`, `FriendGame`, `LootGame`, `GiftGame`, `PlayerGame`, `ChestWorld` (players without the game), `ProtocolSamples`. There is no shared fake clock.

A planted fault is asked for only where a hole would lose gear, harm a save, leave a player stuck or crash the game; such a test names it in a `// BREAK:` line. It is one small file beside its patch, so that any machine can run it (*format proposed*). It stays private until the fix it belongs to is released, then it goes beside the public tests it breaks. The form, on the example above:

```
id      duel-begins-on-ask
base    <full commit the patch applies to, one everybody can fetch>
patch   duel-begins-on-ask.patch
files   common/DuelBook.h
filter  duels
red     duels: a question alone is no fight, a yes makes it one
why     the fight begins with the question
```

`red` may stand several times, one test name per line. There are three results:

| Result | When |
|---|---|
| CAUGHT | every `red` test failed, and the run reached its last test. Other tests that fail are printed and change nothing |
| MISSED | the changed program ran to its last test, and a `red` test did not fail |
| COULD NOT RUN | the patch does not apply, the build fails, the program's hash did not change, or the run ended early. Name the compiler. Neither caught nor missed |

The hash: first touch the changed files and build the unchanged code twice. Only a real recompile shows whether the hash is stable; linking again does not. With Apple's tools, `ZERO_AR_DATE=1` made it stable; MSVC may need `/Brepro` (*untried*). If the two still differ, the hash says nothing on that machine, and the change has to be shown another way. After a build that was stopped, delete that build's folder first. One fault at a time, never committed to a branch.

### 2.2 Direct check of an engine function (Fallout 4 only so far) and 2.3 engine check in a running game (planned)

**2.2** The game's program is mapped as data, its start code never runs, and one function is called. It is available for Fallout 4, on the one game version it was written for, and not yet for Skyrim. The tests, and how to run and write one, are in a private repository; ask the maintainer. Suited: functions that only read what they are given, tables in the file, small structures the test builds. Not suited: anything that needs start-up objects, a loaded world, the renderer or scripts. Name the exact game version; on another one the result is "could not run", never green. The game fills some columns of its tables only as it starts, so a test must fill them the same way: look there first when a table reads as zero. It proves the function's answer to these inputs, not that the game ever asks.

**2.3** `dev check <name|all>`: set up, call, compare, put back, one answer line each. The name is logged before the call; each has a time limit; one fixed scene; no save. It replaces the engine half of a lane, never the mod's half.

### 2.4 Fast lane: one real game and a scripted friend

Copy `tools/fastlane/template.lane` (in SkyrimCoop) whole, then change every part. SkyrimCoop's lane reader accepts it (`-Check`); it has not been played. F4Multiplayer's runner has fewer lines and other dev commands: keep the parts, change the words.

- `scene:` lines stand right before the action they serve, and again after anything that can move somebody. In the step named `setup` a failure ends the lane as STOPPED (exit 4). In other steps a failed `expect` counts as FAIL today; *planned:* the labels decide in every step, as the next two points say.
- `happened:` stands before `check:`. "Took nothing" means nothing until the same blow took something, before **and after** it: end the step with that control, everybody still in place. An aimed cast or shot needs a line of its own that it hit: that it was cast or loosed says nothing about where it went.
- An unmet `scene:` is STOPPED (in a rig plan: RIG): the scene's fault, no verdict. Mend it or take it out. Play it once more only when it is the only proof of something the release promises.
- NOT JUDGED is something else: for example, the save is not one for this lane (exit 2), or the game did not say that it leaves Steam and achievements alone (exit 4). Nothing was judged there either.
- An unmet `happened:` is **no verdict, cause unknown**. If the scene held and the action was sent, the mod is a suspect. Explain it before the test is played again.
- Engine trace: put it on the functions named under ENGINE, clear it before the action, read it after. It proves that a function ran, how often and on which thread. It does not prove that the result was right or what the player saw. F4Multiplayer has it (`enginetrace`, `docs/ENGINE-TRACE.md`). In SkyrimCoop it is *not available yet*; use `describe` and the mod's counters.

### 2.5 Two real games: a rig plan

*Planned:* `tools/rig/plans/template.plan` in F4Multiplayer, to copy whole and change in every part. F4Multiplayer's plan reader accepts the draft (`runplan.sh --check`); it has not been played. SkyrimCoop's two-game steps are shell functions in `tools/rig/steps.sh`: same parts, same order. A plan's header has one more question, OTHER WAY: does friend to host run other code? If so, it needs its own step.

- Ask for the scene with `need`: unmet it is RIG. A failed `expect`, or an `until` that runs out, is a FAIL today, also on a `happened:` line; read that one as "cause unknown" until the labels exist.
- Read a real reply before writing its pattern. This one is `ref=... open=closed (3) ...`: the word "open" alone also matches a shut door.
- `calls=0` is worth something only beside a line that shows the trace was recording.
- A script the plan runs must end with a code other than 0 when its answer is bad, and `expect exit 0` must follow it. The repro scripts' `YES` ends with 0 unless `REPRO_YES_EXIT=1` is set.

### 2.6 Scripts and runners

- Read the output of every program you start, for as long as it runs, also of the friends you don't judge. A program whose output nobody reads stops when the pipe is full: in one run three of 15 bots stood still for that.
- An empty answer is no answer. It must not count as one line, nor as zero found: test for empty first, and end as "could not run".
- Wait only for a log line that this build writes at that very point. A line that exists in the source but is written earlier, later or in another case makes the script wait until its time is up.

## 3. Proven scenes: include, don't copy

A scene that did not hold is the largest class of test fault. *Planned:* an include line in a lane or a plan plays a shared scene file, reads everything back, and fails as STOPPED or RIG. Each file says what it gives, what it does **not** do, and the last build it held on. Until then take the lines from the lane named here (SkyrimCoop).

| Scene | From | Gives | Does not do |
|---|---|---|---|
| Open plain | `walk` | level ground outdoors | keep anybody there: after a blow or fall, read back or place again |
| Test hall | `killpick` | a floor at one known spot, no residents | a floor everywhere, or ground an NPC can walk on |
| Inn with a witness | `theft` | owned goods, one man held and facing us | a guard, or an owner other than the inn's |
| Friend beside us | the template above | a friend let in and drawn at a read-back place | health, collision or ground: a bot has none |
| A friend runs an NPC | `changes` | with `claim` **and** `keep`, our game has a copy | the friend's AI or scripts |

## 4. What each command proves

### 4.1 Lane lines (SkyrimCoop)

| Line | Proves | Usual trap |
|---|---|---|
| `dev console ...` | the console took it | `ran` is the answer to anything that compiles, also when nothing happened. Read the effect back |
| `set`, `log` | a value at that moment | `log` looks once. Put `wait until` before it |
| `wait until <source> <regex> <s>` | the line came | it looks only after the last line it found there. If two lines can come in either order, the second may be passed: use `expect ... has` for one |
| `expect <source> has` | the line was written in this step | it looks once and does not wait |
| `expect <source> none`, `count == 0` | the words were not written | not that they could have been. Show the source at work first |
| `expect engine <ref> <field>` | the engine's own state | not that the action caused it. Without seconds it reads once |
| `expect reply` | what the last `dev` line reported | many replies are the mod's own counts (4.2) |
| `expect smooth`, `passes`, `samples` | states over time | nothing between two readings |
| `place`; `placed` moves nobody | somebody stood there for a second | neither holds anybody |
| `aim`, `press` | the crosshair was on the thing | not a hit. Someone lying down may give no target |
| `bot`, `tell` | the bot sent it | not that our game has it yet, nor that a real game would send it. Wait for our game's side |
| `stop bot:` | nothing | a hard end: the others see a lost connection, seconds later. For a goodbye use `tell bot:<name> quit` |
| `expect exit bot:` | the bot ended by itself with that code | it waits a minute, then closes the bot and reads -1 |

### 4.2 Dev commands (SkyrimCoop, the ones lanes use most)

| Command | Reads | Usual trap |
|---|---|---|
| `describe` | the engine: place, life, health, 3D, flags | with several friends name the player. After a load an old id can belong to a new thing |
| `console coc`, `cow` | travel; the runner checks the arrival | only places in its table. The cell just left can stay in memory |
| `console X.moveto` | nothing by itself | a base record is not a reference; many people exist only once their cell was loaded |
| `console setav speedmult` | nothing by itself | somebody already loaded keeps the old speed |
| `pad button`, `pad trigger` | the real input path | not that the game acted on it: read the hand, the menu, the swing |
| `lookat`, `pickinfo` | the crosshair's own target | read it after the turn has ended |
| `use`, `pickups take` | the engine's activation | not the crosshair's way: prompts and reach are not tested |
| `drops enchant <item hex> <enchantment hex> <times>` | gives our player one with an enchantment of their own, by the game's own maker | `made=` is what it does, `form=` its ID in this game alone; the table itself is not used |
| `drops temper <item hex> <hundredths>` | improves the one in our player's bag that a plugin placed, on that stack's own list | `kept=1`: the plugin's reference is still on it; the workbench's menu is not used |
| `table` | the open menu of a grindstone, a workbench or an arcane enchanter: `at=` the entry selected, `chosen=` or `item=` `gem=` `effects=` what A has chosen, `makes=` the health an improvement gives, `can=1` that X will ask, `typing=1` that the field for a name is open | it only reads: the pad works the table. `where` shows the box that asks (`MessageBoxMenu`) |
| `drops count`, `loot inv` | the engine's inventory | what was there before counts too: compare with a number read before |
| `drops`, `pickups`, `loot`, `record` | the mod's own book | what the mod believes, not what the world shows |
| `refs is` | open, locked, switched on, its use blocked by a script; with a faction's id, whether an actor is in it | the thing has to be loaded, but for its lock, the block and the faction |
| `npcs <id>` | the mod: who runs an NPC | names our own reference when it is loaded, not the copy beside it |
| `playerhits`, `damage` | the mod: blows counted, refused, let through | not every refusal is counted: a friend's blow that the host's rule refuses shows in no field (`copyBlowsRefused` is for copies of NPCs). Prove place and swing with a blow that is let through |
| `crime` | engine and mod: bounty, crimes, who sees us | the witness has to react first |
| `pairs find` | the engine's conditions for a paired move | also finds moves no attack can reach |

F4Multiplayer: `describe`, `openstate`, `crosshair`, `net status` and `enginetrace` play these parts; the list is `docs/DEV-CHANNEL.md`. *Planned:* each release keeps its command list with an example reply.

## 5. Faults, and what stops them

One day's 139 results in SkyrimCoop that were not a plain pass. The other 28 were real mod faults (15) or tests that did what they were for (13).

| Class | Rows | Example | What stops it |
|---|---|---|---|
| Scene did not hold | 27 | the victim walked home before the blow | read the scene back right before the judged step; proven scenes |
| Test files, script, build | 19 | a switch the lane needs was off in that run's settings | the run checks its own files before it asks for the game; a dry run |
| Check worded wrong, wrong field | 18 | waited for a log line the code never writes in this case | awaited words and fields are looked up in the source, with the case in which they are written |
| Wrong idea of the engine | 17 | waited for the game to call a blow deadly on somebody it can't kill | ENGINE names where it was read or seen, or the test does not start |
| Timing or load | 13 | looked once for a welcome that came a moment later | wait, never look once; order and time rules in the reader |
| Never got the game | 9 | half an hour in the queue behind builds | ask for the game only when it can be had |
| The bot said what no real game sends | 4 | a wrong value the server rightly refused | the bot refuses it itself; a dry run with server and bot |
| Machine; unknown | 2; 2 | no sound device; a crash at the quit | one start of the machine as it will be used; "unknown" stays unknown |

F4Multiplayer's rig runs show the same: after ordinary checks, a set-up that could not be made is the most frequent first failure. How its failed checks divide between mod and test is not known.

## 6. Before a test may take game time

1. Can a cheaper kind prove it? What exactly is left for the game?
2. In a lane or plan all nine parts are filled in, and ENGINE says where it was read or seen.
3. The reader accepts it: `fastlane.ps1 <lane> -Check` or `runplan.sh --check <plan>`.
4. Every awaited word and field was found in the source of the build under test, and is written at that very point.
5. In a lane or plan, a `happened:` line stands before every `check:` (for "took nothing", the control after it in the same step), and every "none" has its proof.
6. Everybody who matters is alive, loaded and read back in place in the step that judges.
7. No wait ends before the friend's script gets there, and no friend outlives the end.
8. BREAK, where one is asked for, is answered in one of the cheap ways, or the change says why that is not possible.
9. The build is the one meant, by commit and file hash. Settings differ from the release's only where the test says so.
10. The engine trace is on, where there is one. The test puts everything back, and saves only under its own name.
