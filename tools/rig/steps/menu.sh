#!/bin/bash
# steps/menu.sh: the rig step `menu` (docs/MENU.md), sourced by steps.sh. The F1 menu, worked as a player does, in both
# games: every page, every setting changed and put back, the keyboard and the controller; then the host hosts and the VM
# joins its Steam friend, leaves, joins again and is told when the host stops, all through the menu. Not run in a game yet.
#
#   step_menu                                  the step (in the default run, after world, before join)
#   bash tools/rig/steps/menu.sh selftest      its reading, a menu faked (CI runs it)
#
# The `menu` reply never holds a name, a password or an address (src/game/Menu.cpp, Describe). SkyrimCoop.ini is copied
# before and compared after: the menu must leave it as it was once every setting is back. What it looks like (the font, the
# colours, the rows) is for the eye: the step keeps the menu open MENU_LOOK seconds on each page, for a picture.
# Not tested here: joining by address (the address is never written in a rig script), Ctrl+V, and the mouse's click.

MENU_LOOK=${MENU_LOOK:-0}
MENU_INI=${MENU_INI:-Data/SKSE/Plugins/SkyrimCoop.ini}
MENU_TURNS=${MENU_TURNS:-"set:iMaxPlayers set:bHost set:sTransport set:bSteam set:sLogLevel"}   # Left and Right change them
# bRunInBackground is turned and put back in one command: off, the game that is not in front would stop answering.

menu_is() { [ "$(field "$2" "$(dc "$1" menu)")" = "$3" ]; }           # menu_is <who> <key> <value>
menu_press() { local w=$1; shift; dc "$w" "menu press $*"; }
menu_keep_keys() { dc "$1" 'pad unplug' >/dev/null; sleep 1; }        # the game ignores the keyboard while it sees a gamepad

# menu_goto <who> <row id>: the focus on that row, by the arrow keys; 1 when it is not there
menu_goto() {
	local r n keys="" key=down; r=$(dc "$1" menu); n=$(menu_down "$2" "$r") || return 1
	[ "$n" -lt 0 ] && key=up n=$((-n))
	while [ "$n" -gt 0 ]; do keys+=" $key"; n=$((n - 1)); done
	[ -z "$keys" ] || menu_press "$1" $keys >/dev/null
	[[ $(field focus "$(dc "$1" menu)") == "$2" ]]
}
# menu_choose <who> <row id>: that row, then Enter
menu_choose() { menu_goto "$1" "$2" && menu_press "$1" select >/dev/null; }

# menu_open <who>: open on its first page
menu_open() {
	menu_is "$1" open 1 && { dc "$1" 'menu close' >/dev/null; wait_until 5 menu_is "$1" open 0; }
	dc "$1" 'menu open' >/dev/null
	wait_until 5 menu_is "$1" open 1 || { fail "$1: the menu opens" "$(dc "$1" menu | cut -c1-200)"; return 1; }
}
menu_shut() { dc "$1" 'menu close' >/dev/null; wait_until 5 menu_is "$1" open 0; }

# menu_ini <who>: the ini's hash
menu_ini() {
	if [ "$1" = host ]; then md5sum "$HOST_GAME/$MENU_INI" 2>/dev/null | cut -d' ' -f1
	else vmssh "(Get-FileHash -Algorithm MD5 -LiteralPath '$VM_GAME/$MENU_INI').Hash" | tr -d '[:space:]' | tr 'A-F' 'a-f'; fi
}

# menu_keep_ini <who> / menu_put_ini <who>: a copy of the ini outside the game folder, and back over it when the step left
# it changed. install.ps1's undo leaves a changed file alone, so a failed step must not be what breaks the restore.
menu_keep_ini() {
	if [ "$1" = host ]; then cp -p "$HOST_GAME/$MENU_INI" "$A_OUT/menu-ini.kept" 2>/dev/null
	else vmssh "Copy-Item -LiteralPath '$VM_GAME/$MENU_INI' -Destination (Join-Path \$env:TEMP 'menu-ini.kept') -Force; 'kept'" | grep -q kept; fi
}
menu_put_ini() {
	[ "$(menu_ini "$1")" != "$2" ] || return 0
	if [ "$1" = host ]; then cp -p "$A_OUT/menu-ini.kept" "$HOST_GAME/$MENU_INI"
	else vmssh "Copy-Item -LiteralPath (Join-Path \$env:TEMP 'menu-ini.kept') -Destination '$VM_GAME/$MENU_INI' -Force" >/dev/null; fi
	if [ "$(menu_ini "$1")" = "$2" ]; then echo "     $1: SkyrimCoop.ini was changed: the copy from before the step is back"
	else rig_fault state "$1: SkyrimCoop.ini is put back" "it still differs"; fi
}

# menu_turn <who> <row id>: Right changes the setting, Left puts it back
menu_turn() {
	local v0 v1 v2
	menu_goto "$1" "$2" || { fail "$1: settings: ${2#set:} is there" "$(dc "$1" menu | cut -c1-300)"; return; }
	v0=$(menu_value "$2" "$(dc "$1" menu)")
	v1=$(menu_value "$2" "$(menu_press "$1" right)"); v2=$(menu_value "$2" "$(menu_press "$1" left)")
	if [ -n "$v0" ] && [ "$v1" != "$v0" ] && [ "$v2" = "$v0" ]; then pass "$1: settings: ${2#set:} changes and goes back" "$v0, $v1, $v2"
	else fail "$1: settings: ${2#set:} changes and goes back" "'$v0', then '$v1', then '$v2'"; fi
}

# menu_pick <who> <row id> <option id>: the setting's own page, that option; the reply after it
menu_pick() {
	menu_choose "$1" "$2" && menu_is "$1" page options || return 1
	menu_choose "$1" "$3" && menu_is "$1" page settings
}

menu_settings() {
	local w=$1 r id v0 v1 w0 w1 n ids
	menu_choose "$w" settings; r=$(dc "$w" menu)
	expect_eq "$w: the settings page" "$(field page "$r")" settings
	sleep "$MENU_LOOK"
	for id in $MENU_TURNS; do menu_turn "$w" "$id"; done
	menu_goto "$w" set:bRunInBackground; v0=$(menu_value set:bRunInBackground "$(dc "$w" menu)")
	expect_eq "$w: settings: bRunInBackground changes and goes back" "$(menu_value set:bRunInBackground "$(menu_press "$w" right left)")" "$v0"

	# the language: the menu's own words change at once
	v0=$(menu_value set:sLanguage "$r"); w0=$(field titleWidth "$r")
	menu_pick "$w" set:sLanguage option:de; v1=$(menu_value set:sLanguage "$(dc "$w" menu)")
	expect_eq "$w: settings: the language is German" "$v1" Deutsch
	# the reply holds no text: "Einstellungen" is wider than "Settings"
	w1=$(field titleWidth "$(dc "$w" menu)")
	if is_num "$w0" && is_num "$w1" && [ "$w1" != "$w0" ]; then pass "$w: settings: the page is drawn in German" "title $w0, then $w1 wide"; else fail "$w: settings: the page is drawn in German" "title '$w0', then '$w1' wide"; fi
	sleep "$MENU_LOOK"
	menu_choose "$w" set:sLanguage; n=$(menu_language_row "$v0" "$(dc "$w" menu)")
	if [ -n "$n" ] && menu_choose "$w" "$n"; then expect_eq "$w: settings: the language is back" "$(menu_value set:sLanguage "$(dc "$w" menu)")" "$v0"
	else fail "$w: settings: the language is back" "no row for '$v0'"; menu_press "$w" back >/dev/null; fi

	# the port: a text box. A number too big is refused and stays; a good one is taken; then the old one again.
	menu_keep_keys "$w"
	v0=$(menu_value set:iPort "$(dc "$w" menu)")
	menu_choose "$w" set:iPort; expect_eq "$w: settings: the port's text box opens" "$(field typing "$(dc "$w" menu)")" 1
	dc "$w" 'keys type 99' >/dev/null; sleep 1; menu_press "$w" select >/dev/null
	expect_eq "$w: settings: a port past 65535 is not taken" "$(field typing "$(dc "$w" menu)")" 1
	menu_press "$w" back >/dev/null
	expect_eq "$w: settings: Esc leaves the port as it was" "$(menu_value set:iPort "$(dc "$w" menu)")" "$v0"
	menu_type_port "$w" "$v0" 7799; expect_eq "$w: settings: a new port is typed" "$(menu_value set:iPort "$(dc "$w" menu)")" 7799
	menu_type_port "$w" 7799 "$v0"; expect_eq "$w: settings: the old port is typed back" "$(menu_value set:iPort "$(dc "$w" menu)")" "$v0"

	# the key that opens it
	v0=$(menu_value set:iKeyMenu "$(dc "$w" menu)")
	menu_choose "$w" set:iKeyMenu; expect_eq "$w: settings: the menu waits for a key" "$(field waiting "$(dc "$w" menu)")" 1
	dc "$w" 'keys press f2 100' >/dev/null; sleep 1; v1=$(menu_value set:iKeyMenu "$(dc "$w" menu)")
	if [ -n "$v1" ] && [ "$v1" != "$v0" ] && [ "$v1" != ... ]; then pass "$w: settings: another key opens it" "$v0, $v1"; else fail "$w: settings: another key opens it" "'$v0', then '$v1'"; fi
	menu_choose "$w" set:iKeyMenu; dc "$w" 'keys press f1 100' >/dev/null; sleep 1
	expect_eq "$w: settings: F1 opens it again" "$(menu_value set:iKeyMenu "$(dc "$w" menu)")" "$v0"

	# the name's page, looked at only: what is chosen there may be a typed name, which can't be read to put it back
	menu_choose "$w" set:sPlayerName; r=$(dc "$w" menu)
	if [ "$(field page "$r")" = options ] && menu_has type "$r"; then pass "$w: settings: the name's page" "$(menu_ids "$r" | tr '\n' ' ')"; else fail "$w: settings: the name's page" "$(cut -c1-200 <<<"$r")"; fi
	menu_press "$w" back >/dev/null
	# the password: only when none is set, for the same reason
	v0=$(menu_value set:sPassword "$(dc "$w" menu)")
	menu_choose "$w" set:sPassword; dc "$w" 'keys type rig' >/dev/null; sleep 1
	if [ "$MENU_PASSWORD" = none ]; then
		menu_press "$w" select >/dev/null; v1=$(menu_value set:sPassword "$(dc "$w" menu)")
		menu_choose "$w" set:sPassword; menu_erase "$w" 3; menu_press "$w" select >/dev/null
		if [ "$v1" != "$v0" ] && [ "$(menu_value set:sPassword "$(dc "$w" menu)")" = "$v0" ]; then pass "$w: settings: a password is set and taken away" "$v0, $v1, $v0"; else fail "$w: settings: a password is set and taken away" "'$v0', then '$v1', then '$(menu_value set:sPassword "$(dc "$w" menu)")'"; fi
	else
		menu_press "$w" back >/dev/null; expect_eq "$w: settings: Esc leaves the password as it was" "$(menu_value set:sPassword "$(dc "$w" menu)")" "$v0"
	fi
	menu_press "$w" back >/dev/null
	expect_eq "$w: back to the first page" "$(field page "$(dc "$w" menu)")" main
}
MENU_PASSWORD=${MENU_PASSWORD:-none}   # none: the rig's ini holds no password (the step sets one and takes it away)
menu_erase() { local i; for ((i = 0; i < $2; i++)); do dc "$1" 'keys press backspace 60' >/dev/null; sleep 0.3; done; }
menu_type_port() { menu_choose "$1" set:iPort; menu_erase "$1" "${#2}"; dc "$1" "keys type $3" >/dev/null; sleep 1; menu_press "$1" select >/dev/null; }
# menu_language_row <label> <options reply>: the row whose language is the one the menu showed before
menu_language_row() {
	case "$1" in English) echo option:en ;; Deutsch) echo option:de ;; *) menu_ids "$2" | grep '^option:' | head -1 ;; esac
}

# menu_walk <who>: its pages, its settings, its keys
menu_walk() {
	local w=$1 r ini0 ini1
	section "menu: the $w's menu, every page and setting"
	ini0=$(menu_ini "$w")
	menu_open "$w" || return
	r=$(dc "$w" menu)
	expect_eq "$w: its movie file is there" "$(field movie "$r")" ok
	expect_ge "$w: the game's font draws its title (titleWidth)" "$(field titleWidth "$r")" 1
	expect_eq "$w: the player's controls are held" "$(field held "$r")" 1
	expect_eq "$w: the first page" "$(field page "$r") $(menu_ids "$r" | tr '\n' ' ')" "main host friends address settings close "
	sleep "$MENU_LOOK"
	menu_choose "$w" friends; wait_until 5 menu_is "$w" page friends
	expect_eq "$w: the friends page" "$(field page "$(dc "$w" menu)")" friends
	sleep "$MENU_LOOK"; menu_press "$w" back >/dev/null
	menu_settings "$w"
	menu_shut "$w"
	expect_eq "$w: shut, the player's controls are free" "$(field held "$(dc "$w" menu)")" 0
	ini1=$(menu_ini "$w")
	if [ -n "$ini0" ]; then expect_eq "$w: SkyrimCoop.ini is as it was" "$ini1" "$ini0"; else rig_fault state "$w: SkyrimCoop.ini is read" "no $MENU_INI"; fi

	# real keys: F1 opens and shuts it, the arrows move, Esc shuts it
	dc "$w" 'keys press f1 100' >/dev/null
	if wait_until 5 menu_is "$w" open 1; then
		pass "$w: F1 opens it" ""
		dc "$w" 'keys press down 100' >/dev/null; sleep 1; expect_eq "$w: the down arrow moves to the next row" "$(field focus "$(dc "$w" menu)")" friends
		dc "$w" 'keys press f1 100' >/dev/null; wait_until 5 menu_is "$w" open 0 && pass "$w: F1 shuts it" "" || fail "$w: F1 shuts it" "still open"
		menu_open "$w"; dc "$w" 'keys press esc 100' >/dev/null; wait_until 5 menu_is "$w" open 0 && pass "$w: Esc shuts it" "" || fail "$w: Esc shuts it" "still open"
		sleep 1; in_world "$w" && pass "$w: no other menu came up with it" "" || fail "$w: no other menu came up with it" "$(dc "$w" where | grep -o 'menus=.*')"
	else fail "$w: F1 opens it" "$(dc "$w" menu | cut -c1-160)"; fi
	# the controller
	menu_open "$w" || return
	dc "$w" 'pad button down 100' >/dev/null; sleep 1; expect_eq "$w: the D-pad moves to the next row" "$(field focus "$(dc "$w" menu)")" friends
	dc "$w" 'pad button a 100' >/dev/null; sleep 1; expect_eq "$w: A chooses it" "$(field page "$(dc "$w" menu)")" friends
	dc "$w" 'pad button b 100' >/dev/null; sleep 1; expect_eq "$w: B goes back" "$(field page "$(dc "$w" menu)")" main
	dc "$w" 'pad button b 100' >/dev/null; wait_until 5 menu_is "$w" open 0 && pass "$w: B shuts it" "" || fail "$w: B shuts it" "still open"
}

_menu_friend() { menu_press "$1" end up select >/dev/null; sleep 4; menu_has friend:0 "$(dc "$1" menu)"; }   # "look again"
# menu_join <who>: in the friends page, the first friend who hosts
menu_join() {
	menu_open "$1" && menu_choose "$1" friends
	wait_until 12 _menu_friend "$1" || { fail "$1: the friends page shows the friend who hosts" "$(dc "$1" menu | cut -c1-200)"; return 1; }
	pass "$1: the friends page shows the friend who hosts" "$(menu_ids "$(dc "$1" menu)" | tr '\n' ' ')"
	menu_press "$1" home select >/dev/null
	wait_until 90 joined_both && pass "$1: joins the friend through the menu" "$(dc "$1" 'session status' | cut -c1-80)" || { fail "$1: joins the friend through the menu" "$(dc "$1" 'session status' | cut -c1-160)"; return 1; }
}
_menu_alone() { [ "$(field players "$(dc host 'session status')")" = 0 ]; }
_menu_out() { ! welcomed "$1"; }

menu_play() {
	local r
	section "menu: hosting, joining, leaving and stopping through it"
	menu_open host && menu_choose host host
	wait_until 60 lobby_open && pass "host: hosts through the menu" "" || { fail "host: hosts through the menu" "$(dc host menu | cut -c1-200)"; return; }
	sleep 2; r=$(dc host menu); menu_has invite "$r" || { menu_open host; r=$(dc host menu); }
	if menu_on invite "$r" && menu_on leave "$r"; then pass "host: its menu offers to invite and to stop" "$(menu_ids "$r" | tr '\n' ' ')"; else fail "host: its menu offers to invite and to stop" "$(cut -c1-200 <<<"$r")"; fi
	menu_shut host
	menu_join vm || return
	menu_open vm; sleep "$MENU_LOOK"; menu_choose vm leave
	wait_until 20 _menu_alone && pass "vm: leaves through the menu" "" || fail "vm: leaves through the menu" "$(dc host 'session status' | cut -c1-120)"
	sleep 3; menu_join vm || return
	menu_shut vm
	menu_open host; menu_choose host leave
	expect_eq "host: asked first, a friend being there" "$(field page "$(dc host menu)") $(field focus "$(dc host menu)")" "stop back"
	menu_choose host yes
	wait_until 20 _menu_out vm && pass "host: stops through the menu, the VM is out" "" || fail "host: stops through the menu, the VM is out" "$(dc vm 'session status' | cut -c1-120)"
	menu_shut host; menu_shut vm
}

step_menu() {
	local w hini vini
	hini=$(menu_ini host); vini=$(menu_ini vm)
	for w in host vm; do menu_keep_ini $w || { rig_fault state "$w: SkyrimCoop.ini is copied before the step" "no copy made"; return; }; done
	for w in host vm; do dc $w 'session leave' >/dev/null; done; dc host 'steam stophost' >/dev/null; sleep 3
	for w in host vm; do menu_walk $w; done
	menu_play
	for w in host vm; do menu_is $w open 1 && menu_shut $w; dc $w 'keys off' >/dev/null; done
	menu_put_ini host "$hini"; menu_put_ini vm "$vini"
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init menutest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	# a settings page of three rows that takes the arrow keys, its focus and the host's setting kept in files
	ROWS=(set:iMaxPlayers set:bHost back); echo 0 > "$d/at"; echo Off > "$d/host"; STUCK=""
	dc() {
		local k at=$(<"$d/at") v=$(<"$d/host")
		case "$2" in "menu press "*) for k in ${2#menu press }; do case $k in
			down) at=$(((at + 1) % 3)) ;; up) at=$(((at + 2) % 3)) ;; home) at=0 ;; left | right) [ $at = 1 ] && [ -z "$STUCK" ] && { [ $v = On ] && v=Off || v=On; } ;; esac; done ;; esac
		echo $at > "$d/at"; echo $v > "$d/host"
		echo "open=1 page=settings focus=${ROWS[$at]} top=0 typing=0 waiting=0 movie=ok titleWidth=180 cursor=1,1 held=1 problem=0 rows=set:iMaxPlayers:4,set:bHost:$v,back"
	}
	t "menu_goto: down to a row" "$(menu_goto host back && cat "$d/at")" 2
	t "menu_goto: up again" "$(menu_goto host set:iMaxPlayers && cat "$d/at")" 0
	t "menu_goto: a row that is not there" "$(menu_goto host set:bSteam || echo no)" no
	t "menu_turn: changes and goes back" "$(menu_turn host set:bHost | grep -c '^PASS') $(<"$d/host")" "1 Off"
	STUCK=1
	t "menu_turn: one that never changes fails" "$(menu_turn host set:bHost | grep -c '^FAIL')" 1
	t "menu_turn: one that is not there fails" "$(menu_turn host set:bSteam | grep -c '^FAIL')" 1
	t "menu_language_row: the game's language is the first" "$(menu_language_row "Game's language" 'open=1 page=options focus=back rows=option::Chosen,option:en,option:de,back')" "option:"
	HOST_GAME=$d/game; mkdir -p "$HOST_GAME/Data/SKSE/Plugins" "$A_OUT"; printf 'sLanguage =\r\n' > "$HOST_GAME/$MENU_INI"
	h=$(menu_ini host); menu_keep_ini host; echo changed >> "$HOST_GAME/$MENU_INI"; menu_put_ini host "$h" >/dev/null
	t "menu_put_ini: the ini is back byte for byte" "$(menu_ini host)" "$h"
	t "menu_put_ini: one that is as it was is left alone" "$(menu_put_ini host "$h")" ""
	[ $bad -eq 0 ] && echo "menu.sh selftest: all ok"
	rm -rf "$d"; exit $bad
fi
