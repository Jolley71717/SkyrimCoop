#!/bin/bash
# jumps.sh: the step `jumps`: a player's jumps, a run off a ledge, a long fall and a steep slope, each way. Its friend's
# character does each by the engine: its own controller leaves the ground, flies and lands (`describe`: charState 1 jumping,
# 2 in the air, 0 on the ground), the engine moving it (driver=engine) and not our placing, and its graph is out of the
# jump after (inJumpState). gait's jump reads only our own record of the friend (shown=...j), which says nothing of the
# body. Sourced by steps.sh. `bash jumps.sh selftest` tests it with both games faked.
#
# The places are plain land of Skyrim.esm, chosen from the game's data by the fast lane's jump, walk and slope lanes; both
# players are put there by console (placement, said), and walk, run and jump with their virtual pads.
JUMPS_FLAT=${JUMPS_FLAT:-"10 0 41984,512,-4300 42284,512 42284,3000"}          # cow x y, both stand there, the mover walks to, then on to (jumping)
JUMPS_SLOPE=${JUMPS_SLOPE:-"10 -1 44004,-1000,-4950 44304,-1000 44304,0"}      # 24 degrees on average, 31 at most
JUMPS_LEDGE=${JUMPS_LEDGE:-"-4 -6 -14509,-20850,-6226 - -14509,-20200"}        # about 135 units down at y -20600
JUMPS_ENEMIES=${JUMPS_ENEMIES-"000DC583 000DC584"}  # two who live by the flat place and would fight the players: disabled for the run
JUMPS_N=${JUMPS_N:-4}                  # presses of Y on the walk
JUMPS_RISE=${JUMPS_RISE:-30}           # u: the least a jump lifts the mover, and its stand-in
JUMPS_FALL=${JUMPS_FALL:-600}          # u: the long fall
JUMPS_DROP=${JUMPS_DROP:-90}           # u: the least the ledge takes the mover down
JUMPS_OFF=${JUMPS_OFF:-64}             # u: how far across the ground the stand-in may be off its friend's path (put back at 128)
JUMPS_LAND=${JUMPS_LAND:-2}            # s: its graph is out of the jump by then
JUMPS_GAP=${JUMPS_GAP:-150}            # ms: the longest the stand-in may go unread around the run off the ledge (about half a second in the air)
JUMPS_LAG=${JUMPS_LAG:-1000}           # ms: how long after its friend's landing it is still watched so closely
JUMPS_TRIES=${JUMPS_TRIES:-3}            # the run off the ledge, made again when it was read too seldom to judge
JUMPS_BACK='put on its path \((far|farUp|stall|aside);'

# jp_put <who> <x,y,z>: that game's player there (console placement)
jp_put() {
	local x y z r k
	IFS=, read -r x y z <<<"$2"
	for k in "x $x" "y $y" "z $z"; do r=$(dc "$1" "console player.setpos $k"); [ "$r" = ran ] || return 1; done
}
# jp_go <label> <place>: both games in that cell and both players at its spot, each with its stand-in of the other; 1 when not (said)
jp_go() {
	local label=$1 cx cy at w id r
	read -r cx cy at _ <<<"$2"
	for w in host vm; do
		still "$w"; r=$(dc "$w" "console cow Tamriel $cx $cy")
		[ "$r" = ran ] || { rig_setup input "$label: both players put at the place" "the $w's console cow Tamriel $cx $cy replied '$r'"; return 1; }
	done
	sleep 5
	for w in host vm; do
		wait_until 90 in_world "$w" || { rig_setup state "$label: both players put at the place" "the $w is not back in the world: $(dc "$w" where | cut -c1-100)"; return 1; }
		for id in $JUMPS_ENEMIES; do dc "$w" "console $id.disable" >/dev/null; done
		jp_put "$w" "$at" || { rig_setup input "$label: both players put at the place" "the $w's console setpos did not run"; return 1; }
	done
	sleep 3
	for w in host vm; do
		r=$(dist2 "$(pos_of "$w")" "${at//,/ }")
		is_num "$r" && [ "$r" -le 200 ] || { rig_setup state "$label: both players put at the place" "the $w's player is ${r:-?} u from $at"; return 1; }
		wait_until 30 placed "$w" || { rig_setup state "$label: both players put at the place" "the $w has no stand-in of its friend there"; return 1; }
	done
	say "$label: both players put at $at (console placement)"
}
# jp_walk <who> <x,y> <speed> <timeout>: starts that player's walk there; 1 when refused (said)
jp_walk() {
	local r; r=$(dc "$1" "walkto ${2/,/ } $3 60 $4")
	[[ $r == walking* ]] || { rig_fault input "$1: walks to $2" "walkto replied '$r'"; return 1; }
}

# jp_sample <mover> <watcher> <file>: one reading of both, a line: the mover's z, then of the watcher's stand-in its z,
# charState, driver, inJumpState and pathOff ("-" for what was not said)
jp_sample() {
	local d m k v out
	m=$(pos_of "$1" | cut -d' ' -f3); d=$(dc "$2" "describe standin"); out=${m:--}
	for k in z charState driver inJumpState pathOff; do v=$(field $k "$d"); out="$out ${v:--}"; done
	echo "$out" >> "$3"
}
# jp_watch <mover> <watcher> <file> <s> [<presses of Y>]: samples both for that long, the presses spread over it
jp_watch() {
	local end=$((SECONDS + $4)) every next n=${5:-0}
	[ "$n" -gt 0 ] && every=$(($4 / (n + 1))) && next=$((SECONDS + 1))
	while [ "$SECONDS" -lt "$end" ]; do
		if [ "$n" -gt 0 ] && [ "$SECONDS" -ge "$next" ]; then dc "$1" 'pad button y 100' >/dev/null; n=$((n - 1)); next=$((SECONDS + every)); fi
		jp_sample "$1" "$2" "$3"
	done
}
# jp_dial <who> <fd>: a connection to that game's developer channel, held open on that descriptor; 1 when none came
jp_dial() {
	local port=$DEV_PORT file=$HOST_TOKEN tok reply; [ "$1" = vm ] && port=$VM_TUNNEL_PORT file=$VM_TOKEN
	tok=$(tr -d '\r\n ' < "$file") || return 1
	{ eval "exec $2<>/dev/tcp/127.0.0.1/$port"; } 2>/dev/null || return 1
	echo "auth $tok" >&"$2"; read -t 5 -r reply <&"$2" && [ "${reply%$'\r'}" = ok ]
}
# jp_fast <mover> <watcher> <file> <s>: as jp_watch, as fast as the channels answer: both asked at once over connections held
# open, and nothing worked out until the time is over (jp_sample starts a dozen programs a reading: two a second, and half a
# second in the air went by between them). Its lines have two more columns: when (ms), and the mover's own charState.
jp_fast() {
	local end a b t raw=$3.raw; : > "$raw"
	if jp_dial "$1" 7 && jp_dial "$2" 8; then
		end=$((SECONDS + $4))
		while [ "$SECONDS" -lt "$end" ]; do
			t=${EPOCHREALTIME//[!0-9]/}
			{ echo "describe player" >&7 && echo "describe standin" >&8; } 2>/dev/null || break
			read -t 12 -r a <&7 && read -t 12 -r b <&8 || break
			printf '%s\t%s\t%s\n' "${t%???}" "${a%$'\r'}" "${b%$'\r'}"
		done >> "$raw"
	fi
	{ exec 7>&- 8>&-; } 2>/dev/null
	awk -F'\t' 'function f(k, l,  n, i, w) { n = split(l, w, " "); for (i = 1; i <= n; i++) if (index(w[i], k "=") == 1) return substr(w[i], length(k) + 2); return "-" }
		function v(k, l,  x) { x = f(k, l); return x == "" ? "-" : x }
		{ print v("z", $2), v("z", $3), v("charState", $3), v("driver", $3), v("inJumpState", $3), v("pathOff", $3), $1, v("charState", $2) }' "$raw" >> "$3"
}
# jp_close <file>: was the stand-in read closely enough to judge a fall? gap: the longest it went unread (ms) from just
# before its friend left the ground to JUMPS_LAG after they landed (over all of the time when they never left it);
# ownAir: the readings with its friend in the air; enough=1 when no gap is over JUMPS_GAP, so that a stand-in in the air
# for a fall was read there more than once. It looks at the friend and the clock only, never at what the stand-in did.
jp_close() {
	awk -v most="$JUMPS_GAP" -v lag="$JUMPS_LAG" 'function num(v) { return v ~ /^-?[0-9.]+$/ }
		num($7) { if (!n++) t0 = $7; tn = $7; if (num($8) && ($8 == 1 || $8 == 2)) { if (!own++) from = $7; to = $7 } if (num($3)) r[++k] = $7 }
		END { if (own) { from -= most; to += lag; if (from < t0) from = t0 } else { from = t0; to = tn }
			last = from; for (i = 1; i <= k; i++) { if (r[i] <= from) { last = r[i]; continue } if (last >= to) break; if (r[i] - last > gap) gap = r[i] - last; last = r[i] }
			if (last < to && to - last > gap) gap = to - last
			printf "readings=%d ownAir=%d gap=%d enough=%d\n", k, own, gap, (k > 1 && gap <= most) }' "$1"
}
# jp_stats <file>: what the readings hold: n, read (with a charState), rose/fell (the mover's greatest rise from and drop to a
# later reading), airs (times the stand-in left the ground), lands (times it came down again), jumps (readings of
# charState 1), air (readings in the air), notEngine (of those not moved by the engine), sRose/sFell (the stand-in's own),
# driven (readings the engine moved it), off (the greatest pathOff), endState, endJump, endApart (z between the two at the end)
jp_stats() {
	awk 'function num(v) { return v ~ /^-?[0-9.]+$/ }
		{ n++; if (num($1)) { if (!m0) { lo = hi = $1; m0 = 1 } if ($1 - lo > rose) rose = $1 - lo; if (hi - $1 > fell) fell = hi - $1; if ($1 < lo) lo = $1; if ($1 > hi) hi = $1 }
		  if (num($2)) { if (!s0) { slo = shi = $2; s0 = 1 } if ($2 - slo > srose) srose = $2 - slo; if (shi - $2 > sfell) sfell = shi - $2; if ($2 < slo) slo = $2; if ($2 > shi) shi = $2 }
		  if (num($3)) { read++; a = ($3 == 1 || $3 == 2); if (a) { air++; if ($4 != "engine") ne++; if (!was) airs++ } else if (was) lands++; if ($3 == 1) jumps++; was = a }
		  if ($4 == "engine") driven++
		  if (num($6) && $6 > off) off = $6; if (num($6)) offs++
		  es = $3; ej = $5; ea = (num($1) && num($2)) ? $1 - $2 : "?" ; if (ea != "?" && ea < 0) ea = -ea }
		END { printf "n=%d read=%d rose=%d fell=%d airs=%d lands=%d jumps=%d air=%d notEngine=%d sRose=%d sFell=%d driven=%d off=%d offs=%d endState=%s endJump=%s endApart=%s\n", n, read, rose, fell, airs, lands, jumps, air, ne, srose, sfell, driven, off, offs, es, ej, ea }' "$1"
}
_jp_out() { [ "$(field inJumpState "$(dc "$1" 'describe standin')")" = 0 ]; }

# jp_air <mover> <watcher> <label> <file> <least the mover must rise or fall> <rose|fell> [all]: the checks a jump, a ledge
# and a fall share. all: every reading in the air must be the engine's (a player lifted by the console is put up there once)
jp_air() {
	local m=$1 w=$2 label=$3 st own air ne; st=$(jp_stats "$4"); own=$(field "$6" "$st")
	if ! is_num "$own" || [ "$own" -lt "$5" ]; then rig_fault input "$label: the $m's player leaves the ground" "it $6 $own u, less than $5: $st"; return 1; fi
	air=$(field air "$st"); ne=$(field notEngine "$st")
	if [ "$(field read "$st")" -eq 0 ]; then rig_fault game "$label: the $w's stand-in is read" "no charState in $(field n "$st") readings"; return 1; fi
	if [ "$(field airs "$st")" -gt 0 ] && [ "$(field lands "$st")" -gt 0 ]; then
		pass "$label: the $w's stand-in leaves the ground and lands by its own controller" "$st"
	else fail "$label: the $w's stand-in leaves the ground and lands by its own controller" "charState never went into the air (1, 2) and back to 0: $st"; fi
	if [ "$air" -gt "$ne" ] && { [ "${7:-}" != all ] || [ "$ne" -eq 0 ]; }; then pass "$label: the engine moves it through the air" "$ne of $air readings in the air not the engine's"
	else fail "$label: the engine moves it through the air" "$ne of $air readings in the air were not driver=engine: $st"; fi
	if wait_until "$JUMPS_LAND" _jp_out "$w"; then pass "$label: its graph is out of the jump after" "inJumpState=0"
	else fail "$label: its graph is out of the jump after" "inJumpState=$(field inJumpState "$(dc "$w" 'describe standin')") $JUMPS_LAND s after"; fi
}
# jp_back <watcher> <label>: the stand-in was never dragged back to its friend's path since the mark
jp_back() { expect_log_none "$1" "$2: the $1's stand-in is never put back on its friend's path" "$JUMPS_BACK"; }

jumps_flat_way() {
	local m=$1 w=$2 label="jumps: the $1's player jumps on its way" f a b st
	section "jumps: the $m's player walks over flat land and jumps $JUMPS_N times"
	jp_go "$label" "$JUMPS_FLAT" || return 0
	read -r _ _ _ a b <<<"$JUMPS_FLAT"; f=$A_OUT/jumps-flat-$m.txt; : > "$f"
	jp_walk "$m" "$a" 0.6 15 || return 0; walk_wait "$m" 15
	log_mark "$w"
	jp_walk "$m" "$b" 0.6 40 || return 0
	jp_watch "$m" "$w" "$f" 16 "$JUMPS_N"; still "$m"
	jp_air "$m" "$w" "$label" "$f" "$JUMPS_RISE" rose all || return 0
	st=$(jp_stats "$f")
	if [ "$(field sRose "$st")" -ge "$JUMPS_RISE" ]; then pass "$label: the stand-in goes up as it does" "$(field sRose "$st") u, its friend $(field rose "$st")"
	else fail "$label: the stand-in goes up as it does" "$(field sRose "$st") u, its friend $(field rose "$st"): $st"; fi
	jp_back "$w" "$label"
}
jumps_slope_way() {
	local m=$1 w=$2 label="jumps: the $1's player up and down a steep slope" f a b at st foot
	section "jumps: the $m's player walks up a steep slope and back down it"
	jp_go "$label" "$JUMPS_SLOPE" || return 0
	read -r _ _ at a b <<<"$JUMPS_SLOPE"; f=$A_OUT/jumps-slope-$m.txt; : > "$f"
	jp_walk "$m" "$a" 0.6 15 || return 0; walk_wait "$m" 15
	log_mark "$w"
	jp_walk "$m" "$b" 0.6 30 || return 0; jp_watch "$m" "$w" "$f" 9
	jp_walk "$m" "$a" 0.6 30 || return 0; jp_watch "$m" "$w" "$f" 9; still "$m"
	st=$(jp_stats "$f")
	if [ "$(field rose "$st")" -lt 200 ] || [ "$(field fell "$st")" -lt 200 ]; then rig_fault input "$label: it climbs and comes down" "$st; $(held_by "$m")"; return 0; fi
	if [ "$(field offs "$st")" -gt 0 ] && [ "$(field driven "$st")" -gt 0 ] && [ "$(field off "$st")" -le "$JUMPS_OFF" ] && [ "$(field sRose "$st")" -ge 200 ] && [ "$(field sFell "$st")" -ge 200 ]; then
		pass "$label: the $w's stand-in keeps up, moved by the engine" "off its path $(field off "$st") u at most; up $(field sRose "$st"), down $(field sFell "$st") u"
	else fail "$label: the $w's stand-in keeps up, moved by the engine" "at most $JUMPS_OFF u off its path wanted: $st"; fi
	jp_back "$w" "$label"
}
jumps_ledge_way() {
	local m=$1 w=$2 label="jumps: the $1's player runs off a ledge" f b st try seen
	section "jumps: the $m's player runs off a ledge, with no jump"
	read -r _ _ _ _ b <<<"$JUMPS_LEDGE"
	for ((try = 1; ; try++)); do
		jp_go "$label" "$JUMPS_LEDGE" || return 0
		f=$A_OUT/jumps-ledge-$m-$try.txt; : > "$f"
		log_mark "$w"
		jp_walk "$m" "$b" 1.0 20 || return 0; jp_fast "$m" "$w" "$f" 6; still "$m"
		seen=$(jp_close "$f"); [ "$(field enough "$seen")" = 1 ] && break
		if [ "$try" -ge "$JUMPS_TRIES" ]; then rig_fault game "$label: its stand-in is read closely enough to judge" "not judged in $try runs, unread for over $JUMPS_GAP ms around the fall: $seen; $(jp_stats "$f")"; return 0; fi
		say "$label: run $try not judged, its stand-in unread for over $JUMPS_GAP ms around the fall ($seen): made again"
	done
	if [ "$(field ownAir "$seen")" = 0 ]; then rig_fault input "$label: the $m's player leaves the ground" "never in the air itself: $seen; $(jp_stats "$f")"; return 0; fi
	jp_air "$m" "$w" "$label" "$f" "$JUMPS_DROP" fell all || return 0
	st=$(jp_stats "$f")
	if [ "$(field jumps "$st")" = 0 ]; then pass "$label: its stand-in falls, and does not jump" "no charState 1"
	else fail "$label: its stand-in falls, and does not jump" "charState 1 in $(field jumps "$st") readings: $st"; fi
	jp_back "$w" "$label"
}
jumps_fall_way() {
	local m=$1 w=$2 label="jumps: the $1's player falls $JUMPS_FALL u" f z st
	section "jumps: the $m's player falls $JUMPS_FALL u (lifted by the console, its health shielded)"
	jp_go "$label" "$JUMPS_FLAT" || return 0
	f=$A_OUT/jumps-fall-$m.txt; : > "$f"
	z=$(pos_of "$m" | cut -d' ' -f3); is_num "$z" || { rig_fault game "$label: where it stands" "'$z'"; return 0; }
	shield_on "$m" >/dev/null
	dc "$m" "console player.setpos z $((${z%.*} + JUMPS_FALL))" >/dev/null
	jp_watch "$m" "$w" "$f" 7
	jp_air "$m" "$w" "$label" "$f" $((JUMPS_FALL * 3 / 4)) fell; st=$(jp_stats "$f")
	if [ "$(field fell "$st")" -ge $((JUMPS_FALL * 3 / 4)) ]; then
		if _cmp "$(field endApart "$st")" "<=" "$JUMPS_OFF" && [ "$(field endState "$st")" = 0 ]; then pass "$label: its stand-in stands on the ground beside it at the end" "$(field endApart "$st") u apart in height"
		else fail "$label: its stand-in stands on the ground beside it at the end" "$st"; fi
	fi
	shield_off "$m" >/dev/null
}
step_jumps() {
	local g
	for g in host vm; do still $g; done
	for g in vm host; do
		leg jumps_flat_way "$g" "$(other $g)"
		leg jumps_slope_way "$g" "$(other $g)"
		leg jumps_ledge_way "$g" "$(other $g)"
		leg jumps_fall_way "$g" "$(other $g)"
	done
	gather "jumps: both back in $SMOKE_CELL"
	return 0
}

# ---- self-test: both games faked ------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export VM_SSH SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d)
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	# rows: the mover's z, the stand-in's z, charState, driver, inJumpState, pathOff
	JUMP="0 0 0 engine 0 2|40 30 1 engine 1 3|75 70 2 engine 1 4|30 40 2 engine 1 4|0 0 0 engine 0 2"
	OLD="0 0 0 engine 0 2|40 30 0 placed 1 3|75 70 2 placed 1 4|0 0 0 engine 0 2"          # the jump before the engine's: placed
	SHOW="0 0 0 engine 0 2|40 0 0 engine 0 3|75 0 0 engine 0 4|0 0 0 engine 0 2"            # a body that never left the ground
	NOJUMP="0 0 0 engine 0 2|4 0 0 engine 0 2|0 0 0 engine 0 2"                              # the press lifted nobody
	STAYS="0 0 0 engine 0 2|40 30 1 engine 1 3|75 70 2 engine 1 4"                           # never comes down
	SLOPE="0 0 0 engine 0 2|300 290 0 engine 0 20|350 340 0 engine 0 30|0 5 0 engine 0 25"
	SLOPEOFF="0 0 0 engine 0 2|300 200 0 engine 0 90|350 340 0 engine 0 30|0 5 0 engine 0 25"
	# and on the ledge when (ms) and the mover's own charState: read each 50 ms, 300 ms in the air, the stand-in 100 later
	ledge() {  # ledge <the stand-in's charState in the air> <driver there> [<awk: the readings left out>]
		awk -v a="$1" -v d="$2" 'BEGIN { for (t = 0; t <= 2000; t += 50) { m = t < 500 ? 0 : t > 800 ? -140 : -(t - 500) * 140 / 300; u = t - 100; s = u < 500 ? 0 : u > 800 ? -139 : -(u - 500) * 139 / 300
			i = u >= 500 && u < 800; print m, s, (i ? a : 0), (i ? d : "engine"), (i ? 1 : 0), 3, t, (t >= 500 && t < 800 ? 2 : 0) } }' | awk "!(${3:-0})" | paste -sd'|'
	}
	LEDGE=$(ledge 2 engine)
	FALL="600 0 0 engine 0 2|500 600 2 placed 0 9|300 350 2 engine 0 3|0 0 0 engine 0 2"
	FALLUP="600 0 0 engine 0 2|500 600 2 engine 0 9|300 600 2 engine 0 3|0 0 0 engine 0 2|0 300 0 engine 0 2"
	# way <function> <rows> [<inJumpState after>] [<the watcher's log since the mark>]: the leg on those readings
	way() {
		( A_OUT=$d/o$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init jt >/dev/null; rows=$2 after=${3:-0} logs=${4:-a line}
		  jp_go() { :; }; jp_walk() { :; }; walk_wait() { :; }; still() { :; }; log_mark() { :; }; shield_on() { :; }; shield_off() { :; }; held_by() { echo held; }
		  pos_of() { echo "0 0 0"; }; wait_until() { shift; "$@"; }
		  dc() { [ "$2" = "describe standin" ] && echo "inJumpState=$after" || echo ran; }
		  log_since_mark() { echo "$logs"; }
		  jp_watch() { tr '|' '\n' <<<"$rows" > "$3"; }
		  runs=0; jp_fast() { runs=$((runs + 1)); if [ "$runs" -gt 1 ] && [ -n "${THEN:-}" ]; then rows=$THEN; fi; jp_watch "$@"; }
		  "$1" vm host >/dev/null 2>&1; cut -f1 "$A_RESULTS" | tr '\n' ' ' )
	}
	t "a jump the engine makes passes" "$(way jumps_flat_way "$JUMP")" "PASS PASS PASS PASS PASS "
	t "the old jump, placed by us, fails" "$(way jumps_flat_way "$OLD")" "PASS FAIL PASS PASS PASS "
	t "a jump only in our own record, the body on the ground, fails" "$(way jumps_flat_way "$SHOW")" "FAIL FAIL PASS FAIL PASS "
	t "a press that lifted nobody is the rig's, nothing passes" "$(way jumps_flat_way "$NOJUMP")" "RIG "
	t "one that never lands fails" "$(way jumps_flat_way "$STAYS")" "FAIL PASS PASS PASS PASS "
	t "a graph left in the jump fails" "$(way jumps_flat_way "$JUMP" 1)" "PASS PASS FAIL PASS PASS "
	t "one put back on its path fails" "$(way jumps_flat_way "$JUMP" 0 "Engine: FF000801 put on its path (stall; 140 u)")" "PASS PASS PASS PASS FAIL "
	t "a slope kept up with passes" "$(way jumps_slope_way "$SLOPE")" "PASS PASS "
	t "one 90 u off its path fails" "$(way jumps_slope_way "$SLOPEOFF")" "FAIL PASS "
	t "a slope not climbed is the rig's" "$(way jumps_slope_way "$NOJUMP")" "RIG "
	t "a ledge fallen off passes" "$(way jumps_ledge_way "$LEDGE")" "PASS PASS PASS PASS PASS "
	t "... taken with a jump fails" "$(way jumps_ledge_way "$(ledge 1 engine)")" "PASS PASS PASS FAIL PASS "
	t "... placed by us in the air fails" "$(way jumps_ledge_way "$(ledge 2 placed)")" "PASS FAIL PASS PASS PASS "
	t "read closely, a stand-in that goes down and is never in the air fails" "$(way jumps_ledge_way "$(ledge 0 engine)")" "FAIL FAIL PASS PASS PASS "
	t "read too seldom in the fall: not judged though it never was in the air, the rig's after $JUMPS_TRIES runs" "$(way jumps_ledge_way "$(ledge 0 engine 'NR % 8 != 1')")" "RIG "
	t "... nor though one reading had it in the air" "$(way jumps_ledge_way "$(ledge 2 engine 'NR % 8 != 7')")" "RIG "
	t "... nor with a gap over the fall alone" "$(way jumps_ledge_way "$(ledge 0 engine '$7 > 550 && $7 < 900')")" "RIG "
	t "... made again, and that run judged: a pass" "$(THEN=$LEDGE way jumps_ledge_way "$(ledge 0 engine 'NR % 8 != 1')")" "PASS PASS PASS PASS PASS "
	t "... made again, and that run judged: a fail" "$(THEN=$(ledge 0 engine) way jumps_ledge_way "$(ledge 2 engine 'NR % 8 != 7')")" "FAIL FAIL PASS PASS PASS "
	t "a gap long after the landing takes nothing away" "$(way jumps_ledge_way "$(ledge 2 engine '$7 > 1850 && $7 < 2000')")" "PASS PASS PASS PASS PASS "
	t "a mover that walked down is the rig's" "$(way jumps_ledge_way "$(tr '|' '\n' <<<"$(ledge 0 engine)" | awk '{ $8 = 0; print }' | paste -sd'|')")" "RIG "
	t "no reading at all is not judged" "$(way jumps_ledge_way "- - - - - -")" "RIG "
	# jp_fast itself, against two made-up channels that answer a describe every 20 ms
	cat > "$d/chan.pl" <<'PL'
use IO::Socket::INET; use Time::HiRes 'sleep'; $| = 1; my ($out, $z) = @ARGV;
my $l = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 1) or die; open my $p, '>', "$out.new"; print $p $l->sockport; close $p; rename "$out.new", $out;
alarm 30; my $c = $l->accept; $c->autoflush(1); while (my $q = <$c>) { $q =~ s/\s+$//; sleep 0.02; print $c ($q eq 'auth tok' ? 'ok' : $q =~ /^describe (player|standin)$/ ? "what=$1 z=$z charState=2 driver=engine inJumpState=1 pathOff=3" : 'error: no'), "\n"; }
PL
	perl "$d/chan.pl" "$d/p1" 11.5 & perl "$d/chan.pl" "$d/p2" 22.5 &
	for _ in $(seq 50); do [ -s "$d/p1" ] && [ -s "$d/p2" ] && break; sleep 0.1; done
	echo tok > "$d/tok"
	n=$( DEV_PORT=$(cat "$d/p1") VM_TUNNEL_PORT=$(cat "$d/p2") HOST_TOKEN=$d/tok VM_TOKEN=$d/tok; jp_fast host vm "$d/fast.txt" 2; wc -l < "$d/fast.txt" )
	t "jp_fast reads both, its columns in place" "$(cut -d' ' -f1-6,8 "$d/fast.txt" | sort -u)" "11.5 22.5 2 engine 1 3 2"
	t "... at least ten times a second ($n readings in 2 s)" "$([ "$n" -ge 15 ] && echo yes)" "yes"
	: > "$d/none.txt"; ( DEV_PORT=1 VM_TUNNEL_PORT=1 HOST_TOKEN=$d/tok VM_TOKEN=$d/tok; jp_fast host vm "$d/none.txt" 1 ) 2>/dev/null
	t "... and a channel that does not answer gives no readings" "$(wc -l < "$d/none.txt" | tr -d ' '),$(field enough "$(jp_close "$d/none.txt")")" "0,0"
	wait
	t "a long fall passes, put up there once" "$(way jumps_fall_way "$FALL")" "PASS PASS PASS PASS "
	t "... one that ends in the air above its friend fails" "$(way jumps_fall_way "$FALLUP")" "PASS PASS PASS FAIL "
	t "a stand-in never read is no pass" "$(way jumps_flat_way "0 - - - - -|75 - - - - -|0 - - - - -")" "RIG "
	t "the log's words are the plugin's" "$(grep -rhoE 'put on its path \(' "$RIG/../../src" | sort -u)" "put on its path ("
	t "wired: a step of the full run, with a line of its own" "$(grep -c ' jumps ' <<<"$STEPS$SESSION_STEPS"),$([ -n "${STEP_INFO[jumps]:-}" ] && echo 1)" "1,1"
	[ $bad = 0 ] && echo "jumps selftest: all ok" || echo "jumps selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
