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
| The Black Star (`DA01`) | stages 100 and 110: Azura's Star or the Black Star | worked: every game's own; stages that go into the Star are made for friends who are near |
| Boethiah's Calling (`DA02`) | the Ebony Mail lies on the champion's body, held by the quest | each player takes their own |
| A Daedra's Best Friend (`DA03`) | stage 200: the Masque. The Rueful Axe is a placed thing | worked; the axe is each player's own |
| Discerning the Transmundane (`DA04`) | the Oghma Infinium is a thing the quest holds; the scrolls are handed over where a later quest needs them | worked by "a story made to its end" |
| Ill Met by Moonlight (`DA05`) | stage 100: Savior's Hide; the Ring of Hircine is given in a talk | worked. Sinding's skin, given by his body with stage 65, was B: mended |
| The Cursed Tribe (`DA06`) | Volendrung appears on the altar with stage 200 | C: mended |
| Pieces of the Past (`DA07`) | the altar gives Mehrunes' Razor and sets stage 100 | B: mended |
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
- The side, the vampires or the Dawnguard, is the session's, as every exclusive choice is.
- What makes a player a vampire is never put on another (DESIGN.md, "What a friend's stage never takes").
- The Soul Cairn and Apocrypha are entered by each player on their own; the stages that carry a player there are made for
  friends who are near.
- Four stages that give the scrolls or the bow (`DLC1VQ06` 0, `DLC1VQ08` 0, `DLC1VQFVBooks` 0, and `MG08` 1 of the College) are
  jumps ahead for testing that nothing in the game sets. They owe nothing.

## Others the same rule covers

Saarthal's amulet (`MG02`), the sap of the Eldergleam (`T03`), and the reward and token for Cicero (`DB06`, `DB07`).

## Known limits

- Perks and achievements in a stage left out for a far friend are not made up for.
- An artifact lost this way before this version is not given back: no save knows of it. Dawnbreaker and the Wabbajack are, at
  the next join, when the stage was left out.
- The Blade of Ysgramor laid on its statue is given back by a second use that sets no stage: it stays with whoever used it.
