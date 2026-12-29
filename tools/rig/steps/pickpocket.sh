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
#
# Then, on the same person: the thief slips gold into the open pockets (pick_plant: the menu opened as above, the store
# made by the dev channel's call, for the menu's own list of the player's things is not read here), and it is in them in
# the other game too, once. Last, a theft that is caught (pick_caught): nothing leaves the pockets in either game, the
# other game hears of no move, and the thief's bounty comes once, the other player's not at all. Caught for sure: the game
# holds a try's chance between its settings fPickPocketMinChance and fPickPocketMaxChance (+41D860) and catches the thief
# when a roll of 0 to 99 is not below it (+759B90), so both are 0 for that try (console, said) and 0 and 90, the game's own, after.

PICK_TRIES=${PICK_TRIES:-4}
PICK_NEAR=${PICK_NEAR:-4000}    # u: how far people are looked for
# Tried in turn (coc: console placement, said) when nobody lives near both where the step begins: interiors whose
# keepers live there (the Sleeping Giant's and the Bannered Mare's innkeepers).
PICK_CELLS=${PICK_CELLS:-"RiverwoodSleepingGiantInn WhiterunBanneredMare"}
PICK_FIND_WAIT=${PICK_FIND_WAIT:-15}  # s at most: after a coc, asked again each second for the people there (loaded as the cell is)
PICK_BOUNTY=${PICK_BOUNTY:-25}      # iCrimeGoldPickpocket: the bounty one caught try brings
PICK_PLANT=${PICK_PLANT:-3}         # gold slipped in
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

# pick_open <thief> <person>: the thief sneaks and opens the person's pockets; 1 (nothing left open) when they did not open
pick_open() {
	local r
	gait_sneaking "$1" 1 || { rig_fault input "$1: sneaks" "the left stick press did not take ($(gait_why "$1"))"; return 1; }
	r=$(dc "$1" "use $2")
	wait_until 5 _loot_menu "$1" "$2" && return 0
	shut_menus "$1"; PICK_WHY="no pockets opened for $2 ($r)"; return 1
}

# pick_plant <thief> <watcher> <person>: gold slipped into the open pockets is in them in both games, once
pick_plant() {
	local thief=$1 watcher=$2 who=$3 n=$PICK_PLANT g=$LOOT_GOLD_ID t0 w0 heard0 r
	loot_give "$thief" "$g" "$n" || return
	t0=$(loot_n "$thief" "$who" "$g"); w0=$(loot_n "$watcher" "$who" "$g"); heard0=$(field heard "$(dc "$watcher" loot)")
	is_num "$t0" && is_num "$w0" && is_num "$heard0" || { rig_fault state "both: read $who's pockets" "gold '$t0' and '$w0', heard '$heard0'"; return; }
	pick_open "$thief" "$who" || { rig_fault input "$thief: opens $who's pockets to slip gold in" "$PICK_WHY"; return; }
	r=$(dc "$thief" "loot put $who $g $n")
	shut_menus "$thief"
	[ "$r" = "put $n" ] || { rig_fault input "$thief: slips $n gold into $who's pockets" "'loot put' replied '$r'"; return; }
	loot_own "$thief: slips $n gold into $who's pockets" "$thief" "$who" "$g" $((t0 + n)) || return
	loot_expect "$watcher: the $n gold the $thief slipped in is in $who's pockets there too" "$watcher" "$who" "$g" $((w0 + n)) || return
	sleep "$LOOT_WAIT"
	expect_eq "$watcher: ... and came once" "$(loot_n "$watcher" "$who" "$g") gold, $(($(field heard "$(dc "$watcher" loot)") - heard0)) move" "$((w0 + n)) gold, 1 move"
}

# pick_chance <thief> <min> <max>: the bounds of a try's chance in that game (console, set-up); 1 when it did not take
pick_chance() {
	[ "$(dc "$1" "console setgs fPickPocketMinChance $2")" = ran ] && [ "$(dc "$1" "console setgs fPickPocketMaxChance $3")" = ran ]
}
pick_bounty() { field bounty "$(dc "$1" peace)"; }
_pick_blamed() { local b; b=$(pick_bounty "$1"); is_num "$b" && [ "$b" -gt "$2" ]; }

# pick_caught <thief> <watcher> <person>: a try the game catches moves nothing and is told as nothing
pick_caught() {
	local thief=$1 watcher=$2 who=$3 b0 wb0 before wbefore sent0 heard0 i caught=""
	b0=$(pick_bounty "$thief"); wb0=$(pick_bounty "$watcher")
	before=$(dc "$thief" "loot inv $who"); wbefore=$(dc "$watcher" "loot inv $who")
	sent0=$(field sent "$(dc "$thief" loot)"); heard0=$(field heard "$(dc "$watcher" loot)")
	is_num "$b0" && is_num "$wb0" && is_num "$sent0" && is_num "$heard0" && [[ $before == ref=*" | "* && $wbefore == ref=*" | "* ]] ||
		{ rig_fault state "both: read $who's pockets and the bounties" "bounty '$b0' and '$wb0', sent '$sent0', heard '$heard0', $(cut -c1-60 <<<"$before")"; return; }
	pick_chance "$thief" 0 0 || { rig_fault input "$thief: every try is caught (console setgs, set-up)" "the console did not run it"; pick_chance "$thief" 0 90; return; }
	if pick_open "$thief" "$who"; then
		for i in 1 2; do  # a stack over five asks how many first: a second press answers it
			_loot_menu "$thief" "$who" || break
			sleep 1; dc "$thief" 'pad button a' >/dev/null
			if wait_until 3 _pick_blamed "$thief" "$b0"; then caught=1; break; fi
		done
		shut_menus "$thief"
	fi
	pick_chance "$thief" 0 90 || rig_fault input "$thief: the game's own chances again (console setgs)" "the console did not run it"
	if [ -z "$caught" ]; then
		# No bounty: nobody was caught, or the mod let a theft through. The pockets say which.
		[ "$(dc "$thief" "loot inv $who")" = "$before" ] && rig_fault input "$thief: is caught at $who's pockets" "no bounty came (${PICK_WHY:-the press did not take})" ||
			fail "$thief: is caught at $who's pockets" "no bounty, and what they hold changed: $(dc "$thief" "loot inv $who" | cut -c1-160)"
		return
	fi
	pass "$thief: is caught at $who's pockets" "its bounty rose from $b0"
	sleep "$LOOT_WAIT"
	expect_eq "$thief: the bounty for one try, once" "$(pick_bounty "$thief")" $((b0 + PICK_BOUNTY))
	expect_eq "$watcher: its player is blamed for nothing" "$(pick_bounty "$watcher")" "$wb0"
	expect_eq "$thief: nothing left $who's pockets" "$(dc "$thief" "loot inv $who")" "$before"
	expect_eq "$watcher: nothing left $who's pockets there" "$(dc "$watcher" "loot inv $who")" "$wbefore"
	expect_eq "$thief: told the session of no move" "$(field sent "$(dc "$thief" loot)")" "$sent0"
	expect_eq "$watcher: heard of no move" "$(field heard "$(dc "$watcher" loot)")" "$heard0"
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
			if pick_once "$thief" "$watcher" "$who"; then
				done=1
				pick_plant "$thief" "$watcher" "$who"
				PICK_WHY=""; pick_caught "$thief" "$watcher" "$who"  # last: the person fights the thief after it
			fi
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

	# pick_plant and pick_caught, both games faked: host the thief, vm the watcher. F_BUG is what a broken mod (or rig) does.
	sleep() { :; }; lock_keepalive() { :; }; gait_sneaking() { :; }; shut_menus() { echo 0 >"$d/menu"; }
	n() { cat "$d/$1"; }; add() { echo $(($(n "$1") + $2)) >"$d/$1"; }
	inv() { echo "ref=000000A2 items=2 | 0000000F:$(n "$1"):misc:shared 00012EB7:1:weapon:shared"; }
	dc() {
		case "$1 $2" in
			"host loot inv 14") echo "ref=00000014 items=1 | 0000000F:$(n bag):misc:shared" ;;
			"host loot inv 000000A2") inv hg ;;
			"vm loot inv 000000A2") inv vg ;;
			"host loot") echo "sent=$(n sent) heard=0 menu=$([ "$(n menu)" = 1 ] && echo 000000A2 || echo 00000000)" ;;
			"vm loot") echo "sent=0 heard=$(n heard) menu=00000000" ;;
			"host peace") echo "peace hooks=- bounty=$(n hb) x=1" ;;
			"vm peace") echo "peace hooks=- bounty=$(n vb) x=1" ;;
			"host console player.additem"*) add bag 3; echo ran ;;
			"host console setgs fPickPocketMaxChance"*) echo "${2##* }" >"$d/chance"; echo ran ;;
			"host console setgs"*) echo ran ;;
			"host use 000000A2") [ "$F_BUG" = shut ] || echo 1 >"$d/menu"; echo used ;;
			"host loot put 000000A2 0000000F 3")
				add bag -3; add hg 3; add sent 1; echo "put 3"
				case $F_BUG in lost) ;; twice) add vg 3; add vg 3; add heard 2 ;; echoed) add vg 3; add heard 2 ;; *) add vg 3; add heard 1 ;; esac ;;
			"host pad button a")
				[ "$(n chance)" = 0 ] && [ "$(n menu)" = 1 ] || return 0
				case $F_BUG in nopress) return 0 ;; through) add hg -1; return 0 ;; esac
				add hb 25; echo 0 >"$d/menu"
				case $F_BUG in took) add hg -1 ;; gone) add vg -1 ;; told) add sent 1 ;; heard) add heard 1 ;; doubled) add hb 25 ;; both) add vb 25 ;; esac ;;
			*) echo "error: the fake has no '$1 $2'" ;;
		esac
	}
	# verdicts <bug>: each verdict of the two checks but PASS, by its label; "clean" when there is none
	verdicts() {
		F_BUG=$1; echo 40 >"$d/hg"; echo 40 >"$d/vg"; for k in bag sent heard hb vb menu; do echo 0 >"$d/$k"; done; echo 90 >"$d/chance"; PICK_WHY=""
		: >"$A_RESULTS"; section "pickpocket: $1" >/dev/null
		pick_plant host vm 000000A2 >/dev/null; pick_caught host vm 000000A2 >/dev/null
		awk -F'\t' '$1 != "PASS" { print $1 " " $3 } $1 == "PASS" { p++ } END { print p + 0 " passed" }' "$A_RESULTS" | tr '\n' ';'; n chance
	}
	OK_ALL="10 passed;90"
	t "plant and caught: a mod that does both right: every check made and passed, the chances put back" "$(verdicts none)" "$OK_ALL"
	t "plant: the gold never comes there" "$(verdicts lost)" "FAIL vm: the 3 gold the host slipped in is in 000000A2's pockets there too;8 passed;90"
	t "plant: it comes twice" "$(verdicts twice)" "FAIL vm: the 3 gold the host slipped in is in 000000A2's pockets there too;8 passed;90"
	t "plant: the move comes twice" "$(verdicts echoed)" "FAIL vm: ... and came once;9 passed;90"
	t "caught: the item left all the same" "$(verdicts took)" "FAIL host: nothing left 000000A2's pockets;9 passed;90"
	t "caught: the other game took it out" "$(verdicts gone)" "FAIL vm: nothing left 000000A2's pockets there;9 passed;90"
	t "caught: the session was told" "$(verdicts told)" "FAIL host: told the session of no move;9 passed;90"
	t "caught: the other game heard a move" "$(verdicts heard)" "FAIL vm: heard of no move;9 passed;90"
	t "caught: the bounty came twice" "$(verdicts doubled)" "FAIL host: the bounty for one try, once;9 passed;90"
	t "caught: the other player is blamed too" "$(verdicts both)" "FAIL vm: its player is blamed for nothing;9 passed;90"
	t "caught: no bounty but something gone" "$(verdicts through)" "FAIL host: is caught at 000000A2's pockets;3 passed;90"
	t "caught: the press did not take is the rig's fault" "$(verdicts nopress)" "RIG host: is caught at 000000A2's pockets;3 passed;90"
	t "pockets that do not open are the rig's fault" "$(verdicts shut)" "RIG host: opens 000000A2's pockets to slip gold in;RIG host: is caught at 000000A2's pockets;0 passed;90"
	[ $bad -eq 0 ] && echo "pickpocket.sh selftest: all ok"
	rm -rf "$d"; exit $bad
fi
