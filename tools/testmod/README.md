# The test plugin

`SCTest.esp` is a small quest plugin of ours, for tests of the quests other mods add (docs/DESIGN.md, "Quests") that need no
one's mod. It is built from this folder and is not part of a release: nothing here is packaged. It names three records of
`Skyrim.esm` by id (a marker in Whiterun's inn, gold, the player) and holds none of the game's.

```
tools\testmod\build.ps1      # into build\testmod: SCTest.esp, Scripts\*.pex and CoopRules\SCTest.esp.txt
```

No Creation Kit is needed: `make.cs` writes the plugin and its compiled scripts itself, and `build.ps1` reads both back with
the quest scan's reader. To use it, copy what it built into the game's `Data`, add the line `*SCTest.esp` to `Plugins.txt`, and
take both out again afterwards. Never save with it. `tools\fastlane\modquests.lane` plays it,
`modhost.lane` with its rules file (`SCTest.esp.txt`, docs/COOP-RULES.md), and `modfriend.lane`. The rules file counts only when
the game is the session's host, so `modquests.lane` plays the same with it.

`SCTestStory` has no journal tab and runs once, as the stories other mods add mostly do:

| Stage | What its script does |
|---|---|
| 10 | shows the objective; the journal entry |
| 20 | moves the player to Whiterun's inn, then sets 21: the script went on |
| 30 | takes the controls, and saving and waiting, then sets 31 |
| 35 | gives them back |
| 40 | takes 100 gold from the player, then sets 41 |
| 60 | starts `SCTestCalled`, sets its stage 10, then sets 61 |
| 100 | the end |

| Quest | What it is |
|---|---|
| `SCTestOwn` | the story again, for our own player: a quest that runs once cannot be started a second time, not after `resetquest` either |
| `SCTestChoice` | one choice: stage 20 or stage 30 |
| `SCTestErrand` | in the misc tab: an objective and no journal entry |
| `SCTestJob` | in the misc tab, can run again, and names who it is for by an alias: a job each game picks |
| `SCTestTracker` | starts with the game and sets its stages again: it keeps track of something |
| `SCTestCalled` | started by the story's script alone |
| `SCTestAgain` | a story whose stages can be set again, not started with the game |
