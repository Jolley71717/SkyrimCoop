## 0.3.0-rc1 (Alpha, release candidate)

**SkyrimCoop 0.3.0 fixes what our first long play session together turned up: your friend's face, saving with friends around, the compass, looting bodies and a crash.**

This is a release candidate, an early test build. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

Everyone in a session needs this same version of the mod. **0.3.0 can't play with 0.2.0**: everyone must update.

What you need: SKSE64 2.3.1, Address Library for SKSE Plugins (All in One), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.3.0:

- **Your friend's face.** A friend's character no longer shows a dark face. Its face gets its skin tone, and keeps it after a save and a load.
- **Saving with friends around.** Your friends' characters stay where they are when you save, instead of vanishing for a moment.
- **No "Talk" prompt on your friend.** Looking at a friend's character no longer offers to talk to it.
- **The compass.** Friends now show on the game's own compass, like any marker.
- **Looting.** You can search the body of a creature or person your friend's game spawned, and its loot is shared. Moving loot no longer makes a second copy of an item after a save.
- **Fights.** Enemies now fight both players, not only the one whose game runs them.
- **NPCs sitting down** no longer get stuck trying to sit over and over.
- **Riding.** A friend's character that landed from a jump right before getting on a horse now finishes getting on.
- **Being downed.** The camera comes back properly when you get up after being downed.
- **Dying.** After a death the game loads your own character's last save, never someone else's.
- **Quests.** A quest's start no longer moves a friend who is far away. Several rare quest mix-ups between the two games are fixed.
- **A crash** after travelling with a friend whose character was left in an area that unloaded is fixed.
- **Sync safety.** The sync rules were written up as formal models and machine-checked. That found ten rare cases where the two games could disagree (a hit counted twice after a hand-over, a dropped item claimed twice after a load, and others), and all ten are fixed.

Known issues (planned for the next versions):

- NPCs and your friend's character don't sit in chairs or benches in the other game; they stand beside them.
- Swimming: your friend's character doesn't swim in your game; it walks along the bottom.
- Kill moves and other paired animations don't play in the other game.
- Sneaking up to a friend's character shows a "Pickpocket" prompt that does nothing, and a friend's character lying down shows "Search".
- Traps aren't shared: each game's traps are its own.
- Doors that need an item (the dragon claw doors) open only for the player who carries the item.
- A healing spell cast on a friend doesn't heal them.
- A weather spell (such as a storm call) changes only the caster's sky.
- Misc quests (the small favours tab) and container contents aren't shared yet.
- Up to 8 players can join (4 by default; change it in the menu), but only two players together have been tested so far.
- Other mods that change the world, the quests or the player are untested. Start with a vanilla game.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it was tested: two PCs, each running Skyrim with its own Steam account, played this version through scripted runs in both directions: joining and rejoining, faces on both sides and through saves, movement, combat, NPCs, quests, conversations, doors, the map and compass, fast travel, loot, drops, riding, being downed and leaving. Neither game crashed. The unit tests pass.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach `SkyrimCoop.log` from `Documents\My Games\Skyrim Special Edition\SKSE`. The log leaves out player names, Steam ids and addresses; check anything else you attach.

Files: `SkyrimCoop-0.3.0-rc1.zip`, laid out like the game's `Data` folder.
