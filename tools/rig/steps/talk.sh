#!/bin/bash
# steps/talk.sh: the rig step `talk` (protocol 15, docs/DESIGN.md "Conversations"), sourced by steps.sh. One player talks
# with an NPC; the other, near, sees each line in its subtitle area (or as a notice) and hears the NPC's recording from the
# NPC; one player at a time talks with an NPC, and a friend's own talk with one someone else talks with is ended. Not run
# in a game yet.
#
#   step_talk                                  the step (in the default run, after drops, before final)
#   bash tools/rig/steps/talk.sh selftest      the step's reading and its checks with both games faked (CI runs it)
#
# What it does (the replies are the plugin's dev commands `talk` (one line: our talk and the counts; lastSaid=,
# lastPicked=, lastHeard= and lastHeardTalker= are hashes of a line's text, so the two games can be compared without the
# words: an NPC's lines are said=/lastSaid= on the talker and heard=/lastHeard= on the watcher, the talker's own topics
# playerLines=/lastPicked= and heardTalker=/lastHeardTalker=, never mixed), `talk pick` (the NPC near our player who can
# talk, lowest form ID first: both games pick the same) and `talk subs`):
#   1. Both players are put in TALK_CELL with coc (console placement, said), near each other, and both pick the same NPC.
#   2. Each way (the VM talks with the host watching, then the host with the VM watching): the talker stands up if it
#      sneaks (left stick; the engine's own sneak flag, where's flags= bit 0: a sneaking player's activation of a person
#      opens their pockets, never a talk, TESNPC::Activate +3C05C0 via IsSneaking +3CCAA0, and the pickpocket step before
#      may leave it sneaking), walks up to the NPC (walkto, real movement), puts its crosshair on it (`lookat <npc> aim`,
#      the right stick, as damage.sh: judged by the camera, off= and pitchOff= within
#      TALK_AIM_OFF, or on= the NPC) and presses a (Activate; a menu that does not open is RIG, and the dev `use` stands
#      in).
#      Its Dialogue Menu is open with that NPC, and it says the talk to the session (talks= up). The NPC greets: the
#      talker sends the line (said= up); within TALK_WAIT the watcher hears it (heard= up, lastHeard= the talker's
#      lastSaid=, lastFrom= the talker), shows it (subtitled= or noticed= up) and, where the game has sound (the host:
#      the VM runs with it off, a WARN), plays its recording (voiced= up; missing= or unplayed= up is a FAIL). The talker
#      picks a topic (a; again with the highlight moved, up then down: talk_pick): its own line goes (playerLines= up) and the watcher hears it (heardTalker= up,
#      lastHeardTalker= the talker's lastPicked=) and shows it; then the NPC's answer, heard, shown and played as the
#      greeting (an answer with no words is a WARN). The talker leaves (b, until no menu is open): its talk is over
#      (current= and lingering= 0 once its goodbye is said).
#   3. One at a time: the host talks with the NPC again; the NPC's last line of the host's talk before, still its
#      subtitle, is held back (primed= up) and the first line sent is a new one (each a WARN when not: the engine may
#      clear it, or greet with the same words). The VM uses the same NPC (`use`, the dev activation): the VM's talk is
#      ended (busyClosed= up, its menu shut; busyRefused= up in its place is a FAIL that names isGreetingPlayer) and none
#      of its lines reach the host. The host leaves.
#   4. Lines said near a player (protocol 40; `lines`, sent= and heard=): every line an NPC one game runs said near its
#      player while the step ran (a hello as a player walked by, the inn's chatter) reaches the other game: a game whose
#      sent= rose has the other's heard= rise within TALK_WAIT (else a FAIL). Nothing sent by either is a WARN: no NPC
#      chose to speak, not a fault.
#   5. Both are put back in the harness's cell (coc).

TALK_CELL=${TALK_CELL:-RiverwoodSleepingGiantInn}  # an interior with people to talk with, near the coc marker
TALK_WAIT=${TALK_WAIT:-15}                         # s: a greeting, a line's way to the other game, a topic's answer
TALK_NEAR=${TALK_NEAR:-110}                        # units: the walk up to the NPC ends this near
TALK_TRIES=${TALK_TRIES:-3}                        # walk-ups to an NPC that has walked off (its furniture) before the a
TALK_WALK=${TALK_WALK:-35}                         # s at most: the walk up (f14: the NPC 900 u off, on its way to a chair; 20 s at 0.3 ended 525 u short)
TALK_WALK_SPEED=${TALK_WALK_SPEED:-0.6}            # the walk up's speed
TALK_AIM_WAIT=${TALK_AIM_WAIT:-10}                 # s at most: for the right stick to bring the camera onto the NPC
TALK_AIM_OFF=${TALK_AIM_OFF:-8}                     # degrees: the camera on the NPC's chest, either way, within this (as damage.sh)
TALK_PICK_WAIT=${TALK_PICK_WAIT:-3}                 # s: for a press in the menu to send a topic, before the next try
TALK_READY_WAIT=${TALK_READY_WAIT:-20}               # s at most: for the Dialogue Menu to show its list and take a press (the NPC's line done)

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# talk_ref <talk pick reply>: the NPC it names (empty: none)
talk_ref() { local r; r=$(field ref "$1"); [[ $r =~ ^[0-9A-F]{8}$ ]] && [ "$r" != 00000000 ] && echo "$r"; }
# talk_shown <talk reply>: what it showed of friends' lines (subtitled + noticed)
talk_shown() { local s n; s=$(field subtitled "$1"); n=$(field noticed "$1"); is_num "$s" && is_num "$n" && echo $((s + n)); }
# talk_menu_with <talk reply> <npc>: its Dialogue Menu is open with that NPC
talk_menu_with() { [ "$(field menu "$1")" = 1 ] && [ "$(field partner "$1")" = "$2" ]; }
# talk_on <lookat reply> <npc>: the crosshair is on that NPC
talk_on() { [ "$(field on "$1")" = "$2" ]; }
# talk_over <talk reply>: no talk of ours, none lingering, no menu
talk_over() { [ "$(field menu "$1")" = 0 ] && [ "$(field current "$1")" = 00000000 ] && [ "$(field lingering "$1")" = 00000000 ]; }

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

talk_n() { field "$2" "$(dc "$1" talk)"; }
# talk_held <who> <line hash>: that game's log says, of the friend's line with that hash, that it was held back because
# its own copy of the speaker says that same line itself (the line said; nothing and 1 otherwise), with selfSaid= above 0
talk_held() {
	local who=$1 h=$2 pat line
	is_num "$(talk_n "$who" selfSaid)" && [ "$(talk_n "$who" selfSaid)" -gt 0 ] || return 1
	[ -n "$h" ] && [ "$h" != 00000000 ] || return 1
	pat="line $h of [0-9A-F]* .*heard: not shown: our copy of its speaker says this same line itself"
	if [ "$who" = host ]; then line=$(tail -n 400 "$HOST_SKSE/SkyrimCoop.log" 2>/dev/null | grep -a "$pat" | tail -1)
	else line=$(vmssh "Get-Content '$VM_SKSE/SkyrimCoop.log' -Tail 400 | Select-String -Pattern 'line $h of .*heard: not shown: our copy of its speaker says this same line itself' | Select-Object -Last 1 | ForEach-Object { \$_.Line }"); fi
	[ -n "$line" ] || return 1
	echo "${line:0:200}"
}
talk_ge() { local v; v=$(talk_n "$1" "$2"); is_num "$v" && [ "$v" -ge "$3" ]; }
talk_shown_ge() { local v; v=$(talk_shown "$(dc "$1" talk)"); is_num "$v" && [ "$v" -ge "$2" ]; }
talk_open_with() { talk_menu_with "$(dc "$1" talk)" "$2"; }
talk_done() { talk_over "$(dc "$1" talk)"; }
# talk_heard_same <talker> <watcher>: the NPC's line the watcher showed last is the one the talker sent last
talk_heard_same() { [ "$(talk_n "$2" lastHeard)" = "$(talk_n "$1" lastSaid)" ] && [ "$(talk_n "$2" lastFrom)" = "$(talk_n "$1" us)" ]; }
# talk_topic_same <talker> <watcher>: the talker's own line the watcher showed last is the topic the talker picked last
# (hashes of their own: an NPC's answer never stands in for it)
talk_topic_same() { local p; p=$(talk_n "$1" lastPicked); [ -n "$p" ] && [ "$p" != 00000000 ] && [ "$(talk_n "$2" lastHeardTalker)" = "$p" ]; }

# talk_aim_ok <lookat reply> <npc>: the crosshair is on the NPC, or the camera is on its chest both ways (off= and
# pitchOff= within TALK_AIM_OFF: the game's crosshair pick, on=, read none in every rig reading so far, stand-ins too)
talk_aim_ok() {
	local o p; talk_on "$1" "$2" && return 0
	o=$(field off "$1"); p=$(field pitchOff "$1")
	is_num "$o" && is_num "$p" && _cmp "${o#-}" "<=" "$TALK_AIM_OFF" && _cmp "${p#-}" "<=" "$TALK_AIM_OFF"
}
talk_aimed() { talk_aim_ok "$(dc "$1" lookat)" "$2"; }
# talk_why <who>: what may have kept the menu shut (its sneak, its menus, the talk) for a rig fault's reason
talk_why() { echo "$(stand_why "$1")$(dc "$1" talk | cut -c1-160)"; }

# talk_sound: each game's sound, as the plugin reads it (audio=1 on, 0 off): a talk's line may not end in a game without
talk_sound() { local w; for w in host vm; do echo -n "$w audio=$(talk_n "$w" audio) "; done; }

# talk_open <who> <npc>: that game's player stands (the step before may leave it sneaking: a sneak's activation of a
# person opens their pockets, +3C05C0), walks up to the NPC (real movement), puts its crosshair on it (`lookat <npc> aim`,
# the right stick) and presses a; its Dialogue Menu is open with it. A menu that does not open is RIG (the input), and
# the dev `use` stands in. 1 when no menu opens at all.
# talk_dist <who> <npc>: how far its player stands from the NPC (pickinfo player=), for walk_up
talk_dist() { field player "$(dc "$1" "pickinfo $2")"; }

talk_open() {
	local who=$1 npc=$2 r rc=0 aim
	echo "     sound: $(talk_sound)"
	dc "$who" "lookat stop" >/dev/null
	stand_up "$who" || rig_fault input "$who: stands up before it talks (a sneak's activation opens pockets)" "the left stick press did not take: $(stand_why "$who")"
	# f16: the pad's straight walk stuck on what stood between (544-713 u off, 12 s): walk_up steps round it and walks
	# again, as a player does. A walk short of the NPC still goes on to the aim and the a (rc 1, not 2).
	walk_up "$who" "$npc" "$TALK_NEAR" talk_dist "$TALK_WALK" 3 || rc=1
	PATH_END=$WALK_END
	if [ "$rc" != 2 ]; then
		# f13b: after a pathto (the AI-driven walk) the crosshair stayed on nothing (on=none) though the camera was on the
		# NPC, and the a opened nothing; in f12 the pad's walkto ended every walk-up and the a opened the menu each time. So
		# a walk-up ends with the pad's walk (at once when the pathto brought it near).
		if [ "$PATH_HOW" = pathto ]; then
			if [[ $(dc "$who" "walkto $npc 0.3 $TALK_NEAR 10") == walking* ]]; then path_wait "$who" walkto 10; fi
		fi
		# f16: the NPC walked off to its furniture while the player stood and aimed (pickinfo player=561 at the press):
		# a player walks after it again, so the walk-up is tried again while the NPC is past reach, TALK_TRIES times.
		local try far
		for ((try = 1; try <= TALK_TRIES; try++)); do
			far=$(field player "$(dc "$who" "pickinfo $npc")")
			if is_num "$far" && awk -v d="$far" -v n="$TALK_NEAR" 'BEGIN { exit !(d > n + 60) }'; then
				walk_up "$who" "$npc" "$TALK_NEAR" talk_dist 15 2 || true
			fi
			still "$who"; sleep 1
			dc "$who" "lookat $npc aim" >/dev/null
			wait_until "$TALK_AIM_WAIT" talk_aimed "$who" "$npc"  # the stick keeps it there until the press
			aim=$(dc "$who" lookat); dc "$who" "lookat stop" >/dev/null
			r=$(dc "$who" 'pad button a')
			if [[ $r == button* ]] && wait_until 5 talk_open_with "$who" "$npc"; then
				pass "$who: walked up to $npc and talks with it (a${try:+, try $try})" "$(dc "$who" talk | cut -c1-120)"; return 0
			fi
			far=$(field player "$(dc "$who" "pickinfo $npc")")
			is_num "$far" && awk -v d="$far" -v n="$TALK_NEAR" 'BEGIN { exit !(d > n + 60) }' || break  # near and still nothing: no walk helps
		done
		# pickinfo: why the crosshair pick passed it by (its sit state and furniture as +40B1E0 reads them, its 3D, the
		# pick's own targets and hit point).
		rig_fault input "$who: walked up to $npc and talks with it (a)" "the pad replied '$r'; aim: $aim; pick: $(dc "$who" "pickinfo $npc"); $(talk_why "$who")"
		talk_leave "$who" quiet
	else
		rig_fault input "$who: walks up to $npc" "$PATH_END"
	fi
	stand_up "$who" || true
	r=$(dc "$who" "use $npc")
	if [ "$r" = used ] && wait_until 5 talk_open_with "$who" "$npc"; then
		pass "$who: talks with $npc (the dev use stands in)" "$(dc "$who" talk | cut -c1-120)"; return 0
	fi
	# The activation went in (the game's own TESNPC::Activate, +3C05C0, took it: 'used') from a talker standing up, and
	# no talk opened: the game turned the talk down (the NPC's state, or a copy of an NPC the other game runs), which
	# is the mod's or the game's to answer, not the rig's: a FAIL that says who runs the NPC, and the run goes on. A
	# talker still sneaking (its activation opens pockets) or a 'use' that did not go in is the rig's (RIGFAULT).
	if [ "$r" = used ] && ! sneaks "$(dc "$who" where)"; then
		fail "$who: talks with $npc" "'use' replied 'used' and no talk opened: the game turned it down; npc: $(dc "$who" "npcs $npc" | cut -c1-160); $(talk_why "$who")"; return 1
	fi
	rig_unhealed input "$who: talks with $npc" "'use' replied '$r'; $(talk_why "$who")"; return 1
}

# talk_ready <travel topics reply>: the Dialogue Menu shows its list and takes a press (shown=1 progress=1, from the
# menu's movie: TravelTogether's MenuState). An a while the NPC's line plays only skips the line (SkipText, SE 1.7.104
# +92AB30) and picks nothing; with progress off it does nothing. A plugin that does not say (no shown=, or ?) is taken as
# ready, as travel.sh's tv_ready.
talk_ready() {
	local s p; s=$(field shown "$1"); p=$(field progress "$1")
	{ [ "$s" = 1 ] || [ -z "$s" ] || [ "$s" = "?" ]; } && { [ "$p" = 1 ] || [ -z "$p" ] || [ "$p" = "?" ]; }
}
talk_menu_ready() { talk_ready "$(dc "$1" 'travel topics')"; }

# talk_pick <who> <playerLines before>: its player picks a topic: a (Accept) until a topic is sent (playerLines= up),
# at most three presses TALK_PICK_WAIT apart; the second and third move the menu's highlight first (up, then down: a
# press while no topic is highlighted, the menu last used by the mouse, accepts nothing, and one while the NPC still
# speaks may skip its line). Each press waits for the menu to take one (talk_menu_ready, up to TALK_READY_WAIT): an a
# while the NPC's line plays only skips it (talk_ready). 0 once sent.
talk_pick() {
	local who=$1 p0=$2 move
	for move in "" up down; do
		wait_until "$TALK_READY_WAIT" talk_menu_ready "$who" || true
		[ -n "$move" ] && { dc "$who" "pad button $move" >/dev/null; sleep 0.5; }
		dc "$who" 'pad button a' >/dev/null
		wait_until "$TALK_PICK_WAIT" talk_ge "$who" playerLines $((p0 + 1)) && return 0
	done
	return 1
}

# talk_leave <who> [quiet]: that game's player leaves the conversation (b, until no menu is open and its talk is over)
talk_leave() {
	local who=$1 i
	for ((i = 0; i < 5; i++)); do
		talk_done "$who" && in_world "$who" && break
		dc "$who" 'pad button b' >/dev/null; sleep 1
	done
	[ "${2:-}" = quiet ] && return 0
	if wait_until 5 talk_done "$who"; then pass "$who: left the conversation (b); its talk is over once its goodbye is said" "$(dc "$who" talk | cut -c1-120)"
	else fail "$who: left the conversation (b); its talk is over once its goodbye is said" "$(dc "$who" talk | cut -c1-200)"; fi
}

# talk_heard <talker> <watcher> <what> <npc|topic> <heard before> <shown before> [voiced before]: the watcher hears and
# shows the talker's line, an NPC's (heard=, lastHeard= against the talker's lastSaid=) or the talker's own topic
# (heardTalker=, lastHeardTalker= against the talker's lastPicked=: an NPC's answer never counts for it); with voiced
# before, its recording plays where the watcher's game has sound. 1 when it is not heard or not shown.
talk_heard() {
	local t=$1 w=$2 what=$3 kind=$4 h0=$5 s0=$6 v0=${7:-} m0 u0 n=heard same=talk_heard_same last=lastHeard ok=0
	if [ "$kind" = topic ]; then n=heardTalker; same=talk_topic_same; last=lastHeardTalker; fi
	if wait_until "$TALK_WAIT" talk_ge "$w" $n $((h0 + 1)); then pass "$w: hears $t's $what" "$n=$(talk_n "$w" $n)"
	else fail "$w: hears $t's $what" "$w: $(dc "$w" talk | cut -c1-200) | $t: $(dc "$t" talk | cut -c1-200)"; return 1; fi
	# The watcher's own NPC saying that same line itself now: the mod holds the shared one back (no double voice), and its
	# own NPC's line is the one shown and heard there. Taken as shown and played only when that is so: the watcher's log
	# says it of the talker's line (Conversations.cpp: only when its NPC is talking, SaysItself, with that same subtitle,
	# SelfSaysSame) and its selfSaid= count is up
	local held="" said
	said=$(talk_n "$t" lastSaid)
	if [ "$kind" = npc ] && ! $same "$t" "$w" && held=$(talk_held "$w" "$said"); then
		pass "$w: the line it heard is the one $t said ($what): its own NPC says that same line itself (held back, no double voice)" "$held; selfSaid=$(talk_n "$w" selfSaid)"
		pass "$w: shows $t's $what (subtitle area or notice): its own NPC's subtitle of that line" "selfSaid=$(talk_n "$w" selfSaid)"
		[ -z "$v0" ] || pass "$w: plays $t's $what from the NPC: its own NPC voices that line" "selfSaid=$(talk_n "$w" selfSaid)"
		return 0
	fi
	if wait_until 5 $same "$t" "$w"; then pass "$w: the line it heard is the one $t said ($what)" "$last=$(talk_n "$w" $last)"
	else fail "$w: the line it heard is the one $t said ($what)" "$w $last=$(talk_n "$w" $last) lastFrom=$(talk_n "$w" lastFrom); $t lastSaid=$(talk_n "$t" lastSaid) lastPicked=$(talk_n "$t" lastPicked) us=$(talk_n "$t" us)"; fi
	if wait_until 5 talk_shown_ge "$w" $((s0 + 1)); then pass "$w: shows $t's $what (subtitle area or notice)" "subtitled=$(talk_n "$w" subtitled) noticed=$(talk_n "$w" noticed) dropped=$(talk_n "$w" dropped)"
	else fail "$w: shows $t's $what (subtitle area or notice)" "$(dc "$w" talk | cut -c1-900); $(dc "$w" 'talk subs')"; ok=1; fi
	[ -n "$v0" ] || return $ok
	if [ "$(talk_n "$w" audio)" != 1 ]; then
		warn "$w: plays $t's $what from the NPC" "its game's sound is off (preflight says so too): not checked here"; return $ok
	fi
	m0=$(talk_n "$w" missing); u0=$(talk_n "$w" unplayed)
	if wait_until 5 talk_ge "$w" voiced $((v0 + 1)); then pass "$w: plays $t's $what from the NPC" "voiced=$(talk_n "$w" voiced)"
	else fail "$w: plays $t's $what from the NPC" "voiced=$(talk_n "$w" voiced) missing=$m0 unplayed=$u0 (a line with no recording here, or one the audio manager would not play)"; fi
	return $ok
}

# TALK_GREETS: the greetings an NPC may say, <npc>:<info>:<hash of its English text (FNV-1a 32, as lastSaid=)>. 00013485 is
# the innkeeper the round talks with.
TALK_GREETS=${TALK_GREETS:-"00013485:0004544B:A94B089C 00013485:0004544C:1A6F9DB6 00013485:0004544D:95C4F26C"}
# talk_said <who> <npc>: the NPC's lines that game said to the session since the mark, "hash info" each
talk_said() { log_since_mark "$1" "Talk: $2's line [0-9A-F]+ said" | sed -n 's/.*line \([0-9A-F]*\) said (seq [0-9]*, info \([0-9A-F]*\)).*/\1 \2/p'; }
# talk_true <talker> <npc> <greeting|answer> <lines before>: the lines that game said since then are the ones the NPC said
# in this talk, by the plugin's log: each names its info (0: words left from before), a greeting is one line and one of
# the NPC's own with that info's words, and an answer has not the greeting's words. said= up and both games agreeing on a
# line show only that they agree: an old line passed both.
talk_true() {
	local who=$1 npc=$2 what=$3 n0=$4 label new n
	label="$who: the line it sent as $npc's $what is the one the NPC said"
	new=$(talk_said "$who" "$npc" | tail -n +$((n0 + 1))); n=$(grep -c . <<<"$new")
	if [ "$n" = 0 ]; then fail "$label" "said= went up, but its log has no such line since the talk opened"
	elif grep -q ' 00000000$' <<<"$new"; then fail "$label" "a line with no info, words left from before: $(paste -sd, <<<"$new")"
	elif [ "$what" = greeting ]; then
		TALK_GREETED=${new%% *}
		if [ "$n" != 1 ]; then fail "$label" "$n lines before a topic was picked: $(paste -sd, <<<"$new")"
		elif [[ " $TALK_GREETS " == *" $npc:${new#* }:${new%% *} "* ]]; then pass "$label" "line ${new%% *} of info ${new#* }"
		elif [[ " $TALK_GREETS" == *" $npc:"* ]]; then fail "$label" "line ${new%% *} is not the words of info ${new#* } (TALK_GREETS)"
		else warn "$label" "$npc's greetings are not in TALK_GREETS: line ${new%% *} of info ${new#* } not checked"; fi
	elif [ -n "$TALK_GREETED" ] && grep -q "^$TALK_GREETED " <<<"$new"; then fail "$label" "the greeting's words again: $(paste -sd, <<<"$new")"
	else pass "$label" "$(paste -sd, <<<"$new")"; fi
}
TALK_GREETED=""

# talk_way <talker> <npc>: the talker talks with the NPC, the other watches: the greeting, the first topic and its answer
# heard, shown and played (each kind on counters of its own); the talker leaves
talk_way() {
	local t=$1 npc=$2 w s0 p0 k0 h0 ht0 sh0 v0 tu0 tb0 topicShown=0 l0
	w=$(other "$t"); TALK_GREETED=""; l0=$(talk_said "$t" "$npc" | grep -c .)
	s0=$(talk_n "$t" said); p0=$(talk_n "$t" playerLines); k0=$(talk_n "$t" talks)
	h0=$(talk_n "$w" heard); sh0=$(talk_shown "$(dc "$w" talk)"); v0=$(talk_n "$w" voiced)
	is_num "$s0" && is_num "$h0" && is_num "$sh0" || { rig_broken game "both: read their talk" "$t: $(dc "$t" talk | cut -c1-120) | $w: $(dc "$w" talk | cut -c1-120)"; return; }
	talk_open "$t" "$npc" || return
	if wait_until 5 talk_ge "$t" talks $((k0 + 1)); then pass "$t: tells the session it talks with $npc" "talks=$(talk_n "$t" talks)"
	else fail "$t: tells the session it talks with $npc" "$(dc "$t" talk | cut -c1-200)"; fi
	if wait_until "$TALK_WAIT" talk_ge "$t" said $((s0 + 1)); then pass "$t: sends $npc's greeting" "said=$(talk_n "$t" said)"
		talk_heard "$t" "$w" "NPC's greeting" npc "$h0" "$sh0" "$v0"
		talk_true "$t" "$npc" greeting "$l0"
	else fail "$t: sends $npc's greeting" "$(dc "$t" talk | cut -c1-200)"; fi

	# The topic and its answer: the baselines before the pick (the answer may arrive before the topic's checks end).
	s0=$(talk_n "$t" said); h0=$(talk_n "$w" heard); ht0=$(talk_n "$w" heardTalker); sh0=$(talk_shown "$(dc "$w" talk)"); v0=$(talk_n "$w" voiced)
	l0=$(talk_said "$t" "$npc" | grep -c .)
	tu0=$(talk_n "$t" topicUnlisted); tb0=$(talk_n "$t" topicBusy)
	if talk_pick "$t" "$p0"; then pass "$t: sends the topic its player picked (a)" "playerLines=$(talk_n "$t" playerLines) lastPicked=$(talk_n "$t" lastPicked)"
		talk_heard "$t" "$w" "topic" topic "$ht0" "$sh0" && topicShown=1
	elif ! talk_ge "$t" topicUnlisted $((tu0 + 1)) && ! talk_ge "$t" topicBusy $((tb0 + 30)); then rig_fault input "$t: sends the topic its player picked (a)" "$(dc "$t" talk | cut -c1-200)"
	else fail "$t: sends the topic its player picked (a)" "the topic was not read: topicUnlisted=$(talk_n "$t" topicUnlisted) topicBusy=$(talk_n "$t" topicBusy) (the menu's lastSelectedDialogue or its lock are not as the plugin reads them)"; fi
	if wait_until "$TALK_WAIT" talk_ge "$t" said $((s0 + 1)); then pass "$t: sends $npc's answer" "said=$(talk_n "$t" said)"
		talk_heard "$t" "$w" "NPC's answer" npc "$h0" $((sh0 + topicShown)) "$v0"
		talk_true "$t" "$npc" answer "$l0"
	else warn "$t: sends $npc's answer" "no new line after the topic (one that opens a menu, or an answer with no words): $(dc "$t" talk | cut -c1-160)"; fi
	talk_leave "$t"
}

# talk_fresh <who> <last line before> <primed before> <said before>: a talk with an NPC whose last line (of a talk before)
# is still its subtitle: that line is held back (primed= up) and the talk's first line sent is a new one. A WARN, not a
# FAIL, when the engine had cleared the subtitle (nothing to hold back), or the greeting has that line's very words.
talk_fresh() {
	local who=$1 l0=$2 q0=$3 s0=$4
	if wait_until 5 talk_ge "$who" primed $((q0 + 1)); then pass "$who: the line left up from its talk before is held back at the start (primed)" "primed=$(talk_n "$who" primed)"
	else warn "$who: the line left up from its talk before is held back at the start (primed)" "no subtitle was up when the talk began (the engine cleared it): nothing to hold back"; fi
	wait_until "$TALK_WAIT" talk_ge "$who" said $((s0 + 1)) || return 0  # no greeting: each way checks that
	if [ "$(talk_n "$who" lastSaid)" != "$l0" ]; then pass "$who: the talk's first line is a new one, not the one left up" "lastSaid=$(talk_n "$who" lastSaid) before=$l0"
	else warn "$who: the talk's first line is a new one, not the one left up" "it has the words of the last line of the talk before (a stale subtitle sent, or a greeting with the same words): lastSaid=$l0"; fi
}

# talk_busy_why: the VM's talk fields that say why its talk was not ended (the whole line is cut short)
talk_busy_why() { dc vm talk | tr ' ' '\n' | grep -E '^(menu|partner|current|granted|busy|holder|started|talks|busyRefused|busyClosed|noSpeakerMenu|noSpeakerShut)=' | tr '\n' ' '; }

# talk_busy <npc>: the host talks with the NPC again (its last line from before held back), the VM uses it: the VM's
# talk is ended (busyClosed up, its menu shut) and none of its lines reach the host
talk_busy() {
	local npc=$1 b0 r0 h0 ht0 l0 q0 s0 r
	l0=$(talk_n host lastSaid); q0=$(talk_n host primed); s0=$(talk_n host said)
	talk_open host "$npc" || return
	wait_until 5 talk_ge host granted 1 || fail "host: the session says the talk with $npc is its own" "$(dc host talk | cut -c1-200)"
	if [ -n "$l0" ] && [ "$l0" != 00000000 ] && is_num "$q0"; then talk_fresh host "$l0" "$q0" "$s0"; fi
	b0=$(talk_n vm busyClosed); r0=$(talk_n vm busyRefused); h0=$(talk_n host heard); ht0=$(talk_n host heardTalker)
	stand_up vm || true  # its use while sneaking would open pockets
	r=$(dc vm "use $npc")
	[ "$r" = used ] || { rig_unhealed input "vm: uses $npc while the host talks with it" "'use' replied '$r'"; talk_leave host; return; }
	if wait_until 10 talk_ge vm busyClosed $((b0 + 1)); then pass "vm: its talk with $npc is ended: the host talks with it" "busyClosed=$(talk_n vm busyClosed)"
	elif talk_ge vm busyRefused $((r0 + 1)); then
		fail "vm: its talk with $npc is ended: the host talks with it" "taken for the NPC's own greeting (busyRefused=$(talk_n vm busyRefused)): the game said the NPC greeted in a talk its player began (isGreetingPlayer is not for forcegreets only)"
	else fail "vm: its talk with $npc is ended: the host talks with it" "$(talk_busy_why)"; fi
	if wait_until 5 talk_done vm; then pass "vm: its Dialogue Menu is shut" "$(dc vm talk | cut -c1-120)"
	else fail "vm: its Dialogue Menu is shut" "$(talk_busy_why)"; talk_leave vm quiet; fi
	expect_eq "host: heard no NPC's line of the VM's talk with $npc" "$(talk_n host heard)" "$h0"
	expect_eq "host: heard no topic of the VM's talk with $npc" "$(talk_n host heardTalker)" "$ht0"
	talk_leave host
}

# Lines said near a player (protocol 40): `lines` sent= and heard=.
near_ge() { local v; v=$(field "$2" "$(dc "$1" lines)"); is_num "$v" && [ "$v" -ge "$3" ]; }
near_why() { dc "$1" lines | tr ' ' '\n' | grep -E '^(begun|sent|repeat|budget|ourTalk|copy|notRun|unshared|far|creature|heard|played|subtitled|listed|dropped|missing|unplayed|silent|voiceOnly|noSpeaker|farHere|saysItself|ourTalkHere|repeats|tooMany)=' | tr '\n' ' '; }

# talk_near <host's lines before> <vm's lines before>: each game that sent a line said near its player since has the other
# hear one (heard= up) within TALK_WAIT; neither sending any is a WARN (no NPC chose to speak).
talk_near() {
	local w o before theirs s0 s1 h0 any=0
	for w in host vm; do
		o=$(other "$w")
		if [ "$w" = host ]; then before=$1; theirs=$2; else before=$2; theirs=$1; fi
		s0=$(field sent "$before"); s1=$(field sent "$(dc "$w" lines)"); h0=$(field heard "$theirs")
		if ! is_num "$s0" || ! is_num "$s1" || ! is_num "$h0"; then
			fail "$w: says its lines said near (dev lines)" "before '$(cut -c1-80 <<<"$before")', now '$(dc "$w" lines | cut -c1-80)'"; continue
		fi
		[ "$s1" -gt "$s0" ] || continue
		any=1
		if wait_until "$TALK_WAIT" near_ge "$o" heard $((h0 + 1)); then
			pass "$o: hears lines said near $w by NPCs $w runs" "sent=$((s1 - s0)) heard=$(( $(field heard "$(dc "$o" lines)") - h0 ))"
		else
			fail "$o: hears lines said near $w by NPCs $w runs" "$w sent $((s1 - s0)); $o: $(near_why "$o")"
		fi
	done
	[ $any = 1 ] || warn "both: an NPC either game runs says a line near its player (a hello, chatter)" "none sent: host $(near_why host); vm $(near_why vm)"
}

step_talk() {
	local npc w near0h near0v
	section "talk: one player talks with an NPC, the other sees and hears it"
	doors_coc "$TALK_CELL" || return
	sleep 3
	near0h=$(dc host lines); near0v=$(dc vm lines)
	npc=$(talk_ref "$(dc host 'talk pick')")
	if [ -z "$npc" ] || [ "$npc" != "$(talk_ref "$(dc vm 'talk pick')")" ]; then
		rig_setup state "both: pick the same NPC to talk with" "host '$(dc host 'talk pick')', vm '$(dc vm 'talk pick')'"; return
	fi
	pass "both: pick the same NPC to talk with" "$npc"
	for w in host vm; do echo "     $w: $(dc $w 'talk subs')"; done

	section "talk: the VM talks with $npc, the host watches"
	talk_way vm "$npc"

	section "talk: the host talks with $npc, the VM watches"
	talk_way host "$npc"

	section "talk: one player at a time talks with $npc"
	talk_busy "$npc"

	for w in host vm; do echo "     $w: $(dc $w talk | tr ' ' '\n' | grep -E '^(dropped|missing|unplayed|silent|far|noSpeaker|repeats|tooMany|cutLong|cutCrowded|cutEnded|offmain|events|eventsDropped)=' | tr '\n' ' ')"; done

	section "talk: lines said near each player by NPCs its game runs"
	talk_near "$near0h" "$near0v"
	for w in host vm; do echo "     $w: $(near_why $w)"; done

	section "talk: both back in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL"
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init talktest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	TALK_WAIT=2

	S='installed=1 us=2 menu=1 partner=0001A6A4 current=0001A6A4 lingering=00000000 granted=1 busy=0 holder=0 started=1 said=3 playerLines=1 ends=1 talks=2 lastSaid=9E1C2A44 heard=4 subtitled=2 noticed=1 dropped=0 voiced=2 missing=0 unplayed=0 silent=0 far=0 noSpeaker=0 repeats=0 tooMany=0 busyRefused=0 busyClosed=0 sounds=1 cutLong=0 cutCrowded=0 cutEnded=0 subUp=1 subsOff=0 lastHeard=00000000 lastFrom=0 audio=1 offmain=0 events=6 eventsDropped=0 lastPicked=00000000 heardTalker=0 lastHeardTalker=00000000 primed=0 endsOther=0 topicUnlisted=0 topicBusy=0'
	t "ref: from a pick" "$(talk_ref 'ref=0001A6A4 dist=212 of=3')" 0001A6A4
	t "ref: none from an error" "$(talk_ref 'error: 0 NPCs to talk with near, none at 0')" ""
	t "ref: none for 0" "$(talk_ref 'ref=00000000')" ""
	t "shown: subtitled and noticed" "$(talk_shown "$S")" 3
	t "shown: nothing for an unreadable reply" "$(talk_shown 'error: x')" ""
	t "menu with: open with that NPC" "$(talk_menu_with "$S" 0001A6A4 && echo yes)" yes
	t "menu with: not another" "$(talk_menu_with "$S" 0001A6A5 || echo no)" no
	t "over: not while talking" "$(talk_over "$S" || echo no)" no
	t "over: no menu, nothing current or lingering" "$(talk_over "${S/menu=1/menu=0}" && echo no || echo still)" still
	O=$(sed -e 's/menu=1/menu=0/; s/current=0001A6A4/current=00000000/' <<<"$S")
	t "over: ... once current is 0 too" "$(talk_over "$O" && echo yes)" yes
	t "over: a goodbye still lingering is not over" "$(talk_over "${O/lingering=00000000/lingering=0001A6A4}" || echo no)" no

	# Both games faked: each one's talk (a file of key=value), the NPC both pick, and a session that passes the talker's
	# lines to the other (SHARE=1, the mod at work; 0 a mod that passes none) and plays them where there is sound (VOICE=1;
	# 0 a recording that is not found). OPENS=1: the pad's a opens the menu after the walk; 0: only the dev use does.
	# BUSY=1: the VM's use of an NPC the host talks with ends the VM's talk; 2: the VM takes it for the NPC's own greeting
	# (busyRefused, its menu left open). As the plugin counts them: an NPC's line is said=/lastSaid= on the talker and
	# heard=/lastHeard= on the other; the talker's own topic is playerLines=/lastPicked= and heardTalker=/lastHeardTalker=.
	# TOPIC=0: the topic is sent and never reaches the other. ANSWER=0: the topic's answer has no words (no line).
	# STALE=1: a talk's start sends the NPC's last line of the talk before again (the bug primed= is for). UNREAD=1: the
	# topic picked is not read (topicUnlisted=: no topic info in the engine's copy), so never sent.
	# SNEAK=1: both players sneak at the start (a sneak's a and use open pockets, never a talk); STICK=0: the left stick
	# press does not take. AIM=0: the right stick never brings the crosshair onto the NPC (only the dev use opens the menu).
	fake() {
		FK=$d/fake; rm -rf "$FK"; mkdir -p "$FK"; SHARE=$1; VOICE=${2:-1}; OPENS=${3:-1}; BUSY=${4:-1}; TOPIC=${5:-1}; ANSWER=${6:-1}; STALE=${7:-0}; UNREAD=${8:-0}; SNEAK=${9:-0}; STICK=${10:-1}; AIM=${11:-1}; USE=${12:-1}; PICKS=${13:-0}
		for w in host vm; do
			sed -e "s/us=2/us=$([ $w = host ] && echo 1 || echo 2)/; s/menu=1/menu=0/; s/partner=0001A6A4/partner=00000000/; s/current=0001A6A4/current=00000000/" \
				-e 's/said=3/said=0/; s/playerLines=1/playerLines=0/; s/talks=2/talks=0/; s/heard=4/heard=0/; s/subtitled=2/subtitled=0/; s/noticed=1/noticed=0/; s/voiced=2/voiced=0/' \
				-e 's/lastSaid=9E1C2A44/lastSaid=00000000/' \
				-e "s/audio=1/audio=$([ $w = host ] && echo 1 || echo 0)/; s/granted=1/granted=0/" <<<"$S" > "$FK/$w"
			echo 0 > "$FK/$w.walked"; echo "$SNEAK" > "$FK/$w.sneak"; echo 0 > "$FK/$w.aimed"; echo "$PICKS" > "$FK/$w.picks"
		done
	}
	get() { field "$2" "$(cat "$FK/$1")"; }
	put() { sed -i "s/\b$2=[^ ]*/$2=$3/" "$FK/$1"; }
	inc() { put "$1" "$2" $(( $(get "$1" "$2") + ${3:-1} )); }
	say() {  # say <talker> <hash>: the talker sends its NPC's line; the other hears it when the session passes it on
		local o; o=$(other "$1"); inc "$1" said; put "$1" lastSaid "$2"
		[ "$SHARE" = 1 ] || return 0
		inc "$o" heard; inc "$o" noticed; put "$o" lastHeard "$2"; put "$o" lastFrom "$(get "$1" us)"
		if [ "$(get "$o" audio)" = 1 ]; then if [ "$VOICE" = 1 ]; then inc "$o" voiced; else inc "$o" missing; fi; fi
	}
	pick() {  # pick <talker> <hash>: the talker sends the topic its player picked (no recording); the other hears it
		local o; o=$(other "$1"); inc "$1" playerLines; put "$1" lastPicked "$2"
		[ "$SHARE" = 1 ] && [ "$TOPIC" = 1 ] || return 0
		inc "$o" heardTalker; inc "$o" noticed; put "$o" lastHeardTalker "$2"; put "$o" lastFrom "$(get "$1" us)"
	}
	open() {  # open <who>: the menu opens with the NPC, it tells the session, the NPC greets
		put "$1" menu 1; put "$1" partner 0001A6A4; put "$1" current 0001A6A4; inc "$1" talks; put "$1" granted 1
		if [ "$1" = vm ] && [ "$(get host current)" = 0001A6A4 ]; then
			if [ "$BUSY" = 1 ]; then inc vm busyClosed; put vm menu 0; put vm partner 00000000; put vm current 00000000; return; fi
			if [ "$BUSY" = 2 ]; then inc vm busyRefused; return; fi
		fi
		local before; before=$(get "$1" lastSaid)
		if [ "$before" != 00000000 ]; then
			if [ "$STALE" = 1 ]; then say "$1" "$before"; return; fi
			inc "$1" primed
		fi
		say "$1" 1111AAAA
	}
	dc() {
		local w=$1 c=$2 a; read -ra a <<<"$c"
		case "$c" in
			talk) cat "$FK/$w" ;;
			lines) cat "$FK/$w.lines" 2>/dev/null || echo "error: the fake has no lines" ;;
			"talk pick") echo "ref=0001A6A4 dist=212 of=3" ;;
			"talk subs") echo "general=1 dialogue=1 manager=1 listed=0 ours=0 off=0 drops=0" ;;
			"travel topics") echo "topics=2 speaker=0001A6A4 state=3 shown=1 progress=1" ;;
			"walkto stop") echo stopped ;;
			"lookat stop") echo stopped ;;
			"pickinfo "*) echo "ref=${a[1]} loaded3D=1 player=150 rootOff=0 sit=0 furniture=none refusedBy40B1E0=0 dead=0 pick: target=none targetActor=none grab=none hit=(0,0,0)" ;;
			"lookat "*" aim") [ "$AIM" = 1 ] && echo 1 > "$FK/$w.aimed"; echo "looking at ${a[1]}" ;;
			lookat) if [ "$(cat "$FK/$w.aimed")" = 1 ]; then echo "looking off=1 pitchOff=0 on=0001A6A4"; else echo "looking off=40 pitchOff=20 on=none"; fi ;;
			"pad button ls 150") [ "$STICK" = 1 ] && echo $((1 - $(cat "$FK/$w.sneak"))) > "$FK/$w.sneak"; echo "button ls" ;;
			"pathto stop") echo stopped ;;
			"pathto "*) echo 1 > "$FK/$w.walked"; echo "pathing to ${a[1]}" ;;
			pathto) echo "not walking; last: arrived to it" ;;
			"walkto "*) echo 1 > "$FK/$w.walked"; echo "walking to ${a[1]}" ;;
			walkto) echo "not walking" ;;
			"pad off") echo off ;;
			"pad button a")
				if [ "$(get "$w" menu)" = 1 ] && [ "$(cat "$FK/$w.picks")" -gt 0 ]; then echo $(($(cat "$FK/$w.picks") - 1)) > "$FK/$w.picks"  # a press that picks nothing
				elif [ "$(get "$w" menu)" = 1 ]; then if [ "$UNREAD" = 1 ]; then inc "$w" topicUnlisted; else pick "$w" 2222BBBB; fi; if [ "$ANSWER" = 1 ]; then say "$w" 3333CCCC; fi
				elif [ "$(cat "$FK/$w.sneak")" = 1 ]; then :  # a sneak's activation opens pockets, never a talk
				elif [ "$(cat "$FK/$w.walked")" = 1 ] && [ "$OPENS" = 1 ] && [ "$(cat "$FK/$w.aimed")" = 1 ]; then open "$w"; fi
				echo "button a" ;;
			"pad button up" | "pad button down") echo "button ${a[2]}" ;;
			"pad button b") put "$w" menu 0; put "$w" partner 00000000; put "$w" current 00000000; echo "button b" ;;
			"use "*) [ "$(cat "$FK/$w.sneak")" = 1 ] || [ "$USE" = 0 ] || open "$w"; echo used ;;
			where) echo "cell=0001605E world=00000000 flags=0x0$(cat "$FK/$w.sneak") graphSneak=$(cat "$FK/$w.sneak") menus=HUD_Menu modal=0" ;;
			*) echo "error: the fake has no '$c'" ;;
		esac
	}
	run() { local sd=$d/r$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init tt >/dev/null; "${@:2}"; a_summary ) 2>&1; }
	verdicts() { grep -oE '^(PASS|FAIL|WARN|RIG|RIGFAULT) ' <<<"$1" | tr -d ' ' | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}'; }

	# the lines' own check, on logs as the plugin writes them (the first is a round's that passed every check then)
	tt() { ( log_since_mark() { local l; for l in $LL; do echo "[08:44:51.751] [1] [I] Talk: 00013485's line ${l%/*} said (seq 4, info ${l#*/})"; done; }; TALK_GREETED=${3:-}; run "true$RANDOM" talk_true host 00013485 "$1" "$2" ); }
	LL="1A6F9DB6/00000000"; t "true: a line with no info, left from before, fails" "$(verdicts "$(tt greeting 0)")" "FAIL=1 "
	LL="1A6F9DB6/0004544C"; t "true: a greeting of the NPC's own passes" "$(verdicts "$(tt greeting 0)")" "PASS=1 "
	LL="1A6F9DB6/0004544B"; t "true: an old line under the talk's info fails" "$(verdicts "$(tt greeting 0)")" "FAIL=1 "
	LL="1A6F9DB6/0004544C"; t "true: only a line from before the talk fails" "$(verdicts "$(tt greeting 1)")" "FAIL=1 "
	LL="1A6F9DB6/0004544C 95C4F26C/0004544D"; t "true: two greetings fail" "$(verdicts "$(tt greeting 0)")" "FAIL=1 "
	t "true: an answer that has the greeting's words fails, another's pass" "$(verdicts "$(tt answer 1 95C4F26C)")$(verdicts "$(tt answer 1 1A6F9DB6)")" "FAIL=1 PASS=1 "
	t "true: talk_way asks it of the greeting and of the answer" "$(declare -f talk_way | grep -c 'talk_true "$t" "$npc"')" 2
	talk_true() { :; }; talk_said() { :; }  # the ways below fake no log

	fake 1; o=$(run 1 talk_way vm 0001A6A4)
	t "way: the VM talks, the host hears, shows and plays every line: passes" "$(verdicts "$o")" "PASS=17 "
	t "way: ... the counts (NPC lines and the topic apart)" "$(get vm said),$(get vm playerLines),$(get vm lastPicked),$(get host heard),$(get host heardTalker),$(get host lastHeardTalker),$(get host voiced)" \
		2,1,2222BBBB,2,1,2222BBBB,2
	fake 1; o=$(run 2 talk_way host 0001A6A4)
	t "way: the host talks, the VM (no sound) hears and shows: passes, the recordings WARNs" "$(verdicts "$o")" "PASS=15 WARN=2 "
	fake 0; o=$(run 3 talk_way vm 0001A6A4)
	t "way: lines the other game never hears fail (greeting, topic, answer)" "$(grep -c '^FAIL host: hears vm' <<<"$o")" 3
	fake 1 0; o=$(run 4 talk_way vm 0001A6A4)
	t "way: a recording not found where there is sound fails" "$(grep -c "^FAIL host: plays vm's NPC's greeting" <<<"$o")" 1
	fake 1 1 0; o=$(run 5 talk_way vm 0001A6A4)
	t "way: a menu the pad does not open is RIG (the dev use stands in), never FAIL" "$(verdicts "$o")" "PASS=17 RIG=1 "
	fake 1 1 1 1 0; o=$(run 8 talk_way vm 0001A6A4)
	t "way: a topic that never reaches the other fails, though the answer does" "$(verdicts "$o")" "FAIL=1 PASS=14 "
	t "way: ... on the topic's own check" "$(grep -c "^FAIL host: hears vm's topic" <<<"$o")" 1
	fake 1 1 1 1 1 0; o=$(run 9 talk_way vm 0001A6A4)
	t "way: an answer with no words is a WARN, never a FAIL" "$(verdicts "$o")" "PASS=12 WARN=1 "
	fake 1 1 1 1 1 1 0 1; o=$(run 13 talk_way vm 0001A6A4)
	t "way: a topic the plugin could not read fails (never an input fault)" "$(grep -c "^FAIL vm: sends the topic its player picked (a): the topic was not read" <<<"$o"),$(grep -c "^RIG " <<<"$o")" 1,0
	fake 1 1 1 1 1 1 0 0 1; o=$(run 14 talk_way vm 0001A6A4)
	t "way: a talker left sneaking stands up (left stick) first, then talks: passes" "$(verdicts "$o"),$(cat "$FK/vm.sneak")" "PASS=17 ,0"
	fake 1 1 1 1 1 1 0 0 1 0; o=$(run 15 talk_way vm 0001A6A4)
	t "way: a talker that cannot stand up is RIG (its sneak said), never FAIL" "$(grep -c "^RIGFAULT vm: talks with" <<<"$o"),$(grep -c "^FAIL" <<<"$o")" 1,0
	t "way: ... the reason names its flags" "$(grep -c "^RIG.*stands up before it talks.*flags=0x01" <<<"$o")" 1
	fake 1 1 1 1 1 1 0 0 0 1 0; o=$(run 16 talk_way vm 0001A6A4)
	t "way: a crosshair never on the NPC is RIG with the aim said (the dev use stands in)" "$(verdicts "$o"),$(grep -c "^RIG.*aim: looking off=40 pitchOff=20 on=none; pick: ref=0001A6A4 loaded3D=1 .*sit=0 furniture=none refusedBy40B1E0=0 .*pick: target=none" <<<"$o")" "PASS=17 RIG=1 ,1"
	fake 1 1 1 1 1 1 0 0 0 1 0 0; o=$(run 17 talk_way vm 0001A6A4)
	t "way: a talk the game turns down (a standing talker's use went in, no menu) fails, never RIGFAULT" "$(grep -c "^FAIL vm: talks with 0001A6A4.*the game turned it down" <<<"$o"),$(grep -c "^RIGFAULT" <<<"$o")" 1,0
	fake 1; o=$(run 6 talk_busy 0001A6A4)
	t "busy: the VM's talk with the host's NPC is ended: passes" "$(verdicts "$o")" "PASS=6 "
	fake 1 1 1 0; o=$(run 7 talk_busy 0001A6A4)
	t "busy: a VM still talking with it fails" "$(grep -c '^FAIL vm: its talk with 0001A6A4 is ended' <<<"$o"),$(grep -c '^FAIL vm: its Dialogue Menu is shut' <<<"$o")" 1,1
	fake 1 1 1 2; o=$(run 12 talk_busy 0001A6A4)
	t "busy: a talk taken for the NPC's own greeting fails, saying so" "$(grep -c '^FAIL vm: its talk with 0001A6A4 is ended.*isGreetingPlayer' <<<"$o")" 1
	again() { talk_way host 0001A6A4; talk_busy 0001A6A4; }
	fake 1; o=$(run 10 again)
	t "busy: the host's second talk holds back the line left up and sends a new one: passes" "$(verdicts "$o")" "PASS=23 WARN=2 "
	fake 1 1 1 1 1 1 1; o=$(run 11 again)
	t "busy: a second talk that sends the line left up again is WARNed (held back, first line new)" "$(verdicts "$o")" "PASS=21 WARN=4 "

	fake 1 1 1 1 1 1 0 0 0 1 1 1 2; o=$(run 17 talk_way vm 0001A6A4)
	t "way: a press in the menu that picks nothing is pressed again, the highlight moved: passes" "$(verdicts "$o")" "PASS=17 "
	fake 1 1 1 1 1 1 0 0 0 1 1 1 3; o=$(run 18 talk_way vm 0001A6A4)
	t "way: a topic never picked in three presses is RIG, never FAIL" "$(grep -c "^RIG.*sends the topic its player picked" <<<"$o"),$(grep -c "^FAIL" <<<"$o")" 1,0
	t "way: an aim is judged by the camera (off= and pitchOff= near) when the crosshair pick says none" "$(talk_aim_ok "looking off=-5 pitchOff=3 on=none" 0001A6A4 && echo y),$(talk_aim_ok "looking off=-48 pitchOff=-20 on=none" 0001A6A4 || echo n),$(talk_aim_ok "looking off=40 pitchOff=20 on=0001A6A4" 0001A6A4 && echo y)" y,n,y
	t "way: a press waits for the menu to show its list and take one (shown=1 progress=1); a plugin that does not say is ready" "$(talk_ready "topics=2 state=3 shown=1 progress=1" && echo y),$(talk_ready "topics=2 state=2 shown=0 progress=1" || echo n),$(talk_ready "topics=2 state=3 shown=1 progress=0" || echo n),$(talk_ready "topics=2 state=? shown=? progress=?" && echo y),$(talk_ready "topics=2" && echo y)" y,n,n,y,y
	fake 1 1 1 0; o=$(run 19 talk_busy 0001A6A4)
	t "busy: a fail says the talk's own fields, busyClosed= among them" "$(grep -c "^FAIL vm: its talk with 0001A6A4 is ended.*busyClosed=" <<<"$o")" 1

	# Lines said near a player: each game's `lines` (sent=, heard=) before, and now (nearly <host sent> <host heard> <vm sent>
	# <vm heard>, from a start of 0 each).
	L='begun=0 sent=0 sentVoiced=0 repeat=0 budget=0 ourTalk=0 copy=0 notRun=0 unshared=0 far=0 creature=0 lastNear=00000000 heard=0 played=0 subtitled=0 voiceOnly=0 noSpeaker=0 farHere=0 saysItself=0 ourTalkHere=0 repeats=0 tooMany=0 selfSaid=0 lastNearHeard=00000000 watched=4 audio=1 general=1'
	nearly() { fake 1; sed -e "s/ sent=0/ sent=$1/; s/ heard=0/ heard=$2/" <<<"$L" > "$FK/host.lines"; sed -e "s/ sent=0/ sent=$3/; s/ heard=0/ heard=$4/" <<<"$L" > "$FK/vm.lines"; }
	nearly 2 1 1 2; o=$(run 20 talk_near "$L" "$L")
	t "near: lines sent each way are heard by the other: passes" "$(verdicts "$o")" "PASS=2 "
	nearly 2 0 0 0; o=$(run 21 talk_near "$L" "$L")
	t "near: a line sent and never heard fails, with the hearer's reasons" "$(verdicts "$o"),$(grep -c "^FAIL vm: hears lines said near host.*noSpeaker=" <<<"$o")" "FAIL=1 ,1"
	nearly 0 0 0 0; o=$(run 22 talk_near "$L" "$L")
	t "near: no line said near either player is a WARN, never a FAIL" "$(verdicts "$o")" "WARN=1 "
	nearly 0 0 1 0; o=$(run 23 talk_near "$L" "$L")
	t "near: only the way that sent is judged" "$(verdicts "$o"),$(grep -c "^FAIL host: hears lines said near vm" <<<"$o")" "FAIL=1 ,1"
	fake 1; o=$(run 24 talk_near "$L" "$L")
	t "near: a game with no lines command fails (a plugin without it)" "$(grep -c '^FAIL .*says its lines said near' <<<"$o")" 2

	# the step is wired into the harness: in STEPS before final, a session step, in the default run
	t "talk is a step, before final" "$(case " $STEPS " in *" talk "*"final "*) echo yes;; esac)" yes
	t "talk needs a session" "$(case " $SESSION_STEPS " in *" talk "*) echo yes;; esac)" yes
	t "talk runs by default" "$(case " $OPTIN_STEPS " in *" talk "*) echo no;; *) echo yes;; esac)" yes
	t "talk has its line" "$([ -n "${STEP_INFO[talk]:-}" ] && echo yes)" yes
	# talk_heard and the same-line hold-back (gate030v ntt, 04:21:36): the host heard the VM's line and held it back as its
	# own NPC said it; a pass of all three only with the log line of that hash and selfSaid= up, a FAIL otherwise
	held_run() {  # held_run <log line or ""> <selfSaid>: the host's checks of the VM's greeting
		( SS=$2; HOST_SKSE=$d/hs; mkdir -p "$HOST_SKSE"; printf '%s\n' "[04:21:36.533] [1] [I] Talk: x" "$1" > "$HOST_SKSE/SkyrimCoop.log"
		  dc() { case "$1 $2" in
			"host talk") echo "heard=1 lastHeard=00000000 lastFrom=0 subtitled=0 noticed=0 dropped=0 voiced=0 missing=0 unplayed=0 audio=1 selfSaid=$SS" ;;
			"vm talk") echo "said=1 lastSaid=5BD9A66B lastPicked=00000000 us=2" ;;
			*) echo "" ;; esac; }
		  a_init held >/dev/null; talk_heard vm host "NPC's greeting" npc 0 0 0 >/dev/null 2>&1; echo "rc=$?"
		  echo "$(grep -c '^PASS' "$A_OUT/results.tsv" 2>/dev/null),$(grep -c '^FAIL' "$A_OUT/results.tsv" 2>/dev/null)" ) 2>/dev/null | tr '\n' ' '
	}
	HL="[04:21:36.533] [10980] [I] Talk: player 2's line 5BD9A66B of 00013485 (seq 1) heard: not shown: our copy of its speaker says this same line itself now"
	o=$(held_run "$HL" 1); t "held back: the same line said by its own NPC passes hears, line, shows and plays" "$(grep -o 'rc=[0-9]*' <<<"$o")" "rc=0"
	o=$(held_run "${HL/5BD9A66B/11111111}" 1); t "held back: a log line of another line is no pass" "$(grep -o 'rc=[0-9]*' <<<"$o")" "rc=1"
	o=$(held_run "$HL" 0); t "held back: no selfSaid= is no pass" "$(grep -o 'rc=[0-9]*' <<<"$o")" "rc=1"
	o=$(held_run "" 1); t "held back: no log line is no pass" "$(grep -o 'rc=[0-9]*' <<<"$o")" "rc=1"
	[ $bad -eq 0 ] && echo "talk.sh selftest: all ok" || echo "talk.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
