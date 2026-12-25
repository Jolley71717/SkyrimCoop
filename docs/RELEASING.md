# Releasing

This page describes how a release is made, with the tools in the repository. They come from the sister project, [F4Multiplayer](https://github.com/Jolley71717/F4Multiplayer), where every release is made this way.

The rule the whole page serves: **what was tested is what ships.** A version is first a release candidate; exactly that candidate's files are played for 30 minutes by one game with scripted friends; if it holds, the release is made from those same files without building anything again.

## Before the rig exists

Until phase 1 of [PLAN.md](PLAN.md) has two games talking, nothing can be gated or soaked. If a build is put on GitHub at all before then, it is a pre-release whose notes begin by saying it was not tested in a game, and it is never promoted to a release and never goes to Nexus Mods.

## Release candidates

A version is first published as a GitHub pre-release tagged `vX.Y.Z-rcN`. In this order:

1. Write `dist/RELEASE-X.Y.Z-rcN.md` and commit it, through a pull request like any change: the candidate's commit carries its notes. For a new version's first candidate, `set_version` in `xmake.lua` is bumped to X.Y.Z in the same commit.
2. Package that commit on GitHub with the Package workflow (`.github/workflows/package.yml`, owner only, run from `main`):

   ```
   gh workflow run package.yml -f ref=<commit> -f label=rcN
   ```

   The ref must be on `main`. On a Windows machine of GitHub's, with no build cache, it runs `tools/package.ps1 -Label rcN` on that commit: builds every target, runs the unit tests and stops if one fails, checks that nothing in the zip names the machine or its user, and produces an artifact named `SkyrimCoop-X.Y.Z-rcN-<commit>`. Put its files where the other tools expect them:

   ```
   gh run download <run id> -n SkyrimCoop-X.Y.Z-rcN-<commit> -D dist/out
   ```

   `dist/out/` then holds:
   - `SkyrimCoop-X.Y.Z-rcN.zip`, laid out like the game's `Data` folder;
   - `SkyrimCoop-X.Y.Z-rcN.manifest.txt`: the version, the commit, the SHA-256 of the zip and of the DLL, and the pinned dependencies;
   - `symbols/SkyrimCoop-X.Y.Z-rcN-<commit>.pdb`, for reading crash logs from exactly this build. It never goes on a release (it is full of build paths), and it is needed long after the artifact has expired: keep it.

   `-f trial=true` packages with any label and uncommitted notes, to try the workflow out; such a build calls itself `<commit>-dirty` and cannot be promoted.

   `tools\package.ps1 -Label rcN` on a development PC does the same and is the fallback. It refuses uncommitted changes to tracked files, untracked source files that would be compiled in, notes that are not committed, and notes in `dist/` for a newer version (that means `set_version` was not bumped).

   The plugin's log then says `SkyrimCoop build rcN <commit>` near its top: that is how a log names the build it came from.
3. Tag the commit the manifest names: `git tag vX.Y.Z-rcN <commit>`, and push the tag. The tag follows the artifact, not the other way round.
4. Publish the candidate:

   ```
   gh release create vX.Y.Z-rcN dist/out/SkyrimCoop-X.Y.Z-rcN.zip --prerelease --title X.Y.Z-rcN --notes-file dist/RELEASE-X.Y.Z-rcN.md
   ```

## The gate

Before a candidate is promoted:

1. The unit tests pass (packaging runs them).
2. What changed since the last release has been tested, each thing by its size:
   - code nobody touched: no test;
   - a small change: one test;
   - something new: one test in the real game;
   - code that can lose items, harm a save, crash the game or leave a player stuck: proven once.

   [TESTING.md](TESTING.md) has the whole table: which test for which change.

   A check that passed is not repeated on a later build, unless the code it covers has changed since. More than this, or less, only with the maintainer's yes.
3. No new crash during those tests.
4. No plugin log from these sessions holds a name, an account id or an address: the same scan the git hooks run over commits, run over the logs.

A check the rig could not make (a machine that did not start, clocks that could not be lined up) is a fault of the rig, not a pass and not a failure of the mod: the rig is put right and the check is made again. Two rig faults in a row stop the run until the cause is found.

The scripts that do this do not exist for Skyrim yet ([PORTING.md](PORTING.md), "Tools").

The certainty comes from the unit tests and the TLA+ models, not from the gate. A fault that the gate, a lane or the soak finds is a missing unit test or a missing model rule: the fix comes with the one that would have caught it, seen failing on the old code. Where neither can hold the fault (it lies in the game itself), the pull request says why, and a lane checks it.

## The soak

After the gate, the same candidate's zip, installed as a player installs it, is soaked for 30 minutes by `tools/fastlane/soak.ps1`: one real game, a local server and up to seven scripted friends.
 Every action is shown to have taken effect; 30 idle minutes prove nothing. A long run does not notice everything: a thing that silently stops working (hits that no longer count) needs a check that asserts it, and that check belongs in the loop.

```
tools\fastlane\soak.ps1 -Candidate dist\out\SkyrimCoop-X.Y.Z-rcN.manifest.txt
```

The soak of a candidate is the one test that is played with Steam on (`bSteam = true`, `bHost = false`), as players run it. The game hosts nothing and is in no lobby, or it is closed at once and the soak is not judged; achievements are kept from the user's account ([FASTLANE.md](FASTLANE.md)).

It replaces a 90-minute run. Time alone finds little; what goes wrong over hours goes wrong because something was done often: a copy left behind each time a friend leaves, a little memory at each load. So the soak does those things as often as it can, in a shuffled order from a seed it prints (`-Seed N` runs the same order again):

- friends join, leave, come back, all at once and one by one, in the saddle, in a chair, swimming, in a fight, down, while the game loads, with their spawns out, and with no goodbye at all; the game itself leaves the session and joins again;
- the storm, which once crashed a candidate: friends leave while the player is in the inn, and all come and go at once as the player steps out; it is part of every release's soak. Any `STALE ENTRY` line, a `staleLeft` above 0, or a copy given to the game to free that never was, fails the soak;
- arrows of all friends that stick at the same moment, which crashed another candidate: the summary's line `arrows at once` says how many stuck and how many met another;
- the player goes in and out of the inn, fast travels, saves and loads (with a friend in the saddle too), goes down and is helped up, moves doors, gold, chests and drops, talks, and fights;
- friends' arrows, weather and downs come in while all that goes on.

An action counts only when the game's own state, its log or the server shows it happened. One that never took effect fails the soak, so a thing that silently stops working is seen. After each cycle everyone leaves, and everything of theirs must be gone from the game's and the server's counters within 30 s. Memory, handles, frame time, save size and the server's memory are then compared from one such moment to the next: they may not keep growing (what the game asks for at each load may, as it does without a session, but no faster). A crash, a hang, an error in the plugin's log or a frame over the limit ends the run at once. The limits, and where each comes from, are in `tools/fastlane/soak-rules.ps1`; how to run and read it is in [FASTLANE.md](FASTLANE.md).

What it does not cover, and what the gate on two real games is for: a second real game's side of things (what the host's world does to a friend's, NPCs handed over between two games, quests), Steam's own network, real key presses, and long play in many places of the world. Growth slower than its limits, or a fault that needs more than 30 minutes or a much older save, can still get past it. A longer run (`-Minutes 90`) is the same soak with more cycles, and only with the maintainer's yes.

With `-Candidate` it runs only on the candidate's own DLL, and a full pass writes the verdict file, `dist/out/soak-verdict.txt`:

```
commit=<the candidate's commit, at least 7 characters>
dll_sha256=<the SHA-256 of the DLL that ran, as in the candidate's manifest>
verdict=PASS
```

Any failure is fixed on `main`, and a new candidate (`rcN+1`) starts again from step 1. A candidate is never patched.

A bug that crashes the game, harms a save or leaves a player stuck is never shipped as a known issue (S0 in [PLAN.md](PLAN.md)).

## Which number to raise, and the soak of each release

- A change to the wire protocol (`Protocol::VERSION` in `common/Protocol.h`) or to the session file's layout is always
  a **minor** (or major) version. Players join each other only when their major.minor is the same, so a patch release
  (`X.Y.Z` with Z above 0) must never change either: if `main` holds such a change, the next release is X.Y.0, and a
  fix that can't wait goes out from a short-lived branch off the last tag. The release bumps `set_version` in
  `xmake.lua`.
- **Every release gets one soak**, a patch release (fixes only, the same protocol and session layout as the release
  before it) as much as a minor or major one: one run of about 30 minutes with real actions, on the candidate's own
  files. It is not repeated once it has passed. A longer run, a second one or none at all only with the maintainer's
  yes.

## Promotion

When a candidate has passed the gate and the soak:

1. Write `dist/RELEASE-X.Y.Z.md`, the release's notes, and send them to the maintainer before anything is published.
2. Run:

   ```
   tools\promote.ps1 -Rc vX.Y.Z-rcN
   ```

   It builds nothing. It checks that the candidate's zip is the one its manifest describes, that the tag points at the manifest's commit, that the candidate was not packaged from uncommitted changes, and that the soak verdict names the same commit and the same DLL with `verdict=PASS`. Then it writes, from the candidate's own files:
   - `SkyrimCoop-X.Y.Z.zip`, the full package with the dedicated server;
   - `SkyrimCoop-X.Y.Z-nexus.zip`, the same without `SkyrimCoopServer.exe`;
   - a manifest and a copy of the `.pdb` under the release's name.

   The release's plugin log still says `build rcN <commit>`: the release is the candidate, byte for byte.
3. It prints the commands that publish. Both zips go on the GitHub release:

   ```
   git tag vX.Y.Z <commit>
   git push origin vX.Y.Z
   gh release create vX.Y.Z "<zip>" "<nexus zip>" --title X.Y.Z --notes-file dist/RELEASE-X.Y.Z.md
   ```

## Release notes

- They go to the maintainer before anything is published.
- They are for players: what changed for someone playing, what to do when updating, what is known not to work. No issue-tracker ids, no internal tooling, no names of people.
- One line per paragraph or bullet, no hard wraps: GitHub and phones show a wrapped line as a break.
- They say how the build was tested, in plain words. They never imply a game test that did not happen.
- A change to the protocol means players on different versions cannot join each other: the notes say so at the top. A patch release (the last number) never changes the protocol or what a save holds.

## Nexus Mods

The mod's page is page number 200124.

The upload API only adds a new version to a file that already exists; it cannot create a page's first file. That first file was uploaded once, by hand, on the page's Manage files screen (2026-11-24, a placeholder 0.0.1 while the page was unpublished); its file id and the mod's API id, read from the file's "Advanced" view, are `NEXUS_FILE_ID` and `NEXUS_MOD_ID` at the top of `.github/workflows/nexus-upload.yml`, and the repository secret `NEXUSMODS_API_KEY` is set. From then on, every release whose candidate passed its soak goes to Nexus as well as GitHub, only through the workflow, never by hand in a browser:

```
gh workflow run nexus-upload.yml -f tag=vX.Y.Z
```

`-f check_only=true` checks the zip and the key and uploads nothing. With no tag (`gh workflow run nexus-upload.yml -f check_only=true`) it checks only that Nexus accepts the key, and works before any release or id exists. The workflow takes the Nexus zip from the GitHub release and the changelog from `dist/NEXUS-X.Y.Z.txt` on `main`, or at the tag when `main` lacks it, one line per entry. It refuses to run until the page's two ids are filled in at the top of `.github/workflows/nexus-upload.yml` and the repository secret it names is set; the maintainer does both. Nobody else reads, asks for or handles that secret.

The Nexus zip never holds `SkyrimCoopServer.exe`. In the sister project, uploads that held the dedicated server were held back for a manual virus review, and the first one without it passed the scan on its own. Players who want the dedicated server take the full zip from GitHub.

## Hotfixes

Releases are made from `main`, which is kept in a state that could ship. Only when `main` holds work that has not soaked and a fix cannot wait, a short-lived branch `hotfix/X.Y.Z` is made from the last release's tag, the fix goes there by pull request, the candidate is packaged from it, and the branch is merged back and deleted after the release. (`package.yml` takes commits on `main`; a hotfix candidate is packaged with `tools\package.ps1` on a PC.)

## After a release

- Keep `dist/out/symbols/` for every released build.
- Put `main`'s build back on both rig machines.
- Close what the release fixed, wherever it was reported, with the version that holds the fix.
