## 0.3.0-rc3 (Alpha, release candidate)

**SkyrimCoop 0.3.0 lets you swim, loot chests, set off traps, open claw doors and heal each other together, and it fixes your friend's face and saving with friends around.**

This is a release candidate, an early test build. It has bugs and can crash. Back up your saves before you play with it, and do not use your only save.

Everyone in a session needs this same version of the mod. **0.3.0 can't play with 0.2.0**: everyone must update.

It is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions are experimental.

What you need: SKSE64 (2.3.1 for game 1.7.104), Address Library for SKSE Plugins (All in One), and this zip. The steps are in `SkyrimCoop\INSTALL.md` inside the zip. Updating: install it over 0.2.0. If you changed settings in `SkyrimCoop.ini`, keep a copy first, because the zip brings its own.

How to play: press **F1**, in the game or on the main menu, to open the mod's menu. Host a game there, invite a friend, or join a friend who is hosting.

New in 0.3.0:

- **Swimming.** Your friend's character swims in your game: on the surface, under water, and in and out at the shore.
- **Moving around.** Jumps, falls, sneaking, sprinting and walking on slopes are now done by the game itself, from start to landing.
- **Chests and other containers.** What one player takes out or puts in is so for everyone. Books stay each player's own.
- **Traps.** A tripwire, a bear trap or a magic trap that one player sets off goes off for everyone.
- **Dragon claw doors.** When one player turns the rings and opens the door with the claw, it is open for everyone.
- **Healing a friend.** Heal Other and Healing Hands now heal your friend.
- **Weather spells.** Clear Skies, Storm Call and the like change the sky for everyone.
- **Pickpocketing.** What one player steals from a living person's pockets is gone in the other game too.
- **Failed quests.** A quest that fails for one player fails for everyone.

Better in 0.3.0:

- **Your friend's face.** A friend's character gets its own skin tone instead of a dark face, and keeps it after a save and a load.
- **Saving with friends around.** Your friends' characters stay where they are when you save, instead of vanishing for a moment.
- **Staggers, knockdowns and paralysis** look the way the game itself does them, and your friend gets up again as a player does.
- **Conversations.** Your friend hears each line of your talk with an NPC once, in order and with the right words, also after joining again in the middle of it.
- **Looting.** You can search the body of a creature or person your friend's game spawned, and its loot is shared.
- **No "Talk" prompt on your friend.** Looking at a friend's character no longer offers to talk to it.
- **Quests far away.** When a friend does a quest step far from you, you still learn the word of power it teaches and get the next quest it starts.
- **Controls after a quest scene.** If a scene leaves you without controls because a friend's game was further on in the quest, you get them back after about half a minute. After the farewell in Sovngarde it takes about two minutes, if your friend was far away when it ended.
- **New horses and summons.** After a horse or a summon of yours had died, a new one could drop dead the moment it appeared. It lives now.
- **Dropped items.** When you drop several things one after another, your friend now sees them all. Before, some stayed only in your own game.
- **What stays yours.** When a quest takes everything you carry and gives it back, a friend doing the same quest no longer mixes your things with theirs. A friend cured of vampirism no longer cures you.
- **Sync rules checked by machine.** That found ten rare cases where two games could disagree, such as a hit counted twice. All ten are fixed and have tests of their own; they came from the checking, not from play.

Known issues:

- **Sitting, sleeping, leaning and working at crafting stations** aren't reliable yet: in the other game your friend or an NPC may stand beside the seat, or stand up again.
- Kill moves and other paired animations often don't play in the other game.
- A swimming friend can jump a little to one side for a moment.
- Hinged traps, falling rocks and breakaway floors are meant to be shared too, but haven't been tried in the game.
- In the Dawnguard quest Chasing Echoes, when one player lets Serana trap part of their soul, the other player can get the curse too, with less health, magicka and stamina.
- A quest step another player does can take gold or items from you, when that step takes them from the player.
- In a few story scenes that take your controls away (in Diplomatic Immunity and The Black Star), stay close to your friend until the scene is over. If your controls don't come back, load a save from before the scene. Those in Waking Nightmare and Alduin's Bane should end by themselves now, but that hasn't been tried in the game.
- If you've started Speaking With Silence but not finished it, finish it before you join a friend who's already past it. Otherwise you may be left without controls; loading a save from before you joined gets you out.
- In the Creation A Dying Wish, don't go into the pit through its exit door after a friend has opened it: you may find no way out again. If that happens, load a save from before you went in.
- **Dropped items and saving.** Something you drop while playing together and nobody picks up can be missing from later saves, or come back as a single plain one, without its enchantment or improvements. Before you save or quit, pick it up or put it in a chest. (0.2.0 has this too; the fix comes next.)
- **Dropped items indoors.** In an inn, a shop or someone's home, taking what a friend dropped can count as stealing, and the people there may turn on you. Hand things over outdoors instead. The fix comes next.
- **Loading an older save in the middle of a session** doesn't undo what you took from chests and bodies since that save: those things can be gone from the chest and from your bags. Save after a good haul. Quest items, keys, books and gear with improvements or enchantments of your own aren't affected.
- **Things lying in the world** (like a sword on a table) aren't shared yet on game 1.7.104: one player can take a thing, and it still lies there for the other, who can take it too. Plants you harvest, chests, bodies and what you drop yourselves are shared.
- When two players pickpocket the same item at the same moment, both can keep it.
- Healing a friend gives you no Restoration experience.
- The Respite perk's stamina reaches a healed friend only if you both have the perk.
- A weather spell that sets the weather already showing isn't shared.
- If you cut the Helgen opening short (with the console or an alternate start), its own weather can stay in your game.
- If a friend leaves while riding a horse made by a mod or the console, that horse stays in your game. If they come back, a second horse can stand where theirs is and hurt them or the horse. Get off before you leave.
- A friend who becomes a vampire can't be seen by the others until they are cured. The same goes for a friend in werewolf or vampire lord form.
- War paint and make-up on a friend's face don't show in your game. The face has only its skin tone.
- Skyrim 1.7 itself loses graphics memory: each long trip leaves some of it used until you quit the game, with or without this mod. We recommend the free mod [GOG and 1.7 Memory Leak Fix](https://www.nexusmods.com/skyrimspecialedition/mods/169302) by DwemerEngineer, which stopped it in our test on one PC, alone and with SkyrimCoop.
- Sneaking up to a friend's character shows a "Pickpocket" prompt that does nothing, and a friend's character lying down shows "Search".
- Trigger areas (an ambush or scene that starts when someone walks into a spot) answer only the player in that game. Sharing them is off by default (`bShareTriggers = false`) until it's tested.
- Misc quests (the small favours tab) aren't shared, and neither are most quests from Creation Club content.
- The Creation "A Dying Wish" isn't shared: each player plays it for themselves.
- At the peace council in High Hrothgar, stay until the talks are over. If the player who started them leaves the session early, the other can be left without controls. Loading a save from before the council, outside the session, gets you out.
- Up to 8 players can join (4 by default; change it in the menu), but only two real players together have been tested. If you play with three or more, tell us how it goes.
- Other mods that change the world, the quests or the player are untested. Start with a vanilla game. The Anniversary Edition's extra content is untested too.
- The mod is made and tested on Skyrim Special Edition 1.7.104 (the current Steam version). Older versions (1.5.97, and 1.6.317 and later) are experimental: they load, but the whole mod has not been tested there.
- Skyrim VR and the GOG and Microsoft Store versions are not supported.

How it is being tested: swimming, jumping, slopes, claw doors, chests, healing, weather spells, knockdowns, failed quests and conversations were checked one by one, on builds leading up to this one, in one game with a scripted friend. Planned before this candidate becomes the release: one full scripted round between two PCs, each running Skyrim 1.7.104 with its own Steam account, on a build leading up to this one, and a 30 minute soak of this candidate itself (one game, scripted friends who join, leave, ride, fight and travel). The tests run in English only. The unit tests pass. The candidate before this one, rc2, was not published: its soak failed, once for the horse that died as it appeared, which is fixed here, once for a conversation that did not start, whose cause is still open, and once for the weather, where the test itself was wrong.

Reporting a problem: use the bug form at https://github.com/Jolley71717/SkyrimCoop/issues/new/choose and attach `SkyrimCoop.log` from `Documents\My Games\Skyrim Special Edition\SKSE`. The log leaves out player names, Steam ids and addresses; check anything else you attach.

Files: `SkyrimCoop-0.3.0-rc3.zip`, laid out like the game's `Data` folder.
