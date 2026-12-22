## 0.2.0 (Alpha)

**SkyrimCoop 0.2.0 is the first build where you actually play Skyrim together: the world, its NPCs, combat, quests and conversations are shared.**

This is an alpha, an early build. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is for two players, on Skyrim Special Edition 1.7.104 (the current Steam version). Everyone in a session needs this same version of the mod. **0.2.0 can't play with 0.1.0**: both players must update.

What you need: SKSE64 2.3.1, Address Library for SKSE Plugins (All in One), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting. Friends can also join through a Steam invite or the Steam overlay. No server to set up and no ports to open.

New in 0.2.0:

- **Movement through the game's own engine.** Your friend's character walks, runs, sprints, strafes, sneaks, jumps and turns its head the way a real player does, because the game itself moves it.
- **Combat.** Melee, bows, spells and shouts all show in both games, and damage and knockdowns count in both games. Friendly fire is off: your weapons and spells don't hurt your friend.
- **NPCs are shared.** People and creatures move, fight and die the same in both games, and a dead NPC stays dead for everyone. NPCs and creatures leave your friend's character alone.
- **Quests are shared.** Stages, objectives, completion, radiant jobs and quest rewards from conversations are shared.
- **Talking.** One player talks with an NPC at a time. Your friend sees and hears the conversation, and hears what NPCs near them say, with subtitles.
- **The world.** Doors and locks are shared, along with loot, dropped items, objects you move, time and weather.
- **Riding.** Riding a horse is shared.
- **The in-game menu.** Hosting, inviting, joining and every setting are in the game, in 14 languages: the game's own language by default. The translations are a machine-translated first pass; corrections are welcome.
- **Leaving and joining again.** A friend can leave and join again at any time, even straight away, and a friend's save keeps the session's date.
- **Downed, not dead.** When you're beaten you go down, and your friend can help you up. If nobody comes in time, you bleed out.
- **Staggers and recoils** count in both games, and gates and levers move in both games.
- **The map and travel.** Discovered map markers are shared, and friends show on the compass, the world map and the local map, with their name over their head. When a friend fast travels or takes a carriage, you are offered to follow and arrive with them.

Known issues (planned for the next versions):

- Swimming: your friend's character doesn't swim in your game; it walks along the bottom.
- Kill moves and other paired animations don't play in the other game.
- NPCs sitting in chairs, leaning or working show standing in the other game.
- Traps aren't shared: each game's traps are its own.
- Doors that need an item (the dragon claw doors) open only for the player who carries the item.
- Trigger areas (an ambush or scene that starts when someone walks into a spot) answer only the player in that game. Sharing them is built but off by default (`bShareTriggers = false`) until it's tested.
- A healing spell cast on a friend doesn't heal them.
- A weather spell (such as a storm call) changes only the caster's sky.
- A friend's summoned creature can stay in your game for a while after it vanishes in theirs.
- Misc quests (the small favours tab) and container contents aren't shared yet.
- Up to 8 players can join (4 by default; change it in the menu), but only two players together have been tested so far. If you play with three or more, tell us how it goes.
- Other mods that change the world, the quests or the player are untested. Start with a vanilla game. Only the Special Edition, with its four free Creation Club files, has been tested; the Anniversary Edition's extra content loads like any other plugins but is untested.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it was tested: two copies of Skyrim, each with its own Steam account, one of them in a virtual PC, played this version through scripted runs of about 1,400 checks in both directions: joining and rejoining, movement, melee, bows, spells and shouts, damage, NPCs, quests and radiant jobs, conversations, doors, gates and levers, staggers, being downed and helped up, the map, fast travel and carriages, loot, drops, riding, time and leaving. The tests ran in English only. Neither game crashed. The unit tests pass. Joining by Steam invite from the menu was tested too.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach `SkyrimCoop.log` from `Documents\My Games\Skyrim Special Edition\SKSE`. The log leaves out player names, Steam ids and addresses; check anything else you attach.

Files: `SkyrimCoop-0.2.0.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.2.0-nexus.zip` (the same without the server, for mod managers).
