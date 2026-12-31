# SkyrimCoop: install

**Alpha.** This is an early build for two players over Steam (the settings allow up to 4 by default; more than two is untested): it has bugs, and some things in the game are not shared yet. Back up your saves before you play with it. The release notes on the [releases page](https://github.com/Jolley71717/SkyrimCoop/releases) say what works and what is known not to; [docs/PLAN.md](https://github.com/Jolley71717/SkyrimCoop/blob/main/docs/PLAN.md) says what comes next.

Everyone in a session needs the same version of SkyrimCoop. Your other mods and your load order don't have to match. For mods that add items, armor, NPCs, quests or places, the same list is best: what comes from a mod your friend doesn't have is left out of their game. Mods that only change how your own game looks or sounds, such as textures or menus, are up to each player.

## What you need

- **The Elder Scrolls V: Skyrim Special Edition on Steam** (the Anniversary Edition is the same game with more content; only the Special Edition has been tested). Not the 2011 game ("Legendary Edition"), not Skyrim VR, not the GOG or Microsoft Store versions.
- Windows.
- **SKSE64**, the build made for your game version (2.3.1 for game 1.7.104, 2.2.6 for 1.6.1170, 2.2.3 for 1.6.640, 2.0.20 for 1.5.97), from [skse.silverlock.org](https://skse.silverlock.org/) or [its Nexus page](https://www.nexusmods.com/skyrimspecialedition/mods/30379). The game's version is in the properties of `SkyrimSE.exe`. Copy `skse64_loader.exe` and the `skse64_*.dll` next to `SkyrimSE.exe`, and the archive's `Data` folder into the game's `Data` folder.
- The **latest Microsoft Visual C++ v14 Redistributable (X64)**, from [Microsoft's own page](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist). Many PCs already have it.
- **Address Library for SKSE Plugins**, the file made for your game version, from [its page on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/32444?tab=files): "All in One (1.7.104.0)" for the current game, or the Special Edition file `version-1-5-97-0.bin` for game 1.5.97. For 1.6.1170 and 1.6.640 the file in `Data\SKSE\Plugins` is `versionlib-1-6-1170-0.bin` or `versionlib-1-6-640-0.bin`. Without it the plugin does not load, and its log says why.
- This mod: install the zip with a mod manager, or extract it into `Skyrim Special Edition\Data`.

The mod is made and tested on game version 1.7.104 (the current Steam version). The main features were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2, and one side in the civil war, the masks, house chests and horses in 0.6.0. Every other version from 1.6.317 is experimental: the mod loads, with a warning in the log, but nobody has tested it there. Older versions are not supported.

Always start the game with SKSE (`skse64_loader.exe`, or your mod manager's SKSE launcher).

## What the zip holds

| In the zip | What it is |
| --- | --- |
| `SKSE\Plugins\SkyrimCoop.dll` | the plugin |
| `SKSE\Plugins\SkyrimCoop.ini` | its settings (each one is explained in the file) |
| `SKSE\Plugins\SkyrimCoop\lang` | the mod's texts, one file per language |
| `SkyrimCoop\INSTALL.md` | this page |
| `SkyrimCoop\LICENSE` | the GPL-3.0 license |
| `SkyrimCoop\EXCEPTIONS` | the modding and linking exceptions that go with it |
| `SkyrimCoop\SkyrimCoopServer.exe` | the dedicated server (only in the zip from GitHub; a game does not need it) |

## Did it load?

Start the game through SKSE and get to the main menu, then open

`Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop.log`

It should begin like this:

```
SkyrimCoop 0.1.0 (protocol N)
Game version 1.7.104.0 (the tested one)
...
Config: host no, transport auto, port 7780, up to 4 players, password none, address none, log level info
...
Game data loaded (... plugins read)
Steam: the game's own Steam library has everything the mod needs
```

- No `SkyrimCoop.log` at all: SKSE did not load the plugin. `skse64.log` in the same folder names every plugin it tried and why one was refused (a missing Address Library file is the usual reason).
- `Steam: cannot be used yet: ...`: the line says what the mod did not find in the game's Steam library. That line is the most useful thing to send with a report right now.
- The logs of the last three launches are kept next to it (`SkyrimCoop.1.log` is the launch before this one).

## Settings

Press **F1** in the game or on the main menu. The menu hosts, invites, joins and leaves, and its Settings page has every setting; each row says what it does and when a change counts. Arrow keys and Enter, the mouse or a controller work in it. The game does not pause while the menu is open.

The settings are kept in `Data\SKSE\Plugins\SkyrimCoop.ini`. If you edit that file by hand, restart the game after.

- `iKeyMenu` (59): the key that opens the menu, by its number. The menu's "Menu key" row sets it by pressing the key. 0 is no key.

- `iChatKey` (21): the key that opens the text chat while you are in a session, by its number (21 is Y). Type a line and press Enter: everyone in the session sees it. The menu has the chat too, and a Players page to mute somebody. 0 is no key.
- `iPingKey` (47): the key that points out what you look at to your friends for ten seconds, by its number (47 is V). A tap says "look here", two quick taps "enemy here", and holding it opens a small wheel to choose from with the mouse or the right stick (let go to say it). A tap on your own ping takes it away, one on a friend's says that you are on your way. 0 is no key. `bShowPings` (true) and `bShowWaypoints` (true): whether you see what friends point out, and the marker each has put on their own map. `bShareWaypoint` (true): whether they see the marker you put on yours.

- `bRunInBackground` (true): while you are in a session, your game keeps running when you alt-tab, so friends still see you, and you can be hurt meanwhile. Playing alone, alt-tab pauses the game as before, and the game's own setting (`bAlwaysActive`) is left as you had it.

## Language

The mod's texts follow the language the game is set to (English, French, German, Italian, Spanish, Polish, Russian,
Japanese or Traditional Chinese). Set `sLanguage` in `SkyrimCoop.ini` to pick another: `en-gb` (English with UK
spelling), `es-mx` (Latin American Spanish), `pt-br` (Brazilian Portuguese), `uk` (Ukrainian) or `zh-cn` (Simplified
Chinese), which the game itself doesn't have. Steam shows your status to your friends in your language.

The texts are in `Data\SKSE\Plugins\SkyrimCoop\lang`, one file per language; each file's first line says whether it
is a first machine translation or has been checked against the game's own words. Those files are the mod's: every
update brings its own, so a change made in them is gone after the next update. To correct a language or add one, put
your texts in a file of your own beside the mod's log, `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop_lang_<code>.txt`
(for Russian, `SkyrimCoop_lang_ru.txt`; for a language the mod doesn't have, pick a short code and set `sLanguage` to
it): the same `key = text` lines, only the ones you change, keeping the `{placeholders}`. Your texts go over the mod's
and no update touches the file. Corrections are welcome on the mod's GitHub page.

## Removing the mod

Sail home before you remove it: if you followed a friend to Japhet's Folly (the quest "Rise in the East"), only the mod's menu takes you back from there.

## Reporting a problem

Use the bug form at <https://github.com/Jolley71717/SkyrimCoop/issues/new/choose> and attach the bug report file:

- In the game: press **F1** > **About** > **Write a bug report**. The mod writes `SkyrimCoop-report-<date>_<time>.txt` next to `SkyrimCoop.log` and says so on the screen. It holds the mod's logs, its crash and hang reports, a crash logger's newest crash log, `skse64.log`, the load order and the game's version, with your Windows user name, PC name, user folder, Steam names, Steam ids and IP addresses taken out. If Steam is off in the mod's settings, the crash logger's log is left out: it may hold your Steam name, which the mod doesn't know then. After a crash the mod writes one on its own at the next start, and after a freeze it saw, right away.
- If the game won't start: right-click `SkyrimCoop-report.ps1` (in the `SkyrimCoop` folder of the download) > **Run with PowerShell**. It writes the same file from what is on disk and shows it in Explorer. It can't know the Steam names your game saw, so look the file over for them, and it leaves a crash logger's log out for the same reason (the file says where it is). If Windows says the file is blocked, right-click it > Properties > tick Unblock > OK, and run it again.

The file is plain text: read it before you post it, and check anything else you attach.

## License

GPL-3.0-or-later with the modding and linking exceptions in the repository's `EXCEPTIONS` file. The source is at <https://github.com/Jolley71717/SkyrimCoop>.
