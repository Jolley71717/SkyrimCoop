# Protocol 49

The numbers the features have taken since protocol 49, in one place, so that no two take the same. A new one is written here in the same change that brings it; `tests/RegisterTests.cpp` holds both tables against the code. What each message says is in `common/Protocol.h`.

## Message types

| Numbers | Feature | Types |
| --- | --- | --- |
| 104 to 109 | Start new with friends, names, bring my friends | `kRoomWord`, `kRoom`, `kRoomStart`, `kApart`, `kName`, `kBring` |
| 110 | Catch-up XP | `kSkillShare` |
| 111 | Looks from mods | `kModLook` |
| 112 | Friends in the opening (protocol 52; on foot too since 53) | `kOpening`: the message it carries, one of `kPlayerState`, `kPlayerLooks`, `kPlayerFace`, `kPlayerActions` and `kModLook`, and whether that player rides; between games in their openings alone |
| 113, 114 | Sneaking as two (protocol 50) | `kSneakSelf` (skill, light, gear and noise, and whether they move and run, without which noise and gear count for nothing), `kSneakSeen` |
| 115 to 119 | free | |
| 120 to 124 | Shared enemy rolls | `kMyLevel`, `kSessionLevel`, `kZoneLevels`, `kRolls`, `kSessionRolls` |
| 125 to 129 | free | |
| 130 to 133 | Quests of mods, co-op rules, a quest a friend starts | `kQuestPlan`, `kQuestRules`, `kFriendRun`, `kFriendRunAnswer` |
| 134 to 139 | free | |
| 140 to 145 | Comparing mods, removing and banning, host rules | `kPlayerMods`, `kHostCommand`, `kRemoved`, `kHostInfo`, `kRules`, `kBlowDamage` |
| 146 to 149 | free | |
| 150 | Minds of NPCs | `kNpcMinds`; 151 to 154 kept for it |
| 155 to 158 | Dragon attacks | `kDragonAttacks`, `kDragonStandDown`, `kDragonWait`, `kDragonsUp`; 159 kept for it |
| 160 to 162 | Trigger areas | `kTriggersDone`, `kAskTriggers`, `kHostTriggers` (the areas the host's save remembers); 163 and 164 kept for them |
| 165, 166 | Gifts of quests' objects; the item may be a word of power (count 1 known, 2 unlocked) or a spell a talk taught | `kQuestGifts`, `kRemoteQuestGifts` |
| 167 to 169 | free | |
| 170, 171 | Crime | `kCrimeNews`, `kRemoteCrimeNews` |
| 172 to 174 | free | |
| 175, 176 | Duels | `kDuel`, `kDuelNews` |
| 177 to 179 | free | |
| 180 to 183 | The host's world remembered, for who joins later | `kHostRefs`, `kHostTraps`, `kHostWorld`, `kHostForgot` |
| 184 | Levers and pillars of the host's world | `kHostMarks` |
| 185 to 188 | Asking before a player joins | `kJoinRule`, `kJoinWait`, `kJoinRequests`, `kJoinAnswer` |
| 189 to 194 | free | |
| 195 to 197 | Levers and pillars moved by a use | `kUseMarks`, `kPieceChanges`, `kPieceMarks` |
| 198, 199 | How puzzles stand (since protocol 52), and that a thing of one has moved on with no use (since 53) | `kPuzzles`, `kPuzzleWords` |
| 200 to 204 | Sleep and wait together | `kRestAsk`, `kRestAnswer`, `kRestSelf`, `kRestDo`, `kRestState` |
| 205, 206 | Pings and shared waypoints | `kPing`, `kWaypoint` |
| 207 | What a ping means, that it is gone (from 0.4.3; an older game or server passes over it), and since protocol 52 who is on their way to it: a field more, whose ping the word answers | `kPingWord` |
| 208 | Raised dead | `kNpcUp`; added after the first 49s: who does not know it passes over it |
| 209 | free | |
| 210 to 212 | Text chat | `kChat`, `kRemoteChat`, `kChatRefused`; 213 and 214 kept for it |
| 215, 216 | Followers | `kFollowers`, `kFollowerOwners` |
| 217 to 219 | What lies on altars | `kAltars`, `kRemoteAltars`, `kAskAltars` |
| 220, 221 | Beast forms | `kHover`, `kNpcRace` |
| 222 to 224 | free | |
| 225 | Changed targets | `kNpcChanged` |
| 226 | A scene that moves a quest (protocol 52) | `kScene` |
| 227 | Whom a script lets be hurt (protocol 52) | `kNpcGuard` |
| 228 | The whole group down (protocol 50) | `kGroupDown`; 229 kept for it. The third bit of the first byte of `kRules` is its switch |
| 230 | Restoration experience for a heal | `kHealsRestored`; 231 kept for it |
| 232 to 235 | Dropped items whole across saves | `kDropBook`, `kDropsSaved`, `kDropsLent`, `kDropYours` |
| 236 | The password, proved | `kChallenge` (the rounds, a salt and a nonce; the answer is in the hello, said again); 237 to 239 kept for joining |
| 240 to 243 | Whose a house is, and what lies in its chests | `kHouses`, `kHouseRights`, `kHouseDefault`, `kHouseChests` |
| 244 to 247 | Whose a horse is, and asking for it | `kHorses`, `kHorseOwners`, `kHorseAsk`, `kHorseAnswer` |
| 248, 249 | free | |
| 250 to 253 | One side for the group (protocol 51) | `kSideRows`, `kOwnSides`, `kSides` (each story's side, whether this player stands apart in it, and whether anybody does or did), `kSideAsk`; 254 kept for it |
| 255 | free | |

Every new type is either the session's or the world's: a player in their own opening hears only the session's. `common/ApartRules.h` lists those, and `tests/ApartTests.cpp` holds the same list; a type on neither is the world's.

### What ends what the server keeps of a world

- `kHostWorld` (182) says which world the host's game is in, at its welcome and after each load. Another number than the last one clears the doors, the traps, the trigger areas and the pieces uses moved (levers, pillars, walls); the same number (an older save of the same world) keeps them all. A save that says no number goes on with the one running, but ends a new game begun together.
- `kQuestReset` clears the quests, their runs and the gifts of quests' objects. It no longer clears the trigger areas: they follow the doors. After each reset the server sends the host `kTriggersDone` with the session's list, and its game keeps those its save lacks as areas its player has not had yet. A reset that came with another world also drops the walks said between that number and the reset, and a friend's walks until their game has said it heard it (`kQuestResetSeen`).
- A friend's game forgets the areas it missed at `kHostWorld`, not at `kQuestReset`.
- `kRoomStart` (106) clears everything kept of the world, and which world it was. A host that comes out of the opening of that new game sends its number and its quests but no reset, so what friends did there before it stays.

## Values inside messages

| Where | Value | Feature |
| --- | --- | --- |
| `ClaimWhy` | 5 `kCrime`, 6 `kScene` | Crime |
| `ClaimWhy` | 7 `kChange` | Changed targets |
| `PlayerStatus` flags | `1 << 2` `kStatusOpening` | Catch-up XP |
| `PlayerStatus` flags | `1 << 3` `kStatusInMenu` | NPCs of a player whose world a menu has stand still |
| `Downed` | `sentMs` (4 bytes at its end): when it was so, on the sender's clock, as `Pair::sentMs` | Downed and helped up |
| `NpcDeath` flags | `1 << 1` | Followers: a follower's death (`kDeathFollower`) |
| `NpcDeath` | `life` and `ago` (4 bytes each at its end, from protocol 50): which life of a levelled NPC ended, as `Roll::life`, and how many game hours ago (from the host's game and the server; else 0) | Shared enemy rolls |
| `DroppedItem` | `made` (a count and 16 bytes each at the end of each drop, from protocol 52): what an enchantment its player made does; none on any other item | Dropped items |
| `DroppedItem` | `receiverId` (4 bytes at the end of each drop, from protocol 55): the player it was given to by hand, 0 for anyone. The server makes it 0 when that player is not in the session. No save holds it | Giving a friend something |
| `HouseClaim` | `claims` (at its end, from protocol 56): a count (2, at most 128), then for each the container (4), the house it is in or 0 (4), the rule (1: 1 everyone, 2 chosen, 3 the owner; never 0), and 1 if it was claimed just now (1) | A chest of one's own |
| `HouseRights` | `claimed` (at its end, from protocol 56): a count (2, at most 1024), then for each the container (4), `1 << 0` closed to the reader, `1 << 1` the reader's too (1), and another owner's name. Then `refused`: a count (2, at most 128), then for each the container (4), why (1: 0 another claims it, 1 another's house, 2 no more room) and whose it is | A chest of one's own |
| `LootEntry` | `life` (4 bytes before its kind, from protocol 50): which life of a levelled NPC the holder was in; 0 for any other holder, 0xFFFFFFFF not known (read from a save) | Shared enemy rolls |
| `Roll` | `wait` (4 bytes at its end, from protocol 50): for a life that follows a death, the game hours the engine waits before it brings one back; 0xFFFFFFFF not known | Shared enemy rolls |
| `Rolls` | `day` (4 bytes before the count, from protocol 50): from a game, its `GameDaysPassed`; at most 56 rolls a message | Shared enemy rolls |
| `NpcUp`, `Body` | `life` (4 bytes, at the end and after the kind, from protocol 50): which life of a levelled NPC the body is of | Shared enemy rolls |

`CLAIM_WHY_COUNT` is 8. A guard in a scene of the game that runs it (`kScene`) is given up for a fight alone, not for a crime or a changed target.

## Records of the co-save

Each has a tag of its own (a test looks at that). All numbers are little-endian.

| Tag | Version | Constant | Holds |
| --- | --- | --- | --- |
| `SKCO` | | `COSAVE_ID` in `src/main.cpp` | no record: the mark of the whole block, as in 0.3.3 |
| `SKDR` | 1, as in 0.3.3 | `DropSync::COSAVE_DROPS` | dropped items |
| `SKDO` | 1, as in 0.3.3 | `DropSync::COSAVE_OWED` | our own items lying in the session that had no place in the save's world: a count (4), then for each its size (4) and the item as `kDropPlaced` says it |
| `SKDN` | 1, new | `DropSync::COSAVE_NAMES` | the names of the forms of the items in `SKDO`, in its order, so one whose mod is gone waits whole and comes back with the mod; 0.3.3 passes over it. A count (4), then for each whether it waits (1) and the name of each of its forms: the plugin's length (2) and bytes, and the id within it (4) |
| `SKDM` | 1, since protocol 52 | `DropSync::COSAVE_MADE` | what the enchantments their player made on those items do, each effect by its plugin's name, in the order of `SKDN`; written only when one has such. An older version passes over it and lets such an item wait; one it saved comes back here without its enchantment |
| `SKST` | 2, as in 0.3.3 | `RemotePlayers::COSAVE_STANDINS` | stand-ins and copies |
| `SKQR` | 1, as in 0.3.3 | `QuestSync::COSAVE_RUNS` | radiant jobs run for the session |
| `SKLT` | **2** (1 in 0.3.3, still read) | `LootSync::COSAVE_LOOT` | the loot ledger; new: whom each waiting move's item was stolen from |
| `SKLH` | 1 | `LootSync::COSAVE_HOUSES` | the house each waiting move's chest is in: for each its number (4) and the house (4); written right after `SKLT` and read after it |
| `SKLL` | 1 | `LootSync::COSAVE_LIVES` | which life of its holder each waiting move is of: for each whose life is known its place in `SKLT`'s list (4) and the life (4); written after `SKLT` and read after it (`common/LootWaitRecord.h`). An older version passes over it |
| `SKLO` | 2 (1 is still read) | `LootSync::COSAVE_OUT` | our player's moves of loot that were on their way as the save was made, with the ledger they belong to and a hash of whose they are (`common/LootSaveRecord.h`); version 2 adds the house a move's chest is in and whether it undoes one |
| `SKLM` | 1 | `LootSync::COSAVE_MARKED` | the waiting moves of what a player made (protocol 54), left out of `SKLT`: for each how many of `SKLT`'s come before it, the move and its marks (`common/LootMarksRecord.h`); only when there are any. An older version passes over it |
| `SKLN` | 1 | `LootSync::COSAVE_OUT_MARKED` | the same of our player's moves on their way, left out of `SKLO` |
| `SKKC` | 1 | `LootSync::COSAVE_KEPT` | containers a script put all of our player's things in: a form id (4) each |
| `SKKP` | 1 | `Keeps::COSAVE_KEEPS` | what each quest gave our player: a count (4), then the rows of `KeepRules::Ledger` |
| `SKCU` | 1 | `QuestSync::COSAVE_CAUGHT_UP` | quests caught up on: a count (4), then a form id (4) each |
| `SKGF` | 1 | `QuestGifts::COSAVE_GIFTS` | gifts of quests' objects our player had, and those that wait |
| `SKRL` | 1 | `SharedRolls::COSAVE_HARDER` | NPCs rolled above our player's level, to be put back (docs/DESIGN.md, "Shared enemy rolls") |
| `SKGV` | 1 | `SharedRolls::COSAVE_GIFTS` | levelled NPCs our player gave to or took from |
| `SKHD` | 1, new | `Held::COSAVE_HELD` | things that hold an item: how each thing stands, a count (4), then for each its reference (4), what lies there or did last (4), its cell (4), and 0 empty, 1 full, 2 full of our player's own, 3 not known, with a run of ours about to fill it, 4 not known, and a friend's if anything lies there, 5 that and 3 at once, 6 as 3, and our player's own if one lies there still (4) |
| `SKWD` | 4 (1 to 3 are still read, and 3 is written while no puzzle is kept) | `WorldRecord::COSAVE_WORLD` | the host's doors and traps (version 1), and after them the areas set off (version 2): a count (4), then for each its reference (4) and its cell (4; 0: set off by the group, not started in this world), oldest first, at most 8192; and last the pieces uses moved (version 3): a count (4), then for each its reference (4), its cell (4), enabled or not (1), which parts are owed (1), its last animation's length (1) and name, oldest first, at most 4096; and after them how puzzles stand (version 4): a count (4), then for each whether it is owed (1), its length (4) and the group as `kPuzzles` says it. An older version ends before what it lacks. This layout must not change |
| `SKAL` | 3 | `Altars::COSAVE_ALTARS` | what our player is still to be handed: a count (4), then each form (4) and how many (4); the altars' scripts under way: a count (4), then for each the altar (4), its user (4), how many things it is told are held (4), and each form (4) and how many (4); and what lies on each altar (`AltarRules::Laid::Save`) |
| `SKCB` | 1 | `ControlsBack::COSAVE_CONTROLS` | which quests took the controls that are off: each name's length (1) and the name |
| `SKNT` | 1 | `ControlsBack::COSAVE_SHARED` | one byte: 1 the world was in a session, 2 the controls that are off are another mod's business |
| `SKCR` | 2 | `Crossings::COSAVE_CROSSINGS` | who is to be moved later: a count (4), then who (4) and where to (4); who comes along: a count (4), then each (4); where they come to: a cell (4) and a worldspace (4); and what each quest's functions have done here (`CrossingRules`) |
| `SKFW` | 1 | `Fights::COSAVE_FIGHTS` | the bosses still to be told that their fight began: a form id (4) each |
| `SKHC` | 1 | `HouseChests::COSAVE_CHESTS` | what our player put in the chests of others' houses: a count (4), then for each the chest (4), the item (4), what marks it (4) and how many (4) |
| `SKHL` | 1 | `HouseChests::COSAVE_LENT` | what our player made and put in the chests of others' houses, which the session was told of (protocol 54): as `SKHC` is. It comes back to them as the chest closes to them |
| `SKCL` | 1, new | `Houses::COSAVE_CLAIMS` | the containers our player claims (protocol 56): a count (4), then for each its plugin's name (a length of 2, then that many bytes) and its number there (4), its house's plugin and number the same way (an empty name: in none), and the rule (1). Claims of plugins that are not loaded stay in it. An older version passes over it |
| `SKHO` | 1 | `HouseChests::COSAVE_OWED` | what the chests of others' houses and our player owe each other and could not give yet: the length of the first part (4), then two parts as `SKHC` is, what our player is owed and what the chests are. An older version passes over it |
| `SKHM` | 1 | `NpcSync::COSAVE_HOMES` | NPCs to be taken home, in numbers of 4 bytes: how many, then for each its form id, whether it was awake (not asked any more), and its home and the session's last place, each a cell, a worldspace, a point and a heading |
| `SKNS` | 1 | `NpcSync::COSAVE_STOPS` | NPCs whose day we stopped and still owe its going on: how many (4), then a form id (4) each |
| `SKPB` | 1 | `PutBy::COSAVE_PUT_BY` | one byte: the chest at Delphine's is our player's own again |

## The trampoline

Every hook put in the game's code takes room from one trampoline, made once (`src/TrampolineRoom.h`: 1536 bytes, of which at least 128 stay free; the log says at each start how many are left, and it is an error when there are fewer). A call or a jump takes 14; an entry hook takes its function's first instructions and 28 (`src/game/EntryHook.h`). Hooks of virtual tables take none.

| Part | Hooks | Bytes |
| --- | --- | --- |
| RemotePlayersGraph | three entries: 5, 6 and 8 bytes, and 28 each | 33 + 34 + 36 = 103 |
| NpcSync | one entry: 5 + 28 | 33 |
| StandInPeace | two entries: 6 and 5 bytes, and 28 each | 34 + 33 = 67 |
| Conversations | one entry: 6 + 28; with the developer channel two more of 6 | 34 + 34 + 34 = 102 |
| PlayerHits | three calls | 42 |
| FaceHook | two calls | 28 |
| SaveGuard | a call and a jump | 28 |
| GameThread | three calls | 42 |
| TextureRelease | a jump | 14 |
| PathGuard | a call | 14 |
| Minds | two calls | 28 |
| Crime | two entries: 5 and 9 bytes, and 28 each | 33 + 37 = 70 |
| SharedRolls | seven calls, one entry: 8 + 28 | 98 + 36 = 134 |
| WorldRecord | one entry: 15 + 28 | 43 |
| OutOfSight | three entries: 5, 5 and 6 bytes, and 28 each; a call | 33 + 33 + 34 + 14 = 114 |
| Followers | a call | 14 |
| Pairs | five calls | 70 |
| SaveCall | a call | 14 + 14 (the other one only on 1.5.97) = 28 |
| LoadCall | a call | 14 |
| Sneaking | five calls | 70 |
| LootSync | two calls | 28 |
| Scenes | two calls | 28 |
| ArrowLandings | one entry: 15 + 28 | 43 |
| SolverRoom | a call | 14 |
| MemoryGuard | in test runs only, four entries: 5, 5, 6 and 6 bytes, and 28 each; with `sMemoryGuard = page` one more of 7 | 33 + 33 + 34 + 34 + 35 = 169 |
| **All** | | **1340** |

Each is the most either version of the game takes. Every call is counted, though calls that go to the same function of ours share one jump: the log can say a little less.
