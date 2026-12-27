## 0.6.1 (Alpha)

**SkyrimCoop 0.6.1 fixes a freeze in the first dragon fight, at the watchtower near Whiterun. It also stops your game from taking a friend's summoned creatures, raised dead and followers for enemies.**

**0.6.1 plays together with 0.6.0**, but everybody should update. Both fixes work only in the game that has them: if you stay on 0.6.0, your own game can still freeze in a dragon fight, and your friend's creatures can still count as enemies in it. It can't play with 0.5.x or older versions.

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2. In 0.6.0 we tried one side in the civil war, the dragon priest masks, house chests, your own horse and returning summoned creatures there too, and in 0.6.1 the fix for friends' creatures. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.6.1:

- **The freeze in the first dragon fight.** With two players at the watchtower, one player's game froze for good soon after the dragon came. That game took the dragon to be many times faster than it is, and a guard who aimed his bow ahead of it never finished turning. It could have happened in other fights with archers and a dragon too. Everything of a friend's game that yours shows now has the speed it really moves at, and your game no longer aims or turns at a place outside the world.
- **A dragon that lands or dies in a friend's game** lands and dies in yours too. Yours could go on flying on the spot, and its body could fall through the ground.
- **A friend's summoned creatures, raised dead and followers** are no longer taken for enemies in your game. You and your own companions leave them alone, and a stray blow of yours no longer starts a fight with them. Real enemies can still fight them, and whoever they strike can fight back. With friendly fire on, or in a duel with that friend, they count as your friend does.

What 0.6.0 brought is in [its notes](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.6.0).

Known issues:

- **Dragons that change hands.** If the player whose game runs a dragon leaves while it is landing, it can hang in place until its landing ends.
- **Shots at a flying dragon.** If a friend's game runs the dragon, arrows and spells of the people around you can fly behind it.
- **Creatures an enemy conjurer summons** can still be judged wrongly in the other players' games.
- If a friend is somewhere else while a creature or follower of theirs is near you, guards and other people there can still take it for an enemy. You and your own companions don't.
- **Characters who skipped Helgen.** If the host is the one who skipped it, the stewards may still not offer the host a house. An Imperial who catches up with a friend's story this way doesn't find the extra gold Imperials usually do.
- **One side for the group.** It covers the civil war, Dawnguard, the fight over Thirsk, and quests of other mods that shut each other in the same way. The fate of the Dark Brotherhood, Paarthurnax and the peace talks have no such rule yet. A friend can change the group's side once in a story. After that, a change is their own.
- If someone in your session is on the other side, leaders whom the game protects can stay alive in your game although a friend killed them. Your own story ends them. The leaders each of you still has are not shared.
- **House chests.** Display shelves, weapon racks and mannequins aren't covered by the owner's choice. A unique item with no name, enchantment or improvement of its own can, once, be there twice.
- **Your own horse.** Sometimes a friend's horse can't be borrowed: when your game shows it with the same horse of your own world, you get on that one. A horse that a stable still has for sale in your game can leave with a friend who bought the same one. If you never fight the Ebony Warrior after his quest has begun, you may see your own Shadowmere beside a friend's.
- **Masks and weapons on altars.** If you load an older save after a mask was laid or taken, there can be one mask too many. If you took a mask off, and load a save from before that only after the session has ended, the mask can be gone. So save after you take one, and load older saves while you still play together. The wooden mask moves only its wearer. Weapon racks, Ysgramor's statue and Volendrung's altar are still each player's own.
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
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed near the top was tried. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- **Things you enchanted yourself** can't be given to a friend yet, not by a chest and not by dropping them. They stay yours.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. The dragon fight at the watchtower was played by two real games on 1.7.104. Without the fix, one game froze in every one of three fights, 11 to 23 seconds in, on 0.6.0 and on a 0.6.1 candidate. With this version nobody's game froze or crashed in three fights, one with the dragon's copy in the friend's game and two with it in the host's. The dragon died in both games, the quest went on, and both players had what the first dragon gives. In the host's game the copy was only in the air for about 20 to 25 seconds in all, so that part is the least tested. To save time, the quest was set forward to the fight and the players were given extra health.

The fix for friends' creatures was played in one real game on 1.7.104 with a scripted friend. With it off, our game took the friend's flame atronach, familiar and raised body for enemies. With it on, none of them was an enemy of our player or our follower. A fight that had begun before was over, and a stray blow of ours began no new one. An enemy could still fight the atronach. A soldier it struck fought back, and his comrade joined him. Soldiers who only stood near when it struck a wolf stayed out of it. The same run passed in one real game on each of Skyrim 1.5.97, 1.6.640 and 1.6.1170.

The usual 30-minute test run was done right after the release this time, because of the freeze, and it passed. In it, 93 scripted friends came and went and six saves were loaded, with no crash and no freeze. How the earlier features were tested is in the notes of [0.6.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.6.0) and the versions before it.

Not seen in a game yet: the fix with two real players, for a friend's follower, in a duel or with friendly fire on; any of the features of 0.6.0 with two real players, so also what your friend sees and has in their bag; one side in quests from other mods, and in Dawnguard and at Thirsk with the game's own scenes; that a friend you pick for your house can open its chests in their game; that an NPC keeps off a friend's horse; two players who both own the same horse, such as Shadowmere or Frost; weapons laid at Volunruud's door and on the pedestals of other ruins; and on older versions of the game, two real players and everything new in 0.6.0 that isn't listed above for them. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.6.1.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.6.1-nexus.zip` (the same without the server, for mod managers). They hold the files of 0.6.1-rc2 unchanged, so the log says rc2.
