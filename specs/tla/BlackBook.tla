------------------------------- MODULE BlackBook -------------------------------
(***************************************************************************)
(* One player's way into Apocrypha and home again, through saves and loads *)
(* (src/game/Apocrypha.cpp LookReader and BeforeMove, ApocryphaRules.h     *)
(* Reader, src/game/Bring.cpp, src/game/Crossings.cpp).                    *)
(*                                                                          *)
(* The game's part, read in its scripts (DLC2BookDungeonController): a     *)
(* read book takes the controls. Its reader, held by an alias and in       *)
(* Apocrypha, is moved to a marker and then let go of. Somebody else on    *)
(* Solstheim has the marker put where they stand, is held, and is moved    *)
(* in. For anybody else the book moves nobody. Then the controls are given *)
(* back. Until the first book is read the marker lies in a cell of markers *)
(* with no way out ("limbo"). A save keeps all of it, the script's place   *)
(* and its calls under way too, but for the reader where the quest does    *)
(* not run (seen in a game); what our plugin remembers begins anew.        *)
(*                                                                          *)
(* Our part: a move to a friend puts the marker where our player stands    *)
(* first; who is in Apocrypha and not held is held, in a session only; who *)
(* is held and has been away for 30 s of play is let go of.                *)
(*                                                                          *)
(* Not here: Miraak's fight and the flying ride to it, where nobody is held *)
(* until his book rises;                                                   *)
(* the crash or the refusal of a save's load, which is no order of events. *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    Follows,      \* a move of ours takes our player to a friend in Apocrypha, or out of it
    OtherWayIn,   \* something else puts our player there with the marker left alone: a stage shared with a friend near by
    SlowExit,     \* the 30 s of play may pass while the book's script is still at work
    BookFrees,    \* the book is one that gives the controls back
    QuestRuns,    \* the books' quest runs, begun by the main story on Solstheim: else a save does not keep whom its alias holds
    HoldsAlone,   \* fix: who is not held is held without a session too
    Waits,        \* fix: nobody is held or let go of while the book's script is at work (it holds the controls)
    MendsMarker,  \* fix: in Apocrypha with the marker in limbo, it is put at a place on Solstheim
    MendsPlace,   \* fix: a player who stands in limbo is moved to a place on Solstheim
    Broken        \* begins in a save that is already stuck

VARIABLES
    place,    \* "sol": on Solstheim; "far": elsewhere; "apo"; "limbo"
    marker,   \* where the way home leads: "sol", "far" or "limbo"
    held,     \* the alias holds our player
    ctrl,     \* the controls are ours
    step,     \* the book's script: "idle", "decide", "in", "go", "home", "clear", "end"
    ask,      \* a call of ours the script machine has not made yet: "none", "hold", "letgo"
    session,
    save      \* the last save, or <<>>

world == <<place, marker, held, ctrl, step, ask>>
vars == <<place, marker, held, ctrl, step, ask, session, save>>

TypeOK ==
    /\ place \in {"sol", "far", "apo", "limbo"}
    /\ marker \in {"sol", "far", "limbo"}
    /\ held \in BOOLEAN /\ ctrl \in BOOLEAN /\ session \in BOOLEAN
    /\ step \in {"idle", "decide", "in", "go", "home", "clear", "end"}
    /\ ask \in {"none", "hold", "letgo"}

Init ==
    /\ ctrl = TRUE /\ step = "idle" /\ ask = "none" /\ save = <<>>
    /\ IF Broken
       THEN /\ session = FALSE
            /\ \/ place = "apo" /\ marker \in {"sol", "limbo"} /\ held = FALSE
               \/ place = "apo" /\ marker = "limbo" /\ held = TRUE
               \/ place = "limbo" /\ marker = "limbo" /\ held = FALSE
       ELSE place \in {"sol", "far"} /\ marker = "limbo" /\ held = FALSE /\ session \in BOOLEAN

------------------------------------------------------------------------------
(* The game's: the book's script, a step at a time; anything may come in between. *)

Read ==
    /\ step = "idle" /\ ctrl /\ place # "limbo"
    /\ ctrl' = FALSE /\ step' = "decide"
    /\ UNCHANGED <<place, marker, held, ask, session, save>>

Decide ==
    /\ step = "decide"
    /\ IF held /\ place = "apo" THEN step' = "home" /\ UNCHANGED marker
       ELSE IF place = "sol" THEN step' = "in" /\ marker' = "sol"
       ELSE step' = "end" /\ UNCHANGED marker
    /\ UNCHANGED <<place, held, ctrl, ask, session, save>>

Hold == step = "in" /\ held' = TRUE /\ step' = "go" /\ UNCHANGED <<place, marker, ctrl, ask, session, save>>
GoIn == step = "go" /\ place' = "apo" /\ step' = "end" /\ UNCHANGED <<marker, held, ctrl, ask, session, save>>
GoHome == step = "home" /\ place' = marker /\ step' = "clear" /\ UNCHANGED <<marker, held, ctrl, ask, session, save>>
LetGo == step = "clear" /\ held' = FALSE /\ step' = "end" /\ UNCHANGED <<place, marker, ctrl, ask, session, save>>
End == step = "end" /\ ctrl' = BookFrees /\ step' = "idle" /\ UNCHANGED <<place, marker, held, ask, session, save>>

Script == Decide \/ Hold \/ GoIn \/ GoHome \/ LetGo \/ End

(* On foot, by boat or by fast travel. *)
Walk ==
    /\ step = "idle" /\ ctrl /\ place \in {"sol", "far"}
    /\ place' = IF place = "sol" THEN "far" ELSE "sol"
    /\ UNCHANGED <<marker, held, ctrl, step, ask, session, save>>

------------------------------------------------------------------------------
(* Ours. *)

(* Bring::Move and Crossings: Apocrypha::BeforeMove, then the move. Not while the controls are taken. *)
Follow ==
    /\ Follows /\ session /\ step = "idle" /\ ctrl /\ place \in {"sol", "far"}
    /\ marker' = place /\ place' = "apo"
    /\ UNCHANGED <<held, ctrl, step, ask, session, save>>

FollowOut ==
    /\ Follows /\ session /\ step = "idle" /\ ctrl /\ place = "apo"
    /\ place' \in {"sol", "far"}
    /\ UNCHANGED <<marker, held, ctrl, step, ask, session, save>>

TakenIn ==
    /\ OtherWayIn /\ session /\ step = "idle" /\ place \in {"sol", "far"}
    /\ place' = "apo"
    /\ UNCHANGED <<marker, held, ctrl, step, ask, session, save>>

(* Reader::Look, kHold *)
AskHold ==
    /\ (session \/ HoldsAlone) /\ place = "apo" /\ ~held /\ ask = "none" /\ (Waits => step = "idle")
    /\ ask' = "hold"
    /\ UNCHANGED <<place, marker, held, ctrl, step, session, save>>

(* Reader::Look, kLetGo after AWAY *)
AskLetGo ==
    /\ held /\ place # "apo" /\ ask = "none" /\ (SlowExit \/ step = "idle") /\ (Waits => step = "idle")
    /\ ask' = "letgo"
    /\ UNCHANGED <<place, marker, held, ctrl, step, session, save>>

(* The script machine makes our call, later. *)
Called ==
    /\ ask # "none"
    /\ held' = (ask = "hold") /\ ask' = "none"
    /\ UNCHANGED <<place, marker, ctrl, step, session, save>>

MendMarker ==
    /\ MendsMarker /\ place = "apo" /\ marker = "limbo"
    /\ marker' = "sol"
    /\ UNCHANGED <<place, held, ctrl, step, ask, session, save>>

MendPlace ==
    /\ MendsPlace /\ place = "limbo" /\ step = "idle"
    /\ place' = "sol"
    /\ UNCHANGED <<marker, held, ctrl, step, ask, session, save>>

Ours == AskHold \/ AskLetGo \/ Called \/ MendMarker \/ MendPlace

------------------------------------------------------------------------------
Join == ~session /\ session' = TRUE /\ UNCHANGED <<place, marker, held, ctrl, step, ask, save>>
Leave == session /\ session' = FALSE /\ UNCHANGED <<place, marker, held, ctrl, step, ask, save>>

(* Any save, the book's own autosave too. *)
SaveGame == save' = world /\ UNCHANGED <<place, marker, held, ctrl, step, ask, session>>

(* In the session that goes on, or alone. *)
LoadGame ==
    /\ save # <<>>
    /\ place' = save[1] /\ marker' = save[2] /\ held' = (save[3] /\ QuestRuns) /\ ctrl' = save[4] /\ step' = save[5] /\ ask' = save[6]
    /\ session' \in {session, FALSE}
    /\ UNCHANGED save

Next == Read \/ Script \/ Walk \/ Follow \/ FollowOut \/ TakenIn \/ Ours \/ Join \/ Leave \/ SaveGame \/ LoadGame

(* AskHold is strong: we look every half second and a book waits 1.5 s before it takes the controls, so a   *)
(* player who reads again and again cannot keep every look away.                                          *)
Spec == Init /\ [][Next]_vars
        /\ WF_vars(Script) /\ SF_vars(AskHold) /\ WF_vars(Called) /\ WF_vars(MendMarker) /\ WF_vars(MendPlace)

------------------------------------------------------------------------------
(* Nothing is under way, and nothing of ours is about to help. *)
Rests ==
    /\ step = "idle" /\ ask = "none"
    /\ ~(place = "apo" /\ ~held /\ (session \/ HoldsAlone))
    /\ ~(MendsMarker /\ place = "apo" /\ marker = "limbo")
    /\ ~(MendsPlace /\ place = "limbo")

(* In Apocrypha the book must take our player home, and home is no room without a door. *)
NoDeadEnd == Rests => (place # "limbo" /\ (place = "apo" => held /\ marker # "limbo"))
ControlsAreBack == step = "idle" => ctrl

(* A save that is stuck is loaded, and not loaded again and again for ever: it comes right by itself. *)
WayOut == place # "limbo" /\ (place = "apo" => held /\ marker # "limbo")
ComesRight == <>[][~LoadGame]_vars => <>WayOut
=============================================================================
