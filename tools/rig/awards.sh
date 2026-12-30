#!/bin/bash
# awards.sh: no test may give either player an achievement: one stays with the Steam account for good. Sourced by env.sh.
#
# `keeps awards off` (src/game/Keeps.cpp) shuts the game's one way to Steam's achievements until that game closes, and
# answers `awards=off asked=1 exit=1` when it is shut now. Only that answer counts. It is asked
#   - by start.sh, of each game as soon as its developer channel answers, at the main menu, before anyone is put in a world,
#     and once more when they are in it;
#   - by smoke.sh, of both games before the first step, before and after every step, and after each load a step makes;
#   - by lobbytest.sh and soak.sh, of both games before they begin (soak.sh: as it runs and at its end too).
# A game that does not say so is closed, both are, and the run stops: a build with no such command (0.3.x) is not run here.
#
# Only a game that start.sh started is asked or closed: it writes down which one (its process id and start time, in
# $STAGE/skyrim-started-<who>). Any other Skyrim is somebody's own, with progress not saved: a run that finds one stops and
# leaves it as it is.
#
#     awards_game host|vm       the game that runs there ("<process id> <start time>"), none, or '' when that can't be told
#     awards_mark host|vm       that game is one the rig started (start.sh alone says so); 1 when it can't be read or written down
#     awards_end host|vm        closes the game there if the rig started it, and looks: 1 when one may still run, said loudly
#     awards_foreign [host|vm]  why the rig may not touch what runs there (a game it did not start, or no answer), else ''
#     awards_fault host|vm      '' when that game keeps its achievements from the player, else why not
#     awards_close "<why>" [host|vm]    closes both, or that one, and looks: 1 when one may still run, and says which
#     awards_check "<when>" [host|vm]   both games asked, or that one; 1, and both closed, when one that runs does not keep
#                               them (AWARDS_WHY; in the file $AWARDS_NOTE too, before anything is closed)
#     awards.sh selftest        no game
AWARDS_WAIT=${AWARDS_WAIT:-60}  # seconds a game busy with a load has to answer
AWARDS_WHY=""
declare -A AWARDS_SEEN=()       # the VM's game last seen to be ours, so that a run looks over ssh once and not at every step
declare -A AWARDS_OWN=()        # in start.sh: the game it has just started, should writing that down fail
_awards_ps() { if [ "$1" = host ]; then powershell -NoProfile -Command "$2" 2>/dev/null | tr -d '\r'; else vmssh "$2"; fi; }
awards_game() {
	local r; r=$(_awards_ps "$1" "\$p = @(Get-Process $GAME_EXE -ErrorAction SilentlyContinue); if (\$p.Count) { \"\$(\$p[0].Id) \$(\$p[0].StartTime.Ticks)\" } else { 'none' }" | tail -1)
	[[ $r =~ ^(none|[0-9]+\ [0-9]+)$ ]] && echo "$r"
	return 0
}
awards_gone() { [ "$(awards_game "$1")" = none ]; }
awards_mark() {
	local g i f="$STAGE/skyrim-started-$1"
	for i in 1 2 3 4 5; do g=$(awards_game "$1"); [ -n "$g" ] && break; sleep 3; done
	[ "$g" != none ] || return 0
	[ -n "$g" ] || return 1
	AWARDS_OWN[$1]=$g
	{ printf '%s\n%s\n' "$g" "${SKYRIMCOOP_RIG_OWNER:-}" > "$f"; } 2>/dev/null
	[ "$(cat "$f" 2>/dev/null)" = "$(printf '%s\n%s' "$g" "${SKYRIMCOOP_RIG_OWNER:-}")" ]
}
# _awards_started <host|vm> [2]: the game written down as started there, or (2) the run that started it
_awards_started() {
	if [ -n "${AWARDS_OWN[$1]:-}" ]; then [ "${2:-1}" = 2 ] && echo "${SKYRIMCOOP_RIG_OWNER:-}" || echo "${AWARDS_OWN[$1]}"
	else sed -n "${2:-1}p" "$STAGE/skyrim-started-$1" 2>/dev/null; fi
}
awards_foreign() {
	local w g i
	for w in ${1:-host vm}; do
		for i in 1 2 3; do g=$(awards_game $w); [ -n "$g" ] && break; sleep 2; done
		case "$g" in
		none) ;;
		"") echo "whether a game runs on the $w can't be told (no answer)"; return 0 ;;
		"$(_awards_started $w)") ;;
		*) echo "a Skyrim that start.sh did not start runs on the $w: somebody's own, so it is told nothing and left open; close it by hand first"; return 0 ;;
		esac
	done
}
awards_fault() {
	local r end=$((SECONDS + AWARDS_WAIT))
	while :; do
		r=$("$1" "keeps awards off")
		[[ "$r " == "awards=off asked=1 exit=1 "* ]] && return 0
		[[ -z $r || $r == "error: timed out"* ]] && [ $SECONDS -lt $end ] && ! awards_gone "$1" || break
		sleep 2
	done
	case "$r" in
	"error: unknown command"*) echo "this build cannot keep achievements from the $1's player ($r)" ;;
	*) echo "achievements are not kept from the $1's player: 'keeps awards off' said '${r:-nothing}', not 'awards=off asked=1 exit=1'" ;;
	esac
}
# The games are closed here and not by `start.sh stop`, which a lost rig lock refuses: a run always may close what it started.
# One another run started, only with the lock.
awards_close() {
	local w left=0
	say "ACHIEVEMENTS NOT KEPT OUT: $1"
	[ "$VM_SSH" = selftest-no-vm ] && [ -z "${AWARDS_TEST:-}" ] && return 0  # a self-test's fake game: nothing real is closed
	for w in ${2:-host vm}; do awards_end $w || left=1; done
	return $left
}
awards_end() {
	local w=$1 g i
	for i in 1 2 3 4; do
		g=$(awards_game $w)
		[ "$g" = none ] && { say "$w: closed: no game runs there"; return 0; }
		if [ -n "$g" ]; then
			[ "$g" = "$(_awards_started $w)" ] || { say "$w: A SKYRIM THAT start.sh DID NOT START RUNS THERE: left open"; return 1; }
			[ "$(_awards_started $w 2)" = "${SKYRIMCOOP_RIG_OWNER:-}" ] || rig_guard >/dev/null || { say "$w: ANOTHER RUN'S GAME RUNS THERE: left open"; return 1; }
			[ $i = 4 ] && break
			_awards_ps $w "Get-Process -Id ${g% *} -ErrorAction SilentlyContinue | Where-Object { \"\$(\$_.StartTime.Ticks)\" -eq '${g#* }' } | Stop-Process -Force" >/dev/null
		fi
		sleep 3
	done
	say "$w: ITS GAME MAY STILL RUN (${g:-no answer from it}): close it by hand"; return 1
}
awards_check() {
	local w why; AWARDS_WHY=""
	for w in ${2:-host vm}; do
		why=""
		# the host's process is looked at every time: its user may have opened a game of their own since
		if [ $w = host ] || [ -z "${AWARDS_SEEN[$w]:-}" ] || [ "${AWARDS_SEEN[$w]}" != "$(_awards_started $w)" ]; then
			why=$(awards_foreign $w)
			[ -z "$why" ] || { AWARDS_WHY="$1: $why"; [ -z "${AWARDS_NOTE:-}" ] || echo "$AWARDS_WHY" > "$AWARDS_NOTE"; say "$AWARDS_WHY"; return 1; }
			awards_gone $w && continue
			AWARDS_SEEN[$w]=$(_awards_started $w)
		fi
		why=$(awards_fault $w); [ -n "$why" ] || continue
		awards_gone $w && continue  # a game that is not there gives nothing; whoever needs it says that it is gone
		AWARDS_WHY="$1: $why"; [ -z "${AWARDS_NOTE:-}" ] || echo "$AWARDS_WHY" > "$AWARDS_NOTE"
		awards_close "$AWARDS_WHY"; return 1
	done
	return 0
}

# AWARDS_SELFTEST: env.sh, which the self-test sources, sources this file again, by the same name when it was run by its full path
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ] && [ -z "${AWARDS_SELFTEST:-}" ]; then
	AWARDS_SELFTEST=1
	export VM_SSH=selftest-no-vm SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
	bad=0; d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	OK="awards=off asked=1 exit=1 stopped=0"; SLOW="error: timed out waiting for the game's main thread"
	OLD="error: unknown command 'keeps' (try help)"
	. "$here/env.sh"
	# the answers, one game faked: R its reply, GONE whether it runs
	one() { ( R=$1 GONE=${2:-0} AWARDS_WAIT=0; host() { echo "$R"; }; awards_gone() { [ "$GONE" = 1 ]; }; sleep() { :; }; [ -z "$(awards_fault host)" ] && echo kept || echo not ); }
	t "the one answer that counts" "$(one "$OK")" kept
	t "... with nothing after it" "$(one "awards=off asked=1 exit=1")" kept
	for r in "awards=on asked=0 exit=0 stopped=0" "awards=off asked=1 exit=0 stopped=0" "awards=off asked=1 exit=10" "$OLD" "$SLOW" "" "ran"; do t "not kept: '$r'" "$(one "$r")" not; done
	t "a game busy with a load is asked again" "$( (echo 0 > "$d/n"; host() { local n; n=$(($(cat "$d/n") + 1)); echo $n > "$d/n"; [ $n -ge 3 ] && echo "$OK" || echo "$SLOW"; }; awards_gone() { return 1; }; sleep() { :; }; awards_fault host; cat "$d/n") )" 3
	both() { ( H=$1 V=$2 G=$3; AWARDS_WAIT=0; awards_foreign() { :; }; host() { echo "$H"; }; vm() { echo "$V"; }; awards_gone() { [ "$1" = "$G" ]; }; awards_close() { echo closed; }; awards_check "x" && echo kept || echo stopped ) | tr '\n' ' '; }
	t "both keep them" "$(both "$OK" "$OK" none)" "kept "
	t "the host does not: closed" "$(both "$OLD" "$OK" none)" "closed stopped "
	t "the VM does not: closed" "$(both "$OK" "awards=on asked=0 exit=0" none)" "closed stopped "
	t "one game alone is asked" "$( (awards_foreign() { :; }; awards_gone() { return 1; }; host() { echo asked-host; }; vm() { echo "$OK"; }; awards_check "x" vm && echo kept) )" kept
	t "a VM that is gone is not this check's" "$(both "$OK" "" vm)" "kept "
	for w in host vm; do for r in "" "ERROR: The RPC server is unavailable." "INFO: No tasks"; do
		t "a $w that says '$r' is not one with no game" "$( (vmssh() { echo "$r"; }; powershell() { echo "$r"; }; awards_gone $w && echo gone || echo unknown) )" unknown
	done; done
	t "... only 'none' is" "$( (powershell() { printf 'none\r\n'; }; awards_gone host && echo gone) )" gone
	# whose game it is: the one start.sh wrote down, by process and start time
	t "a game whose start time can't be read can't be told" "$( (powershell() { echo "11 "; }; awards_game host) )" ""
	mark() { ( STAGE=$d/mark; rm -rf "$STAGE"; mkdir -p "$STAGE"; [ "$2" = ro ] && mkdir "$STAGE/skyrim-started-host"; echo 0 > "$d/n"; N=$1; sleep() { :; }
		powershell() { local n; n=$(($(cat "$d/n") + 1)); echo $n > "$d/n"; [ $n -lt $N ] || echo "11 22"; }; awards_mark host && echo marked || echo failed; _awards_started host ) | tr '\n' ' '; }
	t "written down at the first look" "$(mark 1)" "marked 11 22 "
	t "... at the third" "$(mark 3)" "marked 11 22 "
	t "never read: said to have failed" "$(mark 99)" "failed "
	t "not writable: failed, the game known all the same" "$(mark 1 ro)" "failed 11 22 "
	t "the host's is looked at again at every guard" "$( (STAGE=$d/swap; mkdir -p "$STAGE"; G="11 22"; powershell() { echo "$G"; }; sleep() { :; }; awards_mark host; AWARDS_OWN=(); host() { echo "$OK"; }; awards_check a host && echo on; G="33 44"; awards_check b host >/dev/null && echo on || echo stopped) | tr '\n' ' ')" "on stopped "
	whose() { ( STAGE=$d/whose; mkdir -p "$STAGE"; rm -f "$STAGE"/*; G=$1 N=$2; powershell() { echo "$G"; }; vmssh() { echo none; }; sleep() { :; }; [ -z "$N" ] || (G=$N; awards_mark host); host() { echo asked >> "$STAGE/told"; echo "$OK"; }; awards_close() { echo closed; }
		awards_check x && echo on || echo stopped; cat "$STAGE/told" 2>/dev/null) | grep -v ' x: ' | tr '\n' ' '; }
	t "our game is asked" "$(whose "11 22" "11 22")" "on asked "
	t "a game nobody wrote down is not asked, nor closed" "$(whose "11 22" "")" "stopped "
	t "nor one that has our game's old process id" "$(whose "11 23" "11 22")" "stopped "
	t "nor when it can't be told what runs" "$(whose "" "11 22")" "stopped "
	t "the reason is written down before a game is closed" "$( (awards_foreign() { :; }; awards_gone() { return 1; }; AWARDS_WAIT=0; host() { echo ran; }; AWARDS_NOTE=$d/note; awards_close() { [ -s "$d/note" ] && echo first; }; awards_check x) )" first

	# start.sh whole, on a copy with every program that touches a machine faked: what each game was told, in order
	cp -r "$here" "$d/rig"; mkdir -p "$d/bin" "$d/stage"
	for p in ssh scp tasklist cygpath; do printf '#!/bin/bash\n:\n' > "$d/bin/$p"; done
	# a machine: runs-<who> says what runs there; closing takes effect unless STUCK names it, and SSH=down answers nothing
	cat > "$d/bin/machine" <<-'F'
		#!/bin/bash
		who=$1; shift
		case "$*" in
		*-RestoreIni*|*"Stop-Process -Name"*) [[ "$*" != *"Stop-Process -Name"* ]] || { echo "$who closed by name" >> "$D/told"; [ "${STUCK:-}" = $who ] || echo none > "$D/runs-$who"; } ;;
		*Stop-Process*) echo "$who closed" >> "$D/told"; [ "${STUCK:-}" = $who ] || echo none > "$D/runs-$who" ;;
		*Get-Process*) if [ "${BLIND:-}" = $who ] && grep -q "^$who started" "$D/told"; then echo "error"; else cat "$D/runs-$who"; fi ;;
		*start.ps1*) if [ "$(cat "$D/runs-$who")" != none ]; then echo "Skyrim is running already"; echo "exit 1"; exit 1; fi
			echo "$who started" >> "$D/told"; echo "7$RANDOM 99" > "$D/runs-$who"; [ "${CUT:-}" != $who ] || exit 1
			echo "launching skse64_loader.exe"; echo "state: up (9 s after the start)"; echo "exit 0" ;;
		esac
	F
	printf '#!/bin/bash\necho "${@: -1}"\n' > "$d/bin/cygpath"
	printf '#!/bin/bash\nexec machine host "$@"\n' > "$d/bin/powershell"
	printf '#!/bin/bash\n[[ "$*" != *SkyrimSE* ]] || exec machine host "Stop-Process -Name"\n' > "$d/bin/taskkill"
	chmod +x "$d/bin/"*
	cat >> "$d/rig/env.sh" <<-'F'
		no_fallout() { return 0; }; rig_guard() { [ -z "${LOCK_LOST:-}" ] || [ -e "$D/locked" ]; }; tunnel() { return 0; }; vm_token_fetch() { return 0; }; lock_keepalive() { :; }; sleep() { :; }
		vmscp() { return 0; }; vmssh() { [ "${SSH:-}" = down ] || { [ "${SSH:-}" = lost ] && [ -e "$D/lost" ]; } || machine vm "$*"; }
		game() {  # AWARDS_<who>: its answer; AFTER_<who>: its answer once a coc was sent
			local a="AWARDS_$1" b="AFTER_$1"; echo "$1 $2" >> "$D/told"
			case "$2" in
			ping) echo pong ;;
			"keeps awards off") [ "${SSH:-}" != lost ] || : > "$D/lost"; if grep -q "^$1 console coc" "$D/told"; then echo "${!b-${!a}}"; else echo "${!a}"; fi ;;
			where) place_where "$(sed -n "s/^$1 console coc //p" "$D/told" | tail -1)" ;;
			*) echo ran ;;
			esac
		}
		host() { game host "$*"; }; vm() { game vm "$*"; }
	F
	run() {  # run <host's answer> <vm's> [start.sh's options]: its exit code, in R; what the games were told, in told
		: > "$d/told"; rm -rf "$d/lost" "$d/stage"/skyrim-started-*; [ -z "${UNWRITABLE:-}" ] || mkdir "$d/stage/skyrim-started-host"; echo "${RUNS_host:-none}" > "$d/runs-host"; echo "${RUNS_vm:-none}" > "$d/runs-vm"; local h=$1 v=$2; shift 2
		D=$d PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage AWARDS_WAIT=0 AWARDS_TEST=1 AWARDS_host=$h AWARDS_vm=$v bash "$d/rig/start.sh" "$@" > "$d/out" 2>&1; R=$?
	}
	closed() { grep -c ' closed$' "$d/told"; }
	left() { echo "$(cat "$d/runs-host" "$d/runs-vm" | grep -vc none)"; }   # how many games still run
	run "$OK" "$OK" --cell Riverwood
	t "start.sh: both kept: started, none closed" "$R $(closed)" "0 0"
	for w in host vm; do t "... the $w asked before it is put in a world, and again there" "$(grep "^$w " "$d/told" | grep -oE 'awards|coc' | uniq | tr '\n' ' ')" "awards coc awards "; done
	run "$OK" "$OK"; t "start.sh with no cell: asked too" "$R $(grep -c awards "$d/told")" "0 2"
	run "$OLD" "$OK" --cell Riverwood; t "start.sh: the host's build has no such command: both closed, nobody put in a world" "$R $(sort -u "$d/told" | grep -c ' closed$') $(grep -c coc "$d/told")" "3 2 0"
	run "$OK" "" --cell Riverwood; t "start.sh: the VM gives no answer: the same" "$R $(closed) $(grep -c coc "$d/told")" "3 2 0"
	run "$OK" "awards=on asked=0 exit=0" --vm-only --cell Riverwood; t "start.sh --vm-only: the VM not kept: closed" "$R $(closed) $(grep -c coc "$d/told")" "3 1 0"
	export AFTER_vm="awards=on asked=0 exit=0"; run "$OK" "$OK" --cell Riverwood; unset AFTER_vm
	t "start.sh: lost on the way into the world: both closed" "$R $(closed)" "3 2"
	t "start.sh: why is in the log's last words" "$(tail -3 "$d/out" | grep -c 'ACHIEVEMENTS NOT KEPT OUT')" 1
	# somebody's own game: nothing told, nothing started, nothing closed
	for w in host vm; do
		eval "RUNS_$w='4321 77'"; run "$OLD" "$OLD" --cell Riverwood; unset RUNS_$w
		t "start.sh: a Skyrim runs on the $w already: exit 1, nothing told, started or closed" "$R $(wc -l < "$d/told" | tr -d ' ') $(cat "$d/runs-$w")" "1 0 4321 77"
	done
	RUNS_vm="4321 77"; run "$OLD" "$OK" --host-only; unset RUNS_vm
	t "start.sh --host-only: the host's is closed, the VM's own left open and named" "$R $(cat "$d/runs-host" "$d/runs-vm" | tr '\n' ' ')$(grep -c 'DID NOT START RUNS THERE' "$d/out")" "3 none 4321 77 1"
	export SSH=down; run "$OK" "$OK" --cell Riverwood; t "start.sh: the VM can't be asked what runs: nothing started" "$R $(wc -l < "$d/told" | tr -d ' ')" "1 0"
	export SSH=lost; run "$OLD" "$OLD" --cell Riverwood; t "start.sh: ssh lost before the VM's is closed: said loudly, never 'closed'" "$R $(grep -c 'vm: ITS GAME MAY STILL RUN' "$d/out") $(grep -c 'vm: closed' "$d/out")" "3 1 0"; unset SSH
	export STUCK=host; run "$OLD" "$OK"; t "start.sh: a game that will not close: tried again, then said loudly" "$R $(grep -c '^host closed' "$d/told") $(grep -c 'host: ITS GAME MAY STILL RUN' "$d/out") $(grep -c 'host: closed' "$d/out")" "3 3 1 0"; unset STUCK
	for w in host vm; do
		export BLIND=$w; run "$OK" "$OK" --cell Riverwood; unset BLIND; o=$([ $w = host ] && echo vm || echo host)
		t "start.sh: the $w's game started, but not to be read: the start fails, says that it may be open, closes the other" "$R $(grep -c "$w: THE RIG'S OWN GAME MAY BE OPEN" "$d/out") $(grep -c coc "$d/told") $(cat "$d/runs-$o")" "3 1 0 none"
	done
	export UNWRITABLE=1; run "$OK" "$OK"; unset UNWRITABLE; rm -rf "$d/stage"/skyrim-started-host
	t "start.sh: the host's game can't be written down: the start fails, both closed from memory" "$R $(left)" "3 0"
	export CUT=vm; run "$OK" "$OLD"; unset CUT; t "start.sh: ssh cut before the VM's start said a word: its game is ours, and closed" "$R $(cat "$d/runs-vm")" "3 none"
	t "start.ps1 says 'launching' right before it does, and only then" "$(tr -d '\r' < "$here/start.ps1" | grep -A3 '"launching \$loader"' | grep -cE 'ViaTask') $(grep -c 'launching' "$here/start.ps1")" "2 1"
	# stop --ours, and a run's restore, with a game of the user's own opened since the rig's died
	stopours() { D=$d PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage bash "$d/rig/start.sh" stop --ours > "$d/out" 2>&1; }
	run "$OK" "$OK"; stopours; t "stop --ours: the rig's own games are closed" "$? $(left)" "0 0"
	run "$OK" "$OK"; echo "4321 77" > "$d/runs-host"; stopours
	t "stop --ours: another game on the host is left open, the VM's closed" "$? $(cat "$d/runs-host" "$d/runs-vm" | tr '\n' ' ')$(grep -c '^host closed' "$d/told")" "1 4321 77 none 0"
	run "$OK" "$OK"; echo "4321 77" > "$d/runs-host"; : > "$d/told"
	( export D=$d PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage; . "$d/rig/assert.sh"; . "$d/rig/steps.sh"; RIG=$d/rig A_OUT=$d/restore; mkdir -p "$A_OUT/backup"; BACKUP_OK=1 SMOKE_ENDED="" keep=""
		a_init restore >/dev/null; A_OUT=$d/restore; eval "$(sed -n '/^smoke_restore() {/,/^}/p; /^open_game() {/,/^}/p' "$here/smoke.sh")"
		for f in life_end forms_restore vm_tasks_gone compare_saves restore_closed still encounters_back mirror_apart_undo; do eval "$f() { dc host \"$f\"; }"; done
		wait_until() { shift; "$@"; }; games_down() { awards_gone host && awards_gone vm; }; stall_check() { :; }
		smoke_restore ) > "$d/out" 2>&1
	t "smoke.sh's restore: the user's own game is told nothing and left open, the VM's closed" "$(cat "$d/runs-host" "$d/runs-vm" | tr '\n' ' ')$(grep -c '^host' "$d/told") $(grep -c 'FAIL.*both games closed.*SOMEBODY' "$d/out")" "4321 77 none 0 1"
	t "no script closes the host's game by name" "$(grep -rhE 'start\.sh" stop' "$here" --include=*.sh --exclude=awards.sh | grep -vcE 'stop (--ours|--vm-only)')" 0
	# a lock lost as the run went on: `start.sh stop` is refused, the run closes its own all the same
	run "$OK" "$OK"; out=$(D=$d LOCK_LOST=1 PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage AWARDS_TEST=1 bash -c '. "$1/env.sh"; bash "$1/start.sh" stop >/dev/null; echo "stop $?"; awards_close why >/dev/null; echo "close $?"' _ "$d/rig" | tr '\n' ' ')
	t "a run whose lock was lost: stop is refused, its own games are closed all the same" "$out$(left)" "stop 1 close 0 0"
	run "$OK" "$OK"; out=$(D=$d LOCK_LOST=1 SKYRIMCOOP_RIG_OWNER=another PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage AWARDS_TEST=1 bash -c '. "$1/env.sh"; awards_close why >/dev/null; echo "close $?"' _ "$d/rig" | tr '\n' ' ')
	t "... but not another run's" "$out$(left)" "close 1 2"
	run "$OK" "$OK"; D=$d SSH=down PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage bash "$d/rig/start.sh" stop > "$d/out" 2>&1
	t "start.sh stop: no ssh to the VM: exit 1, and not called stopped" "$? $(grep -c 'host: stopped' "$d/out") $(grep -c 'vm: stopped' "$d/out")" "1 1 0"

	# a run's own: a load asks for it again, and a game that lost it ends every later command of the run
	. "$here/assert.sh"; . "$here/steps.sh"
	load() { ( A_OUT=$d/load$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; ENCOUNTERS=on; AWARDS_WAIT=0; A=$1; vm() { echo "$*" >> "$A_OUT/told"; case "$*" in where) echo "cell=1 modal=0" ;; "keeps awards off") echo "$A" ;; *) echo ran ;; esac; }
		awards_gone() { return 1; }; awards_close() { echo closed >> "$A_OUT/told"; }
		dc vm "console load x" >/dev/null; in_world vm && echo there || echo not; [ "$(dc vm ping)" = ran ] && echo answers || echo silent
		grep -c awards "$A_OUT/told"; grep -c closed "$A_OUT/told"; [ -s "$A_OUT/awards-lost" ] && echo lost ) | tr '\n' ' '; }
	t "after a load: asked once, then on" "$(load "$OK")" "there answers 1 0 "
	t "after a load: not kept: closed, and no later command is sent" "$(load "awards=on asked=0 exit=0")" "not silent 1 1 lost "
	guard() { ( A_OUT=$d/guard$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; A=$1; [ -z "$2" ] || echo "$2" > "$A_OUT/awards-lost"; awards_check() { AWARDS_WHY="$1: why"; [ "$A" = 1 ]; }; _rig_stop() { echo "STOP $1: $2"; }; awards_guard "after see" && echo on ); }
	t "a step's guard: kept: on" "$(guard 1 "")" on
	t "a step's guard: not kept: the run stops" "$(guard 0 "")" "STOP achievements not kept out: after see: why"
	t "a step's guard: lost in the step: the run stops" "$(guard 1 "vm: after a load")" "STOP achievements not kept out: vm: after a load"

	# the wiring of what only a real run goes through
	run_part=$(sed -n '/^if \[ $mode = run/,/^fi/p' "$here/smoke.sh")
	t "smoke.sh: both games asked before the first step" "$(grep -oE 'awards_guard "set-up"|run "\$s"; done' <<<"$run_part" | tr '\n' '|')" 'awards_guard "set-up"|run "$s"; done|'
	t "smoke.sh: before and after every step, its second attempt too" "$(sed -n '/^	run() {/,/^	}/p' "$here/smoke.sh" | grep -oE 'awards_guard "(before|after)|"step_\$s"' | tr '\n' '|')" 'awards_guard "before|"step_$s"|awards_guard "after|"step_$s"|awards_guard "after|'
	t "smoke.sh: a game that is not ours is looked for before anything is changed" "$(grep -oE 'left=\$\(awards_foreign\)|^	smoke_backup' <<<"$run_part" | tr -d '\t' | tr '\n' ' ')" 'left=$(awards_foreign) smoke_backup '
	url() { ( JOIN=url; join_way() { echo url; }; dc() { case "$2" in status) echo "lobby=5" ;; "steam joinurl") echo "steam://joinlobby/$APP_ID/5/6" ;; esac; }; awards_game() { echo "$G"; }; _awards_started() { echo "1 2"; }; G=$1; vmssh() { echo sent >> "$d/sent"; echo started; }; : > "$d/sent"; vm_join >/dev/null && echo joined || echo not; grep -c sent "$d/sent" ) | tr '\n' ' '; }
	t "an invite's address is given to the VM's Steam while our game runs" "$(url "1 2" | cut -d' ' -f1)" joined
	for g in none "" "1 3"; do t "... never when it is '$g' that runs" "$(url "$g")" "not 0 "; done
	t "lobbytest.sh: looked for right before its address is sent, too" "$(grep -oE 'awards_game vm|-Arguments' "$here/lobbytest.sh" | tr '\n' ' ')" "awards_game vm -Arguments "
	t "lobbytest.sh: before its first point" "$(grep -oE 'awards_check|^# point 0' "$here/lobbytest.sh" | tr '\n' ' ')" "awards_check # point 0 "
	t "soak.sh: before, while it runs and at its end" "$(grep -oE 'awards_check "[a-z ]*"( vm)?|^powershell' "$here/soak.sh" | tr '\n' '|')" 'awards_check "before the soak"|awards_check "in the soak" vm|powershell|awards_check "as the soak ended"|'
	t "no script but start.sh starts the game itself (Steam may, given an invite's address: above)" "$(grep -rlE '^[^#]*(start\.ps1["'"'"' ].*-Game|Start-Process.*(loader|SkyrimSE)|-Exe .*(loader|SkyrimSE))' "$here" --include=*.sh --include=*.ps1 | xargs -n1 basename | grep -v '^awards.sh$' | sort | tr '\n' ' ')" "start.ps1 start.sh "
	[ $bad = 0 ] && echo "awards.sh selftest: all ok" || echo "awards.sh selftest: FAILED"
	exit $bad
fi
