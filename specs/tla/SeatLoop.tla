------------------------------- MODULE SeatLoop -------------------------------
(***************************************************************************)
(* One copy's seat (src/game/SitRules.h, SitRules::Seat::Step, run each    *)
(* tick by Furniture for a stand-in or an NPC copy): put it in the         *)
(* furniture its runner sits in, in rounds (activate, the console's        *)
(* activate at 2 s, the round over at 8 s, the next 5 s later, given up    *)
(* after 3), an engine stall getting in (past 6 s) ending its round, and   *)
(* out of any furniture it should not be in (the engine's getting up, then *)
(* quick stops, let go of after 2). Time runs in steps of one second (the  *)
(* rule's constants are whole seconds; a tick that changes nothing is a    *)
(* stutter). The engine's side is a choice at each step: it gets the actor *)
(* in or stalls (+7CCDB0, +7CCEA0 move the sit state on), gets it up, and  *)
(* (when allowed) seats it on its own: the copy's own AI picks a furniture *)
(* and sits (+7199E0 from +704C70 names it; the play +7246A0), or gets it  *)
(* up while its runner still sits.                                         *)
(*                                                                          *)
(* Checked: the acts the rule asks of the engine (activate, console,       *)
(* stand, quick, free) while its runner's sit does not change stay few.    *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    AIPicks,   \* TRUE: the copy's own AI may sit it in another furniture (state normal, none named)
    Ejects,    \* TRUE: the engine may get it up from the wanted furniture while its runner sits
    Starts,    \* how its runner may sit at the start: a subset of BOOLEAN (TRUE: sits)
    MaxWants,  \* changes of the runner's sit in a run
    Bound,     \* the most acts allowed between two changes of the runner's sit
    Fixes      \* suggested fixes (README): a subset of {"keeprounds", "stayfreed"}

\* SitRules.h's constants, in seconds and counts
READY == 1
CONSOLE_AFTER == 2
ROUND_LENGTH == 8
ROUND_GAP == 5
MAX_ROUNDS == 3
ENTRY_MAX == 6
STAND_WAIT == 3
QUICK_MAX == 2
SETTLE == 1    \* fix "keeprounds": its seat seen (an age, read only as set or not)

None == 100    \* an unset time (std::nullopt)

VARIABLES
    wanted,  \* its runner sits in a furniture found here (SeatFacts::wanted)
    state,   \* its sit state: "normal", "in" (getting in), "sat" (settled), "up" (getting up)
    furn,    \* the furniture its AI process names: "none", "wanted", "other"
    s,       \* the Seat's fields (ages in seconds since the time it holds; None: unset)
    acts,    \* acts asked since the runner's sit last changed (capped at Bound + 1)
    wants    \* changes of the runner's sit so far

vars == <<wanted, state, furn, s, acts, wants>>

Min(a, b) == IF a < b THEN a ELSE b

SeatRec == [givenUp : BOOLEAN, standTried : BOOLEAN, freed : BOOLEAN, stallFreed : BOOLEAN,
            outQuicks : 0..QUICK_MAX, rounds : 0..MAX_ROUNDS, step : 0..2,
            roundAge : (0..ROUND_LENGTH) \cup {None}, nextWait : (0..ROUND_GAP) \cup {None},
            enterAge : (0..ENTRY_MAX) \cup {None}, outAge : (0..STAND_WAIT) \cup {None},
            quickAge : {0, 1, None}, seatedAge : (0..SETTLE) \cup {None}]

Fresh == [givenUp |-> FALSE, standTried |-> FALSE, freed |-> FALSE, stallFreed |-> FALSE,
          outQuicks |-> 0, rounds |-> 0, step |-> 0, roundAge |-> None, nextWait |-> None,
          enterAge |-> None, outAge |-> None, quickAge |-> None, seatedAge |-> None]

TypeOK ==
    /\ wanted \in BOOLEAN
    /\ state \in {"normal", "in", "sat", "up"}
    /\ furn \in {"none", "wanted", "other"}
    /\ s \in SeatRec
    /\ acts \in 0..(Bound + 1)
    /\ wants \in 0..MaxWants

Init ==
    /\ wanted \in Starts
    /\ state = "normal"
    /\ furn = "none"
    /\ s = Fresh
    /\ acts = 0
    /\ wants = 0

(* ---- Seat::Step, as the code has it ---- *)

Act(r, a) == [s |-> r, act |-> a]

(* Quick: at once, no more than once each QUICK_EVERY (1 s: once a step). *)
Quick(r) == IF r.quickAge = 0 THEN Act(r, "none") ELSE Act([r EXCEPT !.quickAge = 0], "quick")

(* EndRound: the next after ROUND_GAP, none after MAX_ROUNDS. *)
EndRound(r) ==
    LET n == r.rounds + 1 IN
    [r EXCEPT !.roundAge = None, !.step = 0, !.rounds = Min(n, MAX_ROUNDS),
              !.givenUp = (r.givenUp \/ n >= MAX_ROUNDS), !.nextWait = IF n >= MAX_ROUNDS THEN r.nextWait ELSE ROUND_GAP]

(* Out: the engine's getting up first, its update running for STAND_WAIT; then quick, let go of after QUICK_MAX. *)
OutStep(r0) ==
    IF r0.freed THEN Act(r0, "none")
    ELSE LET r1 == IF r0.outAge = None THEN [r0 EXCEPT !.outAge = 0] ELSE r0 IN
         IF ~r1.standTried /\ state \in {"sat", "up"}
         THEN Act([r1 EXCEPT !.standTried = TRUE, !.outAge = 0], IF state = "up" THEN "none" ELSE "stand")
         ELSE IF r1.standTried /\ r1.outAge < STAND_WAIT /\ state \in {"sat", "up"}
         THEN Act(r1, "none")
         ELSE IF r1.outQuicks >= QUICK_MAX
         THEN IF r1.quickAge = 0 THEN Act(r1, "none") ELSE Act([r1 EXCEPT !.freed = TRUE], "free")
         ELSE IF r1.quickAge = 0 THEN Act(r1, "none")
         ELSE Act([r1 EXCEPT !.quickAge = 0, !.outQuicks = r1.outQuicks + 1], "quick")

Reset(r) == [r EXCEPT !.roundAge = None, !.nextWait = None, !.step = 0, !.enterAge = None]

Step(r) ==
    LET inW == furn = "wanted"
        occ == inW \/ (furn = "other" /\ state # "normal")
        inO == furn = "other" /\ occ
        seated == wanted /\ inW /\ state = "sat"
    IN IF inO \/ (~wanted /\ (occ \/ state # "normal"))
       THEN LET n == IF wanted /\ r.roundAge # None THEN r.rounds + 1 ELSE r.rounds
                r0 == [Reset(r) EXCEPT !.rounds = Min(n, MAX_ROUNDS), !.givenUp = (r.givenUp \/ n >= MAX_ROUNDS),
                                       !.seatedAge = None]
            IN OutStep(r0)
       ELSE LET keep == "stayfreed" \in Fixes /\ ~wanted
                r0 == [r EXCEPT !.outAge = None, !.standTried = (keep /\ r.standTried),
                                !.outQuicks = IF keep THEN r.outQuicks ELSE 0,
                                !.freed = IF keep THEN r.freed ELSE FALSE]
            IN IF ~wanted
               THEN Act([Reset(r0) EXCEPT !.givenUp = FALSE, !.stallFreed = FALSE, !.rounds = 0, !.seatedAge = None], "none")
               ELSE IF seated
               THEN IF "keeprounds" \in Fixes
                    THEN \* a seat counts as a round; rounds start over only when its runner's sit changes
                         IF r0.seatedAge = None
                         THEN Act([EndRound(Reset(r0)) EXCEPT !.seatedAge = 0, !.nextWait = None], "none")
                         ELSE Act(r0, "none")
                    ELSE Act([Reset(r0) EXCEPT !.rounds = 0, !.givenUp = FALSE, !.stallFreed = FALSE], "none")
               ELSE LET r1 == [r0 EXCEPT !.seatedAge = None] IN
                    IF inW /\ state = "in"
                    THEN IF r1.stallFreed THEN Act(r1, "none")
                         ELSE LET r2 == IF r1.enterAge = None THEN [r1 EXCEPT !.enterAge = 0] ELSE r1 IN
                              IF r2.enterAge < ENTRY_MAX THEN Act(r2, "none")
                              ELSE LET e == EndRound([r2 EXCEPT !.enterAge = None]) IN
                                   IF e.givenUp THEN Act([e EXCEPT !.stallFreed = TRUE], "free")
                                   ELSE Quick(e)
                    ELSE LET r2 == [r1 EXCEPT !.enterAge = None] IN
                         IF state = "up" \/ r2.givenUp THEN Act(r2, "none")
                         ELSE IF r2.roundAge = None
                         THEN IF r2.nextWait # None /\ r2.nextWait > 0 THEN Act(r2, "none")
                              ELSE Act([r2 EXCEPT !.roundAge = 0, !.step = 1], "activate")
                         ELSE IF r2.step = 1 /\ r2.roundAge >= CONSOLE_AFTER
                         THEN Act([r2 EXCEPT !.step = 2], "console")
                         ELSE IF r2.roundAge >= ROUND_LENGTH
                         THEN Act(EndRound(r2), "none")
                         ELSE Act(r2, "none")

(* A second passes: each age grows (capped where the rule stops reading it). *)
Age(a, cap) == IF a = None THEN None ELSE Min(a + 1, cap)
Later(r) ==
    [r EXCEPT !.roundAge = Age(r.roundAge, ROUND_LENGTH),
              !.enterAge = Age(r.enterAge, ENTRY_MAX),
              !.outAge = Age(r.outAge, STAND_WAIT),
              !.quickAge = Age(r.quickAge, 1),
              !.seatedAge = Age(r.seatedAge, SETTLE),
              !.nextWait = IF r.nextWait = None THEN None ELSE IF r.nextWait > 0 THEN r.nextWait - 1 ELSE 0]

(* The tick: a second later, Step, and the act's first effect in the engine. *)
Tick ==
    LET res == Step(Later(s)) IN
    /\ s' = res.s
    /\ acts' = IF res.act = "none" THEN acts ELSE Min(acts + 1, Bound + 1)
    /\ CASE res.act \in {"activate", "console"} ->
              \* the engine starts getting it in (its AI process names the furniture: +7246A0)
              IF state = "normal" THEN state' = "in" /\ furn' = "wanted" ELSE UNCHANGED <<state, furn>>
         [] res.act = "stand" ->
              IF state = "sat" THEN state' = "up" /\ UNCHANGED furn ELSE UNCHANGED <<state, furn>>
         [] res.act \in {"quick", "free"} ->
              state' = "normal" /\ furn' = "none"
         [] OTHER -> UNCHANGED <<state, furn>>
    /\ UNCHANGED <<wanted, wants>>

(* ---- the engine and the runner ---- *)

Enter ==        \* the furniture's enter animation event: in
    /\ state = "in" /\ furn # "none"
    /\ state' = "sat"
    /\ UNCHANGED <<wanted, furn, s, acts, wants>>

GetUp ==        \* up and out
    /\ state = "up"
    /\ state' = "normal" /\ furn' = "none"
    /\ UNCHANGED <<wanted, s, acts, wants>>

Eject ==        \* its own AI gets it up from the wanted furniture
    /\ Ejects /\ state = "sat" /\ furn = "wanted"
    /\ state' = "up"
    /\ UNCHANGED <<wanted, furn, s, acts, wants>>

AIPick ==       \* its own AI picks another furniture, walks there and starts to sit
    /\ AIPicks /\ state = "normal" /\ furn = "none"
    /\ furn' = "other" /\ state' = "in"
    /\ UNCHANGED <<wanted, s, acts, wants>>

Runner ==       \* its runner sits down or gets up
    /\ wants < MaxWants
    /\ wanted' = ~wanted
    /\ wants' = wants + 1
    /\ acts' = 0
    /\ UNCHANGED <<state, furn, s>>

Next == Tick \/ Enter \/ GetUp \/ Eject \/ AIPick \/ Runner

Spec == Init /\ [][Next]_vars

(* While the runner's sit stays as it is, the rule asks the engine for a few acts at most, never without end. *)
ActsBounded == acts <= Bound
=============================================================================
