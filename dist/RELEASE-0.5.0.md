## 0.5.0 (Alpha)

**SkyrimCoop 0.5.0 lets you go straight to a friend, gives a group that falls together another try, and lets you sneak as two.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**Everyone in the group needs 0.5.0.** It can't play together with 0.4.x or 0.3.x, because the games now tell each other more.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.5.0:

- **Go to a friend.** Open a friend's page in the menu and pick "Go to". It doesn't work while you're down, fighting, riding or in a scene, or when your friend is somewhere you couldn't get out of, such as a jail. A message tells you why.
- **The whole group goes down.** When everybody is down at the same time, you all start again at the last safe spot, with 30% of your health and all your things, and no save is loaded. After three times in a row within a few minutes, the game's ordinary death follows. The host can turn this off (`bGroupRestart`). Followers aren't moved along, and friends who fell far apart start at spots of their own.
- **Sneaking as two.** Enemies notice each of you by your own skill, noise and light. A friend who creeps is harder to notice, and one who runs is heard.
- **The dead you raise** stand up and fight in every player's game.

Fixed in 0.5.0:

- **Things you improved, renamed or enchanted yourself** stay yours when you put them in a shared chest. Before, a friend could see a plain copy of them there. To give a friend an improved or renamed one, drop it.
- **A friend's dead horse** stays where it fell, with what it carries, when you save, walk away and come back, or when your friend leaves.
- **Bodies of a friend's horse or summoned creature** hold the same things each time you come back to them. They don't last, so special things of your own that you put in come back to your bag, and a message says so.
- **An enemy that comes back** after its area resets is alive for everyone, with new things to find. Before, it dropped dead at once because one of you had killed it earlier. A place you've just cleared stays cleared.
- **Helped up by a friend,** you get up with 30% of your health, as intended. Before, the game sometimes healed you fully.
- **Messages while you're down** can be read now. Before, the game hid them.
- **Being brought to a friend at the Hall of Valor in Sovngarde** before your own story is that far no longer kills you. You stay where you are.
- **A crash when several arrows landed at the same moment.** The fault is in the game itself, and many archers at once brought it out. Tried with arrows, not with crossbows or spells.
- **Friends' characters** are taken away more carefully when a friend leaves, goes far away or comes back. In one test run with scripted friends the game crashed as they left and came back quickly. It has not happened since this change, but we have not found out for certain what set it off.

Known issues:

- **Weapons a door or a trap asks for.** When a friend uses the ceremonial door in Volunruud or a crossbow mount, your game can take the matching weapons from you too. Until this is fixed, leave those weapons in a chest at home before a friend uses one. We found this by reading the code. A fix is planned for 0.5.1.
- **The Helgen opening** is each player's own: you don't see each other in the carts, and the menu says who is still inside.
- **Join a friend.** Pressing Enter twice on that row can pick the first friend in the list.
- If you start a new game together, don't load another character's save before you're out of Helgen.
- **Followers.** If a friend loses the connection, their follower is kept for them for two minutes. Until then yours goes on waiting.
- When you leave a room with your follower while a friend stays inside, your friend can see the follower back in the room for a moment, up to a few seconds.
- If a friend stays near your follower's home without you and their game's copy of your follower dies there, your follower dies for you too. Their belongings stay on the body. 0.3.3 did this too.
- **Friendly fire and duels.** An explosion with an enchantment that seeks its target does nothing to a friend. With friendly fire on, a friend's Disarm knocks your weapon out of your hand. It lies near you, and usually only you see it.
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
- **Dead bodies.** A body can lie a little differently in your friend's game. One that is far off stays there until you look away. If you dragged a body away, it stays where you left it, but after you load a save it can be put back once it's out of your view.
- A weapon that a body dropped can stay where it fell in your game when the body is moved. You can pick it up there.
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
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- **Things you enchanted yourself** can't be given to a friend yet, not by a chest and not by dropping them. They stay yours.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: on Skyrim Special Edition 1.7.104. How the earlier features were tested is in the notes of [0.4.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.0), [0.4.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.1), [0.4.2](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.2) and [0.4.3](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.3). The automatic tests all pass. This was also tried in one real game, with scripted friends:

- Go to a friend: the row in the menu, arriving in a dungeon, and the messages when it isn't possible.
- The whole group goes down: indoors, outdoors, with a gate shut behind the group and with a follower along, also when a player had been knocked down; the 30% health, the things kept and the messages.
- Sneaking as two: enemies noticing a friend who creeps and one who runs.
- The dead you raise: standing up, fighting and falling again.
- Chests and bodies: an improved, enchanted and renamed dagger put into a shared chest and a dead horse came back whole, also when the friend left or the session ended with the chest open.
- Enemies that come back: after 12 days in the game both were alive for everyone, also for a friend who joined later, with new things on them. Right after a load they still lay dead.
- Not to the Hall of Valor before your own story is that far.
- The release candidate then ran for 30 minutes in one real game with scripted friends: 97 of them came and went, some left and came back in quick turns, over a thousand arrows were shot, memory use stayed well within our limits, and the game closed cleanly. Weather changes while a friend's game keeps the clock did not come up in that run, so they were played in a short run of their own on the same files.
- Weather between two real games over Steam: rain, clear sky and snow, set by either game as the host, reached the other within about a second.

Not seen in a game yet: an enemy killed a moment ago whose place is reset by force (our test couldn't make the game do it); all of this between two real players; on Skyrim 1.5.97; and with mods that change sneaking, death or bodies. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.5.0.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.5.0-nexus.zip` (the same without the server, for mod managers). They hold the files of 0.5.0-rc3 unchanged, so the log says `rc3`.
