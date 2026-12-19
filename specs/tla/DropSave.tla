------------------------------- MODULE DropSave -------------------------------
(***************************************************************************)
(* A dropped item taken as a save is made, and that save loaded            *)
(* (src/game/DropSync.cpp, DropRules.h; the server's common/Drops).        *)
(* The item lies in the session (the server's lying list); each game shows *)
(* a copy of it. A take is a claim (kTake); the server grants the first    *)
(* (kDropGone naming the taker), and the taker's game picks its copy up at *)
(* once (DropSync Gone -> Pick: TESObjectREFR::ActivateRef +2F11B0, ID     *)
(* 19796, the copy out of the world once it returns), or gives the take   *)
(* back when its copy is not there. The next frame records the take        *)
(* (TendGrants, JudgeTake kDone: record.Took). A save made before that     *)
(* frame finishes the take (BeforeSave, JudgeTakeAtSave): the copy out of  *)
(* the world is recorded taken; one still lying there is buried and the    *)
(* take given back. Every other copy is taken out for the save and placed  *)
(* again after. A load sends the world's record (kDropRecord); the server   *)
(* reconciles: a take the record lacks lies there again, one it has is    *)
(* the taker's.                                                            *)
(*                                                                          *)
(* One item; game "A" and game "B" may take it; B saves and loads.         *)
(***************************************************************************)
EXTENDS Naturals, Sequences

CONSTANTS
    Takers,    \* the games whose player may take it: a subset of {"A", "B"}
    MaxClaims, \* claims in a run, each game
    MaxSaves,  \* B's saves
    MaxLoads,  \* B's loads of its last save
    Fixes      \* suggested fixes (README): a subset of {"claimedonly"}; {} is the code as it is

Games == {"A", "B"}

VARIABLES
    srv,       \* the server: "lying", or the game it was granted to
    lyingAt,   \* lyingAt[g]: g's list has it lying (so g shows a copy when near)
    copy,      \* copy[g]: g's copy is in its world
    grant,     \* grant[g]: g's take granted, not recorded yet (DropSync grants)
    inv,       \* inv[g]: g's player holds it
    rec,       \* rec[g]: g's world's record has the take
    c2s, s2c,  \* links: in order, one each way per game
    claims,    \* claims[g]: claims sent
    claimed,   \* claimed[g]: g has a claim not answered yet (DropSync claims; cleared by a load)
    sInv, sRec, haveSave, saves, loads

vars == <<srv, lyingAt, copy, grant, inv, rec, c2s, s2c, claims, claimed, sInv, sRec, haveSave, saves, loads>>

NoE == MaxLoads + 1   \* the record reconcile's grant: answers no claim
ToServer == {[k |-> "take", e |-> e] : e \in 0..MaxLoads} \cup {[k |-> "giveback"], [k |-> "record", r |-> TRUE], [k |-> "record", r |-> FALSE]}
ToGame == {[k |-> "gone", t |-> g, e |-> e] : g \in Games, e \in 0..NoE} \cup {[k |-> "placed"]}

(* A game's load count: B's loads (A never loads). *)
Epoch(g) == IF g = "B" THEN loads ELSE 0

TypeOK ==
    /\ srv \in Games \cup {"lying"}
    /\ lyingAt \in [Games -> BOOLEAN]
    /\ copy \in [Games -> BOOLEAN]
    /\ grant \in [Games -> BOOLEAN]
    /\ inv \in [Games -> 0..2]
    /\ rec \in [Games -> BOOLEAN]
    /\ c2s \in [Games -> Seq(ToServer)]
    /\ s2c \in [Games -> Seq(ToGame)]
    /\ claims \in [Games -> 0..MaxClaims]
    /\ claimed \in [Games -> BOOLEAN]
    /\ sInv \in 0..2 /\ sRec \in BOOLEAN /\ haveSave \in BOOLEAN
    /\ saves \in 0..MaxSaves /\ loads \in 0..MaxLoads

Init ==
    /\ srv = "lying"
    /\ lyingAt = [g \in Games |-> TRUE]
    /\ copy = [g \in Games |-> TRUE]
    /\ grant = [g \in Games |-> FALSE]
    /\ inv = [g \in Games |-> 0]
    /\ rec = [g \in Games |-> FALSE]
    /\ c2s = [g \in Games |-> <<>>]
    /\ s2c = [g \in Games |-> <<>>]
    /\ claims = [g \in Games |-> 0]
    /\ claimed = [g \in Games |-> FALSE]
    /\ sInv = 0 /\ sRec = FALSE /\ haveSave = FALSE /\ saves = 0 /\ loads = 0

Broadcast(m) == [g \in Games |-> Append(s2c[g], m)]

(* Our player's Take on the copy: a claim (TendClaims). *)
Claim(g) ==
    /\ g \in Takers /\ claims[g] < MaxClaims
    /\ copy[g] /\ ~grant[g]
    /\ c2s' = [c2s EXCEPT ![g] = Append(@, [k |-> "take", e |-> Epoch(g)])]
    /\ claims' = [claims EXCEPT ![g] = @ + 1]
    /\ claimed' = [claimed EXCEPT ![g] = TRUE]
    /\ UNCHANGED <<srv, lyingAt, copy, grant, inv, rec, s2c, sInv, sRec, haveSave, saves, loads>>

(* The server: the first claim is granted, everyone told; a give-back lays it there again; a world's record
   after a load reconciles (DropStore::Reconcile): the take it has stays the taker's (withdrawn), the take it
   lacks lies there again (returned). *)
Server(g) ==
    /\ c2s[g] # <<>>
    /\ LET m == Head(c2s[g]) IN
       /\ c2s' = [c2s EXCEPT ![g] = Tail(@)]
       /\ CASE m.k = "take" ->
                 IF srv = "lying" THEN srv' = g /\ s2c' = Broadcast([k |-> "gone", t |-> g, e |-> m.e])
                 ELSE UNCHANGED <<srv, s2c>>
            [] m.k = "giveback" ->
                 IF srv = g THEN srv' = "lying" /\ s2c' = Broadcast([k |-> "placed"])
                 ELSE UNCHANGED <<srv, s2c>>
            [] m.k = "record" ->
                 IF m.r /\ srv = "lying" THEN srv' = g /\ s2c' = Broadcast([k |-> "gone", t |-> g, e |-> NoE])
                 ELSE IF ~m.r /\ srv = g THEN srv' = "lying" /\ s2c' = Broadcast([k |-> "placed"])
                 ELSE UNCHANGED <<srv, s2c>>
    /\ UNCHANGED <<lyingAt, copy, grant, inv, rec, claims, claimed, sInv, sRec, haveSave, saves, loads>>

(* g hears the server (DropSync Gone, Placed). A grant to us of a drop our list has, not granted already:
   picked up at once with our copy there (Pick), given back with none. The code asks nothing of our claims
   (claims.Answered only). Fix "claimedonly" (DropRules HeardGone): a claim carries its game's world number, one more
   at each load (ClaimDrop's nonce, echoed by the server's kDropGone; the record's reconcile echoes 0); a grant
   to us answering no claim of ours made since our last load (AnswersClaim: its number, ended or not) is not picked up and not given back:
   off our list, our copy removed (the load's record settles it), and a claim of ours made since still waits
   (EndsClaim). A grant to another ends our claim. Taken by another (or a grant to us of a drop our list lacks): off our list, our copy removed. *)
Hear(g) ==
    /\ s2c[g] # <<>>
    /\ LET m == Head(s2c[g])
           ours == m.k = "gone" /\ m.t = g /\ m.e = Epoch(g)
           fix == "claimedonly" \in Fixes
       IN
       /\ s2c' = [s2c EXCEPT ![g] = Tail(@)]
       /\ IF m.k = "placed"
          THEN /\ lyingAt' = [lyingAt EXCEPT ![g] = TRUE]
               /\ UNCHANGED <<copy, grant, inv, c2s, claimed>>
          ELSE /\ claimed' = IF ~fix \/ ours \/ m.t # g THEN [claimed EXCEPT ![g] = FALSE] ELSE claimed   \* claims.Answered (DropRules EndsClaim)
               /\ IF m.t = g /\ ~grant[g] /\ lyingAt[g] /\ (fix => ours)
                  THEN /\ lyingAt' = [lyingAt EXCEPT ![g] = FALSE]
                       /\ IF copy[g]
                          THEN /\ grant' = [grant EXCEPT ![g] = TRUE]
                               /\ copy' = [copy EXCEPT ![g] = FALSE]
                               /\ inv' = [inv EXCEPT ![g] = @ + 1]
                               /\ UNCHANGED c2s
                          ELSE /\ c2s' = [c2s EXCEPT ![g] = Append(@, [k |-> "giveback"])]
                               /\ copy' = [copy EXCEPT ![g] = FALSE]
                               /\ UNCHANGED <<grant, inv>>
                  ELSE /\ lyingAt' = [lyingAt EXCEPT ![g] = FALSE]
                       /\ copy' = IF grant[g] THEN copy ELSE [copy EXCEPT ![g] = FALSE]
                       /\ UNCHANGED <<grant, inv, c2s>>
    /\ UNCHANGED <<srv, rec, claims, sInv, sRec, haveSave, saves, loads>>

(* A copy placed where the list says it lies (TendCopies). *)
PlaceCopy(g) ==
    /\ lyingAt[g] /\ ~copy[g] /\ ~grant[g]
    /\ copy' = [copy EXCEPT ![g] = TRUE]
    /\ UNCHANGED <<srv, lyingAt, grant, inv, rec, c2s, s2c, claims, claimed, sInv, sRec, haveSave, saves, loads>>

(* The next frame: the take recorded (TendGrants, JudgeTake kDone: the copy left the world, the count rose). *)
Done(g) ==
    /\ grant[g] /\ ~copy[g]
    /\ rec' = [rec EXCEPT ![g] = TRUE]
    /\ grant' = [grant EXCEPT ![g] = FALSE]
    /\ UNCHANGED <<srv, lyingAt, copy, inv, c2s, s2c, claims, claimed, sInv, sRec, haveSave, saves, loads>>

(* B saves (DropSync::BeforeSave, then the co-save): each grant finished (JudgeTakeAtSave: its copy out of the
   world, so recorded taken), every copy taken out for the save (and placed again after: PlaceCopy). *)
SaveB ==
    /\ saves < MaxSaves
    /\ LET r == rec["B"] \/ grant["B"] IN
       /\ rec' = [rec EXCEPT !["B"] = r]
       /\ sRec' = r
    /\ grant' = [grant EXCEPT !["B"] = FALSE]
    /\ copy' = [copy EXCEPT !["B"] = FALSE]
    /\ sInv' = inv["B"]
    /\ haveSave' = TRUE
    /\ saves' = saves + 1
    /\ UNCHANGED <<srv, lyingAt, inv, c2s, s2c, claims, claimed, loads>>

(* B loads its last save (DropSync::AfterLoad): the world's own; its copies, grants and claims forgotten, but not
   the session's list of what lies there (DropSync's lying); its record sent (recordDue, kDropRecord). *)
LoadB ==
    /\ haveSave /\ loads < MaxLoads
    /\ inv' = [inv EXCEPT !["B"] = sInv]
    /\ rec' = [rec EXCEPT !["B"] = sRec]
    /\ grant' = [grant EXCEPT !["B"] = FALSE]
    /\ copy' = [copy EXCEPT !["B"] = FALSE]
    /\ claimed' = [claimed EXCEPT !["B"] = FALSE]
    /\ c2s' = [c2s EXCEPT !["B"] = Append(@, [k |-> "record", r |-> sRec])]
    /\ loads' = loads + 1
    /\ UNCHANGED <<srv, lyingAt, s2c, claims, sInv, sRec, haveSave, saves>>

Next ==
    \/ \E g \in Games : Claim(g) \/ Server(g) \/ Hear(g) \/ PlaceCopy(g) \/ Done(g)
    \/ SaveB \/ LoadB

Spec == Init /\ [][Next]_vars

AtRest == \A g \in Games : c2s[g] = <<>> /\ s2c[g] = <<>> /\ ~grant[g]

Count == inv["A"] + inv["B"] + (IF srv = "lying" THEN 1 ELSE 0)

(* At rest, exactly one of the item: in a player's hands or lying in the session. *)
ExactlyOneAtRest == AtRest => Count = 1
=============================================================================
