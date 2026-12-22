#!/bin/bash
# steps/mirror.sh: the rig step `mirror` and the mirror checks other steps make, sourced by steps.sh. Two-sided: each
# person is read in BOTH games as the game has it loaded (dev `describe`, src/DevCommands.cpp: the engine's own state of
# the actor, never the plugin's books of it), and the two answers are set side by side. Live play found what the plugin's
# own reports never showed: a stand-in with a dark face (its face texture missing), a copy's body that could not be
# searched, enemies fighting only the player whose game runs them, no compass mark for a friend, extra stand-ins after a
# save. Each of those is a difference between two games' loaded state, which this check reads.
#
#   step_mirror                                  the step (in the default run, right after see: the join's state)
#   mirror_faces <label>                         the faces first (below): the rig characters' differ, no stand-in shows
#                                                its preset's or its own game's player's, each player's is on its stand-in
#   mirror_players <label> [noface]              each player against its stand-in in the other game, both ways, and its
#                                                face on it (a player's own face changed since the step: a regression)
#   mirror_npcs <label> [max]                    up to max NPCs each game runs against their copies in the other
#   mirror_npc <label> <runner> <its local id> <other> <the copy's local id>   one NPC and its copy
#   mirror_kill <label> <runner> <rlocal> <hitter> <wlocal>   after a kill: mirror_npc, and the hitter (not the runner)
#                                                opens the killed copy's body (dev `use`): a ContainerMenu must open
#   mirror_inline <function> <args...>           the hook the other steps call (one line each): runs the check in a
#                                                run, nothing in their self-tests (MIRROR_INLINE)
#   bash tools/rig/steps/mirror.sh selftest      its reading, both games faked (CI runs it)
#
# What is compared (describe's key=value words, a line each in $A_OUT/mirror.txt):
#   must (a FAIL when they differ): race, sex, head part and tint counts, the 3D loaded, the face node, the head's
#     FaceGen geometries and how many have their diffuse and their tint texture (the dark face), the skin geometries and
#     their diffuse, worn armor (the inventory's), the biped's built 3D, each hand, cell and worldspace, dead; for an NPC
#     its health share too (within MIRROR_HEALTH)
#   should (a WARN): the skin's tint colour, in combat and whom it fights (the persons named the same in both games:
#     "player" and "standin:N" become p:<player id>); a player's health share against its stand-in's
#   place: within MIRROR_POS u on the ground (MIRROR_POS_DEAD for a body: each game's ragdoll falls its own way)
# Form ids are compared as describe names them, "<plugin>:<id in it>", so two load orders compare.

MIRROR_POS=${MIRROR_POS:-150}             # u: a stand-in or a copy from the one it shows, both at rest
MIRROR_POS_DEAD=${MIRROR_POS_DEAD:-400}   # u: a body from the runner's
MIRROR_HEALTH=${MIRROR_HEALTH:-0.05}      # a share of the most: an NPC's health in two games
MIRROR_NPCS=${MIRROR_NPCS:-2}             # NPCs each way in the whole step (each pair is two describes: kept short)
MIRROR_BODY_WAIT=${MIRROR_BODY_WAIT:-5}   # s for a body's ContainerMenu to open
MIRROR_COMPASS_AGE=${MIRROR_COMPASS_AGE:-5000}  # ms: a compass read older than this is stale (a WARN)
# The hooks in other steps run in a run, never in those steps' self-tests (whose fakes know no describe).
MIRROR_INLINE=${MIRROR_INLINE:-$([ "${VM_SSH:-}" = selftest-no-vm ] && echo 0 || echo 1)}

MIRROR_MUST_PLAYER="race sex headparts tints 3d face3d faceGeom faceDiffuse faceTint skinGeom skinDiffuse worn biped right left cell world dead"
MIRROR_SHOULD_PLAYER="skinTint combat target healthShare"
MIRROR_MUST_NPC="race sex headparts tints 3d face3d faceGeom faceDiffuse faceTint skinGeom skinDiffuse worn biped right left cell world dead healthShare"
MIRROR_SHOULD_NPC="skinTint combat target face"

mirror_inline() { [ "$MIRROR_INLINE" = 1 ] || return 0; "$@"; }

# mirror_norm <describe reply> <the describing game's player id>: persons named the same in both games
mirror_norm() { sed -E "s/(^| )target=player( |$)/\1target=p:$2\2/; s/(^| )target=standin:([0-9]+)( |$)/\1target=p:\2\3/" <<<"$1"; }
# mirror_value <key> <reply>: one field (field reads the first word of that key)
mirror_value() { field "$1" "$2"; }
# mirror_share_near <a> <b>: two health shares within MIRROR_HEALTH
mirror_share_near() { is_num "$1" && is_num "$2" && awk -v a="$1" -v b="$2" -v t="$MIRROR_HEALTH" 'BEGIN { d = a - b; if (d < 0) d = -d; exit !(d <= t) }'; }

# mirror_compare <label> <kind player|npc> <A's name> <A's reply> <B's name> <B's reply>: the fields side by side
mirror_compare() {
	local label=$1 kind=$2 an=$3 a=$4 bn=$5 b=$6 must should key va vb bad="" soft="" d tol
	if [ "$(field found "$a")" != 1 ] || [ "$(field found "$b")" != 1 ]; then
		fail "$label: both games have it loaded" "$an: ${a:-no reply} / $bn: ${b:-no reply}"
		return
	fi
	if [ "$kind" = player ]; then must=$MIRROR_MUST_PLAYER; should=$MIRROR_SHOULD_PLAYER; else must=$MIRROR_MUST_NPC; should=$MIRROR_SHOULD_NPC; fi
	for key in $must; do
		va=$(mirror_value "$key" "$a"); vb=$(mirror_value "$key" "$b")
		[[ " $a $b" == *" $key="* ]] || { bad+="$key: in neither reply; "; continue; }
		if [ "$key" = healthShare ]; then mirror_share_near "$va" "$vb" && continue
		elif [ "$va" = "$vb" ]; then continue; fi
		bad+="$key: $va | $vb; "
	done
	for key in $should; do
		va=$(mirror_value "$key" "$a"); vb=$(mirror_value "$key" "$b")
		if [ "$key" = healthShare ]; then mirror_share_near "$va" "$vb" && continue
		elif [ "$va" = "$vb" ]; then continue; fi
		soft+="$key: $va | $vb; "
	done
	tol=$MIRROR_POS; { [ "$(field dead "$a")" = 1 ] || [ "$(field dead "$b")" = 1 ]; } && tol=$MIRROR_POS_DEAD
	d=$(dist2 "$(xyz 'pos=' "$a")" "$(xyz 'pos=' "$b")")
	if ! is_num "$d"; then bad+="pos: $(field pos "$a") | $(field pos "$b"); "
	elif [ "$d" -gt "$tol" ]; then bad+="pos: ${d} u apart (at most $tol); "; fi
	mirror_save "$label" "$an" "$a" "$bn" "$b"
	# proof: a place neither game gave is in bad above
	if [ -z "$bad" ]; then pass "$label: the same in both games ($an | $bn)" "$(field race "$a") $(field worn "$a" | cut -c1-80) ${d:-?} u apart"
	else fail "$label: the same in both games ($an | $bn)" "${bad%; }"; fi
	[ -z "$soft" ] || warn "$label: ... and alike in how it fights and looks ($an | $bn)" "${soft%; }"
}

# mirror_save <label> <A's name> <A's reply> <B's name> <B's reply>: both answers, a key=value line each, side by side
# in $A_OUT/mirror.txt (diff-able: "key: A | B", the differing ones marked with *)
mirror_save() {
	[ -n "${A_OUT:-}" ] || return 0
	{
		echo "## $1 ($2 | $4)"
		join -t $'\t' -a 1 -a 2 -e - -o 0,1.2,2.2 <(tr ' ' '\n' <<<"$3" | sed -n 's/=/\t/p' | sort -t $'\t' -k1,1) <(tr ' ' '\n' <<<"$5" | sed -n 's/=/\t/p' | sort -t $'\t' -k1,1) |
			awk -F'\t' '{ printf "%s %s: %s | %s\n", ($2 == $3 ? " " : "*"), $1, $2, $3 }'
	} >>"$A_OUT/mirror.txt" 2>/dev/null
}

# mirror_ids: MIRROR_ID[host], MIRROR_ID[vm], each game's player id in the session; 1 when either is not known
declare -A MIRROR_ID=()
mirror_ids() {
	local w; for w in host vm; do MIRROR_ID[$w]=$(field player "$(dc "$w" 'session status')"); done
	is_num "${MIRROR_ID[host]}" && is_num "${MIRROR_ID[vm]}" && [ "${MIRROR_ID[host]}" != 0 ] && [ "${MIRROR_ID[vm]}" != 0 ]
}

# mirror_pair <label> <kind> <who A> <what A> <who B> <what B>: describe in each game, persons named alike, compared
mirror_pair() {
	local a b
	a=$(mirror_norm "$(dc "$3" "describe $4")" "${MIRROR_ID[$3]}")
	b=$(mirror_norm "$(dc "$5" "describe $6")" "${MIRROR_ID[$5]}")
	mirror_compare "$1" "$2" "$3 $4" "$a" "$5 $6" "$b"
}

# ---- faces: the stand-in shows THAT player's own face ---------------------------------------------------------------
# describe's face= is a hash of what the engine builds a head from (DevLine::FaceFingerprint: the head parts, the face
# sliders and preset parts, the tint layers' colours, the hair colour, race, sex, weight), read from the player's own
# face data in its game and from the stand-in's base in the other; its parts are printed too, so a failure says which.
# Two rig characters with one face would prove nothing, nor would a stand-in showing its preset's face: both are checked
# first (mirror_faces), then each player against its stand-in both ways, and each stand-in against the player of the
# game it stands in (a swapped face, or the same default on both).
MIRROR_FACE_KEYS="headParts hairColor tintColors morphs weight"
declare -A MIRROR_FACE0=()   # each player's face= as the mirror step read it: a later one that differs is a regression
MIRROR_SAME_FACES=0          # the two rig characters share a face: no face is compared (it would prove nothing)

# mirror_face_diff <A's reply> <B's reply>: "key: A | B; " for each face part that differs
mirror_face_diff() { local k out=""; for k in $MIRROR_FACE_KEYS; do [ "$(field "$k" "$1")" = "$(field "$k" "$2")" ] || out+="$k: $(field "$k" "$1") | $(field "$k" "$2"); "; done; echo "${out%; }"; }
# mirror_face_same_parts <A's reply> <B's reply>: the face parts that are the same
mirror_face_same_parts() { local k out=""; for k in $MIRROR_FACE_KEYS; do [ "$(field "$k" "$1")" = "$(field "$k" "$2")" ] && out+="$k=$(field "$k" "$1") "; done; echo "${out% }"; }
# mirror_face_ok <reply>: describe gave a face
mirror_face_ok() { [ "$(field found "$1")" = 1 ] && [[ $(field face "$1") =~ ^[0-9A-F]{8}$ ]]; }
# mirror_face_save <label> <A's name> <A's reply> <B's name> <B's reply>: the two faces side by side in mirror.txt
mirror_face_save() {
	[ -n "${A_OUT:-}" ] || return 0
	local k
	{ echo "## face: $1 ($2 | $4)"; for k in face $MIRROR_FACE_KEYS race sex; do
		printf '%s %s: %s | %s\n' "$([ "$(field "$k" "$3")" = "$(field "$k" "$5")" ] && echo " " || echo "*")" "$k" "$(field "$k" "$3")" "$(field "$k" "$5")"; done; } >>"$A_OUT/mirror.txt" 2>/dev/null
}

# (c) mirror_face_match <label> <player's game> <its player's reply> <other game> <its stand-in's reply>: the same face;
# and the player's own face as the mirror step first read it (a change since is a regression)
mirror_face_match() {
	local label=$1 w=$2 p=$3 o=$4 s=$5
	[ "$MIRROR_SAME_FACES" = 1 ] && return 0
	mirror_face_save "$label" "$w player" "$p" "$o standin" "$s"
	if ! mirror_face_ok "$p" || ! mirror_face_ok "$s"; then fail "$label: the $w's player's face on its stand-in in the $o's game" "no face read: ${p:0:80} / ${s:0:80}"; return; fi
	# proof: mirror_face_ok read both, above
	if [ "$(field face "$p")" = "$(field face "$s")" ]; then pass "$label: the $w's player's face on its stand-in in the $o's game" "face=$(field face "$p")"
	else fail "$label: the $w's player's face on its stand-in in the $o's game" "face $(field face "$p") | $(field face "$s"): $(mirror_face_diff "$p" "$s")"; fi
	local was=${MIRROR_FACE0[$w]:-}
	if [ -n "$was" ] && [ "$was" != "$(field face "$p")" ]; then fail "$label: the $w's player's own face is the one it had at the mirror step" "face $was -> $(field face "$p") ($(mirror_face_diff "$(cat "$A_OUT/mirror-face0-$w.txt" 2>/dev/null)" "$p"))"; fi
}

# mirror_faces <label>: (a) the rig characters' faces differ, (b) no stand-in shows its preset's face, (c) each player's
# face on its stand-in in the other game, (d) no stand-in shows the face of the player of the game it stands in.
# 1 when faces can't be compared (the same, or not read).
mirror_faces() {
	local label=$1 w o p s pr preset
	declare -A P=() S=()
	if ! mirror_ids; then fail "$label: mirror: both players' ids" "host '${MIRROR_ID[host]}', vm '${MIRROR_ID[vm]}'"; return 1; fi
	for w in host vm; do
		o=$(other "$w")
		P[$w]=$(dc "$w" "describe player")
		S[$o]=$(dc "$o" "describe standin ${MIRROR_ID[$w]}")   # S[g]: the stand-in in g's game (of the other's player)
	done
	for w in host vm; do
		mirror_face_ok "${P[$w]}" || { fail "$label: the $w's player's face is read" "${P[$w]:0:160}"; return 1; }
	done
	# (a) a precondition: two faces that are the same prove nothing
	mirror_face_save "$label: the two rig characters" "host player" "${P[host]}" "vm player" "${P[vm]}"
	if [ "$(field face "${P[host]}")" = "$(field face "${P[vm]}")" ]; then
		MIRROR_SAME_FACES=1
		fail "$label: the two rig characters have different faces" "both rig characters share a face: give them different faces (face=$(field face "${P[host]}"); the same: $(mirror_face_same_parts "${P[host]}" "${P[vm]}"))"
		return 1
	fi
	MIRROR_SAME_FACES=0
	pass "$label: the two rig characters have different faces" "host $(field face "${P[host]}"), vm $(field face "${P[vm]}"); they differ in: $(mirror_face_diff "${P[host]}" "${P[vm]}" | grep -o '[a-zA-Z]*:' | tr -d ':' | tr '\n' ' ')"
	for w in host vm; do
		MIRROR_FACE0[$w]=$(field face "${P[$w]}")
		[ -n "${A_OUT:-}" ] && echo "${P[$w]}" >"$A_OUT/mirror-face0-$w.txt"
	done
	for w in host vm; do
		o=$(other "$w"); s=${S[$w]}
		if ! mirror_face_ok "$s"; then fail "$label: the $w's stand-in's face is read" "${s:0:160}"; continue; fi
		# (b) not its preset's face
		preset=$(field preset "$s")
		if ! [[ $preset =~ ^[0-9A-F]{8}$ ]]; then
			warn "$label: the $w's stand-in shows its friend's face, not its preset's" "the preset it was made from is not known here (preset=${preset:-?}): not compared"
		else
			pr=$(dc "$w" "describe $preset")
			mirror_face_save "$label: the $w's stand-in and its preset" "$w standin" "$s" "$w preset $preset" "$pr"
			if ! mirror_face_ok "$pr"; then warn "$label: the $w's stand-in shows its friend's face, not its preset's" "the preset $preset's face not read: ${pr:0:120}"
			elif [ "$(field face "$s")" = "$(field face "$pr")" ]; then fail "$label: the $w's stand-in shows its friend's face, not its preset's" "it shows the preset $preset's face (face=$(field face "$s"))"
			else pass "$label: the $w's stand-in shows its friend's face, not its preset's" "face $(field face "$s"), the preset $preset's $(field face "$pr")"; fi
		fi
		# (d) not the face of the player of this game (a swapped face, or one default on both)
		if [ "$(field face "$s")" = "$(field face "${P[$w]}")" ]; then fail "$label: the $w's stand-in does not show the $w's own player's face" "it shows the $w's player's face (face=$(field face "$s")): a swapped or a default face"
		else pass "$label: the $w's stand-in does not show the $w's own player's face" "$(field face "$s") / the $w's player's $(field face "${P[$w]}")"; fi
	done
	# (c) each player's face on its stand-in in the other game
	for w in host vm; do o=$(other "$w"); mirror_face_match "$label" "$w" "${P[$w]}" "$o" "${S[$o]}"; done
	return 0
}

# mirror_players <label> [noface]: each player against its stand-in in the other game, and its face on it (c; not with
# noface: mirror_faces just did)
mirror_players() {
	local w o a b
	if ! mirror_ids; then fail "$1: mirror: both players' ids" "host '${MIRROR_ID[host]}', vm '${MIRROR_ID[vm]}'"; return; fi
	for w in host vm; do
		o=$(other "$w")
		a=$(mirror_norm "$(dc "$w" "describe player")" "${MIRROR_ID[$w]}")
		b=$(mirror_norm "$(dc "$o" "describe standin ${MIRROR_ID[$w]}")" "${MIRROR_ID[$o]}")
		mirror_compare "$1: the $w's player and its stand-in in the $o's game" player "$w player" "$a" "$o standin ${MIRROR_ID[$w]}" "$b"
		[ "${2:-}" = noface ] || mirror_face_match "$1" "$w" "$a" "$o" "$b"
	done
}

# mirror_rows <npcs list reply>: one NPC a line
mirror_rows() { sed 's/ | /\n/g' <<<"$1" | tail -n +2 | grep -v '^\.\.\.$'; }
# mirror_key <row>: its key, as both games write it (its id, and the spawner of a spawn)
mirror_key() { awk '{ k = $1; for (i = 2; i <= NF; i++) if ($i ~ /^spawner=/) k = k " " $i; print k }' <<<"$1"; }
# mirror_local <npcs list reply> <key> <role>: the local id of that NPC with that role there; nothing when none
mirror_local() {
	local row
	while IFS= read -r row; do
		[ "$(mirror_key "$row")" = "$2" ] && [ "$(field role "$row")" = "$3" ] && { field local "$row"; return 0; }
	done < <(mirror_rows "$1")
	return 1
}

# mirror_npc <label> <runner> <its local id> <other> <the copy's local id>
mirror_npc() {
	mirror_ids || { fail "$1: mirror: both players' ids" "host '${MIRROR_ID[host]}', vm '${MIRROR_ID[vm]}'"; return; }
	mirror_pair "$1: the $2's NPC $3 and its copy $5 in the $4's game" npc "$2" "$3" "$4" "$5"
}

# mirror_npcs <label> [max]: up to max NPCs each game runs that the other has a copy of, the first its list names
mirror_npcs() {
	local label=$1 max=${2:-$MIRROR_NPCS} r o rl ol row key olocal n
	mirror_ids || { fail "$label: mirror: both players' ids" "host '${MIRROR_ID[host]}', vm '${MIRROR_ID[vm]}'"; return; }
	for r in host vm; do
		o=$(other "$r"); rl=$(dc "$r" 'npcs list'); ol=$(dc "$o" 'npcs list'); n=0
		while IFS= read -r row; do
			[ "$n" -ge "$max" ] && break
			[ "$(field role "$row")" = run ] || continue
			key=$(mirror_key "$row")
			olocal=$(mirror_local "$ol" "$key" copy) || continue
			n=$((n + 1))
			mirror_pair "$label: the $r's NPC $key and its copy in the $o's game" npc "$r" "$(field local "$row")" "$o" "$olocal"
		done < <(mirror_rows "$rl")
		[ "$n" -gt 0 ] || warn "$label: an NPC the $r runs that the $o shows as a copy, to compare" "none here: $(cut -c1-160 <<<"$rl")"
	done
}

# mirror_body <label> <who> <the body's local id>: that game's player opens the body (dev use: activated as the player
# activates it); its ContainerMenu must open. Shut again after.
_mirror_container() { grep -qE 'menus=([^ ]*,)?ContainerMenu(,| |$)' <<<"$(dc "$1" where)"; }
mirror_body() {
	local r
	r=$(dc "$2" "use $3")
	if [ "$r" != used ]; then fail "$1: the $2 opens the killed copy's body" "use $3: ${r:-no reply}"; return; fi
	if wait_until "$MIRROR_BODY_WAIT" _mirror_container "$2"; then pass "$1: the $2 opens the killed copy's body" "its ContainerMenu is open"
	else fail "$1: the $2 opens the killed copy's body" "no ContainerMenu in $MIRROR_BODY_WAIT s: $(dc "$2" where | grep -oE '(menus|modal)=[^ ]*' | tr '\n' ' ')"; fi
	shut_menus "$2" || warn "$1: the $2's menus shut again" "$(dc "$2" where | grep -o 'menus=[^ ]*')"
}

# mirror_kill <label> <runner> <rlocal> <hitter> <wlocal>: after a kill, the NPC against its copy, and the body opened
# where it is a copy (the non-runner's game)
mirror_kill() {
	mirror_npc "$1: after the kill" "$2" "$3" "$4" "$5"
	mirror_body "$1: after the kill" "$4" "$5"
}

# mirror_compass <who>: that game looks at its stand-in of the friend (watch: lookat); the compass must mark the friend
mirror_compass() {
	local r c age
	watch "$1"
	dc "$1" "describe standin" >/dev/null; sleep 1   # the first asks the UI thread; the second reads its answer
	r=$(dc "$1" "describe standin"); c=$(field compass "$r"); age=$(field compassAge "$r")
	unwatch "$1"
	case $c in
	1) if is_num "$age" && [ "$age" -le "$MIRROR_COMPASS_AGE" ]; then pass "mirror: the $1's compass marks its friend (looking at its stand-in)" "compass=1 by $(field compassBy "$r") read ${age} ms ago"
	   else warn "mirror: the $1's compass marks its friend (looking at its stand-in)" "compass=1 but read ${age:-?} ms ago"; fi ;;
	0) fail "mirror: the $1's compass marks its friend (looking at its stand-in)" "neither the game's compass nor our layer shows the friend: $(dc "$1" markers | cut -c1-200)" ;;
	*) warn "mirror: the $1's compass marks its friend (looking at its stand-in)" "the HUD was never read (compass=${c:-?}): ${r:0:120}" ;;
	esac
}


# ---- the rig characters' faces set apart (dev `faces distinct`) ------------------------------------------------------
# A run starts both games from the main menu with coc: both players are the game's default new character, one face, so
# (a) would fail every run. Before the session (step_world) each game's player is given a face of its own, in memory
# only: the VM set 1, the host set 2 (another hair, hair colour, a tint, two sliders and the weight), the 3D built again,
# the face sent to the friend by the normal path. Put back at the run's end (smoke_restore). The host never saves; the
# VM saves only its test save ($SAVE_NAME), moved aside at the end, and loads only that save, made in the run after this.
MIRROR_APART_SETS=${MIRROR_APART_SETS:-"vm:1 host:2"}
MIRROR_FACE_WAIT=${MIRROR_FACE_WAIT:-30}   # s for a face set apart to reach the friend's stand-in (sent once it holds still)
# mirror_faces_arrived: each player's face= is its stand-in's in the other game
mirror_faces_arrived() {
	local w o
	mirror_ids || return 1
	for w in host vm; do
		o=$(other "$w")
		[ "$(field face "$(dc "$w" "describe player")")" = "$(field face "$(dc "$o" "describe standin ${MIRROR_ID[$w]}")")" ] || return 1
	done
}
# mirror_apart: each game's player set apart once (again after a game was started anew: its reply says so)
mirror_apart() {
	local ws w set r
	for ws in $MIRROR_APART_SETS; do
		w=${ws%%:*}; set=${ws#*:}
		r=$(dc "$w" "faces distinct $set")
		case $r in
		distinct*) MIRROR_APART_NOW=1; [ -n "${A_OUT:-}" ] && : >"$A_OUT/faces-apart-$w"
			healed "faces: the $w's player has a face of its own for the run" "set-up (dev faces distinct $set, in memory): $(grep -o 'face=[^ ]*' <<<"$r") $(grep -o 'hairColor=[^ ]*' <<<"$r") $(grep -o 'tintColors=[^ ]*' <<<"$r") $(grep -o 'weight=[^ ]*' <<<"$r")" ;;
		*already*) ;;
		*) warn "faces: the $w's player has a face of its own for the run" "faces distinct $set: ${r:-no reply}: the two rig characters may share a face (the mirror step's check (a) says)" ;;
		esac
	done
}
# mirror_apart_undo: each face set apart put back (at the run's end)
mirror_apart_undo() {
	local w r
	for w in host vm; do
		[ -e "${A_OUT:-/nonexistent}/faces-apart-$w" ] || continue
		r=$(dc "$w" "faces distinct undo")
		rm -f "$A_OUT/faces-apart-$w"
		case $r in
		"put back"*) pass "restore: the $w's player's own face put back" "$(grep -o 'face=[^ ]*' <<<"$r")" ;;
		*"nothing made distinct"*) say "restore: the $w's player's face: nothing to put back (its game started anew since)" ;;
		*) warn "restore: the $w's player's own face put back" "faces distinct undo: ${r:-no reply} (in memory only: gone once its game closes)" ;;
		esac
	done
}

step_mirror() {
	local w
	section "mirror: each person as both games have them loaded, side by side"
	for w in host vm; do still "$w"; done
	MIRROR_APART_NOW=0; mirror_inline mirror_apart   # a run with no world step: the faces set apart here (once a run)
	[ "$MIRROR_APART_NOW" = 1 ] && { wait_until "$MIRROR_FACE_WAIT" mirror_faces_arrived || warn "mirror: the faces set apart reached both stand-ins" "not within $MIRROR_FACE_WAIT s: the checks below say what each shows"; }
	mirror_faces "mirror"   # first: faces that are the same prove nothing (a), then (b) (c) (d)
	mirror_players "mirror" noface
	for w in host vm; do mirror_compass "$w"; done
	mirror_npcs "mirror" "$MIRROR_NPCS"
	for w in host vm; do expect_no_strays "mirror: $w: its friend stands there once (no stray stand-ins)" "$w"; done
}

# --- self-test ---------------------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	RIG=$(cd "$(dirname "$0")/.." && pwd); . "$RIG/steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init mirrortest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	wait_until() { "${@:2}"; }; sleep() { :; }; lock_keepalive() { :; }; STRAYS_WAIT=0
	n() { grep -c "^$1" <<<"$o"; }

	# describe's replies, as DevCommands.cpp writes them
	D='what=player found=1 id=00000014 race=Skyrim.esm:013746 sex=m headparts=7 tints=12 3d=1 face3d=1 faceGeom=1 faceDiffuse=1 faceTint=1 faceTintTex=textures\actors\character\facegendata\facetint\skyrim.esm\00000007.dds skinGeom=3 skinDiffuse=3 skinTint=C8A08C worn=Skyrim.esm:012E46,Skyrim.esm:012E4B biped=Skyrim.esm:012E46,Skyrim.esm:012E4B,Skyrim.esm:0D64D3 right=Skyrim.esm:012EB7 left=none pos=(100,200,0) cell=none world=Skyrim.esm:00003C health=200 healthMax=200 healthShare=1.000 dead=0 combat=0 target=none created=0 temp=0 deleted=0 disabled=0 mapMarker=0'
	S=${D/what=player/what=standin:1}; S=${S/id=00000014/id=FF000D05}; S=${S/created=0/created=1}; S="$S compass=1 compassAge=400"
	t "norm: our player is p:<our id>" "$(field target "$(mirror_norm "${D/target=none/target=player}" 2)")" p:2
	t "norm: a stand-in is p:<its player>" "$(field target "$(mirror_norm "${D/target=none/target=standin:1}" 2)")" p:1
	t "norm: an NPC stays as it is" "$(field target "$(mirror_norm "${D/target=none/target=Skyrim.esm:01A690}" 2)")" Skyrim.esm:01A690
	t "share: near" "$(mirror_share_near 0.500 0.540 && echo y)" y
	t "share: far" "$(mirror_share_near 0.500 0.600 || echo n)" n
	o=$(mirror_compare "same" player host "$D" vm "$S"); t "compare: the same passes" "$(n PASS) $(n FAIL) $(n WARN)" "1 0 0"
	o=$(mirror_compare "dark face" player host "$D" vm "${S/faceTint=1/faceTint=0}"); t "compare: a stand-in with no face tint (a dark face) fails" "$(n FAIL)" 1
	t "compare: ... naming the field" "$(grep -c 'faceTint: 1 | 0' <<<"$o")" 1
	o=$(mirror_compare "worn" player host "$D" vm "${S/worn=Skyrim.esm:012E46,/worn=}"); t "compare: other armor fails" "$(n FAIL)" 1
	o=$(mirror_compare "far" player host "$D" vm "${S/pos=(100,200,0)/pos=(400,200,0)}"); t "compare: 300 u apart fails" "$(n FAIL)" 1
	o=$(mirror_compare "near" player host "$D" vm "${S/pos=(100,200,0)/pos=(200,200,0)}"); t "compare: 100 u apart passes" "$(n PASS) $(n FAIL)" "1 0"
	o=$(mirror_compare "body" npc host "${D/dead=0/dead=1}" vm "${S/dead=0/dead=1}"); t "compare: two bodies the same pass" "$(n PASS) $(n FAIL)" "1 0"
	o=$(mirror_compare "body far" npc host "${D/dead=0/dead=1}" vm "${S/pos=(100,200,0)/pos=(400,200,0)}"); t "compare: dead in one game, alive in the other, fails" "$(n FAIL)" 1
	t "compare: ... a body has the wider place limit" "$(grep -c 'pos:' <<<"$o")" 0
	o=$(mirror_compare "fight" npc host "${D/combat=0/combat=1}" vm "$S"); t "compare: a fight only one game shows is a warning" "$(n PASS) $(n FAIL) $(n WARN)" "1 0 1"
	o=$(mirror_compare "hp" npc host "${D/healthShare=1.000/healthShare=0.500}" vm "$S"); t "compare: an NPC's health apart fails" "$(n FAIL)" 1
	o=$(mirror_compare "hp player" player host "${D/healthShare=1.000/healthShare=0.500}" vm "$S"); t "compare: a player's health against its stand-in's is a warning" "$(n FAIL) $(n WARN)" "0 1"
	o=$(mirror_compare "gone" player host "$D" vm "what=standin:1 found=0"); t "compare: a stand-in not there fails" "$(n FAIL)" 1
	o=$(mirror_compare "no key" player host "${D/ tints=12/}" vm "${S/ tints=12/}"); t "compare: a thing neither game says fails" "$(n FAIL)" 1
	o=$(mirror_compare "silent" player host "$D" vm ""); t "compare: no reply fails" "$(n FAIL)" 1
	t "save: the side-by-side file marks what differs" "$(grep -c '^\* faceTint: 1 | 0' "$A_OUT/mirror.txt")" 1

	# npcs list rows, as NpcSync writes them
	L='npcs=3 | 0001A690 local=0001A690 owner=1 role=run kind=creature at=(1,2,3) dead=0 | 0002B000 local=0002B000 owner=2 role=other kind=human at=(1,2,3) dead=0 | FF000801 spawner=1 local=FF000801 owner=1 role=run kind=human at=(1,2,3) dead=0'
	M='npcs=2 | 0001A690 local=0001A690 owner=1 role=copy kind=creature at=(1,2,3) dead=0 | FF000801 spawner=1 local=FF000C33 owner=1 role=copy kind=? at=(1,2,3) dead=0'
	t "rows: one a line" "$(mirror_rows "$L" | wc -l | tr -d ' ')" 3
	t "key: a spawn's names its spawner" "$(mirror_key "$(mirror_rows "$L" | tail -1)")" "FF000801 spawner=1"
	t "local: the copy's own id" "$(mirror_local "$M" "FF000801 spawner=1" copy)" FF000C33
	t "local: none of that role" "$(mirror_local "$M" "0001A690" run || echo none)" none

	# both games faked: a session of players 1 (host) and 2 (vm); describe answers from files
	echo "$D" >"$d/host-player"; echo "${D/what=player/what=player}" >"$d/vm-player"
	echo "$S" >"$d/vm-standin"; echo "${S/what=standin:1/what=standin:2}" >"$d/host-standin"
	echo "$D" >"$d/host-0001A690"; echo "$D" >"$d/vm-0001A690"; echo "$D" >"$d/host-FF000801"; echo "$D" >"$d/vm-FF000C33"
	echo 0 >"$d/menu"
	dc() {
		case "$2" in
		'session status') [ "$1" = host ] && echo "role=host player=1" || echo "role=friend player=2" ;;
		'describe standin'*) cat "$d/$1-standin" ;;
		'describe player') cat "$d/$1-player" ;;
		'describe '*) cat "$d/$1-${2#describe }" 2>/dev/null || echo "what=ref found=0" ;;
		'npcs list') [ "$1" = host ] && echo "$L" || echo "$M" ;;
		'use '*) echo used; [ "${BODY:-open}" = open ] && echo 1 >"$d/menu" ;;
		where) [ "$(cat "$d/menu")" = 1 ] && echo "cell=00000000 world=0000003C pos=(1,2,3) menus=HUD_Menu,ContainerMenu modal=0" || echo "cell=00000000 world=0000003C pos=(1,2,3) menus=HUD_Menu modal=0" ;;
		'pad button b') echo 0 >"$d/menu"; echo ok ;;
		standins) echo "players=1 standins=1 | player 2 standin=FF000D05 placed=1 at=(1,2,3)" ;;
		lookat*) echo "looking at FF000D05" ;;
		strays) echo "strays=0 standins=1" ;;
		markers) echo "compass=drawn" ;;
		*) echo ok ;;
		esac
	}
	o=$(mirror_players "join" noface); t "players: both ways pass" "$(n PASS) $(n FAIL)" "2 0"
	echo "${S/faceDiffuse=1/faceDiffuse=0}" >"$d/vm-standin"
	o=$(mirror_players "join" noface); t "players: the vm's stand-in of the host with no face diffuse fails, the other way passes" "$(n PASS) $(n FAIL)" "1 1"
	echo "$S" >"$d/vm-standin"
	# faces (DevLine::FaceFingerprint's fields): the host's player, the vm's, and a preset, each its own
	FH='face=AAAA0001 headParts=Skyrim.esm:0E4BA9,Skyrim.esm:051622 hairColor=2A1C14 tintColors=2:5A2020,7:C8A08C morphs=11111111 weight=50.0'
	FV='face=BBBB0002 headParts=Skyrim.esm:0E4BA9,Skyrim.esm:051623 hairColor=40301E tintColors=7:B08070 morphs=22222222 weight=50.0'
	FP='face=CCCC0003 headParts=Skyrim.esm:0E4BA9,Skyrim.esm:051624 hairColor=101010 tintColors=none morphs=33333333 weight=50.0'
	faces() {  # <host player> <vm player> <host's stand-in in the vm's game> <vm's stand-in in the host's game>
		echo "$D $1" >"$d/host-player"; echo "$D $2" >"$d/vm-player"
		echo "$S $3 preset=00013746" >"$d/vm-standin"; echo "${S/what=standin:1/what=standin:2} $4 preset=00013747" >"$d/host-standin"
		echo "what=base found=1 id=00013746 $FP" >"$d/vm-00013746"; echo "what=base found=1 id=00013747 ${FP/CCCC0003/CCCC0004}" >"$d/host-00013747"
	}
	faces "$FH" "$FV" "$FH" "$FV"
	o=$(mirror_faces "faces"); t "faces: all well: (a) differ, (b) not the preset's x2, (d) not the own player's x2, (c) x2" "$(n PASS) $(n FAIL) $(n WARN)" "7 0 0"
	t "faces: ... side by side in mirror.txt" "$(grep -c '^  face: AAAA0001 | AAAA0001' "$A_OUT/mirror.txt")" 1
	faces "$FH" "${FV/BBBB0002/AAAA0001}" "$FH" "$FH"
	o=$(mirror_faces "faces"); t "faces: (a) the two rig characters share a face: a FAIL, and nothing compared" "$(n PASS) $(n FAIL)" "0 1"
	t "faces: ... saying so, and which parts are the same" "$(grep -c 'both rig characters share a face: give them different faces.*the same: weight=50.0' <<<"$o")" 1
	o=$(MIRROR_SAME_FACES=1 mirror_face_match "x" host "$D $FH" vm "$D $FV"); t "faces: once they share a face, no face is compared" "$o" ""
	faces "$FH" "$FV" "$FP" "$FV"
	echo "what=base found=1 id=00013746 $FP" >"$d/vm-00013746"
	o=$(mirror_faces "faces"); t "faces: (b) a stand-in showing its preset's face fails, and (c) its friend's face is not on it" "$(grep -c "FAIL.*the vm's stand-in shows its friend's face, not its preset's\|FAIL.*the host's player's face on its stand-in" <<<"$o")" 2
	t "faces: ... naming the parts that differ" "$(grep -c 'hairColor: 2A1C14 | 101010' <<<"$o")" 1
	faces "$FH" "$FV" "${FH/AAAA0001/AAAA0009}" "$FV"
	o=$(mirror_faces "faces"); t "faces: (c) a stand-in with another face than its friend's fails, the other way passes" "$(grep -c "FAIL.*the host's player's face on its stand-in" <<<"$o") $(grep -c "PASS.*the vm's player's face on its stand-in" <<<"$o")" "1 1"
	faces "$FH" "$FV" "$FV" "$FH"
	o=$(mirror_faces "faces"); t "faces: (d) swapped faces: each stand-in shows its own game's player: both fail, and (c) both fail" "$(grep -c "FAIL.*does not show the .*'s own player's face" <<<"$o") $(grep -c "FAIL.*player's face on its stand-in" <<<"$o")" "2 2"
	faces "$FH" "$FV" "$FH" "$FV"; echo "$S $FH preset=none" >"$d/vm-standin"
	o=$(mirror_faces "faces"); t "faces: a preset not known is a warning, not compared" "$(n WARN) $(n FAIL)" "1 0"
	# a regression: the face read at the mirror step, another later (a gear change, a cell change, a load)
	faces "$FH" "$FV" "$FH" "$FV"; mirror_faces "faces" >/dev/null
	t "faces: the step keeps each player's face" "${MIRROR_FACE0[host]} ${MIRROR_FACE0[vm]}" "AAAA0001 BBBB0002"
	o=$(mirror_players "later"); t "faces: later, the same faces pass (c) both ways" "$(grep -c "PASS.*player's face on its stand-in" <<<"$o") $(n FAIL)" "2 0"
	faces "${FH/AAAA0001/AAAA0005}" "$FV" "${FH/AAAA0001/AAAA0005}" "$FV"
	o=$(mirror_players "later"); t "faces: later, a player's own face changed since the step is a regression" "$(grep -c "FAIL.*own face is the one it had at the mirror step" <<<"$o")" 1
	faces "$FH" "$FV" "$FH" "$FV"
	echo "${D/target=none/target=player}" >"$d/host-0001A690"; echo "${D/target=none/target=standin:1}" >"$d/vm-0001A690"
	o=$(mirror_npcs "npcs"); t "npcs: the host's NPC fighting the host's player matches its copy fighting the host's stand-in" "$(n PASS) $(n FAIL) $(n WARN)" "2 0 1"
	t "npcs: ... the vm runs none the host copies (a warning)" "$(grep -c 'an NPC the vm runs' <<<"$o")" 1
	echo "${D/target=none/target=standin:2}" >"$d/vm-0001A690"
	o=$(mirror_npcs "npcs" 1); t "npcs: a copy fighting the other player is a warning; max 1" "$(n PASS) $(n WARN)" "1 2"
	o=$(mirror_kill "kill" host 0001A690 vm 0001A690); t "kill: the body opens: all pass" "$(n PASS) $(n FAIL)" "2 0"
	o=$(BODY=shut mirror_kill "kill" host 0001A690 vm 0001A690); t "kill: a body that can't be searched fails" "$(n FAIL)" 1
	o=$(mirror_compass host); t "compass: marked" "$(n PASS)" 1
	echo "${S/compass=1/compass=0}" >"$d/host-standin"; o=$(mirror_compass host); t "compass: not marked fails" "$(n FAIL)" 1
	echo "${S/compass=1 compassAge=400/}" >"$d/host-standin"; o=$(mirror_compass host); t "compass: never read is a warning" "$(n WARN) $(n FAIL)" "1 0"
	# the hooks: nothing in other steps' self-tests, the check in a run
	t "inline: off in self-tests" "$(MIRROR_INLINE=0 mirror_inline echo ran)" ""
	t "inline: on in a run" "$(MIRROR_INLINE=1 mirror_inline echo ran)" ran
	t "inline: off by default with no VM" "$(VM_SSH=selftest-no-vm bash -c ". '$RIG/steps/mirror.sh' 2>/dev/null; echo \$MIRROR_INLINE")" 0
	# the faces set apart (faces distinct): both games start as the default character, one face
	eval "$(declare -f dc | sed '1s/^dc /dc_old /')"
	FD='face=DEFA0001 headParts=Skyrim.esm:0E4BA9,Skyrim.esm:051622 hairColor=2A1C14 tintColors=none morphs=none weight=50.0'
	rm -f "$d"/apart-*
	dc() {
		case "$2" in
		'faces distinct undo') if [ -e "$d/apart-$1" ]; then rm -f "$d/apart-$1"; echo "put back set=0 $FD"; else echo "error: nothing made distinct"; fi ;;
		'faces distinct '*) if [ -e "$d/apart-$1" ]; then echo "error: already distinct (faces distinct undo first)"; else echo "${2#faces distinct }" >"$d/apart-$1"; echo "distinct set=${2#faces distinct } face=$([ "$1" = vm ] && echo 5E700001 || echo 5E700002) hairColor=40301E tintColors=3:961E1E weight=10.0"; fi ;;
		'describe player') if [ -e "$d/apart-$1" ]; then echo "$D face=$([ "$1" = vm ] && echo 5E700001 || echo 5E700002) headParts=Skyrim.esm:0E4BA9,Skyrim.esm:05162$(cat "$d/apart-$1") hairColor=40301E tintColors=3:961E1E morphs=4444444$(cat "$d/apart-$1") weight=10.0"; else echo "$D $FD"; fi ;;
		*) dc_old "$@" ;;
		esac
	}
	o=$(mirror_faces "apart"); t "apart: two default characters share a face: (a) fails" "$(grep -c "FAIL.*both rig characters share a face" <<<"$o")" 1
	vm0=$(field face "$(dc vm 'describe player')")
	o=$(mirror_apart); t "apart: each game's player set apart, said as set-up (HEAL)" "$(n HEAL)" 2
	t "apart: the VM's describe face= changed" "$([ "$(field face "$(dc vm 'describe player')")" != "$vm0" ] && echo changed)" changed
	o=$(mirror_faces "apart"); t "apart: (a) passes afterwards" "$(grep -c "PASS.*the two rig characters have different faces" <<<"$o") $(grep -c 'share a face' <<<"$o")" "1 0"
	o=$(mirror_apart); t "apart: twice is once (nothing said)" "$(n HEAL) $(n WARN)" "0 0"
	MIRROR_APART_NOW=0; mirror_apart >/dev/null; t "apart: nothing new: not waited for" "$MIRROR_APART_NOW" 0
	: >"$A_OUT/faces-apart-host"; : >"$A_OUT/faces-apart-vm"
	o=$(mirror_apart_undo); t "apart: put back at the end, both" "$(n PASS)" 2
	t "apart: ... and the VM's face is the default's again" "$(field face "$(dc vm 'describe player')")" "$vm0"
	o=$(mirror_apart_undo); t "apart: nothing left to put back" "$(n PASS) $(n WARN)" "0 0"
	o=$(dc() { echo "error: our player has no face to change (no base or race)"; }; mirror_apart); t "apart: a game that can't is a warning" "$(n WARN)" 2
	rm -rf "$d"; [ $bad = 0 ] && echo "mirror.sh selftest: all ok"; exit $bad
fi
