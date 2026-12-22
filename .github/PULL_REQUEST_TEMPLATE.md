<!-- Thanks. Read CONTRIBUTING.md once if you have not; the short version is below. -->

## What this changes

<!-- What a player or the maintainer sees differently, and why. Link the issue if there is one. -->

## How it was tested

<!-- Tick what applies and say what you saw. "Not tested" is an acceptable answer, just say it. -->

- [ ] Unit tests pass (`xmake build -y SkyrimCoopTests`, then run `build\windows\x64\releasedbg\SkyrimCoopTests.exe`)
- [ ] New or changed tests cover the change, and each was seen failing (on the old code or a planted fault):
- [ ] Two-game test (host and joiner, say which transport and what you did):
- [ ] Not tested in a game

## Engine work

<!-- Only for changes to src/game. CONTRIBUTING.md, "Engine work". -->

- [ ] Each engine call and state change cites the engine's `+RVA` and ID, read in the game's own code
- [ ] Each direct write (a state bit, a flag, a graph event, a placement) goes through the engine's own function, or carries `// engine-direct: <why>, +RVA`
- [ ] Each hold, retry or nudge names the upstream cause it covers
- [ ] How F4Multiplayer handles the same engine path:

## Protocol

- [ ] This does not change what goes over the wire
- [ ] This changes the wire protocol (a message layout, a message type, or what a side expects) and bumps `Protocol::VERSION` in `common/Protocol.h`

## Personal data

- [ ] No personal data in the diff or this description: no Steam names or ids, Windows user names, machine names, emails, absolute paths with a user name, or pasted logs
