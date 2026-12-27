## 0.5.2 (Alpha)

**SkyrimCoop 0.5.2 makes multiplayer work on Skyrim 1.6.640 and 1.6.1170, and we tried it on 1.5.97 too.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**0.5.2 plays together with 0.5.1 and 0.5.0**, so you don't all have to update on the same day. It can't play with 0.4.x or 0.3.x.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.5.2:

- **Skyrim 1.6.640 and 1.6.1170.** The mod loaded there, but it switched multiplayer off by itself, so you could not play with a friend. Now multiplayer works.
- **Catch-up XP and shared combat XP** work on 1.6.640 and 1.6.1170 too.
- **Kill moves** of a friend beside a wall or a table are shown on 1.6.640 and 1.6.1170 too.
- **On 1.5.97**, an enemy in your game no longer picks a fight with your friend's character by itself. Before, the mod had to stop it afterwards.

If you play on 1.7.104, nothing changes for you.

Known issues:

- **The Helgen opening** is each player's own: you don't see each other in the carts, and the menu says who is still inside.
- **Join a friend.** Pressing Enter twice on that row can pick the first friend in the list.
- If you start a new game together, don't load another character's save before you're out of Helgen.
- **Followers.** If a friend loses the connection, their follower is kept for them for two minutes. Until then yours goes on waiting.
- When you leave a room with your follower while a friend stays inside, your friend can see the follower back in the room for a moment, up to a few seconds.
- If a friend stays near your follower's home without you and their game's copy of your follower dies there, your follower dies for you too. Their belongings stay on the body. 0.3.3 did this too.
- **Friendly fire and duels.** An explosion with an enchantment that seeks its target does nothing to a friend. With friendly fire on, a friend's Disarm knocks your weapon out of your hand. It lies near you, and usually only you see it.
- **The same enemies.** If a friend's own save had been in a place before, an enemy you killed there before they came can still be a different one for them.
- **Enemies from an older save.** Enemies your save already holds stay as they are. `bTurnEnemies` can turn them into the session's, but what they carried is lost, so it is off by default and hasn't been tried in a game.
- **Loading in a session.** After the host loads an older save, a door that a quest had locked since can be open for the others too early. Nobody is locked out by it. The same goes for a door someone locked, when you load an older save of yours in a friend's session.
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
- **Dead bodies.** A body can lie a little differently in your friend's game. One that is far off stays there until you look away. If you dragged a body away, it stays where you left it, but after you load a save it can be put back once it's out of your view.
- A weapon that a body dropped can stay where it fell in your game when the body is moved. You can pick it up there.
- On a steep slope, a friend who is paralysed or knocked down can lie somewhere else in your game until they get up.
- If a quest from another mod sends you to another place and kills somebody at the same moment, they can still be alive in your friend's game.
- A swimming friend can jump a little to one side for a moment. Now and then a diving friend's body looks level instead of pointing down.
- Hinged traps, falling rocks and breakaway floors are meant to be shared too, but haven't been tried in the game.
- **Diplomatic Immunity.** On the carriage ride to the embassy, stay close to your friend until the scene is over. If they are far away, your controls should come back about a minute after their quest has gone on. We've seen that in The Black Star, not in this quest.
- **The peace council in High Hrothgar.** If the player who started the talks leaves, the talks can end there for the other one. Your controls come back after about two minutes. That can also happen when the other player leaves a question open for that long. To see the talks to their end, both stay.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves. Don't go into its pit through the exit door while you play alone, if a friend opened it in an earlier session. If you're stuck, join or host a session.
- When two players take or pickpocket the same thing at the same moment, both can keep it.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed under "How it was tested" was tried. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- **Things you enchanted yourself** can't be given to a friend yet, not by a chest and not by dropping them. They stay yours.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. Then in one real game on each of Skyrim 1.5.97, 1.6.640 and 1.6.1170, with scripted friends: joining and leaving, walking, running, strafing, sprinting and sneaking, weather spells both ways, chests, kill moves, riding, and catch-up and shared XP. On 1.5.97 we also saw an enemy turned away from a friend's character it had no reason to fight. On 1.7.104 the release candidate ran for 30 minutes in one real game with scripted friends who came, fought, travelled and left. Memory use stayed well within our limits, and the game closed cleanly. How the earlier features were tested is in the notes of [0.5.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.5.1) and the versions before it.

Not seen in a game yet: two real players on an older version, two versions of the game in one session, and the rest of the mod on the older versions. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.5.2.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.5.2-nexus.zip` (the same without the server, for mod managers). They hold the files of 0.5.2-rc1 unchanged, so the log says `rc1`.
