#!/bin/bash
# steps/stagger.sh: the rig step `stagger` (docs/FEATURES.md "Staggers and knockdowns", src/game/Reactions.h), sourced
# by steps.sh. Melee's staggers, recoils and blocked hits count in both games: a stagger our player gives a copy of an
# NPC another game runs is sent to that NPC's runner and played there (and comes back to the copies as the NPC's own,
# the striker's copy skipping its echo); a stagger of an NPC a game runs plays on the other game's copy; a player's own
# stagger plays on its stand-in; a blocked hit's reaction (the blocker's blockHitStart, the attacker's recoil) plays in
# the other game. Not run in a game yet.
#
#   step_stagger     the step
#   bash tools/rig/steps/stagger.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# The causes are the game's own: a power attack with the mover's virtual pad (right trigger held,
# STAGGER_POWER_PRESS), aimed as damage.sh aims a blow (dm_near: walkto, then `lookat <id> aim`); when no power attack
# staggers, Unrelenting Force's first word (Skyrim.esm's VoiceUnrelentingForce1, STAGGER_SPELL, read from its record:
# a stagger push) cast from the console at it (the rig's injected attack, said in the run, as knocks.sh casts its
# paralysis). A player is staggered by that spell cast at it by an NPC of its own game (console). A blocked hit: an NPC
# of the mover's set on its player (npccombat.sh's combat_engage), the player holding the left trigger with a shield.
# Hands from the console and the dev channel (set-up): a sword (and a shield for the block), drawn with X.
#
# Each way (the mover acts, the watcher sees), after knocks:
#   S. Its copy of an NPC the watcher runs (stagger_copy_way): a person (npccombat.sh's combat_foes and combat_pick;
#      none is a set-up missing).
#      S1. The mover's game judges the stagger its player's and sends it to the runner: `reactions` byKind=stagger: up.
#          Judged its player's (judgedOurs= up) but not sent is a FAIL; nothing judged at all after the blows and the
#          shout is a rig fault (they staggered nothing).
#      S2. The runner plays it on its NPC: within STAGGER_WAIT the watcher's `reactions` played=stagger: up. Not is a
#          FAIL, with what it was turned away for (refused, busy, tooSoon, notRun, notHere).
#      S3. The striker's copy skips the stagger coming back (echoesSkipped= up). Not is a WARN.
#   R. Its own NPC (stagger_run_way): a person the mover runs that the watcher shows as a copy.
#      Proof (said): the mover's game heard a reaction of its NPC its player caused (notCopies= up: one of its own, sent
#      as its actions); none after the blows and the shout is a rig fault.
#      R1. The watcher's copy plays it: within STAGGER_WAIT its `reactions` playedHere= up. Not is a FAIL, with the
#          copy's played=, refused= and refusedLast=.
#   P. Its player (stagger_player_way): a person the mover runs casts STAGGER_SPELL at the mover's player (console).
#      Proof: the mover's player staggers (`graph self bool IsStaggering` reads 1, or its `actions` last= names a
#      stagger); none is a rig fault.
#      P1. Its graph hook heard it: its `actions` heard= up. Not is a FAIL.
#      P2. The watcher's stand-in plays it: its `reactions` playedHere= up. Not is a FAIL, with the stand-in's refused=.
#      P3. The stand-in's graph staggers (`graph <player> bool IsStaggering` reads 1 once). Not seen is a WARN (it lasts
#          about a second).
#   B. A blocked hit (stagger_block_way): a person the mover runs set on the mover's player (combat_engage), given an
#      iron sword (console additem and equipitem), the mover's player near it with its shield up (left trigger held
#      STAGGER_BLOCK_MS). The NPC's swing is forced, the game's own way: the console sends its graph the attack event
#      (`<npc>.SendAnimEvent attackStart`, the console's SendAnimEvent, string +1850790). The attack's HitFrame
#      annotation reaches HitFrameHandler (vtable +1937FF8 slot 1, +7CCCC0), which (unless the actor's vtable +0x4C8
#      check says no) calls the melee swing +6CBEE0 (the right hand unless the annotation names the left). That
#      swing needs a loaded actor with its process (+0xF8), spends its stamina by the attack's data, and picks
#      its target: the actor in front by its pick (+6CD850), or else each actor within the weapon's reach (+6C80B0: the
#      weapon's reach, +0x174 of the form) on its line of attack (+867CA0); the hit itself is +6CD2F0. So the
#      set-up read back before each swing (`npcs <npc>`): its weapon drawn (weapon=1), in combat with the mover's player
#      (combat=1 targetsUs=1: its AI faces it at its target), and within STAGGER_SWING_REACH of it. Not so after the
#      set-up is a set-up missing (RIGFAULT), the leg not made. Then up to STAGGER_BLOCK_TRIES swings.
#      Proof: the blow landed on the block: the mover's game heard a reaction its player caused (notCopies= up: the
#      NPC's recoil) or its player's own (heard= up, last= names a block hit or a recoil). None after the forced swings
#      is a FAIL; the console refusing the event is a rig fault.
#      B1. The watcher plays it: its `reactions` playedHere= up. Not is a FAIL.
#   Put back after each leg: the NPC out of combat at all its health, the bounty paid, the players' health.
# Not on the rig yet: a creature's stagger, a bash's (the actions step bashes, judged as an action), a shout's
# knockdown (knocks.sh), a stagger on a horse or a dragon, a mod's own stagger event names.

STAGGER_WAIT=${STAGGER_WAIT:-6}                  # s: for a reaction to be sent, played and seen
STAGGER_TRIES=${STAGGER_TRIES:-3}                # power attacks at most before the shout
STAGGER_POWER_PRESS=${STAGGER_POWER_PRESS:-"trigger r 1 1200"}   # the pad's power attack (actions.sh)
STAGGER_SETTLE=${STAGGER_SETTLE:-2}              # s: after a press or a cast, before it is read
STAGGER_SPELL=${STAGGER_SPELL:-00013E09}         # Skyrim.esm's VoiceUnrelentingForce1 (Fus: a stagger push)
STAGGER_SWORD=${STAGGER_SWORD:-00012EB7}         # an iron sword
STAGGER_SHIELD=${STAGGER_SHIELD:-00012EB6}       # an iron shield
STAGGER_CAST_REACH=${STAGGER_CAST_REACH:-300}    # u: the mover stands this near the NPC that casts at it
STAGGER_NEAR_SLACK=${STAGGER_NEAR_SLACK:-90}      # u: past the reach asked, the mover still counts as near enough
STAGGER_BLOCK_MS=${STAGGER_BLOCK_MS:-4000}       # ms: the shield held up for each swing
STAGGER_BLOCK_TRIES=${STAGGER_BLOCK_TRIES:-3}    # forced swings at most
STAGGER_SWING_EVENT=${STAGGER_SWING_EVENT:-attackStart}   # the attack event sent to the NPC's graph
STAGGER_SWING_REACH=${STAGGER_SWING_REACH:-150}  # u: the NPC this near the player before a swing (an iron sword reaches about 100 to 140)
STAGGER_SWING_WAIT=${STAGGER_SWING_WAIT:-10}     # s: for the set-up to read back ready
STAGGER_HEAL=${STAGGER_HEAL:-100000}             # points: the NPC's health given back after (restoreav)

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# sg_kind <byKind value> <kind>: how many of that kind ("stagger:2,recoil:1"; 0 when none)
sg_kind() { local n; n=$(tr ',' '\n' <<<"$1" | sed -n "s/^$2://p" | head -1); echo "${n:-0}"; }
sg_more() { is_num "$1" && is_num "$2" && _cmp "$2" ">" "$1"; }
# sg_reaction <event name>: a stagger, a recoil or a block hit (ReactionRules::KindOf), not their ends
sg_reaction() { local e; e=$(tr '[:upper:]' '[:lower:]' <<<"$1"); [[ $e =~ stagger|recoil|blockhit ]] && ! [[ $e =~ stop|end|exit ]]; }

# ---- the games -----------------------------------------------------------------------------------------------------

sg_get() { field "$2" "$(dc "$1" reactions)"; }
sg_sent() { sg_kind "$(sg_get "$1" byKind)" "$2"; }
sg_played() { sg_kind "$(sg_get "$1" played)" "$2"; }
sg_up() { sg_more "$3" "$(sg_get "$1" "$2")"; }
sg_sent_up() { sg_more "$3" "$(sg_sent "$1" "$2")"; }
sg_played_up() { sg_more "$3" "$(sg_played "$1" "$2")"; }
sg_theirs() { dc "$1" reactions | sed -n 's/.*| theirs: //p' | cut -c1-160; }
sg_id() { field player "$(dc "$1" 'session status')"; }

# sg_pick <runner> <other> <label> [<walker>]: a person the runner runs that the other shows as a copy (COMBAT_R the
# runner's, COMBAT_W the other's), the nearest to the player that walks up to it (the walker, the runner when not
# given); false (a set-up missing said) when none. Ranked from the runner's player, the vm's legs on the host's NPCs
# took one 13120 u from the vm's player (gate030n), and its walk stuck 12461 u short.
sg_pick() {
	local rid foes at
	rid=$(sg_id "$1"); at=$(pos_of "${4:-$1}")
	local rows; rows=$(npc_rows "$(dc "$1" 'npcs list')")
	foes=$(dm_rank "$rows" "$(combat_foes "$rows" "$(npc_rows "$(dc "$2" 'npcs list')")" "$rid" "$at" human)" "$at")
	if ! combat_pick "$1" "$foes" "$3"; then
		rig_setup state "$3: a person the $1 runs, neither essential nor protected, that the $2 shows" "none near: $(dc "$1" npcs | cut -c1-120)"
		return 1
	fi
	say "$3: set-up: $COMBAT_KEY (the $1's $COMBAT_R, the $2's copy $COMBAT_W)"
}

# sg_arm <mover> <label> [shield]: a sword in its right hand (and a shield in its left), drawn (console and dev set-up)
sg_arm() {
	dc "$1" "console player.additem $STAGGER_SWORD 1" >/dev/null
	if [ -n "${3:-}" ]; then
		dc "$1" "console player.additem $STAGGER_SHIELD 1" >/dev/null
		dc "$1" "actions equip left $STAGGER_SHIELD" >/dev/null
		if ! wait_until "$ACTIONS_WAIT" act_own_holds "$1" left "$STAGGER_SHIELD"; then
			rig_fault state "$2: the $1's left hand (set-up)" "holds $(act_own_field "$1" left), not the shield $STAGGER_SHIELD"; return 1
		fi
	fi
	dm_hold "$1" "$STAGGER_SWORD" "$2"
}

# sg_strike <mover> <id> <until command...>: power attacks at it (aimed, dm_near), STAGGER_TRIES at most, then
# STAGGER_SPELL from the console; SG_CAUSE says which did it (empty when neither)
SG_CAUSE=""
sg_strike() {
	local m=$1 id=$2 i r; shift 2
	SG_CAUSE=""
	for ((i = 1; i <= STAGGER_TRIES; i++)); do
		dm_near "$m" "$id"
		act_press "$m" "$STAGGER_POWER_PRESS"
		sleep "$STAGGER_SETTLE"
		"$@" && { SG_CAUSE="power attack $i of $STAGGER_TRIES (pad)"; return 0; }
	done
	r=$(dc "$m" "console player.cast $STAGGER_SPELL $id instant")
	if [ "$r" = ran ]; then
		say "stagger: set-up (console): the $m's player cast Unrelenting Force ($STAGGER_SPELL) at $id (no power attack staggered it)"
		wait_until "$STAGGER_WAIT" "$@" && { SG_CAUSE="Unrelenting Force (console)"; return 0; }
	else
		say "stagger: the $m's console refused the cast at $id: $r"
	fi
	return 1
}

# sg_bring <runner> <its NPC> <mover> <the NPC's id in the mover's game> <label> [<reach>]: the NPC, set on the runner's
# player (startcombat, console set-up, as damage.sh's dm_gather), comes to it by its own fight's pathing (DAMAGE_COME);
# then the mover's player walks up to it (dm_near: path_to, then the pad). False (a set-up missing said) when the mover's
# player is not within reach of it after. In f13 the mover's blows and the cast hit nothing: the NPC picked stood 1762 u
# off and the walk never reached it (aim on=none).
sg_bring() {
	local runner=$1 rl=$2 m=$3 id=$4 label=$5 reach=${6:-$DAMAGE_REACH}
	dc "$runner" "console $rl.startcombat player" >/dev/null
	wait_until "$DAMAGE_COME" _dm_within "$runner" "$rl" "$DAMAGE_FIGHT_NEAR" || dm_near "$runner" "$rl" "$((DAMAGE_FIGHT_NEAR / 2))"
	# a walk that sticks side-steps round it and walks up again (dm_walk): the 9e4870e gate's VM player stuck at one spot,
	# (19701,-45737), for two legs in a row (closest 616 and 6460 u), and the host's at (23595,-42684)
	dm_walk "$m" "$id" "$reach" _dm_at "$m" "$id"
	if ! _dm_within "$m" "$id" $((reach + STAGGER_NEAR_SLACK)); then
		rig_setup walk "$label: the $m's player within $reach u of $id (set-up)" "$(_combat_reach "$m" "$id") u off; walk: $(cut -c1-140 <<<"${DM_WALK:-none}")"
		return 1
	fi
	say "$label: set-up: $rl set on the $runner's player came; the $m's player $(_combat_reach "$m" "$id") u from $id"
}

# sg_putback <runner> <other> <runner's NPC> <the other's copy> <striker>: the NPC out of combat at all its health, the
# striker's bounty paid, the players' shields taken back (wounds healed first)
sg_putback() {
	local r=$1 o=$2 rl=$3 cl=$4 s=$5
	dc "$s" "lookat stop" >/dev/null; still "$r"; still "$o"
	dc "$r" "console $rl.stopcombat" >/dev/null; dc "$o" "console $cl.stopcombat" >/dev/null
	dc "$r" "console $rl.restoreav health $STAGGER_HEAL" >/dev/null
	dc "$s" "console player.paycrimegold 0 0 $COMBAT_CRIME_FACTION" >/dev/null
	foes_off "$r"; foes_off "$o"
	shield_off "$r"; shield_off "$o"
	say "stagger: put back (console): $rl out of combat at all its health, the $s's bounty paid, both players' health"
}

# stagger_copy_way <mover> <watcher>: S, the mover's player staggers its copy of a person the watcher runs
stagger_copy_way() {
	local m=$1 w=$2 label="stagger (the $1 staggers its copy of the $2's NPC)" rl cl s0 j0 n0 e0 p0 j1
	section "stagger: the $m's player staggers its copy of a person the $w runs"
	sg_pick "$w" "$m" "$label" "$m" || return 0
	rl=$COMBAT_R; cl=$COMBAT_W
	shield_on "$m" >/dev/null; shield_on "$w" >/dev/null
	if ! sg_arm "$m" "$label"; then sg_putback "$w" "$m" "$rl" "$cl" "$m"; return 0; fi
	if ! sg_bring "$w" "$rl" "$m" "$cl" "$label"; then sg_putback "$w" "$m" "$rl" "$cl" "$m"; return 0; fi
	s0=$(sg_sent "$m" stagger); j0=$(sg_get "$m" judgedOurs); n0=$(sg_get "$m" notOurs); e0=$(sg_get "$m" echoesSkipped); p0=$(sg_played "$w" stagger)
	if sg_strike "$m" "$cl" sg_sent_up "$m" stagger "$s0"; then
		pass "$label: S1 the $m sends its copy's stagger to the runner" "byKind stagger $s0 -> $(sg_sent "$m" stagger) (${SG_CAUSE})"
		if wait_until "$STAGGER_WAIT" sg_played_up "$w" stagger "$p0"; then
			pass "$label: S2 the $w plays it on its NPC" "played stagger $p0 -> $(sg_played "$w" stagger)"
		else
			npc_fail "$w" "$rl" "$label: S2 the $w plays it on its NPC" "played stagger $p0 -> $(sg_played "$w" stagger) in $STAGGER_WAIT s: $(sg_theirs "$w")"
		fi
		if wait_until "$STAGGER_WAIT" sg_up "$m" echoesSkipped "$e0"; then
			pass "$label: S3 the $m's copy skips the stagger coming back" "echoesSkipped $e0 -> $(sg_get "$m" echoesSkipped)"
		else
			warn "$label: S3 the $m's copy skips the stagger coming back" "echoesSkipped $e0 -> $(sg_get "$m" echoesSkipped): the runner's NPC's stagger did not come back as its action, or the copy played it again"
		fi
	else
		j1=$(sg_get "$m" judgedOurs)
		if _dm_runs "$m" "$cl"; then
			rig_fault state "$label: $cl stays a copy in the $m's game while it is struck (set-up)" "the $m's game runs it now (handed over mid-leg; judgedOurs $j0 -> $j1, notCopies counted it): no copy left to stagger"
			sg_putback "$w" "$m" "$rl" "$cl" "$m"; return 0
		fi
		if sg_more "$j0" "$j1"; then
			fail "$label: S1 the $m sends its copy's stagger to the runner" "reactions judged its player's ($j0 -> $j1), byKind stagger $s0 -> $(sg_sent "$m" stagger): $(dc "$m" reactions | cut -c1-200)"
		else
			rig_fault input "$label: the $m's blows and shout stagger its copy $cl" "nothing judged its player's (judgedOurs $j0 -> $j1, notOurs $n0 -> $(sg_get "$m" notOurs)) after $STAGGER_TRIES power attacks and Unrelenting Force; aim: ${DM_AIM:-none}"
		fi
	fi
	sg_putback "$w" "$m" "$rl" "$cl" "$m"
}

# stagger_run_way <mover> <watcher>: R, the mover's player staggers a person its own game runs; the watcher's copy
# plays it
stagger_run_way() {
	local m=$1 w=$2 label="stagger (the $1 staggers its own NPC)" rl cl n0 h0 o
	section "stagger: the $m's player staggers a person its game runs: the $w's copy plays it"
	sg_pick "$m" "$w" "$label" || return 0
	rl=$COMBAT_R; cl=$COMBAT_W
	shield_on "$m" >/dev/null; shield_on "$w" >/dev/null
	if ! sg_arm "$m" "$label"; then sg_putback "$m" "$w" "$rl" "$cl" "$m"; return 0; fi
	if ! sg_bring "$m" "$rl" "$m" "$rl" "$label"; then sg_putback "$m" "$w" "$rl" "$cl" "$m"; return 0; fi
	n0=$(sg_get "$m" notCopies); h0=$(sg_get "$w" playedHere)
	if sg_strike "$m" "$rl" sg_up "$m" notCopies "$n0"; then
		say "$label: the $m's NPC reacted to its player (notCopies $n0 -> $(sg_get "$m" notCopies), ${SG_CAUSE})"
		if wait_until "$STAGGER_WAIT" sg_up "$w" playedHere "$h0"; then
			pass "$label: R1 the $w's copy plays its runner's reaction" "playedHere $h0 -> $(sg_get "$w" playedHere)"
		else
			o=$(dc "$w" "npcs $cl")
			npc_fail "$m" "$rl" "$label: R1 the $w's copy plays its runner's reaction" "playedHere $h0 -> $(sg_get "$w" playedHere) in $STAGGER_WAIT s; its copy $cl played=$(combat_one "$o" played) refused=$(combat_one "$o" refused) refusedLast=$(combat_one "$o" refusedLast)"
		fi
	else
		rig_fault input "$label: the $m's blows and shout stagger its NPC $rl" "no reaction of it heard (notCopies $n0 -> $(sg_get "$m" notCopies)) after $STAGGER_TRIES power attacks and Unrelenting Force; aim: ${DM_AIM:-none}"
	fi
	sg_putback "$m" "$w" "$rl" "$cl" "$m"
}

# sg_watch_player <mover> <watcher> <mover's id> <heard before> <playedHere before>: polls for STAGGER_WAIT s; sets
# SG_PROOF (the mover's player staggered), SG_SEEN (the stand-in's graph staggered) and SG_PLAYED (the watcher played)
SG_PROOF=0; SG_SEEN=0; SG_PLAYED=0
sg_watch_player() {
	local m=$1 w=$2 mid=$3 h0=$4 p0=$5 i
	SG_PROOF=0; SG_SEEN=0; SG_PLAYED=0
	for ((i = 0; i < STAGGER_WAIT * 2; i++)); do
		[ "$SG_PROOF" = 1 ] || { [[ $(dc "$m" "graph self bool IsStaggering") == "IsStaggering=1" ]] || sg_reaction "$(act_own_field "$m" last)"; } && SG_PROOF=1
		[ "$SG_SEEN" = 1 ] || [[ $(dc "$w" "graph $mid bool IsStaggering") != "IsStaggering=1" ]] || SG_SEEN=1
		[ "$SG_PLAYED" = 1 ] || ! sg_up "$w" playedHere "$p0" || SG_PLAYED=1
		[ "$SG_PROOF$SG_SEEN$SG_PLAYED" = 111 ] && return 0
		sleep 0.5
	done
	return 0
}

# stagger_player_way <mover> <watcher>: P, a person the mover runs staggers the mover's player; the watcher's stand-in
# plays it
stagger_player_way() {
	local m=$1 w=$2 label="stagger (the $1's player staggered)" rl cl mid h0 p0 r
	section "stagger: the $m's player staggered by a person its game runs: the $w's stand-in plays it"
	sg_pick "$m" "$w" "$label" || return 0
	rl=$COMBAT_R; cl=$COMBAT_W
	mid=$(sg_id "$m")
	shield_on "$m" >/dev/null
	if ! sg_bring "$m" "$rl" "$m" "$rl" "$label" "$STAGGER_CAST_REACH"; then sg_putback "$m" "$w" "$rl" "$cl" "$m"; return 0; fi
	dc "$m" "lookat stop" >/dev/null; still "$m"
	h0=$(act_own_field "$m" heard); p0=$(sg_get "$w" playedHere)
	r=$(dc "$m" "console $rl.cast $STAGGER_SPELL player instant")
	if [ "$r" != ran ]; then
		rig_fault input "$label: $rl casts Unrelenting Force at the $m's player (console set-up)" "refused: $r"
		sg_putback "$m" "$w" "$rl" "$cl" "$m"; return 0
	fi
	say "$label: set-up (console): the $m's $rl cast Unrelenting Force ($STAGGER_SPELL) at its player"
	sg_watch_player "$m" "$w" "$mid" "$h0" "$p0"
	if [ "$SG_PROOF" = 0 ] && [ "$SG_PLAYED" = 0 ]; then
		rig_fault input "$label: the cast staggers the $m's player" "IsStaggering never 1 in $STAGGER_WAIT s, last=$(act_own_field "$m" last); $(dist2 "$(pos_of "$m")" "$(combat_one "$(_combat_one "$m" "$rl")" at | tr -d '()' | tr ',' ' ') ") u from $rl"
		sg_putback "$m" "$w" "$rl" "$cl" "$m"; return 0
	fi
	if sg_more "$h0" "$(act_own_field "$m" heard)"; then pass "$label: P1 the $m's graph hook heard its player's stagger" "heard $h0 -> $(act_own_field "$m" heard), last=$(act_own_field "$m" last)"
	else fail "$label: P1 the $m's graph hook heard its player's stagger" "its game staggered it; heard $h0 -> $(act_own_field "$m" heard)"; fi
	if [ "$SG_PLAYED" = 1 ] || wait_until "$STAGGER_WAIT" sg_up "$w" playedHere "$p0"; then
		pass "$label: P2 the $w's stand-in plays it" "playedHere $p0 -> $(sg_get "$w" playedHere)"
	else
		fail "$label: P2 the $w's stand-in plays it" "playedHere $p0 -> $(sg_get "$w" playedHere) in $STAGGER_WAIT s; the stand-in: refused=$(act_field "$w" refused) refusedKinds=$(act_field "$w" refusedKinds) lastRefused=$(act_field "$w" lastRefused)"
	fi
	if [ "$SG_SEEN" = 1 ]; then pass "$label: P3 the $w's stand-in's graph staggers" "IsStaggering=1"
	else warn "$label: P3 the $w's stand-in's graph staggers" "IsStaggering never read 1 in $STAGGER_WAIT s (it lasts about a second): $(dc "$w" "graph $mid weapon" | grep -o 'IsStaggering=[^ ]*\|IsRecoiling=[^ ]*' | tr '\n' ' ')"; fi
	sg_putback "$m" "$w" "$rl" "$cl" "$m"
}

# sg_swing_ready <mover> <NPC>: the NPC set to swing at the mover's player: its weapon drawn, in combat with it (its AI
# turns it to its target), within STAGGER_SWING_REACH; SG_READY says what it read
SG_READY=""
sg_swing_ready() {
	local o d
	o=$(_combat_one "$1" "$2")
	d=$(dist2 "$(pos_of "$1")" "$(combat_one "$o" at | tr -d '()' | tr ',' ' ')")
	SG_READY="weapon=$(combat_one "$o" weapon) combat=$(combat_one "$o" combat) targetsUs=$(combat_one "$o" targetsUs) ${d:-?} u off"
	[ "$(combat_one "$o" weapon)$(combat_one "$o" combat)$(combat_one "$o" targetsUs)" = 111 ] && is_num "$d" && _cmp "$d" "<=" "$STAGGER_SWING_REACH"
}

# sg_landed <mover> <notCopies before> <heard before>: a blow landed on its block; SG_GOT says how it was known
SG_GOT=""
sg_landed() {
	local last; last=$(act_own_field "$1" last)
	if sg_up "$1" notCopies "$2"; then SG_GOT="its NPC's reaction (notCopies $2 -> $(sg_get "$1" notCopies))"; return 0; fi
	if sg_more "$3" "$(act_own_field "$1" heard)" && [[ $(tr '[:upper:]' '[:lower:]' <<<"$last") =~ blockhit|recoil ]] && sg_reaction "$last"; then
		SG_GOT="its player's $last"; return 0
	fi
	return 1
}

# stagger_block_way <mover> <watcher>: B, a person the mover runs set on the mover's player, swinging at it on demand
# (the console's SendAnimEvent) while it holds its shield up; the blocked hit's reaction plays in the watcher's game
stagger_block_way() {
	local m=$1 w=$2 label="stagger (the $1 blocks)" rl cl n0 p0 h0 i r swung=0 unready=0
	section "stagger: the $m's player blocks a person its game runs: the $w plays the blocked hit"
	sg_pick "$m" "$w" "$label" || return 0
	rl=$COMBAT_R; cl=$COMBAT_W
	combat_engage "$m" "$rl" "$label" || { npccombat_putback "$m" "$w" "$rl"; return 0; }
	if ! sg_arm "$m" "$label" shield; then npccombat_putback "$m" "$w" "$rl"; return 0; fi
	dc "$m" "console $rl.additem $STAGGER_SWORD 1" >/dev/null
	dc "$m" "console $rl.equipitem $STAGGER_SWORD" >/dev/null
	say "$label: set-up (console): $rl given an iron sword ($STAGGER_SWORD), equipped; set on the $m's player"
	dm_near "$m" "$rl"
	if ! wait_until "$STAGGER_SWING_WAIT" sg_swing_ready "$m" "$rl"; then
		rig_setup state "$label: $rl ready to swing at the $m's player (set-up)" "$SG_READY after $STAGGER_SWING_WAIT s (weapon=1 combat=1 targetsUs=1 within $STAGGER_SWING_REACH u wanted)"
		dc "$m" "lookat stop" >/dev/null
		dc "$m" "console $rl.removeitem $STAGGER_SWORD 1" >/dev/null
		npccombat_putback "$m" "$w" "$rl"; return 0
	fi
	n0=$(sg_get "$m" notCopies); p0=$(sg_get "$w" playedHere); h0=$(act_own_field "$m" heard); SG_GOT=""
	for ((i = 1; i <= STAGGER_BLOCK_TRIES; i++)); do
		# A swing is sent only with the person ready (armed, fighting our player, within reach): one sent from thousands
		# of units off (a walk-up that stuck, the set-up's) can land on no block, and is no finding.
		if ! sg_swing_ready "$m" "$rl"; then
			dm_near "$m" "$rl"
			if ! wait_until "$STAGGER_SWING_WAIT" sg_swing_ready "$m" "$rl"; then
				say "$label: set-up: $rl not ready to swing (swing $i of $STAGGER_BLOCK_TRIES; $SG_READY): not sent"
				unready=$((unready + 1))
				continue
			fi
		fi
		act_press "$m" "trigger l 1 $STAGGER_BLOCK_MS"
		sleep 1
		r=$(dc "$m" "console $rl.SendAnimEvent $STAGGER_SWING_EVENT")
		if [ "$r" != ran ]; then
			rig_fault input "$label: the $m's console sends $rl its attack ($STAGGER_SWING_EVENT)" "refused: $r"; break
		fi
		swung=$((swung + 1))
		say "$label: set-up (console): $rl sent $STAGGER_SWING_EVENT (swing $i of $STAGGER_BLOCK_TRIES; $SG_READY)"
		wait_until "$STAGGER_SETTLE" sg_landed "$m" "$n0" "$h0" && break
	done
	dc "$m" "lookat stop" >/dev/null
	if [ -n "$SG_GOT" ]; then
		pass "$label: a forced swing lands on the $m's block" "$SG_GOT, after $swung swing(s)"
		if wait_until "$STAGGER_WAIT" sg_up "$w" playedHere "$p0"; then
			pass "$label: B1 the $w plays the blocked hit's reaction" "the $w's playedHere $p0 -> $(sg_get "$w" playedHere)"
		else
			fail "$label: B1 the $w plays the blocked hit's reaction" "$SG_GOT; the $w's playedHere $p0 -> $(sg_get "$w" playedHere) in $STAGGER_WAIT s"
		fi
	elif [ "$swung" -eq 0 ]; then
		[ "$unready" -gt 0 ] && rig_setup state "$label: $rl ready to swing at the $m's player for each swing (set-up)" "none of $STAGGER_BLOCK_TRIES sent: $SG_READY (within $STAGGER_SWING_REACH u wanted)"
	else
		fail "$label: a forced swing lands on the $m's block" "$swung swing(s) sent with it ready ($SG_READY): no block hit nor recoil (notCopies $n0 -> $(sg_get "$m" notCopies), heard $h0 -> $(act_own_field "$m" heard), last=$(act_own_field "$m" last)); its health $(act_own_field "$m" hp)"
	fi
	dc "$m" "console $rl.removeitem $STAGGER_SWORD 1" >/dev/null
	npccombat_putback "$m" "$w" "$rl"
}

# stagger_ways <mover> <watcher>: every leg one way
stagger_ways() {
	leg -p "$2" "$1" stagger_copy_way "$1" "$2"
	leg -p "$1" "$2" stagger_run_way "$1" "$2"
	leg -p "$1" "$2" stagger_player_way "$1" "$2"
	leg -p "$1" "$2" stagger_block_way "$1" "$2"
}

step_stagger() {
	local g
	for g in host vm; do still $g; done
	stagger_ways vm host
	stagger_ways host vm
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init staggertest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# replies in the formats the plugin writes (Reactions::Describe)
	X='active=1 ours: sent=3 byKind=stagger:2,recoil:1 judgedOurs=3 notOurs=4 notCopies=1 heardDropped=0 dropped=0 waiting=0 touching=1 playedHere=5 echoesSkipped=2 | theirs: in=2 played=stagger:1,blockhit:1 refused=0 tooSoon=0 notReactions=0 notRun=0 notHere=0 busy=1'
	t "kind: ours" "$(sg_kind "$(field byKind "$X")" stagger) $(sg_kind "$(field byKind "$X")" recoil) $(sg_kind "$(field byKind "$X")" blockhit)" "2 1 0"
	t "kind: theirs" "$(sg_kind "$(field played "$X")" stagger) $(sg_kind "$(field played "$X")" blockhit)" "1 1"
	t "kind: none" "$(sg_kind none stagger)" 0
	t "fields: each once" "$(field sent "$X") $(field refused "$X") $(field busy "$X") $(field playedHere "$X")" "3 0 1 5"
	t "reaction: staggerStart" "$(sg_reaction staggerStart && echo yes)" yes
	t "reaction: recoilLargeStart, blockHitStart" "$(sg_reaction recoilLargeStart && sg_reaction blockHitStart && echo yes)" yes
	t "reaction: its stop is not" "$(sg_reaction staggerStop || echo no)" no
	t "reaction: a block is not" "$(sg_reaction blockStart || echo no)" no

	# Both games faked: the host player 1 runs a person 0001B111 (the VM's copy 0001B111), the VM player 2 runs a person
	# 0001A67C (the host's copy 0001A67C). FS_MODE: ok; noblow (the power attacks stagger nothing, the shout does);
	# nothing (neither: the rig's, each S and R leg); judged (judged ours, never sent: S1 FAIL); noplay (the runner never
	# plays a friend's stagger: S2 FAIL); noecho (no echo skipped: S3 WARN); nocopy (the copy never plays its runner's:
	# R1 FAIL); nostagger (the cast staggers no player: the rig's, each P leg); deaf (the player's stagger not heard by
	# its hook: P1 FAIL); nostand (the stand-in plays nothing: P2 FAIL, P3 WARN); noblock (the forced swing never lands
	# on the block: a FAIL); blocklost (it lands, the watcher plays nothing: B1 FAIL); unready (the NPC never reads ready
	# to swing: set-up missing); noevent (the console refuses the attack event: the rig's); late (only the third swing
	# lands); nopick (no person: set-up missing each leg).
	fake_st() {
		FS=$d/fs.$SRANDOM$SRANDOM; mkdir -p "$FS"; FS_MODE=$1
		local g f
		for g in host vm; do
			for f in sent judged notOurs notCopies playedHere echoes played heard stag sstag blocking swings; do echo 0 > "$FS/$g.$f"; done
			echo none > "$FS/$g.target"; echo none > "$FS/$g.last"; echo 0 > "$FS/$g.drawn"; echo 00000000 > "$FS/$g.left"; echo 00000000 > "$FS/$g.right"
		done
		fs_get() { local v; IFS= read -r v < "$FS/$1"; echo "$v"; }
		# fs_load <game>: all its values into FV at once: a reply shows a dozen, each a process of its own through $(fs_get)
		declare -gA FV=()
		fs_load() { local f; for f in "$FS/$1".*; do IFS= read -r "FV[${f##*.}]" < "$f"; done; }
		fs_set() { echo "$2" > "$FS/$1"; }
		fs_inc() { echo $(( $(<"$FS/$1") + 1 )) > "$FS/$1"; }
		fs_other() { [ "$1" = vm ] && echo host || echo vm; }
		fs_copy() { case "$1 $2" in "vm 0001B111"|"host 0001A67C") return 0 ;; esac; return 1; }
		fs_hit() {  # $1 the striker, $2 what it hit, $3 power|cast
			local g=$1 o; o=$(fs_other "$1")
			[ "$FS_MODE" = nothing ] && return 0
			[ "$FS_MODE" = noblow ] && [ "$3" = power ] && return 0
			if fs_copy "$g" "$2"; then
				fs_inc "$g.judged"
				[ "$FS_MODE" = judged ] && return 0
				fs_inc "$g.sent"
				[ "$FS_MODE" = noplay ] && return 0
				fs_inc "$o.played"; fs_inc "$o.notCopies"
				[ "$FS_MODE" = noecho ] || fs_inc "$g.echoes"
			else
				fs_inc "$g.notCopies"
				[ "$FS_MODE" = nocopy ] || fs_inc "$o.playedHere"
			fi
		}
		fs_staggered() {  # $1 the player hit
			local g=$1 o; o=$(fs_other "$1")
			[ "$FS_MODE" = nostagger ] && return 0
			fs_set "$g.stag" 1; fs_set "$g.last" staggerStart
			[ "$FS_MODE" = deaf ] || fs_inc "$g.heard"
			[ "$FS_MODE" = nostand ] && return 0
			fs_inc "$o.playedHere"; fs_set "$o.sstag" 1
		}
		fs_block() {  # $1 the blocker
			local g=$1 o; o=$(fs_other "$1")
			[ "$FS_MODE" = noblock ] && return 0
			fs_inc "$g.notCopies"; fs_set "$g.last" blockHitStart; fs_inc "$g.heard"
			[ "$FS_MODE" = blocklost ] || fs_inc "$o.playedHere"
		}
		fs_one() {  # $1 game, $2 the NPC
			local role; fs_copy "$1" "$2" && role=copy || role=run
			echo "npcs $2 | $2 local=$2 owner=1 role=$role kind=human at=(100,200,0) dead=0 child=0 weapon=$([ "$FS_MODE" = unready ] && echo 0 || echo 1) combat=1 hp=1.000 sessionDead=0 confidence=1 aggression=0 health=200 max=200 essential=0 protected=0 targetsUs=1 fought=1 runner=1 played=4 refused=0 refusedLast=none"
		}
		dc() {
			local g=$1 o; o=$(fs_other "$1"); set -- $2
			case "$*" in
				"session status") echo "role=x connection=up welcomed=1 player=$([ "$g" = host ] && echo 1 || echo 2)" ;;
				where) echo "cell=00000000 world=0000003C pos=(100,200,0) heading=1.000 flags=0x$([ "$(fs_get "$g.drawn")" = 1 ] && echo 04 || echo 00) modal=0" ;;
				"npcs list")
					[ "$FS_MODE" = nopick ] && { echo "npcs=0"; return; }
					if [ "$g" = host ]; then echo 'npcs=2 | 0001B111 local=0001B111 owner=1 role=run kind=human at=(150,200,0) dead=0 child=0 | 0001A67C local=0001A67C owner=2 role=copy kind=human at=(101,200,0) dead=0 child=0 runner=2 mode=mirror'
					else echo 'npcs=2 | 0001A67C local=0001A67C owner=2 role=run kind=human at=(100,200,0) dead=0 child=0 | 0001B111 local=0001B111 owner=1 role=copy kind=human at=(151,200,0) dead=0 child=0 runner=1 mode=mirror'; fi ;;
				"npcs 0001"*) fs_one "$g" "$2" ;;
				npcs) echo "npcs run=1 copies=1" ;;
				standins) echo "standins n=1 | player $([ "$g" = host ] && echo 2 || echo 1) standin=FF000801 placed=1 dressed=1 at=(100,200,0) heading=1.500 target=(100,200,0) speed=0" ;;
				reactions) fs_load "$g"; echo "active=1 ours: sent=${FV[sent]} byKind=$( [ "${FV[sent]}" = 0 ] && echo none || echo "stagger:${FV[sent]}") judgedOurs=${FV[judged]} notOurs=0 notCopies=${FV[notCopies]} heardDropped=0 dropped=0 waiting=0 touching=1 playedHere=${FV[playedHere]} echoesSkipped=${FV[echoes]} | theirs: in=${FV[played]} played=$( [ "${FV[played]}" = 0 ] && echo none || echo "stagger:${FV[played]}") refused=0 tooSoon=0 notReactions=0 notRun=0 notHere=0 busy=0" ;;
				actions) fs_load "$g"; echo "actions hooked=1 recording=1 heard=${FV[heard]} byKind=none sent=0 dropped=0 waiting=0 notOurs=0 last=${FV[last]} seen=none staminaSpent=0.0 magickaSpent=0.0 right=${FV[right]} left=${FV[left]} ammo=00000000 voice=00000000 unnamed=0 bound=0 hp=100.0/100.0 | magicHooks character=1 player=1 | player 1 standin=FF000801 played=0 byKind=none refused=0 refusedKinds=none drawn=0" ;;
				"actions equip right "*) fs_set "$g.right" "$4"; echo equipped ;;
				"actions equip left "*) fs_set "$g.left" "$4"; echo equipped ;;
				"pad button x "*) fs_set "$g.drawn" 1; echo ok ;;
				"pad trigger r "*) fs_hit "$g" "$(fs_get "$g.target")" power; echo ok ;;
				"pad trigger l "*) [ "$(fs_get "$g.left")" = "$STAGGER_SHIELD" ] && echo 1 > "$FS/$g.blocking"; echo ok ;;
				"console "*".SendAnimEvent $STAGGER_SWING_EVENT")
					[ "$FS_MODE" = noevent ] && { echo "error: not a command"; return; }
					fs_inc "$g.swings"
					if [ "$FS_MODE" = late ] && [ "$(fs_get "$g.swings")" -lt 3 ]; then echo ran; return; fi
					[ "$(fs_get "$g.blocking")" = 1 ] && fs_block "$g"; echo ran ;;
				"graph self bool IsStaggering") echo "IsStaggering=$(fs_get "$g.stag")"; fs_set "$g.stag" 0 ;;
				"graph "*" bool IsStaggering") echo "IsStaggering=$(fs_get "$g.sstag")"; fs_set "$g.sstag" 0 ;;
				"graph "*) echo "FF000801 weaponState=0 IsStaggering=0 IsRecoiling=0" ;;
				"walkto 0001"*) fs_set "$g.target" "$2"; echo walking ;;
				walkto) echo "not walking; arrived" ;;
				lookat) echo "looking at $(fs_get "$g.target") off=1.0 pitchOff=0.5" ;;
				"console player.cast $STAGGER_SPELL "*" instant") fs_hit "$g" "$4" cast; echo ran ;;
				"console "*".cast $STAGGER_SPELL player instant") fs_staggered "$g"; echo ran ;;
				"console "*) echo ran ;;
				ping) echo pong ;;
				*) echo ok ;;
			esac
		}
		( A_OUT=$d/fs$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init fs >/dev/null
			eval "${FS_LEGS:-step_stagger}" >/dev/null 2>&1
			cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' | sed 's/ $//' )
	}
	# each way: S1-S3 (3), R1 (1), P1-P3 (3), the swing landed and B1 (2): 9, both ways 18
	t "stagger: all of it" "$(fake_st ok)" "PASS:18"
	t "stagger: the shout staggers when no blow does" "$(fake_st noblow)" "PASS:18"
	t "stagger: nothing staggered is the rig's, each S and R leg" "$(fake_st nothing)" "PASS:10 RIG:4"
	t "stagger: judged ours and never sent fails" "$(fake_st judged)" "FAIL:2 PASS:12"
	t "stagger: the runner never playing a friend's stagger fails" "$(fake_st noplay)" "FAIL:2 PASS:14 WARN:2"
	t "stagger: no echo skipped is a WARN" "$(fake_st noecho)" "PASS:16 WARN:2"
	t "stagger: the copy never playing its runner's fails" "$(fake_st nocopy)" "FAIL:2 PASS:16"
	t "stagger: a cast that staggers no player is the rig's" "$(fake_st nostagger)" "PASS:12 RIG:2"
	t "stagger: the player's stagger not heard by its hook fails" "$(fake_st deaf)" "FAIL:2 PASS:16"
	t "stagger: the stand-in playing nothing fails, its graph a WARN" "$(fake_st nostand)" "FAIL:2 PASS:14 WARN:2"
	t "stagger: a forced swing that never lands on the block fails" "$(fake_st noblock)" "FAIL:2 PASS:14"
	t "stagger: a blocked hit the watcher never plays fails" "$(fake_st blocklost)" "FAIL:2 PASS:16"
	t "stagger: an NPC not ready to swing is a set-up missing" "$(fake_st unready)" "PASS:14 RIGFAULT:2"
	t "stagger: the console refusing the attack event is the rig's" "$(fake_st noevent)" "PASS:14 RIG:2"
	t "stagger: the third forced swing landing passes" "$(fake_st late)" "PASS:18"
	t "stagger: no person is a set-up missing, each leg" "$(fake_st nopick)" "RIGFAULT:8"

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "stagger is a step" "$(case " $STEPS " in *" stagger "*) echo yes ;; esac)" yes
	t "stagger comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' stagger')" 1
	t "stagger needs a session" "$(case " $SESSION_STEPS " in *" stagger "*) echo yes ;; esac)" yes
	t "stagger runs by default" "$(case " $OPTIN_STEPS " in *" stagger "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "stagger.sh selftest: all ok" || echo "stagger.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
