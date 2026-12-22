#!/bin/bash
# A new character's face, made in the game's own character menu by its own callbacks (helper ShootCam.dll, one line a
# connection on 127.0.0.1 after its token). Used the same way for all three games, so what the scout proved is what runs in the shoot.
#   camtoken() { ... }   the caller's: camtoken <helper port> prints that game's helper token (ShootCam.token beside SKSE's logs)
#   . face.sh; face <helper port> <faces/who.txt> <function that sends a developer-channel line>
# The recipe, one a line: race <editor id> | sex <0|1> | set <callback> <index> <value> | name <name>
# No save is made or read. Any message box stops it: nothing is answered.
cam() {  # cam <port> <line>
	local out
	{ exec 4<>"/dev/tcp/127.0.0.1/$1"; } 2>/dev/null || { echo "error: no helper on port $1"; return 1; }
	printf 'auth %s\n%s\n' "$(camtoken "$1")" "$2" >&4; read -t 10 -r out <&4; [ "${out%$'\r'}" = ok ] && read -t 10 -r out <&4; exec 4>&-; printf '%s\n' "${out%$'\r'}"
}
face() {
	local port=$1 file=$2 dev=$3 r="" i a b c d at
	"$dev" "console showracemenu" >/dev/null
	for i in $(seq 1 30); do sleep 1; r=$(cam "$port" races); [[ $r == sex=* ]] && break; done
	[[ $r == sex=* ]] || { echo "STOP: the character menu did not open ($r)"; return 1; }
	while read -r a b c d <&5; do
		case $a in
		race)
			r=$(cam "$port" races); at=$(tr '|' '\n' <<<"$r" | sed -n "s/^ *\([0-9]*\) $b *$/\1/p" | head -1)
			[ -n "$at" ] || { echo "STOP: no race $b in the menu: $r"; return 1; }
			[ "$(sed -n 's/^sex=[0-9]* race=\([0-9]*\).*/\1/p' <<<"$r")" = "$at" ] || { cam "$port" "race $at" >/dev/null; sleep 4; } ;;
		sex) [ "$(cam "$port" races | sed -n 's/^sex=\([0-9]*\).*/\1/p')" = "$b" ] || { cam "$port" "sex $b" >/dev/null; sleep 4; } ;;
		set)
			at=$(cam "$port" sliders | tr '|' '\n' | sed -n "s/^ *\([0-9]*\) $b type=[0-9]* index=$c .*/\1/p" | head -1)
			[ -n "$at" ] || { echo "STOP: no slider $b $c here"; return 1; }
			r=$(cam "$port" "set $at $d"); [ "$r" = done ] || { echo "STOP: $b $c $d: $r"; return 1; }; sleep 1 ;;
		name) cam "$port" "name $b" >/dev/null; sleep 3 ;;
		esac
	done 5< <(tr -d '\r' <"$file")
	r=$(cam "$port" races); [[ $r == error* ]] || { echo "STOP: the character menu is still open"; return 1; }
	echo "face done: $("$dev" faces | grep -oE '(race|female|hash|tints)=[^ ]*' | tr '\n' ' ')"
}
