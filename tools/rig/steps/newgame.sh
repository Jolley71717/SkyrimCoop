#!/bin/bash
# steps/newgame.sh: the rig step `newgame` (docs/DESIGN.md, "Start new with friends"), sourced by steps.sh. Both games go
# to the main menu; the host opens the waiting room of a new game together through the F1 menu, the VM joins and says
# ready through its menu, the host starts it, and each game starts its own new game. Its opening is held in step at the
# gathering points (src/game/GatherRules.h): the cart, where no friend's stand-in is drawn in either game while it rides, and
# the character, where the first to close its race menu waits for the other. Not run in a game yet: rig-checked next round.
#
#   step_newgame                                 the step (only when named: OPTIN_STEPS)
#   bash tools/rig/steps/newgame.sh selftest     its reading and its checks with both games faked (CI runs it)
#
# Opt-in: a new game's opening saves by itself (its own RequestSave and RequestAutoSave), in both games' Saves folders,
# which the maintainer agrees to before it runs by default. The plugin logs those as "Save: the opening's own save", not
# "Save: saving": the final step's "the host never saved" is about a player's saves. The host loads no save here.
#   1. Both out of the session, both at the main menu (`mainmenu` from a world: the input).
#   2. The host's menu offers a new game together at the main menu; choosing it hosts and opens the room (page room).
#   3. The VM joins (by lobby id, as the join step) and finds the room in its menu: both members listed; the host's start
#      is off while the VM is not ready; the VM says ready (its menu), the host's start comes on and the host starts.
#   4. Both games start a new game for the same run (dev `newgame`: run=) and are in the world (the cart).
#   5. The cart: each game says it got there (stage 12 done) and the point is let go in both, within NEWGAME_LETGO; each
#      game's stand-in of the other is hidden for the ride (standins=hidden/1: not drawn, no collision, never seated:
#      seated=0); still hidden at the race menu (the friend's ride is over once their race menu closed), and drawn
#      again in both once both closed theirs (standins=shown/0).
#   6. The character: both race menus open (the ride and the scene before it: up to NEWGAME_RIDE). The host closes its
#      race menu first (`newgame racemenu close`: the menu's own hide message; the name box is skipped): it is there and
#      held (not let go, the scene's phase end answered "not over": held= up) for NEWGAME_HOLD s while the VM's is open;
#      the VM closes its: the point is let go in both.
#   7. After the release only: the mirror check of both players and their stand-ins (faces included). It never holds a
#      game: the point is let go before it runs.
#      Each game's player wears the opening's hood in the ride (hood=on/1) and has none at the race menu (off/0).
#   8. No NPC death said or sent to a runner in either game during the step: the opening's scripted deaths stay in each
#      game (src/game/OpeningRules.h).
#   9. Both put back in SMOKE_CELL (coc, console placement), still in one session; the host loaded no save.

NEWGAME_LOAD=${NEWGAME_LOAD:-180}    # s: from the host's start to both games in the world (a new game loads)
NEWGAME_LETGO=${NEWGAME_LETGO:-90}   # s: from both in the world to the cart let go in both
NEWGAME_RIDE=${NEWGAME_RIDE:-600}    # s: from the cart let go to the race menu open in both (the ride, the yard, the list)
NEWGAME_HOLD=${NEWGAME_HOLD:-10}     # s: the first to close its race menu is still held this long while the other's is open

ng_field() { field "$2" "$(dc "$1" newgame)"; }                    # ng_field <who> <key>
# A point's part of the reply: <here|away>[,let-go]/<there>/held<n>
ng_here() { [[ $(ng_field "$1" "$2") == here* ]]; }                # ng_here <who> <point name>
ng_letgo() { [[ $(ng_field "$1" "$2") == *,let-go/* ]]; }          # ng_letgo <who> <point name>
ng_held() { local v; v=$(ng_field "$1" "$2"); v=${v##*/held}; is_num "$v" && echo "$v" || echo ""; }
_ng_out() { ! in_world "$1"; }
_ng_members() { [ "$(ng_field "$1" members)" = "$2" ]; }
_ng_ready() { [ "$(ng_field "$1" ready)" = "$2" ]; }
_ng_run() { local r; r=$(ng_field "$1" run); is_num "$r" && [ "$r" -gt 0 ] && in_world "$1"; }
_ng_both() { local f=$1; shift; "$f" host "$@" && "$f" vm "$@"; }  # _ng_both <check> [args]: the check of each game
_ng_cart_here() { ng_here "$1" cart; }
_ng_cart_letgo() { ng_letgo "$1" cart; }
_ng_hidden() { [[ $(ng_field "$1" standins) == hidden/[1-9]* ]]; }
_ng_shown() { [ "$(ng_field "$1" standins)" = shown/0 ]; }
_ng_racemenu() { [ "$(ng_field "$1" racemenu)" = 1 ]; }
_ng_char_letgo() { ng_letgo "$1" character; }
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

# ng_cart: both start a new game for one run, reach the cart and are let go; no friend's stand-in is drawn in the ride
ng_cart() {
	local w h r
	if wait_until "$NEWGAME_LOAD" _ng_both _ng_run; then
		r=$(ng_field host run)
		expect_eq "both: started a new game for the same run" "$(ng_field vm run)" "$r"
	else fail "both: a new game started in each game, in the world" "host: $(dc host newgame | cut -c1-120) $(dc host where | cut -c1-60); vm: $(dc vm newgame | cut -c1-120) $(dc vm where | cut -c1-60)"; return 1; fi
	for w in host vm; do menu_shut "$w"; done
	if wait_until 60 _ng_both _ng_cart_here; then pass "both: in the cart (the opening's stage 12 done)" "host: $(ng_field host cart) vm: $(ng_field vm cart)"
	else fail "both: in the cart (the opening's stage 12 done)" "host: $(ng_field host cart) vm: $(ng_field vm cart)"; return 1; fi
	if wait_until "$NEWGAME_LETGO" _ng_both _ng_cart_letgo; then pass "both: the cart is let go once both are there" "host: $(ng_field host cart) vm: $(ng_field vm cart)"
	else fail "both: the cart is let go once both are there" "host: $(ng_field host cart) vm: $(ng_field vm cart)"; return 1; fi
	for w in host vm; do
		h=$(ng_held "$w" cart)
		echo "     $w: the cart's scene phase held for $h of its ends (0: this game got there last)"
		expect_eq "$w: our player wears the opening's hood in the ride (hood=on, one carried)" "$(ng_field "$w" hood)" on/1
		if wait_until 30 _ng_hidden "$w"; then pass "$w: its stand-in of the friend is hidden for the ride (not drawn, not seated)" "$(dc "$w" newgame | grep -oE 'seated=[0-9]+ standins=[a-z]+/[0-9]+')"
		else fail "$w: its stand-in of the friend is hidden for the ride (not drawn, not seated)" "$(dc "$w" newgame | cut -c1-200)"; fi
		expect_eq "$w: no stand-in seated in the carts" "$(ng_field "$w" seated)" 0
	done
}

# ng_character: both race menus open; the host closes its first and is held; the VM closes its; both let go
ng_character() {
	local w h0 h1
	if wait_until "$NEWGAME_RIDE" _ng_both _ng_racemenu; then pass "both: the race menu opens (at the gate)" ""
	else fail "both: the race menu opens (at the gate)" "host: $(dc host newgame | cut -c1-160); vm: $(dc vm newgame | cut -c1-160)"; return 1; fi
	for w in host vm; do
		expect_eq "$w: the friend's stand-in still hidden at the race menu (their ride is not over)" "$(ng_field "$w" standins)" hidden/1
		expect_eq "$w: the hood is off at the race menu and none is left in the inventory" "$(ng_field "$w" hood)" off/0
	done
	[ "$(dc host 'newgame racemenu close')" = closing ] || { rig_broken input "host: closes its race menu (newgame racemenu close)" "$(dc host newgame | cut -c1-120)"; return 1; }
	if wait_until 30 ng_here host character; then pass "host: done at the gate (its race menu closed)" "$(ng_field host character)"
	else fail "host: done at the gate (its race menu closed)" "$(dc host newgame | cut -c1-200)"; return 1; fi
	h0=$(ng_held host character)
	sleep "$NEWGAME_HOLD"
	h1=$(ng_held host character)
	if ! ng_letgo host character && _ng_racemenu vm && is_num "$h1" && [ "$h1" -gt "${h0:-0}" ]; then
		pass "host: held at the gate while the VM makes its character (${NEWGAME_HOLD} s)" "held=$h0->$h1, vm racemenu=1"
	else fail "host: held at the gate while the VM makes its character (${NEWGAME_HOLD} s)" "host: $(ng_field host character) (held $h0->$h1); vm: racemenu=$(ng_field vm racemenu)"; fi
	[ "$(dc vm 'newgame racemenu close')" = closing ] || { rig_broken input "vm: closes its race menu (newgame racemenu close)" "$(dc vm newgame | cut -c1-120)"; return 1; }
	if wait_until 30 _ng_both _ng_char_letgo; then pass "both: let go at the gate once both made their characters" "host: $(ng_field host character) vm: $(ng_field vm character)"
	else fail "both: let go at the gate once both made their characters" "host: $(ng_field host character) vm: $(ng_field vm character)"; return 1; fi
	for w in host vm; do
		if wait_until 30 _ng_shown "$w"; then pass "$w: the friend's stand-in drawn again once both rides are over" "$(ng_field "$w" standins)"
		else fail "$w: the friend's stand-in drawn again once both rides are over" "$(dc "$w" newgame | cut -c1-200)"; fi
	done
	# The rig's check of faces and the rest, after the release: never a hold on the games.
	mirror_inline mirror_players "newgame: after the gate"
}

step_newgame() {
	section "newgame: a new game together: the room, the start in both, the cart and the character"
	local w n
	log_mark host; log_mark vm
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	for w in host vm; do ng_to_main "$w" || return; done
	ng_room && ng_cart && ng_character
	for w in host vm; do
		menu_shut "$w"
		n=$(log_since_mark "$w" "Save: the opening's own save" | wc -l)
		echo "     $w: the opening's own saves in the step: $n"
		# The opening's own deaths (its executions, the dragon's attack: a script's kills) stay in each game: none said to
		# the session, none sent to a runner (src/game/OpeningRules.h). Nobody fights in the step, so any is one of those.
		expect_zero "$w: no death relayed in the opening (its scripts' kills stay in each game)" \
			"$(log_since_mark "$w" 'NPCs: [0-9A-F]+.* died here \(killer: player|sent to its runner as a death' | wc -l)"
	done
	for w in host vm; do place "$w" "newgame: $w back in $SMOKE_CELL (coc: console placement)" || true; done
	no_host_load "newgame: "
	if wait_until 60 joined_both; then pass "both: still in one session" "$(dc host 'session status' | cut -c1-80)"
	else rig_fault state "both: still in one session" "host: $(dc host 'session status' | cut -c1-100); vm: $(dc vm 'session status' | cut -c1-100)"; fi
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init newgametest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	NEWGAME_HOLD=0; wait_until() { "${@:2}"; }; sleep() { :; }
	log_mark() { :; }; log_since_mark() { :; }; no_host_load() { pass "${1}the host's game loaded no save" ""; }
	vm_join() { : >"$d/joined"; }; lobby_open() { [ -e "$d/hosting" ]; }; joined_both() { [ -e "$d/joined" ]; }
	place() { : >"$d/$1.world"; pass "$2" ""; }; mirror_inline() { :; }
	_ng_racemenu() { : >"$d/$1.gate"; [ "$(ng_field "$1" racemenu)" = 1 ]; }  # the fake's ride is over once its race menu is looked for
	# The fake: each game's world, menu and run in files. MODE: ok, nohold (the host is let go at once), nohide (stand-ins
	# drawn in the ride).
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
		local w=$1 run=0 cart="away/0/held0" ch="away/0/held0" seated=0 standins=shown/0 rm=0 room=closed members=0 ready=0 hood=off/0
		[ -e "$d/hosting" ] && room=open && members=1; [ -e "$d/joined" ] && members=2; [ -e "$d/ready" ] && ready=1
		if [ -e "$d/started" ]; then
			run=1; cart="here,let-go/2/held3"
			if [ -e "$d/$w.closed" ]; then
				if [ -e "$d/host.closed" ] && [ -e "$d/vm.closed" ] || [ "$MODE" = nohold ]; then ch="here,let-go/2/held9"; else ch="here/1/held$(($(cat "$d/held") + 1))"; echo $(($(cat "$d/held") + 1)) >"$d/held"; fi
			else rm=1; fi
			[ "$MODE" = nohide ] || { [ -e "$d/host.closed" ] && [ -e "$d/vm.closed" ]; } || standins=hidden/1
			[ -e "$d/$w.closed" ] || [ -e "$d/$w.gate" ] || hood=on/1
		fi
		echo "room=$room started=$([ -e "$d/started" ] && echo 1 || echo 0) members=$members ready=$ready run=$run cart=$cart character=$ch seated=$seated standins=$standins racemenu=$rm hook=1 hood=$hood"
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
								start) : >"$d/started"; echo 0 >"$d/held"; : >"$d/host.world"; : >"$d/vm.world" ;;
							esac ;;
					esac
				done
				menu_reply "$w" ;;
			newgame) newgame_reply "$w" ;;
			"newgame racemenu close") : >"$d/$w.closed"; echo closing ;;
			"session status") echo "role=host welcomed=1 connection=up players=1" ;;
			*) echo "" ;;
		esac
	}
	run() { MODE=$1; rm -f "$d"/*.gate "$d"/*.world "$d"/*.open "$d"/*.focus "$d"/*.page "$d"/*.closed "$d/hosting" "$d/joined" "$d/ready" "$d/started"; : >"$d/host.world"; : >"$d/vm.world"; step_newgame; }
	n() { grep -c "^$1" <<<"$o"; }
	o=$(run ok); t "newgame: the whole way: no fail" "$(n FAIL) $(n RIG)" "0 0"
	t "newgame: the whole way: the checks pass" "$(n PASS)" 35
	o=$(run nohold); t "newgame: the first to close let go at once fails" "$(n FAIL)" 1
	grep -q "^FAIL.*held at the gate" <<<"$o" && t "newgame: ... the hold check" yes yes || t "newgame: ... the hold check" no yes
	o=$(run nohide); t "newgame: a stand-in drawn in the ride fails in each game, in the cart and at the race menu" "$(n FAIL)" 4
	# the readers
	R="room=open started=1 members=2 ready=1 run=3 cart=here,let-go/2/held7 character=here/1/held2 seated=0 standins=hidden/1 racemenu=0 hook=1"
	dc() { echo "$R"; }
	t "reader: a point there" "$(ng_here host cart && echo y)" y
	t "reader: let go" "$(ng_letgo host cart && echo y)" y
	t "reader: not let go" "$(ng_letgo host character || echo n)" n
	t "reader: held" "$(ng_held host cart)" 7
	t "reader: hidden for the ride" "$(_ng_hidden host && echo y)" y
	t "reader: not shown" "$(_ng_shown host || echo n)" n
	rm -rf "$d"; exit $bad
fi
