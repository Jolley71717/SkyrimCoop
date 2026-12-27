## 0.7.0 (Alpha)

**Everyone in the group needs 0.7.0.** It can't play together with 0.6.x or older versions, because the games now tell each other more.

**SkyrimCoop 0.7.0 puts your friends in the wagon to Helgen with you, lets you give away things you enchanted yourself, adds a wheel for pings, and keeps more quests going when you play them together.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Joining, movement, weather, chests, kill moves, riding and shared XP were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2. In 0.6.0 we tried one side in the civil war, the dragon priest masks, house chests, your own horse and returning summoned creatures there too, and in 0.6.1 the fix for friends' creatures. Of what is new in 0.7.0, only the fix for dropped items was tried on 1.5.97. The rest has only been tried on 1.7.104. Every other version from 1.6.317 is experimental.

What you need: SKSE64 for your version of the game (2.3.1 for 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over your older version. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own. If you go on using a file from 0.3, set `bShareTriggers = true` in it: every 0.3 version had it off, and then ambushes and scenes that start where someone walks aren't shared.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.7.0:

- **Friends in the wagon to Helgen.** If you start a new game together, a friend who is on the ride at the same time sits in your wagon, if there is a free place. After the ride each of you plays the opening for yourself, and a line on the screen says when a friend is in Helgen Keep and when they are in the cave under it.
- **Give away what you enchanted yourself.** Drop a weapon or a piece of armor that you enchanted at a table, and a friend can pick it up with the enchantment you made. Yours comes back whole if you pick it up again.
- **A wheel for pings.** Hold the ping key and choose: look here, enemy here, going here or on my way. A tap still means "look here", and two taps "enemy here". A held key now pings when you let it go, no longer while you still hold it. If you choose nothing, it says "going here", as before.
- **Answer a ping.** Tap a friend's ping to say that you are on your way. Everybody gets a line about it, and the ping shows how many are coming.

Fixed in 0.7.0:

- **Shouts in quests.** The Greybeards' lessons and the fight with Alduin on the Throat of the World didn't notice your shout when a friend's game was moving the one you shouted at. Now they do, and Dragonrend lets you hurt Alduin there as well.
- **Scenes that got stuck.** When two of you were in the same quest scene, it could wait forever for somebody who was walking in the other game, and you might not be able to move. Now one game leads the scene and the others follow it. If no word comes from it, your own scene goes on by itself, usually within about two and a half minutes. We saw this in the Nightingales' oath.
- **People a quest makes vulnerable.** When a quest's script lets somebody be hurt, that now counts in everybody's game. We saw it with Ancano, but we haven't played the last fight of the College.
- **Places a friend opened from far away.** Kilkreath Temple and the way to Knifepoint Ridge now open for you too when a friend gets that far in the quest while you're somewhere else.
- **What a friend is taught in a conversation.** The words of power from Durnehviir and the spell from Styrr now reach you as well when a friend talks with them.
- **The pillar lever in Bleak Falls Barrow** works in your game when a friend pulls it.
- **The Companions' blood.** When a friend drinks it, only they become a werewolf. Your character stays what they were, and Aela keeps her things.
- **People in two places at once.** Somebody could walk into a house in one game and still stand outside in the other. Now everybody finds them in the same place. The price is that some characters can still walk off while nobody is looking, and are put back when one of you sees them.
- **Dropped items on Skyrim 1.5.97.** Items you or a friend had dropped could be missing from a save that the game's own scripts asked for. They are in it now.

Added, but not seen in a game yet:

- The same fix for levers should help in Yngol Barrow, and for some pull chains.
- When a friend cuts the roots in the Eldergleam Sanctuary, they should open for you too.
- A friend's dragon that lands a moment early in your game should stay down instead of taking off again.

Known issues:

- **Scenes in a quest.** If the player whose game leads a scene leaves the room or the session in the middle of it, the scene can pause for up to half a minute. Then it goes on with whoever is still there. With three or more players, a scene can also stay with a player who gets no further, if the one who was ahead of them has left. Then it can take longer to go on.
- **People a quest makes vulnerable.** If the host goes back to an older save, somebody whose protection the story had lifted after it is safe again in the host's game. In a friend's game they can stay unprotected, although that part of the story is still to come. The other way round, if the host dies and loads a save from after that moment, that person can still be protected while a friend's game runs them. If your blows do nothing, let the host stay near them while the friend stops fighting and leaves through a door for a moment. The host's game then takes over, and the host can hurt them again.
- **Your own enchantments.** Only weapons and armor can be given to a friend, and only by dropping them. In a shared chest they still stay yours. An item whose enchantment is stronger than the mod passes on, or uses an effect that no loaded plugin has on such items, also stays yours, and a line tells you when it is too strong. If an older version of the mod had already lost what such an item does in your save, you get the item back without its enchantment.
- **The Helgen opening.** Friends who ride at the same time sit in your wagon if there is room, with the face their race starts with and no name above them. In the keep and in the cave you don't see each other, but a line says where they are. Each of you plays the opening for yourself, and the menu says who is still inside.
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
- **Diplomatic Immunity.** On the carriage ride to the embassy, stay close to your friend until the scene is over. If they are far away, your controls should come back about a minute after their quest has gone on. We've seen that in The Black Star, not in this quest. If you join a friend in the middle of the embassy party, don't put gear into the bag that opens. If the last player in the embassy leaves the session before getting out, the quest can stay on the escape for the others. Go into the cave below the embassy by its outside entrance and come out again, and it goes on. We haven't played this way out.
- **Dragonslayer.** If you are still in the Hall of Valor when a friend goes on to the fight with Alduin, its doors lock behind them. The friend outside can press F8, or choose "Bring friends to me" in the mod's menu, and you are brought to them. We haven't played this one yet.
- **The peace council in High Hrothgar.** If the player who started the talks leaves, the talks can end there for the other one. Your controls come back after about two minutes. That can also happen when the other player leaves a question open for that long. To see the talks to their end, both stay.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves. Don't go into its pit through the exit door while you play alone, if a friend opened it in an earlier session. If you're stuck, join or host a session.
- When two players take or pickpocket the same thing at the same moment, both can keep it.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim can crash as it closes. We saw it with the character menu open, without this mod too, and once with a chest open, so close menus first. Once in our tests it also crashed as the test closed the game while a character was in the middle of an animation. We don't know the cause for certain.
- If you changed your own character's body with RaceMenu, Skyrim can crash as it closes, after everything is saved.
- **Tattoos and body paint** from other mods' packs, and pictures on hands, feet or face, haven't been tried on a friend yet.
- Other mods that change the world, the quests or the player are mostly untested. Looks from mods were not tried with outfits, hair or races made by others, or with other skeletons.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). On 1.5.97, 1.6.640 and 1.6.1170 only what is listed near the top was tried, and of what is new in 0.7.0 only the fix for dropped items, on 1.5.97. Quests, for example, were not, and the fix for the game's texture memory leak is not in use there. Every other version from 1.6.317 is experimental: the mod loads, but has not been tested there.
- **Two versions of the game in one session** have not been tried. It's best if everyone plays on the same one.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.
- After you load a save, the body of a friend's dead horse or summoned creature from before isn't there any more in your game.
- A plain copy of a special thing that an older version left in a friend's chest can stay there.
- **Enemies that are always the same person or creature**, not picked by level, can still drop dead at once when they come back. If the host's level setting is on "own", that goes for all enemies.

How it was tested: the automatic tests all pass. The new features were then played in one real game on 1.7.104, with scripted friends:

- *The wagon:* a scripted friend sat across from our player for the 66 seconds it rode, with a clear view ahead, and was gone when it got off. The lines for the keep and the cave came. After the opening our player met the friend in the shared world, and what the friend had done in a quest meanwhile was there. The keep and the cave themselves were skipped.
- *Your own enchantments:* the friend's game was told what our item does. Ours was whole after our player picked it up again, and after a save and a load. An item from the friend was made in our game with the same enchantment.
- *Pings:* the wheel was used with the mouse and with a controller. Our answer to a friend's ping and theirs to ours arrived.
- *Shouts:* our player went through a Greybeards' lesson with a friend's game moving the teacher, and hit Alduin with Dragonrend while a friend's game moved him. He could be hurt while it lasted and not before.
- *Scenes:* the Nightingales' oath came to its end with the friend leading it, with a friend whose game got no further, and with our game leading.
- *People in one place:* somebody our game had outside went into the house where a friend's game had them, and stayed there after a second try. In a save and at home afterwards they went on with their day.
- *People a quest makes vulnerable:* a friend's game made Ancano vulnerable and ours followed. When our player, as the host, went back to an older save, he was protected again there, and in a save made after it.
- *Dropped items on 1.5.97:* a dagger dropped in a session was in the save a script asked for, and lay in the world once after loading it.
- *Quests:* the two places opened from far away and stayed as the later story has them, Durnehviir's first word and Styrr's spell reached our player once, the lever opened the gate once, and our player stayed the same when a friend drank the blood.

The release candidate then ran for 30 minutes on 1.7.104, in one real game with scripted friends. Friends joined 97 times over, fought, travelled and left again, and six saves were loaded. Memory use stayed well within our limits, and the game closed cleanly. How the earlier features were tested is in the notes of [0.6.1](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.6.1), [0.6.0](https://github.com/Jolley71717/SkyrimCoop/releases/tag/v0.6.0) and the versions before them.

Not seen in a game yet: anything new in 0.7.0 with two real players; more than one friend in the wagon; an effect of a mod's on something you enchanted yourself; scenes with the group in two different rooms; and everything new in 0.7.0 on older versions of the game, except the fix for dropped items, which was tried on 1.5.97. No native speaker has read the translations.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach the bug report file (F1 > About > Write a bug report). Read it before you post it.

Files: `SkyrimCoop-0.7.0.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.7.0-nexus.zip` (the same without the server, for mod managers).
