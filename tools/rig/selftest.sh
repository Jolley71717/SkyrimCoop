#!/bin/bash
# selftest.sh: the rig harness's own tests, with no game, no VM and no rig (the Linux tests run it on every push):
# assert.sh (checks, the log delta, the privacy scan, the breaker, the verdicts), crashlib.sh (reading crash logs),
# the checks' lint (tools/lint-checks.sh: one that wants nothing is refused with its line),
# steps.sh and steps/*.sh (the steps' reading of the games' replies, both games faked) and smoke.sh (its options and wiring).
#
# The parts run side by side, one per core and at most 8; SELFTEST_JOBS=<n> says another number (1: one after another).
# Each has a stage and a temp folder of its own, so none sees another's files. What a part says is held until it ends and
# then shown whole under its heading, so the parts come in the order they end.
# A part passes when it exits 0 and its last line is its own "all ok" (LAST_WORD): one that stops early without a word
# failed, whatever it exited with.
# A part still running after 15 minutes is ended and failed by name (SELFTEST_LIMIT says another time, as timeout reads it).
# Exit code: the number of parts that failed.
export VM_SSH=selftest-no-vm
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# The longest first, so that the last to end is a short one. Any order is right; a new part goes near its like in time.
PARTS=(
	"steps/knocks.sh selftest" "steps/stagger.sh selftest" "steps.sh selftest" "steps/quests.sh selftest" "steps/drops.sh selftest"
	"steps/jobs.sh selftest" "steps/swim.sh selftest" "steps/clock.sh selftest" "steps/talk.sh selftest" "steps/downed.sh selftest"
	"steps/shots.sh selftest" "steps/pairs.sh selftest" "steps/npccombat.sh selftest" "steps/npcspells.sh selftest"
	"steps/peace.sh selftest" "steps/faces.sh selftest" "steps/rewards.sh selftest" "steps/swimprobe.sh selftest"
	"steps/mirror.sh selftest" "steps/sit.sh selftest" "steps/ride.sh selftest" "steps/newgame.sh selftest" "steps/pickups.sh selftest"
	"steps/actions.sh selftest" "steps/traps.sh selftest" "steps/ready.sh selftest" "steps/claws.sh selftest"
	"steps/damage.sh selftest" "steps/loadprobe.sh selftest" "steps/npcs.sh selftest" "steps/loot.sh selftest"
	"steps/jail.sh selftest" "selftest-sound.sh" "selftest-undo.sh" "awards.sh selftest" "steps/travel.sh selftest"
	"smoke.sh --selftest" "steps/jumps.sh selftest" "steps/card.sh selftest" "steps/doors.sh selftest" "steps/pickpocket.sh selftest"
	"steps/maps.sh selftest" "steps/reconnect.sh selftest" "assert.sh selftest" "steps/forms.sh selftest" "steps/away.sh selftest"
	"steps/gaits.sh selftest" "start.sh selftest" "steps/made.sh selftest" "steps/engine.sh selftest" "steps/menu.sh selftest"
	"../lint-checks.sh --selftest" "../lint-checks.sh" "crashlib.sh selftest" "steps/bring.sh selftest" "steps/menu-read.sh selftest"
	"steps/gait-stats.sh selftest"
)
LAST_WORD=': all ok$|^lint-checks: [1-9][0-9]* file\(s\), no check that passes when nothing was read$'
jobs=${SELFTEST_JOBS:-$(nproc 2>/dev/null || echo 2)}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo "selftest.sh: SELFTEST_JOBS=$jobs is not a number of parts to run at once"; exit 1; }
[ -n "${SELFTEST_JOBS:-}" ] || [ "$jobs" -le 8 ] || jobs=8
limit=${SELFTEST_LIMIT:-15m}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
# Stopped itself, it ends what it started: each run_part passes it on to its part, and timeout to all that part runs.
trap 'kill $(jobs -p) 2>/dev/null; wait; exit 130' INT TERM

run_part() {  # run_part <number>: that part, into its own folder; its exit code and seconds are written last
	local w=$work/$1 t0=$SECONDS r; mkdir -p "$w/stage" "$w/tmp"
	trap 'kill $(jobs -p) 2>/dev/null; wait; exit 143' TERM
	# shellcheck disable=SC2086
	SKYRIMCOOP_STAGE=$w/stage TMPDIR=$w/tmp timeout -k 10 "$limit" bash "$here"/${PARTS[$1]} > "$w/out" 2>&1 < /dev/null &
	wait $!; r=$?
	echo "$r $((SECONDS - t0))" > "$w/end"
}
failed=0 names=()
show_part() {  # show_part <number>: what it said, and its verdict
	local w=$work/$1 r="" s="" last why=""
	[ ! -s "$w/end" ] || read -r r s < "$w/end"
	echo "### ${PARTS[$1]}${s:+ ($s s)}"
	cat "$w/out" 2>/dev/null
	last=$(tail -n 1 "$w/out" 2>/dev/null)
	if [ -z "$r" ]; then why="it never ended"
	elif [ "$r" = 124 ]; then why="still running after $limit: stopped"
	elif [ "$r" = 137 ]; then why="exit 137: killed, by the limit of $limit when it took that long"
	elif [ "$r" != 0 ]; then why="exit $r"
	elif ! [[ $last =~ $LAST_WORD ]]; then why="exit 0, but it stopped before its last word"; fi
	[ -z "$why" ] || { failed=$((failed + 1)); names+=("${PARTS[$1]}"); echo "### ${PARTS[$1]}: FAILED ($why)"; }
	rm -rf "$w"
}

declare -A of=()  # the process of each part running: its number
next=0 shown=0
while [ $shown -lt ${#PARTS[@]} ]; do
	while [ $next -lt ${#PARTS[@]} ] && [ ${#of[@]} -lt "$jobs" ]; do run_part $next & of[$!]=$next; next=$((next + 1)); done
	# Looked at ten times a second and not with wait -n: what that says of a part that ended before it was asked differs from
	# one bash to the next.
	ended=0
	for pid in "${!of[@]}"; do
		kill -0 "$pid" 2>/dev/null && continue
		show_part "${of[$pid]}"; unset "of[$pid]"; shown=$((shown + 1)); ended=1
	done
	[ $ended = 1 ] || sleep 0.1
done
[ $failed -eq 0 ] && echo "rig harness selftest: all ok (${#PARTS[@]} parts, $jobs at once, $SECONDS s)" || echo "rig harness selftest: $failed part(s) FAILED: ${names[*]}"
exit $failed
