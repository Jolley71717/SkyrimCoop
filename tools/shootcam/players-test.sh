#!/bin/bash
# bram() and hold() of players.sh against made-up `standins` answers; no game needed. bash players-test.sh [players.sh]
F=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/players.sh}; bad=0
eval "$(sed -n '/^bram() {/,/^}/p; /^hold() {/,/^}/p' "$F")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
declare -F bram hold >/dev/null || { echo "FAIL: bram or hold not found in $F"; exit 1; }
send() { echo "$ANSWER"; }
is() { local r; r=$(bram 100 200 50); [ "$r" = "$2" ] && echo "ok: $1" || { echo "FAIL: $1: $r, not $2"; bad=1; }; }
one() { echo "stand-ins: 2 | player 1 standin=FF000801 placed=1 dressed=1 at=($1) target=($1) dist=9 | player 2 standin=FF000802 placed=1 dressed=1 at=($2) target=($2) dist=9"; }
ANSWER=$(one 100.0,200.0,50.0 9000.0,0.0,0.0); is "the camera PC's player at its place" here
ANSWER=$(one 9000.0,0.0,0.0 9100.0,0.0,0.0); is "nobody near" away
ANSWER=$(one 9000.0,0.0,0.0 180.0,200.0,50.0); is "only the second friend near that place" away
ANSWER=$(one 130.0,200.0,50.0 180.0,200.0,50.0); is "both near" here
ANSWER="stand-ins: 0"; is "no stand-in at all" away
# hold must end once player 1 has come and left, though the second friend stays near
printf 'expect\tamd\t100 200 50\n' >"$T/list"
say() { echo "$*" >"$T/said"; }
sleep() { :; }
send() { local n; n=$(cat "$T/n" 2>/dev/null || echo 0); echo $((n + 1)) >"$T/n"; if [ "$n" -ge 2 ] && [ "$n" -lt 5 ]; then one 100.0,200.0,50.0 180.0,200.0,50.0; else one 9000.0,0.0,0.0 180.0,200.0,50.0; fi; }
HOLD=12 hold "$T/list"
[ ! -e "$T/said" ] && [ "$(cat "$T/n")" = 7 ] && echo "ok: hold ends after player 1 left" || { echo "FAIL: hold: $(cat "$T/said" 2>/dev/null) after $(cat "$T/n") looks"; bad=1; }
exit $bad
