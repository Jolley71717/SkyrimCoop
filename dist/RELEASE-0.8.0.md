## 0.8.0 (Alpha)

**Everybody in your group has to update together. 0.8.0 can't play with 0.7.x or older versions.**

**SkyrimCoop 0.8.0 makes the big quests and boss fights work for the whole group. You can follow a friend to Miraak and to Skuldafn, bosses take a friend's blows as they take yours, and you see each other on foot in Helgen Keep.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2. In 0.6.0 we tried one side in the civil war, the dragon priest masks, house chests, your own horse and returning summoned creatures there too, in 0.6.1 the fix for friends' creatures, and in 0.7.0 the fix for dropped items on 1.5.97. What is new in 0.7.1 and 0.8.0 has only been tried on 1.7.104. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.8.0, and seen in a game with a scripted friend:

- **Follow a friend to Miraak (At the Summit of Apocrypha).** When a friend lands at Miraak's temple, you are asked whether you want to go there too. If you say "Not now", you find it later in the mod's menu. His book takes you home once the fight is over.
- **Follow a friend to Skuldafn (The World-Eater's Eyrie).** You are asked in the same way when Odahviing has taken a friend there. The menu takes you home again, even alone and after a load.
- **Friends on foot in Helgen Keep.** You now see each other in the keep, with your own faces and with your weapons out. You still play the opening each for yourself, so nobody can hit or block a friend there.
- **Nchardak's cubes (The Path of Knowledge).** A cube one player lays on a pedestal lies there for everyone, and when someone takes it out, each of you has your own cube again. We tried it with one cube.
- **The gem in the Forgotten Vale.** A gem one player uses opens the portal for everyone. Whoever takes it out, it goes back to the player who laid it.

Fixed in 0.8.0, and seen in a game with a scripted friend:

- **A friend's blows count.** Bosses now react to a hit from a friend even if it goes past them on your screen. We saw it with Karstaag and Miraak.
- **Harkon's last fight (Kindred Judgment).** This one we played in two real games, from the first blow to the end. A friend's shot with Auriel's Bow brings down his shield, and his death ends the quest and opens the doors for both.
- **Sigdis (Forbidden Legend)** makes three doubles instead of six, and no longer jumps a second time in the other player's game.
- **Karstaag** calls his wraiths when only your friend strikes him.
- **Mercer Frey (Blindsighted)** goes unseen and comes back at the same moments for both of you.
- **Haknir (Deathbrand)** stays where he is for both of you. If the friend whose game leads him leaves while he waits out of reach, he comes back within seconds.
- **Odahviing in the trap (The Fallen).** If a friend trapped him while you were far away and then left, he is in the trap in your game too, and the main quest goes on.
- **The peace council (Season Unending).** Only one of the talks starts, and the friend who bargained decides which for everyone.
- **After the balcony fight in the Forgotten Vale (Touching the Sky).** If a friend finished that part before you, you can fight, sneak, use things and open menus again about a minute after the last lines there. We saw it in that place, without playing the fight before it.

Fixed in 0.8.0, but not seen in a game:

- **A crash as Skyrim closes.** We found one cause and mended it. We could never make that crash happen again, so we can't say how many of them it covers.
- **Left without controls.** If anything else in the game takes your controls and nothing seems to hold you any more, you should get them back by themselves, after about 2 to 15 minutes. If another mod took them, they are left alone.

What you no longer have to do:

- You don't need "Bring friends to me" any more after the landing at Miraak's temple, and you don't have to stand together before Odahviing flies.
- You don't have to stay together from the call until Odahviing is freed.
- You don't have to let one player do all the talking at the peace council.
- You don't have to stay until Haknir is dead, and both of you no longer have to hit Karstaag.

Known issues:

- **Controls and saves.** If a quest ends while it still holds you, it is best to wait until you can move before you save. A save made in 0.8.0 remembers which quest holds you, and the wait goes on after a load. We saw that with the ride to Miraak. A save from an older version may not know it. If your controls don't come back, load an earlier save.
- **The ride to Miraak.** Only one player can ride the dragon. The others can follow after the landing, without their followers, who come back to them once they are out. Whoever closes the game between the fight and Miraak's death gets no dragon souls. The light that runs from him to the player at his end shows in one game only.
- **Nchardak.** We tried one cube. The water, the boilers and the sealed doors have not been tried. The water moves in each game by itself, so a friend sees it move a few seconds later.
- **Karstaag.** If the player whose game leads him stays out of his yard for about 20 seconds, his fight begins anew, though a friend fights on.
- **Other bosses.** Of the Gauldur brothers only Sigdis was tried with a friend. Jyrik, Mikrul and the other bosses who jump or make doubles should follow the same rule, but we haven't seen them.
- **Puzzles with pillars and levers.** What one player turns is seen by the others. A friend who joins later can find pillars that look right while the lever still does nothing in their game. We know that from reading the game's scripts only.
- **Bosses.** If the player whose game leads Harkon or Miraak opens a menu that stops their game, the boss stands still until they are back. If they leave in the middle of Harkon's fight, what happens in his hall can begin again.
- **Japhet's Folly.** If you followed a friend there, sail home before you remove the mod, because only its menu takes you back.
- **Vyrthur's hall.** If a friend was there first, some loose ice can stay hanging from the ceiling.
- **Scenes in a quest.** If the player whose game leads a scene leaves the room or the session in the middle of it, the scene can pause for up to half a minute. Then it goes on with whoever is still there.
- **People a quest makes vulnerable.** If the host loads a save and the host's game never heard that somebody can be hurt, each game keeps that person as it had them.
- **Your own enchantments.** Only weapons and armor can be given to a friend, and only by dropping them. In a shared chest they still stay yours. An item whose enchantment is stronger than the mod passes on, or uses an effect that no loaded plugin has on such items, also stays yours, and a line tells you when it is too strong. If an older version of the mod had already lost what such an item does in your save, you get the item back without its enchantment.
- **The Helgen opening.** Friends who ride at the same time sit in your wagon if there is room, with the face their race starts with and no name above them. In the keep, the cave and outside you see each other on foot while you are in the same part and near each other. Shots, spells, shouts and kill moves of a friend don't show there. Each of you plays the opening for yourself, and the menu says who is still inside.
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
- **Diplomatic Immunity.** On the carriage ride to the embassy, stay close to your friend until the scene is over. If you are left without controls there, they should come back by themselves. While you're still seated in the carriage, that can take up to about ten minutes. We haven't seen this in a game yet. If the last player in the embassy leaves the session before getting out, the quest can stay on the escape for the others. Go into the cave below the embassy by its outside entrance and come out again, and it goes on. We haven't played this way out.
- **The peace council in High Hrothgar.** If the player who started the talks leaves, the talks can end there for the other one. Your controls come back after about two minutes. That can also happen when the other player leaves a question open for that long. To see the talks to their end, both stay.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves. Don't go into its pit through the exit door while you play alone, if a friend opened it in an earlier session. If you're stuck, join or host a session.
- When two players take or pickpocket the same thing at the same moment, both can keep it.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We found and mended one cause in 0.8.0, but never saw that crash again to be sure, and there may be others.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed near the top was tried, and of 0.7.0 only the fix for dropped items, on 1.5.97. What is new in 0.7.1 and 0.8.0 was not tried there. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. The new parts were then played on 1.7.104, in one real game with scripted friends, and Harkon's fight in two real games on one PC. The quests were set to the right step for that, not played from their beginning:

- *Miraak's temple and Skuldafn:* a scripted friend landed. Our player was not held by the ride, was asked, said "Not now", was not asked again, and went from the menu. A follower who had stayed behind came back afterwards. To Skuldafn our player went in the same way and came home from the menu alone, after a save and a load.
- *Helgen Keep:* a friend's figure walked beside our player with its own face. It drew its weapon and swung, and was never in the way. The cave was not looked at.
- *Nchardak:* a friend laid a cube, and it lay in our game too, with none taken from our player. Taken out, our player had one of their own. After a load the pedestal was as the group had it.
- *The Forgotten Vale's gem:* a friend's gem opened the way here. When our player took it out, it went back to the friend and not to us. Our own gem came back to us.
- *Harkon:* two real games. Our player fought him with a sword. Three times he stood at his shrine behind his shield, and the friend's arrow from Auriel's Bow brought it down each time. The quest ended in both games, and both could leave the hall.
- *Sigdis:* led by the friend's game, he made no doubles and no jump of our own. The friend's game was cut off in the middle of a jump, and he stood there to be fought. Led by our game, he made three doubles, and one fell to the friend's blow and one to our arrow. In another try he fell to our arrow, and the quest went on. His fight was not played from beginning to end.
- *Karstaag:* only the friend struck him, and three wraiths came.
- *Mercer:* unseen and back twice as the friend's game had it, and twice as ours had it, with the friend told each time. His end was not played.
- *Haknir:* the friend left while he was at his refuge, and he came out in our game. Alone, he went there and came back by himself after the wave of his crew.
- *Odahviing:* trapped in the friend's game while our player was far away, and the friend left before the scene was over. He stood in the trap in our game, and the talk with him took the main quest on.
- *The peace council:* a friend bargained, and our own world would have answered otherwise. The friend's answer was made here, and one talk played. The later talks were not all played.
- *The Forgotten Vale after the balcony fight:* a friend had finished that part. Our player couldn't use things there, and could again 73 seconds later. The fight itself was not played.

The release candidate then ran for 30 minutes on 1.7.104, in one real game with scripted friends. Friends joined 97 times over, fought, travelled and left again, and six saves were loaded. Memory use stayed well within our limits, and the game closed cleanly. How the earlier features were tested is in the notes of [0.7.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.7.1), [0.7.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.7.0) and the versions before them.

Not seen in a game yet: anything new in 0.8.0 with two real players, or, apart from Harkon's fight, in two real games; anything new on older versions of the game; the quests above played from beginning to end by a group; and what the lists above name. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.8.0.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.8.0-nexus.zip` (the same without the server, for mod managers).
