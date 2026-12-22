------------------------------- MODULE DrawLoop -------------------------------
(***************************************************************************)
(* One stand-in's or copy's weapon, drawn and put away as its friend's is: *)
(* the engine's weapon state and every rule that asks for a change of it   *)
(* (StandInRules::DrawFix and FinishWish, DrawWatchRules::Watch), run each *)
(* update. Time runs in steps of one second (DrawFix's grace of 1.5 s is   *)
(* two); an update that changes nothing is a stutter.                      *)
(*                                                                          *)
(* The engine's side (Actor::DrawWeaponMagicHands, +675930): an ask the    *)
(* graph takes sets drawing (sheathing) at once and only its animation's   *)
(* own event ends it; one it turns away leaves the actor wanting to; an    *)
(* ask while it is drawing (sheathing) already does nothing. A stagger, a  *)
(* knock-down or a seat may cut the animation off: its event never comes.  *)
(*                                                                          *)
(* Checked: once the friend, the graph and the cuts leave it alone, its    *)
(* weapon is as its friend's within Bound seconds.                         *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    Watches,      \* TRUE: a draw or a sheathe under way for LIMIT is ended, as the game ends its player's
    MaxTurns,     \* changes of the friend's drawn flag in a run
    MaxCuts,      \* animations cut off in a run
    MaxRefusals,  \* asks the graph turns away in a run
    Bound         \* the most seconds its weapon may be other than its friend's, left alone

GRACE == 2     \* DrawFix: settled wrong so long before it is told again
COOL == 3      \* ... and so long after the last time
LIMIT == 3     \* DrawWatchRules

None == 100    \* an unset time

States == {"sheathed", "wantDraw", "drawing", "drawn", "wantSheathe", "sheathing"}

VARIABLES
    friend,    \* its friend has the weapon out
    r,         \* the engine's state and the rules' fields
    wrong,     \* seconds its weapon has not been as its friend's with nothing done to it meanwhile
    turns, cuts, refusals

vars == <<friend, r, wrong, turns, cuts, refusals>>

Rec == [st : States, anim : BOOLEAN,               \* anim: the animation whose event ends st is on
        asked : BOOLEAN, since : (0..GRACE) \cup {None}, last : (0..COOL) \cup {None},  \* DrawFix
        seen : States, age : 0..LIMIT]             \* Watch

TypeOK ==
    /\ friend \in BOOLEAN
    /\ r \in Rec
    /\ wrong \in 0..(Bound + 1)
    /\ turns \in 0..MaxTurns /\ cuts \in 0..MaxCuts /\ refusals \in 0..MaxRefusals

Init ==
    /\ friend = FALSE
    /\ r = [st |-> "sheathed", anim |-> FALSE, asked |-> FALSE, since |-> None, last |-> None,
            seen |-> "sheathed", age |-> 0]
    /\ wrong = 0 /\ turns = 0 /\ cuts = 0 /\ refusals = 0

Min(a, b) == IF a < b THEN a ELSE b
Later(a, cap) == IF a = None THEN None ELSE Min(a + 1, cap)

Toward(st) == st \in {"wantDraw", "drawing", "drawn"}
AsFriend(st) == st = IF friend THEN "drawn" ELSE "sheathed"

(* DrawWeaponMagicHands: draw or put away; refuse: the graph turns the action away. *)
Told(q, draw, refuse) ==
    IF draw
    THEN IF q.st \in {"drawing", "drawn"} THEN q
         ELSE IF q.st = "wantSheathe" THEN [q EXCEPT !.st = "drawn", !.anim = FALSE]
         ELSE [q EXCEPT !.st = IF refuse THEN "wantDraw" ELSE "drawing", !.anim = ~refuse]
    ELSE IF q.st \in {"sheathing", "sheathed"} THEN q
         ELSE IF q.st = "wantDraw" THEN [q EXCEPT !.st = "sheathed", !.anim = FALSE]
         ELSE [q EXCEPT !.st = IF refuse THEN "wantSheathe" ELSE "sheathing", !.anim = ~refuse]

(* A second passes; an animation nothing cut off has come to its event. *)
Second(q) ==
    [q EXCEPT !.st = IF q.anim THEN (IF q.st = "drawing" THEN "drawn" ELSE "sheathed") ELSE q.st,
              !.anim = FALSE,
              !.since = Later(q.since, GRACE), !.last = Later(q.last, COOL), !.age = Min(q.age + 1, LIMIT)]

(* StandInRules::DrawFix::Due, and its ask. *)
Fix(q, refuse) ==
    IF Toward(q.st) = friend THEN [q EXCEPT !.asked = friend, !.since = None]
    ELSE IF q.asked # friend
    THEN Told([q EXCEPT !.asked = friend, !.since = None, !.last = 0], friend, refuse)
    ELSE IF q.st \notin {"drawn", "sheathed"} THEN [q EXCEPT !.since = None]
    ELSE LET q1 == IF q.since = None THEN [q EXCEPT !.since = 0] ELSE q IN
         IF q1.since < GRACE \/ (q1.last # None /\ q1.last < COOL) THEN q1
         ELSE Told([q1 EXCEPT !.last = 0, !.since = None], friend, refuse)

(* DrawWatchRules::Watch::Due, and ActionForceEquip: drawn, or sheathed when the graph would not take it. *)
Watch(q, taken) ==
    IF q.seen # q.st THEN [q EXCEPT !.seen = q.st, !.age = 0]
    ELSE IF ~Watches \/ q.st \notin {"drawing", "sheathing"} \/ q.age < LIMIT THEN q
    ELSE [q EXCEPT !.st = IF taken THEN "drawn" ELSE "sheathed", !.anim = FALSE, !.age = 0]

(* StandInRules::FinishWish: a want asked again with its friend's wish. *)
Finish(q, refuse) == IF q.st \in {"wantDraw", "wantSheathe"} THEN Told(q, friend, refuse) ELSE q

Update ==
    \E refuse, taken \in BOOLEAN :
        LET q == Finish(Watch(Fix(Second(r), refuse), taken), refuse)
            turned == refuse /\ q.st \in {"wantDraw", "wantSheathe"}
            missed == ~taken /\ q # Finish(Watch(Fix(Second(r), refuse), TRUE), refuse)
            left == ~turned /\ ~missed
        IN /\ (~left => refusals < MaxRefusals)
           /\ r' = q
           /\ refusals' = IF left THEN refusals ELSE refusals + 1
           /\ wrong' = IF ~left \/ AsFriend(q.st) THEN 0 ELSE Min(wrong + 1, Bound + 1)
           /\ UNCHANGED <<friend, turns, cuts>>

Turn ==   \* its friend draws or puts away
    /\ turns < MaxTurns
    /\ friend' = ~friend /\ turns' = turns + 1 /\ wrong' = 0
    /\ UNCHANGED <<r, cuts, refusals>>

Cut ==    \* staggered, knocked down or seated in the middle of it
    /\ cuts < MaxCuts /\ r.anim
    /\ r' = [r EXCEPT !.anim = FALSE] /\ cuts' = cuts + 1 /\ wrong' = 0
    /\ UNCHANGED <<friend, turns, refusals>>

Next == Update \/ Turn \/ Cut
Spec == Init /\ [][Next]_vars

EndsAsFriend == wrong <= Bound
=============================================================================
