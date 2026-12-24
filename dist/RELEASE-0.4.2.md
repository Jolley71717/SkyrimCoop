## 0.4.2 (Alpha)

**SkyrimCoop 0.4.2 shows your tattoos and body paint to your friends, and brings dead bodies that lie far apart to the same place in both games, as a rule while you aren't looking.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**0.4.2 plays together with 0.4.0 and 0.4.1**, so you don't all have to update on the same day. Tattoos show only between players who both have 0.4.2, and the other fixes work in the game of a player who has it, so it's best if everyone updates. It can't play with 0.3.0, 0.3.1, 0.3.2 or 0.3.3.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.4.2:

- **Tattoos and body paint.** What you put on your skin with RaceMenu now shows on your character in a friend's game. You both need 0.4.2, RaceMenu with its two plugins switched on (`RaceMenu.esp` and `RaceMenuPlugin.esp`), and the same tattoo textures. A picture your friend doesn't have is left out in their game.

Fixed in 0.4.2:

- **Dead bodies.** When a body lies far from where it lies in your friend's game, it is now moved there once neither place is in your view, so you don't see it jump. A body you can search is never moved to where nobody could. If you can't reach yours but could reach it where your friend's lies, it is moved even while you look.
- **What a body carried** comes along, like its dagger, axe or bow. Before, a body with a weapon could be left where it fell.
- **Menu pages.** Two pages lost their last line and now show all of it: the page of somebody who asked to join you and then lost the connection, and the first page during the game's opening.
- **The marked row stays put.** When a duel request runs out while you have that player's page open, the mark no longer moves on to Remove or Ban. It stays on the row you were on, or goes to a harmless one if that row is gone. Whenever the mark does move by itself, Enter does nothing for half a second. If the rows have just moved under the mouse, a click does nothing for half a second.
- **Double clicks in the menu.** The second click of a double click no longer lands on Remove, Ban or anything else that ends something on the page that just opened. Before, a host who double-clicked a player's name could remove or ban that player.
- **Bug report messages** are short enough to read now. They name the file and point to the About page of the SkyrimCoop menu for the folder.
- **Your language.** When you change the language, the "You" in front of your older chat lines changes with it, and so does a notice that is still up.

Known issues:

- **The Helgen opening** is each player's own: you don't see each other in the carts, and the menu says who is still inside.
- If you start a new game together, don't load another character's save before you're out of Helgen.
- **Followers.** If a friend loses the connection, their follower is kept for them for two minutes. Until then yours goes on waiting.
- When you leave a room with your follower while a friend stays inside, your friend can see the follower back in the room for a moment, up to a few seconds.
- If a friend stays near your follower's home without you and their game's copy of your follower dies there, your follower dies for you too. Their belongings stay on the body. 0.3.3 did this too.
- **Friendly fire and duels.** An explosion with an enchantment that seeks its target does nothing to a friend. With friendly fire on, a friend's Disarm knocks your weapon out of your hand. It lies near you, and usually only you see it.
- **Remove and Ban** act as soon as you press Enter, without asking first. A ban can be taken back on the page of banned players.
- **Press once in the menu.** On "Join a friend", choose a friend only once: a double click, or Enter pressed twice, can start hosting a game instead. The same on somebody who asks to join can let them in, and pressing Enter twice on "Banned players" lifts the first ban. 0.4.1 did this too.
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
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, so close that menu first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it was tested: on Skyrim Special Edition 1.7.104. How the features of 0.4.0 and the fixes of 0.4.1 were tested is in the notes of [0.4.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.0) and [0.4.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.4.1). The automatic tests all pass. This was also tried in one real game, with scripted friends where friends were needed:

- Tattoos: one picture on a friend's body. It was there when the friend arrived, after their body was built again, after a save, after our player left and came back, and after a load.
- Dead bodies: they stayed where they were while we looked. Once we looked away, they came to rest where the friend's lay, with their dagger, axe or bow. One was not moved to a place under the ground, and was moved later, when the friend's lay where it could be searched. A dagger whose place the friend's game didn't say stayed where it fell and could be taken once. One of the bodies had a part come to rest a little further off than our test allowed (24 units, about a third of a metre). Most likely a limb settled, but we don't know for certain.
- The marked row: a duel request ran out twice while the player's page was open. With the mark on No, it went to Back, an Enter right then did nothing, and half a second later Enter worked again. With the mark on Remove, it stayed on Remove. The friend stayed in the game, and nobody was banned.
- The two menu pages were looked at in English and German, and the two bug report messages in English, German and Spanish. All of them were whole and readable.
- The release candidate then ran for 30 minutes in one real game with scripted friends: 131 of them came and went, 7 saves were loaded, memory use stayed well within our limits, and the game closed cleanly.

Not seen in a game yet: the mark on other pages than a player's, such as friends who appear while "Join a friend" is open, double clicks in the menu, mouse clicks right after a page has changed, and the "You" and a notice that follow the language. They rest on automatic tests. The new messages in other languages haven't been read by native speakers.

Neither tattoos nor dead bodies were tried between two real games. Also not tried in a game:

- Tattoos: several friends with pictures at once, and a save in the middle of a friend's body being built again.
- Dead bodies: one from a kill move, one that is moved while you look because you couldn't reach it, one you had moved yourself, and a friend who joins later.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.4.2.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.4.2-nexus.zip` (the same without the server, for mod managers). They hold the files of 0.4.2-rc1 unchanged, so the log says `rc1`.
