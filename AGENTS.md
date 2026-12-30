# Agent Instructions

## Project rules (every agent, every tool)

These are the maintainer's standing wishes. They hold for Claude Code, Codex, cloud sessions, API harnesses and
subagents alike, and a task brief can narrow them but never loosen them. When a task seems to need breaking one, stop
and ask.

### Where the project is

- SkyrimCoop runs in two games on the rig, and releases have shipped (docs/ROADMAP.md says what is in the newest). Many
  features are still written but not yet seen in a game: docs/DESIGN.md marks each one "not tested in a game yet"
  until its rig step passes. Never write, in a commit, a pull request, a doc or a report, that something works in the
  game unless it was seen there; "unit tests only" and "not tested in a game" are the honest answers when they are
  true.
- It is the sister project of [F4Multiplayer](https://github.com/Jolley71717/F4Multiplayer), by the same maintainer,
  under the same license. Its code may be carried over (docs/PORTING.md says what has been and what has not).

### Changes and merges

- Work on a branch, open a pull request against `main`, never push to `main` directly. A PR that is reviewed (below)
  and tested may be merged without asking the maintainer: keep things moving. Releases still follow the rc-and-soak
  rule below.
- Every PR gets a code review at its current head before it merges: a PR comment starting "Code review at <sha>" and
  the `reviewed` label. New commits remove the label (`.github/workflows/review-label.yml`); review again. What the
  review must say is under "Review" below. A PR folded into another branch (a release branch) gets its own review
  before the fold.
- Every outside PR, and every `needs-vetting` PR, merges only with `vetted` at its head and a "Vetted at `<that head>`"
  comment from the label workflow (CONTRIBUTING.md, "Binaries and new dependencies"). Only the "Trusted: report" job's
  summary of a vet counts; the untrusted jobs' summaries can say anything. An outside PR's code is never built or run
  on the maintainer's PC or the rig before it is vetted and reviewed, and never with `build.yml`.
- Merge locally (`git merge --no-ff origin/<branch>`, then push `main`), not with `gh pr merge`.
- Say how a change was tested. "Not tested in a game" is a fine answer when it's true; never imply a game test that
  didn't happen.
- Every edit, build and merge happens in its own git worktree, not in the main checkout. A fresh worktree needs
  `git submodule update --init` before it builds (not `--recursive`: the library's own submodule is only for Skyrim
  VR, which this project does not build for).
- Every text file is LF, on Windows too (CONTRIBUTING.md, "Line endings"). From Windows PowerShell, write files with
  `` `n `` and `-NoNewline`: its `Set-Content` and `Out-File` end lines with CRLF.
- Whoever makes a git worktree removes it once its branch is merged (`git worktree remove <path>`, then
  `git branch -d <branch>`). Each holds a build of a few GB. Never remove one with uncommitted changes, untracked
  source files or unmerged commits: report it instead.
- The Windows build on GitHub (`build.yml`) costs the most Actions minutes of anything here. It runs for the owner's
  branch pushes only; don't push a branch commit by commit when one push would do.

### Releases (docs/RELEASING.md)

- A GitHub pre-release `vX.Y.Z-rcN` first, then the gate and the soak docs/RELEASING.md sets for that rc's zip (the
  zip's DLL, not a rebuild), then `tools/promote.ps1 -Rc vX.Y.Z-rcN`. Never publish a release whose rc hasn't passed
  what docs/RELEASING.md sets for it (the gate and one soak).
- Release notes go to the maintainer before anything is published. Notes are for players: no issue-tracker ids or
  internal tooling.
- Nexus uploads only through `gh workflow run nexus-upload.yml -f tag=vX.Y.Z`, never by hand, and only when the
  maintainer says so. The Nexus zip never holds `SkyrimCoopServer.exe`. The workflow is switched off until the mod
  has a Nexus page (it refuses to run while its two ids are empty); creating that page is the maintainer's to do.

### Secrets, privacy and other people

- Never read, print, log, store or ask for a secret: `NEXUSMODS_API_KEY` (a repository secret the maintainer sets),
  tokens, passwords, API keys of any service.
- No real names, handles, emails, Windows usernames, machine names, Steam ids or IP addresses in commits, PRs,
  comments, logs or docs. Players in logs are `player N`. The repository's history is public: a private detail in a
  commit message is as public as one in a file.
- Never post, reply or message anyone (Nexus, GitHub issues of other projects, Discord, email) on the maintainer's
  behalf without their approval of that exact text.
- Never copy code, assets or data from a project without a GPL-compatible license, and never from another Skyrim or
  Fallout multiplayer mod without the maintainer deciding it first: docs/PRIOR-ART.md lists each project's license
  and what it allows. Comparing features is fine. Carrying code over from F4Multiplayer is fine.
- Never commit Steamworks SDK headers and never ship `steam_api64.dll`: the plugin calls the game's own Steam library
  through the hand-declared functions in `src/steam/SteamApi.cpp`.
- No binaries in the repository (no DLLs, no compiled menu files, no archives): what ships is built from source by
  the project's workflows. A new dependency is source, pinned to a commit or a version, with a GPL-compatible license
  that the change names.
- Never download the game, SKSE, the Address Library or any other mod onto the maintainer's machines: the maintainer
  downloads them and puts them in the rig's `skyrim-downloads` folder. Agents may install from those files only, and
  only with `tools/rig/install.sh`, which checks their hashes, backs up what it replaces and is undone with
  `install.sh undo` (docs/GETTING-STARTED.md). Buying and installing the game itself stays the maintainer's.
- Never permanently delete the maintainer's own files outside the repo, and never change system or security settings.
- Never change the repository's visibility or its settings.

### Checks that can fail

- docs/TESTING.md says which test a change needs, holds the templates, and lists what a test must show before it may take
  game time. Read it before writing or running one.
- Before every push of C++: `tools/check-compile.ps1`. It compiles the changed files alone, in seconds, no build.
- No scripted edit of code (sed, a replace over files) is committed without reading the diff it made.
- A new check, in a unit test, a lane, a rig step or a script, is shown failing before it counts: on the code before the
  fix, or on a fault put in for it. The commit says which. A check nobody has seen fail is "not proven" in the report.
  docs/TESTING.md, written for the sister project too, asks less (a unit test needs a planted fault only where a hole does
  harm). Here this point holds, for unit tests too.
- "Nothing bad" needs a proof first: that the thing happened, in the same step, by a check that passed. Nothing read is
  a FAIL, never "none". The lane runner refuses such a check, the rig's `expect_zero`, `expect_none_of` and
  `expect_log_none` fail it, a unit test that reaches no CHECK fails, and `tools/lint-checks.sh` looks for the rest
  (docs/FASTLANE.md, tools/rig/README.md).
- A test or script copied from the sister project is tested here, with its own failing case, not trusted for having
  worked there.
- A fault found by a lane, the rig or the soak means a unit test or a model rule was missing: the fix brings the one that
  would have caught it (docs/RELEASING.md, The gate).

### The test rig

The rig is the sister project's: a host PC and a virtual machine, each with its own Steam account that owns the game
(docs/GETTING-STARTED.md). The scripts are `tools/rig/`.

- One user at a time: take and free the rig's lock. The same machines run the sister project's tests, and the two
  projects never use the rig at once. Back up the ini and session files first and restore them byte for byte after;
  put main's build back on both machines.
- Exercise real movement. Never teleport or inject movement to make a test pass. Console placement to reach a scene
  is fine if the report says so; injecting the host's attacks for combat tests is fine.
- Don't steer the game by screenshots (too slow and unreliable); script input and read the plugin log.
- Never run two traces or soaks at once on the same machines.
- Reproduce a bug on the rig before fixing it, and run the same reproduction again to show the fix.

### Cost and scale

- Routine work (merges, builds, gates, rig batches, soaks, releases, replies) runs on the smaller model. The larger
  one is for engine reverse engineering, crashes, and changes that could crash the game or touch the protocol or
  saves.
- A few agents at a time, not a fleet, unless the maintainer asks for one.
- GitHub Actions minutes are counted while the repository is private, and Windows runners count double. Prefer the
  Linux tests for anything that needs no plugin build.

### Product constraints

- Skyrim Special Edition (1.5.97) and Anniversary Edition (1.6.317 and later) on Steam, in one DLL, through SKSE64,
  CommonLibSSE-NG and the Address Library. Made and tested on 1.7.104; older versions are experimental: they load, but
  the whole mod has not been tested there.
  Not the 2011 game ("Legendary Edition"), not Skyrim VR, not the GOG or Microsoft Store versions, for now.
- Played over Steam (lobbies, invites, the relay), with join by address second. Not through a VPN service. No
  features for one mod manager only. The project is GPL.
- The host's save is the one world; friends follow. docs/DESIGN.md records the decisions.

### Both game lines in one DLL (docs/DESIGN.md, "Both game lines")

- One SkyrimCoop.dll runs on 1.5.97 (the Special Edition line, "SE") and on 1.6.317 and later (the Anniversary Edition
  line, "AE"; 1.7.104 is the tested build). Work on 1.5.97 has ended: what is matched there stays and is kept working
  through a change, and nothing new has to be matched for it.
- An engine reference that is matched names both versions: `REL::RelocationID(seId, aeId)` with a comment giving both
  addresses, the AE one and the SE one marked SE (`// +6AC260; SE +605F70`). Each is read in its own game's decompile, matched by
  callers, strings, structure and references, never guessed from neighbouring ids. The maintainer's decompiles are
  local only, never in the repository or online: `tools/skyrim-text` (1.7.104) and `tools/skyrim-text-1597` (1.5.97),
  the same layout (`decomp/*.c` headed `// +RVA (ID n) name`, `functions.tsv`, `refs.tsv`, `strings.tsv`,
  `vtables.tsv`).
- A patch at an offset inside a function, a byte check before a patch and a hook's expected first instructions each
  have their SE value, read in the 1.5.97 exe. Struct members whose offset differs between the lines go through
  CommonLibSSE-NG's runtime-data accessors (`GetActorRuntimeData()`, `GetPlayerRuntimeData()`), never a fixed offset.
  Vtable slots are checked in both decompiles' `vtables.tsv`.
- A new feature may go on `src/RuntimeFeatures.h`'s off-on-SE list from the start, and what cannot be matched with
  confidence goes there too, never guessed. Its reference is written `RelocationID(0, aeId)` with `// SE: off, <key>` on
  the line, the function that takes it asks `RuntimeFeatures::Off("<key>", ...)` first and returns, before it touches the
  engine, and the plugin logs it at startup. A reference that has its SE id does not go back to 0.
  `tests/RuntimeIdTests.cpp` fails on any other 0 SE id, on one taken before `Off` was asked, and on a reference whose
  line names no SE address.

### Engine work

The rule above makes sure a call goes to the right address. These make sure it is the right call.

- Read what the game does in its own code before writing or changing a hook, an engine call, a field write, a graph
  event, a struct offset or a workaround: the decompiles above, searched with rg in seconds. Cite `+RVA` and the
  Address Library ID in the comment and the PR (`// SetSwimming +6AE890, ID 37946`). The decompiled text stays on the
  maintainer's PCs: never in the repository, a PR, an issue or any outside service.
- Call the engine's own function for a state change, not the field. The engine's function usually does more than the
  write: SetSneaking +6AEE40 also sets the graph's `iIsInSneak` and the engine then drops the cached movement values
  (+692580); the AIProcess sit setter +7246A0 also frees the furniture's reservation and marker; TESQuest::SetFailed
  +3D03D0 also clears kActive and shows the notice. A direct write (an actor-state bit, boolFlags or boolBits, a
  controller or process field, a form or quest flag, an engine list) is right only when one of these holds, and the
  line says which:
  - no such function exists (say where you searched);
  - the engine writes the field raw itself (cite its `+RVA`);
  - the function does something we must not do (say what).
- `tools/lint-engine-direct.sh` flags each new direct write in `src/game` (state bits and flags, controller fields,
  placement outside ActorEngine, NotifyAnimationGraph and SetGraphVariable*, raw offsets and memcpy into game objects,
  `*Quick(` calls). One passes only with `// engine-direct: <why>, +RVA` on the line or the line above. The pre-commit
  hook and the Linux tests run it; the sites older than the check are in `tools/engine-direct-baseline.txt`, and a
  fix that removes one runs `tools/lint-engine-direct.sh --update-baseline`. Never add a line to the baseline by hand.
- Action, not event. A graph event or graph variable that stands for an engine state change (sneak, sprint, jump,
  swim, stagger, bleedout, sit) goes through the engine's action (TESActionData, as `SprintAction` in
  RemotePlayers.cpp does) or its setter. A bare event is allowed only where the engine itself sends that bare event
  (cite it).
- Leaf or wrapper. Before calling an engine function, look at its callers in `refs.tsv`. When the engine always goes
  through a wrapper that does more (+692580 after a move-state change, SetAltered after a lock change, kWantsDelete
  after SetDelete), call the wrapper or do the same steps.
- A workaround is a question. Any hold, nudge, re-send, retry, re-seat, free or "let go after N" names the upstream
  cause it covers. When the cause is our own direct write, the PR fixes that write or files it on the tracker. A rig
  PASS gained by a workaround is reported as one.
- F4 first. For every engine path, say how F4Multiplayer handles the same thing (its docs/DESIGN.md or file:line).
  Where F4 calls the engine and we don't, say why.

### Review

Every "Code review at <sha>" states, for the diff at that head:

- Which engine writes and engine calls it checked against the decompile, each by name and `+RVA`, or that the diff
  has none. Each new `engine-direct` tag is one of them: the reviewer reads the engine function it names and says
  whether its reason holds.
- For each state change, whether it goes through the engine's own function (or its wrapper), and if not, why not.
- For each hold, retry, re-send or nudge, the upstream cause it names, and whether that cause is our own bypass.
- The F4 comparison for each engine path (F4's file:line or design line, not only its feature).
- For each new or changed check, the fault it was shown failing on, and what proves it looked at something. One that would
  pass if the feature did nothing is a finding. For code carried over, the test run here.
- That the changed C++ compiles (`tools/check-compile.ps1`, or the build at that head).
- What it did not read. A part the review did not read is unreviewed, and the `reviewed` label waits until it is
  read. "The rig ran it" is not a review of the code.

### New bugs and requests go on the tracker

- Every new bug, crash or feature request, wherever it comes from (a player's report, a rig run, a review, something
  noticed in passing), gets an issue on the maintainer's tracker, labelled with its source, the moment it is found,
  not at the end of the task.
- Mark an item as taken the moment work on it starts, and move its stage as the work moves (looked into, PR,
  reviewed, rig-tested, merged, rc, shipped). The maintainer follows the work there.
- Then sync the public status site (GitHub Pages, the `gh-pages` branch) from the tracker, with the maintainer's
  publish script, which lives beside the tracker outside this repository; nobody edits `gh-pages` by hand. It shows
  players each item's public title and stage only: no tracker ids, no names, no file paths, no internals. An item
  appears there once it has a public title; give new player-facing items one. Tooling and rig items stay off it.
- The tracker is private. Its ids, its name and its data never appear in commits, PRs, docs, release notes or
  comments.
- An agent that can't reach the tracker (a cloud session) lists the new bugs in its PR or hand-off so they get filed.
- Close or update the matching item when work lands; a GitHub issue that a fix covers gets a comment and is closed.

### Reporting

- Status updates are short: 2-4 lines, plain words, no tables or internals unless asked.

## Non-Interactive Shell Commands

**ALWAYS use non-interactive flags** with file operations to avoid hanging on confirmation prompts.

Shell commands like `cp`, `mv`, and `rm` may be aliased to include `-i` (interactive) mode on some systems, causing the agent to hang indefinitely waiting for y/n input.

**Use these forms instead:**
```bash
# Force overwrite without prompting
cp -f source dest           # NOT: cp source dest
mv -f source dest           # NOT: mv source dest
rm -f file                  # NOT: rm file

# For recursive operations
rm -rf directory            # NOT: rm -r directory
cp -rf source dest          # NOT: cp -r source dest
```

**Other commands that may prompt:**
- `scp` - use `-o BatchMode=yes` for non-interactive
- `ssh` - use `-o BatchMode=yes` to fail instead of prompting
- `apt-get` - use `-y` flag
- `brew` - use `HOMEBREW_NO_AUTO_UPDATE=1` env var
