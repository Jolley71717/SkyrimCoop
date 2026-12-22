<!-- DRAFT for 0.3.2, kept as fixes are merged. Not published. Before the rc: the headline, the pictures of what works with which version, and how it was tested. -->
## 0.3.2 (Alpha)

**SkyrimCoop 0.3.2 is a bug-fix release.**

Fixed in 0.3.2:

- **Dropped items indoors.** Taking what a friend dropped in an inn, a shop or someone's home is no theft any more. What really was stolen stays stolen.
- **Things lying in the world** (like a sword on a table) are shared: once one of you takes it, it's gone for the others too. Before, everyone could take it on game 1.7.104. Keys, books, quest items, and some set pieces such as weapons on a rack stay each player's own.
- **Dropped items in your saves.** Items you drop in a session and get back when you leave keep their number, improvements, enchantment and name in your saves.
- **Extra items.** Dropping something, picking it up and quickly dropping it again no longer creates extra items.
- **Travelling riders.** Skyrim itself could crash when an NPC was told to travel just as they got on or off a horse, with or without this mod. The mod now prevents that.

Known issues:

- A friend who is a werewolf or a vampire lord can't be seen by the others until they change back.
- **Joining a group that is further on.** If your friends have already finished a quest that you never started, it stays unstarted for you; you catch up once it starts in your own game. A quest you had already started catches up right away.
- **Elder Scrolls.** In the main story (the scroll in Blackreach) and in Dawnguard (the one in the Soul Cairn), only the player who takes the scroll has it. If your friend took it, or had already finished that part when you joined, you may not be able to get one of your own, and that story can stop for you if you later play on without them. To avoid it, stay with the friend who has the scroll and be beside them when they read it, in Alduin's Bane (main story) and in Unseen Visions (Dawnguard). We expect this from reading the game's data and haven't seen it in a game. The fix is planned.
- If you put something into a chest just as a friend empties it, and the game saves at that same moment, the item can be gone, or there twice, if you then restart the game and load that save.
- While your connection is gone, nothing you do is shared: quest progress, things you take and chests you change in that time stay in your own world, and something you drop can end up there twice. Something you pick up while your game is getting back into the session isn't told to the others either: a friend can still take it too, and then there are two. If the host plays 0.3.0 by a direct address and stops hosting, your game keeps trying to get back in for up to 5 minutes. You can stop that in the mod's menu.
- **Sitting, sleeping, leaning and working at crafting stations** aren't reliable yet: in the other game your friend or an NPC may stand beside the seat, or stand up again.
- If someone doesn't answer when you talk to them while they sit down or get up, press again. The game itself does that.
- Kill moves and other paired animations often don't play in the other game.
- A swimming friend can jump a little to one side for a moment. Now and then a diving friend's body looks level instead of pointing down.
- Hinged traps, falling rocks and breakaway floors are meant to be shared too, but haven't been tried in the game.
- In the Dawnguard quest Chasing Echoes, when one player lets Serana trap part of their soul, the other player can get the curse too, with less health, magicka and stamina.
- A quest that sends you to a random place, if both of you already have it when you join, can point at a different place for each of you.
- A quest step another player does can take gold or items from you, when that step takes them from the player.
- In a few story scenes that take your controls away (in Diplomatic Immunity and The Black Star), stay close to your friend until the scene is over. If your controls don't come back, load a save from before the scene. Those in Waking Nightmare and Alduin's Bane should end by themselves now, but that hasn't been tried in the game.
- If you've started Speaking With Silence but not finished it, finish it before you join a friend who's already past it. Otherwise you may be left without controls; loading a save from before you joined gets you out.
- In the Creation A Dying Wish, don't go into the pit through its exit door after a friend has opened it. From reading the quest's data, we expect that you'd find no way out again; we haven't seen it happen in a game. If it does, load a save from before you went in.
- **Dropped items and saving.** A dropped item nobody picks up can be missing from later saves. Before you save or quit, pick it up or put it in a chest. (0.3.0 has this too. The fix comes in a later version, because it changes what a save holds.)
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

How it was tested: (to be written with the rc)
