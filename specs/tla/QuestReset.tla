------------------------------- MODULE QuestReset -------------------------------
(***************************************************************************)
(* The host-reset barrier of the shared quests: the host's game loads a    *)
(* save, its world is the session's from then on, and no quest word of the *)
(* world before may cross into it (docs/DESIGN.md, "Quests"). Worlds are   *)
(* numbered; every message carries, for the check only, the world it is    *)
(* of. The games really say no such number: the barrier is what keeps them *)
(* apart. One host, some friends; each way to and from the server is a     *)
(* reliable channel in order. Entries of a quest are not told apart: one   *)
(* report stands for any (QuestBook's merging is unit-tested).              *)
(*                                                                         *)
(* The code: QuestSync::Frame, Heard, HostReset, ResetEchoed, AfterLoad;   *)
(* the server's kQuestReset, kQuestResetSeen, kQuests, kQuestWorld and     *)
(* Welcome (common/Server.cpp). A game's Frame does nothing while it is on *)
(* a loading screen (LocalPlayer::InWorld), but the session's messages are *)
(* read all the same: so any time may pass between hearing and Frame.      *)
(*                                                                         *)
(* Not modelled: the host's ECHO_WAIT (10 s with no echo: it hears others  *)
(* again, said in its log), a friend's own past held back by its base and  *)
(* Apart (QuestRules), budgets and busy answers, a host that leaves.       *)
(***************************************************************************)
EXTENDS Naturals, Sequences

CONSTANTS
    Friends,     \* the friends' games
    First,       \* those in the session at the start; the rest join late
    MaxLoads,    \* the host's loads in a run
    MaxReports,  \* quest reports in a run, by any game
    Barrier,     \* FALSE: no resets owed and no echo waited for (before protocol 20)
    Fixes        \* suggested fixes (README): a subset of {"seeneach"}

Host == "host"

VARIABLES
    world,     \* the host's world
    say,       \* the host: sayWorld, its reset and snapshot are due
    out,       \* the host: resetsOut, its resets the server has not come back with
    joined,    \* the friends in the session
    of,        \* of[p]: the host's world a friend's game takes its quests to be of
    seenDue,   \* seenDue[p]: resets heard and not yet said heard (the code: a flag, one kQuestResetSeen for them all)
    owed,      \* owed[p]: the server's questResetsOwed
    session,   \* the world of the server's book: the last reset it handled
    book,      \* the worlds the book's entries are of
    toServer, toGame,   \* the channels, by game
    crossed,   \* a word of another world was made in a game
    loads, reports

vars == <<world, say, out, joined, of, seenDue, owed, session, book, toServer, toGame, crossed, loads, reports>>

Games == Friends \cup {Host}
Worlds == 0..MaxLoads

TypeOK ==
    /\ world \in Worlds /\ session \in Worlds /\ book \subseteq Worlds
    /\ say \in BOOLEAN /\ crossed \in BOOLEAN /\ joined \subseteq Friends
    /\ out \in 0..MaxLoads /\ of \in [Friends -> Worlds]
    /\ seenDue \in [Friends -> 0..MaxLoads] /\ owed \in [Friends -> 0..MaxLoads]

Init ==
    /\ world = 0 /\ say = FALSE /\ out = 0 /\ joined = First
    /\ of = [p \in Friends |-> 0] /\ seenDue = [p \in Friends |-> 0] /\ owed = [p \in Friends |-> 0]
    /\ session = 0 /\ book = {0}
    /\ toServer = [g \in Games |-> <<>>] /\ toGame = [g \in Games |-> <<>>]
    /\ crossed = FALSE /\ loads = 0 /\ reports = 0

Msg(kind, w) == [kind |-> kind, world |-> w]
(* a message to some games, in the channels c *)
Send(c, to, msg) == [g \in Games |-> IF g \in to THEN Append(c[g], msg) ELSE c[g]]

(* ---- the host's game ---- *)

HostLoads ==        \* AfterLoad
    /\ loads < MaxLoads
    /\ loads' = loads + 1 /\ world' = world + 1 /\ say' = TRUE
    /\ UNCHANGED <<out, joined, of, seenDue, owed, session, book, toServer, toGame, crossed, reports>>

HostSays ==         \* Frame: kQuestReset, then its world's quests (kQuestWorld)
    /\ say /\ say' = FALSE
    /\ toServer' = [toServer EXCEPT ![Host] = @ \o <<Msg("reset", world), Msg("world", world)>>]
    /\ out' = IF Barrier THEN out + 1 ELSE 0
    /\ UNCHANGED <<world, joined, of, seenDue, owed, session, book, toGame, crossed, loads, reports>>

HostReports ==      \* Frame: a stage done; after its reset, when one is due
    /\ ~say /\ reports < MaxReports /\ reports' = reports + 1
    /\ toServer' = [toServer EXCEPT ![Host] = Append(@, Msg("report", world))]
    /\ UNCHANGED <<world, say, out, joined, of, seenDue, owed, session, book, toGame, crossed, loads>>

HostHears ==
    /\ toGame[Host] # <<>>
    /\ LET msg == Head(toGame[Host]) IN
       /\ toGame' = [toGame EXCEPT ![Host] = Tail(@)]
       /\ IF msg.kind = "reset"
          THEN out' = (IF out > 0 THEN out - 1 ELSE 0) /\ UNCHANGED crossed      \* ResetEchoed
          ELSE \* Heard: a friend's word is not made between its new world and its reset's echo
               /\ crossed' = (crossed \/ (msg.world # world /\ ~(Barrier /\ (say \/ out > 0))))
               /\ UNCHANGED out
    /\ UNCHANGED <<world, say, joined, of, seenDue, owed, session, book, toServer, loads, reports>>

(* ---- a friend's game ---- *)

FriendHears(p) ==
    /\ toGame[p] # <<>>
    /\ LET msg == Head(toGame[p]) IN
       /\ toGame' = [toGame EXCEPT ![p] = Tail(@)]
       /\ IF msg.kind = "reset"
          THEN /\ of' = [of EXCEPT ![p] = msg.world]      \* HostReset
               /\ seenDue' = [seenDue EXCEPT ![p] = IF "seeneach" \in Fixes THEN @ + 1 ELSE 1]
               /\ UNCHANGED crossed
          ELSE crossed' = (crossed \/ msg.world # of[p]) /\ UNCHANGED <<of, seenDue>>
    /\ UNCHANGED <<world, say, out, joined, owed, session, book, toServer, loads, reports>>

FriendSaysSeen(p) ==    \* Frame, before any report
    /\ seenDue[p] > 0 /\ seenDue' = [seenDue EXCEPT ![p] = 0]
    /\ toServer' = [toServer EXCEPT ![p] = @ \o [i \in 1..seenDue[p] |-> Msg("seen", 0)]]
    /\ UNCHANGED <<world, say, out, joined, of, owed, session, book, toGame, crossed, loads, reports>>

FriendReports(p) ==     \* Frame: a stage done in its game
    /\ p \in joined /\ seenDue[p] = 0 /\ reports < MaxReports /\ reports' = reports + 1
    /\ toServer' = [toServer EXCEPT ![p] = Append(@, Msg("report", of[p]))]
    /\ UNCHANGED <<world, say, out, joined, of, seenDue, owed, session, book, toGame, crossed, loads>>

(* ---- the server ---- *)

FriendJoins(p) ==       \* Welcome, then sendQuests: the book as it is
    /\ p \notin joined /\ joined' = joined \cup {p}
    /\ of' = [of EXCEPT ![p] = session]
    /\ toGame' = IF book = {} THEN toGame ELSE [toGame EXCEPT ![p] = Append(@, Msg("word", CHOOSE x \in book : TRUE))]
    /\ UNCHANGED <<world, say, out, seenDue, owed, session, book, toServer, crossed, loads, reports>>

ServerHears(g) ==
    /\ toServer[g] # <<>>
    /\ LET msg == Head(toServer[g])
           stale == Barrier /\ g # Host /\ owed[g] > 0
       IN
       /\ toServer' = [toServer EXCEPT ![g] = Tail(@)]
       /\ CASE msg.kind = "reset" ->       \* the book cleared; told to the others, and back to the host
                 /\ book' = {} /\ session' = msg.world
                 /\ owed' = [p \in Friends |-> IF Barrier /\ p \in joined THEN owed[p] + 1 ELSE owed[p]]
                 /\ toGame' = Send(toGame, joined \cup {Host}, msg)
            [] msg.kind = "seen" ->
                 /\ owed' = [owed EXCEPT ![g] = IF @ > 0 THEN @ - 1 ELSE 0]
                 /\ UNCHANGED <<book, session, toGame>>
            [] stale ->                    \* a report of the world before: dropped
                 UNCHANGED <<book, session, toGame, owed>>
            [] OTHER ->                    \* kept and passed on (the host hears its own as its own)
                 /\ book' = book \cup {msg.world}
                 /\ toGame' = Send(toGame, (joined \cup {Host}) \ (IF g = Host THEN {Host} ELSE {}), Msg("word", msg.world))
                 /\ UNCHANGED <<session, owed>>
    /\ UNCHANGED <<world, say, out, joined, of, seenDue, crossed, loads, reports>>

Next ==
    \/ HostLoads \/ HostSays \/ HostReports \/ HostHears
    \/ \E p \in Friends : FriendHears(p) \/ FriendSaysSeen(p) \/ FriendReports(p) \/ FriendJoins(p)
    \/ \E g \in Games : ServerHears(g)

Spec == Init /\ [][Next]_vars

(* ---- checked ---- *)

(* The session's book holds the host's world only. *)
BookIsOfOneWorld == book \subseteq {session}

(* No game makes a word of another world than its own. *)
NoWordCrosses == ~crossed

(* With nothing on its way, the server drops no friend's reports: each reset was said heard. *)
AtRest == ~say /\ \A g \in Games : toServer[g] = <<>> /\ toGame[g] = <<>> /\ (g \in Friends => seenDue[g] = 0)
ReportsTakenAtRest == AtRest => \A p \in Friends : owed[p] = 0

(* ... and every game takes its quests to be of the host's world. *)
OneWorldAtRest == AtRest => session = world /\ out = 0 /\ \A p \in joined : of[p] = world
=============================================================================
