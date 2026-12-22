# steps/loadprobe.sh: the rig step `loadprobe`, sourced by steps.sh. A probe, not a check of the mod: does the VM's game
# stall (its tick stops, `where` times out waiting for the main thread) while the HOST's game loads? Two VM hangs in the
# 0.3.0 gates (23:18 and 03:32 on 2026-12-20/21) each came as the host loaded (a carriage ride, a fast travel), with the
# VM's main thread in the engine's own wait on its (paravirtual) GPU and no TDR logged.
#   1. Joined (LOADPROBE_IDLE=1; the growth it showed is the game's own, and `travel` has each game load alone): the VM's player idles in the open in Riverwood; the host loads LOADPROBE_N times (coc to big exteriors,
#      then fast travels away by Game.FastTravel), each followed by a coc back to Riverwood. After each load the VM is
#      read every second for LOADPROBE_WATCH s: a `where` that times out is a stall (said with its time).
#   2. Together: LOADPROBE_TRIPS times, both games go to one far marker at once and come back at once, each game read after
#      each load: the third hang (09:22, the same morning) came 3 s after both had loaded in at the carriage.
#   3. Apart (LOADPROBE_APART=1): the VM leaves the session (its game runs on, its player in the world), and the host loads the same way.
# A stall in 3 (no session, nothing of the mod's moving) points at the shared GPU, not the mod. No verdict on the mod:
# each phase is a PASS (no stall) or a FAIL (stalls, with the load each followed).
LOADPROBE_CELLS=${LOADPROBE_CELLS:-"WhiterunExterior01 SolitudeExterior01 WindhelmExterior01 MarkarthExterior01 RiftenCityNorthGateExterior"}
LOADPROBE_N=${LOADPROBE_N:-3}              # fast travels away, after the coc's
LOADPROBE_IDLE=${LOADPROBE_IDLE:-0}        # 1: phase 1 too (the VM idles while the host loads)
LOADPROBE_TRIPS=${LOADPROBE_TRIPS:-6}      # trips both games make together (each: away and back); 20 for a shake-out round
LOADPROBE_TRIP_WATCH=${LOADPROBE_TRIP_WATCH:-12}  # s: both games read each second after each load of a trip
LOADPROBE_APART=${LOADPROBE_APART:-0}      # 1: phase 3 too (the VM out of the session)
LOADPROBE_WATCH=${LOADPROBE_WATCH:-20}     # s: the VM read each second after each host load
LOADPROBE_HOME=${LOADPROBE_HOME:-Riverwood}
LP_STALLS=0; LP_LOADS=0; LP_SAID=""; LP_MARK=0

# lp_mark: the VM's plugin log's line count, before a host load
lp_mark() { LP_MARK=$(vmssh "(Get-Content '$VM_SKSE/SkyrimCoop.log' | Measure-Object -Line).Lines" | tr -dc 0-9); LP_MARK=${LP_MARK:-0}; }

# lp_vm_lines: the VM's log lines since lp_mark that the two hangs had before them: the host's stand-in placed, a Clock
# line (a jump, the weather's ease), the travel word, the game thread's warning; at most 12
lp_vm_lines() {
	vmssh "Get-Content '$VM_SKSE/SkyrimCoop.log' | Select-Object -Skip $LP_MARK | Select-String -Pattern 'stand-in .* placed|Clock:|Travel:|Game thread' | Select-Object -First 12 | ForEach-Object { \$_.Line.Substring(0, [Math]::Min(170, \$_.Line.Length)) }"
}

# lp_watch <what the host did>: the VM read every second for LOADPROBE_WATCH s; a stall counted and said
lp_watch() {
	local i r stalled=0
	for ((i = 0; i < LOADPROBE_WATCH; i++)); do
		r=$(dc vm where)
		if [[ $r == *"timed out waiting for the game's main thread"* ]]; then
			[ "$stalled" = 0 ] && say "loadprobe: the VM's main thread stalled $i s after the host's $1 ($(date +%T))"
			stalled=1
		elif [ "$stalled" = 1 ]; then
			say "loadprobe: the VM's main thread came back $i s after the host's $1"; stalled=2
		fi
		sleep 1
	done
	LP_LOADS=$((LP_LOADS + 1))
	# what the VM did after the host's load (both hangs: the stand-in placed far off, a clock jump, the weather's ease)
	say "loadprobe: the VM after the host's $1 ($([ "$stalled" = 0 ] && echo "no stall" || echo stalled)):"
	lp_vm_lines | sed 's/^/    vm: /' | while IFS= read -r l; do say "$l"; done
	# a VM stalled for good is dumped here, at once (steps/ready.sh), before anything closes it
	[ "$stalled" = 1 ] && { stall_check "loadprobe, after the host's $1" || true; }
	if [ "$stalled" != 0 ]; then
		LP_STALLS=$((LP_STALLS + 1)); LP_SAID="$LP_SAID${LP_SAID:+; }$1 ($([ "$stalled" = 2 ] && echo "came back" || echo "still stalled"))"
		[ "$stalled" = 1 ] && return 1
	fi
	return 0
}

# lp_host_coc <cell>: the host's console coc, and the host read there; not there: said as the rig's, its load not counted
lp_host_coc() {
	lp_mark
	coc_to host "$1" || { rig_setup state "loadprobe: the host goes to $1" "$ARRIVE_WHY"; return 1; }
}

# lp_marker: a far map marker the host can fast travel to (travel=1), the farthest first
lp_marker() {
	tv_lines "$(dc host "mapshare near 400000")" | awk '{ for (i = 1; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } if (f["travel"] == 1) print f["dist"] + 0, f["ref"]; delete f }' | sort -rn | awk -v n="$1" 'NR == n { print $2 }'
}

# lp_shared: the markers both games' maps can fast travel to, the farthest from the host first
lp_shared() {
	local i m v; v=" $(tv_lines "$(dc vm 'mapshare near 400000')" | grep 'travel=1' | sed -n 's/.*ref=\([0-9A-F]*\).*/\1/p' | tr '\n' ' ')"
	for ((i = 1; i <= 60; i++)); do m=$(lp_marker "$i"); [ -n "$m" ] || break; [[ $v == *" $m "* ]] && echo "$m"; done
}

# lp_room <label> <before what>: room on the graphics card for it (steps/card.sh); apart: the VM out of the session again
lp_room() {
	card_trip "loadprobe, $2" || return 1
	[ "$1" = apart ] && [ "$CARD_AGAIN" = 1 ] && dc vm 'session leave' >/dev/null
	return 0
}

# lp_phase <label>: the host's loads, the VM watched after each
lp_phase() {
	local label=$1 c i m r s0=$LP_STALLS l0=$LP_LOADS
	LP_SAID=""
	for c in $LOADPROBE_CELLS; do
		lp_room "$label" "the host's coc $c" || return 1
		lp_host_coc "$c" || continue
		lp_watch "coc $c" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good after the host's coc $c; stalls so far: $LP_SAID"; return 1; }
		lp_host_coc "$LOADPROBE_HOME" || continue
		lp_watch "coc back to $LOADPROBE_HOME" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good: $LP_SAID"; return 1; }
	done
	for ((i = 1; i <= LOADPROBE_N; i++)); do
		lp_room "$label" "the host's fast travel $i" || return 1
		m=$(lp_marker "$i"); [ -n "$m" ] || { say "loadprobe: no marker $i on the host's map"; break; }
		lp_mark; r=$(dc host "travel go $m"); say "loadprobe: the host fast travels to $m: $r"
		sleep 3; wait_until 90 tv_at host "$m" || { rig_setup state "loadprobe: the host's fast travel to $m" "$(tv_far host "$m")"; continue; }
		lp_watch "fast travel to $m" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good after the host's fast travel to $m: $LP_SAID"; return 1; }
		lp_host_coc "$LOADPROBE_HOME" || continue
		lp_watch "coc back to $LOADPROBE_HOME" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good: $LP_SAID"; return 1; }
	done
	if [ "$LP_LOADS" = "$l0" ]; then rig_setup state "loadprobe ($label): the VM's game ticks through the host's loads" "the host loaded nothing: nothing to watch"
	# proof: both are this script's own counts, and the host loaded at least once
	elif [ "$LP_STALLS" = "$s0" ]; then pass "loadprobe ($label): the VM's game ticks through the host's loads" "$((LP_LOADS - l0)) host loads, no stall"
	else fail "loadprobe ($label): the VM's game ticks through the host's loads" "$((LP_STALLS - s0)) stall(s) in $((LP_LOADS - l0)) host loads: $LP_SAID"; fi
}

# lp_both <what> <command> <arrived: a check of one game and its argument>: both games given it at once, read where it leads, each then read for LOADPROBE_TRIP_WATCH s; 1 when one
# stopped for good (dumped and said by stall_check), 2 when one would not go or did not get there
lp_both() {
	local w i lp_said
	for w in host vm; do lp_said=$(dc "$w" "$2"); [[ $lp_said == ran || $lp_said == going* ]] || { say "loadprobe: the $w: '$2' replied '$lp_said'"; return 2; }; done
	sleep 3
	for w in host vm; do wait_until 90 in_world "$w" || { stall_check "loadprobe, $1" && rig_unhealed state "loadprobe (together): $w back in the world after $1" "$(dc "$w" where | cut -c1-100)"; return 1; }; done
	for w in host vm; do wait_until 60 "$3" "$w" "$4" || { say "loadprobe: the $w did not get there, $1: $(dc "$w" where | cut -c1-120)"; return 2; }; done
	for ((i = 0; i < LOADPROBE_TRIP_WATCH; i++)); do
		for w in host vm; do _unanswered "$w" || continue; stall_check "loadprobe, $1, $i s after both were back in the world" || return 1; say "loadprobe: the $w stood still a while, $1"; LP_SLOW=$((LP_SLOW + 1)); done
		sleep 1
	done
}
lp_home() { is_at "$2" "$(dc "$1" where)"; }
# lp_together: the trips both make, the markers in turn
lp_together() {
	local i m n list rc=0 made=0 label="loadprobe (together): both games run through $LOADPROBE_TRIPS trips made together"
	LP_SLOW=0; mem_note "before the trips together"
	list=$(lp_shared); n=$(grep -c . <<<"$list")
	[ "$n" -gt 0 ] || { rig_setup state "$label" "no marker both maps can travel to"; return 0; }
	for ((i = 1; i <= LOADPROBE_TRIPS; i++)); do
		m=$(sed -n "$(((i - 1) % n + 1))p" <<<"$list")
		lock_keepalive
		lp_room together "trip $i to $m" || return 1
		lp_both "trip $i to $m" "travel go $m" tv_at "$m"; rc=$?
		[ $rc = 2 ] && continue
		[ $rc = 0 ] && { lp_both "trip $i back to $LOADPROBE_HOME" "console coc $LOADPROBE_HOME" lp_home "$LOADPROBE_HOME"; rc=$?; }
		[ $rc = 2 ] && continue
		[ $rc = 0 ] || { [ -n "$STALL_SEEN" ] && fail "$label" "the $STALL_SEEN stopped on trip $i ($made whole trips before it)"; return 1; }
		made=$((made + 1)); mem_note "after trip $i of $LOADPROBE_TRIPS"
		card_left "loadprobe, after trip $i" || return 1
	done
	if [ "$made" -gt 0 ] && [ "$made" -eq "$LOADPROBE_TRIPS" ]; then pass "$label" "$made trips there and back, no game stopped$([ "$LP_SLOW" -gt 0 ] && echo "; $LP_SLOW read(s) unanswered for a while")"
	else rig_fault state "$label" "$made of $LOADPROBE_TRIPS trips made: the others were refused or did not get there"; fi
}

step_loadprobe() {
	section "loadprobe: both players in $LOADPROBE_HOME (set-up)"
	still host; still vm
	doors_coc "$LOADPROBE_HOME" || return 0
	if [ "$LOADPROBE_IDLE" = 1 ]; then
		section "loadprobe: joined, the VM idles in $LOADPROBE_HOME while the host loads"
		mem_note "loadprobe, before the host's loads"
		lp_phase joined || return 0
	fi
	section "loadprobe: together, both games load at once ($LOADPROBE_TRIPS trips)"
	lp_together || return 0
	[ "$LOADPROBE_APART" = 1 ] || return 0
	section "loadprobe: apart, the VM's game runs out of the session while the host loads"
	r=$(dc vm 'session leave'); [[ $r == left* ]] || { rig_fault input "vm: leaves the session (set-up)" "$r"; return 0; }
	say "loadprobe: set-up: the VM left the session: $r"
	lp_host_coc "$LOADPROBE_HOME"
	lp_phase apart
	if r=$(vm_join) && wait_until 90 joined_both; then say "loadprobe: the VM joined again: $(dc vm 'session status' | cut -c1-80)"
	else rig_unhealed state "vm: joins again after the probe" "$r"; fi
}

# ---- self-test: the trips both make, both games faked -----------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export VM_SSH SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); G=$d/goes
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }; stall_dump() { echo "dump written"; }; mem_note() { echo "$1" >> "$d/mem"; }; log_since_mark() { :; }
	card_room() { CARD_AGAIN=0; }; card_left() { :; }; gather() { :; }
	# each game stands where it was last sent (home, or a marker far off); STUCK: "vm travel" or "vm coc", a command that says it ran
	# and moves nobody, as a coc to no cell does
	# go <vm's markers> <the VM stops for good at its n-th load; 0 never> <the VM's reply to travel go>
	go() {
		( : > "$G"; echo home > "$d/at-host"; echo home > "$d/at-vm"; A_OUT=$d/o$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init lp >/dev/null; STALL_SEEN=""; LOADPROBE_TRIPS=3; LOADPROBE_TRIP_WATCH=2
		  vmk=$1 stop=$2 say_go=$3
		  tv_lines() { tr '|' '\n' <<<"$1"; }
		  dc() {
			case "$2" in
				"mapshare near"*) [ "$1" = vm ] && echo "$vmk" || echo "ref=0000000A dist=900 travel=1|ref=0000000B dist=800 travel=1|ref=0000000C dist=700 travel=0" ;;
				"travel go"*) echo "$1 $2" >> "$G"; [ "${STUCK:-}" = "$1 travel" ] || echo far > "${G%/*}/at-$1"; [ "$1" = vm ] && echo "$say_go" || echo "going to x" ;;
				"console coc"*) echo "$1 home" >> "$G"; [ "${STUCK:-}" = "$1 coc" ] || echo home > "${G%/*}/at-$1"; echo ran ;;
				"mapshare ref"*) echo "at=(100000,0,0) lands=(100000,0,0)" ;;
				where) if [ "$1" = vm ] && [ "$stop" -gt 0 ] && [ "$(grep -c '^vm' "$G")" -ge "$stop" ]; then echo "error: timed out waiting for the game's main thread"; elif [ "$(cat "${G%/*}/at-$1")" = home ]; then echo "cell=00009732 world=0000003C pos=(18000,-47000,0) menus=HUD_Menu modal=0"; else echo "cell=00000001 world=0000003C pos=(100200,0,0) menus=HUD_Menu modal=0"; fi ;;
			esac
		  }
		  lp_together >/dev/null 2>&1; echo "$(cut -f1 "$A_RESULTS" | tr '\n' ' ')$(grep -c '^vm travel' "$G") $(sed -n 's/^vm travel go //p' "$G" | tr '\n' ' ')" )
	}
	BOTH="ref=0000000A dist=1 travel=1|ref=0000000B dist=2 travel=1"
	: > "$d/mem"
	t "trips: each there and back, the markers in turn" "$(go "$BOTH" 0 "going to x")" "PASS 3 0000000A 0000000B 0000000A "
	t "trips: the memory noted before them and after each" "$(tr '\n' ',' < "$d/mem")" "before the trips together,after trip 1 of 3,after trip 2 of 3,after trip 3 of 3,"
	t "trips: only markers both maps have" "$(go "ref=0000000B dist=2 travel=1" 0 "going to x")" "PASS 3 0000000B 0000000B 0000000B "
	t "trips: a game that stops FAILS, at that trip, and no more are made" "$(go "$BOTH" 3 "going to x")" "FAIL FAIL 2 0000000A 0000000B "
	t "trips: refused ones are no pass" "$(go "$BOTH" 0 "error: no")" "RIG 3 0000000A 0000000B 0000000A "
	t "trips: one that says it goes and goes nowhere is no trip made" "$(STUCK="vm travel" go "$BOTH" 0 "going to x")" "RIG 3 0000000A 0000000B 0000000A "
	t "trips: nor is one whose way back leads nowhere" "$(STUCK="vm coc" go "$BOTH" 0 "going to x")" "RIG 3 0000000A 0000000B 0000000A "
	t "the host's coc to no cell is the rig's, by its name" "$( (A_OUT=$d/nc; mkdir -p "$A_OUT"; a_init nc >/dev/null; dc() { case "$2" in console*) echo ran ;; *) echo "cell=00009732 world=0000003C pos=(18000,-47000,0) menus=HUD_Menu modal=0" ;; esac; }; vmssh() { :; }; lp_host_coc RiftenExterior01 >/dev/null; lp_host_coc RiftenCityNorthGateExterior >/dev/null; lp_host_coc Riverwood; echo "rc=$?"; grep -c "^RIGFAULT.*RiftenExterior01 has no row" "$A_RESULTS"; grep -c "^RIGFAULT.*not in RiftenCityNorthGateExterior" "$A_RESULTS") | tr "\n" " ")" "rc=0 1 1 "
	t "every cell the steps name by default has its row in places.sh" "$(for c in $(grep -rhoE "^ *[A-Z_]*(CELLS?|INN|INSIDE|HOME|CITY)=\\$\{[A-Z_]*:?-\"?[^}\"]*" "$RIG" --include=*.sh | sed -E "s/.*-\"?//; s/=[0-9A-F]+//g"); do [[ $c =~ ^[0-9A-F]{8}$ ]] || [ -n "$(place_row "$c")" ] || echo "$c"; done | tr "\n" " ")" ""
	lps() { ( section() { :; }; still() { :; }; doors_coc() { :; }; lp_phase() { printf "%s " "$1"; }; lp_together() { printf "together:%s " "$LOADPROBE_TRIPS"; }; "$@"; step_loadprobe ); }
	t "the step: the trips together, six; the idle half only when asked for" "$(lps :)$(lps eval LOADPROBE_IDLE=1)" "together:6 joined together:6 "
	t "trips: no marker both have is no pass" "$(go "" 0 "going to x")" "RIGFAULT 0 "
	[ $bad = 0 ] && echo "loadprobe selftest: all ok" || echo "loadprobe selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
