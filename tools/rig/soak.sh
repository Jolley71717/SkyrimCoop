#!/bin/bash
# soak.sh [soak.ps1's own options...]   the soak with two real games (docs/FASTLANE.md, "The soak"): tools/fastlane/soak.ps1
#                                       on the host's game, the VM's playing along (-Residents 1)
#
# Both games are up and in the world (start.sh --cell <cell>). A soak is real play, so the game's random encounters are on
# in both, however the games were started: start.sh and the steps switch them off. soak.ps1 sees to its own PC's game
# alone; here both are switched on and read back, and the soak does not start when one says they are not on.
# Hold the rig as for smoke.sh; the lock is kept fresh while the soak runs.
# Exit code: soak.ps1's own (0 PASS, 1 FAIL, 2 could not run, or not judged); 2 when the encounters are not on: nothing is judged.
export ENCOUNTERS=on
. "$(dirname "${BASH_SOURCE[0]}")/assert.sh"
. "$RIG/steps.sh"
set -u
soak=$RIG/../fastlane/soak.ps1
[ -f "$soak" ] || { echo "soak: no $soak in this tree"; exit 2; }
rig_guard || exit 2
# neither player is given an achievement (awards.sh): both games asked here, before and after; while it runs soak.ps1 asks its
# own PC's, which it holds the channel to, and the loop below the VM's
awards_check "before the soak" || { echo "NOT JUDGED  soak: $AWARDS_WHY"; exit 2; }
bad=0
for w in host vm; do
	why=$(encounters_on "$w")
	if [ -n "$why" ]; then echo "NOT JUDGED  soak: the game's random encounters are on in the $w's game: $why"; bad=1
	else echo "soak: the game's random encounters are on in the $w's game"; fi
done
[ $bad = 0 ] || exit 2
export SKYRIMCOOP_SOAK_ENCOUNTERS=both   # soak.ps1 says in its verdict that both games' switches were read
lost=$(mktemp)
( while sleep 240 && kill -0 $$ 2>/dev/null; do lock_keepalive; awards_check "in the soak" vm || { echo "$AWARDS_WHY" > "$lost"; break; }; done ) & keep=$!
trap 'kill $keep 2>/dev/null; rm -f "$lost"' EXIT
powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$soak")" -Residents 1 "$@"
rc=$?
[ -s "$lost" ] || awards_check "as the soak ended" || echo "$AWARDS_WHY" > "$lost"
[ ! -s "$lost" ] || { echo "NOT JUDGED  soak: $(cat "$lost")"; exit 2; }
exit $rc
