# steps/loadprobe.sh: the rig step `loadprobe`, sourced by steps.sh. A probe, not a check of the mod: does the VM's game
# stall (its tick stops, `where` times out waiting for the main thread) while the HOST's game loads? Two VM hangs in the
# 0.3.0 gates (23:18 and 03:32 on 2026-12-20/21) each came as the host loaded (a carriage ride, a fast travel), with the
# VM's main thread in the engine's own wait on its (paravirtual) GPU and no TDR logged.
#   1. Joined: the VM's player idles in the open in Riverwood; the host loads LOADPROBE_N times (coc to big exteriors,
#      then fast travels away by Game.FastTravel), each followed by a coc back to Riverwood. After each load the VM is
#      read every second for LOADPROBE_WATCH s: a `where` that times out is a stall (said with its time).
#   2. Apart: the VM leaves the session (its game runs on, its player in the world), and the host loads the same way.
# A stall in 2 (no session, nothing of the mod's moving) points at the shared GPU, not the mod. No verdict on the mod:
# each phase is a PASS (no stall) or a FAIL (stalls, with the load each followed).
LOADPROBE_CELLS=${LOADPROBE_CELLS:-"WhiterunExterior01 SolitudeExterior01 WindhelmExterior01 MarkarthExterior01 RiftenExterior01"}
LOADPROBE_N=${LOADPROBE_N:-5}              # fast travels away, after the coc's
LOADPROBE_WATCH=${LOADPROBE_WATCH:-25}     # s: the VM read each second after each host load
LOADPROBE_HOME=${LOADPROBE_HOME:-Riverwood}
LOADPROBE_DUMP=${LOADPROBE_DUMP:-$STAGE/plans-local/vmdump.ps1}  # a full dump of a VM game stalled for good (kept on the VM)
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
	if [ "$stalled" = 1 ] && [ -f "$LOADPROBE_DUMP" ]; then
		say "loadprobe: the VM's game stalled for good: a full dump: $(vmssh "$(cat "$LOADPROBE_DUMP")" | tail -1)"
	fi
	if [ "$stalled" != 0 ]; then
		LP_STALLS=$((LP_STALLS + 1)); LP_SAID="$LP_SAID${LP_SAID:+; }$1 ($([ "$stalled" = 2 ] && echo "came back" || echo "still stalled"))"
		[ "$stalled" = 1 ] && return 1
	fi
	return 0
}

# lp_host_coc <cell>: the host's console coc and its wait back into the world
lp_host_coc() {
	lp_mark
	[ "$(dc host "console coc $1")" = ran ] || { say "loadprobe: the host's coc $1 refused"; return 1; }
	sleep 3; wait_until 90 in_world host
}

# lp_marker: a far map marker the host can fast travel to (travel=1), the farthest first
lp_marker() {
	tv_lines "$(dc host "mapshare near 400000")" | awk '{ for (i = 1; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } if (f["travel"] == 1) print f["dist"] + 0, f["ref"]; delete f }' | sort -rn | awk -v n="$1" 'NR == n { print $2 }'
}

# lp_phase <label>: the host's loads, the VM watched after each
lp_phase() {
	local label=$1 c i m r s0=$LP_STALLS l0=$LP_LOADS
	LP_SAID=""
	for c in $LOADPROBE_CELLS; do
		lp_host_coc "$c" || continue
		lp_watch "coc $c" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good after the host's coc $c; stalls so far: $LP_SAID"; return 1; }
		lp_host_coc "$LOADPROBE_HOME"; lp_watch "coc back to $LOADPROBE_HOME" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good: $LP_SAID"; return 1; }
	done
	for ((i = 1; i <= LOADPROBE_N; i++)); do
		m=$(lp_marker "$i"); [ -n "$m" ] || { say "loadprobe: no marker $i on the host's map"; break; }
		lp_mark; r=$(dc host "travel go $m"); say "loadprobe: the host fast travels to $m: $r"
		sleep 3; wait_until 90 in_world host
		lp_watch "fast travel to $m" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good after the host's fast travel to $m: $LP_SAID"; return 1; }
		lp_host_coc "$LOADPROBE_HOME"; lp_watch "coc back to $LOADPROBE_HOME" || { fail "loadprobe ($label): the VM's game ticks through the host's loads" "stalled for good: $LP_SAID"; return 1; }
	done
	if [ "$LP_LOADS" = "$l0" ]; then rig_setup state "loadprobe ($label): the VM's game ticks through the host's loads" "the host loaded nothing: nothing to watch"
	# proof: both are this script's own counts, and the host loaded at least once
	elif [ "$LP_STALLS" = "$s0" ]; then pass "loadprobe ($label): the VM's game ticks through the host's loads" "$((LP_LOADS - l0)) host loads, no stall"
	else fail "loadprobe ($label): the VM's game ticks through the host's loads" "$((LP_STALLS - s0)) stall(s) in $((LP_LOADS - l0)) host loads: $LP_SAID"; fi
}

step_loadprobe() {
	section "loadprobe: joined, the VM idles in $LOADPROBE_HOME while the host loads"
	still host; still vm
	doors_coc "$LOADPROBE_HOME" || return 0
	lp_phase joined || return 0
	section "loadprobe: apart, the VM's game runs out of the session while the host loads"
	r=$(dc vm 'session leave'); [[ $r == left* ]] || { rig_fault input "vm: leaves the session (set-up)" "$r"; return 0; }
	say "loadprobe: set-up: the VM left the session: $r"
	lp_host_coc "$LOADPROBE_HOME"
	lp_phase apart
	if r=$(vm_join) && wait_until 90 joined_both; then say "loadprobe: the VM joined again: $(dc vm 'session status' | cut -c1-80)"
	else rig_unhealed state "vm: joins again after the probe" "$r"; fi
}
