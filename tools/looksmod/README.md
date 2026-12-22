# The test clothes

`SCLooks.esp` is an outfit in 18 pieces and two hairs of ours, for tests of what other mods add to a character's looks
(docs/DESIGN.md, "Players") that need no one's mod. It is built from this folder and is not part of a release: nothing here is
packaged. It names races of `Skyrim.esm` by id and holds none of the game's meshes or textures: the pieces are boxes around
a bone, each of one colour.

```
tools\looksmod\build.ps1      # into build\looksmod: SCLooks.esp, meshes\sclooks and textures\sclooks
```

To use it, copy what it built into the game's `Data`, add the line `*SCLooks.esp` to `Plugins.txt`, and take both out again
afterwards. Never save with it. `tools\fastlane\looksmod.lane` plays it.

| Piece | What it is for |
|---|---|
| slot 32 | 3,750 points and a slider of its own, `SCLooksWide` (`BODYTRI`) |
| slot 33, 37 | hands and feet; the feet's carries a heel's height (`HH_OFFSET` 6) |
| slots 44 to 49 and 52 to 60 | one each, all worn at once; 56 lies over the others and is seen through |
| `SCLooksHairM`, `SCLooksHairF` | hair of 14,406 points |
| `textures\sclooks\mark.dds`, `skin.dds` | a picture for the skin, and another skin |
