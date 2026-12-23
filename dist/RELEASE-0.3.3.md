## 0.3.3 (Alpha)

**SkyrimCoop 0.3.3 is a bug-fix release: you see each other's kill moves, items you drop stay in your saves, and the most common crash when you quit in a fight is fixed.**

This is an early test version. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

**0.3.3 plays together with 0.3.0, 0.3.1 and 0.3.2**, so you don't all have to update on the same day. Each fix works fully only when everyone in the session has 0.3.3. It can't play with 0.2.0.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), the latest Microsoft Visual C++ v14 Redistributable (X64; many PCs already have it), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over 0.3.2, 0.3.1 or 0.3.0. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

Fixed in 0.3.3:

- **Kill moves.** A friend's kill move now plays in your game too, whether you're in the fight or standing beside it, and its victim dies once. We tested it with test players, and in two real games: two players, two kill moves each, and each move played to its end on the other screen.
- **Dropped items and saving.** Items you drop in a session are no longer lost or doubled by saving. Before, an item saved while you stood beside it was missing when you loaded alone, and one saved from far away was there twice when you loaded in the session. They come back where they lay, or in your pack if that place is gone, and they no longer show up a second time when you come back from far away.
- **A load you answer with "No".** If the game asks about missing mods and you answer "No", the items you dropped in the session stay as they were. Quest rewards on their way to a friend are kept as well.
- **You can get out of the pit in A Dying Wish.** If a friend had opened its exit door and you went in that way, an invisible wall kept you from getting back to the door. It's gone for you now, also if you had saved in there: load that save in a session. The player doing the quest still has the wall until their own quest takes it away.
- **Riders who go out of range.** When an NPC on a horse, or one sitting down, goes out of range, the session no longer keeps them there. A friend who joined later could be told of a ride that was over.
- **Quitting in a fight.** The most common crash when you quit in a fight is fixed. Skyrim with SKSE could crash as you quit while an enemy you're fighting was under your crosshair, with or without this mod.

Known issues:

- Quitting during a session in a fight can still crash Skyrim as it closes.
- Quitting while a kill move is playing, or while someone is getting on a horse nearby, can crash Skyrim. For the kill move that happens with or without the mod. Let it end first.
- A kill move on a friend's own character isn't shown yet. Other paired animations may still not play in the other game.
- The victim of a friend's kill move may stand up for about half a second before they fall.
- An NPC who is somewhere else in your friend's game, a follower far from home for example, may not be seen by that friend, and a kill move on them doesn't show there either.
- A dead body can lie in a different place or pose in your friend's game, mostly when it carries certain weapons.
- **Dropped items in your saves.** If a friend picks up what you dropped after you saved, and you load that save outside the session, you each have one. An item already missing or doubled in a save from 0.3.2 or older stays that way. If the place where your dropped item lay can't be used, your save keeps the item in SkyrimCoop's own data. Load that save without the mod, or with an older version, and that item is missing.
- When a quest kills a character the game protected until then, they can stay alive in your friend's game, and your quest can wait for their death.
- **Whose kill it was.** If you kill someone a friend hit a moment before, their game can count it as their kill, or their murder. And if you load a save in which someone you killed in the session is still alive, they die again and your murder count can go up again.
- A friend's new summon, horse or creature sometimes isn't shown, or is mistaken for one that is gone.
- A friend who is a werewolf or a vampire lord can't be seen by the others until they change back.
- **Joining a group that is further on.** If your friends have already finished a quest that you never started, it stays unstarted for you; you catch up once it starts in your own game. A quest you had already started catches up right away.
- **Elder Scrolls.** In the main story (the scroll in Blackreach) and in Dawnguard (the one in the Soul Cairn), only the player who takes the scroll has it. If your friend took it, or had already finished that part when you joined, you may not be able to get one of your own, and that story can stop for you if you later play on without them. To avoid it, stay with the friend who has the scroll and be beside them when they read it, in Alduin's Bane (main story) and in Unseen Visions (Dawnguard). We expect this from reading the game's data and haven't seen it in a game. The fix is planned.
- If you put something into a chest just as a friend empties it, and the game saves at that same moment, the item can be gone, or there twice, if you then restart the game and load that save.
- While your connection is gone, nothing you do is shared: quest progress, things you take and chests you change in that time stay in your own world, and something you drop can end up there twice. Something you pick up while your game is getting back into the session isn't told to the others either: a friend can still take it too, and then there are two. If the host plays 0.3.0 by a direct address and stops hosting, your game keeps trying to get back in for up to 5 minutes. You can stop that in the mod's menu.
- An item you drop while your connection is gone can lie only in your own world after you're back. Pick it up and drop it again, and your friends see it.
- **Sitting, sleeping, leaning and working at crafting stations** aren't reliable yet: in the other game your friend or an NPC may stand beside the seat, or stand up again.
- If someone doesn't answer when you talk to them while they sit down or get up, press again. The game itself does that.
- A swimming friend can jump a little to one side for a moment. Now and then a diving friend's body looks level instead of pointing down.
- When a quest itself kills someone while two of you stand there (Nurelion's death in The White Phial, for example), the game may take one of you for the murderer: people nearby may attack you, or you may get a bounty. We expect this from reading the code and haven't seen it in that quest. Loading a save from before the scene undoes it.
- Hinged traps, falling rocks and breakaway floors are meant to be shared too, but haven't been tried in the game.
- In the Dawnguard quest Chasing Echoes, when one player lets Serana trap part of their soul, the other player can get the curse too, with less health, magicka and stamina.
- A quest that sends you to a random place, if both of you already have it when you join, can point at a different place for each of you.
- A quest step another player does can take gold or items from you, when that step takes them from the player.
- In a few story scenes that take your controls away (in Diplomatic Immunity and The Black Star), stay close to your friend until the scene is over. If your controls don't come back, load a save from before the scene. Those in Waking Nightmare and Alduin's Bane should end by themselves now, but that hasn't been tried in the game.
- If you've started Speaking With Silence but not finished it, finish it before you join a friend who's already past it. Otherwise you may be left without controls; loading a save from before you joined gets you out.
- In A Dying Wish, don't go into the pit through its exit door while you play alone, if a friend opened it in an earlier session. The wall is taken away only while you're in a session. If you're stuck, join or host one.
- **Things lying in the world.** If two of you take the same thing at the same moment, each of you has one.
- When two players pickpocket the same item at the same moment, both can keep it.
- Healing a friend gives you no Restoration experience.
- The Respite perk's stamina reaches a healed friend only if you both have the perk.
- A weather spell that sets the weather already showing isn't shared.
- If you cut the Helgen opening short (with the console or an alternate start), its own weather can stay in your game. The game itself can crash if you jump to another place with the console right after that.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. If they come back, a second horse can stand where theirs is and hurt them or the horse. Get off before you leave.
- Closing the window in the middle of a loading screen can still crash the game. Let the loading end first.
- Skyrim itself can crash as it closes if you quit with the character menu open. We saw it without this mod too. Close that menu first.
- Sneaking up to a friend's character shows a "Pickpocket" prompt that does nothing, and a friend's character lying down shows "Search".
- Trigger areas (an ambush or scene that starts when someone walks into a spot) answer only the player in that game. Sharing them is off by default (`bShareTriggers = false`) until it's tested.
- Misc quests (the small favours tab) aren't shared, and neither are most quests from Creation Club content.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves.
- At the peace council in High Hrothgar, stay until the talks are over. If the player who started them leaves the session early, the other can be left without controls. Loading a save from before the council, outside the session, gets you out.
- Up to 8 players can join (4 by default; change it in the menu), but only two real copies of the game together have been tested. If you play with three or more, tell us how it goes.
- Other mods that change the world, the quests or the player are untested. Start with a vanilla game. The Anniversary Edition's extra content is untested too.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it was tested: on one PC, mostly with simulated friends. Two real games, one of them in a virtual PC, also played together on this version's first candidate, whose kill move code is the same. They joined by a direct address, saw each other walk, and saw each other's kill moves: one kind, a dagger backstab, started by the test. 0.3.3 is 0.3.2 with the fixes above. Each was seen in a real game on Skyrim 1.7.104, except the quest rewards and the riders who go out of range, which only unit tests check. Kill moves were played with scripted friends, by a friend and by our own player, and some the game picked by itself. The checks for dropped items, saving and the load answered with "No" passed, and the ones run on 0.3.2 as well failed there. Quitting with a fighting enemy under the crosshair crashed 0.3.2 three times out of three, and didn't crash with the fix in nine tries, all outside a session. Inside a session five of six such quits were clean, and one crashed in the game's own sound shutdown. The kill move checks, the check for a load answered with "No" and the quits inside a session were run on the finished code, before the fix for riders, which changes only how the session keeps rides and seats. The longer checks for dropped items in saves ran just before the last two fixes were added, and the pit was checked when its fix was made. The finished release candidate then ran for 30 minutes with scripted friends, 129 of whom came and went. They rode, swam, fought, traveled, talked, dropped and took items, went down, lost their connection and left in the middle of loads, while our game saved and loaded. Every check passed, and the one quit at the end, with friends in the session, was clean. The first candidate's run had stopped on the fault with riders. The tests ran in English only. The unit tests pass. This release is made from the files of its release candidate, unchanged, so its log says `rc2`.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach `SkyrimCoop.log` from `Documents\My Games\Skyrim Special Edition\SKSE`. The log leaves out player names, Steam ids and addresses; check anything else you attach.

Files: `SkyrimCoop-0.3.3.zip` (with the dedicated server, which a normal game does not need) and `SkyrimCoop-0.3.3-nexus.zip` (the same without the server, for mod managers).
