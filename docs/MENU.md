# The menu

F1 (`iKeyMenu`) opens the mod's menu, in the game or on the main menu. It follows F4Multiplayer's: the same pages in the same order.

## What is in it

| Page | What it does |
| --- | --- |
| First page | Host a game, join a friend, join by address, settings. At the main menu: start a new game with friends (it hosts and opens the waiting room). In a session: invite friends, stop hosting or leave, who is there, and a friend's ping to the host. |
| First page | Host a game, join a friend, join by address, settings. In a session: bring friends to me (asks every other player to come, as the bring key does; not tried in a game yet), invite friends, stop hosting or leave, who is there, and a friend's ping to the host. |
| Join a friend | The Steam friends who are hosting now. |
| Stop hosting | Asks first, only when friends are in the game. |
| Waiting room | A new game together ([DESIGN.md](DESIGN.md), "Start new with friends"): who is in it and who is ready; the host starts once every friend is ready, a friend says ready or not. A friend reaches it from the first page while it is open, and once it has started, at the main menu, to begin a new game of their own. |
| Settings | Every setting of `SkyrimCoop.ini` a player has a use for. |

A setting is written to the ini as it is changed; the rest of the file stays as it was. Each row says when a change counts: at once, from the next session, or after a restart. The two developer channel keys are the only ones left out.

Keys: arrows, Page Up and Down, Home, End, Enter, Esc or Tab to go back, F1 to close. Mouse: point, click, wheel, right button to go back. Controller: D-pad or left stick, A, B. Text is typed on a keyboard; Ctrl+V pastes.

The game does not pause while the menu is open, because the other players' games go on. The player's own controls are held until it closes.

## How it is made

- `src/game/MenuRows.h`: one row for each setting. A new key in `Settings.h` needs a row there; a test fails until it has one.
- `src/game/MenuModel.h`: the pages, what a key or a click does, and where things are on the screen. No game in it, so `tests/MenuTests.cpp` walks through all of it.
- `src/game/Menu.cpp`: the game's side: a menu of the game's own UI, the input, the drawing, and carrying out what was chosen.
- `src/game/MenuMovie.h`: the bytes of the movie file. Skyrim shows a menu only as a movie file, so the mod ships an empty one and draws on it. The build writes it as `Menu.swf` beside the DLL (`tools/menu-movie`); it goes in `Data\Interface\SkyrimCoop\`, and no compiled file is committed. Fallout 4's movie can't be used: it is ActionScript 3, and Skyrim's player runs ActionScript 2.
- The texts are in `src/TextEnglish.h` and `dist/lang`, in all 14 languages. The language list leaves out those the
  game's font has no letters for (Russian in an English game); `sLanguage` in the ini still takes them.

## On the rig

The developer command `menu` says what the menu shows (`open`, `page`, `focus`, `rows`), never a name, a password or an address. `menu open`, `menu close` and `menu press down select` work it without a keyboard. `titleWidth=0` means the game did not find the font, `movie=failed` that the movie file is missing, `held=1` that the player's controls are held.

## What has been checked

The unit tests cover the pages, the settings and the movie file. Seen in the game (on the rig, an English game): every page but the name and password boxes, the font, the arrow keys, Enter and Esc, typing a port, the mouse pointer, click, wheel and right button, the player held still while it is open, hosting, a friend joining through "Join a friend", and stopping. Not tried there yet: a typed name or password, Ctrl+V, a new menu key, the controller, the invitation, joining by address, and the menu in another language.
