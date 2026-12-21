#!/bin/bash
# steps/swimprobe.sh: the rig step `swimprobe`, sourced by steps.sh; opt-in. A swim as a player swims one: the swimmer and
# a companion of theirs walk from the bank into the river, swim about, and walk out, while both games are read once a
# second. Judged: the watcher's copies of both (the stand-in of the swimmer's player, the copy of the companion) go into
# the swim within SWIMPROBE_LAG of the swimmer's own, stay within SWIMPROBE_GAP of them while swimming, and come out of
# it on the bank.
#
# Set-up, each said: both players are put at the White River's bank by Riverwood's bridge (SWIMPROBE_CELL, a logged coc).
# The swimmer's console places a companion by its player (placeatme of SWIMPROBE_FOLLOWER, Lydia's base, a vanilla
# follower), makes it a teammate (setplayerteammate 1, setrelationshiprank player 3) and takes it on as the follower
# (cqf DialogueFollower SetFollower), so it follows on its own package. The swimmer then walks with its virtual pad
# (walkto: the game's own moving, no setpos) to water deep enough to swim in (`swim find`, else SWIM_FALLBACK), swims
# SWIMPROBE_SWIM s between points SWIMPROBE_LOOP u round it, and walks back to where it began. The companion is
# dismissed and removed after (set-up). Both ways: the host swims, then the VM.
#
# Each second, said: the swimmer's player (swimming=, submerged=, where), the watcher's stand-in of it (shown=,
# swimming=, the engine's charState= and waterRef=, submerged=, its gap to the swimmer's player), the companion as its
# runner has it (`npcs list`: swimming=, submerged=, at=) and the watcher's copy of it (swimming=, its gap to the runner's).
# A stand-in's or a copy's swimming= is its actor state's bit, which only the engine's SetSwimming sets (SE +6083F0
# ID 36921, AE +6AE890 ID 37946; Water::SwimPlaced makes it for a placed actor by the water where it is): what is judged
# is the engine's swim. Its controller's charState= (5 in the swim) is said each second and judged by steps/swim.sh.
#
#   step_swimprobe     the step
#   bash tools/rig/steps/swimprobe.sh selftest     the reading and the judging, both games faked (CI runs it)

SWIMPROBE_CELL=${SWIMPROBE_CELL-RiverwoodBridge}
SWIMPROBE_FOLLOWER=${SWIMPROBE_FOLLOWER:-000A2C8E}  # Lydia's base (Skyrim.esm; her ref HousecarlWhiterunRef is 000A2C94)
SWIMPROBE_SWIM=${SWIMPROBE_SWIM:-20}                 # s: swum after the swimmer first swims
SWIMPROBE_LOOP=${SWIMPROBE_LOOP:-300}                # u: the points swum between, round the deep spot
SWIMPROBE_LAG=${SWIMPROBE_LAG:-2}                    # s: a watcher's copy goes in (or out) at most this after its own
SWIMPROBE_GAP=${SWIMPROBE_GAP:-300}                  # u: a watcher's copy from its own while both swim
SWIMPROBE_SETTLE=${SWIMPROBE_SETTLE:-6}              # readings on the bank after the walk out
SWIMPROBE_MAX=${SWIMPROBE_MAX:-60}                   # readings at most for one walk

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

sp_now() { date +%s.%N; }
# sp_sub <a> <b>: a - b, one decimal; nothing when either is missing
sp_sub() { [ -n "$1" ] && [ -n "$2" ] && awk -v a="$1" -v b="$2" 'BEGIN { printf "%.1f\n", a - b }'; }
# sp_max <a> <b>: the larger (a number over nothing)
sp_max() { if ! is_num "$1"; then echo "$2"; elif ! is_num "$2"; then echo "$1"; else awk -v a="$1" -v b="$2" 'BEGIN { print (a > b ? a : b) }'; fi; }
# sp_runs <npcs list reply>: the keys of the NPCs that game runs, one a line
sp_runs() { npc_rows "$1" | awk '$3 == "run" { print $1 }'; }
# sp_new_key <keys before> <npcs list reply>: a key that game runs now and did not before (a placed one has a spawner)
sp_new_key() { awk 'NR == FNR { seen[$1] = 1; next } !seen[$1] && $1 ~ /:/ { print $1; exit }' <(echo "$1") <(sp_runs "$2"); }
# sp_standin_swims <friend part>: 1 when that stand-in swims (its actor state's bit, SetSwimming's) and is shown so, else 0
sp_standin_swims() { [ "$(field swimming "$1")" = 1 ] && [ "$(field shown "$1")" = w ] && echo 1 || echo 0; }
# sp_copy_swims <npcs list reply> <key> <swim reply>: 1 when that copy's actor state swims (its row's swimming=; an
# older plugin without it: its swim reply's shown=w), 0 when not, nothing when that NPC is not listed
sp_copy_swims() {
	local s; s=$(mr_row "$1" "$2" swimming)
	if [ -z "$s" ]; then
		[ -n "$(mr_row "$1" "$2" local)" ] || return 0
		[ "$(field shown "$(sw_copy "$3" "${2%%:*}")")" = w ] && s=1 || s=0
	fi
	echo "$s"
}

# The probe's record of one way (reset by sp_reset): first and last times, the largest gaps, the readings.
sp_reset() {
	SP_T0=""; SP_PL_IN=""; SP_ST_IN=""; SP_CR_IN=""; SP_CC_IN=""; SP_PL_OUT=""; SP_ST_OUT=""; SP_CR_OUT=""; SP_CC_OUT=""
	SP_ST_GAP=""; SP_CC_GAP=""; SP_PERIOD=0; SP_N=0; SP_LAST=""; SP_PL=0; SP_ST=0; SP_CR=0; SP_CC=0; SP_PREV=""
}
# sp_seen <now> <state 0|1> <in var> <out var>: a first time in, and a first time out after it
sp_seen() {
	local t=$1 s=$2
	if [ "$s" = 1 ]; then [ -n "${!3}" ] || printf -v "$3" %s "$t"; printf -v "$4" %s ""
	elif [ "$s" = 0 ] && [ -n "${!3}" ] && [ -z "${!4}" ]; then printf -v "$4" %s "$t"; fi
}

# sp_read <swimmer> <watcher> <companion key> <phase>: one reading of both games, said, and kept
sp_read() {
	local m=$1 w=$2 key=$3 phase=$4 t ms mo mpos ml ws wf wat wl pl st cr cc sg cg ca ra
	t=$(sp_now)
	ms=$(dc "$m" swim); mo=$(sw_ours "$ms"); mpos=$(pos_of "$m"); ml=$(dc "$m" 'npcs list')
	ws=$(dc "$w" swim); wf=$(sw_friend "$ws"); wat=$(sw_standin_at "$(dc "$w" standins)"); wl=$(dc "$w" 'npcs list')
	pl=$(field swimming "$mo"); st=$(sp_standin_swims "$wf")
	cr=$(mr_row "$ml" "$key" swimming); cc=$(sp_copy_swims "$wl" "$key" "$ws")
	sg=$(mr_apart "$wat" "$mpos")
	ra=$(mr_at "$ml" "$key"); ca=$(mr_at "$wl" "$key"); cg=$(mr_apart "$ca" "$ra")
	[ -n "$SP_T0" ] || SP_T0=$t
	if [ -n "$SP_PREV" ]; then SP_PERIOD=$(sp_max "$SP_PERIOD" "$(sp_sub "$t" "$SP_PREV")"); fi
	SP_PREV=$t; SP_N=$((SP_N + 1))
	sp_seen "$t" "$pl" SP_PL_IN SP_PL_OUT; sp_seen "$t" "$st" SP_ST_IN SP_ST_OUT
	sp_seen "$t" "$cr" SP_CR_IN SP_CR_OUT; sp_seen "$t" "$cc" SP_CC_IN SP_CC_OUT
	[ "$pl" = 1 ] && [ "$st" = 1 ] && SP_ST_GAP=$(sp_max "$SP_ST_GAP" "$sg")
	[ "$cr" = 1 ] && [ "$cc" = 1 ] && SP_CC_GAP=$(sp_max "$SP_CC_GAP" "$cg")
	SP_PL=${pl:-?}; SP_ST=$st; SP_CR=${cr:-?}; SP_CC=${cc:-?}
	say "swimprobe $phase t=$(sp_sub "$t" "$SP_T0") | the $m's player swimming=${pl:-?} under=$(field under "$mo") submerged=$(field submerged "$mo") at=(${mpos// /,})" \
		"| the $w's stand-in swimming=$st shown=$(field shown "$wf") charState=$(field charState "$wf") waterRef=$(field waterRef "$wf") submerged=$(field submerged "$wf") gap=${sg:-?}" \
		"| companion $key the $m's swimming=${cr:-?} submerged=$(mr_row "$ml" "$key" submerged) at=(${ra// /,})" \
		"| the $w's copy swimming=${cc:-?} charState=$(mr_row "$wl" "$key" charState) waterRef=$(mr_row "$wl" "$key" waterRef) gap=${cg:-?}"
}

# sp_walk_read <swimmer> <watcher> <key> <phase> <x> <y> <radius> [<until s after the swimmer first swam>]: a walk with the
# virtual pad, read each second until it is over (or that long into the swim, or SWIMPROBE_MAX readings)
sp_walk_read() {
	local m=$1 w=$2 key=$3 phase=$4 r i
	r=$(dc "$m" "walkto $5 $6 1.0 $7 30")
	[[ $r == walking* ]] || { say "swimprobe: the $m's walk to ($5,$6) refused: $r"; return 1; }
	for ((i = 0; i < SWIMPROBE_MAX; i++)); do
		sp_read "$m" "$w" "$key" "$phase"
		[[ $(dc "$m" walkto) == "not walking"* ]] && break
		if [ -n "${8:-}" ] && [ -n "$SP_PL_IN" ] && _cmp "$(sp_sub "$SP_PREV" "$SP_PL_IN")" ">=" "$8"; then still "$m"; break; fi
		sleep 1
	done
	return 0
}

# sp_judge_in <label> <who> <own in> <copy in>: the copy went in within SWIMPROBE_LAG (and one reading's period) of its own
sp_judge_in() {
	local lag bound
	if [ -z "$4" ]; then fail "$1: the $2 swims" "never read swimming (its own swam at t=$(sp_sub "$3" "$SP_T0"))"; return; fi
	lag=$(sp_sub "$4" "$3"); bound=$(awk -v a="$SWIMPROBE_LAG" -v p="$SP_PERIOD" 'BEGIN { print a + p }')
	expect_le "$1: the $2 swims within $SWIMPROBE_LAG s of its own (and a reading's ${SP_PERIOD} s)" "$lag" "$bound" s
}
# sp_judge_out <label> <who> <own out> <copy out> <copy now>: out of the swim on the bank, within the lag of its own
sp_judge_out() {
	if [ "$5" != 0 ] || [ -z "$4" ]; then fail "$1: the $2 leaves the swim on the bank" "still swimming=$5 at the last reading (its own left at t=$(sp_sub "$3" "$SP_T0"))"; return; fi
	expect_le "$1: the $2 leaves the swim on the bank within $SWIMPROBE_LAG s of its own (and a reading's ${SP_PERIOD} s)" "$(sp_sub "$4" "$3")" \
		"$(awk -v a="$SWIMPROBE_LAG" -v p="$SP_PERIOD" 'BEGIN { print a + p }')" s
}

# ---- the rig ------------------------------------------------------------------------------------------------------

# sp_companion <swimmer>: places the companion by its player, a teammate taking it on as follower (set-up, said);
# prints "<key> <local id>"; fails when none
sp_companion() {
	local m=$1 before r key="" local i c
	before=$(sp_runs "$(dc "$m" 'npcs list')")
	r=$(dc "$m" "console placeatme $SWIMPROBE_FOLLOWER 1")
	[ "$r" = ran ] || { echo "the console refused placeatme $SWIMPROBE_FOLLOWER: $r"; return 1; }
	for ((i = 0; i < 10; i++)); do key=$(sp_new_key "$before" "$(dc "$m" 'npcs list')"); [ -n "$key" ] && break; sleep 1; done
	[ -n "$key" ] || { echo "placeatme $SWIMPROBE_FOLLOWER ran, but its npcs list holds no new NPC it runs"; return 1; }
	local=$(mr_row "$(dc "$m" 'npcs list')" "$key" local)
	for c in "$local.setplayerteammate 1" "$local.setrelationshiprank player 3" "cqf DialogueFollower SetFollower $local"; do
		say "swimprobe: set-up: the $m's console: $c: $(dc "$m" "console $c")" >&2
	done
	echo "$key $local"
}
# sp_dismiss <swimmer> <local id>: the companion let go and removed (set-up, said)
sp_dismiss() {
	local c
	for c in "cqf DialogueFollower DismissFollower 0 0" "$2.disable" "$2.markfordelete"; do
		say "swimprobe: set-up: the $1's console: $c: $(dc "$1" "console $c")"
	done
}
sp_copy_listed() { [ "$(mr_row "$(dc "$1" 'npcs list')" "$2" role)" = copy ]; }

swimprobe_way() {
	local m=$1 w=$2 label="swimprobe: the $1 swims, the $2 watches" p0 f x y c key local i px py
	section "$label"
	if [ -n "$SWIMPROBE_CELL" ]; then doors_coc "$SWIMPROBE_CELL" || return; fi
	still "$m"; still "$w"
	p0=$(pos_of "$m")
	[ -n "$p0" ] || { rig_broken game "$label" "no place for the $m's player"; return; }
	f=$(dc "$m" "swim find $SWIM_RADIUS"); read -r x y <<<"$(sw_spot "$f")"
	if [ -z "$y" ] && [ -n "$SWIM_FALLBACK" ]; then read -r x y <<<"$SWIM_FALLBACK"; f="the river named by SWIM_FALLBACK"; fi
	[ -n "$y" ] || { rig_fault state "$label: water to swim in by the bank (set-up)" "swim find: ${f:0:160}"; return; }
	say "swimprobe: set-up: water to swim in at ($x,$y): ${f:0:120}"
	c=$(sp_companion "$m") || { rig_fault state "$label: the $m's companion placed (set-up)" "$c"; return; }
	read -r key local <<<"$c"
	say "swimprobe: set-up: the $m's companion $key (here $local), a teammate taking it on as follower"
	if ! wait_until "$SWIM_WAIT" sp_copy_listed "$w" "$key"; then
		rig_fault state "$label: the $w copies the $m's companion $key (set-up)" "$(dc "$w" 'npcs list' | tr '|' '\n' | grep -F "${key%%:*}" | head -1)"
		sp_dismiss "$m" "$local"; return
	fi
	sp_reset
	# in, from the bank to the deep spot; then about, between points round it; then out to where it began
	sp_walk_read "$m" "$w" "$key" in "$x" "$y" "$SWIM_ARRIVE"
	if [ -z "$SP_PL_IN" ]; then
		rig_fault state "$label: the $m's player swims at ($x,$y) (set-up)" "$(sw_ours "$(dc "$m" swim)" | cut -c1-200)"
		sp_walk_read "$m" "$w" "$key" out ${p0% *} 150; sp_dismiss "$m" "$local"; return
	fi
	for ((i = 0; i < 8; i++)); do
		[ -n "$SP_PREV" ] && _cmp "$(sp_sub "$SP_PREV" "$SP_PL_IN")" ">=" "$SWIMPROBE_SWIM" && break
		case $((i % 4)) in 0) px=$((${x%.*} + SWIMPROBE_LOOP)); py=${y%.*} ;; 1) px=${x%.*}; py=$((${y%.*} + SWIMPROBE_LOOP)) ;;
			2) px=$((${x%.*} - SWIMPROBE_LOOP)); py=${y%.*} ;; 3) px=${x%.*}; py=$((${y%.*} - SWIMPROBE_LOOP)) ;; esac
		sp_walk_read "$m" "$w" "$key" swim "$px" "$py" 80 "$SWIMPROBE_SWIM"
	done
	sp_walk_read "$m" "$w" "$key" out ${p0% *} 150
	for ((i = 0; i < SWIMPROBE_SETTLE; i++)); do sleep 1; sp_read "$m" "$w" "$key" bank; done
	say "swimprobe: $SP_N readings, at most ${SP_PERIOD} s apart"
	# the stand-in of the swimmer's player
	sp_judge_in "$label" "$w's stand-in of the $m's player" "$SP_PL_IN" "$SP_ST_IN"
	[ -n "$SP_ST_GAP" ] && expect_le "$label: the $w's stand-in of the $m's player within $SWIMPROBE_GAP u of it while both swim (the most)" "$SP_ST_GAP" "$SWIMPROBE_GAP" u
	if [ "$SP_PL" = 0 ]; then sp_judge_out "$label" "$w's stand-in of the $m's player" "$SP_PL_OUT" "$SP_ST_OUT" "$SP_ST"
	else rig_fault walk "$label: the $m's player walks out on the bank (set-up)" "still swimming=$SP_PL at the last reading"; fi
	# the companion
	if [ -z "$SP_CR_IN" ]; then
		rig_fault state "$label: the $m's companion $key swims after its player (set-up)" "its runner never had it swimming (swimming=$SP_CR at the last reading; a plugin without the npcs list's swimming= reads ?)"
	else
		sp_judge_in "$label" "$w's copy of the $m's companion $key" "$SP_CR_IN" "$SP_CC_IN"
		[ -n "$SP_CC_GAP" ] && expect_le "$label: the $w's copy of the $m's companion within $SWIMPROBE_GAP u of its runner's while both swim (the most)" "$SP_CC_GAP" "$SWIMPROBE_GAP" u
		if [ "$SP_CR" = 0 ]; then sp_judge_out "$label" "$w's copy of the $m's companion $key" "$SP_CR_OUT" "$SP_CC_OUT" "$SP_CC"
		else rig_fault walk "$label: the $m's companion walks out on the bank after its player (set-up)" "still swimming=$SP_CR at the last reading"; fi
	fi
	sp_dismiss "$m" "$local"
}

step_swimprobe() {
	swimprobe_way host vm
	swimprobe_way vm host
	if [ -n "$SWIMPROBE_CELL" ]; then
		section "swimprobe: both back in $SMOKE_CELL"
		doors_coc "$SMOKE_CELL"
	fi
}

# ---- self-test: both games faked ------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init swimprobetest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	L='npcs=3 | 0001A67C local=0001A67C owner=1 role=run kind=human at=(1,2,3) dead=0 child=0 | FF000801 spawner=1 local=FF000801 owner=1 role=run kind=follower at=(10,20,-300) dead=0 child=0 swimming=1 charState=0 submerged=0.80 waterRef=1 hp=1.000 | 0001A680 local=0001A680 owner=2 role=copy kind=human at=(5,5,5) dead=0 child=0'
	t "runs: the keys that game runs, a placed one's with its spawner" "$(sp_runs "$L" | tr '\n' ' ')" "0001A67C FF000801:1 "
	t "new key: the placed one" "$(sp_new_key "0001A67C" "$L")" "FF000801:1"
	t "new key: none new" "$(sp_new_key "$(printf '0001A67C\nFF000801:1')" "$L")" ""
	t "new key: one of the load order is no placed one" "$(sp_new_key "" "${L/FF000801 spawner=1 /FF000801 }")" ""
	t "copy swims: its row's swimming=" "$(sp_copy_swims "$L" FF000801:1 '')" 1
	t "copy swims: an older plugin's swim reply" "$(sp_copy_swims "${L/ swimming=1/}" FF000801:1 'ours swimming=0 | copy FF000801 spawner=1 base=000A2C8E walks=1 shown=w')" 1
	t "copy swims: not listed" "$(sp_copy_swims "$L" FF000999:1 '')" ""
	t "stand-in swims: shown and its state" "$(sp_standin_swims 'player 2 standin=FF0008AE friendSwims=1 shown=w swimming=1')" 1
	t "stand-in swims: its graph not told" "$(sp_standin_swims 'player 2 standin=FF0008AE friendSwims=1 shown=- swimming=1')" 0
	t "sub" "$(sp_sub 12.5 10)" 2.5
	t "sub: none" "$(sp_sub '' 10)" ""
	t "max" "$(sp_max 3 7)" 7
	t "max: over nothing" "$(sp_max '' 7)" 7
	sp_reset; sp_seen 5 0 SP_PL_IN SP_PL_OUT; sp_seen 6 1 SP_PL_IN SP_PL_OUT; sp_seen 7 1 SP_PL_IN SP_PL_OUT; sp_seen 9 0 SP_PL_IN SP_PL_OUT; sp_seen 10 0 SP_PL_IN SP_PL_OUT
	t "seen: the first time in" "$SP_PL_IN" 6
	t "seen: the first time out after it" "$SP_PL_OUT" 9

	# The step's way, both games faked on a clock of one second a reading. The swimmer (the host) walks into the water
	# at the spot (its player and its companion swim from the next reading), about, and out to where it began (out of
	# the swim from the next reading). The watcher's stand-in and copy follow a reading later. FP_MODE: ok, late (the
	# watcher's stand-in goes in and out 5 readings late), far (the stand-in 900 u off), stuck (the stand-in still swims on the
	# bank), copynoswim (the companion's copy never swims), nocompanion (placeatme makes no NPC: the rig's), dry (the
	# swimmer never swims: the rig's), loner (the companion never follows into the water: the rig's for it).
	fake_probe() {
		FP=$d/fp.$RANDOM; mkdir -p "$FP"; FP_MODE=$1
		echo 0 > "$FP/clock"; echo bank > "$FP/where"; echo -1 > "$FP/in"; echo -1 > "$FP/out"; echo 0 > "$FP/placed"
		sp_now() { local c; c=$(( $(cat "$FP/clock") + 1 )); echo "$c" > "$FP/clock"; echo "$c"; }
		# fp_sw <delay readings> <from in>: 1 while in the swim that many readings after the swimmer's
		fp_sw() {
			local c i o; c=$(cat "$FP/clock"); i=$(cat "$FP/in"); o=$(cat "$FP/out")
			[ "$i" -ge 0 ] && [ "$c" -gt $((i + $1)) ] && { [ "$o" -lt 0 ] || [ "$c" -le $((o + $1)) ]; } && echo 1 || echo 0
		}
		dc() { local s; case "$1 $2" in
			"host swim find"*) echo "spot=(2000,1000) depth=240 dist=2236 radius=4096 looked=310 from=(0,0)" ;;
			"host walkto "[0-9-]*)
				set -- "$1" ${2#walkto }
				if [ "$2 $3" = "2000 1000" ]; then [ "$FP_MODE" = dry ] || { [ "$(cat "$FP/in")" -lt 0 ] && cat "$FP/clock" > "$FP/in"; }
				elif [ "$2 $3" = "0 0" ]; then [ "$(cat "$FP/in")" -ge 0 ] && cat "$FP/clock" > "$FP/out"; fi
				echo "walking to ($2,$3)" ;;
			*" walkto") echo "not walking; last: arrived" ;;
			"host where") echo "cell=00000000 world=0000003C pos=(0,0,-100) heading=1.000" ;;
			"vm standins") s=0; [ "$FP_MODE" = far ] && s=900; echo "players=1 standins=1 | player 1 standin=FF0008AE placed=1 at=($s,0,-100) heading=1.000 dist=1150" ;;
			"host swim") echo "ours swimming=$(fp_sw 0) under=0 submerged=0.8 | copies swimming=0" ;;
			"vm swim")
				s=$(fp_sw 1); [ "$FP_MODE" = late ] && s=$(fp_sw 5); [ "$FP_MODE" = stuck ] && [ "$(cat "$FP/in")" -ge 0 ] && [ "$(cat "$FP/clock")" -gt "$(( $(cat "$FP/in") + 1 ))" ] && s=1
				echo "ours swimming=0 | player 1 standin=FF0008AE friendSwims=$s shown=$([ "$s" = 1 ] && echo w || echo -) swimming=$s charState=0 waterRef=1 submerged=0.80 | copies swimming=0" ;;
			"host console placeatme"*) [ "$FP_MODE" = nocompanion ] || echo 1 > "$FP/placed"; echo ran ;;
			"host npcs list")
				s=$(fp_sw 0); [ "$FP_MODE" = loner ] && s=0
				echo "npcs=2 | 0001A67C local=0001A67C owner=1 role=run kind=human at=(1,2,3) dead=0 child=0$( [ "$(cat "$FP/placed")" = 1 ] && echo " | FF000801 spawner=1 local=FF000801 owner=1 role=run kind=follower at=(50,0,-100) dead=0 child=0 swimming=$s charState=0 submerged=0.8 waterRef=1")" ;;
			"vm npcs list")
				s=$(fp_sw 1); [ "$FP_MODE" = copynoswim ] && s=0; [ "$FP_MODE" = loner ] && s=0
				echo "npcs=2 | 0001A67C local=0001A67C owner=1 role=copy kind=human at=(1,2,3) dead=0 child=0$( [ "$(cat "$FP/placed")" = 1 ] && echo " | FF000801 spawner=1 local=FF000922 owner=1 role=copy kind=follower at=(60,0,-100) dead=0 child=0 swimming=$s charState=0 submerged=0.8 waterRef=1")" ;;
			*) echo ran ;; esac; }
		doors_coc() { :; }
		( A_OUT=$d/fp$RANDOM; mkdir -p "$A_OUT"; a_init fp >/dev/null; SWIM_FALLBACK=; swimprobe_way host vm >/dev/null 2>&1; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' )
	}
	# ok: the stand-in in, its gap, out (3); the companion's copy in, its gap, out (3): 6
	t "way: all of it works" "$(fake_probe ok)" "PASS:6 "
	t "way: a stand-in 5 s late fails, in and out" "$(fake_probe late | grep -o 'FAIL:[0-9]*')" "FAIL:2"
	t "way: a stand-in 900 u off its swimmer fails" "$(fake_probe far | grep -o 'FAIL:[0-9]*')" "FAIL:1"
	t "way: a stand-in still swimming on the bank fails" "$(fake_probe stuck | grep -o 'FAIL:[0-9]*')" "FAIL:1"
	t "way: a companion's copy that never swims fails (in, out)" "$(fake_probe copynoswim | grep -o 'FAIL:[0-9]*')" "FAIL:2"
	t "way: no companion placed is the rig's, and nothing else is tried" "$(fake_probe nocompanion)" "RIG:1 "
	t "way: a swimmer that never swims is the rig's" "$(fake_probe dry)" "RIG:1 "
	t "way: a companion that never follows into the water is the rig's for it, the stand-in still judged" "$(fake_probe loner)" "PASS:3 RIG:1 "

	t "swimprobe is a step" "$(case " $STEPS " in *" swimprobe "*) echo yes ;; esac)" yes
	t "swimprobe needs a session" "$(case " $SESSION_STEPS " in *" swimprobe "*) echo yes ;; esac)" yes
	t "swimprobe is opt-in" "$(case " $OPTIN_STEPS " in *" swimprobe "*) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "swimprobe.sh selftest: all ok" || echo "swimprobe.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
