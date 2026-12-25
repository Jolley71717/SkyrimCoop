#!/bin/bash
# steps/ready.sh: what a step needs before it begins, for every step (sourced by steps.sh). Not a step.
#   clear_menus <who> <before what>     no menu a player works in is left open: shut as a player would, and said
#   gather <label>                      both players together, each with its stand-in of the other
#   own_person <runner> <other> <label> the runner's game runs a person the other shows, near the players
#   leg [-p <runner> <other>] <function> <arguments>   a step's leg, begun ready: all three, then the function
#   encounters_off <who> <before what>  the game's random encounters switched off, one that runs named; encounters_back
#   held_by <who>                       what holds a player that does not move, for a walk's or a press's reason
#   stalled <who> / stall_stop <where>  a game whose main thread stopped: said, dumped before anything closes it
#   bash tools/rig/steps/ready.sh selftest    (CI runs it)
#
# Why (the gate of 2026-12-21, 07:04): a courier's talk opened on the VM's player each time it came back to Riverwood
# and nobody answered: for 28 minutes its player turned but did not walk, its hands stayed down, its saves were refused,
# and a dozen checks of other things failed. A walk that ended short left the players 2,700 to 5,500 u apart and every
# step after it failed on that. One game ran nearly every person, so steps that need the other to run one were not made.
#
# Placement here is a step's set-up, always said, and only before a leg begins: a player who does not arrive in the
# middle of one is that leg's failure as ever. A menu that opens in the middle of a step counts against that step too;
# it is found, and named with that step, before the next one.

READY_NEAR=${READY_NEAR:-700}          # u: two players further apart than this are put together before a leg
READY_CELL=${READY_CELL:-}             # where (coc); empty: SMOKE_CELL
READY_PERSON=${READY_PERSON:-800}      # u: a person further than this from the players is brought to them (console moveto)
READY_TAKES=${READY_TAKES:-3}          # people tried, at most, for a game that runs none
MENU_TALK_WAIT=${MENU_TALK_WAIT:-20}   # s: a talk gets this long to end by itself
STEP_BEFORE=""                         # the step that ran last (smoke.sh's run): a menu found open was left by it
declare -A TALK_ENDLESS=()             # "<who>:<npc>" of a talk nothing ended: said once, that NPC kept off after
declare -A KEPT_OFF=()                 # <who>: the NPCs disabled there for that

# open_menus <where reply>: the work menus in it, one space between
open_menus() { sed -n 's/.*menus=\([^ ]*\).*/\1/p' <<<"$1" | tr ',' '\n' | grep -xE "$WORK_MENUS" | tr '\n' ' ' | sed 's/ $//'; }
_menu_gone() { ! menu_up "$(dc "$1" where)"; }
# talk_with <who>: the NPC its Dialogue Menu is open with
talk_with() { local t n; t=$(dc "$1" talk); n=$(field partner "$t"); [[ $n =~ ^[0-9A-F]{8}$ && $n != 00000000 ]] || n=$(field current "$t"); [[ $n =~ ^[0-9A-F]{8}$ && $n != 00000000 ]] && echo "$n"; }
# talk_facts <who> <npc>: who, since when, whether it has rows to pick, and whether that game has a sound output (a
# line's end may hang on it: read from the plugin, never assumed)
talk_facts() {
	local t rows since; t=$(dc "$1" talk); rows=$(field rows "$(dc "$1" 'talk topics')")
	since=$(log_since_mark "$1" "Talk: the line watch turns to $2" 2>/dev/null | tail -1 | sed -n 's/^\[\([0-9:.]*\)\].*/\1/p')
	echo "with ${2:-an NPC not named}, begun ${since:-at a time its log does not say}, now $(date +%T), rows to pick ${rows:-not read}, soundOutput=$(field audio "$t"), lines of its NPC's sent $(field said "$t")"
}

# keep_off <who>: the NPCs whose talk nothing ended, disabled there again (a load brings them back)
keep_off() { local id; for id in ${KEPT_OFF[$1]:-}; do dc "$1" "console $id.disable" >/dev/null; done; return 0; }

# clear_menus <who> <before what>: 0 with no work menu open. One that is: a talk first gets MENU_TALK_WAIT s to end by
# itself, then the player's own presses (a, to pass a line that offers nothing to pick; b, to leave). What ended it is
# a line of its own: by itself or by a choice left, HEAL; a talk with nothing to pick that needed the presses, WARN; a
# talk no press ends, FAIL (a player would be stuck in it), and only then coc, with that NPC disabled for the run.
clear_menus() {
	local who=$1 before=$2 w names npc="" facts="" rows left check i
	keep_off "$who"
	w=$(dc "$who" where); menu_up "$w" || return 0
	left="left open by ${STEP_BEFORE:-the start}"
	names=$(open_menus "$w"); [ -n "$names" ] || names="a modal box"
	if [[ " $names " != *" Dialogue_Menu "* ]]; then
		if shut_menus "$who"; then healed "before $before: $who: $names shut (b)" "$left"; return 0; fi
		rig_unhealed state "before $before: $who has no menu open" "$names stays up after 4 presses of b; $left"
		return 1
	fi
	npc=$(talk_with "$who"); facts="$(talk_facts "$who" "$npc"); $left"; rows=$(field rows "$(dc "$who" 'talk topics')")
	check="$who: a talk an NPC opened can be ended"
	if [ -z "${TALK_ENDLESS[$who:$npc]:-}" ]; then
		if wait_until "$MENU_TALK_WAIT" _menu_gone "$who"; then healed "before $before: $who: a talk was open and ended by itself" "$facts"; return 0; fi
		if ! is_num "$rows" || [ "$rows" = 0 ]; then
			for i in 1 2 3; do _menu_gone "$who" && break; dc "$who" 'pad button a' >/dev/null; sleep 2; done
		fi
		if shut_menus "$who"; then
			if is_num "$rows" && [ "$rows" != 0 ]; then healed "before $before: $who: a talk waiting for a choice was left (b)" "$facts"
			else warn "$who: a talk an NPC opened ends by itself" "not in $MENU_TALK_WAIT s, with nothing to pick; the presses ended it; $facts"; fi
			return 0
		fi
		fail "$check" "open after $MENU_TALK_WAIT s and presses of a and b; $facts"
		TALK_ENDLESS[$who:$npc]=1
	fi
	if [ -n "$npc" ]; then
		[[ " ${KEPT_OFF[$who]:-} " == *" $npc "* ]] || KEPT_OFF[$who]="${KEPT_OFF[$who]:-} $npc"
		dc "$who" "console $npc.disable" >/dev/null
		say "set-up (console): $npc disabled in the $who's game for the rest of the run: nothing ended its talk (said above), and it opens it at every return"
	fi
	place "$who" "before $before: $who out of the talk nothing ended" || return 1
	wait_until 10 _menu_gone "$who" && return 0
	rig_unhealed state "before $before: $who has no menu open" "$names stays up after a coc too; $left"
	return 1
}

# held_by <who>: what holds its player, as far as the game says it: a menu, a talk, being down, sneaking hands; else
# that nothing the rig reads does (then a wall or a fence on the straight line is what is left)
held_by() {
	local w m p npc
	w=$(dc "$1" where); [[ $w == cell=* ]] || { echo "held: not in the world ($(cut -c1-60 <<<"$w"))"; return; }
	if menu_up "$w"; then
		m=$(open_menus "$w")
		[[ " $m " == *" Dialogue_Menu "* ]] && npc=" with $(talk_with "$1")"
		echo "held: a menu is open: ${m:-a modal box}${npc:-}"; return
	fi
	p=$(field phase "$(dc "$1" downed)"); [ -n "$p" ] && [ "$p" != up ] && { echo "held: its player is $p"; return; }
	echo "held: no menu, not down: something in its way"
}

# together_why: empty when both players are in one space within READY_NEAR, each with its stand-in; else why not
together_why() {
	local a b sa sb d
	a=$(dc host where); b=$(dc vm where); sa=$(space_in "$a"); sb=$(space_in "$b")
	[ -n "$sa" ] && [ -n "$sb" ] || { echo "not both in the world"; return; }
	[ "$sa" = "$sb" ] || { echo "the host in $sa, the vm in $sb"; return; }
	d=$(dist2 "$(xyz 'pos=' "$a")" "$(xyz 'pos=' "$b")")
	is_num "$d" || { echo "their places not read"; return; }
	_cmp "$d" "<=" "$READY_NEAR" || { echo "$d u apart (at most $READY_NEAR)"; return; }
	placed host || { echo "the host has no stand-in of the vm's player"; return; }
	placed vm || { echo "the vm has no stand-in of the host's player"; return; }
}
_together() { [ -z "$(together_why)" ]; }

# The game's random encounters (a thief, a courier, a duel on the road) walk into a scripted step and count as its failure:
# one killed our player, one held a talk open. Off for the steps by the game's own switches; ENCOUNTERS=on leaves them
# (the soak, as in real play). A switch ends none that already runs, and a load brings the save's own back.
# A self-test's fakes have no such game.
[ "${VM_SSH:-}" != selftest-no-vm ] || ENCOUNTERS=on
# archives_ready host|vm: that game's archives are as long as their own indexes say (tools/archives.ps1, which only reads).
# One cut off by a broken download is still opened by the game, which then crashes on what it reads past the end: that
# reads as the mod's crash. Damaged or not looked at, the run stops as the rig's fault.
archives_ready() {
	local w=$1 s
	if [ "$w" = host ]; then s=$(powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$REPO/tools/archives.ps1")" "$(cygpath -w "$HOST_GAME/Data")" 2>/dev/null | tr -d '\r')
	elif vmscp "$REPO/tools/archives.ps1" "$VM_SSH:$VM_DIR/"; then s=$(vmssh "powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/archives.ps1 '$VM_GAME/Data'")
	else s="archives not looked at: archives.ps1 could not be copied to the VM"; fi
	if [[ $s =~ ^archives:\ [1-9][0-9]*\ whole$ ]]; then pass "$w: its game's archives are whole" "$s"; return 0; fi
	case "$s" in
		"this PC's game files are damaged: "*) rig_stop "the $w's game files are damaged" "$w: $s" ;;
		*) rig_stop "the $w's game files are not looked at" "$w: ${s:-no answer from archives.ps1}" ;;
	esac
	return 1
}

# encounters_fault <encounters reply>: why the scene is not the step's own, or nothing
encounters_fault() {
	local of run; of=$(field of "$1"); run=$(sed -n 's/.*running=\(.*\) of=.*/\1/p' <<<"$1")
	if ! is_num "$of" || [ "$of" -eq 0 ]; then echo "the game does not say which encounters run: ${1:-no reply}"
	elif [ "$run" != none ]; then echo "the game's random encounter $run runs"
	elif [ "$(field switch "$1")" != 0 ] || [ "$(field eventSwitch "$1")" != 0 ]; then echo "the switches do not stay off: $1"; fi
}
# encounters_watch <who> [<encounters reply>]: that game can say which encounters run, asked before anything is tested. One
# that can't stops the run: it could not see one walk into a step, so it could not call itself clean. 1 then.
# NO_ENCOUNTER_WATCH=1 (smoke.sh --no-encounter-watch, for an older build) lets it go on: a WARN, in the summary, once a game.
encounters_watch() {
	local r=${2:-} f="${A_OUT:-}/encounters-unwatched-$1" what="$1: its game can say which random encounters run"
	if [ "${ENCOUNTERS:-off}" != off ]; then
		[ -e "$f" ] || { : > "$f"; warn "$1: the game's random encounters are off for the steps" "ENCOUNTERS=$ENCOUNTERS: left on, as asked; one may walk into a step"; }
		return 0
	fi
	[ -n "$r" ] || r=$(dc "$1" encounters)
	if [[ $r != "error: unknown command"* ]]; then
		if [ -n "$r" ]; then [ -e "$f-ok" ] || { : > "$f-ok"; pass "$what" "${r:0:120}"; }; return 0; fi
		_rig_stop "no answer about encounters" "the $1's game gave no reply to 'encounters'"; return 1
	fi
	if [ "${NO_ENCOUNTER_WATCH:-0}" = 1 ]; then
		[ -e "$f" ] || { : > "$f"; warn "$what" "NOT LOOKED FOR, allowed by --no-encounter-watch: this build has no 'encounters' command. They are switched off, but one that runs is not seen: no gate round"; }
		return 0
	fi
	_rig_stop "encounters not watched" "the $1's build has no 'encounters' command, so a random encounter in a step would not be seen (for an older build: --no-encounter-watch)"
	return 1
}
# encounters_off <who> <before what>: off in that game, and none running. One that runs is a line of its own, once by name:
# what the steps after it say may be its doing. Always 0. A build without the `encounters` command:
# encounters_watch.
encounters_off() {
	local who=$1 r we wi g why f; f="${A_OUT:-}/encounters"
	[ "${ENCOUNTERS:-off}" = off ] && [ -d "${A_OUT:-}" ] || return 0
	r=$(dc "$who" encounters)
	if [ ! -e "$f-were-$who" ]; then  # to put back: the game's own values, 1 and 1 as it ships; a 0 is start.sh's, not its own
		we=$(field switch "$r"); wi=$(field eventSwitch "$r"); is_num "$we" && [ "$we" != 0 ] || we=1; is_num "$wi" && [ "$wi" != 0 ] || wi=1
		echo "$we $wi" > "$f-were-$who"
	fi
	[ -n "$(encounters_fault "$r")" ] || return 0
	for g in $ENCOUNTER_SWITCHES; do dc "$who" "console set $g to 0" >/dev/null; done
	if [[ $r == "error: unknown command"* ]]; then encounters_watch "$who" "$r"; return 0; fi
	why=$(encounters_fault "$(dc "$who" encounters)"); [ -n "$why" ] || return 0
	grep -qxF -- "$why" "$f-said-$who" 2>/dev/null && return 0
	echo "$why" >> "$f-said-$who"
	record RIGFAULT "$who: no random encounter of the game's runs" "rig fault (state), before $2: $why; what the steps after this say may be its doing"
	return 0
}
# encounters_on <who>: both switches on in that game, for a soak (soak.sh), read back; prints why when they are not
encounters_on() {
	local g r
	for g in $ENCOUNTER_SWITCHES; do r=$(dc "$1" "console set $g to 1"); [ "$r" = ran ] || { echo "'console set $g to 1' replied '$r'"; return; }; done
	r=$(dc "$1" encounters)
	[ "$(field switch "$r")" = 1 ] && [ "$(field eventSwitch "$r")" = 1 ] || echo "'encounters' says '${r:-nothing}'"
}
# encounters_back <who>: the switches as they were before the run
encounters_back() {
	local we wi f="${A_OUT:-}/encounters-were-$1"
	[ -e "$f" ] || return 0
	read -r we wi < "$f"; rm -f "$f"
	dc "$1" "console set WEEnabled to $we" >/dev/null; dc "$1" "console set WIEventsEnabled to $wi" >/dev/null
	say "$1: the game's random encounters as they were (WEEnabled $we, WIEventsEnabled $wi)"
}
# encounters_inn <who>: from the main menu by way of an inn, so the switches are off before the player stands on a road
encounters_inn() {
	[ "${ENCOUNTERS:-off}" = off ] && [[ $(dc "$1" where) == "not in world"* ]] || return 0
	coc_to "$1" "$ENCOUNTERS_INN" && encounters_off "$1" "its first road"
	return 0
}

# gather <label>: both together, put there when they are not (coc, said with why), and read again; 1, with the one
# reason, when they still are not
gather() {
	local why cell=${READY_CELL:-$SMOKE_CELL} w
	for w in host vm; do clear_menus "$w" "$1" || return 1; encounters_off "$w" "$1"; done
	why=$(together_why); [ -z "$why" ] && return 0
	for w in host vm; do
		still "$w"
		coc_may_run "$(dc "$w" "console coc $cell")" || { rig_setup input "$1: both players together" "$why; the $w's console refused coc $cell"; return 1; }
	done
	sleep 5
	for w in host vm; do arrive "$w" "$cell" || { rig_setup state "$1: both players together" "$why; after coc $cell $ARRIVE_WHY"; return 1; }; done
	if wait_until 30 _together; then healed "$1: both players put together before it (coc $cell, placement)" "they were not: $why"; return 0; fi
	rig_setup state "$1: both players together" "$why; after coc $cell still: $(together_why)"
	return 1
}

# own_person <runner> <other> <label>: the runner's game runs a person the other shows as a copy, neither essential nor
# protected, near its player. None: the runner takes one over (damage.sh's dm_take: the copy set on its player by the
# console, a fight's claim; then out of the fight), READY_TAKES tried. Far off: the runner's console brings it. Always
# 0: a leg with nobody says so itself, as before.
own_person() {
	local r=$1 o=$2 label=$3 rid foes tried="" n key at d
	_op_foes() { combat_foes "$(npc_rows "$(dc "$r" 'npcs list')")" "$(npc_rows "$(dc "$o" 'npcs list')")" "$rid" "$(pos_of "$r")" human | awk '$4 == "human"'; }
	rid=$(field player "$(dc "$r" 'session status')")
	foes=$(_op_foes)
	if ! combat_pick "$r" "$foes" "$label" >/dev/null; then
		shield_on "$r" >/dev/null
		for ((n = 1; n <= READY_TAKES; n++)); do
			if dm_take "$r" "$o" "$label" "$tried"; then dc "$r" "console $COMBAT_W.stopcombat" >/dev/null; break; fi
			[ -n "$COMBAT_KEY" ] || break
			tried="$tried $COMBAT_KEY"
		done
		foes_off "$r"; shield_off "$r"
		wait_until 10 _op_has || true
		foes=$(_op_foes)
		combat_pick "$r" "$foes" "$label" >/dev/null || { say "$label: the $r's game runs no person the $o shows, and took none over (tried:${tried:- none})"; return 0; }
	fi
	key=$COMBAT_R
	at=$(combat_one "$(_combat_one "$r" "$key")" at | tr -d '()' | tr ',' ' '); d=$(dist2 "$(pos_of "$r")" "$at")
	if is_num "$d" && _cmp "$d" ">" "$READY_PERSON"; then
		dc "$r" "console $key.moveto player" >/dev/null; sleep 3
		say "$label: set-up (console placement): $key, $d u off, brought to the $r's player"
	fi
	return 0
}
_op_has() { combat_pick "$r" "$(_op_foes)" x >/dev/null; }

# ---- an NPC that changes its runner in the middle of a leg ------------------------------------------------------------
# A check that goes by who ran the NPC as the leg began asks the wrong game once the session gave it to the other. That is no
# verdict on the mod, and no pass: a hand-over is where a real fault can sit. So both games must show the NPC the same after it
# (handed_same, a FAIL when not), the leg is made once more with an NPC its game still runs, and a check not made then
# either is the rig's, named in the summary (handed_summary).
HANDED_WAIT=${HANDED_WAIT:-10}     # s: for the two games to show it the same after the hand-over
HANDED_NEAR=${HANDED_NEAR:-300}    # u: its place in the two
HANDED_HEALTH=${HANDED_HEALTH:-0.05}   # share of its most health
HANDED=(); HANDED_LEG=""; HANDED_SEEN=""
# npc_handed <game> <its id there>: that game ran the NPC as the leg began, and shows a copy of it now
npc_handed() { [ "$(combat_one "$(_combat_one "$1" "$2")" role)" = copy ]; }
# npc_unjudged <check> <what was read>: a check the hand-over left unmade: kept for the leg's repeat; the rig's at once
# outside of a leg
npc_unjudged() {
	if [ -z "$HANDED_LEG" ]; then rig_fault state "$1" "$2"; return; fi
	HANDED+=("$1"); say "$1: not judged: $2"
}
# npc_fail <the game that ran it> <its id there> <check> <what was read>: a FAIL, or npc_unjudged when the NPC changed hands
npc_fail() {
	npc_handed "$1" "$2" || { fail "$3" "$4"; return; }
	npc_unjudged "$3" "the NPC $2 changed its runner since the leg began (no more the $1's), and the check goes by who ran it then; $4"
	handed_same "$1" "$2" "${3%%:*}"
}
# handed_same <the game that ran it> <its id there> <label>: both games show that NPC the same: dead or alive, its share of
# health, down or up, and where. Once a leg for each NPC.
handed_same() {
	local g=$1 id=$2 o row key oid said
	case "$HANDED_SEEN" in *" $g:$id "*) return ;; esac
	HANDED_SEEN="$HANDED_SEEN $g:$id "
	o=$([ "$g" = host ] && echo vm || echo host)
	while IFS= read -r row; do [ "$(field local "$row")" = "$id" ] && key=$(mirror_key "$row"); done < <(mirror_rows "$(dc "$g" 'npcs list')")
	[ -n "${key:-}" ] && oid=$(mirror_local "$(dc "$o" 'npcs list')" "$key" run)
	if [ -z "${oid:-}" ]; then rig_fault state "$3: both games show $id the same after it changed its runner" "the $o's game does not list it as its own: ${key:-its key not read}"; return; fi
	_handed_same() { said=$(handed_apart "$(dc "$g" "npcs $id"); $(dc "$g" "knocks state $id")" "$(dc "$o" "npcs $oid"); $(dc "$o" "knocks state $oid")"); [ -z "$said" ]; }
	if wait_until "$HANDED_WAIT" _handed_same; then pass "$3: both games show $id the same after it changed its runner" "$(handed_line "$(dc "$g" "npcs $id"); $(dc "$g" "knocks state $id")")"
	else fail "$3: both games show $id the same after it changed its runner" "$said (the $g's, then the $o's, which runs it now)"; fi
}
# handed_line <npcs reply; knocks state reply>: "dead=.. hp=.. phase=.. at=(..)"
handed_line() { local n=${1%%; state*} k=${1#*; }; echo "dead=$(combat_one "$n" dead) hp=$(combat_one "$n" hp) phase=$(field phase "$k") at=$(combat_one "$n" at)"; }
# handed_apart <one game's two replies> <the other's>: what differs; nothing when the same. A value not read differs.
handed_apart() {
	awk -v a="$(handed_line "$1")" -v b="$(handed_line "$2")" -v near="$HANDED_NEAR" -v tol="$HANDED_HEALTH" 'BEGIN {
		n = split(a, x, " "); m = split(b, y, " "); if (n != 4 || m != 4) { print "not read: " a " | " b; exit }
		for (i = 1; i <= 4; i++) { split(x[i], p, "="); split(y[i], q, "="); bad = (p[2] == "" || q[2] == "")
			if (i == 2) bad = bad || p[2] - q[2] > tol || q[2] - p[2] > tol
			else if (i == 4) { gsub(/[()]/, "", p[2]); gsub(/[()]/, "", q[2]); bad = bad || split(p[2], u, ",") != 3 || split(q[2], v, ",") != 3 || sqrt((u[1] - v[1]) ^ 2 + (u[2] - v[2]) ^ 2) > near }
			else bad = bad || p[2] != q[2]
			if (bad) out = out (out == "" ? "" : ", ") x[i] " | " y[i] }
		print out }'
}
# _handed_name <check>: without the ids in it: the repeat's NPC may be another
_handed_name() { sed -E 's/[0-9A-F]{8}/ID/g' <<<"$1"; }
# _handed_left <first line of the repeat's results> <checks>...: those with no PASS or FAIL from there on
_handed_left() {
	local from=$1 c made; shift
	made=$(tail -n +"$from" "$A_RESULTS" | awk -F'\t' '$1 == "PASS" || $1 == "FAIL" { print $3 }' | sed -E 's/[0-9A-F]{8}/ID/g')
	for c in "$@"; do grep -qxF -- "$(_handed_name "$c")" <<<"$made" || echo "$c"; done
}
# handed_summary: such legs, for the summary (assert.sh, a_summary)
handed_summary() {
	[ -s "$A_OUT/handed.tsv" ] || return 0
	echo "legs whose NPC changed its runner in the middle: $(wc -l < "$A_OUT/handed.tsv"), made again; checks never shown after that: $(awk -F'\t' '{ n += $3 } END { print n + 0 }' "$A_OUT/handed.tsv")"
	awk -F'\t' '{ printf "  %s: %s check(s) left open, %s\n", $1, $2, ($3 == 0 ? "all shown by the repeat" : "NEVER SHOWN: " $4) }' "$A_OUT/handed.tsv"
}

# leg [-p <runner> <other>] <function> [<arguments>]: the function, begun with both players together, no menu open, and
# (-p) the runner's game running a person the other shows. Not begun when they can't be put together: gather's one line
# says why, in place of a failure of each of its checks.
leg() {
	local pr="" po="" label
	if [ "$1" = -p ]; then pr=$2; po=$3; shift 3; fi
	label="$*"
	[ -n "$A_RIG_STOPPED" ] && return 0
	gather "$label" || return 0
	[ -n "$pr" ] && own_person "$pr" "$po" "$label"
	local rc first left c; local -a open=()
	HANDED=(); HANDED_SEEN=""; HANDED_LEG=$label
	"$@"; rc=$?
	if [ ${#HANDED[@]} -gt 0 ]; then
		open=("${HANDED[@]}"); first=$(($(wc -l < "$A_RESULTS") + 1)); HANDED=(); HANDED_SEEN=""
		if [ -z "$A_RIG_STOPPED" ]; then
			say "$label: made again: its NPC changed its runner in the middle (${#open[@]} check(s) left open)"
			if gather "$label"; then [ -n "$pr" ] && own_person "$pr" "$po" "$label"; "$@"; rc=$?; fi
		fi
		left=$(_handed_left "$first" "${open[@]}" "${HANDED[@]}" | sort -u)
		while IFS= read -r c; do [ -n "$c" ] && rig_fault state "$c" "never shown: the NPC changed its runner in the middle of the leg, and the leg made again did not show it either"; done <<<"$left"
		printf '%s\t%s\t%s\t%s\n' "$label" "${#open[@]}" "$(grep -c . <<<"$left")" "$(paste -sd';' <<<"$left")" >> "$A_OUT/handed.tsv"
	fi
	HANDED=(); HANDED_LEG=""
	return $rc
}

# mem_read <who>: that machine's memory as its game runs, MB: private= and working= (the game's private bytes and working
# set), commitLeft= and commitMax= (what Windows can still give, and in all), ramFree=, gpu= (what the game holds on the graphics card; empty when Windows does not say). mem_note <what>: both, a line of the
# report each and a row of memory.tsv in the run's folder: a game that asks for more at each load on a machine that has
# little left would stop as the 09:22 hang did.
MEM_PS='$p = Get-Process SkyrimSE -ErrorAction SilentlyContinue | Select-Object -First 1; $o = Get-CimInstance Win32_OperatingSystem; $g = Get-CimInstance Win32_PerfRawData_GPUPerformanceCounters_GPUProcessMemory -ErrorAction SilentlyContinue | Where-Object { $_.Name -like ("pid_" + $p.Id + "_*") } | Measure-Object DedicatedUsage -Sum; $v = ""; if ($g.Count) { $v = "{0:0}" -f ($g.Sum / 1MB) }; "private={0:0} working={1:0} commitLeft={2:0} commitMax={3:0} ramFree={4:0} gpu={5}" -f ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), ($o.FreeVirtualMemory / 1KB), ($o.TotalVirtualMemorySize / 1KB), ($o.FreePhysicalMemory / 1KB), $v'
mem_read() { if [ "$1" = host ]; then powershell -NoProfile -Command "$MEM_PS"; else vmssh "$MEM_PS"; fi 2>/dev/null | tr -d '\r' | grep -m1 '^private='; }
mem_note() {
	local w m k row
	say "the graphics card, $1: $(_card_note) MB free"
	for w in host vm; do
		m=$(mem_read "$w"); say "memory (MB), $1: $w: ${m:-not read}"
		row="$(date +%H:%M:%S)	$w	$1"; for k in private working commitLeft commitMax ramFree gpu; do row="$row	$(field $k "$m")"; done
		echo "$row" >> "$A_OUT/memory.tsv"
	done
}

# ---- a game whose main thread stopped -------------------------------------------------------------------------------
# The VM's game stopped three times (23:18, 03:32 and 09:22 on 2026-12-20/21): `ping` answers, `where` times out waiting
# for the game's main thread. The run then went on to close it, and what it was doing was lost. STALL_DUMP writes a full
# dump on the VM (a script of the rig's own, not in the repository), before anything closes the game.
STALL_DUMP=${STALL_DUMP:-$STAGE/plans-local/vmdump.ps1}
STALL_WAIT=${STALL_WAIT:-45}   # s: a game that answers again within this was loading, not stopped
STALL_SEEN=""
_unanswered() { [[ $(dc "$1" where) == *"timed out waiting for the game's main thread"* ]]; }
_answers() { ! _unanswered "$1"; }
stalled() { _unanswered "$1" && ! wait_until "$STALL_WAIT" _answers "$1"; }
# stall_dump: the VM's dump, once a run; its last line, or why there is none
stall_dump() {
	if [ ! -f "$STALL_DUMP" ]; then echo "NO DUMP: no $STALL_DUMP on this machine"; return 1; fi
	vmssh "$(cat "$STALL_DUMP")" | tail -1
}
# stall_check <where>: 0 when both games answer. A game stopped: FAIL with its log's last lines, the VM's dumped, and
# the run stopped. Asked before each step, after a leg that failed on it, and by the restore before it closes the games.
stall_check() {
	local w gone low dump
	[ -n "$STALL_SEEN" ] && return 1
	for w in host vm; do
		stalled "$w" || continue
		STALL_SEEN=$w; low=$(card_lowest)
		mem_note "as the $w stopped"
		log_since_mark "$w" . 2>/dev/null | tail -40 > "$A_OUT/stall-$w-lastlines.txt"
		dump=$([ "$w" = vm ] && stall_dump || echo "none made for the host's game: dump it by hand before closing it")
		# a device lost on a full card is the rig's (steps/card.sh); on one with room it is ours to explain
		gone=$(log_since_mark "$w" "$CARD_REMOVED" 2>/dev/null | tail -1 | grep -oE "removed, reason [0-9A-F]+")
		if [ -n "$gone" ] && is_num "$low" && [ "$low" -lt "$CARD_LOW" ]; then
			a_attempt_aside "the $w's graphics device was lost on a full card"
			card_stop "$1: the $w's game stopped, its graphics device $gone (dump: $dump)" "$low"; return 1
		fi
		fail "$w: its game runs on ($1)" "its main thread has not answered for $STALL_WAIT s; its last lines in $A_OUT/stall-$w-lastlines.txt; dump: $dump${gone:+; its graphics device $gone, with ${low:-an unread number of} MB of the card free at the least}"
		return 1
	done
	return 0
}

# ---- self-test: both games faked ------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export VM_SSH SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); A_OUT=$d/run; mkdir -p "$A_OUT"
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }; READY_CELL=""; SMOKE_CELL=Riverwood
	F=$d/f
	# The two games, faked. FM: how the VM's talk ends: self (by itself), row (a choice; b leaves it), line (nothing to
	# pick; a passes it), never (coc alone). FX: where the VM stands; a coc puts both at 0, unless FC=1 (it does not take).
	fake() { # fake <menu> <mode> <vm x> [<coc broken>]
		rm -rf "$F"; mkdir -p "$F"; echo "$1" > "$F/menu"; FM=$2; echo "$3" > "$F/x"; FC=${4:-0}; : > "$F/did"; echo 0 > "$F/reads"
		TALK_ENDLESS=(); KEPT_OFF=(); STEP_BEFORE=sit; A_RIG_STOPPED=""
		log_since_mark() { echo "[07:45:25.426] [1 ] [I] Talk: the line watch turns to 00039FB7: its subtitle now blank"; }
		placed() { :; }; still() { :; }
		dc() {
			local m x=0 n; m=$(cat "$F/menu"); [ "$1" = vm ] && x=$(cat "$F/x") || m=""
			case "$2" in
				where)
					if [ -n "$m" ] && [ "$FM" = self ]; then n=$(($(cat "$F/reads") + 1)); echo $n > "$F/reads"; [ $n -gt 3 ] && { : > "$F/menu"; m=""; }; fi
					echo "cell=00000001 world=0000003C pos=($((x + 18000)),-47000,0) heading=1.000 speed=0 flags=0x00 graphSneak=0 menus=HUD_Menu${m:+,$m} modal=0" ;;
				talk) echo "installed=1 us=2 menu=1 partner=00039FB7 current=00039FB7 said=0 audio=0" ;;
				'talk topics') [ "$FM" = row ] && echo "rows=2 shown=0:1:2 picked=none" || echo "rows=0 shown=- picked=none" ;;
				'pad button a') echo a >> "$F/did"; [ "$FM" = line ] && : > "$F/menu"; echo ok ;;
				'pad button b') echo b >> "$F/did"; [ "$FM" = row ] && : > "$F/menu"; [ -n "$m" ] || echo TweenMenu > "$F/menu"; echo ok ;;
				"console coc"*) echo "coc" >> "$F/did"; if [ "$FC" = 0 ]; then echo 0 > "$F/x"; [ "$1" = vm ] && : > "$F/menu"; fi; echo "${COC_SAYS:-ran}" ;;
				*disable) echo "$2" >> "$F/did"; echo ran ;;
				downed) echo "phase=up" ;;
				*) echo ran ;;
			esac
		}
	}
	res() { cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}'; }
	try() { ( A_OUT=$d/o$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init rt >/dev/null; "$@" >/dev/null 2>&1; echo "rc=$? $(res)" ); }
	did() { tr '\n' ' ' < "$F/did"; }

	# the archives, both PCs faked: AR what archives.ps1 says there
	DAMAGED="this PC's game files are damaged: x.bsa"
	ar() { ( A_OUT=$d/a$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init ar >/dev/null; AR=$2; cygpath() { echo "$2"; }; powershell() { printf '%s\r\n' "$AR"; }; vmssh() { echo "$AR"; }; vmscp() { [ -z "${NOCOPY:-}" ]; }
		(archives_ready "$1"; echo "went on $?") > "$d/ar.txt"; echo "$(grep -c "^went on" "$d/ar.txt") $(res)$(grep -c "^STOP (rig): the $1's game files are ${3:-damaged}: $1: ${4:-$DAMAGED}" "$d/ar.txt")" ); }
	CUT="$DAMAGED (160 bytes long, its index needs 377: 3 of its 7 files lie past its end)"
	t "archives: whole, on both PCs" "$(ar host 'archives: 47 whole') $(ar vm 'archives: 47 whole')" "1 PASS:1 0 1 PASS:1 0"
	t "archives: one cut off stops the run as the rig's, whose and which" "$(ar host "$CUT") $(ar vm "$CUT")" "0 RIGFAULT:1 1 0 RIGFAULT:1 1"
	t "archives: none looked at, no answer or no copy is never whole" "$(ar host 'archives not looked at: none in x' 'not looked at' 'archives not'),$(ar vm '' 'not looked at' 'no answer'),$(ar vm 'archives: 0 whole' 'not looked at' 'archives: 0'),$(NOCOPY=1 ar vm 'archives: 47 whole' 'not looked at' 'archives not')" "0 RIGFAULT:1 1,0 RIGFAULT:1 1,0 RIGFAULT:1 1,0 RIGFAULT:1 1"
	t "archives: the preflight asks both PCs" "$(declare -f step_preflight | grep -c 'archives_ready "$w" || return')" 1

	# the encounters, in a real game's words (at the inn, on the road). EN: what it says of them once the switches are set (E1 before); a load brings E1 back
	E1='switch=1 running=none of=143 eventSwitch=1 events=none ofEvents=35 talk=none'; E0=${E1//witch=1/witch=0}
	enc() { ( ENCOUNTERS=off; A_OUT=$d/e$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init en >/dev/null; EN=$1; : > "$d/set"; rm -f "$d/cocd"
		is_at() { :; }; dc() { [[ $2 != "console coc "* ]] || { : > "$d/cocd"; echo "${COC_SAYS:-ran}"; return; }; [ -z "${MAIN_MENU:-}" ] || [ "$2" != where ] || [ -e "$d/cocd" ] || { echo "not in world"; return; }; case "$2" in encounters) [ -s "$d/set" ] && echo "$EN" || echo "${E1ST:-$E1}" ;; "console set "*) echo "$2" >> "$d/set"; echo ran ;; where) echo "cell=00000001 menus=HUD_Menu modal=0" ;; *) echo ran ;; esac; }
		"${@:2}" >/dev/null; echo "$(res)| $(sort "$d/set" | uniq -c | awk '{print $4 "=" $6 "x" $1}' | tr '\n' ' ')" ); }
	t "encounters: both switched off, none runs: nothing said" "$(enc "$E0" encounters_off vm x)" "| WEEnabled=0x1 WIEventsEnabled=0x1 "
	t "encounters: off already: not set again" "$(E1ST=$E0 enc "$E0" encounters_off vm x)" "| "
	t "encounters: one that runs is named, once" "$(enc "${E0/running=none/running=WERoad09}" eval 'encounters_off vm x; encounters_off vm y; grep -c "encounter WERoad09 runs" "$A_RESULTS" >> "$d/said"')$(cat "$d/said")" "RIGFAULT:1 | WEEnabled=0x2 WIEventsEnabled=0x2 1"
	t "encounters: a game started afresh in a round, the inn's load too slow for an answer: off before its first road" "$(MAIN_MENU=1 COC_SAYS="error: timed out waiting for the game's main thread (x)" enc "$E0" encounters_inn vm)" "| WEEnabled=0x1 WIEventsEnabled=0x1 "
	t "encounters: a switch that does not take" "$(enc "$E1" encounters_off vm x)" "RIGFAULT:1 | WEEnabled=0x1 WIEventsEnabled=0x1 "
	t "encounters: a game that names none to look for, or does not answer" "$(enc "${E0/of=143/of=0}" encounters_off vm x | cut -d'|' -f1)$(enc "" encounters_off vm x | cut -d'|' -f1)" "RIGFAULT:1 RIGFAULT:1 "
	UN='error: unknown command (help)'
	t "encounters: a build without the command, let by the switch: set, said once" "$(E1ST=$UN enc "$UN" eval 'NO_ENCOUNTER_WATCH=1; encounters_watch vm; encounters_off vm x; encounters_off vm y')" "WARN:1 | WEEnabled=0x2 WIEventsEnabled=0x2 "
	t "encounters: ... in the summary, by the switch's name" "$(E1ST=$UN enc "$UN" eval 'NO_ENCOUNTER_WATCH=1; encounters_watch vm; pass x y; (a_summary) > "$d/sum"' >/dev/null; grep -A1 '^warnings' "$d/sum" | grep -c 'allowed by --no-encounter-watch')" 1
	t "encounters: ... without the switch: the run stops, its verdict FAIL" "$(E1ST=$UN enc "$UN" eval 'pass x y; (encounters_watch vm; echo went on) > "$d/sum"' >/dev/null; grep -c '^VERDICT: FAIL' "$d/sum"),$(grep -c 'went on' "$d/sum"),$(grep -c "no 'encounters' command" "$d/sum" | sed 's/^[1-9].*/said/')" 1,0,said
	t "encounters: no reply stops it too" "$(E1ST=" " enc "" eval 'dc() { :; }; pass x y; (encounters_watch vm; echo went on) > "$d/sum"' >/dev/null; grep -c '^VERDICT: FAIL' "$d/sum"),$(grep -c 'went on' "$d/sum")" 1,0
	t "encounters: at the main menu a game that knows the command passes" "$(E1ST='error: not in the world' enc x eval 'encounters_watch vm; encounters_watch vm')" "PASS:1 | "
	t "encounters: on for a soak, read back" "$(enc "$E1" eval '[ -z "$(encounters_on vm)" ] && pass x y')" "PASS:1 | WEEnabled=1x1 WIEventsEnabled=1x1 "
	t "encounters: ... one switch still off, no command, no reply: said why" "$(for r in "${E1/eventSwitch=1/eventSwitch=0}" "$E0" "$UN" ""; do enc "$r" eval '[ -n "$(encounters_on vm)" ] && pass x y' | cut -d'|' -f1; done | tr -d '\n')" "PASS:1 PASS:1 PASS:1 PASS:1 "
	# soak.sh on two fake games and a fake soak.ps1: it starts only when both have them on
	export AW=""
	so() { ( mkdir -p "$d/so/rig" "$d/so/fastlane"; : > "$d/so/fastlane/soak.ps1"; cp "$RIG/soak.sh" "$d/so/rig/"
		printf 'RIG=%s\n' "$d/so/rig" > "$d/so/rig/assert.sh"
		{ declare -f encounters_on field; echo "ENCOUNTER_SWITCHES='$ENCOUNTER_SWITCHES'"; echo "dc() { case \"\$2\" in encounters) [ \"\$1\" = vm ] && echo '$1' || echo '$E1' ;; *) echo ran ;; esac; }"
			echo 'cygpath() { echo "$2"; }; rig_guard() { :; }; lock_keepalive() { :; }; awards_check() { [ -z "${AW:-}" ] || [ "$AW" != "$1" ] || { AWARDS_WHY="$1: not kept"; return 1; }; }; powershell() { echo "STARTED ${*: -3}"; return 7; }'; } > "$d/so/rig/steps.sh"
		bash "$d/so/rig/soak.sh" -Minutes 30 > "$d/so/out"; echo "rc=$? $(grep -c '^STARTED 1 -Minutes 30' "$d/so/out") $(grep -c "^NOT JUDGED  soak: .* on in the vm's game" "$d/so/out")" ); }
	t "soak.sh: both games have them on: the soak starts, its exit code kept" "$(so "$E1")" "rc=7 1 0"
	t "soak.sh: the VM's stay off: it does not start, not judged, and says whose" "$(so "$E0")" "rc=2 0 1"
	t "soak.sh: achievements not kept out before it: it does not start" "$(AW="before the soak" so "$E1")" "rc=2 0 0"
	t "soak.sh: ... nor as it ended: not judged, whatever soak.ps1 said" "$(AW="as the soak ended" so "$E1")" "rc=2 1 0"
	t "encounters: the preflight asks both games" "$(declare -f step_preflight | grep -A2 'for w in host vm' | grep -c 'encounters_watch "$w" || return')" 1
	t "encounters: on (the soak): left alone" "$(enc "$E0" eval 'ENCOUNTERS=on; encounters_off vm x')" "| "
	t "encounters: set back to what they were" "$(enc "$E0" eval 'encounters_off vm x; encounters_back vm; encounters_back vm')" "| WEEnabled=0x1 WEEnabled=1x1 WIEventsEnabled=0x1 WIEventsEnabled=1x1 "
	t "encounters: ... to on when the start had switched them off" "$(E1ST=$E0 enc "$E0" eval 'encounters_off vm x; encounters_back vm')" "| WEEnabled=1x1 WIEventsEnabled=1x1 "
	t "encounters: off again once in the world after a load" "$(enc "$E0" eval ': > "$A_OUT/encounters-again-vm"; in_world vm; in_world vm')" "| WEEnabled=0x1 WIEventsEnabled=0x1 "
	t "encounters: a load asks for it" "$(A_OUT=$d; . "$RIG/assert.sh"; vm() { echo ran; }; dc vm "console load x" >/dev/null; [ -e "$d/encounters-again-vm" ] && echo yes; rm -f "$d/encounters-again-vm")" yes

	fake "" self 0;             t "no menu: nothing pressed, nothing said" "$(try clear_menus vm x)|$(did)" "rc=0 |"
	fake Dialogue_Menu self 0;  t "a talk that ends by itself is said, no press" "$(try clear_menus vm x)|$(did)" "rc=0 HEAL:1 |"
	fake Dialogue_Menu row 0;   t "a talk with a choice is left with b, no a that would pick one" "$(try clear_menus vm x)|$(did)" "rc=0 HEAL:1 |b "
	fake Dialogue_Menu line 0;  t "a talk with nothing to pick that needs a press is a WARN of its own" "$(try clear_menus vm x)|$(did)" "rc=0 WARN:1 |a "
	fake Dialogue_Menu never 0; t "a talk no press ends FAILS, then the player is put out of it and that NPC kept off" "$(try clear_menus vm x)|$(did)" "rc=0 FAIL:1 HEAL:1 |a a a b b b b console 00039FB7.disable coc "
	fake Dialogue_Menu never 0 1; t "... and one that stays after the coc too is the rig's, not healed" "$(try clear_menus vm x | grep -o 'rc=1.*RIGFAULT')" "rc=1 FAIL:1 HEAL:1 RIGFAULT"
	fake InventoryMenu row 0;   t "another menu is shut with b" "$(try clear_menus vm x)|$(did)" "rc=0 HEAL:1 |b "
	fake Dialogue_Menu never 0
	( A_OUT=$d/say; mkdir -p "$A_OUT"; a_init say >/dev/null; clear_menus vm npcs >/dev/null 2>&1; grep '^FAIL' "$A_RESULTS" > "$d/said" )
	t "the talk's line names who, since when, the sound output and the step that left it" "$(grep -c 'with 00039FB7, begun 07:45:25.426, .*soundOutput=0,.*left open by sit' "$d/said")" 1
	fake "" self 0; KEPT_OFF[vm]=" 00039FB7"; try clear_menus vm x >/dev/null; t "an NPC kept off is put off again (a load brings it back)" "$(did)" "console 00039FB7.disable "

	fake "" self 300;           t "gather: together already: nothing done" "$(try gather x)|$(did)" "rc=0 |"
	fake "" self 5265;          t "gather: apart: both put together, said" "$(try gather x)|$(did)" "rc=0 HEAL:1 |coc coc "
	fake "" self 5265 1;        t "gather: a coc that does not take: one reason, the leg not begun" "$(try gather x)" "rc=1 RIGFAULT:1 "
	SLOW="error: timed out waiting for the game's main thread (frame hook hooked, 427 ticks; \`ping\` answers without it)"
	fake "" self 5265;          t "gather: a load too slow for an answer: waited for, both together" "$(COC_SAYS=$SLOW try gather x)|$(did)" "rc=0 HEAL:1 |coc coc "
	fake "" self 5265 1;        t "gather: ... that never took: one reason" "$(COC_SAYS=$SLOW try gather x)" "rc=1 RIGFAULT:1 "
	fake "" self 5265;          t "gather: a refused coc is not waited for" "$(COC_SAYS="error: no such command" try gather x)|$(did)" "rc=1 RIGFAULT:1 |coc "
	t "wired: nobody takes a coc's slow answer for a refusal" "$(grep -rnE '"console coc [^"]*"\)"?;? *(\[ "\$r" =|=) ran' "$RIG" --include=*.sh | grep -vc 'wired: nobody')" 0
	body() { echo "body" >> "$F/did"; }
	fake "" self 5265 1;        try leg body >/dev/null; t "leg: not together: not begun" "$(did)" "coc coc "
	fake "" self 5265;          try leg body >/dev/null; t "leg: put together, then begun" "$(did)" "coc coc body "
	fake "" self 0; ( A_OUT=$d/stop; mkdir -p "$A_OUT"; a_init st >/dev/null; A_RIG_STOPPED=1; leg body >/dev/null ); t "leg: a stopped run begins none" "$(did)" ""

	fake Dialogue_Menu never 0; t "held_by: the talk and who with" "$(held_by vm)" "held: a menu is open: Dialogue_Menu with 00039FB7"
	fake "" self 0;             t "held_by: nothing read" "$(held_by vm)" "held: no menu, not down: something in its way"
	t "held_by: down" "$(dc() { case "$2" in where) echo "cell=1 world=0 pos=(0,0,0) menus=HUD_Menu modal=0" ;; downed) echo "phase=down" ;; esac; }; held_by vm)" "held: its player is down"

	# an NPC that changes its runner. HD: what becomes of it in each pass: keep (its game runs it), hand (the other's from the
	# check on); HS: how the two games show it after: same, dead, hurt, down, far, unread
	hd() { ( HD=($1); HS=$2; HN=-1; A_OUT=$d/hd$RANDOM$RANDOM; mkdir -p "$A_OUT"; a_init hd >/dev/null; GN=0; gather() { GN=$((GN + 1)); [ $GN = 1 ] || return "${NOGATHER:-0}"; }; HANDED_WAIT=1
		dc() { local role=run oth=copy v="dead=0 hp=1.000" at="(100,200,0)" ph=standing
			[ "${HD[$HN]}" = hand ] && { role=copy; oth=run; }; [ "$1" = vm ] && role=$oth
			if [ "$1" = vm ]; then case $HS in dead) v="dead=1 hp=1.000" ;; hurt) v="dead=0 hp=0.500" ;; down) ph=down ;; far) at="(900,200,0)" ;; unread) v="" ;; esac; fi
			case "$2" in 'npcs '*) echo "npcs=1 | 0001A67C local=0001A67C owner=1 role=$role kind=human at=$at $v" ;; 'knocks state'*) echo "state id=0001A67C phase=$ph" ;; *) echo ran ;; esac; }
		body_npc() { HN=$((HN + 1)); if [ "${HD[$HN]}" = keep ]; then ${KEPT:-pass} "x: its copy 0001A6A$HN plays it" y; else npc_fail host 0001A67C "x: its copy 0001A6A$HN plays it" y; fi; }
		if [ -n "${BARE:-}" ]; then HN=0; npc_fail host 0001A67C x y; else leg body_npc; fi > /dev/null
		echo "$(res)$(handed_summary | tail -n +2 | grep -oE 'all shown|NEVER SHOWN.*')" ); }
	t "handed: a leg whose NPC keeps its runner is made once" "$(hd keep same)" "PASS:1 "
	t "handed: a hand-over: both games compared, the leg made again, its check shown" "$(hd "hand keep" same)" "PASS:2 all shown"
	t "handed: ... and a fault of the mod's in the repeat fails" "$(KEPT=fail hd "hand keep" same)" "FAIL:1 PASS:1 all shown"
	t "handed: ... never shown is the rig's, by name" "$(hd "hand hand" same)" "PASS:2 RIG:2 NEVER SHOWN: x: its copy 0001A6A0 plays it;x: its copy 0001A6A1 plays it"
	t "handed: ... the repeat not begun: never shown" "$(NOGATHER=1 hd "hand keep" same)" "PASS:1 RIG:1 NEVER SHOWN: x: its copy 0001A6A0 plays it"
	for h in dead hurt down far; do t "handed: the two games apart after it fails: $h" "$(hd "hand keep" $h)" "FAIL:1 PASS:1 all shown"; done
	t "handed: ... a value not read is no same" "$(hd "hand keep" unread)" "FAIL:1 PASS:1 all shown"
	t "handed: outside of a leg it is the rig's at once" "$(BARE=1 hd hand same)" "PASS:1 RIG:1 "
	t "handed: a failed check on an NPC its game still runs is a FAIL" "$( (A_OUT=$d/hf; mkdir -p "$A_OUT"; a_init hf >/dev/null; dc() { echo "npcs=1 | 1 local=1 role=run"; }; npc_fail host 1 x y >/dev/null; res) )" "FAIL:1 "
	t "handed: the summary asks for them" "$(declare -f a_summary | grep -c handed_summary)" 1

	# the steps: none begins a leg of two players bare (the 07:04 gate's players, apart from one step's walk on)
	for s in knocks_ways stagger_ways step_pairs step_npcspells step_sit step_peace step_damage step_actions step_npccombat step_shots step_ride; do
		t "wired: $s begins every leg with leg" "$(declare -f $s | grep -E '^ +((sh_shielded|[A-Z_]+=[^ ]+) )*[a-z]+(_[a-z]+)*_(way|foe|state|fire|creature|npc|save|rejoin)([ ;]|$)' | grep -c .),$(declare -f $s | grep -c ' leg ')" "0,$(declare -f $s | grep -c ' leg ')"
		[ "$(declare -f $s | grep -c ' leg ')" -ge 2 ] || { echo "FAIL wired: $s has no leg"; bad=1; }
	done
	t "wired: the guard before each step clears menus, and asks for a stopped game" "$(grep -c 'clear_menus \$w "\$1" || return 1' "$RIG/smoke.sh"),$(grep -c 'stall_check "before \$s' "$RIG/smoke.sh"),$(grep -c 'stall_check "as the run ends' "$RIG/smoke.sh")" "1,1,1"
	t "wired: loadprobe and travel run right after the movement checks, by default" "$(grep -o 'move_host loadprobe travel ' <<<"$STEPS"),$(grep -c loadprobe <<<"$OPTIN_STEPS")" "move_host loadprobe travel ,0"

	mn() { ( said=$1; A_OUT=$d/mem$RANDOM; mkdir -p "$A_OUT"; powershell() { echo "private=5100 working=4000 commitLeft=20000 commitMax=60000 ramFree=9000 gpu=3000"; }; card_free() { echo 5000; }; vmssh() { echo "$said"; }; mem_note "trip 1" >/dev/null; cut -f2- "$A_OUT/memory.tsv" | tr '\t\n' ' |' ); }
	t "memory: a row for each game, what the VM says read, what is not read left empty" "$(mn 'private=6200 working=5000 commitLeft=300 commitMax=16000 ramFree=200 gpu=')" "host trip 1 5100 4000 20000 60000 9000 3000|vm trip 1 6200 5000 300 16000 200 |"
	t "memory: ... none" "$(mn 'ssh: no route')" "host trip 1 5100 4000 20000 60000 9000 3000|vm trip 1      |"

	# own_person: the runner runs none, takes the second person it tries, and one far off is brought
	op() { # op <takes from the n-th> <distance>
		OP_N=0; OP_AT=$1; OP_D=$2; OP_HAS=0; : > "$F/did"
		npc_rows() { :; }; shield_on() { :; }; shield_off() { :; }; foes_off() { :; }; pos_of() { echo "0 0 0"; }
		combat_foes() { [ "$OP_HAS" = 1 ] && echo "K2 R2 W2 human"; }
		combat_pick() { [ -n "$2" ] || { COMBAT_KEY=""; return 1; }; read -r COMBAT_KEY COMBAT_R COMBAT_W COMBAT_KIND <<<"$2"; }
		dm_take() { OP_N=$((OP_N + 1)); COMBAT_KEY=K$OP_N; COMBAT_W=W$OP_N; [ "$OP_N" -ge "$OP_AT" ] && OP_HAS=1; [ "$OP_HAS" = 1 ]; }
		_combat_one() { echo "at=($OP_D,0,0)"; }; combat_one() { field "$2" "$1"; }
		dc() { case "$2" in console*) echo "$2" >> "$F/did" ;; esac; echo ran; }
		own_person vm host x >/dev/null 2>&1
	}
	fake "" self 0
	t "own_person: the second one tried is taken over, out of the fight, brought when far" "$( (op 2 5383; echo "$OP_N"); did)" "2
console W2.stopcombat console R2.moveto player "
	t "own_person: one near is not moved" "$( (op 1 300); did)" "console W1.stopcombat "
	t "own_person: none taken: no more than READY_TAKES tried, the leg goes on" "$( (op 9 0; echo "$OP_N $?"))" "3 0"

	# stall_check: only a game that stays silent; the VM's dump asked before the FAIL is written, once
	eval "real_$(declare -f stall_dump)"
	st() { # st <answers after n reads>
		echo 0 > "$F/reads"; : > "$F/did"; ST_N=$1; STALL_SEEN=""
		dc() { local n; [ "$1" = vm ] || { echo "cell=1"; return; }; n=$(($(cat "$F/reads") + 1)); echo $n > "$F/reads"; [ $n -gt "$ST_N" ] && echo "cell=1" || echo "error: timed out waiting for the game's main thread (is the tick running?)"; }
		stall_dump() { echo dump >> "$F/did"; echo "dump written"; }
		stall_check "before x" >/dev/null; echo "rc=$? $(res)"; stall_check again >/dev/null
	}
	t "stall_check: a game that was loading is none" "$( (A_OUT=$d/s1; mkdir -p "$A_OUT"; a_init s >/dev/null; st 3); did)" "rc=0 "
	t "stall_check: one that stays silent FAILS, dumped once" "$( (A_OUT=$d/s2; mkdir -p "$A_OUT"; a_init s >/dev/null; st 100000); did)" "rc=1 FAIL:1 
dump "
	t "stall_dump: a missing script is said" "$( (STALL_DUMP=$d/none; real_stall_dump) | cut -c1-8)" "NO DUMP:"
	[ $bad = 0 ] && echo "ready selftest: all ok" || echo "ready selftest: FAILED"
	exit $bad
fi
