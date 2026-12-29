#!/bin/bash
# steps/engine.sh: the rig step `engine` (docs/DESIGN.md, "The other players"), sourced by steps.sh. Both games move their
# friend's stand-in by the game's own movement step (dev `standins move on`, src/game/ActorEngine.h) instead of placing it
# each frame; the same legs as move_vm and move_host are walked and judged by the same limits. Not run in a game yet.
#
#   step_engine                                  the step (in the default run, after doors, before final)
#   bash tools/rig/steps/engine.sh selftest      its reading, both games faked (CI runs it)
#
# 1. The mode goes on in both games (moveEngine=on). A game whose movement step another plugin has hooked says "unhooked": FAIL.
# 2. Each leg, both ways (move_leg). After each: the watcher's engine really moved the stand-in (engSteps= went up by at least
#    ENGINE_STEPS), and it was put on its path at most ENGINE_SNAPS times (engSnaps=: a body held back by a wall, a slope or
#    the mode not taking). Without the first a pass would only say that placing it still works.
# 3. The mode goes on again in both games, whatever came before: it is how friends are moved by default.

ENGINE_STEPS=${ENGINE_STEPS:-60}   # engine steps at least in a leg (about a second of frames)
ENGINE_SNAPS=${ENGINE_SNAPS:-5}    # times it may be put on its path in a leg

engine_count() { field "$2" "$(dc "$1" standins)"; }

# engine_mode <on|off>: both games; 1 when one is not in that mode
engine_mode() {
	local w r bad=0
	for w in host vm; do
		r=$(dc "$w" "standins move $1")
		# proof: $1 is on or off, never empty
		if [ "$(field moveEngine "$r")" = "$1" ]; then pass "$w: the stand-in's movement by the engine is $1" "$r"
		else fail "$w: the stand-in's movement by the engine is $1" "$r"; bad=1; fi
	done
	return $bad
}

# engine_leg <mover> <watcher> <leg> <label>
engine_leg() {
	local steps0 snaps0 steps snaps
	steps0=$(engine_count "$2" engSteps); snaps0=$(engine_count "$2" engSnaps)
	move_leg "$1" "$2" "$3" "$4"
	# A leg move_leg passed over (it starts near its end: no walk) moves no stand-in: nothing for the engine's counts to
	# judge (gate030o's vm leg 4, 217 u from its end after leg 3's walk stopped short: engSteps 30 < 60, a FAIL of no walk).
	[ "${MOVE_LEG_SKIPPED:-0}" = 1 ] && return
	steps=$(engine_count "$2" engSteps); snaps=$(engine_count "$2" engSnaps)
	engine_judge "$4" "$steps0" "$steps" "$snaps0" "$snaps" "$(dc "$2" standins | grep -o 'engLastSnap=[^ ]* engWorst=[^ ]*')"
}

# engine_judge <label> <steps before> <after> <snaps before> <after> <last snap and worst>
engine_judge() {
	if ! is_num "$2" || ! is_num "$3" || ! is_num "$4" || ! is_num "$5"; then fail "$1: the engine's counts are read" "engSteps '$2' then '$3', engSnaps '$4' then '$5'"; return; fi
	expect_ge "$1: the engine itself moved the stand-in (engSteps)" "$(($3 - $2))" "$ENGINE_STEPS" steps
	expect_le "$1: it was put on its path (engSnaps; $6)" "$(($5 - $4))" "$ENGINE_SNAPS" times
}

step_engine() {
	local mover watcher legs leg i
	section "engine: each friend's character moved by the game's own movement step"
	if engine_mode on; then
		for mover in vm host; do
			watcher=$(other "$mover"); i=0
			[ "$mover" = vm ] && legs=$MOVE_LEGS_VM || legs=$MOVE_LEGS_HOST
			to_course "$watcher" "$legs"   # the watcher within the engine's high list of the whole course (steps.sh)
			watch "$watcher"   # a body out of view gets no pose: no legs to judge (as step_move)
			for leg in $legs; do i=$((i + 1)); engine_leg "$mover" "$watcher" "$leg" "engine $mover leg $i"; done
			unwatch "$watcher"
		done
	fi
	engine_mode on
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init enginetest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	MODE='moveEngine=on engSteps=900 engSnaps=1 engLastSnap=body engWorst=14.2'
	dc() { echo "$MODE"; }
	t "engine_count: steps" "$(engine_count host engSteps)" 900
	o=$(engine_mode on); r=$?; t "engine_mode: both on" "$r $(grep -c '^PASS' <<<"$o")" "0 2"
	o=$(engine_mode off); r=$?; t "engine_mode: still on when asked off fails" "$r $(grep -c '^FAIL' <<<"$o")" "1 2"
	MODE='error: the movement step is not hooked'
	o=$(engine_mode on); r=$?; t "engine_mode: not hooked fails" "$r $(grep -c '^FAIL' <<<"$o")" "1 2"
	t "engine_judge: moved by the engine passes" "$(engine_judge leg 10 900 0 2 '' | grep -c '^PASS')" 2
	t "engine_judge: never moved by the engine fails" "$(engine_judge leg 10 10 0 0 '' | grep -c '^FAIL')" 1
	t "engine_judge: put in place over and over fails" "$(engine_judge leg 10 900 0 90 '' | grep -c '^FAIL')" 1
	t "engine_judge: no count is no pass" "$(engine_judge leg '' 900 0 0 '' | grep -c '^FAIL')" 1
	move_leg() { MOVE_LEG_SKIPPED=1; }
	t "engine_leg: a leg passed over is not judged" "$(engine_leg vm host 0,0,1 leg | grep -c '^\(PASS\|FAIL\)')" 0
	move_leg() { MOVE_LEG_SKIPPED=0; }
	t "engine_leg: a leg walked is judged" "$( [ "$(engine_leg vm host 0,0,1 leg | grep -c '^\(PASS\|FAIL\)')" -ge 1 ] && echo judged)" judged
	# to_course: the watcher far off the first leg's end walks there; near it, or legs of no fixed end, it does not.
	WALKS=$d/walks; : >"$WALKS"
	walk_wait() { WALK_END=arrived; }
	dc() { case $2 in where) echo "pos=($WPOS,-47347,-140)";; walkto*) echo "$2" >>"$WALKS"; echo "walking to";; esac; }
	WPOS=21300; to_course host "@18300,-47347,1.0 @17290,-47347,1.0" >/dev/null
	t "to_course: 3000 u off, the watcher walks to the first leg's end" "$(<"$WALKS")" "walkto 18300 -47347 1.0 90 60"
	: >"$WALKS"; WPOS=18500; to_course host "@18300,-47347,1.0" >/dev/null
	t "to_course: 200 u off, no walk" "$(<"$WALKS")" ""
	: >"$WALKS"; WPOS=21300; to_course host "0,500,1.0" >/dev/null
	t "to_course: legs from where the player stands, no walk" "$(<"$WALKS")" ""
	[ $bad -eq 0 ] && echo "engine.sh selftest: all ok"
	rm -rf "$d"; exit $bad
fi
