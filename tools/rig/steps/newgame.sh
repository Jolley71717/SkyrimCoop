#!/bin/bash
# steps/newgame.sh: the rig step `newgame` (docs/DESIGN.md, "Start new with friends"), sourced by steps.sh. Both games go
# to the main menu; the host opens the waiting room of a new game together through the F1 menu, the VM joins and says
# ready through its menu, the host starts it, and each game starts its own new game and plays its own opening, apart from
# the session's world. Not run in two games yet; the fast lane's startnew and startnew-friend drive one real game.
#
#   step_newgame                                 the step (only when named: OPTIN_STEPS)
#   NEWGAME_LATE=1 ...                            the late joiner instead: the host starts alone, the VM joins after and begins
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
#      The VM's name is typed in its menu (keyboard), so the host hears the character's name in place of the Steam one.
#   5a. The VM leaves the session in its opening and joins again: still in it, apart, and the host's opening untouched.
#   5b. The host leaves in its opening: the VM's goes on and it is told what to do; the host hosts again from where it is, the
#      VM joins, both apart again. From here on the session does not know that the two began together.
#   6. The VM's opening ends first (set-up: `console setstage MQ101 900`, as the way out of the cave does): it is in the
#      world, the host still apart, and nothing of it reaches the host's opening (still opening=1, not completed) for
#      NEWGAME_APART s: the VM's MQ102 is past the stage that ends MQ101.
#   7. The host's ends: both in one world, one friend each. The VM's quests past Helgen are read before and after: what a
#      friend ahead of a host who hosted again keeps of its own (its stages may not go back).
#   8. No NPC death said or sent to a runner in either game during the step.
#   9. Both put in SMOKE_CELL (coc, console placement): each draws the other (the mirror check); the host loaded no save.

NEWGAME_LOAD=${NEWGAME_LOAD:-180}    # s: from the host's start to both games in the world (a new game loads)
NEWGAME_RIDE=${NEWGAME_RIDE:-600}    # s: from there to the race menu open in both (the ride, the yard, the list)
NEWGAME_APART=${NEWGAME_APART:-30}   # s: the host's opening goes on this long with the VM out of its own

NEWGAME_SETTLE=${NEWGAME_SETTLE:-20}  # s: after the host is out, for its quests to be said and made
NEWGAME_NAME=${NEWGAME_NAME:-Rigfriend}  # typed as the VM's character's name
NEWGAME_LATE=${NEWGAME_LATE:-0}
NEWGAME_AFTER="0004E50D 0002610A 0002BF9C"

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
_ng_renamed() { log_since_mark host 'Session: player [0-9]+ has another name now' | grep -q .; }
_ng_left() { [ "$(ng_field "$1" members)" = 1 ]; }                # nobody but the host in the session
_ng_alone() { [ "$(ng_session "$1" role)" = none ]; }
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

# ng_rejoin <label>: the VM in the session again, by the lobby
ng_rejoin() {
	local r
	wait_until 60 lobby_open || { rig_fault input "$1: the host's lobby is open" "$(dc host status | cut -c1-120)"; return 1; }
	r=$(vm_join) || { fail "$1: the VM joins again" "$r"; return 1; }
	if wait_until 90 joined_both; then pass "$1: the VM joins again" "$(dc vm 'session status' | cut -c1-100)"
	else fail "$1: the VM joins again" "$(dc vm 'session status' | cut -c1-120)"; return 1; fi
}

# ng_dropout: the VM out of the session in its opening and back in it
ng_dropout() {
	local s0 s1; s0=$(ng_field host stage)
	dc vm 'session leave' >/dev/null
	if wait_until 30 _ng_left host; then pass "host: hears the VM is gone from the opening" ""; else fail "host: hears the VM is gone from the opening" "$(dc host newgame | cut -c1-160)"; return 1; fi
	_ng_opening vm && pass "vm: its opening goes on out of the session" "$(dc vm newgame | cut -c1-160)" || fail "vm: its opening goes on out of the session" "$(dc vm newgame | cut -c1-160)"
	ng_rejoin "drop-out" || return 1
	if wait_until 20 _ng_both _ng_apart && _ng_both _ng_opening; then pass "both: apart in their openings after the VM came back" "host stage $s0, now $(ng_field host stage)"
	else fail "both: apart in their openings after the VM came back" "host: $(dc host newgame | cut -c1-160); vm: $(dc vm newgame | cut -c1-160)"; return 1; fi
	s1=$(ng_field host stage)
	if is_num "$s0" && is_num "$s1" && [ "$s1" -ge "$s0" ]; then pass "host: its opening did not go back" "$s0, $s1"; else fail "host: its opening did not go back" "'$s0', '$s1'"; fi
}

# ng_host_out: the host out in its opening, the VM told; the host hosts again from there
ng_host_out() {
	local r
	log_mark vm
	dc host 'session leave' >/dev/null
	if wait_until 60 _ng_alone vm; then pass "vm: out of the session with its host" "$(dc vm 'session status' | cut -c1-100)"
	else fail "vm: out of the session with its host" "$(dc vm 'session status' | cut -c1-120)"; return 1; fi
	r=$(log_since_mark vm 'NewGame: the host is gone: our player is told notice.lost_opening' | tail -1)
	if [[ $r == *notice.lost_opening* ]]; then pass "vm: is told that its game goes on and how to come back" "$(cut -c1-120 <<<"$r")"
	else fail "vm: is told that its game goes on and how to come back" "nothing of it in its log"; fi
	if _ng_both _ng_opening; then pass "both: their openings go on without a session" "$(dc vm newgame | cut -c1-160)"
	else fail "both: their openings go on without a session" "host: $(dc host newgame | cut -c1-160); vm: $(dc vm newgame | cut -c1-160)"; return 1; fi
	r=$(dc host 'session host'); [[ $r == hosting* ]] || { fail "host: hosts again from its opening" "$r"; return 1; }
	ng_rejoin "the host again" || return 1
	if wait_until 20 _ng_both _ng_apart; then pass "both: apart in the new session" "$(dc vm 'session status' | cut -c1-100)"
	else fail "both: apart in the new session" "host: $(dc host 'session status' | cut -c1-120); vm: $(dc vm 'session status' | cut -c1-120)"; return 1; fi
}

# ng_name: the VM's character named on its race menu's own way out (R, the name, Enter), else shut by command. 0 when named
ng_name() {
	dc vm 'keys press r 100' >/dev/null; sleep 2
	dc vm "keys type $NEWGAME_NAME" >/dev/null; sleep 1
	dc vm 'keys press enter 100' >/dev/null
	wait_until 10 _ng_no_racemenu vm
}

# ng_quests <who>: the stages of the quests that follow Helgen, as "id=stage ..."
ng_quests() {
	local q r out=""
	for q in $NEWGAME_AFTER; do r=$(field current "$(dc "$1" "quest $q")"); is_num "$r" && out+="$q=$r "; done
	echo "$out"
}
# ng_back <before> <after>: the quests whose stage is lower after, or gone
ng_back() {
	local e q a out=""
	for e in $1; do q=${e%%=*}; a=$(grep -oE "(^| )$q=[0-9]+" <<<"$2" | grep -oE '[0-9]+$'); { is_num "$a" && [ "$a" -ge "${e##*=}" ]; } || out+="$q:${e##*=}->${a:-none} "; done
	echo "$out"
}

# ng_late: the host starts alone; the VM joins after, finds its own new game in the room and begins it
ng_late() {
	local m r s0
	menu_open host && menu_choose host together && wait_until 30 _ng_page host room && wait_until 60 lobby_open || { rig_fault input "host: opens a waiting room" "$(dc host menu | cut -c1-200)"; return 1; }
	wait_until 10 _ng_menu_on host start && menu_choose host start || { fail "host: starts the new game with nobody else there" "$(dc host menu | cut -c1-200)"; return 1; }
	if wait_until "$NEWGAME_LOAD" _ng_opening host && in_world host; then pass "host: starts the new game with nobody else there" "$(dc host newgame | cut -c1-160)"
	else fail "host: starts the new game with nobody else there" "$(dc host newgame | cut -c1-160)"; return 1; fi
	r=$(vm_join) || { fail "late: the VM joins" "$r"; return 1; }
	wait_until 90 joined_both || { fail "late: the VM joins" "$(dc vm 'session status' | cut -c1-120)"; return 1; }
	menu_open vm || return 1
	menu_choose vm room && wait_until 10 _ng_page vm room; m=$(dc vm menu)
	if menu_has begin "$m" && menu_on begin "$m" && ! menu_has ready "$m"; then pass "vm: the room offers its own new game" "$(cut -c1-160 <<<"$m")"
	else fail "vm: the room offers its own new game" "$(cut -c1-200 <<<"$m")"; return 1; fi
	s0=$(ng_field host stage)
	menu_choose vm begin || { rig_fault input "vm: chooses its new game (arrows, Enter)" "$(dc vm menu | cut -c1-200)"; return 1; }
	if wait_until "$NEWGAME_LOAD" _ng_opening vm && in_world vm && _ng_both _ng_apart; then pass "both: apart, each in its own opening, the VM's begun later" "host: $(dc host newgame | cut -c1-120); vm: $(dc vm newgame | cut -c1-120)"
	else fail "both: apart, each in its own opening, the VM's begun later" "host: $(dc host newgame | cut -c1-160); vm: $(dc vm newgame | cut -c1-160)"; return 1; fi
	r=$(ng_field host stage)
	if is_num "$s0" && is_num "$r" && [ "$r" -ge "$s0" ]; then pass "host: its opening did not go back" "$s0, $r"; else fail "host: its opening did not go back" "'$s0', '$r'"; fi
}

# ng_character: both race menus open by the opening's own scenes; the first to close its goes on
ng_character() {
	if wait_until "$NEWGAME_RIDE" _ng_both _ng_racemenu; then pass "both: the race menu opens (at the gate)" ""
	else fail "both: the race menu opens (at the gate)" "host: $(dc host newgame | cut -c1-200); vm: $(dc vm newgame | cut -c1-200)"; return 1; fi
	log_mark host
	NG_NAMED=0
	if ng_name; then NG_NAMED=1
	else
		warn "vm: its character is named on the race menu's own way out" "the keys did not shut it: shut by command, no name typed"
		[ "$(dc vm 'newgame racemenu close')" = closing ] || { rig_broken input "vm: closes its race menu (newgame racemenu close)" "$(dc vm newgame | cut -c1-160)"; return 1; }
	fi
	if wait_until 30 _ng_no_racemenu vm && _ng_racemenu host; then pass "vm: made its character and goes on while the host makes theirs" "$(dc vm newgame | cut -c1-200)"
	else fail "vm: made its character and goes on while the host makes theirs" "vm: $(dc vm newgame | cut -c1-200); host: $(dc host newgame | cut -c1-200)"; fi
	if [ "$NG_NAMED" = 1 ]; then
		if wait_until 20 _ng_renamed; then pass "host: hears the name of the character the VM made" ""; else fail "host: hears the name of the character the VM made" "no 'has another name now' in its log"; fi
	fi
	[ "$(dc host 'newgame racemenu close')" = closing ] || { rig_broken input "host: closes its race menu (newgame racemenu close)" "$(dc host newgame | cut -c1-160)"; return 1; }
}

# ng_meet: the VM out first, the host's opening untouched by it; then the host out, both in one world
ng_meet() {
	local q0 q1 back
	dc vm 'console setstage MQ101 900' >/dev/null
	if wait_until 90 _ng_in vm; then pass "vm: out of its opening and in the session's world (set-up: MQ101 900)" "$(dc vm 'session status' | cut -c1-200)"
	else fail "vm: out of its opening and in the session's world (set-up: MQ101 900)" "$(dc vm newgame | cut -c1-200)"; return 1; fi
	sleep "$NEWGAME_APART"
	if _ng_opening host && _ng_apart host && [ "$(ng_field host completed)" = 0 ]; then pass "host: its opening goes on, untouched by a friend who is out" "$(dc host newgame | cut -c1-200)"
	else fail "host: its opening goes on, untouched by a friend who is out" "$(dc host newgame | cut -c1-200)"; fi
	q0=$(ng_quests vm)
	dc host 'console setstage MQ101 900' >/dev/null
	if wait_until 90 _ng_both _ng_friend; then pass "both: out of the opening, in one world" "host: $(dc host 'session status' | cut -c1-160)"
	else fail "both: out of the opening, in one world" "host: $(dc host 'session status' | cut -c1-200); vm: $(dc vm 'session status' | cut -c1-200)"; return 1; fi
	# The host hosted again since the two began, so its quests are the session's: what the VM did before it stays its own.
	sleep "$NEWGAME_SETTLE"; q1=$(ng_quests vm); back=$(ng_back "$q0" "$q1")
	if [ -z "$q0" ]; then rig_setup state "vm: its quests past Helgen, read before the host is out" "none of $NEWGAME_AFTER read"
	elif [ -n "$q1" ] && [ -z "$back" ]; then pass "vm: its quests past Helgen did not go back as the host came out" "$q0-> $q1(host: $(ng_quests host))"
	else fail "vm: its quests past Helgen did not go back as the host came out" "$back(host: $(ng_quests host))"; fi
}

step_newgame() {
	section "newgame: a new game together: the room, the start in both, each its own opening, and together after it"
	local w n
	log_mark host; log_mark vm
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	for w in host vm; do ng_to_main "$w" || return; done
	if [ "$NEWGAME_LATE" = 1 ]; then ng_late; for w in host vm; do menu_shut "$w"; done; return; fi
	ng_room && ng_opening && ng_character && ng_dropout && ng_host_out && ng_meet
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
	log_mark() { :; }
	log_since_mark() {
		case "$1 $2" in
			'host Session: player'*) [ -e "$d/named" ] && [ "$MODE" != unnamed ] && echo 'Session: player 2 has another name now' ;;
			'vm NewGame: the host is gone'*) [ -e "$d/hostleft" ] && [ "$MODE" != untold ] && echo 'NewGame: the host is gone: our player is told notice.lost_opening' ;;
		esac
	}
	rig_setup() { echo "RIG   $2: $3"; }; no_host_load() { pass "${1}the host's game loaded no save" ""; }
	vm_join() { [ "$MODE" = norejoin ] && [ -e "$d/vmleft" ] || : >"$d/joined"; }; lobby_open() { [ -e "$d/hosting" ]; }; joined_both() { [ -e "$d/joined" ] && [ -e "$d/hosting" ]; }
	place() { : >"$d/$1.world"; pass "$2" ""; }; mirror_inline() { :; }
	# The fake: each game's world, menu and opening in files, a new folder a run. MODE: ok, shared (the friend is in the
	# opening's world), ended (a friend who is out ends the host's opening: MQ102's stage 10 followed into it).
	menu_reply() {
		local w=$1 page rows=""; page=$(cat "$d/$w.page" 2>/dev/null || echo main)
		case $page in
			main) rows="host(off),together,friends(off),address,settings,back"; [ -e "$d/joined" ] && [ "$w" = vm ] && rows="room,leave,settings,back" ;;
			room) if [ "$w" = vm ] && [ -e "$d/started" ]; then rows="begin,back"; [ "$MODE" = notoffered ] && rows="back"; else
				rows="member:0,member:1"; if [ "$w" = host ]; then { [ -e "$d/ready" ] || [ ! -e "$d/joined" ]; } && rows+=",start" || rows+=",start(off)"; else rows+=",ready"; fi; rows+=",back"; fi ;;
		esac
		local focus; focus=$(cat "$d/$w.focus" 2>/dev/null || echo "${rows%%[,(]*}")
		echo "open=$([ -e "$d/$w.open" ] && echo 1 || echo 0) page=$page focus=$focus top=0 typing=0 rows=$rows"
	}
	newgame_reply() {
		local w=$1 back=vmleft run=0 room=closed members=0 ready=0 opening=0 completed=0 rm=0
		[ -e "$d/hosting" ] && room=open && members=1; [ -e "$d/joined" ] && members=2; [ -e "$d/ready" ] && ready=1
		if [ -e "$d/started" ]; then
			room=started; run=1; opening=1; [ -e "$d/$w.world" ] || opening=0
			[ "$MODE" = dropped ] && [ "$w" = vm ] && [ -e "$d/vmleft" ] && opening=0
			[ "$MODE" = hostends ] && [ "$w" = vm ] && [ -e "$d/hostleft" ] && opening=0
			[ -e "$d/$w.closed" ] || rm=1
			if [ -e "$d/$w.out" ] || { [ "$MODE" = ended ] && [ -e "$d/vm.out" ]; }; then opening=0; completed=1; fi
		fi
		echo "room=$room members=$members ready=$ready run=$run opening=$opening completed=$completed stage=$([ "$MODE" = restarted ] && [ -e "$d/$back" ] && echo 10 || echo 75) racemenu=$rm"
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
								start) : >"$d/started"; : >"$d/host.world"; [ -e "$d/joined" ] && : >"$d/vm.world" ;;
								begin) [ "$MODE" = nobegin ] || : >"$d/vm.world"; [ "$MODE" = restarted ] && : >"$d/vmleft" ;;
							esac ;;
					esac
				done
				menu_reply "$w" ;;
			newgame) newgame_reply "$w" ;;
			'keys press enter 100') [ "$MODE" = nokeys ] || { : >"$d/$w.closed"; : >"$d/named"; } ;;
			'session leave') if [ -e "$d/started" ]; then [ "$w" = vm ] && : >"$d/vmleft"; [ "$w" = host ] && { rm -f "$d/hosting"; : >"$d/hostleft"; }; rm -f "$d/joined"; fi ;;
			'session host') : >"$d/hosting"; echo hosting ;;
			'quest 0004E50D') if [ -e "$d/vm.out" ]; then { [ "$MODE" = wiped ] && [ -e "$d/host.out" ]; } && echo current=0 || echo current=30; fi ;;
			"newgame racemenu close") : >"$d/$w.closed"; echo closing ;;
			"session status")
				local n=1 apart=0
				if [ "$w" = vm ] && [ ! -e "$d/joined" ]; then echo "role=none welcomed=0 players=0 apart=0"; return; fi
				[ -e "$d/started" ] && [ ! -e "$d/$w.out" ] && apart=1
				[ "$MODE" = unapart ] && [ -e "$d/vmleft" ] && apart=0
				[ -e "$d/started" ] && [ "$MODE" != shared ] && { [ ! -e "$d/host.out" ] || [ ! -e "$d/vm.out" ]; } && n=0
				echo "role=host welcomed=1 connection=up players=$n apart=$apart" ;;
			"console setstage MQ101 900") : >"$d/$w.out"; echo ran ;;
			*) echo "" ;;
		esac
	}
	run() { MODE=${1#late-}; NEWGAME_LATE=0; [ "$MODE" = "$1" ] || NEWGAME_LATE=1; d=$(mktemp -d -p "$CHECKS") || return 1; : >"$d/host.world"; : >"$d/vm.world"; step_newgame; }
	n() { grep -c "^$1" <<<"$o"; }
	o=$(run ok); t "newgame: the whole way: no fail" "$(n FAIL) $(n RIG)" "0 0"
	t "newgame: the whole way: it meets at the end" "$(grep -c '^PASS.*both: out of the opening, in one world' <<<"$o")" 1
	o=$(run shared); t "newgame: a friend in the opening's world fails in each game" "$(grep -c '^FAIL.*nobody of the other game' <<<"$o")" 2
	o=$(run ended); t "newgame: an opening ended by the friend who is out fails" "$(grep -c '^FAIL.*untouched by a friend' <<<"$o")" 1
	bad1() { o=$(run "$1"); t "newgame: $2" "$(grep -cE "^FAIL.*$3" <<<"$o")" 1; }
	bad1 wiped 'the quests of a friend who is ahead put back fail' 'did not go back as the host came out'
	bad1 untold 'a friend not told what to do fails' 'is told that its game goes on'
	bad1 dropped 'an opening that ends with the session fails' 'its opening goes on out of the session'
	bad1 unnamed 'a name nobody hears fails' 'hears the name'
	o=$(run nokeys); t "newgame: a race menu the keys do not shut is said and shut by command" "$(n FAIL) $(grep -c '^WARN.*named' <<<"$o")" "0 1"
	o=$(run late-ok); t "newgame late: the whole way: no fail" "$(n FAIL) $(n RIG) $(grep -c 'begun later' <<<"$o")" "0 0 1"
	bad1 norejoin 'a friend who cannot come back fails' 'drop-out: the VM joins again'
	bad1 unapart 'a friend back in the world in place of their opening fails' 'apart in their openings after the VM came back'
	bad1 restarted 'an opening put back by a friend who came back fails' 'host: its opening did not go back'
	bad1 hostends 'an opening that ends with its host fails' 'their openings go on without a session'
	bad1 late-notoffered 'a late joiner with no new game of their own fails' 'the room offers its own new game'
	bad1 late-nobegin 'a late joiner whose new game never starts fails' 'begun later'
	bad1 late-restarted 'an opening put back by a late joiner fails' 'host: its opening did not go back'
	[ $bad -eq 0 ] && echo "newgame.sh selftest: all ok"
	rm -rf "${CHECKS:?}"; exit $bad
fi
