#!/bin/bash
# steps/downed.sh: the rig step `downed` (docs/DESIGN.md "Downed and helped up"), sourced by steps.sh. A player brought to
# no health in a session goes down, not dead (the mod's essential flag, src/game/Downed.h); their friend sees them down
# (the stand-in kneels), walks up and helps them up; both games agree they are up; and, with nobody near, the bleed-out
# runs out as designed: a death, and the game loads its last save. Not run in a game yet.
#
#   step_downed     the step
#   bash tools/rig/steps/downed.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# The bring-down is the game's own damage: the downed player's console damages its health by what it has and
# DOWNED_OVER more (`player.damageav health <n>`), never `setav health 0`. Papyrus' Actor.DamageActorValue (+9FFF30)
# takes Health through the actor's health-damage call (Actor vtable slot 0x104, +6CC3D0, the player's the same), which
# checks for a bleed-out (+6CEF50) before it kills; how the engine then takes an essential player into its bleed-out was
# not mapped all the way, so the step judges what the game shows (Downed's phase and the life state), not the path.
#
# Legs, after knocks (both players near each other):
#   1. The VM's player down, the host's helps it up (downed_help_way vm host).
#   2. The host's player down, the VM's helps it up (downed_help_way host vm): only when leg 1's down held (down, not
#      dead). The host's game never loads: the watch of the host's `downed` (steps.sh down_watch) is paused for this leg
#      alone (down_pause, never past DOWN_PAUSE_MARGIN s before the bleed-out ends; down_resume after), and the step
#      closes the host's game itself and stops the run when its player is not up by DOWNED_HOST_MOST s after the down,
#      or reads dying or dead (a death would load a save).
#   3. The VM's player down with nobody near (downed_bleed_way): only when leg 1's down held. The VM saves first
#      ($SAVE_NAME, the rig's own; never the host), and the death the bleed-out ends in loads it: the final step counts
#      that one death as meant (steps.sh deaths_expected_add), and no other.
#   Set-up (each said in the run): both players up and alive; the mover's player held by the mod's flag with a friend
#   in session (`downed` oursOn=1 essential=1 noRecovery=0; not so is a FAIL, and the mover is not damaged: the damage
#   would kill it); the watcher's game says the mover up; the two at least DOWNED_APART apart (DOWNED_FAR for leg 3:
#   beyond the help's reach, DownRules' HELP_RANGE 300 u), the watcher walking away with its pad if not.
#   Each help leg:
#   D1. The mover's game says its player down: within DOWNED_WAIT, `downed` phase=down said=waiting and downs= up. Dead
#       instead (lifeState 1 dying or 2 dead, or at no health and not down) is a FAIL; the damage taking nothing (its
#       health still above 0) is a rig fault.
#   D2. The life state is the engine's bleed-out (lifeState 8, or 7 essential down). Not is a FAIL.
#   D3. Its time: secondsLeft between DOWNED_LEFT_LEAST and DownRules' BLEED_OUT (45). Not is a FAIL.
#   D4. Its log says it: "Downed: our player is down". Not is a FAIL.
#   W1. The watcher sees it down: within DOWNED_KNEEL_WAIT its `downed` friend part for the mover says said=waiting
#       kneeling=1. Not is a FAIL.
#   W2. The stand-in kneels: kneels= up, kneelsTurnedAway= (and the friend's kneelTurnedAway=) unchanged. The kneel is
#       asked again after a refusal, and kneeling=1 says it was taken: turned away first is a WARN when W1 passed, else a FAIL.
#   W3. The stand-in's graph is in its bleed-out (`graph <player> active` names a node with "bleed"). Not is a WARN
#       (the node names were not read in a game yet).
#   H0. The watcher walks up to its stand-in of the mover with its pad (walkto), within DOWNED_NEAR (a rig fault when
#       it cannot).
#   H1. The watcher helps: within DOWNED_HELP_WAIT its helpsSent= rose (and the friend part's), its log says "our
#       player helps player <id> up". Not is a FAIL.
#   H2. The mover heard it: helpsIn= and helped= up, its log "player <id> helped our player up". Not is a FAIL.
#   H3. The mover is up: within DOWNED_UP_WAIT (DownRules' GET_UP_MAX 20 s and more) phase=up said=up lifeState=0 and
#       gotUp= up; neverUp= unchanged. Not is a FAIL. Stood up by hand (standUps= up: the engine's own get-up did not
#       come) is a WARN.
#   H4. Its health back: at least DOWNED_HEALTH_UP of its most (DownRules' HEALTH_ON_UP 0.3). Less is a FAIL.
#   H5. Its flags after: oursOn=1 essential=1 noRecovery=0 (the next down held too). Not is a FAIL.
#   H6. The watcher sees it up: within DOWNED_KNEEL_WAIT its friend part says said=up kneeling=0. Not is a FAIL.
#   H7. Its pad moves it again: a walk of DOWNED_MOVE u away (then across) moves it at least half that. Not is a FAIL.
#   H9. Its camera settles: DOWNED_CAMERA_WAIT s after H7, the log's "the camera stayed in its bleedout view" said 0 or
#       1 time for this down, cameraFixes= up by 0 or 1 and camerasStuck=0. More is a FAIL (the warning came every 2 s
#       when the end the mod asked for was one the engine ignores in the bleedout view).
#   H8. Put back: its health restored (restoreav), and oursOn, essential, noRecovery and lifeState as before the leg.
#       Not is a FAIL.
#   The bleed-out leg (the VM):
#   B0. The VM saves first ($SAVE_NAME): it lives, its log says so. Not is a rig fault, and the VM is not downed.
#   D1-D4, W1 as above.
#   B1. Its time runs down: after DOWNED_BLEED_HALF s it is still down, secondsLeft lower. Not is a FAIL.
#   B2. Nobody helps from afar: the host's friend part approaches= and helpsSent= unchanged. Not is a FAIL.
#   B3. The time runs out: within DOWNED_BLEED_WAIT its log says "Downed: no help came: our player dies". Not is a FAIL
#       (and the host walks up and helps it, to put it back).
#   B4. The death loads its save: its log says it is about to load because its player is dead. Not is a FAIL.
#   B4b. It is a save of its own character, the one it made at B0: the load names $SAVE_NAME and the mod's judge of the
#       game's reload (src/game/SaveGuard.h) said "this character's" or "is loaded instead". Not is a FAIL.
#   B5. Back: within DOWNED_LOAD_WAIT the VM is in the world, still welcomed in the session, up (phase=up lifeState=0)
#       and held again (oursOn=1 essential=1). Not is a FAIL.
#   B6. The host sees it up (said=up kneeling=0), and never loaded (no "Load: about to load" in its log). Not is a FAIL.
# Not on the rig yet: a down by an NPC's blows or a fall, a down in water, two players down at once (nobody to help),
# a help refused (the helper itself down or in a menu), a save made while down, a host bleed-out (its death would load
# the host's save: never in a run).

DOWNED_KNEEL_WAIT=${DOWNED_KNEEL_WAIT:-15}    # s: for a stand-in to take the kneel or the get-up: refused five times, it is asked again some 9 s in
DOWNED_WAIT=${DOWNED_WAIT:-8}                 # s: for a down or an up to be said and seen
DOWNED_OVER=${DOWNED_OVER:-100}               # points: damaged beyond the health the player has
DOWNED_APART=${DOWNED_APART:-450}             # u: the players at least this far apart before a down (DownRules' HELP_RANGE 300)
DOWNED_FAR=${DOWNED_FAR:-700}                 # u: ... before the bleed-out leg's down (nobody near for 45 s)
DOWNED_NEAR=${DOWNED_NEAR:-180}               # u: the helper walks this near its stand-in of the downed player
DOWNED_WALK=${DOWNED_WALK:-12}                # s at most: a walk (the bleed-out's 45 s hold the D and W checks, the walk and the help)
DOWNED_WALK_RADIUS=${DOWNED_WALK_RADIUS:-130}  # u: a walk ends this near (a kneeling stand-in stopped the pad 150 u off, f14)
DOWNED_HELP_WAIT=${DOWNED_HELP_WAIT:-10}      # s: for the help to be sent once near (DownRules' HELP_TIME 2 s, and more)
DOWNED_UP_WAIT=${DOWNED_UP_WAIT:-24}          # s: for the helped player to be up (DownRules' GET_UP_MAX 20 s, and more)
DOWNED_CAMERA_WAIT=${DOWNED_CAMERA_WAIT:-8}   # s after the up: DownRules' CAMERA_STRAY 1 s and 3 CAMERA_RETRY 2 s, and more
DOWNED_HOST_MOST=${DOWNED_HOST_MOST:-32}      # s: the host's player up by this long after its down, or its game is closed
DOWNED_PAUSE=${DOWNED_PAUSE:-60}              # s: the watch's pause for the host's leg (steps.sh down_pause)
DOWNED_LEFT_LEAST=${DOWNED_LEFT_LEAST:-30}    # s: a fresh down has at least this much of its bleed-out left
DOWNED_BLEED=${DOWNED_BLEED:-45}              # s: DownRules' BLEED_OUT
DOWNED_BLEED_HALF=${DOWNED_BLEED_HALF:-20}    # s: into the bleed-out, its time read again
DOWNED_BLEED_WAIT=${DOWNED_BLEED_WAIT:-45}    # s: after that, for its end (BLEED_OUT less the half, KILL_RETRY and more)
DOWNED_LOAD_WAIT=${DOWNED_LOAD_WAIT:-120}     # s: for the VM's load after the death to put it in the world again
DOWNED_LOG_EVERY=${DOWNED_LOG_EVERY:-3}       # s: how often a log is fetched while a line is waited for
DOWNED_HEALTH_UP=${DOWNED_HEALTH_UP:-0.25}    # share: the helped player's health at least this of its most
DOWNED_COC=${DOWNED_COC:-1}                    # 1: both put in SMOKE_CELL with coc before the legs (open ground)
DOWNED_MOVE=${DOWNED_MOVE:-200}               # u: the walk that shows its pad moves it again
DOWNED_HEAL=${DOWNED_HEAL:-100000}            # points: restoreav after a leg (it heals no more than the damage there is)

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# dn_top <downed reply>: its own part (our player), before the friends'
dn_top() { sed 's/ | .*//' <<<"$1"; }
# dn_friend <downed reply> <player id>: that friend's part ("player=<id> said=... kneeling=..."). Downed::Describe
# (src/game/Downed.cpp) lists a friend only once it heard a Downed message from it (Heard: friends[player]), and a game
# sends one only when what it says changes (Tick: step.say or Says() != lastSaid, which starts at up): a friend never
# down since the session began is not listed. Its part then reads as up, never heard (heard=0), every count 0.
dn_friend() {
	local f; f=$(tr '|' '\n' <<<"$1" | sed 's/^ *//; s/ *$//' | sed -n "s/^friend \(player=$2 .*\)/\1/p" | head -1)
	[ -n "$f" ] && { echo "$f heard=1"; return; }
	echo "player=$2 said=up secondsLeft=0 kneeling=0 approaches=0 helpsSent=0 kneelTurnedAway=0 heard=0"
}
# dn_more <before> <after>: after is a number above before
dn_more() { is_num "$1" && is_num "$2" && _cmp "$2" ">" "$1"; }
# dn_dying <downed reply>: its life state is dying (1) or dead (2)
dn_dying() { case $(field lifeState "$(dn_top "$1")") in 1 | 2) return 0 ;; esac; return 1; }
# dn_bleeding <downed reply>: its life state is the engine's bleed-out (8) or essential down (7)
dn_bleeding() { case $(field lifeState "$(dn_top "$1")") in 7 | 8) return 0 ;; esac; return 1; }
# dn_held <downed reply>: up and alive, held by the mod's flag, no bleed-out recovery flag left on
dn_held() { local t; t=$(dn_top "$1"); [ "$(field oursOn "$t")$(field essential "$t")$(field noRecovery "$t")" = 110 ]; }
# dn_flags <downed reply>: the flags a leg puts back as they were ("oursOn essential noRecovery lifeState")
dn_flags() { local t; t=$(dn_top "$1"); echo "$(field oursOn "$t") $(field essential "$t") $(field noRecovery "$t") $(field lifeState "$t")"; }
# dn_share_ok <downed reply>: its health is at least DOWNED_HEALTH_UP of its most
dn_share_ok() { local t h m; t=$(dn_top "$1"); h=$(field health "$t"); m=$(field max "$t"); is_num "$h" && is_num "$m" && _cmp "$m" ">" 0 && awk -v h="$h" -v m="$m" -v s="$DOWNED_HEALTH_UP" 'BEGIN { exit !(h >= s * m) }'; }
# dn_left_ok <downed reply>: a fresh down's time: secondsLeft between DOWNED_LEFT_LEAST and DOWNED_BLEED
dn_left_ok() { local l; l=$(field secondsLeft "$(dn_top "$1")"); is_num "$l" && [ "$l" -ge "$DOWNED_LEFT_LEAST" ] && [ "$l" -le "$DOWNED_BLEED" ]; }
# dn_away_point <from x y z> <to x y z> <d>: the point d u from <to>, on the line from it through <from> (whole units)
dn_away_point() {
	awk -v a="$1" -v b="$2" -v r="$3" 'BEGIN { split(a, p, " "); split(b, q, " "); dx = p[1] - q[1]; dy = p[2] - q[2]; l = sqrt(dx * dx + dy * dy)
		if (l < 1) { dx = 1; dy = 0; l = 1 } printf "%.0f %.0f\n", q[1] + dx / l * r, q[2] + dy / l * r }'
}

# ---- the games -----------------------------------------------------------------------------------------------------

dn_get() { field "$2" "$(dn_top "$(dc "$1" downed)")"; }
# dn_fget <who> <player id> <field>: that field of the friend part for that player in that game's `downed`
dn_fget() { field "$3" "$(dn_friend "$(dc "$1" downed)" "$2")"; }
dn_rose() { dn_more "$3" "$(dn_get "$1" "$2")"; }
dn_frose() { dn_more "$4" "$(dn_fget "$1" "$2" "$3")"; }
dn_id() { field player "$(dc "$1" 'session status')"; }
# dn_is_down <who> <downs before>: down and said so, a new down
dn_is_down() { local r t; r=$(dc "$1" downed); t=$(dn_top "$r"); [ "$(field phase "$t")" = down ] && [ "$(field said "$t")" = waiting ] && dn_more "$2" "$(field downs "$t")"; }
# dn_is_up <who>: up, said up, alive
dn_is_up() { local t; t=$(dn_top "$(dc "$1" downed)"); [ "$(field phase "$t")" = up ] && [ "$(field said "$t")" = up ] && [ "$(field lifeState "$t")" = 0 ]; }
# dn_seen <watcher> <player id> <said> <kneeling>: the watcher's friend part for that player says so
dn_seen() { local f; f=$(dn_friend "$(dc "$1" downed)" "$2"); [ "$(field said "$f")" = "$3" ] && [ "$(field kneeling "$f")" = "$4" ]; }
# dn_apart <who>: how far that game's player stands from its stand-in of the other's (u on the ground; empty when unread)
dn_apart() { dist2 "$(pos_of "$1")" "$(standin_at "$1")"; }
# dn_dist <who> <ref>: walk_up's measure (the stand-in, as that game draws it)
dn_dist() { dn_apart "$1"; }
# dn_logged <who> <pattern>: that game's log has the line since the mark
dn_logged() { log_since_mark "$1" "$2" | grep -q .; }
# dn_wait_log <who> <pattern> <s>: until the line is there, a fetch every DOWNED_LOG_EVERY s
dn_wait_log() {
	local i
	for ((i = 0; i <= $3; i += DOWNED_LOG_EVERY)); do dn_logged "$1" "$2" && return 0; sleep "$DOWNED_LOG_EVERY"; lock_keepalive; done
	dn_logged "$1" "$2"
}

# dn_camera_warnings <who>: how many times that game's log has said its camera stayed in the bleedout view since the mark
dn_camera_warnings() { log_since_mark "$1" "Downed: the camera stayed in its bleedout view" | grep -c .; }
# dn_camera_settles <who> <label> <cameraFixes before> <warnings before>: H9, after the up and DOWNED_CAMERA_WAIT more,
# the camera left its bleedout view: the warning said 0 or 1 time for this down (it came every 2 s, 16 times and more,
# when the end asked was one the engine ignores in that view), cameraFixes= up by 0 or 1, camerasStuck= 0
dn_camera_settles() {
	local who=$1 label=$2 cf0=$3 cw0=$4 r t cf cw
	sleep "$DOWNED_CAMERA_WAIT"
	r=$(dc "$who" downed); t=$(dn_top "$r"); cf=$(field cameraFixes "$t"); cw=$(dn_camera_warnings "$who")
	if is_num "$cf" && is_num "$cf0" && [ $((cf - cf0)) -le 1 ] && [ $((cw - cw0)) -le 1 ] && [ "$(field camerasStuck "$t")" = 0 ]; then
		pass "$label: H9 its camera settles after the up (the bleedout-view warning 0 or 1 time)" "cameraFixes $cf0 -> $cf, warnings $cw0 -> $cw, camerasStuck=0"
	else
		fail "$label: H9 its camera settles after the up (the bleedout-view warning 0 or 1 time)" "cameraFixes ${cf0:-none} -> ${cf:-none}, warnings $cw0 -> $cw, camerasStuck=$(field camerasStuck "$t") ($DOWNED_CAMERA_WAIT s after the up)"
	fi
}

# dn_keep_away <walker> <label> <u>: the walker's player at least that far from its stand-in of the other's; walks away
# with its pad (walkto x y) when nearer. False (a rig fault said) when it cannot.
dn_keep_away() {
	local who=$1 label=$2 want=$3 d to r
	d=$(dn_apart "$who")
	is_num "$d" && [ "$d" -ge "$want" ] && return 0
	to=$(dn_away_point "$(pos_of "$who")" "$(standin_at "$who")" $((want + 100)))
	r=$(dc "$who" "walkto $to 0.8 40 $DOWNED_WALK")
	if [[ $r == walking* ]]; then walk_wait "$who" "$DOWNED_WALK"; fi
	d=$(dn_apart "$who")
	if is_num "$d" && [ "$d" -ge "$want" ]; then
		say "$label: set-up: the $who's player walked away with its pad, now $d u from the other's"
		return 0
	fi
	rig_fault walk "$label: the players at least $want u apart (set-up)" "the $who's walk away ended ${d:-?} u off: ${WALK_END:-$r}"
	return 1
}

# dn_ready <mover> <watcher> <label> <mover's id> <its downed reply>: the set-up before a down; false (said) when it is not
dn_ready() {
	local m=$1 w=$2 label=$3 mid=$4 r=$5 t
	t=$(dn_top "$r")
	if [ "$(field phase "$t")" != up ] || [ "$(field lifeState "$t")" != 0 ]; then
		rig_fault state "$label: the $m's player up and alive before (set-up)" "$(cut -c1-200 <<<"$t")"; return 1
	fi
	if ! dn_held "$r"; then
		fail "$label: the $m's player is held by the mod's flag with a friend in session" "oursOn=$(field oursOn "$t") essential=$(field essential "$t") noRecovery=$(field noRecovery "$t"): not damaged (a down would be a death)"
		return 1
	fi
	pass "$label: the $m's player is held by the mod's flag with a friend in session" "oursOn=1 essential=1 noRecovery=0"
	if ! dn_seen "$w" "$mid" up 0; then
		local wr; wr=$(dc "$w" downed)
		rig_fault state "$label: the $w's game says the $m's player up before (set-up)" "player ${mid:-(no id read)}: $(dn_friend "$wr" "$mid" | cut -c1-160); the $w's whole reply: ${wr:-(empty)}"; return 1
	fi
	return 0
}

# dn_bring_down <mover> <label> <downed reply before>: the console's damage, and the down read. 0 when it went down;
# 1 when not (said: a FAIL when it died or sat at no health not down, a rig fault when the damage took nothing).
# DN_DIED=1 when its life state read dying or dead.
DN_DIED=0
dn_bring_down() {
	local m=$1 label=$2 r0=$3 h amt r d1 t
	DN_DIED=0
	h=$(field health "$(dn_top "$r0")")
	amt=$(awk -v h="$h" -v o="$DOWNED_OVER" 'BEGIN { printf "%.0f\n", (h > 0 ? h : 0) + o }')
	r=$(dc "$m" "console player.damageav health $amt")
	[ "$r" = ran ] || { rig_fault input "$label: the $m's console damages its player (set-up)" "refused: $r"; return 1; }
	say "$label: set-up (console): the $m's player damaged by $amt (its health ${h:-?}; the game's own damage, never setav)"
	if wait_until "$DOWNED_WAIT" dn_is_down "$m" "$(field downs "$(dn_top "$r0")")"; then return 0; fi
	d1=$(dc "$m" downed); t=$(dn_top "$d1")
	if dn_dying "$d1"; then
		DN_DIED=1
		fail "$label: D1 the $m's player goes down, not dead" "lifeState=$(field lifeState "$t") (dying or dead): $(cut -c1-200 <<<"$t")"
	elif is_num "$(field health "$t")" && _cmp "$(field health "$t")" "<=" 0; then
		fail "$label: D1 the $m's player goes down, not dead" "at no health and not said down after $DOWNED_WAIT s: $(cut -c1-200 <<<"$t")"
	else
		rig_fault input "$label: the $m's console damages its player (set-up)" "its health still $(field health "$t") after damageav $amt: $(cut -c1-160 <<<"$t")"
	fi
	return 1
}

# dn_host_stop <why>: the host's player not up in time (or dying): its game closed before its bleed-out can end in a
# death and a loaded save, and the run stops (as the watch would)
dn_host_stop() {
	down_close_host
	_rig_stop "the host's player stayed down" "$1: the host's game was closed before its bleed-out could end in a death and a loaded save"
}

# dn_down_checks <mover> <watcher> <label> <mover's id> <kneels before> <turned away before> <its turned away before>:
# D1-D4 and W1-W3, once the mover's game says it down
dn_down_checks() {
	local m=$1 w=$2 label=$3 mid=$4 k0=$5 ta0=$6 fta0=$7 r t g
	r=$(dc "$m" downed); t=$(dn_top "$r")
	pass "$label: D1 the $m's player goes down, not dead" "phase=down said=waiting downs=$(field downs "$t") health=$(field health "$t")"
	if dn_bleeding "$r"; then pass "$label: D2 its life state is the engine's bleed-out" "lifeState=$(field lifeState "$t")"
	else fail "$label: D2 its life state is the engine's bleed-out" "lifeState=$(field lifeState "$t") (8 bleed-out or 7 essential down wanted)"; fi
	if dn_left_ok "$r"; then pass "$label: D3 its time is a fresh bleed-out's" "secondsLeft=$(field secondsLeft "$t")"
	else fail "$label: D3 its time is a fresh bleed-out's" "secondsLeft=$(field secondsLeft "$t") ($DOWNED_LEFT_LEAST to $DOWNED_BLEED wanted)"; fi
	if dn_logged "$m" "Downed: our player is down"; then pass "$label: D4 its log says it is down" "Downed: our player is down"
	else fail "$label: D4 its log says it is down" "no \"Downed: our player is down\" since the mark"; fi
	local w1=0
	if wait_until "$DOWNED_KNEEL_WAIT" dn_seen "$w" "$mid" waiting 1; then
		w1=1
		pass "$label: W1 the $w sees it down, its stand-in kneeling" "$(dn_friend "$(dc "$w" downed)" "$mid" | cut -c1-160)"
	else
		fail "$label: W1 the $w sees it down, its stand-in kneeling" "$(dn_friend "$(dc "$w" downed)" "$mid" | cut -c1-160) after $DOWNED_KNEEL_WAIT s (said=waiting kneeling=1 wanted; downsHeard=$(dn_get "$w" downsHeard))"
	fi
	local k1 ta1 fta1
	k1=$(dn_get "$w" kneels); ta1=$(dn_get "$w" kneelsTurnedAway); fta1=$(dn_fget "$w" "$mid" kneelTurnedAway)
	if dn_more "$k0" "$k1" && is_num "$ta0" && is_num "$fta0" && [ "$ta1" = "$ta0" ] && [ "$fta1" = "$fta0" ]; then pass "$label: W2 the $w's stand-in took the kneel" "kneels $k0 -> $k1, turned away $ta0 -> $ta1"
	elif [ $w1 = 1 ] && dn_more "$k0" "$k1" && is_num "$ta0" && is_num "$fta0" && is_num "$ta1" && is_num "$fta1"; then warn "$label: W2 the $w's stand-in took the kneel" "it did, once asked again: turned away $ta0 -> $ta1, kneels $k0 -> $k1"
	else fail "$label: W2 the $w's stand-in took the kneel" "kneels $k0 -> $k1, kneelsTurnedAway $ta0 -> $ta1, the friend's kneelTurnedAway $fta0 -> $fta1"; fi
	g=$(dc "$w" "graph $mid active")
	if grep -qi bleed <<<"$g"; then pass "$label: W3 the $w's stand-in's graph is in its bleed-out" "$(grep -oi '[A-Za-z_]*bleed[A-Za-z_]*' <<<"$g" | head -3 | tr '\n' ' ')"
	else warn "$label: W3 the $w's stand-in's graph is in its bleed-out" "no active node names a bleed-out: $(cut -c1-200 <<<"$g")"; fi
}

# dn_moves <who> <label>: H7, its pad moves it again: a walk away from its stand-in of the other's, then one across
dn_moves() {
	local who=$1 label=$2 p0 p1 to r d moved="" side
	for side in away across; do
		p0=$(pos_of "$who")
		if [ $side = away ]; then
			to=$(dn_away_point "$p0" "$(standin_at "$who")" $(( $(dn_apart "$who" || echo 0) + DOWNED_MOVE )))
		else
			# shellcheck disable=SC2086
			to=$(walk_side $(cut -d' ' -f1,2 <<<"$p0") $(standin_at "$who" | cut -d' ' -f1,2) "$DOWNED_MOVE" 1) || to=""
		fi
		[ -n "$to" ] || continue
		r=$(dc "$who" "walkto $to 0.6 40 10"); WALK_END=""
		[[ $r == walking* ]] && walk_wait "$who" 10
		p1=$(pos_of "$who"); d=$(dist2 "$p0" "$p1")
		moved="$moved $side ${d:-?} u ($(cut -c1-60 <<<"$r"); end: $(cut -c1-80 <<<"${WALK_END:-none}"))"
		if is_num "$d" && [ "$d" -ge $((DOWNED_MOVE / 2)) ]; then
			pass "$label: H7 its pad moves the $who's player again" "a walk $side moved it $d u"
			return 0
		fi
	done
	fail "$label: H7 its pad moves the $who's player again" "two walks moved it:$moved (at least $((DOWNED_MOVE / 2)) wanted; where: $(dc "$who" where | cut -c1-160); its pad: $(dc "$who" pad | cut -c1-200); downed: $(dn_top "$(dc "$who" downed)" | cut -c1-900)"
}

# downed_help_way <mover> <watcher>: the mover's player down, the watcher's walks up and helps it up. 0 when the down
# held (down, not dead): the later legs need it; 1 when it did not, or the set-up failed.
downed_help_way() {
	local m=$1 w=$2 label="downed ($1's player down, the $2's helps)" mid wid r0 r t sid held=1 t0 cf0 cw0
	local k0 ta0 fta0 ws0 wfs0 hi0 hp0 gu0 su0 nu0
	section "downed: the $m's player brought down, the $w's helps it up"
	mid=$(dn_id "$m"); wid=$(dn_id "$w")
	r0=$(dc "$m" downed)
	dn_ready "$m" "$w" "$label" "$mid" "$r0" || return 1
	dn_keep_away "$w" "$label" "$DOWNED_APART" || return 1
	still "$m"; still "$w"
	k0=$(dn_get "$w" kneels); ta0=$(dn_get "$w" kneelsTurnedAway); fta0=$(dn_fget "$w" "$mid" kneelTurnedAway)
	ws0=$(dn_get "$w" helpsSent); wfs0=$(dn_fget "$w" "$mid" helpsSent)
	hi0=$(dn_get "$m" helpsIn); hp0=$(dn_get "$m" helped); gu0=$(dn_get "$m" gotUp); su0=$(dn_get "$m" standUps); nu0=$(dn_get "$m" neverUp)
	cf0=$(dn_get "$m" cameraFixes); cw0=$(dn_camera_warnings "$m")
	[ "$m" = host ] && down_pause downed "$DOWNED_PAUSE"
	t0=$SECONDS
	if ! dn_bring_down "$m" "$label" "$r0"; then
		if [ "$m" = host ]; then
			if [ "$DN_DIED" = 1 ] || down_now "$(dc host downed)"; then dn_host_stop "the down of the host's player did not hold"; fi
			down_resume
		fi
		return 1
	fi
	dn_down_checks "$m" "$w" "$label" "$mid" "$k0" "$ta0" "$fta0"
	# H0: the watcher walks up to its stand-in of the mover
	sid=$(field standin "$(dc "$w" standins)")
	if [[ $sid =~ ^[0-9A-F]{8}$ ]] && [ "$sid" != 00000000 ] && walk_up "$w" "$sid" "$DOWNED_NEAR" dn_dist "$DOWNED_WALK" 2 "$DOWNED_WALK_RADIUS"; then
		pass "$label: H0 the $w walks up to the $m's player with its pad" "$WALK_DIST u from its stand-in"
	else
		rig_fault walk "$label: H0 the $w walks up to the $m's player with its pad" "stand-in ${sid:-none}; the walk ended ${WALK_DIST:-?} u off: ${WALK_END:-none}"
	fi
	# H1, H2: the help, sent and heard
	if wait_until "$DOWNED_HELP_WAIT" dn_rose "$w" helpsSent "$ws0"; then
		pass "$label: H1 the $w helps the $m's player up" "helpsSent $ws0 -> $(dn_get "$w" helpsSent), the friend's $wfs0 -> $(dn_fget "$w" "$mid" helpsSent)"
		dn_logged "$w" "Downed: our player helps player $mid up" || fail "$label: H1 the $w's log says it helped" "no \"our player helps player $mid up\" since the mark"
	else
		fail "$label: H1 the $w helps the $m's player up" "helpsSent $ws0 -> $(dn_get "$w" helpsSent) after $DOWNED_HELP_WAIT s, $(dn_apart "$w") u from it: $(dn_friend "$(dc "$w" downed)" "$mid" | cut -c1-300); its last stop: $(log_since_mark "$w" "Downed: our player's help of player $mid stopped" | tail -1 | sed "s/.*stopped before it was sent //" | cut -c1-200)"
	fi
	if wait_until "$DOWNED_WAIT" dn_rose "$m" helpsIn "$hi0" && dn_rose "$m" helped "$hp0"; then
		pass "$label: H2 the $m heard the help" "helpsIn $hi0 -> $(dn_get "$m" helpsIn), helped $hp0 -> $(dn_get "$m" helped)"
		dn_logged "$m" "Downed: player $wid helped our player up" || fail "$label: H2 the $m's log says who helped" "no \"player $wid helped our player up\" since the mark"
	else
		fail "$label: H2 the $m heard the help" "helpsIn $hi0 -> $(dn_get "$m" helpsIn), helped $hp0 -> $(dn_get "$m" helped), helpsRefused=$(dn_get "$m" helpsRefused)"
	fi
	# H3: up. The host's game is closed when its player is not up by DOWNED_HOST_MOST s after its down.
	local up_wait=$DOWNED_UP_WAIT
	if [ "$m" = host ]; then up_wait=$(( DOWNED_HOST_MOST - (SECONDS - t0) )); [ "$up_wait" -lt 1 ] && up_wait=1; fi
	if wait_until "$up_wait" dn_is_up "$m" && dn_rose "$m" gotUp "$gu0"; then
		r=$(dc "$m" downed); t=$(dn_top "$r")
		if is_num "$nu0" && [ "$(field neverUp "$t")" = "$nu0" ]; then pass "$label: H3 the $m's player is up again" "phase=up said=up lifeState=0 gotUp $gu0 -> $(field gotUp "$t")"
		else fail "$label: H3 the $m's player is up again" "up, but neverUp $nu0 -> $(field neverUp "$t")"; fi
		dn_more "$su0" "$(field standUps "$t")" && warn "$label: H3 the engine stood it up itself" "stood up by hand (standUps $su0 -> $(field standUps "$t")): the engine's own get-up did not come"
	else
		r=$(dc "$m" downed); t=$(dn_top "$r")
		fail "$label: H3 the $m's player is up again" "after $up_wait s: $(cut -c1-220 <<<"$t")"
		if [ "$m" = host ]; then dn_host_stop "not up $DOWNED_HOST_MOST s after its down"; return 0; fi
		held=0
	fi
	if [ "$m" = host ] && dn_dying "$(dc host downed)"; then dn_host_stop "its life state reads dying or dead after the help"; return 0; fi
	[ "$m" = host ] && down_resume
	if [ "$held" = 1 ]; then
		if dn_share_ok "$r"; then pass "$label: H4 its health is back" "health=$(field health "$t") max=$(field max "$t")"
		else fail "$label: H4 its health is back" "health=$(field health "$t") max=$(field max "$t") (at least $DOWNED_HEALTH_UP of its most wanted)"; fi
		if dn_held "$r"; then pass "$label: H5 its flags after: held again, no recovery flag left" "oursOn=1 essential=1 noRecovery=0"
		else fail "$label: H5 its flags after: held again, no recovery flag left" "oursOn=$(field oursOn "$t") essential=$(field essential "$t") noRecovery=$(field noRecovery "$t")"; fi
		if wait_until "$DOWNED_KNEEL_WAIT" dn_seen "$w" "$mid" up 0; then pass "$label: H6 the $w sees it up, its stand-in standing" "$(dn_friend "$(dc "$w" downed)" "$mid" | cut -c1-120)"
		else fail "$label: H6 the $w sees it up, its stand-in standing" "$(dn_friend "$(dc "$w" downed)" "$mid" | cut -c1-160) after $DOWNED_KNEEL_WAIT s (said=up kneeling=0 wanted)"; fi
		dn_moves "$m" "$label"
		dn_camera_settles "$m" "$label" "$cf0" "$cw0"
	fi
	# H8: put back
	dc "$m" "console player.restoreav health $DOWNED_HEAL" >/dev/null
	say "$label: put back (console): the $m's player's health restored"
	local f0 f1; f0=$(dn_flags "$r0"); f1=$(dn_flags "$(dc "$m" downed)")
	if [ "$held" = 0 ]; then :
	elif [ -n "${f1// /}" ] && [ "$f0" = "$f1" ]; then pass "$label: H8 its flags and life state as before" "oursOn essential noRecovery lifeState: $f1"
	else fail "$label: H8 its flags and life state as before" "oursOn essential noRecovery lifeState: $f0 before, $f1 after"; fi
	still "$m"; still "$w"
	if [ "$held" = 0 ]; then
		say "$label: the $m's player is still down: its bleed-out ends in a death (and a load of its last save); the later legs are not tried"
		return 1
	fi
	return 0
}

# dn_own_save <label>: B4b, the death loaded a save of the VM's own character: the save it made at B0 ($SAVE_NAME), the
# mod's judge of the reload said so (SaveGuard: "Death: ... this character's" or "... is loaded instead"), and never "no
# save of this character" (the main menu)
dn_own_save() {
	local label=$1 loaded judged
	loaded=$(log_since_mark vm "about to load .*our player is dead" | tail -1)
	judged=$(log_since_mark vm "Death: the (reload after a death|death box's Reload): " | tail -1)
	if [[ $loaded == *"\"$SAVE_NAME"* ]] && [[ $judged == *"this character's"* || $judged == *"is loaded instead"* ]]; then
		pass "$label: B4b the death loads a save of its own character, the one it made" "$(cut -c1-160 <<<"$judged")"
	else
		fail "$label: B4b the death loads a save of its own character, the one it made" "loaded: $(cut -c1-120 <<<"${loaded:-none}"); judged: $(cut -c1-160 <<<"${judged:-not judged: the reload not hooked?}")"
	fi
}

# dn_save <label>: B0, the VM saves (never the host) before its bleed-out: false (a rig fault said) when it did not
dn_save() {
	local label=$1 n0 r
	n0=$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)
	r=$(dc vm "console save $SAVE_NAME")
	[ "$r" = ran ] || { rig_fault input "$label: B0 the VM saves first (set-up)" "the console refused: $r"; return 1; }
	sleep 8
	if [ "$(dc vm ping)" != pong ]; then
		rig_broken game "$label: B0 the VM saves first (set-up)" "its dev channel went silent after the save"; return 1
	fi
	if [ "$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)" -le "$n0" ]; then
		rig_fault state "$label: B0 the VM saves first (set-up)" "its log says no save of $SAVE_NAME: not downed (its death would load an older save)"; return 1
	fi
	pass "$label: B0 the VM saves first" "$SAVE_NAME, its log says so"
}

# downed_bleed_way: the VM's player down with nobody near: its time runs out, it dies, and its game loads its save
downed_bleed_way() {
	local label="downed (the VM's player down, nobody near)" vid r0 r t l0 l1 ap0 hs0 k0 ta0 fta0 n0
	section "downed: the VM's player down with nobody near: its time runs out"
	vid=$(dn_id vm)
	r0=$(dc vm downed)
	dn_ready vm host "$label" "$vid" "$r0" || return 1
	dn_keep_away host "$label" "$DOWNED_FAR" || return 1
	still vm; still host
	dn_save "$label" || return 1
	k0=$(dn_get host kneels); ta0=$(dn_get host kneelsTurnedAway); fta0=$(dn_fget host "$vid" kneelTurnedAway)
	n0=$(log_count host 'Load: about to load')
	dn_bring_down vm "$label" "$r0" || return 1
	dn_down_checks vm host "$label" "$vid" "$k0" "$ta0" "$fta0"
	r=$(dc vm downed); l0=$(field secondsLeft "$(dn_top "$r")")
	ap0=$(dn_fget host "$vid" approaches); hs0=$(dn_fget host "$vid" helpsSent)
	sleep "$DOWNED_BLEED_HALF"
	r=$(dc vm downed); t=$(dn_top "$r"); l1=$(field secondsLeft "$t")
	if [ "$(field phase "$t")" = down ] && is_num "$l0" && is_num "$l1" && [ "$l1" -lt "$l0" ]; then
		pass "$label: B1 its time runs down" "secondsLeft $l0 -> $l1 in $DOWNED_BLEED_HALF s"
	else
		fail "$label: B1 its time runs down" "secondsLeft $l0 -> $l1 in $DOWNED_BLEED_HALF s: $(cut -c1-160 <<<"$t")"
	fi
	if is_num "$ap0" && is_num "$hs0" && [ "$(dn_fget host "$vid" approaches)" = "$ap0" ] && [ "$(dn_fget host "$vid" helpsSent)" = "$hs0" ]; then
		pass "$label: B2 nobody helps from afar" "the host's approaches=$ap0 helpsSent=$hs0, $(dn_apart host) u from it"
	else
		fail "$label: B2 nobody helps from afar" "the host's approaches $ap0 -> $(dn_fget host "$vid" approaches), helpsSent $hs0 -> $(dn_fget host "$vid" helpsSent), $(dn_apart host) u from it"
	fi
	if dn_wait_log vm "Downed: no help came: our player dies" "$DOWNED_BLEED_WAIT"; then
		deaths_expected_add
		pass "$label: B3 its time runs out: no help came, it dies" "its log says so"
	else
		fail "$label: B3 its time runs out: no help came, it dies" "no \"no help came\" in its log $((DOWNED_BLEED_HALF + DOWNED_BLEED_WAIT)) s after the down: $(dc vm downed | cut -c1-200)"
		# put back: the host walks up and helps it
		local sid; sid=$(field standin "$(dc host standins)")
		walk_up host "$sid" "$DOWNED_NEAR" dn_dist "$DOWNED_WALK" 3 || true
		wait_until "$DOWNED_UP_WAIT" dn_is_up vm || true
		dc vm "console player.restoreav health $DOWNED_HEAL" >/dev/null
		say "$label: put back: the host walked up to help the VM's player ($(dn_get vm phase)), its health restored"
		return 0
	fi
	if dn_wait_log vm "about to load .*our player is dead" "$DOWNED_LOAD_WAIT"; then
		pass "$label: B4 the death loads its save" "its log: about to load, our player is dead"
		dn_own_save "$label"
	else fail "$label: B4 the death loads its save" "no \"about to load ... (our player is dead)\" in its log"; fi
	if wait_until "$DOWNED_LOAD_WAIT" in_world vm && wait_until 30 welcomed vm && wait_until "$DOWNED_WAIT" dn_is_up vm; then
		r=$(dc vm downed)
		if dn_held "$r"; then pass "$label: B5 the VM is back in the world and the session, up and held again" "$(dn_top "$r" | cut -c1-120)"
		else fail "$label: B5 the VM is back in the world and the session, up and held again" "back and up, flags: $(dn_flags "$r") (oursOn essential noRecovery lifeState)"; fi
	else
		fail "$label: B5 the VM is back in the world and the session, up and held again" "after $DOWNED_LOAD_WAIT s: where: $(dc vm where | cut -c1-80); session: $(dc vm 'session status' | cut -c1-80); downed: $(dc vm downed | cut -c1-120)"
	fi
	if wait_until "$DOWNED_WAIT" dn_seen host "$vid" up 0; then pass "$label: B6 the host sees it up" "$(dn_friend "$(dc host downed)" "$vid" | cut -c1-120)"
	else fail "$label: B6 the host sees it up" "$(dn_friend "$(dc host downed)" "$vid" | cut -c1-160)"; fi
	expect_eq "$label: B6 the host never loaded" "$(log_count host 'Load: about to load')" "$n0"
	dc vm "console player.restoreav health $DOWNED_HEAL" >/dev/null
	still vm; still host
	mirror_inline mirror_players "$label: after the VM's death and its load"
}

step_downed() {
	local g held=0
	# Both start on open ground: the knocks before can leave them on a river bank, where the watcher's walk up could not climb
	# to the downed player (1caef53, 14:28: 12 s of walking moved the host 7 u). Console placement, said in the report.
	if [ "$DOWNED_COC" = 1 ]; then doors_coc "$SMOKE_CELL" || return 0; fi
	# Nobody still fighting either player, both at full health: the knocks set NPCs fighting, and one kept hitting the VM's
	# player until it went down as this step began (1caef53, 15:10:50: the set-up then read it down before its own down).
	for g in host vm; do foes_off $g; dc $g "console player.restoreav health $DOWNED_HEAL" >/dev/null; done
	sleep 3
	for g in host vm; do still $g; done
	downed_help_way vm host && held=1
	[ -n "$A_RIG_STOPPED" ] && return 0
	if [ "$held" = 1 ]; then
		downed_help_way host vm
		[ -n "$A_RIG_STOPPED" ] && return 0
		downed_bleed_way
	else
		warn "downed: the host's down and the VM's bleed-out not tried" "the VM's down did not hold (above): the host's player is never downed, nor the VM's let die, on a down not shown to hold"
	fi
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init downedtest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# replies in the formats the plugin writes (Downed::Describe)
	R='phase=down said=waiting secondsLeft=44 oursOn=1 essential=1 noRecovery=1 lifeState=8 downs=1 helped=0 helpsRefused=0 gotUp=0 upElsewise=0 flagless=0 standUps=0 bledOut=0 neverUp=0 kills=0 cameraFixes=0 helpsIn=0 helpsSent=3 downsHeard=0 kneels=0 kneelsTurnedAway=0 health=0.0 max=120.0 | friend player=1 said=up secondsLeft=0 kneeling=0 approaches=2 helpsSent=1 kneelTurnedAway=0'
	t "top: ours, not the friend's" "$(field helpsSent "$(dn_top "$R")") $(field said "$(dn_top "$R")")" "3 waiting"
	t "friend: its part" "$(field helpsSent "$(dn_friend "$R" 1)") $(field said "$(dn_friend "$R" 1)") $(field approaches "$(dn_friend "$R" 1)")" "1 up 2"
	t "friend: listed is heard" "$(field heard "$(dn_friend "$R" 1)")" 1
	U="${R%% | *}"   # the host's reply before any down: no friend part (Downed::Describe lists one only once heard)
	t "friend: unlisted reads up, kneeling 0, never heard" "$(f=$(dn_friend "$U" 2); echo "$(field said "$f") $(field kneeling "$f") $(field heard "$f") $(field helpsSent "$f")")" "up 0 0 0"
	t "friend: another player's reads unlisted" "$(field heard "$(dn_friend "$R" 2)")" 0
	t "friend: not a prefix" "$(field heard "$(dn_friend "${R/player=1 /player=12 }" 1)")" 0
	t "bleeding: 8" "$(dn_bleeding "$R" && echo yes)" yes
	t "bleeding: 7" "$(dn_bleeding "${R/lifeState=8/lifeState=7}" && echo yes)" yes
	t "bleeding: 0 is not" "$(dn_bleeding "${R/lifeState=8/lifeState=0}" || echo no)" no
	t "dying: 1 and 2" "$(dn_dying "${R/lifeState=8/lifeState=1}" && dn_dying "${R/lifeState=8/lifeState=2}" && echo yes)" yes
	t "dying: 8 is not" "$(dn_dying "$R" || echo no)" no
	t "held: the recovery flag on is not" "$(dn_held "$R" || echo no)" no
	t "held: all three" "$(dn_held "${R/noRecovery=1/noRecovery=0}" && echo yes)" yes
	t "flags" "$(dn_flags "$R")" "1 1 1 8"
	t "share: no health is not" "$(dn_share_ok "$R" || echo no)" no
	t "share: 36 of 120" "$(dn_share_ok "${R/health=0.0/health=36.0}" && echo yes)" yes
	t "share: 20 of 120 is not" "$(dn_share_ok "${R/health=0.0/health=20.0}" || echo no)" no
	t "left: 44" "$(dn_left_ok "$R" && echo yes)" yes
	t "left: 10 is not" "$(dn_left_ok "${R/secondsLeft=44/secondsLeft=10}" || echo no)" no
	t "away point" "$(dn_away_point "100 0 0" "0 0 0" 500)" "500 0"
	t "away point: the same place" "$(dn_away_point "0 0 0" "0 0 0" 300)" "300 0"

	# Both games faked: the host player 1, the VM player 2, on one line (y 200). FD_MODE: ok; noflag (the flag not on:
	# a FAIL, no down); nodown (the damage takes nothing: the rig's); dies (dead, not down: a FAIL, the later legs not
	# tried); unseen (the watcher's game never sees it down: W1, W2 FAIL); turned (the kneel turned away: W2); nograph
	# (no bleed-out node: W3 WARN); nowalk (the helper's walk goes nowhere: H0 the rig's, no help); nohelp (near, no help
	# sent: H1-H3 FAIL; the host's leg closes its game and stops the run); noup (helped, still down: H3 FAIL; the host's
	# stops the run); byhand (stood up by hand: a WARN); lowhealth (H4); stuck (its pad moves it no more: H7); camera (the
	# bleedout-view warning 3 times after the up: H9); nobleed
	# (the time never runs out: B3 FAIL, put back); noback (the VM not back after its load: B5 FAIL); helpfar (the host
	# helps from afar: B2 FAIL); hostload (the host loaded too: B6 FAIL); nosave (the VM's save not in its log: the
	# rig's, no bleed-out); hostdies (the host's down reads dead: a FAIL, its game closed, the run stopped); othersave (the death loads
	# another character's save: B4b FAIL).
	fake_dn() {
		FD=$d/fd.$SRANDOM$SRANDOM; mkdir -p "$FD"; FD_MODE=$1
		# the state: one file of assignments, read by sourcing it (no fork: a selftest of hundreds of replies)
		local g f
		: > "$FD/s"
		for g in host vm; do
			for f in downs helped helpsIn helpsSent gotUp standUps bledOut neverUp kills cf kneels turned fapproaches fhelpsSent fturned downsHeard life left norec fkneel closed gone; do echo "${g}_$f=0" >> "$FD/s"; done
			echo "${g}_phase=up ${g}_said=up ${g}_health=120 ${g}_fsaid=up" >> "$FD/s"; echo "SkyrimCoop loaded" > "$FD/$g.log"
		done
		echo "host_x=0 vm_x=1000 bleeding=0 stuck=0" >> "$FD/s"
		DOWNED_COC=0   # the fake games have no cells to coc into
		fd_load() { . "$FD/s"; }
		fd_set() { echo "$1=$2" >> "$FD/s"; }
		fd_inc() { fd_load; fd_set "$1" $(( ${!1} + 1 )); }
		fd_val() { fd_load; echo "${!1}"; }
		fd_log() { echo "$2" >> "$FD/$1.log"; }
		sleep() {
			case "${1:-}" in
				"$DOWNED_BLEED_HALF")
					if [ "$FD_MODE" = nobleed ]; then fd_set vm_left 44; else fd_set vm_left 25; fi
					fd_set bleeding 1
					[ "$FD_MODE" = helpfar ] && fd_inc host_fapproaches ;;
				"$DOWNED_LOG_EVERY")
					fd_load
					if [ "$bleeding" = 1 ] && [ "$FD_MODE" != nobleed ]; then
						fd_set bleeding 0; fd_log vm "Downed: no help came: our player dies (1 kill(s) asked)"; if [ "$FD_MODE" = othersave ]; then fd_log vm "Load: about to load \"Save9_55667788_0_4F74\" (our player is dead)"; else fd_log vm "Death: the reload after a death: the last save \"$SAVE_NAME\" is this character's (1A2B3C4D): loaded as the game does"; fd_log vm "Load: about to load \"$SAVE_NAME\" (our player is dead)"; fi
						fd_inc vm_bledOut; fd_inc vm_kills
						echo "vm_phase=up vm_said=up vm_life=0 vm_left=0 vm_norec=0 vm_health=120 host_fsaid=up host_fkneel=0" >> "$FD/s"
						[ "$FD_MODE" = noback ] && fd_set vm_gone 1
						[ "$FD_MODE" = hostload ] && fd_log host "Load: about to load \"other\""
					fi ;;
			esac
			return 0
		}
		fd_down() {  # $1: that game's player damaged
			local g=$1 w; [ "$1" = vm ] && w=host || w=vm
			case "$FD_MODE" in
				nodown) return 0 ;;
				dies) echo "${g}_life=2 ${g}_health=0" >> "$FD/s"; return 0 ;;
				hostdies) [ "$g" = host ] && { echo "host_life=2 host_health=0" >> "$FD/s"; return 0; } ;;
			esac
			echo "${g}_phase=down ${g}_said=waiting ${g}_life=8 ${g}_left=44 ${g}_norec=1 ${g}_health=0" >> "$FD/s"
			fd_inc "${g}_downs"; fd_log "$g" "Downed: our player is down; waiting 45 s for a friend's help"
			[ "$FD_MODE" = unseen ] && return 0
			fd_inc "${w}_downsHeard"; fd_set "${w}_fsaid" waiting; fd_inc "${w}_kneels"
			[ "$FD_MODE" = again ] && { fd_inc "${w}_turned"; fd_inc "${w}_fturned"; }
			if [ "$FD_MODE" = turned ]; then fd_inc "${w}_turned"; fd_inc "${w}_fturned"; else fd_set "${w}_fkneel" 1; fi
		}
		fd_help() {  # $1 the helper, near its friend who is down
			local h=$1 m hid mid; [ "$1" = vm ] && m=host || m=vm
			[ "$h" = host ] && { hid=1; mid=2; } || { hid=2; mid=1; }
			[ "$(fd_val "${m}_phase")" = down ] || return 0
			fd_inc "${h}_fapproaches"
			[ "$FD_MODE" = nohelp ] && return 0
			fd_inc "${h}_helpsSent"; fd_inc "${h}_fhelpsSent"; fd_log "$h" "Downed: our player helps player $mid up (150 u from them)"
			fd_inc "${m}_helpsIn"; fd_inc "${m}_helped"; fd_log "$m" "Downed: player $hid helped our player up"
			[ "$FD_MODE" = noup ] && return 0
			echo "${m}_phase=up ${m}_said=up ${m}_life=0 ${m}_left=0 ${m}_norec=0 ${h}_fsaid=up ${h}_fkneel=0" >> "$FD/s"; fd_inc "${m}_gotUp"
			if [ "$FD_MODE" = lowhealth ]; then fd_set "${m}_health" 5; else fd_set "${m}_health" 36; fi
			[ "$FD_MODE" = byhand ] && fd_inc "${m}_standUps"
			[ "$FD_MODE" = stuck ] && fd_set stuck 2
			if [ "$FD_MODE" = camera ]; then local i; for i in 1 2 3; do fd_inc "${m}_cf"; fd_log "$m" "Downed: the camera stayed in its bleedout view with nobody down: ended as the engine ends it ($i so far)"; done; fi
			return 0
		}
		dc() {
			local g=$1 o gid oid; set -- $2
			if [ "$g" = host ]; then o=vm; gid=1; oid=2; else o=host; gid=2; oid=1; fi
			fd_load
			local -n P=${g}_phase S=${g}_said L=${g}_left NR=${g}_norec LS=${g}_life DW=${g}_downs HP=${g}_helped GU=${g}_gotUp SU=${g}_standUps \
				BO=${g}_bledOut NU=${g}_neverUp KI=${g}_kills CF=${g}_cf HI=${g}_helpsIn HS=${g}_helpsSent DH=${g}_downsHeard KN=${g}_kneels TA=${g}_turned \
				HE=${g}_health FS=${g}_fsaid FK=${g}_fkneel FA=${g}_fapproaches FH=${g}_fhelpsSent FT=${g}_fturned OL=${o}_left GX=${g}_x OX=${o}_x
			case "$*" in
				"session status") [ "$g" = vm ] && [ "$vm_gone" = 1 ] && { echo "role=client connection=down welcomed=0 player=2"; return; }
					echo "role=x connection=up welcomed=1 player=$gid" ;;
				downed)
					local on=1; [ "$FD_MODE" = noflag ] && on=0
					echo "phase=$P said=$S secondsLeft=$L oursOn=$on essential=$on noRecovery=$NR lifeState=$LS downs=$DW helped=$HP helpsRefused=0 gotUp=$GU upElsewise=0 flagless=0 standUps=$SU bledOut=$BO neverUp=$NU kills=$KI cameraFixes=$CF camerasStuck=0 helpsIn=$HI helpsSent=$HS downsHeard=$DH kneels=$KN kneelsTurnedAway=$TA health=$HE.0 max=120.0$( [ "$DH$FA$FT" = 000 ] || echo " | friend player=$oid said=$FS secondsLeft=$OL kneeling=$FK approaches=$FA helpsSent=$FH kneelTurnedAway=$FT")" ;;  # a friend listed once heard (Downed::Describe)
				where) [ "$g" = vm ] && [ "$vm_gone" = 1 ] && { echo "not in world (loading)"; return; }
					echo "cell=00000000 world=0000003C pos=($GX,200,0) heading=1.000 flags=0x00 menus=HUD_Menu modal=0" ;;
				standins) echo "players=1 standins=1 leaving=0 (disabled=0 deleted=0) | player $oid standin=FF00000$oid placed=1 dressed=1 at=($OX,200,0) heading=1.000" ;;
				ping) echo pong ;;
				"graph "*" active") [ "$FD_MODE" = nograph ] && echo "FF000001 active: Root MT_Idle" || echo "FF000001 active: Root BleedOutIdle BleedOut_State" ;;
				"walkto FF"*)
					[ "$FD_MODE" = nowalk ] && { echo walking; return; }
					fd_set "${g}_x" $(( OX - 150 )); fd_help "$g"; echo walking ;;
				walkto) echo "not walking; arrived" ;;
				"walkto "[-0-9]*)
					if [ "$stuck" -gt 0 ] && [ "$HP" -gt 0 ]; then fd_set stuck $(( stuck - 1 )); echo walking; return; fi
					fd_set "${g}_x" "$2"; echo walking ;;
				"console player.damageav health "*) fd_down "$g"; echo ran ;;
				"console save "*) [ "$FD_MODE" = nosave ] || fd_log vm "Save: saving \"$SAVE_NAME\""; echo ran ;;
				"console player.restoreav health "*) fd_set "${g}_health" 120; echo ran ;;
				"console "*) echo ran ;;
				*) echo ok ;;
			esac
		}
		log_since_mark() { grep -aE -- "$2" "$FD/$1.log"; return 0; }
		down_close_host() { fd_set host_closed 1; }
		a_on_stop() { :; }; a_summary() { :; }
		( A_OUT=$d/fd$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init fd >/dev/null
			eval "${FD_LEGS:-step_downed}" >/dev/null 2>&1
			cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' | sed 's/ $//'
			[ "$(fd_val host_closed)" = 1 ] && printf ' closed'
			[ -n "$A_RIG_STOPPED" ] && printf ' stopped'
			[ "${FD_DEATHS:-}" = 1 ] && printf ' deaths:%s' "$(deaths_expected)"
			[ "${FD_PAUSE:-}" = 1 ] && printf ' pause:%s' "$([ -e "$DOWN_FLAG.pause" ] && echo left || echo none)"
			return 0 )
	}
	# the whole step: each help leg 18 lines (held, D1-D4, W1-W3, H0-H9), the bleed-out 17 (held, B0, D1-D4, W1-W3,
	# B1-B5, B4b, B6 twice); a mode that is about one leg runs that leg alone (V the VM's down, H the host's, B the bleed-out)
	V='downed_help_way vm host'; H='downed_help_way host vm'; B='downed_bleed_way'
	t "downed: all of it" "$(FD_DEATHS=1 fake_dn ok)" "PASS:53 deaths:1"
	t "downed: the flag not on fails, and nothing is damaged" "$(fake_dn noflag)" "FAIL:1 WARN:1"
	t "downed: damage that takes nothing is the rig's" "$(fake_dn nodown)" "PASS:1 RIG:1 WARN:1"
	t "downed: dead, not down, fails, and the later legs are not tried" "$(FD_DEATHS=1 fake_dn dies)" "FAIL:1 PASS:1 WARN:1 deaths:0"
	t "downed: still down after no help: the later legs are not tried" "$(FD_DEATHS=1 fake_dn nohelp)" "FAIL:3 PASS:9 WARN:1 deaths:0"
	t "downed: the host's player dead fails, its game closed, the run stopped" "$(fake_dn hostdies)" "FAIL:2 PASS:19 closed stopped"
	t "downed: never seen down fails W1 and W2" "$(FD_LEGS=$V fake_dn unseen)" "FAIL:2 PASS:16"
	t "downed: the kneel turned away once, then taken, is a WARN" "$(FD_LEGS=$V fake_dn again)" "PASS:17 WARN:1"
	t "downed: the kneel turned away fails W2 (and W1: not kneeling)" "$(FD_LEGS=$V fake_dn turned)" "FAIL:2 PASS:16"
	t "downed: no bleed-out node is a WARN" "$(FD_LEGS=$V fake_dn nograph)" "PASS:17 WARN:1"
	t "downed: the helper's walk going nowhere is the rig's, and no help came" "$(FD_LEGS=$V fake_dn nowalk)" "FAIL:3 PASS:8 RIG:1"
	t "downed: stood up by hand is a WARN" "$(FD_LEGS=$V fake_dn byhand)" "PASS:18 WARN:1"
	t "downed: too little health after fails" "$(FD_LEGS=$V fake_dn lowhealth)" "FAIL:1 PASS:17"
	t "downed: its pad moving it no more fails" "$(FD_LEGS=$V fake_dn stuck)" "FAIL:1 PASS:17"
	t "downed: a camera that stays in its bleedout view after the up fails H9" "$(FD_LEGS=$V fake_dn camera)" "FAIL:1 PASS:17"
	t "downed: the host's leg ends its pause" "$(FD_LEGS=$H FD_PAUSE=1 DOWN_FLAG=$d/dnflag1 fake_dn ok)" "PASS:18 pause:none"
	t "downed: the host not helped: its game closed, the run stopped" "$(FD_LEGS=$H FD_PAUSE=1 DOWN_FLAG=$d/dnflag2 fake_dn nohelp)" "FAIL:4 PASS:9 closed stopped pause:left"
	t "downed: the host helped and still down: its game closed, the run stopped" "$(FD_LEGS=$H fake_dn noup)" "FAIL:2 PASS:11 closed stopped"
	t "downed: the bleed-out counts its death as meant" "$(FD_LEGS=$B FD_DEATHS=1 fake_dn ok)" "PASS:17 deaths:1"
	t "downed: the VM's save not in its log is the rig's, and it is not downed" "$(FD_LEGS=$B FD_DEATHS=1 fake_dn nosave)" "PASS:1 RIG:1 deaths:0"
	t "downed: the time never running out fails, it is helped up, no death counted" "$(FD_LEGS=$B FD_DEATHS=1 fake_dn nobleed)" "FAIL:2 PASS:10 deaths:0"
	t "downed: help from afar fails" "$(FD_LEGS=$B fake_dn helpfar)" "FAIL:1 PASS:16"
	t "downed: the VM not back after its load fails" "$(FD_LEGS=$B fake_dn noback)" "FAIL:1 PASS:16"
	t "downed: the host's load fails" "$(FD_LEGS=$B fake_dn hostload)" "FAIL:1 PASS:16"
	t "downed: a death that loads another character's save fails B4b" "$(FD_LEGS=$B fake_dn othersave)" "FAIL:1 PASS:16"

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "downed is a step" "$(case " $STEPS " in *" downed "*) echo yes ;; esac)" yes
	t "downed comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' downed')" 1
	t "downed needs a session" "$(case " $SESSION_STEPS " in *" downed "*) echo yes ;; esac)" yes
	t "downed runs by default" "$(case " $OPTIN_STEPS " in *" downed "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "downed.sh selftest: all ok" || echo "downed.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
