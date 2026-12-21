#!/bin/bash
# steps/travel.sh: the rig step `travel` (docs/DESIGN.md "Travel together"), sourced by steps.sh. A player's fast travel
# is offered to a friend near them, who takes it with the follow key and arrives with them; a carriage ride is offered
# the same way. Not run in a game yet.
#
#   step_travel                                  the step
#   bash tools/rig/steps/travel.sh selftest      the step's reading and its checks with both games faked (CI runs it)
#
# Fast travel, each way (the traveller goes, its friend follows), both players put together in SMOKE_CELL first (coc,
# console placement, said):
#   1. A place both maps can fast travel to: `mapshare near TRAVEL_FAR` in each game (MapShare::Command: the map markers
#      of the player's worldspace, nearest first), the nearest marker that both list with travel=1, at least TRAVEL_MIN
#      from each player (a trip, not a step). None is a set-up the rig lacks (rig_setup): the maps step shares markers.
#   2. The traveller fast travels there by the game's own call (`travel go <marker>`: Game.FastTravel, SE 1.7.104
#      +A240A0, the same queued move the map's own fast travel makes): it must land within TRAVEL_ARRIVE of the marker
#      (where it lands: the marker's linked travel marker, `mapshare ref` lands=; not the marker itself, up to 8770 u off)
#      (not landing is the rig's input: a RIG verdict) and say its trip (sent= up).
#  2b. The traveller's stand-in of its friend, left where the friend still stands, is in a cell that is no longer
#      attached: it is kept out of that cell's changes (its record dropped each frame, RemotePlayers KeepDetachedOut: detachedKept=
#      up within TRAVEL_DETACH_WAIT; TLA+ SavePath F2: else the cell's unload keeps it and a save writes it). A stand-in
#      taken away by the trip instead is a WARN (not exercised).
#   3. The friend, near when it went, is offered the trip: its offers= up with offer=<that marker>, within
#      TRAVEL_OFFER_WAIT.
#   4. The friend takes it with the follow key (`travel` key=, F7 by default), pressed on its keyboard (`pad unplug`
#      first, then `keys press`: the game ignores keys while it sees a pad): follows= up and the offer gone.
#   5. Both in one space, the friend within TRAVEL_ARRIVE of the marker and within TRAVEL_TOGETHER of the traveller, and
#      each game's stand-in of the other is placed and within TRAVEL_STANDIN of where that friend stands.
# A carriage, the rider talking with the driver as a player does (CARRIAGE_DRIVER, Whiterun's by default):
#   6. Both put at the driver (console `player.moveto`: placement, said), the rider given CARRIAGE_GOLD gold (console
#      `player.additem`, set-up: a ride costs gold).
#   7. The rider walks up to the driver and talks (talk.sh's talk_open: walkto, the crosshair on it, a), picks the
#      carriage's own topic (`travel topics`: the open talk's topics, in the menu's order; the one that is
#      CARRIAGE_TOPIC) with the pad (down, a; again while its list is not replaced by the destinations), then the first
#      destination its quest offers (a topic of that quest that is in neither the first list nor CARRIAGE_NEVERMIND),
#      each press made once the menu shows its list and takes one (tv_ready: an a while a line plays only skips it),
#      the destination picked again while the destinations stay listed (the a skipped a line). Then, the talk over, the
#      rider sits in the carriage (`use CARRIAGE_SEAT`): the destination only readies the ride, sitting starts it
#      (CarriageSystemScript, bWaitForPlayerToSit).
#   8. The ride is said (sent= up, its last= the map marker nearest where the carriage leaves the rider), and the
#      friend is offered it, takes it with the key and arrives as in 4 and 5 (the rider stands at the carriage's spot,
#      the friend at the marker nearest it: within CARRIAGE_TOGETHER).
#   9. Both put back together in SMOKE_CELL (coc).
# Not on the rig: a friend too far to be offered (TravelRules is unit tested), a trip refused (combat, weight), the
# map's own cursor and its fast travel prompt (the map is driven with the mouse; Game.FastTravel is the move it makes).

TRAVEL_MIN=${TRAVEL_MIN:-8000}               # u: a destination at least this far from each player
TRAVEL_FAR=${TRAVEL_FAR:-60000}              # u: the markers looked for within this of each player
TRAVEL_WAIT=${TRAVEL_WAIT:-60}               # s: for a trip to land (a loading screen) and the player to be in the world
TRAVEL_OFFER_WAIT=${TRAVEL_OFFER_WAIT:-20}   # s: for the friend's game to hear the trip and offer it (TravelRules: 60 s to take it)
TRAVEL_KEY_WAIT=${TRAVEL_KEY_WAIT:-10}       # s: for the follow key to be taken
TRAVEL_ARRIVE=${TRAVEL_ARRIVE:-3000}         # u: from where fast travel to a marker lands (its lands=), where it puts a player
TRAVEL_TOGETHER=${TRAVEL_TOGETHER:-4000}     # u: between the two after a trip together
TRAVEL_STANDIN=${TRAVEL_STANDIN:-600}        # u: a stand-in from where its friend stands, once both are there
TRAVEL_NEAR=${TRAVEL_NEAR:-3500}             # u: the friend from the traveller before a trip (under TravelRules::FOLLOW_NEAR, 4000)
TRAVEL_DETACH_WAIT=${TRAVEL_DETACH_WAIT:-10}  # s: for the stand-in left in the cell the traveller left to be kept out of its changes
CARRIAGE_DRIVER=${CARRIAGE_DRIVER:-00013698} # Whiterun's carriage driver (Skyrim.esm ACHR 00013698, CarriageDriverWhiterun)
CARRIAGE_TOPIC=${CARRIAGE_TOPIC:-00017EEF}   # the carriage's topic, "I'd like to go to..." (DIAL 00017EEF, of quest 00017F01)
CARRIAGE_NEVERMIND=${CARRIAGE_NEVERMIND:-000CDF54}  # its "never mind" (DIAL 000CDF54)
CARRIAGE_GOLD=${CARRIAGE_GOLD:-200}          # gold given to the rider (rides cost 20 to 50)
CARRIAGE_SEAT=${CARRIAGE_SEAT:-001070F0}     # the driver's carriage seat (REFR 001070F0: 00013698's linked ref of keyword LinkCarriageSeat 00107701)
CARRIAGE_WAIT=${CARRIAGE_WAIT:-60}           # s: from sitting in the carriage to the ride said (vanilla: 6 s of chatter and a fade first)
CARRIAGE_PICKS=${CARRIAGE_PICKS:-3}          # tries at the carriage topic and at its destination (an a while a line plays skips it)
CARRIAGE_TOGETHER=${CARRIAGE_TOGETHER:-7000} # u: the rider (at the carriage's spot) from the friend (at the marker nearest it: MARKER_NEAR 6000)
TALK_READY_WAIT=${TALK_READY_WAIT:-20}       # s: for the Dialogue Menu to show its list and take a press (the NPC's line done)

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# tv_lines <reply "head | line | line">: its lines after the head, one a line
tv_lines() { sed 's/ | /\n/g' <<<"$1" | tail -n +2; }
# tv_pick <traveller's mapshare near> <friend's mapshare near> <min>: the nearest marker both list with travel=1, at
# least min from each player; 1 when there is none
tv_pick() {
	local line id d other od
	while IFS= read -r line; do
		[ "$(field travel "$line")" = 1 ] || continue
		id=$(field ref "$line"); d=$(field dist "$line")
		is_num "$d" && [ "${d%.*}" -ge "$3" ] || continue
		other=$(tv_lines "$2" | grep -m1 "^ref=$id ") || continue
		od=$(field dist "$other")
		[ "$(field travel "$other")" = 1 ] && is_num "$od" && [ "${od%.*}" -ge "$3" ] || continue
		echo "$id"; return 0
	done < <(tv_lines "$1")
	return 1
}
# tv_why <mover's near reply> <friend's near reply> <min u>: why each marker is passed over, one "ref: reason" per line
tv_why() {
	local line id d other od
	while IFS= read -r line; do
		id=$(field ref "$line"); d=$(field dist "$line")
		if ! is_num "$d" || [ "${d%.*}" -lt "$3" ]; then echo "$id: ${d:-?} u from the mover"; continue; fi
		[ "$(field travel "$line")" = 1 ] || { echo "$id: the mover cannot travel to it (travel=0 visible=$(field visible "$line"))"; continue; }
		other=$(tv_lines "$2" | grep -m1 "^ref=$id ") || { echo "$id: the friend does not list it"; continue; }
		od=$(field dist "$other")
		[ "$(field travel "$other")" = 1 ] || { echo "$id: the friend cannot travel to it"; continue; }
		is_num "$od" && [ "${od%.*}" -ge "$3" ] || { echo "$id: ${od:-?} u from the friend"; continue; }
		echo "$id: fit"
	done < <(tv_lines "$1")
}
# tv_unfound <mover's near reply> <min u>: the nearest named marker far enough that the mover's map lacks for travel
tv_unfound() {
	local line d
	while IFS= read -r line; do
		[ "$(field named "$line")" = 1 ] && [ "$(field travel "$line")" != 1 ] || continue
		d=$(field dist "$line"); is_num "$d" && [ "${d%.*}" -ge "$2" ] || continue
		field ref "$line"; return 0
	done < <(tv_lines "$1")
	return 1
}
# tv_key <travel reply>: its follow key as `keys press` names it (lower case); nothing when off
tv_key() { local k; k=$(field key "$1"); [ -n "$k" ] && [ "$k" != off ] && tr '[:upper:]' '[:lower:]' <<<"$k"; }
# tv_offer <travel reply>: the marker offered ("none" when no offer stands)
tv_offer() { field offer "$1"; }
# tv_topic_at <topics reply> <topic>: where that topic stands in the menu (i=); 1 when it is not there
tv_topic_at() { local line; line=$(tv_lines "$1" | grep -m1 " topic=$2 ") || return 1; field i "$line"; }
# tv_quest_of <topics reply> <topic>: that topic's quest
tv_quest_of() { local line; line=$(tv_lines "$1" | grep -m1 " topic=$2 ") || return 1; field quest "$line"; }
# tv_dest <topics reply> <quest> <not...>: "i topic" of the first topic of that quest that is none of the others
tv_dest() {
	local line all=$1 q=$2 tp x; shift 2
	while IFS= read -r line; do
		[ "$(field quest "$line")" = "$q" ] || continue
		tp=$(field topic "$line")
		for x in "$@"; do [ "$tp" = "$x" ] && continue 2; done
		echo "$(field i "$line") $tp"; return 0
	done < <(tv_lines "$all")
	return 1
}

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

tv_n() { field "$2" "$(dc "$1" travel)"; }
tv_ge() { local v; v=$(tv_n "$1" "$2"); is_num "$v" && [ "$v" -ge "$3" ]; }
# tv_marker_at <who> <marker>: "x y z" of where fast travel to that marker lands, as that game has it: its lands= (the
# marker's linked reference, MapShare::Command), at= from a plugin that does not say it. Fast travel lands a player
# on the marker's linked travel marker, not on the marker: 000162A4 (Riverwood) stands at (21941,-44792), its linked
# 0001E614 at (19345,-46707), where a rig run's trip put the host, 3226 u from the marker; in Skyrim.esm 74 of the 353
# linked markers land over TRAVEL_ARRIVE from it, up to 8770 u.
tv_marker_at() { local r; r=$(dc "$1" "mapshare ref $2"); if [[ $r == *" lands=("* ]]; then xyz ' lands=' "$r"; else xyz ' at=' "$r"; fi; }
# tv_at <who> <marker>: that game's player is in the world within TRAVEL_ARRIVE of the marker
tv_at() {
	local d; in_world "$1" || return 1
	d=$(dist2 "$(pos_of "$1")" "$(tv_marker_at "$1" "$2")")
	is_num "$d" && [ "$d" -le "$TRAVEL_ARRIVE" ]
}
# tv_far <who> <marker>: why tv_at is not so: how far from where the trip lands, and the whole of where (its menus)
tv_far() {
	local w l d; w=$(dc "$1" where); l=$(tv_marker_at "$1" "$2"); d=$(dist2 "$(xyz 'pos=' "$w")" "$l")
	echo "${d:-?} u from where it lands (${l:-unread}; within $TRAVEL_ARRIVE wanted); where: $(cut -c1-80 <<<"$w") ... $(grep -oE 'menus=.*' <<<"$w")"
}
tv_offered() { [ "$(tv_offer "$(dc "$1" travel)")" = "$2" ] && tv_ge "$1" offers "$3"; }
tv_moved() { local d; in_world "$1" || return 1; d=$(dist2 "$(pos_of "$1")" "$2"); is_num "$d" && [ "$d" -ge "$TRAVEL_MIN" ]; }

# tv_follow <traveller> <friend> <marker> <what> <offers before> <follows before> <together>: the friend is offered the
# trip, takes it with its key and arrives with the traveller; each stand-in with its friend
tv_follow() {
	local t=$1 f=$2 id=$3 what=$4 offers0=$5 follows0=$6 near=$7 key r d
	if wait_until "$TRAVEL_OFFER_WAIT" tv_offered "$f" "$id" $((offers0 + 1)); then pass "$f: offered the $t's $what (to $id)" "$(dc "$f" travel | cut -c1-160)"
	else fail "$f: offered the $t's $what (to $id)" "$(dc "$f" travel | cut -c1-240)"; return 1; fi
	key=$(tv_key "$(dc "$f" travel)")
	[ -n "$key" ] || { rig_setup state "$f: has a follow key" "$(dc "$f" travel | cut -c1-160)"; return 1; }
	dc "$f" 'pad unplug' >/dev/null; sleep 1
	r=$(dc "$f" "keys press $key 100")
	[[ $r == error* ]] && { rig_broken input "$f: presses its follow key ($key)" "keys replied '$r'"; return 1; }
	if wait_until "$TRAVEL_KEY_WAIT" tv_ge "$f" follows $((follows0 + 1)); then pass "$f: takes the offer with its follow key ($key)" "follows=$(tv_n "$f" follows)"
	else fail "$f: takes the offer with its follow key ($key)" "$(dc "$f" travel | cut -c1-240)"; return 1; fi
	expect_eq "$f: the offer is gone once taken" "$(tv_offer "$(dc "$f" travel)")" none
	if [ "$what" = "fast travel" ]; then
		if wait_until "$TRAVEL_WAIT" tv_at "$f" "$id"; then pass "$f: arrives at $id" "$(dc "$f" where | cut -c1-80)"
		else fail "$f: arrives at $id" "$(tv_far "$f" "$id")"; return 1; fi
	else
		wait_until "$TRAVEL_WAIT" in_world "$f" || { fail "$f: back in the world after its trip" "$(dc "$f" where | cut -c1-120)"; return 1; }
	fi
	expect_eq "$f: in the $t's space" "$(space_in "$(dc "$f" where)")" "$(space_in "$(dc "$t" where)")"
	d=$(dist2 "$(pos_of "$f")" "$(pos_of "$t")")
	is_num "$d" && expect_le "$f: with the $t after the $what" "$d" "$near" u || fail "$f: with the $t after the $what" "no places: $(pos_of "$f") / $(pos_of "$t")"
	tv_standins "$t" "$f"
}

# tv_standins <a> <b>: each game's stand-in of the other is placed and stands where that friend stands
tv_standins() {
	local w o
	for w in "$1" "$2"; do
		o=$(other "$w")
		if ! wait_until 30 placed "$w"; then fail "$w: has its stand-in of the $o where they went" "$(dc "$w" standins | cut -c1-160)"; continue; fi
		wait_until 15 tv_standin_with "$w"
		expect_le "$w: its stand-in of the $o stands where the $o stands" "$(dist2 "$(standin_at "$w")" "$(pos_of "$o")")" "$TRAVEL_STANDIN" u
	done
}
tv_standin_with() { local d; d=$(dist2 "$(standin_at "$1")" "$(pos_of "$(other "$1")")"); is_num "$d" && [ "$d" -le "$TRAVEL_STANDIN" ]; }

# tv_way <traveller> <friend>: one fast travel together
# tv_detached_ge <who> <n>: that game's detachedKept= is n or more
tv_detached_ge() { local v; v=$(field detachedKept "$(dc "$1" standins)"); is_num "$v" && [ "$v" -ge "$2" ]; }
# tv_detached <traveller> <detachedKept before>: 2b. its stand-in of the friend left behind is kept out of the detached
# cell's changes (TLA+ SavePath F2)
tv_detached() {
	local t=$1 dk0=$2 r
	if ! is_num "$dk0"; then fail "$t: its stand-in left in the cell it left is kept out of that cell's changes (detachedKept=; TLA+ SavePath F2)" "no detachedKept= before the trip"; return; fi
	if wait_until "$TRAVEL_DETACH_WAIT" tv_detached_ge "$t" $((dk0 + 1)); then
		r=$(dc "$t" standins); pass "$t: its stand-in left in the cell it left is kept out of that cell's changes (detachedKept=; TLA+ SavePath F2)" "detachedKept $dk0 -> $(field detachedKept "$r") detachedNow=$(field detachedNow "$r")"
	elif ! placed "$t"; then
		warn "$t: its stand-in left in the cell it left is kept out of that cell's changes (TLA+ SavePath F2)" "not exercised: the stand-in was taken away with the trip"
	else
		fail "$t: its stand-in left in the cell it left is kept out of that cell's changes (detachedKept=; TLA+ SavePath F2)" "detachedKept $dk0 -> $(field detachedKept "$(dc "$t" standins)") after $TRAVEL_DETACH_WAIT s; $(dc "$t" standins | cut -c1-160)"
	fi
}

tv_way() {
	local t=$1 f=$2 tn fn id r d sent0 offers0 follows0 dk0
	section "travel: the $t fast travels, the $f follows"
	for r in "$t" "$f"; do still "$r"; shut_menus "$r" || true; done
	d=$(dist2 "$(pos_of "$t")" "$(pos_of "$f")")
	is_num "$d" && [ "$d" -le "$TRAVEL_NEAR" ] || { rig_fault state "both: near each other before the $t's trip" "${d:-no places} u apart"; return 1; }
	tn=$(dc "$t" "mapshare near $TRAVEL_FAR"); fn=$(dc "$f" "mapshare near $TRAVEL_FAR")
	[[ $tn == near=* ]] || { rig_broken game "$t: lists the map markers near it" "$(cut -c1-160 <<<"$tn")"; return 1; }
	[[ $fn == near=* ]] || { rig_broken game "$f: lists the map markers near it" "$(cut -c1-160 <<<"$fn")"; return 1; }
	if ! id=$(tv_pick "$tn" "$fn" "$TRAVEL_MIN"); then
		# a run that starts here (--only travel) has fewer places found than one after the other steps: the nearest far
		# place put on both maps as a quest does (`mapshare add`, AddToMap(true); said), then the lists read again
		say "travel: set-up: no marker both can fast travel to from the $t: $(tv_why "$tn" "$fn" "$TRAVEL_MIN" | grep -v ': [0-9?]* u from the mover' | head -12 | tr '\n' ';')"
		local add
		if add=$(tv_unfound "$tn" "$TRAVEL_MIN"); then
			say "travel: set-up (dev mapshare add): $add put on both maps, ready for fast travel: $t '$(dc "$t" "mapshare add $add")', $f '$(dc "$f" "mapshare add $add")'"
			sleep 2
			tn=$(dc "$t" "mapshare near $TRAVEL_FAR"); fn=$(dc "$f" "mapshare near $TRAVEL_FAR")
		fi
		id=$(tv_pick "$tn" "$fn" "$TRAVEL_MIN") ||
			{ rig_setup state "both: a marker both can fast travel to, $TRAVEL_MIN u or more away" "$t: $(tv_why "$tn" "$fn" "$TRAVEL_MIN" | grep -v ': [0-9?]* u from the mover' | head -12 | tr '\n' ';')"; return 1; }
	fi
	sent0=$(tv_n "$t" sent); offers0=$(tv_n "$f" offers); follows0=$(tv_n "$f" follows)
	is_num "$sent0" && is_num "$offers0" && is_num "$follows0" || { rig_broken game "both: read their trips" "$t $(dc "$t" travel | cut -c1-120); $f $(dc "$f" travel | cut -c1-120)"; return 1; }
	dk0=$(field detachedKept "$(dc "$t" standins)")
	r=$(dc "$t" "travel go $id")
	[[ $r == going* ]] || { rig_broken input "$t: fast travels to $id (Game.FastTravel)" "travel go replied '$r'"; return 1; }
	if wait_until "$TRAVEL_WAIT" tv_at "$t" "$id"; then pass "$t: fast travels to $id (Game.FastTravel)" "$(dc "$t" where | cut -c1-80)"
	else rig_fault state "$t: fast travels to $id (Game.FastTravel)" "$(tv_far "$t" "$id")"; return 1; fi
	tv_detached "$t" "$dk0"
	expect_ge "$t: says its trip" "$(tv_n "$t" sent)" $((sent0 + 1))
	tv_follow "$t" "$f" "$id" "fast travel" "$offers0" "$follows0" "$TRAVEL_TOGETHER"
}

# tv_ready <topics reply>: the Dialogue Menu shows its list and takes a press (shown=1 progress=1: the menu's movie,
# TravelTogether's MenuState). Only then does an a pick a row: while the NPC's line plays (the movie's TOPIC_CLICKED or
# SHOW_GREETING) an a only skips the line (SkipText, SE 1.7.104 +92AB30), and with progress off (ALLOW_PROGRESS_DELAY
# after each change) it does nothing. The engine replaces its list (what `travel topics` lists) at the click (+92AB70 ->
# +5EFB90), before the answer plays: f14 and f15 saw the destinations listed, pressed a on the first at once while the
# driver still answered "I'd like to go to...", skipped that line, and the menu stood on the destinations, no pick made.
# A plugin that does not say (no shown=, or ?) is taken as ready: the picks' tries are all there is then.
tv_ready() {
	local s p; s=$(field shown "$1"); p=$(field progress "$1")
	{ [ "$s" = 1 ] || [ -z "$s" ] || [ "$s" = "?" ]; } && { [ "$p" = 1 ] || [ -z "$p" ] || [ "$p" = "?" ]; }
}
tv_menu_ready() { tv_ready "$(dc "$1" 'travel topics')"; }
# tv_choose <who> <i>: once the menu takes a press (tv_ready, up to TALK_READY_WAIT), the pad's down i times, then a (the
# menu's first line is where the highlight starts)
tv_choose() {
	local k; wait_until "$TALK_READY_WAIT" tv_menu_ready "$1" || true
	for ((k = 0; k < $2; k++)); do dc "$1" 'pad button down' >/dev/null; sleep 0.4; done; dc "$1" 'pad button a' >/dev/null
}
# tv_dests <who> <quest> <the first list's topics...>: the carriage's destinations are listed: the branch topic gone (its
# list replaced by the branch's own) and a topic of the quest there that the first list had not. f13b: the first list
# had the carriage quest's 000C41D3 beside the branch topic, so "any other topic of the quest" was true before the pick
# took and the rig picked 000C41D3, not a destination: no ride was ever asked for.
tv_dests() {
	local tp; tp=$(dc "$1" 'travel topics')
	! tv_topic_at "$tp" "$CARRIAGE_TOPIC" >/dev/null && tv_dest "$tp" "$2" "$CARRIAGE_TOPIC" "$CARRIAGE_NEVERMIND" "${@:3}" >/dev/null
}
# tv_left_dests <who> <quest> <the first list's topics...>: the destinations are no longer the engine's list (a pick took:
# the list is replaced at the click) or the talk is over; an a that only skipped a line leaves them listed
tv_left_dests() { ! tv_dests "$@"; }
# tv_topics <topics reply>: its topics' ids
tv_topics() { local line; while IFS= read -r line; do field topic "$line"; done < <(tv_lines "$1"); }

# tv_carriage_seats <who>: the carriage as a vehicle for CARRIAGE_RIDERS riders, by the seat rules the opening's carts use
# (src/game/SeatRules.h): the reference around its seat CARRIAGE_SEAT whose bounds hold it (`newgame seats around`), its free
# seats past its own riders (the driver), and where the rest go (extra carriages behind). More than one free seat: a ride
# is never one rider's.
CARRIAGE_RIDERS=${CARRIAGE_RIDERS:-10}
tv_carriage_seats() {
	local r s
	r=$(dc "$1" "newgame seats around $CARRIAGE_SEAT 600 $CARRIAGE_RIDERS")
	s=$(field seats "$r")
	if [[ $r == vehicle=* ]] && is_num "$s" && [ "$s" -ge 2 ]; then
		pass "$1: the carriage seats more than one rider ($s free seats; of $CARRIAGE_RIDERS riders $(field seated "$r") in it, $(field convoys "$r") extra carriage(s) for the rest)" "$r"
	else fail "$1: the carriage seats more than one rider, as the opening's carts do" "${r:-no reply}"; fi
}
# tv_carriage <rider> <friend>: the rider takes the carriage, the friend follows
tv_carriage() {
	local t=$1 f=$2 w tp i q k r top pick dest p0 sent0 offers0 follows0
	section "travel: the $t takes the carriage, the $f follows"
	for w in "$f" "$t"; do
		doors_run "$w: put at the carriage driver $CARRIAGE_DRIVER (console player.moveto: placement)" "$w" "console player.moveto $CARRIAGE_DRIVER" ran || return 1
	done
	sleep 3
	for w in "$t" "$f"; do wait_until 60 in_world "$w" || { rig_unhealed state "$w: at the carriage" "$(dc "$w" where | cut -c1-120)"; return 1; }; done
	wait_until 30 placed "$t" && wait_until 30 placed "$f" || { fail "both: each has its stand-in of the other at the carriage" "$(dc "$t" standins | cut -c1-120)"; return 1; }
	tv_carriage_seats "$t"
	doors_run "$t: given $CARRIAGE_GOLD gold for the ride (console player.additem)" "$t" "console player.additem 0000000F $CARRIAGE_GOLD" ran || return 1
	p0=$(pos_of "$t")
	sent0=$(tv_n "$t" sent); offers0=$(tv_n "$f" offers); follows0=$(tv_n "$f" follows)
	is_num "$sent0" && is_num "$offers0" && is_num "$follows0" || { rig_broken game "both: read their trips" "$(dc "$t" travel | cut -c1-120)"; return 1; }
	talk_open "$t" "$CARRIAGE_DRIVER" || return 1
	sleep 2
	tp=$(dc "$t" 'travel topics')
	if ! i=$(tv_topic_at "$tp" "$CARRIAGE_TOPIC"); then
		rig_setup state "$t: the driver offers the carriage's topic $CARRIAGE_TOPIC" "$(cut -c1-300 <<<"$tp")"; talk_leave "$t" quiet; return 1
	fi
	q=$(tv_quest_of "$tp" "$CARRIAGE_TOPIC")
	top=$(tv_topics "$tp")
	# an a while the driver's greeting still plays ends the line, not picks: the pick again (from the top: the first
	# line), up to CARRIAGE_PICKS times, while the destinations are not listed
	for ((k = 1; k <= CARRIAGE_PICKS; k++)); do
		i=$(tv_topic_at "$(dc "$t" 'travel topics')" "$CARRIAGE_TOPIC") || break
		tv_choose "$t" "$i"
		wait_until 10 tv_dests "$t" "$q" $top && break
	done
	# shellcheck disable=SC2086
	if ! tv_dests "$t" "$q" $top; then
		rig_fault input "$t: picks the carriage's topic (down $i, a; $CARRIAGE_PICKS tries)" "the topics now: $(dc "$t" 'travel topics' | cut -c1-300)"; talk_leave "$t" quiet; return 1
	fi
	pass "$t: picks the carriage's topic (down $i, a; try $k)" "$(dc "$t" 'travel topics' | cut -c1-160)"
	# shellcheck disable=SC2086
	pick=$(tv_dest "$(dc "$t" 'travel topics')" "$q" "$CARRIAGE_TOPIC" "$CARRIAGE_NEVERMIND" $top)
	# the pick takes when the engine's list leaves the destinations (it is replaced at the click, +92AB70 -> +5EFB90); an
	# a that only skipped a line leaves them listed: picked again, up to CARRIAGE_PICKS times
	for ((k = 1; k <= CARRIAGE_PICKS; k++)); do
		tv_choose "$t" "${pick% *}"
		# shellcheck disable=SC2086
		wait_until 10 tv_left_dests "$t" "$q" $top && break
	done
	# shellcheck disable=SC2086
	if ! tv_left_dests "$t" "$q" $top; then
		rig_fault input "$t: picks the destination ${pick#* } (down ${pick% *}, a; $CARRIAGE_PICKS tries)" "the topics now: $(dc "$t" 'travel topics' | cut -c1-300)"; talk_leave "$t" quiet; return 1
	fi
	pass "$t: picks the destination ${pick#* } (down ${pick% *}, a; try $k)" "$(dc "$t" 'travel topics' | cut -c1-160)"
	# The destination's info (INFO 0009E65D, its one fragment TIF__0009E65D on the info's end) calls
	# CarriageSystemScript.Travel, which only readies the ride: bWaitForPlayerToSit is true (the script's default;
	# Skyrim.esm's QUST 00017F01 does not set it), so it fills the PlayerRider alias with the driver's seat (its linked
	# reference of keyword LinkCarriageSeat 00107701) and returns. The ride starts when the player sits there:
	# PlayerRiderScript.OnActivate -> PlayerIsSitting (nothing in combat or over weight; the gold taken, controls off, the
	# driver's chatter, 6 s, a fade) -> SkipToDestinationSimple -> Game.FastTravel(the destination's marker). f16 picked
	# Dawnstar, never sat, and no ride came. So: the talk over, the rider uses the seat (`use`: its activation by our
	# player, ActivateRef, as the activate button's).
	wait_until 15 talk_done "$t" || talk_leave "$t" quiet
	r=$(dc "$t" "use $CARRIAGE_SEAT")
	[ "$r" = used ] || { rig_broken input "$t: sits in the carriage's seat $CARRIAGE_SEAT (use)" "use replied '$r'"; return 1; }
	if wait_until "$CARRIAGE_WAIT" tv_ge "$t" sent $((sent0 + 1)); then pass "$t: sits in the carriage and rides (to topic ${pick#* }'s place); its ride is said" "$(tv_n "$t" last)"
	else fail "$t: sits in the carriage and rides (to topic ${pick#* }'s place)" "no trip said: $(dc "$t" travel | cut -c1-200); seat: $(dc "$t" "ref $CARRIAGE_SEAT" | cut -c1-160); where: $(dc "$t" where | cut -c1-160)"; return 1; fi
	dest=$(tv_n "$t" last)
	[[ $dest =~ ^[0-9A-F]{8}$ ]] || { fail "$t: its ride names a marker the others have" "last=$dest"; return 1; }
	if wait_until "$TRAVEL_WAIT" tv_moved "$t" "$p0"; then pass "$t: the carriage takes it away" "$(dc "$t" where | cut -c1-80)"
	else fail "$t: the carriage takes it away" "where: $(dc "$t" where | cut -c1-120)"; return 1; fi
	tv_follow "$t" "$f" "$dest" "carriage ride" "$offers0" "$follows0" "$CARRIAGE_TOGETHER"
}

step_travel() {
	section "travel: both together in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL" || return
	tv_way vm host
	tv_way host vm
	section "travel: both together in $SMOKE_CELL again"
	doors_coc "$SMOKE_CELL" || return
	tv_carriage vm host
	section "travel: both back in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL"
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init traveltest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	TRAVEL_WAIT=2 TRAVEL_OFFER_WAIT=2 TRAVEL_KEY_WAIT=2 CARRIAGE_WAIT=2

	# replies in the formats the plugin writes (MapShare::Command, TravelTogether::Command)
	M1='ref=000162A4 visible=1 travel=1 world=0000003C at=(21941,-44792,0) dist=5275 named=1'
	M2='ref=000B6CDF visible=1 travel=0 world=0000003C at=(8249,-57383,0) dist=13549 named=1'
	M3='ref=00016232 visible=1 travel=1 world=0000003C at=(1482,-41162,0) dist=16967 named=1'
	M4='ref=000D9531 visible=1 travel=1 world=0000003C at=(668,-52576,0) dist=17449 named=1'
	TN="near=4 | $M1 | $M2 | $M3 | $M4"
	t "lines" "$(tv_lines "$TN" | wc -l | tr -d ' ')" 4
	t "pick: the nearest both can travel to, far enough" "$(tv_pick "$TN" "$TN" 8000)" 00016232
	t "pick: one the friend cannot travel to is passed over" "$(tv_pick "$TN" "near=2 | ${M3/travel=1/travel=0} | $M4" 8000)" 000D9531
	t "pick: one the friend does not list is passed over" "$(tv_pick "$TN" "near=1 | $M4" 8000)" 000D9531
	t "pick: one too near the friend is passed over" "$(tv_pick "$TN" "near=2 | ${M3/dist=16967/dist=900} | $M4" 8000)" 000D9531
	t "pick: none" "$(tv_pick "near=1 | $M1" "near=1 | $M1" 8000 || echo none)" none
	t "why: too near the mover" "$(tv_why "near=1 | $M1" "near=1 | $M1" 8000)" "000162A4: 5275 u from the mover"
	t "why: not travelable" "$(tv_why "near=1 | $M2" "near=1 | $M2" 8000)" "000B6CDF: the mover cannot travel to it (travel=0 visible=1)"
	t "why: the friend lacks it" "$(tv_why "near=1 | $M3" "near=1 | $M4" 8000)" "00016232: the friend does not list it"
	t "why: fit" "$(tv_why "near=1 | $M4" "near=1 | $M4" 8000)" "000D9531: fit"
	t "unfound: the nearest far one not travelable" "$(tv_unfound "$TN" 8000)" 000B6CDF
	t "unfound: none" "$(tv_unfound "near=1 | $M4" 8000 || echo none)" none
	TR='key=F7 installed=1 sent=2 last=00016232 (marker) from 00000000/0000003C heard=1 offers=3 offer=000162A4 from player 2 follows=1 goes=1 controlsOff=0 placeOff=0 here=on refused: none'
	t "key: lower case" "$(tv_key "$TR")" f7
	t "key: off is none" "$(tv_key "${TR/key=F7/key=off}")" ""
	t "offer" "$(tv_offer "$TR")" 000162A4
	t "offer: none" "$(tv_offer "${TR/offer=000162A4 from player 2/offer=none}")" none
	t "last: the marker" "$(field last "$TR")" 00016232
	TP='topics=4 speaker=00013698 | i=0 topic=00013EAA quest=00013EA0 edid=- | i=1 topic=00017EEF quest=00017F01 edid=DialogueCarriageBranchTopic | i=2 topic=000CDF54 quest=00017F01 edid=- | i=3 topic=0001ABCD quest=00099999 edid=-'
	t "topic: where it stands" "$(tv_topic_at "$TP" 00017EEF)" 1
	t "topic: not there" "$(tv_topic_at "$TP" 0009E657 || echo none)" none
	t "topic: its quest" "$(tv_quest_of "$TP" 00017EEF)" 00017F01
	TD='topics=4 speaker=00013698 | i=0 topic=000185AD quest=00017F01 edid=- | i=1 topic=000185AE quest=00017F01 edid=- | i=2 topic=000CDF54 quest=00017F01 edid=-'
	t "dest: the first of the quest's that is no other" "$(tv_dest "$TD" 00017F01 00017EEF 000CDF54)" "0 000185AD"
	t "dest: never mind is never picked" "$(tv_dest "topics=1 speaker=0 | i=0 topic=000CDF54 quest=00017F01 edid=-" 00017F01 00017EEF 000CDF54 || echo none)" none
	t "dest: the branch list is not a destination list" "$(tv_dest "$TP" 00017F01 00017EEF 000CDF54 || echo none)" none
	# f13b's first list: the carriage quest's 000C41D3 beside its branch topic
	T13='topics=2 speaker=00013698 | i=0 topic=00017EEF quest=00017F01 edid=DialogueCarriageBranchTopic | i=1 topic=000C41D3 quest=00017F01 edid=DialogueCarriageSystemLo'
	t "topics: the first list's ids" "$(tv_topics "$T13" | tr '\n' ' ')" "00017EEF 000C41D3 "
	dc() { echo "$LIST"; }
	LIST=$T13; t "dests: f13b's first list is not the destinations" "$(tv_dests vm 00017F01 $(tv_topics "$T13") && echo yes || echo no)" no
	LIST=${TD/000185AD/000C41D3}; t "dests: a first-list topic is no destination; the next one is" "$(tv_dests vm 00017F01 000C41D3 && tv_dest "$LIST" 00017F01 00017EEF 000CDF54 000C41D3)" "1 000185AE"
	LIST="$TD | i=3 topic=00017EEF quest=00017F01 edid=-"; t "dests: not while the branch topic is still listed" "$(tv_dests vm 00017F01 && echo yes || echo no)" no
	LIST=$TD; t "dests: the branch's list" "$(tv_dests vm 00017F01 000C41D3 && echo yes || echo no)" yes
	# the menu takes a press only with its list shown (shown=1 progress=1, TravelTogether's MenuState); an older plugin
	# that does not say is taken as ready
	t "ready: list shown, progress on" "$(tv_ready "topics=3 speaker=00013698 state=1 shown=1 progress=1 | i=0 topic=0009E64E quest=00017F01 edid=-" && echo yes || echo no)" yes
	t "ready: not while the driver answers (TOPIC_CLICKED)" "$(tv_ready "topics=3 speaker=00013698 state=2 shown=0 progress=1 | i=0 topic=0009E64E quest=00017F01 edid=-" && echo yes || echo no)" no
	t "ready: not with progress off" "$(tv_ready "topics=3 speaker=00013698 state=1 shown=1 progress=0" && echo yes || echo no)" no
	t "ready: an older plugin (no shown=) is ready" "$(tv_ready "$TD" && echo yes || echo no)" yes
	t "ready: a movie that does not say (?) is ready" "$(tv_ready "topics=0 speaker=0 state=? shown=? progress=?" && echo yes || echo no)" yes
	# tv_left_dests: a pick took when the destinations are no longer listed (the engine replaced its list, or the talk is
	# over); a skipped line leaves them listed (picked again)
	dc() { echo "$LIST"; }
	LIST="${TD/speaker=00013698/speaker=00013698 state=2 shown=0 progress=1}"; t "left: a skipped line leaves the destinations listed" "$(tv_left_dests vm 00017F01 000C41D3 && echo yes || echo no)" no
	LIST="$T13"; t "left: the list replaced (the pick took)" "$(tv_left_dests vm 00017F01 00017EEF 000C41D3 && echo yes || echo no)" yes
	LIST="error: no talk is open"; t "left: the talk over" "$(tv_left_dests vm 00017F01 000C41D3 && echo yes || echo no)" yes
	# tv_choose waits for the menu to take a press before it presses (the f14/f15 skip)
	PRESSES=$d/presses; : >"$PRESSES"; echo 0 >"$d/asks"
	dc() { case "$2" in 'travel topics') N=$(($(cat "$d/asks") + 1)); echo $N >"$d/asks"; if [ $N -lt 3 ]; then echo "topics=1 speaker=0 state=2 shown=0 progress=0"; else echo "topics=1 speaker=0 state=1 shown=1 progress=1"; fi ;;
		'pad button'*) echo "$(cat "$d/asks") $2" >>"$PRESSES" ;; esac; }
	tv_choose vm 1; t "choose: pressed only once the list is shown" "$(tr '\n' ',' <"$PRESSES")" "3 pad button down,3 pad button a,"
	# tv_carriage_seats: the carriage's seats read
	dc() { echo "$SEATS"; }
	SEATS="vehicle=0010A0F2 size=180x420x200 own=1 seats=14 riders=10 seated=10 convoys=0"; o=$(tv_carriage_seats vm); t "carriage seats: many seats pass" "$(grep -c "^PASS" <<<"$o")" 1
	SEATS="vehicle=0010A0F2 size=60x60x200 own=1 seats=1 riders=10 seated=1 convoys=9"; o=$(tv_carriage_seats vm); t "carriage seats: one seat fails" "$(grep -c "^FAIL" <<<"$o")" 1
	SEATS="no such reference"; o=$(tv_carriage_seats vm); t "carriage seats: none found fails" "$(grep -c "^FAIL" <<<"$o")" 1
	unset -f dc
	unset -f dc

	# Both games faked: each player's place, its trips and its offer. SHARE=1 is the mod at work (a trip heard is offered
	# and the key follows it), 0 a mod that offers nothing; LAND=0 a fast travel the game never makes.
	fake() {
		FK=$d/fake; rm -rf "$FK"; mkdir -p "$FK"; SHARE=$1; LAND=${2:-1}
		for w in host vm; do echo "17225 -47204 0" > "$FK/$w.pos"; echo 0 > "$FK/$w.sent"; echo 0 > "$FK/$w.offers"; echo none > "$FK/$w.offer"; echo 0 > "$FK/$w.follows"; echo 0 > "$FK/$w.dk"; done
	}
	mpos() { case "$1" in 00016232) echo "1482 -41162 0" ;; 000D9531) echo "668 -52576 0" ;; *) echo "21941 -44792 0" ;; esac; }
	# mland <marker>: where fast travel to it lands. LANDS=0: on the marker; 1: on its linked travel marker, said as lands=
	# (Riverwood's 000162A4 -> 0001E614: 2596 u west and 1915 u south of it); 2: there too, by a plugin that does not say it
	mland() { mpos "$1" | awk -v l="${LANDS:-0}" '{ if (l != 0) { $1 -= 2596; $2 -= 1915 } print $1, $2, $3 }'; }
	dc() {
		local w=$1 c=$2 p o; o=$(other "$w")
		case "$c" in
			where) read -r p <"$FK/$w.pos"; set -- $p; echo "cell=00000000 world=0000003C pos=($1,$2,$3) heading=0 menus=HUD_Menu modal=0" ;;
			standins) if [ "${STAY:-0}" = 1 ]; then p="17225 -47204 0"; else read -r p <"$FK/$o.pos"; fi; set -- $p; echo "players=1 standins=1 leaving=0 detachedKept=$(cat "$FK/$w.dk") detachedNow=0 | player 2 standin=FF0008AE placed=1 dressed=1 at=($1,$(($2 + 100)),$3) heading=0" ;;
			"mapshare near"*) echo "$TN" ;;
			"mapshare ref "*) p=$(mpos "${c#mapshare ref }"); set -- $p; echo -n "ref=${c#mapshare ref } visible=1 travel=1 world=0000003C at=($1,$2,$3) dist=1 named=1"
				if [ "${LANDS:-0}" = 1 ]; then set -- $(mland "${c#mapshare ref }"); echo " lands=($1,$2,$3)"; else echo; fi ;;
			"travel go "*) [ "$LAND" = 1 ] && mland "${c#travel go }" > "$FK/$w.pos"
				[ "$LAND" = 1 ] && [ "${NODETACH:-0}" != 1 ] && echo $(($(cat "$FK/$w.dk") + 1)) > "$FK/$w.dk"
				echo $(($(cat "$FK/$w.sent") + 1)) > "$FK/$w.sent"
				if [ "$SHARE" = 1 ]; then echo $(($(cat "$FK/$o.offers") + 1)) > "$FK/$o.offers"; echo "${c#travel go }" > "$FK/$o.offer"; fi
				echo "going to ${c#travel go } (Game.FastTravel)" ;;
			travel) echo "key=F7 installed=1 sent=$(cat "$FK/$w.sent") last=none heard=0 offers=$(cat "$FK/$w.offers") offer=$(cat "$FK/$w.offer") follows=$(cat "$FK/$w.follows") goes=0 controlsOff=0 placeOff=0 here=on refused: none" ;;
			"pad unplug"|"pad off"|"walkto stop") echo ok ;;
			"keys press f7 100") p=$(cat "$FK/$w.offer")
				if [ "$p" != none ] && [ "${NOKEY:-0}" != 1 ]; then echo $(($(cat "$FK/$w.follows") + 1)) > "$FK/$w.follows"; mland "$p" | awk '{print $1+300, $2, $3}' > "$FK/$w.pos"; echo none > "$FK/$w.offer"; fi
				echo "pressed f7" ;;
			*) echo "error: the fake has no '$c'" ;;
		esac
	}
	run() { local sd=$d/r$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init tt >/dev/null; "${@:2}"; a_summary ) 2>&1; }
	verdicts() { grep -oE '^(PASS|FAIL|WARN|RIG|RIGFAULT) ' <<<"$1" | tr -d ' ' | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}'; }

	fake 1; o=$(run 1 tv_way vm host)
	t "way: a trip offered, followed, both there passes" "$(verdicts "$o")" "PASS=11 "
	t "way: the host followed to the marker" "$(cat "$FK/host.pos")" "1782 -41162 0"
	fake 0; o=$(run 2 tv_way vm host)
	t "way: no offer fails on the friend, and no key is pressed" "$(grep -c '^FAIL host: offered the vm.s fast travel' <<<"$o"),$(cat "$FK/host.follows")" 1,0
	fake 1 0; o=$(run 3 tv_way vm host)
	t "way: a trip the game never made is RIG, not FAIL" "$(grep -c '^RIG .*vm: fast travels to' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0
	fake 1; echo "30000 -47204 0" > "$FK/host.pos"; o=$(run 4 tv_way vm host)
	t "way: players apart before is RIG, and nobody travels" "$(grep -c '^RIG .*both: near each other' <<<"$o"),$(cat "$FK/vm.sent")" 1,0
	fake 1; TN="near=1 | $M1"; o=$(run 5 tv_way vm host)
	t "way: no marker far enough is a set-up missing" "$(grep -c '^RIGFAULT .*a marker both can fast travel to' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0
	TN="near=4 | $M1 | $M2 | $M3 | $M4"
	# a stand-in left in the cell the traveller left, never kept out of its changes
	fake 1; NODETACH=1; o=$(run 10 tv_way vm host); NODETACH=0
	t "way: a stand-in left in a detached cell not kept out of its changes fails (TLA+ SavePath F2)" "$(grep -c '^FAIL vm: its stand-in left in the cell it left' <<<"$o")" 1
	# a follow key the mod never takes: offered, pressed, no follow
	fake 1; NOKEY=1; o=$(run 6 tv_way vm host); NOKEY=0
	t "way: the key not taken fails" "$(grep -c '^FAIL host: takes the offer with its follow key' <<<"$o")" 1
	# stand-ins left where they were after the trip
	fake 1; STAY=1; o=$(run 7 tv_way vm host); STAY=0
	t "way: stand-ins left where they were fail" "$(grep -c '^FAIL .*its stand-in of the .* stands where' <<<"$o")" 2
	# fast travel lands on the marker's linked travel marker, not on the marker (a rig run: Riverwood's 000162A4 put the host
	# 3226 u from it, on 0001E614): read from lands=, the trip passes; a plugin that does not say lands= reads the marker
	fake 1; LANDS=1; o=$(run 8 tv_way vm host)
	t "way: a trip that lands on the marker's travel marker (lands=, 3226 u off) passes" "$(verdicts "$o")" "PASS=11 "
	t "marker: where it lands, lands= read first" "$(tv_marker_at host 000162A4)" "19345 -46707 0"
	fake 1; LANDS=2; o=$(run 9 tv_way vm host)
	t "way: ... without lands= (an older plugin) the marker is read, and 3226 u off is RIG, the distance said" "$(grep -c '^RIG .*vm: fast travels to.*3226 u from where it lands' <<<"$o")" 1
	LANDS=0; t "marker: no lands= reads at=" "$(tv_marker_at host 000162A4)" "21941 -44792 0"

	# the step is wired into the harness: in STEPS before final, a session step, in the default run
	t "travel is a step, before final" "$(case " $STEPS " in *" travel "*" final "*) echo yes;; esac)" yes
	t "travel needs a session" "$(case " $SESSION_STEPS " in *" travel "*) echo yes;; esac)" yes
	t "travel runs by default" "$(case " $OPTIN_STEPS " in *" travel "*) echo no;; *) echo yes;; esac)" yes
	t "travel has its line" "$([ -n "${STEP_INFO[travel]:-}" ] && echo yes)" yes
	[ $bad -eq 0 ] && echo "travel.sh selftest: all ok" || echo "travel.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
