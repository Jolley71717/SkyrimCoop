#!/bin/bash
# steps/damage.sh: the rig step `damage` (protocol 39, docs/DESIGN.md "Combat"), sourced by steps.sh. Damage of every
# kind that goes on after the hit, or reaches its target another way than a blow, counts once: a held stream and its
# burn, a wall's, a rune's, a blast's, a cloak's, a poisoned and an enchanted weapon's, a killing burn's; an enemy's fire
# hurts each player in that player's own game; a friend's healing hands heal. Not run in a game yet.
#
#   step_damage     the step
#   bash tools/rig/steps/damage.sh selftest     the step's reading, no game and no rig (CI runs it)
#
# Each way (the runner's game runs a person, the hitter's player hurts the copy of it), both players near each other,
# after the shots and peace steps:
#   0. Set-up, said in the run: a person the runner runs (else a creature), neither essential nor protected, that the
#      hitter shows as a copy, on the runner's player's level (within DAMAGE_LEVEL up or down) and busy in neither game
#      (no furniture: dm_pick) before the others, set on the runner's player so its runner keeps it (npccombat's
#      combat_pick and combat_engage; none is a WARN, no fight a rig fault). The console gives it and its copy
#      DAMAGE_HEALTH more health, stops their health coming back by itself (healratemult), and teaches the hitter's player
#      the spells. Before that, all three together (dm_gather): the NPC comes to the runner's player (else that player
#      walks up to it, side-stepping round what stops the walk: dm_walk), and the hitter's player walks up to the
#      runner's; short of it, the NPC is put back and the next tried (dm_ready), and DAMAGE_TRIES short is a rig fault.
#      A deed that missed with the walk to its NPC stuck short is made again on a fresh one (dm_deed); the summary says how many
#      were given up, and more than half of them is a rig fault.
#      When the runner runs none, its game first takes one over (dm_take: its console sets its copy of one the hitter
#      runs on its player).
#   1. For each kind: the NPC's health is given back, the hitter's player does it, and once nothing more is taken:
#        flames    Flames held on it with the pad for DAMAGE_HOLD ms, then let go: the copy goes on losing health to a
#                  lasting effect after the release (`damage on <copy>`: us.lasting= up again; none is a WARN: the
#                  target was lost before the release, or the fire had no more to give);
#        wall      Wall of Flames, held the same way;
#        rune      Fire Rune, cast at it from the console (set-up: an injected attack);
#        fireball  Fireball, the same: a blast by its area;
#        cloak     Flame Cloak, cast on the hitter's player, who walks up to the copy and stays DAMAGE_CLOAK s (the cloak
#                  dispelled after);
#        poison    a sword with a lingering poison (`effects poison`, set-up), swung at it: a lasting effect takes health;
#        enchanted a sword with a fire enchantment, swung at it.
#      Judged for each: the copy took it as our player's, of the way wanted (us.lasting= or us.effect= points up); both
#      games then show the NPC at the same health; and the runner's NPC lost what the hitter took from the copy, once
#      (`damage on` there says what others in the runner's game took from it), within DAMAGE_TOL of its most: twice as
#      much, or none, is a FAIL. Nothing taken at all is the scene's (a rig fault: a miss).
#   2. What a player made: a poison of one effect (Paralysis) made for the hitter's sword (`effects poison made`),
#      swung at the copy: the hitter's game sent it (`effects` made: sent= up) and the runner put it on its NPC (made:
#      applied= up). Neither is a rig fault (a miss), the first alone a FAIL.
#   3. An enemy's fire, at each player: the runner's NPC casts Firebolt at the runner's stand-in of the hitter's player,
#      then at the runner's own (the console's cast, set-up). Each player loses health in its own game, all of it
#      counted there (`damage`: the losses on `us` that stand add up to what its health lost, within DAMAGE_SELF_TOL
#      points; a blow the plugin gave back in that same moment, a stand-in's explosion say, `:back`, is left out (likely the
#      f10 run's 19.6 more counted than lost), the
#      hitter's from the copy (copy>us up), and none of it an effect of the other player's stand-in (standIn>us). The
#      burn's look is said to the other game (`effects` looks: sent= there, heard= here).
#   3b. One pipe for an NPC's hit on a player (protocol 39): the runner's NPC casts a target-actor spell that takes health
#      (`playerhits find` in the runner's game: the load order's lowest-id one; none is a WARN) at its stand-in of the
#      hitter's player. No copy replays that kind, so the runner's game sends it (`playerhits` sent= up there; none is a
#      FAIL) and the hitter's game puts it on its player once (applied= up; heard but not taken, notTaken= up, is a WARN:
#      its resistance or ward; never heard a FAIL), none heard twice (dupes= unchanged), and its loss is counted
#      (`damage`, within DAMAGE_SELF_TOL points of what its health lost).
#   4. A killing burn: the health set-up undone, the runner's console leaves its NPC DAMAGE_LEFT points and the hitter
#      holds Flames on the copy. It dies in both games, the hitter's player named its killer in both. Raised and healed
#      after (npccombat's npccombat_putback).
#   5. Healing Hands: the hitter's player walks up to the runner's (its stand-in there), whose console took DAMAGE_WOUND
#      health off it (set-up), and holds Healing Hands on it: the runner's player gains health and its game counted the
#      help (`playerhits` healsTaken= up). Without the shield, so the wound and the heal show in the share of health each
#      game shows of that player (`party`: ours there, `player <id>` in the healer's): the wound in both, then the heal in
#      both, the two within DAMAGE_SHARE_TOL.
# First, in each game, losses are counted (`damage` counting=1); after both ways no hit was lost (hitsLost=0).
# Said for the record: every kind of loss each game saw (`damage`).
# Not on the rig yet: a staff, a scroll, an enemy's hazard, a dragon's breath, a blast near a friend's follower, a third
# game's look.

DAMAGE_FLAMES=${DAMAGE_FLAMES:-00012FCD}             # Skyrim.esm's Flames,
DAMAGE_WALL=${DAMAGE_WALL:-00035D7F}                 # Wall of Flames,
DAMAGE_RUNE=${DAMAGE_RUNE:-0005DB90}                 # Fire Rune,
DAMAGE_FIREBALL=${DAMAGE_FIREBALL:-0001C789}         # Fireball,
DAMAGE_CLOAK_SPELL=${DAMAGE_CLOAK_SPELL:-0003AE9F}   # Flame Cloak,
DAMAGE_FIREBOLT=${DAMAGE_FIREBOLT:-00012FD0}         # Firebolt,
DAMAGE_HEAL=${DAMAGE_HEAL:-0004D3F2}                 # Healing Hands,
DAMAGE_POISON=${DAMAGE_POISON:-00073F37}             # a poison of 2 points a second for 20 s,
DAMAGE_PARALYSIS=${DAMAGE_PARALYSIS:-00073F30}       # the magic effect of a paralysis poison,
DAMAGE_SWORD=${DAMAGE_SWORD:-00012EB7}               # an iron sword
DAMAGE_FIRE_SWORD=${DAMAGE_FIRE_SWORD:-00049BB8}     # and one enchanted with fire
DAMAGE_HEALTH=${DAMAGE_HEALTH:-300}        # the health the NPC, its copy and both players are given (taken back after)
DAMAGE_HOLD=${DAMAGE_HOLD:-2500}           # ms: a stream held
DAMAGE_CLOAK=${DAMAGE_CLOAK:-6}            # s: beside the copy with the cloak on
DAMAGE_CLOAK_FLOOR=${DAMAGE_CLOAK_FLOOR:-0.5}  # share: the copy's health the walk beside it stops at (its burns go on)
DAMAGE_WAIT=${DAMAGE_WAIT:-6}              # s: for a deed to take health at all
DAMAGE_OVER=${DAMAGE_OVER:-40}             # s at most: for a burn or a poison to end
DAMAGE_TOL=${DAMAGE_TOL:-0.025}            # both games' health agree, and a loss counts once, within this share
DAMAGE_SELF_TOL=${DAMAGE_SELF_TOL:-4}      # points: a player's loss against what its game counted
DAMAGE_REACH=${DAMAGE_REACH:-110}          # u: how near the hitter's player walks to the copy
DAMAGE_CAST_REACH=${DAMAGE_CAST_REACH:-300}  # u: ... for a cast from the console (a blast's area kept off the caster)
DAMAGE_WALK=${DAMAGE_WALK:-30}             # s at most: a walk up to it
DAMAGE_FIGHT_NEAR=${DAMAGE_FIGHT_NEAR:-700}  # u: the NPC fights this near the runner's player before the deeds
DAMAGE_COME=${DAMAGE_COME:-30}             # s at most: for the NPC, set on the runner's player, to come to it
DAMAGE_PAIR=${DAMAGE_PAIR:-500}            # u: the hitter's player walks up to the runner's this near before the deeds
DAMAGE_TAKE=${DAMAGE_TAKE:-20}             # s at most: for the runner's game to take over an NPC its player fights
DAMAGE_LEVEL=${DAMAGE_LEVEL:-200}          # u: an NPC this far above or below the runner's player is on another level
DAMAGE_FAR=${DAMAGE_FAR:-2000}            # u: an NPC farther than this from the runner's player goes after the nearer ones (f12: two
                                            # humans 3300-5000 u off cost 4 min a leg in walks that stuck; a creature 400 u off worked)
                                           # (a bank, a porch, a terrace): tried after those on its level
DAMAGE_GIVE_UP=${DAMAGE_GIVE_UP:-4}        # NPCs given up at most, each way, as out of walking reach; after that the deeds go on with the one at hand
DAMAGE_TRIES=${DAMAGE_TRIES:-3}            # NPCs tried at most, each way, until one and both players are together
DAMAGE_AIM_OFF=${DAMAGE_AIM_OFF:-8}        # degrees: the camera on the chest of what it looks at, either way, within this
DAMAGE_AIM_WAIT=${DAMAGE_AIM_WAIT:-4}      # s at most: for the camera to get there
DAMAGE_SWINGS=${DAMAGE_SWINGS:-4}          # swings at most, until one lands
DAMAGE_LEFT=${DAMAGE_LEFT:-6}              # points left before the killing burn
DAMAGE_WOUND=${DAMAGE_WOUND:-60}           # points off the player to be healed, at least
DAMAGE_WOUND_PART=${DAMAGE_WOUND_PART:-15} # percent of the health the player has then, at least: both games must show under 90
DAMAGE_HEAL_GUARD=${DAMAGE_HEAL_GUARD:-300} # more health for the player to be healed, for that leg only: an NPC may still be hitting it
DAMAGE_SHARE_TOL=${DAMAGE_SHARE_TOL:-4}    # percent points: the healed player's health as the two games show it (it comes back a little meanwhile)
DAMAGE_KINDS=${DAMAGE_KINDS:-"flames wall rune fireball cloak poison enchanted"}

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# dm_points <damage reply> <what stands before the "=", a pattern> [kept|back]: the points of every cell so named, added
# up ("us[.]lasting", "copy>us[.][a-z]+"); 0 when none. back: only the blows given back; kept: all but those. A cell
# reads "<dealer>>us.<by>=<times>/<points>:<stands|sent|back>" (Damage::Command). A blow judged ":back" (a stand-in's
# blow or explosion, a friend's companion's) is counted as the engine took it (Actor::HandleHealthDamage, slot 0x104,
# called by +6C5220 with the change itself) and given back by the plugin in that same call (RemotePlayers
# BeforeHealthDamage), so the player's health never shows it. An effect judged ":back" is refused as it lands, never
# given back: one that took health anyway is a real loss (and the friend check's FAIL).
dm_points() {
	awk -v want="$2" -v only="${3:-}" 'BEGIN { RS = "[ \n]+"; s = 0 } { i = index($0, "="); if (i == 0) next
		name = substr($0, 1, i - 1); if (name !~ ("^(" want ")$")) next
		split(substr($0, i + 1), v, "[/:]"); given = v[3] == "back" && name ~ /[.]blow$/
		if (only == "kept" && given) next; if (only == "back" && !given) next
		s += v[2] } END { printf "%.1f\n", s }' <<<"$1"
}
# dm_counted <damage reply before> <after> <pattern>: what the player lost in between that stands (dm_points kept), and
# what was given back, as "<kept> <back>"
dm_counted() {
	echo "$(dm_less "$(dm_points "$2" "$3" kept)" "$(dm_points "$1" "$3" kept)") $(dm_less "$(dm_points "$2" "$3" back)" "$(dm_points "$1" "$3" back)")"
}
# dm_less <a> <b>: a less b
dm_less() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.1f\n", a - b }'; }
# dm_others <damage on reply>: what dealers other than our player took from it and kept: never what was held back, never
# a blow given back in the same call (":back", a stand-in's: a cloak step once counted 28.9 "by others" the NPC never lost)
dm_others() { dm_less "$(dm_points "$1" "[A-Za-z]+[.][a-z]+" kept)" "$(dm_points "$1" "us[.][a-z]+" kept)"; }
# dm_rose <before> <after>: by more than a tenth of a point
dm_rose() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(b > a + 0.1) }'; }
# dm_once <share the runner's NPC lost> <points taken from the copy> <the copy's most> <points others took there> <the
# runner's most> [<tolerance>] [<share it had>]: "once", "emptied" (it lost all it had and more was taken from the copy:
# no game takes more than the health left), "more" (counted again), "less" (missed), "unread"
dm_once() {
	awk -v l="$1" -v p="$2" -v cm="$3" -v o="$4" -v rm="$5" -v t="${6:-$DAMAGE_TOL}" -v had="${7:-}" 'BEGIN {
		if (cm <= 0 || rm <= 0) { print "unread"; exit }
		w = p / cm + o / rm; d = l - w
		if (had != "" && d < -t && l >= had - t && w >= had - t) { print "emptied"; exit }
		print (d > t ? "more" : d < -t ? "less" : "once") }'
}
# dm_wanted <kind>: the way that kind takes health (`damage on`: lasting, effect), a pattern
dm_wanted() { case $1 in flames | wall | cloak | poison) echo lasting ;; rune | fireball | enchanted) echo "effect|lasting" ;; esac; }
# dm_made, dm_looks <effects reply> <field>: of its part on what players made, on looks
dm_made() { field "$2" "$(sh_part "$1" made:)"; }
dm_looks() { field "$2" "$(sh_part "$1" looks:)"; }
# dm_near_to <a> <b> <tolerance>
dm_near_to() { awk -v a="$1" -v b="$2" -v t="$3" 'BEGIN { d = a - b; exit !(d <= t && d >= -t) }'; }
# dm_rank <rows of the game that runs them> <foes> <x y z of the runner's player>: the foes (combat_foes' lines, their
# order kept) with those on the player's level first: within DAMAGE_LEVEL up or down of it (rows' column 7, the game's
# own z). The f9 run picked the nearest person on the ground, 0001348A, both ways: the players stood at z -274 and -289,
# and the knocks step later found it sitting at z 89 to 167, some 400 u above them. It never came to the fight, and the
# pad's walk, straight at it on the ground (VirtualPad::Frame steers by the bearing alone), stuck short both times.
# Within those, the ones within DAMAGE_FAR of the player (rows' columns 5 and 6) before the farther ones.
dm_rank() {
	awk -v p="$3" -v lv="$DAMAGE_LEVEL" -v fr="$DAMAGE_FAR" 'BEGIN { split(p, q, " ") } NF == 0 { next }
		FILENAME == ARGV[1] { z[$1] = $7; x[$1] = $5; y[$1] = $6; next }
		{ n++; dz = 1e9; if (($1 in z) && z[$1] ~ /^-?[0-9.]+$/ && q[3] ~ /^-?[0-9.]+$/) { dz = z[$1] - q[3]; if (dz < 0) dz = -dz }
		  far = (x[$1] ~ /^-?[0-9.]+$/ && y[$1] ~ /^-?[0-9.]+$/ && q[2] ~ /^-?[0-9.]+$/ && (x[$1] - q[1]) ^ 2 + (y[$1] - q[2]) ^ 2 > fr * fr) ? 1 : 0
		  printf "%d %d %06d %s\n", (dz <= lv ? 0 : 1), far, n, $0 }' <(printf '%s\n' "$1") <(printf '%s\n' "$2") | sort -k1,1n -k2,2n -k3,3n | cut -d' ' -f4-
}

# ---- the step -----------------------------------------------------------------------------------------------------

_dm_on() { dc "$1" "damage on $2"; }
# _dm_us <who> <id> [<way>]: the points our player took from that actor there
_dm_us() { dm_points "$(_dm_on "$1" "$2")" "us[.](${3:-[a-z]+})"; }
_dm_up() { dm_rose "$4" "$(_dm_us "$1" "$2" "$3")"; }
_dm_same() { combat_close "$(_combat_hp "$1" "$2")" "$(_combat_hp "$3" "$4")" "$DAMAGE_TOL"; }
_dm_player_hp() { local h; h=$(act_own_field "$1" hp); echo "${h%%/*}"; }
# _dm_snap <who>: that game's damage reply (DM_D) and its player's health (DM_H) read as one: the reply read again after
# the health until it is the same, at most 4 times. Two reads apart let a blow land between them: rerun000848's
# target-actor spell check read a loss of 44.2 against 24.7 counted (an NPC the VM ran went on hitting its player, blows
# of 9.7 to 23.1, one landing between the counts read and the health read), and the fire check 46.0 against 50.7 (a
# burn's tick between the counts read and the health read before the casts). Call it in this shell, not in $().
DM_D=""; DM_H=""
_dm_snap() {
	local k a b
	a=$(dc "$1" damage)
	for ((k = 0; k < 4; k++)); do
		DM_H=$(_dm_player_hp "$1"); b=$(dc "$1" damage)
		[ "$a" = "$b" ] && break
		a=$b
	done
	DM_D=$b
}
_dm_more() { is_num "$1" && is_num "$2" && [ "$2" -gt "$1" ]; }
# a friend's target-actor spell (Healing Hands, Heal Other) put on this player: its game sent it (playerhits healsTaken)
_dm_helped() { field healsTaken "$(dc "$1" playerhits)"; }
# _dm_share <who> [<id>]: the share of health (0 to 100) that game shows of its own player, or of its friend <id>
_dm_share() {
	local p; p=$(dc "$1" party)
	if [ -n "${2:-}" ]; then p=$(tr '|' '\n' <<<"$p" | grep -E "^ *player $2 "); else p=${p%%|*}; fi
	field health "$p"
}
# _dm_shares <healer> <healed> <its id>: both games' share of the healed player, "<its own> <the healer's>"
_dm_shares() { echo "$(_dm_share "$2") $(_dm_share "$1" "$3")"; }
# _dm_shares_meet <healer> <healed> <id> <up|down> <share>: both read above (below) that share, and as one
_dm_shares_meet() {
	local o t; read -r o t <<<"$(_dm_shares "$1" "$2" "$3")"
	is_num "$o" && is_num "$t" && dm_near_to "$o" "$t" "$DAMAGE_SHARE_TOL" || return 1
	if [ "$4" = up ]; then _cmp "$o" ">" "$5" && _cmp "$t" ">" "$5"; else _cmp "$o" "<" "$5" && _cmp "$t" "<" "$5"; fi
}
_dm_helped_up() { _dm_more "$2" "$(_dm_helped "$1")"; }
_dm_made_up() { _dm_more "$3" "$(dm_made "$(dc "$1" effects)" "$2")"; }
_dm_looks_up() { _dm_more "$3" "$(dm_looks "$(dc "$1" effects)" "$2")"; }
# _dm_standin <who>: that game's stand-in of its friend; nothing when it has none
_dm_standin() { local s; s=$(field standin "$(dc "$1" standins)"); [[ $s =~ ^[0-9A-F]{8}$ ]] && [ "$s" != 00000000 ] && echo "$s"; }

# dm_settle <hitter> <copy>: until three looks a second apart find nothing more taken by our player (a burn's end)
dm_settle() {
	local i a b same=0; a=$(_dm_us "$1" "$2")
	for ((i = 0; i < DAMAGE_OVER; i++)); do
		sleep 1; b=$(_dm_us "$1" "$2")
		if [ "$a" = "$b" ]; then same=$((same + 1)); [ $same -ge 3 ] && return 0; else same=0; a=$b; fi
	done
	return 1
}

# dm_hold <who> <id> <label>: that player's right hand holds it, its hands out; a rig fault (false) when not
dm_hold() {
	dc "$1" "actions equip right $2" >/dev/null
	if ! wait_until "$ACTIONS_WAIT" act_own_holds "$1" right "$2"; then
		rig_fault state "$3: the $1's right hand (set-up)" "holds $(act_own_field "$1" right), not $2"; return 1
	fi
	# Its magicka filled first (a spell in the hand of a player left with none is not raised; the actions step's act_fill).
	# X is a toggle: pressed only while the hands are down, and once more if the first press did not take (the actions
	# step's act_draw), each judged by the game's own drawn flag within ACTIONS_WAIT.
	dc "$1" "console player.restoreav magicka $DAMAGE_HEALTH" >/dev/null
	act_own_drawn "$1" && return 0
	local i
	for i in 1 2; do
		act_press "$1" "button x 100"
		wait_until "$ACTIONS_WAIT" act_own_drawn "$1" && return 0
	done
	rig_fault input "$3: the $1's press" "X left its hands down, twice ($(dc "$1" where | grep -o 'flags=[^ ]*'); downed: $(down_phase "$(dc "$1" downed)"); $(held_by "$1"))"
	return 1
}
# _dm_aimed <who>: its camera is on what it looks at, both ways (`lookat`: off= and pitchOff= within DAMAGE_AIM_OFF)
_dm_aimed() {
	local r o p; r=$(dc "$1" lookat); o=$(field off "$r"); p=$(field pitchOff "$r")
	is_num "$o" && is_num "$p" && _cmp "${o#-}" "<=" "$DAMAGE_AIM_OFF" && _cmp "${p#-}" "<=" "$DAMAGE_AIM_OFF"
}
# dm_near <hitter> <id> [<reach>]: walks up to it (path_to: on the navmesh, then the pad; within DAMAGE_REACH, or the reach
# given), then turns and
# pitches its camera onto its chest (`lookat <id> aim`: the right stick, as a hand on a pad would), where the crosshair
# sends its blows and aimed spells, and keeps it there. The camera used to turn only: it kept whatever pitch the walk
# left, and a stream, a cast or a swing went over or under the NPC. A fight moves: not judged here; a deed that then
# misses is the rig's, said with DM_AIM (the last `lookat` reply) and how far the NPC was.
# DM_LOOK=ground: the camera on the ground just short of its feet instead (`lookat <id> ground`: a rune's pick).
# DM_WALK keeps the walk's own word as it ended (which walk, pathto or walkto, and its last: how close it came), said
# with a deed that missed.
DM_AIM=""
DM_WALK=""
dm_near() {
	local rc=0
	dc "$1" "lookat stop" >/dev/null
	path_to "$1" "$2" 0.7 "${3:-$DAMAGE_REACH}" "$DAMAGE_WALK" || rc=$?
	DM_WALK="$PATH_HOW: $PATH_END"; [ "$rc" = 2 ] && DM_WALK="refused: $PATH_END"
	dc "$1" "lookat $2 ${DM_LOOK:-aim}" >/dev/null
	wait_until "$DAMAGE_AIM_WAIT" _dm_aimed "$1"
	DM_AIM=$(dc "$1" lookat)
}
# dm_clear_line <hitter> <id>: when the crosshair is on something else between (`lookat` on=: the f177b9c run's killing
# burn had the vm's on FF00091A, the host's stand-in, 147 u from the copy), the hitter side-steps DAMAGE_SIDESTEP to the
# left, then the right, and walks up and aims again (said); true when the crosshair ends on it
DAMAGE_SIDESTEP=${DAMAGE_SIDESTEP:-200}
dm_clear_line() {
	local who=$1 id=$2 on side at dx dy k
	for side in left right; do
		on=$(field on "$DM_AIM")
		[ -z "$on" ] || [ "$on" = none ] || [ "$on" = "$id" ] && return 0
		at=$(_dm_at "$who" "$id"); [ -n "$at" ] || return 1
		read -r dx dy < <(NPC_DETOUR=$DAMAGE_SIDESTEP npcs_detour "$(pos_of "$who")" "$at" "$side")
		say "damage: the $who's crosshair is on $on, not $id: a side-step $side, to ($dx,$dy), and aimed again"
		dc "$who" "lookat stop" >/dev/null
		if [[ $(dc "$who" "walkto $dx $dy 0.7 60 10") == walking* ]]; then
			for ((k = 0; k <= 10; k++)); do [[ $(dc "$who" walkto) == "not walking"* ]] && break; sleep 1; done
		fi
		dm_near "$who" "$id"
	done
	on=$(field on "$DM_AIM"); [ "$on" = "$id" ]
}
# _dm_scene <hitter> <id>: where the hitter's aim and the NPC were, for a deed that missed
_dm_scene() {
	local at; at=$(combat_one "$(_combat_one "$1" "$2")" at | tr -d '()' | tr ',' ' ')
	echo "${DM_AIM:-no aim}; $(dist2 "$(pos_of "$1")" "$at") u from it; walk: $(cut -c1-140 <<<"${DM_WALK:-none}")"
}
# _dm_runs <who> <id>: that game runs the NPC (role=run)
_dm_runs() { [ "$(combat_one "$(_combat_one "$1" "$2")" role)" = run ]; }
# dm_kept <runner> <NPC> <label> [<hitter> <copy>]: the NPC is alive (one an earlier deed killed is raised by the runner's
# console, set-up, and must live again in both games), the runner still runs its NPC, and its player stays the NPC's foe (`startcombat` again,
# set-up): the NPC turns on whoever hurt it last, the other player's stand-in in the runner's game, and once it no
# longer targets the runner's player that game stops claiming it while the other's player fights it, which then takes
# it over (NpcBook, as docs/DESIGN.md "NPCs" says). A rig fault (false) when it changed hands: what this step checks, a
# friend's deed on a copy, is then no longer the scene, and the runner's console would change a copy.
dm_kept() {
	local one why
	# An NPC an earlier deed killed has nothing left to take. The f8 run's cloak burned the host's NPC to death (its burns
	# outlast the walk's stop at DAMAGE_CLOAK_FLOOR) and the four deeds after it were lost as the rig's. Its runner raises it
	# (`resurrect 1`, as npccombat_putback does; set-up, said) and it must be alive in both games before the deed.
	if _combat_dead "$1" "$2" 1; then
		dc "$1" "console $2.resurrect 1" >/dev/null
		say "$3: set-up (console): the $1 raises $2, killed by an earlier deed (resurrect)"
		if ! wait_until $((NPC_WAIT + COMBAT_REVIVE)) _combat_dead "$1" "$2" 0 || { [ -n "${4:-}" ] && ! wait_until $((NPC_WAIT + COMBAT_REVIVE)) _combat_dead "$4" "$5" 0; }; then
			rig_fault state "$3: the $1's NPC is alive" "an earlier deed killed it, and raised it is not alive in both games after $((NPC_WAIT + COMBAT_REVIVE)) s: $(_combat_one "$1" "$2" | cut -c1-160)"
			return 1
		fi
	fi
	if ! _dm_runs "$1" "$2"; then
		# A runner also lets go of an NPC gone from its loaded world (NpcSync's scan: none of its high or middle-high actors
		# with 3D), and the friend's game that has it asks for it (docs/DESIGN.md "NPCs"): no fight took it then. Its row
		# here has no actor (at=none local=00000000), and the other side says fought=0. The last run's did so at once.
		one=$(_combat_one "$1" "$2")
		if [ "$(combat_one "$one" at)" = none ]; then why="the $1 no longer has it loaded: let go as it left its loaded world, the $(other "$1")'s game took it"
		else why="it changed hands (the other player's fight took it over)"; fi
		rig_fault state "$3: the $1 still runs its NPC" "$why: $(cut -c1-160 <<<"$one"); the other side: $(_combat_one "$(other "$1")" "${DM_KEY:-$2}" | grep -o 'owner=[^ ]*\|role=[^ ]*\|combat=[^ ]*\|targetsUs=[^ ]*\|fought=[^ ]*' | tr '\n' ' ')"
		return 1
	fi
	dc "$1" "console $2.startcombat player" >/dev/null
}
# The runner keeps its NPC only while its own player's fight with it counts (NpcBook: a fight claim of the other game's
# wins once the runner's has not been said for TAKEOVER_COOLDOWN; NpcRules: the runner's counts FIGHT_HOLD after the NPC
# last targeted its player). The NPC hurt by the other player's deeds (put on it with that player's stand-in as their
# caster) turns from the runner's player, or drops out of the fight, and a deed that lasts (a burn, a poison, the wait
# for it to end) outlasts the hold: the last run's NPC changed hands at the enchanted sword, the made poison and the
# killing burn. So while each deed lasts, the runner's console sets the NPC on its player again every DAMAGE_FIGHT_EVERY s
# whenever it no longer targets it (`npcs <id>` targetsUs=0; set-up, said in the run).
DAMAGE_FIGHT_EVERY=${DAMAGE_FIGHT_EVERY:-3}
DM_KEEPER=""
# dm_fight_on <runner> <NPC>: the keeper started (in the background); dm_fight_off: stopped
dm_fight_on() {
	dm_fight_off
	( while :; do
		[ "$(field targetsUs "$(dc "$1" "npcs $2")")" = 1 ] || dc "$1" "console $2.startcombat player" >/dev/null
		command sleep "$DAMAGE_FIGHT_EVERY"
	done ) &
	DM_KEEPER=$!
}
dm_fight_off() { [ -n "$DM_KEEPER" ] && kill "$DM_KEEPER" 2>/dev/null; DM_KEEPER=""; return 0; }
# dm_holding <runner> <NPC> <function> <args...>: that function run with the runner's fight kept going
dm_holding() {
	local r=$1 id=$2 rc; shift 2
	dm_fight_on "$r" "$id"; "$@"; rc=$?; dm_fight_off; return $rc
}
# ---- an NPC no walk gets to ------------------------------------------------------------------------------------------
# The 06:06 run's VM player walked at a copy on a ledge for 12 minutes, the same two side-steps again and again, one deed
# after the other, all lost. Now a deed that missed with the walk to its NPC stuck short gives that NPC up: it is put back,
# and the same deed is made on a fresh one, whose word counts (dm_deed). How many were given up is in the summary, each with how far
# apart the two games have it (a copy we put where no one can go is our own fault, not the ground's), and more than half
# of them is a rig fault (dm_reach_judged).
DM_TRIED=""; DM_GAVE=""; DM_GAVE_SAID=""; DM_UNREACHED=0; DM_LAST=1
# _dm_far <hitter> <copy> [<u>]: its walk to it ended stuck, farther off than that (a swing reaches ~150 u)
_dm_far() {
	local d; [[ $DM_WALK == *stuck* ]] || return 1
	d=$(dist2 "$(pos_of "$1")" "$(_dm_at "$1" "$2")"); is_num "$d" && [ "$d" -gt "${3:-150}" ]
}
# dm_missed <hitter> <copy> <u> <check> <reason>: a deed that reached nothing: its NPC out of walking reach (DM_UNREACHED: a fresh one
# may do, no verdict yet, or with DM_LAST the rig's), or a miss, the rig's
dm_missed() {
	if _dm_far "$1" "$2" "$3"; then
		DM_UNREACHED=1
		[ "$DM_LAST" = 1 ] || { say "$4: the $1's player can't get to $2: $5"; return; }
	fi
	rig_fault input "$4" "$5"
}
# dm_tried <key>, dm_gave <key> <why>: an NPC taken for the deeds; one given up. Each counted once a way.
dm_tried() { case " $DM_TRIED " in *" $1 "*) ;; *) DM_TRIED="$DM_TRIED $1" ;; esac; }
dm_gave() { case " $DM_GAVE " in *" $1 "*) ;; *) DM_GAVE="$DM_GAVE $1"; DM_GAVE_SAID="$DM_GAVE_SAID${DM_GAVE_SAID:+; }$1: $2" ;; esac; }
# dm_reach_judged <label>: the way's count, for the summary; more than half given up is the rig's
dm_reach_judged() {
	local n g; n=$(wc -w <<<"$DM_TRIED"); g=$(wc -w <<<"$DM_GAVE")
	printf '%s\t%s\t%s\t%s\n' "$1" "$g" "$n" "$DM_GAVE_SAID" >> "$A_OUT/reach.tsv"
	[ $((g * 2)) -gt "$n" ] || return 0
	rig_fault walk "$1: the NPCs can be walked up to" "$g of $n given up: $DM_GAVE_SAID"
}
# reach_summary: the counts, for the summary (assert.sh, a_summary)
reach_summary() {
	[ -s "$A_OUT/reach.tsv" ] || return 0
	echo "NPCs given up as out of walking reach (a fresh one taken for the deed):"
	awk -F'\t' '{ printf "  %s: %s of %s%s\n", $1, $2, $3, ($4 == "" ? "" : " (" $4 ")") }' "$A_OUT/reach.tsv"
}

# dm_swing <hitter> <copy>: swings until a blow takes health of the copy; none when it can't be walked up to
dm_swing() {
	local i b0; b0=$(_dm_us "$1" "$2" blow)
	for ((i = 0; i < DAMAGE_SWINGS; i++)); do
		# a swing reaches ~150 u: a walk that stuck short (the f177b9c run's twice at 206 u, the other player's stand-in or
		# the copy's spot in the way) side-steps round it and walks up again (dm_walk)
		dm_walk "$1" "$2" "$DAMAGE_REACH" _dm_at "$1" "$2"; _dm_far "$1" "$2" && return 1
		dm_clear_line "$1" "$2"; act_press "$1" "trigger r 1 150"; sleep 1.5
		_dm_up "$1" "$2" blow "$b0" && return 0
	done
	return 1
}

# dm_do <hitter> <copy> <kind> <label>: the deed; false when its set-up failed (said). Sets DM_RELEASED, what lasting
# effects had taken from the copy as a held stream was let go.
DM_RELEASED=""
dm_do() {
	local h=$1 id=$2 kind=$3 label=$4 r spell i
	DM_RELEASED=""
	case $kind in
		flames | wall)
			spell=$DAMAGE_FLAMES; [ "$kind" = wall ] && spell=$DAMAGE_WALL
			dm_hold "$h" "$spell" "$label" || return 1
			dm_near "$h" "$id"
			act_press "$h" "trigger r 1 $DAMAGE_HOLD" "wait:$(awk -v m="$DAMAGE_HOLD" 'BEGIN { print m / 1000 }')"
			DM_RELEASED=$(_dm_us "$h" "$id" lasting) ;;
		rune | fireball)
			# The console's cast (+351660) has the player's caster cast it with the copy as its target; a player's aimed
			# spell goes where its crosshair is, so the player first faces the copy and aims at it, from a few steps off
			# (DAMAGE_CAST_REACH: a blast's area kept off the caster).
			spell=$DAMAGE_RUNE; [ "$kind" = fireball ] && spell=$DAMAGE_FIREBALL
			# A rune is a target-location spell: our player's is launched only when the crosshair's pick is static, terrain or
			# ground (+5CE750), never an actor, so its camera looks at the ground just short of the copy's feet (`lookat <id>
			# ground`); the f8 run's, aimed at the chest, never left the hand, both ways.
			local look=aim; [ "$kind" = rune ] && look=ground
			DM_LOOK=$look dm_near "$h" "$id" "$DAMAGE_CAST_REACH"
			r=$(dc "$h" "console player.cast $spell $id instant")
			[ "$r" = ran ] || { rig_fault input "$label: the cast (console)" "$r"; return 1; }
			say "$label: the $h's player casts $spell at the copy (console: an injected attack; $DM_AIM)" ;;
		cloak)
			# The cloak burns who stands within its few steps: the player keeps walking up to the copy while it lasts.
			r=$(dc "$h" "console player.cast $DAMAGE_CLOAK_SPELL player instant")
			[ "$r" = ran ] || { rig_fault input "$label: the cast (console)" "$r"; return 1; }
			# The walk beside it stops once the copy is down to DAMAGE_CLOAK_FLOOR: the cloak's burns go on after it. The
			# f6 run's 6 s took 453.7 points from an NPC of 408 (the burns outlasting the cloak) and killed it; every later
			# deed of that way then fell on a dead NPC (the poison, the made poison's dead=, the killing burn's set health).
			for ((i = 0; i < DAMAGE_CLOAK; i += 2)); do
				_cmp "$(_combat_hp "$h" "$id")" "<" "$DAMAGE_CLOAK_FLOOR" && break
				dm_near "$h" "$id"; sleep 2
			done
			dc "$h" "console player.dispelspell $DAMAGE_CLOAK_SPELL" >/dev/null ;;
		poison)
			dm_hold "$h" "$DAMAGE_SWORD" "$label" || return 1
			r=$(dc "$h" "effects poison $DAMAGE_POISON")
			[[ $r == poisoned=1* ]] || { rig_fault state "$label: the sword poisoned (set-up)" "$r"; return 1; }
			dm_swing "$h" "$id" ;;
		enchanted)
			dm_hold "$h" "$DAMAGE_FIRE_SWORD" "$label" || return 1
			dm_swing "$h" "$id" ;;
	esac
	return 0
}

# _dm_reach <hitter>: what of its player's reached a copy (`effects`: heldBack= sent to the runner, both= taken here
# too) and what it launched (`shots`: seen=), so a deed that took nothing tells one that never landed (nothing put on a
# copy) from one that landed and was not counted. The f8 run's spells said only that nothing was taken.
_dm_reach() {
	local e s; e=$(dc "$1" effects); s=$(dc "$1" shots)
	echo "heldBack=$(field heldBack "$e") both=$(field both "$e") seen=$(field seen "$s")"
}
# _dm_applied <runner>: its npcs hitsInApplied= (the friends' hits on NPCs it runs, taken off their health). When the
# striker's `damage on` row stays while its hits reach the runner (gate030z: hits 9-12 on 001066DF applied there, its
# row said "nothing"), the leg is judged by this line instead.
_dm_applied() { field hitsInApplied "$(dc "$1" npcs)"; }
# dm_kind <runner> <NPC> <hitter> <copy> <kind> <label>: one kind, done and judged
dm_kind() {
	local runner=$1 rid=$2 hitter=$3 wid=$4 kind=$5 label="$6: $5" by u0 w0 w1 o0 h0 h1 rmax wmax taken others lost said
	by=$(dm_wanted "$kind")
	dm_kept "$runner" "$rid" "$label" "$hitter" "$wid" || return
	dc "$runner" "console $rid.restoreav health $COMBAT_RESTORE" >/dev/null
	wait_until "$NPC_WAIT" _dm_same "$runner" "$rid" "$hitter" "$wid" || say "$label: the two games' health of the NPC differ before it ($(_combat_hp "$runner" "$rid") / $(_combat_hp "$hitter" "$wid"))"
	u0=$(_dm_us "$hitter" "$wid"); w0=$(_dm_us "$hitter" "$wid" "$by"); o0=$(dm_others "$(_dm_on "$runner" "$rid")"); h0=$(_combat_hp "$runner" "$rid")
	local e0 a0 a1 reach=150; case $kind in rune | fireball) reach=$((DAMAGE_CAST_REACH + 50)) ;; esac
	e0=$(_dm_reach "$hitter"); a0=$(_dm_applied "$runner")
	dm_do "$hitter" "$wid" "$kind" "$label" || return
	if ! wait_until "$DAMAGE_WAIT" _dm_up "$hitter" "$wid" "$by" "$w0"; then
		a1=$(_dm_applied "$runner")
		if is_num "$a0" && is_num "$a1" && [ "$a1" -gt "$a0" ]; then
			pass "$label: it takes health of the NPC (judged by its runner)" "the $runner's hitsInApplied $a0 -> $a1; the $hitter's damage row of $wid stayed ($(_dm_on "$hitter" "$wid" | cut -c1-120))"
		elif _dm_up "$hitter" "$wid" "[a-z]+" "$u0"; then
			fail "$label: it takes health of the copy as our player's ($by)" "only another way: $(_dm_on "$hitter" "$wid" | cut -c1-200)"
		else
			dm_missed "$hitter" "$wid" "$reach" "$label: it reaches the copy" "nothing of our player's took health of $wid: $(_dm_on "$hitter" "$wid" | cut -c1-160); aim: $(_dm_scene "$hitter" "$wid"); ours put on copies and launched, before -> after: $e0 -> $(_dm_reach "$hitter")"
		fi
		return
	fi
	dm_settle "$hitter" "$wid" || say "$label: still taking health after $DAMAGE_OVER s"
	w1=$(_dm_us "$hitter" "$wid" "$by"); taken=$(dm_less "$(_dm_us "$hitter" "$wid")" "$u0")
	pass "$label: it takes health of the copy as our player's ($by)" "$w0 -> $w1 points, $taken in all"
	if [ -n "$DM_RELEASED" ]; then
		if dm_rose "$DM_RELEASED" "$w1"; then pass "$label: it goes on after the release" "$DM_RELEASED at the release, $w1 at the end"
		else warn "$label: it goes on after the release" "nothing more after the release ($DM_RELEASED points)"; fi
	fi
	if wait_until "$NPC_WAIT" _dm_same "$runner" "$rid" "$hitter" "$wid"; then
		pass "$label: both games show the NPC at the same health after it" "$(_combat_hp "$runner" "$rid") there, $(_combat_hp "$hitter" "$wid") here"
	else
		fail "$label: both games show the NPC at the same health after it" "$(_combat_hp "$runner" "$rid") there, $(_combat_hp "$hitter" "$wid") here after $NPC_WAIT s"
	fi
	h1=$(_combat_hp "$runner" "$rid"); others=$(dm_less "$(dm_others "$(_dm_on "$runner" "$rid")")" "$o0")
	rmax=$(combat_one "$(_combat_one "$runner" "$rid")" max); wmax=$(combat_one "$(_combat_one "$hitter" "$wid")" max)
	lost=$(awk -v a="$h0" -v b="$h1" 'BEGIN { printf "%.4f\n", a - b }')
	said="its NPC $h0 -> $h1 of $rmax; $taken points taken from the copy (of $wmax), $others by others there; there: $(_dm_on "$runner" "$rid" | cut -c1-240)"
	case $(dm_once "$lost" "$taken" "${wmax:-0}" "$others" "${rmax:-0}" "$DAMAGE_TOL" "$h0") in
		once) pass "$label: the $runner's NPC loses it once" "$said" ;;
		emptied) pass "$label: the $runner's NPC loses it once" "all it had (more was taken from the copy than it held): $said" ;;
		more) fail "$label: the $runner's NPC loses it once" "more than was taken: $said" ;;
		less) fail "$label: the $runner's NPC loses it once" "less than was taken: $said" ;;
		*) rig_broken game "$label: the $runner's NPC loses it once" "no max= read: $said" ;;
	esac
}

# dm_made_leg <runner> <hitter> <copy> <label>: what a player made reaches the NPC
dm_made_leg() {
	local runner=$1 rid=$2 hitter=$3 wid=$4 label="$5: a poison the player made (paralysis)" r s0 a0 last
	dm_kept "$runner" "$rid" "$label" "$hitter" "$wid" || return
	dm_hold "$hitter" "$DAMAGE_SWORD" "$label" || return
	r=$(dc "$hitter" "effects poison made $DAMAGE_PARALYSIS 1 4")
	[[ $r == poisoned=1* ]] || { rig_fault state "$label: made and put on the sword (set-up)" "$r"; return; }
	s0=$(dm_made "$(dc "$hitter" effects)" sent); a0=$(dm_made "$(dc "$runner" effects)" applied)
	dm_swing "$hitter" "$wid"
	if ! wait_until "$DAMAGE_WAIT" _dm_made_up "$hitter" sent "$s0"; then
		dm_missed "$hitter" "$wid" 150 "$label: it reaches the copy" "made: sent=$s0 -> $(dm_made "$(dc "$hitter" effects)" sent); the $runner runs its NPC: $(_dm_runs "$runner" "$rid" && echo yes || echo no); aim: $(_dm_scene "$hitter" "$wid")"; return
	fi
	# What the hitter sent, and on which NPC: its own `effects last` (the runner's names what the runner sent, as a
	# hitter itself, in the other leg). A poisoned blow that landed on another NPC (the first leg's stands close by) is
	# the scene's.
	last=$(dc "$hitter" 'effects last')
	if [[ $last == *", made) on "* && $last != *", made) on ${DM_KEY:-$wid} "* ]]; then
		rig_fault input "$label: it reaches the copy" "the $hitter's made poison went on another NPC: $(cut -c1-200 <<<"$last")"; return
	fi
	if wait_until "$DAMAGE_WAIT" _dm_made_up "$runner" applied "$a0"; then
		pass "$label: the $runner puts it on its NPC" "applied $a0 -> $(dm_made "$(dc "$runner" effects)" applied)"
	else
		fail "$label: the $runner puts it on its NPC" "the $hitter $(cut -c1-140 <<<"$last"); the $runner applied $a0 -> $(dm_made "$(dc "$runner" effects)" applied), runs it: $(_dm_runs "$runner" "$rid" && echo yes || echo no), $(sh_part "$(dc "$runner" effects)" theirs: | cut -c1-200)"
	fi
	sleep 5  # until it can move again
}

# dm_hurt <victim> <label> <dealer> <caster> <NPC> <target>: the caster's game's NPC casts Firebolt at the target; the
# victim's player loses health once, from that dealer, in its own game
_dm_ph() { field "$2" "$(dc "$1" playerhits)"; }
_dm_ph_up() { _dm_more "$3" "$(_dm_ph "$1" "$2")"; }

# dm_sent <runner> <NPC> <hitter> <stand-in> <label>: the runner's NPC casts a target-actor spell at its stand-in of the
# hitter's player; the runner's game sends it and the hitter's puts it on its player, once (one pipe, protocol 39)
dm_sent() {
	local runner=$1 npc=$2 hitter=$3 sid=$4 label="$5: a target-actor spell at the $3's player (its runner's to send)" spell r s0 a0 n0 u0 d0 h0 d1 h1 lost counted back all="[A-Za-z]+>us[.][a-z]+"
	spell=$(field spell "$(dc "$runner" 'playerhits find')")
	if ! [[ $spell =~ ^[0-9A-F]{8}$ ]]; then warn "$label" "no target-actor spell that takes health in the load order ($spell)"; return; fi
	# Only its runner sends it: the gate030o run's NPC had changed hands to the hitter's game a leg earlier (its made
	# poison's paralysis: the runner's claim lapsed while the hitter's fight claim went on, NpcBook), so the runner's
	# console cast it from a copy and nothing was sent (sent 0 -> 0). That scene is no longer this check's: a rig fault.
	if ! _dm_runs "$runner" "$npc"; then
		rig_fault state "$label: the $runner still runs its NPC" "it changed hands (the other player's fight took it over): $(_combat_one "$runner" "$npc" | cut -c1-160)"; return
	fi
	s0=$(_dm_ph "$runner" sent); a0=$(_dm_ph "$hitter" applied); n0=$(_dm_ph "$hitter" notTaken); u0=$(_dm_ph "$hitter" dupes)
	_dm_snap "$hitter"; d0=$DM_D; h0=$DM_H
	# Cast's third parameter (its source: left, right, voice or instant) is not optional: without it the compiler
	# refuses the command ("Missing parameter Source (Optional)", +347AC0: the name says optional, its flag does not),
	# as the f8 run's two casts were.
	r=$(dc "$runner" "console $npc.cast $spell $sid instant")
	[ "$r" = ran ] || { rig_fault input "$label: the cast (console)" "$r"; return; }
	if ! wait_until "$DAMAGE_WAIT" _dm_ph_up "$runner" sent "$s0"; then
		fail "$label: the $runner's game sends it" "spell $spell; sent $s0 -> $(_dm_ph "$runner" sent): $(dc "$runner" playerhits | cut -c1-200)"; return
	fi
	pass "$label: the $runner's game sends it" "spell $spell; sent $s0 -> $(_dm_ph "$runner" sent)"
	if wait_until "$DAMAGE_WAIT" _dm_ph_up "$hitter" applied "$a0"; then
		pass "$label: the $hitter puts it on its player" "applied $a0 -> $(_dm_ph "$hitter" applied); $(dc "$hitter" 'playerhits last' | cut -c1-160)"
	elif _dm_ph_up "$hitter" notTaken "$n0"; then
		warn "$label: the $hitter puts it on its player" "heard, not taken by the game (a resistance, a ward): notTaken $n0 -> $(_dm_ph "$hitter" notTaken)"; return
	else
		fail "$label: the $hitter puts it on its player" "applied $a0 -> $(_dm_ph "$hitter" applied): $(dc "$hitter" playerhits | cut -c1-200)"; return
	fi
	expect_eq "$label: heard once (dupes=)" "$(_dm_ph "$hitter" dupes)" "$u0"
	sleep 2; _dm_snap "$hitter"; d1=$DM_D; h1=$DM_H
	if ! is_num "$h0" || ! is_num "$h1"; then rig_broken game "$label" "no hp= in the $hitter's actions ($h0, $h1)"; return; fi
	lost=$(dm_less "$h0" "$h1"); read -r counted back <<<"$(dm_counted "$d0" "$d1" "$all")"
	if dm_near_to "$lost" "$counted" "$DAMAGE_SELF_TOL" && dm_rose 0 "$lost"; then
		pass "$label: the $hitter's player loses health to it, counted once" "hp $h0 -> $h1 ($lost), counted $counted (given back $back)"
	else
		fail "$label: the $hitter's player loses health to it, counted once" "hp $h0 -> $h1 ($lost), counted $counted (given back $back); $(dc "$hitter" 'damage ours' | cut -c1-400)"
	fi
}

dm_hurt() {
	local v=$1 label=$2 dealer=$3 caster=$4 npc=$5 target=$6 from="$3>us[.](effect|lasting)" all="[A-Za-z]+>us[.][a-z]+" friend="standIn>us[.](effect|lasting)" d0 d1 h0 h1 lost counted back i r
	_dm_snap "$v"; d0=$DM_D; h0=$DM_H
	for i in 1 2 3; do
		r=$(dc "$caster" "console $npc.cast $DAMAGE_FIREBOLT $target instant")
		[ "$r" = ran ] || { rig_fault input "$label: the cast (console)" "$r"; return; }
		sleep 3; dm_rose "$(dm_points "$d0" "$from")" "$(dm_points "$(dc "$v" damage)" "$from")" && break
	done
	sleep 2; _dm_snap "$v"; d1=$DM_D; h1=$DM_H
	if ! is_num "$h0" || ! is_num "$h1"; then rig_broken game "$label" "no hp= in the $v's actions ($h0, $h1)"; return; fi
	lost=$(dm_less "$h0" "$h1"); read -r counted back <<<"$(dm_counted "$d0" "$d1" "$all")"
	if ! dm_rose "$(dm_points "$d0" "$from")" "$(dm_points "$d1" "$from")"; then
		warn "$label: the $v's player loses health to it, once" "three casts, none took any (hp $h0 -> $h1): misses"; return
	fi
	if dm_near_to "$lost" "$counted" "$DAMAGE_SELF_TOL"; then
		pass "$label: the $v's player loses health to it, once" "hp $h0 -> $h1 ($lost), counted $counted (given back $back)"
	else
		fail "$label: the $v's player loses health to it, once" "hp $h0 -> $h1 ($lost), counted $counted (given back $back); $(dc "$v" 'damage ours' | cut -c1-400)"
	fi
	expect_eq "$label: none of it an effect of a friend's stand-in" "$(dm_points "$d1" "$friend")" "$(dm_points "$d0" "$friend")"
}

# dm_burn_kill <runner> <NPC> <hitter> <copy> <hitter's id> <label>: an NPC nearly dead burns to death
dm_burn_kill() {
	local runner=$1 rid=$2 hitter=$3 wid=$4 hid=$5 label="$6: a killing burn" m share i
	# Only the game that runs it sets its health: a copy's own change is set back to its runner's word (CopyHealth). The
	# first run's set-up went to a game that no longer ran it (role=copy there) and never showed. Asked first: a runner
	# that no longer has it reads no max= (the last run's "no max=" was that, not the game's).
	dm_kept "$runner" "$rid" "$label" "$hitter" "$wid" || return
	m=$(combat_one "$(_combat_one "$runner" "$rid")" max); is_num "$m" || { rig_broken game "$label" "no max= of the NPC it runs: $(_combat_one "$runner" "$rid" | cut -c1-160)"; return; }
	share=$(awk -v l="$DAMAGE_LEFT" -v m="$m" 'BEGIN { printf "%.4f\n", l / m }')
	dm_hold "$hitter" "$DAMAGE_FLAMES" "$label" || return
	combat_bring "$runner" "$rid" "$share" || { rig_broken input "$label: set-up" "the $runner's console refused damageav"; return; }
	say "$label: set-up (console): the $runner's $rid brought to $DAMAGE_LEFT points"
	if ! wait_until "$NPC_WAIT" _dm_same "$runner" "$rid" "$hitter" "$wid"; then
		fail "$label: the $runner's set health reaches its copy" "$(_combat_hp "$runner" "$rid") there, $(_combat_hp "$hitter" "$wid") here after $NPC_WAIT s"
	fi
	# Held as long as the flames leg holds it (DAMAGE_HOLD). A stream that never took any health of the copy (our player's
	# points on it unchanged) is the aim's, as in the flames leg: the f6 run's host held it 1 s three times and the VM's
	# copy showed no new point of ours (us.lasting 581.2 before and after), so its NPC lived at 0.100.
	local u0 a0; u0=$(_dm_us "$hitter" "$wid"); a0=$(_dm_applied "$runner")
	for i in 1 2 3; do
		dm_near "$hitter" "$wid"; dm_clear_line "$hitter" "$wid"; act_press "$hitter" "trigger r 1 $DAMAGE_HOLD"
		wait_until 4 _combat_dead "$runner" "$rid" 1 && break
	done
	# Reached: our player's points on the copy rose, or the runner applied a hit of theirs. Dead without either, it died of
	# something else there (pkd092933: dead 5 s after its set health, killer 0, the VM's row the same as before the burn:
	# its last 6 points were taken by no deed of the hitter's), so no killer can be judged: the scene's, with the runner's
	# row of what took it.
	local reached=0; dm_rose "$u0" "$(_dm_us "$hitter" "$wid")" && reached=1
	{ is_num "$a0" && [ "$(_dm_applied "$runner")" -gt "$a0" ] 2>/dev/null; } && reached=1
	if [ "$reached" = 0 ] && _combat_dead "$runner" "$rid" 1; then
		rig_fault state "$label: the burn kills it" "it died with nothing of our player's taken from $wid and no hit of theirs applied: something else there took its last $DAMAGE_LEFT points; there: $(_dm_on "$runner" "$rid" | cut -c1-200); here: $(_dm_on "$hitter" "$wid" | cut -c1-160)"; return
	fi
	if [ "$reached" = 0 ]; then
		dm_missed "$hitter" "$wid" 150 "$label: the burn reaches the copy" "nothing of our player's took health of $wid: $(_dm_on "$hitter" "$wid" | cut -c1-160); aim: $(_dm_scene "$hitter" "$wid")"; return
	fi
	if ! _combat_dead "$runner" "$rid" 1; then
		fail "$label: the $runner's NPC dies of it" "$(_combat_one "$runner" "$rid" | cut -c1-200); $(_dm_on "$hitter" "$wid" | cut -c1-160); aim: $(_dm_scene "$hitter" "$wid")"; return
	fi
	pass "$label: the $runner's NPC dies of it" "$(_dm_on "$hitter" "$wid" | cut -c1-160); there: $(_dm_on "$runner" "$rid" | cut -c1-160)"
	if wait_until "$NPC_WAIT" _combat_dead "$hitter" "$wid" 1; then pass "$label: its copy is dead too" ""
	else fail "$label: its copy is dead too" "$(_combat_one "$hitter" "$wid" | cut -c1-200)"; fi
	expect_eq "$label: the $runner's game names the $hitter's player its killer" "$(combat_one "$(_combat_one "$runner" "$rid")" killer)" "$hid"
	expect_eq "$label: the $hitter's game names its player the killer" "$(combat_one "$(_combat_one "$hitter" "$wid")" killer)" "$hid"
}

# dm_wound <health>: the points to take: DAMAGE_WOUND, or DAMAGE_WOUND_PART percent of that health when it is more (a
# player of 60,000 lost 60 of them and showed 100 percent before and after)
dm_wound() { awk -v h="$1" -v w="$DAMAGE_WOUND" -v p="$DAMAGE_WOUND_PART" 'BEGIN { n = h * p / 100; n = (n == int(n)) ? n : int(n) + 1; print (n > w) ? n : w }'; }
# dm_heal <healer> <healed> <label>: Healing Hands held on a friend heals them in their own game
dm_heal() {
	local a=$1 b=$2 label="$3: the $1's Healing Hands heal the $2's player" h0 h1 f0 f1 m0 m1 r sid d id s0 wound
	# Walked up and aimed as at the copy (dm_near): the actions step's walk-up (a slow walk of 20 s, judged by the body's
	# heading) left the healer 1156 u short once and, 65 u off, facing away the other time; what the hands need is the
	# camera on the friend.
	sid=$(_dm_standin "$a") || { rig_fault state "$label: the $a's stand-in of the $b's player" "none"; return; }
	dm_hold "$a" "$DAMAGE_HEAL" "$label" || return
	dm_near "$a" "$sid"
	d=$(dist2 "$(pos_of "$a")" "$(standin_at "$a")")
	if ! is_num "$d" || [ "$d" -gt $((DAMAGE_REACH * 3)) ] || ! _dm_aimed "$a"; then
		rig_fault walk "$label: the $a walks up to the $b's player and looks at it" "${d:-?} u from it; ${DM_AIM:-no aim}"; return
	fi
	# The NPCs of the deeds before go on hitting a player whose shield is taken back: 100 points, less the wound of 60, less a
	# blow of 23, downed the host's player and ended the run (2026-12-22, 05:09:37). DAMAGE_HEAL_GUARD more for this leg.
	shield_on "$b" "$DAMAGE_HEAL_GUARD" >/dev/null
	_dm_healed "$a" "$b" "$label"
	shield_off "$b" "$DAMAGE_HEAL_GUARD"
}
# _dm_healed <healer> <healed> <label>: dm_heal's wound and its healing
_dm_healed() {
	local a=$1 b=$2 label=$3 h0 h1 f0 f1 m0 m1 r id s0 wound
	id=$(field player "$(dc "$b" 'session status')"); h0=$(_dm_player_hp "$b")
	if ! is_num "$id" || ! is_num "$h0" || _cmp "$h0" "<" $((DAMAGE_WOUND + 20)); then rig_fault state "$label: set-up" "player id '$id', health '$h0', a wound of $DAMAGE_WOUND"; return; fi
	wound=$(dm_wound "$h0")
	r=$(dc "$b" "console player.damageav health $wound"); [ "$r" = ran ] || { rig_fault input "$label: set-up" "$r"; return; }
	# The wound seen by both first: the heal after it is then a rise in both, not a health that never moved.
	if wait_until "$DAMAGE_WAIT" _dm_shares_meet "$a" "$b" "$id" down 90; then pass "$label: both games show the wound" "its own and the $a's: $(_dm_shares "$a" "$b" "$id")"
	else fail "$label: both games show the wound" "its own and the $a's: $(_dm_shares "$a" "$b" "$id") (percent)"; fi
	s0=$(_dm_share "$b"); is_num "$s0" || s0=100
	h0=$(_dm_player_hp "$b"); f0=$(_dm_helped "$b"); m0=$(act_own_field "$a" magickaSpent)
	act_press "$a" "trigger r 1 3000" wait:4
	# The healer's game sends it to the friend's (PlayerHits): its help is waited for, not read once.
	wait_until "$DAMAGE_WAIT" _dm_helped_up "$b" "$f0"
	h1=$(_dm_player_hp "$b"); f1=$(_dm_helped "$b"); m1=$(act_own_field "$a" magickaSpent)
	if _dm_more "$f0" "$f1" && dm_rose "$h0" "$h1"; then
		pass "$label" "hp $h0 -> $h1, healsTaken $f0 -> $f1"
		if wait_until "$DAMAGE_WAIT" _dm_shares_meet "$a" "$b" "$id" up $((s0 + 5)); then pass "$label: both games show the same health after it" "was $s0, now its own and the $a's: $(_dm_shares "$a" "$b" "$id")"
		else fail "$label: both games show the same health after it" "was $s0, now its own and the $a's: $(_dm_shares "$a" "$b" "$id") (percent)"; fi
	elif ! act_more "$m0" "$m1"; then rig_fault input "$label: the press" "the $a spent no magicka ($m0 -> $m1)"
	else
		# Said with what the healer's game noted and sent and what the friend's heard, so a spell that never took the
		# stand-in as its target is told from one lost on the way or refused.
		fail "$label" "hp $h0 -> $h1 (wounded by $wound), healsTaken $f0 -> $f1; the $a's: $(dc "$a" playerhits | grep -o 'heals[A-Za-z]*=[^ ]*' | tr '\n' ' '); the $b's: $(dc "$b" playerhits | cut -c1-300)"
	fi
	dc "$b" "console player.restoreav health $wound" >/dev/null
}

# dm_steady <who> <id|player> <on|off>: DAMAGE_HEALTH more health and none back by itself (set-up), and undone. A player
# is given PLAYER_SHIELD (steps.sh shield_on) instead: the NPC's fire, its fight and the friend's flames all reach the
# players, and one brought to 0 is downed, then dead in DownRules::BLEED_OUT, the host's death loading a save (the last
# run's host player fell to -2.2 with DAMAGE_HEALTH). Its undo heals the wounds before taking the shield back.
dm_steady() {
	local s="" m=-100; [ "$3" = off ] && { s=-; m=100; }
	if [ "$2" = player ]; then
		if [ "$3" = off ]; then
			[ "${SHIELD_GIVEN[$1]:-0}" -gt 0 ] || return 0   # taken back already, the healing with it
			shield_off "$1"
		else shield_on "$1" >/dev/null; fi
	else
		dc "$1" "console $2.modav health $s$DAMAGE_HEALTH" >/dev/null
	fi
	dc "$1" "console $2.modav healratemult $m" >/dev/null
}

# _dm_within <who> <id> <u>: that game's player is within that far of that NPC or copy there
_dm_within() { local d; d=$(_combat_reach "$1" "$2"); is_num "$d" && [ "$d" -le "$3" ]; }
# _dm_paired <hitter>: its player within DAMAGE_PAIR of its stand-in of the runner's
_dm_paired() { local d; d=$(dist2 "$(pos_of "$1")" "$(standin_at "$1")"); is_num "$d" && [ "$d" -le "$DAMAGE_PAIR" ]; }

# _dm_at <who> <id>: "x y z" of that NPC or copy in that game (nothing when not read)
_dm_at() { combat_one "$(_combat_one "$1" "$2")" at | tr -d '()' | tr ',' ' ' | awk 'NF == 3'; }
# _dm_busy <runner> <its NPC> <hitter> <the copy>: why either game has the actor busy (`knocks state` busy=: furniture, a
# pair, a saddle, our own NPC sitting); nothing when neither has
_dm_busy() { local a b; a=$(kn_busy "$1" "$2"); b=$(kn_busy "$3" "$4"); [ -z "$a$b" ] || echo "the $1: ${a:-none}, the $3: ${b:-none}"; return 0; }

# dm_pick <runner> <hitter> <foes> <label> [<keys tried already>]: as combat_pick (it sets COMBAT_KEY, COMBAT_R, COMBAT_W
# and COMBAT_KIND), of the foes in their order (dm_rank's), passing over those tried already and, while one is free, those
# busy in either game: an NPC sitting in furniture (the f9 run's 0001348A, sitting in the knocks step after: busy=sitting
# where it ran, furniture in the other game) is the one a fight's call left where it was. 1 when there is none.
dm_pick() {
	local runner=$1 hitter=$2 foes=$3 label=$4 skip=" ${5:-} " k r w kd b first=""
	while read -r k r w kd; do
		[ -n "$k" ] || continue
		case "$skip" in *" $k "*) continue ;; esac
		combat_pick "$runner" "$k $r $w $kd" "$label" || continue
		b=$(_dm_busy "$runner" "$r" "$hitter" "$w")
		[ -z "$b" ] && return 0
		say "$label: $k is busy ($b): one in furniture stays put; the next"
		[ -n "$first" ] || first="$k $r $w $kd"
	done <<<"$foes"
	[ -n "$first" ] || return 1
	read -r COMBAT_KEY COMBAT_R COMBAT_W COMBAT_KIND <<<"$first"
	say "$label: every one left is busy: $COMBAT_KEY all the same"
}

# dm_walk <who> <id> <reach> <where: a command that prints "x y z" of it>: dm_near, and a walk that stuck short (the pad
# steers straight at it: VirtualPad::Frame, PadPlan::Walk's kStuck after STUCK_AFTER with under STUCK_GAIN gained) side-
# steps round what stopped it (npcs_detour: NPC_DETOUR to the left, then to the right) and walks up again. Said.
dm_walk() {
	local who=$1 id=$2 reach=$3 side at dx dy k; shift 3
	dm_near "$who" "$id" "$reach"
	for side in left right; do
		[[ $DM_WALK == *stuck* ]] || return 0
		at=$("$@"); [ -n "$at" ] || return 0
		read -r dx dy < <(npcs_detour "$(pos_of "$who")" "$at" "$side")
		say "damage: the $who's walk to $id stuck ($(cut -c1-100 <<<"$DM_WALK")): a side-step $side, to ($dx,$dy), and up again"
		dc "$who" "lookat stop" >/dev/null
		if [[ $(dc "$who" "walkto $dx $dy 0.7 150 $DAMAGE_WALK") == walking* ]]; then
			for ((k = 0; k <= DAMAGE_WALK; k++)); do _npcs_walk_over "$who" && break; sleep 1; done
		fi
		dm_near "$who" "$id" "$reach"
	done
}

# _dm_apart <runner> <NPC> <hitter> <copy>: how far apart the two games have it
_dm_apart() { local d; d=$(dist2 "$(_dm_at "$1" "$2")" "$(_dm_at "$3" "$4")"); echo "the two games have it ${d:-?} u apart"; }

# dm_gather <runner> <NPC> <hitter> <copy> <label>: all three together before the deeds. False when not, with DM_FAULT
# (the rig fault's signal, check and reason) said for the caller: 1 when another NPC may do (a walk short of it), 2 when
# not (no stand-in).
# A run picked the runner's nearest person, 3284 u off in Riverwood, and the hitter's walk up to it (DAMAGE_WALK)
# never got there; the runner then let go of its NPC as it left its loaded world, and the friend's game took it (dm_kept),
# so every later deed was on an NPC the hitter's own game ran. Now the NPC, set on the runner's player, comes to it (its
# own fight's pathing; within DAMAGE_COME); when it does not, the runner's player walks up to it (the pad, round what
# stops it: dm_walk). Then the hitter's player walks up to the runner's (its stand-in there). No one is placed: both
# walk, and the NPC fights near both, loaded in both games for the whole step, as the hold (DESIGN "Who runs it") needs.
DM_FAULT=()
dm_gather() {
	local runner=$1 rid=$2 hitter=$3 wid=$4 label="$5: the NPC fights by both players (set-up)" sid
	DM_FAULT=()
	if ! wait_until "$DAMAGE_COME" _dm_within "$runner" "$rid" "$DAMAGE_FIGHT_NEAR"; then
		say "$label: $rid is $(_combat_reach "$runner" "$rid") u from the $runner's player after $DAMAGE_COME s: the $runner's player walks up to it"
		dm_walk "$runner" "$rid" $((DAMAGE_FIGHT_NEAR / 2)) _dm_at "$runner" "$rid"; dc "$runner" "lookat stop" >/dev/null
	fi
	if ! _dm_within "$runner" "$rid" "$DAMAGE_FIGHT_NEAR"; then
		DM_FAULT=(walk "$label" "the $runner's player $(_combat_reach "$runner" "$rid") u from $rid (at most $DAMAGE_FIGHT_NEAR); walk: $(cut -c1-140 <<<"${DM_WALK:-none}")"); return 1
	fi
	sid=$(_dm_standin "$hitter") || { DM_FAULT=(state "$label: the $hitter's stand-in of the $runner's player" "none"); return 2; }
	_dm_paired "$hitter" || { dm_walk "$hitter" "$sid" $((DAMAGE_PAIR / 2)) standin_at "$hitter"; dc "$hitter" "lookat stop" >/dev/null; }
	if ! _dm_paired "$hitter" || ! _dm_within "$hitter" "$wid" $((DAMAGE_FIGHT_NEAR + DAMAGE_PAIR)); then
		DM_FAULT=(walk "$label" "the $hitter's player $(dist2 "$(pos_of "$hitter")" "$(standin_at "$hitter")") u from the $runner's (at most $DAMAGE_PAIR), $(_combat_reach "$hitter" "$wid") u from the copy; walk: $(cut -c1-140 <<<"${DM_WALK:-none}")"); return 1
	fi
	say "$label: the $runner's player $(_combat_reach "$runner" "$rid") u from $rid, the $hitter's $(_combat_reach "$hitter" "$wid") u from its copy"
}

# dm_take <runner> <hitter> <label> [<keys tried already>]: the runner's game takes over an NPC the hitter's runs, so the
# way has one to hurt. Both players stand together and the host's game, asked first, runs every NPC near them: the VM ran
# none the last run (the WARN). The runner's console sets its copy of one the hitter runs (dm_pick's: a person first, on
# the runner's player's level, free, the nearest) on the runner's player (startcombat, set-up): its player fought by it,
# the runner's game claims it as a fight (NpcRules::Decide, kFight), and the book gives it over while the hitter's player
# has not fought it (common/NpcBook.h). False when none changed hands within DAMAGE_TAKE (said).
dm_take() {
	local runner=$1 hitter=$2 label="$3: the $1's game takes over an NPC to hurt (set-up)" hid foes rows
	hid=$(field player "$(dc "$hitter" 'session status')"); rows=$(_npcs_rows "$hitter")
	foes=$(dm_rank "$rows" "$(combat_foes "$rows" "$(_npcs_rows "$runner")" "$hid" "$(pos_of "$runner")" human)" "$(pos_of "$runner")")
	dm_pick "$hitter" "$runner" "$foes" "$label" "${4:-}" || { say "$label: the $hitter runs none to take either"; return 1; }
	say "$label: the $runner's console sets its copy $COMBAT_W of $COMBAT_KEY on its player (startcombat), to take it over"
	dc "$runner" "console $COMBAT_W.startcombat player" >/dev/null
	if wait_until "$DAMAGE_TAKE" _dm_runs "$runner" "$COMBAT_W"; then say "$label: $COMBAT_KEY is the $runner's now"; return 0; fi
	say "$label: $COMBAT_KEY not the $runner's after $DAMAGE_TAKE s: $(_combat_one "$runner" "$COMBAT_W" | cut -c1-160)"
	dc "$runner" "console $COMBAT_W.stopcombat" >/dev/null
	return 1
}

# dm_choose <runner> <hitter> <runner's player id> <label> [<keys tried already>]: the way's NPC (COMBAT_KEY, COMBAT_R,
# COMBAT_W, COMBAT_KIND): one the runner runs that the hitter shows as a copy (combat_foes, a person first), on the
# runner's player's level (dm_rank), free (dm_pick); else one taken over from the hitter (dm_take). 1 when none.
dm_choose() {
	local runner=$1 hitter=$2 rid=$3 label=$4 tried=${5:-} rows foes
	rows=$(_npcs_rows "$runner")
	foes=$(dm_rank "$rows" "$(combat_foes "$rows" "$(_npcs_rows "$hitter")" "$rid" "$(pos_of "$runner")" human)" "$(pos_of "$runner")")
	dm_pick "$runner" "$hitter" "$foes" "$label" "$tried" && return 0
	dm_take "$runner" "$hitter" "$label" "$tried" || return 1
	rows=$(_npcs_rows "$runner")
	foes=$(dm_rank "$rows" "$(combat_foes "$rows" "$(_npcs_rows "$hitter")" "$rid" "$(pos_of "$runner")" human)" "$(pos_of "$runner")")
	dm_pick "$runner" "$hitter" "$foes" "$label" "$tried"
}

# dm_ready <runner> <hitter> <runner's player id> <label>: the way's NPC, set on the runner's player, and all three
# together (dm_gather), both players shielded; up to DAMAGE_TRIES NPCs, the next when the walks fell short of one (each
# put back first). 0 with COMBAT_R and COMBAT_W set; else 1, its WARN or rig fault recorded and everything put back.
dm_ready() {
	local runner=$1 hitter=$2 rid=$3 label=$4 tried="${5:-}" n rc x
	for ((n = 1; ; n++)); do
		if ! dm_choose "$runner" "$hitter" "$rid" "$label" "$tried"; then
			if [ -z "$tried" ]; then
				warn "$label: an NPC to hurt" "the $runner runs none, alive, grown, not essential or protected, that the $hitter shows as a copy, and took none over"
			else
				rig_fault "${DM_FAULT[0]:-walk}" "${DM_FAULT[1]:-$label}" "${DM_FAULT[2]:-not gathered}; no other NPC to try (tried:$tried)"
			fi
			return 1
		fi
		DM_KEY=""; [[ $COMBAT_KEY =~ ^[0-9A-F]{8}$ ]] && DM_KEY=$COMBAT_KEY
		dm_tried "$COMBAT_KEY"
		say "$label: the NPC: $COMBAT_KEY, a $COMBAT_KIND ($COMBAT_R in the $runner's game, its copy $COMBAT_W in the $hitter's)"
		if ! combat_engage "$runner" "$COMBAT_R" "$label"; then npccombat_putback "$runner" "$hitter" "$COMBAT_R"; return 1; fi
		# both players shielded while the NPC comes to the fight and they gather (the down guard stays the backstop)
		for x in "$runner" "$hitter"; do dm_steady "$x" player on; done
		dm_holding "$runner" "$COMBAT_R" dm_gather "$runner" "$COMBAT_R" "$hitter" "$COMBAT_W" "$label"; rc=$?
		[ $rc = 0 ] && return 0
		[ $rc = 1 ] && dm_gave "$COMBAT_KEY" "not gathered, ${DM_FAULT[2]:-?}; $(_dm_apart "$runner" "$COMBAT_R" "$hitter" "$COMBAT_W")"
		npccombat_putback "$runner" "$hitter" "$COMBAT_R"
		for x in "$runner" "$hitter"; do dm_steady "$x" player off; done
		tried="$tried $COMBAT_KEY"
		if [ $rc != 1 ] || [ "$n" -ge "$DAMAGE_TRIES" ]; then
			rig_fault "${DM_FAULT[0]:-walk}" "${DM_FAULT[1]:-$label}" "${DM_FAULT[2]:-not gathered}${tried:+ (tried:$tried)}"; return 1
		fi
		say "$label: not gathered by $COMBAT_KEY (${DM_FAULT[2]:-?}): the next NPC"
	done
}

damage_way() {
	local DM_TRIED="" DM_GAVE="" DM_GAVE_SAID="" DM_UNREACHED=0 DM_LAST=0
	_damage_way "$@"
	[ -n "$A_RIG_STOPPED" ] || dm_reach_judged "damage: the $2 hurts the $1's NPC"
}
_damage_way() {
	local runner=$1 hitter=$2 label="damage: the $2 hurts the $1's NPC" rid hid r w x kind sid l0 k0 steady=off swap=0 none=0 only=0
	section "$label"
	rid=$(field player "$(dc "$runner" 'session status')"); hid=$(field player "$(dc "$hitter" 'session status')")
	if ! is_num "$rid" || ! is_num "$hid"; then rig_broken game "$label" "no player ids (runner '$rid', hitter '$hid')"; return; fi
	dm_ready "$runner" "$hitter" "$rid" "$label" || return
	r=$COMBAT_R; w=$COMBAT_W
	dm_npc_steady() { [ "$steady" = "$1" ] && return; steady=$1; dm_steady "$runner" "$r" "$1"; dm_steady "$hitter" "$w" "$1"; }
	dm_npc_steady on
	for x in "$DAMAGE_FLAMES" "$DAMAGE_WALL" "$DAMAGE_HEAL"; do dc "$hitter" "console player.addspell $x" >/dev/null; done
	for x in "$DAMAGE_SWORD" "$DAMAGE_FIRE_SWORD"; do dc "$hitter" "console player.additem $x 1" >/dev/null; done
	dc "$hitter" "console player.modav magicka $DAMAGE_HEALTH" >/dev/null
	say "$label: set-up (console): the NPC and its copy given $DAMAGE_HEALTH health, both players $PLAYER_SHIELD, none of it coming back by itself; the $hitter's player given $DAMAGE_HEALTH magicka, the spells and the swords"

	# each deed with the runner's fight kept going (dm_fight_on): the NPC stays the runner's while the hitter hurts it
	# An NPC the hitter's fight took over (NpcBook: the other's claim wins once the runner's lapses) is put back and a fresh
	# one taken for the next deed: c221218 and a03bc6f lost every deed after the first hand-over (12 and 7) as the rig's.
	local used="$COMBAT_KEY"
	# dm_next: the NPC put back, another taken; with none other within reach the same may be taken again (its deeds are then
	# made as before, none left out). The players' own shields come off first: dm_ready gives them anew.
	dm_next() {
		dm_npc_steady off
		npccombat_putback "$runner" "$hitter" "$r"
		for x in "$runner" "$hitter"; do dm_steady "$x" player off; done
		if ! dm_ready "$runner" "$hitter" "$rid" "$label" "$used"; then
			[ "$swap" = 1 ] && dm_ready "$runner" "$hitter" "$rid" "$label" "" || { none=$((none + 1)); return 1; }
			only=1
		fi
		swap=0; r=$COMBAT_R; w=$COMBAT_W; used="$used $COMBAT_KEY"; DM_WALK=""
		dm_npc_steady on
	}
	dm_fresh() {
		if [ "$swap" = 1 ]; then dm_next; return; fi
		_dm_runs "$runner" "$r" && return 0
		say "$label: $r changed hands (the $hitter's fight took it over): put back, a fresh NPC for the next deed"
		dm_next
	}
	dm_once_on() {
		DM_UNREACHED=0
		case $1 in
			made) dm_holding "$runner" "$r" dm_made_leg "$runner" "$r" "$hitter" "$w" "$label" ;;
			burn) dm_npc_steady off; dm_holding "$runner" "$r" dm_burn_kill "$runner" "$r" "$hitter" "$w" "$hid" "$label" ;;
			*) dm_holding "$runner" "$r" dm_kind "$runner" "$r" "$hitter" "$w" "$1" "$label" ;;
		esac
		[ "$DM_UNREACHED" = 1 ] || return 0
		dm_gave "${DM_KEY:-$r}" "$1: ${DM_WALK:0:90}; $(_dm_apart "$runner" "$r" "$hitter" "$w")"
		swap=1; [ "$(wc -w <<<"$DM_GAVE")" -ge "$DAMAGE_GIVE_UP" ] || [ "$only" = 1 ] && swap=0
		return 1
	}
	# dm_deed <kind|made|burn>: the deed on the NPC at hand and, when it can't be walked up to, once more on a fresh one.
	# 1 when there is no NPC to make it on.
	dm_deed() {
		if [ "$none" -ge 2 ]; then rig_fault state "$label: $1: an NPC to make it on" "none, twice over"; return 1; fi
		dm_fresh || return 1
		DM_LAST=0; [ "$(wc -w <<<"$DM_GAVE")" -ge $((DAMAGE_GIVE_UP - 1)) ] || [ "$only" = 1 ] && DM_LAST=1
		dm_once_on "$1" && return 0
		[ "$DM_LAST" = 1 ] && return 0
		say "$label: $1: $r is given up: put back, the deed made on a fresh NPC"
		if ! dm_fresh || [ "$only" = 1 ]; then rig_fault walk "$label: $1: it reaches the copy" "$r can't be walked up to, and there is no other NPC"; return 0; fi
		DM_LAST=1; dm_once_on "$1" || true
	}
	for kind in $DAMAGE_KINDS; do dm_deed "$kind" || break; done
	dm_deed made
	dc "$hitter" "lookat stop" >/dev/null

	# the enemy's fire, at each player
	sid=$(_dm_standin "$runner")
	l0=$(dm_looks "$(dc "$hitter" effects)" heard); k0=$(dm_looks "$(dc "$runner" effects)" sent)
	if [ -n "$sid" ]; then dm_hurt "$hitter" "$label: the NPC's fire at the $hitter's player" copy "$runner" "$r" "$sid"; dm_sent "$runner" "$r" "$hitter" "$sid" "$label"
	else rig_fault state "$label: the $runner's stand-in of the $hitter's player" "none"; fi
	dm_hurt "$runner" "$label: the NPC's fire at the $runner's player" runHere "$runner" "$r" player
	if ! _dm_looks_up "$runner" sent "$k0"; then
		warn "$label: the burn's look reaches the $hitter's game" "none said by the $runner (no effect with a look took hold)"
	elif wait_until "$DAMAGE_WAIT" _dm_looks_up "$hitter" heard "$l0"; then
		pass "$label: the burn's look reaches the $hitter's game" "heard $l0 -> $(dm_looks "$(dc "$hitter" effects)" heard)"
	else
		fail "$label: the burn's look reaches the $hitter's game" "sent $k0 -> $(dm_looks "$(dc "$runner" effects)" sent), heard $l0"
	fi

	# the killing burn, at its own health again; then the friend healed
	dm_deed burn
	dm_npc_steady off
	sleep "$COMBAT_FIGHT_HOLD"
	npccombat_putback "$runner" "$hitter" "$r"
	for x in "$runner" "$hitter"; do dm_steady "$x" player off; done
	dm_heal "$hitter" "$runner" "$label"   # after the shields: 60 points of 5000 more would show in no share
	dc "$hitter" "lookat stop" >/dev/null
	act_own_drawn "$hitter" && act_press "$hitter" "button x 100"
	dc "$hitter" "console player.modav magicka -$DAMAGE_HEALTH" >/dev/null
	for x in "$DAMAGE_SWORD" "$DAMAGE_FIRE_SWORD"; do dc "$hitter" "console player.removeitem $x 1" >/dev/null; done
	say "$label: put back (console): both players' health and the $hitter's magicka, the swords"
}

step_damage() {
	local w s
	for w in host vm; do still $w; done
	section "damage: each game counts every loss of health"
	for w in host vm; do
		s=$(dc $w damage)
		if [ "$(field counting "$s")" != 1 ]; then fail "damage: the $w counts losses (its hooks)" "$(cut -c1-120 <<<"$s")"; return; fi
		pass "damage: the $w counts losses (its hooks)" ""
	done
	leg -p host vm damage_way host vm
	leg -p vm host damage_way vm host
	section "damage: hits and losses, both games"
	for w in host vm; do
		s=$(dc $w npcs); expect_none_of "$w: no hit on a copy lost (never answered)" "$(field hitsLost "$s")" "$(field hitsSent "$s")" "hits on copies sent"
		say "damage: $w: $(dc $w damage | cut -c1-900)"
	done
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init damagetest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	verdicts() { cut -f1 "$A_RESULTS" | tr '\n' ' '; }

	# replies in the format the plugin writes (Damage::Command, Effects::Command)
	ON='0001A67C: us.blow=2/14.5 us.lasting=12/30.5 runHere.blow=1/7.0 held=4/12.0'
	ALL='counting=1 recovering=0 held=1/2.0 us>copy.lasting=12/34.5:sent copy>us.effect=1/25.0:stands runHere>us.blow=2/10.0:stands standIn>us.effect=1/8.0:back'
	FX='active=1 ours: heldBack=1 both=2 sent=3 noKey=0 | theirs: heard=0 applied=9 | slowTime: sent=8 heard=0 | made: sent=2 applied=1 full=0 | looks: sent=5 heard=4 shown=3 notHere=0 ours=0 none=0'
	t "points: one way" "$(dm_points "$ON" "us[.](lasting)")" 30.5
	t "points: every way of ours" "$(dm_points "$ON" "us[.][a-z]+")" 45.0
	t "points: none" "$(dm_points "0001A67C: nothing" "us[.][a-z]+")" 0.0
	t "points: on us, from all" "$(dm_points "$ALL" "[A-Za-z]+>us[.][a-z]+")" 43.0
	t "points: on us, from a copy" "$(dm_points "$ALL" "copy>us[.](effect|lasting)")" 25.0
	t "others: never ours, never what was held" "$(dm_others "$ON")" 7.0
	t "others: never a blow given back" "$(dm_others "$ON standIn.blow=2/28.9:back")" 7.0
	t "others: an effect judged back that took hold is a loss" "$(dm_others "$ON standIn.lasting=1/3.0:back")" 10.0
	t "made: sent, not our other effects'" "$(dm_made "$FX" sent)" 2
	t "made: applied" "$(dm_made "$FX" applied)" 1
	t "looks: heard" "$(dm_looks "$FX" heard)" 4
	t "once" "$(dm_once 0.10 35 350 0 350)" once
	t "once: by each game's own most health" "$(dm_once 0.10 40 400 0 350)" once
	t "once: others' there too" "$(dm_once 0.12 35 350 7 350)" once
	t "once: not, twice" "$(dm_once 0.20 35 350 0 350)" more
	t "once: not, never" "$(dm_once 0.00 35 350 0 350)" less
	t "once: no most health read" "$(dm_once 0.00 35 0 0 350)" unread
	t "once: emptied, more taken than it had" "$(dm_once 1.00 453.7 408 0 408 0.025 1.00)" emptied
	t "once: emptied only when all it had went" "$(dm_once 0.50 453.7 408 0 408 0.025 1.00)" less
	t "rose: a small burn" "$(dm_rose 1.0 1.2 && echo yes)" yes
	t "rose: not" "$(dm_rose 1.0 1.0 || echo no)" no
	t "every kind has its way of taking" "$(for k in $DAMAGE_KINDS; do [ -n "$(dm_wanted "$k")" ] || echo "$k"; done)" ""

	# One kind, both games faked: the deed takes 35 of 350 from the copy and from the runner's NPC. DK_MODE: ok, twice
	# (the runner's loses it twice), never (the runner's loses none, the copy is given it back), miss (nothing taken),
	# other (taken by a blow alone), noburn (nothing more after the release), apart (the copy keeps its own health).
	fake_kind() {
		DK=$d/dk.$SRANDOM$SRANDOM; mkdir -p "$DK"; DK_MODE=$1; echo 0 > "$DK/lasting"; echo 0 > "$DK/blow"; echo 1.000 > "$DK/rhp"; echo 1.000 > "$DK/whp"
		dm_do() {
			DM_RELEASED=""
			case $DK_MODE in miss) return 0 ;; other) echo 10 > "$DK/blow"; return 0 ;; noburn) DM_RELEASED=35.0 ;; *) DM_RELEASED=24.0 ;; esac
			echo 35 > "$DK/lasting"; echo 0.900 > "$DK/rhp"; echo 0.900 > "$DK/whp"
			case $DK_MODE in
				twice) echo 0.800 > "$DK/rhp"; echo 0.800 > "$DK/whp" ;;
				never) echo 1.000 > "$DK/rhp"; echo 1.000 > "$DK/whp" ;;
				apart) echo 0.700 > "$DK/whp" ;;
			esac
		}
		dc() { case "$1 $2" in
			"vm damage on "*) echo "0001A690: us.blow=1/$(<"$DK/blow").0 us.lasting=9/$(<"$DK/lasting").0" ;;
			"host damage on "*) echo "0001A690: nothing held=9/35.0" ;;
			"host npcs "*) echo "npcs=1 | 0001A690 role=run hp=$(<"$DK/rhp") max=350" ;;
			"vm npcs "*) echo "npcs=1 | 0001A690 role=copy hp=$(<"$DK/whp") max=350" ;;
			*) echo ran ;; esac; }
		( A_OUT=$d/dk$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dk >/dev/null; dm_kind host 0001A690 vm 0001A690 flames t >/dev/null; verdicts )
	}
	t "kind: taken as ours, goes on, the same in both, once" "$(fake_kind ok)" "PASS PASS PASS PASS "
	t "kind: counted twice fails" "$(fake_kind twice)" "PASS PASS PASS FAIL "
	t "kind: never counted there fails" "$(fake_kind never)" "PASS PASS PASS FAIL "
	t "kind: a miss is the rig's" "$(fake_kind miss)" "RIG "
	t "kind: only a blow counted, the burn not ours, fails" "$(fake_kind other)" "FAIL "
	t "kind: nothing after the release is a WARN" "$(fake_kind noburn)" "PASS WARN PASS PASS "
	t "kind: a copy left at another health fails" "$(fake_kind apart)" "PASS PASS FAIL PASS "

	# An enemy's fire at a player, faked. DH_MODE: ok, double (more health lost than counted), miss, back (a stand-in's blow
	# given back meanwhile: counted, never lost), friend (a stand-in's
	# effect took some).
	fake_hurt() {
		DH=$d/dh.$SRANDOM$SRANDOM; DH_MODE=$1; echo 0 > "$DH"
		dc() { local c hp=400 p=0 s=0 b=0.0; c=$(<"$DH"); [ "$DH_MODE" = miss ] && c=0
			if [ "$c" != 0 ]; then p=25; hp=375; [ "$DH_MODE" = double ] && hp=350; [ "$DH_MODE" = friend ] && { s=5; hp=370; }; [ "$DH_MODE" = back ] && b=19.6; fi
			case "$2" in
				damage) echo "counting=1 copy>us.effect=1/$p.0:stands standIn>us.effect=1/$s.0:back standIn>us.blow=1/$b:back" ;;
				actions) echo "actions hooked=1 hp=$hp.0/400.0 | player 1 standin=FF000801" ;;
				*.cast*) echo 1 > "$DH"; echo ran ;;
				*) echo ran ;; esac; }
		( A_OUT=$d/dh$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dh >/dev/null; dm_hurt vm t copy host 0001A690 FF000801 >/dev/null; verdicts )
	}
	t "hurt: once, from the copy" "$(fake_hurt ok)" "PASS PASS "
	t "hurt: more lost than counted fails" "$(fake_hurt double)" "FAIL PASS "
	t "hurt: three misses are a WARN" "$(fake_hurt miss)" "WARN "
	t "hurt: a friend's effect that takes health fails" "$(fake_hurt friend)" "PASS FAIL "
	t "hurt: a stand-in's blow given back meanwhile is not a loss" "$(fake_hurt back)" "PASS PASS "
	# _dm_snap: a blow that lands between the counts and the health read is read with both (the counts read again).
	SN=$d/sn; echo 0 > "$SN"
	dc() { local c; c=$(<"$SN")
		case "$2" in
			actions) echo 1 > "$SN"; echo "actions hp=375.0/400.0" ;;
			damage) [ "$c" = 0 ] && echo "runHere>us.blow=1/10.0:stands" || echo "runHere>us.blow=2/35.0:stands" ;; esac; }
	_dm_snap vm
	t "snap: a blow between the two reads is read with the health" "$DM_H $(dm_points "$DM_D" "[A-Za-z]+>us[.][a-z]+")" "375.0 35.0"
	t "points: kept leaves out the blows given back" "$(dm_points "$ALL standIn>us.blow=1/19.6:back" "[A-Za-z]+>us[.][a-z]+" kept)" 43.0
	t "points: back is the blows given back" "$(dm_points "$ALL standIn>us.blow=1/19.6:back" "[A-Za-z]+>us[.][a-z]+" back)" 19.6
	t "counted: kept and given back between two replies" "$(dm_counted "$ALL" "$ALL standIn>us.blow=1/19.6:back runHere>us.effect=1/3.0:stands" "[A-Za-z]+>us[.][a-z]+")" "3.0 19.6"

	# A target-actor spell at a friend, faked (protocol 39's pipe). DS_MODE: ok, none (no such spell), unsent (the runner
	# sent nothing), lost (sent, never put on), resisted (heard, not taken), dupe (heard twice), uncounted (its loss not counted).
	fake_sent() {
		DS=$d/ds.$SRANDOM$SRANDOM; DS_MODE=$1; echo 0 > "$DS"
		dc() { local c s=0 a=0 n=0 u=0 hp=400 p=0; c=$(<"$DS")
			if [ "$c" != 0 ]; then
				[ "$DS_MODE" != unsent ] && s=1
				case $DS_MODE in ok | dupe | uncounted) a=1; hp=380; p=20 ;; resisted) n=1 ;; esac
				[ "$DS_MODE" = dupe ] && u=1; [ "$DS_MODE" = uncounted ] && p=0
			fi
			case "$2" in
				'playerhits find') [ "$DS_MODE" = none ] && echo "spell=none" || echo "spell=0002B96B magnitude=20.0" ;;
				'playerhits last') echo "sent: none | applied: #1" ;;
				playerhits) echo "playerHits active=1 run=00000001 sent=$s spared=0 unsent=0 heard=$((a + n)) applied=$a refused=$n dupes=$u notTaken=$n noItem=0" ;;
				damage) echo "counting=1 copy>us.effect=1/$p.0:stands" ;;
				'npcs 0001A690') [ "$DS_MODE" = handed ] && echo "npcs=1 | 0001A690 local=0001A690 owner=2 role=copy" || echo "npcs=1 | 0001A690 local=0001A690 owner=1 role=run" ;;
				actions) echo "actions hooked=1 hp=$hp.0/400.0 | player 1 standin=FF000801" ;;
				*.cast*" instant") echo 1 > "$DS"; echo ran ;;
				*.cast*) echo "error: the game refused it: it did not compile" ;;
				*) echo ran ;; esac; }
		( A_OUT=$d/ds$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init ds >/dev/null; dm_sent host 0001A690 vm FF000801 t >/dev/null; verdicts )
	}
	t "sent: sent, put on once, counted" "$(fake_sent ok)" "PASS PASS PASS PASS "
	t "sent: no such spell is a WARN" "$(fake_sent none)" "WARN "
	t "sent: never sent fails" "$(fake_sent unsent)" "FAIL "
	t "sent: never put on fails" "$(fake_sent lost)" "PASS FAIL "
	t "sent: resisted is a WARN" "$(fake_sent resisted)" "PASS WARN "
	t "sent: an NPC the runner no longer runs is a rig fault, no cast" "$(fake_sent handed; cat "$DS")" "RIG 0"
	t "sent: heard twice fails" "$(fake_sent dupe)" "PASS PASS FAIL PASS "
	t "sent: its loss not counted fails" "$(fake_sent uncounted)" "PASS PASS PASS FAIL "

	# A killing burn, faked. DB_MODE: ok, alive (it never dies), nobody (the runner names no killer), copylives, handed
	# (the hitter's game took the NPC over: the runner's console would change a copy), missed (the stream never reached
	# the copy), elsewhere (it dies with nothing of ours taken).
	fake_burn() {
		DB=$d/db.$SRANDOM$SRANDOM; DB_MODE=$1; echo 0 > "$DB"; echo 6 > "$DB.u"
		dm_hold() { return 0; }; dm_near() { :; }
		act_press() { [ "$DB_MODE" = missed ] || [ "$DB_MODE" = elsewhere ] || echo $(($(<"$DB.u") + 5)) > "$DB.u"; [ "$DB_MODE" = alive ] || [ "$DB_MODE" = missed ] || echo 1 > "$DB"; }
		dc() { local x k=2 role=copy; x=$(<"$DB"); [ "$1" = host ] && [ "$DB_MODE" != handed ] && role=run; [ "$1" = vm ] && [ "$DB_MODE" = copylives ] && x=0; [ "$1" = host ] && [ "$DB_MODE" = nobody ] && k=0
			case "$2" in
				'npcs '*) echo "npcs=1 | 0001A690 role=$role hp=0.100 dead=$x sessionDead=$x killer=$k health=50 max=50" ;;
				'damage on '*) echo "0001A690: us.lasting=3/$(<"$DB.u").0" ;;
				*) echo ran ;; esac; }
		( A_OUT=$d/db$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init db >/dev/null; dm_burn_kill host 0001A690 vm 0001A690 2 t >/dev/null; verdicts )
	}
	t "killing burn: dead in both, the hitter its killer" "$(fake_burn ok)" "PASS PASS PASS PASS "
	t "killing burn: it never dies fails" "$(fake_burn alive)" "FAIL "
	t "killing burn: a stream that never reached the copy is the rig's" "$(fake_burn missed)" "RIG "
	t "killing burn: dead of something else, nothing of ours taken, is the rig's" "$(fake_burn elsewhere)" "RIG "
	t "killing burn: no killer named fails" "$(fake_burn nobody)" "PASS PASS FAIL PASS "
	t "killing burn: a copy that lives on fails" "$(fake_burn copylives)" "PASS FAIL PASS PASS "
	t "killing burn: an NPC that changed hands is the rig's" "$(fake_burn handed)" "RIG "

	# The gathering before the deeds, faked. DG_MODE: ok (it comes, the hitter walks up), walk (it never comes, the
	# runner's player walks up to it), far (it stays off, the walk falls short), apart (the hitter's walk falls short),
	# stuck (the runner's walk sticks, a side-step gets it round), wall (it sticks each time). Prints gathered, or the
	# fault's signal and the code dm_gather gave (1: another NPC may do); no verdict is recorded by dm_gather itself.
	fake_gather() {
		DG=$d/dg.$SRANDOM$SRANDOM; DG_MODE=$1; echo 3284 > "$DG"; echo 900 > "$DG.h"; echo 0 > "$DG.s"
		_combat_reach() { [ "$1" = host ] && cat "$DG" || echo 400; }
		dm_near() {
			if [ "$1" = host ]; then
				case $DG_MODE in
					far) DM_WALK="not walking; last: arrived" ;;
					stuck | wall) if [ "$(<"$DG.s")" = 0 ] || [ "$DG_MODE" = wall ]; then DM_WALK="not walking; last: stuck to 0001A690 dist=1391 closest=1256"
						else DM_WALK="not walking; last: arrived"; echo 300 > "$DG"; fi ;;
					*) DM_WALK="not walking; last: arrived"; echo 300 > "$DG" ;;
				esac
			else DM_WALK="not walking; last: arrived"; [ "$DG_MODE" = apart ] || echo 200 > "$DG.h"; fi; }
		pos_of() { echo "0 0 0"; }; standin_at() { echo "$(<"$DG.h") 0 0"; }; _dm_at() { echo "0 1000 0"; }
		[ "$DG_MODE" = ok ] && echo 300 > "$DG"
		dc() { case "$2" in standins) echo "standins=1 standin=FF000801 at=(1,1,1)" ;; "walkto "*" "*" 0.7 150 "*) echo 1 > "$DG.s"; echo "walking" ;;
			walkto) echo "not walking; last: arrived" ;; *) echo ran ;; esac; }
		( A_OUT=$d/dg$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dg >/dev/null; local rc=0; dm_gather host 0001A690 vm 0001A690 t >/dev/null || rc=$?
			[ $rc = 0 ] && echo gathered || echo "${DM_FAULT[0]}:$rc"; verdicts )
	}
	t "gather: it comes, the hitter walks up" "$(fake_gather ok)" "gathered"
	t "gather: it never comes, the runner walks up to it" "$(fake_gather walk)" "gathered"
	t "gather: it stays off is a walk short, another NPC may do" "$(fake_gather far)" "walk:1"
	t "gather: the hitter's walk short is a walk short too" "$(fake_gather apart)" "walk:1"
	t "gather: a walk that sticks side-steps round it" "$(fake_gather stuck)" "gathered"
	t "gather: one that sticks either side is a walk short" "$(fake_gather wall)" "walk:1"
	# dm_near's walk: path_to (pathto, then walkto), DM_WALK its end, which dm_walk reads for "stuck". DN_PATH: how the
	# pathto ends (arrived, stuck, refused); the walkto after sticks, or with DN_PAD=refused never starts.
	fake_near() {
		( DN_PATH=$1 DN_PAD=${2:-stuck}; say() { :; }
		  dc() { case "$2" in
			"pathto "*) [ "$DN_PATH" = refused ] && echo "error: unknown command" || echo "pathing to 0001A690" ;;
			pathto) [ "$DN_PATH" = arrived ] && echo "not walking; last: arrived to 0001A690 dist=90" || echo "not walking; last: stuck (moved 2 in 5 s) to 0001A690 dist=900" ;;
			"walkto "*) [ "$DN_PAD" = refused ] && echo "error: no pad" || echo "walking to (1,1)" ;;
			walkto) echo "not walking; last: stuck to 0001A690 dist=880" ;;
			lookat) echo "looking at 0001A690 off=1 pitchOff=1" ;;
			*) echo ran ;; esac; }
		  dm_near host 0001A690; cut -c1-30 <<<"$DM_WALK" )
	}
	t "near: a pathto that arrives" "$(fake_near arrived)" "pathto: arrived to 0001A690 di"
	t "near: a pathto and a walkto that stick are stuck (dm_walk side-steps)" "$(fake_near stuck)" "walkto: stuck to 0001A690 dist"
	t "near: no walk starts is refused" "$(fake_near refused refused | cut -c1-25)" "refused: pathto replied '"
	t "detour: the side-step of a walk north is to its left first" "$(NPC_DETOUR=600 npcs_detour "0 0 0" "0 1000 0" left)" "-600 300"
	# dm_clear_line: on the copy already, nothing is done; on another, a side-step and a fresh aim, true once on it
	cl_fake() { DM_AIM="looking off=0 pitchOff=0 on=$1"; CL_N=0
		dc() { case "$2" in "walkto "*) echo walking ;; walkto) echo "not walking; last: arrived" ;; *) echo ran ;; esac; }
		pos_of() { echo "0 0 0"; }; _dm_at() { echo "0 500 0"; }; say() { :; }
		dm_near() { CL_N=$((CL_N + 1)); DM_AIM="looking off=0 pitchOff=0 on=$2"; }
		dm_clear_line host 0001A690 && echo "ok $CL_N" || echo "no $CL_N"; }
	t "clear line: on the copy, nothing done" "$(cl_fake 0001A690)" "ok 0"
	t "clear line: on none, nothing done" "$(cl_fake none)" "ok 0"
	t "clear line: on a stand-in, one side-step and on it" "$(cl_fake FF00091A)" "ok 1"

	# The way's NPCs in order: on the runner's player's level first (DAMAGE_LEVEL), the order kept within.
	ROWS=$'0001348A 1 run human 19625 -44254 158 - - - - - - 0001348A 0 0\n00013491 1 run human 20416 -46139 -73 - - - - - - 00013491 0 0\n0001A690 1 run human 17500 -45000 -250 - - - - - - 0001A690 0 0'
	FOES=$'0001348A 0001348A 0001348A human\n00013491 00013491 00013491 human\n0001A690 0001A690 0001A690 human'
	t "rank: those on the level first, the order kept" "$(DAMAGE_FAR=1000000 dm_rank "$ROWS" "$FOES" "17078 -45054 -274" | cut -d' ' -f1 | tr '\n' ' ')" "0001A690 0001348A 00013491 "
	t "rank: no z for the player keeps the order" "$(DAMAGE_FAR=1000000 dm_rank "$ROWS" "$FOES" "17078 -45054" | cut -d' ' -f1 | tr '\n' ' ')" "0001348A 00013491 0001A690 "
	t "rank: a wide level takes them all in order" "$(DAMAGE_FAR=1000000 DAMAGE_LEVEL=1000 dm_rank "$ROWS" "$FOES" "17078 -45054 -274" | cut -d' ' -f1 | tr '\n' ' ')" "0001348A 00013491 0001A690 "
	t "rank: on one level, those within DAMAGE_FAR first (f12: 3300-5000 u walks stuck)" "$(DAMAGE_LEVEL=1000 dm_rank "$ROWS" "$FOES" "17078 -45054 -274" | cut -d' ' -f1 | tr '\n' ' ')" "0001A690 0001348A 00013491 "
	t "rank: all far keeps the order" "$(DAMAGE_LEVEL=1000 DAMAGE_FAR=100 dm_rank "$ROWS" "$FOES" "17078 -45054 -274" | cut -d' ' -f1 | tr '\n' ' ')" "0001348A 00013491 0001A690 "

	# The pick: busy ones passed over while one is free, those tried passed over, every one busy taken all the same.
	fake_pick() {
		local busy=$1 skip=${2:-}
		dc() { case "$2" in
			"npcs "*) echo "npcs=1 | ${2#npcs } role=run essential=0 protected=0" ;;
			"knocks state "*) case " $busy " in *" ${2#knocks state } "*) echo "state id=${2#knocks state } busy=sitting" ;; *) echo "state id=${2#knocks state } busy=none" ;; esac ;;
			*) echo ran ;; esac; }
		dm_pick host vm "$FOES" t "$skip" >/dev/null && echo "$COMBAT_KEY" || echo none
	}
	t "pick: the first when free" "$(fake_pick "")" 0001348A
	t "pick: a sitting one passed over" "$(fake_pick 0001348A)" 00013491
	t "pick: those tried passed over" "$(fake_pick "" "0001348A 00013491")" 0001A690
	t "pick: every one busy, the first all the same" "$(fake_pick "0001348A 00013491 0001A690")" 0001348A
	t "pick: every one tried, none" "$(fake_pick "" "0001348A 00013491 0001A690")" none

	# Ready: an NPC whose walks fall short is put back and the next tried; DAMAGE_TRIES short is the rig's, once.
	# DR_SHORT: how many picks fall short before one gathers.
	fake_ready() {
		DR=$d/dr.$SRANDOM$SRANDOM; echo 0 > "$DR"; DR_SHORT=$1
		dm_choose() { local n; n=$(($(wc -w <<<"$5") + 1)); [ "$n" -le 3 ] || return 1; COMBAT_KEY=0001A69$n; COMBAT_R=$COMBAT_KEY; COMBAT_W=$COMBAT_KEY; COMBAT_KIND=human; }
		combat_engage() { :; }; npccombat_putback() { echo $(($(<"$DR") + 1)) > "$DR"; }; dm_steady() { :; }; dm_holding() { shift 2; "$@"; }
		dm_gather() { if [ "${2: -1}" -le "$DR_SHORT" ]; then DM_FAULT=(walk "$5: gather" "short of $2"); return 1; fi; DM_FAULT=(); }
		( A_OUT=$d/dr$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dr >/dev/null; DAMAGE_TRIES=3 dm_ready host vm 1 t >/dev/null && echo "ready $COMBAT_KEY"; echo "putback=$(<"$DR")"; verdicts )
	}
	t "ready: the first gathers" "$(fake_ready 0 | tr '\n' ' ')" "ready 0001A691 putback=0 "
	t "ready: the first short, the second gathers" "$(fake_ready 1 | tr '\n' ' ')" "ready 0001A692 putback=1 "
	t "ready: every try short is the rig's, once" "$(fake_ready 3 | tr '\n' ' ')" "putback=3 RIG "

	# ... with the real fight's set-up and put-back: every health and healing given is taken back, whichever NPC gathered. The
	# fight's own 5000 was not counted once: each NPC tried left 5000 on the runner's player, and its healing at none.
	fake_even() {
		( dm_short=$1; HP=$d/ev$SRANDOM$SRANDOM; : > "$HP"; A_OUT=$d/ev$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init ev >/dev/null
		  dc() { echo "$1 $2" >> "$HP"; case "$2" in npcs*) echo "npcs=1 | 0001A691 local=0001A691 combat=1 weapon=1 confidence=0 aggression=0" ;; actions) echo "actions hp=90000.0/90000.0" ;; *startcombat*) [ "$dm_short" = refused ] && echo "error: refused" || echo ran ;; *) echo ran ;; esac; }
		  dm_choose() { local n; n=$(($(wc -w <<<"$5") + 1)); [ "$n" -le 3 ] || return 1; COMBAT_KEY=0001A69$n; COMBAT_R=$COMBAT_KEY; COMBAT_W=$COMBAT_KEY; COMBAT_KIND=human; }
		  wait_until() { shift; "$@"; }; dm_holding() { shift 2; "$@"; }; _dm_apart() { :; }
		  dm_gather() { if [ "${2: -1}" -le "$dm_short" ]; then DM_FAULT=(walk "$5: gather" "short of $2"); return 1; fi; DM_FAULT=(); }
		  if DAMAGE_TRIES=3 dm_ready host vm 1 t >/dev/null; then npccombat_putback host vm "$COMBAT_R" >/dev/null; for x in host vm; do dm_steady $x player off; done; fi
		  echo "$(shield_sum "$HP") healing=$(awk '$3 == "player.modav" && $4 == "healratemult" { s[$1] += $5 } END { print s["host"] + 0 "," s["vm"] + 0 }' "$HP")" )
	}
	t "even: the first gathers, all taken back" "$(fake_even 0)" "given=15000 host=0 vm=0 healing=0,0"
	t "even: the second gathers, all taken back" "$(fake_even 1)" "given=30000 host=0 vm=0 healing=0,0"
	t "even: none gathers, all taken back" "$(fake_even 3)" "given=45000 host=0 vm=0 healing=0,0"
	t "even: the fight refused, all taken back" "$(fake_even refused)" "given=5000 host=0 vm=0 healing=0,0"

	# The runner's game no longer has its NPC: said as let go, not as a fight's takeover
	t "kept: an NPC gone from the runner's world is said so" "$(dc() { case "$2" in 'npcs '*) [ "$1" = host ] && echo "npcs=1 | 0001A690 local=00000000 owner=2 role=other kind=? at=none" || echo "npcs=1 | 0001A690 local=0001A690 owner=2 role=run fought=0" ;; esac; }
		( A_OUT=$d/dkp; mkdir -p "$A_OUT"; a_init dkp >/dev/null; dm_kept host 0001A690 t >/dev/null; cut -f4 "$A_RESULTS" | grep -c 'no longer has it loaded' ))" 1

	# An NPC an earlier deed killed is raised by its runner and the deed goes on; one that stays dead is the rig's.
	# DK_MODE: up (the resurrect takes in both games), stays (it never lives again).
	fake_raise() {
		DK=$d/dk.$SRANDOM$SRANDOM; DK_MODE=$1; echo 1 > "$DK"
		dc() { case "$2" in
			'npcs '*) local x; x=$(<"$DK"); echo "npcs=1 | 0001A690 local=0001A690 owner=1 role=run dead=$x sessionDead=$x hp=0.5" ;;
			*resurrect*) [ "$DK_MODE" = up ] && echo 0 > "$DK"; echo ran ;;
			*) echo ran ;; esac; }
		wait_until() { local s=$1; shift; "$@"; }
		( A_OUT=$d/dk$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dk >/dev/null; dm_kept host 0001A690 t vm FF000901 >/dev/null && echo kept; verdicts )
	}
	t "kept: a dead NPC is raised, the deed goes on" "$(fake_raise up)" "kept"
	t "kept: a raised NPC still dead is the rig's" "$(fake_raise stays)" "RIG "

	# A way's deeds on NPCs some of which no walk gets to: the deed is made on a fresh one, no kind left out. The NPCs are N1,
	# N2, ... in turn; FAR those the hitter's walk sticks short of; MISS: a kind that misses though its NPC is in reach.
	fake_way() {
		( FAR=$1 HAVE=${2:-9} MISS=${3:-}; W=$d/fw$SRANDOM$SRANDOM; A_OUT=$W; mkdir -p "$W"; a_init fw >/dev/null; N=0; DAMAGE_KINDS="flames poison"
		  dc() { case "$2" in 'session status') echo "player=1" ;; *) echo ran ;; esac; }
		  dm_ready() { local n; for ((n = 1; n <= HAVE; n++)); do case " $5 " in *" N$n "*) ;; *) COMBAT_KEY=N$n; COMBAT_R=N$n; COMBAT_W=N$n; DM_KEY=N$n; dm_tried "N$n"; return 0 ;; esac; done; rig_fault walk "$4" "no other"; return 1; }
		  at() { DM_WALK="walkto: arrived"; case " $FAR " in *" $1 "*) DM_WALK="walkto: stuck to $1 dist=225" ;; esac; }
		  deed() { echo "$1:$2" >> "$W/deeds"; at "$2"; if [[ $DM_WALK == *stuck* ]] || [ "$MISS" = "$1" ]; then dm_missed vm "$2" 150 "t: $1: it reaches the copy" nothing; else pass "t: $1" ""; fi; }
		  pos_of() { echo "0 0 0"; }; _dm_at() { [[ $DM_WALK == *stuck* ]] && echo "225 0 0" || echo "90 0 0"; }
		  dm_kind() { deed "$5" "$2"; }; dm_made_leg() { deed made "$2"; }; dm_burn_kill() { deed burn "$2"; }
		  dm_holding() { shift 2; "$@"; }; dm_steady() { :; }; npccombat_putback() { :; }; _dm_runs() { return 0; }; _dm_standin() { echo FF000801; }
		  dm_hurt() { :; }; dm_sent() { :; }; dm_heal() { :; }; dm_looks() { echo 0; }; _dm_looks_up() { return 0; }; wait_until() { return 0; }; act_own_drawn() { return 1; }
		  damage_way host vm >/dev/null
		  echo "$(tr '\n' ' ' < "$W/deeds")| $(cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{ printf "%s=%s ", $2, $1 }')| $(cut -f2,3 "$W/reach.tsv" | tr '\t' /)" )
	}
	t "way: every NPC in reach, one does for all" "$(fake_way "")" "flames:N1 poison:N1 made:N1 burn:N1 | PASS=5 | 0/1"
	t "way: one no walk gets to: the same deed on a fresh NPC, which stays; said, and no rig fault" "$(fake_way N1)" "flames:N1 flames:N2 poison:N2 made:N2 burn:N2 | PASS=5 | 1/2"
	t "way: more than half given up is a rig fault though every deed was made" "$(fake_way "N1 N3" 9)|$(fake_way "N1 N2")" "flames:N1 flames:N2 poison:N2 made:N2 burn:N2 | PASS=5 | 1/2|flames:N1 flames:N2 poison:N3 made:N3 burn:N3 | PASS=4 RIG=2 | 2/3"
	t "way: with none other to be had the deeds are made on the one there is" "$(fake_way N1 1)" "flames:N1 poison:N1 made:N1 burn:N1 | PASS=1 RIG=6 | 1/1"
	t "way: a miss within reach is the rig's, the NPC kept" "$(fake_way "" 9 poison)" "flames:N1 poison:N1 made:N1 burn:N1 | PASS=4 RIG=1 | 0/1"
	t "way: at most DAMAGE_GIVE_UP given up" "$(fake_way "N1 N2 N3 N4 N5 N6" | sed 's/.*| //')" 4/4
	t "way: without it (DAMAGE_GIVE_UP=0) every deed is lost on the one NPC, as before" "$(DAMAGE_GIVE_UP=0 fake_way N1)" "flames:N1 poison:N1 made:N1 burn:N1 | PASS=1 RIG=5 | 1/1"
	t "the summary has the count" "$(A_OUT=$d/rs; mkdir -p "$A_OUT"; printf 'way\t1\t3\tN1: stuck\n' > "$A_OUT/reach.tsv"; reach_summary | tail -1)" "  way: 1 of 3 (N1: stuck)"
	# dm_swing: at one no walk gets to, nothing is swung; at one in reach DAMAGE_SWINGS are
	fake_swing() { ( SW=$d/sw$SRANDOM$SRANDOM; : > "$SW"; dm_walk() { DM_WALK="walkto: $1"; }; pos_of() { echo "0 0 0"; }; _dm_at() { echo "$FAR_AT 0 0"; }; dm_clear_line() { :; }; act_press() { echo p >> "$SW"; }; _dm_us() { echo 0; }; _dm_up() { return 1; }
		dm_walk() { DM_WALK="walkto: stuck"; }; FAR_AT=$1; dm_swing vm N1; grep -c p "$SW" ); }
	t "swing: none at a copy it can't get to, all of them at one 140 u off" "$(fake_swing 225) $(fake_swing 140)" "0 $DAMAGE_SWINGS"

	# What a player made, faked. DP_MODE: ok, miss, lost (sent, never put on), elsewhere (the blow landed on another NPC).
	fake_made() {
		DP=$d/dp.$SRANDOM$SRANDOM; DP_MODE=$1; echo 0 > "$DP"
		dm_hold() { return 0; }; dm_swing() { [ "$DP_MODE" = miss ] || echo 1 > "$DP"; }
		dc() { local n a o; n=$(<"$DP"); a=$n; [ "$DP_MODE" = lost ] && a=0
			case "$2" in
				'effects poison made '*) echo "poisoned=1 poison=FF000900 made=1" ;;
				'effects last') o=0001A690; [ "$DP_MODE" = elsewhere ] && o=0001348C; echo "sent: FF000900 #0 (kind 0, both, made) on $o (runner player 1) | put on: none" ;;
				'npcs '*) echo "npcs=1 | 0001A690 role=run hp=1.000" ;;
				effects) echo "active=1 ours: sent=7 | made: sent=$n applied=$a full=0 | looks: sent=0" ;;
				*) echo ran ;; esac; }
		( A_OUT=$d/dp$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init dp >/dev/null; dm_made_leg host 0001A690 vm 0001A690 t >/dev/null; verdicts )
	}
	t "made: put on by the runner" "$(fake_made ok)" "PASS "
	t "made: a miss is the rig's" "$(fake_made miss)" "RIG "
	t "made: sent and never put on fails" "$(fake_made lost)" "FAIL "
	t "made: a blow on another NPC is the rig's" "$(fake_made elsewhere)" "RIG "

	# Healing Hands, faked. DE_MODE: ok, refused (the help turned away), nopress (nothing cast), far (the walk fell short), unseen (the
	# healer's game shows the wound and never the heal), never (it shows neither), weak (too little health to wound).
	fake_heal() {
		DE=$d/de.$SRANDOM$SRANDOM; DE_MODE=$1; DE_TOOK=$d/de.wound; echo 0 > "$DE"; echo 0 > "$DE.m"; echo 0 > "$DE.w"; DAMAGE_WAIT=1
		dm_hold() { return 0; }; dm_near() { DM_AIM="looking off=1 pitchOff=2 on=FF000801"; }; _dm_aimed() { return 0; }
		pos_of() { echo "0 0 0"; }; standin_at() { [ "$DE_MODE" = far ] && echo "1156 0 0" || echo "90 0 0"; }
		act_press() { [ "$DE_MODE" = nopress ] && return; echo 40 > "$DE.m"; [ "$DE_MODE" = refused ] || echo 1 > "$DE"; }
		dc() { local n; n=$(<"$DE"); case "$2" in
			playerhits) echo "playerHits active=1 healsSent=$n healsTaken=$n" ;;
			standins) echo "standins=1 standin=FF000801" ;;
			'session status') echo "connection=up player=1" ;;
			'console player.damageav'*) echo "${2##* }" > "$DE_TOOK"; echo $((${2##* } * 100 / ${DE_MAX:-100})) > "$DE.w"; echo ran ;;   # in percent of its health
			party) local w o t; w=$(<"$DE.w"); o=$((100 - w + n * 30)); t=$o; [ "$DE_MODE" = unseen ] && t=$((100 - w)); [ "$DE_MODE" = never ] && t=100
				if [ "$1" = host ]; then echo "ours health=$o travelling=0 | player 2 health=77 heard=1"; else echo "ours health=77 travelling=0 | player 1 health=$t travelling=0 heard=3"; fi ;;
			actions) echo "actions hp=$([ "$DE_MODE" = weak ] && echo 50 || echo $(((100 - $(<"$DE.w") + n * 30) * ${DE_MAX:-100} / 100))).0/${DE_MAX:-100}.0 magickaSpent=$(<"$DE.m") | player 1 standin=FF000801" ;;
			*) echo ran ;; esac; }
		( A_OUT=$d/de$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init de >/dev/null; dm_heal vm host t >/dev/null; verdicts )
	}
	t "heal: a friend's hands heal" "$(fake_heal ok)" "PASS PASS PASS "
	t "heal: a heal the healer's game never shows fails" "$(fake_heal unseen)" "PASS PASS FAIL "
	t "heal: a health the healer's game never shows fails, wound and heal" "$(fake_heal never)" "FAIL PASS FAIL "
	t "heal: a player with too little health to wound is the rig's" "$(fake_heal weak)" "RIG "
	t "heal: the wound is 60, or 15 percent of a large health" "$(dm_wound 100) $(dm_wound 400) $(dm_wound 401.5) $(dm_wound 60100)" "60 60 61 9015"
	t "heal: a player of 60,000 is wounded enough to show" "$(DE_MAX=60000 fake_heal ok) $(<"$d/de.wound")" "PASS PASS PASS  9000"
	t "heal: refused fails" "$(fake_heal refused)" "PASS FAIL "
	t "heal: nothing cast is the rig's" "$(fake_heal nopress)" "PASS RIG "
	t "heal: a walk that fell short is the rig's" "$(fake_heal far)" "RIG "

	# the step is wired into the harness: in STEPS after peace and before final, a session step, run by default
	t "damage is a step" "$(case " $STEPS " in *" damage "*) echo yes ;; esac)" yes
	t "damage comes after peace" "$(sed 's/ damage .*//' <<<" $STEPS " | grep -c ' peace')" 1
	t "damage comes before final" "$(sed 's/ final.*//' <<<" $STEPS " | grep -c ' damage')" 1
	t "damage needs a session" "$(case " $SESSION_STEPS " in *" damage "*) echo yes ;; esac)" yes
	t "damage runs by default" "$(case " $OPTIN_STEPS " in *" damage "*) echo no ;; *) echo yes ;; esac)" yes
	[ $bad -eq 0 ] && echo "damage.sh selftest: all ok" || echo "damage.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
