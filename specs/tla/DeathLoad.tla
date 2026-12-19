------------------------------- MODULE DeathLoad -------------------------------
(***************************************************************************)
(* Which save a death loads (src/game/SaveGuard.cpp, SaveGuardRules.h).    *)
(* The game's own reload after a death, the timed one (+7600F0, ID 40748,  *)
(* its queued load +625850) and the box's Reload button (+7544B0, ID 40559 *)
(* -> +624DE0), loads the save manager's last file name, whoever's save it *)
(* is. The save list's fill (+624B40: the load menu, Continue) sets that   *)
(* name to the newest save of any character. SaveGuard hooks both reloads  *)
(* and picks by ForDeath: the last file when it is this character's, else *)
(* this character's newest, else none (the main menu).                     *)
(*                                                                          *)
(* The character playing is the manager's currentCharacterID (+0xD0): a    *)
(* new game sets it to a fresh id that no save in the list holds (+624840, *)
(* called from the new game's start +959160, draws ids until one is        *)
(* unused), and a load sets it to the save's. So it is never 0 in a game   *)
(* (ForDeath's "none known" branch is not modelled).                       *)
(***************************************************************************)
EXTENDS Naturals, Sequences

CONSTANTS
    Chars,        \* character ids (model values)
    MaxSaves,     \* saves in a run
    MaxNewGames,  \* new games in a run
    Guard         \* TRUE: SaveGuard's pick (the code); FALSE: the game's own reload, for comparison

VARIABLES
    char,      \* the character playing (currentCharacterID)
    list,      \* the save list, oldest first: each save's character
    last,      \* the last file name: an index into list, 0: none
    wrong,     \* a death loaded another character's save
    newGames

vars == <<char, list, last, wrong, newGames>>

TypeOK ==
    /\ char \in Chars
    /\ list \in Seq(Chars) /\ Len(list) <= MaxSaves
    /\ last \in 0..Len(list)
    /\ wrong \in BOOLEAN
    /\ newGames \in 0..MaxNewGames

Init ==
    /\ char \in Chars
    /\ list = <<>>
    /\ last = 0
    /\ wrong = FALSE
    /\ newGames = 0

Holders == {list[k] : k \in 1..Len(list)}

(* A new game: a character id no save holds (+624840). *)
NewGame ==
    /\ newGames < MaxNewGames
    /\ \E c \in Chars \ Holders : c # char /\ char' = c
    /\ newGames' = newGames + 1
    /\ UNCHANGED <<list, last, wrong>>

(* A save of the character playing: the last file now (SetLastFileName +624D70). *)
SaveGame ==
    /\ Len(list) < MaxSaves
    /\ list' = Append(list, char)
    /\ last' = Len(list) + 1
    /\ UNCHANGED <<char, wrong, newGames>>

(* The load menu opened, or the main menu's Continue read: the list's fill takes the newest of any character. *)
FillList ==
    /\ Len(list) > 0
    /\ last' = Len(list)
    /\ UNCHANGED <<char, list, wrong, newGames>>

(* A save loaded by hand. *)
LoadSave ==
    /\ \E k \in 1..Len(list) : char' = list[k] /\ last' = k
    /\ UNCHANGED <<list, wrong, newGames>>

Newest(c) ==
    LET ks == {k \in 1..Len(list) : list[k] = c}
    IN IF ks = {} THEN 0 ELSE CHOOSE k \in ks : \A j \in ks : j <= k

(* SaveGuardRules::ForDeath (or the game's own: the last file, whoever's). 0: no load, the main menu. *)
Pick ==
    IF ~Guard THEN last
    ELSE IF last # 0 /\ list[last] = char THEN last
    ELSE Newest(char)

Die ==
    /\ LET k == Pick IN
          /\ wrong' = (wrong \/ (k # 0 /\ list[k] # char))
          /\ char' = IF k = 0 THEN char ELSE list[k]
          /\ last' = IF k = 0 THEN last ELSE k
    /\ UNCHANGED <<list, newGames>>

Next == NewGame \/ SaveGame \/ FillList \/ LoadSave \/ Die

Spec == Init /\ [][Next]_vars

(* A death loads a save of the character that died, or none. *)
DeathLoadsOwn == ~wrong
=============================================================================
