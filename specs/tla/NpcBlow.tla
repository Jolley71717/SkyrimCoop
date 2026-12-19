------------------------------- MODULE NpcBlow -------------------------------
(***************************************************************************)
(* Who runs an NPC, and a player's blow on it. One NPC, run by one game at *)
(* a time (the server's owner table, common/NpcBook.h); every other game   *)
(* shows a copy at the health its runner last said (kNpcHealths), less its *)
(* own blows still in flight (src/game/CopyHealth.h, Copy::Expected). A    *)
(* blow on a copy is a hit sent to the server (kNpcHits), routed to the    *)
(* runner the table names as it arrives (NpcFates::RouteHit: none: kNobody,*)
(* the hitter: kYours); the runner's game (NpcSync::Hits) deals it when it *)
(* runs the NPC and answers kApplied with the health left, or kNotHere;    *)
(* its answers go out before its health in the same frame (answersOwed).   *)
(* The server passes an answer on only from the game that runs the NPC or  *)
(* the one that ran it a moment ago (Server.cpp kNpcHitAnswers,            *)
(* NpcFates::RanLately: one entry per NPC, the latest hand-over), and a    *)
(* health only from the runner (NpcFates::Said). A claim takes the NPC     *)
(* over (NpcBook::Claim kGranted, after its cooldown) or a release gives   *)
(* it up; everyone hears the new runner (kNpcOwners). The new runner runs  *)
(* it from the health its copy shows, its own blows in flight standing     *)
(* (NpcSync::Owners: health.erase; CopyHealth kYours). A blow on the NPC   *)
(* a game runs is dealt there and said in its health.                      *)
(*                                                                          *)
(* Health counts blows; MaxHp is more than all the blows of a run, so the  *)
(* NPC lives through it (deaths are not modelled here). A hit unanswered   *)
(* is given back after LOST_AFTER (120 s), once nothing more can come of   *)
(* it; RanLately's DEATH_GRACE (3 s) is taken to outlast every message.    *)
(***************************************************************************)
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS
    Games,        \* the games of the session (model values)
    First,        \* the game that runs the NPC at the start
    NoP,          \* nobody (a model value)
    Hitters,      \* games whose player may strike the NPC (once in a run)
    Claimers,     \* games that may claim it (a takeover, or nobody runs it)
    MaxClaims,    \* claims in a run, all games
    MaxReleases,  \* releases in a run, all games
    MaxHp,
    Fixes         \* suggested fixes (README): a subset of {"passon"}; {} is the code as it is

VARIABLES
    view,      \* view[g]: who g's table says runs the NPC (g runs it when view[g] = g)
    hp,        \* hp[g]: the health g's actor shows (the runner's: the NPC's own)
    word,      \* word[g]: the runner's health as g last heard it
    hit,       \* hit[h]: h's blow: "none", "flight", "applied" (answered so), "given" (given back), "own" (dealt on its own run, or standing as it took the NPC over)
    sOwner,    \* the server's table: who runs it (NoP: nobody)
    lastRun,   \* NpcFates' lastRunner: who ran it before the latest hand-over (NoP: none)
    pend,      \* fix "passon": hitters whose blows the runner dealt with no health said since (NpcFates::Dealt, its unsaid)
    c2s, s2c,  \* the links: reliable, in order, one each way per game
    claims, releases

vars == <<view, hp, word, hit, sOwner, lastRun, pend, c2s, s2c, claims, releases>>

Msgs ==
    [k : {"hit", "blow"}, h : Games] \cup
    [k : {"ans"}, h : Games, v : {"applied", "nothere", "nobody", "yours"}, s : 0..MaxHp] \cup
    [k : {"word"}, s : 0..MaxHp] \cup
    [k : {"owner"}, o : Games \cup {NoP}] \cup
    [k : {"claim", "release"}]

TypeOK ==
    /\ view \in [Games -> Games \cup {NoP}]
    /\ hp \in [Games -> 0..MaxHp]
    /\ word \in [Games -> 0..MaxHp]
    /\ hit \in [Games -> {"none", "flight", "applied", "given", "own"}]
    /\ sOwner \in Games \cup {NoP}
    /\ lastRun \in Games \cup {NoP}
    /\ pend \subseteq Games
    /\ c2s \in [Games -> Seq(Msgs)]
    /\ s2c \in [Games -> Seq(Msgs)]
    /\ claims \in 0..MaxClaims /\ releases \in 0..MaxReleases

Init ==
    /\ view = [g \in Games |-> First]
    /\ hp = [g \in Games |-> MaxHp]
    /\ word = [g \in Games |-> MaxHp]
    /\ hit = [g \in Games |-> "none"]
    /\ sOwner = First
    /\ lastRun = NoP
    /\ pend = {}
    /\ c2s = [g \in Games |-> <<>>]
    /\ s2c = [g \in Games |-> <<>>]
    /\ claims = 0 /\ releases = 0

Send(g, m) == [c2s EXCEPT ![g] = Append(@, m)]
Flying(g) == IF hit[g] = "flight" THEN 1 ELSE 0

(* ---- a game's own steps ---- *)

(* g's player strikes its copy: the copy takes it (counted, CopyHealth), the hit goes to the server. *)
HitCopy(g) ==
    /\ g \in Hitters /\ hit[g] = "none" /\ view[g] # g /\ hp[g] > 0
    /\ hit' = [hit EXCEPT ![g] = "flight"]
    /\ hp' = [hp EXCEPT ![g] = @ - 1]
    /\ c2s' = Send(g, [k |-> "hit", h |-> g])
    /\ UNCHANGED <<view, word, sOwner, lastRun, pend, s2c, claims, releases>>

(* g's player strikes the NPC g runs: dealt there, its health said (Healths). Fix "passon" (NpcSync SendFates,
   Damage::TakeOursOnRun): also said as a blow dealt, an applied answer of its own sent before the health, so the
   server passes it on to a runner that took the NPC over meanwhile. *)
HitOwn(g) ==
    /\ g \in Hitters /\ hit[g] = "none" /\ view[g] = g /\ hp[g] > 0
    /\ hit' = [hit EXCEPT ![g] = "own"]
    /\ hp' = [hp EXCEPT ![g] = @ - 1]
    /\ c2s' = IF "passon" \in Fixes
              THEN [c2s EXCEPT ![g] = Append(Append(@, [k |-> "ans", h |-> g, v |-> "applied", s |-> hp[g] - 1]),
                                              [k |-> "word", s |-> hp[g] - 1])]
              ELSE Send(g, [k |-> "word", s |-> hp[g] - 1])
    /\ UNCHANGED <<view, word, sOwner, lastRun, pend, s2c, claims, releases>>

(* g offers to run it (NpcClaims: its player fights it, or nobody runs it). *)
Claim(g) ==
    /\ g \in Claimers /\ claims < MaxClaims /\ view[g] # g
    /\ c2s' = Send(g, [k |-> "claim"])
    /\ claims' = claims + 1
    /\ UNCHANGED <<view, hp, word, hit, sOwner, lastRun, pend, s2c, releases>>

(* g lets go of it (no longer loaded, its player far): not run here from now. *)
Release(g) ==
    /\ releases < MaxReleases /\ view[g] = g
    /\ view' = [view EXCEPT ![g] = NoP]
    /\ word' = [word EXCEPT ![g] = hp[g]]
    /\ c2s' = Send(g, [k |-> "release"])
    /\ releases' = releases + 1
    /\ UNCHANGED <<hp, hit, sOwner, lastRun, pend, s2c, claims>>

(* A hit unanswered: given back after LOST_AFTER, once nothing about it is on its way. *)
About(m, h) == m.k \in {"hit", "blow", "ans"} /\ m.h = h
OnItsWay(h) == \E g \in Games : (\E i \in 1..Len(c2s[g]) : About(c2s[g][i], h)) \/ (\E i \in 1..Len(s2c[g]) : About(s2c[g][i], h))
Lost(h) ==
    /\ hit[h] = "flight" /\ ~OnItsWay(h)
    /\ hit' = [hit EXCEPT ![h] = "given"]
    /\ hp' = [hp EXCEPT ![h] = word[h]]
    /\ UNCHANGED <<view, word, sOwner, lastRun, pend, c2s, s2c, claims, releases>>

(* ---- the server ---- *)

(* Nothing else on its way: no message to any game, none from a game but g (whose claim is read now). *)
Quiet(g) == \A x \in Games : s2c[x] = <<>> /\ (x # g => c2s[x] = <<>>)

ToAll(m) == [x \in Games |-> Append(s2c[x], m)]
ToOthers(g, m) == [x \in Games |-> IF x = g THEN s2c[x] ELSE Append(s2c[x], m)]
To(x, m) == [s2c EXCEPT ![x] = Append(@, m)]

(* The hitters' blows as "blow" messages, in some order (one blow each in a run). *)
RECURSIVE SeqOf(_)
SeqOf(S) == IF S = {} THEN <<>> ELSE LET x == CHOOSE y \in S : TRUE IN <<x>> \o SeqOf(S \ {x})
Blows(S) == [i \in 1..Len(SeqOf(S)) |-> [k |-> "blow", h |-> SeqOf(S)[i]]]

Server(g) ==
    /\ c2s[g] # <<>>
    /\ LET m == Head(c2s[g]) IN
       /\ c2s' = [c2s EXCEPT ![g] = Tail(@)]
       /\ CASE m.k = "hit" ->
                 /\ s2c' = IF sOwner = NoP THEN To(g, [k |-> "ans", h |-> g, v |-> "nobody", s |-> 0])
                           ELSE IF sOwner = g THEN To(g, [k |-> "ans", h |-> g, v |-> "yours", s |-> 0])
                           ELSE To(sOwner, m)
                 /\ UNCHANGED <<sOwner, lastRun, pend>>
            [] m.k = "ans" ->
                 \* the code (NpcFates::RouteAnswer): from the runner or the last runner, to the hitter (not back to
                 \* the game that sent it: its own blow). Fix "passon": an applied answer from the last runner is also
                 \* dealt by the runner now as the hitter's hit (kNpcHits), unless that is the hitter (its blow stands); and one from
                 \* the runner is kept until its health (pend), for a takeover before it
                 /\ LET toHitter == IF m.h # g THEN To(m.h, m) ELSE s2c IN
                    s2c' = IF sOwner = g THEN toHitter
                           ELSE IF lastRun = g
                           THEN IF "passon" \in Fixes /\ m.v = "applied" /\ sOwner \notin {NoP, m.h}
                                THEN [toHitter EXCEPT ![sOwner] = Append(@, [k |-> "blow", h |-> m.h])]
                                ELSE toHitter
                           ELSE s2c
                 /\ pend' = IF "passon" \in Fixes /\ sOwner = g /\ m.v = "applied" THEN pend \cup {m.h} ELSE pend
                 /\ UNCHANGED <<sOwner, lastRun>>
            [] m.k = "word" ->
                 /\ s2c' = IF sOwner = g THEN ToOthers(g, m) ELSE s2c
                 /\ pend' = IF sOwner = g THEN {} ELSE pend
                 /\ UNCHANGED <<sOwner, lastRun>>
            [] m.k = "claim" ->
                 \* NpcBook::Claim: nobody runs it: granted; a takeover: refused within TAKEOVER_COOLDOWN (5 s) of the
                 \* last hand-over, taken here to outlast every message that hand-over set off (Quiet)
                 IF sOwner # g /\ (sOwner = NoP \/ lastRun = NoP \/ Quiet(g))
                 THEN /\ sOwner' = g
                      /\ lastRun' = IF sOwner # NoP THEN sOwner ELSE lastRun
                      \* fix "passon": the blows its last runner dealt with no health said since, after the owner (NpcFates::
                      \* TakeUnsaid), not the claimant's own
                      /\ s2c' = [ToAll([k |-> "owner", o |-> g]) EXCEPT ![g] = @ \o Blows(pend \ {g})]
                      /\ pend' = {}
                 ELSE UNCHANGED <<sOwner, lastRun, pend, s2c>>
            [] m.k = "release" ->
                 IF sOwner = g
                 THEN /\ sOwner' = NoP
                      /\ pend' = {}
                      /\ lastRun' = g
                      /\ s2c' = ToAll([k |-> "owner", o |-> NoP])
                 ELSE UNCHANGED <<sOwner, lastRun, pend, s2c>>
    /\ UNCHANGED <<view, hp, word, hit, claims, releases>>

(* ---- a game hears the server ---- *)

Hear(g) ==
    /\ s2c[g] # <<>>
    /\ LET m == Head(s2c[g]) IN
       /\ s2c' = [s2c EXCEPT ![g] = Tail(@)]
       /\ CASE m.k = "hit" ->
                 \* NpcSync::Hits: dealt when we run it, the answer before the health; else kNotHere
                 IF view[g] = g
                 THEN /\ hp' = [hp EXCEPT ![g] = @ - 1]
                      /\ c2s' = [c2s EXCEPT ![g] = Append(Append(@, [k |-> "ans", h |-> m.h, v |-> "applied", s |-> hp[g] - 1]),
                                                      [k |-> "word", s |-> hp[g] - 1])]
                      /\ UNCHANGED <<view, word, hit>>
                 ELSE /\ c2s' = Send(g, [k |-> "ans", h |-> m.h, v |-> "nothere", s |-> 0])
                      /\ UNCHANGED <<view, hp, word, hit>>
            [] m.k = "blow" ->
                 \* fix "passon": a blow the last runner dealt after it lost the NPC, dealt by the runner as a hit
                 \* (NpcSync::Hits), answered and said like any other
                 IF view[g] = g
                 THEN /\ hp' = [hp EXCEPT ![g] = @ - 1]
                      /\ c2s' = [c2s EXCEPT ![g] = Append(Append(@, [k |-> "ans", h |-> m.h, v |-> "applied", s |-> hp[g] - 1]),
                                                      [k |-> "word", s |-> hp[g] - 1])]
                      /\ UNCHANGED <<view, word, hit>>
                 ELSE UNCHANGED <<view, hp, word, hit, c2s>>
            [] m.k = "ans" ->
                 \* CopyHealth::Copy::Answer: only for a hit still in flight (none once we run it: health.erase)
                 /\ IF hit[g] = "flight"
                    THEN IF m.v = "applied"
                         THEN /\ hit' = [hit EXCEPT ![g] = "applied"]
                              /\ word' = [word EXCEPT ![g] = m.s]
                              /\ hp' = [hp EXCEPT ![g] = m.s]
                         ELSE IF m.v = "yours"
                         THEN /\ hit' = [hit EXCEPT ![g] = "own"]
                              /\ UNCHANGED <<word, hp>>
                         ELSE /\ hit' = [hit EXCEPT ![g] = "given"]
                              /\ hp' = [hp EXCEPT ![g] = word[g]]
                              /\ UNCHANGED word
                    ELSE UNCHANGED <<hit, word, hp>>
                 /\ UNCHANGED <<view, c2s>>
            [] m.k = "word" ->
                 /\ IF view[g] # g
                    THEN /\ word' = [word EXCEPT ![g] = m.s]
                         /\ hp' = [hp EXCEPT ![g] = m.s - Flying(g)]
                    ELSE UNCHANGED <<word, hp>>
                 /\ UNCHANGED <<view, hit, c2s>>
            [] m.k = "owner" ->
                 \* NpcSync::Owners: ours now: run from the health the copy shows, our blow in flight standing,
                 \* our health said at once (Reporter reset); no longer ours: a copy at what it showed
                 /\ view' = [view EXCEPT ![g] = m.o]
                 /\ IF m.o = g /\ view[g] # g
                    THEN /\ hit' = IF hit[g] = "flight" THEN [hit EXCEPT ![g] = "own"] ELSE hit
                         /\ c2s' = Send(g, [k |-> "word", s |-> hp[g]])
                         /\ UNCHANGED <<hp, word>>
                    ELSE /\ word' = IF view[g] = g /\ m.o # g THEN [word EXCEPT ![g] = hp[g]] ELSE word
                         /\ UNCHANGED <<hp, hit, c2s>>
    /\ UNCHANGED <<sOwner, lastRun, pend, claims, releases>>

Next ==
    \E g \in Games :
        \/ HitCopy(g) \/ HitOwn(g) \/ Claim(g) \/ Release(g) \/ Lost(g)
        \/ Server(g) \/ Hear(g)

Spec == Init /\ [][Next]_vars

(* ---- what must hold ---- *)

AtRest ==
    /\ \A g \in Games : c2s[g] = <<>> /\ s2c[g] = <<>> /\ hit[g] # "flight"
    /\ sOwner # NoP

Dealt == Cardinality({h \in Games : hit[h] \in {"applied", "own"}})

(* At rest, the NPC's health is less every blow its hitter was told was dealt (or dealt itself), and only those:
   no blow lost, none counted twice. *)
BlowsCount == AtRest => hp[sOwner] = MaxHp - Dealt

(* At rest, every game shows the runner's health. *)
CopiesAgree == AtRest => \A g \in Games : hp[g] = hp[sOwner]
=============================================================================
