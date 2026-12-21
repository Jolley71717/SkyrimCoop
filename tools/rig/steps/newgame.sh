#!/bin/bash
# steps/newgame.sh: the rig step `newgame` (docs/DESIGN.md, "Start new with friends"), sourced by steps.sh. Both games go
# to the main menu; the host opens the waiting room of a new game together through the F1 menu, the VM joins and says
# ready through its menu, the host starts it, and each game starts its own new game and plays its own opening, apart from
# the session's world. Not run in two games yet; the fast lane's startnew and startnew-friend drive one real game.
#
#   step_newgame                                 the step (only when named: OPTIN_STEPS)
#   bash tools/rig/steps/newgame.sh selftest     its reading and its checks with both games faked (CI runs it)
#
# Opt-in: a new game's opening saves by itself (its own RequestSave and RequestAutoSave), in both games' Saves folders,
# which the maintainer agrees to before it runs by default. The plugin logs those as "Save: saving in the opening", not
# as a player's saves, which are what the final step's "the host never saved" is about. The host loads no save here.
#   1. Both out of the session, both at the main menu (`mainmenu` from a world: the input).
#   2. The host's menu offers a new game together at the main menu; choosing it hosts and opens the room (page room).
#   3. The VM joins (by lobby id, as the join step) and finds the room in its menu: both members listed; the host's start
#      is off while the VM is not ready; the VM says ready (its menu), the host's start comes on and the host starts.
#   4. Both games start a new game for the same run (dev `newgame`: run=), are in the world and in the opening
#      (opening=1), apart (session apart=1) and with nobody of the other game in it (players=0).
#   5. Both race menus open by the opening's own scenes (up to NEWGAME_RIDE); the VM closes its first and goes on while
#      the host's is open: nobody is held.
#   6. The VM's opening ends first (set-up: `console setstage MQ101 900`, as the way out of the cave does): it is in the
#      world, the host still apart, and nothing of it reaches the host's opening (still opening=1, not completed) for
#      NEWGAME_APART s: the VM's MQ102 is past the stage that ends MQ101.
#   7. The host's ends: both in one world, one friend each.
#   8. No NPC death said or sent to a runner in either game during the step.
#   9. Both put in SMOKE_CELL (coc, console placement): each draws the other (the mirror check); the host loaded no save.

NEWGAME_LOAD=${NEWGAME_LOAD:-180}    # s: from the host's start to both games in the world (a new game loads)
NEWGAME_RIDE=${NEWGAME_RIDE:-600}    # s: from there to the race menu open in both (the ride, the yard, the list)
NEWGAME_APART=${NEWGAME_APART:-30}   # s: the host's opening goes on this long with the VM out of its own

ng_field() { field "$2" "$(dc "$1" newgame)"; }                    # ng_field <who> <key>
ng_session() { field "$2" "$(dc "$1" 'session status')"; }         # ng_session <who> <key>
_ng_out() { ! in_world "$1"; }
_ng_members() { [ "$(ng_field "$1" members)" = "$2" ]; }
_ng_ready() { [ "$(ng_field "$1" ready)" = "$2" ]; }
_ng_run() { local r; r=$(ng_field "$1" run); is_num "$r" && [ "$r" -gt 0 ] && in_world "$1"; }
_ng_both() { local f=$1; shift; "$f" host "$@" && "$f" vm "$@"; }  # _ng_both <check> [args]: the check of each game
_ng_opening() { [ "$(ng_field "$1" opening)" = 1 ]; }
_ng_racemenu() { [ "$(ng_field "$1" racemenu)" = 1 ]; }
_ng_no_racemenu() { ! _ng_racemenu "$1"; }
_ng_apart() { [ "$(ng_session "$1" apart)" = 1 ]; }
_ng_in() { [ "$(ng_session "$1" apart)" = 0 ]; }
_ng_friend() { _ng_in "$1" && [ "$(ng_session "$1" players)" = 1 ]; }
_ng_menu_on() { menu_on "$2" "$(dc "$1" menu)"; }
_ng_page() { menu_is "$1" page "$2"; }

# ng_to_main <who>: that game at its main menu (mainmenu from a world); 1 when not
ng_to_main() {
	local r
	if in_world "$1"; then
		r=$(dc "$1" mainmenu)
		[ "$r" = ok ] || { rig_broken input "$1: to the main menu (mainmenu: the input)" "replied '$r'"; return 1; }
		wait_until 60 _ng_out "$1" || { rig_fault input "$1: to the main menu (mainmenu: the input)" "still in the world: $(dc "$1" where | cut -c1-120)"; return 1; }
	fi
	pass "$1: at the main menu" "$(dc "$1" where | cut -c1-80)"
}

# ng_room: the host opens the room through its menu, the VM joins, finds it and says ready; the host starts
ng_room() {
	local m r
	menu_open host || return 1
	m=$(dc host menu)
	if menu_has together "$m" && menu_on together "$m"; then pass "host: the main menu offers a new game together" "$(cut -c1-120 <<<"$m")"
	else fail "host: the main menu offers a new game together" "$(cut -c1-200 <<<"$m")"; return 1; fi
	menu_choose host together || { rig_fault input "host: chooses a new game together (arrows, Enter)" "$(dc host menu | cut -c1-200)"; return 1; }
	if wait_until 30 _ng_page host room && wait_until 60 lobby_open; then pass "host: hosts and shows the waiting room" "$(dc host newgame | cut -c1-100)"
	else fail "host: hosts and shows the waiting room" "menu: $(dc host menu | cut -c1-120); session: $(dc host 'session status' | cut -c1-100)"; return 1; fi
	wait_until 10 eval '[ "$(ng_field host room)" = open ]' || { fail "host: the room is open" "$(dc host newgame | cut -c1-160)"; return 1; }
	r=$(vm_join) || { fail "the VM joins the host's session from its main menu" "$r"; return 1; }
	if wait_until 90 joined_both; then pass "the VM joins the host's session from its main menu" "vm: $(dc vm 'session status' | cut -c1-80)"
	else fail "the VM joins the host's session from its main menu" "vm: $(dc vm 'session status' | cut -c1-120)"; return 1; fi
	if wait_until 20 _ng_both _ng_members 2; then pass "both: the room lists both players" "host: $(dc host newgame | cut -c1-80)"
	else fail "both: the room lists both players" "host: $(dc host newgame | cut -c1-120); vm: $(dc vm newgame | cut -c1-120)"; return 1; fi
	menu_open vm || return 1
	menu_choose vm room && wait_until 10 _ng_page vm room || { fail "vm: its menu shows the room" "$(dc vm menu | cut -c1-200)"; return 1; }
	m=$(dc vm menu)
	if menu_has member:0 "$m" && menu_has member:1 "$m" && menu_has ready "$m" && ! menu_has start "$m"; then pass "vm: the room lists both, with ready and no start" "$(cut -c1-160 <<<"$m")"
	else fail "vm: the room lists both, with ready and no start" "$(cut -c1-200 <<<"$m")"; fi
	if _ng_menu_on host start; then fail "host: start is off while the VM is not ready" "$(dc host menu | cut -c1-200)"
	else pass "host: start is off while the VM is not ready" "$(dc host menu | grep -o 'rows=.*' | cut -c1-120)"; fi
	menu_choose vm ready || { rig_fault input "vm: chooses ready (arrows, Enter)" "$(dc vm menu | cut -c1-200)"; return 1; }
	if wait_until 10 _ng_ready host 1 && wait_until 10 _ng_menu_on host start; then pass "vm: says ready; the host's start comes on" "$(dc host newgame | cut -c1-100)"
	else fail "vm: says ready; the host's start comes on" "host: $(dc host newgame | cut -c1-120); menu: $(dc host menu | cut -c1-160)"; return 1; fi
	menu_choose host start || { rig_fault input "host: chooses start (arrows, Enter)" "$(dc host menu | cut -c1-200)"; return 1; }
	pass "host: starts the new game together (its menu)" ""
}

# ng_opening: both start a new game for one run, each in its own opening, apart
ng_opening() {
	local w r
	if wait_until "$NEWGAME_LOAD" _ng_both _ng_run; then
		r=$(ng_field host run)
		expect_eq "both: started a new game for the same run" "$(ng_field vm run)" "$r"
	else fail "both: a new game started in each game, in the world" "host: $(dc host newgame | cut -c1-160); vm: $(dc vm newgame | cut -c1-160)"; return 1; fi
	for w in host vm; do
		menu_shut "$w"
		if wait_until 60 _ng_opening "$w" && _ng_apart "$w"; then pass "$w: in its own opening, apart from the session's world" "$(dc "$w" newgame | cut -c1-160)"
		else fail "$w: in its own opening, apart from the session's world" "$(dc "$w" newgame | cut -c1-160); $(dc "$w" 'session status' | cut -c1-200)"; return 1; fi
		expect_eq "$w: nobody of the other game is in it" "$(ng_session "$w" players)" 0
	done
}

# ng_character: both race menus open by the opening's own scenes; the first to close its goes on
ng_character() {
	if wait_until "$NEWGAME_RIDE" _ng_both _ng_racemenu; then pass "both: the race menu opens (at the gate)" ""
	else fail "both: the race menu opens (at the gate)" "host: $(dc host newgame | cut -c1-200); vm: $(dc vm newgame | cut -c1-200)"; return 1; fi
	[ "$(dc vm 'newgame racemenu close')" = closing ] || { rig_broken input "vm: closes its race menu (newgame racemenu close)" "$(dc vm newgame | cut -c1-160)"; return 1; }
	if wait_until 30 _ng_no_racemenu vm && _ng_racemenu host; then pass "vm: made its character and goes on while the host makes theirs" "$(dc vm newgame | cut -c1-200)"
	else fail "vm: made its character and goes on while the host makes theirs" "vm: $(dc vm newgame | cut -c1-200); host: $(dc host newgame | cut -c1-200)"; fi
	[ "$(dc host 'newgame racemenu close')" = closing ] || { rig_broken input "host: closes its race menu (newgame racemenu close)" "$(dc host newgame | cut -c1-160)"; return 1; }
}

# ng_meet: the VM out first, the host's opening untouched by it; then the host out, both in one world
ng_meet() {
	dc vm 'console setstage MQ101 900' >/dev/null
	if wait_until 90 _ng_in vm; then pass "vm: out of its opening and in the session's world (set-up: MQ101 900)" "$(dc vm 'session status' | cut -c1-200)"
	else fail "vm: out of its opening and in the session's world (set-up: MQ101 900)" "$(dc vm newgame | cut -c1-200)"; return 1; fi
	sleep "$NEWGAME_APART"
	if _ng_opening host && _ng_apart host && [ "$(ng_field host completed)" = 0 ]; then pass "host: its opening goes on, untouched by a friend who is out" "$(dc host newgame | cut -c1-200)"
	else fail "host: its opening goes on, untouched by a friend who is out" "$(dc host newgame | cut -c1-200)"; fi
	dc host 'console setstage MQ101 900' >/dev/null
	if wait_until 90 _ng_both _ng_friend; then pass "both: out of the opening, in one world" "host: $(dc host 'session status' | cut -c1-160)"
	else fail "both: out of the opening, in one world" "host: $(dc host 'session status' | cut -c1-200); vm: $(dc vm 'session status' | cut -c1-200)"; return 1; fi
}

step_newgame() {
	section "newgame: a new game together: the room, the start in both, each its own opening, and together after it"
	local w n
	log_mark host; log_mark vm
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	for w in host vm; do ng_to_main "$w" || return; done
	ng_room && ng_opening && ng_character && ng_meet
	for w in host vm; do
		menu_shut "$w"
		n=$(log_since_mark "$w" "Save: saving in the opening" | wc -l)
		echo "     $w: the opening's own saves in the step: $n"
		expect_zero "$w: no death relayed in the opening (its scripts' kills stay in each game)" \
			"$(log_since_mark "$w" 'NPCs: [0-9A-F]+.* died here \(killer: player|sent to its runner as a death' | wc -l)"
	done
	for w in host vm; do place "$w" "newgame: $w in $SMOKE_CELL (coc: console placement)" || true; done
	mirror_inline mirror_players "newgame: after the opening"
	no_host_load "newgame: "
	if wait_until 60 joined_both; then pass "both: still in one session" "$(dc host 'session status' | cut -c1-80)"
	else rig_fault state "both: still in one session" "host: $(dc host 'session status' | cut -c1-100); vm: $(dc vm 'session status' | cut -c1-100)"; fi
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d) || exit 1; CHECKS=$d; A_OUT=$d/run; a_init newgametest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	wait_until() { "${@:2}"; }; sleep() { :; }
	log_mark() { :; }; log_since_mark() { :; }; no_host_load() { pass "${1}the host's game loaded no save" ""; }
	vm_join() { : >"$d/joined"; }; lobby_open() { [ -e "$d/hosting" ]; }; joined_both() { [ -e "$d/joined" ]; }
	place() { : >"$d/$1.world"; pass "$2" ""; }; mirror_inline() { :; }
	# The fake: each game's world, menu and opening in files, a new folder a run. MODE: ok, shared (the friend is in the
	# opening's world), ended (a friend who is out ends the host's opening: MQ102's stage 10 followed into it).
	menu_reply() {
		local w=$1 page rows=""; page=$(cat "$d/$w.page" 2>/dev/null || echo main)
		case $page in
			main) rows="host(off),together,friends(off),address,settings,back"; [ -e "$d/joined" ] && [ "$w" = vm ] && rows="room,leave,settings,back" ;;
			room) rows="member:0,member:1"; if [ "$w" = host ]; then [ -e "$d/ready" ] && rows+=",start" || rows+=",start(off)"; else rows+=",ready"; fi; rows+=",back" ;;
		esac
		local focus; focus=$(cat "$d/$w.focus" 2>/dev/null || echo "${rows%%[,(]*}")
		echo "open=$([ -e "$d/$w.open" ] && echo 1 || echo 0) page=$page focus=$focus top=0 typing=0 rows=$rows"
	}
	newgame_reply() {
		local w=$1 run=0 room=closed members=0 ready=0 opening=0 completed=0 rm=0
		[ -e "$d/hosting" ] && room=open && members=1; [ -e "$d/joined" ] && members=2; [ -e "$d/ready" ] && ready=1
		if [ -e "$d/started" ]; then
			room=started; run=1; opening=1
			[ -e "$d/$w.closed" ] || rm=1
			if [ -e "$d/$w.out" ] || { [ "$MODE" = ended ] && [ -e "$d/vm.out" ]; }; then opening=0; completed=1; fi
		fi
		echo "room=$room members=$members ready=$ready run=$run opening=$opening completed=$completed racemenu=$rm"
	}
	dc() {
		local w=$1
		case "$2" in
			where) if [ -e "$d/$w.world" ]; then echo "cell=00000000 world=0000003C pos=(1,2,3) modal=0"; else echo "menus=Main_Menu modal=0"; fi ;;
			mainmenu) rm -f "$d/$w.world"; echo ok ;;
			menu) menu_reply "$w" ;;
			"menu open") : >"$d/$w.open"; rm -f "$d/$w.focus" ;;
			"menu close") rm -f "$d/$w.open" ;;
			"menu press"*)
				local r f; r=$(menu_reply "$w"); f=$(field focus "$r")
				for k in ${2#menu press }; do
					case $k in
						down) f=$(menu_ids "$r" | awk -v f="$f" 'p { print; exit } $0 == f { p = 1 }'); echo "$f" >"$d/$w.focus" ;;
						up) f=$(menu_ids "$r" | awk -v f="$f" '$0 == f { print q; exit } { q = $0 }'); echo "$f" >"$d/$w.focus" ;;
						select) case $f in
								together) : >"$d/hosting"; echo room >"$d/$w.page"; rm -f "$d/$w.focus" ;;
								room) echo room >"$d/$w.page"; rm -f "$d/$w.focus" ;;
								ready) : >"$d/ready" ;;
								start) : >"$d/started"; : >"$d/host.world"; : >"$d/vm.world" ;;
							esac ;;
					esac
				done
				menu_reply "$w" ;;
			newgame) newgame_reply "$w" ;;
			"newgame racemenu close") : >"$d/$w.closed"; echo closing ;;
			"session status")
				local n=1 apart=0
				[ -e "$d/started" ] && [ ! -e "$d/$w.out" ] && apart=1
				[ -e "$d/started" ] && [ "$MODE" != shared ] && { [ ! -e "$d/host.out" ] || [ ! -e "$d/vm.out" ]; } && n=0
				echo "role=host welcomed=1 connection=up players=$n apart=$apart" ;;
			"console setstage MQ101 900") : >"$d/$w.out"; echo ran ;;
			*) echo "" ;;
		esac
	}
	run() { MODE=$1; d=$(mktemp -d -p "$CHECKS") || return 1; : >"$d/host.world"; : >"$d/vm.world"; step_newgame; }
	n() { grep -c "^$1" <<<"$o"; }
	o=$(run ok); t "newgame: the whole way: no fail" "$(n FAIL) $(n RIG)" "0 0"
	t "newgame: the whole way: it meets at the end" "$(grep -c '^PASS.*both: out of the opening, in one world' <<<"$o")" 1
	o=$(run shared); t "newgame: a friend in the opening's world fails in each game" "$(grep -c '^FAIL.*nobody of the other game' <<<"$o")" 2
	o=$(run ended); t "newgame: an opening ended by the friend who is out fails" "$(grep -c '^FAIL.*untouched by a friend' <<<"$o")" 1
	rm -rf "${CHECKS:?}"; exit $bad
fi
