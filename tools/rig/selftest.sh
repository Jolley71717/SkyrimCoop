#!/bin/bash
# selftest.sh: the rig harness's own tests, with no game, no VM and no rig (the Linux tests run it on every push):
# assert.sh (checks, the log delta, the privacy scan, the breaker, the verdicts), crashlib.sh (reading crash logs),
# the checks' lint (tools/lint-checks.sh: one that wants nothing is refused with its line),
# steps.sh and steps/*.sh (the steps' reading of the games' replies, both games faked) and smoke.sh (its options and wiring).
# Exit code: the number of parts that failed.
export VM_SSH=selftest-no-vm SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
failed=0
for part in "../lint-checks.sh --selftest" "../lint-checks.sh" "assert.sh selftest" "awards.sh selftest" "crashlib.sh selftest" "steps.sh selftest" "start.sh selftest" "selftest-sound.sh" "selftest-undo.sh" "steps/ready.sh selftest" "steps/card.sh selftest" "steps/loadprobe.sh selftest" "steps/jumps.sh selftest" "steps/newgame.sh selftest" "steps/bring.sh selftest" "steps/forms.sh selftest" "steps/npcs.sh selftest" "steps/npccombat.sh selftest" "steps/actions.sh selftest" "steps/faces.sh selftest" "steps/swim.sh selftest" "steps/swimprobe.sh selftest" "steps/ride.sh selftest" "steps/shots.sh selftest" "steps/sit.sh selftest" "steps/peace.sh selftest" "steps/doors.sh selftest" "steps/quests.sh selftest" "steps/jobs.sh selftest" "steps/clock.sh selftest" "steps/loot.sh selftest" "steps/drops.sh selftest" "steps/engine.sh selftest" "steps/gait-stats.sh selftest" "steps/gaits.sh selftest" "steps/pickpocket.sh selftest" "steps/jail.sh selftest" "steps/menu-read.sh selftest" "steps/menu.sh selftest" "steps/damage.sh selftest" "steps/npcspells.sh selftest" "steps/pairs.sh selftest" "steps/made.sh selftest" "steps/knocks.sh selftest" "steps/stagger.sh selftest" "steps/downed.sh selftest" "steps/talk.sh selftest" "steps/claws.sh selftest" "steps/pickups.sh selftest" "steps/traps.sh selftest" "steps/away.sh selftest" "steps/reconnect.sh selftest" "steps/mirror.sh selftest" "steps/rewards.sh selftest" "steps/travel.sh selftest" "steps/maps.sh selftest" "smoke.sh --selftest"; do
	echo "### $part"
	# shellcheck disable=SC2086
	bash "$here"/$part || { failed=$((failed + 1)); echo "### $part: FAILED"; }
done
[ $failed -eq 0 ] && echo "rig harness selftest: all ok" || echo "rig harness selftest: $failed part(s) FAILED"
exit $failed
