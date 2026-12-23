# Roadmap and features

What SkyrimCoop does today, what is coming next, and what is wanted after that. Every line that isn't released yet links to its issue: vote with a thumbs up there, or add what matters to you. The [tracker](https://jolley71717.github.io/SkyrimCoop/) shows how far along each one is. There are no dates.

## In the newest version (0.3.3)

This is an alpha: these are in the released version and still have bugs. The [release notes](https://github.com/Jolley71717/SkyrimCoop/releases) say how each version was tested, what has not been seen in a game yet, and the known issues.

| Feature | What it gives you |
|---|---|
| Steam invites and the menu | Host, invite and join from a menu in the game (F1). No server, no open ports, 14 languages |
| Join late, leave, come back | A friend can come and go at any time |
| Movement | Friends walk, run, sprint, strafe, sneak and jump the way the game itself does it |
| Riding | Friends show on their horse |
| Combat | Melee, bows, spells and shouts show and count in both games |
| Going down | You go down instead of dying, and a friend can help you up |
| NPCs and creatures | They move, fight and die the same in both games |
| Quests without a leader | Whoever does a step moves the quest on for everyone |
| Quest rewards | A reward from a conversation goes to every player |
| Conversations | Your friend sees and hears your talk with an NPC, with subtitles |
| Doors, levers and gates | Opened by one, open for all |
| Dropped items and loot from bodies | Drop something for a friend; what one takes is taken |
| Time and weather | The host's day and sky are everyone's |
| Map and compass | Discovered places are shared, and friends show on the map and compass |
| Fast travel and carriages | When a friend travels, you are offered to go along |
| Swimming (new in 0.3.0) | Friends swim on the surface and under water |
| Traps and dragon claw doors (new in 0.3.0) | A trap one player sets off goes off for everyone, and a claw door one opens is open for all |
| Chests and other containers (new in 0.3.0) | What one player takes out or puts in is so for everyone |
| Healing a friend (new in 0.3.0) | Heal Other and Healing Hands heal your friend |
| Weather spells (new in 0.3.0) | Clear Skies, Storm Call and the like change everyone's sky |
| Failed quests (new in 0.3.0) | A quest that fails for one fails for everyone |
| Vampires (new in 0.3.1) | A friend who is or becomes a vampire is visible, with their own face |
| War paint and make-up (new in 0.3.1) | A friend's face shows what its owner sees |
| Graphics memory (new in 0.3.1) | Skyrim 1.7's own leak is fixed, based on DwemerEngineer's fix ([docs/TEXTURE-LEAK.md](TEXTURE-LEAK.md)) |
| Things lying in the world (new in 0.3.2) | Once one of you takes the sword from the table, it is gone for the others too |
| Kill moves (new in 0.3.3) | A friend's kill move plays in your game too, and its victim dies once. Tried on 1.7.104 with bots as the friends, not yet with two people. One on a friend's own character isn't shown yet |
| Dropped items in your saves (new in 0.3.3) | An item you drop in a session is no longer lost or doubled when you save, load or leave: it comes back where it lay, or in your pack if that place is gone. If a friend picks it up after you saved and you load that save outside the session, you each have one. Tried on 1.7.104 with a bot as the friend. Saves from older versions aren't repaired |
| The pit in A Dying Wish (new in 0.3.3) | If a friend had opened its exit door and you went in that way, you can walk out again by that door while you are in a session. Tried on 1.7.104 with a bot as the friend |
| Quitting in a fight (new in 0.3.3) | The most common crash when you quit in a fight, with the enemy under your crosshair, is fixed. Quitting during a session in a fight can still crash Skyrim as it closes. Tried on 1.7.104 |

## Next

| Feature | Issue |
|---|---|
| Start a new game together | [#137](https://github.com/Jolley71717/SkyrimCoop/issues/137) |
| XP catch-up for a friend who is behind | [#138](https://github.com/Jolley71717/SkyrimCoop/issues/138) |
| Quest catch-up for a friend who joins later | [#139](https://github.com/Jolley71717/SkyrimCoop/issues/139) |
| Sitting, sleeping and working at crafting stations | [#83](https://github.com/Jolley71717/SkyrimCoop/issues/83) |
| More Skyrim versions tested | [#152](https://github.com/Jolley71717/SkyrimCoop/issues/152) |

## Written for the version after, not yet tested in a game

| Feature | Issue |
|---|---|
| A bug report file from the menu, and after a crash or a hang | |
| A page that compares the players' mods | |
| The host can remove or ban a player | [#171](https://github.com/Jolley71717/SkyrimCoop/issues/171) |
| Host rules: friendly fire, time to be helped up, difficulty | [#149](https://github.com/Jolley71717/SkyrimCoop/issues/149) |

## Wanted after that, in no fixed order

| Feature | Issue |
|---|---|
| Teleport to a friend | [#140](https://github.com/Jolley71717/SkyrimCoop/issues/140) |
| Pings and shared map waypoints (written, not run in a game yet: [DESIGN.md](DESIGN.md#pings-and-shared-waypoints)) | [#141](https://github.com/Jolley71717/SkyrimCoop/issues/141) |
| Text chat (written, not run in a game yet: [DESIGN.md](DESIGN.md#text-chat)) | [#142](https://github.com/Jolley71717/SkyrimCoop/issues/142) |
| Voice chat | [#143](https://github.com/Jolley71717/SkyrimCoop/issues/143) |
| Werewolf and vampire lord forms shown to friends | [#144](https://github.com/Jolley71717/SkyrimCoop/issues/144) |
| Followers that stay with their player | [#145](https://github.com/Jolley71717/SkyrimCoop/issues/145) |
| Sleep and wait together | [#146](https://github.com/Jolley71717/SkyrimCoop/issues/146) |
| Shared combat skill XP (host setting) | [#147](https://github.com/Jolley71717/SkyrimCoop/issues/147) |
| Player homes, shared or your own (host setting) | [#148](https://github.com/Jolley71717/SkyrimCoop/issues/148) |
| Duels (friendly fire is written, above) | [#149](https://github.com/Jolley71717/SkyrimCoop/issues/149) |
| Wabbajack and other effects that change a target | [#150](https://github.com/Jolley71717/SkyrimCoop/issues/150) |
| Crime and bounty | [#151](https://github.com/Jolley71717/SkyrimCoop/issues/151) |
| Kill moves on a friend's character | [#99](https://github.com/Jolley71717/SkyrimCoop/issues/99) |
| Three and more players | [#153](https://github.com/Jolley71717/SkyrimCoop/issues/153) |
| Dawnguard and Dragonborn stories together | [#155](https://github.com/Jolley71717/SkyrimCoop/issues/155) |
| Guild questlines together | [#156](https://github.com/Jolley71717/SkyrimCoop/issues/156) |
| Daedric quests and artifacts | [#157](https://github.com/Jolley71717/SkyrimCoop/issues/157) |
| The Civil War as a group | [#158](https://github.com/Jolley71717/SkyrimCoop/issues/158) |
| Misc quests shared | [#159](https://github.com/Jolley71717/SkyrimCoop/issues/159) |
| Scenes written for one player | [#160](https://github.com/Jolley71717/SkyrimCoop/issues/160) |
| Areas that start something when you walk in | [#161](https://github.com/Jolley71717/SkyrimCoop/issues/161) |
| Riding dragons (Dragonborn) | [#162](https://github.com/Jolley71717/SkyrimCoop/issues/162) |
| Leveled enemies when friends are at different levels | [#163](https://github.com/Jolley71717/SkyrimCoop/issues/163) |
| Leveled NPCs look the same | [#164](https://github.com/Jolley71717/SkyrimCoop/issues/164) |
| Calm, fear, paralysis and other mind spells in both games | [#165](https://github.com/Jolley71717/SkyrimCoop/issues/165) |
| Sneaking and sneak attacks with two players | [#166](https://github.com/Jolley71717/SkyrimCoop/issues/166) |
| Glow of enchanted weapons and armor on friends | [#167](https://github.com/Jolley71717/SkyrimCoop/issues/167) |
| RaceMenu body changes and overlays on friends | [#168](https://github.com/Jolley71717/SkyrimCoop/issues/168) |
| Places that reset | [#169](https://github.com/Jolley71717/SkyrimCoop/issues/169) |
| The host loads an older save, or crashes | [#170](https://github.com/Jolley71717/SkyrimCoop/issues/170) |
| Approve who joins (written, not tested in a game yet) | [#171](https://github.com/Jolley71717/SkyrimCoop/issues/171) |
| Anniversary Edition content tested | [#172](https://github.com/Jolley71717/SkyrimCoop/issues/172) |
| Linux and the Steam Deck | [#173](https://github.com/Jolley71717/SkyrimCoop/issues/173) |

## Skyrim versions

| Version | Newest version (0.3.3) |
|---|---|
| 1.7.104, the current Steam version | made and tested on this version |
| 1.6.317 to 1.7.103, such as 1.6.640 and 1.6.1170 | experimental |
| 1.5.97, the last Special Edition version | experimental |
| Skyrim VR, the 2011 game, GOG and Microsoft Store | no |

Experimental: the mod loads, but the whole mod has not been tested there, so expect more bugs. Testing those versions comes later ([#152](https://github.com/Jolley71717/SkyrimCoop/issues/152)).

Your idea isn't here? [Propose it](https://github.com/Jolley71717/SkyrimCoop/issues/new?template=idea.yml).
