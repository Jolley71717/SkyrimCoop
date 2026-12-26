# Daedric quests, Dawnguard and Dragonborn: what the game's files say

Every one of these quests' stages, scripts and aliases was read from the game's own files (`tools/questscan.ps1 -Dump`,
`-Items`, `-Setters`, `-Owed`), to see which work together by the rules in [DESIGN.md](DESIGN.md) and which do not. This is a
reading, not a play: **none of it was seen in a game**, unless DESIGN.md says so for the rule named. The lane `gifts` plays
the mended ones.

A stage's own fragment runs in every player's game, so what it gives, everyone gets. Three things broke that:

- **A. The gift is in a stage left out for a far friend.** Such a stage moves the player, so it is not made for one who is
  elsewhere, and its gift was lost. Now it is owed and given without the stage (DESIGN.md, "What a dropped stage still owes").
- **B. An object gives the thing.** An altar's or pedestal's script runs only for the player who used it, and the stage it sets
  spends the object for all. Now each player gets theirs (DESIGN.md, "Gifts of a quest's objects").
- **C. An object puts the thing in the world.** The same, but the thing is made to appear and must be taken. Now it appears in
  every player's world.

## Daedric quests

| Quest | What gives the artifact | Together |
|---|---|---|
| The Black Star (`DA01`) | stages 100 and 110: Azura's Star or the Black Star | every game's own; stages that go into the Star are made for friends who are near. A world of a friend's that had ended it the other way got the second star too: mended (other endings, below) |
| Boethiah's Calling (`DA02`) | the Ebony Mail lies on the champion's body, held by the quest | each player takes their own |
| A Daedra's Best Friend (`DA03`) | stage 200: the Masque. The Rueful Axe is a placed thing | worked; the axe is each player's own |
| Discerning the Transmundane (`DA04`) | the Oghma Infinium is a thing the quest holds; the scrolls are handed over where a later quest needs them | worked by "a story made to its end" |
| Ill Met by Moonlight (`DA05`) | stage 100: Savior's Hide; the Ring of Hircine is given in a talk | the same for all when the group takes one ending; both ends in one session are not (known limits, below), nor is a world that had ended it with the ring (other endings, below). Sinding's skin, given by his body with stage 65, was B: mended |
| The Cursed Tribe (`DA06`) | Volendrung appears on the altar with stage 200. The hammer laid there first, shown for two seconds, is a weapon of its own | C: mended; the hammer that is only shown is no gift |
| Pieces of the Past (`DA07`) | stage 100: Mehrunes' Razor. The altar only sets it; a script that would give one there too is on nothing in the game | worked |
| The Whispering Door (`DA08`) | the Ebony Blade is a placed thing | each player takes their own |
| The Break of Dawn (`DA09`) | stage 450: Dawnbreaker, then the player is taken into the sky | A: mended |
| The House of Horrors (`DA10`) | stage 140: the Mace of Molag Bal | worked; the quest can start again, so it is run as the host's |
| The Taste of Death (`DA11`) | stage 70: the Ring of Namira | worked |
| The Only Cure (`DA13`) | stage 81: Spellbreaker | worked |
| A Night to Remember (`DA14`) | stage 185: the Sanguine Rose | worked |
| The Mind of Madness (`DA15`) | stage 200 starts a small quest that swaps the quest's Wabbajack for the real one | A: a far friend kept the quest's own: mended. A near one kept both: mended |
| Waking Nightmare (`DA16`) | the pedestal gives the Skull of Corruption and sets stage 200 | B: mended |

## Dawnguard and Dragonborn

- The stages' own gifts (the Elder Scrolls handed over, the arrows and the blessing at the end of "Touching the Sky") are in
  every game. They worked.
- Auriel's Bow is given by an object at the end of "Touching the Sky", which empties the quest's hold on it: B, mended.
- The side, the vampires or the Dawnguard, is the group's: the first a player chooses. Who had chosen the other keeps the
  whole story to themselves (DESIGN.md, "One side for the group"; seen in a game for the civil war only).
- A friend who comes after the group finished "Touching the Sky", and never began it, gets no Auriel's Bow: a story finished
  without them keeps its gifts (DESIGN.md, "What a friend's stage never takes").
- What makes a player a vampire is never put on another (DESIGN.md, "What a friend's stage never takes").
- The Soul Cairn and Apocrypha are entered by each player on their own; the stages that carry a player there are made for
  friends who are near.
- Four stages that give the scrolls or the bow (`DLC1VQ06` 0, `DLC1VQ08` 0, `DLC1VQFVBooks` 0, and `MG08` 1 of the College) are
  jumps ahead for testing that nothing in the game sets. They owe nothing.

## Other endings

What the group chooses is every player's, as each stage is made in every game. A friend whose own world had made the choice
before keeps theirs, and gets nothing of the group's:

- A stage below the one their quest is at was passed another way, so neither what it gives nor the gift of an object with that
  stage is theirs: Mehrunes' Razor for who spared Silus (`DA07` 150), Sinding's skin for who kept the ring (`DA05` 105), the sap for who took
  the sapling (`T03` 75).
- A stage above it that ends the quest is not made in a world that ended it another way: no Black Star beside Azura's Star
  (`DA01` 100 and 110), no second reward of `DA07` 150 for who has the Razor.
- Two players who take the two endings within the same moment can each get both: left as it is.

## Others the same rule covers

Saarthal's amulet (`MG02`), the sap of the Eldergleam (`T03`), and the reward and token for Cicero (`DB06`, `DB07`).

## Known limits

- Ill Met by Moonlight can be ended both ways in the game: the ring from Hircine first (stage 105), then Sinding killed after
  all (61, 65, 100). Done so in one session, only the player who does it gets Sinding's skin and Savior's Hide: 105 is made for
  the friends, and a lower stage after a higher one is taken for a way their world went past. The rule stands, as it is what
  keeps a friend's own ending theirs, and one quest is no reason to run every quest's stages backwards.
- A gift said in the moment before the host loads a save is dropped with its stage: both are of the world the host has left.
- Two players who take the two endings within the same moment can each get both (above).
- An object that gave a player its thing through a friend's use gives a second to one who sold or stored the first and then
  uses it too, where the game still lets them.
- Perks and achievements in a stage left out for a far friend are not made up for.
- An artifact lost this way before this version is not given back: no save knows of it. Dawnbreaker and the Wabbajack are, at
  the next join, when the stage was left out.
- The Blade of Ysgramor laid on its statue is given back by a second use that sets no stage: it stays with whoever used it.
