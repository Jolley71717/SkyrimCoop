#!/bin/bash
# steps/away.sh: the rig step `away` (docs/DESIGN.md, "Nothing of the session in a save"), sourced by steps.sh. A player
# goes far away and comes back: the game puts its friend's old stand-in by with the cell it stood in and makes it again
# when that cell loads, so the friend would stand there twice. It must be sent out as soon as it is back.
#
#   step_away                                    the step (in the default run, after traps)
#   bash tools/rig/steps/away.sh selftest        its reading, both games faked (CI runs it)
#
# Each player in turn, the other staying where it is: AWAY_CELLS one after the other, then back (console coc: the scene).
#   away   the friend has no stand-in here, and no stray is left
#   back   one stand-in of the friend, no stray, and the old one was seen to come back and was sent out (back= went up;
#          a WARN when not: the game did not bring it back, so the check had nothing to look at)

AWAY_CELLS=${AWAY_CELLS:-Whiterun WhiterunDragonsreach}  # far from SMOKE_CELL: its cells unload
AWAY_SETTLE=${AWAY_SETTLE:-5}                            # s in each, for the old cells to unload

away_back() { sed -n 's/.* lost=[0-9]* (back=\([0-9]*\)).*/\1/p' <<<"$(dc "$1" standins)" | head -1; }
_away_none() { [ "$(field standins "$(dc "$1" standins)")" = 0 ]; }

# away_coc <who> <cell>: 0 once that player is in the world there
away_coc() {
	coc_to "$1" "$2" "$AWAY_SETTLE" && return 0
	rig_fault state "$1: goes to $2" "$ARRIVE_WHY"
	return 1
}

# away_leg <who goes>
away_leg() {
	local w=$1 cell back0 back
	back0=$(away_back "$w")
	if ! is_num "$back0"; then fail "$w: the count of old stand-ins that came back is read" "$(dc "$w" standins | cut -c1-200)"; return; fi
	# there first: "none far away" says nothing of a friend who was never placed
	if wait_until 20 placed "$w"; then pass "$w: before it goes, its friend's stand-in is there" "$(dc "$w" standins | grep -o 'standin=[^ ]*' | head -1)"
	else fail "$w: before it goes, its friend's stand-in is there" "$(dc "$w" standins | cut -c1-200)"; return; fi
	for cell in $AWAY_CELLS; do away_coc "$w" "$cell" || { away_coc "$w" "$SMOKE_CELL"; return; }; done
	wait_until 20 _away_none "$w"
	expect_eq "$w: far away, its friend has no stand-in here" "$(field standins "$(dc "$w" standins)")" 0
	expect_no_strays "$w: far away, no stray stand-ins" "$w"
	away_coc "$w" "$SMOKE_CELL" || return
	if wait_until 60 placed "$w"; then pass "$w: back, its friend's stand-in is placed again" "$(dc "$w" standins | grep -o 'standin=[^ ]*' | head -1)"
	else fail "$w: back, its friend's stand-in is placed again" "$(dc "$w" standins | cut -c1-200)"; fi
	expect_no_strays "$w: back, its friend stands there once (no stray stand-ins)" "$w"
	mirror_inline mirror_players "away: $w back from a cell change"
	back=$(away_back "$w")
	if is_num "$back" && [ "$back" -gt "$back0" ]; then pass "$w: the old stand-in came back with its cell and was sent out" "back=$back0->$back"
	else warn "$w: the old stand-in came back with its cell and was sent out" "back=$back0->$back: the game brought none back, so this run shows nothing about it"; fi
}

step_away() {
	section "away: a player goes far away and comes back, its friend is there once"
	away_leg host
	away_leg vm
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init awaytest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	AWAY_SETTLE=0; STRAYS_WAIT=0; wait_until() { "${@:2}"; }; sleep() { :; }
	# The fake: where the player is, whether the old one comes back, and whether the plugin sends it out.
	dc() {
		local here back=0 stray=0; here=$(<"$d/cell"); [ -e "$d/went" ] && [ "$here" = "$SMOKE_CELL" ] && case $MODE in fixed) back=1 ;; double) stray=1 ;; esac
		case "$2" in
			"console coc nowhere") echo "no such cell" ;;
			"console coc "*) [ "$MODE" = lost ] || echo "${2##* }" >"$d/cell"; [ "${2##* }" = "$SMOKE_CELL" ] || : >"$d/went"; echo ran ;;
			where) place_where "$here" ;;
			strays) echo "strays=$stray standins=1 presetActors=$((1 + stray)) FF000A9D(handle=1,cell=00009732,attached=1,3d=1,refs=4)" ;;
			standins) if [ "$here" = "$SMOKE_CELL" ]; then echo "players=1 standins=1 leaving=0 (disabled=0 deleted=0) lost=0 (back=$back) driven speed=1 | player 2 standin=FF000D05 placed=2 at=(1,2,3)"
				else echo "players=1 standins=0 leaving=0 (disabled=0 deleted=0) lost=1 (back=0) driven speed=1 | player 2 standin=00000000 placed=1 at=none"; fi ;;
		esac
	}
	leg() { MODE=$1; echo "$SMOKE_CELL" >"$d/cell"; rm -f "$d/went"; away_leg host; }
	n() { grep -c "^$1" <<<"$o"; }
	o=$(leg fixed); t "away: sent out as it comes back: all pass" "$(n PASS) $(n FAIL) $(n WARN)" "6 0 0"
	o=$(leg double); t "away: the old one left standing fails" "$(n FAIL)" 1
	o=$(leg none); t "away: none brought back is a warning, no pass" "$(n PASS) $(n FAIL) $(n WARN)" "5 0 1"
	o=$(placed() { false; }; leg fixed); t "away: a friend never placed fails, and its absence far away is no pass" "$(n PASS) $(n FAIL)" "0 1"
	o=$(leg lost); t "away: a coc that ran and moved nobody is the rig's, no pass of what is far away" "$(n RIG) $(n PASS) $(n FAIL)" "1 1 0"
	o=$(AWAY_CELLS=nowhere leg fixed); t "away: a coc refused is the rig's" "$(n RIG) $(n FAIL) $(<"$d/cell")" "1 0 $SMOKE_CELL"
	[ $bad -eq 0 ] && echo "away.sh selftest: all ok"
	rm -rf "$d"; exit $bad
fi
