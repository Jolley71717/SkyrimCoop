#!/bin/bash
# steps/bring.sh: the rig step `bring` (Bring my friends: the bring key asks every other player to come; each friend's
# own game moves its own player to the asker, or refuses and says why), sourced by steps.sh.
#
#   step_bring                                  the step
#   bash tools/rig/steps/bring.sh selftest      the step's reading with both games faked (CI runs it)
#
# Moving the player is the feature here, so the bring itself is the move under test. Set-up places the players with coc
# only (console placement, said): never a moveto.
#   1. Far: the host in BRING_OUT (coc), the VM in BRING_FAR (coc), over BRING_MIN apart. The host brings (`bring`, as
#      the key and the F1 item do): within BRING_WAIT the VM is in the host's space within BRING_NEAR of it, the host's
#      came= and the VM's went= up by one.
#   2. Cooldown: the host brings again at once: its waited= up by one, the VM's heard= unchanged, and it stays put.
#   3. Refused: after the cooldown, the VM coc'd far again and its inventory menu shown (`drops menu open`, the UI's own
#      show message), the host brings: the host's refused:busy= up by one (the reason reached it), the VM's
#      refusedHere:busy= up, and the VM did not move (within BRING_STILL). The menu shut (b).
#   4. Interior from exterior: the host in BRING_IN (coc, an interior), the VM in BRING_FAR; the host brings: the VM is
#      in the host's interior cell within BRING_NEAR of it.
#   5. Exterior from interior: the VM in BRING_IN, the host in BRING_OUT; the host brings: the VM is outside in the
#      host's worldspace within BRING_NEAR of it.
#   6. Both back in SMOKE_CELL (coc).
# Not on the rig: the bring key itself (the dev command makes the same Ask), combat, a mount, down or dead (BringRules
# is unit tested), three players.

BRING_OUT=${BRING_OUT:-Riverwood}                    # the asker outside (Tamriel)
BRING_FAR=${BRING_FAR:-Falkreath}                    # the friend far away, outside (Tamriel)
BRING_IN=${BRING_IN:-RiverwoodSleepingGiantInn}      # an interior near BRING_OUT
BRING_MIN=${BRING_MIN:-10000}                        # u: the two apart before a bring from far
BRING_NEAR=${BRING_NEAR:-2048}                       # u: the friend from the asker once brought
BRING_STILL=${BRING_STILL:-200}                      # u: a friend that refused moved no more than this
BRING_WAIT=${BRING_WAIT:-60}                         # s: for the friend to arrive (a loading screen)
BRING_ANSWER_WAIT=${BRING_ANSWER_WAIT:-20}           # s: for an answer to reach the asker
BRING_COOLDOWN=${BRING_COOLDOWN:-11}                 # s: waited out between asks (BringRules::COOLDOWN 10 s)

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# br_n <bring status> <name>: a count of its head (asked= waited= came= heard= went=)
br_n() { field "$2" "$1"; }
# br_why <bring status> <refusedThere|refusedHere> <reason>: that reason's count in that list (0 when not listed)
br_why() {
	local part v
	case "$2" in
	refusedThere) part=$(sed -n 's/.* refused:\([^|]*\)|.*/\1/p' <<<"$1") ;;
	refusedHere) part=$(sed -n 's/.* refusedHere:\([^|]*\)|.*/\1/p' <<<"$1") ;;
	esac
	v=$(field "$3" "$part")
	echo "${v:-0}"
}

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

br_st() { dc "$1" 'bring status'; }
# br_coc <who> <cell>: that player put in that cell with coc, in the world; 1 (said, not healed) when not
br_coc() {
	local r; r=$(dc "$1" "console coc $2")
	if [ "$r" = ran ] && wait_until 90 in_world "$1"; then return 0; fi
	rig_unhealed state "bring: $1 put in $2 (coc)" "coc replied '$r'; $(dc "$1" where | cut -c1-120)"; return 1
}
# br_with <who> <asker>: who is in the asker's space within BRING_NEAR of it
br_with() {
	local d; in_world "$1" || return 1
	[ "$(space_in "$(dc "$1" where)")" = "$(space_in "$(dc "$2" where)")" ] || return 1
	d=$(dist2 "$(pos_of "$1")" "$(pos_of "$2")"); is_num "$d" && [ "$d" -le "$BRING_NEAR" ]
}
# br_up <who> <name> <from>: that count above from
br_up() { local v; v=$(br_n "$(br_st "$1")" "$2"); is_num "$v" && [ "$v" -gt "$3" ]; }
br_why_up() { local v; v=$(br_why "$(br_st "$1")" "$2" "$3"); [ "$v" -gt "$4" ]; }

# br_bring <label> <asker> <friend>: the asker brings; the friend arrives with it; its counts move
br_bring() {
	local a=$1 f=$2 label=$3 h0 g0 d
	h0=$(br_n "$(br_st "$a")" came); g0=$(br_n "$(br_st "$f")" went)
	is_num "$h0" && is_num "$g0" || { rig_unhealed state "bring: $label" "no bring status: '$(br_st "$a" | cut -c1-120)'"; return 1; }
	dc "$a" bring >/dev/null
	if wait_until "$BRING_WAIT" br_with "$f" "$a"; then
		d=$(dist2 "$(pos_of "$f")" "$(pos_of "$a")")
		pass "bring: $label: the $f arrives with the $a" "$(space_in "$(dc "$f" where)"), ${d} u apart (at most $BRING_NEAR)"
	else
		fail "bring: $label: the $f arrives with the $a" "after ${BRING_WAIT} s: $f $(space_in "$(dc "$f" where)") at $(pos_of "$f"), $a $(space_in "$(dc "$a" where)") at $(pos_of "$a"); $a: $(br_st "$a" | cut -c1-200); $f: $(br_st "$f" | cut -c1-200)"
	fi
	if wait_until "$BRING_ANSWER_WAIT" br_up "$a" came "$h0"; then pass "bring: $label: the $a hears the $f came" "came $h0 -> $(br_n "$(br_st "$a")" came)"
	else fail "bring: $label: the $a hears the $f came" "came stays $h0: $(br_st "$a" | cut -c1-200)"; fi
	expect_eq "bring: $label: the $f says it went" "$(br_n "$(br_st "$f")" went)" "$((g0 + 1))"
}

step_bring() {
	declare -F drops_menu_close >/dev/null || . "$RIG/steps/drops.sh"
	local p0 hw0 vh0 r0 rh0 d r

	section "bring: from far (host in $BRING_OUT, VM in $BRING_FAR, coc)"
	br_coc host "$BRING_OUT" && br_coc vm "$BRING_FAR" || return
	d=$(dist2 "$(pos_of host)" "$(pos_of vm)")
	is_num "$d" && [ "$d" -ge "$BRING_MIN" ] || { rig_unhealed state "bring: the two far apart" "only ${d:-?} u apart (want $BRING_MIN)"; return; }
	pass "bring: set-up: both coc'd apart (console placement)" "$d u apart"
	br_bring host vm "from far"

	section "bring: the cooldown"
	hw0=$(br_n "$(br_st host)" waited); vh0=$(br_n "$(br_st vm)" heard); p0=$(pos_of vm)
	dc host bring >/dev/null; sleep 3
	expect_eq "bring: cooldown: a second ask at once waits" "$(br_n "$(br_st host)" waited)" "$((hw0 + 1))"
	expect_eq "bring: cooldown: the VM hears no ask" "$(br_n "$(br_st vm)" heard)" "$vh0"
	expect_le "bring: cooldown: the VM stays where it is" "$(dist2 "$p0" "$(pos_of vm)")" "$BRING_STILL" u

	section "bring: refused (the VM's inventory menu open)"
	sleep "$BRING_COOLDOWN"
	br_coc vm "$BRING_FAR" || return
	r0=$(br_why "$(br_st host)" refusedThere busy); rh0=$(br_why "$(br_st vm)" refusedHere busy)
	r=$(dc vm 'drops menu open')
	if [ "$r" != opening ] || ! wait_until 5 drops_menu_open vm; then
		rig_fault input "bring: refused: the VM shows its inventory menu" "'drops menu open' replied '$r': $(dc vm 'drops menu')"
	else
		sleep 1; p0=$(pos_of vm)
		dc host bring >/dev/null
		if wait_until "$BRING_ANSWER_WAIT" br_why_up host refusedThere busy "$r0"; then pass "bring: refused: the reason reaches the host" "busy $r0 -> $(br_why "$(br_st host)" refusedThere busy)"
		else fail "bring: refused: the reason reaches the host" "busy stays $r0: host $(br_st host | cut -c1-200); vm $(br_st vm | cut -c1-200); vm menu: $(dc vm 'drops menu' | cut -c1-80)"; fi
		expect_eq "bring: refused: the VM refused it as busy" "$(br_why "$(br_st vm)" refusedHere busy)" "$((rh0 + 1))"
		expect_le "bring: refused: the VM did not move" "$(dist2 "$p0" "$(pos_of vm)")" "$BRING_STILL" u
	fi
	drops_menu_close vm

	section "bring: into an interior (host in $BRING_IN, VM in $BRING_FAR)"
	sleep "$BRING_COOLDOWN"
	br_coc host "$BRING_IN" && br_coc vm "$BRING_FAR" && br_bring host vm "exterior to interior"

	section "bring: out to an exterior (VM in $BRING_IN, host in $BRING_OUT)"
	sleep "$BRING_COOLDOWN"
	br_coc vm "$BRING_IN" && br_coc host "$BRING_OUT" && br_bring host vm "interior to exterior"

	section "bring: both back in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL"
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../env.sh"; . "$(dirname "${BASH_SOURCE[0]}")/../assert.sh" 2>/dev/null || true
	bad=0
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2', want '$3'"; bad=$((bad + 1)); fi; }
	s='key=F8 installed=1 asked=3 waited=1 alone=0 cooldown=0s came=2 refused: busy=1 combat=2 | heard=4 went=2 refusedHere: busy=3 | last=went to player 1 (by their stand-in FF000812)'
	t "head count came" "$(br_n "$s" came)" 2
	t "head count waited" "$(br_n "$s" waited)" 1
	t "head count heard (after the first |)" "$(br_n "$s" heard)" 4
	t "refused there, busy" "$(br_why "$s" refusedThere busy)" 1
	t "refused there, combat" "$(br_why "$s" refusedThere combat)" 2
	t "refused there, not listed" "$(br_why "$s" refusedThere dead)" 0
	t "refused here, busy" "$(br_why "$s" refusedHere busy)" 3
	e='key=F8 installed=1 asked=0 waited=0 alone=0 cooldown=0s came=0 refused: | heard=0 went=0 refusedHere: | last=none'
	t "empty lists read 0" "$(br_why "$e" refusedThere busy)/$(br_why "$e" refusedHere busy)" 0/0
	[ $bad -eq 0 ] && echo "bring.sh selftest: all ok" || echo "bring.sh selftest: FAILED"
	exit $bad
fi
