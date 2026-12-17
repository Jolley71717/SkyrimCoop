#!/bin/bash
# steps/gaits.sh: the rig step `gaits` (docs/DESIGN.md, "The other players"), sourced by steps.sh. Every way a player moves,
# each way round: runs and walks left, right, back and at an angle, and sneaks along and sideways, pushed with the virtual
# pad's stick (no walkto: that turns the player to where it goes). The other game's stand-in must go the same way, at the
# same place, facing the same way, with its legs moving, and sneak when its friend does. Not run in a game yet.
#
#   step_gaits                                  the step (in the default run, after gait)
#   bash tools/rig/steps/gaits.sh selftest      its reading, both games faked (CI runs it)
#
# A player in third person with nothing in their hands turns to where the stick points instead of strafing. So each side leg
# asks the mover's own game which way it went (dir); when it did not go the way asked, the camera is changed (pad rs) and
# the leg is made once more, and a second miss is a rig fault: nothing was strafed, so nothing is judged.

# Each leg: name, stick x, stick y, how long (ms), the direction it must show (a turn: 0 ahead, 0.25 right, 0.5 back), sneak
GAITS=${GAITS:-"run-right,1,0,4000,0.25 run-left,-1,0,4000,0.75 walk-right,0.35,0,4500,0.25 walk-left,-0.35,0,4500,0.75 walk-back,0,-0.35,4000,0.5 walk-ahead,0,0.35,4000,0 walk-ahead-right,0.25,0.25,4000,0.125 walk-back-left,-0.25,-0.25,4000,0.625 sneak-right,1,0,4500,0.25,sneak sneak-left,-1,0,4500,0.75,sneak sneak-ahead,0,0.5,4000,0,sneak"}
GAIT_FROM=${GAIT_FROM:-"17700 -47480"}        # where it starts from: south of the road ...
GAIT_AT=${GAIT_AT:-"17700 -47347"}            # ... to its middle, so the player looks north and strafes along the road
GAIT_MIN=${GAIT_MIN:-3}                       # moving samples at least, to judge a leg (one takes ~0.7 s on the rig)
GAIT_SHARE=${GAIT_SHARE:-50}                  # %: of the moving samples, the mover itself went the way asked in this many
LIMIT_DIR=${LIMIT_DIR:-0.120}                 # of a turn: the mean gap of the two directions
LIMIT_TURN=${LIMIT_TURN:-0.250}               # rad: the mean gap of the two headings
LIMIT_SNEAK=${LIMIT_SNEAK:-70}                # %: of the samples where the friend sneaks, the stand-in shows it

# gait_share <csv> <way>: % of the moving samples whose own direction is within 0.1 of a turn of <way>
gait_share() {
	awk -F, -v w="$2" 'NR > 1 && $2 != "" && $5 > 10 { n++; g = $6 / 256 - w; if (g < 0) g = -g; if (g > 0.5) g = 1 - g; if (g <= 0.1) k++ }
		END { printf "%.0f\n", n ? 100 * k / n : 0 }' "$1"
}

# gait_sample <mover> <watcher> <csv> <ms>: samples of both games for so long
gait_sample() {
	local mp sp m s i=0 end=$(($(_now_ns) / 1000000 + $4))
	echo "i,mx,my,mh,mspeed,mdir,msneak,sx,sy,sh,sspeed,sdir,sshown,sstride" > "$3"
	while [ $(($(_now_ns) / 1000000)) -lt "$end" ]; do
		i=$((i + 1)); mp=$(dc "$1" where); sp=$(dc "$2" standins)
		read -r m _ < <(xyz 'pos=' "$mp" | awk '{ print $1 "," $2 }'); read -r s _ < <(xyz ' at=' "$sp" | awk '{ print $1 "," $2 }')
		echo "$i,${m:-,},$(field heading "$mp"),$(field speed "$mp"),$(field dir "$mp"),$(field graphSneak "$mp"),${s:-,},$(field heading "$sp"),$(field graphSpeed "$sp"),$(field graphDir "$sp"),$(field shown "$sp"),$(field stride "$sp")" >> "$3"
	done
}

# gait_judge <label> <gait_stats line> <share> [sneak]: one leg's checks
gait_judge() {
	if [ "$(field moving "$2")" -lt "$GAIT_MIN" ] 2>/dev/null; then rig_fault walk "$1" "fewer than $GAIT_MIN samples of the player moving: $2"; return; fi
	if [ "$3" -lt "$GAIT_SHARE" ]; then rig_fault input "$1" "the player itself went the way asked in $3% of the samples only: nothing to judge"; return; fi
	expect_le "$1: mean distance stand-in to friend" "$(field mean "$2")" "$LIMIT_MEAN" u
	expect_le "$1: largest distance stand-in to friend" "$(field max "$2")" "$LIMIT_MAX" u
	expect_le "$1: the stand-in steps the way its friend does (graph Direction)" "$(field dirgap "$2")" "$LIMIT_DIR" "of a turn"
	expect_le "$1: the stand-in faces the way its friend does" "$(field headgap "$2")" "$LIMIT_TURN" rad
	legs_seen "$1: the stand-in's legs move" "$2"
	if [ "${4:-}" = sneak ]; then expect_ge "$1: the stand-in sneaks while its friend does" "$(field sneakshown "$2")" "$LIMIT_SNEAK" %
	else expect_le "$1: the stand-in does not sneak while its friend does not" "$(field falsesneak "$2")" 10 %; fi
}

# gait_leg <mover> <watcher> <leg>
gait_leg() {
	local name x y ms way how label f stats share try
	IFS=, read -r name x y ms way how <<<"$3"; label="$1 $name"
	for try in 1 2; do
		f=$A_OUT/samples-gaits-$1-$name-$try.csv
		dc "$1" "pad stick l $x $y $ms" >/dev/null
		gait_sample "$1" "$2" "$f" "$ms"
		still "$1"; sleep 1
		stats=$(gait_stats "$f"); share=$(gait_share "$f" "$way")
		echo "     $label: $stats way=$share% (samples in $f)"
		[ "$share" -ge "$GAIT_SHARE" ] && break
		[ "$try" = 1 ] && { dc "$1" 'pad button rs 100' >/dev/null; sleep 2; }   # the other camera
	done
	gait_judge "$label" "$stats" "$share" "${how:-}"
}

# gait_sneaking <mover> <0|1>: the mover sneaks or stands; 1 when the press did not take
gait_sneaking() {
	local i
	for i in 1 2 3; do
		[ "$(field graphSneak "$(dc "$1" where)")" = "$2" ] && return 0
		dc "$1" 'pad button ls 150' >/dev/null; sleep 1.5
	done
	[ "$(field graphSneak "$(dc "$1" where)")" = "$2" ]
}

step_gaits() {
	local mover watcher leg x y sneak place
	for mover in vm host; do
		watcher=$(other "$mover")
		section "gaits: the $mover's player runs, walks and sneaks every way, the $watcher watches"
		for place in "$GAIT_FROM" "$GAIT_AT"; do
			read -r x y <<<"$place"
			dc "$mover" "walkto $x $y 0.6 40 40" >/dev/null
			wait_until 45 _gait_there "$mover"; still "$mover"
		done
		x=$(dist2 "$(pos_of "$mover")" "$GAIT_AT 0")
		if ! is_num "$x" || [ "$x" -gt 300 ]; then rig_fault walk "$mover: stands on the road" "'$x' u from $GAIT_AT"; continue; fi
		watch "$watcher"
		for leg in $GAITS; do
			sneak=0; [[ $leg == *,sneak ]] && sneak=1
			if ! gait_sneaking "$mover" $sneak; then rig_fault input "$mover ${leg%%,*}: sneaking is $sneak" "the left stick press did not take"; continue; fi
			gait_leg "$mover" "$watcher" "$leg"
		done
		gait_sneaking "$mover" 0 || rig_fault input "$mover: stands up again" "the left stick press did not take"
		unwatch "$watcher"
	done
}
_gait_there() { [[ $(dc "$1" walkto) == "not walking"* ]]; }

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init gaitstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	H='i,mx,my,mh,mspeed,mdir,msneak,sx,sy,sh,sspeed,sdir,sshown'
	f=$d/a.csv; printf '%s\n' "$H" 1,0,0,0,0,0,0,0,0,0,0,0,---- 2,100,0,0,300,64,0,90,0,0,300,0.25,m--- 3,200,0,0,300,250,0,190,0,0,300,0.98,m--- > "$f"
	t "gait_share: one of two went right" "$(gait_share "$f" 0.25)" 50
	t "gait_share: 250 is ahead, round the turn" "$(gait_share "$f" 0)" 50
	GOOD='n=12 moving=10 mean=20 max=60 dirgap=0.030 headgap=0.020 legs=90 side=100 sneakshown=0 falsesneak=0'
	t "gait_judge: a good strafe passes" "$(gait_judge leg "$GOOD" 95 | grep -c '^PASS')" 6
	t "gait_judge: a stand-in that steps ahead instead fails" "$(gait_judge leg "${GOOD/dirgap=0.030/dirgap=0.250}" 95 | grep -c '^FAIL')" 1
	t "gait_judge: one that slides fails" "$(gait_judge leg "${GOOD/legs=90/legs=0}" 95 | grep -c '^FAIL')" 1
	t "gait_judge: one that never sneaks fails" "$(gait_judge leg "$GOOD" 95 sneak | grep -c '^FAIL')" 1
	t "gait_judge: one that sneaks for no reason fails" "$(gait_judge leg "${GOOD/falsesneak=0/falsesneak=60}" 95 | grep -c '^FAIL')" 1
	t "gait_judge: a player that turned instead is a rig fault" "$(gait_judge leg "$GOOD" 10 | grep -c '^RIG')" 1
	t "gait_judge: a player that stood still is a rig fault" "$(gait_judge leg "${GOOD/moving=10/moving=1}" 95 | grep -c '^RIG')" 1
	dc() { case "$2" in where) echo 'cell=00000000 world=0000003C pos=(10,20,30) heading=1.000 speed=300 graphSpeed=300 dir=64 pitch=0 flags=0x01 graphSprint=0 graphSneak=1 menus=HUD_Menu modal=0' ;; standins) echo 'players=1 | player 2 standin=FF0008AE placed=1 at=(12,20,30) heading=1.000 target=(0,0,0) speed=0 dir=0.000 flags=0x00 graphSpeed=300 graphDir=0.250 shown=ms-- stride=80 drawn=10' ;; esac; }
	gait_sample host vm "$d/s.csv" 100
	t "gait_sample: a row in the order the reading wants" "$(sed -n 2p "$d/s.csv")" "1,10,20,1.000,300,64,1,12,20,1.000,300,0.250,ms--,80"
	t "gait_stats reads what gait_sample writes" "$(gait_stats "$d/s.csv" | grep -o 'mean=.*' )" "mean=2 max=2 dirgap=0.000 headgap=0.000 legs=100 side=100 sneakshown=100 falsesneak=0"
	rm -rf "$d"; exit $bad
fi
