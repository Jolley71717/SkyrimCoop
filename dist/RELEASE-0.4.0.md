## 0.4.0 (Alpha)

**SkyrimCoop 0.4.0 lets you start a new game together, shares followers, crime, dragons and far more quests, helps a friend who joins late or is behind to catch up, and gives the host rules to set.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**0.4.0 can't play with 0.3.0, 0.3.1, 0.3.2 or 0.3.3.** Everyone in a session needs 0.4.0: update together.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using your old file, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.4.0, starting and joining:

- **Start a new game together.** From the main menu, friends meet in a waiting room and begin at the same moment. Each of you plays the Helgen opening in your own game, and you meet once you're out.
- **Joining a group that is further on.** Your game catches up with the quests your friends have already done, also the ones you had never started. A finished story also brings the two Elder Scrolls your own story still needs; we've seen that only with a scripted friend.
- **A friend who joins later finds the world as it is.** Doors you have opened or unlocked are open for them too, and a trap that went off or a piece that moved is as you left it. Levers and bridges should follow the same way, but we haven't tried a real one yet.
- **Catch-up XP.** A player below the group's average level earns more from using skills until they catch up. The host sets how much, or turns it off. Nobody earns less.
- **Let players in yourself.** The host can be asked before anyone joins, remove or ban a player, and change the password in the menu. The password itself is never sent.
- **Up to 16 players** can be set (4 by default). A full 16 hasn't been seen with a real game yet: see "How it was tested".

New in 0.4.0, playing together:

- **Followers.** A follower belongs to the player who hired them, and your friends see them in their games too. If a friend has hired the same one, yours waits, still hired, until your friend lets them go or leaves.
- **Crime.** A bounty is yours alone: friends hear when you get one or sit in jail, and none of it becomes theirs. A theft that somebody sees gives you your bounty in a session too. Stolen goods stay stolen in a friend's hands.
- **Dragons.** A random dragon comes for the whole group, not one for each of you, and a dragon that rises from its mound rises for everyone.
- **The same enemies.** Everyone meets the same enemies, at a level the host chooses: the group's average, the highest player's or the host's. There is one known exception, below.
- **More quests.** Small favours and quests that mods add are shared when they can be, and gifts of the Daedric and add-on quests reach every player. We've seen a small errand shared with a test mod's quest, not yet with one of the game's own favours.
- **Things that start when you walk in.** An ambush or scene that begins where someone walks starts once for the whole group (`bShareTriggers`, now on).
- **Magic on NPCs.** Calm, fear, fury and paralysis hold in every game, and an NPC changed by a staff like the Wabbajack is gone from every game until it's itself again.
- **Werewolves and vampire lords** are seen by their friends.
- **Healing a friend** now trains your Restoration.
- **Sleeping and waiting.** Anyone may ask for some hours. They pass once everyone has agreed, and nobody is moved or put to sleep.
- **Menus.** While you're in a menu that stops your game, a friend's game takes over the people near you, so they don't freeze for your friends.
- **Looks from mods.** Body sliders and sculpted faces made with RaceMenu show on your character in a friend's game, if you both have the same mods.
- **Text chat (Y), pointing something out (V)** and each other's map marker. **Bring friends to me (F8)** asks every free friend to come to you.

New in 0.4.0, the host's rules:

- **Friendly fire** (off by default), **duels** between two players who both agree, how long a downed player waits for help, and one difficulty for everyone. We've seen the host's difficulty reach the other players and their own come back afterwards, but not yet that blows then hurt more or less.

Fixed in 0.4.0:

- **Quests no longer take your things because of a friend.** When a friend's quest step takes gold or items, yours stay yours.
- **Losing the connection.** What you do while the line is gone is told to your friends when you're back.
- **A save that can't be loaded**, or that you answer "No" to when the game asks about missing mods, no longer changes anything in your session.
- **Whose kill it was.** A kill counts for the player who made it, and a death you had already caused isn't counted again after a load.
- **Kill moves on a friend.** An enemy picks no kill move on a friend's character, and the victim of a friend's kill move stays down.
- **Going down while you're already on the ground.** A player who goes down while already lying on the ground no longer stays stuck after being helped up. It can take a few seconds (about seven in our test) until you can walk and fight again.
- **Doors.** A door that a quest unlocked isn't locked again because a friend opens it, and an older word doesn't shut or lock a door after the host loads.
- **Doors that need a key.** Some doors that a friend's quest shuts with a lock that needs a key no longer get locked in your game. This covers the Hall of Valor in Sovngarde and the doors of Castle Volkihar, which could stay shut for good in your own save. We've seen it with an inn's door, not with those doors themselves.
- **Quitting** while a kill move is playing or someone is getting on a horse no longer runs into the crash we knew.
- **Chests.** Something you put into a chest just after a friend emptied it isn't lost.
- **No "Pickpocket" prompt** when you sneak up on a friend's character.

Also new: **a bug report file.** F1 > About > Write a bug report puts the logs into one text file to attach to an issue, with names, Steam ids and addresses taken out. The mod writes one by itself after a crash or a hang. Read it before you post it. If you use a crash logger, the file written after a crash can still hold a friend's name from the launch before, so read it before you post it.

Known issues:

- **Not seen with two real players yet.** Most of what is new was played on one PC with scripted friends, and some of it not in a game at all: see "How it was tested".
- **The Helgen opening** is each player's own: you don't see each other in the carts, and the menu says who is still inside.
- If you start a new game together, don't load another character's save before you're out of Helgen.
- **Followers.** If a friend loses the connection, their follower is kept for them for two minutes. Until then yours goes on waiting.
- When you leave a room with your follower while a friend stays inside, your friend can see the follower back in the room for a moment, up to a few seconds.
- If a friend stays near your follower's home without you and their game's copy of your follower dies there, your follower dies for you too. Their belongings stay on the body. 0.3.3 did this too.
- **Friendly fire and duels.** An explosion with an enchantment that seeks its target does nothing to a friend. With friendly fire on, a friend's Disarm knocks your weapon out of your hand. It lies near you, and usually only you see it.
- If a duel request runs out while the host has that player's page open, the marked row can change, from No to Remove or from Remove to Ban. Look at the row before you press Enter. A ban can be taken back on the page of banned players.
- **The same enemies.** An enemy that was killed before a friend arrives can lie there for them as a different one of its kind.
- **Enemies from an older save.** Enemies your save already holds stay as they are. `bTurnEnemies` can turn them into the session's, but what they carried is lost, so it is off by default and hasn't been tried in a game.
- **Loading in a session.** After the host loads an older save, a door that a quest had locked since can be open for the others too early. Nobody is locked out by it.
- A door your friend closed can stay closed in yours if you leave the session right then.
- Some doors can still end up locked in your game by a friend's quest, among them the Night Mother's chamber and the city gates of Windhelm and Solitude during a siege. They should get an ordinary lock that can be picked. A door that an earlier version already locked in your save stays locked.
- **A separate dedicated server on the host's own PC.** If the host's game loses the connection to it and comes back, quest progress and rewards from friends in that time can be missing for the host, and for anyone who joins later. A game hosted from the menu isn't affected. We found this by reading the code. The fix is planned for 0.4.1.
- **Elder Scrolls.** If a friend took the scroll in Blackreach (main story) or in the Soul Cairn (Dawnguard), or had finished that part before you joined, you now get your own. We've seen that only with a scripted friend. To be safe, stay with the friend who has the scroll and be beside them when they read it.
- **Chasing Echoes (Dawnguard).** When one player lets Serana trap part of their soul, the other player no longer gets the curse too. We've seen that only with scripted friends.
- **Quests that send you to a random place.** One that either of you starts while you play together should now point both of you to the same place; we've seen that only with scripted friends. If both of you already had such a quest when you met, it can still point at a different place for each of you.
- If the friend who dropped an item leaves before you have saved, you may each have one.
- **Sitting, sleeping, leaning and working at crafting stations** aren't reliable yet: in the other game your friend or an NPC may stand beside the seat, or stand up again.
- If someone doesn't answer when you talk to them while they sit down or get up, press again. The game itself does that.
- **Werewolves and vampire lords.** When a friend changes shape, they're gone for a moment (about a third of a second) and then fade in. After you turn into a vampire lord yourself, a friend can have another face in your game for the rest of the session. The fix for both is planned for 0.4.1.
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

How it was tested: on Skyrim Special Edition 1.7.104. Most of what is new was played in the real game on one PC, with scripted friends. Kill moves on NPCs were also played with two real games, one of them on a virtual PC. So were followers, in both directions: one was hired by talking to them, went through a door with their own player, and the friend saw them once on the other side. Joining with a password was played between two real games too: the right one, typed in the mod's menu, let the friend in, and a wrong one was refused. So was Bring friends to me (F8), once and outdoors, asked by the host: the friend stood beside them within two seconds and could walk on. A friend who was still in their own Helgen opening stayed there, and the host read "No friends in the game to bring." The rest on followers was played with scripted friends: that yours waits while a friend has the same one, that yours then stays behind when you travel, and that a character a friend brings along walks with them. The same enemies were seen with one real game at a time and a scripted friend: a second game with other plugins met the same ones, at the group's average level and at the host's, and enemies a session had made too strong for a player alone were back at that player's level afterwards. Our server held 16 scripted players at once. In a real game 15 scripted friends all came in, and 12 of them stayed and were shown, because our test tool dropped three; all 15 at once we haven't seen. The automatic tests all pass. The release candidate was then played for 30 minutes in one real game with scripted friends, who joined and left 131 times, through 97 loading screens. It didn't crash or hang, memory didn't keep growing, and the game closed cleanly with three friends still in the session. That run doesn't show that sitting down works: a friend sat in only 1 of 8 tries. This release is made from the files of its release candidate, unchanged, so its log says `rc1`.

Some things rest on automatic tests alone and haven't been seen in a game: enemies at the highest player's level, that a witness or a guard your friend's game runs goes after the player who committed the crime, the mod's own rule against a kill move on a friend's character (the game tried none in our tests), that a friend who lies or kneels shows no "Pickpocket" prompt, and that a character your friend's game runs is gone from their game too when you change them with a staff like the Wabbajack. The same goes for loading another save in the middle of the opening of a new game together, for a quest that differs between two versions of a mod, for the file with co-op rules for mods' quests, for clothes dyed with RaceMenu, which should show on a friend too, and for the bug report the mod writes by itself after a hang (after a crash we have seen it). What a friend's Disarm does with friendly fire on we know only from reading the game's code; we haven't played it.

Some things haven't been played at all: Bring friends to me (F8) asked by a player who joined, into or out of a house, or with a friend in a menu or a fight, travelling far with your follower, a long walk with them or a fight beside them, and in a new game together the way through Helgen's keep and the cave to the real exit. The cart ride and making your character were played; after that our test skipped to the end of the opening.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.4.0.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.4.0-nexus.zip` (the same without the server, for mod managers).
