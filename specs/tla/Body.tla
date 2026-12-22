--------------------------------- MODULE Body ---------------------------------
(***************************************************************************)
(* One copy's body (a friend's stand-in): the engine's part and ours, turn *)
(* by turn. A frame is our turn (RemotePlayers::UpdateHook and the seat    *)
(* rules' tick), then the engine's (the character controller's update).    *)
(* The friend walks, jumps, swims, rides and sits; its motion states and   *)
(* its ride or sit come on their own, each heard at any later time or, when*)
(* it changed again first, never (late, lost, in bursts).                   *)
(*                                                                         *)
(* The engine's part, each step read in the game (rows in BodyTable):      *)
(*   ctl, want  the controller's state and wanted state (+0x21C): Step     *)
(*   graph      bInJumpState: "jump" (the fall loop, left only by a        *)
(*              landing) and "land" (ends by itself) both read 1           *)
(*   high       nothing under it (the controller's support flag is off)    *)
(*   bit, swam  the swimming bit; the swim start action performed, which   *)
(*              SetSwimming +6AE890 does only when it changes the bit      *)
(*   seat, on   its sit state, and what it is getting on, in or off. A     *)
(*              horse is asked for (wants, in, sat: the engine's own way); *)
(*              a chair we put it in at once (Put, +678B10)                *)
(*   held       its furniture's reservation, let go of by the process's    *)
(*              own setter only (+7246A0 to 0, through +736480)            *)
(* Ours: driver (who moved it last), shown (this jump asked already),      *)
(* tries, gaveUp (the seat rules' rounds).                                 *)
(*                                                                         *)
(* Old = {} is the engine-driven body: what the code is meant to do, not   *)
(* what every part of it does yet (README, Body). Each word in Old puts    *)
(* one old behaviour back, and TLC must then find its fault.               *)
(***************************************************************************)
EXTENDS Naturals, BodyTable

CONSTANTS
    Old,         \* a subset of {"placeair", "noland", "swimbit", "askanyway", "cellmove", "rawfree", "wantstays", "quickride", "linealone"}
    MaxChanges,  \* the friend's changes, and ledges walked off, in a run
    MaxRemakes,  \* times the copy is made again (a rejoin, a save) or its friend leaves
    MaxTries     \* the seat rules' rounds (RideRules::MAX_ROUNDS, SitRules::MAX_ROUNDS)

VARIABLES
    f, fs,   \* the friend: "walk", "jump", "swim"; its seat: "none", "ride", "sit"
    m, w,    \* the same as last heard here
    b,       \* the copy's body (BodyRec)
    d,       \* how deep it stands here, at the water's edge (Depths)
    asked,   \* its swim's starts and stops since its friend's swimming was last heard to change (capped at 2)
    o,       \* our books on it: [shown, tries, gaveUp]
    here,    \* the copy is in the world
    turn,    \* whose turn in the frame: "ours", "engine"
    frames,  \* frames in a row that ended in a one-frame row of Limits (capped at 2)
    bad,     \* what a mount, dismount, sit or stand was asked in and should not have been: "air", "jump" (the graph's)
    changes, remakes

vars == <<f, fs, m, w, b, d, asked, o, here, turn, frames, bad, changes, remakes>>
friend == <<f, fs>>
heard == <<m, w>>
budget == <<changes, remakes>>
edge == <<d, asked>>

(* The friend goes in and out of the water at the line itself (WaterRules::SWIM_IN): just past it, 3, or just short of   *)
(* it, 2. The copy's own depth is that or one off it either way, from frame to frame (SWIM_NEAR, SWIM_RIPPLE: a step is  *)
(* at most the two of them together, so past the margins is two steps from the line, 0 and 5), and up to a state behind.  *)
Depths == 0..5
Line == 3
DepthOf(motion) == IF motion = "swim" THEN 3 ELSE 2

BodyRec == [ctl : {"ground", "jump", "air", "swim"}, want : {"none", "ground", "jump", "swim"},
            graph : {"walk", "jump", "land"}, high : BOOLEAN, bit : BOOLEAN, swam : BOOLEAN,
            seat : {"none", "wants", "in", "sat", "up"}, on : {"none", "horse", "chair"}, held : BOOLEAN,
            driver : {"engine", "placed", "none"}]

TypeOK ==
    /\ f \in {"walk", "jump", "swim"} /\ m \in {"walk", "jump", "swim"}
    /\ fs \in {"none", "ride", "sit"} /\ w \in {"none", "ride", "sit"}
    /\ b \in BodyRec /\ d \in Depths /\ asked \in 0..2
    /\ o \in [shown : BOOLEAN, tries : 0..MaxTries, gaveUp : BOOLEAN]
    /\ here \in BOOLEAN /\ bad \subseteq {"air", "jump"} /\ turn \in {"ours", "engine"} /\ frames \in 0..2
    /\ changes \in 0..MaxChanges /\ remakes \in 0..MaxRemakes

New(high) == [ctl |-> "ground", want |-> "none", graph |-> "walk", high |-> high, bit |-> FALSE, swam |-> FALSE,
              seat |-> "none", on |-> "none", held |-> FALSE, driver |-> "placed"]
NewBooks == [shown |-> FALSE, tries |-> 0, gaveUp |-> FALSE]

Init ==
    /\ f = "walk" /\ fs = "none" /\ m = "walk" /\ w = "none"
    /\ b = [New(FALSE) EXCEPT !.driver = "engine"] /\ o = NewBooks /\ d = 2 /\ asked = 0
    /\ here = TRUE /\ turn = "ours" /\ frames = 0 /\ bad = {}
    /\ changes = 0 /\ remakes = 0

(* ---- the table's rows, read of a body ---- *)

Is(word, value) == word = "-" \/ word = value
Row(r, x) ==
    /\ Is(r[2], x.driver) /\ Is(r[3], x.ctl) /\ Is(r[4], IF x.graph = "walk" THEN "0" ELSE "1")
    /\ Is(r[5], IF x.bit THEN "1" ELSE "0") /\ Is(r[6], x.seat)
    /\ Is(r[7], IF x.on = "horse" /\ x.seat # "none" THEN "1" ELSE "0")
OneFrame == {r \in Limits : r[8] <= 50}
LongNames == {r[1] : r \in Limits \ OneFrame}
In(name) == here /\ \E r \in Limits : r[1] = name /\ Row(r, b)

(* ---- the friend, and what of it is heard ---- *)

FriendMoves ==
    /\ changes < MaxChanges /\ fs = "none"
    /\ f' \in {"walk", "jump", "swim"} \ {f}
    /\ f = "swim" => f' = "walk"          \* no jump out of the water
    /\ changes' = changes + 1
    /\ UNCHANGED <<fs, edge, heard, b, o, here, turn, frames, bad, remakes>>

FriendLands ==
    /\ f = "jump" /\ f' = "walk"
    /\ UNCHANGED <<fs, edge, heard, b, o, here, turn, frames, bad, budget>>

FriendSeats ==      \* mounts, sits down, or gets off or up
    /\ changes < MaxChanges /\ f = "walk"
    /\ fs' \in (IF fs = "none" THEN {"ride", "sit"} ELSE {"none"})
    /\ changes' = changes + 1
    /\ UNCHANGED <<f, edge, heard, b, o, here, turn, frames, bad, remakes>>

HearMotion ==       \* StateBuffer: unreliable states, sent without end, so the last is always heard at last
    /\ m # f /\ m' = f
    /\ asked' = IF (m = "swim") # (m' = "swim") THEN 0 ELSE asked
    /\ UNCHANGED <<friend, w, b, d, o, here, turn, frames, bad, budget>>

HearSeat ==         \* Riding::Heard, Furniture::Heard: rounds start over
    /\ w # fs /\ w' = fs
    /\ o' = [o EXCEPT !.tries = 0, !.gaveUp = FALSE]
    /\ UNCHANGED <<friend, edge, m, b, here, turn, frames, bad, budget>>

(* ---- our turn ---- *)

(* Water::SwimPlaced (WaterRules::SwimFor), as Actor::Update +67A7E0 does it at +67B337 and +67B5DB. Old "swimbit":    *)
(* the bit written by hand; SetSwimming then finds no change, and the controller is never asked. Which side of the line   *)
(* it is on: its friend's word near it, the water past the margins, and what it was held a step further. Old           *)
(* "linealone": its own depth against the line.                                                                          *)
Wet(x) ==
    IF "swimbit" \in Old THEN m = "swim"
    ELSE IF "linealone" \in Old THEN d >= Line
    ELSE IF m = "swim" THEN d >= (IF x.bit THEN Line - 2 ELSE Line - 1)
    ELSE d >= (IF x.bit THEN Line + 1 ELSE Line + 2)
Swim(x) ==
    LET wet == Wet(x) IN
    IF "swimbit" \in Old THEN [x EXCEPT !.bit = wet]
    ELSE IF wet
    THEN IF ~x.bit THEN [x EXCEPT !.bit = TRUE, !.swam = TRUE, !.want = "swim"]
         ELSE IF x.ctl = "ground" THEN [x EXCEPT !.want = "swim"] ELSE x
    ELSE IF ~x.bit /\ x.ctl # "swim" THEN x
    ELSE [x EXCEPT !.bit = FALSE, !.swam = FALSE, !.want = IF x.ctl = "air" THEN x.want ELSE "ground"]

(* The landing asked of the graph once the controller stands: ActionLand (RemotePlayers' LandAction, Gait::LandOf).    *)
(* Old "noland": JumpLandEnd alone, which a graph in its fall loop turns away.                                          *)
Land(x) == IF x.graph = "jump" /\ x.ctl = "ground" /\ x.want = "none" /\ "noland" \notin Old
           THEN [x EXCEPT !.graph = "land"] ELSE x

(* On its feet, in the water or in the air: moved by the engine's step (ActorEngine::Move), put on its path for one    *)
(* frame now and then (EngineDrive::Check), and placed where it swims.                                                  *)
Free ==
    LET x == Swim(b)
        jumps == m = "jump" /\ ~o.shown /\ x.ctl = "ground" /\ x.graph = "walk" /\ ~x.bit
        y == IF jumps THEN [x EXCEPT !.graph = "jump", !.want = "jump"] ELSE Land(x)
        \* a fall shows itself in the graph (JumpFall), or not
        shows == {y} \cup (IF y.ctl = "air" /\ y.graph = "walk" THEN {[y EXCEPT !.graph = "jump"]} ELSE {})
        drivers == IF b.ctl = "swim" THEN {"placed"} ELSE IF b.driver = "placed" THEN {"engine"} ELSE {"engine", "placed"}
    IN IF "placeair" \in Old /\ m = "jump"
       THEN \* SetPosition each frame (Gait::EngineWalks off in the air): lifted, the controller asked nothing
            /\ b' = [b EXCEPT !.driver = "placed", !.high = TRUE, !.graph = IF o.shown THEN b.graph ELSE "jump"]
            /\ o' = [o EXCEPT !.shown = TRUE]
       ELSE /\ \E z \in shows, by \in drivers : b' = [z EXCEPT !.driver = by]
            /\ o' = [o EXCEPT !.shown = m = "jump" /\ (o.shown \/ jumps)]

(* Wanted in a seat and not in it (Riding::Boarding, Furniture::Held): not placed; it settles, then is asked.           *)
(* What the engine makes of a mount: +6ABE40 calls +6D3720, which refuses a rider in the air (+6747F0); one whose graph *)
(* is in a jump is taken, marked getting on, and never gets there.                                                       *)
Wrong(x) == (IF x.ctl = "air" THEN {"air"} ELSE {}) \cup (IF x.graph # "walk" THEN {"jump"} ELSE {})
Settled(x) == x.ctl = "ground" /\ ~x.high /\ x.graph = "walk" /\ ~x.bit /\ x.want = "none"
Tried(books) == [books EXCEPT !.tries = IF books.tries < MaxTries THEN books.tries + 1 ELSE books.tries,
                              !.gaveUp = books.tries + 1 >= MaxTries]
Shown == [o EXCEPT !.shown = m = "jump" /\ o.shown]
Mount == [b EXCEPT !.seat = "wants", !.on = "horse", !.driver = "none"]
(* +678B10: the chair's marker taken, its action started at its end, the sit state sat and the body at the marker, all  *)
(* in the call; or the action is refused (+6F2770) and it is out again (+6D2A40), nothing held: a round gone.           *)
Put == [b EXCEPT !.seat = "sat", !.on = "chair", !.held = TRUE, !.high = FALSE, !.driver = "none"]
PutNow == turn = "ours" /\ turn' = "engine" /\ b.seat = "none" /\ b' = Put
Board ==
    LET x == Land(Swim(b)) IN
    IF Settled(b) \/ "askanyway" \in Old
    THEN /\ bad' = bad \cup Wrong(b)
         /\ IF b.ctl = "air" THEN b' = [x EXCEPT !.driver = "none"] /\ o' = Shown
            ELSE IF w = "sit" THEN \/ b' = Put /\ o' = Shown
                                   \/ b' = [b EXCEPT !.driver = "none"] /\ o' = Tried(Shown)
            \* old "quickride": put in the saddle at once, past the engine's own getting on
            ELSE b' = (IF "quickride" \in Old THEN [Mount EXCEPT !.seat = "sat", !.high = FALSE] ELSE Mount) /\ o' = Shown
    ELSE b' = [x EXCEPT !.driver = "none"] /\ o' = Shown /\ UNCHANGED bad

(* In a seat: carried. Off it when its friend is: Actor::Dismount +6AC260 (refused getting on or off, and in a jump),  *)
(* or getting up +6D2A40(actor, 0).                                                                                     *)
Seated ==
    LET right == (w = "ride" /\ b.on = "horse") \/ (w = "sit" /\ b.on = "chair") IN
    /\ IF b.seat = "sat" /\ ~right
       THEN b' = [b EXCEPT !.seat = "up", !.driver = "none"] /\ bad' = bad \cup Wrong(b)
       ELSE b' = [b EXCEPT !.driver = "none"] /\ UNCHANGED bad
    /\ UNCHANGED o

Ours ==
    /\ here /\ turn = "ours" /\ turn' = "engine"
    /\ IF b.seat # "none" THEN Seated
       ELSE IF w # "none" /\ ~o.gaveUp THEN Board
       ELSE Free /\ UNCHANGED bad
    /\ asked' = IF b'.bit # b.bit /\ asked < 2 THEN asked + 1 ELSE asked
    /\ UNCHANGED <<friend, heard, d, here, frames, budget>>

(* Its round is over with it not in yet (ENTRY_MAX, ROUND_LENGTH): out at once, and given up after MaxTries. The        *)
(* reservation goes with it through +7246A0; old "rawfree": the sit state's bits set to 0 by hand, the seat still held. *)
RoundOver ==
    /\ here /\ b.seat \in {"wants", "in"}
    /\ b' = [b EXCEPT !.seat = "none", !.on = "none", !.held = b.held /\ "rawfree" \in Old]
    /\ o' = Tried(o)
    /\ UNCHANGED <<friend, edge, heard, here, turn, frames, bad, budget>>

(* ---- the water's edge ---- *)

Ripples ==          \* it moves with its friend, not quite as deep
    /\ here
    /\ d' \in {n \in Depths : n + 1 >= DepthOf(m) /\ n <= DepthOf(m) + 1} \ {d}
    /\ UNCHANGED <<friend, heard, b, asked, o, here, turn, frames, bad, budget>>
CatchesUp == Ripples /\ ~(d + 1 >= DepthOf(m) /\ d <= DepthOf(m) + 1)

(* ---- the engine's turn ---- *)

(* The controller's update: the state it is in, what is wanted of it, and what is under it. *)
Step(x) ==
    LET next ==
            CASE x.ctl = "ground" -> IF x.want \in {"jump", "swim"} THEN x.want ELSE IF x.high THEN "air" ELSE "ground"
              [] x.ctl = "jump" -> IF x.want = "ground" THEN "ground" ELSE "air"     \* +10C8030: any other want is lost
              [] x.ctl = "air" -> IF ~x.high THEN "ground" ELSE IF x.want = "swim" THEN "swim" ELSE "air"  \* +10C7CC0
              [] OTHER -> IF x.want = "ground" THEN "ground" ELSE "swim"
    IN [x EXCEPT !.ctl = next, !.want = "none",
                 !.high = IF next = "jump" THEN TRUE ELSE IF next = "swim" THEN FALSE ELSE x.high]

Engine ==
    /\ here /\ turn = "engine" /\ turn' = "ours"
    /\ b' = IF b.seat = "none" THEN Step(b) ELSE b
    /\ frames' = IF \E r \in OneFrame : Row(r, b') THEN (IF frames < 2 THEN frames + 1 ELSE 2) ELSE 0
    /\ UNCHANGED <<friend, edge, heard, o, here, bad, budget>>

ReachesGround ==    \* a fall ends: something is under it
    /\ here /\ b.ctl = "air" /\ b.high
    /\ b' = [b EXCEPT !.high = FALSE]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

LandingEnds ==      \* the graph's landing plays out and leaves the jump
    /\ here /\ b.graph = "land"
    /\ b' = [b EXCEPT !.graph = "walk"]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

StartsIn ==         \* the graph takes the action; old "wantstays": it never does, and no limit of the engine's ends that
    /\ here /\ b.seat = "wants" /\ b.graph = "walk" /\ "wantstays" \notin Old
    /\ b' = [b EXCEPT !.seat = "in"]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

GetsIn ==           \* the getting on or in is the graph's own: one in a jump turns it away
    /\ here /\ b.seat = "in" /\ b.graph = "walk"
    /\ b' = [b EXCEPT !.seat = "sat", !.high = FALSE]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

GetsUp ==           \* sit state 4 to 0, through +7246A0
    /\ here /\ b.seat = "up"
    /\ b' = [b EXCEPT !.seat = "none", !.on = "none", !.held = FALSE]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

Ledge ==            \* walks off something this game has
    /\ here /\ changes < MaxChanges /\ b.seat = "none" /\ b.ctl = "ground" /\ ~b.high
    /\ b' = [b EXCEPT !.high = TRUE] /\ changes' = changes + 1
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, remakes>>

(* Old "cellmove": CellKeep moves the ridden horse into the cell under it with +A5D370, which first calls +6D2A40 on an *)
(* actor; a horse holds the ride's interaction, so the ride ends (+78CCE0).                                              *)
CellMoves ==
    /\ "cellmove" \in Old /\ here /\ b.seat = "sat" /\ b.on = "horse"
    /\ b' = [b EXCEPT !.seat = "none", !.on = "none"]
    /\ UNCHANGED <<friend, edge, heard, o, here, turn, frames, bad, budget>>

(* ---- made again, gone ---- *)

(* A rejoin or a save: a new copy, placed where its friend is; in its friend's saddle that is above the ground. The old *)
(* one's seat is let go of (Furniture::Release) by the engine, or by hand (old "rawfree").                               *)
Remake ==
    /\ here /\ remakes < MaxRemakes /\ remakes' = remakes + 1
    /\ b' = [New(w = "ride" \/ m = "jump") EXCEPT !.held = b.held /\ "rawfree" \in Old]
    /\ o' = NewBooks /\ turn' = "ours" /\ frames' = 0 /\ asked' = 0
    /\ UNCHANGED <<friend, heard, d, here, bad, changes>>

Leave ==
    /\ here /\ remakes < MaxRemakes /\ remakes' = remakes + 1
    /\ here' = FALSE
    /\ b' = [New(FALSE) EXCEPT !.held = b.held /\ "rawfree" \in Old]
    /\ o' = NewBooks /\ turn' = "ours" /\ frames' = 0 /\ asked' = 0
    /\ UNCHANGED <<friend, heard, d, bad, changes>>

Next ==
    \/ FriendMoves \/ FriendLands \/ FriendSeats \/ HearMotion \/ HearSeat
    \/ Ours \/ RoundOver \/ Engine \/ Ripples
    \/ ReachesGround \/ LandingEnds \/ StartsIn \/ GetsIn \/ GetsUp \/ Ledge \/ CellMoves
    \/ Remake \/ Leave

Fair ==
    /\ WF_vars(FriendLands) /\ WF_vars(HearMotion) /\ WF_vars(HearSeat)
    /\ WF_vars(Ours) /\ WF_vars(Engine) /\ WF_vars(CatchesUp)
    /\ WF_vars(ReachesGround) /\ WF_vars(LandingEnds) /\ WF_vars(StartsIn) /\ WF_vars(GetsIn) /\ WF_vars(GetsUp)

Spec == Init /\ [][Next]_vars /\ Fair

(* ---- checked ---- *)

(* We never place it for more than a frame while its controller moves it. *)
NoTwoDrivers == frames <= 1

(* A mount, a dismount, a sit and a stand are asked only where the engine takes them and can finish them. *)
NotAskedInAir == "air" \notin bad
NotAskedInJump == "jump" \notin bad

(* However its friend's crossings are heard, the copy starts or stops its swim once for each at most. *)
OncePerCrossing == asked <= 1

(* A seat no copy is in is free. *)
LeftSeatIsFree == b.held => (here /\ b.seat # "none")

(* Every step of the controller and of the sit state is a row of the table, PutSteps' only where we put it in a seat. *)
Steps(set, from, to) == from = to \/ \E r \in set : r[1] = from /\ r[2] = to
StepsAreTheTables ==
    [][remakes' # remakes \/ (Steps(CtlSteps, b.ctl, b'.ctl) /\ (Steps(SeatSteps, b.seat, b'.seat)
                                                                  \/ (PutNow /\ Steps(PutSteps, b.seat, b'.seat))))]_vars

(* A rider in the saddle leaves it only by getting off, which is asked only once its friend is heard off. *)
RideEndsByGettingOff ==
    [][(remakes' = remakes /\ b.on = "horse" /\ b.seat = "sat") => b'.seat \in {"sat", "up"}]_vars

(* What the table lets hold for a moment only does end: a jump, a swim bit without the swim, a wanting, a getting in or up. *)
Ends(name) == In(name) ~> ~In(name)
LimitsEnd == \A name \in LongNames : Ends(name)
JumpEnds == Ends("jump never ended")
SwimIsTheEngines == Ends("swim bit alone")
WantingEnds == Ends("wanting a seat never ended")

(* A mount or a sit is done, given up, or no longer wanted. *)
SeatIsDoneOrGivenUp ==
    /\ (here /\ w = "ride") ~> (~here \/ w # "ride" \/ o.gaveUp \/ (b.seat = "sat" /\ b.on = "horse"))
    /\ (here /\ w = "sit") ~> (~here \/ w # "sit" \/ o.gaveUp \/ (b.seat = "sat" /\ b.on = "chair"))

(* Once the friend stays as it is, the copy comes to the same and stays: our idea of it and the engine's agree. *)
Agree ==
    here =>
        /\ m = f /\ w = fs
        /\ CASE fs = "ride" /\ ~o.gaveUp -> b.seat = "sat" /\ b.on = "horse"
             [] fs = "sit" /\ ~o.gaveUp -> b.seat = "sat" /\ b.on = "chair"
             [] f = "swim" -> b.seat = "none" /\ b.ctl = "swim" /\ b.bit /\ b.swam
             [] OTHER -> b.seat = "none" /\ b.ctl = "ground" /\ b.graph = "walk" /\ ~b.bit
SettlesTogether == <>[]Agree
=============================================================================
