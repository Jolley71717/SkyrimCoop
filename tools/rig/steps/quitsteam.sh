#!/bin/bash
# steps/quitsteam.sh: the rig step `quitsteam` (docs/DESIGN.md, "Leaving the game"), sourced by steps.sh. The host quits
# its game while it hosts through Steam: its friend is told at once, stays out, and the host's game ends without a crash.
#
#   smoke.sh --only preflight,world,join,quitsteam,final
#   bash tools/rig/steps/quitsteam.sh selftest     its checks with both games faked
#
# Two goes, each with a host's game started afresh and the VM's game joined through Steam, both players drawn:
#   qqq      the console's quit: it sets the same quit flag as the pause menu's Quit and leads to the same shutdown
#   window   the host's window is asked to close, as its X does
# SKSE writes of a crash only with its minidumps on, so the host's Data\SKSE\SKSE.ini has WriteMinidumps=1 for the step;
# the file is put back (or taken away, if there was none) at its end, or by smoke.sh's restore (quitsteam_restore) when the
# run was stopped inside it. The host's game is up again at the end. No save is loaded or made. Run last before final.

QS_HEARD=${QS_HEARD:-8}     # s within which the friend must have heard: the time-out it would else wait for is 20
QS_STAYS=${QS_STAYS:-12}    # s watched after: two tries' time
QS_ENDS=${QS_ENDS:-40}      # s for the host's process to end
QS_INI="Data/SKSE/SKSE.ini"

# qs_ini_on: minidumps on for the next start of the host's game; what was there kept in $A_OUT, the marker first
qs_ini_on() {
	local f="$HOST_GAME/$QS_INI" k="$A_OUT/quitsteam-ini"
	rm -f "$k.kept"
	if [ -e "$f" ]; then
		cp -p "$f" "$k.kept" && [ "$(md5sum < "$f")" = "$(md5sum < "$k.kept")" ] || return 1
		echo kept > "$k"
		grep -qiE '^[[:space:]]*WriteMinidumps[[:space:]]*=[[:space:]]*1' "$f" && return 0
		grep -qiE '^[[:space:]]*\[Debug\]' "$f" && { rm -f "$k"; return 1; }   # somebody's own: not mixed with ours
		printf '\r\n[Debug]\r\nWriteMinidumps=1\r\n' >> "$f"
	else
		echo none > "$k"
		printf '[Debug]\r\nWriteMinidumps=1\r\n' > "$f"
	fi
	grep -q 'WriteMinidumps=1' "$f"
}
# quitsteam_restore <run folder>: the host's SKSE.ini as before the step. Nothing to do when the step put it back.
quitsteam_restore() {
	local k="$1/quitsteam-ini" f="$HOST_GAME/$QS_INI" ok=""
	[ -s "$k" ] || return 0
	if [ "$(cat "$k")" = none ]; then rm -f "$f"; [ ! -e "$f" ] && ok=1
	elif [ -s "$k.kept" ]; then cp -p "$k.kept" "$f"; [ "$(md5sum < "$f")" = "$(md5sum < "$k.kept")" ] && ok=1; fi
	if [ -n "$ok" ]; then rm -f "$k"; pass "host: SKSE.ini is as before the quit step" "$([ -e "$f" ] && echo "compared by its hash" || echo "there was none")"
	else fail "host: SKSE.ini is as before the quit step" "NOT put back; the copy: $k.kept"; fi
}

# qs_wait <file>: in the background: holds the host's process and writes "on", then "exit=<code> ms=<how long it took>"
# from the time it was held (Windows tells a process' exit code only to one that held it)
qs_wait() {
	powershell -NoProfile -Command "\$p = Get-Process '$GAME_EXE' | Select-Object -First 1; [void]\$p.Handle; 'on'; if (\$p.WaitForExit($((QS_ENDS + 20)) * 1000)) { 'exit=' + \$p.ExitCode } else { 'still runs' }" 2>/dev/null | tr -d '\r' > "$1"
}
# qs_quit <qqq|window>: the host's game asked to end
qs_quit() {
	if [ "$1" = qqq ]; then dc host 'console qqq' >/dev/null 2>&1
	else powershell -NoProfile -Command "(Get-Process '$GAME_EXE' | Select-Object -First 1).CloseMainWindow()" 2>/dev/null | tr -d '\r' | grep -q True; fi
}
qs_skse() { cat "$HOST_SKSE/skse64.log" 2>/dev/null; }
qs_now() { date +%s%3N; }
_qs_on() { grep -q '^on' "$1" 2>/dev/null; }
_qs_ended() { grep -qE '^exit=|^still' "$1" 2>/dev/null; }

# qs_go <qqq|window> <what a check calls it>
qs_go() {
	local how=$1 what=$2 f="$A_OUT/quitsteam-$1.txt" r t0 t1="" i vline n0 h0 h1 s said skse waiter
	section "quitsteam: the host quits by $what while it hosts through Steam"
	game_again host "its quit by $what" || return 1
	qs_skse | grep -q 'minidumps enabled' || { rig_setup state "host: SKSE's minidumps are on" "skse64.log does not say so: a crash at the quit would not be told"; return 1; }
	r=$(session_up) || { rig_setup state "both in one session through Steam before the quit" "$r"; return 1; }
	for r in host vm; do
		wait_until 30 placed $r || { rig_setup state "$r: its friend is drawn before the quit" "$(dc $r standins | cut -c1-120)"; return 1; }
	done
	in_world host || { rig_setup state "host: no box or menu over its world before the quit" "$(dc host where | cut -c1-160)"; return 1; }
	sleep 5
	vline=$(grep -c "" "$(log_delta_file vm)"); h0=$(log_count host 'Session: ended, the game quits')
	[ "${vline:-0}" -gt 0 ] && [ -n "$h0" ] || { rig_setup state "both logs are read before the quit" "vm $vline line(s), host '$h0'"; return 1; }
	: > "$f"; qs_wait "$f" & waiter=$!
	wait_until 15 _qs_on "$f" || { rig_setup state "host: its process is held, for its exit code" "$(cat "$f")"; return 1; }

	t0=$(qs_now)
	qs_quit "$how" || { rig_setup input "host: its game is asked to end by $what" "it did not take it"; return 1; }
	for ((i = 0; i < 60; i++)); do   # 30 s at most: past the time-out
		[ "$(field welcomed "$(dc vm 'session status')")" = 0 ] && { t1=$(qs_now); break; }
		sleep 0.3
	done
	wait_until "$QS_ENDS" _qs_ended "$f"; wait "$waiter" 2>/dev/null

	# the friend's side
	if [ -z "$t1" ]; then fail "vm: hears that the host quit by $what" "still in after 30 s: $(dc vm 'session status' | cut -c1-120)"
	elif [ $((t1 - t0)) -gt $((QS_HEARD * 1000)) ]; then fail "vm: hears that the host quit by $what" "only after $((t1 - t0)) ms: that is the time-out, no goodbye came"
	else pass "vm: hears that the host quit by $what" "$((t1 - t0)) ms after it was asked to end (looked at every third of a second)"; fi
	sleep "$QS_STAYS"
	said=$(tail -n +$((vline + 1)) "$(log_delta_file vm)")
	if [ -z "$said" ]; then fail "vm: its log says the host closed the session" "no new line read"
	else
		expect_ge "vm: its log says the host closed the connection" "$(grep -c 'host closed the connection' <<<"$said")" 1
		n0=$(grep -cE 'Session: (trying to get back in|another try)' <<<"$said")
		expect_eq "vm: it does not try to get back in" "$n0" 0
	fi
	s=$(dc vm 'session status')
	expect_eq "vm: it is out of any session" "$(field role "$s")" none
	# the host's side
	expect_eq "host: its process ended with exit code 0" "$(sed -n 's/^exit=//p' "$f")" 0
	skse=$(qs_skse)
	if ! grep -q 'minidumps enabled' <<<"$skse"; then fail "host: SKSE wrote of no crash" "its log was not read"
	elif grep -q 'has crashed' <<<"$skse"; then fail "host: SKSE wrote of no crash" "$(grep -m1 'has crashed' <<<"$skse" | cut -c1-80)"
	else pass "host: SKSE wrote of no crash" "its minidumps were on"; fi
	h1=$(log_count host 'Session: ended, the game quits')
	expect_eq "host: its log says it ended the session as it quit" "$h1" $((h0 + 1))
	expect_eq "host: ... and its goodbyes were not cut short" "$(log_count host 'Session: ended, the game quits .*not waited for')" 0
}

step_quitsteam() {
	section "quitsteam: the host quits its game while its friend is in through Steam"
	qs_ini_on || { quitsteam_restore "$A_OUT"; rig_setup state "host: SKSE's minidumps can be turned on" "SKSE.ini was not written, or has a [Debug] part of its own"; return; }
	echo "     RaceMenu's plugin in the host's game: $([ -e "$HOST_GAME/Data/SKSE/Plugins/skee64.dll" ] && echo yes || echo no)"
	qs_go qqq "the console's quit" && qs_go window "closing its window"
	dc vm 'session leave' >/dev/null
	quitsteam_restore "$A_OUT"
	game_again host "the end of the run"
}

# --- self-test: both games faked ---------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d)
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }; wait_until() { local n; shift; for n in 1 2 3; do "$@" && return 0; command sleep 0.05; done; return 1; }
	HOST_GAME=$d/game; HOST_SKSE=$d/skse; ini=$HOST_GAME/$QS_INI; mkdir -p "$(dirname "$ini")" "$HOST_SKSE"
	game_again() { echo "started" >> "$d/starts"; { echo "SKSE64 runtime"; [ -s "$ini" ] && grep -q 'WriteMinidumps=1' "$ini" && [ -z "$NODUMP" ] && echo "minidumps enabled"; } > "$HOST_SKSE/skse64.log"; echo in > "$d/vm"; }
	session_up() { echo in > "$d/vm"; }; placed() { :; }; in_world() { :; }
	log_delta_file() { echo "$d/$1.log"; }; log_count() { grep -cE -- "$2" "$d/$1.log"; }
	qs_now() { local n; n=$(cat "$d/ms"); echo $((n + STEP)) > "$d/ms"; echo "$n"; }
	qs_wait() { echo on > "$1"; for n in 1 2 3 4 5 6 7 8 9 10; do [ -e "$d/gone" ] && break; command sleep 0.05; done; echo "exit=$CODE" >> "$1"; }
	dc() { case "$1 $2" in "vm session status") if [ "$(cat "$d/vm")" = in ]; then echo "role=friend welcomed=1"; else echo "role=none welcomed=0"; fi ;; *) echo ok ;; esac; }
	qs_quit() {
		[ -n "$CUT" ] && _rig_stop cut "the self-test stops the run here"
		[ -n "$CRASH" ] && echo "Skyrim has crashed. A minidump" >> "$HOST_SKSE/skse64.log"
		[ -n "$SILENT" ] || echo "[x] Session: ended, the game quits$LONG" >> "$d/host.log"
		[ -n "$DEAF" ] || { echo out > "$d/vm"; echo "[x] SteamClient: host closed the connection" >> "$d/vm.log"; }
		[ -n "$TRIES" ] && echo "[x] Session: trying to get back in every 5 s, for 5 min" >> "$d/vm.log"
		: > "$d/gone"
	}
	a_on_stop() { quitsteam_restore "$A_OUT"; }
	run() { rm -f "$d/starts" "$d/gone"; echo 1000 > "$d/ms"; echo "[x] old" > "$d/host.log"; echo "[x] old" > "$d/vm.log"; A_OUT=$d/run-$1; mkdir -p "$A_OUT"; a_init "qs$1" >/dev/null; step_quitsteam 2>&1; }
	c() { grep -cE "$1" <<<"$o"; }
	NODUMP="" CODE=0 CRASH="" SILENT="" LONG="" DEAF="" TRIES="" CUT="" STEP=400
	rm -f "$ini"; o=$(run 1); t "quitsteam: a good run passes, both goes" "$(c '^(FAIL|RIG|RIGFAULT|WARN)') $(c '^PASS vm: hears that') $(c '^PASS host: its process ended') $(wc -l < "$d/starts" | tr -d ' ')" "0 2 2 3"
	t "quitsteam: ... SKSE.ini taken away again" "$([ -e "$ini" ] && echo there || echo none) $(c '^PASS host: SKSE.ini is as before')" "none 1"
	printf '[Other]\r\na=1\r\n' > "$ini"; was=$(md5sum < "$ini"); o=$(run 2); t "quitsteam: ... or as it was, byte for byte" "$([ "$(md5sum < "$ini")" = "$was" ] && echo same) $(c '^FAIL')" "same 0"
	printf '[Debug]\r\nx=1\r\n' > "$ini"; was=$(md5sum < "$ini"); o=$(run 3); t "quitsteam: a [Debug] part of somebody's own: not run, left alone" "$([ "$(md5sum < "$ini")" = "$was" ] && echo same) $(c '^RIGFAULT') $(c '^PASS vm')" "same 1 0"
	rm -f "$ini"; STEP=21000; o=$(run 4); t "quitsteam: heard only by the time-out fails" "$(c '^FAIL vm: hears that .*time-out')" 2
	STEP=400; DEAF=1; o=$(run 5); t "quitsteam: never heard fails" "$(c '^FAIL vm: hears that .*still in') $(c '^FAIL vm: it is out')" "2 2"
	DEAF=""; TRIES=1; o=$(run 6); t "quitsteam: a friend that tries again fails" "$(c '^FAIL vm: it does not try')" 2
	TRIES=""; CRASH=1; o=$(run 7); t "quitsteam: a crash SKSE wrote of fails, with exit code 0 too" "$(c '^FAIL host: SKSE wrote of no crash')" 2
	CRASH=""; CODE=-1073741819; o=$(run 8); t "quitsteam: another exit code fails" "$(c '^FAIL host: its process ended')" 2
	CODE=0; SILENT=1; o=$(run 9); t "quitsteam: a host that said nothing of its end fails" "$(c '^FAIL host: its log says it ended')" 2
	SILENT=""; LONG=" (its goodbyes took too long: not waited for)"; o=$(run 10); t "quitsteam: goodbyes cut short fail" "$(c '^FAIL host: ... and its goodbyes')" 2
	LONG=""; NODUMP=1; o=$(run 11); t "quitsteam: minidumps not on: not judged" "$(c '^FAIL') $(c '^RIGFAULT') $(c '^PASS host: SKSE wrote')" "0 1 0"
	NODUMP=""; CUT=1; o=$(run 12); t "quitsteam: a run stopped inside it puts SKSE.ini back" "$([ -e "$ini" ] && echo there || echo none) $([ -e "$d/run-12/quitsteam-ini" ] && echo open)" "none "
	t "quitsteam is a step, last before final, run only when named" "$(case "$STEPS" in *" quitsteam final") echo yes;; esac) $(case " $OPTIN_STEPS " in *" quitsteam "*) echo yes;; esac) $([ -n "${STEP_INFO[quitsteam]:-}" ] && echo yes)" "yes yes yes"
	[ $bad -eq 0 ] && echo "quitsteam.sh selftest: all ok" || echo "quitsteam.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
