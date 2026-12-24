#!/bin/bash
# start.sh [--cell <cell>] [--host-only | --vm-only]   starts Skyrim through SKSE on both machines, unattended, and
#                                                       waits for the plugin; then makes the VM's dev channel reachable
# start.sh stop [--host-only | --vm-only]              closes Skyrim on both, any that runs (and puts Skyrim.ini back after a
#                                                       --cell start): for a person at the keyboard
# start.sh stop --ours [--host-only | --vm-only]       the same for scripts: on the host only the game start.sh started, since
#                                                       another one there is its user's own (left open, exit code 1)
#
# The host's game is started here (this shell runs on the host's desktop); the VM's through ssh and the rig's
# scheduled-task helper ($VM_RUN), since an ssh session can't show a window. Without --cell both stay at the main
# menu, which is enough for the Steam test; --cell qasmoke (Skyrim's test cell) puts each game's player there with
# coc from the main menu over the developer channel (a default character, no character creation), and the start
# passes only when each game says (`where`) its player is in that world with no box open over it (menus ... modal=0;
# a new game's one-time questions, such as Survival Mode's, are answered by the plugin on the rig: main.cpp).
# Steam must be running and signed in on both machines.
#
# Each game is told to keep its achievements from the player before anything else is done with it, and must say that it does
# (awards.sh), again once its player is in the world. When one does not, both are closed and this ends with exit code 3.
# A Skyrim that runs already is never touched: exit code 1, and nothing is started.
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"
set -u
VM_RUN=${VM_RUN:-C:/F4MP/in-vm-run.ps1}
# awards_or_close <host|vm> <when>: that game keeps its achievements from the player, or both are closed and this ends (exit 3)
awards_or_close() {
	local why; why=$(awards_fault "$1")
	if [ -z "$why" ]; then say "$1: achievements are kept from the player ($2)"; return 0; fi
	if awards_gone "$1"; then say "$1: its game does not run ($2): nothing to keep from anyone"; rc=1; return 0; fi
	if [ "$1" = host ] && [ -n "${vmpid:-}" ]; then  # the VM's may be on its way up yet: closed once its start has ended
		awards_close "$2: $why" host; wait "$vmpid"; vm_began
		awards_close "$2: $why" vm
	else awards_close "$2: $why"; fi
	exit 3
}
# launched <host|vm>: 0 when start.ps1 got as far as launching that game, which is then ours. It says "launching" right before;
# a refusal (a game that runs already) comes earlier, and what runs there is then not ours. The VM's log with no "exit" line was
# cut off with ssh: its game may have been launched (none ran as this start began)
launched() {
	local f="$STAGE/skyrim-$1-start.log"
	grep -q '^launching ' "$f" || { [ "$1" = vm ] && ! grep -q '^exit ' "$f"; }
}
# mark_or_say <host|vm>: that game written down as ours; 1, said loudly, when it can't be
mark_or_say() { awards_mark "$1" && return 0; say "$1: THE RIG'S OWN GAME MAY BE OPEN THERE, and could not be read or written down as ours: this start fails"; return 1; }
vm_began() { launched vm && mark_or_say vm; }
# mark_or_close <host|vm>: ... and then every game this start knows to be its own is closed, and it ends (exit 3)
mark_or_close() {
	mark_or_say "$1" && return 0
	awards_close "the $1's game is not known to be ours" "$1"
	if [ "$1" = host ] && [ $vmside = 1 ]; then wait "$vmpid"; vm_began; awards_close "this start failed" vm; fi
	if [ "$1" = vm ] && [ $host = 1 ]; then awards_close "this start failed" host; fi
	exit 3
}
# into_world <host|vm>: coc to the cell from the main menu, then up to 90 s for the player in the world with no modal box
into_world() {
	local who=$1 r w i
	if [ "$ENCOUNTERS" = off ]; then  # by an inn first: the game's random encounters off before a road can start one (env.sh)
		$who "console coc $ENCOUNTERS_INN" >/dev/null
		for i in $(seq 1 60); do w=$($who where); [[ $w == *" modal=0"* ]] && is_at "$ENCOUNTERS_INN" "$w" && break; sleep 1; done
		w=""; for r in $ENCOUNTER_SWITCHES; do [ "$($who "console set $r to 0")" = ran ] || w="$w $r"; done
		if [ -z "$w" ]; then say "$who: the game's random encounters switched off ($ENCOUNTER_SWITCHES)"
		else say "$who: the game's random encounters: no answer to switching off$w; the run's steps set and read them again"; fi
	fi
	r=$($who "console coc $cell")
	coc_may_run "$r" || { say "$who: coc $cell refused ('$r')"; return 1; }
	[ "$r" = ran ] || say "$who: no answer to coc $cell in the channel's 10 s: a slow load, or a game that stands still; waiting for the player there"
	for i in $(seq 1 90); do
		w=$($who where)
		if [[ $w == *" modal=0"* ]] && is_at "$cell" "$w"; then say "$who: in $cell: $w"; return 0; fi
		sleep 1; [ $((i % 30)) = 0 ] && lock_keepalive
	done
	say "$who: not in $cell with no box open after 90 s: $w"; return 1
}
# start.sh selftest: into_world with a made-up game (selftest.sh runs it): a refused coc stops at once, one whose answer timed out
# waits for the player and passes or fails by where they are
if [ "${1:-}" = selftest ]; then
	cell=Riverwood; ENCOUNTERS=off; bad=0; D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
	sleep() { :; }; lock_keepalive() { :; }; say() { echo "$*"; }
	THERE="cell=00000000 world=0000003C pos=(17225,-47204,-128) menus=HUD_Menu modal=0"
	SLOW="error: timed out waiting for the game's main thread (frame hook hooked, 427 ticks; \`ping\` answers without it)"
	fake() {  # fake <command>: COC is the answer to a coc; the player is there from the ARRIVES'th `where` on (0: never)
		case "$1" in
		"console coc $ENCOUNTERS_INN") : > "$D/inn"; echo "$COC" ;;
		"console coc"*) rm -f "$D/inn"; echo "$COC" ;;
		"console set "*) echo "$1" >> "$D/set"; echo "${SET:-ran}" ;;
		where) [ ! -e "$D/inn" ] || { [ "${INN:-1}" = 1 ] && place_where "$ENCOUNTERS_INN" || echo "not in world"; return; }
			echo x >> "$D/where"; [ "$ARRIVES" -gt 0 ] && [ "$(wc -l < "$D/where")" -ge "$ARRIVES" ] && echo "$THERE" || echo "not in world" ;;
		*) echo ran ;;
		esac
	}
	it() {  # it <what> <coc's answer> <arrives> <exit> <how many `where`s> <in what it says>
		local r out n; COC=$2; ARRIVES=$3; : > "$D/where"
		: > "$D/set"; rm -f "$D/inn"
		out=$(ENCOUNTERS=${EN:-on}; into_world fake); r=$?; n=$(wc -l < "$D/where" | tr -d ' ')
		if [ "$r $n" = "$4 $5" ] && [[ $out == *"$6"* ]]; then echo "ok   $1"; else echo "FAIL $1: exit $r after $n looks, said: $out"; bad=1; fi
	}
	it "a coc that ran, the player there" ran 3 0 3 "in Riverwood"
	it "a refused coc stops at once" "error: no such command" 1 1 0 "refused"
	it "no answer at all stops at once" "" 1 1 0 "refused"
	it "a timed-out answer, the player there later" "$SLOW" 40 0 40 "in Riverwood"
	it "a timed-out answer, the player never there" "$SLOW" 0 1 90 "not in Riverwood with no box open after 90 s"
	it "a coc that ran, the player never there" ran 0 1 90 "not in Riverwood with no box open after 90 s"
	# a round as it is run: the encounters off, by the inn, whose own first load can be the slow one
	EN=off it "encounters off: by the inn, both switches, then the cell" ran 3 0 3 "encounters switched off"
	if [ "$(tr '\n' '|' < "$D/set")" = "console set WEEnabled to 0|console set WIEventsEnabled to 0|" ]; then echo "ok   ... both were set"; else echo "FAIL ... set: $(cat "$D/set")"; bad=1; fi
	EN=off it "encounters off: the inn's load too slow for an answer" "$SLOW" 3 0 3 "in Riverwood"
	EN=off INN=0 it "encounters off: the inn never reached: the cell all the same" ran 3 0 3 "in Riverwood"
	EN=off SET=$SLOW it "encounters off: a switch that gave no answer is not said to be off" ran 3 0 3 "no answer to switching off WEEnabled WIEventsEnabled"
	[ $bad = 0 ] && echo "start.sh selftest: all ok" || echo "start.sh selftest: FAILED"
	exit $bad
fi
what=start; cell=""; host=1; vmside=1; ours=0
while [ $# -gt 0 ]; do
	case "$1" in
	stop) what=stop ;;
	--ours) ours=1 ;;
	--cell) cell=$2; shift ;;
	--host-only) vmside=0 ;;
	--vm-only) host=0 ;;
	*) sed -n '2,8p' "$0"; exit 2 ;;
	esac
	shift
done
[ -z "$cell" ] || [ -n "$(place_row "$cell")" ] || { echo "--cell $cell: no such row in tools/rig/places.sh, so nobody could tell whether a player got there: add it"; exit 2; }
# checked here as start.ps1 checks it: the cell goes into the VM's remote command line unquoted
[ -z "$cell" ] || [[ $cell =~ ^[A-Za-z0-9_]+$ ]] || { echo "--cell takes a cell's editor id (letters, digits and _ only)"; exit 2; }
rig_guard || exit 1
lock_keepalive

stopped() { if awards_gone "$1"; then say "$1: stopped"; else say "$1: ITS GAME MAY STILL RUN"; left=1; fi; }
if [ $what = stop ]; then
	# Stop-Process, as the Fallout rig's restarts do: a scripted quit through the menus would need input this PR doesn't have
	left=0
	if [ $host = 1 ] && [ $ours = 1 ]; then
		if awards_end host; then powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$RIG/start.ps1")" -RestoreIni; else left=1; fi
	elif [ $host = 1 ]; then taskkill //IM "$GAME_EXE.exe" //F >/dev/null 2>&1; taskkill //IM skse64_loader.exe //F >/dev/null 2>&1; sleep 3; powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$RIG/start.ps1")" -RestoreIni; stopped host; fi
	[ $vmside = 1 ] && { vmssh "Stop-Process -Name $GAME_EXE,skse64_loader -Force -ErrorAction SilentlyContinue; Start-Sleep 3; powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/start.ps1 -RestoreIni"; stopped vm; }
	exit $left
fi

no_fallout || exit 1
# A game that runs already is not started again, told anything or closed: it may be somebody's own. Both sides looked at first.
for w in $([ $host = 1 ] && echo host) $([ $vmside = 1 ] && echo vm); do
	r=$(awards_game $w)
	[ "$r" = none ] || { say "refusing: $([ -n "$r" ] && echo "a Skyrim runs on the $w already: left as it is" || echo "whether a Skyrim runs on the $w can't be told (no answer)"); nothing is started"; exit 1; }
done
cellarg=(); vmcell=""
# --cell is not given to start.ps1: Skyrim SE never runs Skyrim.ini's sStartingConsoleCommand (both games sat at the main
# menu). Each game is told "coc <cell>" over its developer channel once it is up (into_world, below).
rc=0
if [ $vmside = 1 ]; then
	# the VM first: it is the slower of the two, and starts while the host's game loads
	vmssh "New-Item -ItemType Directory -Force '$VM_DIR' | Out-Null" >/dev/null
	vmscp "$RIG/start.ps1" "$VM_SSH:$VM_DIR/" || { say "vm: could not copy start.ps1"; exit 1; }
	say "vm: starting"
	# The VM has a sound device (a virtual cable) and its game its sound, as a player's. VM_NO_AUDIO=1 turns it off for a
	# round (start.ps1 -NoAudio), should the game die on its audio thread as it starts; start.ps1 says when it does.
	vmaudio=""; [ "$VM_NO_AUDIO" = 1 ] && vmaudio="-NoAudio"
	vmssh "powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/start.ps1 -Game '$VM_GAME' $vmcell $vmaudio -ViaTask $VM_RUN -WaitSeconds 300; 'exit ' + \$LASTEXITCODE" > "$STAGE/skyrim-vm-start.log" &
	vmpid=$!
fi
if [ $host = 1 ]; then
	say "host: starting"
	powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$RIG/start.ps1")" -Game "$(cygpath -w "$HOST_GAME")" "${cellarg[@]}" > "$STAGE/skyrim-host-start.log" || rc=1
	cat "$STAGE/skyrim-host-start.log"
	[ $rc = 0 ] && { r=$(host ping); [ "$r" = pong ] && say "host: dev channel answers" || { say "host: dev channel gives no answer ('$r')"; rc=1; }; }
	if launched host; then mark_or_close host; awards_or_close host "as it started"; fi
fi
if [ $vmside = 1 ]; then
	wait "$vmpid"
	cat "$STAGE/skyrim-vm-start.log"
	grep -q '^exit 0' "$STAGE/skyrim-vm-start.log" || rc=1
	launched vm && mark_or_close vm
	if vm_token_fetch && tunnel; then
		r=$(vm ping); [ "$r" = pong ] && say "vm: dev channel answers (through the tunnel on $VM_TUNNEL_PORT)" || { say "vm: dev channel gives no answer ('$r')"; rc=1; }
	else
		say "vm: no dev token read, or no tunnel made"; rc=1
	fi
	if launched vm; then awards_or_close vm "as it started"; fi
fi
vmpid=""
if [ $rc = 0 ] && [ -n "$cell" ]; then
	[ $host = 1 ] && { into_world host || rc=1; }
	[ $vmside = 1 ] && { into_world vm || rc=1; }
	[ $host = 1 ] && awards_or_close host "in the world"
	[ $vmside = 1 ] && awards_or_close vm "in the world"
fi
exit $rc
