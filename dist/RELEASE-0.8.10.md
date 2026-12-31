## 0.8.10 (Alpha)

**0.8.10 plays together with every 0.8 version, but everybody in the group should update.** A fix only works in the game of a player who has it. It can't play with 0.7.x or older versions.

**SkyrimCoop 0.8.10 frees you from the cart.** If you loaded a save while the cart ride of a new game was still going, your character stood far from where you had saved, and even travelling somewhere else brought you straight back. Now you stand where you saved. Skyrim does this by itself, also without this mod, and the mod now mends it for everybody, whether you play with friends or alone.

**You can be helped up again.** Two players told us that neither of them could get up after a fight, and that the 45 seconds never ran out. Their characters had been played in another co-op mod before. That most likely left them unkillable in the save, and our mod kept out of it. Now your friend can help you up, and the 45 seconds count, with characters like these too.

**Saving and loading are more careful too.** If one part of the mod fails, the others still do their work, and the game tells you when something may be missing from a save.

**A crash we still have not fixed.** A player told us that Skyrim crashes when they load a save made after opening a Black Book in a friend's game. We haven't been able to make that happen here, so we don't know the cause yet. If it happens to you, load a save from before the book and keep the ones that crash. Then please add your bug report file to [issue 365](https://github.com/Jolley71717/SkyrimCoop/issues/365). That is what helps us most.

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2. In 0.6.0 we tried one side in the civil war, the dragon priest masks, house chests, your own horse and returning summoned creatures there too, in 0.6.1 the fix for friends' creatures, and in 0.7.0 the fix for dropped items on 1.5.97. What is new since 0.7.1 has only been tried on 1.7.104. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.8.10:

- **Loading a save during the cart ride.** Now you stand where you saved, or sit on the horse you saved on.
- **One failure no longer stops the rest.** If one part of the mod fails while you save, load, start a new game or when somebody leaves, the other parts still do their work. Before, everything after it was skipped. Nothing from the world you were in before gets into the one you load, or into its next save.
- **Getting up after a fight.** With a friend in the session, the mod now also looks after a character that something else has made unkillable, for example another co-op mod you played before. Fist fights and quests that keep you alive themselves work as they did.
- **Bend Will and spells like it.** If you loaded a save while such a spell was still waiting to work, it could land on somebody in the world you had just loaded. Now it ends with the old one.

New in 0.8.10:

- **A word when a save may lack something.** If something of the mod goes wrong while you save, a line on the screen tells you once. Keep your older save then, and please send us a bug report file.

Changed in 0.8.10:

- **The part that looks after your friends' people and creatures** is now split into smaller pieces. You shouldn't notice any of it.

Known issues:

- **Items you smithed or enchanted.** A player told us that a friend doesn't see them in their game. That is not fixed yet and stays open in [issue 343](https://github.com/Jolley71717/SkyrimCoop/issues/343).
- **The word about a save.** It only comes for failures the mod can notice. If something goes wrong while you load, that is only written in the mod's log.
- **Loot from before 0.8.8.** What a version before 0.8.8 left out stays left out. A friend who still plays 0.8.7 or older can go on losing loot in their own game.
- **Chests your game doesn't have.** If a chest comes from a mod you don't have, or a mod of yours removes it, what a friend does there is left out in your game. In the second case a message tells you. Chests from small mods (light plugins) should work like all others, but we haven't tried one.
- **Going back to an older version.** If very many of a friend's changes are still waiting in your save, 0.8.7 and older can't read them, and things can be there twice. So it's best to stay on 0.8.8 or newer.
- **Black Books.** The crash described at the top is still open. If something keeps your controls while you are in the small room, it can take two minutes until you are taken out, and during a scene you stay until it is over. We haven't tried this with other mods that change the world of the Black Books.
- **Talking while a fight is on.** It can take up to seven seconds until somebody answers. If you get hurt while you wait, or nobody can answer, the talk closes. Just try again.
- **The Eye of Magnus.** Ancano's death and the monks' scene after it haven't been played with a friend yet. We also don't know yet how his shield behaves when two players use their staffs at once.
- **The end of the Thieves Guild.** The fight with Mercer, taking the Skeleton Key and the Eyes, and swimming out of the hall haven't been played with a friend yet. If the friends who were ahead of you at the armor stones have left, Karliah and Brynjolf can wait there for half a minute before they go on.
- **Beyond Death.** If you join or load a save after Durnehviir is back, and nobody has met him since, he can still be killed again in your game. If you are still in a fight, his talk closes until the fight is over. If you split up to kill the Keepers, you may have to walk to one of them once more.
- **Piles of bodies.** An extremely large pile, or a PC with no memory left, can still freeze the game. The fix doesn't cover the physics setting `iSimType=4`, which you would have to set by hand in an ini file.
- **The two quest doors.** You can't go into the Emperor's Tower while a friend is fighting their way out of it. With no friend in there, you can't go in either while the quest waits for a talk with the cook that only your friend had.
- **Bend Will.** Somebody who is in the middle of a scene can't be won over while a friend's game moves them. Try again a little later.
- **Harkon's hall (Bloodline).** If you joined after your friend had said yes to Harkon, or your friend was a vampire before that and comes back with an older save, it can take up to 20 minutes until the doors open. We know that wait from our automatic tests only. If you leave the hall on purpose before Harkon has his answer, you are brought back in. A friend who comes in late sees the scene from its start. Harkon's speech and offer, both answers and his lesson haven't been played with two players yet.
- **Fort battles in the civil war.** A battle for a fort can fail to begin. We don't know why yet, and this version doesn't fix it. It does write down who is missing from the battle, so a bug report from you would help us a lot.
- **Controls and saves.** If a quest ends while it still holds you, it is best to wait until you can move before you save. A save made in 0.8.0 or later remembers which quest holds you, and the wait goes on after a load. We saw that with the ride to Miraak. A save from an older version may not know it. If your controls don't come back, load an earlier save.
- **The ride to Miraak.** Only one player can ride the dragon. The others can follow after the landing, without their followers, who come back to them once they are out. Whoever closes the game between the fight and Miraak's death gets no dragon souls. The light that runs from him to the player at his end shows in one game only.
- **Nchardak.** After a friend has opened a sealed door, it can look open for a few seconds before you can walk through, if you had just used the pedestal yourself. A bridge may go out and back once when somebody joins late. The bridges, and the stairs and the grate in the workshop, haven't been played with a friend. The water moves in each game by itself, so a friend sees it move a few seconds later.
- **Karstaag.** If the player whose game leads him stays out of his yard for about 20 seconds, his fight begins anew, though a friend fights on.
- **Other bosses.** All three Gauldur brothers were played with a scripted friend. The other bosses who jump or make doubles should follow the same rule, but we haven't seen them.
- **Puzzles with pillars and levers.** What one player turns is seen by the others. A friend who joins later can find pillars that look right while the lever still does nothing in their game. We know that from reading the game's scripts only.
- **Bosses.** If the player whose game leads Harkon or Miraak opens a menu that stops their game, the boss stands still until they are back. If they leave in the middle of Harkon's fight, what happens in his hall can begin again.
- **Japhet's Folly.** If you followed a friend there, sail home before you remove the mod, because only its menu takes you back.
- **Vyrthur's hall.** If a friend was there first, some loose ice can stay hanging from the ceiling.
- **Scenes in a quest.** If the player whose game leads a scene leaves the room or the session in the middle of it, the scene can pause for up to half a minute. Then it goes on with whoever is still there.
- **People a quest makes vulnerable.** If the host loads a save and the host's game never heard that somebody can be hurt, each game keeps that person as it had them.
- **Your own enchantments.** Only weapons and armor can be given to a friend, and only by dropping them. In a shared chest they still stay yours. An item whose enchantment is stronger than the mod passes on, or uses an effect that no loaded plugin has on such items, also stays yours, and a line tells you when it is too strong. If an older version of the mod had already lost what such an item does in your save, you get the item back without its enchantment.
- **The Helgen opening.** Skyrim's opening needs working sound. With the game's sound switched off the wagon ride never ended when we tried it, also without this mod. Friends who ride at the same time sit in your wagon if there is room, with the face their race starts with and no name above them. In the keep, the cave and outside you see each other on foot while you are in the same part and near each other. Shots, spells, shouts and kill moves of a friend don't show there. Each of you plays the opening for yourself, and the menu says who is still inside.
- **Shots at a flying dragon.** If a friend's game runs the dragon, arrows and spells of the people around you can fly behind it.
- **Creatures an enemy conjurer summons** can still be judged wrongly in the other players' games.
- If a friend is somewhere else while a creature or follower of theirs is near you, guards and other people there can still take it for an enemy. You and your own companions don't.
- **Characters who skipped Helgen.** If the host is the one who skipped it, the stewards may still not offer the host a house. An Imperial who catches up with a friend's story this way doesn't find the extra gold Imperials usually do.
- **One side for the group.** It covers the civil war, Dawnguard, the fight over Thirsk, and quests of other mods that shut each other in the same way. The fate of the Dark Brotherhood and Paarthurnax have no such rule yet. A friend can change the group's side once in a story. After that, a change is their own.
- If someone in your session is on the other side, leaders whom the game protects can stay alive in your game although a friend killed them. Your own story ends them. The leaders each of you still has are not shared.
- **House chests.** Display shelves, weapon racks and mannequins aren't covered by the owner's choice. A unique item with no name, enchantment or improvement of its own can, once, be there twice.
- **Your own horse.** Sometimes a friend's horse can't be borrowed: when your game shows it with the same horse of your own world, you get on that one. A horse that a stable still has for sale in your game can leave with a friend who bought the same one. If you never fight the Ebony Warrior after his quest has begun, you may see your own Shadowmere beside a friend's.
- **Masks and weapons on altars.** If you load an older save after a mask was laid or taken, there can be one mask too many. If you took a mask off, and load a save from before that only after the session has ended, the mask can be gone. So save after you take one, and load older saves while you still play together. The wooden mask moves only its wearer. Weapon racks, Ysgramor's statue and Volendrung's altar are still each player's own.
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
- **Diplomatic Immunity.** Delphine only offers the ride when you wear the party clothes and boots and no other armor. Skyrim itself does it that way. If the scene of the carriage ride ever hangs, your controls should come back by themselves, which can take up to about ten minutes while you're still seated. We haven't seen it hang. If the last player in the embassy leaves the session before getting out, the quest can stay on the escape for the others. Go into the cave below the embassy by its outside entrance and come out again, and it goes on. We haven't played this way out.
- **The peace council in High Hrothgar.** If the player who started the talks leaves, the talks can end there for the other one. Your controls come back after about two minutes. That can also happen when the other player leaves a question open for that long. To see the talks to their end, both stay.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves. Don't go into its pit through the exit door while you play alone, if a friend opened it in an earlier session. If you're stuck, join or host a session.
- When two players take or pickpocket the same thing at the same moment, both can keep it.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We found and mended one cause in 0.8.0, but never saw that crash again to be sure, and there may be others.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed near the top was tried, and of 0.7.0 only the fix for dropped items, on 1.5.97. What is new since 0.7.1 was not tried there. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. The changes were then played on 1.7.104, in one real game. Where friends were in it, they were scripted, not real people:

- *Getting up again:* we marked our player the way another co-op mod most likely leaves them, unkillable and unable to get up by themselves. They went down from a killing blow, the 45 seconds began, and a friend helped them up. We didn't have a save from such a mod to try, and we haven't tried it in a fist fight or on the Companions' first night as a werewolf.
- *The cart:* we loaded a normal save during the ride. Our player stood where the save was made, was still there 25 seconds later, and could walk. A save made on the cart carried on with the ride. We could only make that one with a test tool, because Skyrim doesn't allow saving during the opening. After a save made on a horse our player sat on the horse and could get off. This was played alone, without friends in the session.
- *Saving and loading:* loot a friend moved in a chest far away, items dropped on the ground, an item an altar owed, things put in a friend's house and a quest step were each there once after saving, loading, leaving, joining again and loading over a new game. Saves went both ways between 0.8.8 and this version.
- *Failures:* a test build was made to fail on purpose, twice while saving and once while loading. The game went on each time, the line on the screen came once for each of the two saves, and nothing was lost from the older save.
- *A friend's people and creatures:* they stood and walked where the friend's game had them, a dead bandit could be searched and his things taken only once, and forty of them at once were back after saving and loading. When a friend left, only theirs went.

The release candidate then ran for 30 minutes on 1.7.104, in one real game with scripted friends. Friends joined 97 times over, fought, travelled and left again, and 6 saves were loaded. Memory use stayed well within our limits, and the game closed cleanly. How the earlier features were tested is in the notes of [0.8.9](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.9), [0.8.8](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.8), [0.8.7](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.7), [0.8.6](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.6), [0.8.5](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.5), [0.8.4](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.4), [0.8.3](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.3), [0.8.2](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.2), [0.8.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.1), [0.8.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.8.0) and the versions before them.

Not seen in a game yet: all of this with two people; the cart while friends are in the session; the change to Bend Will, which only automatic tests have checked; anything new on older versions of the game; a friend's house chest giving something back to you; a body that has come back to life while old loot of it was still waiting; and what the lists above name. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). The mod only writes that file on your PC and sends nothing, so we don't see it until you attach it. Read it before you post it.

Files: `SkyrimCoop-0.8.10.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.8.10-nexus.zip` (the same without the server, for mod managers).
