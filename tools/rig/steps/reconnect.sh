#!/bin/bash
# steps/reconnect.sh: the rig step `reconnect` (docs/DESIGN.md, "Back in after a lost connection"), sourced by steps.sh. A
# friend whose connection is lost goes back into the same session by itself, as the same player; one who left stays out.
#
#   step_reconnect                               the step (in the default run, after away)
#   bash tools/rig/steps/reconnect.sh selftest   its reading, both games faked (CI runs it)
#
# The line is cut without touching either machine's network: a game's process is held still for RECONNECT_STALL s, longer
# than the 20 s after which either side takes the other for gone. Nothing is sent and nobody says goodbye, as when a cable
# is pulled. The process that holds it lets it go again itself, and so
# does a second one when the first cannot (rc_hold). Legs:
#   host   the host's game stands still: the friend's notices, tries, and is back once the host's runs again
#   vm     the friend's game stands still: the host's lets it go, and it comes back by itself
#   left   the friend leaves: no try follows; then the VM joins again for the steps after this one

RECONNECT_STALL=${RECONNECT_STALL:-26}   # s a game is held still
RECONNECT_GUARD=${RECONNECT_GUARD:-10}   # s after which a game still held is let go by a process of its own
RECONNECT_BACK=${RECONNECT_BACK:-75}     # s within which the friend is in again, once both run
RECONNECT_LEFT=${RECONNECT_LEFT:-12}     # s watched after leaving: two tries' time

# rc_ps <who> <text>: that text run by PowerShell on that machine
rc_ps() {
	local enc; enc=$(iconv -t UTF-16LE <<<"$2" | base64 -w0)
	if [ "$1" = vm ]; then vmssh "powershell -NoProfile -EncodedCommand $enc"
	else powershell -NoProfile -EncodedCommand "$enc" 2>/dev/null | tr -d '\r'; fi
}
RC_PS="\$ErrorActionPreference = 'Stop'; \$ProgressPreference = 'SilentlyContinue'
Add-Type -Namespace Rig -Name Hold -MemberDefinition '[DllImport(\"ntdll.dll\")] public static extern int NtSuspendProcess(IntPtr p); [DllImport(\"ntdll.dll\")] public static extern int NtResumeProcess(IntPtr p);'"
# rc_free <who>: that game's process let go (nothing to it that runs). Prints freed.
rc_free() {
	rc_ps "$1" "$RC_PS
Get-Process '$GAME_EXE' | ForEach-Object { if ([Rig.Hold]::NtResumeProcess(\$_.Handle) -eq 0) { 'freed' } }"
}
# rc_hold <who> <s>: that game's process held still that long, then let go. Prints held, then resumed. Never left held:
# before it is, a process of its own is up on that machine (made by WMI, so it outlives this one, its ssh session and the
# run) that lets the same game go RECONNECT_GUARD s after its time, whatever became of the rest.
rc_hold() {
	rc_ps "$1" "$RC_PS
\$p = Get-Process '$GAME_EXE' | Select-Object -First 1; \$h = \$p.Handle
\$guard = @'
$RC_PS
\$p = Get-Process -Id PID; \$h = \$p.Handle; Start-Sleep $(($2 + RECONNECT_GUARD)); [void][Rig.Hold]::NtResumeProcess(\$h)
'@ -replace 'PID', \$p.Id
\$line = 'powershell -NoProfile -WindowStyle Hidden -EncodedCommand ' + [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes(\$guard))
\$g = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = \$line }
Start-Sleep 4
if (\$g.ReturnValue -ne 0 -or -not (Get-Process -Id \$g.ProcessId -ErrorAction SilentlyContinue)) { 'no guard'; exit 1 }
if ([Rig.Hold]::NtSuspendProcess(\$h) -ne 0) { 'not held'; exit 1 }
try { 'held'; Start-Sleep $2 } finally { if ([Rig.Hold]::NtResumeProcess(\$h) -eq 0) { 'resumed' } else { 'not resumed' } }"
}
rc_status() { field "$2" "$(dc "$1" 'session status')"; }
_rc_in() { [ "$(rc_status vm welcomed)" = 1 ] && [ "$(rc_status host serverPlayers)" = "$1" ]; }
_rc_trying() { [ "$(rc_status vm trying)" = 1 ]; }

# rc_leg <who stands still>
rc_leg() {
	local w=$1 o me n said s0 s1 i
	me=$(rc_status vm player); n=$(rc_status host serverPlayers)
	if [ "$(rc_status vm welcomed)" != 1 ] || ! is_num "$me" || ! is_num "$n"; then
		rig_fault state "$w held still: both in one session first" "vm: $(dc vm 'session status' | cut -c1-120)"; return 1; fi
	log_mark vm; log_mark host
	rc_hold "$w" "$RECONNECT_STALL" > "$A_OUT/reconnect-hold-$w.txt" &
	if [ "$w" = host ]; then
		if wait_until $((RECONNECT_STALL + 10)) _rc_trying; then pass "vm: its friend's line gone, it notices and tries again" "trying=1"
		else fail "vm: its friend's line gone, it notices and tries again" "$(dc vm 'session status' | cut -c1-160)"; fi
	fi
	wait $!
	said=$(tr '\n' ' ' < "$A_OUT/reconnect-hold-$w.txt")
	if [ "$said" != "held resumed " ]; then
		rig_fault state "$w: its game held still for $RECONNECT_STALL s" "it said '$said'; let go now: $(rc_free "$w" | tr '\n' ' ')"; return 1; fi
	# a host that stopped hosting by itself (its Steam) says nothing of the friend
	if [ "$(rc_status host role)" != host ]; then rig_fault state "host: still hosts once it runs again" "$(dc host 'session status' | cut -c1-160)"; return 1; fi
	# in again, and by a new entry: "still in" would also read welcomed=1
	for ((i = 0; i < RECONNECT_BACK; i++)); do
		_rc_in "$n" && [ "$(log_count vm 'Session: back in')" = 1 ] && break; sleep 1
	done
	expect_eq "vm: back in the session by itself, once" "$(log_count vm 'Session: back in')" 1
	expect_eq "vm: it is in the session" "$(rc_status vm welcomed)" 1
	expect_eq "vm: it is the player it was" "$(rc_status vm player)" "$me"
	expect_eq "host: as many players as before" "$(rc_status host serverPlayers)" "$n"
	for o in host vm; do
		if wait_until 40 placed "$o"; then pass "$o: its friend's stand-in is placed again" "$(dc "$o" standins | grep -o 'standin=[0-9A-F]*' | head -1)"
		else fail "$o: its friend's stand-in is placed again" "$(dc "$o" standins | cut -c1-200)"; fi
		expect_no_strays "$o: its friend stands there once" "$o"
		s0=$(rc_status "$o" received); sleep 3; s1=$(rc_status "$o" received)
		if is_num "$s0" && is_num "$s1"; then expect_ge "$o: its friend's states come again (3 s)" "$((s1 - s0))" 20 states
		else fail "$o: its friend's states come again (3 s)" "received '$s0' then '$s1'"; fi
	done
}

rc_left() {
	local i r in=0 tried=0 read=0
	log_mark vm
	if [ "$(rc_status vm welcomed)" != 1 ]; then rig_fault state "vm: in the session before it leaves" "$(dc vm 'session status' | cut -c1-120)"; return 1; fi
	dc vm 'session leave' >/dev/null
	for ((i = 0; i < RECONNECT_LEFT; i++)); do
		r=$(dc vm 'session status')
		[ -n "$(field trying "$r")" ] && read=$((read + 1))
		[ "$(field trying "$r")" = 1 ] && tried=1
		[ "$(field role "$r")" = none ] || in=1
		sleep 1
	done
	if [ "$read" -lt "$RECONNECT_LEFT" ]; then fail "vm: it left, and stays out" "read $read of $RECONNECT_LEFT times"
	elif [ "$in$tried" = 00 ]; then pass "vm: it left, and stays out" "no try in $RECONNECT_LEFT s"
	else fail "vm: it left, and stays out" "$(cut -c1-160 <<<"$r")"; fi
	expect_log_none vm "vm: no try after leaving" 'another try to get back in'
	r=$(vm_join) && wait_until 90 joined_both || rig_fault state "vm: joins again for the steps after this one" "$r"
}

step_reconnect() {
	section "reconnect: the host's game stands still for $RECONNECT_STALL s, the friend comes back by itself"
	rc_leg host || return
	section "reconnect: the friend's game stands still for $RECONNECT_STALL s, it comes back by itself"
	rc_leg vm || return
	section "reconnect: a friend who left stays out"
	rc_left
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init reconnecttest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	# wait_until looks once here, so it first lets the hold, a job of its own, come to its end
	RECONNECT_BACK=4; RECONNECT_LEFT=3; STRAYS_WAIT=0; wait_until() { wait; "${@:2}"; }; sleep() { :; }; log_mark() { : > "$d/log"; }
	log_since_mark() { echo "a line"; cat "$d/log"; }
	# The fake: s in, trying, out or left (the friend's), and how the mod behaves (MODE).
	rc_hold() {
		[ "$MODE" = unheld ] && { echo "not held"; return; }
		[ "$MODE" = cut ] && { echo held; return; }
		case $MODE in never) echo out > "$d/s" ;; deaf) ;; *) echo trying > "$d/s"; ;; esac
		: > "$d/held"; echo held; echo resumed
	}
	rc_free() { echo "freed $1" >> "$d/freed"; echo freed; }
	vm_join() { echo in > "$d/s"; }
	joined_both() { [ "$(<"$d/s")" = in ]; }
	dc() {
		local s got; s=$(<"$d/s"); got=$(<"$d/got"); echo $((got + 30)) > "$d/got"
		case "$2" in
			"session leave") echo left > "$d/s"; [ "$MODE" = clingy ] && { echo trying > "$d/s"; echo "Session: another try to get back in" >> "$d/log"; } ;;
			"session status")
				if [ "$1" = host ]; then echo "role=$([ "$MODE" = unhosted ] && echo none || echo host) welcomed=1 player=1 serverPlayers=$([ "$MODE" = twice ] && [ -e "$d/held" ] && echo 3 || echo 2) received=$got trying=0"
				elif [ "$s" = in ]; then echo "role=friend welcomed=1 player=$([ "$MODE" = other ] && [ -e "$d/held" ] && echo 3 || echo 2) received=$([ "$MODE" = quiet ] && echo 5 || echo "$got") trying=0"
				elif [ "$s" = trying ]; then
					# read twice while it tries, then it is back
					echo "role=none welcomed=0 player=0 received=0 trying=1"
					echo x >> "$d/tries"; [ "$MODE" != clingy ] && [ "$(wc -l < "$d/tries")" -ge 2 ] && { echo in > "$d/s"; echo "Session: back in" >> "$d/log"; }
				else echo "role=none welcomed=0 player=0 received=0 trying=0"; fi ;;
			strays) echo "strays=$([ "$MODE" = double ] && echo 1 || echo 0) standins=1 presetActors=1" ;;
			standins) echo "players=1 standins=1 leaving=0 | player 2 standin=FF000D05 placed=2 at=(1,2,3)" ;;
		esac
	}
	go() { MODE=$1; echo "${3:-in}" > "$d/s"; echo 0 > "$d/got"; : > "$d/log"; rm -f "$d/held" "$d/tries"; $2; }
	leg_host() { rc_leg host; }; leg_vm() { [ "$MODE" = fixed ] && echo x > "$d/tries"; rc_leg vm; }
	n() { grep -c "^$1" <<<"$o"; }
	o=$(go fixed leg_host); t "host held: back as the same player, all pass" "$(n PASS) $(n FAIL) $(n RIG)" "11 0 0"
	o=$(go fixed leg_vm); t "friend held: back as the same player, all pass" "$(n PASS) $(n FAIL) $(n RIG)" "10 0 0"
	o=$(go never leg_host); t "one that never tries fails" "$(grep -c '^FAIL vm: .*\(notices\|by itself\|in the session\)' <<<"$o")" 3
	o=$(go deaf leg_vm); t "one that was never out is no pass of coming back" "$(grep -c '^FAIL vm: back in the session by itself' <<<"$o")" 1
	o=$(go other leg_host); t "back as another player fails" "$(grep -c '^FAIL vm: it is the player it was' <<<"$o")" 1
	o=$(go twice leg_host); t "its old self still in the session fails" "$(grep -c '^FAIL host: as many players' <<<"$o")" 1
	o=$(go double leg_host); t "a stand-in left standing fails" "$(grep -c '^FAIL .*stands there once' <<<"$o")" 2
	o=$(go quiet leg_host); t "no states after it fails" "$(grep -c "^FAIL vm: its friend's states" <<<"$o")" 1
	o=$(go unheld leg_vm); t "a game not held is the rig's" "$(n RIG) $(n PASS) $(n FAIL)" "1 0 0"
	rm -f "$d/freed"; o=$(go cut leg_vm); t "one whose holder was killed is let go again, and is the rig's" "$(n RIG) $(n PASS) $(cat "$d/freed" 2>/dev/null)" "1 0 freed vm"
	o=$(go unhosted leg_vm); t "a host that hosts no more is the rig's" "$(n RIG) $(n FAIL)" "1 0"
	o=$(go fixed leg_host out); t "not in a session at first is the rig's" "$(n RIG) $(n PASS) $(n FAIL)" "1 0 0"
	o=$(go fixed rc_left); t "left: stays out, and is in again after" "$(n PASS) $(n FAIL) $(n RIG) $(<"$d/s")" "2 0 0 in"
	o=$(go clingy rc_left); t "left: one that tries again fails" "$(n FAIL)" 2
	o=$(go fixed rc_left out); t "left: not in at first is the rig's, no pass" "$(n RIG) $(n PASS)" "1 0"
	[ $bad -eq 0 ] && echo "reconnect.sh selftest: all ok"
	rm -rf "$d"; exit $bad
fi
