#!/bin/bash
# The other two games' side of the photo shoot, run from Git Bash on the PC that hosts (its game and the VM's).
#   RIG_TOOLS=<checkout>/tools/rig bash players.sh new [host|vm]   a NEW character in each game: coc from the main menu, its
#                                                                  face made in the character menu, clothes, weapons, god mode
#   bash players.sh lists                                        no game needed: every console line and id in the lists is one of the
#                                                                  five base files' (ids.txt); each other command checks this first
#   RIG_TOOLS=... bash players.sh ports                            before the games start: 7795 free in both, 7796 free here
#   RIG_TOOLS=... bash players.sh check                            nothing loaded, no box open, autosaves off, helper there
#   RIG_TOOLS=... bash players.sh look <host|vm> <0|1>             1: that game's free camera on its two friends, HUD hidden, for
#                                                                  the trial picture (the picture is taken by your own means); 0: back
#   RIG_TOOLS=... bash players.sh <scene> [host|vm]                both (or one) to their places, dressed and posed; the
#                                                                  host sets hour, weather and creature; then says READY
#   RIG_TOOLS=... bash players.sh run <scene> <scene> ...          the whole shoot in one command: at each scene both hold still
#                                                                  until the camera PC's player has come and left again
#   RIG_TOOLS=... bash players.sh out [host|vm]                    last of all, that game closed: its ShootCam.token removed, and said so
#   RIG_TOOLS=... bash players.sh rest                             pads let go, hour and weather given back
# It reads out/players-<scene>.txt beside it (shoot.js write makes them). NO SAVE IS LOADED OR MADE: a console line that saves,
# loads or quits is refused here, a game that loaded a save since it started is refused, and any message box stops the script
# (nothing is answered). The helper is ShootCam.dll in each game's Data/SKSE/Plugins, put there with the games closed and taken
# out after; it listens on 127.0.0.1:7795 of its own machine only and wants its token (ShootCam.token beside SKSE's logs).
# Nothing here is a password or a Steam name: the games are reached as the rig's scripts reach them (env.sh).
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Only what every player has: ids.txt names each form, place and race the lists may use, with the base file it is from
# (Skyrim.esm, Update.esm, Dawnguard.esm, HearthFires.esm, Dragonborn.esm). A console command not known here is refused too.
lists() {
	local bad f
	for f in "$HERE/ids.txt" "$HERE/out/kit-host.txt" "$HERE/out/kit-vm.txt" "$HERE/faces/host.txt" "$HERE/faces/vm.txt"; do [ -s "$f" ] || { echo "STOP: no $f"; return 1; }; done
	bad=$({ awk -F'\t' '$1 == "creature" { print "placeatme " $2; next } $1 != "expect" { print $3 }' "$HERE"/out/players-*.txt "$HERE"/out/kit-*.txt; awk '$1 == "race" { print "race " $2 }' "$HERE"/faces/*.txt; } | tr -d '\r' | awk -v ids="$HERE/ids.txt" '
		BEGIN { FS = " "; while ((getline line < ids) > 0) { sub(/\r$/, "", line); split(line, p, "\t"); if (p[2] ~ /^(Skyrim|Update|Dawnguard|HearthFires|Dragonborn)\.esm$/) ok[toupper(p[1])] = 1 } }
		function id(v) { v = toupper(v); if (v ~ /^[0-9A-F]+$/) sub(/^0+/, "", v); if (!(v in ok)) print "not in the base files: " $0 }
		$1 == "race" || $1 == "placeatme" { id($2); next }
		$1 != "console" { if ($1 !~ /^(pad|sneak|draw|third|lookat)$/) print "unknown line: " $0; next }
		$2 == "coc" || $2 == "cow" || $2 == "fw" { id($3); next }
		$2 == "tgm" || ($2 == "set" && ($3 == "timescale" || $3 == "gamehour")) { next }
		$2 ~ /^player\.(additem|equipitem|addspell|equipspell|cast)$/ { id($3); next }
		$2 ~ /^player\.(setpos|setangle|removeallitems)$/ { next }
		$2 ~ /^[0-9A-Fa-f]+\.disable$/ { sub(/\.disable$/, "", $2); id($2); next }  # people or triggers that stand there, in this unsaved game only
		$2 ~ /^[0-9A-Fa-f]+\.kill$/ { sub(/\.kill$/, "", $2); id($2); next }  # enemies that disable does not take away
		{ print "unknown console line: " $0 }' | sort -u)
	[ -z "$bad" ] || { echo "STOP: the lists hold what not every player has, or a line this script does not know:"; echo "$bad"; return 1; }
	echo "the lists hold only the base game's own ($(grep -c . "$HERE/ids.txt") ids known)"
}
[ "${1:-}" != lists ] || { lists; exit; }
lists >&2 || exit 3
. "${RIG_TOOLS:?the checkout that has tools/rig}/env.sh"
set -u
[ "${1:-}" = out ] || [ "${1:-}" = ports ] || tunnel || { say "the VM's channel is not reachable"; exit 1; }
. "$HERE/face.sh"
camtoken() {  # the helper's own token, made new at that game's start; never printed
	if [ "$1" = 7795 ]; then tr -d "[:space:]" <"$HOST_SKSE/ShootCam.token" 2>/dev/null
	else [ -s "$HERE/.vm.tok" ] || (umask 077; vmssh "Get-Content '$VM_SKSE/ShootCam.token' -Raw" | tr -d "[:space:]" >"$HERE/.vm.tok"); cat "$HERE/.vm.tok"; fi
}
rm -f "$HERE/.vm.tok"; way=""; trap 'rm -f "$HERE/.vm.tok"; [ -z "$way" ] || { kill "$way"; wait "$way"; } 2>/dev/null' EXIT  # only the tunnel this run opened
VM_CAM_PORT=7796  # here, to the VM's own 7795
camport() { [ "$1" = host ] && echo 7795 || echo "$VM_CAM_PORT"; }
say_host() { send host "$1"; }
say_vm() { send vm "$1"; }
stop() { say "STOP: $*"; exit 3; }
heard() { (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null; }  # something listens there on this PC
vmheard() { vmssh "if (Get-NetTCPConnection -State Listen -LocalPort $1 -ErrorAction SilentlyContinue) { 'taken' } else { 'free' }" | tr -d '\r'; }
open_way() {  # the way to the VM's helper, for this run only
	local i
	heard "$VM_CAM_PORT" && stop "port $VM_CAM_PORT is taken on this PC by something that is not this run's: nothing done"
	ssh -i "$VM_KEY" -N -L "$VM_CAM_PORT:127.0.0.1:7795" -o ServerAliveInterval=30 -o ExitOnForwardFailure=yes -o BatchMode=yes -o ConnectTimeout=20 "$VM_SSH" >/dev/null 2>&1 &
	way=$!
	for i in $(seq 1 40); do sleep 0.5; heard "$VM_CAM_PORT" && return; kill -0 "$way" 2>/dev/null || break; done
	stop "the way to the VM's helper (port $VM_CAM_PORT) did not open"
}
helperlog() { if [ "$1" = host ]; then cat "$HOST_SKSE/ShootCam.log" 2>/dev/null; else vmssh "Get-Content -LiteralPath '$VM_SKSE/ShootCam.log' -ErrorAction SilentlyContinue"; fi; }
loaded() {  # the game loaded a save since it started
	if [ "$1" = host ]; then grep -c 'Load: about to load' "$HOST_SKSE/SkyrimCoop.log"
	else vmssh "if (-not (Test-Path '$VM_SKSE/SkyrimCoop.log')) { 'no log' } else { @(Select-String -Path '$VM_SKSE/SkyrimCoop.log' -Pattern 'Load: about to load').Count }"; fi
}
fit() {  # fit <who>: nothing loaded, no box, the helper answers
	local n b
	n=$(loaded "$1"); [ "$n" = 0 ] || stop "$1: a save was loaded in this game (or its log can't be read: '$n')"
	b=$(send "$1" boxes); [[ $b == *MessageBox* || -z $b || $b == error* ]] && stop "$1: a message box is up, or no answer: $b"
	[[ $(helperlog "$1") == *"is taken"* ]] && stop "$1: port 7795 was taken when this game started, so its helper did not start: close what holds it, then start the game again"
	b=$(cam "$(camport "$1")" pos); [[ $b == error:\ no\ helper* || $b == error:\ not\ auth* || -z $b ]] && stop "$1: ShootCam.dll does not answer"
	b=$(autosaves "$1"); [ "$b" = off ] || stop "$1: autosaves are not off: $b"
}
autosaves() {  # off, or which are on (SkyrimPrefs.ini, [MAIN]); no line at all counts as on: the game's own default
	local t k bad=""
	if [ "$1" = host ]; then t=$(cat "$HOST_MYGAMES/SkyrimPrefs.ini" 2>/dev/null); else t=$(vmssh "Get-Content '$VM_MYGAMES/SkyrimPrefs.ini'"); fi
	for k in bSaveOnPause bSaveOnTravel bSaveOnWait bSaveOnRest; do tr -d '\r' <<<"$t" | grep -qiE "^ *$k *= *0" || bad="$bad $k"; done
	echo "${bad:-off}"
}
new() {
	local who=$1 r i
	fit "$who"
	if [[ $(send "$who" where) == not\ in\ world* ]]; then
		send "$who" "console coc Riverwood" >/dev/null
		for i in $(seq 1 60); do sleep 1; [[ $(send "$who" where) == not\ in\ world* ]] || break; done; sleep 4
	fi
	fit "$who"
	play "$HERE/out/kit-$who.txt"  # dressed first: the start's helmet hides the face
	r=$(face "$(camport "$who")" "$HERE/faces/$who.txt" "say_$who"); say "$who: $r"; [[ $r == *"face done"* ]] || exit 3
	fit "$who"; say "$who: new character ready, no save loaded"
}
send() { case $2 in *"console save"* | *"console load"* | *qqq* | *quitgame*) say "refused: $2" >&2; echo "error: refused"; return ;; esac
	case $1 in host) host "$2" ;; vm) vm "$2" ;; esac; }
# press <who> <bit> <button> <on|off>: a pad button until the player's flag (where: flags=) reads so
press() {
	local i f
	for i in 1 2 3 4; do
		f=$(field flags "$(send "$1" where)"); f=$((f))
		if { [ "$4" = on ] && ((f & $2)); } || { [ "$4" = off ] && ! ((f & $2)); }; then echo ok; return; fi
		send "$1" "pad button $3 120" >/dev/null; sleep 1.8
	done
	echo "error: did not take"
}
third() {  # third person, or that player's own body is in none of its pictures
	local i a b
	for i in 1 2 3 4; do
		a=$(send "$1" where | sed -n "s/.*pos=(\([-0-9.]*\),\([-0-9.]*\),.*/\1 \2/p"); b=$(cam "$(camport "$1")" pos | sed -n "s/.* x=\([-0-9.]*\) y=\([-0-9.]*\).*/\1 \2/p")
		awk -v s="$a $b" 'BEGIN { n = split(s, v, " "); exit !(n == 4 && (v[1]-v[3])^2 + (v[2]-v[4])^2 > 3600) }' && { echo ok; return; }
		send "$1" "pad button rs 120" >/dev/null; sleep 1.5
	done
	echo "error: did not come on"
}
one() {
	local r i
	case $2 in
	"third on") r=$(third "$1") ;;
	"sneak on" | "sneak off") r=$(press "$1" 1 ls "${2#* }") ;;
	"draw on" | "draw off") r=$(press "$1" 4 x "${2#* }") ;;
	*) for i in 1 2 3 4 5 6 7 8 9 10; do r=$(send "$1" "$2"); [[ $r == later* ]] || break; sleep 1; done ;;
	esac
	[[ $r == error* || -z $r ]] && say "$1: $2 -> ${r:-no answer}"
	return 0
}
ids() { field ids "$(host "peace find $1 6000 all")"; }
creature() {  # creature <base> <x> <y> <z> <angle> [dead]
	local had id="" i
	had=$(ids "$1"); host "console player.placeatme $1 1" >/dev/null
	for i in 1 2 3 4 5 6 7 8 9 10; do
		sleep 0.5; for id in $(ids "$1" | tr ',' ' '); do [[ ",$had," == *",$id,"* || $id == - ]] || break 2; done; id=""
	done
	[ -n "$id" ] || { say "host: the creature $1 did not come"; return; }
	for i in tcai "setrestrained 1" "setpos x $2" "setpos y $3" "setpos z $4" "setangle z $5"; do host "console $id.$i" >/dev/null; done
	[ "${6:-}" != dead ] || { host "console $id.kill" >/dev/null; sleep 3; }  # a dragon left alive flies off
	say "host: creature $1 is $id"
}
play() {  # play <file> [who]
	local who wait what
	while IFS=$'\t' read -r who wait what <&3; do
		[ -n "$who" ] || continue
		case $who in
		creature) [ "${2:-host}" = host ] && creature $wait $what; continue ;;
		expect) [ -n "${2:-}" ] && [ "$2" != "$wait" ] && continue; say "$wait: planned ($what), $(send "$wait" where | grep -oE 'pos=\([^)]*\)|flags=[^ ]*' | tr '\n' ' ')"; continue ;;
		esac
		[ -n "${2:-}" ] && [ "$2" != "$who" ] && continue
		one "$who" "$what"; [ "$wait" = 0 ] || sleep "$wait"
	done 3<"$1"
}
# hold <list>: until the camera PC's player was at its place in that scene and is away again (5 minutes at most)
bram() {  # bram <x> <y> <z>: here | away
	send host standins | tr '|' '\n' | grep '^ player 1 ' | grep -oE ' at=\([-0-9.]+,[-0-9.]+,[-0-9.]+\)' | tr -d ' at=()' | awk -F, -v x="$1" -v y="$2" -v z="$3" '($1-x)^2 + ($2-y)^2 + ($3-z)^2 < 22500 { h = 1 } END { print h ? "here" : "away" }'
}
hold() {
	local x y z i seen=0 gone=0 r
	read -r x y z < <(tr -d '\r' <"$1" | awk -F'\t' '$1 == "expect" && $2 == "amd" { print $3 }')
	for i in $(seq 1 "${HOLD:-300}"); do
		r=$(bram "$x" "$y" "$z")
		if [ "$r" = here ]; then seen=1; gone=0; elif [ $seen = 1 ]; then gone=$((gone + 1)); [ $gone -ge 2 ] && return; fi
		sleep 1
	done
	say "the camera PC's player $([ $seen = 1 ] && echo 'did not leave' || echo 'never came'): going on"
}
case ${1:-} in new | check | look | run | [1-9] | [123][0-9]) case "$1${2:-}${3:-}" in run*) open_way ;; ${1}host*) ;; *) open_way ;; esac ;; esac
case ${1:-} in
ports)
	heard 7795 && stop "port 7795 is taken on this PC"
	heard "$VM_CAM_PORT" && stop "port $VM_CAM_PORT is taken on this PC"
	r=$(vmheard 7795); [ "$r" = free ] || stop "port 7795 in the VM: ${r:-no answer}"
	say "7795 is free in both, $VM_CAM_PORT is free here" ;;
new) for w in ${2:-host vm}; do new "$w"; done ;;
check) for w in host vm; do fit "$w"; say "$w: fit"; done ;;
look)
	p=$(camport "$2")
	if [ "${3:-1}" = 1 ]; then
		r=$(send "$2" where | sed -n 's/.*pos=(\([-0-9.]*\),\([-0-9.]*\),\([-0-9.]*\)).*/\1 \2 \3/p'); read -r x y z <<<"$r"
		cam "$p" "hud 0"; cam "$p" "aim $(awk -v x="$x" -v y="$y" -v z="$z" -v f="${FACE:-255}" 'BEGIN{a=f/57.29578; printf "%.1f %.1f %.1f %.1f %.1f %.1f 50", x+250*sin(a), y+250*cos(a), z+115, x, y, z+100}')"
	else cam "$p" off; cam "$p" "hud 1"; fi ;;
rest) for w in host vm; do send $w "pad off" >/dev/null; done; host "console rw" >/dev/null; host "console set timescale to 20" >/dev/null; say "let go" ;;
out)
	for w in ${2:-host vm}; do
		if [ "$w" = host ]; then
			tasklist //FI "IMAGENAME eq SkyrimSE.exe" 2>/dev/null | grep -qi skyrimse && stop "host: its game still runs"
			rm -f "$HOST_SKSE/ShootCam.token"; [ -e "$HOST_SKSE/ShootCam.token" ] && r=there || r=gone
		else r=$(vmssh "if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) { 'game runs' } else { Remove-Item -LiteralPath '$VM_SKSE/ShootCam.token' -ErrorAction SilentlyContinue; if (Test-Path -LiteralPath '$VM_SKSE/ShootCam.token') { 'there' } else { 'gone' } }" | tr -d '\r'); fi
		say "$w: ShootCam.token $r"; [ "$r" = gone ] || exit 3
	done ;;
run)  # the whole shoot: each scene's places, then nobody moves until the camera PC's player has come and gone
	shift; [ $# -gt 0 ] || { say 'run <scene> ...'; exit 2; }
	for n in "$@"; do [ -f "$HERE/out/players-$n.txt" ] || { say "no list for $n"; exit 2; }; done
	for w in host vm; do fit "$w"; done
	for n in "$@"; do
		f="$HERE/out/players-$n.txt"; play "$f" host & a=$!; play "$f" vm & b=$!; wait "$a" "$b"
		for w in host vm; do fit "$w"; done
		say "READY scene $n"; hold "$f"
	done; say "ALL SCENES DONE" ;;
[1-9] | [123][0-9]) f="$HERE/out/players-$1.txt"; [ -f "$f" ] || { say "no $f"; exit 2; }; for w in ${2:-host vm}; do fit "$w"; done; play "$f" "${2:-}"; for w in ${2:-host vm}; do fit "$w"; done; say "READY scene $1" ;;
*) sed -n '2,24p' "$0"; exit 2 ;;
esac
