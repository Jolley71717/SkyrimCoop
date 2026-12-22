#!/bin/bash
# steps/address.sh: the rig step `address`, sourced by steps.sh: the join by a typed address (docs/DESIGN.md, "By address
# second"), as two players without Steam between them do it. Run only when --only names it: it changes settings for a while.
#
#   smoke.sh --only preflight,world,address,final
#   bash tools/rig/steps/address.sh selftest     its checks with both games faked
#
# The VM hosts and this PC's game joins, so nothing has to reach this PC from outside: only the VM's UDP port is reached.
#   0. The VM's firewall rules are read (never changed): with no rule that lets SkyrimSE.exe in on that port, or one that
#      blocks it, the step says "blocked" and ends before anything is hosted.
#   1. The VM's F1 menu: Connection to Direct, a password, Host a game.
#   2. This PC's F1 menu: a wrong password, Join by address, the address typed: refused, nobody comes in. No answer at all
#      while the VM's own server runs, and with nothing in either log that would be the mod's, is a rig fault: the
#      network or the mod, not told apart.
#   3. The right password: in. Each sees the other; each walks and the other sees it; gold goes through one chest.
#   4. Leaves by the menu, joins again with the address the menu kept, leaves, and the VM stops hosting.
# Every setting is put back in the menu, then both ini files are compared with the copy made before and put back byte for
# byte; a run stopped inside the step has them put back by smoke.sh's restore (address_restore). The address and the password are never printed, and no plugin log may hold them. The usual session (this PC hosts
# through Steam) is not made again: the next step that needs one makes it.

ADDR_WALKS=${ADDR_WALKS:-"@17900,-47421,1.0 @18500,-47350,1.0"}   # on the road by SMOKE_CELL: this PC's player, then the VM's, past it
ADDR_JOIN=${ADDR_JOIN:-25}   # s for a join to be answered
ADDR_AT="" ADDR_ME="" ADDR_PW=""   # the VM's address, this PC's as the VM sees it, the password
declare -A ADDR_FROM=([host]=0 [vm]=0)   # how many lines each log's delta held as the step began

# addr_ini <who> <key>: that setting's value in SkyrimCoop.ini ("" when it is empty or not there); never printed by a check
addr_ini() {
	if [ "$1" = host ]; then cat "$HOST_GAME/$MENU_INI" 2>/dev/null; else vmssh "Get-Content -LiteralPath '$VM_GAME/$MENU_INI'"; fi |
		tr -d '\r' | sed -nE "s/^[[:space:]]*$2[[:space:]]*=[[:space:]]*(.*[^[:space:]])[[:space:]]*\$/\1/p" | head -1
}
# addr_hide: stdin with the address and the password masked
addr_hide() {
	local s; s=$(cat)
	[ -n "$ADDR_AT" ] && s=${s//"$ADDR_AT"/(address)}
	[ -n "$ADDR_ME" ] && s=${s//"$ADDR_ME"/(address)}
	[ -n "$ADDR_PW" ] && s=${s//"$ADDR_PW"/(password)}
	printf '%s\n' "$s"
}
addr_say() { dc "$1" "${2:-session status}" | addr_hide | cut -c1-200; }   # masked first: a cut through an address would not match
# addr_log <who>: its plugin's log since the step began. No mark of its own: `final` still judges what came before
addr_log() { tail -n +$((${ADDR_FROM[$1]} + 1)) "$(log_delta_file "$1")"; }
addr_logged() { grep -caE -- "$2" <<<"$(addr_log "$1")"; }

# addr_rules <port>: the VM's inbound firewall rules in force that speak of SkyrimSE.exe and that UDP port:
# "allow=N block=N", or nothing when they could not be read. Read only.
addr_rules() {
	vmssh "\$a = 0; \$b = 0; \$exe = [IO.Path]::GetFullPath('$VM_GAME/SkyrimSE.exe'); \$p = New-Object -ComObject HNetCfg.FwPolicy2; foreach (\$r in \$p.Rules) { if (-not \$r.Enabled -or \$r.Direction -ne 1 -or (\$r.Profiles -band \$p.CurrentProfileTypes) -eq 0) { continue }; if (\$r.Protocol -ne 17 -and \$r.Protocol -ne 256) { continue }; if (\$r.serviceName) { continue }; \$n = [string]\$r.ApplicationName; if (\$n -and [Environment]::ExpandEnvironmentVariables(\$n) -ne \$exe) { continue }; if (-not \$n -and \$r.Protocol -eq 256) { continue }; \$l = [string]\$r.LocalPorts; if (\$l -and \$l -ne '*' -and (\$l -split ',') -notcontains '$1') { continue }; if (\$r.Action -eq 1) { \$a++ } else { \$b++ } }; 'allow=' + \$a + ' block=' + \$b" |
		grep -oE 'allow=[0-9]+ block=[0-9]+' | head -1
}

addr_in() { welcomed host && [ "$(field players "$(dc vm 'session status')")" -ge 1 ] 2>/dev/null; }
addr_out() { [ "$(field role "$(dc host 'session status')")" = none ] && [ "$(field players "$(dc vm 'session status')")" = 0 ]; }
addr_refused() { [ "$(addr_logged host 'Session: the host turned us away: .*[Pp]assword')" -ge 1 ]; }
# addr_mods_own: why a join with no welcome and no wrong password is the mod's own fault, or nothing
addr_mods_own() {
	if [ "$(addr_logged host 'Session: joining an address over UDP')" = 0 ]; then echo "the game never began to join"
	elif [ "$(addr_ini host sServerAddress)" != "$ADDR_AT" ]; then echo "the menu kept another address than the one typed"
	elif [ "$(addr_logged vm 'erver: listening on UDP port')" = 0 ]; then echo "the VM's server never said that it listens"
	elif [ "$(addr_logged vm 'erver: listening on UDP port .*this machine only')" != 0 ]; then echo "the VM's server listens on its own machine only"
	elif [ "$(addr_logged host 'Session: the host turned us away')" != 0 ] || [ "$(addr_logged vm 'erver: refused')" != 0 ]; then echo "turned away, but not for the password"
	elif ! addr_vm_hosts; then echo "the VM no longer hosts"; fi
}
addr_vm_hosts() { [ "$(field role "$(dc vm 'session status')")" = host ] && welcomed vm; }

# addr_transport <who> <auto|steam|enet>: the menu's Connection setting turned to it, read back from the ini
addr_transport() {
	local i
	menu_goto "$1" set:sTransport || return 1
	for i in 1 2 3; do
		[ "$(addr_ini "$1" sTransport)" = "$2" ] && return 0
		menu_press "$1" right >/dev/null; sleep 1
	done
	[ "$(addr_ini "$1" sTransport)" = "$2" ]
}
# addr_password <who> <old length> <new or empty>: the menu's Password typed over the old one, read back from the ini
addr_password() {
	menu_choose "$1" set:sPassword && menu_is "$1" typing 1 || return 1
	menu_erase "$1" "$2"
	[ -z "$3" ] || { dc "$1" "keys type $3" >/dev/null; sleep 1; }
	menu_press "$1" select >/dev/null; sleep 1
	[ "$(addr_ini "$1" sPassword)" = "$3" ]
}
# addr_settings <who>: that game's menu open on its settings
addr_settings() { menu_open "$1" && menu_keep_keys "$1" && menu_choose "$1" settings && menu_is "$1" page settings; }

# addr_join <typed|kept>: this PC's menu, Join by address: the address typed, or the one the menu kept from before
addr_join() {
	menu_open host && menu_keep_keys host && menu_choose host address && menu_is host typing 1 || return 1
	[ "$1" = kept ] || { dc host "keys type $ADDR_AT" >/dev/null; sleep 2; }
	menu_press host select >/dev/null; sleep 1
	menu_is host typing 0
}

# addr_leg <mover> <leg>: the mover walks it, the other's game sees it
addr_leg() {
	local w; w=$(other "$1")
	watch "$w"; move_leg "$1" "$w" "$2" "address: the $1 walks, the $w sees it"; unwatch "$w"
	[ "$MOVE_LEG_SKIPPED" = 0 ] || rig_setup walk "address: the $1 walks, the $w sees it" "it stood too near the leg's end: nothing was judged"
}
# addr_chest: the VM puts gold in a chest, this PC takes some of it out
addr_chest() {
	local list vlist chest
	doors_coc "$LOOT_CELL" || return
	sleep 3
	list=$(dc host "loot near $LOOT_NEAR"); vlist=$(dc vm "loot near $LOOT_NEAR")
	chest=$(loot_pick "$list" "$vlist" container) || { rig_setup state "address: a container near both players" "none within $LOOT_NEAR u in $LOOT_CELL"; return; }
	loot_give vm "$LOOT_GOLD_ID" "$LOOT_GOLD" && loot_trade vm put "$chest" "$LOOT_GOLD_ID" "$LOOT_GOLD" && loot_trade host take "$chest" "$LOOT_GOLD_ID" 5
}

addr_blocked() { rig_setup network "address: UDP $1 reaches the VM's game" "blocked: $2. Nothing of the join was tested; no rule is made here"; }

addr_play() {
	local port rules wrong=wrong7 r w why
	port=$(addr_ini vm iPort); port=${port:-7780}
	r=$(addr_ini host iPort); [ "${r:-7780}" = "$port" ] || { rig_setup state "address: one port in both ini files" "they differ"; return; }
	for w in host vm; do
		[ -z "$(addr_ini $w sPassword)" ] && [ -z "$(addr_ini $w sServerAddress)" ] ||
			{ rig_setup state "address: $w: no password or address of somebody's own in its ini" "one is set: left alone"; return; }
	done
	rules=$(addr_rules "$port")
	if [ -z "$rules" ]; then rig_setup network "address: the VM's firewall rules are read" "no answer"; return; fi
	if [ "$(field allow "$rules")" = 0 ] || [ "$(field block "$rules")" != 0 ]; then
		addr_blocked "$port" "the VM's firewall has $(field allow "$rules") rule(s) that let SkyrimSE.exe in on it and $(field block "$rules") that block it"; return
	fi
	pass "address: the VM's firewall lets SkyrimSE.exe in on UDP $port" "$rules"
	# the VM's address as this PC reaches it: the one its own ssh is on
	ADDR_AT=$(vmssh "(\$env:SSH_CONNECTION -split ' ')[2]" | grep -oE '^[0-9]{1,3}(\.[0-9]{1,3}){3}' | head -1)
	[ -n "$ADDR_AT" ] || { rig_setup network "address: the VM's address on the network both share" "none read"; return; }
	ADDR_ME=$(vmssh "(\$env:SSH_CONNECTION -split ' ')[0]" | grep -oE '^[0-9]{1,3}(\.[0-9]{1,3}){3}' | head -1)
	[ -n "$ADDR_ME" ] || { rig_setup network "address: this PC's address as the VM sees it" "none read: its log could not be looked through for it"; return; }
	ADDR_PW=rig$(od -An -N6 -tx1 /dev/urandom | tr -d ' \n')

	section "address: the VM hosts for a direct connection, with a password, through its menu"
	addr_settings vm && addr_transport vm enet && pass "vm: the menu's Connection is set to Direct" "" || { fail "vm: the menu's Connection is set to Direct" "$(addr_say vm menu)"; return; }
	addr_password vm 0 "$ADDR_PW" && pass "vm: a password is set in the menu" "(not printed)" || { fail "vm: a password is set in the menu" "$(addr_say vm menu)"; return; }
	menu_open vm && menu_choose vm host
	wait_until 20 addr_vm_hosts && pass "vm: hosts through the menu" "$(addr_say vm | cut -c1-60)" || { fail "vm: hosts through the menu" "$(addr_say vm)"; return; }
	expect_ge "vm: it hosts for direct connections" "$(addr_logged vm 'Session: hosting \(direct UDP')" 1
	menu_shut vm

	section "address: this PC's game types the address: refused with a wrong password, in with the right one"
	addr_settings host && addr_password host 0 "$wrong" || { fail "host: a wrong password is typed in the menu" "$(addr_say host menu)"; return; }
	addr_join typed || { fail "host: the menu takes the typed address" "$(addr_say host menu)"; return; }
	if wait_until "$ADDR_JOIN" addr_refused; then pass "host: a wrong password is refused" "$(addr_say host | cut -c1-60)"
	elif addr_in; then fail "host: a wrong password is refused" "it was let in"; return
	else
		why=$(addr_mods_own)
		if [ -n "$why" ]; then fail "host: a wrong password is refused" "$why; $(addr_say host)"
		else rig_setup network "address: UDP $port reaches the VM's game" "no answer in $ADDR_JOIN s, though the VM's rules let it in and its server listens: the network or the mod, not told apart"; fi
		return
	fi
	expect_eq "vm: nobody came in with it" "$(field players "$(dc vm 'session status')")" 0
	wait_until 10 addr_out
	addr_settings host && addr_password host ${#wrong} "$ADDR_PW" || { fail "host: the right password is typed in the menu" "$(addr_say host menu)"; return; }
	addr_join kept || { fail "host: the menu kept the address" "$(addr_say host menu)"; return; }
	wait_until "$ADDR_JOIN" addr_in && pass "host: joins by the address with the right password" "$(addr_say host | cut -c1-60)" || { fail "host: joins by the address with the right password" "$(addr_say host)"; return; }
	menu_shut host
	for w in host vm; do
		wait_until 30 placed $w && pass "$w: a stand-in of its friend is there" "" || fail "$w: a stand-in of its friend is there" "$(addr_say $w standins)"
	done

	section "address: each sees the other walk, and one chest"
	set -- $ADDR_WALKS
	addr_leg host "$1"; addr_leg vm "$2"
	addr_chest

	section "address: leaves by the menu, joins again, leaves"
	menu_open host && menu_choose host leave
	wait_until 20 addr_out && pass "host: leaves by the menu, and is gone from the VM's session" "" || { fail "host: leaves by the menu, and is gone from the VM's session" "$(addr_say host)"; return; }
	sleep 3
	addr_join kept || { fail "host: joins again with the address the menu kept" "$(addr_say host menu)"; return; }
	wait_until "$ADDR_JOIN" addr_in && pass "host: joins again with the address the menu kept" "$(addr_say host | cut -c1-60)" || { fail "host: joins again with the address the menu kept" "$(addr_say host)"; return; }
	wait_until 30 placed vm && pass "vm: its friend's stand-in is there again" "" || fail "vm: its friend's stand-in is there again" "$(addr_say vm standins)"
	menu_open host && menu_choose host leave
	wait_until 20 addr_out && pass "host: leaves again" "" || fail "host: leaves again" "$(addr_say host)"
	menu_shut host
}

# addr_unsaid: neither plugin's log since the step began holds the address or the password (players attach that log to
# public reports)
addr_unsaid() {
	local w f n
	for w in host vm; do
		f=$A_OUT/address-log-$w.txt; addr_log $w > "$f"; n=$(grep -c . "$f" 2>/dev/null)
		if [ "${n:-0}" = 0 ]; then fail "$w: its log holds neither the address nor the password" "no line read"
		elif grep -qF -e "$ADDR_PW" -e "$ADDR_AT" -e "$ADDR_ME" "$f"; then fail "$w: its log holds neither the address nor the password" "$(grep -cF -e "$ADDR_PW" -e "$ADDR_AT" -e "$ADDR_ME" "$f") line(s) do, the first: $(grep -F -e "$ADDR_PW" -e "$ADDR_AT" -e "$ADDR_ME" "$f" | head -1 | addr_hide | cut -c1-160)"
		else pass "$w: its log holds neither the address nor the password" "$n new lines"; fi
	done
}
# addr_back <who> <Connection before>: out of the session, and its settings as they were, in the menu (the game holds them in memory too)
addr_back() {
	dc "$1" 'session leave' >/dev/null; sleep 2
	if addr_settings "$1" && addr_transport "$1" "$2" && addr_password "$1" $((${#ADDR_PW} + 6)) ""; then echo "     $1: Connection and password are as before in its menu"
	else rig_setup state "address: $1: Connection and password are put back in its menu" "$(addr_say "$1" menu)"; fi
	menu_shut "$1"; dc "$1" 'keys off' >/dev/null
}

# address_restore <run folder>: both ini files as before the step, when a run was stopped inside it. smoke.sh calls it once
# both games are closed and before the install is undone (which leaves a changed file alone), and from --restore too.
address_restore() {
	local f=$1/address-inis w want now A_OUT=$1
	[ -s "$f" ] || return 0
	while read -r w want; do
		menu_put_ini "$w" "$want" >/dev/null 2>&1 </dev/null; now=$(menu_ini "$w" </dev/null)
		if [ -n "$now" ] && [ "$now" = "$want" ]; then pass "restore: the $w's SkyrimCoop.ini is as before the address step" "the step was stopped half way"
		elif [ -z "$now" ]; then warn "restore: the $w's SkyrimCoop.ini is as before the address step" "not read: look for a password and an address in it"
		else fail "restore: the $w's SkyrimCoop.ini is as before the address step" "NOT put back: it may hold the test's password and address"; fi
	done < "$f"
	mv "$f" "$f.done"
}

step_address() {
	local w hini vini ht vt
	section "address: a join by a typed address (the VM hosts, this PC's game joins)"
	for w in host vm; do menu_keep_ini $w || { rig_fault state "$w: SkyrimCoop.ini is copied before the step" "no copy made"; return; }; done
	hini=$(menu_ini host); vini=$(menu_ini vm)
	[ -n "$hini" ] && [ -n "$vini" ] || { rig_fault state "both: SkyrimCoop.ini is read before the step" "no hash"; return; }
	ht=$(addr_ini host sTransport); vt=$(addr_ini vm sTransport)
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	printf 'host %s\nvm %s\n' "$hini" "$vini" > "$A_OUT/address-inis"   # until both are back: address_restore
	for w in host vm; do ADDR_FROM[$w]=$(grep -c "" "$(log_delta_file $w)"); done
	ADDR_AT="" ADDR_ME="" ADDR_PW=""
	addr_play
	if [ -n "$ADDR_PW" ]; then   # something may have been set
		addr_unsaid
		addr_back host "${ht:-auto}"; addr_back vm "${vt:-auto}"
	fi
	menu_put_ini host "$hini"; menu_put_ini vm "$vini"
	ht=$(menu_ini host); vt=$(menu_ini vm)
	for w in "host $ht $hini" "vm $vt $vini"; do
		set -- $w
		if [ $# = 3 ]; then expect_eq "$1: SkyrimCoop.ini is as before the step, byte for byte" "$2" "$3"
		else rig_setup network "$1: SkyrimCoop.ini is read after the step" "no answer: the restore looks again"; fi
	done
	[ "$ht $vt" = "$hini $vini" ] && rm -f "$A_OUT/address-inis"
	ADDR_AT="" ADDR_ME="" ADDR_PW=""
}

# --- self-test: both games' menus, sessions and ini files faked in files ---------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; F=$d/f
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }; watch() { :; }; unwatch() { :; }
	wait_until() { local n; shift; for n in 1 2 3; do "$@" && return 0; done; return 1; }
	g() { cat "$F/$1" 2>/dev/null; }; p() { printf '%s' "$2" > "$F/$1"; }
	ini() { sed -nE "s/^$2 = (.*)/\1/p" "$F/$1.ini"; }
	ini_set() { sed -i -E "s/^$2 =.*/$2 = $3/" "$F/$1.ini"; }
	log_delta_file() { echo "$F/$1.log"; }
	said() { echo "$2" >> "$F/$1.log"; }
	menu_ini() { md5sum "$F/$1.ini" | cut -d' ' -f1; }
	menu_keep_ini() { cp "$F/$1.ini" "$F/$1.kept"; }
	menu_put_ini() { [ "$(menu_ini "$1")" = "$2" ] || { cp "$F/$1.kept" "$F/$1.ini"; echo "copy back $1"; }; }
	addr_ini() { ini "$1" "$2"; }
	vmssh() { case "$1" in *FwPolicy2*) echo "$RULES" ;; *SSH_CONNECTION*'[2]'*) echo 192.0.2.7 ;; *SSH_CONNECTION*) echo 192.0.2.9 ;; esac; }
	doors_coc() { :; }; loot_pick() { echo 0001A6B0; }; loot_give() { :; }; loot_trade() { pass "$1 $2 chest" "$5"; }
	move_leg() { MOVE_LEG_SKIPPED=0; if addr_in; then pass "$4" x; else fail "$4" "no session"; fi; }
	# the fake menu: pages main and settings, the rows a player sees, the text box
	rows() { if [ "$(g "$1.page")" = settings ]; then echo "set:sPassword set:sTransport back"; elif [ "$(g "$1.role")" = none ]; then echo "host friends address settings close"; else echo "leave settings close"; fi; }
	press() {
		local w=$1 k=$2 r n at; r=($(rows "$w")); n=${#r[@]}; at=$(g "$w.at"); at=${at:-0}
		if [ "$(g "$w.typing")" = 1 ]; then
			[ "$k" = select ] && { p "$w.typing" 0; if [ "$(g "$w.box")" = address ]; then ini_set "$w" sServerAddress "$(g "$w.text")$TYPO"; join "$w"; else ini_set "$w" sPassword "$(g "$w.text")"; fi; }
			return
		fi
		case $k in down) at=$(((at + 1) % n)) ;; up) at=$(((at + n - 1) % n)) ;;
			right) [ "${r[at]}" = set:sTransport ] && [ -z "$STUCK" ] && case "$(ini "$w" sTransport)" in auto) ini_set "$w" sTransport steam ;; steam) ini_set "$w" sTransport enet ;; *) ini_set "$w" sTransport auto ;; esac ;;
			select) case "${r[at]}" in
				settings) p "$w.page" settings; at=0 ;; address) p "$w.typing" 1; p "$w.box" address; p "$w.text" "$(ini "$w" sServerAddress)" ;;
				set:sPassword) p "$w.typing" 1; p "$w.box" password; p "$w.text" "$(ini "$w" sPassword)" ;;
				host) p "$w.role" host; said "$w" "[x] Server: server: listening on UDP port 7780$ONLY (max 4 players)"; said "$w" "[x] Session: hosting ($([ "$(ini "$w" sTransport)" = enet ] && echo direct UDP || echo friends join through Steam), up to 4 players)" ;;
				leave) p "$w.role" none; [ "$w" = host ] && p vm.players 0 ;; esac ;;
		esac; p "$w.at" "$at"
	}
	join() {
		p "$1.role" friend; p "$1.in" 0
		[ -n "$NEVER" ] || said "$1" "[x] Session: joining an address over UDP"
		[ -n "$CUT" ] && _rig_stop "cut" "the self-test stops the run here"
		[ -n "$BLOCKED" ] && return
		[ -n "$OTHER" ] && { said vm "[x] Server: server: refused (a player): another mod"; return; }
		[ -n "$LEAK" ] && said vm "[x] Server: a player at $LEAK"
		if [ "$(ini "$1" sPassword)" = "$(ini vm sPassword)" ] || [ -n "$OPEN" ]; then p "$1.in" 1; p vm.players 1
		else said "$1" "[x] Session: the host turned us away: Wrong password."; said vm "[x] Server: server: refused (a player): wrong password"; p "$1.role" none; fi
	}
	dc() {
		local w=$1 k r; echo "$1 $2" >> "$F/said"
		case "$2" in
			menu) echo "open=$(g "$w.open") page=$(g "$w.page") focus=$(r=($(rows "$w")); at=$(g "$w.at"); echo "${r[${at:-0}]}") typing=$(g "$w.typing") rows=$(rows "$w" | tr ' ' ',')" ;;
			"menu open") p "$w.open" 1; p "$w.page" main; p "$w.at" 0; p "$w.typing" 0 ;;
			"menu close") p "$w.open" 0 ;;
			"menu press "*) for k in ${2#menu press }; do press "$w" "$k"; done ;;
			"keys type "*) p "$w.text" "$(g "$w.text")${2#keys type }" ;;
			"keys press backspace"*) r=$(g "$w.text"); p "$w.text" "${r%?}" ;;
			"session leave") p "$w.role" none; [ "$w" = host ] && p vm.players 0 ;;
			"session status") r=$(g "$w.role"); echo "role=$r connection=up welcomed=$([ "$r" = host ] && echo 1 || g "$w.in") players=$([ "$w" = vm ] && g vm.players || echo 0)" ;;
			standins) echo "players=1 player 2 standin=FF0008AE at=(1,2,3)" ;;
			*) echo ok ;;
		esac
	}
	run() {  # run <name>: the step on fresh fakes; its lines
		rm -rf "$F"; mkdir -p "$F"; A_OUT=$d/run-$1; mkdir -p "$A_OUT"; a_init "addr$1" >/dev/null
		for w in host vm; do printf 'sTransport = auto\nsPassword = %s\nsServerAddress = \niPort = 7780\n' "$OWNPW" > "$F/$w.ini"; p $w.role none; p $w.in 0; p $w.open 0; p $w.page main; p $w.typing 0; p $w.at 0; printf '[x] Config: read\n[x] an old line that names 192.0.2.7\n' > "$F/$w.log"; cp "$F/$w.ini" "$F/$w.first"; done
		p vm.players 0; step_address 2>&1
	}
	a_on_stop() { [ -n "$NOBACK" ] || address_restore "$A_OUT"; }   # as smoke.sh's restore does
	same() { cmp -s "$F/host.ini" "$F/host.first" && cmp -s "$F/vm.ini" "$F/vm.first" && echo same; }
	c() { grep -cE "$1" <<<"$o"; }
	RULES="allow=1 block=0"; BLOCKED=""; OPEN=""; LEAK=""; STUCK=""; OWNPW=""; TYPO=""; ONLY=""; NEVER=""; CUT=""; OTHER=""; NOBACK=""
	o=$(run 1); t "address: a good run passes" "$(c '^(FAIL|RIG|RIGFAULT|WARN)') $(c '^PASS host: a wrong password is refused') $(c '^PASS host: joins by') $(c '^PASS host: joins again') $(c '^PASS .*chest') $(c '^PASS address: the .* sees it')" "0 1 1 1 2 2"
	t "address: ... both ini files as before" "$(same)" same
	t "address: ... the settings put back in the menu, not only in the file" "$(c '^copy back vm') $(c 'as before in its menu')" "0 2"
	t "address: ... the address and the password never printed" "$(grep -cF -e 192.0.2.7 -e "rig[0-9a-f]{12}" <<<"$o") $(grep -cE 'rig[0-9a-f]{12}' <<<"$o") $(grep -c 'keys type 192.0.2.7' "$F/said")" "0 0 1"
	RULES="allow=0 block=0"; o=$(run 2); t "address: no firewall rule: said blocked, no FAIL, nothing hosted" "$(c '^FAIL') $(c '^RIGFAULT.*blocked: the VM') $(grep -c '^vm menu' "$F/said")" "0 1 0"
	RULES="allow=1 block=1"; o=$(run 3); t "address: a rule that blocks: said blocked" "$(c '^FAIL') $(c '^RIGFAULT.*blocked: the VM')" "0 1"
	RULES=""; o=$(run 4); t "address: rules not read are no pass" "$(c '^PASS address: the VM.s firewall') $(c '^RIGFAULT')" "0 1"
	RULES="allow=1 block=0"; BLOCKED=1; o=$(run 5); t "address: no answer and nothing of the mod's: a rig fault that says so; settings back" "$(c '^FAIL') $(c '^RIGFAULT.*not told apart') $(same)" "0 1 same"
	NEVER=1; o=$(run 5a); t "address: no answer, the join never began: FAIL" "$(c '^FAIL host: a wrong .*never began') $(c '^RIGFAULT') $(same)" "1 0 same"
	NEVER=""; TYPO=8; o=$(run 5b); t "address: no answer, the menu kept another address: FAIL, not printed" "$(c '^FAIL host: a wrong .*another address') $(c '^RIGFAULT') $(c '192\.0\.2') $(same)" "1 0 0 same"
	TYPO=""; ONLY=" (this machine only)"; o=$(run 5c); t "address: no answer, the VM's server listens to itself only: FAIL" "$(c '^FAIL host: a wrong .*own machine only') $(c '^RIGFAULT') $(same)" "1 0 same"
	ONLY=""; BLOCKED=""; OTHER=1; o=$(run 5d); t "address: turned away for something else: FAIL" "$(c '^FAIL host: a wrong .*not for the password') $(c '^RIGFAULT') $(same)" "1 0 same"
	OTHER=""; CUT=1; o=$(run 5e); t "address: the run stopped inside the step: the restore puts both ini files back" "$(same) $(grep -hc $'^PASS\t.*restore: the .*ini is as before the address step' "$d"/run-5e/results.tsv) $([ -e "$d/run-5e/address-inis" ] || echo marked)" "same 2 marked"
	NOBACK=1; o=$(run 5f); t "address: ... which this self-test sees when it is not done" "$(same) $([ -e "$d/run-5f/address-inis" ] && echo open)" " open"
	NOBACK=""; CUT=""; OPEN=1; o=$(run 6); t "address: a wrong password let in fails" "$(c '^FAIL host: a wrong password is refused') $(same)" "1 same"
	OPEN=""; LEAK=192.0.2.9; o=$(run 7a); t "address: the VM's log that names where this PC joins from fails, masked" "$(c '^FAIL vm: its log holds') $(c '\(address\)') $(c '192\.0\.2')" "1 1 0"
	LEAK=192.0.2.7; o=$(run 7); t "address: a log that names the address fails, the address masked" "$(c '^FAIL vm: its log holds') $(c '\(address\)') $(grep -cF 192.0.2.7 <<<"$o")" "1 1 0"
	LEAK=""; STUCK=1; o=$(run 8); t "address: a Connection setting that does not turn fails" "$(c "^FAIL vm: the menu's Connection") $(same)" "1 same"
	STUCK=""; OWNPW=mine; o=$(run 9); t "address: somebody's own password is left alone" "$(c '^RIGFAULT.*own in its ini') $(same) $(c mine)" "1 same 0"
	t "address is a step, before final, run only when named" "$(case " $STEPS " in *" address "*"final "*) echo yes;; esac) $(case " $OPTIN_STEPS " in *" address "*) echo yes;; esac) $([ -n "${STEP_INFO[address]:-}" ] && echo yes)" "yes yes yes"
	[ $bad -eq 0 ] && echo "address.sh selftest: all ok" || echo "address.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
