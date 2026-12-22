# The game's texture leak

Skyrim Special Edition 1.7.104 loses graphics memory each time you travel far, with or without SkyrimCoop. SkyrimCoop
fixes that while it is loaded.

**The fix is DwemerEngineer's**, from [GOG and 1.7 Memory Leak Fix](https://www.nexusmods.com/skyrimspecialedition/mods/169302)
([source](https://github.com/DwemerEngineer/GOG-Leak-Fix), GNU General Public License 3.0). SkyrimCoop is under the same
license, and its replacement function (`src/game/TextureRelease.cpp`) follows theirs. The checks around it are ours.

## The fault

When the last user of a texture lets go of it, the game's texture destroy (1.7.104: +100F190, ID 77322) releases the view,
the texture and a second slot, and then all three again. The game holds one reference to each, so the second release is one
too many. In 1.5.97 the same function (+D6EC70, ID 75527) releases each once.

Measured in 1.7.104 on one PC (RTX 5080) before the fix was written, three trips: the graphics memory in use went from
1678 to 3972 MB the game's way, from 1644 to 1691 MB without the second release, and from 1632 to 1673 MB with
DwemerEngineer's plugin. How much is lost depends on what the trips load: the three of the test (below) lose 738 MB.
In 2636 of 2637 textures the first release was the last reference.

A double release can also crash instead of leaking. A test game without the fix crashed at +100F207, the last of the
second set of releases, which called into an object that was gone.

## The fix

The replacement counts a user down as the game does. At the last one it releases each object once and frees the record.

- **It can't release twice.** There is one release for each object in the record, and no second one under any condition. If
  something else still holds a reference, that one is left to its holder.
- **Only the last user frees.** The count is taken down in one step, as in the game's own code, so two threads letting go at
  once can't both be the last.

## When it is off

Each of these leaves the game's code alone, and `SkyrimCoop.log` says which (the line begins with `Textures:`):

| Case | Developer command `textures` |
|---|---|
| `bFixTextureLeak = false` in `SkyrimCoop.ini` | `fix=off` |
| Any game version but 1.7.104 | `fix=othergame` |
| DwemerEngineer's plugin is loaded: theirs does the work | `fix=theirs` |
| It is loaded, but the function is still the game's own: nobody fixes the leak, and the log warns | `fix=theirsidle` |
| The function is not byte for byte the game's: another mod changed it | `fix=othercode` |
| Another mod changed the function after ours: ours runs only if that mod calls on | `fix=takenover` |

DwemerEngineer's page also names 1.7.99 and GOG's 1.6.1179. We have not read those, so ours does nothing there: use their plugin.

The look at the function comes after every plugin is loaded, so what a plugin changes as it loads is seen in any load order.
A change made after that look is noticed once the game's data is loaded, and by the command.

## The test

`tools\fastlane\fastlane.ps1 textures` makes the trips alone and with three friends and reads the card's memory before and
after. It must fail with the switch off and no other fix installed. Not tested: AMD and Intel graphics cards.

Seen in the game (1.7.104, without the other plugin): with the switch off the three trips added 738 MB, and the lane failed.
With the fix on they added 131 MB, and the four trips with three friends about took 103 MB off; the lane passed.
