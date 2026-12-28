## 0.7.1 (Alpha)

**0.7.1 plays together with 0.7.0, but everybody in the group should update.** Most fixes work only in the game that has them. It can't play with 0.6.x or older versions.

**SkyrimCoop 0.7.1 is a bug-fix release for the big quests. Nobody should be shut in or left behind any more when a friend goes on without them, and the gear you put away for the embassy comes back to you.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2. In 0.6.0 we tried one side in the civil war, the dragon priest masks, house chests, your own horse and returning summoned creatures there too, in 0.6.1 the fix for friends' creatures, and in 0.7.0 the fix for dropped items on 1.5.97. What is new in 0.7.1 has only been tried on 1.7.104. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.7.1, and seen in a game with a scripted friend:

- **Your gear at the embassy (Diplomatic Immunity).** What you give Malborn is no longer lost when a friend is further on in the quest. Your friend's next step waits while you fill the container. If you were too late, your things go to the chest in the embassy's kitchen, to your chest at Delphine's, or into your bag, and a line says where.
- **Shut in at the embassy.** If the doors lock while you're still inside, you are brought to a friend who is through. If there is none, you are put behind the locked doors, or outside once everybody has left. A friend who walks around somewhere else no longer ends the escape for those inside.
- **Shut in the Hall of Valor (Dragonslayer).** You are brought to your friend on the field, or put before the doors. If a friend ends the story while you're still in Sovngarde, you go home too.
- **People a quest makes vulnerable, after a load.** When the host loads a save, everybody's game now follows it. Somebody who is safe in that save is safe for all, and somebody who can be hurt in it can be hurt by all.
- **The Emperor's Tower (To Kill an Empire).** If a friend's step locks the tower while you're inside, you are put outside its door, or brought to your friend if they are outdoors in Solitude.
- **Rise in the East.** When a friend sails to Japhet's Folly, you are asked whether you want to go there too, or you find it later in the mod's menu. The menu also takes you home, even alone and after the quest.
- **Fights that begin with a friend.** Some enemies in quests, such as Odahviing in his trap, didn't notice a fight that began with a friend instead of you. Now they do.
- **The abandoned house in Markarth (The House of Horrors).** If a friend's step locks you in, you are put outside the door, or brought to your friend if they are outdoors in Markarth.
- **The temple in the Forgotten Vale (Touching the Sky).** If a friend has beaten Vyrthur without you, his fight no longer goes on in your game, and the way to Auriel's Bow is open.
- **Harkon's last fight (Kindred Judgment).** Only one game leads him now, so he no longer acts by himself in each game. When he dies for your friend, he dies for you. If the friend whose game leads him leaves in the middle, yours goes on with him, and your hits count.
- **Miraak's end (At the Summit of Apocrypha).** Everybody who was in the fight gets the dragon souls, once. His body stays until you have left, so you can loot it. A friend you brought to Apocrypha finds the way home by his book. If Miraak gets stuck at his end, you wait about a minute for the book instead of being shut in.
- **The ride to Miraak.** When a friend mounts the dragon, only they are held. You can go on moving.
- **Waking in Astrid's shack (With Friends Like These).** If a friend has already killed Astrid or had her talk, you no longer stay unable to move there. You can walk again after about 30 seconds, also when Astrid never comes to talk to you. If your friend was the one who got the key from Astrid, or Astrid is dead and her key or her body is gone, you are put outside the locked door about 20 seconds after that. If you can still get the key yourself, nothing changes.

Fixed in 0.7.1, but not seen in a game yet:

- **Left without controls by a quest.** If one of the quests we know to take your controls doesn't give them back, you get them back by themselves, usually within a few minutes. A scene that hangs lets you go after about ten minutes. While you sit on a ride, such as the carriage to the embassy, it can also take up to about ten minutes.
- **The Companions' ceremony behind Jorrvaskr (Proving Honor).** If a friend has already done it and the game leaves you standing there unable to move, you should be able to walk again after about 30 seconds, or after up to about 90 seconds if a part of the ceremony still plays. In our tries the game let our player go by itself first.
- **Missing people.** If your game left out a friend's step, the people it brings in are there now, such as Alduin above High Hrothgar, Karliah in the Thieves Guild's story and Etienne at the embassy.
- **Scenes with three or more players** go on when the player who was ahead leaves. A scene that is broken off in one game no longer counts as finished in the others.
- **Dragons that change hands while landing** should come down instead of hanging in the air.
- **Weapons.** Somebody a friend's game moves should keep their weapon out for as long as they have it out there.
- **Aela** should be herself again after a load when a friend has drunk the Companions' blood.

What you no longer have to do:

- You don't have to stay together until everybody is out of the embassy, the Hall of Valor or Sovngarde, and you can put gear into Malborn's bag when you join in the middle.
- You don't need "Bring friends to me" any more to get a friend out of the Hall of Valor.
- If your blows do nothing to somebody after the host loaded a save, the friend no longer has to leave through a door first.
- You don't have to stay together at the Emperor's Tower, and a friend can follow you to Japhet's Folly later.
- The same goes for the abandoned house and for Vyrthur.

Known issues:

- **Controls and saves.** If a quest ends while it still holds you, wait until you can move before you save. In a save made in that wait, it can take longer until you get your controls back, and in some cases they may not come back. Then load an earlier save.
- **The ride to Miraak.** Only one player can ride the dragon. After the landing, the rider can bring the others with F8 or "Bring friends to me". Whoever closes the game between the fight and Miraak's death gets no dragon souls. The light that runs from him to the player at his end shows in one game only.
- **Bosses.** If the player whose game leads Harkon or Miraak opens a menu that stops their game, the boss stands still until they are back. If they leave in the middle of Harkon's fight, what happens in his hall can begin again.
- **Japhet's Folly.** If you followed a friend there, sail home before you remove the mod, because only its menu takes you back.
- **Vyrthur's hall.** If a friend was there first, some loose ice can stay hanging from the ceiling.
- **Scenes in a quest.** If the player whose game leads a scene leaves the room or the session in the middle of it, the scene can pause for up to half a minute. Then it goes on with whoever is still there.
- **People a quest makes vulnerable.** If the host loads a save and the host's game never heard that somebody can be hurt, each game keeps that person as it had them.
- **Your own enchantments.** Only weapons and armor can be given to a friend, and only by dropping them. In a shared chest they still stay yours. An item whose enchantment is stronger than the mod passes on, or uses an effect that no loaded plugin has on such items, also stays yours, and a line tells you when it is too strong. If an older version of the mod had already lost what such an item does in your save, you get the item back without its enchantment.
- **The Helgen opening.** Friends who ride at the same time sit in your wagon if there is room, with the face their race starts with and no name above them. In the keep and in the cave you don't see each other, but a line says where they are. Each of you plays the opening for yourself, and the menu says who is still inside.
- **Shots at a flying dragon.** If a friend's game runs the dragon, arrows and spells of the people around you can fly behind it.
- **Creatures an enemy conjurer summons** can still be judged wrongly in the other players' games.
- If a friend is somewhere else while a creature or follower of theirs is near you, guards and other people there can still take it for an enemy. You and your own companions don't.
- **Characters who skipped Helgen.** If the host is the one who skipped it, the stewards may still not offer the host a house. An Imperial who catches up with a friend's story this way doesn't find the extra gold Imperials usually do.
- **One side for the group.** It covers the civil war, Dawnguard, the fight over Thirsk, and quests of other mods that shut each other in the same way. The fate of the Dark Brotherhood, Paarthurnax and the peace talks have no such rule yet. A friend can change the group's side once in a story. After that, a change is their own.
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
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed near the top was tried, and of 0.7.0 only the fix for dropped items, on 1.5.97. What is new in 0.7.1 was not tried there. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. The fixes were then played in one real game on 1.7.104, with scripted friends:

- *The embassy:* a friend's next step waited while the container was open. What our player put in too late came to the kitchen's chest, to Delphine's chest and into the bag, once each. Left in the hall, they were brought to the friend past the doors, put in the kitchen when nobody was there, and put outside after everybody had left. A friend's trip between two towns did not end the escape. The party itself and Malborn's own scenes were not played.
- *The Hall of Valor and Sovngarde:* our player was brought to the friend on the field, put before the doors when alone, and taken home when a friend far away ended the story. The fight with Alduin and the farewell were not played.
- *People a quest makes vulnerable:* we tried it with Ancano, with two saves of the host's, one from before and one from after. He was as the loaded save had him, and the friend was told so.
- *Harkon:* while a friend's game led him, he fought here too, but his script waited. One of his two bodies died here when it died for the friend. When the friend left, our game went on with him. Our player's hits took his health then.
- *The Emperor's Tower:* our player was locked in with no friend near and was put before the main door. The murder itself was not played.
- *Rise in the East:* a scripted friend sailed. The ship left Windhelm here too, our player stayed where they were, was asked, and went. They came home from the menu alone, after a save and a load, with the quest stopped. A player who was on the island without the quest came home as well. We haven't tried it with followers, and the fight on the island was not played.
- *Odahviing:* a friend's blow turned him on the friend, and his quest took it for a fight with our player. The trap itself was not played.
- *People from a friend's game:* a friend's game had an innkeeper far from his home. He was seen here, while our own stayed at home.
- *The abandoned house:* our player was locked in with no friend near and was put outside the door.
- *The temple in the Forgotten Vale:* with the friend's part of the story done, our player walked through the hall to the bow. We haven't tried a save and a load there.
- *Miraak:* in one try a friend's game led him. Our player came when the friend asked, was not held by the ride, got six dragon souls once, also after a load, looted him, and went home by the book. In others our game led him to his end, and once we kept him from sitting down where he dies, and the book came after a minute. The ride itself and the way to him were not played.
- *Astrid's shack:* the friend had had her talk. Our player slept, woke there unable to move, and could walk after 30 seconds. When the friend had the key, our player was put outside the door 20 seconds later. We haven't tried walking on from there, nor with Astrid dead.

The release candidate then ran for 30 minutes on 1.7.104, in one real game with scripted friends. Friends joined 97 times over, fought, travelled and left again, and six saves were loaded. Memory use stayed well within our limits, and the game closed cleanly. How the earlier features were tested is in the notes of [0.7.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.7.0), [0.6.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.6.1) and the versions before them.

Not seen in a game yet: anything new in 0.7.1 with two real players or on older versions of the game; the quests above played from beginning to end by a group; and what the list above names. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.7.1.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.7.1-nexus.zip` (the same without the server, for mod managers).
