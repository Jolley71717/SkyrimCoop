#!/bin/bash
# steps/effects.sh: the rig step `effects` (protocol 35, docs/DESIGN.md "Lasting effects seen"), sourced by steps.sh. What
# a lasting magic effect shows on an actor (a flesh spell's skin, a cloak, Invisibility, a burn, whatever put it there)
# is said by the game that runs the actor, and the other game shows the same on the actor that shows it there (the
# stand-in, the copy), looks only: put on while its runner's set has it, taken off when it ends. An effect the engine
# shows there itself (a stand-in's replayed cast) is left to the engine, and one its runner lacks is ended. Not run in a
# game yet.
#
#   step_effects    the step
#   bash tools/rig/steps/effects.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# Each way (the mover's game runs the actor, the watcher's shows it), both players near each other, after knocks.
#   Set-up: the mover's dev channel names the spells (`effects find <flesh|cloak|invisibility|plain>`: the lowest-id self
#   spell of that kind; no flesh spell is a rig fault, none of another kind a WARN that skips it). The casts are the
#   console's (`player.cast <spell> player`, `<ref>.cast <spell> <ref>`), as the rig's other injected casts are; the
#   dispels too (`player.dispelallspells`, `<ref>.dispelallspells`). A cast the console refuses is a rig fault.
#   The mover's player (effects_player_way), for the flesh spell, a cloak and Invisibility:
#   1. Said: within EFFECTS_WAIT the mover said its player's set with that effect (`effects last`: said player:<id>
#      <effect>@...). Not said is a FAIL.
#   2. Shown: within EFFECTS_WAIT the watcher's stand-in has it wanted and shows it: a look of ours alive (`effects state
#      <stand-in>` ours=<effect>, shader= or art= at least 1), Invisibility by its refraction (refracted=1). Not is a FAIL.
#   3. Ended: after the dispel, within EFFECTS_WAIT the mover says its set ended (said player:<id> end). Not is a FAIL.
#   4. Off: within EFFECTS_WAIT the watcher's stand-in has nothing of it (wanted=, ours= without it, refracted=0). Still
#      shown is a FAIL.
#   5. A plain effect (a lasting self spell that shows nothing): for EFFECTS_QUIET the mover says no set with it and the
#      watcher wants none of it. Said is a FAIL (a look for an effect nothing shows of).
#   A person the mover runs (effects_npc_way; npccombat.sh's combat_foes and combat_pick: no person is a rig fault): the
#   same 1-4 for the flesh spell cast on itself by the console, on the watcher's copy.
#   The engine's own (effects_native_way):
#   N1. the mover's player casts the flesh spell; the watcher shows it (2. above).
#   N2. the watcher's console makes its stand-in cast the same spell on itself (a replayed cast's effect): within
#       EFFECTS_WAIT the watcher's state has it as the engine's (natives=<effect>) and ours without it: never twice.
#   N3. for EFFECTS_QUIET that effect is not ended (nativeEnded= unchanged: its runner has it too).
#   N4. the mover dispels its player's: within EFFECTS_NATIVE_WAIT the watcher ends its stand-in's own (nativeEnded= up,
#       natives= without it). Not ended is a FAIL.
#   The join and the save (effects_join_save, once: the host the mover, the VM the watcher):
#   J1. the host's player casts the cloak (else the flesh spell); the VM's stand-in shows it.
#   S1. the VM saves (never the host) while it shows: it lives, its log says it saved, its looks were taken off first
#       (savedOff= up) and it shows them again within EFFECTS_WAIT after.
#   J2. the VM leaves the session and joins again (vm_join); not joined is a FAIL that ends the leg.
#   J3. within EFFECTS_WAIT the VM's new stand-in of the host shows it (a set said before the join: the joiner's list).
#   J4. the host dispels: the VM takes it off within EFFECTS_WAIT.
#   Put back after each leg: the casts dispelled.
# Not on the rig yet: a creature's, a dragon's, a summon's or a follower's effects, a potion's or an enchantment's (the
# same set: only the cast differs), a burn from another's spell, Become Ethereal's, a load alone after a save (strays),
# the light of a light spell (its light is not a look yet).

EFFECTS_WAIT=${EFFECTS_WAIT:-6}                # s: for a set to be said, shown, ended, taken off
EFFECTS_QUIET=${EFFECTS_QUIET:-5}              # s: nothing said of a plain effect, a native kept this long
EFFECTS_NATIVE_WAIT=${EFFECTS_NATIVE_WAIT:-8}  # s: for a stand-in's own effect its runner lacks to be ended (NATIVE_AGE 2 s, a tend each 0.5 s)
EFFECTS_DISPEL=${EFFECTS_DISPEL:-dispelallspells}  # the console's dispel of everything on a reference

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# ef_part <effects last reply> <said|heard|applied|native>: what that part names; nothing when none
ef_part() { local s; s=$(tr '|' '\n' <<<"$1" | sed 's/^ *//; s/ *$//' | sed -n "s/^$2 //p" | head -1); [ "$s" != none ] && echo "$s"; }
# ef_lists <list> <id>: a comma list (or none) holds that id
ef_lists() { [[ ",$1," == *",$2,"* ]]; }
# ef_names <said part> <rider> <effect>: that part is the rider's set and holds that effect
ef_names() { [[ $1 == "$2 "* ]] && [[ ",${1#"$2 "}," == *",$3@"* ]]; }
# ef_ends <said part> <rider>: that part is the rider's end
ef_ends() { [ "$1" = "$2 end" ]; }

# ef_get <who> <field>: a count of that game's `effects`
ef_get() { field "$2" "$(dc "$1" effects)"; }
# ef_state <who> <local> <field>: that field of that game's `effects state <local>`
ef_state() { field "$3" "$(dc "$1" "effects state $2")"; }
# ef_said <who> <rider> <effect>: the last set that game said is the rider's with that effect
ef_said() { ef_names "$(ef_part "$(dc "$1" 'effects last')" said)" "$2" "$3"; }
# ef_said_end <who> <rider>: the last set that game said is the rider's end
ef_said_end() { ef_ends "$(ef_part "$(dc "$1" 'effects last')" said)" "$2"; }
# ef_shows <who> <local> <effect> <kind>: that actor there has the effect wanted and shown: a look of ours alive, the
# engine's own, or (Invisibility) the refraction
ef_shows() {
	local s; s=$(dc "$1" "effects state $2")
	ef_lists "$(field wanted "$s")" "$3" || return 1
	ef_lists "$(field natives "$s")" "$3" && return 0
	if [ "$4" = invisibility ]; then [ "$(field refracted "$s")" = 1 ]; return; fi
	ef_lists "$(field ours "$s")" "$3" && [ $(( $(field shader "$s") + $(field art "$s") )) -ge 1 ] 2>/dev/null
}
# ef_off <who> <local> <effect>: that actor there has nothing of the effect: not wanted, no look of ours, no refraction
ef_off() {
	local s; s=$(dc "$1" "effects state $2")
	! ef_lists "$(field wanted "$s")" "$3" && ! ef_lists "$(field ours "$s")" "$3" && [ "$(field refracted "$s")" = 0 ]
}
# ef_engine <who> <local> <effect>: the engine shows that effect there itself, and no look of ours does too
ef_engine() {
	local s; s=$(dc "$1" "effects state $2")
	ef_lists "$(field natives "$s")" "$3" && ! ef_lists "$(field ours "$s")" "$3"
}
# ef_native_ended <who> <local> <effect> <nativeEnded before>: that game ended one of its actor's own, and the effect is
# gone from it
ef_native_ended() { pr_rose_n "$4" "$(ef_get "$1" nativeEnded)" && ! ef_lists "$(ef_state "$1" "$2" natives)" "$3"; }
# ef_standin <who> <player>: that game's stand-in of that player (its local id), nothing when none
ef_standin() { tr '|' '\n' <<<"$(dc "$1" standins)" | sed -n "s/^ *player $2 standin=\([0-9A-F]\{8\}\).*/\1/p" | head -1; }

# ef_find <who> <kind>: sets EF_SPELL and EF_EFFECT from that game's `effects find <kind>`; 1 when there is none
ef_find() {
	local r; r=$(dc "$1" "effects find $2")
	EF_SPELL=$(field spell "$r"); EF_EFFECT=$(field effect "$r")
	[[ $r == found* ]] && [[ $EF_SPELL =~ ^[0-9A-F]{8}$ ]] && [[ $EF_EFFECT =~ ^[0-9A-F]{8}$ ]]
}

# ef_kind_leg <mover> <watcher> <label> <kind> <spell> <effect> <rider> <caster ref> <watcher's local>: the caster casts
# the spell on itself in the mover's game, the watcher shows it, the dispel ends it in both (checks 1-4)
ef_kind_leg() {
	local m=$1 w=$2 label="$3, $4" kind=$4 spell=$5 eff=$6 rider=$7 ref=$8 wl=$9 r
	r=$(dc "$m" "console $ref.cast $spell $ref")
	[ "$r" = ran ] || { rig_fault input "$label: the $m's $ref casts $spell (console set-up)" "$r"; return 1; }
	say "$label: set-up (console): the $m's $ref casts $spell ($kind, effect $eff)"
	# 1. said
	if wait_until "$EFFECTS_WAIT" ef_said "$m" "$rider" "$eff"; then
		pass "$label: the $m says it on $rider" "$(ef_part "$(dc "$m" 'effects last')" said | cut -c1-160)"
	else
		fail "$label: the $m says it on $rider" "last: $(dc "$m" 'effects last' | cut -c1-200); $(dc "$m" effects | cut -d'|' -f1 | cut -c1-160)"
	fi
	# 2. shown
	if wait_until "$EFFECTS_WAIT" ef_shows "$w" "$wl" "$eff" "$kind"; then
		pass "$label: the $w shows it on $wl" "$(dc "$w" "effects state $wl" | cut -c1-200)"
	else
		fail "$label: the $w shows it on $wl" "$(dc "$w" "effects state $wl" | cut -c1-200); $(dc "$w" effects | cut -d'|' -f2 | cut -c1-200)"
	fi
	dc "$m" "console $ref.$EFFECTS_DISPEL" >/dev/null
	say "$label: set-up (console): the $m's $ref dispelled ($EFFECTS_DISPEL)"
	# 3. ended
	if wait_until "$EFFECTS_WAIT" ef_said_end "$m" "$rider"; then
		pass "$label: the $m says it ended" "$(ef_part "$(dc "$m" 'effects last')" said)"
	else
		fail "$label: the $m says it ended" "last: $(dc "$m" 'effects last' | cut -c1-200)"
	fi
	# 4. off
	if wait_until "$EFFECTS_WAIT" ef_off "$w" "$wl" "$eff"; then
		pass "$label: the $w takes it off $wl" "$(dc "$w" "effects state $wl" | cut -c1-200)"
	else
		fail "$label: the $w takes it off $wl" "still: $(dc "$w" "effects state $wl" | cut -c1-200)"
	fi
	return 0
}

# effects_player_way <mover> <watcher>: the mover's player, each kind, and a plain effect
effects_player_way() {
	local m=$1 w=$2 label="effects ($1's player, $2 watches)" mid sl kind r s0 plainSpell plainEffect
	section "effects: the $m's player's lasting effects, on its stand-in in the $w"
	mid=$(field player "$(dc "$m" 'session status')")
	sl=$(ef_standin "$w" "$mid")
	[ -n "$sl" ] || { rig_fault state "$label: the $w's stand-in of the $m's player (set-up)" "$(dc "$w" standins | cut -c1-200)"; return 0; }
	ef_find "$m" flesh || { rig_fault state "$label: a flesh spell in the $m's game (effects find flesh)" "$(dc "$m" 'effects find flesh')"; return 0; }
	ef_kind_leg "$m" "$w" "$label" flesh "$EF_SPELL" "$EF_EFFECT" "player:$mid" player "$sl" || true
	for kind in cloak invisibility; do
		if ef_find "$m" "$kind"; then
			ef_kind_leg "$m" "$w" "$label" "$kind" "$EF_SPELL" "$EF_EFFECT" "player:$mid" player "$sl" || true
		else
			warn "$label: a $kind spell in the $m's game" "none (effects find $kind): not tried"
		fi
	done
	# 5. a plain effect: nothing said, nothing wanted
	if ! ef_find "$m" plain; then
		warn "$label: a plain self spell in the $m's game" "none (effects find plain): not tried"
		return 0
	fi
	plainSpell=$EF_SPELL; plainEffect=$EF_EFFECT
	r=$(dc "$m" "console player.cast $plainSpell player")
	[ "$r" = ran ] || { rig_fault input "$label, plain: the $m's player casts $plainSpell (console set-up)" "$r"; return 0; }
	say "$label, plain: set-up (console): the $m's player casts $plainSpell (effect $plainEffect: nothing of it shows)"
	sleep "$EFFECTS_QUIET"
	if ! ef_said "$m" "player:$mid" "$plainEffect" && ! ef_lists "$(ef_state "$w" "$sl" wanted)" "$plainEffect"; then
		pass "$label, plain: nothing is said or shown of an effect that shows nothing" "the $m's last: $(ef_part "$(dc "$m" 'effects last')" said | cut -c1-100); the $w wants $(ef_state "$w" "$sl" wanted)"
	else
		fail "$label, plain: nothing is said or shown of an effect that shows nothing" "the $m's last: $(dc "$m" 'effects last' | cut -c1-160); the $w: $(dc "$w" "effects state $sl" | cut -c1-160)"
	fi
	dc "$m" "console player.$EFFECTS_DISPEL" >/dev/null
	say "$label, plain: put back (console): the $m's player dispelled"
}

# effects_npc_way <mover> <watcher>: a person the mover runs casts the flesh spell on itself
effects_npc_way() {
	local m=$1 w=$2 label="effects ($1's NPC, $2 watches)" mid foes
	section "effects: a person the $m runs, its lasting effect on its copy in the $w"
	mid=$(field player "$(dc "$m" 'session status')")
	ef_find "$m" flesh || { rig_fault state "$label: a flesh spell in the $m's game (effects find flesh)" "$(dc "$m" 'effects find flesh')"; return 0; }
	foes=$(combat_foes "$(npc_rows "$(dc "$m" 'npcs list')")" "$(npc_rows "$(dc "$w" 'npcs list')")" "$mid" "$(pos_of "$m")" human)
	if ! combat_pick "$m" "$foes" "$label"; then
		rig_fault state "$label: an NPC the $m runs, neither essential nor protected, that the $w shows (set-up)" "$(dc "$m" npcs | cut -c1-200)"
		return 0
	fi
	local key=$COMBAT_KEY rl=$COMBAT_R wl=$COMBAT_W
	say "$label: set-up: $key (the $m's $rl, the $w's copy $wl)"
	ef_kind_leg "$m" "$w" "$label" flesh "$EF_SPELL" "$EF_EFFECT" "npc:$key" "$rl" "$wl" || true
}

# effects_native_way <mover> <watcher>: the watcher's stand-in casts the mover's effect itself: left to the engine while
# its runner has it, ended when its runner's ends
effects_native_way() {
	local m=$1 w=$2 label="effects ($1's player, the $2's stand-in's own)" mid sl r spell eff n0
	section "effects: the $w's stand-in of the $m's player casts it too: the engine's, not twice; ended with its runner's"
	mid=$(field player "$(dc "$m" 'session status')")
	sl=$(ef_standin "$w" "$mid")
	[ -n "$sl" ] || { rig_fault state "$label: the $w's stand-in of the $m's player (set-up)" "$(dc "$w" standins | cut -c1-200)"; return 0; }
	ef_find "$m" flesh || { rig_fault state "$label: a flesh spell in the $m's game (effects find flesh)" "$(dc "$m" 'effects find flesh')"; return 0; }
	spell=$EF_SPELL; eff=$EF_EFFECT
	r=$(dc "$m" "console player.cast $spell player")
	[ "$r" = ran ] || { rig_fault input "$label: the $m's player casts $spell (console set-up)" "$r"; return 0; }
	# N1. shown
	if wait_until "$EFFECTS_WAIT" ef_shows "$w" "$sl" "$eff" flesh; then
		pass "$label: the $w shows it on $sl" "$(dc "$w" "effects state $sl" | cut -c1-200)"
	else
		fail "$label: the $w shows it on $sl" "$(dc "$w" "effects state $sl" | cut -c1-200)"
	fi
	r=$(dc "$w" "console $sl.cast $spell $sl")
	if [ "$r" != ran ]; then
		rig_fault input "$label: the $w's stand-in $sl casts $spell itself (console set-up)" "$r"
		dc "$m" "console player.$EFFECTS_DISPEL" >/dev/null
		return 0
	fi
	say "$label: set-up (console): the $w's stand-in $sl casts $spell on itself (a replayed cast's effect)"
	# N2. the engine's, not twice
	if wait_until "$EFFECTS_WAIT" ef_engine "$w" "$sl" "$eff"; then
		pass "$label: the $w leaves it to the engine, not shown twice" "$(dc "$w" "effects state $sl" | cut -c1-200)"
	else
		fail "$label: the $w leaves it to the engine, not shown twice" "$(dc "$w" "effects state $sl" | cut -c1-200)"
	fi
	# N3. kept while its runner has it
	n0=$(ef_get "$w" nativeEnded)
	sleep "$EFFECTS_QUIET"
	if [ "$(ef_get "$w" nativeEnded)" = "$n0" ]; then
		pass "$label: the $w keeps its stand-in's own while its runner has it" "nativeEnded=$n0 for $EFFECTS_QUIET s"
	else
		fail "$label: the $w keeps its stand-in's own while its runner has it" "nativeEnded $n0 -> $(ef_get "$w" nativeEnded): $(dc "$w" 'effects last' | cut -c1-200)"
	fi
	n0=$(ef_get "$w" nativeEnded)
	dc "$m" "console player.$EFFECTS_DISPEL" >/dev/null
	say "$label: set-up (console): the $m's player dispelled"
	# N4. ended with its runner's
	if wait_until "$EFFECTS_NATIVE_WAIT" ef_native_ended "$w" "$sl" "$eff" "$n0"; then
		pass "$label: the $w ends its stand-in's own once its runner's ends" "nativeEnded $n0 -> $(ef_get "$w" nativeEnded): $(ef_part "$(dc "$w" 'effects last')" native | cut -c1-160)"
	else
		fail "$label: the $w ends its stand-in's own once its runner's ends" "nativeEnded $n0 -> $(ef_get "$w" nativeEnded): $(dc "$w" "effects state $sl" | cut -c1-200)"
		dc "$w" "console $sl.$EFFECTS_DISPEL" >/dev/null
	fi
}

# effects_join_save: the host's player's effect on the VM's stand-in through a VM save and a leave and join
effects_join_save() {
	local label="effects (host's player, the VM saves and joins again)" mid sl r kind=cloak spell eff saves so0
	section "effects: the host's lasting effect on the VM's stand-in, through a VM save and a rejoin"
	mid=$(field player "$(dc host 'session status')")
	sl=$(ef_standin vm "$mid")
	[ -n "$sl" ] || { rig_fault state "$label: the VM's stand-in of the host's player (set-up)" "$(dc vm standins | cut -c1-200)"; return 0; }
	if ! ef_find host cloak; then
		kind=flesh
		ef_find host flesh || { rig_fault state "$label: a cloak or flesh spell in the host's game" "$(dc host 'effects find flesh')"; return 0; }
	fi
	spell=$EF_SPELL; eff=$EF_EFFECT
	r=$(dc host "console player.cast $spell player")
	[ "$r" = ran ] || { rig_fault input "$label: the host's player casts $spell (console set-up)" "$r"; return 0; }
	say "$label: set-up (console): the host's player casts $spell ($kind, effect $eff)"
	# J1. shown
	if wait_until "$EFFECTS_WAIT" ef_shows vm "$sl" "$eff" "$kind"; then
		pass "$label: the VM shows it on $sl" "$(dc vm "effects state $sl" | cut -c1-200)"
	else
		fail "$label: the VM shows it on $sl" "$(dc vm "effects state $sl" | cut -c1-200)"
	fi
	# S1. the save
	so0=$(ef_get vm savedOff)
	saves=$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)
	r=$(dc vm "console save $SAVE_NAME")
	if [ "$r" != ran ]; then
		fail "$label: the VM saves with a look shown" "the console refused: $r"
	else
		sleep 8
		if [ "$(dc vm ping)" != pong ]; then
			fail "$label: the VM's game lives through its save with a look shown" "its dev channel went silent after the save (a crash? see the crash scan)"
			_rig_stop "the VM's game went down" "after its save with a look shown"
			return 0
		fi
		pass "$label: the VM's game lives through its save with a look shown" "its dev channel answers"
		expect_ge "$label: the VM's log says it saved" "$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)" $((saves + 1))
		if pr_rose_n "$so0" "$(ef_get vm savedOff)"; then
			pass "$label: the VM took its looks off before the save" "savedOff $so0 -> $(ef_get vm savedOff)"
		else
			fail "$label: the VM took its looks off before the save" "savedOff $so0 -> $(ef_get vm savedOff): the save may hold a look of the mod's"
		fi
		if wait_until "$EFFECTS_WAIT" ef_shows vm "$sl" "$eff" "$kind"; then
			pass "$label: the VM shows it again after the save" "$(dc vm "effects state $sl" | cut -c1-200)"
		else
			fail "$label: the VM shows it again after the save" "$(dc vm "effects state $sl" | cut -c1-200)"
		fi
	fi
	# J2. leave and join again
	r=$(dc vm 'session leave')
	if [[ $r != left* ]]; then
		fail "$label: the VM leaves" "$r"
		dc host "console player.$EFFECTS_DISPEL" >/dev/null
		return 0
	fi
	if r=$(vm_join) && wait_until 90 joined_both; then
		pass "$label: the VM joins again" "$(dc vm 'session status' | cut -c1-80)"
	else
		fail "$label: the VM joins again" "${r:-not both in the session after 90 s}"
		dc host "console player.$EFFECTS_DISPEL" >/dev/null
		return 0
	fi
	wait_until 30 placed vm || true
	sl=$(ef_standin vm "$mid")
	# J3. the catch-up
	if [ -n "$sl" ] && wait_until "$EFFECTS_WAIT" ef_shows vm "$sl" "$eff" "$kind"; then
		pass "$label: the VM shows it on its new stand-in after the join (said before it)" "$(dc vm "effects state $sl" | cut -c1-200)"
	else
		fail "$label: the VM shows it on its new stand-in after the join (said before it)" "stand-in ${sl:-none}: $(dc vm "effects state ${sl:-0}" | cut -c1-200); $(dc vm 'effects list' | cut -c1-200)"
	fi
	dc host "console player.$EFFECTS_DISPEL" >/dev/null
	say "$label: set-up (console): the host's player dispelled"
	# J4. off
	if [ -n "$sl" ] && wait_until "$EFFECTS_WAIT" ef_off vm "$sl" "$eff"; then
		pass "$label: the VM takes it off" "$(dc vm "effects state $sl" | cut -c1-200)"
	else
		fail "$label: the VM takes it off" "still: $(dc vm "effects state ${sl:-0}" | cut -c1-200)"
	fi
}

# effects_ways <mover> <watcher>: every leg one way
effects_ways() {
	effects_player_way "$1" "$2"
	effects_npc_way "$1" "$2"
	effects_native_way "$1" "$2"
}

step_effects() {
	local g
	for g in host vm; do still $g; done
	effects_ways vm host
	effects_ways host vm
	effects_join_save
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init effectstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# replies in the formats the plugin writes (EffectLooks' Command)
	L='said player:2 0001EA6A@250,0003AE9F@600 | heard npc:00012345 0003AEA0@lasting from=1 | applied 0003AE9F on player:1 (FF000BBB, standin) | native none'
	S='state id=FF000AAA rider=player:2 wanted=0003AE9F,0001EA6A ours=0003AE9F natives=none shader=1 art=0 refracted=1 nativeInvisible=0 loaded=1 dead=0'
	t "part: said" "$(ef_part "$L" said)" "player:2 0001EA6A@250,0003AE9F@600"
	t "part: none" "$(ef_part "$L" native)" ""
	t "names: that rider and effect" "$(ef_names "$(ef_part "$L" said)" player:2 0003AE9F && echo yes)" yes
	t "names: the first effect" "$(ef_names "$(ef_part "$L" said)" player:2 0001EA6A && echo yes)" yes
	t "names: another effect" "$(ef_names "$(ef_part "$L" said)" player:2 0003AEA0 || echo no)" no
	t "names: another rider" "$(ef_names "$(ef_part "$L" said)" player:21 0003AE9F || echo no)" no
	t "names: an end holds nothing" "$(ef_names "player:2 end" player:2 0003AE9F || echo no)" no
	t "ends" "$(ef_ends "player:2 end" player:2 && echo yes)" yes
	t "ends: not a set" "$(ef_ends "player:2 0003AE9F@600" player:2 || echo no)" no
	t "lists: in" "$(ef_lists "$(field wanted "$S")" 0001EA6A && echo yes)" yes
	t "lists: none" "$(ef_lists none 0001EA6A || echo no)" no
	t "lists: not a prefix" "$(ef_lists 0003AE9F0 0003AE9F || echo no)" no
	t "state: shader" "$(field shader "$S")" 1

	# The VM's player is player 2, the host's player 1; the host's stand-in of the VM's is FF000AAA, the VM's of the
	# host's FF000BBB. The VM runs a person (0001A67C) the host shows as a copy (same id here); the host runs 0001B111.
	# A cast is said, shown and ended at once (sleep and the waits are instant).
	# FK_MODE: ok; noshow (the watcher puts nothing on: each shown check FAILs); noend (the watcher keeps its looks after
	# the end: each off check FAILs); plainsaid (a plain effect said and wanted: a FAIL); noref (Invisibility shown with
	# no refraction: a FAIL); double (the engine's and ours both: a FAIL); nonative (the stand-in's own never ended: a
	# FAIL); early (the stand-in's own ended while its runner has it: a FAIL); nofind (no flesh spell: each leg the rig's);
	# nokinds (no cloak, invisibility or plain spell: WARNs); nopick (no NPC: the rig's); nostandin (no stand-in: the
	# rig's); refused (every cast refused: the rig's); nosaveoff (the VM saved with its looks: a FAIL); nocatch (the
	# joiner shows nothing said before it: a FAIL); norejoin (the VM never joins again: a FAIL that ends the leg).
	# FK_LEGS: the legs run (default: effects_ways vm host).
	fake_ef() {
		FK=$d/fk.$RANDOM; mkdir -p "$FK"; FK_MODE=$1
		local g
		for g in vm host; do
			echo 0 > "$FK/$g.said"; echo 0 > "$FK/$g.nativeEnded"; echo 0 > "$FK/$g.savedOff"; echo none > "$FK/$g.lsaid"; echo none > "$FK/$g.lnative"
		done
		echo 0 > "$FK/saved"; echo 1 > "$FK/in"
		fk_get() { if [ -f "$FK/$1" ]; then cat "$FK/$1"; else echo none; fi; }
		fk_set() { echo "$2" > "$FK/$1"; }
		fk_inc() { echo $(( $(cat "$FK/$1") + 1 )) > "$FK/$1"; }
		fk_add() { local l; l=$(fk_get "$1"); ef_lists "$l" "$2" && return 0; if [ "$l" = none ]; then fk_set "$1" "$2"; else fk_set "$1" "$l,$2"; fi; }
		fk_del() { local l; l=$(fk_get "$1" | tr ',' '\n' | grep -vx "$2" | paste -sd, -); fk_set "$1" "${l:-none}"; }
		fk_other() { [ "$1" = vm ] && echo host || echo vm; }
		fk_pid() { [ "$1" = vm ] && echo 2 || echo 1; }
		fk_sl() { [ "$1" = vm ] && echo FF000BBB || echo FF000AAA; }  # that game's stand-in of the other's player
		fk_effect() { case "$1" in 0005AD5C) echo 0003AE9F ;; 0003AE9E) echo 0003AEA0 ;; 00027EB6) echo 0001EA6A ;; 0003EB16) echo 0003EB15 ;; esac; }
		fk_kind() { case "$1" in 0003AE9F) echo flesh ;; 0003AEA0) echo cloak ;; 0001EA6A) echo invisibility ;; 0003EB15) echo plain ;; esac; }
		fk_find() {
			[ "$FK_MODE" = nofind ] && [ "$1" = flesh ] && { echo "none: no flesh self spell"; return; }
			[ "$FK_MODE" = nokinds ] && [ "$1" != flesh ] && { echo "none: no $1 self spell"; return; }
			case "$1" in
				flesh) echo "found kind=flesh spell=0005AD5C effect=0003AE9F name=Oakflesh" ;;
				cloak) echo "found kind=cloak spell=0003AE9E effect=0003AEA0 name=Flame Cloak" ;;
				invisibility) echo "found kind=invisibility spell=00027EB6 effect=0001EA6A name=Invisibility" ;;
				plain) echo "found kind=plain spell=0003EB16 effect=0003EB15 name=Muffle" ;;
			esac
		}
		# fk_show <watcher> <local> <effect>: the watcher shows a set's effect there (wanted; ours unless the engine has it)
		fk_show() {
			local w=$1 l=$2 e=$3
			fk_add "$w.$l.wanted" "$e"
			[ "$FK_MODE" = noshow ] && return 0
			if [ "$(fk_kind "$e")" = invisibility ]; then [ "$FK_MODE" = noref ] || fk_set "$w.$l.refr" 1; return 0; fi
			ef_lists "$(fk_get "$w.$l.natives")" "$e" && [ "$FK_MODE" != double ] && return 0
			fk_add "$w.$l.ours" "$e"
		}
		# fk_cast <game> <ref> <spell>: the console's cast of a self spell
		fk_cast() {
			local g=$1 ref=$2 e w rider wl; e=$(fk_effect "$3"); w=$(fk_other "$g")
			if [ "$ref" = "$(fk_sl "$g")" ]; then
				# the stand-in's own: the engine's; ours of it taken off
				fk_add "$g.$ref.natives" "$e"
				[ "$FK_MODE" = double ] || fk_del "$g.$ref.ours" "$e"
				[ "$FK_MODE" = early ] && fk_inc "$g.nativeEnded"
				return 0
			fi
			if [ "$ref" = player ]; then rider="player:$(fk_pid "$g")"; wl=$(fk_sl "$w"); else rider="npc:$ref"; wl=$ref; fi
			if [ "$(fk_kind "$e")" = plain ]; then
				[ "$FK_MODE" = plainsaid ] || return 0
			fi
			fk_inc "$g.said"; fk_set "$g.lsaid" "$rider ${e}@600"; fk_set "$g.$ref.active" "$e"
			fk_show "$w" "$wl" "$e"
		}
		# fk_dispel <game> <ref>: everything on it dispelled: its end said, the watcher takes it off and ends its own
		fk_dispel() {
			local g=$1 ref=$2 w rider wl; w=$(fk_other "$g")
			if [ "$ref" = "$(fk_sl "$g")" ]; then fk_set "$g.$ref.natives" none; return 0; fi
			if [ "$ref" = player ]; then rider="player:$(fk_pid "$g")"; wl=$(fk_sl "$w"); else rider="npc:$ref"; wl=$ref; fi
			[ "$(fk_get "$g.$ref.active")" = none ] && return 0
			fk_set "$g.$ref.active" none
			fk_inc "$g.said"; fk_set "$g.lsaid" "$rider end"
			fk_set "$w.$wl.wanted" none
			[ "$FK_MODE" = noend ] || { fk_set "$w.$wl.ours" none; fk_set "$w.$wl.refr" 0; }
			if [ "$(fk_get "$w.$wl.natives")" != none ] && [ "$FK_MODE" != nonative ]; then
				fk_set "$w.lnative" "$(fk_get "$w.$wl.natives") on $rider ($wl, standin)"; fk_set "$w.$wl.natives" none; fk_inc "$w.nativeEnded"
			fi
		}
		fk_state() {  # $1 game, $2 local
			local g=$1 l=$2 ours n; ours=$(fk_get "$g.$l.ours"); [ "$ours" = none ] && n=0 || n=$(tr ',' '\n' <<<"$ours" | wc -l)
			echo "state id=$l rider=none wanted=$(fk_get "$g.$l.wanted") ours=$ours natives=$(fk_get "$g.$l.natives") shader=$n art=0 refracted=$([ "$(fk_get "$g.$l.refr")" = 1 ] && echo 1 || echo 0) nativeInvisible=0 loaded=1 dead=0"
		}
		fk_report() {
			echo "effects ours watched=2 said=$(fk_get "$1.said") ended=0 gone=0 saidNow=0 | theirs heard=1 sets=1 actors=1 looksNow=0 applied=1 again=0 kept=3 stopped=0 native=0 refracted=0 refractedNow=0 failed=0 dropped3D=0 | natives nativeEnded=$(fk_get "$1.nativeEnded") | savedOff=$(fk_get "$1.savedOff") released=0"
		}
		fk_one() {  # $1 game, $2 the NPC
			local role=run
			case "$1 $2" in "vm 0001B111"|"host 0001A67C") role=copy ;; esac
			echo "npcs $2 | $2 local=$2 owner=2 role=$role kind=human at=(100,200,0) dead=0 child=0 weapon=0 combat=0 hp=1.000 sessionDead=0 killer=0 confidence=1 aggression=0 health=200 max=200 essential=0 protected=0"
		}
		vm_join() { [ "$FK_MODE" = norejoin ] && { echo "the host has no lobby"; return 1; }; fk_set in 1
			[ "$FK_MODE" = nocatch ] || { local e; e=$(fk_get host.player.active); [ "$e" = none ] || fk_show vm FF000BBB "$e"; }; echo joined; }
		joined_both() { [ "$(fk_get in)" = 1 ]; }
		placed() { return 0; }
		dc() {
			local g=$1; set -- $2
			case "$g $*" in
				"vm session status") echo "role=client connection=up welcomed=$(fk_get in) player=2" ;;
				"host session status") echo "role=host connection=up welcomed=1 player=1 players=$(fk_get in)" ;;
				"vm session leave") fk_set in 0; for f in wanted ours refr; do rm -f "$FK/vm.FF000BBB.$f"; done; echo "left role=none" ;;
				"vm where"|"host where") echo "cell=0000A1B2 world=0000003C pos=(100,200,0) modal=0" ;;
				"host standins") [ "$FK_MODE" = nostandin ] && { echo "standins n=0"; return; }
					echo "standins n=1 | player 2 standin=FF000AAA placed=1 dressed=1 at=(100,200,0) heading=1.500 target=(100,200,0) speed=0" ;;
				"vm standins") [ "$FK_MODE" = nostandin ] && { echo "standins n=0"; return; }
					echo "standins n=1 | player 1 standin=FF000BBB placed=1 dressed=1 at=(100,200,0) heading=1.500 target=(100,200,0) speed=0" ;;
				"vm npcs list")
					[ "$FK_MODE" = nopick ] && { echo "npcs=0"; return; }
					echo 'npcs=2 | 0001A67C local=0001A67C owner=2 role=run kind=human at=(100,200,0) dead=0 child=0 | 0001B111 local=0001B111 owner=1 role=copy kind=human at=(151,200,0) dead=0 child=0 runner=1 mode=mirror' ;;
				"host npcs list")
					[ "$FK_MODE" = nopick ] && { echo "npcs=0"; return; }
					echo 'npcs=2 | 0001A67C local=0001A67C owner=2 role=copy kind=human at=(101,200,0) dead=0 child=0 runner=2 mode=mirror | 0001B111 local=0001B111 owner=1 role=run kind=human at=(150,200,0) dead=0 child=0' ;;
				"vm npcs 0001"*|"host npcs 0001"*) fk_one "$g" "$2" ;;
				"vm npcs"|"host npcs") echo "npcs run=1 copies=1" ;;
				"vm ping"|"host ping") echo pong ;;
				*" effects find "*) fk_find "$3" ;;
				*" effects state "*) fk_state "$g" "$3" ;;
				*" effects last") echo "said $(fk_get "$g.lsaid") | heard none | applied none | native $(fk_get "$g.lnative")" ;;
				*" effects list") echo "sets=0" ;;
				*" effects") fk_report "$g" ;;
				"vm console save "*) fk_set saved 1; [ "$FK_MODE" = nosaveoff ] || fk_inc vm.savedOff; echo ran ;;
				*" console "*".cast "*)
					[ "$FK_MODE" = refused ] && { echo refused; return; }
					local ref=${2%.cast}; fk_cast "$g" "$ref" "$3"; echo ran ;;
				*" console "*".$EFFECTS_DISPEL") local ref=${2%."$EFFECTS_DISPEL"}; fk_dispel "$g" "$ref"; echo ran ;;
				*" console "*) echo ran ;;
				*) echo ok ;;
			esac
		}
		log_since_mark() { [ "$(cat "$FK/saved")" = 1 ] && echo "Save: saving \"$SAVE_NAME\""; return 0; }
		( A_OUT=$d/fk$RANDOM; mkdir -p "$A_OUT"; a_init fk >/dev/null
			eval "${FK_LEGS:-effects_ways vm host}" >/dev/null 2>&1
			cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' | sed 's/ $//' )
	}
	# vm the mover: its player (flesh, cloak, invisibility: said, shown, ended, off: 12; plain: 1), its NPC (4), the
	# stand-in's own (shown, the engine's, kept, ended: 4)
	t "ways: all of it" "$(fake_ef ok)" "PASS:21"
	t "ways: nothing put on fails each shown" "$(fake_ef noshow)" "FAIL:5 PASS:16"
	t "ways: looks kept after the end fail each off" "$(fake_ef noend)" "FAIL:4 PASS:17"
	t "ways: a plain effect said fails" "$(fake_ef plainsaid)" "FAIL:1 PASS:20"
	t "ways: Invisibility with no refraction fails" "$(fake_ef noref)" "FAIL:1 PASS:20"
	t "ways: the engine's and ours both fails" "$(fake_ef double)" "FAIL:1 PASS:20"
	t "ways: the stand-in's own never ended fails" "$(fake_ef nonative)" "FAIL:1 PASS:20"
	t "ways: the stand-in's own ended while its runner has it fails" "$(fake_ef early)" "FAIL:1 PASS:20"
	t "ways: no flesh spell is the rig's, each leg" "$(fake_ef nofind)" "RIG:3"
	t "ways: no cloak, invisibility or plain spell are WARNs" "$(fake_ef nokinds)" "PASS:12 WARN:3"
	t "ways: no NPC is the rig's" "$(fake_ef nopick)" "PASS:17 RIG:1"
	t "ways: no stand-in is the rig's" "$(fake_ef nostandin)" "PASS:4 RIG:2"
	t "ways: refused casts are the rig's" "$(fake_ef refused)" "RIG:6"
	# the host the mover, the VM watching
	t "ways, the host the mover: all of it" "$(FK_LEGS='effects_ways host vm' fake_ef ok)" "PASS:21"
	# the join and the save: shown, lives, log, savedOff, again, joins, caught up, off
	t "join and save: all of it" "$(FK_LEGS=effects_join_save fake_ef ok)" "PASS:8"
	t "join and save: a save with the looks on fails" "$(FK_LEGS=effects_join_save fake_ef nosaveoff)" "FAIL:1 PASS:7"
	t "join and save: nothing shown of what was said before the join fails" "$(FK_LEGS=effects_join_save fake_ef nocatch)" "FAIL:2 PASS:6"
	t "join and save: never joined again fails and ends the leg" "$(FK_LEGS=effects_join_save fake_ef norejoin)" "FAIL:1 PASS:5"

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "effects is a step" "$(case " $STEPS " in *" effects "*) echo yes ;; esac)" yes
	t "effects comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' effects')" 1
	t "effects needs a session" "$(case " $SESSION_STEPS " in *" effects "*) echo yes ;; esac)" yes
	t "effects runs by default" "$(case " $OPTIN_STEPS " in *" effects "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "effects.sh selftest: all ok" || echo "effects.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
