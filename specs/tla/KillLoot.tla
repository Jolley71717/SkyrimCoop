------------------------------- MODULE KillLoot -------------------------------
(***************************************************************************)
(* A spawn's body and its copy, looted in two games. Game "A" made the    *)
(* spawn (an NPC made at run time: a summon, a Story Manager spawn, a      *)
(* dragon) and runs it; game "B" shows a copy of it (NpcSync, placed       *)
(* blocked to activation). The spawn dies in A; B kills its copy on the    *)
(* runner's word (CopyHealth), and NpcSync's frame lifts the copy's        *)
(* activation block the first time it sees it dead (bodiesOpened), so it   *)
(* can be searched (ActivateRef +2F11B0, ID 19796, refuses a reference     *)
(* whose ExtraFlags hold kBlockActivate).                                  *)
(*                                                                          *)
(* A take is read from the game's container event on the next frame       *)
(* (LootSync::Frame, which runs before NpcSync's in Session's frame) and   *)
(* reported naming the spawn (LootSync Queue: SpawnOf through NpcSync's    *)
(* KeyOf) when the holder is still a spawn's actor here; the server        *)
(* numbers every move and passes it to every game, which makes it in its   *)
(* own actor of the spawn (Localized; none shown: not made there), not     *)
(* while its container menu shows that holder, and at a body only once it *)
(* is dead there. B takes its copy away when its keep runs out             *)
(* (NpcRules::KeepsSpawnBody: 300 s after its death, or its player far),   *)
(* and before each of its saves (NpcSync::BeforeSave).                     *)
(*                                                                          *)
(* The items are Items stacks of one item each; each take moves one.       *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    Items,        \* the body's stacks at its death
    Looters,      \* the games whose player may loot: a subset of {"A", "B"}
    KeepRunsOut,  \* TRUE: B's keep of the copy's body may run out (300 s) while it is looted
    Saves,        \* TRUE: B may save (the copy is taken away for it)
    Raises,       \* TRUE: the spawn may be raised again in A (a necromancer's spell), its copy standing again in B
    Fixes         \* suggested fixes (README): a subset of {"keepwhileopen", "readbeforesave", "reblock"}

Games == {"A", "B"}

VARIABLES
    aDead,     \* the spawn lies dead in A
    copy,      \* B's copy: "alive", "dead", "gone" (taken away)
    blocked,   \* the copy holds kBlockActivate
    body,      \* body[g]: the stacks in g's actor of the spawn (A's: the spawn itself; B's: its copy)
    inv,       \* inv[g]: the stacks g's player carries
    menu,      \* menu[g]: g's container menu shows its actor of the spawn
    queue,     \* queue[g]: g's player's takes not read yet (the container event's queue)
    flight,    \* flight[g]: g's takes reported, not yet at the server
    pend,      \* pend[g]: others' takes the server passed to g, not made yet
    talked,    \* B's player activated its copy while it stood alive (talk, pickpocket) after its block was lifted
    raised

vars == <<aDead, copy, blocked, body, inv, menu, queue, flight, pend, talked, raised>>

Other(g) == IF g = "A" THEN "B" ELSE "A"

TypeOK ==
    /\ aDead \in BOOLEAN
    /\ copy \in {"alive", "dead", "gone"}
    /\ blocked \in BOOLEAN
    /\ body \in [Games -> 0..Items]
    /\ inv \in [Games -> 0..(2 * Items)]
    /\ menu \in [Games -> BOOLEAN]
    /\ queue \in [Games -> 0..Items]
    /\ flight \in [Games -> 0..Items]
    /\ pend \in [Games -> 0..Items]
    /\ talked \in BOOLEAN
    /\ raised \in BOOLEAN

Init ==
    /\ aDead = FALSE
    /\ copy = "alive"
    /\ blocked = TRUE
    /\ body = [g \in Games |-> Items]
    /\ inv = [g \in Games |-> 0]
    /\ menu = [g \in Games |-> FALSE]
    /\ queue = [g \in Games |-> 0]
    /\ flight = [g \in Games |-> 0]
    /\ pend = [g \in Games |-> 0]
    /\ talked = FALSE
    /\ raised = FALSE

(* The spawn dies in A. *)
Kill ==
    /\ ~aDead
    /\ aDead' = TRUE
    /\ UNCHANGED <<copy, blocked, body, inv, menu, queue, flight, pend, talked, raised>>

(* B hears the runner's death and its copy dies (CopyHealth: kKill). *)
CopyDies ==
    /\ aDead /\ copy = "alive"
    /\ copy' = "dead"
    /\ UNCHANGED <<aDead, blocked, body, inv, menu, queue, flight, pend, talked, raised>>

(* NpcSync's frame sees the copy dead the first time: the block lifted. *)
Unblock ==
    /\ copy = "dead" /\ blocked
    /\ blocked' = FALSE
    /\ UNCHANGED <<aDead, copy, body, inv, menu, queue, flight, pend, talked, raised>>

(* The spawn raised in A; B's copy stands again (CopyHealth: kRevive). The code leaves the block as it is;
   "reblock" sets it again. *)
Raise ==
    /\ Raises /\ ~raised /\ aDead /\ ~menu["A"]
    /\ copy # "gone" => ~menu["B"]
    /\ aDead' = FALSE
    /\ raised' = TRUE
    /\ copy' = IF copy = "dead" THEN "alive" ELSE copy
    /\ blocked' = IF copy = "dead" /\ "reblock" \in Fixes THEN TRUE ELSE blocked
    /\ UNCHANGED <<body, inv, menu, queue, flight, pend, talked>>

(* A player activates its game's actor of the spawn: a dead one opens the container menu; B's copy standing
   with its block lifted is talked to (or pickpocketed). *)
Open(g) ==
    /\ g \in Looters /\ ~menu[g]
    /\ IF g = "A"
       THEN /\ aDead
            /\ menu' = [menu EXCEPT !["A"] = TRUE]
            /\ UNCHANGED talked
       ELSE /\ copy # "gone" /\ ~blocked
            /\ IF copy = "dead"
               THEN /\ menu' = [menu EXCEPT !["B"] = TRUE] /\ UNCHANGED talked
               ELSE /\ talked' = TRUE /\ UNCHANGED menu
    /\ UNCHANGED <<aDead, copy, blocked, body, inv, queue, flight, pend, raised>>

Take(g) ==
    /\ menu[g] /\ body[g] > 0 /\ queue[g] < Items
    /\ body' = [body EXCEPT ![g] = @ - 1]
    /\ inv' = [inv EXCEPT ![g] = @ + 1]
    /\ queue' = [queue EXCEPT ![g] = @ + 1]
    /\ UNCHANGED <<aDead, copy, blocked, menu, flight, pend, talked, raised>>

Close(g) ==
    /\ menu[g]
    /\ menu' = [menu EXCEPT ![g] = FALSE]
    /\ UNCHANGED <<aDead, copy, blocked, body, inv, queue, flight, pend, talked, raised>>

(* LootSync::Frame reads the queued takes: reported when the holder is a spawn's actor here (A: its own spawn;
   B: its copy, while NpcSync still has it); else the holder is a run-time body of no spawn, not the session's,
   and the take is reported to nobody. *)
Read(g) ==
    /\ queue[g] > 0
    /\ flight' = IF g = "A" \/ copy # "gone" THEN [flight EXCEPT ![g] = @ + queue[g]] ELSE flight
    /\ queue' = [queue EXCEPT ![g] = 0]
    /\ UNCHANGED <<aDead, copy, blocked, body, inv, menu, pend, talked, raised>>

(* The server numbers the move and passes it on (to the reporter too, which knows its own by its tag). *)
Pass(g) ==
    /\ flight[g] > 0
    /\ flight' = [flight EXCEPT ![g] = @ - 1]
    /\ pend' = [pend EXCEPT ![Other(g)] = @ + 1]
    /\ UNCHANGED <<aDead, copy, blocked, body, inv, menu, queue, talked, raised>>

(* g makes another's take in its actor of the spawn: not while its menu shows it, only once it is dead there;
   none there (B's copy gone): not made. A take finds what is left. *)
Make(g) ==
    /\ pend[g] > 0
    /\ ~menu[g]
    /\ IF g = "A" THEN aDead ELSE copy # "alive"
    /\ pend' = [pend EXCEPT ![g] = @ - 1]
    /\ body' = IF g = "B" /\ copy = "gone" THEN body
               ELSE [body EXCEPT ![g] = IF @ > 0 THEN @ - 1 ELSE 0]
    /\ UNCHANGED <<aDead, copy, blocked, inv, menu, queue, flight, talked, raised>>

(* NpcSync's frame (after LootSync's): the copy's keep ran out (KeepsSpawnBody: 300 s since its death). The code
   asks nothing of the container menu; "keepwhileopen" keeps it while B's menu shows it. LootSync read the frame's
   takes before (its frame runs first). *)
KeepOut ==
    /\ KeepRunsOut /\ copy = "dead" /\ queue["B"] = 0
    /\ "keepwhileopen" \in Fixes => ~menu["B"]
    /\ copy' = "gone"
    /\ UNCHANGED <<aDead, blocked, body, inv, menu, queue, flight, pend, talked, raised>>

(* B saves: NpcSync::BeforeSave takes the copy away at SKSE's kSaveGame, between frames: takes made since the
   last frame are still queued ("readbeforesave": LootSync reads them first). No save with a menu open. *)
SaveB ==
    /\ Saves /\ copy # "gone" /\ ~menu["B"]
    /\ copy' = "gone"
    /\ flight' = IF "readbeforesave" \in Fixes THEN [flight EXCEPT !["B"] = @ + queue["B"]] ELSE flight
    /\ queue' = IF "readbeforesave" \in Fixes THEN [queue EXCEPT !["B"] = 0] ELSE queue
    /\ UNCHANGED <<aDead, blocked, body, inv, menu, pend, talked, raised>>

Next ==
    \/ Kill \/ CopyDies \/ Unblock \/ Raise \/ KeepOut \/ SaveB
    \/ \E g \in Games : Open(g) \/ Take(g) \/ Close(g) \/ Read(g) \/ Pass(g) \/ Make(g)

Spec == Init /\ [][Next]_vars

(* Nothing on its way: every take read, passed on and made, no menu open. *)
AtRest ==
    /\ \A g \in Games : queue[g] = 0 /\ flight[g] = 0 /\ pend[g] = 0 /\ ~menu[g]

Held == inv["A"] + inv["B"] + body["A"]

(* At rest, the session holds each stack once: in a player's hands or on the spawn's body (A's: the spawn
   itself; B's copy shows it). *)
NoDupeAtRest == AtRest => Held <= Items
NoLossAtRest == AtRest => Held >= Items

(* At rest, both games' bodies hold the same, while B shows one dead. *)
BodiesAgreeAtRest == (AtRest /\ aDead /\ copy = "dead") => body["A"] = body["B"]

(* A copy standing alive is never activated: nothing to say to it (NpcSync PlaceActor's block). *)
NoLiveCopyActivated == ~talked
=============================================================================
