#!/bin/bash
# steps/rewards.sh: the rig step `rewards` (protocol 23, docs/DESIGN.md "Rewards"), sourced by steps.sh. A quest's reward
# that a conversation gives (a topic info's own fragment, "here, take this") runs only in the game of the player who talks;
# that game says it to the session and every other player is given it once. Not run in a game yet.
#
#   step_rewards                                 the step (in the default run, after talk, before final)
#   bash tools/rig/steps/rewards.sh selftest     the step's reading and its checks with both games faked (CI runs it)
#
# The quest is taken from the game's data, not from a hand list: `tools/questscan.ps1 -Rewards` lists every topic info
# whose fragment gives the player an item, by the quest the session shares, with its speaker and where the speaker is
# placed. Of those near Riverwood and Whiterun only the Companions' C00 (0004B2D9, shared, running from the game's start)
# gives one in a conversation with no stage set: Eorlund Gray-Mane (0001A683), at the Skyforge from 8 to 21 (his
# package WhiterunEorlundSkyforgePackage), offers his weapons under C00EorlundBranchTopic (0004B6FF) once C02 is at
# stage 200 (Proving Honor done), C04 is not, and his quest's script variable GotWeaponReward is 0; each weapon's topic
# info (TIF__0004B710 the sword, TIF__0004B704 the dagger, ...) does Game.GetPlayer().AddItem(<weapon>, 1) and sets
# GotWeaponReward. That variable is each game's own (a script's), so each player may take one weapon: the host talks and
# takes the sword, the VM talks and takes the dagger, and each player ends with one of each.
#
# What it does (the replies are the plugin's dev commands `rewards` and `rewards list` (QuestRewards::Command), `talk`,
# `talk topics` (the rows the open Dialogue Menu shows, in its order: row:topic:info, and the topic picked last) and
# `drops count <item>` (how many our player holds)):
#   1. Both players are put at REWARDS_CELL with coc (console placement, said). The host's hour is set to REWARDS_HOUR
#      when it is outside Eorlund's hours at the forge (console `set gamehour`, the scene, said). The host's console sets
#      C02 to stage 200 (`setstage`, the set-up: the reward itself is never given by the console), and the session makes
#      it in the VM (a VM that does not have it within REWARDS_STAGE_WAIT has it set by its own console, said as HEAL:
#      the quest step checks the stage's way, not this one). Both games load Eorlund (`ref`) and read C00 shared.
#   2. Each way (the host talks and takes REWARDS_HOST_ITEM, then the VM takes REWARDS_VM_ITEM): the talker walks up to
#      Eorlund and presses a (talk.sh's talk_open: real movement, the crosshair put on him with the right stick); it waits
#      for the branch's row (`talk topics`), moves the menu's highlight to it with the pad (up past the top row, then
#      down to it) and presses a; the pick is read back (the branch's choices shown, a menu showing them already
#      passed; picked= a weapon: another row picked is RIG, never a FAIL);
#      then the weapon's row the same way. The weapon comes to the talker's player from the topic's fragment (its count
#      up by one: none is RIG, the game's own fragment did not run), its `rewards` infoQuest= is C00, and it leaves (b).
#      Then within REWARDS_WAIT: the talker judged it a reward (why= reward up by one) and said it (sent= up by one); the
#      watcher heard it (heard= up by one) and its player holds one more of that weapon (given= up by one, own= up: the
#      give came back to it as its own and was not judged again), none covered, not shared, not here, stale, of a bad
#      item or not run. After REWARDS_HOLD more: each player holds exactly one more than before (no second give, no give
#      back to the talker: its given= and heard= unchanged, the watcher's sent= unchanged) and nothing waits (`rewards
#      list`: waiting=none).
#   3. The world put back: each weapon the step gave is taken from each player (console `player.removeitem`, counts read
#      back to the step's start), GotWeaponReward is set back to 0 in both games (`setpqv`: its reply is not read back,
#      so a run after this one may find the branch closed: that is RIG, said with the rows), and both go back to
#      SMOKE_CELL (coc). What cannot be undone: C02 and C01 stay at stage 200 in both games (a session keeps every stage
#      made), with what that stage's fragment did (the player's rank in CompanionsFaction 00048362 raised, Kodlak's
#      package evaluated, C00's story quest completed and its radiant quests cycled); the host's hour, when the step set
#      it. The host never saves and never loads: its world is gone when the run ends.

REWARDS_CELL=${REWARDS_CELL:-WhiterunSkyforge}   # the Skyforge's exterior cell (WhiterunWorld 7,-1), Eorlund's work place
REWARDS_NPC=${REWARDS_NPC:-0001A683}             # Eorlund Gray-Mane's placed reference (Skyrim.esm, persistent)
REWARDS_QUEST=${REWARDS_QUEST:-C00}              # the quest whose topic gives (questscan -Rewards: reward C00 ...)
REWARDS_QUEST_ID=${REWARDS_QUEST_ID:-0004B2D9}
REWARDS_SETUP_QUEST=${REWARDS_SETUP_QUEST:-C02}  # the branch's condition: GetStage(C02) == 200
REWARDS_SETUP_STAGE=${REWARDS_SETUP_STAGE:-200}
REWARDS_BRANCH=${REWARDS_BRANCH:-0004B6FF}       # C00EorlundBranchTopic: its choices are the weapons
REWARDS_HOST_TOPIC=${REWARDS_HOST_TOPIC:-0004B6FE}  # C00EorlundSwordPlease (info 0004B710)
REWARDS_HOST_ITEM=${REWARDS_HOST_ITEM:-0009F25C}    # SkyforgeSteelSword
REWARDS_VM_TOPIC=${REWARDS_VM_TOPIC:-0004B6FD}      # C00EorlundDaggerPlease (info 0004B704)
REWARDS_VM_ITEM=${REWARDS_VM_ITEM:-0009F25D}        # SkyforgeSteelDagger
REWARDS_VAR=${REWARDS_VAR:-GotWeaponReward}         # the C00 script's property the topics set (GetVMQuestVariable in the branch)
REWARDS_HOURS=${REWARDS_HOURS:-"8.5 20.5"}          # game hours Eorlund is surely at the forge (his package: from 8, 13 hours)
REWARDS_HOUR=${REWARDS_HOUR:-10}                    # the hour set when the host's is outside them
REWARDS_STAGE_WAIT=${REWARDS_STAGE_WAIT:-20}        # s: the host's stage made in the VM by the session's word
REWARDS_MENU_WAIT=${REWARDS_MENU_WAIT:-15}          # s: the greeting said and the rows listed
REWARDS_GOT_WAIT=${REWARDS_GOT_WAIT:-20}            # s: the weapon's topic said to its end, its fragment run
REWARDS_WAIT=${REWARDS_WAIT:-40}                    # s: said 1 s after the item, given 5 s after the quest settles (RewardRules)
REWARDS_HOLD=${REWARDS_HOLD:-15}                    # s: after the give, nothing more comes to either player
REWARDS_PRESS=${REWARDS_PRESS:-0.3}                 # s between the pad's presses in the menu

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# rewards_row <talk topics reply> <topic>: the row the menu shows that topic at (empty: not shown)
rewards_row() { field shown "$1" | tr ',' '\n' | awk -F: -v t="$2" '$2 == t { print $1; exit }'; }
# rewards_rows <talk topics reply>: how many rows it shows
rewards_rows() { local n; n=$(field rows "$1"); is_num "$n" && echo "$n"; }
# rewards_picked <talk topics reply>: the topic picked last (empty: none read)
rewards_picked() { local p; p=$(field picked "$1"); [[ $p =~ ^[0-9A-F]{8}: ]] && echo "${p%%:*}"; }
# rewards_why <rewards reply> <kind>: how many items from nothing were judged that kind (why=reward:N,notTalking:N,...)
rewards_why() { field why "$1" | tr ',' '\n' | sed -n "s/^$2://p" | head -1; }
# rewards_in_hours <hour> <from> <to>: the hour is within [from, to)
rewards_in_hours() { is_num "$1" && _cmp "$1" '>=' "$2" && _cmp "$1" '<' "$3"; }
# rewards_counters: the watcher's counters that must not move in a give that went right
REWARDS_NOT="covered notShared notHere stale badItem norun outboxFull waitFull"

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

rewards_of() { dc "$1" rewards; }
rewards_n() { field "$2" "$(rewards_of "$1")"; }
rewards_ge() { local v; v=$(rewards_n "$1" "$2"); is_num "$v" && [ "$v" -ge "$3" ]; }
rewards_count() { field count "$(dc "$1" "drops count $2")"; }
rewards_count_ge() { local v; v=$(rewards_count "$1" "$2"); is_num "$v" && [ "$v" -ge "$3" ]; }
# rewards_offered <who> <topic> [<next>]: the menu shows the topic, or next (its branch's choices)
rewards_offered() { local r; r=$(dc "$1" 'talk topics'); [ -n "$(rewards_row "$r" "$2")" ] || { [ -n "${3:-}" ] && [ -n "$(rewards_row "$r" "$3")" ]; }; }
rewards_stage_done() { quests_stage_done "$(dc "$1" "quest $REWARDS_SETUP_QUEST")" "$REWARDS_SETUP_STAGE"; }
rewards_loaded() { is_num "$(field dist "$(dc "$1" "ref $REWARDS_NPC")")"; }
rewards_waiting_none() { [ "$(dc "$1" 'rewards list')" = waiting=none ]; }
# rewards_console <label> <who> <command>: the dev channel ran it ('ran'); anything else is the rig broken (input)
rewards_console() {
	local r; r=$(dc "$2" "console $3")
	[ "$r" = ran ] && return 0
	rig_broken input "$1" "console '$3' replied '$r'"; return 1
}

# rewards_choose <who> <topic> <what> [<next>]: that game's player picks the topic in its open Dialogue Menu with the
# pad: the highlight moved up past the top row (the menu may have none, last used by the mouse: the first press makes
# one), then down to the topic's row, and a; the topic is sent (playerLines= up) and read back as the one picked
# (picked=). For a branch, next is a topic of its choices, and the pick is that the menu shows them (next's row, the
# branch's gone), not playerLines: the plugin says a picked topic only once it finds the engine's lastSelectedDialogue
# in the menu's lists (Conversations.cpp ReadTopic/InLists, then SayPlayerLine), and a branch's pick swaps the lists
# for its choices first: f13b live-13, the host's a took the branch (the rows became the five weapons) with
# playerLines= unchanged and picked=none, and the step pressed again. A menu already showing next (its branch taken
# before) is passed, nothing pressed. Two tries. 0 picked; 1 the row was never shown (the caller says why); 2 the pad
# picked nothing or another row (RIG).
rewards_choose() {
	local who=$1 topic=$2 what=$3 next=${4:-} r rows row p0 i try picked
	if ! wait_until "$REWARDS_MENU_WAIT" rewards_offered "$who" "$topic" "$next"; then return 1; fi
	if [ -n "$next" ] && rewards_in "$who" "$topic" "$next"; then
		pass "$who: picks $what ($topic): the menu shows its choices already, nothing pressed" "$(dc "$who" 'talk topics' | cut -c1-160)"; return 0
	fi
	for try in 1 2; do
		r=$(dc "$who" 'talk topics'); rows=$(rewards_rows "$r"); row=$(rewards_row "$r" "$topic")
		[ -n "$rows" ] && [ -n "$row" ] || continue
		# an a while the NPC's line plays only skips it (SkipText +92AB30): wait for the menu to show its list (talk.sh)
		declare -F talk_menu_ready >/dev/null && { wait_until "$TALK_READY_WAIT" talk_menu_ready "$who" || true; }
		p0=$(talk_n "$who" playerLines)
		for ((i = 0; i <= rows; i++)); do dc "$who" 'pad button up' >/dev/null; sleep "$REWARDS_PRESS"; done
		for ((i = 0; i < row; i++)); do dc "$who" 'pad button down' >/dev/null; sleep "$REWARDS_PRESS"; done
		dc "$who" 'pad button a' >/dev/null
		is_num "$p0" && wait_until "$TALK_PICK_WAIT" rewards_went "$who" "$p0" "$topic" "$next" || continue
		if [ -n "$next" ] && rewards_in "$who" "$topic" "$next"; then
			pass "$who: picks $what ($topic, row $row of $rows) with the pad" "its choices shown: $(dc "$who" 'talk topics' | cut -c1-160)"; return 0
		fi
		picked=$(rewards_picked "$(dc "$who" 'talk topics')")
		if [ -n "$picked" ] && [ "$picked" = "$topic" ]; then pass "$who: picks $what ($topic, row $row of $rows) with the pad" "picked=$picked"; return 0; fi
		if [ -z "$picked" ]; then warn "$who: picks $what ($topic, row $row of $rows) with the pad" "a topic went (playerLines= up) and the menu's last pick was not read: the next checks say whether it was this one"; return 0; fi
		rig_fault input "$who: picks $what ($topic, row $row of $rows) with the pad" "picked $picked, another row (the menu's highlight did not stop at its top row: rows were '$(field shown "$r")')"
		return 2
	done
	rig_fault input "$who: picks $what ($topic) with the pad" "no topic went after two tries: $(dc "$who" 'talk topics' | cut -c1-160); $(rewards_talk_why "$who")"
	return 2
}
# rewards_in <who> <topic> <next>: the menu shows next and not topic (the branch's choices)
rewards_in() { local r; r=$(dc "$1" 'talk topics'); [ -n "$(rewards_row "$r" "$3")" ] && [ -z "$(rewards_row "$r" "$2")" ]; }
# rewards_went <who> <playerLines before> <topic> [<next>]: the press took: a line said, or the branch's choices shown
rewards_went() { talk_ge "$1" playerLines $(($2 + 1)) || { [ -n "${4:-}" ] && rewards_in "$1" "$3" "$4"; }; }
# rewards_talk_why <who>: the talk's counters that say why a press took nothing (f13b: the VM's two tries at the
# branch in live-14 and the talk step's picks in live-9 took nothing with said=0, the NPC's greeting never said, each in a
# talk opened as the NPC was handed to the talker's game; the host's in live-13, said=4, took at once)
rewards_talk_why() { dc "$1" talk | tr ' ' '\n' | grep -E '^(menu|partner|current|granted|busy|started|said|playerLines|lastPicked|topicUnlisted|topicBusy|noSpeakerMenu)=' | tr '\n' ' '; }

# rewards_way <talker> <topic> <item> <what>: the talker takes the item from Eorlund's topic; the watcher is given it
# once, the talker not again
rewards_way() {
	local t=$1 topic=$2 item=$3 what=$4 w c0t c0w rt rw r k v n rc s0 why
	w=$(other "$t")
	c0t=$(rewards_count "$t" "$item"); c0w=$(rewards_count "$w" "$item"); rt=$(rewards_of "$t"); rw=$(rewards_of "$w")
	if ! is_num "$c0t" || ! is_num "$c0w" || [ "$(field installed "$rt")" != 1 ] || [ "$(field installed "$rw")" != 1 ]; then
		rig_broken game "both: read their rewards and their $what" "$t: $(cut -c1-120 <<<"$rt") count=$c0t | $w: $(cut -c1-120 <<<"$rw") count=$c0w"; return
	fi
	s0=$(talk_n "$t" said)
	talk_open "$t" "$REWARDS_NPC" || return
	# as talk.sh's talk_way: the NPC's greeting said before a topic is picked (a press while none was said took nothing:
	# rewards_talk_why); not said in time, the picks go on and their fault names said=
	is_num "$s0" && ! wait_until "$REWARDS_MENU_WAIT" talk_ge "$t" said $((s0 + 1)) && echo "     $t: Eorlund said no greeting in ${REWARDS_MENU_WAIT}s ($(rewards_talk_why "$t"))"
	rewards_choose "$t" "$REWARDS_BRANCH" "Eorlund's branch (C00EorlundBranchTopic)" "$topic"; rc=$?
	if [ $rc = 1 ]; then
		rig_setup state "$t: Eorlund offers his weapons (the branch's row)" "not among the rows in ${REWARDS_MENU_WAIT}s: $(dc "$t" 'talk topics' | cut -c1-200); $REWARDS_SETUP_QUEST: $(dc "$t" "quest $REWARDS_SETUP_QUEST" | grep -oE '(current|done)=[^ ]*' | tr '\n' ' ')(a $REWARDS_VAR of 1 left by a run before closes it too)"
	fi
	if [ $rc != 0 ]; then talk_leave "$t" quiet; return; fi
	rewards_choose "$t" "$topic" "the $what"; rc=$?
	if [ $rc = 1 ]; then
		# With a game's sound off no NPC's line begins (+68CC00 waits for its recording to have a length), so the answer that
		# opens the branch's rows never comes: three rounds' VM, each with its sound off, stayed on the first rows here.
		why=""; [ "$(talk_n "$t" audio)" = 0 ] && why="the $t's game has its sound off, so Eorlund never answers the branch and its rows never open; "
		rig_setup state "$t: Eorlund offers the $what (its row)" "${why}not among the rows: $(dc "$t" 'talk topics' | cut -c1-200); $(rewards_talk_why "$t")"
	fi
	if [ $rc != 0 ]; then talk_leave "$t" quiet; return; fi
	if wait_until "$REWARDS_GOT_WAIT" rewards_count_ge "$t" "$item" $((c0t + 1)); then
		pass "$t: Eorlund gives its player the $what (the topic's own fragment)" "count $c0t -> $(rewards_count "$t" "$item")"
	else
		rig_fault state "$t: Eorlund gives its player the $what (the topic's own fragment)" "count still $(rewards_count "$t" "$item"): the game's fragment gave nothing; $(rewards_of "$t" | cut -c1-200)"
		talk_leave "$t" quiet; return
	fi
	expect_eq "$t: the topic's quest, read from the info said last (infoQuest)" "$(rewards_n "$t" infoQuest)" "$REWARDS_QUEST_ID"
	talk_leave "$t"

	# the talker judged it and said it
	n=$(rewards_why "$rt" reward)
	if wait_until "$REWARDS_WAIT" rewards_ge "$t" sent $(($(field sent "$rt") + 1)); then
		pass "$t: says the $what to the session as C00's reward" "sent=$(rewards_n "$t" sent) why=$(rewards_n "$t" why)"
	else
		fail "$t: says the $what to the session as C00's reward" "$(rewards_of "$t" | cut -c1-260)"
	fi
	expect_eq "$t: judged the $what a reward, once (why= reward)" "$(rewards_why "$(rewards_of "$t")" reward)" $((n + 1))

	# the watcher heard it and was given it
	if wait_until "$REWARDS_WAIT" rewards_ge "$w" heard $(($(field heard "$rw") + 1)); then pass "$w: hears $t's reward" "heard=$(rewards_n "$w" heard)"
	else fail "$w: hears $t's reward" "$(rewards_of "$w" | cut -c1-260)"; fi
	if wait_until "$REWARDS_WAIT" rewards_count_ge "$w" "$item" $((c0w + 1)); then
		pass "$w: its player is given the $what $t took" "count $c0w -> $(rewards_count "$w" "$item") given=$(rewards_n "$w" given)"
	else
		fail "$w: its player is given the $what $t took" "count still $(rewards_count "$w" "$item"); $(rewards_of "$w" | cut -c1-260); $(dc "$w" 'rewards list' | cut -c1-160)"
	fi
	r=$(rewards_of "$w")
	expect_eq "$w: gave it once (given=)" "$(field given "$r")" $(($(field given "$rw") + 1))
	expect_ge "$w: took its own give back as its own (own=), never judged again" "$(field own "$r")" $(($(field own "$rw") + 1))
	for k in $REWARDS_NOT; do
		v=$(field "$k" "$r")
		[ "$v" = "$(field "$k" "$rw")" ] || fail "$w: nothing of the $what $k ($k=)" "$(field "$k" "$rw") -> $v"
	done

	# once each: nothing more after a while, to either player
	sleep "$REWARDS_HOLD"
	expect_eq "$t: holds one more $what, no more (the talker is not given its own back)" "$(rewards_count "$t" "$item")" $((c0t + 1))
	expect_eq "$w: holds one more $what, no more (no second give)" "$(rewards_count "$w" "$item")" $((c0w + 1))
	r=$(rewards_of "$t")
	expect_eq "$t: was given nothing of its own reward (given=, heard= unchanged)" "$(field given "$r") $(field heard "$r")" "$(field given "$rt") $(field heard "$rt")"
	expect_eq "$w: said nothing back (sent= unchanged)" "$(rewards_n "$w" sent)" "$(field sent "$rw")"
	for k in "$t" "$w"; do
		if rewards_waiting_none "$k"; then pass "$k: no reward left waiting" waiting=none
		else fail "$k: no reward left waiting" "$(dc "$k" 'rewards list' | cut -c1-200)"; fi
	done
}

# rewards_setup: both at the forge, within Eorlund's hours, C02 at its stage in both, Eorlund loaded, C00 shared. 1: not
rewards_setup() {
	local h from to w c
	doors_coc "$REWARDS_CELL" || return 1
	read -r from to <<<"$REWARDS_HOURS"
	h=$(field hour "$(dc host clock)")
	if ! rewards_in_hours "$h" "$from" "$to"; then
		rewards_console "host: its hour $h set to $REWARDS_HOUR, Eorlund at the forge (console set gamehour: the scene)" host "set gamehour to $REWARDS_HOUR" || return 1
		echo "     host: its hour was $h, outside $from-$to: set to $REWARDS_HOUR (the scene)"
	fi
	for w in host vm; do
		c=$(field class "$(dc $w "quest $REWARDS_QUEST")")
		[ "$c" = shared ] || { rig_setup state "$w: $REWARDS_QUEST is a quest the session shares" "class=$c: $(dc $w "quest $REWARDS_QUEST" | cut -c1-160)"; return 1; }
	done
	if rewards_stage_done host; then
		echo "     host: $REWARDS_SETUP_QUEST is at stage $REWARDS_SETUP_STAGE already (a run before)"
	else
		rewards_console "host: sets $REWARDS_SETUP_QUEST to stage $REWARDS_SETUP_STAGE (console setstage: the set-up)" host "setstage $REWARDS_SETUP_QUEST $REWARDS_SETUP_STAGE" || return 1
		wait_until 10 rewards_stage_done host || { rig_setup state "host: $REWARDS_SETUP_QUEST at stage $REWARDS_SETUP_STAGE" "$(dc host "quest $REWARDS_SETUP_QUEST" | cut -c1-200)"; return 1; }
	fi
	if wait_until "$REWARDS_STAGE_WAIT" rewards_stage_done vm; then
		pass "vm: $REWARDS_SETUP_QUEST at stage $REWARDS_SETUP_STAGE too (the session's word)" "$(dc vm "quest $REWARDS_SETUP_QUEST" | grep -oE 'current=[^ ]*')"
	else
		healed "vm: $REWARDS_SETUP_QUEST at stage $REWARDS_SETUP_STAGE" "not made by the session in ${REWARDS_STAGE_WAIT}s (the quests step checks that way): set by its own console"
		rewards_console "vm: sets $REWARDS_SETUP_QUEST to stage $REWARDS_SETUP_STAGE (console setstage)" vm "setstage $REWARDS_SETUP_QUEST $REWARDS_SETUP_STAGE" || return 1
		wait_until 10 rewards_stage_done vm || { rig_setup state "vm: $REWARDS_SETUP_QUEST at stage $REWARDS_SETUP_STAGE" "$(dc vm "quest $REWARDS_SETUP_QUEST" | cut -c1-200)"; return 1; }
	fi
	for w in host vm; do
		wait_until 30 rewards_loaded $w || { rig_setup state "$w: Eorlund ($REWARDS_NPC) is loaded near the forge" "$(dc $w "ref $REWARDS_NPC" | cut -c1-160)"; return 1; }
	done
	pass "both: at the Skyforge with Eorlund, $REWARDS_SETUP_QUEST at stage $REWARDS_SETUP_STAGE" "host $(dc host "ref $REWARDS_NPC" | grep -oE 'dist=[^ ]*'), vm $(dc vm "ref $REWARDS_NPC" | grep -oE 'dist=[^ ]*')"
}

# rewards_restore <host sword> <host dagger> <vm sword> <vm dagger>: each player holds what it held at the step's start
# (what the step gave taken back), and GotWeaponReward is 0 again in both games
rewards_restore() {
	local -A was=([host:$REWARDS_HOST_ITEM]=$1 [host:$REWARDS_VM_ITEM]=$2 [vm:$REWARDS_HOST_ITEM]=$3 [vm:$REWARDS_VM_ITEM]=$4)
	local w item now extra
	for w in host vm; do
		for item in "$REWARDS_HOST_ITEM" "$REWARDS_VM_ITEM"; do
			now=$(rewards_count $w "$item"); is_num "$now" || continue
			extra=$((now - was[$w:$item]))
			[ "$extra" -gt 0 ] && rewards_console "$w: gives back the $extra of $item the step gave (console removeitem)" $w "player.removeitem $item $extra"
			expect_eq "$w: holds what it held before the step of $item" "$(rewards_count $w "$item")" "${was[$w:$item]}"
		done
		rewards_console "$w: $REWARDS_QUEST's $REWARDS_VAR back to 0 (console setpqv)" $w "setpqv $REWARDS_QUEST $REWARDS_VAR 0"
	done
}

step_rewards() {
	local w hs hd vs vd
	section "rewards: a reward a conversation gives reaches every player once"
	hs=$(rewards_count host "$REWARDS_HOST_ITEM"); hd=$(rewards_count host "$REWARDS_VM_ITEM")
	vs=$(rewards_count vm "$REWARDS_HOST_ITEM"); vd=$(rewards_count vm "$REWARDS_VM_ITEM")
	if ! is_num "$hs" || ! is_num "$hd" || ! is_num "$vs" || ! is_num "$vd"; then
		rig_broken game "both: count what their players hold (drops count)" "host $hs/$hd, vm $vs/$vd"; return
	fi
	if rewards_setup; then
		section "rewards: the host takes Eorlund's sword, the VM is given it"
		rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" "Skyforge Steel Sword"
		section "rewards: the VM takes Eorlund's dagger, the host is given it"
		rewards_way vm "$REWARDS_VM_TOPIC" "$REWARDS_VM_ITEM" "Skyforge Steel Dagger"
		for w in host vm; do echo "     $w: $(rewards_of $w | cut -c1-300)"; done
	fi
	section "rewards: the world put back, both back in $SMOKE_CELL"
	for w in host vm; do talk_leave $w quiet; done
	rewards_restore "$hs" "$hd" "$vs" "$vd"
	echo "     not undone: $REWARDS_SETUP_QUEST and C01 at stage $REWARDS_SETUP_STAGE in both (the session keeps its stages), with its fragment's work (CompanionsFaction rank, C00's story quest completed); the host's hour"
	doors_coc "$SMOKE_CELL"
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init rewardstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	TALK_WAIT=2; REWARDS_STAGE_WAIT=2; REWARDS_MENU_WAIT=2; REWARDS_GOT_WAIT=2; REWARDS_WAIT=2; REWARDS_HOLD=0; TALK_PICK_WAIT=1

	TOP='rows=3 shown=0:0004B700:0004B701,1:0004B6FF:0004B71A,2:000A3E44:000A3E6C picked=none'
	t "row: the branch's" "$(rewards_row "$TOP" 0004B6FF)" 1
	t "row: none for a topic not shown" "$(rewards_row "$TOP" 0004B6FE)" ""
	t "row: none for an error" "$(rewards_row 'error: no Dialogue Menu open' 0004B6FF)" ""
	t "rows: counted" "$(rewards_rows "$TOP")" 3
	t "rows: none for an error" "$(rewards_rows 'error: x')" ""
	t "picked: none read" "$(rewards_picked "$TOP")" ""
	t "picked: the topic" "$(rewards_picked "${TOP/picked=none/picked=0004B6FF:0004B71A}")" 0004B6FF
	R='installed=1 got=4 own=1 why=reward:2,notTalking:1,trading:0,noQuest:0,kind:0,made:1,bought:0 infos=9 infoQuest=0004B2D9 partner=00000000 out=0 sent=2'
	t "why: rewards" "$(rewards_why "$R" reward)" 2
	t "why: made" "$(rewards_why "$R" made)" 1
	t "why: a kind not said" "$(rewards_why "$R" stolen)" ""
	t "hours: in" "$(rewards_in_hours 12.25 8.5 20.5 && echo yes)" yes
	t "hours: night" "$(rewards_in_hours 22 8.5 20.5 || echo no)" no
	t "hours: unread" "$(rewards_in_hours '' 8.5 20.5 || echo no)" no

	# Both games faked: each one's talk and rewards counters (files of key=value), what its player holds, its C02 stage,
	# its GotWeaponReward and its Dialogue Menu (the rows shown and the pad's highlight; -1: none, the mouse's). The menu
	# rows: Eorlund's top topics with the branch at row 1 while C02 is at 200 and GotWeaponReward is 0; the branch's
	# choices the five weapons (the sword at row 0, the dagger at row 1). The highlight goes up and down and stops at the
	# ends (WRAP=1: it wraps). A weapon's topic gives it to the talker (its fragment) and, by SHARE, the session: 1 the mod
	# at work (the talker says it, the watcher hears it and is given it once, the give back counted own=); 0 never said;
	# 2 the watcher gives it twice; 3 the talker is given its own reward back as well. STAGE=0: the session does not make
	# C02's stage in the VM. GIVES=0: the fragment gives nothing. HOUR: the host's hour.
	REW_ROWS_TOP="0004B700:0004B701 0004B6FF:0004B71A 000A3E44:000A3E6C"
	REW_ROWS_TOP_CLOSED="0004B700:0004B701 000A3E44:000A3E6C"
	REW_ROWS_ARMS="0004B6FE:0004B710 0004B6FD:0004B704 0004B6FC:0004B707 0004B6FB:0004B70E 0004B6F9:0004B70C"
	fake() {
		FK=$d/fake; rm -rf "$FK"; mkdir -p "$FK"; SHARE=$1; STAGE=${2:-1}; WRAP=${3:-0}; GIVES=${4:-1}; HOUR=${5:-12}
		for w in host vm; do
			echo "us=$([ $w = host ] && echo 1 || echo 2) menu=0 partner=00000000 current=00000000 lingering=00000000 said=0 playerLines=0 talks=0" > "$FK/$w"
			echo "installed=1 got=0 own=0 rwhy=0 infoQuest=00000000 sent=0 outboxFull=0 heard=0 waiting=0 waitFull=0 given=0 covered=0 had=0 notShared=0 notHere=0 stale=0 badItem=0 norun=0" > "$FK/$w.r"
			echo 0 > "$FK/$w.$REWARDS_HOST_ITEM"; echo 0 > "$FK/$w.$REWARDS_VM_ITEM"; echo 0 > "$FK/$w.gwr"; echo 0 > "$FK/$w.c02"
			echo - > "$FK/$w.rows"; echo -1 > "$FK/$w.hl"; echo none > "$FK/$w.picked"; echo 0 > "$FK/$w.walked"; echo 0 > "$FK/$w.aimed"
		done
		echo "$HOUR" > "$FK/hour"; : > "$FK/console"
	}
	fg() { field "$2" "$(cat "$FK/$1")"; }
	fp() { sed -i "s/\b$2=[^ ]*/$2=$3/" "$FK/$1"; }
	fi_() { fp "$1" "$2" $(( $(fg "$1" "$2") + ${3:-1} )); }
	held() { cat "$FK/$1.$2"; }
	hold() { echo $(( $(held "$1" "$2") + $3 )) > "$FK/$1.$2"; }
	top() { if [ "$(cat "$FK/$1.c02")" = 1 ] && [ "$(cat "$FK/$1.gwr")" = 0 ]; then echo "$REW_ROWS_TOP"; else echo "$REW_ROWS_TOP_CLOSED"; fi; }
	rows() { echo "$2" > "$FK/$1.rows"; }
	nrows() { local r; r=$(cat "$FK/$1.rows"); [ "$r" = - ] && echo 0 || wc -w <<<"$r"; }
	shown() { local i=0 x out=""; for x in $(cat "$FK/$1.rows"); do [ "$x" = - ] && continue; out+="${out:+,}$i:$x"; i=$((i + 1)); done; echo "${out:--}"; }
	give() {  # give <talker> <item>: the topic's fragment, and what the session does with it
		local t=$1 o; o=$(other "$1")
		[ "$GIVES" = 1 ] || return 0
		hold "$t" "$2" 1; fi_ "$t.r" got; fi_ "$t.r" rwhy; fp "$t.r" infoQuest "$REWARDS_QUEST_ID"; echo 1 > "$FK/$t.gwr"
		[ "$SHARE" = 0 ] && return
		fi_ "$t.r" sent; fi_ "$o.r" heard; hold "$o" "$2" 1; fi_ "$o.r" given; fi_ "$o.r" got; fi_ "$o.r" own
		[ "$SHARE" = 2 ] && { hold "$o" "$2" 1; fi_ "$o.r" given; }
		[ "$SHARE" = 3 ] && { hold "$t" "$2" 1; fi_ "$t.r" heard; fi_ "$t.r" given; }
		return 0
	}
	press() {  # press <who> <up|down|a>
		local w=$1 n hl x; n=$(nrows "$w"); hl=$(cat "$FK/$w.hl")
		case $2 in
			up) if [ "$hl" -lt 0 ]; then hl=$((n - 1)); elif [ "$hl" -gt 0 ]; then hl=$((hl - 1)); elif [ "$WRAP" = 1 ]; then hl=$((n - 1)); fi ;;
			down) if [ "$hl" -lt 0 ]; then hl=0; elif [ "$hl" -lt $((n - 1)) ]; then hl=$((hl + 1)); elif [ "$WRAP" = 1 ]; then hl=0; fi ;;
			a)
				[ "$hl" -ge 0 ] && [ "${DEAF:-0}" != 1 ] || return 0
				read -ra x <<<"$(cat "$FK/$w.rows")"; x=${x[$hl]}
				if [ "${BQ:-0}" = 1 ] && [ "${x%%:*}" = "$REWARDS_BRANCH" ]; then echo none > "$FK/$w.picked"; else fi_ "$w" playerLines; echo "$x" > "$FK/$w.picked"; fi
				case ${x%%:*} in
					"$REWARDS_BRANCH") rows "$w" "$REW_ROWS_ARMS"; hl=0 ;;
					"$REWARDS_HOST_TOPIC") give "$w" "$REWARDS_HOST_ITEM"; rows "$w" "$(top "$w")"; hl=0 ;;
					"$REWARDS_VM_TOPIC") give "$w" "$REWARDS_VM_ITEM"; rows "$w" "$(top "$w")"; hl=0 ;;
				esac ;;
		esac
		echo "$hl" > "$FK/$w.hl"
	}
	dc() {
		local w=$1 c=$2 a; read -ra a <<<"$c"
		case "$c" in
			talk) cat "$FK/$w" ;;
			"talk topics") if [ "$(fg "$w" menu)" = 1 ]; then echo "rows=$(nrows "$w") shown=$(shown "$w") picked=$(cat "$FK/$w.picked")"; else echo "error: no Dialogue Menu open"; fi ;;
			rewards) sed -e "s/rwhy=\([0-9]*\)/why=reward:\1,notTalking:0,trading:0,noQuest:0,kind:0,made:0,bought:0/" "$FK/$w.r" ;;
			"rewards list") echo waiting=none ;;
			"drops count "*) echo "count=$(held "$w" "${a[2]}")" ;;
			clock) echo "clock=owner hour=$(cat "$FK/hour") timescale=20" ;;
			"quest $REWARDS_QUEST") echo "quest=$REWARDS_QUEST id=$REWARDS_QUEST_ID type=5 class=shared enabled=1 completed=0 current=0 done=- seen=-" ;;
			"quest $REWARDS_SETUP_QUEST")
				if [ "$(cat "$FK/$w.c02")" = 1 ]; then echo "quest=C02 id=0004B2DA type=5 class=shared enabled=1 completed=1 current=200 stages=10,200 done=10,200 seen=200"
				else echo "quest=C02 id=0004B2DA type=5 class=shared enabled=0 completed=0 current=0 stages=10,200 done=- seen=-"; fi ;;
			"ref $REWARDS_NPC") echo "ref=$REWARDS_NPC kind=npc open=0 locked=0 level=0 loaded=1 known=1/1/1 dist=900 at=(29200,-2300,-2100) enabled=1 wants=- name=Eorlund" ;;
			"console setstage $REWARDS_SETUP_QUEST $REWARDS_SETUP_STAGE")
				echo 1 > "$FK/$w.c02"; [ "$w" = host ] && [ "$STAGE" = 1 ] && echo 1 > "$FK/vm.c02"; echo "$w setstage" >> "$FK/console"; echo ran ;;
			"console set gamehour to "*) echo "${a[4]}" > "$FK/hour"; echo "$w hour" >> "$FK/console"; echo ran ;;
			"console player.removeitem "*) hold "$w" "${a[2]}" "-${a[3]}"; echo "$w removeitem ${a[2]} ${a[3]}" >> "$FK/console"; echo ran ;;
			"console setpqv $REWARDS_QUEST $REWARDS_VAR 0") echo 0 > "$FK/$w.gwr"; echo "$w setpqv" >> "$FK/console"; echo ran ;;
			"console "*) echo "error: the fake's console has no '${c#console }'" ;;
			"walkto stop" | "lookat stop") echo stopped ;;
			"lookat "*" aim") echo 1 > "$FK/$w.aimed"; echo "looking at ${a[1]}" ;;
			lookat) echo "looking off=1 pitchOff=0 on=$REWARDS_NPC" ;;
			"walkto "*) echo 1 > "$FK/$w.walked"; echo "walking to ${a[1]}" ;;
			walkto) echo "not walking" ;;
			"pad off") echo off ;;
			"pad button a")
				if [ "$(fg "$w" menu)" = 1 ]; then press "$w" a
				elif [ "$(cat "$FK/$w.walked")" = 1 ] && [ "$(cat "$FK/$w.aimed")" = 1 ]; then
					fp "$w" menu 1; fp "$w" partner "$REWARDS_NPC"; fp "$w" current "$REWARDS_NPC"; fi_ "$w" talks; [ "${DEAF:-0}" = 1 ] || fi_ "$w" said
					if [ "${INBRANCH:-0}" = 1 ]; then rows "$w" "$REW_ROWS_ARMS"; else rows "$w" "$(top "$w")"; fi; echo -1 > "$FK/$w.hl"; echo none > "$FK/$w.picked"
				fi; echo "button a" ;;
			"pad button up" | "pad button down") [ "$(fg "$w" menu)" = 1 ] && press "$w" "${a[2]}"; echo "button ${a[2]}" ;;
			"pad button b") fp "$w" menu 0; fp "$w" partner 00000000; fp "$w" current 00000000; echo - > "$FK/$w.rows"; echo "button b" ;;
			where) echo "cell=0001A272 world=0001A26F pos=(29000,-2300,-2100) flags=0x00 graphSneak=0 menus=HUD_Menu$([ "$(fg "$w" menu)" = 1 ] && echo ,Dialogue_Menu) modal=0" ;;
			*) echo "error: the fake has no '$c'" ;;
		esac
	}
	doors_coc() { echo "both coc $1" >> "$FK/console"; pass "both: put in $1 with coc (console placement)" "$1"; }
	run() { local sd=$d/r$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init rt >/dev/null; "${@:2}"; a_summary ) 2>&1; }
	verdicts() { grep -oE '^(PASS|FAIL|WARN|RIG|RIGFAULT|HEAL) ' <<<"$1" | tr -d ' ' | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}'; }
	count() { grep -cE "$2" <<<"$1"; }

	# the pick: the highlight moved to the row, the pick read back
	fake 1; echo 1 > "$FK/host.c02"; o=$(run 1 talk_open host "$REWARDS_NPC"); o=$(run 2 rewards_choose host "$REWARDS_BRANCH" branch)
	t "choose: the branch, picked with the pad and read back" "$(verdicts "$o")$(cat "$FK/host.picked")" "PASS=1 0004B6FF:0004B71A"
	o=$(run 3 rewards_choose host "$REWARDS_VM_TOPIC" dagger)
	t "choose: ... then a weapon at its row, from the top" "$(verdicts "$o")$(cat "$FK/host.picked") $(held host "$REWARDS_VM_ITEM")" "PASS=1 0004B6FD:0004B704 1"
	fake 1 1 1; echo 1 > "$FK/host.c02"; run 4 talk_open host "$REWARDS_NPC" >/dev/null; o=$(run 5 rewards_choose host "$REWARDS_BRANCH" branch)
	t "choose: a menu that wraps picks another row: RIG, never a FAIL" "$(verdicts "$o")" "RIG=1 "
	fake 1; run 6 talk_open host "$REWARDS_NPC" >/dev/null
	t "choose: a row never shown is 1, no verdict (the caller says why)" "$(mkdir -p "$d/r7"; A_OUT=$d/r7; a_init rc >/dev/null; rewards_choose host "$REWARDS_BRANCH" branch >"$d/r7/out"; echo "$? $(grep -cE "^(PASS|FAIL|WARN|RIG)" "$d/r7/out")")" "1 0"
	# the branch's pick read from its choices shown: the plugin says no line for it (f13b live-13: the rows became the
	# weapons, playerLines= unchanged, picked=none); a menu already in the branch is passed with nothing pressed; a press
	# that takes nothing (live-14: said=0) is RIG naming said=
	fake 1; BQ=1; echo 1 > "$FK/host.c02"; run 8 talk_open host "$REWARDS_NPC" >/dev/null; o=$(run 9 rewards_choose host "$REWARDS_BRANCH" branch "$REWARDS_HOST_TOPIC")
	t "choose: a branch whose pick says no line passes once its choices are shown" "$(verdicts "$o")$(fg host playerLines)" "PASS=1 0"
	o=$(run 40 rewards_choose host "$REWARDS_HOST_TOPIC" sword); BQ=0
	t "choose: ... then the weapon" "$(verdicts "$o")$(held host "$REWARDS_HOST_ITEM")" "PASS=1 1"
	fake 1; INBRANCH=1; echo 1 > "$FK/host.c02"; run 41 talk_open host "$REWARDS_NPC" >/dev/null; o=$(run 42 rewards_choose host "$REWARDS_BRANCH" branch "$REWARDS_HOST_TOPIC"); INBRANCH=0
	t "choose: a menu already in the branch passes, nothing pressed" "$(count "$o" '^PASS .*already, nothing pressed')$(cat "$FK/host.hl")" "1-1"
	fake 1; DEAF=1; echo 1 > "$FK/host.c02"; run 43 talk_open host "$REWARDS_NPC" >/dev/null; o=$(run 44 rewards_choose host "$REWARDS_BRANCH" branch "$REWARDS_HOST_TOPIC"); DEAF=0
	t "choose: presses that take nothing are RIG naming said=" "$(count "$o" '^RIG .*no topic went after two tries.* said=0 ')" 1
	fake 1; BQ=1; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 45 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword); BQ=0
	t "way: with a branch that says no line, all pass" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	fake 1; DEAF=1; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 46 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword); DEAF=0
	t "way: no greeting is said before the picks, then RIG, no FAIL" "$(count "$o" 'said no greeting'),$(count "$o" '^RIG '),$(count "$o" '^FAIL ')" 1,1,0

	# the set-up
	fake 1 1 0 1 23; o=$(run 10 rewards_setup)
	t "setup: the hour set, the stage set by the host and made in the VM" "$(verdicts "$o")$(cat "$FK/hour") $(cat "$FK/vm.c02")" "PASS=3 10 1"
	t "setup: ... the host's console only" "$(grep -c '^vm ' "$FK/console")" 0
	fake 1 1 0 1 12; o=$(run 11 rewards_setup)
	t "setup: an hour within Eorlund's is kept" "$(cat "$FK/hour") $(grep -c hour "$FK/console")" "12 0"
	fake 1 0; o=$(run 12 rewards_setup)
	t "setup: a stage the session did not make in the VM is set by the VM's console, said as HEAL" "$(verdicts "$o")$(cat "$FK/vm.c02")" "HEAL=1 PASS=2 1"

	# each way
	fake 1; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 20 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: the host takes the sword, the VM is given it once: all pass" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	t "way: ... the swords held" "$(held host "$REWARDS_HOST_ITEM") $(held vm "$REWARDS_HOST_ITEM")" "1 1"
	o=$(run 21 rewards_way vm "$REWARDS_VM_TOPIC" "$REWARDS_VM_ITEM" dagger)
	t "way: the VM then takes the dagger (its own GotWeaponReward), the host is given it once: all pass" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	t "way: ... the daggers held" "$(held host "$REWARDS_VM_ITEM") $(held vm "$REWARDS_VM_ITEM")" "1 1"
	fake 0; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 22 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: never said fails the talker's say and the watcher's give" "$(count "$o" '^FAIL host: says'),$(count "$o" '^FAIL vm: its player is given')" 1,1
	fake 2; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 23 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: a second give fails (given=, the count)" "$(count "$o" '^FAIL vm: gave it once'),$(count "$o" '^FAIL vm: holds one more')" 1,1
	fake 3; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 24 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: the talker given its own back fails" "$(count "$o" '^FAIL host: holds one more'),$(count "$o" '^FAIL host: was given nothing')" 1,1
	fake 1 1 0 0; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 25 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: a fragment that gave nothing is RIG, nothing more judged" "$(count "$o" '^RIG '),$(count "$o" '^FAIL ')" 1,0
	fake 1; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; echo 1 > "$FK/host.gwr"; o=$(run 26 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: the branch closed (a weapon taken before) is a set-up fault naming the variable, no FAIL" "$(count "$o" "^RIGFAULT .*$REWARDS_VAR"),$(count "$o" '^FAIL ')" 1,0
	fake 1 1 1; echo 1 > "$FK/host.c02"; echo 1 > "$FK/vm.c02"; o=$(run 27 rewards_way host "$REWARDS_HOST_TOPIC" "$REWARDS_HOST_ITEM" sword)
	t "way: a wrong row picked is RIG, never a FAIL, nothing given" "$(count "$o" '^RIG '),$(count "$o" '^FAIL '),$(held host "$REWARDS_HOST_ITEM")" 1,0,0

	# the whole step: all well, and the world put back
	fake 1 1 0 1 22; hold host "$REWARDS_HOST_ITEM" 2; o=$(run 30 step_rewards)
	t "step: all well, no FAIL, RIG or WARN" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	t "step: ... each player given each weapon once, checked" "$(count "$o" '^PASS (host|vm): its player is given the')" 2
	t "step: ... what each held before, held again" "$(held host "$REWARDS_HOST_ITEM") $(held host "$REWARDS_VM_ITEM") $(held vm "$REWARDS_HOST_ITEM") $(held vm "$REWARDS_VM_ITEM")" "2 0 0 0"
	t "step: ... GotWeaponReward 0 again in both" "$(cat "$FK/host.gwr") $(cat "$FK/vm.gwr")" "0 0"
	t "step: ... back in the run's cell" "$(tail -1 "$FK/console")" "both coc $SMOKE_CELL"
	t "step: ... the reward never given by the console" "$(grep -c additem "$FK/console")" 0
	fake 0; o=$(run 31 step_rewards)
	t "step: with no reward shared it fails" "$( [ "$(count "$o" '^FAIL ')" -ge 2 ] && echo yes)" yes
	t "step: ... and still puts the world back" "$(held host "$REWARDS_HOST_ITEM") $(held vm "$REWARDS_VM_ITEM") $(cat "$FK/host.gwr") $(cat "$FK/vm.gwr")" "0 0 0 0"

	# the step is wired into the harness: after talk, before final, a session step, in the default run, never re-run
	t "rewards is a step, after talk, before final" "$(case " $STEPS " in *" talk "*"rewards "*"final "*) echo yes;; esac)" yes
	t "rewards needs a session" "$(case " $SESSION_STEPS " in *" rewards "*) echo yes;; esac)" yes
	t "rewards runs by default" "$(case " $OPTIN_STEPS " in *" rewards "*) echo no;; *) echo yes;; esac)" yes
	t "rewards has its line" "$([ -n "${STEP_INFO[rewards]:-}" ] && echo yes)" yes
	t "rewards is sourced by the harness" "$(declare -F step_rewards >/dev/null && grep -q 'steps/rewards.sh' "$(dirname "${BASH_SOURCE[0]}")/../steps.sh" && echo yes)" yes
	t "rewards is not run twice (it sets stages for good)" "$(grep -qE 'RERUN_STEPS=.*rewards' "$(dirname "${BASH_SOURCE[0]}")/../smoke.sh" && echo yes || echo no)" no
	[ $bad -eq 0 ] && echo "rewards.sh selftest: all ok" || echo "rewards.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
