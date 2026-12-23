#!/bin/bash
# steps/sit.sh: the rig step `sit` (protocol 14, docs/DESIGN.md "Furniture"), sourced by steps.sh. A friend who sits in
# a chair or works at a crafting station is shown there: their stand-in is put in the other game's copy of that
# furniture by the engine's own way in, stays in it through a save and a cell change, and gets up with them; an NPC in
# furniture of any kind (a seat, a bed, a lean spot, a work spot) is shown the same way. Not run in a game yet.
#
#   step_sit     the step
#   bash tools/rig/steps/sit.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# A player, each way (the mover sits, the watcher's stand-in of it is read), both players near each other:
#   1. `sit find <sit|station>` in the mover: the nearest free furniture of that kind (sit: a chair or a bench; work: a
#      crafting station, furniture with a bench type that opens a crafting menu, never a chopping block or an ore vein:
#      those need a tool). No seat near is a rig fault (the scene); no crafting station within SIT_STATION_RANGE is a WARN
#      (that leg is not tried).
#   2. The mover walks to within SIT_REACH of it with its virtual pad (by its reference, given time for the distance),
#      turns and pitches its view onto it with the right stick (`lookat <id> aim`; then short turns) until its
#      crosshair is on it (`sit find`: aimed=1, the same id; never on it is a rig fault) and presses A (the game's own
#      activation). Not in it after SIT_WAIT (`sit`: ours in=1 furn=<that id>) is a rig fault.
#   3. In the watcher, the stand-in of the mover is in its copy of that furniture within SIT_WAIT (its sitter part:
#      seated=1 inWanted=1), the same reference (found=) and kind. The engine's furniture play in the mover was kept
#      from the others (eventsKept= rose; none kept is a WARN: the engine may send none).
#   4. Removal while in it (the class of the F4MP crash after a cell change with a stand-in in a terminal): when the VM
#      watches, the VM saves (never the host) with its stand-in in the furniture: it lives, the stand-in was taken out
#      before the save took it (releases= rose), no stray, and it is in it again after. At the crafting station, the
#      watcher's player goes to an interior and back with the console (`coc SIT_CELL`, then `player.moveto <the
#      station>`: placement, set-up): both games live, no stray, and the stand-in is in the station again.
#   5. The mover gets up: from a seat with the left stick (the game's own getting up), from a crafting station with B
#      (closing its menu). Not up after SIT_WAIT is a rig fault. In the watcher, the stand-in is up within SIT_WAIT (no
#      sitter part, or on=0 state=0 occupies=00000000), its getting up written in its own update when one was asked for
#      (standsWritten= rose with stands=; never written is a WARN).
# An NPC, each way and each kind (sit, sleep, lean, work; the mover's game runs the NPC):
#   6. A person the mover runs that the watcher shows (the nearest to the mover), and the nearest free furniture of that
#      kind to the mover, marker furniture too (`sit find <kind> SIT_RANGE markers`); the mover's console
#      `<furniture>.activate <person>` puts the person in it (set-up). For a seat, none found or the person not in it
#      after SIT_NPC_WAIT is a rig fault; for the other kinds a WARN (not every scene has a bed or a lean spot near).
#   7. In the watcher, the copy of that person is in its copy of that furniture (seated=1 inWanted=1, found= the same).
#   7b. A seat: the watcher's copy, once in, stays in for SIT_HOLD s, seated at every look and no way in or out tried
#      again (quicks, stalls, stands unchanged: the copy once taken out and put back every few seconds fails); one never
#      put in has its tries over by then (the same counts for SIT_HOLD_TAIL s more).
#   7c. A seat: each seat of the copy counts as a round (rounds>=1 once seated) and its rounds stay within
#      SIT_MAX_ROUNDS: a copy its own AI gets up is put back that many times at most, not without end (TLA+ SeatLoop F8).
#   8. `sit off <person>` in the mover's game (set-up): the watcher's copy is up within SIT_WAIT.
#   8b. A seat: once up, the watcher's copy is not taken out of furniture again and again while its person stands
#      (quicks+stalls+stands unchanged over SIT_UP_HOLD s; TLA+ SeatLoop F9: the out tries are kept while it stands).
# Not on the rig yet: a dragon on its perch, a player in a bed (the game's sleep menu), a handover of an NPC in furniture
# from one runner to the other, two players on one bench (the unit tests cover their rules).

SIT_WAIT=${SIT_WAIT:-12}              # s: for a sit to start or end in the mover's game, and to show in the watcher's
SIT_NPC_WAIT=${SIT_NPC_WAIT:-20}      # s: for an NPC to walk to its furniture and be in it
SIT_HOLD=${SIT_HOLD:-30}             # s: an NPC copy once in a seat stays in it this long, never taken out and put back
SIT_HOLD_TAIL=${SIT_HOLD_TAIL:-15}   # s: one never put in: its tries are over by SIT_HOLD, none more in this long
SIT_MAX_ROUNDS=${SIT_MAX_ROUNDS:-3}  # SitRules MAX_ROUNDS: a copy is put in its seat this many times at most while its person sits
SIT_UP_HOLD=${SIT_UP_HOLD:-15}      # s: a copy up with its person is not taken out of anything again and again in this long
SIT_REACH=${SIT_REACH:-110}           # u: the mover walks to within this of the furniture before it presses A (within
                                      # 150, as the other steps' walks now end)
SIT_WALK_SPEED=${SIT_WALK_SPEED:-150}  # u a second the walk to it is given at full stick (its time: the distance over this, + 20 s)
SIT_AIM_WAIT=${SIT_AIM_WAIT:-6}        # s: for the right stick to bring the crosshair onto it (`lookat <id> aim`)
SIT_RANGE=${SIT_RANGE:-3000}          # u: furniture is looked for within this of the mover
SIT_STATION_RANGE=${SIT_STATION_RANGE:-6000}  # u: a crafting station, within this: Riverwood's nearest (Hilde's tanning rack,
                                      # 00104F3E at (20347,-46423)) is about 3400 u from the scene's start, and the
                                      # forge's grindstone and workbench further; the last run found none within 3000
SIT_TURNS=${SIT_TURNS:-16}            # short turns of the view to put the crosshair on it (16 x 22 degrees: all round)
SIT_CELL=${SIT_CELL:-RiverwoodSleepingGiantInn}  # the interior the watcher goes to and back from (Skyrim.esm's)
SIT_SEAT_CELL=${SIT_SEAT_CELL:-RiverwoodSleepingGiantInn}  # where the players' seat legs are made: chairs and benches a
                                      # short walk apart, nothing in the way (the station legs stay outside)

# Where a player stands for a piece of furniture, and what it looks at, from the game's data (Skyrim.esm: each one's place and
# heading; each spot is on the cell's navmesh, on the floor). A seat's own place is the seat, its front is where it faces, so
# the player stands 80 u before it. A crafting station's own place is where its user stands, with the table 40 to 100 u
# ahead: `player.moveto` put the player there and `lookat <id> aim` then looked at the player's own spot, never at the
# table (every round: "player=0 ... target=none"), so the player stands 80 u behind it and looks at the table.
#   <cell> <sit|station> <furniture> <x> <y> <z of the spot> <x> <y looked at>
SIT_SPOTS=${SIT_SPOTS-'
000133C6 sit 0009DCF9 -89 93 0 -63 168
000133C6 sit 0009DCF8 -85 -73 0 -38 -138
000133C6 sit 0009DCFA -23 15 0 55 -1
000133C6 station 0010E322 110 605 -256 -20 595
'}
SIT_SWEEP=${SIT_SWEEP:-16}             # short pushes of the view up, from the floor under the furniture, until it is on it

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# st_ours <sit reply>: our player's part (before the first " | ")
st_ours() { echo "${1%% | *}"; }
# st_sitter <sit reply> <player id>: that player's sitter part ("sitter player=N ..."); nothing when not listed
st_sitter() { awk -v p="player=$2" 'BEGIN { RS = " [|] " } { sub(/\n$/, "") } $1 == "sitter" && $2 == p { print; exit }' <<<"$1"; }
# st_sitter_npc <sit reply> <NPC key>: that NPC's sitter part ("sitter npc=KEY ..."); nothing when not listed
st_sitter_npc() { awk -v p="npc=$2" 'BEGIN { RS = " [|] " } { sub(/\n$/, "") } $1 == "sitter" && $2 == p { print; exit }' <<<"$1"; }
# st_said_npc <sit reply> <NPC key>: the furniture our game said that NPC of ours is in; nothing when none
st_said_npc() { awk -v p="npc=$2" 'BEGIN { RS = " [|] " } { sub(/\n$/, "") } $1 == "said" && $2 == p { sub(/^furn=/, "", $3); print $3; exit }' <<<"$1"; }
# st_counts <sit reply>: the counts' part ("sits sent=...")
st_counts() { awk 'BEGIN { RS = " [|] " } { sub(/\n$/, "") } $1 == "sits" { print; exit }' <<<"$1"; }
# st_find <sit find reply> <field>: a field of the furniture found; nothing when none
st_find() { [[ $1 == "furniture id="* ]] && field "$2" "$1"; }
# st_find_kind <sit|work>: the kind a player's leg asks `sit find` for (work: a crafting station only)
st_find_kind() { if [ "$1" = work ]; then echo station; else echo "$1"; fi; }
# st_station <sit find reply>: furniture with a bench type (it opens a crafting menu)
st_station() { local b; b=$(st_find "$1" bench); is_num "$b" && [ "$b" -gt 0 ]; }
# st_stands_asked <counts before> <counts after>: 1 when the watcher asked for a getting up between them (stands= rose)
st_stands_asked() {
	local s0 s1; s0=$(field stands "$1"); s1=$(field stands "$2")
	is_num "$s0" && is_num "$s1" && [ "$s1" -gt "$s0" ] && echo 1 || echo 0
}
# st_stands_written <counts before> <counts after>: a getting up was asked for and written in the actor's own update
st_stands_written() {
	local w0 w1; w0=$(field standsWritten "$1"); w1=$(field standsWritten "$2")
	[ "$(st_stands_asked "$1" "$2")" = 1 ] && is_num "$w0" && is_num "$w1" && [ "$w1" -gt "$w0" ]
}
# st_seated_in <sitter part>: in the furniture said, as the engine has it
st_seated_in() { [ "$(field seated "$1")" = 1 ] && [ "$(field inWanted "$1")" = 1 ]; }
# st_up_in <sitter part>: up (none listed, or said up, standing and in nothing as the engine has it)
st_up_in() { [ -z "$1" ] || { [ "$(field on "$1")" = 0 ] && [ "$(field state "$1")" = 0 ] && [ "$(field occupies "$1")" = 00000000 ]; }; }
# st_in_part <ours part> <furniture id>: our player in that furniture
st_in_part() { [ "$(field in "$1")" = 1 ] && [ "$(field furn "$1")" = "$2" ]; }

# Waits' tests.
st_in() { st_in_part "$(st_ours "$(dc "$1" sit)")" "$2"; }
st_out() { [ "$(field in "$(st_ours "$(dc "$1" sit)")")" = 0 ]; }
st_seated() { st_seated_in "$(st_sitter "$(dc "$1" sit)" "$2")"; }
st_up() { st_up_in "$(st_sitter "$(dc "$1" sit)" "$2")"; }
st_npc_said() { [ "$(st_said_npc "$(dc "$1" sit)" "$2")" = "$3" ]; }
st_npc_seated() { st_seated_in "$(st_sitter_npc "$(dc "$1" sit)" "$2")"; }
st_npc_up() { st_up_in "$(st_sitter_npc "$(dc "$1" sit)" "$2")"; }
# st_pick_on <pickinfo reply> <id>: the crosshair pick's target is that reference (the pick's own words, ` pick: target=`)
st_pick_on() { [ "$(sed -n 's/.* pick: target=\([^ ]*\).*/\1/p' <<<"$1")" = "$2" ]; }
# st_aimed <who> <kind> <id>: the crosshair on that furniture. Read from the pick itself (`pickinfo <id>`), or from `sit
# find` when that furniture is the nearest free one. `sit find` alone says aimed= of the nearest free furniture only: in
# the gate030n run the walk to the station 0010E322 ended where 00093C6C, 404 u off, was the nearest free one (0010E322
# itself no longer free or no longer the nearest), so the id never matched and no work leg had passed in any gate.
st_aimed() {
	local f; st_pick_on "$(dc "$1" "pickinfo $3")" "$3" && return 0
	f=$(dc "$1" "sit find $2 600"); [ "$(st_find "$f" id)" = "$3" ] && [ "$(st_find "$f" aimed)" = 1 ]
}
# st_past <x y z of the player> <x y of the furniture>: "x y" SIT_PAST beyond the furniture on the line from the player.
# `lookat <x y> ground` looks at the ground GROUND_SHORT (60 u) short of its point (PadPlan::AimPoint), so a point that
# far past a seat looks at the floor under it, through its seat: `lookat <seat> aim` looks 80 u above its origin, over a
# low seat from 45 to 54 u off (gate030n: aimed=0 both ways, every gate)
SIT_PAST=${SIT_PAST:-60}
st_past() {
	awk -v a="$1" -v b="$2" -v r="$SIT_PAST" 'BEGIN { n = split(a, p, " "); m = split(b, q, " "); if (n < 2 || m < 2) exit
		dx = q[1] - p[1]; dy = q[2] - p[2]; l = sqrt(dx * dx + dy * dy); if (l < 1) { dx = 1; dy = 0; l = 1 }
		printf "%.0f %.0f\n", q[1] + dx / l * r, q[2] + dy / l * r }'
}
# st_aim <who> <kind> <id> <x y of it>: the camera on it with the right stick, its chest first (`lookat <id> aim`), then
# the floor under it (st_past); 0 when the crosshair is on it, the look let go either way
st_aim() {
	local m=$1 fk=$2 furn=$3 at=$4 spot
	dc "$m" "lookat $furn aim" >/dev/null
	if ! wait_until "$SIT_AIM_WAIT" st_aimed "$m" "$fk" "$furn"; then
		spot=$(st_past "$(pos_of "$m")" "$at")
		if [ -n "$spot" ]; then
			dc "$m" "lookat $spot ground" >/dev/null
			wait_until "$SIT_AIM_WAIT" st_aimed "$m" "$fk" "$furn"
		fi
	fi
	dc "$m" "lookat stop" >/dev/null
	st_aimed "$m" "$fk" "$furn"
}
# st_sweep <who> <sit|station> <id> <x y looked at>: the view turned onto that point of the floor, then raised a little at a time
# until the crosshair is on that furniture, whatever its height; 0 when it is, the look let go either way
st_sweep() {
	local m=$1 fk=$2 furn=$3 i
	dc "$m" "lookat $4 ground" >/dev/null
	wait_until "$SIT_AIM_WAIT" st_aimed "$m" "$fk" "$furn"
	dc "$m" "lookat stop" >/dev/null; sleep 0.3
	for ((i = 0; i < SIT_SWEEP; i++)); do
		st_aimed "$m" "$fk" "$furn" && return 0
		dc "$m" 'pad stick r 0 0.4 100' >/dev/null; sleep 0.4
	done
	st_aimed "$m" "$fk" "$furn"
}
# st_spot <who> <sit|station>: that game's player put before a free piece of that kind that SIT_SPOTS has for its cell (console
# placement, said) and the crosshair brought onto it: its `sit find` line in ST_FOUND. 1 when none will do.
ST_FOUND=""
st_spot() {
	local m=$1 fk=$2 cell c k furn x y z lx ly f tried=""
	ST_FOUND=""; cell=$(field cell "$(dc "$m" where)")
	while read -r c k furn x y z lx ly; do
		[ -n "$c" ] && [ "$c" = "$cell" ] && [ "$k" = "$fk" ] || continue
		dc "$m" "lookat stop" >/dev/null
		dc "$m" "console player.setpos x $x" >/dev/null; dc "$m" "console player.setpos y $y" >/dev/null; dc "$m" "console player.setpos z $z" >/dev/null
		sleep 2; still "$m"
		f=$(dc "$m" "sit find $fk 200")
		if [ "$(st_find "$f" id)" != "$furn" ]; then tried="$tried $furn: not free (nearest: ${f:0:60});"; continue; fi
		if st_sweep "$m" "$fk" "$furn" "$lx $ly"; then
			say "sit: the $m is put before $furn (console placement, from the game's data) and has its crosshair on it"
			ST_FOUND=$f; return 0
		fi
		tried="$tried $furn: $(dc "$m" "pickinfo $furn" | cut -c1-160);"
	done <<<"$SIT_SPOTS"
	[ -z "$tried" ] || say "sit: the $m before the furniture the game's data gives: none will do:$tried"
	return 1
}
st_walk_over() { [[ $(dc "$1" walkto) == "not walking"* ]]; }

# sit_save <host's id>: the VM saves while its stand-in of the host's player is in furniture (never the host)
sit_save() {
	local id=$1 r rel0 saves
	section "sit: the VM saves while its stand-in of the host is in furniture (the host never saves)"
	rel0=$(field releases "$(st_counts "$(dc vm sit)")")
	saves=$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)
	r=$(dc vm "console save $SAVE_NAME"); [ "$r" = ran ] || { fail "sit save: the VM saves" "the console refused: $r"; return 1; }
	sleep 8
	if [ "$(dc vm ping)" != pong ]; then
		fail "sit save: the VM's game lives through its save with a stand-in in furniture" "its dev channel went silent after the save (a crash? see the crash scan)"
		_rig_stop "the VM's game went down" "after its save with a stand-in in furniture"
		return 1
	fi
	pass "sit save: the VM's game lives through its save with a stand-in in furniture" "its dev channel answers"
	expect_ge "sit save: the VM's log says it saved" "$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)" $((saves + 1))
	if is_num "$rel0"; then
		expect_ge "sit save: the stand-in was taken out of its furniture before the save took it (releases=)" "$(field releases "$(st_counts "$(dc vm sit)")")" $((rel0 + 1))
	else
		fail "sit save: the stand-in was taken out of its furniture before the save took it (releases=)" "no releases= count before the save: $(st_counts "$(dc vm sit)")"
	fi
	expect_zero "sit save: no stray stand-in after the save (strays=)" "$(field strays "$(dc vm strays)")"
	if wait_until 30 placed vm && wait_until "$SIT_WAIT" st_seated vm "$id"; then
		pass "sit save: the VM's stand-in of the host is in its furniture again after the save" "$(st_sitter "$(dc vm sit)" "$id" | cut -c1-200)"
	else
		fail "sit save: the VM's stand-in of the host is in its furniture again after the save" "$(st_sitter "$(dc vm sit)" "$id" | cut -c1-200)"
	fi
}

# sit_cell <watcher> <mover's id> <furniture id>: the watcher's player goes to an interior and back while its stand-in
# of the mover is in that furniture (console placement, set-up)
sit_cell() {
	local w=$1 id=$2 furn=$3 r went
	section "sit: the $w goes to $SIT_CELL and back while its stand-in of the mover is at the station (console placement, set-up)"
	r=$(dc "$w" "console coc $SIT_CELL"); coc_may_run "$r" || { rig_fault state "sit cell: the $w goes to $SIT_CELL (set-up)" "the console refused coc $SIT_CELL: $r"; return 0; }
	sleep 10
	if [ "$(dc host ping)" != pong ] || [ "$(dc vm ping)" != pong ]; then
		fail "sit cell: both games live through the $w's cell change with a stand-in in furniture" "$(alive)"
		_rig_stop "a game went down" "after the $w left the cell of a stand-in in furniture"
		return 1
	fi
	went=0; arrive "$w" "$SIT_CELL" && went=1
	r=$(dc "$w" "console player.moveto $furn"); [ "$r" = ran ] || { rig_fault state "sit cell: the $w comes back to the station (set-up)" "the console refused player.moveto $furn: $r"; return 0; }
	sleep 10
	if [ "$(dc host ping)" != pong ] || [ "$(dc vm ping)" != pong ]; then
		fail "sit cell: both games live through the $w's cell change with a stand-in in furniture" "$(alive)"
		_rig_stop "a game went down" "after the $w came back to a stand-in in furniture"
		return 1
	fi
	[ "$went" = 1 ] || { rig_fault state "sit cell: the $w goes to $SIT_CELL (set-up)" "it was never there: $ARRIVE_WHY"; return 0; }
	pass "sit cell: both games live through the $w's cell change with a stand-in in furniture" "$(alive)"
	expect_zero "sit cell: no stray stand-in in the host's game (strays=)" "$(field strays "$(dc host strays)")"
	expect_zero "sit cell: no stray stand-in in the VM's game (strays=)" "$(field strays "$(dc vm strays)")"
	if wait_until 30 placed "$w" && wait_until "$SIT_WAIT" st_seated "$w" "$id"; then
		pass "sit cell: the $w's stand-in is at the station again after the cell change" "$(st_sitter "$(dc "$w" sit)" "$id" | cut -c1-200)"
	else
		fail "sit cell: the $w's stand-in is at the station again after the cell change" "$(st_sitter "$(dc "$w" sit)" "$id" | cut -c1-200)"
	fi
}

# sit_way <mover> <watcher> <sit|work>: the mover's player in a seat or at a crafting station
sit_way() {
	local m=$1 w=$2 kind=$3 label="sit $3 ($1 sits, $2 watches)" id found furn dist secs i part k0 k1 fk range at
	id=$(field player "$(dc "$m" 'session status')")
	# 1. furniture by the mover. A player's work leg takes a crafting station only (`sit find station`: a bench type,
	# a crafting menu): a work spot with none (a chopping block, an ore vein) needs a tool the player may not carry.
	fk=$(st_find_kind "$kind")
	range=$SIT_RANGE; [ "$kind" = work ] && range=$SIT_STATION_RANGE
	if st_spot "$m" "$fk"; then found=$ST_FOUND; else found=$(dc "$m" "sit find $fk $range"); fi
	furn=$(st_find "$found" id)
	if [ -n "$furn" ] && [ "$kind" = work ] && ! st_station "$found"; then
		warn "$label: a free crafting station near the $m (that leg is not tried)" "sit find $fk gave a work spot with no bench type (no crafting menu): $found"
		return
	fi
	if [ -z "$furn" ]; then
		if [ "$kind" = sit ]; then
			rig_fault state "$label: a free seat near the $m (set-up)" "sit find $fk: $found"
		else
			warn "$label: a free crafting station near the $m (that leg is not tried)" "sit find $fk: $found"
		fi
		return
	fi
	if [ -z "$ST_FOUND" ]; then
		say "sit: the $m walks to the $kind furniture $furn ($found)"
		# 2. in it with the game's own activation: walked up to by its reference (the walk's time from how far it is: the
		# last run's 30 s at half speed ended 533 and 561 u short of a seat 2800 u off), then the camera turned and pitched
		# onto it with the right stick (`lookat <id> aim`, as damage.sh and actions.sh aim), and the old sweep if that missed
		dist=$(st_find "$found" dist); is_num "${dist%.*}" || dist=$SIT_RANGE
		secs=$(( ${dist%.*} / SIT_WALK_SPEED + 20 ))
		dc "$m" "lookat stop" >/dev/null
		[[ $(dc "$m" "walkto $furn 1.0 $SIT_REACH $secs") == walking* ]] && wait_until $((secs + 5)) st_walk_over "$m"
		still "$m"
		at="$(st_find "$found" x) $(st_find "$found" y)"
		st_aim "$m" "$fk" "$furn" "$at"
		for ((i = 0; i < SIT_TURNS; i++)); do
			st_aimed "$m" "$fk" "$furn" && break
			dc "$m" 'pad stick r 0.5 0 150' >/dev/null; sleep 0.4
		done
		# the walk short of it or it out of sight (a station down a floor, a seat the view looks over): the player put on it
		# with the console (console placement, said), a step back with the pad, then the camera on it again
		if ! st_aimed "$m" "$fk" "$furn"; then
			say "sit: the $m is put at $furn with player.moveto (console placement), steps back and aims again"
			dc "$m" "console player.moveto $furn" >/dev/null; sleep 2; still "$m"
			dc "$m" 'pad stick l 0 -1 700' >/dev/null; still "$m"
			st_aim "$m" "$fk" "$furn" "$at"
		fi
	fi
	if ! st_aimed "$m" "$fk" "$furn"; then
		rig_fault input "$label: the $m's crosshair on the furniture (set-up)" "$furn: $(dc "$m" "pickinfo $furn" | cut -c1-200); nearest free: $(dc "$m" 'sit find '"$fk"' 600'); walked with ${secs:-0}s for ${dist:-0} u"
		return
	fi
	k0=$(field eventsKept "$(st_counts "$(dc "$m" sit)")")
	dc "$m" 'pad button a' >/dev/null
	if ! wait_until "$SIT_WAIT" st_in "$m" "$furn"; then
		rig_fault input "$label: the $m's player gets in (A on it; set-up)" "$(st_ours "$(dc "$m" sit)")"
		dc "$m" 'pad button b' >/dev/null; still "$m"
		return
	fi
	say "sit: the $m's player is in $furn ($(st_ours "$(dc "$m" sit)"))"

	# 3. the watcher's stand-in in its copy of it
	if wait_until "$SIT_WAIT" st_seated "$w" "$id"; then
		part=$(st_sitter "$(dc "$w" sit)" "$id")
		pass "$label: the $w's stand-in of the $m is in its copy of the furniture (seated=1 inWanted=1)" "$(cut -c1-220 <<<"$part")"
	else
		part=$(st_sitter "$(dc "$w" sit)" "$id")
		fail "$label: the $w's stand-in of the $m is in its copy of the furniture (seated=1 inWanted=1)" "${part:-no sitter part for player $id: the sit never came}; $(st_counts "$(dc "$w" sit)")"
	fi
	if [ -n "$part" ] && [ "$(field found "$part")" = "$furn" ] && [ "$(field kind "$part")" = "$kind" ]; then
		pass "$label: the $w puts it in the same furniture ($furn), of the same kind" "marker=$(field marker "$part") markerHere=$(field markerHere "$part")"
	else
		fail "$label: the $w puts it in the same furniture ($furn), of the same kind" "the $w has found=$(field found "$part") kind=$(field kind "$part") lacked=$(field lacked "$part") taken=$(field taken "$part")"
	fi
	say "sit: the $w put it in by $(field seatedBy "$part") after $(field rounds "$part") round(s); stalls=$(field stalls "$part") quicks=$(field quicks "$part")"
	k1=$(field eventsKept "$(st_counts "$(dc "$m" sit)")")
	if is_num "$k0" && is_num "$k1" && [ "$k1" -gt "$k0" ]; then
		pass "$label: the engine's furniture play in the $m is not sent (eventsKept= rose)" "eventsKept=$k0 -> $k1"
	else
		warn "$label: the engine's furniture play in the $m is not sent (eventsKept= rose)" "eventsKept=$k0 -> $k1: none kept (the engine may send none; see the $w's stand-in for a doubled play)"
	fi

	# 4. removal while in it: a save in the VM (when it watches), a cell change of the watcher (at the station)
	if st_seated "$w" "$id"; then
		[ "$w" = vm ] && { sit_save "$id" || return; }
		[ "$kind" = work ] && { sit_cell "$w" "$id" "$furn" || return; }
	else
		fail "$label: a stand-in in furniture for the save and cell checks" "the $w's stand-in is not in it: those checks are not made"
	fi

	# 5. up again
	local c0 c1
	c0=$(st_counts "$(dc "$w" sit)")
	if [ "$kind" = work ]; then dc "$m" 'pad button b' >/dev/null; else dc "$m" 'pad stick l 0 1 800' >/dev/null; fi
	if ! wait_until "$SIT_WAIT" st_out "$m"; then
		rig_fault input "$label: the $m's player gets up (set-up)" "$(st_ours "$(dc "$m" sit)")"
		still "$m"; return
	fi
	still "$m"
	if wait_until "$SIT_WAIT" st_up "$w" "$id"; then
		c1=$(st_counts "$(dc "$w" sit)")
		pass "$label: the $w's stand-in gets up with its friend" "$c1"
		# The engine's getting up is started in the stand-in's own update (never from the tick): each stand asked for
		# was written there (standsWritten= rose with stands=). None written is a WARN: it may have been taken out at once.
		if st_stands_written "$c0" "$c1"; then
			pass "$label: the $w's stand was written in the stand-in's own update (standsWritten= rose)" "$(field stands "$c0")/$(field standsWritten "$c0") -> $(field stands "$c1")/$(field standsWritten "$c1")"
		elif [ "$(st_stands_asked "$c0" "$c1")" = 1 ]; then
			warn "$label: the $w's stand was written in the stand-in's own update (standsWritten= rose)" "stands=$(field stands "$c1") standsWritten=$(field standsWritten "$c1") standsWaiting=$(field standsWaiting "$c1"): asked for, never written (taken out at once? quicks=$(field quicks "$c1"))"
		fi
	else
		fail "$label: the $w's stand-in gets up with its friend" "$(st_sitter "$(dc "$w" sit)" "$id" | cut -c1-220)"
	fi
}

# sit_npc_way <mover> <watcher> <sit|sleep|lean|work>: a person the mover runs in furniture of that kind
# st_churn <sitter part>: its ways in and out tried so far (quicks+stalls+stands): unchanged while it is left alone
st_churn() { local c; c="$(field quicks "$1")+$(field stalls "$1")+$(field stands "$1")"; [[ $c =~ ^[0-9]+\+[0-9]+\+[0-9]+$ ]] && echo "$c"; return 0; }  # empty when one was not read
# st_rounds_ok <sitter part>: its rounds within SIT_MAX_ROUNDS, and at least one once seated (a seat is a round)
st_rounds_ok() {
	local r; r=$(field rounds "$1")
	is_num "$r" || return 1
	[ "$r" -le "$SIT_MAX_ROUNDS" ] || return 1
	! st_seated_in "$1" || [ "$r" -ge 1 ]
}

# sit_hold <watcher> <NPC key> <label>: 7b. the watcher's copy, once in, stays in for SIT_HOLD s (seated at every look,
# its ways in and out not tried again: never taken out and put back); one never put in has its tries end (the same
# counts over a further SIT_HOLD_TAIL s: no loop of quick stops and activates)
sit_hold() {
	local w=$1 key=$2 label=$3 part c0 c1 i looks=0 lost=0
	part=$(st_sitter_npc "$(dc "$w" sit)" "$key"); c0=$(st_churn "$part")
	if st_seated_in "$part"; then
		for ((i = 0; i < SIT_HOLD; i += 2)); do
			sleep 2; looks=$((looks + 1))
			part=$(st_sitter_npc "$(dc "$w" sit)" "$key")
			st_seated_in "$part" || lost=$((lost + 1))
		done
		c1=$(st_churn "$part")
		if [ "$lost" = 0 ] && [ -n "$c0" ] && [ "$c0" = "$c1" ]; then
			pass "$label: the $w's copy stays in it for ${SIT_HOLD} s, never taken out and put back" "quicks+stalls+stands $c1"
		else
			fail "$label: the $w's copy stays in it for ${SIT_HOLD} s, never taken out and put back" "out at $lost of $looks looks; quicks+stalls+stands $c0 -> $c1; $(echo "$part" | cut -c1-200)"
		fi
		# 7c. its seats counted as rounds, within SIT_MAX_ROUNDS (TLA+ SeatLoop F8)
		if st_rounds_ok "$part"; then
			pass "$label: the $w's copy's seats count as rounds, at most $SIT_MAX_ROUNDS (TLA+ SeatLoop F8)" "rounds=$(field rounds "$part") givenUp=$(field givenUp "$part")"
		else
			fail "$label: the $w's copy's seats count as rounds, at most $SIT_MAX_ROUNDS (TLA+ SeatLoop F8)" "rounds=$(field rounds "$part"); $(echo "$part" | cut -c1-200)"
		fi
		return
	fi
	sleep "$SIT_HOLD"
	c0=$(st_churn "$(st_sitter_npc "$(dc "$w" sit)" "$key")")
	sleep "$SIT_HOLD_TAIL"
	part=$(st_sitter_npc "$(dc "$w" sit)" "$key"); c1=$(st_churn "$part")
	if [ -n "$c0" ] && [ "$c0" = "$c1" ]; then
		pass "$label: the $w's copy, never put in, has its tries end (no loop in ${SIT_HOLD_TAIL} s)" "quicks+stalls+stands $c1 givenUp=$(field givenUp "$part")"
	else
		fail "$label: the $w's copy, never put in, has its tries end (no loop in ${SIT_HOLD_TAIL} s)" "quicks+stalls+stands $c0 -> $c1; $(echo "$part" | cut -c1-200)"
	fi
}

# sit_up_hold <watcher> <NPC key> <label>: 8b. the watcher's copy, up with its person, is not taken out of furniture
# again and again while its person stands (TLA+ SeatLoop F9)
_st_up_churn() {  # <sit reply> <NPC key>: its counts; "no row" when the reply has none for it (nothing seats it); empty: not read
	local part; part=$(st_sitter_npc "$1" "$2")
	if [ -n "$part" ]; then st_churn "$part"; elif [[ $1 == "ours in="* ]]; then echo "no row"; fi
}
sit_up_hold() {
	local w=$1 key=$2 label=$3 part c0 c1
	c0=$(_st_up_churn "$(dc "$w" sit)" "$key")
	sleep "$SIT_UP_HOLD"
	part=$(dc "$w" sit); c1=$(_st_up_churn "$part" "$key"); part=$(st_sitter_npc "$part" "$key")
	if [ -n "$c0" ] && [ "$c0" = "$c1" ]; then
		pass "$label: the $w's copy, up, is not taken out of anything again and again while its person stands (TLA+ SeatLoop F9)" "quicks+stalls+stands $c1"
	else
		fail "$label: the $w's copy, up, is not taken out of anything again and again while its person stands (TLA+ SeatLoop F9)" "quicks+stalls+stands $c0 -> $c1 in ${SIT_UP_HOLD} s; $(echo "$part" | cut -c1-200)"
	fi
}

sit_npc_way() {
	local m=$1 w=$2 kind=$3 label="sit npc $3 ($1's person, $2 watches)" mid pick key local found furn r part
	mid=$(field player "$(dc "$m" 'session status')")
	# 6. a person of the mover's, furniture of that kind, and the console's activate
	pick=$(person_pick "$m" "$w" "$label" rd_npc_pick)
	if [ -z "$pick" ]; then
		rig_fault state "$label: a person the $m runs that the $w shows (set-up)" "$(dc "$m" npcs | cut -c1-200)"
		return
	fi
	read -r key local <<<"$pick"
	found=$(dc "$m" "sit find $kind $SIT_RANGE markers"); furn=$(st_find "$found" id)
	if [ -z "$furn" ]; then
		if [ "$kind" = sit ]; then rig_fault state "$label: a free seat near the $m (set-up)" "$found"; else warn "$label: free $kind furniture near the $m (that kind is not tried)" "$found"; fi
		return
	fi
	# the furniture is the nearest to the player, not to the person: the person put by it first (console placement, said)
	say "$label: set-up (console placement): the $m's person $key (here $local) moved to $furn, then $furn.activate it"
	dc "$m" "console $local.moveto $furn" >/dev/null; sleep 1
	r=$(dc "$m" "console $furn.activate $local")
	if [ "$r" != ran ] || ! wait_until "$SIT_NPC_WAIT" st_npc_said "$m" "$key" "$furn"; then
		if [ "$kind" = sit ]; then
			rig_fault input "$label: the $m's person $key gets in $furn (the console's activate; set-up)" "console: $r; $(dc "$m" sit | cut -c1-220)"
		else
			warn "$label: the $m's person $key gets in $furn (the console's activate; that kind is not tried)" "console: $r; $(dc "$m" sit | cut -c1-220)"
		fi
		dc "$m" "sit off $local" >/dev/null
		return
	fi
	say "sit npc: the $m's person $key is in the $kind furniture $furn ($found; set-up)"

	# 7. the watcher's copy in its copy of it
	if wait_until "$SIT_WAIT" st_npc_seated "$w" "$key"; then
		pass "$label: the $w's copy of the person is in its copy of the furniture (seated=1 inWanted=1)" "$(st_sitter_npc "$(dc "$w" sit)" "$key" | cut -c1-220)"
	else
		npc_fail "$m" "$local" "$label: the $w's copy of the person is in its copy of the furniture (seated=1 inWanted=1)" "$(st_sitter_npc "$(dc "$w" sit)" "$key" | cut -c1-220); $(st_counts "$(dc "$w" sit)")"
	fi
	part=$(st_sitter_npc "$(dc "$w" sit)" "$key")
	if [ -n "$furn" ] && [ "$(field found "$part")" = "$furn" ]; then
		pass "$label: the $w puts it in the same furniture ($furn)" "kind=$(field kind "$part") seatedBy=$(field seatedBy "$part")"
	else
		npc_fail "$m" "$local" "$label: the $w puts it in the same furniture ($furn)" "found=$(field found "$part") lacked=$(field lacked "$part")"
	fi
	[ "$kind" = sit ] && sit_hold "$w" "$key" "$label"

	# 8. up
	r=$(dc "$m" "sit off $local")
	if [ "$r" != "off: $local" ]; then
		rig_fault state "$label: the $m's person gets up (sit off; set-up)" "$r"
		return
	fi
	if wait_until "$SIT_WAIT" st_npc_up "$w" "$key"; then
		pass "$label: the $w's copy gets up with it" "$(st_counts "$(dc "$w" sit)")"
		[ "$kind" = sit ] && sit_up_hold "$w" "$key" "$label"
	else
		npc_fail "$m" "$local" "$label: the $w's copy gets up with it" "$(st_sitter_npc "$(dc "$w" sit)" "$key" | cut -c1-220)"
	fi
}

step_sit() {
	local w k
	for w in host vm; do still $w; done
	# the seat legs in SIT_SEAT_CELL (console placement, said): out in Riverwood the pad's straight walk to a seat stuck
	# on fences and houses (523 u short of one 950 u off; never reached one in a full round, full-19 at ca6cebd)
	section "sit: both players to $SIT_SEAT_CELL for the seat legs (console placement, set-up)"
	# the station legs there too when it has one (its cooking pot), the watcher's cell change then out to SMOKE_CELL: out
	# in Riverwood both walks of 3300 u to Hilde's tanning rack ended with it out of sight
	local inside=""
	if doors_coc "$SIT_SEAT_CELL"; then
		READY_CELL=$SIT_SEAT_CELL leg sit_way vm host sit
		READY_CELL=$SIT_SEAT_CELL leg sit_way host vm sit
		if [ -n "$(st_find "$(dc vm "sit find station $SIT_RANGE")" id)" ]; then
			inside=1
			READY_CELL=$SIT_SEAT_CELL SIT_CELL=$SMOKE_CELL leg sit_way vm host work
			READY_CELL=$SIT_SEAT_CELL SIT_CELL=$SMOKE_CELL leg sit_way host vm work
		fi
	fi
	section "sit: both back in $SMOKE_CELL (console placement, set-up)"
	doors_coc "$SMOKE_CELL" || return 0
	if [ -z "$inside" ]; then
		leg sit_way vm host work
		leg sit_way host vm work
	fi
	for k in sit sleep lean work; do
		leg -p vm host sit_npc_way vm host "$k"
		leg -p host vm sit_npc_way host vm "$k"
	done
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init sittest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# a reply in the format the plugin writes (Furniture::Command)
	R='ours in=1 state=3 furn=0001A2B3 base=000BB7C1 kind=sit marker=0 said=2 sent=3 | said npc=0001A693 furn=0001A2D0 base=000BAD0C kind=work | sitter player=2 on=1 kind=sit furn=0001A2C0 base=000BB7C1 found=0001A2C0 lacked=0 taken=0 near=1 dist=14 here=FF0008AE state=3 occupies=0001A2C0 inWanted=1 inOther=0 seated=1 held=1 assist=0 rounds=0 tried=activate seatedBy=activate givenUp=0 stands=0 quicks=0 stalls=0 marker=1 markerHere=1 sender=2 handover=0 heard=1 | sitter npc=0001A692 on=1 kind=sleep furn=0001A2E0 base=000F5A1B found=0001A2E0 lacked=0 taken=0 near=1 dist=30 here=0001A692 state=5 occupies=0001A2E0 inWanted=1 inOther=0 seated=0 held=1 assist=1 rounds=0 tried=activate seatedBy=none givenUp=0 stands=0 quicks=0 stalls=0 marker=255 markerHere=0 sender=2 handover=0 heard=1 | sits sent=3 heard=4 notBelieved=0 lacked=0 taken=0 activates=2 consoles=0 stands=0 quicks=0 releases=0 handedToUs=0 assistFrames=40 eventsKept=7'
	t "ours: our part only" "$(field in "$(st_ours "$R")")" 1
	t "ours: not a sitter's fields" "$(field seated "$(st_ours "$R")")" ""
	t "ours: in that furniture" "$(st_in_part "$(st_ours "$R")" 0001A2B3 && echo yes)" yes
	t "ours: not in another" "$(st_in_part "$(st_ours "$R")" 0001A2C0 || echo no)" no
	t "sitter: that player's part" "$(field found "$(st_sitter "$R" 2)")" 0001A2C0
	t "sitter: none not listed" "$(st_sitter "$R" 3)" ""
	t "sitter: not player 1 in player 12" "$(st_sitter "${R/player=2/player=12}" 1)" ""
	t "sitter npc: that NPC's part" "$(field kind "$(st_sitter_npc "$R" 0001A692)")" sleep
	t "sitter npc: none not listed" "$(st_sitter_npc "$R" 0001A693)" ""
	t "said npc: the furniture said" "$(st_said_npc "$R" 0001A693)" 0001A2D0
	t "said npc: none" "$(st_said_npc "$R" 0001A692)" ""
	t "counts" "$(field eventsKept "$(st_counts "$R")")" 7
	t "seated" "$(st_seated_in "$(st_sitter "$R" 2)" && echo yes)" yes
	t "seated: not while getting in" "$(st_seated_in "$(st_sitter_npc "$R" 0001A692)" || echo no)" no
	t "seated: not in other furniture" "$(st_seated_in "$(st_sitter "${R/inWanted=1 inOther=0 seated=1/inWanted=0 inOther=1 seated=1}" 2)" || echo no)" no
	t "up: none listed" "$(st_up_in "" && echo yes)" yes
	t "up: said up, standing, in nothing" "$(st_up_in 'sitter player=2 on=0 state=0 occupies=00000000' && echo yes)" yes
	t "up: not while still in it" "$(st_up_in 'sitter player=2 on=0 state=3 occupies=0001A2C0' || echo no)" no
	t "up: not while getting up" "$(st_up_in 'sitter player=2 on=0 state=4 occupies=00000000' || echo no)" no
	t "find: the furniture" "$(st_find 'furniture id=0001A2B3 base=000BB7C1 kind=sit bench=0 markers=2 dist=250 x=10 y=20 z=30 aimed=1' id)" 0001A2B3
	t "find: aimed" "$(st_find 'furniture id=0001A2B3 base=000BB7C1 kind=sit bench=0 markers=2 dist=250 x=10 y=20 z=30 aimed=0' aimed)" 0
	t "find: none" "$(st_find 'furniture none' id)" ""
	P='ref=0010E322 loaded3D=1 player=71 rootOff=0 pick: target=0010E322 targetActor=none grab=none hit=(30,599,-220)'
	t "pick: on that furniture" "$(st_pick_on "$P" 0010E322 && echo yes)" yes
	t "pick: not on another" "$(st_pick_on "$P" 00093C6C || echo no)" no
	t "pick: on nothing" "$(st_pick_on "${P/target=0010E322/target=none}" 0010E322 || echo no)" no
	t "pick: no reply" "$(st_pick_on "" 0010E322 || echo no)" no
	t "past: SIT_PAST beyond it from the player" "$(st_past "0 0 0" "100 0")" "160 0"
	t "past: on its spot, along +x" "$(st_past "5 5 0" "5 5")" "65 5"
	t "past: no place, nothing" "$(st_past "" "5 5")" ""

	# The player way, both games faked: the mover finds furniture, its view turns onto it (aimed after a few turns), A
	# puts it in and the left stick or B gets it up; the watcher's stand-in follows as the plugin would. The save and the
	# cell change are faked apart (sit_save and sit_cell are replaced: kept). FS_MODE: ok, nofurn (none found: the rig's
	# for a seat, a WARN for a station), noaim (the rig's), nosit (A does not put it in: the rig's), noseat (the stand-in
	# is never put in), wrongfurn (put in other furniture), nokept (no event kept: a WARN), stuck (the stand-in stays in
	# after its friend got up), noup (the mover does not get up: the rig's).
	fake_sit() {
		FS=$d/fs.$RANDOM; mkdir -p "$FS"; FS_MODE=$1
		echo 0 > "$FS/turns"; echo 0 > "$FS/in"; echo 0 > "$FS/was"; echo 0 > "$FS/keeps"
		dc() { local in part seated found kept st occ k; case "$1 $2" in
			"vm session status") echo "role=client connection=up welcomed=1 player=2 host=0 players=2" ;;
			"vm sit find "*)
				# a seat; a crafting station (bench type 7); a chopping block (a work spot with no bench type, nearer: what
				# `sit find work` gives, which no player leg may take)
				local fid=0001A2B3 b=0; k=sit
				case "$2" in "sit find station"*) k=work; b=7; [ "$FS_MODE" = chop ] && b=0 ;; "sit find work"*) k=work; fid=0001A2B9 ;; esac
				if [ "$FS_MODE" = nofurn ]; then echo "furniture none"
				else local aimed=0; [ "$(cat "$FS/turns")" -ge 3 ] && [ "$FS_MODE" != noaim ] && aimed=1
					echo "furniture id=$fid base=000BB7C1 kind=$k bench=$b markers=2 dist=300 x=500 y=600 z=0 aimed=$aimed"; fi ;;
			"vm where") echo "cell=${FS_CELL:-00009732} world=0000003C pos=(1,2,3)" ;;
			"vm console player.setpos x "*) echo "${2##* }" > "$FS/x"; echo ran ;;
			"vm walkto "[0-9]*) echo walked >> "$FS/walked"; echo "walking to (500,600)" ;;
			*" walkto") echo "not walking; last: arrived" ;;
			"vm pad stick r"*) echo $(( $(cat "$FS/turns") + 1 )) > "$FS/turns"; echo ok ;;
			"vm pad button a") [ "$FS_MODE" != nosit ] && { echo 1 > "$FS/in"; echo 1 > "$FS/was"; }; echo ok ;;
			"vm pad stick l"* | "vm pad button b") [ "$FS_MODE" != noup ] && echo 0 > "$FS/in"; echo ok ;;
			"vm sit")
				in=$(cat "$FS/in"); kept=$([ "$in" = 1 ] && [ "$FS_MODE" != nokept ] && echo 9 || echo 2)
				echo "ours in=$in state=$([ "$in" = 1 ] && echo 3 || echo 0) furn=$([ "$in" = 1 ] && echo 0001A2B3 || echo 00000000) base=000BB7C1 kind=sit marker=0 said=$in sent=1 | sits sent=1 heard=0 eventsKept=$kept" ;;
			"host sit")
				in=$(cat "$FS/in"); [ "$FS_MODE" = stuck ] && [ "$(cat "$FS/was")" = 1 ] && in=1
				k=sit; [ "$FS_KIND" = work ] && k=work
				part=""
				if [ "$in" = 1 ]; then
					seated=1; found=0001A2B3; st=3; occ=0001A2B3
					case "$FS_MODE" in noseat) seated=0; st=0; occ=00000000 ;; wrongfurn) found=0001A2B4 ;; esac
					part=" | sitter player=2 on=1 kind=$k furn=0001A2B3 base=000BB7C1 found=$found lacked=0 taken=0 near=1 dist=10 here=FF0008AE state=$st occupies=$occ inWanted=$seated inOther=0 seated=$seated held=1 assist=0 rounds=0 tried=activate seatedBy=activate givenUp=0 stands=0 quicks=0 stalls=0 marker=0 markerHere=0 sender=2 handover=0 heard=1"
				fi
				# after its friend got up: one stand asked for (none for a stand-in never put in), written in its update (nowrite: never)
				local sa=0 sw=0; [ "$(cat "$FS/was")" = 1 ] && [ "$(cat "$FS/in")" = 0 ] && [ "$FS_MODE" != noseat ] && { sa=1; [ "$FS_MODE" != nowrite ] && sw=1; }
				echo "ours in=0 state=0 furn=00000000 base=00000000 kind=- marker=255 said=0 sent=0$part | sits sent=0 heard=2 releases=0 stands=$sa standsWritten=$sw standsWaiting=$((sa - sw)) quicks=0 eventsKept=0" ;;
			*) echo ok ;; esac; }
		( sit_save() { echo 1 > "$FS/keeps"; }; sit_cell() { echo 2 > "$FS/keeps"; }
			A_OUT=$d/fs$RANDOM; mkdir -p "$A_OUT"; a_init fs >/dev/null; sit_way vm host "${FS_KIND:-sit}" >/dev/null; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}'; echo -n "keeps=$(cat "$FS/keeps")" )
	}
	# SIT_SPOTS: the player is put before the furniture of its row, no walk; a row's that is not the free one there gives way to
	# the next; a cell with no row, or none aimed at, walks as before
	SPOTS=$'000133C6 sit 0001A2B9 7 8 0 9 9\n000133C6 station 0001A2B3 5 8 0 9 9\n000133C6 sit 0001A2B3 6 8 0 9 9'
	spot() { SIT_SPOTS=$SPOTS FS_CELL=$1 fake_sit "${2:-ok}"; echo " x=$(cat "$FS/x" 2>/dev/null) walks=$(cat "$FS/walked" 2>/dev/null | grep -c .)"; }
	t "spot: put before the seat of its row, the taken one passed over; no walk" "$(spot 000133C6 | tr '\n' ' ')" "PASS:5 keeps=0 x=6 walks=0 "
	t "spot: the station's" "$(FS_KIND=work spot 000133C6 | tr '\n' ' ')" "PASS:5 keeps=2 x=5 walks=0 "
	t "spot: no row for the cell: it walks" "$(spot 0000AAAA | tr '\n' ' ')" "PASS:5 keeps=0 x= walks=1 "
	t "spot: a crosshair never on it is the rig's still" "$(spot 000133C6 noaim | tr '\n' ' ')" "RIG:1 keeps=0 x=6 walks=1 "
	t "spot: every row has its eight words and a kind" "$(awk 'NF && !(NF == 8 && $1 ~ /^[0-9A-F]{8}$/ && $2 ~ /^(sit|station)$/ && $3 ~ /^[0-9A-F]{8}$/)' <<<"$SIT_SPOTS")" ""
	# ok: in it (1), the same furniture (1), events kept (1), up (1); the host watches: no save, a seat: no cell change
	t "way: all of it works" "$(fake_sit ok)" "PASS:5 keeps=0"
	t "way: no seat is the rig's, and nothing else is tried" "$(fake_sit nofurn)" "RIG:1 keeps=0"
	t "way: a crosshair never on it is the rig's" "$(fake_sit noaim)" "RIG:1 keeps=0"
	t "way: a mover A does not put in is the rig's" "$(fake_sit nosit)" "RIG:1 keeps=0"
	# noseat: not in (1), no save or cell (1); the same furniture is still found (1), kept (1), up (1)
	t "way: a stand-in never put in fails" "$(fake_sit noseat)" "FAIL:2 PASS:3 keeps=0"
	t "way: a stand-in put in other furniture fails" "$(fake_sit wrongfurn)" "FAIL:1 PASS:4 keeps=0"
	t "way: no event kept is a WARN" "$(fake_sit nokept)" "PASS:4 WARN:1 keeps=0"
	t "way: a stand asked for and never written in the stand-in's update is a WARN" "$(fake_sit nowrite)" "PASS:4 WARN:1 keeps=0"
	t "way: a stand-in still in after its friend got up fails" "$(fake_sit stuck)" "FAIL:1 PASS:3 keeps=0"
	t "way: a mover that does not get up is the rig's" "$(fake_sit noup)" "PASS:3 RIG:1 keeps=0"
	t "way: at a station the watcher changes cell" "$(FS_KIND=work fake_sit ok)" "PASS:5 keeps=2"
	t "way: no station is a WARN" "$(FS_KIND=work fake_sit nofurn)" "WARN:1 keeps=0"
	# chop: the station asked for comes with no bench type (a chopping block from an older plugin): not tried, a WARN
	t "way: a work spot with no crafting menu is never a player's leg" "$(FS_KIND=work fake_sit chop)" "WARN:1 keeps=0"
	t "find kind: a player's work leg asks for a station" "$(st_find_kind work) $(st_find_kind sit)" "station sit"
	t "station: a bench type" "$(st_station 'furniture id=0001A2D0 base=000BAD0C kind=work bench=1 markers=1' && echo yes)" yes
	t "station: none with no bench type" "$(st_station 'furniture id=0001A2D1 base=000BAD0D kind=work bench=0 markers=1' || echo no)" no
	t "station: none when nothing found" "$(st_station 'furniture none' || echo no)" no

	# The NPC way, both games faked: the VM runs a person the host shows, its console puts it in furniture, `sit off`
	# gets it up; the host's copy follows as the plugin would. FN_MODE: ok, noperson (the rig's), nofurn (the rig's for a
	# seat, a WARN for the others), nosit (the console's activate puts no one in: the rig's for a seat, a WARN for the
	# others), noseat (the host's copy is never put in), stuck (the copy stays in after the person got up).
	fake_npc_sit() {
		FN=$d/fn.$RANDOM; mkdir -p "$FN"; FN_MODE=$1; echo 0 > "$FN/in"; echo 0 > "$FN/was"; echo 0 > "$FN/q"
		dc() { local in part seated; case "$1 $2" in
			"vm session status") echo "player=2" ;;
			"host session status") echo "player=1" ;;
			"vm npcs list") [ "$FN_MODE" = noperson ] && { echo "npcs=0"; return; }
				echo "npcs=1 | 0001A001 local=0001A001 owner=2 role=run kind=human at=(100,0,0) dead=0 child=0" ;;
			"host npcs list") echo "npcs=1 | 0001A001 local=0001A001 owner=2 role=copy kind=human at=(100,0,0) dead=0 child=0" ;;
			"vm sit find "*) [ "$FN_MODE" = nofurn ] && echo "furniture none" || echo "furniture id=0001A2E0 base=000F5A1B kind=${FN_KIND:-sit} bench=0 markers=1 dist=200 x=1 y=2 z=3 aimed=0" ;;
			"vm console 0001A2E0.activate 0001A001") [ "$FN_MODE" != nosit ] && { echo 1 > "$FN/in"; echo 1 > "$FN/was"; }; echo ran ;;
			"vm sit off 0001A001") echo 0 > "$FN/in"; echo "off: 0001A001" ;;
			"vm sit")
				in=$(cat "$FN/in")
				echo "ours in=0 state=0 furn=00000000 base=00000000 kind=- marker=255 said=$in sent=1$([ "$in" = 1 ] && echo " | said npc=0001A001 furn=0001A2E0 base=000F5A1B kind=sleep") | sits sent=1" ;;
			"host sit")
				in=$(cat "$FN/in"); [ "$FN_MODE" = stuck ] && [ "$(cat "$FN/was")" = 1 ] && in=1
				seated=1; [ "$FN_MODE" = noseat ] && seated=0
				local q; q=$(cat "$FN/q"); case "$FN_MODE" in churn) q=$((q + 1)); seated=$((q % 2)) ;; loop) q=$((q + 1)); seated=0 ;; outloop) [ "$in" = 0 ] && q=$((q + 1)) ;; esac; echo "$q" > "$FN/q"
				part=""; [ "$in" = 1 ] && part=" | sitter npc=0001A001 on=1 kind=sleep furn=0001A2E0 base=000F5A1B found=0001A2E0 state=7 occupies=0001A2E0 inWanted=$seated inOther=0 seated=$seated seatedBy=console quicks=$q stalls=0 stands=0 rounds=$([ "$FN_MODE" = rounds ] && echo 5 || echo $seated)"
				[ "$in" = 0 ] && [ "$FN_MODE" = outloop ] && part=" | sitter npc=0001A001 on=0 kind=sleep furn=0001A2E0 state=0 occupies=00000000 inWanted=0 inOther=1 seated=0 quicks=$q stalls=0 stands=0 rounds=0"
				echo "ours in=0 state=0$part | sits sent=0 heard=1" ;;
			*) echo ok ;; esac; }
		( pos_of() { echo "0 0 0"; }; A_OUT=$d/fn$RANDOM; mkdir -p "$A_OUT"; a_init fn >/dev/null; sit_npc_way vm host "${FN_KIND:-sit}" >/dev/null; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' )
	}
	# ok: in it (1), the same furniture (1), the hold (1), its rounds (1), up (1), up held (1)
	t "npc: all of it works, and the copy stays in its seat" "$(fake_npc_sit ok)" "PASS:6 "
	t "npc: a copy taken out and put back again and again fails the hold" "$(fake_npc_sit churn)" "FAIL:1 PASS:4 "
	t "npc: a copy put in its seat more than SIT_MAX_ROUNDS times fails (F8)" "$(fake_npc_sit rounds)" "FAIL:1 PASS:5 "
	t "up: counts, a reply with no row for it, no reply" "$(_st_up_churn "ours in=0 state=0 | sitter npc=0001A001 on=0 quicks=2 stalls=0 stands=1 rounds=0" 0001A001),$(_st_up_churn "ours in=0 state=0" 0001A001),$(_st_up_churn "" 0001A001),$(_st_up_churn "error: timed out" 0001A001)" "2+0+1,no row,,"
	t "npc: a copy taken out of furniture again and again while its person stands fails (F9)" "$(fake_npc_sit outloop)" "FAIL:1 PASS:5 "
	t "rounds: within, and one once seated" "$(st_rounds_ok 'sitter npc=1 seated=1 inWanted=1 rounds=3' && echo yes)" yes
	t "rounds: none once seated fails (a seat is a round)" "$(st_rounds_ok 'sitter npc=1 seated=1 inWanted=1 rounds=0' || echo no)" no
	t "rounds: none while not seated" "$(st_rounds_ok 'sitter npc=1 seated=0 inWanted=1 rounds=0' && echo yes)" yes
	t "rounds: past the most fails" "$(st_rounds_ok 'sitter npc=1 seated=1 inWanted=1 rounds=4' || echo no)" no
	t "rounds: not listed fails" "$(st_rounds_ok 'sitter npc=1 seated=1 inWanted=1' || echo no)" no
	t "npc: a copy never put in whose tries never end fails" "$(fake_npc_sit loop)" "FAIL:2 PASS:3 "
	t "npc: no hold for a bed (only seats)" "$(FN_KIND=sleep fake_npc_sit ok)" "PASS:3 "
	t "npc: no person is the rig's" "$(fake_npc_sit noperson)" "RIG:1 "
	t "npc: no seat is the rig's" "$(fake_npc_sit nofurn)" "RIG:1 "
	t "npc: no bed is a WARN" "$(FN_KIND=sleep fake_npc_sit nofurn)" "WARN:1 "
	t "npc: a console activate that puts no one in a seat is the rig's" "$(fake_npc_sit nosit)" "RIG:1 "
	t "npc: one that puts no one in a lean spot is a WARN" "$(FN_KIND=lean fake_npc_sit nosit)" "WARN:1 "
	# noseat: not in (1), the same furniture is still found (1), its tries end (1), up (1), up held (1)
	t "npc: a copy never put in fails" "$(fake_npc_sit noseat)" "FAIL:1 PASS:4 "
	t "npc: a copy still in after the person got up fails" "$(fake_npc_sit stuck)" "FAIL:1 PASS:4 "

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "sit is a step" "$(case " $STEPS " in *" sit "*) echo yes ;; esac)" yes
	t "sit comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' sit')" 1
	t "sit needs a session" "$(case " $SESSION_STEPS " in *" sit "*) echo yes ;; esac)" yes
	t "sit runs by default" "$(case " $OPTIN_STEPS " in *" sit "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "sit.sh selftest: all ok" || echo "sit.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
