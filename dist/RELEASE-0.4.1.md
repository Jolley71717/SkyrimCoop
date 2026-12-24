## 0.4.1 (Alpha)

**SkyrimCoop 0.4.1 is a bug-fix release: friends stay in sight when they change shape, kill moves end smoothly, and quests and fallen enemies match better between your games.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**0.4.1 plays together with 0.4.0**, so you don't all have to update on the same day. Some fixes work only in the game of a player who has 0.4.1, so it's best if everyone updates. It can't play with 0.3.0, 0.3.1, 0.3.2 or 0.3.3.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.4.1:

- **Kill moves end smoothly.** When a friend's kill move is over, their character glides back into place instead of jumping there. The same goes for an enemy or follower that a friend's game runs.
- **Friends stay in sight when they change shape.** A friend who turns into a werewolf or a vampire lord, or back, no longer vanishes for a moment: their old body stays until the new one is there.
- **Friends keep their face.** When you change shape yourself, your friend no longer ends up with another face in your game.
- **Fallen enemies match.** An enemy killed before a friend arrives now lies there as the same body for them. One exception is below.
- **The same place for everyone.** Some quests pick a random place long before you meet, like "Hitting the Books" at the College of Winterhold. When you join a friend, a quest you haven't begun yet now moves to the host's place. One you have begun stays as it is.
- **Quest progress stays on a dedicated server.** If the host's game loses the connection to a separate server on their own PC and comes back, the quest progress friends made in that time stays, for the host and for anyone who joins later. This holds as long as the host doesn't load a save or start a new game before the connection is back.
- **Closing the game.** A small safeguard for a rare crash while the game closes: the mod now has the game finish its own path searches first, and waits up to a second for them.

Known issues:

- **The Helgen opening** is each player's own: you don't see each other in the carts, and the menu says who is still inside.
- If you start a new game together, don't load another character's save before you're out of Helgen.
- **Followers.** If a friend loses the connection, their follower is kept for them for two minutes. Until then yours goes on waiting.
- When you leave a room with your follower while a friend stays inside, your friend can see the follower back in the room for a moment, up to a few seconds.
- If a friend stays near your follower's home without you and their game's copy of your follower dies there, your follower dies for you too. Their belongings stay on the body. 0.3.3 did this too.
- **Friendly fire and duels.** An explosion with an enchantment that seeks its target does nothing to a friend. With friendly fire on, a friend's Disarm knocks your weapon out of your hand. It lies near you, and usually only you see it.
- If a duel request runs out while the host has that player's page open, the marked row can change, from No to Remove or from Remove to Ban. Look at the row before you press Enter. A ban can be taken back on the page of banned players.
- **The same enemies.** If a friend's own save had been in a place before, an enemy you killed there before they came can still be a different one for them.
- **Enemies from an older save.** Enemies your save already holds stay as they are. `bTurnEnemies` can turn them into the session's, but what they carried is lost, so it is off by default and hasn't been tried in a game.
- **Loading in a session.** After the host loads an older save, a door that a quest had locked since can be open for the others too early. Nobody is locked out by it.
- A door your friend closed can stay closed in yours if you leave the session right then.
- Some doors can still end up locked in your game by a friend's quest, among them the Night Mother's chamber and the city gates of Windhelm and Solitude during a siege. They should get an ordinary lock that can be picked. A door that an earlier version already locked in your save stays locked.
- **A separate dedicated server on the host's own PC.** If the host's game loses the connection to it, a quest reward that a friend gets from a conversation in that time can still be missing for the host. What friends did in a radiant quest from a mod can be missing too, if that quest is only shared after the host is back. A game hosted from the menu isn't affected.
- **Elder Scrolls.** If a friend took the scroll in Blackreach (main story) or in the Soul Cairn (Dawnguard), or had finished that part before you joined, you now get your own. We've seen that only with a scripted friend. To be safe, stay with the friend who has the scroll and be beside them when they read it.
- **Chasing Echoes (Dawnguard).** When one player lets Serana trap part of their soul, the other player no longer gets the curse too. We've seen that only with scripted friends.
- **Quests that send you to a random place.** A quest you had already begun before you met keeps its own place, so it can still point somewhere else for each of you. The same happens if you're in a conversation while the host is already further in that quest. If you took one of a quest's items and put it away before you joined, without starting the quest, it may still move to the host's place. One that either of you starts while you play together should point both of you to the same place; we've seen that only with scripted friends. On older game versions, a quest that has picked its place always keeps it.
- If the friend who dropped an item leaves before you have saved, you may each have one.
- **Sitting, sleeping, leaning and working at crafting stations** aren't reliable yet: in the other game your friend or an NPC may stand beside the seat, or stand up again.
- If someone doesn't answer when you talk to them while they sit down or get up, press again. The game itself does that.
- **Kill moves.** If a friend's kill move leaves a body far from its place (nearly two metres, or more than half a metre up or down), it can still jump there.
- **Vampire lords.** When a friend turns into a vampire lord, their robe appears about a second after the rest of them.
- A dead body can lie in a different place or pose in your friend's game, mostly when it carries certain weapons.
- On a steep slope, a friend who is paralysed or knocked down can lie somewhere else in your game until they get up.
- If a quest from another mod sends you to another place and kills somebody at the same moment, they can still be alive in your friend's game.
- A swimming friend can jump a little to one side for a moment. Now and then a diving friend's body looks level instead of pointing down.
- Hinged traps, falling rocks and breakaway floors are meant to be shared too, but haven't been tried in the game.
- In a few story scenes that take your controls away (in Diplomatic Immunity and The Black Star), stay close to your friend until the scene is over. If your controls don't come back, load a save from before the scene.
- If you've started Speaking With Silence but not finished it, finish it before you join a friend who's already past it. Otherwise you may be left without controls; loading a save from before you joined gets you out.
- At the peace council in High Hrothgar, stay until the talks are over. If the player who started them leaves the session early, the other can be left without controls. Loading a save from before the council, outside the session, gets you out.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves. Don't go into its pit through the exit door while you play alone, if a friend opened it in an earlier session. If you're stuck, join or host a session.
- When two players take or pickpocket the same thing at the same moment, both can keep it.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, so close that menu first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- Tattoos and body paint made with RaceMenu don't show on your friends yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it was tested: on Skyrim Special Edition 1.7.104. How the features of 0.4.0 were tested is in [its own notes](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.0). The automatic tests all pass, and each fix was also tried in the real game, as far as the lines below say:

- Kill moves and the change of shape were played in two turns, each with two real games, one of them on a virtual PC. A friend's kill move ended in a glide, where the same move had jumped before. In the second turn, a friend turned into a vampire lord and back, and one of their two bodies was fully visible at each of the 1388 moments we checked. In the first turn, before the last part of that fix, the other player's face was still there after both changes.
- Fallen enemies: three were killed in one game, then a second game joined that had never been there. All three lay there with the same kind, level and look.
- The quest's place and the host's lost connection were played with one real game and a scripted friend. "Hitting the Books" moved to the host's dungeon. After the host's return, the logs show the host's game taking over the quest step the friend had done meanwhile. We didn't check the quest itself in the game afterwards.
- Two games closed cleanly with the new safeguard. No path search was running at that moment, so we haven't seen it wait for one yet.
- The release candidate then ran for 30 minutes in one real game with scripted friends: 129 of them came and went, 7 saves were loaded, memory use stayed well within our limits, and the game closed cleanly.

Among what we haven't seen in a game yet: a werewolf with this fix, RaceMenu looks on a friend's old body while they change shape, an enemy or follower gliding back after a kill move, a glide on a slope, a quest you have begun keeping its place, the state of the quest in the host's game after the connection came back, a friend who joins after that, and an enemy that was met, killed and brought back by its place. These rest on automatic tests or on reading the code.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.4.1.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.4.1-nexus.zip` (the same without the server, for mod managers). They hold the files of 0.4.1-rc1 unchanged, so the log says `rc1`.
