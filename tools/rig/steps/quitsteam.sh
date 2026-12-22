#!/bin/bash
# steps/quitsteam.sh: the rig step `quitsteam` (docs/DESIGN.md, "Leaving the game"), sourced by steps.sh. The host quits
# its game while it hosts through Steam: its friend is told at once and stays out, and the host's game ends without a
# crash. Then the friend's game quits too, out of any session.
#
#   smoke.sh --only preflight,world,join,quitsteam,final
#   bash tools/rig/steps/quitsteam.sh selftest     its checks with both games faked
#
# Two goes, each with a host's game started afresh and the VM's game joined through Steam, both players drawn:
#   console quit         qqq: it sets the same quit flag as the pause menu's Quit and leads to the same shutdown
#   closing its window   the window is asked to close, as its X does
# SKSE writes of a crash only with its minidumps on, so the host's Data\SKSE\SKSE.ini has WriteMinidumps=1 for the step.
# The file from before is kept in $STAGE/quitsteam-ini and put back by the step, by smoke.sh's restore when the run was
# stopped inside it, or by the next run's set-up when it was killed (quitsteam_heal). A crash is told by SKSE, by a new
# crash log of Crash Logger, or by the exit code; on the VM by the last two only: one that ends with code 0 and leaves no
# crash log is not seen there. Both games are up again at the end. No save is loaded or made. Run last before final.

QS_HEARD=${QS_HEARD:-8}     # s within which the friend must have heard: the time-out it would else wait for is 20
QS_LISTEN=${QS_LISTEN:-30}  # s it is asked for: past that time-out
QS_STAYS=${QS_STAYS:-12}    # s watched after: two tries' time
QS_ENDS=${QS_ENDS:-40}      # s for a game's process to end, once the friend has heard
QS_INI="Data/SKSE/SKSE.ini"
QS_KEEP="$STAGE/quitsteam-ini"   # marker ("kept" or "none"), kept (the file from before), ours (its hash as the step left it)

_qs_md5() { md5sum < "$1" 2>/dev/null | cut -c1-32; }
# qs_ini_on: minidumps on for the next start of the host's game. The copy first, then the marker, then the change.
qs_ini_on() {
	local f="$HOST_GAME/$QS_INI" k=$QS_KEEP new
	[ -n "$STAGE" ] && [ ! -e "$k/marker" ] || return 1   # an earlier run's file is still to be put back: not copied over
	if [ -e "$f" ] && grep -qiE '^[[:space:]]*WriteMinidumps[[:space:]]*=[[:space:]]*1' "$f"; then return 0; fi
	if [ -e "$f" ] && grep -qiE '^[[:space:]]*\[Debug\]' "$f"; then return 1; fi   # somebody's own: not mixed with ours
	rm -rf "$k"; mkdir -p "$k" || return 1
	new="$k/new"
	if [ -e "$f" ]; then
		cp -p "$f" "$k/kept" && [ "$(_qs_md5 "$f")" = "$(_qs_md5 "$k/kept")" ] || return 1
		{ cat "$f"; printf '\r\n[Debug]\r\nWriteMinidumps=1\r\n'; } > "$new"
		_qs_md5 "$new" > "$k/ours"; echo kept > "$k/marker"
	else
		printf '[Debug]\r\nWriteMinidumps=1\r\n' > "$new"
		_qs_md5 "$new" > "$k/ours"; echo none > "$k/marker"
	fi
	cp "$new" "$f" && [ "$(_qs_md5 "$f")" = "$(cat "$k/ours")" ]
}
# _qs_ini_back: the host's SKSE.ini as before the step. Only a file that is still as the step left it is touched; prints why
# it could not be put back, and then keeps the copy.
_qs_ini_back() {
	local f="$HOST_GAME/$QS_INI" k=$QS_KEEP how; how=$(cat "$k/marker")
	if [ "$how" = none ]; then
		if [ -e "$f" ]; then
			[ "$(_qs_md5 "$f")" = "$(cat "$k/ours")" ] || { echo "it is no longer as the step left it, so it was left alone; there was none before"; return 1; }
			rm -f "$f"; [ ! -e "$f" ] || { echo "it could not be taken away"; return 1; }
		fi
	elif [ "$how" = kept ] && [ -e "$k/kept" ]; then
		if [ ! -e "$f" ] || [ "$(_qs_md5 "$f")" != "$(_qs_md5 "$k/kept")" ]; then
			[ ! -e "$f" ] || [ "$(_qs_md5 "$f")" = "$(cat "$k/ours")" ] || { echo "it is no longer as the step left it, so it was left alone; the copy from before is $k/kept"; return 1; }
			cp -p "$k/kept" "$f" && [ "$(_qs_md5 "$f")" = "$(_qs_md5 "$k/kept")" ] || { echo "it could not be written; the copy from before is $k/kept"; return 1; }
		fi
	else echo "its copy is missing in $k"; return 1; fi
	rm -f "$k/marker" && rm -rf "$k"   # the marker first: without its copy it would stop the next run
}
# quitsteam_restore: at the step's end, or at the end of a run stopped inside it
quitsteam_restore() {
	local why
	[ -e "$QS_KEEP/marker" ] || return 0
	if why=$(_qs_ini_back); then pass "host: SKSE.ini is as before the quit step" "$([ -e "$HOST_GAME/$QS_INI" ] && echo "compared by its hash" || echo "there was none")"
	else fail "host: SKSE.ini is as before the quit step" "$why"; fi
}
# quitsteam_heal: in the set-up, before the games start: what a killed run left
quitsteam_heal() {
	local why
	[ -e "$QS_KEEP/marker" ] || return 0
	if why=$(_qs_ini_back); then healed "host: SKSE.ini put back" "a run was killed inside the quit step"
	else _rig_stop "SKSE.ini left changed" "a run was killed inside the quit step: $why. Look at $HOST_GAME/$QS_INI, make it what it should be, then remove $QS_KEEP"; fi
}

# qs_pid <who>: the process of that machine's game, by the developer channel's port
qs_pid() {
	local c="(Get-NetTCPConnection -LocalPort $DEV_PORT -State Listen -ErrorAction SilentlyContinue | Select-Object -First 1).OwningProcess"
	if [ "$1" = host ]; then powershell -NoProfile -Command "$c" 2>/dev/null; else vmssh "$c"; fi | tr -dc 0-9
}
# qs_wait <who> <file> <process id>: in the background: holds the process and writes "on" (or "none"), then "exit=<code>"
# (Windows tells a process' exit code only to one that held it). sed -u: "on" must be read while it still runs.
qs_wait() {
	local c="\$p = Get-Process -Id $3 -ErrorAction SilentlyContinue; if (\$p -and \$p.Handle) { 'on'; if (\$p.WaitForExit($(((QS_LISTEN + QS_ENDS + 40) * 1000)))) { 'exit=' + \$p.ExitCode } else { 'still runs' } } else { 'none' }"
	if [ "$1" = host ]; then powershell -NoProfile -Command "$c" 2>/dev/null
	else ssh -i "$VM_KEY" -o LogLevel=ERROR -o ConnectTimeout=20 -o BatchMode=yes "$VM_SSH" "$c" 2>/dev/null; fi | sed -u 's/\r$//' > "$2"
}
# qs_quit <who> <qqq|window> <process id>: that game asked to end; prints why when it did not take it
qs_quit() {
	local r
	if [ "$2" = qqq ]; then r=$(dc "$1" 'console qqq' 2>/dev/null); [[ $r != error* ]] || { echo "$r" | cut -c1-120; return 1; }   # no answer: it may be ending already
	else powershell -NoProfile -Command "(Get-Process -Id $3).CloseMainWindow()" 2>/dev/null | grep -q True || { echo "its window took no message"; return 1; }; fi
}
qs_skse() { cat "$HOST_SKSE/skse64.log" 2>/dev/null; }
qs_now() { date +%s%3N; }
qs_racemenu() {
	if [ "$1" = host ]; then [ -e "$HOST_GAME/Data/SKSE/Plugins/skee64.dll" ] && echo yes || echo no
	else vmssh "if (Test-Path -LiteralPath '$VM_GAME/Data/SKSE/Plugins/skee64.dll') { 'yes' } else { 'no' }"; fi
}
_qs_on() { grep -qE '^(on|none)' "$1" 2>/dev/null; }
_qs_ended() { grep -qE '^exit=|^still' "$1" 2>/dev/null; }
# qs_hold <who> <file>: that game's process held; its id in QS_PID, the background job in QS_JOB
qs_hold() {
	QS_PID=$(qs_pid "$1"); : > "$2"
	is_num "$QS_PID" || { echo "no game listens on its port $DEV_PORT" > "$2"; return 1; }
	qs_wait "$1" "$2" "$QS_PID" & QS_JOB=$!
	wait_until 20 _qs_on "$2" && grep -q '^on' "$2" || return 1
	pass "$1: its game's process is held, for its exit code" "process $QS_PID"
}
# qs_up <who> <process id>: up, gone, or nothing when the machine gives no answer
qs_up() {
	local c="if (Get-Process -Id $2 -ErrorAction SilentlyContinue) { 'up' } else { 'gone' }"
	if [ "$1" = host ]; then powershell -NoProfile -Command "$c" 2>/dev/null | tr -d '\r'; else vmssh "$c"; fi
}
# qs_end <who> <file>: how the held process ended: its exit code, "runs", or "unread" (the hold was lost, over ssh say)
qs_end() {
	local x; x=$(sed -n 's/^exit=//p' "$2")
	if [ -n "$x" ]; then echo "$x"
	elif grep -q '^still' "$2" || [ "$(qs_up "$1" "$QS_PID")" = up ]; then echo runs
	else echo unread; fi
}
# qs_ended_well <who> <label> <qs_end's word> <crash list from before>: exit code 0 and no new crash log
qs_ended_well() {
	local w=$1 what=$2 end=$3 before=$4 list
	case "$end" in
	runs) fail "$w: its process ended with exit code 0 ($what)" "it still runs $QS_ENDS s after" ;;
	unread) rig_fault state "$w: its process ended with exit code 0 ($what)" "its exit code was not read: the hold on it was lost" ;;
	*) expect_eq "$w: its process ended with exit code 0 ($what)" "$end" 0 ;;
	esac
	if ! _crash_list "$w" > "$before.now"; then rig_fault state "$w: no new crash log ($what)" "its crash logs could not be listed"; return; fi
	list=$(_crash_new "$before" "$before.now" | grep -E '^crash-[0-9-]+\.log$' | tr '\n' ' ')
	if [ -n "$list" ]; then fail "$w: no new crash log ($what)" "$list"
	elif [ "$end" = runs ]; then rig_fault state "$w: no new crash log ($what)" "not judged: its process still runs"
	else pass "$w: no new crash log ($what)" "$([ "$w" = vm ] && echo "SKSE's minidumps are not on there: a crash with exit code 0 and no crash log would not be seen")"; fi
}

# qs_go <qqq|window> <what a check calls it>
qs_go() {
	local how=$1 what=$2 f="$A_OUT/quitsteam-$1.txt" c="$A_OUT/quitsteam-$1-crashes" r t0 t1="" vline n h0 h1 s="" said skse end
	section "quitsteam: the host quits while it hosts through Steam ($what)"
	game_again host "its quit ($what)" || return 1
	qs_skse | grep -q 'minidumps enabled' || { rig_setup state "host: SKSE's minidumps are on" "skse64.log does not say so: a crash at the quit might not be told"; return 1; }
	r=$(session_up) || { rig_setup state "both in one session through Steam before the quit" "$r"; return 1; }
	for r in host vm; do
		wait_until 30 placed $r || { rig_setup state "$r: its friend is drawn before the quit" "$(dc $r standins | cut -c1-120)"; return 1; }
	done
	in_world host || { rig_setup state "host: no box or menu over its world before the quit" "$(dc host where | cut -c1-160)"; return 1; }
	sleep 5
	vline=$(grep -c "" "$(log_delta_file vm)"); h0=$(log_count host 'Session: ended, the game quits')
	[ "${vline:-0}" -gt 0 ] && is_num "$h0" || { rig_setup state "both logs are read before the quit" "vm ${vline:-no} line(s), host '$h0'"; return 1; }
	_crash_list host > "$c"
	qs_hold host "$f" || { rig_setup state "host: its process is held, for its exit code" "$(cat "$f")"; return 1; }

	t0=$(qs_now)
	r=$(qs_quit host "$how" "$QS_PID") || { rig_setup input "host: its game is asked to end ($what)" "$r"; return 1; }
	while [ $(($(qs_now) - t0)) -lt $((QS_LISTEN * 1000)) ]; do
		s=$(dc vm 'session status'); lock_keepalive
		[ "$(field welcomed "$s")" = 0 ] && { t1=$(qs_now); break; }
		sleep 0.3
	done
	wait_until "$QS_ENDS" _qs_ended "$f"; end=$(qs_end host "$f")
	h1=$(log_count host 'Session: ended, the game quits')
	if [ -z "$t1" ] && [ -n "$s" ] && [ "$end" = runs ] && [ "$h1" = "$h0" ]; then
		rig_setup input "host: its game is asked to end ($what)" "it did not take it: it still runs, its log says nothing of an end, and the VM is still in"; return 1
	fi

	# the friend's side
	if [ -n "$t1" ]; then
		if [ $((t1 - t0)) -gt $((QS_HEARD * 1000)) ]; then fail "vm: hears that the host quit ($what)" "only after $((t1 - t0)) ms: that is the time-out, no goodbye came"
		else pass "vm: hears that the host quit ($what)" "$((t1 - t0)) ms after it was asked to end (looked at every third of a second)"; fi
	elif [ -n "$s" ]; then fail "vm: hears that the host quit ($what)" "still in after $QS_LISTEN s: $(cut -c1-120 <<<"$s")"
	else
		n=$(vmssh "if (Get-Process $GAME_EXE -ErrorAction SilentlyContinue) { 'up' } else { 'gone' }")
		if [ "$n" = gone ]; then fail "vm: hears that the host quit ($what)" "the VM gives no answer: its game is gone"
		else rig_fault state "vm: hears that the host quit ($what)" "the VM gives no answer (its game's process: ${n:-ssh gives none either})"; fi
	fi
	sleep "$QS_STAYS"
	said=$(tail -n +$((vline + 1)) "$(log_delta_file vm)")
	if [ -z "$said" ]; then rig_fault state "vm: its log says the host closed the connection ($what)" "no new line read"
	else
		expect_ge "vm: its log says the host closed the connection ($what)" "$(grep -c 'host closed the connection' <<<"$said")" 1
		expect_eq "vm: it does not try to get back in ($what)" "$(grep -cE 'Session: (trying to get back in|another try)' <<<"$said")" 0
	fi
	s=$(dc vm 'session status')
	if [ -z "$s" ]; then rig_fault state "vm: it is out of any session ($what)" "the VM gives no answer"
	else expect_eq "vm: it is out of any session ($what)" "$(field role "$s")" none; fi

	# the host's side
	qs_ended_well host "$what" "$end" "$c"
	skse=$(qs_skse)
	if [ "$end" = runs ]; then rig_fault state "host: SKSE wrote of no crash ($what)" "not judged: its process still runs"
	elif ! grep -q 'minidumps enabled' <<<"$skse"; then rig_fault state "host: SKSE wrote of no crash ($what)" "its log was not read"
	elif grep -q 'has crashed' <<<"$skse"; then fail "host: SKSE wrote of no crash ($what)" "$(grep -m1 'has crashed' <<<"$skse" | cut -c1-80)"
	else pass "host: SKSE wrote of no crash ($what)" "its minidumps were on"; fi
	expect_eq "host: its log says it ended the session as it quit ($what)" "$h1" $((h0 + 1))
	expect_eq "host: ... and its goodbyes were not cut short ($what)" "$(log_count host 'Session: ended, the game quits .*not waited for')" 0
}

# qs_vm: the friend's own quit, out of any session
qs_vm() {
	local what="console quit, after the session has ended" f="$A_OUT/quitsteam-vm.txt" r
	section "quitsteam: the VM's own $what"
	dc vm 'session leave' >/dev/null
	[ "$(field role "$(dc vm 'session status')")" = none ] || { rig_setup state "vm: it is out of any session before its own quit" "$(dc vm 'session status' | cut -c1-120)"; return 1; }
	_crash_list vm > "$A_OUT/quitsteam-vm-crashes" || { rig_setup state "vm: its crash logs are listed before its own quit" "no answer"; return 1; }
	qs_hold vm "$f" || { rig_setup state "vm: its process is held, for its exit code" "$(cat "$f")"; return 1; }
	r=$(qs_quit vm qqq "$QS_PID") || { rig_setup input "vm: its game is asked to end ($what)" "$r"; return 1; }
	wait_until "$QS_ENDS" _qs_ended "$f"
	sleep 3
	qs_ended_well vm "$what" "$(qs_end vm "$f")" "$A_OUT/quitsteam-vm-crashes"
}

step_quitsteam() {
	local w r
	section "quitsteam: the host quits its game while its friend is in through Steam"
	qs_ini_on || { quitsteam_restore; rig_setup state "host: SKSE's minidumps can be turned on" "SKSE.ini was not written, has a [Debug] part of its own, or an earlier run's is still to be put back"; return; }
	for w in host vm; do
		r=$(qs_racemenu $w)
		if [ "$r" = yes ]; then pass "$w: RaceMenu's plugin is in its game" ""
		else warn "$w: RaceMenu's plugin is in its game" "${r:-no answer}: the quit is judged without it"; fi
	done
	qs_go qqq "console quit" && qs_go window "closing its window"
	qs_vm
	quitsteam_restore
	game_again vm "the end of the run" && game_again host "the end of the run"
}

# --- self-test: both games faked ---------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE; SKYRIMCOOP_STAGE=$(mktemp -d)
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"; . "$RIG/crashlib.sh"
	QS_KEEP="$STAGE/quitsteam-ini"   # run by itself, this file was read before env.sh named STAGE
	bad=0; d=$(mktemp -d)
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	# the real hold, on a process of our own
	if command -v powershell >/dev/null; then
		powershell -NoProfile -Command "\$PID; Start-Sleep 6; exit 7" 2>/dev/null | sed -u 's/\r$//' > "$d/dummy" &
		for n in $(seq 1 60); do [ -s "$d/dummy" ] && break; command sleep 0.1; done
		qs_wait host "$d/hold" "$(cat "$d/dummy")" & job=$!
		for n in $(seq 1 45); do _qs_on "$d/hold" && break; command sleep 0.1; done
		t "the hold: says it is on while the process still runs" "$(cat "$d/hold")" on
		wait $job; t "the hold: ... and its exit code after" "$(sed -n 's/^exit=//p' "$d/hold")" 7
		qs_wait host "$d/hold" 999999999; t "the hold: no such process is not on" "$(cat "$d/hold")" none
	else echo "ok   (the hold: no PowerShell here, not tried)"; fi

	sleep() { :; }; lock_keepalive() { :; }; wait_until() { local n; shift; for n in 1 2 3 4 5; do "$@" && return 0; command sleep 0.05; done; return 1; }
	HOST_GAME=$d/game; HOST_SKSE=$d/skse; ini=$HOST_GAME/$QS_INI; mkdir -p "$(dirname "$ini")" "$HOST_SKSE"
	game_again() {
		echo "$1" >> "$d/starts"; [ "$1" = host ] || return 0
		rm -f "$d/gone"
		{ echo "SKSE64 runtime"; [ -s "$ini" ] && grep -q 'WriteMinidumps=1' "$ini" && [ -z "$NODUMP" ] && echo "minidumps enabled"; true; } > "$HOST_SKSE/skse64.log"
	}
	session_up() { echo in > "$d/vm"; }; placed() { :; }; qs_up() { echo "$UP"; }
	in_world() { [ -z "$CUT" ] || _rig_stop cut "the self-test stops the run here"; }   # called in the step's own shell, SKSE.ini changed
	log_delta_file() { echo "$d/$1.log"; }; log_count() { grep -cE -- "$2" "$d/$1.log"; }
	qs_now() { local n; n=$(cat "$d/ms"); echo $((n + STEP)) > "$d/ms"; echo "$n"; }
	qs_pid() { echo 4711; }; qs_racemenu() { echo "$RM"; }; vmssh() { echo "$VMPS"; }
	_crash_list() { [ "$1" = vm ] && [ -n "$NOLIST" ] && return 1; cat "$d/crashes-$1"; }
	qs_wait() {
		local n code=$CODE; [ "$1" = vm ] && code=$VMCODE
		echo on > "$2"; for n in $(seq 1 40); do [ -e "$d/gone" ] && break; command sleep 0.05; done
		[ "$code" = runs ] || [ "$code" = lost ] || echo "exit=$code" >> "$2"
	}
	dc() {
		case "$1 $2" in
		"vm session status") if [ "$(cat "$d/vm")" = in ]; then [ -z "$MUTE" ] && echo "role=friend welcomed=1"; else echo "role=none welcomed=0"; fi ;;
		"vm session leave") echo out > "$d/vm" ;;
		"host console qqq") if [ -n "$REFUSE" ]; then echo "error: no"; else ends; fi ;;
		"vm console qqq") [ -n "$VMCRASH" ] && echo crash-2026-12-22-02-00-00.log >> "$d/crashes-vm"; : > "$d/gone" ;;
		*) echo ok ;;
		esac
	}
	ends() {   # the host's game ends, as the case has it
		[ -n "$DULL" ] && return
		[ -n "$CRASH" ] && echo "Skyrim has crashed. A minidump" >> "$HOST_SKSE/skse64.log"
		[ -n "$LOGGED" ] && echo "crash-2026-12-22-01-00-0$(wc -l < "$d/crashes-host" | tr -d ' ').log" >> "$d/crashes-host"
		[ -n "$SILENT" ] || echo "[x] Session: ended, the game quits$LONG" >> "$d/host.log"
		[ -z "$DEAF" ] || echo "[x] some other line" >> "$d/vm.log"
		[ -n "$DEAF$MUTE" ] || { echo out > "$d/vm"; echo "[x] SteamClient: host closed the connection" >> "$d/vm.log"; }
		[ -n "$TRIES" ] && echo "[x] Session: trying to get back in every 5 s, for 5 min" >> "$d/vm.log"
		: > "$d/gone"
	}
	eval "real_$(declare -f qs_quit)"
	qs_quit() { [ "$1 $2" = "host window" ] && { ends; return 0; }; real_qs_quit "$@"; }
	a_on_stop() { [ -n "$NOBACK" ] || quitsteam_restore; }
	A_RESULTS=$d/results.tsv   # for the restore and the heal called outside a run
	run() {   # run <settings...>: one run with them
		NODUMP="" CODE=0 CRASH="" SILENT="" LONG="" DEAF="" TRIES="" CUT="" STEP=400 MUTE="" REFUSE="" DULL="" LOGGED="" VMCODE=0 VMCRASH="" NOLIST="" RM=yes VMPS=up NOBACK="" UP=gone
		local "$@"
		rm -f "$d/starts" "$d/gone"; echo 1000 > "$d/ms"; echo in > "$d/vm"
		echo "[x] old" > "$d/host.log"; echo "[x] old" > "$d/vm.log"; echo crash-2026-12-01-00-00-00.log | tee "$d/crashes-host" > "$d/crashes-vm"
		A_OUT=$d/run-$RANDOM; mkdir -p "$A_OUT"; a_init "qs" >/dev/null; step_quitsteam 2>&1
	}
	c() { grep -cE "$1" <<<"$o"; }
	there() { [ -e "$ini" ] && echo there || echo none; }
	marked() { [ -e "$QS_KEEP/marker" ] && echo open || echo closed; }
	B='^(FAIL|RIG|RIGFAULT|WARN)'
	rm -f "$ini"; o=$(run); t "a good run passes, both goes and the VM's own quit" "$(c "$B") $(c '^PASS vm: hears that') $(c '^PASS (host|vm): its process ended') $(c '^PASS (host|vm): no new crash log') $(tr '\n' ' ' < "$d/starts")" "0 2 3 3 host host vm host "
	t "... the names say which quit" "$(c '^PASS vm: hears that the host quit \(console quit\)') $(c '^PASS vm: its process .*after the session has ended')" "1 1"
	t "... SKSE.ini taken away again" "$(there) $(marked) $(c '^PASS host: SKSE.ini is as before')" "none closed 1"
	printf '[Other]\r\na=1\r\n' > "$ini"; was=$(_qs_md5 "$ini"); o=$(run); t "SKSE.ini back as it was, byte for byte" "$([ "$(_qs_md5 "$ini")" = "$was" ] && echo same) $(marked) $(c "$B")" "same closed 0"
	: > "$ini"; o=$(run); t "an empty SKSE.ini is back, empty" "$(there) $(wc -c < "$ini" | tr -d ' ') $(marked) $(c "$B")" "there 0 closed 0"
	printf '[Debug]\r\nx=1\r\n' > "$ini"; was=$(_qs_md5 "$ini"); o=$(run); t "a [Debug] part of somebody's own: not run, left alone" "$([ "$(_qs_md5 "$ini")" = "$was" ] && echo same) $(c '^RIGFAULT') $(c '^PASS')" "same 1 0"
	rm -f "$ini"
	o=$(run STEP=5000); t "heard only by the time-out fails" "$(c '^FAIL vm: hears that .*time-out')" 2
	o=$(run DEAF=1); t "never heard fails" "$(c '^FAIL vm: hears that .*still in') $(c '^FAIL vm: it is out') $(c '^RIG')" "2 2 0"
	o=$(run MUTE=1); t "a VM that gives no answer is the rig's" "$(c '^RIG +vm: hears that .*no answer') $(c '^(PASS|FAIL) vm: hears')" "2 0"
	o=$(run MUTE=1 VMPS=gone); t "... but one whose game is gone fails" "$(c '^FAIL vm: hears that .*is gone')" 2
	o=$(run REFUSE=1); t "a quit refused is a set-up fault" "$(c '^RIGFAULT host: its game is asked to end') $(c '^(PASS|FAIL) vm: hears')" "1 0"
	o=$(run DULL=1 CODE=runs UP=up); t "a quit not taken is a set-up fault" "$(c '^RIGFAULT host: its game is asked to end .*did not take it') $(c '^(PASS|FAIL) vm: hears')" "1 0"
	o=$(run CODE=runs UP=up); t "a host that never ends fails, and no crash is judged" "$(c '^FAIL host: its process ended') $(c '^PASS host: (no new crash|SKSE wrote)')" "2 0"
	o=$(run TRIES=1); t "a friend that tries again fails" "$(c '^FAIL vm: it does not try')" 2
	o=$(run CRASH=1); t "a crash SKSE wrote of fails, with exit code 0 too" "$(c '^FAIL host: SKSE wrote of no crash') $(c '^FAIL')" "2 2"
	o=$(run LOGGED=1); t "a new crash log fails, with SKSE silent and exit code 0" "$(c '^FAIL host: no new crash log') $(c '^FAIL')" "2 2"
	o=$(run CODE=-1073741819); t "another exit code fails" "$(c '^FAIL host: its process ended')" 2
	o=$(run SILENT=1); t "a host that said nothing of its end fails" "$(c '^FAIL host: its log says it ended')" 2
	o=$(run "LONG= (its goodbyes took too long: not waited for)"); t "goodbyes cut short fail" "$(c '^FAIL host: ... and its goodbyes')" 2
	o=$(run NODUMP=1); t "minidumps not on: not judged" "$(c '^FAIL') $(c '^RIGFAULT') $(c '^PASS host: SKSE wrote')" "0 1 0"
	o=$(run VMCODE=5); t "the VM's own quit: another exit code fails" "$(c '^FAIL vm: its process ended') $(c '^FAIL')" "1 1"
	o=$(run VMCODE=lost); t "the VM's own quit: a lost hold is the rig's, not a failure" "$(c '^RIG +vm: its process ended .*not read') $(c '^FAIL')" "1 0"
	o=$(run VMCODE=lost UP=up); t "... but a process that is still there fails" "$(c '^FAIL vm: its process ended .*still runs') $(c '^PASS vm: no new crash')" "1 0"
	o=$(run VMCRASH=1); t "the VM's own quit: a new crash log fails" "$(c '^FAIL vm: no new crash log') $(c '^FAIL')" "1 1"
	o=$(run NOLIST=1); t "the VM's own quit: crash logs not listed is the rig's" "$(c '^RIGFAULT vm: its crash logs are listed') $(c '^PASS vm: no new')" "1 0"
	o=$(run RM=no); t "RaceMenu not there is a warning" "$(c '^WARN (host|vm): RaceMenu') $(c '^FAIL')" "2 0"
	o=$(run CUT=1); t "a run stopped inside it puts SKSE.ini back" "$(c '^STOP') $(c '^PASS host: SKSE.ini is as before') $(there) $(marked) $(c '^PASS vm: hears') $(tr '\n' ' ' < "$d/starts")" "1 1 none closed 0 host "
	printf '[Other]\r\na=1\r\n' > "$ini"; was=$(_qs_md5 "$ini")
	o=$(run CUT=1 NOBACK=1); t "a run killed inside it leaves it changed, and says so by its marker" "$([ "$(_qs_md5 "$ini")" = "$was" ] && echo same || echo changed) $(marked)" "changed open"
	o=$(run); t "... a step after that copies nothing over" "$([ "$(_qs_md5 "$QS_KEEP/kept" 2>/dev/null)" = "$was" ] || [ "$(_qs_md5 "$ini")" = "$was" ] && echo kept)" kept
	printf '[Debug]\r\nWriteMinidumps=1\r\n' > "$d/x"; rm -rf "$QS_KEEP"; printf '[Other]\r\na=1\r\n' > "$ini"; o=$(run CUT=1 NOBACK=1)
	o=$(quitsteam_heal); t "... the next run's set-up heals it" "$([ "$(_qs_md5 "$ini")" = "$was" ] && echo same) $(marked) $(c '^HEAL')" "same closed 1"
	o=$(run CUT=1 NOBACK=1); echo "mine=1" >> "$ini"; was=$(_qs_md5 "$ini"); o=$(quitsteam_restore); t "a file changed by somebody since is left alone" "$([ "$(_qs_md5 "$ini")" = "$was" ] && echo same) $(marked) $(c '^FAIL')" "same open 1"
	t "a step, last before final, run only when named" "$(case "$STEPS" in *" quitsteam final") echo yes;; esac) $(case " $OPTIN_STEPS " in *" quitsteam "*) echo yes;; esac) $([ -n "${STEP_INFO[quitsteam]:-}" ] && echo yes) $(grep -c '^	quitsteam_heal' "$RIG/smoke.sh")" "yes yes yes 1"
	[ $bad -eq 0 ] && echo "quitsteam.sh selftest: all ok" || echo "quitsteam.sh selftest: FAILED"
	rm -rf "$d" "$SKYRIMCOOP_STAGE"; exit $bad
fi
