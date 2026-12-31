------------------------------- MODULE SavePath -------------------------------
(***************************************************************************)
(* Friends' stand-ins through a save and a load, in the game that saves.   *)
(* A stand-in is an actor this game placed at run time, standing on a copy *)
(* of a preset made at run time (its friend's face). None may be written   *)
(* to a save on that copy: a load has no such form (docs/DESIGN.md,        *)
(* "Nothing of the session in a save"). So before each save               *)
(* (RemotePlayers::BeforeSave, at SKSE's kSaveGame) a stand-in that stays  *)
(* in the world is given the engine's temporary flag (bit 14, 0x4000) and  *)
(* its change record removed (ThroughSave.h, RemotePlayersLeaving.cpp      *)
(* KeepOutOfSave: the engine's AddChange +616CE0 (ID 35576) adds no record *)
(* for a form with that bit; RemoveChanges +617030, ID 35584); the flag    *)
(* comes off at the next frame (TakeFlagsOff). One that can't stay (riding,*)
(* seated, disabled, not there) is taken away (TakeAway -> SendOut: the    *)
(* graveyard), and the graveyard's tend before the save (Tend(true)) keeps *)
(* each of its actors out of the save the same way, or gives it its preset *)
(* back (PutPresetBack). Every actor the save may hold is named in the     *)
(* co-save (takenForSave), and a load sends out each one it finds          *)
(* (AfterLoad), and sweeps any other preset actor.                         *)
(*                                                                          *)
(* The engine side, read in the game's code: an actor whose cell unloads   *)
(* is put by with its cell's changes and made again, id and all, when the  *)
(* cell loads (Retire.h, Lost; the unload +2DC620); a flagged one is not   *)
(* put by (+64DAB0 skips bit 14). A form's destructor removes it from the  *)
(* form map with force (+1E5D60 called from +1E7910 and +1E3350), so a     *)
(* freed form leaves no entry TakeFlagsOff could read. Assumed, not read:  *)
(* the save writes no reference marked deleted.                            *)
(*                                                                          *)
(* One game; Players are the friends whose stand-ins it shows. An object   *)
(* is a form id this game may place an actor under.                        *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
    Players,     \* the friends whose stand-ins this game shows (model values)
    NoP,         \* nobody (a model value)
    MaxIds,      \* form ids this game may place actors under
    MaxSaves,    \* saves in a run
    MaxLoads,    \* loads in a run
    MaxUnloads,  \* cell unloads in a run (our player travels away from a stand-in)
    Rides,       \* TRUE: a friend may ride, so its stand-in sits on a mount
    Fixes        \* fixes (README): a subset of {"flagfirst", "unloadflag"}; {} is the code as it was

Ids == 1..MaxIds
NoId == 0

VARIABLES
    obj,       \* obj[i]: the actor under form id i in this game's world (see Rec)
    standIn,   \* standIn[p]: p's current stand-in (RemotePlayers' players[p].standInId), NoId: none
    lost,      \* ids put by with an unloaded cell (Retire::Lost), sent out when they come back
    book,      \* ids given the temporary flag for the last save (ThroughSave::Book), until the next frame
    det,       \* ids whose actor is in a cell that is not attached (our player left it): the cell may unload
    dbook,     \* fix "unloadflag": ids whose record is dropped while their cell is detached (RemotePlayers' detached watch)
    saved,     \* the actors the last save holds (records of SavedRec)
    cosave,    \* the ids its co-save names (takenForSave)
    haveSave,  \* a save was made
    saves, loads, unloads

vars == <<obj, standIn, lost, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* st: "free" (no actor under the id), "live" (in a loaded cell), "cell" (put by with an unloaded cell);
   copy: it stands on the run-time copy of its preset (its friend's face), FALSE: on the preset itself;
   flag: the temporary bit; ride: on a mount; grave: in the graveyard (on its way out); rideFree: the
   graveyard's ride check passed (Grave::rideFree); dis: disabled; del: marked for deletion. *)
Rec == [st : {"free", "live", "cell"}, p : Players \cup {NoP}, copy : BOOLEAN, flag : BOOLEAN,
        ride : BOOLEAN, grave : BOOLEAN, rideFree : BOOLEAN, dis : BOOLEAN, del : BOOLEAN]
SavedRec == [id : Ids, p : Players \cup {NoP}, copy : BOOLEAN, cell : BOOLEAN]

Free == [st |-> "free", p |-> NoP, copy |-> FALSE, flag |-> FALSE, ride |-> FALSE,
         grave |-> FALSE, rideFree |-> TRUE, dis |-> FALSE, del |-> FALSE]

TypeOK ==
    /\ obj \in [Ids -> Rec]
    /\ standIn \in [Players -> Ids \cup {NoId}]
    /\ lost \subseteq Ids
    /\ book \subseteq Ids
    /\ det \subseteq Ids
    /\ dbook \subseteq Ids
    /\ saved \subseteq SavedRec
    /\ cosave \subseteq Ids
    /\ haveSave \in BOOLEAN
    /\ saves \in 0..MaxSaves /\ loads \in 0..MaxLoads /\ unloads \in 0..MaxUnloads

(* SendOut (RemotePlayersLeaving.cpp): into the graveyard. Its first Riding::Release step: free at once when in no
   ride (RideRules Leave::Step kGo), else the dismount is asked (kQuick) and it is not free yet. *)
Out(r) == [r EXCEPT !.grave = TRUE, !.rideFree = ~r.ride, !.dis = FALSE, !.del = FALSE]

Current(i) == \E p \in Players : standIn[p] = i

Init ==
    /\ obj = [i \in Ids |-> Free]
    /\ standIn = [p \in Players |-> NoId]
    /\ det = {} /\ dbook = {}
    /\ lost = {} /\ book = {} /\ saved = {} /\ cosave = {} /\ haveSave = FALSE
    /\ saves = 0 /\ loads = 0 /\ unloads = 0

(* ---- the frame (GameThread tick): TakeFlagsOff first (TendGraveyard), then the rest ---- *)

(* TakeFlagsOff: the flag off each kept form still there (TakeBack compares the form under the id). *)
FlagsOff ==
    /\ book # {}
    /\ obj' = [i \in Ids |-> [obj[i] EXCEPT !.flag = (i \in dbook)]]   \* the detached watch's keep no record
    /\ book' = {}
    /\ UNCHANGED <<standIn, lost, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* p's stand-in handle (players[p].standIn, an ActorHandle) still names its actor: the same actor, in the world,
   not on its way out. A handle never names another actor made later under the same id. *)
Holds(p) ==
    LET i == standIn[p] IN
    standIn[p] # NoId /\ obj[i].st = "live" /\ obj[i].p = p /\ ~obj[i].grave /\ ~obj[i].del

(* The frame's per-player check runs for every friend each frame: one whose stand-in is gone from the world is
   taken away (NoticeGone) before the frame's other steps; Stale holds only between frames. *)
Stale == \E p \in Players : standIn[p] # NoId /\ ~Holds(p)

(* A friend's stand-in placed (RemotePlayers' frame), standing on the copy of its preset (Face). *)
Place(p, i) ==
    /\ book = {} /\ ~Stale
    /\ standIn[p] = NoId
    /\ obj[i].st = "free"
    /\ obj' = [obj EXCEPT ![i] = [Free EXCEPT !.st = "live", !.p = p, !.copy = TRUE]]
    /\ standIn' = [standIn EXCEPT ![p] = i]
    /\ lost' = lost \ {i}   \* Lost::Judge: an id now held by a current stand-in is not ours to send out
    /\ UNCHANGED <<book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* TakeAway (RemotePlayersLeaving.cpp): the friend left, travelled, or the session ended. The same actor still there
   goes to the graveyard; one no longer there is remembered as lost. *)
TakeAwayObj(p) ==
    LET i == standIn[p] IN
    IF Holds(p) THEN [obj EXCEPT ![i] = Out(obj[i])] ELSE obj
TakeAwayLost(p) ==
    IF Holds(p) THEN lost ELSE lost \cup {standIn[p]}

Leave(p) ==
    /\ book = {} /\ ~Stale
    /\ standIn[p] # NoId
    /\ obj' = TakeAwayObj(p)
    /\ lost' = TakeAwayLost(p)
    /\ standIn' = [standIn EXCEPT ![p] = NoId]
    /\ UNCHANGED <<book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* The stand-in's handle no longer names it (its cell unloaded, or the flagged actor was let go of): the frame's
   "gone from the world" check, TakeAway's other branch, lost.Add. *)
NoticeGone(p) ==
    /\ book = {}
    /\ standIn[p] # NoId
    /\ ~Holds(p)
    /\ lost' = lost \cup {standIn[p]}
    /\ standIn' = [standIn EXCEPT ![p] = NoId]
    /\ UNCHANGED <<obj, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* Tend(false), one grave's step: the ride first (Riding::Release until free, or LEAVE_WAIT_OTHERS over: kGo
   while still on), then Retire::Next: disabled, then (a second and 30 ticks later, its 3D gone) given its
   preset back and marked for deletion. *)
GraveStep(i) ==
    /\ book = {} /\ ~Stale
    /\ obj[i].st = "live" /\ obj[i].grave /\ ~obj[i].del
    /\ obj' = [obj EXCEPT ![i] =
                 IF ~obj[i].rideFree /\ ~obj[i].dis /\ obj[i].ride
                 THEN [obj[i] EXCEPT !.rideFree = TRUE]
                 ELSE IF ~obj[i].dis
                      THEN [obj[i] EXCEPT !.rideFree = TRUE, !.dis = TRUE, !.ride = FALSE]
                      ELSE [obj[i] EXCEPT !.del = TRUE, !.copy = FALSE]]
    /\ UNCHANGED <<standIn, lost, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* The engine frees a deleted actor; the graveyard lets go of it (gone, deleted: not lost). *)
FreeDeleted(i) ==
    /\ obj[i].st = "live" /\ obj[i].del
    /\ obj' = [obj EXCEPT ![i] = Free]
    /\ det' = det \ {i}
    /\ dbook' = dbook \ {i}   \* the detached watch drops one no longer reached (DetachedWatch::Look: gone)
    /\ UNCHANGED <<standIn, lost, book, saved, cosave, haveSave, saves, loads, unloads>>

(* Fix "unloadflag" (RemotePlayers' KeepDetachedOut, each frame after TakeFlagsOff): an actor of ours whose cell is
   detached has its change record dropped (ThroughSave::KeptOutWhileDetached; RemoveChanges +617030), so an unload
   takes it with nothing left of it (+64DAB0). In the code it no longer gets the temporary bit (a reference deleted
   with the bit stays in the forms' map under its id, freed: +64DAB0, +1E5D60, +1E6BD0; ThroughSave.h); here flag
   stands for "no record", the record dropped again each frame. The model has no AddChange between that frame's drop
   and the unload: in the code one would be kept with the cell, as without the fix. *)
KeepDetached(i) ==
    /\ "unloadflag" \in Fixes
    /\ book = {} /\ ~Stale
    /\ i \in det /\ i \notin dbook
    /\ obj[i].st = "live" /\ ~obj[i].del /\ ~obj[i].flag
    /\ obj' = [obj EXCEPT ![i].flag = TRUE]
    /\ dbook' = dbook \cup {i}
    /\ UNCHANGED <<standIn, lost, book, det, saved, cosave, haveSave, saves, loads, unloads>>

(* And off the watch once its cell is attached again (our player came back before it unloaded): the engine may
   record it again from then on (flag off); a form no longer there leaves the watch (DetachedWatch::Look: gone). *)
GiveBackDetached(i) ==
    /\ i \in dbook /\ i \notin det
    /\ obj' = IF obj[i].st = "live" THEN [obj EXCEPT ![i].flag = FALSE] ELSE obj
    /\ dbook' = dbook \ {i}
    /\ UNCHANGED <<standIn, lost, book, det, saved, cosave, haveSave, saves, loads, unloads>>

(* ---- the engine and the friends ---- *)

(* The friend gets on or off a mount (Riding: its stand-in rides a copy of it); or the quick dismount asked
   on its way out is done. *)
Mount(i) ==
    /\ Rides
    /\ obj[i].st = "live" /\ ~obj[i].grave /\ ~obj[i].ride /\ Current(i)
    /\ obj' = [obj EXCEPT ![i].ride = TRUE]
    /\ UNCHANGED <<standIn, lost, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

Dismount(i) ==
    /\ obj[i].st = "live" /\ obj[i].ride
    /\ obj' = [obj EXCEPT ![i].ride = FALSE]
    /\ UNCHANGED <<standIn, lost, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* Our player travels away: the actor's cell is detached (no longer in the loaded area), and may unload. *)
Detach(i) ==
    /\ unloads < MaxUnloads
    /\ obj[i].st = "live" /\ ~obj[i].del /\ i \notin det
    /\ det' = det \cup {i}
    /\ unloads' = unloads + 1
    /\ UNCHANGED <<obj, standIn, lost, book, dbook, saved, cosave, haveSave, saves, loads>>

(* Our player comes back before it unloads: attached again. *)
Reattach(i) ==
    /\ i \in det /\ obj[i].st = "live"
    /\ det' = det \ {i}
    /\ UNCHANGED <<obj, standIn, lost, book, dbook, unloads, saved, cosave, haveSave, saves, loads>>

(* The detached cell unloads (+2DC620). Put by with the cell's changes, unless it holds the temporary flag
   (+64DAB0: then it is not, and is gone). A grave whose actor is gone is let go of and remembered as lost
   (Tend: "gone before it was deleted"). With fix "unloadflag" a frame runs between the detach and the unload, so
   KeepDetached comes first. Assumed, not read: an unload in the same frame as its detach would keep it with the
   cell as before (rig-checked next round). *)
CellUnload(i) ==
    /\ i \in det
    /\ obj[i].st = "live" /\ ~obj[i].del
    /\ "unloadflag" \in Fixes => (i \in dbook \/ obj[i].flag)
    /\ obj' = [obj EXCEPT ![i] =
                 IF obj[i].flag THEN Free
                 ELSE [obj[i] EXCEPT !.st = "cell", !.grave = FALSE, !.ride = FALSE, !.dis = FALSE, !.rideFree = TRUE]]
    /\ lost' = IF obj[i].grave THEN lost \cup {i} ELSE lost
    /\ det' = det \ {i}
    /\ dbook' = dbook \ {i}
    /\ UNCHANGED <<standIn, book, unloads, saved, cosave, haveSave, saves, loads>>

(* Its cell loads again: the actor is made again under its id. One the lost list names is sent out at once
   (SendOutReturned, Lost::Judge kBack); a current stand-in is its friend's again (held: kNotOurs). *)
CellLoad(i) ==
    /\ ~Stale
    /\ obj[i].st = "cell"
    /\ obj' = [obj EXCEPT ![i] = IF i \in lost /\ ~Current(i)
                                 THEN Out([obj[i] EXCEPT !.st = "live"])
                                 ELSE [obj[i] EXCEPT !.st = "live"]]
    /\ lost' = lost \ {i}
    /\ UNCHANGED <<standIn, book, det, dbook, saved, cosave, haveSave, saves, loads, unloads>>

(* ---- a save: BeforeSave, the engine's write, the co-save (one step: no frame runs between them) ---- *)

(* ThroughSave::Stays: there, not disabled, in a cell, not seated, not riding (seated takes the same path as
   riding here, without the ride check below). *)
Stays(o, i) == o[i].st = "live" /\ ~o[i].grave /\ ~o[i].del /\ ~o[i].dis /\ ~o[i].ride

Save ==
    /\ saves < MaxSaves
    /\ LET o0 == [i \in Ids |-> [obj[i] EXCEPT !.flag = (i \in dbook)]]   \* TakeFlagsOff (the detached watch's still have no record)
           cur == {standIn[p] : p \in {q \in Players : Holds(q)}}
           gone == {standIn[p] : p \in {q \in Players : standIn[q] # NoId /\ ~Holds(q)}}
           stay == {i \in cur : Stays(o0, i)}                                          \* kept: flagged below
           there(i) == o0[i].st = "live" /\ ~o0[i].grave /\ ~o0[i].del
           o1 == [i \in Ids |-> IF i \in cur \ stay /\ there(i) THEN Out(o0[i]) ELSE o0[i]]   \* TakeAway
           lost1 == lost \cup {i \in cur \ stay : ~there(i)} \cup gone
           \* the sweep: any other placed actor on a preset, not disabled, not on its way out, not kept
           sweep == {i \in Ids : o1[i].st = "live" /\ ~o1[i].copy /\ ~o1[i].grave /\ ~o1[i].dis /\ i \notin stay}
           o2 == [i \in Ids |-> IF i \in sweep THEN Out(o1[i]) ELSE o1[i]]
           graves == {i \in Ids : o2[i].st = "live" /\ o2[i].grave}
           \* Tend(true): every grave named; a deleted one left as it is; one still in a ride left as it is,
           \* before it is kept out of the save or given its preset back (the code), or kept out first ("flagfirst")
           inRide(i) == ~o2[i].rideFree /\ ~o2[i].dis /\ o2[i].ride
           keep == {i \in graves : ~o2[i].del /\ (~inRide(i) \/ "flagfirst" \in Fixes)}
           flagged == stay \cup keep
           o3 == [i \in Ids |-> IF i \in flagged
                                THEN [o2[i] EXCEPT !.flag = TRUE, !.rideFree = (o2[i].rideFree \/ ~o2[i].ride)]
                                ELSE o2[i]]
           \* the engine's write: each actor with no temporary bit and not deleted, in the world or put by with its cell
           written == {i \in Ids : o3[i].st \in {"live", "cell"} /\ ~o3[i].flag /\ ~o3[i].del}
       IN /\ obj' = o3
          /\ book' = flagged
          /\ lost' = lost1
          /\ saved' = {[id |-> i, p |-> o3[i].p, copy |-> o3[i].copy, cell |-> (o3[i].st = "cell")] : i \in written}
          /\ cosave' = stay \cup graves \cup lost1
          /\ standIn' = [p \in Players |-> IF Holds(p) /\ standIn[p] \in stay THEN standIn[p] ELSE NoId]
    /\ haveSave' = TRUE
    /\ saves' = saves + 1
    /\ UNCHANGED <<det, dbook, loads, unloads>>

(* ---- a load of the last save: ForgetStandIns (kPreLoadGame), the engine's read, AfterLoad ---- *)
Load ==
    /\ haveSave /\ loads < MaxLoads
    /\ LET has(i) == \E r \in saved : r.id = i
           rec(i) == CHOOSE r \in saved : r.id = i
           o0 == [i \in Ids |-> IF has(i)
                                THEN [Free EXCEPT !.st = (IF rec(i).cell THEN "cell" ELSE "live"),
                                                  !.p = rec(i).p, !.copy = rec(i).copy]
                                ELSE Free]
           \* AfterLoad: each the co-save names sent out when found, remembered as lost when not
           named == {i \in cosave : o0[i].st = "live"}
           o1 == [i \in Ids |-> IF i \in named THEN Out(o0[i]) ELSE o0[i]]
           \* and the sweep: any other actor on a preset (no stand-in is current after a load)
           sweep == {i \in Ids : o1[i].st = "live" /\ ~o1[i].copy /\ ~o1[i].grave}
       IN /\ obj' = [i \in Ids |-> IF i \in sweep THEN Out(o1[i]) ELSE o1[i]]
          /\ lost' = {i \in cosave : o0[i].st # "live"}
    /\ standIn' = [p \in Players |-> NoId]
    /\ book' = {}
    /\ det' = {}
    /\ dbook' = {}   \* ForgetStandIns: KeepDetachedOut(true) lets go of every one
    /\ loads' = loads + 1
    /\ UNCHANGED <<saved, cosave, haveSave, saves, unloads>>

Next ==
    \/ FlagsOff
    \/ \E p \in Players, i \in Ids : Place(p, i)
    \/ \E p \in Players : Leave(p) \/ NoticeGone(p)
    \/ \E i \in Ids : GraveStep(i) \/ FreeDeleted(i) \/ Mount(i) \/ Dismount(i) \/ CellUnload(i) \/ CellLoad(i)
    \/ \E i \in Ids : Detach(i) \/ Reattach(i) \/ KeepDetached(i) \/ GiveBackDetached(i)
    \/ Save
    \/ Load

Spec == Init /\ [][Next]_vars

(* ---- what must hold ---- *)

(* No save holds a stand-in on the run-time copy of its preset: a load has no such form. *)
NoRuntimeBaseSaved == \A r \in saved : ~r.copy

(* No save holds a stand-in in a loaded cell (one put by with an unloaded cell is the engine's, named below). *)
NoStandInSaved == \A r \in saved : r.cell

(* Every actor a save holds is named by its co-save, so a load takes it out. *)
SavedAreNamed == \A r \in saved : r.id \in cosave

(* Each friend has one stand-in at most in this world, outside the graveyard. *)
OneStandIn == \A p \in Players : Cardinality({i \in Ids : obj[i].st = "live" /\ obj[i].p = p /\ ~obj[i].grave}) <= 1
=============================================================================
