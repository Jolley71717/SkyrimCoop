# The menu

F1 (`iKeyMenu`) opens the mod's menu, in the game or on the main menu. It follows F4Multiplayer's: the same pages in the same order.

## What is in it

| Page | What it does |
| --- | --- |
| First page | Host a game, join a friend, join by address, settings. At the main menu: start a new game with friends (it hosts and opens the waiting room). In a session: bring friends to me (asks every other player to come, as the bring key does; not tried in a game yet), invite friends, stop hosting or leave, who is there, a friend's ping to the host, and what the ping key says by a tap, two taps, a hold and a tap on a friend's ping. While a lost session is tried again: stop trying. |
| Join a friend | The Steam friends who are hosting now. |
| Stop hosting | Asks first, only when friends are in the game. |
| Waiting room | A new game together ([DESIGN.md](DESIGN.md), "Start new with friends"): who is in it and who is ready; the host starts once every friend is ready, a friend says ready or not. A friend reaches it from the first page while it is open, and once it has started, at the main menu, to begin a new game of their own. |
| Chat | In a session: the last lines typed, and one to type. `iChatKey` (Y) opens this page alone, in the world only. |
| Players | In a session: the others. Each has a page: go to them (not into a jail, nor where there is no way out unless you are there too); mute them for yourself until the session ends or your own game restarts, or hear them again; ask for a duel where the host allows them; the host can also remove or ban them, each on a page that asks first, and lift a ban. |
| Settings | Every setting of `SkyrimCoop.ini` a player has a use for. |

A setting is written to the ini as it is changed; the rest of the file stays as it was. Each row says when a change counts: at once, from the next session, or after a restart. The two developer channel keys are the only ones left out.

Keys: arrows, Page Up and Down, Home, End, Enter, Esc or Tab to go back, F1 to close. Mouse: point, click, wheel, right button to go back. Controller: D-pad or left stick, A, B. Text is typed on a keyboard; Ctrl+V pastes.

A page's rows can change while it is open: a player leaves, a duel's ask runs out. The player stays on the row they were on, wherever it is then. If it is gone, they are on Back (on the first page the password after a wrong one, else Settings), never on the row that moved up, and Enter does nothing for half a second unless they move first. The mouse counts only where the same row was drawn for that half second, for a click and for pointing alike (`Model::Aimed`). On a page they have not touched yet, the player is on the row it would come up on now: the first friend, once Steam has said who plays. Enter waits the half second there too, and they are moved only onto a row named in `Model::TakesMark`. For half a second after a click or Enter brought another page, neither does anything on a row that ends something or sends somebody away (`Model::Ends`), nor on Let in: it may be the second press of two. On the pages that ask first, Back waits as well, or the question would only flash by. After a friend was picked to join, or a session began or ended and took a page along, that holds for every row of the first page.

On the chat page Enter sends the line, Up, Down, Page Up, Page Down and the wheel go through the older ones, and Esc closes. Opened by its key, the page closes once a line is sent; opened from the menu, it stays. A message box that comes up closes it, so that one Enter does not answer the box and send the line; what was typed is there the next time.

The game does not pause while the menu is open, because the other players' games go on. The player's own controls are held until it closes.

## How it is made

- `src/game/MenuRows.h`: one row for each setting. A new key in `Settings.h` needs a row there; a test fails until it has one.
- `src/game/MenuModel.h`: the pages, what a key or a click does, and where things are on the screen. No game in it, so `tests/MenuTests.cpp` walks through all of it.
- `src/game/Menu.cpp`: the game's side: a menu of the game's own UI, the input, the drawing, and carrying out what was chosen.
- `src/game/Canvas.h`: the boxes and the text, here and on the HUD (the chat's lines). Its text fields read no HTML.
- `src/game/MenuMovie.h`: the bytes of the movie file. Skyrim shows a menu only as a movie file, so the mod ships an empty one and draws on it. The build writes it as `Menu.swf` beside the DLL (`tools/menu-movie`); it goes in `Data\Interface\SkyrimCoop\`, and no compiled file is committed. Fallout 4's movie can't be used: it is ActionScript 3, and Skyrim's player runs ActionScript 2.
- The texts are in `src/TextEnglish.h` and `dist/lang`, in all 14 languages. The language list leaves out those the
  game's font has no letters for (Russian in an English game); `sLanguage` in the ini still takes them.

## On the rig

The developer command `menu` says what the menu shows (`open`, `page`, `focus`, `rows`), never a name, a password or an address. `menu open`, `menu close` and `menu press down select` work it without a keyboard. `titleWidth=0` means the game did not find the font, `movie=failed` that the movie did not load (the log says whether the file is there and whether the game's `bInvalidateOlderFiles` lets it in), `held=1` that the player's controls are held.

For pictures of texts, without what they tell having happened:

- `texts run <seconds> <what> [...]` shows one text after another as a message on the HUD, with a pause between; `texts say` the same with 6 seconds, `texts stop` ends it, `texts` says what is left. `<what>` is a text's key, a group (`notice.*`), `letters` (each letter and mark of the language that plain English has not) or `lang:<code>`, the language from there on. After the last one the player's own language is back; nothing is written to the ini. `draws=0` in the answer: the game's font has no letters for that language, so boxes say nothing about the text.
- `menu page lost` and `menu page opening` open the two pages whose text has more than three lines, with a session that isn't there; a notice's key after it shows that notice too. Nothing chosen there is done, until the menu closes. While a `texts` language lasts, they are in it.

## What has been checked

The unit tests cover the pages, the settings and the movie file. Seen in the game (on the rig, an English game): every page but the name and password boxes, the font, the arrow keys, Enter and Esc, typing a port, the mouse pointer, click, wheel and right button, the player held still while it is open, hosting, a friend joining through "Join a friend", and stopping. A page's text of more than three lines takes the notice's empty place, then smaller letters (`MenuModel::Layout::FitHead`); the pages that need it are the one of a player whose connection was lost while they wait for the host's answer, and the first page during the game's opening. Seen in the game (1.7.104) with a made-up session, in English and German, with and without a notice: every line and the notice whole. Not tried there yet: a typed name or password, Ctrl+V, a new menu key, the controller, the invitation, joining by address, the other pages in another language, and the chat and players pages.
