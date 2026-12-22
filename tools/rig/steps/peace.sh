#!/bin/bash
# steps/peace.sh: the rig step `peace` (no protocol change, docs/DESIGN.md "Players": "The world leaves it alone"),
# sourced by steps.sh. A friend's stand-in is no one's fight, talk, crowd or threat here, and friends' weapons and spells
# pass through each other: no friendly actor of this game picks the stand-in as a combat target (the engine's own check is
# turned away), one made to fight it all the same is told to stop, a stand-in in a fight is taken out of it, but an enemy
# of the players this game runs fights the friend here as it fights our player (its fight is this game's), our player's blows
# and spells on it make no hit, no crime and no fight, and whatever still takes health from it is given back at once.
# Not run in a game yet.
#
#   step_peace     the step
#   bash tools/rig/steps/peace.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# In each game (the game where the stand-in of the other player lives), both players near each other:
#   1. State: the five hooks are in (`peace`: hooks=target:1,talk:1,watch:1,flee:1,attack:1; one out is a FAIL), the stand-in is a
#      ghost to the engine (its part: ghost=1; the flag is kept on after each of its updates), it is in no fight and has
#      no combat target of its own.
#   2. Friendly fire: the game's player is given an Iron Sword (`actions equip`, set-up), walks up to the stand-in with
#      its virtual pad (`walkto <stand-in>`; ending far from it is a rig fault), draws and swings PEACE_SWINGS times
#      (the pad's right trigger; no attack seen in its own game is a rig fault). Then the casts, only on a clear line:
#      spells pass through the ghost and hit whoever stands behind it, and in Riverwood (the run's scene) that is an
#      assault on a villager. `peace line <stand-in>` lists the living actors on the line from the player through the
#      stand-in, out 3000 u past it and 200 u wide; the step waits up to PEACE_CLEAR_WAIT s for it to clear (villagers
#      walk on), and skips the casts with a WARN if it does not. On a clear line: it readies Flames and casts it at the
#      stand-in (the right trigger held; no magicka spent is a rig fault), and casts Firebolt at it from the console (an
#      injected attack, as the harness injects attacks in combat tests). Then:
#        - nothing landed on the stand-in (hitsOn= and woundsOn= unchanged; one that landed is a WARN: the ghost flag let
#          it land, and its health was given back, which the next check proves);
#        - the stand-in is whole: alive (dead=0), not kneeling (bleedout=0), its health at its most (hp= within 1 of
#          hpMax=); a FAIL otherwise: the hit took what its friend's game alone may take;
#        - our player hit no one else (ourHitsElsewhere= unchanged; a WARN otherwise: a blow or spell went through the
#          stand-in into a person of this game; that actor and the guards' alarm are calmed from the console);
#        - our player's bounty is unchanged: a FAIL when it rose with no one else hit (the stand-in's doing), a WARN when
#          someone else was hit (the bystander's assault, not the stand-in's); paid back either way;
#        - the stand-in is in no fight, and no actor of the game fights it (`peace targeting`: targeting=0; a guard or
#          townsperson turned on it is a FAIL). The effects refused on it (magicOn=) are said.
#   3. A creature: the game's console places a wolf (PEACE_CREATURE, hostile to everyone) at the stand-in (set-up; the
#      game's player is given PEACE_HEALTH health for it, and after, its wounds are healed (restoreav) before the
#      modifier is taken back, so the bites never leave it at 0: on the host a death would load a save) and finds it
#      (`peace find`, the nearest living one; none is a rig fault), given PEACE_WOLF_HEALTH health (console modav,
#      set-up: Riverwood's guards and hunters killed the unhurt ones within 6 s). For PEACE_WATCH s it is read each
#      second (by its id: another one found is a rig fault). The wolf is an enemy of the players this game runs
#      (StandInPeace's foes): it may fight the stand-in as it may our player, and the sweep never tells it to stop
#      (calmed= unchanged; risen is a FAIL). A wolf dead before the watch ends (Riverwood's hunters and guards) is a rig
#      fault: the watch proved nothing. Then the console makes it fight the stand-in (`<wolf>.startcombat <stand-in>`):
#      within PEACE_WAIT it has the stand-in as its target (its asking let through: foeAsksLet=). On our player instead
#      is a WARN (it chose ours); on neither is a FAIL (turned away as a friendly NPC would be); dead by then is a rig
#      fault. The other game has no actor fighting its stand-in (its copy's AI does not run), and the stand-in is whole
#      after it all (its blows pass through the ghost). The wolf is disabled and marked for deletion after.
#   4. An enemy turns on the friend who strikes it: the host's console places a wolf at its stand-in of the VM's player
#      (set-up; the host's player stays back and does not fight), both players given PEACE_HEALTH health. The VM finds
#      its copy of the wolf (`peace find`) and casts Firebolt at it from the console (an injected attack, up to
#      PEACE_FOE_CASTS, one a second) until the host's wolf has the VM's stand-in as its combat target, within PEACE_WAIT
#      after the last (a FAIL otherwise; turnedOn= in the host's `peace` counts the hits that turned it). The host's sweep
#      never told it to stop (calmed= unchanged), the VM's game took no hit twice (`playerhits` dupes= unchanged: its
#      blows land once, in the VM's game, through the copy), and the stand-in is whole. Undone as leg 3.
# Not on the rig yet: a guard's crime alarm at a stand-in's harmless swing in a town, a crowd for a brawl, a
# conversation an NPC starts (they are counted by kind in `peace`: talkAsked=, watchAsked=, fleeAsked=), the stand-in's
# own blows staggering an NPC, a stand-in in a fight taken out of it (standInsStopped=; no rig path puts one there yet).

PEACE_CREATURE=${PEACE_CREATURE:-00023ABE}            # Skyrim.esm's wolf (an actor base hostile to every player)
PEACE_WATCH=${PEACE_WATCH:-15}                        # s: the wolf is read each second this long
PEACE_WAIT=${PEACE_WAIT:-8}                           # s: for a wolf made to fight the stand-in to be on it
PEACE_FOE_CASTS=${PEACE_FOE_CASTS:-4}                 # Firebolts at most the friend casts at the enemy's copy
PEACE_FIND=${PEACE_FIND:-3000}                        # u: the wolf is looked for within this of the game's player
PEACE_REACH=${PEACE_REACH:-120}                       # u: the player walks to within this of the stand-in
PEACE_SWINGS=${PEACE_SWINGS:-3}                       # swings of the sword at the stand-in
PEACE_CLEAR_WAIT=${PEACE_CLEAR_WAIT:-12}              # s: for the cast line through the stand-in to clear
PEACE_HEALTH=${PEACE_HEALTH:-5000}                    # the health the player is given while the wolf is out
PEACE_WOLF_HEALTH=${PEACE_WOLF_HEALTH:-3000}          # the health the wolf is given (console modav) so the scene's guards cannot kill it first
PEACE_SWORD=${PEACE_SWORD:-00012EB7}                  # Iron Sword
PEACE_FLAMES=${PEACE_FLAMES:-00012FCD}                # Flames
PEACE_FIREBOLT=${PEACE_FIREBOLT:-00012FD0}            # Firebolt, cast from the console
PEACE_CRIME_FACTION=${PEACE_CRIME_FACTION:-000267EA}  # CrimeFactionWhiterun (Riverwood's hold): a bounty paid back

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# pc_head <peace reply>: the counts (before the first " | ")
pc_head() { echo "${1%% | *}"; }
# pc_standin <peace reply> <stand-in id>: that stand-in's part ("standin player=N id=ID ..."); nothing when not listed
pc_standin() { awk -v p="id=$2" 'BEGIN { RS = " [|] " } { sub(/\n$/, "") } $1 == "standin" && $3 == p { print; exit }' <<<"$1"; }
# pc_hooks_in <peace reply>: all five hooks in (target, talk, watch, flee, attack)
pc_hooks_in() { [ "$(tr ',' '\n' <<<"$(field hooks "$(pc_head "$1")")" | grep -c ':1$')" = 5 ]; }
# pc_turned <peace head>: askings about a stand-in turned away at the target check and the may-it-attack check together
pc_turned() { local t a; t=$(field targetRefused "$1"); a=$(field attackRefused "$1"); is_num "$t" || t=0; is_num "$a" || a=0; echo $((t + a)); }
# pc_found <peace find reply> <field>: a field of the actor found; nothing when none
pc_found() { [[ $1 == "actor id="* ]] && field "$2" "$1"; }
# pc_kind <byKind list> <kind>: how many of that kind ("attack:3,cast:1"), 0 when none
pc_kind() { local n; n=$(tr ',' '\n' <<<"$1" | sed -n "s/^$2://p" | head -1); echo "${n:-0}"; }
# pc_own <actions reply>: our player's part
pc_own() { echo "${1%% | *}"; }
# pc_rose <before> <after>: both numbers and the second larger
pc_rose() { is_num "$1" && is_num "$2" && _cmp "$2" ">" "$1"; }
# pc_same <before> <after>: both numbers and equal
pc_same() { is_num "$1" && is_num "$2" && _cmp "$2" "==" "$1"; }
# pc_whole <stand-in part>: alive, not kneeling, and its health at its most (within 1)
pc_whole() {
	local hp max; hp=$(field hp "$1"); max=$(field hpMax "$1")
	[ "$(field dead "$1")" = 0 ] && [ "$(field bleedout "$1")" != 1 ] && is_num "$hp" && is_num "$max" && _cmp "$hp" ">=" "$(awk -v m="$max" 'BEGIN { print m - 1 }')"
}
pc_whole_line() { echo "hp=$(field hp "$1")/$(field hpMax "$1") dead=$(field dead "$1") bleedout=$(field bleedout "$1") woundsOn=$(field woundsOn "$1") healthBack=$(field healthBack "$1")"; }
# pc_find <who> [<id>]: that game's `peace find` of the wolf base: that one wolf when an id is given, else the nearest
pc_find() { dc "$1" "peace find $PEACE_CREATURE $PEACE_FIND${2:+ $2}"; }
# pc_wolves <who>: the ids of every wolf of that game, comma-separated (nothing when none)
pc_wolves() { local ids; ids=$(field ids "$(dc "$1" "peace find $PEACE_CREATURE $PEACE_FIND all")"); [ "$ids" = - ] || echo "$ids"; }
# pc_new_wolf <who> <ids before>: a wolf of that game not among those before (the one a leg's placeatme made, or its copy):
# the rig once judged and undid an older wolf an earlier leg left, nearer than the new one
pc_new_wolf() { local id; for id in $(pc_wolves "$1" | tr ',' ' '); do [[ ",$2," == *",$id,"* ]] || { echo "$id"; return; }; done; }
pc_new_found() { [ -n "$(pc_new_wolf "$1" "$2")" ]; }
# pc_on_standin <who> [<id>]: that game's wolf has a stand-in as its combat target now
pc_on_standin() { [ "$(pc_found "$(pc_find "$1" "${2:-}")" targetStandIn)" = 1 ]; }
pc_off_standin() { ! pc_on_standin "$@"; }
pc_wolf_found() { [ -n "$(pc_found "$(pc_find "$1" "${2:-}")" id)" ]; }
pc_walk_over() { [[ $(dc "$1" walkto) == "not walking"* ]]; }
# pc_line_clear <who> <stand-in>: no living actor of that game on the line from its player through the stand-in
pc_line_clear() { [ "$(field clear "$(dc "$1" "peace line $2")")" = 1 ]; }
# pc_sid <who>: that game's stand-in of its friend, when placed; nothing otherwise
pc_sid() { placed "$1" && field standin "$(dc "$1" standins)"; }
# pc_health_back <who>: the health given for the wolf taken back, its wounds healed first: current health is base +
# modifier - damage, so taking the modifier back from a bitten player could leave it at 0 or below, and dead (on the
# host, a death loads a save): steps.sh's shield_off.
pc_health_back() { shield_off "$1" "$PEACE_HEALTH"; }

# peace_state <who>: the hooks, and the stand-in a ghost in no fight
peace_state() {
	local g=$1 label="peace state ($1's game)" r sid part
	section "peace: the $g's game leaves its stand-in of the $(other "$g")'s player alone"
	r=$(dc "$g" peace)
	if pc_hooks_in "$r"; then pass "$label: the five hooks are in" "$(field hooks "$(pc_head "$r")")"
	else fail "$label: the five hooks are in" "$(field hooks "$(pc_head "$r")") (see the log's Peace: lines)"; fi
	sid=$(pc_sid "$g")
	if [ -z "$sid" ]; then rig_fault state "$label: a stand-in of the $(other "$g")'s player placed (set-up)" "$(dc "$g" standins | cut -c1-200)"; return; fi
	part=$(pc_standin "$r" "$sid")
	if [ "$(field ghost "$part")" = 1 ]; then pass "$label: the stand-in $sid is a ghost to the engine" "processGhost=$(field processGhost "$part") ghostSet=$(field ghostSet "$(pc_head "$r")")"
	else fail "$label: the stand-in $sid is a ghost to the engine" "${part:-no part for $sid}; ghostSet=$(field ghostSet "$(pc_head "$r")") noProcess=$(field noProcess "$(pc_head "$r")")"; fi
	if [ "$(field inCombat "$part")" = 0 ] && [ "$(field combatTarget "$part")" = 00000000 ]; then pass "$label: the stand-in is in no fight and picks no target" "inCombat=0 combatTarget=00000000"
	else fail "$label: the stand-in is in no fight and picks no target" "inCombat=$(field inCombat "$part") combatTarget=$(field combatTarget "$part") standInsStopped=$(field standInsStopped "$(pc_head "$r")")"; fi
}

# peace_fire <who>: that game's player strikes its stand-in of the other player with a sword, Flames and Firebolt
peace_fire() {
	local g=$1 label="peace fire ($1's player strikes its stand-in)" sid r d p0 p1 s0 s1 o0 o1 a0 a1 m0="-" m1="-" b0 b1 h0 h1 t cast=1 hit
	section "peace: the $g's player strikes its stand-in of the $(other "$g")'s player (friendly fire off)"
	sid=$(pc_sid "$g")
	if [ -z "$sid" ]; then rig_fault state "$label: a stand-in to strike (set-up)" "$(dc "$g" standins | cut -c1-200)"; return; fi
	r=$(dc "$g" "actions equip right $PEACE_SWORD")
	[[ $r == equipped* || $r == asked* ]] || { rig_fault state "$label: the $g's player holds a sword (set-up)" "actions equip refused: $r"; return; }
	r=$(dc "$g" "walkto $sid 0.5 $PEACE_REACH 20")
	[[ $r == walking* ]] || { rig_fault input "$label: the $g's player walks up to the stand-in" "walkto refused: $r"; return; }
	wait_until 25 pc_walk_over "$g"
	still "$g"; sleep 1
	d=$(dist2 "$(pos_of "$g")" "$(standin_at "$g")")
	if ! is_num "$d" || [ "$d" -gt $((PEACE_REACH * 2)) ]; then rig_fault walk "$label: the $g's player walks up to the stand-in" "it ended ${d:-?} u from it"; return; fi
	say "peace: the $g's player is $d u from the stand-in $sid"

	p0=$(dc "$g" peace); s0=$(pc_standin "$p0" "$sid"); o0=$(pc_own "$(dc "$g" actions)")
	b0=$(field bounty "$(pc_head "$p0")"); h0=$(field ourHitsElsewhere "$(pc_head "$p0")")
	# the sword: drawn, swung
	dc "$g" 'pad button x 100' >/dev/null; sleep 1.5
	for ((t = 0; t < PEACE_SWINGS; t++)); do dc "$g" 'pad trigger r 1 150' >/dev/null; sleep 1; done
	o1=$(pc_own "$(dc "$g" actions)")
	a0=$(pc_kind "$(field seen "$o0")" attack); a1=$(pc_kind "$(field seen "$o1")" attack)
	if ! pc_rose "$a0" "$a1"; then
		rig_fault input "$label: the $g's player swings" "its game shows no attack (attack $a0 -> $a1; seen=$(field seen "$o1"))"
		dc "$g" 'pad button x 100' >/dev/null; still "$g"; return
	fi
	# The casts pass through the ghost: only on a line no one of this game stands on (a villager behind it would be hit).
	if ! wait_until "$PEACE_CLEAR_WAIT" pc_line_clear "$g" "$sid"; then
		cast=0
		warn "$label: the cast line through the stand-in is clear" "people of this game on it for $PEACE_CLEAR_WAIT s ($(dc "$g" "peace line $sid" | cut -c1-200)): Flames and Firebolt skipped (they would pass through the stand-in into them)"
	fi
	if [ "$cast" = 1 ]; then
		# Flames, held on it; then Firebolt from the console
		r=$(dc "$g" "actions equip right $PEACE_FLAMES")
		[[ $r == equipped* || $r == asked* ]] || { rig_fault state "$label: the $g's player readies Flames (set-up)" "actions equip refused: $r"; dc "$g" 'pad button x 100' >/dev/null; return; }
		sleep 1
		m0=$(field magickaSpent "$(pc_own "$(dc "$g" actions)")")
		dc "$g" 'pad trigger r 1 2500' >/dev/null; sleep 1
		m1=$(field magickaSpent "$(pc_own "$(dc "$g" actions)")")
		if ! pc_rose "$m0" "$m1"; then
			rig_fault input "$label: the $g's player casts Flames at the stand-in" "no magicka spent ($m0 -> $m1)"
			dc "$g" 'pad button x 100' >/dev/null; still "$g"; return
		fi
		r=$(dc "$g" "console player.cast $PEACE_FIREBOLT $sid instant")
		[ "$r" = ran ] || { rig_fault input "$label: the $g's player casts Firebolt at the stand-in (console: an injected attack)" "the console refused: $r"; dc "$g" 'pad button x 100' >/dev/null; return; }
		sleep 2
	fi
	dc "$g" 'pad button x 100' >/dev/null; still "$g"
	sleep 1  # a sweep, for the counts below

	p1=$(dc "$g" peace); s1=$(pc_standin "$p1" "$sid"); b1=$(field bounty "$(pc_head "$p1")"); h1=$(field ourHitsElsewhere "$(pc_head "$p1")")
	if pc_same "$(field hitsOn "$s0")" "$(field hitsOn "$s1")" && pc_same "$(field woundsOn "$s0")" "$(field woundsOn "$s1")"; then
		pass "$label: nothing landed on the stand-in (hitsOn=, woundsOn=)" "hitsOn=$(field hitsOn "$s1") woundsOn=$(field woundsOn "$s1"); swings $a0 -> $a1, magicka $m0 -> $m1, casts=$cast"
	else
		warn "$label: nothing landed on the stand-in (hitsOn=, woundsOn=)" "hitsOn=$(field hitsOn "$s0") -> $(field hitsOn "$s1"), woundsOn=$(field woundsOn "$s0") -> $(field woundsOn "$s1") (healthBack=$(field healthBack "$s1")): the ghost flag let them land; its health given back (next check)"
	fi
	if pc_whole "$s1"; then pass "$label: the stand-in is whole after it (alive, standing, health full)" "$(pc_whole_line "$s1")"
	else fail "$label: the stand-in is whole after it (alive, standing, health full)" "$(if [ -n "$s1" ]; then pc_whole_line "$s1"; else echo "no part for $sid"; fi): the hits took what only its friend's game may take"; fi
	say "peace: effects on the stand-in refused (magicOn=): $(field magicOn "$s0") -> $(field magicOn "$s1")"
	hit=0
	if pc_rose "$h0" "$h1"; then
		hit=1
		warn "$label: our player hit no one but the stand-in" "ourHitsElsewhere=$h0 -> $h1 (the last $(field lastHitElsewhere "$(pc_head "$p1")")): a blow or spell went through the stand-in into a person of this game; it and the guards' alarm calmed from the console (later steps may still meet them hostile)"
		dc "$g" "console $(field lastHitElsewhere "$(pc_head "$p1")").stopcombat" >/dev/null
		dc "$g" 'console player.scaonactor' >/dev/null
	fi
	if is_num "$b0" && [ "$b0" = "$b1" ]; then pass "$label: the $g's player has no bounty for it" "bounty=$b1"
	elif [ "$hit" = 1 ]; then
		warn "$label: the $g's player has no bounty for it" "bounty=$b0 -> $b1 for the person of this game it hit, not the stand-in (paid back)"
		dc "$g" "console player.paycrimegold 0 0 $PEACE_CRIME_FACTION" >/dev/null
	else
		fail "$label: the $g's player has no bounty for it" "bounty=$b0 -> $b1 with no one else hit (paid back)"
		dc "$g" "console player.paycrimegold 0 0 $PEACE_CRIME_FACTION" >/dev/null
	fi
	if [ "$(field inCombat "$s1")" = 0 ]; then pass "$label: the stand-in is in no fight after it" "inCombat=0 combatTarget=$(field combatTarget "$s1")"
	else fail "$label: the stand-in is in no fight after it" "${s1:-no part for $sid}"; fi
	r=$(dc "$g" 'peace targeting')
	if [ "$(field targeting "$r")" = 0 ]; then pass "$label: no actor of the $g's game fights the stand-in after it" "$r"
	else fail "$label: no actor of the $g's game fights the stand-in after it" "$(cut -c1-240 <<<"$r")"; fi
}

# peace_creature_undo <who> <wolf>: the wolf gone, the player's health as it was (wounds healed first)
peace_creature_undo() {
	[ -n "$2" ] && { dc "$1" "console $2.disable" >/dev/null; dc "$1" "console $2.markfordelete" >/dev/null; }
	pc_health_back "$1"
	still "$1"
	say "peace: the $1's wolf ${2:-(none)} disabled and marked for deletion, the player's wounds healed and its health taken back (set-up undone; $(field hp "$(pc_own "$(dc "$1" actions)")"))"
}

# peace_creature <who>: a wolf placed at that game's stand-in, read, then made to fight it
peace_creature() {
	local g=$1 o label="peace creature ($1's game: a wolf at its stand-in)" sid r wid c0 c1 c2 c3 picked=0 onus=0 i f part before
	o=$(other "$g")
	section "peace: a wolf at the $g's stand-in of the $o's player"
	sid=$(pc_sid "$g")
	if [ -z "$sid" ]; then rig_fault state "$label: a stand-in to place the wolf at (set-up)" "$(dc "$g" standins | cut -c1-200)"; return; fi
	shield_on "$g" "$PEACE_HEALTH" >/dev/null
	if [ "$SHIELD_SAID" != ran ]; then rig_fault input "$label: the $g's player given $PEACE_HEALTH health (set-up)" "the console refused modav"; return; fi
	c0=$(pc_head "$(dc "$g" peace)")
	before=$(pc_wolves "$g")
	r=$(dc "$g" "console $sid.placeatme $PEACE_CREATURE 1")
	if [ "$r" != ran ] || ! wait_until 5 pc_new_found "$g" "$before"; then
		rig_fault state "$label: a wolf placed at the stand-in (set-up)" "console: $r; wolves before: ${before:-none}, now: $(pc_wolves "$g")"
		peace_creature_undo "$g" ""; return
	fi
	# the wolf this leg placed: one not there before (a nearer one an earlier leg left is not it)
	wid=$(pc_new_wolf "$g" "$before")
	# it must outlive the watch: Riverwood's guards and hunters killed the last run's within 6 s; given
	# PEACE_WOLF_HEALTH, and read by its own id (a corpse of the same base, or another wolf, is not it)
	dc "$g" "console $wid.modav health $PEACE_WOLF_HEALTH" >/dev/null
	say "peace: the $g's console placed the wolf $wid at the stand-in $sid (set-up; the $g's player has +$PEACE_HEALTH health)"

	# the watch: it never picks the stand-in (a dead wolf proves nothing)
	for ((i = 0; i < PEACE_WATCH; i++)); do
		f=$(pc_find "$g" "$wid")
		if [ "$(pc_found "$f" dead)" = 1 ] || [ "$(pc_found "$f" id)" != "$wid" ]; then
			rig_fault state "$label: the wolf lives through the watch" "dead or gone after $i of $PEACE_WATCH s (the scene's hunters or guards?): the watch proves nothing; $f"
			peace_creature_undo "$g" "$wid"; return
		fi
		[ "$(pc_found "$f" targetStandIn)" = 1 ] && picked=$((picked + 1))
		[ "$(pc_found "$f" target)" = 00000014 ] && onus=1
		sleep 1
	done
	c1=$(pc_head "$(dc "$g" peace)")
	say "peace: in $PEACE_WATCH s the wolf fought the $g's player: $onus; the target and attack checks turned away $(pc_turned "$c0") -> $(pc_turned "$c1") (attackRefused $(field attackRefused "$c0") -> $(field attackRefused "$c1")), the sweep told $(field calmed "$c0") -> $(field calmed "$c1") to stop"
	if [ "$picked" = 0 ] && pc_same "$(field calmed "$c0")" "$(field calmed "$c1")"; then
		say "$label: the wolf never went for the stand-in in $PEACE_WATCH s: whether the sweep lets its fight be is judged below, once it is made to"
	elif pc_same "$(field calmed "$c0")" "$(field calmed "$c1")"; then
		pass "$label: the wolf, an enemy this game runs, is never told to stop fighting in $PEACE_WATCH s" "on the stand-in in $picked of $PEACE_WATCH reads, on our player: $onus; foes=$(field foes "$c1") foeAsksLet=$(field foeAsksLet "$c1")"
	else
		fail "$label: the wolf, an enemy this game runs, is never told to stop fighting in $PEACE_WATCH s" "calmed $(field calmed "$c0") -> $(field calmed "$c1") (on the stand-in in $picked reads; foes=$(field foes "$c1")): the sweep stopped an enemy's fight with the friend"
	fi

	# made to fight it
	c2=$(pc_head "$(dc "$g" peace)")
	r=$(dc "$g" "console $wid.startcombat $sid")
	if [ "$r" != ran ]; then
		rig_fault input "$label: the console makes the wolf fight the stand-in" "the console refused startcombat: $r"
	else
		sleep 1
		if wait_until "$PEACE_WAIT" pc_on_standin "$g" "$wid"; then
			c3=$(pc_head "$(dc "$g" peace)")
			pass "$label: a wolf made to fight the stand-in fights it within $PEACE_WAIT s (an enemy's fight with the friend)" "foeAsksLet $(field foeAsksLet "$c2") -> $(field foeAsksLet "$c3"), calmed $(field calmed "$c2") -> $(field calmed "$c3")"
			if pc_same "$(field calmed "$c2")" "$(field calmed "$c3")"; then pass "$label: the sweep never told it to stop that fight" "calmed=$(field calmed "$c3")"
			else fail "$label: the sweep never told it to stop that fight" "calmed $(field calmed "$c2") -> $(field calmed "$c3")"; fi
		else
			f=$(pc_find "$g" "$wid"); c3=$(pc_head "$(dc "$g" peace)")
			if [ "$(pc_found "$f" dead)" = 1 ]; then
				rig_fault state "$label: a wolf made to fight the stand-in fights it within $PEACE_WAIT s" "the wolf died first: $f"
			elif [ "$(pc_found "$f" target)" = 00000014 ]; then
				warn "$label: a wolf made to fight the stand-in fights it within $PEACE_WAIT s" "it fights our player instead (its pick): $f"
			else
				fail "$label: a wolf made to fight the stand-in fights it within $PEACE_WAIT s" "$f; $(grep -o 'foes=[0-9]*\|foeAsksLet=[0-9]*\|calmed=[0-9]*\|targetRefused=[0-9]*\|attackRefused=[0-9]*' <<<"$c3" | tr '\n' ' ')"
			fi
		fi
	fi
	expect_zero "$label: no actor of the $o's game fights its stand-in either (targeting=)" "$(field targeting "$(dc "$o" 'peace targeting')")"
	part=$(pc_standin "$(dc "$g" peace)" "$sid")
	if pc_whole "$part"; then pass "$label: the stand-in is whole after the wolf (alive, standing, health full)" "$(pc_whole_line "$part")"
	else fail "$label: the stand-in is whole after the wolf (alive, standing, health full)" "$(if [ -n "$part" ]; then pc_whole_line "$part"; else echo "no part for $sid"; fi)"; fi

	peace_creature_undo "$g" "$wid"
}

# peace_foe <runner>: a wolf the runner's game runs, placed at its stand-in of the other's player; the other's player
# strikes its copy of it (Firebolt from the console) and the runner's wolf turns on that player's stand-in
PEACE_AIM_TRIES=${PEACE_AIM_TRIES:-4}      # the striker's aim at the wolf copy before each cast, tries
PEACE_CAST_REACH=${PEACE_CAST_REACH:-200}  # u: ... from this near

# pc_foe_counts <runner> <striker> <peace head before|-> <peace head after|-> [before|after]: said, for the leg's reading: the runner's
# turn counters (a friend's applied hit asks TurnOn: turnAsked=, and why nothing was done), the runner's NPC hits in
# and the striker's hits sent (whether the Firebolts reached the runner at all)
pc_foe_counts() {
	local k t=""
	for k in turnedOn turnAsked turnNoStandIn turnNoFoe turnAlready foeAsksLet; do t="$t $k $(field "$k" "$3") -> $(field "$k" "$4")"; done
	[ -n "$t" ] && [ "$3" = - ] && t=""
	say "peace foe ${5:-after}: the $1's peace:$t; the $1's npcs: $(dc "$1" npcs | grep -o 'hitsIn[A-Za-z]*=[0-9]*' | tr '\n' ' ')the $2's npcs: $(dc "$2" npcs | grep -o '\(hitsSent\|hitsApplied\|hitsRefused\|hitsLost\|givenBack\|takenBack\)=[0-9]*' | tr '\n' ' ')"
}

peace_foe() {
	local g=$1 o label sid wid cid r c0 c1 d0 d1 i on=0 cast=0 part gb ob
	o=$(other "$g"); label="peace foe ($1's wolf, struck by the $o's player)"
	section "peace: an enemy the $g's game runs turns on the $o's player, who strikes it"
	sid=$(pc_sid "$g")
	if [ -z "$sid" ]; then rig_fault state "$label: a stand-in to place the wolf at (set-up)" "$(dc "$g" standins | cut -c1-200)"; return; fi
	shield_on "$g" "$PEACE_HEALTH" >/dev/null
	if [ "$SHIELD_SAID" != ran ]; then rig_fault input "$label: the $g's player given $PEACE_HEALTH health (set-up)" "the console refused modav"; return; fi
	shield_on "$o" "$PEACE_HEALTH" >/dev/null
	c0=$(pc_head "$(dc "$g" peace)")
	pc_foe_counts "$g" "$o" - - before
	# the wolf this leg places, and its copy: those new since (the rig judged and undid an older wolf leg 3 left once)
	gb=$(pc_wolves "$g"); ob=$(pc_wolves "$o")
	r=$(dc "$g" "console $sid.placeatme $PEACE_CREATURE 1")
	if [ "$r" != ran ] || ! wait_until 5 pc_new_found "$g" "$gb"; then
		rig_fault state "$label: a wolf placed at the stand-in (set-up)" "console: $r; wolves before: ${gb:-none}, now: $(pc_wolves "$g")"
		peace_creature_undo "$g" ""; pc_health_back "$o"; return
	fi
	wid=$(pc_new_wolf "$g" "$gb")
	dc "$g" "console $wid.modav health $PEACE_WOLF_HEALTH" >/dev/null
	say "peace: the $g's console placed the wolf $wid at its stand-in $sid of the $o's player (set-up; the $g's player stays back)"
	if ! wait_until 10 pc_new_found "$o" "$ob"; then
		rig_fault state "$label: the $o shows a copy of the wolf" "wolves before: ${ob:-none}, now: $(pc_wolves "$o")"
		peace_creature_undo "$g" "$wid"; pc_health_back "$o"; return
	fi
	cid=$(pc_new_wolf "$o" "$ob")
	# The copy is given the wolf's health too (set-up): a hit the striker's game judges a killing one is applied as a kill
	# (gate030y: its copy at base health died to a 38-point Firebolt, and the runner took 3022 of 3022), so the wolf died
	# at the first cast and could never turn.
	dc "$o" "console $cid.modav health $PEACE_WOLF_HEALTH" >/dev/null
	d0=$(field dupes "$(dc "$o" playerhits)")
	# The console's Cast takes the source as its third word (instant: the caster a script's Spell.Cast uses); without it
	# the compiler turns the command away ("Missing parameter", clock.sh step 7) and nothing is cast. The rig cast
	# none and failed the leg "after 1 hit(s)": with no cast sent the wolf had no reason to turn, a rig fault alone.
	pc_foe_counts "$g" "$o" - - "before the cast"
	say "peace foe: the $o's damage on its copy $cid before the casts: $(dc "$o" "damage on $cid" | cut -c1-240)"
	# The console's cast fires an aimed spell where the caster's crosshair is (+351660), whatever its target word: before
	# each cast the striker walks to within PEACE_CAST_REACH of the copy and aims until its crosshair is on it (lookat on=,
	# damage.sh's dm_near, side-steps by dm_clear_line), PEACE_AIM_TRIES at most: a RIG fault when it never is (a cast
	# that misses proves nothing). Our turn path is shown only by a hit that landed: the striker's hitsSent= and the
	# runner's turnAsked= up. A wolf on the stand-in with no such hit (its own pick) is a WARN: the path not exercised.
	local hs0 ta0 aimed landed=0 self=0 k
	hs0=$(field hitsSent "$(dc "$o" npcs)"); ta0=$(field turnAsked "$c0")
	# A wolf already on the stand-in before any cast (its own pick, gate030y peace2) is pointed at the runner's player first
	# (console startcombat, set-up), so the casts can show our turn
	if pc_on_standin "$g" "$wid"; then
		dc "$g" "console $wid.startcombat player" >/dev/null; sleep 2
		say "peace foe: the $g's wolf $wid picked the $o's stand-in before any cast: pointed at the $g's player from the console (set-up); on the stand-in now: $(pc_on_standin "$g" "$wid" && echo yes || echo no)"
	fi
	for ((i = 1; i <= PEACE_FOE_CASTS; i++)); do
		if pc_on_standin "$g" "$wid"; then on=1; [ "$cast" = 0 ] && self=1; break; fi
		aimed=0
		if declare -F dm_near >/dev/null; then
			for ((k = 1; k <= PEACE_AIM_TRIES; k++)); do
				DM_LOOK=aim dm_near "$o" "$cid" "$PEACE_CAST_REACH"
				[ "$(field on "$DM_AIM")" = "$cid" ] && { aimed=1; break; }
				dm_clear_line "$o" "$cid" >/dev/null 2>&1 || true
				[ "$(field on "$DM_AIM")" = "$cid" ] && { aimed=1; break; }
			done
			say "peace foe: the $o's aim before cast $i ($k tries): $(cut -c1-160 <<<"${DM_AIM:-}")"
		fi
		if [ "$aimed" != 1 ]; then rig_fault input "$label: the $o's crosshair on its copy $cid before cast $i (lookat on=, $PEACE_AIM_TRIES tries)" "$(cut -c1-200 <<<"${DM_AIM:-no aim}")"; break; fi
		r=$(dc "$o" "console player.cast $PEACE_FIREBOLT $cid instant")
		[ "$r" = ran ] || { rig_fault input "$label: the $o's player casts Firebolt at its copy $cid (console: an injected attack)" "the console refused: $r"; break; }
		cast=$i
		sleep 1
		if pc_on_standin "$g" "$wid"; then on=1; break; fi
	done
	[ "$on" = 1 ] || [ "$cast" = 0 ] || { wait_until "$PEACE_WAIT" pc_on_standin "$g" "$wid" && on=1; }
	c1=$(pc_head "$(dc "$g" peace)")
	say "peace foe: the $o's damage on its copy $cid after the casts: $(dc "$o" "damage on $cid" | cut -c1-240)"
	pc_foe_counts "$g" "$o" "$c0" "$c1"
	is_num "$hs0" && is_num "$ta0" && [ "$(field hitsSent "$(dc "$o" npcs)")" -gt "$hs0" ] 2>/dev/null && [ "$(field turnAsked "$c1")" -gt "$ta0" ] 2>/dev/null && landed=1
	if [ "$on" = 1 ] && [ "$landed" != 1 ]; then
		warn "$label: the $g's wolf turns on the $o's stand-in: turn path not exercised" "$([ "$self" = 1 ] && echo "it was on the stand-in before any cast (its own pick)" || echo "on it after $cast cast(s) with no hit landed"): hitsSent ${hs0:-?} -> $(field hitsSent "$(dc "$o" npcs)"), turnAsked ${ta0:-?} -> $(field turnAsked "$c1")"
		on=judged
	fi
	if [ "$on" = 1 ]; then
		pass "$label: the $g's wolf turns on the $o's stand-in after $cast hit(s)" "turnedOn $(field turnedOn "$c0") -> $(field turnedOn "$c1"), foeAsksLet $(field foeAsksLet "$c0") -> $(field foeAsksLet "$c1")"
	elif [ "$cast" = 0 ]; then
		say "$label: no Firebolt cast, so nothing to turn the wolf: not judged (the rig fault above)"
	elif [ "$on" = judged ]; then
		:
	else
		fail "$label: the $g's wolf turns on the $o's stand-in after $cast hit(s)" "$(pc_find "$g" "$wid"); turnedOn $(field turnedOn "$c0") -> $(field turnedOn "$c1") foes=$(field foes "$c1") attackRefused=$(field attackRefused "$c1")"
	fi
	if [ "$on" != 1 ] && pc_same "$(field calmed "$c0")" "$(field calmed "$c1")"; then say "$label: the wolf fought no stand-in after a hit: the sweep had no such fight to stop, not judged"
	elif pc_same "$(field calmed "$c0")" "$(field calmed "$c1")"; then pass "$label: the $g's sweep never told it to stop" "calmed=$(field calmed "$c1")"
	else fail "$label: the $g's sweep never told it to stop" "calmed $(field calmed "$c0") -> $(field calmed "$c1")"; fi
	sleep 3  # its bites, if any
	d1=$(field dupes "$(dc "$o" playerhits)")
	if pc_same "$d0" "$d1"; then pass "$label: the $o's game took no hit twice (playerhits dupes=)" "dupes=$d1"
	else fail "$label: the $o's game took no hit twice (playerhits dupes=)" "dupes $d0 -> $d1"; fi
	part=$(pc_standin "$(dc "$g" peace)" "$sid")
	if pc_whole "$part"; then pass "$label: the stand-in is whole after the wolf (its bites pass through it here)" "$(pc_whole_line "$part")"
	else fail "$label: the stand-in is whole after the wolf (its bites pass through it here)" "$(if [ -n "$part" ]; then pc_whole_line "$part"; else echo "no part for $sid"; fi)"; fi
	peace_creature_undo "$g" "$wid"
	pc_health_back "$o"
}

step_peace() {
	local g
	for g in host vm; do still $g; done
	for g in vm host; do leg peace_state "$g"; done
	for g in vm host; do leg peace_fire "$g"; done
	for g in vm host; do leg peace_creature "$g"; done
	leg peace_foe host
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init peacetest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }

	# a reply in the format the plugin writes (StandInPeace::Command, RemotePlayers::Peace)
	R='peace hooks=target:1,talk:1,watch:1,flee:1,attack:1 targetAsked=12 targetRefused=9 talkAsked=3 talkRefused=1 watchAsked=0 watchRefused=0 fleeAsked=0 fleeRefused=0 attackAsked=40 attackRefused=6 sweeps=40 calmed=1 givenUp=0 targeting=0 standInsFighting=0 standInsStopped=0 lastStandInStopped=00000000 book=1 bookGivenUp=0 lastAsker=0001A68A lastAsk=target lastStandIn=FF0008AE lastCalmed=FF000900 lastCalmedFrom=FF0008AE ghostSet=2 noProcess=0 bounty=0 ourHitsElsewhere=1 lastHitElsewhere=0001A68A | standin player=2 id=FF0008AE ghost=1 processGhost=1 inCombat=0 combatTarget=00000000 crimeFaction=00000000 hp=120.0 hpMax=120.0 dead=0 bleedout=0 hitsOn=0 woundsOn=0 healthBack=0.0 magicOn=3 blows=0 magicRefused=1 | standin player=12 id=FF0008B0 ghost=0 processGhost=-1 inCombat=1 combatTarget=00000014 crimeFaction=00000000 hp=80.5 hpMax=120.0 dead=0 bleedout=1 hitsOn=2 woundsOn=2 healthBack=39.5 magicOn=0 blows=0 magicRefused=0'
	t "head: the counts only" "$(field hitsOn "$(pc_head "$R")")" ""
	t "head: bounty" "$(field bounty "$(pc_head "$R")")" 0
	t "head: our hits elsewhere" "$(field ourHitsElsewhere "$(pc_head "$R")")" 1
	t "hooks: all in" "$(pc_hooks_in "$R" && echo yes)" yes
	t "hooks: one out" "$(pc_hooks_in "${R/flee:1/flee:0}" || echo no)" no
	t "hooks: the attack check out" "$(pc_hooks_in "${R/attack:1/attack:0}" || echo no)" no
	t "hooks: an older build's four are not all" "$(pc_hooks_in "${R/,attack:1/}" || echo no)" no
	t "turned: target and attack together" "$(pc_turned "$(pc_head "$R")")" 15
	t "turned: an older build's target alone" "$(pc_turned 'peace targetRefused=4 calmed=0')" 4
	t "turned: none read is 0" "$(pc_turned 'peace calmed=0')" 0
	t "standin: that one's part" "$(field magicOn "$(pc_standin "$R" FF0008AE)")" 3
	t "standin: the other's" "$(field hitsOn "$(pc_standin "$R" FF0008B0)")" 2
	t "standin: none not listed" "$(pc_standin "$R" FF0008AF)" ""
	t "whole: full health, standing" "$(pc_whole "$(pc_standin "$R" FF0008AE)" && echo yes)" yes
	t "whole: not when hurt and kneeling" "$(pc_whole "$(pc_standin "$R" FF0008B0)" || echo no)" no
	t "whole: not when dead" "$(pc_whole 'standin hp=120.0 hpMax=120.0 dead=1 bleedout=0' || echo no)" no
	t "whole: within 1 of its most" "$(pc_whole 'standin hp=119.5 hpMax=120.0 dead=0 bleedout=0' && echo yes)" yes
	t "whole: kneeling with full health is not" "$(pc_whole 'standin hp=120.0 hpMax=120.0 dead=0 bleedout=1' || echo no)" no
	t "whole: no reading is not" "$(pc_whole '' || echo no)" no
	t "found: a field" "$(pc_found 'actor id=FF000900 base=00023ABE dist=120 dead=0 combat=1 target=FF0008AE targetStandIn=1' targetStandIn)" 1
	t "found: none" "$(pc_found 'actor none (no 00023ABE within 3000)' id)" ""
	t "kind: counted" "$(pc_kind 'attack:3,power:1' attack)" 3
	t "kind: none" "$(pc_kind 'cast:1' attack)" 0
	t "kind: not power for attack" "$(pc_kind 'power:4' attack)" 0
	t "rose" "$(pc_rose 1 2 && echo yes)" yes
	t "rose: not equal" "$(pc_rose 2 2 || echo no)" no
	t "rose: decimals" "$(pc_rose 10.0 30.5 && echo yes)" yes
	t "rose: not a number" "$(pc_rose '' 3 || echo no)" no
	t "same" "$(pc_same 2 2 && echo yes)" yes
	t "same: not a number" "$(pc_same '' '' || echo no)" no

	# The VM's game faked, as the plugin would answer. FP_MODE: ok, nohooks (a hook out), noghost, fighting (the
	# stand-in in a fight from the start), nostandin (the rig's), far (the walk ends far: the rig's), noswing (no attack
	# seen: the rig's), hit (a blow lands, no health lost: a WARN), wound (a blow takes health, given back: a WARN), hurt
	# (a blow takes health that stays lost: a WARN and a FAIL), kneel (brought to its knees: a WARN and a FAIL), blocked
	# (a villager on the cast line throughout: the casts skipped, a WARN), bystander (the Firebolt passes through into a
	# villager: a bounty, two WARNs), bounty (a bounty with no one else hit: a FAIL), fight (the stand-in fights after: a
	# FAIL), targeted (a guard fights it after: a FAIL); for the wolf: picked (the wolf picks it twice, as an enemy may),
	# calmed (the sweep stops the enemy's fight: a FAIL), refused (startcombat turned away: a FAIL), ours (after
	# startcombat it fights our player: a WARN), noplace (the rig's), copyfights (the host's game has an actor fighting
	# its stand-in: a FAIL), wolfdead (killed during the watch: the rig's), wolfbites (the wolf hurts the stand-in: a
	# FAIL); for the foe (peace_foe vm, the host's player strikes its copy): notturned (never on the stand-in: a FAIL),
	# calmfoe (the sweep stops it: a FAIL), dupes (the host's game takes a hit twice: a FAIL), nocopy (the rig's).
	# FP_SHOW_HEALTH=1 adds the player's health commands in order.
	fake_peace() {
		FP=$d/fp.$RANDOM; mkdir -p "$FP"; FP_MODE=$1
		local f; for f in hits wounds magic bounty attack magicka refused calmed placed finds forced fighting elsewhere kneel struck dupes; do echo 0 > "$FP/$f"; done
		echo 100.0 > "$FP/hp"; : > "$FP/health"
		[ "$FP_MODE" = fighting ] && echo 1 > "$FP/fighting"
		fp_inc() { echo $(( $(cat "$FP/$1") + ${2:-1} )) > "$FP/$1"; }
		dc() { local hooks=1 ghost=1 tgt ts n targeting=0 dead=0; case "$1 $2" in
			"vm standins") if [ "$FP_MODE" = nostandin ]; then echo "players=1 standins=0 leaving=0 | player 1 standin=00000000 placed=0 at=none"
				else echo "players=1 standins=1 leaving=0 | player 1 standin=FF0008AE placed=1 dressed=1 at=(100,200,0) heading=0.000"; fi ;;
			"vm where") if [ "$FP_MODE" = far ]; then echo "cell=0000A1B2 world=0000003C pos=(100,900,0) modal=0"; else echo "cell=0000A1B2 world=0000003C pos=(100,120,0) modal=0"; fi ;;
			"vm peace")
				[ "$FP_MODE" = nohooks ] && hooks=0; [ "$FP_MODE" = noghost ] && ghost=0
				echo "peace turnAsked=$(cat "$FP/struck") hooks=target:1,talk:1,watch:1,flee:1,attack:$hooks targetAsked=20 targetRefused=0 attackAsked=40 attackRefused=$(cat "$FP/refused") sweeps=10 calmed=$(cat "$FP/calmed") givenUp=0 targeting=0 standInsFighting=$(cat "$FP/fighting") standInsStopped=0 lastStandInStopped=00000000 book=0 ghostSet=$ghost noProcess=0 bounty=$(cat "$FP/bounty") ourHitsElsewhere=$(cat "$FP/elsewhere") lastHitElsewhere=0001A68A foes=1 foeAsksLet=$(cat "$FP/forced") turnedOn=$(cat "$FP/struck") lastTurnedOn=FF000900 | standin player=1 id=FF0008AE ghost=$ghost processGhost=$ghost inCombat=$(cat "$FP/fighting") combatTarget=00000000 crimeFaction=00000000 hp=$(cat "$FP/hp") hpMax=100.0 dead=0 bleedout=$(cat "$FP/kneel") hitsOn=$(cat "$FP/hits") woundsOn=$(cat "$FP/wounds") healthBack=0.0 magicOn=$(cat "$FP/magic") blows=0 magicRefused=0" ;;
			"vm peace targeting") [ "$FP_MODE" = targeted ] && [ "$(cat "$FP/attack")" -gt 0 ] && targeting=1
				[ "$targeting" = 1 ] && echo "targeting=1 standInsFighting=0 | 0001A68A base=0001A68B standIn=FF0008AE dead=0" || echo "targeting=0 standInsFighting=0" ;;
			"host peace targeting") [ "$FP_MODE" = copyfights ] && echo "targeting=1 standInsFighting=0 | FF000901 base=00023ABE standIn=FF0008B2 dead=0" || echo "targeting=0 standInsFighting=0" ;;
			"vm peace line FF0008AE") if [ "$FP_MODE" = blocked ]; then echo "line clear=0 n=1 standIn=FF0008AE beyond=3000 width=200 | 0001A68A along=400"
				else echo "line clear=1 n=0 standIn=FF0008AE beyond=3000 width=200"; fi ;;
			# an older wolf, FF0008FF, is always there too (left by another leg): never the one judged
			"vm peace find 00023ABE 3000 all") if [ "$(cat "$FP/placed")" = 0 ]; then echo "actors base=00023ABE ids=FF0008FF"; else echo "actors base=00023ABE ids=FF0008FF,FF000900"; fi ;;
			"vm peace find 00023ABE 3000"|"vm peace find 00023ABE 3000 FF000900")
				if [ "$(cat "$FP/placed")" = 0 ]; then echo "actor none (no 00023ABE within 3000)"; return; fi
				fp_inc finds; n=$(cat "$FP/finds"); ts=0
				[ "$(cat "$FP/forced")" = 1 ] && ts=1
				[ "$(cat "$FP/struck")" -gt 0 ] && [ "$FP_MODE" != notturned ] && ts=1
				case "$FP_MODE" in
					picked) { [ "$n" = 3 ] || [ "$n" = 4 ]; } && ts=1 ;;
					calmed) [ "$n" = 5 ] && echo 1 > "$FP/calmed" ;;
					refused|ours) ts=0 ;;
					wolfdead) [ "$n" -ge 4 ] && dead=1 ;;
					wolfbites) echo 60.0 > "$FP/hp" ;;
				esac
				tgt=00000014; [ "$ts" = 1 ] && tgt=FF0008AE; [ "$FP_MODE" = refused ] && [ "$(cat "$FP/forced")" = 1 ] && tgt=00000000
				echo "actor id=FF000900 base=00023ABE dist=150 dead=$dead combat=1 target=$tgt targetStandIn=$ts" ;;
			"vm actions equip right "*) set -- $2; echo "equipped right $4 holds=$4" ;;
			"vm walkto FF0008AE "*) echo "walking to FF0008AE" ;;
			"vm walkto") echo "not walking; last: arrived" ;;
			"vm actions") echo "actions hooked=1 recording=1 heard=1 byKind=none sent=0 dropped=0 waiting=0 notOurs=0 last=none seen=attack:$(cat "$FP/attack") staminaSpent=0.0 magickaSpent=$(cat "$FP/magicka").0 right=00012EB7 left=00000000 ammo=00000000 voice=00000000 unnamed=0 bound=0 $([ "$(grep -c give "$FP/health")" -gt "$(grep -c take "$FP/health")" ] && echo hp=5100.0/5100.0 || echo hp=100.0/100.0) | magicHooks character=1 player=1" ;;
			"vm pad trigger r 1 150")
				[ "$FP_MODE" = noswing ] && { echo ok; return; }
				fp_inc attack
				case "$FP_MODE" in
					hit) fp_inc hits ;;
					wound) fp_inc hits; fp_inc wounds ;;
					hurt) fp_inc hits; fp_inc wounds; echo 70.0 > "$FP/hp" ;;
					kneel) fp_inc hits; fp_inc wounds; echo 1 > "$FP/kneel" ;;
					bounty) fp_inc bounty 40 ;;
					fight) echo 1 > "$FP/fighting" ;;
				esac; echo ok ;;
			"vm pad trigger r 1 2500") fp_inc magicka 20; fp_inc magic; echo ok ;;
			"vm console player.cast 00012FD0 FF0008AE instant") fp_inc magic; [ "$FP_MODE" = bystander ] && { fp_inc elsewhere; fp_inc bounty 40; }; echo ran ;;
			"vm console player.paycrimegold"*) echo 0 > "$FP/bounty"; echo ran ;;
			"vm console FF0008AE.placeatme 00023ABE 1") [ "$FP_MODE" = noplace ] || echo 1 > "$FP/placed"; echo ran ;;
			"vm console FF000900.startcombat FF0008AE") echo 1 > "$FP/forced"; [ "$FP_MODE" = refused ] && fp_inc refused; echo ran ;;
			"host peace find 00023ABE 3000 all") if [ "$FP_MODE" = nocopy ] || [ "$(cat "$FP/placed")" = 0 ]; then echo "actors base=00023ABE ids=-"; else echo "actors base=00023ABE ids=FF000950"; fi ;;
			"host peace find 00023ABE 3000"|"host peace find 00023ABE 3000 FF000950") [ "$FP_MODE" = nocopy ] && { echo "actor none (no 00023ABE within 3000)"; return; }
				echo "actor id=FF000950 base=00023ABE dist=200 dead=0 combat=0 target=00000000 targetStandIn=0" ;;
			"host console player.cast 00012FD0 FF000950 instant") fp_inc struck; [ "$FP_MODE" = calmfoe ] && echo 1 > "$FP/calmed"; [ "$FP_MODE" = dupes ] && echo 1 > "$FP/dupes"; echo ran ;;
			"host lookat"|"host lookat FF000950 aim"*) [ "$FP_MODE" = noaim ] && { echo "looking off=108 pitchOff=-3 on=none"; return; }; echo "looking off=0 pitchOff=0 on=FF000950" ;;
			"host npcs") n=$(cat "$FP/struck"); [ "$FP_MODE" = nohit ] && n=0; echo "npcs hitsSent=$n hitsApplied=0 givenBack=0 takenBack=0" ;;
			"host playerhits") echo "playerHits active=1 run=00000000 sent=$(cat "$FP/struck") spared=0 unsent=0 heard=0 applied=0 refused=0 dupes=$(cat "$FP/dupes")" ;;
			"host console"*) echo ran ;;
			"host actions") echo "actions hooked=1 hp=5100.0/5100.0" ;;
			"vm console player.modav health 5000") echo give >> "$FP/health"; echo ran ;;
			"vm console player.restoreav health 10000") echo heal >> "$FP/health"; echo ran ;;
			"vm console player.modav health -5000") echo take >> "$FP/health"; echo ran ;;
			"vm console"*) echo ran ;;
			*) echo ok ;; esac; }
		( A_OUT=$d/fp$RANDOM; mkdir -p "$A_OUT"; a_init fp >/dev/null
			"${FP_LEG:-peace_fire}" vm >/dev/null; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}'; echo -n "bounty=$(cat "$FP/bounty")"
			[ -n "${FP_SHOW_HEALTH:-}" ] && echo -n " health=$(paste -sd, "$FP/health")" )
	}
	# state: the hooks (1), a ghost (1), in no fight (1)
	t "state: all of it" "$(FP_LEG=peace_state fake_peace ok)" "PASS:3 bounty=0"
	t "state: a hook out fails" "$(FP_LEG=peace_state fake_peace nohooks)" "FAIL:1 PASS:2 bounty=0"
	t "state: no ghost fails" "$(FP_LEG=peace_state fake_peace noghost)" "FAIL:1 PASS:2 bounty=0"
	t "state: a stand-in in a fight fails" "$(FP_LEG=peace_state fake_peace fighting)" "FAIL:1 PASS:2 bounty=0"
	t "state: no stand-in is the rig's (after the hooks)" "$(FP_LEG=peace_state fake_peace nostandin)" "PASS:1 RIG:1 bounty=0"
	# fire: nothing landed (1), whole (1), no bounty (1), no fight (1), no one fights it (1)
	t "fire: all of it" "$(fake_peace ok)" "PASS:5 bounty=0"
	t "fire: no stand-in is the rig's" "$(fake_peace nostandin)" "RIG:1 bounty=0"
	t "fire: a walk that ends far is the rig's" "$(fake_peace far)" "RIG:1 bounty=0"
	t "fire: no swing seen is the rig's" "$(fake_peace noswing)" "RIG:1 bounty=0"
	t "fire: a blow that lands is a WARN" "$(fake_peace hit)" "PASS:4 WARN:1 bounty=0"
	t "fire: a wound given back is a WARN" "$(fake_peace wound)" "PASS:4 WARN:1 bounty=0"
	t "fire: health that stays lost fails (the feature's proof)" "$(fake_peace hurt)" "FAIL:1 PASS:3 WARN:1 bounty=0"
	t "fire: a stand-in brought to its knees fails" "$(fake_peace kneel)" "FAIL:1 PASS:3 WARN:1 bounty=0"
	t "fire: a villager on the cast line skips the casts with a WARN" "$(fake_peace blocked)" "PASS:5 WARN:1 bounty=0"
	t "fire: a bystander hit is two WARNs, not the stand-in's FAIL, and paid back" "$(fake_peace bystander)" "PASS:4 WARN:2 bounty=0"
	t "fire: a bounty with no one else hit fails, and is paid back" "$(fake_peace bounty)" "FAIL:1 PASS:4 bounty=0"
	t "fire: a stand-in in a fight after fails" "$(fake_peace fight)" "FAIL:1 PASS:4 bounty=0"
	t "fire: an actor fighting the stand-in after fails" "$(fake_peace targeted)" "FAIL:1 PASS:4 bounty=0"
	# creature: an enemy, never told to stop (1), made to fight it and on it (1), none in the other game (1), whole (1)
	t "creature: all of it" "$(FP_LEG=peace_creature fake_peace ok)" "PASS:4 bounty=0"
	t "creature: an enemy that picks the stand-in is let be" "$(FP_LEG=peace_creature fake_peace picked)" "PASS:5 bounty=0"
	t "creature: an enemy told to stop by the sweep fails" "$(FP_LEG=peace_creature fake_peace calmed)" "FAIL:1 PASS:4 bounty=0"
	t "creature: an enemy turned away from the stand-in fails" "$(FP_LEG=peace_creature fake_peace refused)" "FAIL:2 PASS:1 bounty=0"
	t "creature: an enemy on our player instead is a WARN" "$(FP_LEG=peace_creature fake_peace ours)" "FAIL:1 PASS:1 WARN:1 bounty=0"
	t "creature: no wolf placed is the rig's" "$(FP_LEG=peace_creature fake_peace noplace)" "RIG:1 bounty=0"
	t "creature: an actor fighting the other game's stand-in fails" "$(FP_LEG=peace_creature fake_peace copyfights)" "FAIL:1 PASS:3 bounty=0"
	t "creature: a wolf killed during the watch is the rig's, not an empty PASS" "$(FP_LEG=peace_creature fake_peace wolfdead)" "RIG:1 bounty=0"
	t "creature: a wolf that hurts the stand-in fails" "$(FP_LEG=peace_creature fake_peace wolfbites)" "FAIL:1 PASS:3 bounty=0"
	# the player's health: given, then healed before it is taken back (never left at 0 by the bites), on every way out
	t "creature: health healed before it is taken back" "$(FP_SHOW_HEALTH=1 FP_LEG=peace_creature fake_peace ok)" "PASS:4 bounty=0 health=give,heal,take"
	t "creature: healed and taken back after a dead wolf too" "$(FP_SHOW_HEALTH=1 FP_LEG=peace_creature fake_peace wolfdead)" "RIG:1 bounty=0 health=give,heal,take"
	t "creature: healed and taken back when no wolf came" "$(FP_SHOW_HEALTH=1 FP_LEG=peace_creature fake_peace noplace)" "RIG:1 bounty=0 health=give,heal,take"
	# foe (the VM runs the wolf, the host's player strikes it): turns on the stand-in (1), never calmed (1), no dupes (1), whole (1)
	t "foe: all of it" "$(FP_LEG=peace_foe fake_peace ok)" "PASS:4 bounty=0"
	t "foe: a crosshair never on the copy is the rig's" "$(FP_LEG=peace_foe fake_peace noaim)" "PASS:2 RIG:1 bounty=0"
	t "foe: a turn with no hit sent is a WARN (our path not exercised)" "$(FP_LEG=peace_foe fake_peace nohit)" "PASS:2 WARN:1 bounty=0"
	t "foe: never turned on the striker fails" "$(FP_LEG=peace_foe fake_peace notturned)" "FAIL:1 PASS:2 bounty=0"
	t "foe: stopped by the sweep fails" "$(FP_LEG=peace_foe fake_peace calmfoe)" "FAIL:1 PASS:3 bounty=0"
	t "foe: a hit taken twice fails" "$(FP_LEG=peace_foe fake_peace dupes)" "FAIL:1 PASS:3 bounty=0"
	t "foe: no copy of the wolf in the striker's game is the rig's" "$(FP_LEG=peace_foe fake_peace nocopy)" "RIG:1 bounty=0"
	t "foe: both players' health given and taken back" "$(FP_SHOW_HEALTH=1 FP_LEG=peace_foe fake_peace ok)" "PASS:4 bounty=0 health=give,heal,take"

	# the step is wired into the harness: in STEPS before final, a session step, run by default
	t "peace is a step" "$(case " $STEPS " in *" peace "*) echo yes ;; esac)" yes
	t "peace comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' peace')" 1
	t "peace needs a session" "$(case " $SESSION_STEPS " in *" peace "*) echo yes ;; esac)" yes
	t "peace runs by default" "$(case " $OPTIN_STEPS " in *" peace "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "peace.sh selftest: all ok" || echo "peace.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
