------------------------------- MODULE BodyTable -------------------------------
(***************************************************************************)
(* What one copy's body may do, as the engine has it: the one table that   *)
(* both the Body spec (TLC) and the trace check of a recorded game         *)
(* (tools/tla/tracecheck.ps1) read. There is no second copy to keep equal. *)
(*                                                                         *)
(* The trace check reads this file as text, so its form is fixed: one row  *)
(* a line, <<...>>, words in double quotes, whole numbers bare, no         *)
(* comment on a row's line. A line in a set it can't read fails it.        *)
(*                                                                         *)
(* The body's words, and describe's fields (docs/FASTLANE.md) they are:    *)
(*   ctl     charState: ground 0, jump 1, air 2, swim 5                    *)
(*   graph   inJumpState: "1" in a jump (fall and landing included), "0"   *)
(*   bit     swimming: the actor state's swimming bit                      *)
(*   seat    sit: none 0, wants 1 5, in 2 6, sat 3 7, up 4 8 (furniture,   *)
(*           saddle)                                                       *)
(* seatPuts, a count, is no word here: PutSteps, below.                    *)
(*   ride    mounted                                                       *)
(*   driver  driver: engine, placed, none                                  *)
(***************************************************************************)
EXTENDS Naturals

(* The controller's steps: <<from, to, least>>. least: how long (ms) it is at least in "from" before that step, which *)
(* the trace check asks of a state passed through between two samples; the spec has no clock and reads the first two. *)
(* ground-jump: the controller's jump +10645E0, asked by Actor_Jump +675110 (37257).                                 *)
(* jump-air, jump-ground: the jumping state's update +10C8030 (80102): in the air next, unless the ground is asked.  *)
(* ground-air: nothing under it any more (a ledge, or lifted by SetPosition +6770A0, which leaves the state alone).  *)
(* air-ground: the in-air state's update +10C7CC0 (80098), on support. It takes no jump: no air-jump row.            *)
(* to and from swim: the wanted state (+0x21C) Actor::Update +67A7E0 (37348) sets with SetSwimming; the jumping       *)
(* state overwrites it, so no jump-swim row.                                                                          *)
CtlSteps == {
    <<"ground", "jump", 0>>,
    <<"jump", "air", 0>>,
    <<"jump", "ground", 0>>,
    <<"ground", "air", 0>>,
    <<"air", "ground", 0>>,
    <<"ground", "swim", 0>>,
    <<"air", "swim", 0>>,
    <<"swim", "ground", 0>>,
    <<"swim", "air", 0>>
}

(* The sit state's steps, furniture and saddle alike (a ride is a seated state), with the same "least".              *)
(* Traced: in 1.5 s (a horse) to 3.6 s (a bench), up 2.4 to 3.4 s; least is well under, for other furniture.          *)
(* wants: a seat asked for (1, a bed 5) and its action not yet playing. Then in (2, 6) while it plays.                *)
(* to none: +6D2A40 (38697), quick, in one call. To up: +722E10 (39865), animated (1 to 4 become 4, 5 to 8 become 8). *)
(* No none-sat row: the engine's own way in goes through the others, and a ride put on at once has failed              *)
(* (RideRules.h, SADDLE_FAR). Ours is PutSteps.                                                                        *)
SeatSteps == {
    <<"none", "wants", 0>>,
    <<"wants", "in", 0>>,
    <<"wants", "up", 0>>,
    <<"wants", "none", 0>>,
    <<"in", "sat", 300>>,
    <<"in", "up", 0>>,
    <<"in", "none", 0>>,
    <<"sat", "up", 0>>,
    <<"up", "none", 300>>,
    <<"sat", "none", 0>>
}

(* Steps only a seating of ours makes: +678B10 (37324) puts an actor in furniture at the end of its action, and its     *)
(* +678CC0 sets wants and sat (+7246A0) in the one call, so no sample falls between. In the trace check such a step     *)
(* holds only between two samples whose seatPuts (how often we have put this body in a seat) grew: a recording without  *)
(* that word, or with the same count, had the engine seat it, and the step is refused.                                  *)
PutSteps == {
    <<"none", "sat", 0>>
}

(* What may hold for a moment only: <<name, driver, ctl, graph, bit, seat, ride, most ms>>, "-": any. Rows of one     *)
(* name are one condition. A row of 50 ms or less is one frame's in the spec (an invariant); a longer one must end    *)
(* (leads-to).                                                                                                         *)
(*   placed on land       a snap onto its path is one frame. Longer, we place it and the controller, on the ground or *)
(*                        in the air, moves it too: two drivers. In the water (ctl swim) placing is by design.        *)
(*   jump never ended     bInJumpState with the controller on the ground: Actor::Dismount +6AC260 refuses on it, a     *)
(*                        mount's getting on never finishes. 1500 is chosen, not measured: twice our own landing's     *)
(*                        wait (Gait::DRIFT, 700), under the mount's wait for it (RideRules::JUMP_WAIT, 3000).         *)
(*   jump in the saddle   the same for a rider, whose controller says nothing.                                         *)
(*   swim bit alone       the swimming bit on and the controller not swimming: written past SetSwimming +6AE890.       *)
(*   swim state alone     the reverse.                                                                                  *)
(*   fall never ended     in the air for longer than any fall of a game.                                               *)
(*   wanting a seat       sit states 1 and 5. The engine's own limit, 15 s, is started by +7246A0 (39912) for 2 4 6 8    *)
(*                        only and +72AFC0 ends only those, so nothing of the engine's ever ends a wanting. 2000 is      *)
(*                        chosen, not measured: the one traced lasted under 200, and our rules try again after 2 s.      *)
(*   getting in, up       sit states 2 6 and 4 8: past SitRules::ENTRY_MAX (6 s) and STAND_WAIT by a margin.             *)
(*   walked in the saddle the movement step moves a rider its horse carries.                                           *)
Limits == {
    <<"placed on land", "placed", "ground", "-", "-", "-", "-", 50>>,
    <<"placed on land", "placed", "jump", "-", "-", "-", "-", 50>>,
    <<"placed on land", "placed", "air", "-", "-", "-", "-", 50>>,
    <<"jump never ended", "-", "ground", "1", "-", "-", "-", 1500>>,
    <<"jump in the saddle", "-", "-", "1", "-", "-", "1", 1500>>,
    <<"swim bit alone", "-", "ground", "-", "1", "-", "-", 500>>,
    <<"swim bit alone", "-", "jump", "-", "1", "-", "-", 500>>,
    <<"swim bit alone", "-", "air", "-", "1", "-", "-", 500>>,
    <<"swim state alone", "-", "swim", "-", "0", "-", "-", 500>>,
    <<"fall never ended", "-", "air", "-", "-", "-", "-", 10000>>,
    <<"wanting a seat never ended", "-", "-", "-", "-", "wants", "-", 2000>>,
    <<"getting in never ended", "-", "-", "-", "-", "in", "-", 7000>>,
    <<"getting up never ended", "-", "-", "-", "-", "up", "-", 5000>>,
    <<"walked in the saddle", "engine", "-", "-", "-", "-", "1", 250>>
}
=============================================================================
