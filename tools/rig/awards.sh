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
#     awards_fault host|vm      '' when that game keeps its achievements from the player, else why not
#     awards_close "<why>"      closes both games and says so
#     awards_check "<when>" [host|vm]   both games asked, or that one; 1, and both closed, when one that runs does not keep
#                               them (AWARDS_WHY)
#     awards.sh selftest        no game
AWARDS_WAIT=${AWARDS_WAIT:-60}  # seconds a game busy with a load has to answer
AWARDS_WHY=""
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
# awards_gone <host|vm>: 0 only when that machine says that no game runs there; no answer from the VM is not that
awards_gone() {
	if [ "$1" = host ]; then ! running_host "$GAME_EXE"
	else [ "$(vmssh "if (Get-Process $GAME_EXE -ErrorAction SilentlyContinue) { 'up' } else { 'gone' }")" = gone ]; fi
}
awards_close() {
	say "ACHIEVEMENTS NOT KEPT OUT: $1"
	[ "$VM_SSH" = selftest-no-vm ] && [ -z "${AWARDS_TEST:-}" ] && return 0  # a self-test's fake game: nothing real is closed
	bash "$RIG/start.sh" stop >/dev/null 2>&1
	say "both games closed"
}
awards_check() {
	local w why; AWARDS_WHY=""
	for w in ${2:-host vm}; do
		why=$(awards_fault $w); [ -n "$why" ] || continue
		awards_gone $w && continue  # a game that is not there gives nothing; whoever needs it says that it is gone
		AWARDS_WHY="$1: $why"; awards_close "$AWARDS_WHY"; return 1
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
	both() { ( H=$1 V=$2 G=$3; AWARDS_WAIT=0; host() { echo "$H"; }; vm() { echo "$V"; }; awards_gone() { [ "$1" = "$G" ]; }; awards_close() { echo closed; }; awards_check "x" && echo kept || echo stopped ) | tr '\n' ' '; }
	t "both keep them" "$(both "$OK" "$OK" none)" "kept "
	t "the host does not: closed" "$(both "$OLD" "$OK" none)" "closed stopped "
	t "the VM does not: closed" "$(both "$OK" "awards=on asked=0 exit=0" none)" "closed stopped "
	t "one game alone is asked" "$( (host() { echo asked-host; }; vm() { echo "$OK"; }; awards_check "x" vm && echo kept) )" kept
	t "a VM that is gone is not this check's" "$(both "$OK" "" vm)" "kept "
	t "a VM that gives no answer is not one that is gone" "$( (vmssh() { :; }; awards_gone vm && echo gone || echo unknown) )" unknown

	# start.sh whole, on a copy with every program that touches a machine faked: what each game was told, in order
	cp -r "$here" "$d/rig"; mkdir -p "$d/bin" "$d/stage"
	for p in powershell ssh scp taskkill tasklist cygpath; do printf '#!/bin/bash\necho "%s $*" >> "$D/programs"\n' $p > "$d/bin/$p"; chmod +x "$d/bin/$p"; done
	cat >> "$d/rig/env.sh" <<-'F'
		no_fallout() { return 0; }; rig_guard() { return 0; }; tunnel() { return 0; }; vm_token_fetch() { return 0; }; lock_keepalive() { :; }; sleep() { :; }
		vmscp() { return 0; }; vmssh() { case "$*" in *Stop-Process*) echo "vm closed" >> "$D/told" ;; *start.ps1*) echo "exit 0" ;; esac; }
		awards_gone() { return 1; }
		taskkill() { [[ "$*" != *SkyrimSE* ]] || echo "host closed" >> "$D/told"; }
		game() {  # AWARDS_<who>: its answer; AFTER_<who>: its answer once a coc was sent
			local a="AWARDS_$1" b="AFTER_$1"; echo "$1 $2" >> "$D/told"
			case "$2" in
			ping) echo pong ;;
			"keeps awards off") if grep -q "^$1 console coc" "$D/told"; then echo "${!b-${!a}}"; else echo "${!a}"; fi ;;
			where) place_where "$(sed -n "s/^$1 console coc //p" "$D/told" | tail -1)" ;;
			*) echo ran ;;
			esac
		}
		host() { game host "$*"; }; vm() { game vm "$*"; }
	F
	run() {  # run <host's answer> <vm's> [start.sh's options]: its exit code, in R; what the games were told, in told
		: > "$d/told"; : > "$d/programs"; local h=$1 v=$2; shift 2
		D=$d PATH="$d/bin:$PATH" SKYRIMCOOP_STAGE=$d/stage AWARDS_WAIT=0 AWARDS_TEST=1 AWARDS_host=$h AWARDS_vm=$v bash "$d/rig/start.sh" "$@" > "$d/out" 2>&1; R=$?
	}
	closed() { grep -c ' closed$' "$d/told"; }
	run "$OK" "$OK" --cell Riverwood
	t "start.sh: both kept: started, none closed" "$R $(closed)" "0 0"
	for w in host vm; do t "... the $w asked before it is put in a world, and again there" "$(grep "^$w " "$d/told" | grep -oE 'awards|coc' | uniq | tr '\n' ' ')" "awards coc awards "; done
	run "$OK" "$OK"; t "start.sh with no cell: asked too" "$R $(grep -c awards "$d/told")" "0 2"
	run "$OLD" "$OK" --cell Riverwood; t "start.sh: the host's build has no such command: both closed, nobody put in a world" "$R $(sort -u "$d/told" | grep -c ' closed$') $(grep -c coc "$d/told")" "3 2 0"
	run "$OK" "" --cell Riverwood; t "start.sh: the VM gives no answer: the same" "$R $(closed) $(grep -c coc "$d/told")" "3 2 0"
	run "$OK" "awards=on asked=0 exit=0" --vm-only --cell Riverwood; t "start.sh --vm-only: the VM not kept: closed" "$R $(closed) $(grep -c coc "$d/told")" "3 2 0"
	export AFTER_vm="awards=on asked=0 exit=0"; run "$OK" "$OK" --cell Riverwood; unset AFTER_vm
	t "start.sh: lost on the way into the world: both closed" "$R $(closed)" "3 2"
	t "start.sh: why is the log's last word" "$(tail -2 "$d/out" | grep -c 'ACHIEVEMENTS NOT KEPT OUT')" 1

	# a run's own: a load asks for it again, and a game that lost it ends every later command of the run
	. "$here/assert.sh"; . "$here/steps.sh"
	load() { ( A_OUT=$d/load$RANDOM; mkdir -p "$A_OUT"; ENCOUNTERS=on; AWARDS_WAIT=0; A=$1; vm() { echo "$*" >> "$A_OUT/told"; case "$*" in where) echo "cell=1 modal=0" ;; "keeps awards off") echo "$A" ;; *) echo ran ;; esac; }
		awards_gone() { return 1; }; awards_close() { echo closed >> "$A_OUT/told"; }
		dc vm "console load x" >/dev/null; in_world vm && echo there || echo not; [ "$(dc vm ping)" = ran ] && echo answers || echo silent
		grep -c awards "$A_OUT/told"; grep -c closed "$A_OUT/told"; [ -s "$A_OUT/awards-lost" ] && echo lost ) | tr '\n' ' '; }
	t "after a load: asked once, then on" "$(load "$OK")" "there answers 1 0 "
	t "after a load: not kept: closed, and no later command is sent" "$(load "awards=on asked=0 exit=0")" "not silent 1 1 lost "
	guard() { ( A_OUT=$d/guard$RANDOM; mkdir -p "$A_OUT"; A=$1; [ -z "$2" ] || echo "$2" > "$A_OUT/awards-lost"; awards_check() { AWARDS_WHY="$1: why"; [ "$A" = 1 ]; }; _rig_stop() { echo "STOP $1: $2"; }; awards_guard "after see" && echo on ); }
	t "a step's guard: kept: on" "$(guard 1 "")" on
	t "a step's guard: not kept: the run stops" "$(guard 0 "")" "STOP achievements not kept out: after see: why"
	t "a step's guard: lost in the step: the run stops" "$(guard 1 "vm: after a load")" "STOP achievements not kept out: vm: after a load"

	# the wiring of what only a real run goes through
	run_part=$(sed -n '/^if \[ $mode = run/,/^fi/p' "$here/smoke.sh")
	t "smoke.sh: both games asked before the first step" "$(grep -oE 'awards_guard "set-up"|run "\$s"; done' <<<"$run_part" | tr '\n' '|')" 'awards_guard "set-up"|run "$s"; done|'
	t "smoke.sh: before and after every step, its second attempt too" "$(sed -n '/^	run() {/,/^	}/p' "$here/smoke.sh" | grep -oE 'awards_guard "(before|after)|"step_\$s"' | tr '\n' '|')" 'awards_guard "before|"step_$s"|awards_guard "after|"step_$s"|awards_guard "after|'
	t "lobbytest.sh: before its first point" "$(grep -oE 'awards_check|^# point 0' "$here/lobbytest.sh" | tr '\n' ' ')" "awards_check # point 0 "
	t "soak.sh: before, while it runs and at its end" "$(grep -oE 'awards_check "[a-z ]*"( vm)?|^powershell' "$here/soak.sh" | tr '\n' '|')" 'awards_check "before the soak"|awards_check "in the soak" vm|powershell|awards_check "as the soak ended"|'
	t "no script but start.sh starts the game" "$(grep -rlE '^[^#]*(start\.ps1["'"'"' ].*-Game|Start-Process.*(loader|SkyrimSE)|-Exe .*(loader|SkyrimSE))' "$here" --include=*.sh --include=*.ps1 | xargs -n1 basename | grep -v '^awards.sh$' | sort | tr '\n' ' ')" "start.ps1 start.sh "
	[ $bad = 0 ] && echo "awards.sh selftest: all ok" || echo "awards.sh selftest: FAILED"
	exit $bad
fi
