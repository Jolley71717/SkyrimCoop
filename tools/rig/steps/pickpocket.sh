#!/bin/bash
# steps/pickpocket.sh: the rig step `pickpocket` (protocol 13, docs/DESIGN.md "Pickpocketing"), sourced by steps.sh. One
# player sneaks up to a living person, opens their pockets and takes the first thing; it is out of that person's pockets in
# the other game too, while they live, and the other game is never held up. Both ways. Not run in a game yet.
#
#   step_pickpocket                                 the step (in the default run, after loot)
#   bash tools/rig/steps/pickpocket.sh selftest     its reading (CI runs it)
#
# The theft is the game's own: the thief sneaks (pad ls), activates the person (`use`, the activate key's own call) and
# presses A in the menu. Set-up by the console, said: the thief's pickpocket and sneak at 100, and 30 gold in the person's
# pockets in both games (each game rolls its own). A theft the game rolled as failed is tried again on the next person; none
# that worked is a rig fault, for nothing was taken.

PICK_TRIES=${PICK_TRIES:-4}
PICK_NEAR=${PICK_NEAR:-4000}    # u: how far people are looked for
# Tried in turn (coc: console placement, said) when nobody lives near both where the step begins: interiors whose
# keepers live there (the Sleeping Giant's and the Bannered Mare's innkeepers).
PICK_CELLS=${PICK_CELLS:-"RiverwoodSleepingGiantInn WhiterunBanneredMare"}
PICK_FIND_WAIT=${PICK_FIND_WAIT:-15}  # s at most: after a coc, asked again each second for the people there (loaded as the cell is)
PICK_CRIME_FACTION=${PICK_CRIME_FACTION:-000267EA}  # Skyrim.esm's CrimeFactionWhiterun (Riverwood's hold, and Whiterun's)

# pick_calm <thief> <person>: after a try, nobody left fighting a player over it. A theft the game caught is a crime in
# the thief's game (+759B90 to the alarm, +6827E0): the person and those who saw it fight the thief there, and the
# thief's bounty brings the guards. Left so, in run B of f10 a person (0001348C, most likely over a caught try) fought the VM's
# player through the drops step after, downed it six times, and its copy's swings downed the host's player beside it.
# Set-up (console, said): the person out of its fight and its alarm in both games, the thief's bounty in the hold paid,
# and every NPC either game runs still fighting its player out of the fight (foes_off).
pick_calm() {
	local w foes=0
	for w in host vm; do
		dc $w "console $2.stopcombat" >/dev/null
		dc $w "console $2.stopcombatalarmonactor" >/dev/null
	done
	dc "$1" "console player.paycrimegold 0 0 $PICK_CRIME_FACTION" >/dev/null
	foes_off host; foes=$FOES_OFF; foes_off vm; foes=$((foes + FOES_OFF))
	say "pickpocket: set-up (console): $2 out of any fight and alarm in both games, the $1's bounty in the hold paid; $foes NPC(s) still fighting a player stopped"
}

# pick_people <host's loot near> <vm's loot near>: the living people (not creatures) loaded in both, nearest first
pick_people() {
	local line id
	while IFS= read -r line; do
		id=$(field ref "$line")
		pick_ok "$line" && pick_ok "$(loot_lines "$2" | grep "^ref=$id " | head -1)" && echo "$id"
	done < <(loot_lines "$1")
}
pick_ok() { [ "$(field kind "$1")" = npc ] && [ "$(field loaded "$1")" = 1 ] && [ "$(field creature "$1")" = 0 ] && [ "$(field runtime "$1")" = 0 ]; }

# pick_lost <inv before> <inv after>: "item count" of each plain item there are fewer of, one a line
pick_lost() {
	local id a b
	while IFS= read -r id; do
		a=$(loot_count "$1" "$id"); b=$(loot_count "$2" "$id")
		is_num "$a" && is_num "$b" && [ "$b" -lt "$a" ] && echo "$id $((a - b))"
	done < <(tr ' ' '\n' <<<"${1#* | }" | cut -d: -f1)
}

# pick_once <thief> <watcher> <person>: 0 when it was judged, 1 when nothing was taken
pick_once() {
	local thief=$1 watcher=$2 who=$3 w before wbefore after lost item n had ticks0 ticks1 r
	for w in host vm; do
		r=$(dc $w "console $who.additem $LOOT_GOLD_ID 30")
		[ "$r" = ran ] || { rig_fault input "$w: 30 gold in $who's pockets (console, set-up)" "$r"; return 1; }
	done
	sleep 1
	gait_sneaking "$thief" 1 || { rig_fault input "$thief: sneaks" "the left stick press did not take ($(gait_why "$thief"))"; return 1; }
	before=$(dc "$thief" "loot inv $who"); wbefore=$(dc "$watcher" "loot inv $who")
	r=$(dc "$thief" "use $who")
	if ! wait_until 5 _loot_menu "$thief" "$who"; then
		echo "     $thief: no pockets opened for $who ($r; $(dc "$thief" where | grep -o 'menus=[^ ]*'))"
		shut_menus "$thief"; return 1  # B only while a menu is up (steps.sh WORK_MENUS)
	fi
	ticks0=$(field ticks "$(dc "$watcher" status)"); sleep 1
	dc "$thief" 'pad button a' >/dev/null; sleep 1.5
	ticks1=$(field ticks "$(dc "$watcher" status)")
	shut_menus "$thief"  # the pockets, unless a theft caught shut them already
	after=$(dc "$thief" "loot inv $who")
	read -r item n < <(pick_lost "$before" "$after")
	[ -n "${item:-}" ] || { echo "     $thief: nothing taken from $who (caught, or the press did not take)"; return 1; }
	pass "$thief: picks $who's pockets" "$n of $item"
	expect_ge "$watcher: its game goes on while the $thief is in the menu (ticks)" "$((ticks1 - ticks0))" 30
	had=$(loot_count "$wbefore" "$item")
	[ "${had:-0}" -gt 0 ] || { echo "     $watcher: its $who never had $item (each game rolls its own pockets): tried again"; return 1; }
	loot_expect "$watcher: the $n of $item is out of $who's pockets there too, while they live" "$watcher" "$who" "$item" $((had > n ? had - n : 0))
	expect_eq "$watcher: $who is alive" "$(field kind "$(loot_lines "$(dc "$watcher" "loot near 20000")" | grep "^ref=$who " | head -1)")" npc
	return 0
}

# pick_here: PICK_PEOPLE, the people living near both players now (pick_people); 1 when there are none
pick_here() { PICK_PEOPLE=$(pick_people "$(dc host "loot near $PICK_NEAR")" "$(dc vm "loot near $PICK_NEAR")"); [ -n "$PICK_PEOPLE" ]; }
# pick_find: people near both: here, or in each of PICK_CELLS in turn (both put there with coc, said; PICK_MOVED set);
# 1 when none has any
PICK_MOVED=""
pick_find() {
	local cell
	pick_here && return 0
	for cell in $PICK_CELLS; do
		doors_coc "$cell" || continue
		PICK_MOVED=1
		wait_until "$PICK_FIND_WAIT" pick_here && return 0
		warn "both: a living person near both players in $cell" "none within $PICK_NEAR u"
	done
	return 1
}

step_pickpocket() {
	local thief watcher who people tries done
	section "pickpocket: what a player picks from a living person's pockets is gone in the other's game"
	for thief in vm host; do
		watcher=$(other "$thief"); tries=0; done=""
		dc "$thief" 'console player.setav pickpocket 100' >/dev/null; dc "$thief" 'console player.setav sneak 100' >/dev/null
		pick_find || { rig_setup state "both: a living person near both players" "none within $PICK_NEAR u here nor in $PICK_CELLS"; break; }
		people=$PICK_PEOPLE
		for who in $people; do
			[ $((tries += 1)) -le "$PICK_TRIES" ] || break
			if pick_once "$thief" "$watcher" "$who"; then done=1; fi
			pick_calm "$thief" "$who"
			[ -z "$done" ] || break
		done
		[ -n "$done" ] || rig_fault input "$thief: picks a pocket" "nothing taken in $PICK_TRIES tries"
		stand_up "$thief" || rig_fault input "$thief: stands up again" "menus shut and the left stick clicked, still: $(stand_why "$thief")"
	done
	[ -z "$PICK_MOVED" ] || doors_coc "$SMOKE_CELL"
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init picktest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	P='kind=npc loaded=1 items=4 shared=3 vendor=0 storage=0 runtime=0 owned=0 creature=0 essential=1 dist=90 at=(1,2,3)'
	H="near=3 | ref=000000A1 ${P/creature=0/creature=1} | ref=000000A2 $P | ref=000000A3 $P"
	t "pick_people: people in both, no creature" "$(pick_people "$H" "near=2 | ref=000000A3 $P | ref=000000A1 $P")" 000000A3
	A='ref=000000A2 items=2 | 0000000F:42:misc:shared 00012EB7:1:weapon:shared'
	t "pick_lost: the gold" "$(pick_lost "$A" "${A/:42:/:12:}")" "0000000F 30"
	t "pick_lost: nothing" "$(pick_lost "$A" "$A")" ""
	t "pick_lost: the last one of it" "$(pick_lost "$A" 'ref=000000A2 items=1 | 0000000F:42:misc:shared')" "00012EB7 1"
	# pick_find: nobody here, the first cell empty too, the second has a person: both put there, a WARN for the first
	find_fake() { ( FC=""; wait_until() { local t=$1; shift; "$@"; }; doors_coc() { FC=$1; }; warn() { echo "WARN $1"; }
		dc() { [ "$FC" = B ] && echo "near=1 | ref=000000A2 $P" || echo "near=0"; }
		PICK_CELLS="A B"; pick_find && echo "found $PICK_PEOPLE in $FC moved=$PICK_MOVED" ); }
	t "pick_find: tried in each of PICK_CELLS until both find a person" "$(find_fake | tr '\n' ';')" "WARN both: a living person near both players in A;found 000000A2 in B moved=1;"
	# pick_calm: the person out of its fight and alarm in both games, the thief's bounty paid, and the vm's NPC still on
	# its player (role=run combat=1 targetsUs=1) stopped; none of the host's
	calm_fake() { ( dc() { case "$2" in
			'npcs list') [ "$1" = vm ] && echo "npcs n=2 | 0001348C local=0001348C role=run combat=1 | 0001348A local=0001348A role=run combat=0" || echo "npcs n=0" ;;
			'npcs 0001348C') echo "0001348C targetsUs=1" ;;
			console*) echo "$1:${2#console }" >&2; echo ran ;;
		esac; }; say() { echo "SAY $*" >&2; }; pick_calm vm 0001348C ) 2>&1 | tr '\n' ';'; }
	t "pick_calm: the person calmed in both, the thief's bounty paid, a foe still on a player stopped" "$(calm_fake)" "host:0001348C.stopcombat;host:0001348C.stopcombatalarmonactor;vm:0001348C.stopcombat;vm:0001348C.stopcombatalarmonactor;vm:player.paycrimegold 0 0 000267EA;vm:0001348C.stopcombat;SAY set-up (console): 1 NPC(s) the vm runs still fought its player: out of the fight (stopcombat): 0001348C;SAY pickpocket: set-up (console): 0001348C out of any fight and alarm in both games, the vm's bounty in the hold paid; 1 NPC(s) still fighting a player stopped;"
	rm -rf "$d"; exit $bad
fi
