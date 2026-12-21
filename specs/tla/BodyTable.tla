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
(*   seat    sit: none 0, in 1 2 5 6, sat 3 7, up 4 8 (furniture, saddle)  *)
(*   ride    mounted                                                       *)
(*   held    reserved: "1" when a furniture counts it in, "0" none         *)
(*   onoff   gettingOnOff: on its way on or off a mount                    *)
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
(* in-none and sat-none: the quick stop, StopInteractingQuick +6D2A40 (38697). No none-sat row: only the quick put-on *)
(* does that, and a ride that needed it has failed (RideRules.h, SADDLE_FAR).                                          *)
SeatSteps == {
    <<"none", "in", 0>>,
    <<"in", "sat", 300>>,
    <<"in", "up", 0>>,
    <<"in", "none", 0>>,
    <<"sat", "up", 0>>,
    <<"up", "none", 300>>,
    <<"sat", "none", 0>>
}

(* What may hold for a moment only: <<name, driver, ctl, graph, bit, seat, ride, held, onoff, most ms>>, "-": any.    *)
(* Rows of one name are one condition. A row of 50 ms or less is one frame's in the spec (an invariant); a longer one  *)
(* must end (leads-to).                                                                                                *)
(*   placed on land       a snap onto its path is one frame. Longer, we place it and the controller, on the ground or *)
(*                        in the air, moves it too: two drivers. In the water (ctl swim) placing is by design.        *)
(*   jump never ended     bInJumpState with the controller on the ground: Actor::Dismount +6AC260 refuses on it, a     *)
(*                        mount's getting on never finishes. 1500 is chosen, not measured: twice our own landing's     *)
(*                        wait (Gait::DRIFT, 700), under the mount's wait for it (RideRules::JUMP_WAIT, 3000).         *)
(*   jump in the saddle   the same for a rider, whose controller says nothing.                                         *)
(*   swim bit alone       the swimming bit on and the controller not swimming: written past SetSwimming +6AE890.       *)
(*   swim state alone     the reverse.                                                                                  *)
(*   fall never ended     in the air for longer than any fall of a game.                                               *)
(*   getting in, up       sit states 1 2 5 6 and 4 8: past SitRules::ENTRY_MAX (6 s) and STAND_WAIT (3 s) by a margin.  *)
(*   seat left held       a furniture's used markers name it with its sit state normal. The engine writes the entry as  *)
(*                        the state leaves normal (+722310, then +2FF270) and takes it away with the occupied furniture  *)
(*                        (+71FEC0), in the same call as the state in the quick stop +6D2A40 (38697); one on its way to   *)
(*                        a seat has another extra (the load +6FC0D0 picks by the sit state). 2000 is chosen.           *)
(*   getting on, off      the flag +6ABE40 (37905) and +6AC260 (37906) set, and both refuse while it is set: one never   *)
(*                        cleared is a rider that can't get off. 7000 is chosen, as getting in's.                       *)
(*   walked in the saddle the movement step moves a rider its horse carries.                                           *)
Limits == {
    <<"placed on land", "placed", "ground", "-", "-", "-", "-", "-", "-", 50>>,
    <<"placed on land", "placed", "jump", "-", "-", "-", "-", "-", "-", 50>>,
    <<"placed on land", "placed", "air", "-", "-", "-", "-", "-", "-", 50>>,
    <<"jump never ended", "-", "ground", "1", "-", "-", "-", "-", "-", 1500>>,
    <<"jump in the saddle", "-", "-", "1", "-", "-", "1", "-", "-", 1500>>,
    <<"swim bit alone", "-", "ground", "-", "1", "-", "-", "-", "-", 500>>,
    <<"swim bit alone", "-", "jump", "-", "1", "-", "-", "-", "-", 500>>,
    <<"swim bit alone", "-", "air", "-", "1", "-", "-", "-", "-", 500>>,
    <<"swim state alone", "-", "swim", "-", "0", "-", "-", "-", "-", 500>>,
    <<"fall never ended", "-", "air", "-", "-", "-", "-", "-", "-", 10000>>,
    <<"getting in never ended", "-", "-", "-", "-", "in", "-", "-", "-", 7000>>,
    <<"getting up never ended", "-", "-", "-", "-", "up", "-", "-", "-", 5000>>,
    <<"seat left held", "-", "-", "-", "-", "none", "-", "1", "-", 2000>>,
    <<"getting on or off never ended", "-", "-", "-", "-", "-", "-", "-", "1", 7000>>,
    <<"walked in the saddle", "engine", "-", "-", "-", "-", "1", "-", "-", 250>>
}
=============================================================================
