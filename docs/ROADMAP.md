# Roadmap and features

What SkyrimCoop does today, what is coming next, and what is wanted after that. Every line that isn't released yet links to its issue: vote with a thumbs up there, or add what matters to you. The [tracker](https://jolley71717.github.io/SkyrimCoop/) shows how far along each one is. There are no dates.

## In the newest version (0.11.1)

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
| Dropped items and loot from bodies | Drop something for a friend; what one takes is taken. Since 0.11.1 also the one-of-a-kind things you found in the world |
| Give a friend something by hand | Press the use key on a friend and put what they shall have in the window that opens. Tried on 1.7.104 with a scripted friend |
| Choose who can use a chest (new in 0.11.0) | Everyone, the friends you choose or only you, for any shared chest or other container. In the menu under Settings, for the one you opened last. Tried on 1.7.104 with a scripted friend |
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
| Start a new game together (new in 0.4.0) | From the main menu, friends meet in a waiting room and begin at the same moment. Each of you plays the Helgen opening in your own game. Since 0.7.0 friends who ride at the same time sit in your wagon, and a line says when they are in the keep and in the cave. Tried on 1.7.104 with a scripted friend |
| Quest catch-up (new in 0.4.0) | A friend who joins later catches up with the quests the group has done |
| The world as it is, for a late friend (new in 0.4.0) | Doors, levers and bridges you have used are moved for them too |
| Catch-up XP (new in 0.4.0) | A player below the average level earns more from using skills until they catch up. The host sets how much |
| Shared combat XP (new in 0.4.0) | What one player's combat skills earn is given in part to the others too. The host sets how much; it is off by default. Tried on 1.7.104 with a scripted friend |
| Letting players in (new in 0.4.0) | The host can be asked before anyone joins, can remove or ban a player, and can change the password in the menu |
| Followers (new in 0.4.0) | A follower belongs to the player who hired them and goes along in every game |
| Crime (new in 0.4.0) | A bounty is its own player's alone; friends hear of it |
| Random dragons (new in 0.4.0) | One comes for the whole group, not one for each of you |
| The same enemies (new in 0.4.0) | Everyone meets the same enemies, at a level the host chooses |
| Small favours and quests from mods (new in 0.4.0) | Shared when they can be |
| Things that start when you walk in (new in 0.4.0) | An ambush or scene starts once for the whole group |
| Magic on NPCs (new in 0.4.0) | Calm, fear, fury, paralysis and the Wabbajack show in every game |
| Werewolves and vampire lords (new in 0.4.0) | Friends see them |
| Looks from RaceMenu (new in 0.4.0) | Body sliders and sculpted faces show on your character in a friend's game, if you both have the same mods. Tattoos and body paint too, since 0.4.2 |
| Sleeping and waiting (new in 0.4.0) | The hours pass once everyone has agreed |
| Text chat, pings, map markers (new in 0.4.0) | Y to write, V to point, and each other's marker on the map. Since 0.4.3 a ping says "look here", "enemy here" or "going here", and pings show on the compass. Since 0.7.0 you choose a ping from a wheel and answer a friend's with "on my way". Tried on 1.7.104 with a scripted friend |
| A friend above or below you (new in 0.4.3) | A small arrow next to their marker on the compass |
| Bring friends to me (new in 0.4.0) | F8 asks every free friend to come to you |
| Friendly fire, duels and one difficulty (new in 0.4.0) | Rules the host sets |
| Dead bodies in the same place (new in 0.4.2) | A body that lies far from where your friend's lies is moved there while you aren't looking, with what it carried. Tried on 1.7.104 with a scripted friend |
| Go to a friend (new in 0.5.0) | From a friend's page in the menu. It says why when it isn't possible. Tried on 1.7.104 with a scripted friend |
| Another try when everyone is down (new in 0.5.0) | The whole group starts again at the last safe spot, without loading a save. The host can turn it off. Tried on 1.7.104 with scripted friends |
| Sneaking as two (new in 0.5.0) | Enemies notice each of you by your own skill, noise and light. Tried on 1.7.104 with a scripted friend |
| The dead you raise (new in 0.5.0) | They stand up and fight in every game. Tried on 1.7.104 with a scripted friend |
| Your special things in shared chests (new in 0.5.0, shared since 0.9.0) | What you improved, enchanted, renamed or brewed is there for your friends too, and comes back to you if a friend closes their house to you. Tried on 1.7.104 with a scripted friend |
| Enemies that come back (new in 0.5.0) | When a place fills again, its enemies are alive for everyone. Tried on 1.7.104 with scripted friends |
| One side for the group (new in 0.6.0) | In the civil war, Dawnguard and Thirsk, the first choice counts for the whole group. Who had sworn to the other side keeps that story to themselves. The host can turn it off. Tried on 1.7.104 with scripted friends, in Dawnguard and at Thirsk not with the game's own scenes yet |
| Your house, your chests (new in 0.6.0) | You choose who may use the chests in your houses: everyone, the friends you pick, or only you. Your things in a friend's closed house come back to you. Tried on 1.7.104 with a scripted friend |
| Your own horse (new in 0.6.0) | Your horse stays yours. A friend can borrow it, and it is back with you once they get off or leave. Tried both ways on 1.7.104 with a scripted friend |
| The dragon priest masks (new in 0.6.0) | A mask on its altar in Labyrinthian lies there for the whole group, and each player gets their own Konahrik. Tried on 1.7.104 with a scripted friend |
| Dragon fights with two players (mended in 0.6.1) | One player's game no longer freezes when archers aim at a dragon that a friend's game runs |
| Friends' creatures are no enemies (new in 0.6.1) | Your game no longer takes a friend's summoned creatures, raised dead and followers for enemies. You and your companions leave them alone, real enemies can fight them, and whoever they strike can fight back. Seen in one real game on each of 1.5.97, 1.6.640, 1.6.1170 and 1.7.104, with a scripted friend |
| Give away what you enchanted yourself (new in 0.7.0) | Drop a weapon or armor you enchanted, and a friend can pick it up with your enchantment. Tried on 1.7.104 with a scripted friend |
| Scenes and shouts in quests (mended in 0.7.0) | One game leads a quest's scene and the others follow it, so it no longer waits for good, and a quest hears your shout at somebody a friend's game moves. Tried on 1.7.104 with a scripted friend in the Nightingales' oath, a Greybeards' lesson and the fight with Alduin |
| Nobody left behind in the big quests (mended in 0.7.1) | At the embassy, in the Hall of Valor, the Emperor's Tower and other places you are no longer shut in when a friend goes on without you. The gear you put away for the embassy comes back, you can follow a friend to Japhet's Folly, and everybody in the fight with Miraak gets the dragon souls. Tried on 1.7.104 with a scripted friend |
| Follow a friend to Miraak and Skuldafn (new in 0.8.0) | When a friend lands there on a dragon, you are asked whether you want to go too, and you find the way home. Tried on 1.7.104 with a scripted friend |
| Friends on foot in Helgen Keep (new in 0.8.0) | You see each other in the keep, each with your own face, while you both play the opening for yourselves. Tried on 1.7.104 with a scripted friend |
| Boss fights for the group (mended in 0.8.0) | Bosses hear a friend's blows, and one game leads their jumps and doubles. Harkon was played in two real games, Karstaag, the three Gauldur brothers, Mercer and Haknir with a scripted friend, on 1.7.104 |
| Shared cubes and gems (new in 0.8.0) | A cube on a pedestal in Nchardak or the gem in the Forgotten Vale counts for everyone, and each player's own comes back. In 0.8.1 a sealed door a friend opens lets you through too. Tried on 1.7.104 with scripted friends |
| Quests that got stuck (mended in 0.8.3) | Telrav goes on to his camp at Nilheim with some of its guards dead, the way into the Soul Cairn stays open, and nobody stays locked in at Kilkreath or in Harkon's hall. Tried on 1.7.104 |
| After your friend through a locked door (new in 0.8.4) | When a quest locks the Emperor's Tower in Solitude or the abandoned house in Markarth behind your friend, you get in by using the door. Tried on 1.7.104 with a scripted friend |
| Bend Will near a friend (mended in 0.8.4) | The person you win over is on your side, also when a friend's game was moving them. Tried on 1.7.104 with a scripted friend |
| No freeze over a pile of bodies (new in 0.8.5) | Skyrim itself can stop for good when many bodies lie in one spot. Now it goes on. Not on 1.5.97. Tried on 1.7.104 |
| Beyond Death and The Gardener of Men (mended in 0.8.5) | The barrier to the Boneyard comes down for everyone and Durnehviir stays alive after he comes back. A friend who is far away is left out of the talk with Hermaeus Mora, and the village scene goes on after Storn's death. Tried on 1.7.104 with a scripted friend |
| Talking while a fight is on (mended in 0.8.6) | The talk no longer closes as soon as it opens. Tried on 1.7.104 with a bot as the friend |
| The Eye of Magnus and the end of the Thieves Guild (mended in 0.8.6) | The barrier at the College comes down for everyone and the Eye answers everyone's staff. Nobody is shut in the flooded hall, everyone gets the Nightingale armor once, and the oath goes on. Tried on 1.7.104 with a bot as the friend |
| Home from a Black Book (mended in 0.8.7) | The book takes you home after you joined a friend in there and left or saved, also when you play alone. Saves that are already stuck come right when you load them. Tried on 1.7.104 with a scripted friend |
| Loot in chests you are not near (mended in 0.8.8) | What a friend puts in or takes out while you are somewhere else waits until you get there, also in your save. What an older version left out does not come back. Tried on 1.7.104 with a scripted friend |
| Free from the cart (mended in 0.8.10) | A save loaded during the cart ride of a new game puts you where you saved, not back at the cart. Skyrim does that by itself, also without the mod. Tried on 1.7.104, alone |
| Careful saving and loading (new in 0.8.10) | If one part of the mod fails, the others still do their work, and a line on the screen tells you when a save may lack something. Tried on 1.7.104 with scripted friends |
| A bug report file (new in 0.4.0) | From the menu, and after a crash or a hang, with names, Steam ids and addresses taken out |

## Next

| Feature | Issue |
|---|---|
| Sitting, sleeping and working at crafting stations | [#83](https://github.com/Jolley71717/SkyrimCoop/issues/83) |
| More Skyrim versions tested | [#152](https://github.com/Jolley71717/SkyrimCoop/issues/152) |

## Wanted after that, in no fixed order

| Feature | Issue |
|---|---|
| Voice chat | [#143](https://github.com/Jolley71717/SkyrimCoop/issues/143) |
| Player homes: display shelves, weapon racks and mannequins too (chests are in since 0.6.0) | [#148](https://github.com/Jolley71717/SkyrimCoop/issues/148) |
| Kill moves on a friend's character | [#99](https://github.com/Jolley71717/SkyrimCoop/issues/99) |
| Three and more players | [#153](https://github.com/Jolley71717/SkyrimCoop/issues/153) |
| Dawnguard and Dragonborn stories together | [#155](https://github.com/Jolley71717/SkyrimCoop/issues/155) |
| Guild questlines together | [#156](https://github.com/Jolley71717/SkyrimCoop/issues/156) |
| Daedric quests and artifacts | [#157](https://github.com/Jolley71717/SkyrimCoop/issues/157) |
| The Civil War as a group: the battles together (one side for the group is in since 0.6.0) | [#158](https://github.com/Jolley71717/SkyrimCoop/issues/158) |
| Scenes written for one player | [#160](https://github.com/Jolley71717/SkyrimCoop/issues/160) |
| Riding dragons (Dragonborn) | [#162](https://github.com/Jolley71717/SkyrimCoop/issues/162) |
| Leveled NPCs look the same | [#164](https://github.com/Jolley71717/SkyrimCoop/issues/164) |
| Glow of enchanted weapons and armor on friends | [#167](https://github.com/Jolley71717/SkyrimCoop/issues/167) |
| Places that reset | [#169](https://github.com/Jolley71717/SkyrimCoop/issues/169) |
| The host loads an older save, or crashes | [#170](https://github.com/Jolley71717/SkyrimCoop/issues/170) |
| Anniversary Edition content tested | [#172](https://github.com/Jolley71717/SkyrimCoop/issues/172) |
| Linux and the Steam Deck | [#173](https://github.com/Jolley71717/SkyrimCoop/issues/173) |

## Skyrim versions

| Version | Newest version (0.11.1) |
|---|---|
| 1.7.104, the current Steam version | made and tested on this version |
| 1.6.1170 | main features tried |
| 1.6.640 | main features tried |
| 1.5.97, the last Special Edition version | main features tried |
| the others from 1.6.317 to 1.7.103 | experimental |
| Skyrim VR, the 2011 game, GOG and Microsoft Store | no |

Main features tried: joining, movement, weather, chests, kill moves, riding and shared XP passed our tests there in one real game with scripted friends, in 0.5.2, and one side in the civil war, the masks, house chests and horses in 0.6.0. The rest has not been tested on that version, nor have two versions in one session. Experimental: the mod loads, but has not been tested there, so expect more bugs. Tell us how it goes ([#152](https://github.com/Jolley71717/SkyrimCoop/issues/152)).

Your idea isn't here? [Propose it](https://github.com/Jolley71717/SkyrimCoop/issues/new?template=idea.yml).
