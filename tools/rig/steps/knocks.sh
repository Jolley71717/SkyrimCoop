#!/bin/bash
# steps/knocks.sh: the rig step `knocks` (protocol 32, docs/DESIGN.md "Knockdowns"), sourced by steps.sh. A living actor
# knocked down or ragdolled (a push, a paralysis) in the game that runs it is said down and up, and the other game knocks
# the actor that shows it there (the copy, the stand-in) the same way, holds it while it is down (kept down while its
# runner's is, its Paralysis value taken back at the up and before a save) and lets it go after; its graph events are
# never sent as actions. A knock a game gives a copy of an NPC another game runs is asked of that NPC's runner. Not run in
# a game yet.
#
#   step_knocks     the step
#   bash tools/rig/steps/knocks.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# Each way (the mover's game runs the actor, the watcher's shows it), both players near each other, after pairs:
#   Legs: a person the mover runs (knocks_npc_way human), a creature it runs (creature: none near is a WARN), the mover's
#   player (knocks_player_way), a person it runs paralysed (knocks_para_way), and a copy in the mover's game of a person
#   the watcher runs (knocks_ask_way). The NPCs: npccombat.sh's combat_foes and combat_pick (neither essential nor
#   protected, shown by the other game as a copy); no person is a rig fault, no copy of the watcher's a WARN.
#   0. Set-up (said in the run, as the rig's injected attacks are): the mover's dev channel knocks the actor with the
#      engine's own knock (`knocks push <local> KNOCKS_MAGNITUDE`, thrown backwards) or paralyses it (`knocks paralyze
#      <local> on`: its Paralysis value, the engine's paralysis knock); refused is a rig fault. An NPC busy in either
#      game just before (`knocks state` busy=: a pair, furniture, a saddle; the mover's own NPC sitting) is a rig fault:
#      a friend's down on a busy actor is refused by design (KnockRules::Judge).
#   1. Said: within KNOCKS_WAIT the mover said it down (`knocks` saidDown= up; `knocks last`: said actor=<side> ...
#      kind=push or paralysis). Not said is a FAIL.
#   2. Played: within KNOCKS_WAIT the watcher played it on its copy or stand-in (played= up; `knocks last`: played
#      actor=<side>). Not played is a FAIL, with what it was refused for; refused as busy (refused=busy: up: it sat down
#      or was paired since the set-up read it free) is a rig fault, by design.
#   3. Took: within KNOCKS_WAIT the watcher's actor went down (took= up). Played and never down (noTake= up) is a FAIL.
#   4. Not said back: the watcher said no down of its own (saidDown= unchanged: its copy or stand-in is not its own).
#   5. Kept here: the mover's eventsKept= rose (the knocked actor's graph events stayed in its game). Not risen is a WARN
#      (the engine may send none while an actor is down).
#   For a paralysis, then:
#   P1. Kept down: within KNOCKS_WAIT the watcher's `knocks state <copy>` says held=1 kept=1 (its Paralysis value
#       raised while its runner's NPC is down). Not is a FAIL.
#   P2. When the VM watches: the VM saves (never the host) with its copy kept down: it lives, its log says it saved, it
#       took its Paralysis value back first (savedBack= up) and keeps the copy down again within KNOCKS_WAIT after.
#       Then the set-up again: `knocks paralyze <local> off` in the mover's game.
#   6. Up: within KNOCKS_UP_WAIT the mover said it up (saidUp= up) and, when it was played, the watcher heard it
#      (upHeard= up). Not is a FAIL.
#   7. Let go: within KNOCKS_HOLD_WAIT the watcher holds nothing (heldNow=0); gaveUp= up (still down KnockRules'
#      UP_WAIT after the up, or MAX_DOWN) is a WARN; still held a FAIL.
#   8. Rest (a push): the watcher's actor came to rest within KNOCKS_REST of where its runner's did (restGapLast=, the
#      engine's ragdoll in each game). Further, or not read, is a WARN: the actor is placed by its states once let go.
#   P3. (a paralysis) no Paralysis value of the watcher's left on its copy (`knocks state` paralysis=0.0 held=0).
#   9. (the player) the watcher's stand-in placed by its states again: within KNOCKS_WAIT its `standins` has it within
#      KNOCKS_PLACED of where its player is drawn. Further is a FAIL.
#   The ask (knocks_ask_way): the mover's dev channel knocks its copy of the watcher's NPC (a knock its world gave a
#   copy, as an explosion of its player's would):
#   A1. the mover holds the copy and asks the runner (native copies= and asked= up). Not asked is a FAIL.
#   A2. the watcher applies it to its NPC (asks applied= up). Not is a FAIL, with what it was refused for.
#   A3. the watcher says its NPC down (saidDown= up, `knocks last` said actor=npc:<key>). Not is a FAIL.
#   A4. the mover's held copy joins that down (joined= up). Not is a FAIL.
#   A5. the mover lets its copy go within KNOCKS_HOLD_WAIT (heldNow=0; gaveUp= up a WARN). Still held is a FAIL.
#   The paralysis on a copy (knocks_para_ask_way), two ways. The spell: the mover's player casts a paralysis spell at its
#   copy of the watcher's person (`console player.cast KNOCKS_PARA_SPELL <copy>`, the rig's injected attack). The copy
#   never takes it: Effects holds it back and sends it (heldBack= or sent= up; neither is a rig fault).
#   PS1. the watcher puts the mover's effect on its NPC (`effects` applied= up). Not is a FAIL.
#   PS2. the watcher says its NPC down, a paralysis (saidDown= up, `knocks last` said kind=paralysis). Not is a FAIL.
#   PS3. the mover's copy plays that down (played= up, `knocks last` played actor=npc:<key>). Not is a FAIL.
#   PS4. the mover asks nothing of its own for it (askedParalysis= unchanged). Asked is a FAIL.
#   PS5. after the spell the watcher says its NPC up (saidUp= up) and the mover lets its copy go (gaveUp= up a WARN).
#   PS6. whoever runs it by then: it lay down in both games, and stands in both after. Not is a FAIL.
#   The runner is read when a check is made: an NPC given to the mover's game since the cast is said down and up by that game.
#   Then, as PA9, nothing taken again. The ask (of an NPC the watcher runs then; PS6 for it too): a paralysis this world gave the copy (a trap's, a hazard's; the mover's
#   `knocks paralyze <copy> on` stands for it, off after KNOCKS_PARA_SPELL_S):
#   PA1. the mover asks the runner a paralysis (askedParalysis= up, `knocks last` asked actor=npc:<key> kind=paralysis).
#   PA2. the watcher applies it to its NPC (paraApplied= up). Not is a FAIL, with what it was refused for.
#   PA3. the watcher says its NPC down, a paralysis (saidDown= up). Not is a FAIL.
#   PA4. the watcher holds its NPC down by its Paralysis value (`knocks state` askKept=1). Not is a FAIL.
#   PA5. the mover's held copy joins that down (joined= up). Not is a FAIL.
#   PA6. after the world's paralysis is taken back (KNOCKS_PARA_SPELL_S, then up to KNOCKS_PARA_LAST) the mover says it is over
#        (askUpSent= up), and the watcher lets its NPC up (askLetUp= up) and says it up (saidUp= up). Not is a FAIL.
#   PA7. no Paralysis value of the watcher's left on its NPC (askKept=0). Kept is a FAIL.
#   PA8. the mover lets its copy go within KNOCKS_HOLD_WAIT (heldNow=0; gaveUp= up a WARN). Still held is a FAIL.
#   PA9. let go, it is not taken again: for KNOCKS_QUIET_WAIT the mover asks nothing more and holds no copy or stand-in
#        as its own knock (asked=, copies=, standIns= unchanged, heldNow=0). Taken again is a FAIL. The same check
#        follows step 7 of any leg whose hold was given up while its actor still lay there.
#   Put back after each leg: the NPC's paralysis off and out of combat.
# Not on the rig yet: a dragon's or a horse's knock, a summon's, a follower's, a knock the game chose itself in a real
# fight (Unrelenting Force, a giant's club, an explosion: the injected push stands for them), a knock of a stand-in by
# the watcher's world (held, never asked), a hand-over or a death while down.

KNOCKS_WAIT=${KNOCKS_WAIT:-6}               # s: for a knock to be said, played, taken, kept, and the stand-in placed again
KNOCKS_UP_WAIT=${KNOCKS_UP_WAIT:-20}        # s: for the knocked actor to get up and say so
KNOCKS_HOLD_WAIT=${KNOCKS_HOLD_WAIT:-15}    # s: for the watcher to let it go (KnockRules' UP_WAIT 8 s, and more)
KNOCKS_REST=${KNOCKS_REST:-200}             # u: the two games' actors rest this near each other
KNOCKS_PLACED=${KNOCKS_PLACED:-150}         # u: the stand-in this near where its player is drawn, once let go
KNOCKS_MAGNITUDE=${KNOCKS_MAGNITUDE:-20}    # the push's magnitude (the engine's knock)
KNOCKS_PARA_HOLD=${KNOCKS_PARA_HOLD:-3}     # s: a paralysed NPC kept so before it is let up
# Skyrim.esm's Paralyze (not checked in a game yet: a cast that paralyses nothing is a rig fault that names this; the
# console's `help paralyze 4` lists the right one)
KNOCKS_PARA_SPELL=${KNOCKS_PARA_SPELL:-0005AD5F}
KNOCKS_PARA_SPELL_S=${KNOCKS_PARA_SPELL_S:-10}  # s: the spell's paralysis lasts about this long
KNOCKS_PARA_LAST=${KNOCKS_PARA_LAST:-30}    # s: after that, for the copy's paralysis to end and the runner's NPC to be let up
KNOCKS_QUIET_WAIT=${KNOCKS_QUIET_WAIT:-12}  # s: a hold let go is not taken again as the game's own knock this long after

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# kn_part <knocks last reply> <said|played|asked>: what that part names ("actor=... phase=... ..."); nothing when none
kn_part() { [[ "| $1 |" =~ "| $2 "(actor=[^|]*) ]] || return 1; local s=${BASH_REMATCH[1]}; printf '%s\n' "${s%"${s##*[! ]}"}"; }
# kn_names <part> <side> <kind>: that part names that actor and kind (its down or its up)
kn_names() { [[ $1 == "actor=$2 phase="*" kind=$3 "* ]]; }
# kn_names_actor <part> <side>: that part names that actor
kn_names_actor() { [[ $1 == "actor=$2 "* ]]; }

# kn_get <who> <field>: a count of that game's `knocks`
kn_get() { field "$2" "$(dc "$1" knocks)"; }
# kn_refused_n <who> <verdict>: how many of the friends' downs that game refused for that verdict (`knocks` refused=busy:1,far:2;
# 0 when none)
kn_refused_n() { act_kind "$(kn_get "$1" refused)" "$2"; }
# kn_rose <who> <field> <before>: that count rose since
kn_rose() { pr_rose_n "$3" "$(kn_get "$1" "$2")"; }
# kn_said <who> <saidDown before> <side> <kind>: that game said a knock down since, the last said that actor and kind
kn_said() { kn_rose "$1" saidDown "$2" && kn_names "$(kn_part "$(dc "$1" 'knocks last')" said)" "$3" "$4"; }
# kn_played <who> <played before> <side>: that game played a knock since, the last one that actor's
kn_played() { kn_rose "$1" played "$2" && kn_names_actor "$(kn_part "$(dc "$1" 'knocks last')" played)" "$3"; }
# kn_state <who> <local id> <field>: that field of that game's `knocks state <local id>`
kn_state() { field "$3" "$(dc "$1" "knocks state $2")"; }
# kn_kept <who> <local id>: that actor is held and kept down there
kn_kept() { [ "$(kn_state "$1" "$2" held)$(kn_state "$1" "$2" kept)" = 11 ]; }
# kn_freed <who> <local id>: that actor is not held there and has no Paralysis value of that game's
kn_freed() { [ "$(kn_state "$1" "$2" held)" = 0 ] && [ "$(kn_state "$1" "$2" paralysis)" = 0.0 ]; }
# kn_let_go <who>: that game holds no actor for a knock
kn_let_go() { [ "$(kn_get "$1" heldNow)" = 0 ]; }
# kn_up <mover> <saidUp before> <watcher> <upHeard before> <played 1|0>: the mover said the up, and the watcher heard it
# when it played the down
kn_up() { kn_rose "$1" saidUp "$2" && { [ "$5" = 0 ] || kn_rose "$3" upHeard "$4"; }; }
# kn_rested <gap>: a rest gap read and within KNOCKS_REST
kn_rested() { is_num "$1" && _cmp "$1" "<=" "$KNOCKS_REST"; }
# kn_placed <who> <player>: that player's stand-in is within KNOCKS_PLACED of where it is drawn (pairs.sh's pr_gap)
kn_placed() { local g; g=$(pr_gap "$(dc "$1" standins)" "$2"); is_num "$g" && _cmp "$g" "<=" "$KNOCKS_PLACED"; }
# kn_paralysed <who> <local id>: that actor's Paralysis value is up there
kn_paralysed() { local p; p=$(kn_state "$1" "$2" paralysis); is_num "$p" && _cmp "$p" ">" 0; }
# kn_asked_para <who> <askedParalysis before> <side>: that game asked a paralysis since, the last asked that actor's
kn_asked_para() { kn_rose "$1" askedParalysis "$2" && kn_names "$(kn_part "$(dc "$1" 'knocks last')" asked)" "$3" paralysis; }
# kn_eff_applied <who> <effects applied before>: that game put one more friend's effect on an NPC it runs
kn_eff_applied() { pr_rose_n "$2" "$(field applied "$(dc "$1" effects)")"; }
# kn_ask_kept <who> <local id>: that game holds its NPC down for an asker (its Paralysis value raised)
kn_ask_kept() { [ "$(kn_state "$1" "$2" askKept)" = 1 ]; }
# kn_para_over <mover> <askUpSent before> <watcher> <askLetUp before> <saidUp before>: the mover said its copy's
# paralysis is over, and the watcher let its NPC up and said it up
kn_para_over() { kn_rose "$1" askUpSent "$2" && kn_rose "$3" askLetUp "$4" && kn_rose "$3" saidUp "$5"; }

# An NPC can change its runner in the middle of a leg: the mover's cast makes it fight the mover's player, and the session gives
# it to that game (2026-12-22: half a second after the cast; both games had it down for ten seconds, while the checks asked the
# game that had run it for the down, and the other for its copy's). So who runs it is read when a check is made.
# kn_watch <runner> <its local> <other> <the copy's local> <key>: before the knock: who runs it, and what each game has said
KN_NPC=""; KN_KEY=""; KN_HANDED=0; KN_SAYER=""; KN_LAY=0
declare -A KN_SD0=() KN_SU0=()
kn_watch() {
	local g; KN_NPC="$1 $2 $3 $4"; KN_KEY=$5; KN_HANDED=0; KN_SAYER=""; KN_LAY=0
	for g in "$1" "$3"; do KN_SD0[$g]=$(kn_get "$g" saidDown); KN_SU0[$g]=$(kn_get "$g" saidUp); done
}
# kn_handed: the other game runs the watched NPC now, or has since the leg began (its own word on it says so too)
kn_handed() {
	local r rl o ol; [ "$KN_HANDED" = 1 ] && return 0
	read -r r rl o ol <<<"$KN_NPC"; [ -n "$ol" ] || return 1
	if { _dm_runs "$o" "$ol" && ! _dm_runs "$r" "$rl"; } || kn_said "$o" "${KN_SD0[$o]}" "npc:$KN_KEY" paralysis; then
		KN_HANDED=1; say "knocks: $KN_KEY changed its runner since the knock, from the $r to the $o: judged by the new roles"; return 0
	fi
	return 1
}
# kn_down_said, kn_up_said: a game that runs it, or ran it since the knock, said it down (a paralysis; KN_SAYER is that
# game), or up
kn_down_said() {
	local r o _; read -r r _ o _ <<<"$KN_NPC"
	if kn_said "$r" "${KN_SD0[$r]}" "npc:$KN_KEY" paralysis; then KN_SAYER=$r; return 0; fi
	kn_handed && kn_said "$o" "${KN_SD0[$o]}" "npc:$KN_KEY" paralysis && KN_SAYER=$o
}
kn_up_said() { local r o _; read -r r _ o _ <<<"$KN_NPC"; kn_rose "$r" saidUp "${KN_SU0[$r]}" || { kn_handed && kn_rose "$o" saidUp "${KN_SU0[$o]}"; }; }
# kn_both <phase>...: in both games the watched NPC is in one of those phases (`knocks state` phase=)
kn_both() {
	local r rl o ol a b; read -r r rl o ol <<<"$KN_NPC"; a=$(kn_state "$r" "$rl" phase); b=$(kn_state "$o" "$ol" phase)
	[ -n "$a" ] && [ -n "$b" ] && [[ " $* " == *" $a "* ]] && [[ " $* " == *" $b "* ]]
}
kn_both_say() { local r rl o ol; read -r r rl o ol <<<"$KN_NPC"; echo "the $r's: $(dc "$r" "knocks state $rl" | cut -c1-140); the $o's: $(dc "$o" "knocks state $ol" | cut -c1-140)"; }
# kn_lies <label>, kn_stands <label>: whoever runs it, it lies down in both games, and stands in both after. The second is
# judged only once the first was seen.
kn_lies() {
	if wait_until "$KNOCKS_WAIT" kn_both down; then KN_LAY=1; pass "$1: it lies down in both games" "$(kn_both_say)"
	else fail "$1: it lies down in both games" "$(kn_both_say)"; fi
}
kn_stands() {
	if [ "$KN_LAY" != 1 ]; then say "$1: it gets up in both games: not judged, it was not seen down in both"
	elif wait_until "$KNOCKS_UP_WAIT" kn_both standing; then pass "$1: it gets up in both games" "$(kn_both_say)"
	else fail "$1: it gets up in both games" "after $KNOCKS_UP_WAIT s: $(kn_both_say)"; fi
	local r rl _; read -r r rl _ <<<"$KN_NPC"; [ "$KN_HANDED" = 1 ] && npc_handed "$r" "$rl" && handed_same "$r" "$rl" "$1"
	return 0
}
# kn_fail <check> <what was read>: a check that names the first runner or the other's copy: a FAIL, unless the NPC changed
# its runner, when it asks the wrong game (steps/ready.sh npc_unjudged: the leg is made again for it; the checks that go by the
# runner, kn_lies and kn_stands judge this one)
kn_fail() { if kn_handed; then npc_unjudged "$1" "the NPC changed its runner: $2"; else fail "$1" "$2"; fi; }
# kn_fail_push <check> <what was read>: as kn_fail for a push, too short to read down in both games after
KN_PUSH_SAID=0
kn_fail_push() {
	local r rl _; read -r r rl _ <<<"$KN_NPC"
	[ "$KN_PUSH_SAID" = 1 ] && { npc_unjudged "$1" "the NPC changed its runner: $2"; return; }
	if [ -n "$rl" ]; then npc_handed "$r" "$rl" && KN_PUSH_SAID=1; npc_fail "$r" "$rl" "$1" "$2"; else fail "$1" "$2"; fi
}

# kn_quiet <who> <label>: a hold that game let go is not taken again as its own knock for KNOCKS_QUIET_WAIT (no ask, no
# copy or stand-in held as native, nothing held)
kn_quiet() {
	local g=$1 label=$2 a0 c0 s0 a1 c1 s1
	a0=$(kn_get "$g" asked); c0=$(kn_get "$g" copies); s0=$(kn_get "$g" standIns)
	sleep "$KNOCKS_QUIET_WAIT"
	a1=$(kn_get "$g" asked); c1=$(kn_get "$g" copies); s1=$(kn_get "$g" standIns)
	if is_num "$a0" && is_num "$c0" && is_num "$s0" && [ "$a1" = "$a0" ] && [ "$c1" = "$c0" ] && [ "$s1" = "$s0" ] && kn_let_go "$g"; then
		pass "$label: the $g does not take its actor up again as its own knock" "for $KNOCKS_QUIET_WAIT s: asked=$a1 copies=$c1 standIns=$s1 heldNow=0 quietSkipped=$(kn_get "$g" quietSkipped)"
	else
		fail "$label: the $g does not take its actor up again as its own knock" "asked $a0 -> $a1, copies $c0 -> $c1, standIns $s0 -> $s1, heldNow=$(kn_get "$g" heldNow) in $KNOCKS_QUIET_WAIT s: a hold let go was held again (and asked)"
	fi
}

# kn_save <watcher> <copy local> <label>: the VM saves with its copy kept down, lives, took its value back and keeps it
# down again after
kn_save() {
	local w=$1 wl=$2 label=$3 r saves sb0
	sb0=$(kn_get "$w" savedBack)
	saves=$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)
	r=$(dc vm "console save $SAVE_NAME"); [ "$r" = ran ] || { fail "$label: the VM saves with its copy kept down" "the console refused: $r"; return 1; }
	sleep 8
	if [ "$(dc vm ping)" != pong ]; then
		fail "$label: the VM's game lives through its save with a copy kept down" "its dev channel went silent after the save (a crash? see the crash scan)"
		_rig_stop "the VM's game went down" "after its save with a copy kept down"
		return 1
	fi
	pass "$label: the VM's game lives through its save with a copy kept down" "its dev channel answers"
	expect_ge "$label: the VM's log says it saved" "$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)" $((saves + 1))
	if kn_rose "$w" savedBack "$sb0"; then
		pass "$label: the VM took its Paralysis value back before the save" "savedBack $sb0 -> $(kn_get "$w" savedBack)"
	else
		fail "$label: the VM took its Paralysis value back before the save" "savedBack $sb0 -> $(kn_get "$w" savedBack): the save holds a value the mod raised"
	fi
	if wait_until "$KNOCKS_WAIT" kn_kept "$w" "$wl"; then
		pass "$label: the VM keeps its copy down again after the save" "$(dc "$w" "knocks state $wl" | cut -c1-160)"
	else
		fail "$label: the VM keeps its copy down again after the save" "$(dc "$w" "knocks state $wl" | cut -c1-160): it gets up while its runner's NPC is down"
	fi
}

# kn_leg <mover> <watcher> <label> <side> <push|paralysis> <mover's local> <watcher's local|""> <player 1|0>: knocks the
# actor in the mover's game and reads both; false (a rig fault said) when the set-up was refused
kn_leg() {
	local m=$1 w=$2 label=$3 side=$4 kind=$5 ml=$6 wl=$7 player=$8 r mid
	local ms0 mu0 me0 ws0 wp0 wt0 wn0 wu0 wg0 wb0 bm bw played=0 released=0 g
	ms0=$(kn_get "$m" saidDown); mu0=$(kn_get "$m" saidUp); me0=$(kn_get "$m" eventsKept)
	ws0=$(kn_get "$w" saidDown); wp0=$(kn_get "$w" played); wt0=$(kn_get "$w" took); wn0=$(kn_get "$w" noTake)
	wu0=$(kn_get "$w" upHeard); wg0=$(kn_get "$w" gaveUp); wb0=$(kn_refused_n "$w" busy)
	KN_NPC=""; KN_PUSH_SAID=0; [ -n "$wl" ] && kn_watch "$m" "$ml" "$w" "$wl" "${side#npc:}"
	# A friend's down on a busy actor is refused by design (KnockRules::Judge: in a pair, furniture or a saddle): an NPC
	# that sat down since it was picked (the f6 run: the host's paralysed person refused busy in the vm) is no test of a
	# knock played. Read again just before the knock (the mover's own NPC sitting is busy=sitting there).
	if [ -n "$wl" ]; then
		bm=$(kn_busy "$m" "$ml"); bw=$(kn_busy "$w" "$wl")
		if [ -n "$bm$bw" ]; then
			# Sat down since it was picked (a03bc6f: 3 legs lost so): its runner's console puts it by its player, out of
			# the furniture (set-up, console placement of the NPC, said), and the guard reads both again.
			dc "$m" "console $ml.moveto player" >/dev/null
			say "$label: set-up (console): the $m moves $ml out of its furniture (${bm:-none} | ${bw:-none}) to its player"
			_kn_free() { [ -z "$(kn_busy "$m" "$ml")$(kn_busy "$w" "$wl")" ]; }
			wait_until 8 _kn_free && { bm=; bw=; }
		fi
		if [ -n "$bm$bw" ]; then
			bm=$(kn_busy "$m" "$ml"); bw=$(kn_busy "$w" "$wl")
			rig_fault state "$label: the actor knocked is busy in neither game (set-up)" "the $m's $ml: ${bm:-none}, the $w's $wl: ${bw:-none}: a down on it is refused as busy"
			return 1
		fi
	fi
	# A player's down is played on the watcher's stand-in of them, and on nothing else: with none in its world (the 9e06aec
	# knocks-miss run: the vm still in the load of a death the downed step asked, the host's down refused noActor) there is
	# nothing to play it on. Both in the world with the stand-in placed first (set-up).
	if [ -z "$wl" ]; then
		_kn_ready() { in_world "$m" && in_world "$w" && placed "$w"; }
		if ! wait_until 60 _kn_ready; then
			rig_fault state "$label: the $w shows the $m's player (set-up)" "in the world: the $m $(in_world "$m" && echo yes || echo no), the $w $(in_world "$w" && echo yes || echo no); the $w's standins: $(dc "$w" standins | cut -c1-160)"
			return 1
		fi
	fi
	if [ "$kind" = paralysis ]; then
		r=$(dc "$m" "knocks paralyze $ml on")
		[[ $r == on* ]] || { rig_fault input "$label: the $m paralyses $ml (dev set-up)" "$r"; return 1; }
	else
		r=$(dc "$m" "knocks push $ml $KNOCKS_MAGNITUDE")
		[[ $r == pushed* ]] || { rig_fault input "$label: the $m pushes $ml (dev set-up)" "$r"; return 1; }
	fi
	say "$label: set-up (dev): the $m's $ml ($side) knocked: $r"

	# 1. said
	if wait_until "$KNOCKS_WAIT" kn_said "$m" "$ms0" "$side" "$kind"; then
		pass "$label: the $m says it down" "saidDown $ms0 -> $(kn_get "$m" saidDown): $(kn_part "$(dc "$m" 'knocks last')" said | cut -c1-160)"
	else
		kn_fail_push "$label: the $m says it down" "saidDown $ms0 -> $(kn_get "$m" saidDown), last: $(dc "$m" 'knocks last' | cut -c1-200); $(dc "$m" knocks | cut -d'|' -f1 | cut -c1-200)"
	fi
	# 2. played
	if wait_until "$KNOCKS_WAIT" kn_played "$w" "$wp0" "$side"; then
		played=1
		pass "$label: the $w knocks the actor that shows it" "played $wp0 -> $(kn_get "$w" played): $(kn_part "$(dc "$w" 'knocks last')" played | cut -c1-180)"
	elif [ "$(kn_refused_n "$w" busy)" -gt "$wb0" ]; then
		# refused as busy (by design) when it came, though free just before: it went busy meanwhile (sat down)
		rig_fault state "$label: the $w knocks the actor that shows it" "refused busy $wb0 -> $(kn_refused_n "$w" busy): the $w's ${wl:-stand-in} went busy (a pair, furniture, a saddle) as the down came, and a busy actor's down is refused by design (KnockRules::Judge)${wl:+; busy now: the $w's $(kn_busy "$w" "$wl"), the $m's $(kn_busy "$m" "$ml")}"
	else
		# (`knocks last`'s said is the watcher's own word, not the mover's: only its played is read here)
		kn_fail_push "$label: the $w knocks the actor that shows it" "played $wp0 -> $(kn_get "$w" played) heard=$(kn_get "$w" heard) refused=$(kn_get "$w" refused) failed=$(kn_get "$w" failed) late=$(kn_get "$w" late)${wl:+ busy=$(kn_busy "$w" "$wl")}; the $w's last played: $(kn_part "$(dc "$w" 'knocks last')" played | cut -c1-160)"
	fi
	# 3. took
	if [ "$played" = 1 ]; then
		if wait_until "$KNOCKS_WAIT" kn_rose "$w" took "$wt0"; then
			pass "$label: the $w's actor goes down" "took $wt0 -> $(kn_get "$w" took); $(dc "$w" 'knocks list' | cut -c1-200)"
		else
			kn_fail_push "$label: the $w's actor goes down" "took $wt0 -> $(kn_get "$w" took), noTake $wn0 -> $(kn_get "$w" noTake): the engine's knock did not take there"
		fi
	fi
	# 4. not said back
	r=$(kn_get "$w" saidDown)
	if is_num "$ws0" && [ "$r" = "$ws0" ]; then pass "$label: the $w says no knock of its own back" "$r"
	else kn_fail_push "$label: the $w says no knock of its own back" "saidDown $ws0 -> $r"; fi
	# 5. kept here
	if kn_rose "$m" eventsKept "$me0"; then
		pass "$label: the $m sends none of the knocked actor's graph events as actions" "eventsKept $me0 -> $(kn_get "$m" eventsKept)"
	else
		warn "$label: the $m sends none of the knocked actor's graph events as actions" "eventsKept $me0 -> $(kn_get "$m" eventsKept): no event was held back (none came while it was down?)"
	fi
	if [ "$kind" = paralysis ]; then
		# P1. kept down
		if [ "$played" = 1 ]; then
			if wait_until "$KNOCKS_WAIT" kn_kept "$w" "$wl"; then
				pass "$label: the $w keeps its copy down while its runner's NPC is" "$(dc "$w" "knocks state $wl" | cut -c1-160)"
			else
				kn_fail_push "$label: the $w keeps its copy down while its runner's NPC is" "$(dc "$w" "knocks state $wl" | cut -c1-160) keptDown=$(kn_get "$w" keptDown)"
			fi
			# P2. the VM saves with it kept down
			[ "$w" = vm ] && sleep "$KNOCKS_PARA_HOLD" && kn_save "$w" "$wl" "$label"
		fi
		sleep "$KNOCKS_PARA_HOLD"
		r=$(dc "$m" "knocks paralyze $ml off")
		say "$label: set-up (dev): the $m's $ml let up: $r"
	fi
	# 6. up
	if wait_until "$KNOCKS_UP_WAIT" kn_up "$m" "$mu0" "$w" "$wu0" "$played"; then
		pass "$label: the $m says it up and the $w hears it" "saidUp $mu0 -> $(kn_get "$m" saidUp), the $w's upHeard $wu0 -> $(kn_get "$w" upHeard)"
	else
		kn_fail_push "$label: the $m says it up and the $w hears it" "saidUp $mu0 -> $(kn_get "$m" saidUp), the $w's upHeard $wu0 -> $(kn_get "$w" upHeard) upUnknown=$(kn_get "$w" upUnknown) after $KNOCKS_UP_WAIT s; the $m's: $(dc "$m" "knocks state $ml" | cut -c1-260)"
	fi
	# 7. let go
	if [ "$played" = 1 ]; then
		if wait_until "$KNOCKS_HOLD_WAIT" kn_let_go "$w"; then
			released=1
			if kn_rose "$w" gaveUp "$wg0"; then
				warn "$label: the $w lets its actor go" "still down after the up (gaveUp $wg0 -> $(kn_get "$w" gaveUp)): the engine kept it down there: $(dc "$w" 'knocks holds' | cut -c1-160)"
				kn_quiet "$w" "$label"  # let go while it lay there: not taken again as the watcher's own knock
			else
				pass "$label: the $w lets its actor go" "heldNow=0, ended=$(kn_get "$w" ended) noTake=$(kn_get "$w" noTake): $(dc "$w" 'knocks holds' | cut -c1-160)"
			fi
		else
			kn_fail_push "$label: the $w lets its actor go" "still held after $KNOCKS_HOLD_WAIT s: $(dc "$w" 'knocks list' | cut -c1-240)"
		fi
	fi
	if [ "$released" = 1 ]; then
		if [ "$kind" = paralysis ]; then
			# P3. no value left
			if kn_freed "$w" "$wl"; then
				pass "$label: the $w's copy has no Paralysis value of the mod's left" "$(dc "$w" "knocks state $wl" | cut -c1-160), letUp=$(kn_get "$w" letUp)"
			else
				kn_fail_push "$label: the $w's copy has no Paralysis value of the mod's left" "$(dc "$w" "knocks state $wl" | cut -c1-160): kept down for good"
			fi
		else
			# 8. rest
			g=$(kn_get "$w" restGapLast)
			if kn_rested "$g"; then
				pass "$label: both games' actors come to rest together" "$g u apart (at most $KNOCKS_REST)"
			else
				warn "$label: both games' actors come to rest together" "restGapLast=${g:-?} u (at most $KNOCKS_REST): each engine threw it its own way; it is placed by its states now"
			fi
		fi
	fi
	# 9. the stand-in placed again
	if [ "$player" = 1 ] && [ "$played" = 1 ]; then
		mid=${side#player:}
		if wait_until "$KNOCKS_WAIT" kn_placed "$w" "$mid"; then
			pass "$label: the $w's stand-in is placed by its states again" "$(pr_gap "$(dc "$w" standins)" "$mid") u from where it is drawn"
		else
			kn_fail_push "$label: the $w's stand-in is placed by its states again" "$(pr_gap "$(dc "$w" standins)" "$mid") u from where it is drawn after $KNOCKS_WAIT s (at most $KNOCKS_PLACED)"
		fi
	fi
	return 0
}

# kn_dist_to <who> <local>: how far that game's player is from that NPC there (u, 2D), "?" when either place is unread
kn_dist_to() {
	local p q; p=$(xyz ' pos=' "$(dc "$1" where)"); q=$(xyz ' at=' "$(dc "$1" "npcs $2")")
	[ -n "$p" ] && [ -n "$q" ] || { echo "?"; return; }
	awk -v a="$p" -v b="$q" 'BEGIN { split(a, x, " "); split(b, y, " "); printf "%d", sqrt((x[1] - y[1]) ^ 2 + (x[2] - y[2]) ^ 2) }'
}
# kn_putback <who> <local>: that NPC's paralysis off (only what the dev channel raised) and out of combat
kn_putback() {
	dc "$1" "knocks paralyze $2 off" >/dev/null
	dc "$1" "console $2.stopcombat" >/dev/null
	say "knocks: put back: the $1's $2 has no paralysis of the rig's and is out of combat"
}

# kn_busy <who> <local>: why that game would refuse a friend's down on that actor as busy (`knocks state` busy=: furniture,
# a pair, a seat, a mount); empty when it would not (none, or not said)
kn_busy() { local b; b=$(field busy "$(dc "$1" "knocks state $2")"); [ -n "$b" ] && [ "$b" != none ] && echo "$b"; return 0; }

# kn_pick_free <mover> <watcher> <foes> <label>: of the foes combat_pick may take (that kind first, the nearest first), the
# first that neither game has busy: a person the watcher's copy shows sitting (KnockRules: a busy actor is refused, as the
# runner's sitting NPC's copy is held in its furniture) is no test of a knock played. combat_pick's choice stands, said,
# when all of that kind are busy. Sets COMBAT_KEY, COMBAT_R, COMBAT_W and COMBAT_KIND as combat_pick does.
kn_pick_free() {
	local m=$1 w=$2 foes=$3 label=$4 k r wl kd bm bw first_key=$COMBAT_KEY first_r=$COMBAT_R first_w=$COMBAT_W first_kind=$COMBAT_KIND
	while read -r k r wl kd; do
		[ -n "$k" ] && [ "$kd" = "$first_kind" ] || continue
		combat_pick "$m" "$k $r $wl $kd" "$label" >/dev/null || continue
		bm=$(kn_busy "$m" "$r"); bw=$(kn_busy "$w" "$wl")
		if [ -z "$bm$bw" ]; then
			[ "$k" = "$first_key" ] || say "$label: $first_key is busy (the $m: $(kn_busy "$m" "$first_r" || true), the $w: $(kn_busy "$w" "$first_w" || true)): $k instead"
			return 0
		fi
	done <<<"$foes"
	COMBAT_KEY=$first_key; COMBAT_R=$first_r; COMBAT_W=$first_w; COMBAT_KIND=$first_kind
	say "$label: every $first_kind near is busy in one game or the other: $first_key (the $m: $(kn_busy "$m" "$first_r" || true), the $w: $(kn_busy "$w" "$first_w" || true))"
	return 0
}

# knocks_npc_way <mover> <watcher> <human|creature>: an NPC of that kind the mover runs, pushed
knocks_npc_way() {
	local m=$1 w=$2 kind=$3 label mid foes
	label="knocks ($1's $3 pushed, $2 watches)"
	section "knocks: a $kind the $m runs pushed down, shown in the $w"
	mid=$(field player "$(dc "$m" 'session status')")
	foes=$(combat_foes "$(npc_rows "$(dc "$m" 'npcs list')")" "$(npc_rows "$(dc "$w" 'npcs list')")" "$mid" "$(pos_of "$m")" "$kind")
	if ! combat_pick "$m" "$foes" "$label" || { [ "$kind" = creature ] && [ "$COMBAT_KIND" != creature ]; }; then
		if [ "$kind" = creature ]; then
			warn "$label: a creature the $m runs, neither essential nor protected, that the $w shows" "none near: a creature's knock is not tried"
		else
			rig_fault state "$label: an NPC the $m runs, neither essential nor protected, that the $w shows (set-up)" "$(dc "$m" npcs | cut -c1-200)"
		fi
		return 0
	fi
	[ "$COMBAT_KIND" = "$kind" ] || say "$label: no $kind: the $COMBAT_KIND $COMBAT_KEY is knocked"
	kn_pick_free "$m" "$w" "$foes" "$label"
	local key=$COMBAT_KEY rl=$COMBAT_R wl=$COMBAT_W
	say "$label: set-up: $key (the $m's $rl, the $w's copy $wl)"
	kn_leg "$m" "$w" "$label" "npc:$key" push "$rl" "$wl" 0 || true
	kn_putback "$m" "$rl"
}

# knocks_player_way <mover> <watcher>: the mover's player pushed
knocks_player_way() {
	local m=$1 w=$2 label="knocks ($1's player pushed, $2 watches)" mid
	section "knocks: the $m's player pushed down, its stand-in in the $w"
	mid=$(field player "$(dc "$m" 'session status')")
	kn_leg "$m" "$w" "$label" "player:$mid" push 00000014 "" 1 || true
	dc "$m" 'console player.stopcombat' >/dev/null
}

# knocks_para_way <mover> <watcher>: a person the mover runs paralysed (when the VM watches it saves meanwhile)
knocks_para_way() {
	local m=$1 w=$2 label="knocks ($1's NPC paralysed, $2 watches)" mid foes
	section "knocks: a person the $m runs paralysed, kept down in the $w"
	mid=$(field player "$(dc "$m" 'session status')")
	foes=$(combat_foes "$(npc_rows "$(dc "$m" 'npcs list')")" "$(npc_rows "$(dc "$w" 'npcs list')")" "$mid" "$(pos_of "$m")" human)
	if ! combat_pick "$m" "$foes" "$label"; then
		rig_fault state "$label: an NPC the $m runs, neither essential nor protected, that the $w shows (set-up)" "$(dc "$m" npcs | cut -c1-200)"
		return 0
	fi
	# A paralysis on a busy actor is refused as a push is (KnockRules::Judge): the last run's paralysed person was the
	# push leg's, sitting in the vm (refused=busy:2), so it takes the same pick of one neither game has busy.
	kn_pick_free "$m" "$w" "$foes" "$label"
	local key=$COMBAT_KEY rl=$COMBAT_R wl=$COMBAT_W
	say "$label: set-up: $key (the $m's $rl, the $w's copy $wl)"
	kn_leg "$m" "$w" "$label" "npc:$key" paralysis "$rl" "$wl" 0 || true
	kn_putback "$m" "$rl"
}

# knocks_ask_way <mover> <watcher>: the mover's copy of a person the watcher runs pushed (a knock the mover's world gave
# it): asked of the watcher, which knocks its NPC, and the mover's copy joins that knock
knocks_ask_way() {
	local m=$1 w=$2 label="knocks ($1's copy of the $2's NPC pushed)" wid foes r
	local ma0 mc0 mj0 mg0 wa0 ws0 applied=0
	section "knocks: the $m's copy of a person the $w runs pushed: asked of the $w"
	wid=$(field player "$(dc "$w" 'session status')")
	foes=$(combat_foes "$(npc_rows "$(dc "$w" 'npcs list')")" "$(npc_rows "$(dc "$m" 'npcs list')")" "$wid" "$(pos_of "$m")" human)
	if ! combat_pick "$w" "$foes" "$label"; then
		warn "$label: a person the $w runs, neither essential nor protected, that the $m shows" "none (the session gave the $w none near here): the ask is not tried; $(dc "$w" npcs | cut -c1-160)"
		return 0
	fi
	local key=$COMBAT_KEY rl=$COMBAT_R cl=$COMBAT_W
	say "$label: set-up: $key (the $w's $rl, the $m's copy $cl)"
	KN_PUSH_SAID=0; kn_watch "$w" "$rl" "$m" "$cl" "$key"
	ma0=$(kn_get "$m" asked); mc0=$(kn_get "$m" copies); mj0=$(kn_get "$m" joined); mg0=$(kn_get "$m" gaveUp)
	wa0=$(kn_get "$w" applied); ws0=$(kn_get "$w" saidDown)
	r=$(dc "$m" "knocks push $cl $KNOCKS_MAGNITUDE")
	if [[ $r != pushed* ]]; then
		rig_fault input "$label: the $m pushes its copy $cl (dev set-up)" "$r"
		return 0
	fi
	say "$label: set-up (dev): the $m's copy $cl pushed: $r"
	# A1. held and asked
	if wait_until "$KNOCKS_WAIT" kn_rose "$m" asked "$ma0"; then
		pass "$label: the $m holds its copy and asks the $w" "copies $mc0 -> $(kn_get "$m" copies), asked $ma0 -> $(kn_get "$m" asked): $(kn_part "$(dc "$m" 'knocks last')" asked | cut -c1-160)"
	else
		kn_fail_push "$label: the $m holds its copy and asks the $w" "copies $mc0 -> $(kn_get "$m" copies), asked $ma0 -> $(kn_get "$m" asked): $(dc "$m" 'knocks list' | cut -c1-200)"
	fi
	# A2. applied
	if wait_until "$KNOCKS_WAIT" kn_rose "$w" applied "$wa0"; then
		applied=1
		pass "$label: the $w knocks its NPC as asked" "applied $wa0 -> $(kn_get "$w" applied)"
	else
		kn_fail_push "$label: the $w knocks its NPC as asked" "applied $wa0 -> $(kn_get "$w" applied) askHeard=$(kn_get "$w" askHeard) askRefused=$(kn_get "$w" askRefused)"
	fi
	if [ "$applied" = 1 ]; then
		# A3. said as its own
		if wait_until "$KNOCKS_WAIT" kn_said "$w" "$ws0" "npc:$key" push; then
			pass "$label: the $w says its NPC down" "saidDown $ws0 -> $(kn_get "$w" saidDown)"
		else
			kn_fail_push "$label: the $w says its NPC down" "saidDown $ws0 -> $(kn_get "$w" saidDown), last: $(dc "$w" 'knocks last' | cut -c1-200)"
		fi
		# A4. joined
		if wait_until "$KNOCKS_WAIT" kn_rose "$m" joined "$mj0"; then
			pass "$label: the $m's held copy joins that down" "joined $mj0 -> $(kn_get "$m" joined)"
		else
			kn_fail_push "$label: the $m's held copy joins that down" "joined $mj0 -> $(kn_get "$m" joined) refused=$(kn_get "$m" refused): $(dc "$m" 'knocks list' | cut -c1-200)"
		fi
	fi
	# A5. let go
	if wait_until "$KNOCKS_HOLD_WAIT" kn_let_go "$m"; then
		if kn_rose "$m" gaveUp "$mg0"; then
			warn "$label: the $m lets its copy go" "still down after the up (gaveUp $mg0 -> $(kn_get "$m" gaveUp))"
		else
			pass "$label: the $m lets its copy go" "heldNow=0: $(dc "$m" 'knocks holds' | cut -c1-160)"
		fi
	else
		kn_fail_push "$label: the $m lets its copy go" "still held after $KNOCKS_HOLD_WAIT s: $(dc "$m" 'knocks list' | cut -c1-240)"
	fi
	dc "$w" "console $rl.stopcombat" >/dev/null
	say "knocks: put back: the $w's $rl out of combat"
}

# knocks_para_ask_way <mover> <watcher>: a paralysis on the mover's copy of a person the watcher runs, two ways.
# The spell: the mover's player casts a paralysis spell at its copy: the copy never takes it (Effects holds it back and
# sends it), the watcher puts it on its NPC as the mover's stand-in's, its NPC goes down by the engine's own paralysis
# and the watcher says it down and up as its own; the mover's copy plays that down and asks nothing.
# The ask: a paralysis this world gave the copy itself (a trap's, a hazard's: the dev channel's `knocks paralyze` stands
# for it) is asked of the watcher, which holds its NPC down by its Paralysis value until the mover says its copy's
# paralysis is over, and says it down and up as its own; the mover's copy joins that down
knocks_para_ask_way() {
	local m=$1 w=$2 label="knocks ($1's player paralyses its copy of the $2's NPC)" wid foes r
	local ma0 mj0 mg0 mu0 mp0 wa0 ws0 wu0 wl0 wp0 we0 es0 eh0 applied=0 took=0 o oid
	section "knocks: the $m's player paralyses its copy of a person the $w runs: the spell sent, a world's paralysis asked"
	wid=$(field player "$(dc "$w" 'session status')")
	foes=$(combat_foes "$(npc_rows "$(dc "$w" 'npcs list')")" "$(npc_rows "$(dc "$m" 'npcs list')")" "$wid" "$(pos_of "$m")" human)
	if ! combat_pick "$w" "$foes" "$label"; then
		warn "$label: a person the $w runs, neither essential nor protected, that the $m shows" "none (the session gave the $w none near here): the paralysis asked is not tried; $(dc "$w" npcs | cut -c1-160)"
		return 0
	fi
	local key=$COMBAT_KEY rl=$COMBAT_R cl=$COMBAT_W
	say "$label: set-up: $key (the $w's $rl, the $m's copy $cl)"
	# -- the spell --
	ma0=$(kn_get "$m" askedParalysis); mp0=$(kn_get "$m" played); mg0=$(kn_get "$m" gaveUp)
	ws0=$(kn_get "$w" saidDown); wu0=$(kn_get "$w" saidUp); we0=$(field applied "$(dc "$w" effects)")
	wp0=$(kn_get "$w" played); kn_watch "$w" "$rl" "$m" "$cl" "$key"
	es0=$(field sent "$(dc "$m" effects)"); eh0=$(field heldBack "$(dc "$m" effects)")
	# from near enough (npccombat.sh's combat_walk_in): gate030n's two casts from 1378 u off reached nothing
	combat_walk_in "$m" "$cl"
	r=$(dc "$m" "console player.cast $KNOCKS_PARA_SPELL $cl instant")
	if [ "$r" != ran ]; then
		rig_fault input "$label: the $m's player casts a paralysis at its copy $cl (the rig's injected attack)" "the console refused: $r"
	else
		# The cast took when the mover's effects sent or held back one more (a copy never takes it itself).
		_kn_cast_took() { [ "$(field sent "$(dc "$m" effects)")" != "$es0" ] || [ "$(field heldBack "$(dc "$m" effects)")" != "$eh0" ]; }
		# One more cast after a short wait before a fault: a cast now and then lands nowhere (150414: both ways, where 142118 passed)
		if ! wait_until "$KNOCKS_WAIT" _kn_cast_took; then
			sleep 2; dc "$m" "console player.cast $KNOCKS_PARA_SPELL $cl instant" >/dev/null
		fi
		if wait_until "$KNOCKS_WAIT" _kn_cast_took; then
			took=1
			say "$label: set-up (console): the $m's player cast $KNOCKS_PARA_SPELL at its copy $cl: its effects $(dc "$m" effects | cut -c1-120)"
		else
			rig_fault input "$label: the $m's paralysis spell reaches its copy $cl (set-up)" "effects sent $es0 -> $(field sent "$(dc "$m" effects)") heldBack $eh0 -> $(field heldBack "$(dc "$m" effects)"); two casts, the player $(kn_dist_to "$m" "$cl") u from it; the spell: $(dc "$m" "forms id $KNOCKS_PARA_SPELL" | cut -c1-160)"
		fi
	fi
	dc "$m" "lookat stop" >/dev/null
	if [ "$took" = 1 ]; then
		# PS1. the watcher puts the mover's effect on its NPC
		if wait_until "$KNOCKS_WAIT" kn_eff_applied "$w" "$we0"; then
			pass "$label: the $w puts the $m's paralysis on its NPC" "effects applied $we0 -> $(field applied "$(dc "$w" effects)")"
		else
			kn_fail "$label: the $w puts the $m's paralysis on its NPC" "effects applied $we0 -> $(field applied "$(dc "$w" effects)"): $(dc "$w" effects | cut -c1-200)"
		fi
		# PS6. down in both games, whoever runs it
		kn_lies "$label: the spell"
		# PS2. said down, a paralysis, as its own, by the game that runs it (then or now)
		if wait_until "$KNOCKS_WAIT" kn_down_said; then
			pass "$label: the $KN_SAYER says its NPC down, paralysed" "saidDown ${KN_SD0[$KN_SAYER]} -> $(kn_get "$KN_SAYER" saidDown)"
		else
			fail "$label: the $w says its NPC down, paralysed" "saidDown $ws0 -> $(kn_get "$w" saidDown), last: $(dc "$w" 'knocks last' | cut -c1-200)"
		fi
		# PS3. the mover's copy plays that down
		o=$m; oid=$mp0; [ "$KN_SAYER" = "$m" ] && { o=$w; oid=$wp0; }
		if wait_until "$KNOCKS_WAIT" kn_played "$o" "$oid" "npc:$key"; then
			pass "$label: the $o's copy plays that down" "played $oid -> $(kn_get "$o" played): $(kn_part "$(dc "$o" 'knocks last')" played | cut -c1-160)"
		else
			kn_fail "$label: the $m's copy plays that down" "played $mp0 -> $(kn_get "$m" played): $(dc "$m" 'knocks list' | cut -c1-200)"
		fi
		# PS4. no ask of the mover's own for it
		if is_num "$ma0" && is_num "$(kn_get "$m" askedParalysis)" && ! kn_rose "$m" askedParalysis "$ma0"; then
			pass "$label: the $m asks nothing of its own for the spell" "askedParalysis $ma0 -> $(kn_get "$m" askedParalysis)"
		else
			fail "$label: the $m asks nothing of its own for the spell" "askedParalysis $ma0 -> $(kn_get "$m" askedParalysis): the copy took the spell itself"
		fi
		# PS5. over: the watcher says its NPC up, and the mover lets its copy go
		sleep "$KNOCKS_PARA_SPELL_S"
		if wait_until "$KNOCKS_PARA_LAST" kn_up_said && wait_until "$KNOCKS_HOLD_WAIT" kn_let_go "$m" && { ! kn_handed || wait_until "$KNOCKS_HOLD_WAIT" kn_let_go "$w"; }; then
			if kn_rose "$m" gaveUp "$mg0"; then
				warn "$label: the spell's paralysis over, the $w says its NPC up and the $m lets its copy go" "still down after the up (gaveUp $mg0 -> $(kn_get "$m" gaveUp))"
			else
				pass "$label: the spell's paralysis over, the $w says its NPC up and the $m lets its copy go" "saidUp $wu0 -> $(kn_get "$w" saidUp)$(kn_handed >/dev/null && echo " (the $m's, its runner now, ${KN_SU0[$m]} -> $(kn_get "$m" saidUp))"), heldNow=0"
			fi
		else
			fail "$label: the spell's paralysis over, the $w says its NPC up and the $m lets its copy go" "saidUp $wu0 -> $(kn_get "$w" saidUp), the $m's: $(dc "$m" 'knocks list' | cut -c1-200)"
		fi
		kn_stands "$label: the spell"
		kn_quiet "$m" "$label"
	fi
	dc "$m" 'console player.stopcombat' >/dev/null; dc "$m" "console $cl.stopcombat" >/dev/null; dc "$w" "console $rl.stopcombat" >/dev/null
	# -- the ask -- of an NPC the watcher runs now: the one the spell was cast at may have become the mover's
	if ! _dm_runs "$w" "$rl"; then
		say "$label: the $w runs $key no more: another person for the ask"
		foes=$(combat_foes "$(npc_rows "$(dc "$w" 'npcs list')")" "$(npc_rows "$(dc "$m" 'npcs list')")" "$wid" "$(pos_of "$m")" human)
		if ! combat_pick "$w" "$foes" "$label"; then
			warn "$label: a person the $w runs, neither essential nor protected, that the $m shows, for the ask" "none any more, $key is the $m's now: the paralysis asked is not tried; $(dc "$w" npcs | cut -c1-160)"
			return 0
		fi
		key=$COMBAT_KEY; rl=$COMBAT_R; cl=$COMBAT_W
	fi
	kn_watch "$w" "$rl" "$m" "$cl" "$key"
	ma0=$(kn_get "$m" askedParalysis); mj0=$(kn_get "$m" joined); mg0=$(kn_get "$m" gaveUp); mu0=$(kn_get "$m" askUpSent)
	wa0=$(kn_get "$w" paraApplied); ws0=$(kn_get "$w" saidDown); wu0=$(kn_get "$w" saidUp); wl0=$(kn_get "$w" askLetUp)
	r=$(dc "$m" "knocks paralyze $cl on")
	if [[ $r != on* ]]; then
		rig_fault input "$label: the $m's dev channel paralyses its copy $cl (a world's paralysis)" "refused: $r"
		dc "$w" "console $rl.stopcombat" >/dev/null
		return 0
	fi
	say "$label: set-up (dev): the $m's copy $cl paralysed by this world: $r"
	# PA1. asked
	if wait_until "$KNOCKS_WAIT" kn_asked_para "$m" "$ma0" "npc:$key"; then
		pass "$label: the $m asks the $w a paralysis" "askedParalysis $ma0 -> $(kn_get "$m" askedParalysis): $(kn_part "$(dc "$m" 'knocks last')" asked | cut -c1-160)"
	else
		kn_fail "$label: the $m asks the $w a paralysis" "askedParalysis $ma0 -> $(kn_get "$m" askedParalysis) copies=$(kn_get "$m" copies): $(dc "$m" 'knocks list' | cut -c1-200)"
	fi
	# PA2. applied
	if wait_until "$KNOCKS_WAIT" kn_rose "$w" paraApplied "$wa0"; then
		applied=1
		pass "$label: the $w paralyses its NPC as asked" "paraApplied $wa0 -> $(kn_get "$w" paraApplied)"
	else
		kn_fail "$label: the $w paralyses its NPC as asked" "paraApplied $wa0 -> $(kn_get "$w" paraApplied) askHeard=$(kn_get "$w" askHeard) askRefused=$(kn_get "$w" askRefused)"
	fi
	if [ "$applied" = 1 ] || kn_handed; then
		kn_lies "$label: the ask"   # PS6
		# PA3. said as its own, by the game that runs it (then or now)
		if wait_until "$KNOCKS_WAIT" kn_down_said; then
			pass "$label: the $KN_SAYER says its NPC down, paralysed as asked" "saidDown ${KN_SD0[$KN_SAYER]} -> $(kn_get "$KN_SAYER" saidDown)"
		else
			fail "$label: the $w says its NPC down, paralysed as asked" "saidDown $ws0 -> $(kn_get "$w" saidDown), last: $(dc "$w" 'knocks last' | cut -c1-200)"
		fi
		# PA4. held down there
		if wait_until "$KNOCKS_WAIT" kn_ask_kept "$w" "$rl"; then
			pass "$label: the $w holds its NPC down while the $m's copy is paralysed" "askKept=1 askKeptNow=$(kn_get "$w" askKeptNow)"
		else
			kn_fail "$label: the $w holds its NPC down while the $m's copy is paralysed" "$(dc "$w" "knocks state $rl" | cut -c1-160): its NPC fights on"
		fi
		# PA5. joined
		if wait_until "$KNOCKS_WAIT" kn_rose "$m" joined "$mj0"; then
			pass "$label: the $m's held copy joins that down" "joined $mj0 -> $(kn_get "$m" joined)"
		else
			kn_fail "$label: the $m's held copy joins that down" "joined $mj0 -> $(kn_get "$m" joined) refused=$(kn_get "$m" refused): $(dc "$m" 'knocks list' | cut -c1-200)"
		fi
	fi
	# PA6. over (the world's paralysis taken back): the ask-up, the NPC let up and said up
	sleep "$KNOCKS_PARA_SPELL_S"
	dc "$m" "knocks paralyze $cl off" >/dev/null
	if [ "$applied" = 1 ]; then
		if wait_until "$KNOCKS_PARA_LAST" kn_para_over "$m" "$mu0" "$w" "$wl0" "$wu0"; then
			pass "$label: the $m says its copy's paralysis is over, the $w lets its NPC up and says it up" "askUpSent $mu0 -> $(kn_get "$m" askUpSent), the $w's askLetUp $wl0 -> $(kn_get "$w" askLetUp) saidUp $wu0 -> $(kn_get "$w" saidUp)"
		else
			kn_fail "$label: the $m says its copy's paralysis is over, the $w lets its NPC up and says it up" "askUpSent $mu0 -> $(kn_get "$m" askUpSent), the $w's askLetUp $wl0 -> $(kn_get "$w" askLetUp) askUpHeard=$(kn_get "$w" askUpHeard) saidUp $wu0 -> $(kn_get "$w" saidUp) after $((KNOCKS_PARA_SPELL_S + KNOCKS_PARA_LAST)) s; the $m's copy: $(dc "$m" "knocks state $cl" | cut -c1-120)"
		fi
		# PA7. no value left
		if [ "$(kn_state "$w" "$rl" askKept)" = 0 ]; then
			pass "$label: the $w's NPC has no Paralysis value of the mod's left" "$(dc "$w" "knocks state $rl" | cut -c1-160)"
		else
			kn_fail "$label: the $w's NPC has no Paralysis value of the mod's left" "$(dc "$w" "knocks state $rl" | cut -c1-160): held down for good (until MAX_DOWN)"
		fi
	fi
	kn_stands "$label: the ask"   # PS6
	# PA8. let go
	if wait_until "$KNOCKS_HOLD_WAIT" kn_let_go "$m"; then
		if kn_rose "$m" gaveUp "$mg0"; then
			warn "$label: the $m lets its copy go" "still down after the up (gaveUp $mg0 -> $(kn_get "$m" gaveUp))"
		else
			pass "$label: the $m lets its copy go" "heldNow=0: $(dc "$m" 'knocks holds' | cut -c1-160)"
		fi
	else
		kn_fail "$label: the $m lets its copy go" "still held after $KNOCKS_HOLD_WAIT s: $(dc "$m" 'knocks list' | cut -c1-240)"
	fi
	# PA9. not taken again
	kn_quiet "$m" "$label"
	dc "$m" 'console player.stopcombat' >/dev/null; dc "$m" "console $cl.stopcombat" >/dev/null; dc "$w" "console $rl.stopcombat" >/dev/null
	say "knocks: put back: the $m's player and copy $cl, the $w's $rl out of combat"
}

# knocks_ways <mover> <watcher>: every leg one way
knocks_ways() {
	leg -p "$1" "$2" knocks_npc_way "$1" "$2" human
	leg knocks_npc_way "$1" "$2" creature
	leg knocks_player_way "$1" "$2"
	leg -p "$1" "$2" knocks_para_way "$1" "$2"
	leg -p "$2" "$1" knocks_ask_way "$1" "$2"
	leg -p "$2" "$1" knocks_para_ask_way "$1" "$2"
}

step_knocks() {
	local g
	for g in host vm; do still $g; done
	knocks_ways vm host
	knocks_ways host vm
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init knockstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# replies in the formats the plugin writes (Knocks' Command)
	K='knocks ours watched=1 saidDown=3 saidUp=2 saidPush=2 saidParalysis=1 launchMax=640 | theirs heard=4 played=2 playedPush=1 playedParalysis=1 inPlace=0 refused=far:1,busy:1 failed=0 joined=1 took=2 keptDown=1 letUp=1 ended=2 noTake=0 gaveUp=0 released=0 died=0 handedOver=0 holdFull=0 upHeard=2 upUnknown=1 restGapLast=35 restGapMax=80 heldNow=0 waiting=0 late=0 dropped=0 | native copies=1 standIns=0 asked=1 | asks askHeard=1 applied=1 askRefused=none | scale perMagnitude=120 learnt=1 ignored=0 speedLast=610 wantedLast=640 | savedBack=1 eventsKept=12'
	L='said actor=npc:0001A67C phase=up kind=push at=(100,200,0) speed=0 | played actor=player:2 phase=down kind=push at=(5,6,7) speed=640 on FF000AAA | asked none'
	t "get: ours" "$(field saidDown "$K")" 3
	t "get: theirs, not its kinds" "$(field played "$K")" 2
	t "get: native" "$(field copies "$K")" 1
	t "get: asks, not heard" "$(field applied "$K")" 1
	t "get: the rest gap" "$(field restGapLast "$K")" 35
	t "part: said" "$(kn_part "$L" said | cut -d' ' -f1,2,3)" "actor=npc:0001A67C phase=up kind=push"
	t "part: played" "$(kn_part "$L" played | cut -d' ' -f1)" "actor=player:2"
	t "part: none" "$(kn_part "$L" asked)" ""
	t "names: that actor and kind, its up too" "$(kn_names "$(kn_part "$L" said)" npc:0001A67C push && echo yes)" yes
	t "names: another kind" "$(kn_names "$(kn_part "$L" said)" npc:0001A67C paralysis || echo no)" no
	t "names: another actor" "$(kn_names "$(kn_part "$L" said)" npc:0001A67 push || echo no)" no
	t "names: a spawn" "$(kn_names "actor=npc:FF000801@1 phase=down kind=push at=(0,0,0) speed=5" npc:FF000801@1 push && echo yes)" yes
	t "names actor" "$(kn_names_actor "$(kn_part "$L" played)" player:2 && echo yes)" yes
	t "names actor: not a prefix" "$(kn_names_actor "actor=player:21 phase=down" player:2 || echo no)" no
	t "rested: near" "$(kn_rested 35 && echo yes)" yes
	t "rested: far" "$(kn_rested 900 || echo no)" no
	t "rested: none" "$(kn_rested none || echo no)" no

	# The VM runs a person (0001A67C, nearest) and a creature (0001A6A0), the host shows their copies; the host runs a
	# person (0001B111) the VM shows as a copy. The VM's player is player 2, the host's player 1. A dev knock plays all of
	# it at once (sleep and the waits are instant): said, played, taken, up, let go; a paralysis holds until it is off.
	# FK_MODE: ok; nosay (no down said: a FAIL each leg but the ask); noplay (the watcher plays nothing: a FAIL each leg, no
	# took, kept, let-go, rest or placed read); busy (the watcher refuses each down as busy: the rig's each leg); busynow (each NPC
	# busy just before its knock: the rig's); notake (played, never down: a FAIL each leg); saidback (the watcher said
	# one: a FAIL each leg); noevents (no event kept: a WARN each leg); noup (never up: up and let go FAIL each leg, the
	# stand-in not placed); far (rest far apart: a WARN each push leg); gaveup (held to the end: a WARN each leg);
	# unplaced (the stand-in left where it fell: a FAIL); nokeep (the paralysed copy not kept down: a FAIL); noask (the
	# copy's knock not asked: A1 and A2 FAIL); noapply (asked, not applied: a FAIL); nojoin (applied, the mover's copy
	# not joined: a FAIL); refused (every dev knock refused: the rig's, each leg); nopick (no NPCs: the person's and the
	# paralysis's the rig's, the creature's and the asks' WARNs); nocreature (none: a WARN); nosaveback (the VM saved
	# with the value: a FAIL); nospell (the paralysis spell reaches nothing: the rig's); noeff (the spell never put on the
	# runner's NPC: PS1, PS2, PS3 and PS5 FAIL); selfask (the copy took the spell and asked: PS4 FAILs); noaskup (the copy's paralysis
	# never said over: PA6 and PA7 FAIL); regrab (held to the end, then taken again as the game's own knock: a WARN and a
	# FAIL each leg given up). The paralysis on a copy: noup fails PS5 and its quiet; the ask (PA): noask fails PA1 and PA2, noapply PA2, nojoin PA5, gaveup warns
	# PA8, refused and nopick as the ask. FK_LEGS: the legs run (default: every leg, the VM the mover).
	fake_kn() {
		FK=$d/fk.$SRANDOM$SRANDOM; mkdir -p "$FK"; FK_MODE=$1
		local g f
		for g in vm host; do
			for f in saidDown saidUp eventsKept played took noTake upHeard gaveUp ended keptDown letUp savedBack asked copies joined applied heldNow held kept paraon \
				askedParalysis askUpSent paraApplied askLetUp askKept busy effHeld effSent effApplied lies; do echo 0 > "$FK/$g.$f"; done
			echo 40 > "$FK/$g.restGapLast"; echo 0.0 > "$FK/$g.paralysis"; echo none > "$FK/$g.lsaid"; echo none > "$FK/$g.lplayed"; echo none > "$FK/$g.lasked"
		done
		echo 0 > "$FK/gap"; echo 0 > "$FK/saved"; echo none > "$FK/paraover"; echo none > "$FK/swapped"
		# The waits the step sleeps out: the spell's paralysis ends (the ask-up), and the quiet watch after a let-go (a
		# hold taken again, regrab).
		sleep() {
			case "${1:-}" in
				"$KNOCKS_PARA_SPELL_S") fk_para_over eff ;;
				"$KNOCKS_QUIET_WAIT") [ "$FK_MODE" = regrab ] && { fk_inc vm.asked; fk_inc host.asked; } ;;
			esac
			return 0
		}
		fk_para_spell() {  # $1 mover, $2 its copy's local: the cast held back there, put on the runner's NPC, said, played
			local m=$1 w; w=$(fk_other "$1")
			[ "$FK_MODE" = nospell ] && return 0
			fk_inc "$m.effHeld"
			[ "$FK_MODE" = selfask ] && fk_inc "$m.askedParalysis"
			[ "$FK_MODE" = noeff ] && return 0
			fk_inc "$w.effApplied"
			case $FK_MODE in handed*) fk_swap "$m" "$2"; fk_set paraover "eff $m"; return 0 ;; esac
			fk_set "$m.lies" 1; fk_set "$w.lies" 1
			fk_inc "$w.saidDown"; fk_set "$w.lsaid" "actor=npc:$2 phase=down kind=paralysis at=(150,200,0) speed=0"
			fk_inc "$m.played"; fk_set "$m.lplayed" "actor=npc:$2 phase=down kind=paralysis at=(150,200,0) speed=0 on $2"; fk_set "$m.heldNow" 1
			fk_set paraover "eff $m"
			return 0
		}
		# fk_swap <mover> <local>: the session gives the NPC to the mover's game: that one says it down, the other plays it on
		# its copy now. handedmute: no game says it; handedup: it never gets up; handedstand: it never lies in the other
		fk_swap() {
			local w; w=$(fk_other "$1"); fk_set swapped "$2"
			fk_set "$1.lies" 1; [ "$FK_MODE" = handedstand ] || fk_set "$w.lies" 1
			fk_set "$1.heldNow" 0; [ "$FK_MODE" = handedmute ] && return 0
			fk_inc "$1.saidDown"; fk_set "$1.lsaid" "actor=npc:$2 phase=down kind=paralysis at=(150,200,0) speed=0"
			fk_inc "$w.played"; fk_set "$w.lplayed" "actor=npc:$2 phase=down kind=paralysis at=(150,200,0) speed=0 on $2"; fk_set "$w.heldNow" 1
		}
		fk_para_ask() {  # $1 mover, $2 its copy's local: the world's paralysis there, asked, applied, said, kept there, joined
			local m=$1 w; w=$(fk_other "$1")
			fk_set "$m.paralysis" 1.0; fk_inc "$m.copies"; fk_set "$m.heldNow" 1; fk_set "$m.lies" 1
			[ "$FK_MODE" = noask ] && { fk_set "$m.heldNow" 0; return 0; }
			fk_inc "$m.asked"; fk_inc "$m.askedParalysis"; fk_set "$m.lasked" "actor=npc:$2 phase=ask kind=paralysis at=(150,200,0) speed=0"
			[ "$FK_MODE" = noapply ] && { fk_set "$m.heldNow" 0; return 0; }
			[ "$FK_MODE" = askhanded ] && { fk_swap "$m" "$2"; fk_set paraover "ask $m"; return 0; }
			fk_set "$w.lies" 1
			fk_inc "$w.paraApplied"; fk_inc "$w.saidDown"; fk_set "$w.lsaid" "actor=npc:$2 phase=down kind=paralysis at=(150,200,0) speed=0"; fk_set "$w.askKept" 1
			[ "$FK_MODE" = nojoin ] || fk_inc "$m.joined"
			fk_set paraover "ask $m"
			return 0
		}
		fk_para_over() {  # $1 eff|ask: the spell's paralysis over (the runner's NPC said up, the copy let go), or the copy's
			# world paralysis taken back (its ask-up, the runner's NPC let up and said up)
			local m w p; p=$(fk_get paraover); [ "${p%% *}" = "$1" ] || return 0
			m=${p#* }; fk_set paraover none; w=$(fk_other "$m")
			if [ "$(fk_get swapped)" != none ] && { [ "$1" = eff ] || [ "$FK_MODE" = askhanded ]; }; then
				fk_inc "$m.saidUp"; fk_set "$w.heldNow" 0; fk_set "$m.paralysis" 0.0; fk_set "$w.lies" 0; [ "$FK_MODE" = handedup ] || fk_set "$m.lies" 0
				return 0
			fi
			if [ "$1" = eff ]; then
				[ "$FK_MODE" = noup ] && return 0
				fk_set "$m.lies" 0; fk_set "$w.lies" 0
				fk_inc "$w.saidUp"; fk_set "$m.heldNow" 0
			else
				[ "$FK_MODE" = noaskup ] && return 0
				fk_set "$m.lies" 0; fk_set "$w.lies" 0
				fk_set "$m.paralysis" 0.0; fk_inc "$m.askUpSent"; fk_inc "$w.askLetUp"; fk_set "$w.askKept" 0; fk_inc "$w.saidUp"; fk_set "$m.heldNow" 0
			fi
			{ [ "$FK_MODE" = gaveup ] || [ "$FK_MODE" = regrab ]; } && fk_inc "$m.gaveUp"
			return 0
		}
		fk_inc() { echo $(( $(<"$FK/$1") + ${2:-1} )) > "$FK/$1"; }
		fk_set() { echo "$2" > "$FK/$1"; }
		fk_get() { local v; IFS= read -r v < "$FK/$1"; echo "$v"; }
		# fk_load <game>: all its values into FV at once. A reply shows some 25 of them, and is asked for thousands of times: a
		# $( ) for each (a process of its own) was most of the five minutes this selftest took.
		declare -gA FV=()
		fk_load() { local f; for f in "$FK/$1".*; do IFS= read -r "FV[${f##*.}]" < "$f"; done; }
		fk_other() { [ "$1" = vm ] && echo host || echo vm; }
		fk_copy() {  # $1 game, $2 local: a copy there
			if [ "$(fk_get swapped)" = "$2" ]; then case "$1 $2" in "host 0001B111"|"vm 0001A67C"|"vm 0001A6A0") return 0 ;; esac; return 1; fi
			case "$1 $2" in "vm 0001B111"|"host 0001A67C"|"host 0001A6A0") return 0 ;; esac; return 1
		}
		fk_side() { [ "$2" = 00000014 ] && { [ "$1" = vm ] && echo player:2 || echo player:1; } || echo "npc:$2"; }
		fk_down() {  # $1 mover, $2 local, $3 kind: the mover's knock said and played
			local m=$1 w; w=$(fk_other "$1"); local s; s=$(fk_side "$m" "$2")
			[ "$FK_MODE" = handpush ] && { fk_set swapped "$2"; return 0; }   # given to the other game as it is pushed
			[ "$FK_MODE" = nosay ] || { fk_inc "$m.saidDown"; fk_set "$m.lsaid" "actor=$s phase=down kind=$3 at=(100,200,0) speed=500"; }
			[ "$FK_MODE" = noevents ] || fk_inc "$m.eventsKept" 3
			[ "$FK_MODE" = saidback ] && fk_inc "$w.saidDown"
			[ "$FK_MODE" = noplay ] && return 0
			[ "$FK_MODE" = busy ] && { fk_inc "$w.busy"; return 0; }
			fk_inc "$w.played"; fk_set "$w.lplayed" "actor=$s phase=down kind=$3 at=(100,200,0) speed=500 on FF000AAA"
			if [ "$FK_MODE" = notake ]; then fk_inc "$w.noTake"; else fk_inc "$w.took"; fi
			fk_set "$w.heldNow" 1; fk_set "$w.held" 1
			[ "$FK_MODE" = far ] && fk_set "$w.restGapLast" 600
			[ "$s" = player:2 ] && fk_set gap 400
			return 0
		}
		fk_up() {  # $1 mover, $2 local, $3 kind: the mover's actor up
			local m=$1 w; w=$(fk_other "$1"); local s; s=$(fk_side "$m" "$2")
			case "$FK_MODE" in noup|handpush) return 0 ;; esac
			fk_inc "$m.saidUp"; fk_set "$m.lsaid" "actor=$s phase=up kind=$3 at=(110,200,0) speed=0"
			case "$FK_MODE" in noplay|busy) return 0 ;; esac
			fk_inc "$w.upHeard"
			[ "$(fk_get "$w.kept")" = 1 ] && fk_inc "$w.letUp"
			fk_set "$w.kept" 0; fk_set "$w.paralysis" 0.0
			fk_set "$w.heldNow" 0; fk_set "$w.held" 0; fk_inc "$w.ended"
			{ [ "$FK_MODE" = gaveup ] || [ "$FK_MODE" = regrab ]; } && fk_inc "$w.gaveUp"
			[ "$FK_MODE" = unplaced ] || fk_set gap 0
			return 0
		}
		fk_ask() {  # $1 mover, $2 its copy's local: held, asked, applied, said, joined, let go
			local m=$1 w; w=$(fk_other "$1")
			fk_inc "$m.copies"
			[ "$FK_MODE" = noask ] && return 0
			fk_inc "$m.asked"; fk_set "$m.lasked" "actor=npc:$2 phase=ask kind=push at=(150,200,0) speed=500"
			[ "$FK_MODE" = noapply ] && return 0
			fk_inc "$w.applied"; fk_inc "$w.saidDown"; fk_set "$w.lsaid" "actor=npc:$2 phase=down kind=push at=(150,200,0) speed=480"
			[ "$FK_MODE" = nojoin ] || fk_inc "$m.joined"
			return 0
		}
		fk_report() {
			local g=$1; fk_load "$g"
			echo "knocks ours watched=1 saidDown=${FV[saidDown]} saidUp=${FV[saidUp]} saidPush=0 saidParalysis=0 launchMax=500 | theirs heard=1 played=${FV[played]} playedPush=0 playedParalysis=0 inPlace=0 refused=$(case "$FK_MODE" in noplay) echo far:1 ;; busy) echo "already:1,busy:${FV[busy]}" ;; *) echo none ;; esac) failed=0 joined=${FV[joined]} took=${FV[took]} keptDown=${FV[keptDown]} letUp=${FV[letUp]} ended=${FV[ended]} noTake=${FV[noTake]} gaveUp=${FV[gaveUp]} released=0 died=0 handedOver=0 holdFull=0 upHeard=${FV[upHeard]} upUnknown=0 restGapLast=${FV[restGapLast]} restGapMax=600 heldNow=${FV[heldNow]} waiting=0 late=0 dropped=0 | native copies=${FV[copies]} standIns=0 asked=${FV[asked]} askedParalysis=${FV[askedParalysis]} askUpSent=${FV[askUpSent]} quiet=0 quietLetGo=0 quietSkipped=0 | asks askHeard=1 applied=${FV[applied]} askRefused=$([ "$FK_MODE" = noapply ] && echo busy:1 || echo none) paraApplied=${FV[paraApplied]} paraMore=0 askUpHeard=1 askLetUp=${FV[askLetUp]} askGaveUp=0 askLeft=0 askByCall=0 askKeptNow=${FV[askKept]} | scale perMagnitude=120 learnt=0 ignored=0 speedLast=none wantedLast=none | savedBack=${FV[savedBack]} eventsKept=${FV[eventsKept]}"
		}
		fk_one() {  # $1 game, $2 the NPC
			local role kind=human
			fk_copy "$1" "$2" && role=copy || role=run
			[ "$2" = 0001A6A0 ] && kind=creature
			echo "npcs $2 | $2 local=$2 owner=2 role=$role kind=$kind at=(100,200,0) dead=0 child=0 weapon=0 combat=0 hp=1.000 sessionDead=0 killer=0 confidence=1 aggression=0 health=200 max=200 essential=0 protected=0"
		}
		dc() {
			local g=$1; set -- $2
			case "$g $*" in
				"vm session status") echo "role=client connection=up welcomed=1 player=2" ;;
				"host session status") echo "role=host connection=up welcomed=1 player=1" ;;
				"vm where"|"host where") echo "cell=0000A1B2 world=0000003C pos=(100,200,0) modal=0" ;;
				"vm effects"|"host effects") echo "active=0 ours: heldBack=$(fk_get "$g.effHeld") both=0 sent=$(fk_get "$g.effSent") | theirs: heard=0 applied=$(fk_get "$g.effApplied")" ;;
				"vm npcs list")
					case "$([ "$(fk_get swapped)" = none ] && echo "$FK_MODE" || echo swapped)" in
						swapped) echo 'npcs=2 | 0001A67C local=0001A67C owner=1 role=copy kind=human at=(100,200,0) dead=0 child=0 runner=1 mode=mirror | 0001A6A0 local=0001A6A0 owner=2 role=run kind=creature at=(300,200,0) dead=0 child=0' ;;
						nopick) echo "npcs=0" ;;
						nocreature) echo 'npcs=2 | 0001A67C local=0001A67C owner=2 role=run kind=human at=(100,200,0) dead=0 child=0 | 0001B111 local=0001B111 owner=1 role=copy kind=human at=(151,200,0) dead=0 child=0 runner=1 mode=mirror' ;;
						*) echo 'npcs=3 | 0001A67C local=0001A67C owner=2 role=run kind=human at=(100,200,0) dead=0 child=0 | 0001A6A0 local=0001A6A0 owner=2 role=run kind=creature at=(300,200,0) dead=0 child=0 | 0001B111 local=0001B111 owner=1 role=copy kind=human at=(151,200,0) dead=0 child=0 runner=1 mode=mirror' ;;
					esac ;;
				"host npcs list")
					case "$([ "$(fk_get swapped)" = none ] && echo "$FK_MODE" || echo swapped)" in
						swapped) echo 'npcs=2 | 0001A67C local=0001A67C owner=1 role=run kind=human at=(100,200,0) dead=0 child=0 | 0001A6A0 local=0001A6A0 owner=2 role=copy kind=creature at=(301,200,0) dead=0 child=0 runner=2 mode=mirror' ;;
						nopick) echo "npcs=0" ;;
						*) echo 'npcs=3 | 0001A67C local=0001A67C owner=2 role=copy kind=human at=(101,200,0) dead=0 child=0 runner=2 mode=mirror | 0001A6A0 local=0001A6A0 owner=2 role=copy kind=creature at=(301,200,0) dead=0 child=0 runner=2 mode=mirror | 0001B111 local=0001B111 owner=1 role=run kind=human at=(150,200,0) dead=0 child=0' ;;
					esac ;;
				"vm npcs 0001"*|"host npcs 0001"*) fk_one "$g" "$2" ;;
				"vm npcs"|"host npcs") echo "npcs run=2 copies=1" ;;
				"vm ping"|"host ping") echo pong ;;
				"vm actions"|"host actions") echo "actions hooked=1 hp=5100.0/5100.0" ;;  # shield_off reads its health
				*" knocks push "*)
					[ "$FK_MODE" = refused ] && { echo "refused: the actor has no process"; return; }
					if fk_copy "$g" "$3"; then fk_ask "$g" "$3"; else fk_down "$g" "$3" push; fk_up "$g" "$3" push; fi
					echo "pushed id=$3 magnitude=$4.0 from=(0,0,0)" ;;
				*" knocks paralyze "*" on")
					[ "$FK_MODE" = refused ] && { echo "refused: the actor is dead or not loaded"; return; }
					if fk_copy "$g" "$3"; then fk_para_ask "$g" "$3"; echo "on id=$3 paralysis=1.0 knock=3"; return; fi
					fk_down "$g" "$3" paralysis; fk_set "$g.paraon" 1
					local w; w=$(fk_other "$g")
					if [ "$FK_MODE" != noplay ] && [ "$FK_MODE" != nokeep ] && [ "$FK_MODE" != busy ]; then fk_inc "$w.keptDown"; fk_set "$w.kept" 1; fk_set "$w.paralysis" 1.0; fi
					echo "on id=$3 paralysis=1.0 knock=3" ;;
				*" knocks paralyze "*" off")
					if fk_copy "$g" "$3" || [ "$(fk_get swapped)" = "$3" ]; then fk_para_over ask; echo "off id=$3 raised=1 paralysis=0.0"; return; fi
					if [ "$(fk_get "$g.paraon")" = 1 ]; then fk_set "$g.paraon" 0; fk_up "$g" "$3" paralysis; fi
					echo "off id=$3 raised=1 paralysis=0.0" ;;
				*" knocks state "*) fk_load "$g"; echo "state id=$3 knock=0 phase=$([ "${FV[lies]}" = 1 ] && echo down || echo standing) resting=0 paralysis=${FV[paralysis]} dead=0 held=${FV[held]} kept=${FV[kept]} askKept=${FV[askKept]} quiet=0 askUpOwed=0 busy=$([ "$FK_MODE" = busynow ] && echo furniture || echo none) at=(0,0,0)" ;;
				*" knocks last") fk_load "$g"; echo "said ${FV[lsaid]} | played ${FV[lplayed]} | asked ${FV[lasked]}" ;;
				*" knocks list") echo "held=$(fk_get "$g.heldNow")" ;;
				*" knocks holds") echo "holds none" ;;
				*" knocks") fk_report "$g" ;;
				"host standins") echo "standins n=1 | player 2 standin=FF000AAA placed=1 dressed=1 at=(100,200,0) heading=1.500 target=($((100 + $(fk_get gap))),200,0) speed=0" ;;
				"vm standins") echo "standins n=1 | player 1 standin=FF000BBB placed=1 dressed=1 at=(100,200,0) heading=1.500 target=($((100 + $(fk_get gap))),200,0) speed=0" ;;
				"vm console save "*) fk_set saved 1; [ "$FK_MODE" = nosaveback ] || fk_inc vm.savedBack; echo ran ;;
				*" console player.cast $KNOCKS_PARA_SPELL "*)
					[ "$FK_MODE" = refused ] && { echo "refused"; return; }
					fk_para_spell "$g" "$4"; echo ran ;;
				*" console "*) echo ran ;;
				*) echo ok ;;
			esac
		}
		log_since_mark() { [ "$(<"$FK/saved")" = 1 ] && echo "Save: saving \"$SAVE_NAME\""; return 0; }
		( A_OUT=$d/fk$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init fk >/dev/null
			eval "${FK_LEGS:-knocks_ways vm host}" >/dev/null 2>&1
			cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' | sed 's/ $//' )
	}
	# vm the mover: the person's push (said, played, took, not back, kept here, up, let go, rest: 8), the creature's
	# (8), the player's (8 and placed: 9), the paralysis (said, played, took, not back, kept here, kept down, up, let go,
	# no value left: 9), the ask (asked, applied, said, joined, let go: 5), the paralysis on a copy (the spell: applied there,
	# said, played, no ask, over, not taken again: 6; the ask: asked, applied, said, held there, joined, over, no value left,
	# let go, not taken again: 9)
	t "ways: all of it" "$(fake_kn ok)" "PASS:58"
	t "ways: no down said fails, each leg but the asks" "$(fake_kn nosay)" "FAIL:4 PASS:54"
	t "ways: nothing played fails, nothing after it read" "$(fake_kn noplay)" "FAIL:4 PASS:40"
	t "ways: a down refused as busy (the actor went busy since it was picked) is the rig's, each leg" "$(fake_kn busy)" "PASS:40 RIG:4"
	t "ways: an actor busy just before its knock is the rig's, each NPC leg" "$(fake_kn busynow)" "PASS:33 RIG:3"
	t "ways: played and never down fails" "$(fake_kn notake)" "FAIL:4 PASS:54"
	t "ways: a knock said back fails" "$(fake_kn saidback)" "FAIL:4 PASS:54"
	t "ways: no event kept is a WARN" "$(fake_kn noevents)" "PASS:54 WARN:4"
	t "ways: never up fails the up and the let-go, and the stand-in unplaced (the spell's paralysis never over: its up and the quiet)" "$(fake_kn noup)" "FAIL:12 PASS:42"
	t "ways: resting far apart is a WARN" "$(fake_kn far)" "PASS:55 WARN:3"
	t "ways: held to the end is a WARN, and nothing is taken again after" "$(fake_kn gaveup)" "PASS:56 WARN:6"
	t "ways: a hold given up and then taken again as the game's own knock fails, each leg" "$(fake_kn regrab)" "FAIL:6 PASS:50 WARN:6"
	t "ways: a stand-in left where it fell fails" "$(fake_kn unplaced)" "FAIL:1 PASS:57"
	t "ways: a paralysed copy not kept down fails" "$(fake_kn nokeep)" "FAIL:1 PASS:57"
	t "ways: a copy's knock not asked fails, and not applied, the push and the paralysis" "$(fake_kn noask)" "FAIL:4 PASS:45"
	t "ways: an ask not applied fails, the push and the paralysis" "$(fake_kn noapply)" "FAIL:2 PASS:47"
	t "ways: the mover's copy not joined fails, the push and the paralysis" "$(fake_kn nojoin)" "FAIL:2 PASS:56"
	t "ways: the copy's paralysis never said over: the runner's NPC held, the copy held" "$(fake_kn noaskup)" "FAIL:5 PASS:53"
	t "ways: a paralysis spell that reaches nothing is the rig's, the ask still tried" "$(fake_kn nospell)" "PASS:50 RIG:1"
	t "ways: refused knocks and casts are the rig's" "$(fake_kn refused)" "RIG:7"
	t "ways: no NPC: the person and the paralysis the rig's, the creature and the asks WARNs" "$(fake_kn nopick)" "PASS:9 RIG:2 WARN:3"
	t "ways: no creature is a WARN" "$(fake_kn nocreature)" "PASS:50 WARN:1"
	# the host the mover (its player paralyses its copy of the VM's person)
	t "para asked, the host the mover: all of it" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn ok)" "PASS:19"
	# The spell's NPC becomes the mover's as the cast lands: that game says it down and up, the watcher's copy plays it; the
	# ask goes to another the watcher runs. All of it passes, and what is truly wrong still fails.
	t "para: the runner changes with the cast: judged by the new roles, all of it" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn handed)" "PASS:20"
	t "para: the runner changes, and no game says it down" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn handedmute)" "FAIL:1 PASS:18 RIG:1"
	t "para: the runner changes, and it never lies down in the other game" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn handedstand)" "FAIL:1 PASS:18"
	t "para: the runner changes, and it never gets up in its game" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn handedup)" "FAIL:2 PASS:18"
	t "push: the runner changes meanwhile: outside of a leg each check is the rig's, never the mod's" "$(FK_LEGS='knocks_npc_way vm host human' fake_kn handpush)" "PASS:2 RIG:3 WARN:1"
	t "para: the runner changes as the ask comes" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn askhanded)" "PASS:15 RIG:3"
	t "para on a copy: the spell never put on the runner's NPC fails it, said, played and its up" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn noeff)" "FAIL:5 PASS:13"
	t "para on a copy: the copy took the spell itself and asked fails" "$(FK_LEGS='knocks_para_ask_way host vm' fake_kn selfask)" "FAIL:1 PASS:18"
	# the host the mover, the VM watching a paralysis: 9 and the save (lives, log, savedBack, kept again: 4)
	t "para, the VM watching: all of it, and its save" "$(FK_LEGS='knocks_para_way host vm' fake_kn ok)" "PASS:13"
	t "para, the VM watching: its value saved fails" "$(FK_LEGS='knocks_para_way host vm' fake_kn nosaveback)" "FAIL:1 PASS:12"
	t "player, the VM watching: all of it" "$(FK_LEGS='knocks_player_way host vm' fake_kn ok)" "PASS:9"

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "knocks is a step" "$(case " $STEPS " in *" knocks "*) echo yes ;; esac)" yes
	t "knocks comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' knocks')" 1
	t "knocks needs a session" "$(case " $SESSION_STEPS " in *" knocks "*) echo yes ;; esac)" yes
	t "knocks runs by default" "$(case " $OPTIN_STEPS " in *" knocks "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "knocks.sh selftest: all ok" || echo "knocks.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
