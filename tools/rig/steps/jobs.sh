#!/bin/bash
# steps/jobs.sh: the rig step `jobs` (protocol 36, docs/DESIGN.md "Quests", "Runs and aliases"), sourced by steps.sh. A
# radiant job and a shared quest the host's game starts run in the VM's game as the host's run, started there with the
# references and locations the host's aliases hold (not forced in after); their stages go both ways; the host's stop of
# the job stops it in the VM, and the job begun again is a new run; a VM that joins again takes the job its game runs as
# the host's run; a radiant job the VM's game starts on its own stays its own; a job whose location the Story Manager's
# event names starts in the VM at the host's location. Not run in a game yet.
#
#   step_jobs                                  the step (in the default run, after quests, before clock)
#   bash tools/rig/steps/jobs.sh selftest      the step's reading and its checks with both games faked (CI runs it)
#
# What it does (the replies are the plugin's dev commands `quests`, `quests runpick <radiant|shared> <n> [plain|loc|event]`,
# `quests start <quest> [here]`, `quests run <quest>` and `quest <quest>`):
#   1. Both games say quest runs (`quests` has runs=), and whether this game can share locations: where a location
#      alias's record keeps its location (locSlot=) and whether the quests' location maps read as they must (locMap=
#      verified). Either missing is a WARN, named, and the location legs (6, 7) are not run.
#   2. A radiant job: the host's `quests runpick radiant <n>` names one that a console start can begin (a reference alias
#      filled by its conditions; no alias, reference or location, that needs the Story Manager's event); the first that
#      runs in neither game is taken. The host starts it with `quests start` (the engine's own start, as the Story Manager
#      starts a job: the input, said). A pick the engine would not start there (running=1 is its start done: the
#      engine's start flag cleared), or whose start-up stops it again within JOBS_SETTLE (it never ran: no start event,
#      no run), is stopped and passed over for the next, JOBS_PICKS of them (RIG after). Within JOBS_WAIT the host
#      says the run with its aliases' references (live=1, fills= not -), and the VM runs the job as the host's run
#      (phase=running, running=1) with every reference the host's aliases hold held by its own (refSame=1: the
#      references; its locations are the location legs' and may stay its own pick where a game cannot read them), its
#      plugin log saying "Quests: started <quest> here for the host's run ...: starting". The start itself took them,
#      not the forcing every 2 s after (the start checks): the VM's start gave every reference the host said (atStart=
#      equal to the host's refs=; a WARN when the rest were not loaded in the VM), its log says so with N > 0 ("with N of
#      its aliases given the host's references"), and no reference its start gave had to be forced after it ran
#      (missed=0).
#   3. Its stages both ways: the host sets the next stage (console setstage), the VM makes it from the session's word;
#      the VM sets the next, the host makes it (steps/quests.sh's leg: made=, and the plugin log's line).
#   4. The host stops the job (console stopquest: the input): within JOBS_WAIT it stops in the VM and its run ends there
#      (stopsMade= or endedHere= up: stopped there, or stopped there on its own by then; its log "Quests: stopped
#      <quest> here" or "<quest> stopped here on its own"), and the VM's session word on it is gone (session=-).
#   5. The host starts the job again: a new run (run= higher, read once it moved on: the host's game begins the run
#      on the frame after the engine says the start), and the VM runs it again as that run, started with the
#      host's references (the start checks).
#   6. The VM leaves and joins again while the job runs in both: it takes the job as the host's run (runsAdopted= up,
#      its log "Quests: <quest> ran here already: it is the host's run"), with the host's references. The host stops the
#      job after (it runs in neither game for the rest of the run).
#   7. A radiant job the VM starts (`quests start`): JOBS_QUIET later it does not run in the host's game, and the VM's
#      `quests run` says it is no run of the session's (phase=none). The VM stops it after.
#   8. A radiant job with a location alias its conditions fill (`quests runpick radiant <n> loc`: each game may find
#      another location): the host starts it, the VM runs it as the host's run with the host's location (the start
#      checks with locations: the host says locs= at least 1, the VM's start gave every one, locAtStart=, and its
#      location aliases hold the host's, locSame=1). None in the load order, or none the engine starts, is a WARN.
#   9. A radiant job whose location only the Story Manager's event fills (`quests runpick radiant <n> event`; a bounty,
#      a guild's job): the host starts it at its player's location (`quests start <quest> here`: the location given to
#      its event's alias, as the event would), and the VM, which has no event, starts it as the host's run at the host's
#      location (the start checks with locations). None the engine starts where the players stand is a WARN.
#  10. A shared quest the host starts (`quests runpick shared <n>`, `quests start`): the VM runs it as the host's run
#      with the host's references (the start checks), and its stages go both ways (3). It stays started for the rest of
#      the run.
#  11. The counts: a start for a run the VM's game would not make (startFailed=), one it could not try (cannotStart=: an
#      alias only the event fills had nothing to take), a run given up (runsGaveUp=), a reference not loaded when forced
#      (notLoaded=, distinct references), a location apart while it ran (locApart=) and a location map value that is no
#      location (locUnread=) are WARNs, named. The report line has the stop and orphan counts, offmain= (console
#      commands run off the game's main thread, the plugin's one count) and lastStartThread= (which thread the starts ran on).
#  12. (after 6, while the job runs in both) The job's end: the host sets its last stage (console setstage: the input),
#      which completes and stops it there, the stage and the stop in one frame. The VM makes that stage from the
#      session's word before the job stops there (its log: "made <quest> stage <s>", then its stop), reads it completed
#      when the host does, and the host held its stop until its stages and end were said (stopsHeld= up). A last stage
#      that does not stop the job in the host is a WARN, and the console stops it.
#  13. (after 12) A friend's load: a new radiant job the host starts runs in the VM (the start checks); the VM saves with
#      it running ($SAVE_NAME), the host stops it (it stops in the VM), the VM loads that save: the job comes back from the
#      save, and within JOBS_WAIT + 10 s the VM stops it there (orphansStopped= up, its log "stopped <quest> here: it ran
#      for a run of the host's").
#
#   step_jobsreset                             the step `jobsreset` (last of the default run, before final)
# The host's world new mid-job: the host starts a radiant job, the VM runs it as the host's run (the start checks); the
# host's game goes to the main menu (`mainmenu`: the input) and back into a new world with coc (console placement; no save
# is loaded, so no_host_load still holds), as when the host loads a save from before the job. Both stay in the session,
# the VM hears the host's world is new, and within JOBS_WAIT + 10 s it stops the job (orphansStopped=, its log). Last
# before final: the host's world after it is a new one. Not run in a game yet.

JOBS_WAIT=${JOBS_WAIT:-20}    # s: a run to reach the VM and its quest to run there with the host's references (START_WAIT is 10 s)
JOBS_QUIET=${JOBS_QUIET:-8}   # s: how long a game's own job is watched for not reaching the other game
JOBS_TRIES=${JOBS_TRIES:-30}  # `quests runpick <class> <n>`: how many to look through for one that runs in neither game
JOBS_PICKS=${JOBS_PICKS:-5}   # picks the engine would not start in the game that starts it, before the step gives up (RIG)
JOBS_SETTLE=${JOBS_SETTLE:-3}  # s: a job the step started must still run this long after (its start-up may stop it again)
JOBS_REPICK=0                 # 1 while a job that ends itself is passed over for the next (jobs_go), not a RIG
JOBS_SKIP=""                  # the quests picked already in this run (passed over by the next pick)
JOBS_SELFEND=""               # jobs seen ending on their own scripts while a run held them: passed over by every later
                              # pick (jobsreset's too), as a leg that needs the job to run on can't tell that end from ours
JOBS_LOCS=0                   # 1 when both games can share locations (step 1)
JOBS_B0=0                     # the VM's log lines saying it started JOB for the host's run, before the host started it
JOBS_N0=0                     # ... saying so with N > 0 references given

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# jobs_refs <fills>: the aliases that hold a reference of the load order ("alias:XXXXXXXX"), by alias, one space after each
jobs_refs() { tr ',' '\n' <<<"$1" | grep -E '^[0-9]+:[0-9A-F]{8}$' | sort -t: -k1,1n | tr '\n' ' '; }
# jobs_locs <fills>: the aliases that hold a location ("alias:LXXXXXXXX"), by alias, one space after each
jobs_locs() { tr ',' '\n' <<<"$1" | grep -E '^[0-9]+:L[0-9A-F]{8}$' | sort -t: -k1,1n | tr '\n' ' '; }
# jobs_stages_after <quest reply>: the quest's stages past its current one, ascending, one space after each
jobs_stages_after() {
	local cur s; cur=$(field current "$1"); is_num "$cur" || cur=0
	for s in $(quests_sorted "$(field stages "$1")"); do [ "$s" -gt "$cur" ] && echo -n "$s "; done
}

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

jobs_q() { dc "$1" "quests run $2"; }
jobs_line() { jobs_q "$1" "$2" | cut -c1-200; }
jobs_running() { [ "$(field running "$(jobs_q "$1" "$2")")" = 1 ]; }
jobs_still() { [ "$(field running "$(jobs_q "$1" "$2")")" = 0 ]; }
# jobs_said <who>: the host says the quest's run, with its aliases' references
jobs_said() { local r; r=$(jobs_q host "$1"); [ "$(field live "$r")" = 1 ] && [ -n "$(field fills "$r")" ] && [ "$(field fills "$r")" != - ]; }
# jobs_ours <quest>: the VM runs it as the host's run, every reference the host's aliases hold held by its own (refSame=:
# the references alone; locations are checked by the location legs, locSame=, and only where both games read them)
jobs_ours() { local r; r=$(jobs_q vm "$1"); [ "$(field phase "$r")" = running ] && [ "$(field running "$r")" = 1 ] && [ "$(field refSame "$r")" = 1 ]; }
# jobs_count <who> <field>: a count of that game's `quests`
jobs_count() { field "$2" "$(dc "$1" quests)"; }

jobs_status() {
	local s; s=$(dc "$1" quests)
	if is_num "$(field runs "$s")"; then pass "$1: says quest runs" "runs=$(field runs "$s") runsSent=$(field runsSent "$s") runsHeard=$(field runsHeard "$s")"; return 0; fi
	rig_broken game "$1: says quest runs" "no runs= in its quests reply (a build before protocol 36?): $(cut -c1-120 <<<"$s")"; return 1
}

# jobs_loc_status <who>: that game can share locations (locSlot= found, locMap=verified); 1 when not (a WARN)
jobs_loc_status() {
	local s slot map; s=$(dc "$1" quests); slot=$(field locSlot "$s"); map=$(field locMap "$s")
	if [ -n "$slot" ] && [ "$slot" != none ] && [ "$map" = verified ]; then
		pass "$1: reads and writes quests' locations" "locSlot=$slot locMap=$map locChecked=$(field locChecked "$s")"; return 0
	fi
	warn "$1: reads and writes quests' locations" "locSlot=${slot:-?} locMap=${map:-?} locChecked=$(field locChecked "$s"): a run's locations stay each game's own pick (the location legs are not run)"
	return 1
}

# jobs_given_pat <quest>: the VM's log line of a start for the run that gave N > 0 of the host's references
jobs_given_pat() { echo "Quests: started $1 here for the host.s run [0-9]+ with [1-9][0-9]* of its aliases given the host.s references"; }
jobs_started_pat() { echo "Quests: started $1 here for the host.s run .*: starting"; }
jobs_adopted_pat() { echo "Quests: $1 ran here already: it is the host.s run"; }

# jobs_pick <class> <who> [mode]: the editor ID of a quest of the class that game's `quests runpick` names (plain, loc or
# event), running in neither game and not picked before in this run; 1 when there is none
jobs_pick() {
	local n r name mode=${3:-plain}
	for ((n = 0; n < JOBS_TRIES; n++)); do
		r=$(dc "$2" "quests runpick $1 $n $mode")
		[[ $r == quest=* ]] || return 1
		name=$(field quest "$r")
		case " $JOBS_SKIP $JOBS_SELFEND " in *" $name "*) continue ;; esac
		jobs_still host "$name" && jobs_still vm "$name" || continue
		echo "$name"; return 0
	done
	return 1
}

# jobs_begin <class> <who> [mode] [start: "" or here] [soft]: JOB = a quest of the class that game started (quests start
# [here]), running there; JOBS_B0/JOBS_N0 the VM's start lines of it before. A pick the engine would not start is stopped
# and passed over for the next. With soft, none found or started is a WARN (a load order or a place without one), not RIG.
jobs_begin() {
	local cls=$1 who=$2 mode=${3:-plain} at=${4:-} soft=${5:-} tries q r what
	what="a $cls quest${mode:+ ($mode)}"
	for ((tries = 0; tries < JOBS_PICKS; tries++)); do
		if ! q=$(jobs_pick "$cls" "$who" "$mode"); then
			if [ -n "$soft" ]; then
				warn "$who: $what that runs in neither game" "none in its first $JOBS_TRIES picks (passed over:${JOBS_SKIP:- none}; $(dc "$who" "quests runpick $cls 0 $mode" | cut -c1-80)): the leg is not run"
			else
				rig_fault state "$who: $what that runs in neither game" "none in its first $JOBS_TRIES picks (passed over:${JOBS_SKIP:- none}; $(dc "$who" "quests runpick $cls 0 $mode" | cut -c1-80))"
			fi
			return 1
		fi
		JOBS_SKIP="$JOBS_SKIP $q"
		JOBS_B0=$(quests_said vm "$(jobs_started_pat "$q")"); JOBS_N0=$(quests_said vm "$(jobs_given_pat "$q")")
		r=$(dc "$who" "quests start $q${at:+ $at}")
		[[ $r == quest=* ]] || { rig_broken input "$who: starts $q (quests start${at:+ $at}: the input)" "replied '$r'"; return 1; }
		# running= is the engine's start done (the plugin reads its start flag, cleared as the start event goes); a quest
		# whose start-up stops it again ran for a moment only (no start event, no run): it must still run JOBS_SETTLE later
		if wait_until 10 jobs_running "$who" "$q" && { sleep "$JOBS_SETTLE"; jobs_running "$who" "$q"; }; then
			JOB=$q
			echo "     $what: $q, started by the $who's game (quests start${at:+ $at}: the engine's own start, as the Story Manager starts a job)"
			pass "$who: starts $what: $q (quests start${at:+ $at}: the input)" "$(jobs_line "$who" "$q" | cut -c1-120)"
			return 0
		fi
		echo "     $q: the engine would not start it in the $who's game, or its start-up stopped it again (its aliases may not fill where the players stand): the next pick"
		dc "$who" "console stopquest $q" >/dev/null
	done
	if [ -n "$soft" ]; then
		warn "$who: starts $what" "$JOBS_PICKS picks the engine would not start where the players stand:$JOBS_SKIP (the leg is not run)"
	else
		rig_fault input "$who: starts $what" "$JOBS_PICKS picks the engine would not start:$JOBS_SKIP"
	fi
	return 1
}

# _jobs_selfended <quest>: the VM ran the radiant job as the host's present run and its own scripts stopped it there (its
# phase=ended for that run, its log's own-stop line)
_jobs_selfended() {
	local v; v=$(jobs_q vm "$1")
	[ "$(field phase "$v")" = ended ] && [ "$(field run "$v")" = "$(field run "$(jobs_q host "$1")")" ] && _jobs_said vm "$(jobs_ownstop_pat "$1")" 1
}
# _jobs_overboth <quest>: the host's run is over (live=0), and the VM ran the job as that run and stopped it at its end
# with the host's (its log's run line and end line): a job that ends itself in seconds, over in both games before every
# reference it names was loaded in the VM (refSame=1 needs them all held)
_jobs_overboth() {
	[ "$(field live "$(jobs_q host "$1")")" = 0 ] && _jobs_said vm "Quests: $1 runs here as the host.s run" 1 &&
		_jobs_said vm "Quests: $1 stopped here on its own at its end" 1
}
# jobs_follows <quest> <before: the VM's log lines> <pattern>: the host says the run with its references, and the VM runs
# the quest as the host's run with them, its log saying how (a start for the run, or taking the one it ran already)
jobs_follows() {
	local quest=$1 before=$2 pat=$3 lines
	if wait_until "$JOBS_WAIT" jobs_said "$quest"; then pass "host: says $quest's run and its aliases' references" "$(jobs_line host "$quest" | cut -c1-160)"
	else fail "host: says $quest's run and its aliases' references" "$(jobs_line host "$quest")"; return 1; fi
	if wait_until "$JOBS_WAIT" jobs_ours "$quest"; then pass "vm: runs $quest as the host's run, its aliases holding the host's references" "vm: $(jobs_line vm "$quest" | cut -c1-160)"
	elif _jobs_selfended "$quest"; then
		# phase=ended for a radiant job is only QuestRunRules::Follower::StoppedHere: it ran in the VM as this run (started
		# there for it) and the VM's game stopped it with no stop of the mod's (its own scripts). f10 run A's jobsreset: CR12
		# at a Dawnguard location. The pick's doing, not the mod's: passed over by every later pick.
		jobs_selfend "$quest" "it ran in the VM for the host's run and its own scripts stopped it there"
		# stopped in the VM alone while the host's runs on is never passed over: it may be ours
		[ "$JOBS_REPICK" = 1 ] && [ "$(field live "$(jobs_q host "$quest")")" = 0 ] && return 2
		rig_fault state "vm: runs $quest as the host's run, its aliases holding the host's references" "it ran there and its own scripts stopped it (its log: '$quest stopped here by its own scripts'): vm: $(jobs_line vm "$quest" | cut -c1-120)"; return 1
	elif _jobs_overboth "$quest"; then
		# gate030o: MQGreybeardCall ran 11 s (stage 10, then 200 and its stop by its own scripts) in both games; two of the
		# references it names were not loaded in the VM yet (forced once they are), so refSame=1 never came before its end.
		# The pick's doing: passed over by every later pick.
		jobs_selfend "$quest" "it ended itself in both games before every reference it names was loaded in the VM"
		[ "$JOBS_REPICK" = 1 ] && return 2
		rig_fault state "vm: runs $quest as the host's run, its aliases holding the host's references" "it ran there as the host's run and ended itself in both games within $JOBS_WAIT s, before every reference was loaded there: vm: $(jobs_line vm "$quest" | cut -c1-120)"; return 1
	else fail "vm: runs $quest as the host's run, its aliases holding the host's references" "vm: $(jobs_line vm "$quest"); host: $(jobs_line host "$quest" | cut -c1-120)"; return 1; fi
	lines=$(quests_said vm "$pat")
	if is_num "$lines" && [ "$lines" -gt "${before:-0}" ]; then pass "vm: $quest runs there by the host's run (not by its own start)" "its log: '$pat'"
	else fail "vm: $quest runs there by the host's run (not by its own start)" "log lines '$pat': ${before:-?}->$lines"; fi
}

# jobs_start_checks <quest> <locations: 0 or 1>: the VM's start for the run took the host's references (and locations)
# itself: not the forcing every 2 s after it ran (that makes refSame=1 whatever the start did)
jobs_start_checks() {
	local q=$1 locs=$2 h v refs at nl lines hl vl
	h=$(jobs_q host "$q"); v=$(jobs_q vm "$q")
	refs=$(field refs "$h"); at=$(field atStart "$v"); nl=$(field notLoadedAtStart "$v")
	expect_eq "vm: started $q itself for the host's run (startedHere=)" "$(field startedHere "$v")" 1
	if ! is_num "$refs" || [ "$refs" -eq 0 ]; then
		warn "host: $q's aliases hold references of the load order to give" "refs=${refs:-?} fills=$(field fills "$h"): nothing for the VM's start to take"
	else
		# proof: refs is a number above 0 here
		if [ "$at" = "$refs" ]; then pass "vm: its start gave every reference the host's aliases hold (atStart=)" "atStart=$at refs=$refs"
		elif is_num "$at" && is_num "$nl" && [ $((at + nl)) -ge "$refs" ]; then
			warn "vm: its start gave every reference the host's aliases hold (atStart=)" "atStart=$at of refs=$refs: $nl not loaded in the VM at its start (forced once loaded)"
		else fail "vm: its start gave every reference the host's aliases hold (atStart=)" "atStart=${at:-?} refs=$refs: $(cut -c1-160 <<<"$v")"; fi
		lines=$(quests_said vm "$(jobs_given_pat "$q")")
		if is_num "$lines" && [ "$lines" -gt "${JOBS_N0:-0}" ]; then pass "vm: its log says its start gave the host's references (N > 0)" "'$(jobs_given_pat "$q")'"
		else fail "vm: its log says its start gave the host's references (N > 0)" "lines ${JOBS_N0:-?}->${lines:-?}"; fi
	fi
	expect_eq "vm: no reference its start gave had to be forced after it ran (missed=)" "$(field missed "$v")" 0
	[ "$locs" = 1 ] || return 0
	hl=$(field locs "$h"); vl=$(field locAtStart "$v")
	if is_num "$hl" && [ "$hl" -gt 0 ]; then pass "host: says $q's locations" "locs=$hl fills=$(field fills "$h" | cut -c1-80)"
	else fail "host: says $q's locations" "locs=${hl:-?} fills=$(field fills "$h"): its location aliases were not read"; fi
	expect_eq "vm: its start gave every location the host's aliases hold (locAtStart=)" "$vl" "$hl"
	expect_eq "vm: $q's location aliases hold the host's locations (locSame=)" "$(field locSame "$v")" 1
}

# jobs_go <class> <locations: 0 or 1> <mode...>: the host starts a job (jobs_begin) and the VM runs it as the host's run
# (jobs_start_leg). One whose own scripts end it in both games before the VM held every reference is no job to test
# with: a WARN names it and why, and the next is picked, so the legs after it are made (three rounds began with MQGreybeardCall, which ends
# itself in 11 s, and made none of the stage, stop, new run and rejoin legs). JOB: the job (empty: none started).
jobs_go() {
	local cls=$1 locs=$2 n rc; shift 2
	for ((n = 0; n < JOBS_PICKS; n++)); do
		JOB=""; jobs_begin "$cls" host "$@" || { JOB=""; return 1; }
		JOBS_REPICK=1; jobs_start_leg "$JOB" "$locs"; rc=$?; JOBS_REPICK=0
		[ "$rc" = 2 ] || return "$rc"
		warn "both: $JOB runs on, a job to test with" "skipped for the next pick: its own scripts ended it in both games; host: $(jobs_line host "$JOB" | cut -c1-120); vm: $(jobs_line vm "$JOB" | cut -c1-160); its log: $(log_since_mark vm "Quests: $JOB (runs|stopped) here" | tail -2 | cut -c1-160 | tr '\n' ' ')"
		dc host "console stopquest $JOB" >/dev/null
	done
	JOB=""
	rig_fault state "host: starts a $cls job that runs on" "$JOBS_PICKS in a row ended themselves:$JOBS_SELFEND"
	return 1
}

# jobs_start_leg <quest> <locations: 0 or 1>: the VM runs the quest the host started as the host's run, started there for
# it with the host's references (and locations)
jobs_start_leg() {
	jobs_follows "$1" "$JOBS_B0" "$(jobs_started_pat "$1")" || return $?
	jobs_start_checks "$1" "$2" || return 1
}

# jobs_stage_legs <quest>: the quest's next stage set by the host and made in the VM, then the next by the VM, made in the
# host (steps/quests.sh's leg)
jobs_stage_legs() {
	local quest=$1
	# shellcheck disable=SC2206
	QSTAGES=($(jobs_stages_after "$(dc host "quest $quest")"))
	jobs_next "$quest" "the host's" && quests_leg host "$quest" "$QNEXT" || return 1
	jobs_next "$quest" "the VM's" && quests_leg vm "$quest" "$QNEXT"
}
# jobs_next <quest> <whose>: quests_take; a WARN when none is left. A job's stages are the engine's pick, not the rig's: a
# job that sets its own (MQGreybeardCall ends itself once its call is heard) or has one stage after its start
# (MG02MonkSceneQuest: 0 and 200) leaves none for a way, which is the quest, not a rig that failed (gate030n: both were
# RIG, in every gate)
jobs_next() {
	quests_take "$1" && return 0
	warn "both: $1 has a stage left to set ($2)" "none left: the quest's own scripts set the rest of its stages, or it has no more ($(dc host "quest $1" | grep -o 'stages=[^ ]*\|done=[^ ]*' | tr '\n' ' ')): that way is not tried with this job"
	return 1
}

# jobs_stop_leg <job>: the host stops the radiant job; it stops in the VM, and the VM's session word on it goes
jobs_stop_leg() {
	local job=$1 stops0 ended0 stops1 ended1 pat before own
	stops0=$(jobs_count vm stopsMade); ended0=$(jobs_count vm endedHere)
	pat=$(jobs_stop_pat "$job"); before=$(quests_said vm "$pat")
	# a job whose own scripts end it (MQGreybeardCall) may have stopped in the VM before the host's stop: the run still ends
	# there on the stop (the plugin's kEnd: endedHere=), said once the stop is heard, not at once
	own=$(quests_said vm "$(jobs_ownstop_pat "$job")")
	# a job whose own scripts end it may have ended in the host before the stop too (f10 run A: MQGreybeardCall set the
	# rest of its stages itself, then stopped in both games): the host's run is over with nothing to stop, and the VM ends
	# its run for that end (kEnd or kStop, said in its log since the step began). That is the leg made: it ended itself.
	if jobs_still host "$job"; then
		if wait_until "$JOBS_WAIT" _jobs_said vm "$pat" 1; then
			pass "vm: ended the run when $job ended itself in the host before its stop (nothing left to stop)" "$(quests_said vm "$pat") end line(s); $(jobs_line vm "$job" | cut -c1-100)"
			expect_eq "vm: the session's word on the run that ended is gone" "$(field session "$(dc vm "quest $job")")" -
		else
			fail "vm: ended the run when $job ended itself in the host before its stop" "no '$pat' in its log: $(jobs_line vm "$job")"
		fi
		jobs_selfend "$job" "it ended in the host on its own before the host's stop"
		return 0
	fi
	jobs_still vm "$job" && echo "     vm: $job runs no more there before the host's stop (${own:-0} own-stop lines: its own scripts ended it first)"
	quests_run "host: stops $job (console stopquest: the input)" host "console stopquest $job" ran || return 1
	wait_until 10 jobs_still host "$job" || { rig_fault input "host: stops $job (console stopquest: the input)" "it still runs: $(jobs_line host "$job")"; return 1; }
	if wait_until "$JOBS_WAIT" jobs_still vm "$job"; then pass "vm: $job stops there when the host's stops" "$(jobs_line vm "$job" | cut -c1-120)"
	else fail "vm: $job stops there when the host's stops" "$(jobs_line vm "$job")"; return 1; fi
	# the run ends there either way (QuestRunRules::Follower::Due): the VM stops the job (kStop: stopsMade=), or the job
	# had stopped there on its own by then (kEnd: endedHere=: a job whose own scripts end it, as MQGreybeardCall's do)
	wait_until "$JOBS_WAIT" _jobs_runended "$stops0" "$ended0"
	stops1=$(jobs_count vm stopsMade); ended1=$(jobs_count vm endedHere)
	if is_num "$stops0" && is_num "$ended0" && is_num "$stops1" && is_num "$ended1"; then
		expect_ge "vm: ended the run for the host's stop (stopsMade= + endedHere=)" $((stops1 + ended1)) $((stops0 + ended0 + 1))
		echo "     vm: stopsMade=$stops0->$stops1 endedHere=$ended0->$ended1 norun=$(jobs_count vm norun)"
		[ "$ended1" -gt "$ended0" ] && jobs_selfend "$job" "it stopped in the VM on its own before the host's stop reached it"
	else fail "vm: ended the run for the host's stop (stopsMade= + endedHere=)" "stopsMade=${stops0:-?}->${stops1:-?} endedHere=${ended0:-?}->${ended1:-?}: $(dc vm quests | cut -c1-120)"; fi
	expect_ge "vm: its log says $job stopped there for the host's stop" "$(quests_said vm "$pat")" $((${before:-0} + 1))
	expect_eq "vm: the session's word on the run that ended is gone" "$(field session "$(dc vm "quest $job")")" -
}

# jobs_selfend <job> <why>: the job ends on its own scripts (MQGreybeardCall stops itself once its call is heard): no
# later pick takes it
jobs_selfend() {
	case " $JOBS_SELFEND " in *" $1 "*) return 0 ;; esac
	JOBS_SELFEND="$JOBS_SELFEND $1"
	echo "     $1: $2: a job that ends itself, passed over by every later pick"
}

# jobs_rejoin_pick <job>: the rejoin leg with the job, or, when it ends itself (it would end in the host while the VM is
# out), with another radiant job the host starts for it (stopped after)
jobs_rejoin_pick() {
	local job=$1 other
	case " $JOBS_SELFEND " in *" $job "*) ;; *) jobs_rejoin_leg "$job"; return ;; esac
	echo "     $job ends itself: the rejoin is made with another radiant job"
	jobs_still host "$job" || dc host "console stopquest $job" >/dev/null
	jobs_begin radiant host plain "" soft || return 1
	other=$JOB
	jobs_start_leg "$other" 0 && jobs_rejoin_leg "$other"
	jobs_still host "$other" || dc host "console stopquest $other" >/dev/null
}

# jobs_again_leg <job>: the host starts the job again: a new run, and the VM runs it as that run, started for it
jobs_again_leg() {
	local job=$1 run0 run1 r
	run0=$(field run "$(jobs_q host "$job")")
	JOBS_B0=$(quests_said vm "$(jobs_started_pat "$job")"); JOBS_N0=$(quests_said vm "$(jobs_given_pat "$job")")
	r=$(dc host "quests start $job")
	[[ $r == quest=* ]] || { rig_broken input "host: starts $job again (quests start: the input)" "replied '$r'"; return 1; }
	wait_until 10 jobs_running host "$job" || { rig_fault input "host: starts $job again (quests start: the input)" "the engine would not: $(jobs_line host "$job")"; return 1; }
	# the host's game begins the run as it hears the start's event (on its next frame after the engine's start is done):
	# read once its number moved on, not at the first running=1
	wait_until "$JOBS_WAIT" _jobs_newrun "$job" "$run0"
	run1=$(field run "$(jobs_q host "$job")")
	if is_num "$run0" && is_num "$run1" && [ "$run1" -gt "$run0" ]; then pass "host: $job begun again is a new run" "run $run0 -> $run1"
	else fail "host: $job begun again is a new run" "run $run0 -> $run1"; fi
	jobs_start_leg "$job" 0 || return 1
	expect_eq "vm: runs it as the new run" "$(field run "$(jobs_q vm "$job")")" "$run1"
}

# jobs_rejoin_leg <job>: the VM leaves and joins again while the job runs in both; it takes the job as the host's run
jobs_rejoin_leg() {
	local job=$1 adopted0 r before
	adopted0=$(jobs_count vm runsAdopted)
	before=$(quests_said vm "$(jobs_adopted_pat "$job")")
	r=$(dc vm 'session leave'); [[ $r == left* ]] || { fail "vm: leaves" "$r"; return 1; }
	gone_from host || fail "host: the VM's stand-in goes when it leaves" "$(dc host standins | cut -c1-160)"
	if r=$(vm_join) && wait_until 90 joined_both; then pass "vm: joins again" "$(dc vm 'session status' | cut -c1-80)"; else fail "vm: joins again" "$r"; return 1; fi
	# a job whose own scripts end it (MQGreybeardCall stops itself once its call is heard) may end in the host while the
	# VM is out: then there is no run left to take (the host's live=0), the pick's doing, not the mod's
	if jobs_still host "$job"; then
		jobs_selfend "$job" "it ended in the host on its own while the VM was out"
		rig_fault state "host: $job still runs after the VM joined again" "it ended in the host on its own while the VM was out: $(jobs_line host "$job" | cut -c1-120); its log: $(log_since_mark host "Quests: .*$job" | tail -2 | cut -c1-140 | tr '\n' '|')"
		return 1
	fi
	jobs_follows "$job" "$before" "$(jobs_adopted_pat "$job")" || return 1
	if is_num "$adopted0"; then expect_ge "vm: took the job its game ran as the host's run (runsAdopted=)" "$(jobs_count vm runsAdopted)" $((adopted0 + 1))
	else fail "vm: took the job its game ran as the host's run (runsAdopted=)" "no runsAdopted= before: $(dc vm quests | cut -c1-120)"; fi
}

# jobs_own_leg: a radiant job the VM starts stays its own: it does not run in the host's game, and is no run of the
# session's in the VM's
jobs_own_leg() {
	local job
	jobs_begin radiant vm || return 1
	job=$JOB
	sleep "$JOBS_QUIET"
	if jobs_still host "$job"; then pass "host: the VM's own job $job does not run here" "$(jobs_line host "$job" | cut -c1-120)"
	else fail "host: the VM's own job $job does not run here" "$(jobs_line host "$job")"; fi
	expect_eq "vm: its own job is no run of the session's" "$(field phase "$(jobs_q vm "$job")")" none
	dc vm "console stopquest $job" >/dev/null
}

# jobs_loc_leg <mode: loc or event>: a radiant job with a location the host's game picks (by conditions, or given to its
# event's alias at the host's place) runs in the VM at the host's location, started there for the run; stopped after
jobs_loc_leg() {
	local mode=$1 at="" job
	[ "$mode" = event ] && at=here
	jobs_begin radiant host "$mode" "$at" soft || return 0
	job=$JOB
	jobs_start_leg "$job" 1
	dc host "console stopquest $job" >/dev/null
	wait_until "$JOBS_WAIT" jobs_still vm "$job" || fail "vm: $job stops there when the host's stops" "$(jobs_line vm "$job")"
}

# jobs_order <who> <first pattern> <then pattern>: 0 when that game's log has a line of the first pattern since the run's
# mark, and the last one of them comes before the last line of the second (the stage made, then the job stopped)
jobs_order() {
	local a b
	a=$(log_since_mark "$1" "$2|$3" | grep -nE -- "$2" | tail -1 | cut -d: -f1)
	b=$(log_since_mark "$1" "$2|$3" | grep -nE -- "$3" | tail -1 | cut -d: -f1)
	is_num "$a" && is_num "$b" && [ "$a" -lt "$b" ]
}
jobs_stop_pat() { echo "Quests: (stopped $1 here|$1 stopped here on its own)"; }
# jobs_ownstop_pat <quest>: the VM's log line of a job it ran for a run of the host's that its own scripts stopped (no stop of ours)
jobs_ownstop_pat() { echo "Quests: $1 stopped here by its own scripts while it ran for a run of the host.s"; }

# jobs_end_leg <job>: the host sets the job's last stage, which ends it there (its fragment completes and stops it: a
# stage and the stop in one frame); the VM makes that stage from the session's word before the job stops there, and
# reads it completed when the host does. The host's stop goes out after its stages and end (the stop held, stopsHeld=).
# A last stage that does not stop the job in the host is a WARN, and the console stops it (the stop leg's input).
jobs_end_leg() {
	local job=$1 r top cur made0 held0 ended0 self=1 hc vc mpat
	r=$(dc host "quest $job"); top=$(quests_sorted "$(field stages "$r")" | tr ' ' '\n' | grep -E '^[0-9]+$' | tail -1); cur=$(field current "$r")
	if ! is_num "$top" || ! is_num "$cur" || [ "$top" -le "$cur" ]; then
		warn "host: $job has a last stage past its current one to end it" "stages=$(field stages "$r") current=$cur: the end leg is not run"; return 0
	fi
	mpat="Quests: made $job stage $top here"
	made0=$(quests_said vm "$mpat"); held0=$(jobs_count host stopsHeld); ended0=$(jobs_count vm endedHere)
	quests_run "host: sets $job's last stage $top (console setstage: the input)" host "console setstage $job $top" ran || return 1
	if wait_until 10 jobs_still host "$job"; then pass "host: $job stops itself at its last stage $top" "$(jobs_line host "$job" | cut -c1-120)"
	else
		self=0
		warn "host: $job stops itself at its last stage $top" "it runs on (its last stage does not stop it): stopped by the console after it (the stop leg's input)"
		dc host "console stopquest $job" >/dev/null
		wait_until 10 jobs_still host "$job" || { rig_fault input "host: stops $job (console stopquest: the input)" "it still runs: $(jobs_line host "$job")"; return 1; }
	fi
	if wait_until $((JOBS_WAIT + 20)) jobs_still vm "$job"; then pass "vm: $job stops there when it ends in the host" "$(jobs_line vm "$job" | cut -c1-120)"
	else fail "vm: $job stops there when it ends in the host" "$(jobs_line vm "$job")"; return 1; fi
	if [ "$(quests_said vm "$mpat")" -gt "${made0:-0}" ] && jobs_order vm "$mpat" "$(jobs_stop_pat "$job")"; then
		pass "vm: made $job's last stage $top from the session's word before it stopped there" "its log: 'made $job stage $top', then its stop"
	else
		fail "vm: made $job's last stage $top from the session's word before it stopped there" "made lines ${made0:-?}->$(quests_said vm "$mpat"); its log: $(log_since_mark vm "Quests: (made $job stage|stopped $job here|$job stopped here)" | tail -3 | cut -c1-160 | tr '\n' '|')"
	fi
	hc=$(field completed "$(dc host "quest $job")"); vc=$(field completed "$(dc vm "quest $job")")
	if [ "$hc" = 1 ]; then expect_eq "vm: $job is completed there as in the host (its end, said before the stop)" "$vc" 1
	else echo "     host: $job is not completed at its last stage (completed=${hc:-?}); the VM reads completed=${vc:-?}"; fi
	if [ "$self" = 1 ] && is_num "$held0"; then expect_ge "host: held its stop until its stages and end were said (stopsHeld=)" "$(jobs_count host stopsHeld)" $((held0 + 1)); fi
	echo "     vm: endedHere=${ended0:-?}->$(jobs_count vm endedHere) stopsMade=$(jobs_count vm stopsMade); host: endsSaid=$(jobs_count host endsSaid)"
}

# jobs_orphan_check <job> <orphans before> <lines before> <why>: within JOBS_WAIT + 10 s (the session's runs had 10 s to
# claim it) the VM stops the job it ran for a run the host's world has no more: it stops there, orphansStopped= is up,
# and its log says so. <own before>: the VM's lines of the job stopped by its own scripts (jobs_ownstop_pat) before: a job
# that stopped there on its own while the runs were being judged left nothing over to stop (Follower::StoppedHere): the
# pick's doing (RIG), not a missed stop
jobs_orphan_check() {
	local job=$1 o0=$2 l0=$3 why=$4 s0=${5:-} pat
	pat="Quests: stopped $job here: it ran for a run of the host.s"
	if wait_until $((JOBS_WAIT + 10)) jobs_still vm "$job"; then pass "vm: $job stops there after $why (no run of the host's claims it)" "$(jobs_line vm "$job" | cut -c1-120)"
	else fail "vm: $job stops there after $why (no run of the host's claims it)" "it runs on: $(jobs_line vm "$job" | cut -c1-160); candidates=$(jobs_count vm candidates)"; return 1; fi
	if is_num "$o0" && [ "$(jobs_count vm orphansStopped)" = "$o0" ] && [ "$(quests_said vm "$(jobs_ownstop_pat "$job")")" -gt "${s0:-0}" ]; then
		jobs_selfend "$job" "it stopped in the VM on its own scripts before it was judged left over"
		rig_fault state "vm: stopped it as a job no run claims (orphansStopped=)" "it stopped there on its own scripts first (its log: '$job stopped here by its own scripts'), nothing left over to stop"
		return 0
	fi
	if is_num "$o0"; then expect_ge "vm: stopped it as a job no run claims (orphansStopped=)" "$(jobs_count vm orphansStopped)" $((o0 + 1))
	else fail "vm: stopped it as a job no run claims (orphansStopped=)" "no orphansStopped= before: $(dc vm quests | cut -c1-120)"; fi
	expect_ge "vm: its log says it stopped $job as no run's" "$(quests_said vm "$pat")" $((${l0:-0} + 1))
}

# jobs_load_leg: a radiant job the host starts runs in the VM; the VM saves with it running, the host stops the job (it
# stops in the VM), and the VM loads that save: the job comes back running from the save, and the VM stops it there.
jobs_load_leg() {
	local job o0 l0 s0 r
	jobs_go radiant 0 || { [ -n "$JOB" ] && dc host "console stopquest $JOB" >/dev/null; return 1; }
	job=$JOB
	save_ready vm "vm: its engine lets it save with $job running (cansave)" || { dc host "console stopquest $job" >/dev/null; return 1; }
	quests_run "vm: saves with $job running for the host's run" vm "console save $SAVE_NAME" ran || { dc host "console stopquest $job" >/dev/null; return 1; }
	sleep 8
	[ "$(dc vm ping)" = pong ] || { fail "vm: the game lives through its save" "its dev channel went silent after the save"; return 1; }
	dc host "console stopquest $job" >/dev/null
	wait_until 10 jobs_still host "$job" || { rig_fault input "host: stops $job (console stopquest: the input)" "it still runs: $(jobs_line host "$job")"; return 1; }
	if wait_until "$JOBS_WAIT" jobs_still vm "$job"; then pass "vm: $job stops there when the host's stops" "$(jobs_line vm "$job" | cut -c1-120)"
	else fail "vm: $job stops there when the host's stops" "$(jobs_line vm "$job")"; return 1; fi
	o0=$(jobs_count vm orphansStopped); l0=$(quests_said vm "Quests: stopped $job here: it ran for a run of the host.s")
	s0=$(quests_said vm "$(jobs_ownstop_pat "$job")")
	r=$(dc vm "console load $SAVE_NAME"); [ "$r" = ran ] || { rig_broken input "vm: loads its save ($job running in it)" "'console load' replied '$r'"; return 1; }
	sleep 5
	if wait_until 90 in_world vm; then pass "vm: back in the world after its load" "$(dc vm where | cut -c1-80)"; else fail "vm: back in the world after its load" "$(dc vm where | cut -c1-160)"; return 1; fi
	wait_until 30 welcomed vm || { fail "vm: still in the session after its load" "$(dc vm 'session status' | cut -c1-160)"; return 1; }
	echo "     vm: its log after the load: $(log_since_mark vm 'Quests: the loaded save ran' | tail -1 | cut -c1-200)"
	jobs_orphan_check "$job" "$o0" "$l0" "its load (the save ran it for a run that is over)" "$s0"
}

# step_jobsreset: the host's world new while a job runs (the host's game to the main menu, then coc: its world started
# anew, as when it loads a save from before the job; the host never loads a save on the rig): the VM stops the job it ran
# for the host's run, which that world does not have. Last before final: the host's world after it is a new one.
step_jobsreset() {
	local job o0 l0 s0 w0 r
	section "jobsreset: the host's world new mid-job: the VM stops the job it ran for the host's run"
	for r in host vm; do jobs_status $r || return; done
	JOBS_SKIP=""
	jobs_go radiant 0 || { [ -n "$JOB" ] && dc host "console stopquest $JOB" >/dev/null; return; }
	job=$JOB
	o0=$(jobs_count vm orphansStopped); l0=$(quests_said vm "Quests: stopped $job here: it ran for a run of the host.s")
	s0=$(quests_said vm "$(jobs_ownstop_pat "$job")")
	w0=$(quests_said vm "Quests: the host.s world is new")
	r=$(dc host mainmenu); [ "$r" = ok ] || { rig_broken input "host: to the main menu (mainmenu: the input)" "replied '$r'"; dc host "console stopquest $job" >/dev/null; return; }
	wait_until 60 _jobs_out host || { rig_fault input "host: to the main menu (mainmenu: the input)" "still in the world: $(dc host where | cut -c1-120)"; return; }
	pass "host: at the main menu (mainmenu: the input)" "$(dc host where | cut -c1-80)"
	place host "host: in the world again, a new one (coc from the main menu: console placement)" || return
	no_host_load "jobsreset: "
	if wait_until 60 joined_both; then pass "both: still in one session after the host's world is new" "$(dc host 'session status' | cut -c1-80)"
	else rig_fault state "both: still in one session after the host's world is new" "host: $(dc host 'session status' | cut -c1-100); vm: $(dc vm 'session status' | cut -c1-100)"; return; fi
	if wait_until "$JOBS_WAIT" _jobs_newer vm "Quests: the host.s world is new" "$w0"; then pass "vm: heard the host's world is new" "its log: 'the host's world is new'"
	else fail "vm: heard the host's world is new" "log lines ${w0:-?}->$(quests_said vm "Quests: the host.s world is new")"; fi
	# a job whose own scripts end it may stop in the VM before the session's runs are judged again (START_WAIT after the
	# VM heard the world is new): nothing is left over to stop then (StopOrphans passes over a quest that runs no more),
	# the pick's doing, not the mod's
	if jobs_still vm "$job" && [ "$(jobs_count vm orphansStopped)" = "$o0" ]; then
		jobs_selfend "$job" "it stopped in the VM before the host's new world was judged"
		rig_fault state "vm: $job still runs when the host's world is new" "it ended on its own scripts first, nothing left over to stop: $(jobs_line vm "$job" | cut -c1-120)"
	else
		jobs_orphan_check "$job" "$o0" "$l0" "the host's world is new (the host's run is in no world now)" "$s0"
	fi
	jobs_still host "$job" || dc host "console stopquest $job" >/dev/null
	place vm "jobsreset: the VM's player near the host's again (coc: console placement)" || true
}
_jobs_out() { ! in_world "$1"; }
# _jobs_runended <stopsMade before> <endedHere before>: the VM ended a run since (stopped it, or said it stopped on its own)
_jobs_runended() { local s e; s=$(jobs_count vm stopsMade); e=$(jobs_count vm endedHere); is_num "$s" && is_num "$e" && is_num "$1" && is_num "$2" && [ $((s + e)) -gt $(($1 + $2)) ]; }
# _jobs_said <who> <pattern> <n>: that game's log says it n times or more since the step began
_jobs_said() { local c; c=$(quests_said "$1" "$2"); is_num "$c" && [ "$c" -ge "$3" ]; }
# _jobs_newrun <job> <run before>: the host says a run of the job other than (after) that one
_jobs_newrun() { local r; r=$(field run "$(jobs_q host "$1")"); is_num "$r" && is_num "$2" && [ "$r" -gt "$2" ]; }
_jobs_newer() { [ "$(quests_said "$1" "$2")" -gt "${3:-0}" ]; }

jobs_counts() {
	local s f; s=$(dc "$1" quests)
	if [ "$(field runsHeard "$s")" = 0 ]; then say "$1: heard no run of the other's, so its starts are not judged (runsHeard=0)"; return; fi
	if [ "$(field startFailed "$s")" = 0 ]; then pass "$1: every start for a run took" "startFailed=0"
	else warn "$1: every start for a run took" "startFailed=$(field startFailed "$s") runsRetried=$(field runsRetried "$s") lastRun=$(field lastRun "$s")"; fi
	if [ "$(field cannotStart "$s")" = 0 ]; then pass "$1: every run could be started (no alias left only the event fills)" "cannotStart=0"
	else warn "$1: every run could be started (no alias left only the event fills)" "cannotStart=$(field cannotStart "$s") lastRun=$(field lastRun "$s"): a location or reference the host's event gave was not given here"; fi
	if [ "$(field runsGaveUp "$s")" = 0 ]; then pass "$1: no run given up" "runsGaveUp=0"
	else warn "$1: no run given up" "runsGaveUp=$(field runsGaveUp "$s") lastRun=$(field lastRun "$s"): no references, or no start, within START_WAIT"; fi
	for f in notLoaded locApart locUnread; do
		if [ "$(field "$f" "$s")" = 0 ]; then pass "$1: $f=0" "$f=0"
		else
			case $f in
				notLoaded) warn "$1: every reference forced was loaded" "notLoaded=$(field notLoaded "$s") distinct references a run named were not loaded here when forced (tried again, said once each)" ;;
				locApart) warn "$1: no location apart from the host's while a run ran" "locApart=$(field locApart "$s") (a location is given only at a start; restarts=$(field restarts "$s"))" ;;
				locUnread) warn "$1: every quest location read was a location" "locUnread=$(field locUnread "$s"): the location map's layout is in doubt" ;;
			esac
		fi
	done
	echo "     $1: $(tr ' ' '\n' <<<"$s" | grep -E '^(runs|runsSent|runsHeard|runsStarted|runsAdopted|runsGaveUp|runsRetried|forced|forcedAtStart|locsAtStart|ownAtStart|startFailed|cannotStart|stopsMade|restarts|rewanted|notLoaded|locApart|rewritten|locSlot|locMap|locChecked|locUnread|stopsHeld|endsSaid|endedHere|stopsOld|orphansStopped|candidates|lastOrphan|offmain|lastStartThread|lastRun)=' | tr '\n' ' ')"
}

step_jobs() {
	local w job made
	JOBS_SKIP=""; JOBS_LOCS=1
	section "jobs: both games say quest runs, and read and write quests' locations"
	for w in host vm; do jobs_status $w || return; done
	for w in host vm; do jobs_loc_status $w || JOBS_LOCS=0; done

	section "jobs: a radiant job the host's game starts runs in the VM, started there with the host's references"
	jobs_go radiant 0; made=$?; job=$JOB
	if [ -n "$job" ]; then
		if [ "$made" = 0 ]; then
			section "jobs: the job's stages, both ways"
			jobs_stage_legs "$job"
			section "jobs: the host's stop of the job stops it in the VM"
			if jobs_stop_leg "$job"; then
				section "jobs: the job begun again is a new run, in the VM too"
				if jobs_again_leg "$job"; then
					section "jobs: the VM joins again and takes the job its game runs as the host's run"
					jobs_rejoin_pick "$job"
				fi
			fi
		fi
		if jobs_running host "$job" && jobs_ours "$job"; then
			section "jobs: the job ends in the host at its last stage: the VM makes that stage before the job stops there"
			jobs_end_leg "$job"
		fi
		jobs_still host "$job" || dc host "console stopquest $job" >/dev/null  # runs in neither game for the rest of the run
	fi

	section "jobs: the VM loads a save it made while a job ran for the host's run, over now: it stops the job there"
	jobs_load_leg

	section "jobs: a radiant job the VM's game starts stays its own"
	jobs_own_leg

	if [ "$JOBS_LOCS" = 1 ]; then
		section "jobs: a radiant job with a location its conditions pick runs in the VM at the host's location"
		jobs_loc_leg loc
		section "jobs: a radiant job whose location the Story Manager's event names starts in the VM at the host's location"
		jobs_loc_leg event
	fi

	section "jobs: a shared quest the host's game starts runs in the VM with the host's references, its stages both ways"
	jobs_go shared 0 && jobs_stage_legs "$JOB"

	section "jobs: every start took, no run given up, every reference forced was loaded, no location apart"
	for w in host vm; do jobs_counts $w; done
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init jobstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	JOBS_WAIT=2; JOBS_QUIET=0; QUESTS_WAIT=2; JOBS_SETTLE=0

	t "refs: the load order's references, by alias" "$(jobs_refs 3:0001A2B3,0:-,1:rt,2:?,10:00012345,4:L00018A5A)" "3:0001A2B3 10:00012345 "
	t "refs: none" "$(jobs_refs -)" ""
	t "locs: the locations, by alias" "$(jobs_locs 3:0001A2B3,4:L00018A5A,1:L00012399)" "1:L00012399 4:L00018A5A "
	t "stages after: past the current one, ascending" "$(jobs_stages_after 'quest=BQ01 current=20 stages=0,40,10,20,30')" "30 40 "
	t "stages after: not started" "$(jobs_stages_after 'quest=BQ01 current=0 stages=0,10,20')" "10 20 "
	t "stages after: none listed" "$(jobs_stages_after 'error: no such quest here')" ""

	# ---- both games faked ----
	# Each game holds, per quest, whether it runs, its stages done, the session's word on it (the VM), its made= count
	# and its plugin log; the host its runs (numbered), the VM its phase of each. SHARE: 1 the mod at work (a run the
	# host starts is started in the VM for it, with the host's references and locations, logged; its stop stops it
	# there; a rejoin takes it), 2 the VM's own scripts start the same quest (it runs, but by no run: phase none,
	# nothing logged), 3 the VM starts it for the run with its own picks and the forcing every 2 s makes it the same
	# after (startedHere=1, atStart=0, missed=1, "with 0 of its aliases"), 0 nothing reaches the VM. NOSTART: a quest the
	# engine never starts in the host. LEAK=1: the VM's own job runs in the host too (the mod sharing what it must not).
	# LOCS: the games' locSlot/locMap (1 found and verified; 0 none); LOCSVM the VM's alone (default LOCS): a VM that cannot
	# read locations keeps its own pick, unread (same=0 locSame=0, refSame=1). LOCAPART=1: the VM's start keeps its own
	# location. PLAINLOCS=1: the plain jobs (BQ*) have a location alias too, as most radiant jobs do.
	JOBS=" BQ01 BQ02 BQ03 LQ01 EQ01 EQ02 "
	fake() {  # fake <share> [quest the host's engine never starts] [leak] [locs] [loc apart] [the VM's locs] [plain jobs' locs]
		FK=$d/fake; rm -rf "$FK"; mkdir -p "$FK"; SHARE=$1; NOSTART=${2:-}; LEAK=${3:-0}; LOCS=${4:-1}; LOCAPART=${5:-0}; JOBS_SKIP=""
		LOCSVM=${6:-$LOCS}; PLAINLOCS=${7:-0}; ENDBUG=0; ORPHANBUG=0; STOPSELF=1; SELFENDVM=0
		for w in host vm; do echo 0 > "$FK/$w.made"; : > "$FK/$w.log"; done
		echo 0 > "$FK/away"; echo 0 > "$FK/runs"; echo 0 > "$FK/stops"; echo 0 > "$FK/adopted"; for c in orphans held ended menu; do echo 0 > "$FK/$c"; done; : > "$FK/saved"
	}
	fget() { cat "$FK/$1.$2.$3" 2>/dev/null || echo "$4"; }   # fget <who> <quest> <what> <default>
	fput() { echo "$4" > "$FK/$1.$2.$3"; }
	fapp() { local cur; cur=$(fget "$1" "$2" "$3" -); if [ "$cur" = - ]; then fput "$1" "$2" "$3" "$4"; else fput "$1" "$2" "$3" "$cur,$4"; fi; }
	fbump() { echo $(($(cat "$FK/$1") + 1)) > "$FK/$1"; }
	flog() { echo "[00:00:00.000] [1] [I] $2" >> "$FK/$1.log"; }
	away() { [ "$(cat "$FK/away")" = 1 ]; }
	isjob() { case "$JOBS" in *" $1 "*) return 0 ;; esac; return 1; }
	haslocs() { case "$1" in LQ* | EQ*) return 0 ;; BQ*) [ "$PLAINLOCS" = 1 ] && return 0 ;; esac; return 1; }
	# the host's run of q is on and the VM runs it as that run
	asrun() { [ "$(fget host "$1" live 0)" = 1 ] && [ "$(fget vm "$1" phase none)" = running ]; }
	# shares <quest>: the other game takes a stage of it (a shared quest; a job only while the VM runs it as the host's run)
	shares() { [ "$SHARE" = 1 ] && ! away && { ! isjob "$1" || asrun "$1"; }; }
	fstart() {  # fstart <who> <quest> [here]
		local w=$1 q=$2 n locs=0
		[ "$w" = host ] && [ "$q" = "$NOSTART" ] && return 0
		case "$q" in EQ*) [ "$w" = host ] && [ "${3:-}" != here ] && return 0 ;; esac  # its event's location: only with a place
		fput "$w" "$q" running 1; fput "$w" "$q" done -; fput "$w" "$q" current 0; fput "$w" "$q" completed 0
		if [ "$w" = vm ]; then
			[ "$LEAK" = 1 ] && fput host "$q" running 1
			return 0
		fi
		fbump runs; n=$(cat "$FK/runs"); fput host "$q" run "$n"; fput host "$q" live 1
		away && return 0
		haslocs "$q" && locs=1
		case $SHARE in
			1)
				fput vm "$q" running 1; fput vm "$q" done -; fput vm "$q" current 0; fput vm "$q" phase running; fput vm "$q" run "$n"; fput vm "$q" started 1; fput vm "$q" completed 0
				fput vm "$q" atStart 1; fput vm "$q" missed 0; fput vm "$q" refsame 1
				if [ $locs = 1 ] && [ "$LOCSVM" != 1 ]; then fput vm "$q" locAt 0; fput vm "$q" locSame 0; fput vm "$q" same 0  # unread: its own pick
				elif [ "$LOCAPART" = 1 ] && [ $locs = 1 ]; then fput vm "$q" locAt 0; fput vm "$q" locSame 0; fput vm "$q" same 0
				else fput vm "$q" locAt $locs; fput vm "$q" locSame 1; fput vm "$q" same 1; fi
				flog vm "Quests: started $q here for the host's run $n with 1 of its aliases given the host's references, $(fget vm "$q" locAt 0) of its location aliases the host's locations and 0 made empty as the host's (0 this game's own pick, 0 of them not loaded here): starting" ;;
			2) fput vm "$q" running 1 ;;
			3)
				fput vm "$q" running 1; fput vm "$q" done -; fput vm "$q" current 0; fput vm "$q" phase running; fput vm "$q" run "$n"; fput vm "$q" same 1
				fput vm "$q" refsame 1; fput vm "$q" started 1; fput vm "$q" atStart 0; fput vm "$q" missed 1; fput vm "$q" locAt 0; fput vm "$q" locSame 1
				flog vm "Quests: started $q here for the host's run $n with 0 of its aliases given the host's references, 0 of its location aliases the host's locations and 0 made empty as the host's (2 this game's own pick, 0 of them not loaded here): starting" ;;
		esac
	}
	fstop() {  # fstop <who> <quest>
		local w=$1 q=$2
		fput "$w" "$q" running 0
		[ "$w" = host ] || return 0
		fput host "$q" live 0
		# SELFENDVM=1: the job's own scripts had stopped it in the VM first; the host's stop ends the run there, said (kEnd)
		if [ "$SELFENDVM" = 1 ] && [ "$SHARE" = 1 ] && ! away && [ "$(fget vm "$q" phase none)" = running ]; then
			fput vm "$q" running 0; fput vm "$q" phase none; fput vm "$q" session -; fbump ended
			flog vm "Quests: $q stopped here by its own scripts while it ran for a run of the host's (run $(fget host "$q" run 0)): nothing of it left to stop here"
			flog vm "Quests: $q stopped here on its own at its end (the host's run $(fget host "$q" run 0) of the radiant job is over too)"
			return 0
		fi
		if [ "$SHARE" = 1 ] && ! away && [ "$(fget vm "$q" phase none)" = running ]; then
			fput vm "$q" running 0; fput vm "$q" phase none; fput vm "$q" session -; fbump stops
			flog vm "Quests: stopped $q here (the host's run $(fget host "$q" run 0) of the radiant job is over)"
		fi
	}
	fstage() {  # fstage <who> <quest> <stage>
		local w=$1 q=$2 s=$3 o; o=$(other "$w")
		fapp "$w" "$q" done "$s"; fput "$w" "$q" current "$s"
		# a job's last stage (40) in the host completes and stops it there in the same frame (STOPSELF=1). ENDBUG=1: the
		# stop overtakes the stage (sent at once, the stage at the frame's end; the VM forgets the stage it had not made)
		if [ "$w" = host ] && isjob "$q" && [ "$s" = 40 ] && [ "$STOPSELF" = 1 ]; then
			fput host "$q" completed 1
			if [ "$ENDBUG" = 1 ]; then fstop host "$q"; return 0; fi
			if shares "$q"; then
				fapp vm "$q" done "$s"; fput vm "$q" current "$s"; fapp vm "$q" session "$s"; fbump vm.made
				flog vm "Quests: made $q stage $s here (the session's word)"; fput vm "$q" completed 1
				fput vm "$q" running 0; fput vm "$q" phase none; fput vm "$q" session -; fbump ended
				flog vm "Quests: $q stopped here on its own at its end (the host's run $(fget host "$q" run 0) of the radiant job is over too)"
			fi
			fput host "$q" running 0; fput host "$q" live 0; fbump held
			return 0
		fi
		shares "$q" || return 0
		fapp "$o" "$q" done "$s"; fput "$o" "$q" current "$s"; fapp vm "$q" session "$s"
		echo $(($(cat "$FK/$o.made") + 1)) > "$FK/$o.made"; flog "$o" "Quests: made $q stage $s here (the session's word)"
	}
	# frun_over <quest>: the VM's game runs the job for a run that is over (its load, the host's world new): stopped there
	# as no run's, unless ORPHANBUG=1 (today's: it runs on forever)
	frun_over() {
		[ "$SHARE" = 1 ] && [ "$ORPHANBUG" != 1 ] && [ "$(fget host "$1" live 0)" != 1 ] || return 0
		fput vm "$1" running 0; fput vm "$1" phase none; fbump orphans
		flog vm "Quests: stopped $1 here: it ran for a run of the host's that the host's world does not have now (a load, or the host's world new)"
	}
	fpick() {  # fpick <class> <n> <mode>
		local list cls=$1 n=$2 i=0 q
		case "$1 $3" in
			"radiant plain") list="BQ01 BQ02 BQ03" ;; "radiant loc") list="LQ01" ;; "radiant event") list="EQ01 EQ02" ;;
			"shared plain") list="DA05 DA06" ;; *) list="" ;;
		esac
		for q in $list; do
			[ $i = "$n" ] && { echo "quest=$q id=00012001 class=$cls refs=3 byConditions=2 locs=1 locByConditions=1 locEvent=0"; return; }
			i=$((i + 1))
		done
		echo "error: no $n-th quest that a console start can begin here"
	}
	dc() {
		local w=$1 c=$2 q s n cls mode at fills locs
		case "$c" in
			ping) echo pong ;;
			quests)
				local slot=+0x28 map=verified ls=$LOCS; [ "$w" = vm ] && ls=$LOCSVM; [ "$ls" = 1 ] || { slot=none; map=unread; }
				echo "installed=1 host=$([ "$w" = host ] && echo 1 || echo 0) made=$(cat "$FK/$w.made") moved=0 stuck=0 unmade=0 runs=1 runsSent=4 runsHeard=4 runsStarted=1 runsAdopted=$(cat "$FK/adopted") runsGaveUp=0 runsRetried=0 forced=2 forcedAtStart=2 locsAtStart=1 ownAtStart=0 startFailed=0 cannotStart=0 offmain=0 stopsMade=$(cat "$FK/stops") restarts=0 rewanted=0 notLoaded=0 locApart=0 rewritten=0 locSlot=$slot locMap=$map locChecked=5/5 locUnread=0 stopsHeld=$(cat "$FK/held") endsSaid=0 endedHere=$(cat "$FK/ended") stopsOld=0 orphansStopped=$(cat "$FK/orphans") candidates=0 lastOrphan=none lastStartThread=main lastRun=none" ;;
			"quests runpick "*)
				read -r _ _ cls n mode <<<"$c"
				fpick "$cls" "$n" "${mode:-plain}" ;;
			"quests start "*) read -r _ _ q at <<<"$c"; fstart "$w" "$q" "$at"; echo "quest=$q id=00012001 started=1 result=1 at=- given=0" ;;
			"quests run "*)
				q=${c#quests run }
				if [ "$w" = host ]; then
					fills=-; locs=0
					if [ "$(fget host "$q" live 0)" = 1 ]; then fills=0:00012345,1:-; haslocs "$q" && { fills="$fills,2:L00012399"; locs=1; }; fi
					echo "quest=$q id=00012001 class=radiant role=host run=$(fget host "$q" run 0) live=$(fget host "$q" live 0) fills=$fills refs=$([ "$fills" = - ] && echo 0 || echo 1) locs=$locs here=- running=$(fget host "$q" running 0) locations=$locs"
				else
					echo "quest=$q id=00012001 class=radiant role=friend run=$(fget vm "$q" run 0) phase=$(fget vm "$q" phase none) heard=- here=- running=$(fget vm "$q" running 0) same=$(fget vm "$q" same 0) refSame=$(fget vm "$q" refsame 0) locSame=$(fget vm "$q" locSame 0) force=0 locsApart=0 matched=1 runtime=0 unknown=0 unread=0 extra=0 locations=0 wasOurs=0 startedHere=$(fget vm "$q" started 0) atStart=$(fget vm "$q" atStart 0) locAtStart=$(fget vm "$q" locAt 0) noneAtStart=0 ownAtStart=0 notLoadedAtStart=0 missed=$(fget vm "$q" missed 0) later=0 notLoaded=0 locApart=0 retries=0 restarted=0"
				fi ;;
			"quest "*)
				q=${c#quest }
				echo "quest=$q id=00012001 type=0 class=shared enabled=$(fget "$w" "$q" running 0) completed=$(fget "$w" "$q" completed 0) failed=0 current=$(fget "$w" "$q" current 0) stages=0,10,20,30,40 done=$(fget "$w" "$q" done -) seen=- objectives=- session=$(fget "$w" "$q" session -) sessionObjectives=- sessionEnd=- apart=0" ;;
			"console setstage "*) read -r _ _ q s <<<"$c"; fstage "$w" "$q" "$s"; echo ran ;;
			"console stopquest "*) read -r _ _ q <<<"$c"; fstop "$w" "$q"; echo ran ;;
			"session leave") echo 1 > "$FK/away"; for q in $JOBS DA05 DA06; do [ "$(fget vm "$q" phase none)" = running ] && fput vm "$q" phase none; done; echo left ;;
			standins) echo "standin=00000000" ;;
			"session status") echo "role=x connection=up welcomed=1 players=1" ;;
			"console save "*)  # the VM's save: the jobs its game runs now
				: > "$FK/saved"; for q in $JOBS; do [ "$(fget vm "$q" running 0)" = 1 ] && echo "$q" >> "$FK/saved"; done; echo ran ;;
			"console load "*)  # the VM's load: the save's jobs run again, the session's word on them gone; one no run claims stops
				n=$(wc -l < "$FK/saved" | tr -d ' ')
				flog vm "Quests: the loaded save ran $n radiant job(s) for the session's runs when it was saved: each stops here unless a run of the host's claims it"
				for q in $(cat "$FK/saved"); do fput vm "$q" running 1; fput vm "$q" phase none; fput vm "$q" session -; frun_over "$q"; done
				echo ran ;;
			mainmenu)  # the host's game to the main menu: its world and its runs go
				for q in $JOBS; do fput host "$q" running 0; fput host "$q" live 0; done; echo 1 > "$FK/menu"; echo ok ;;
			"console coc "*)
				if [ "$w" = host ] && [ "$(cat "$FK/menu")" = 1 ]; then  # a new world: the VM hears it, its jobs for runs are no run's
					echo 0 > "$FK/menu"
					flog vm "Quests: the host's world is new (player 1 loaded a save or came in): its quests follow"
					for q in $JOBS; do [ "$(fget vm "$q" phase none)" = running ] && { fput vm "$q" phase none; if [ "$SELFENDVM" = 1 ]; then fput vm "$q" running 0; flog vm "Quests: $q stopped here by its own scripts while it ran for a run of the host's (run 0): nothing of it left to stop here"; else frun_over "$q"; fi; }; done
				fi
				echo ran ;;
			where) if [ "$w" = host ] && [ "$(cat "$FK/menu")" = 1 ]; then echo "error: not in the world"; else place_where "$SMOKE_CELL"; fi ;;
			*) echo "error: the fake has no '$c'" ;;
		esac
	}
	log_since_mark() { grep -aE -- "$2" "$FK/$1.log"; }
	joined_both() { :; }; gone_from() { :; }; no_host_load() { pass "${1}the host's game loaded no save since it started" "the fake"; }
	vm_join() {  # the VM back in: with the mod at work it takes the host's live runs its game runs
		local q
		echo 0 > "$FK/away"
		[ "$SHARE" = 1 ] || return 0
		for q in $JOBS DA05 DA06; do
			if [ "$(fget host "$q" live 0)" = 1 ] && [ "$(fget vm "$q" running 0)" = 1 ]; then
				fput vm "$q" phase running; fput vm "$q" run "$(fget host "$q" run 0)"; fput vm "$q" refsame 1; fbump adopted
				if haslocs "$q" && [ "$LOCSVM" != 1 ]; then fput vm "$q" same 0; else fput vm "$q" same 1; fi
				flog vm "Quests: $q ran here already: it is the host's run $(fget host "$q" run 0) now, with the host's references"
			fi
		done
	}
	run() { local sd=$d/r$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init jt >/dev/null; "${@:2}"; a_summary ) 2>&1; }
	verdicts() { grep -oE '^(PASS|FAIL|WARN|RIG|RIGFAULT) ' <<<"$1" | tr -d ' ' | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}'; }
	count() { grep -cE "$2" <<<"$1"; }

	fake 1; t "pick: the first that runs in neither game" "$(jobs_pick radiant host)" BQ01
	fake 1; fput vm BQ01 running 1; t "pick: one running in a game is passed over" "$(jobs_pick radiant host)" BQ02
	fake 1; JOBS_SKIP=" BQ01 BQ02"; t "pick: one picked before is passed over" "$(jobs_pick radiant host)" BQ03
	fake 1; JOBS_SKIP=" BQ01 BQ02 BQ03"; t "pick: none" "$(jobs_pick radiant host || echo none)" none
	fake 1; JOBS_SKIP=""; JOBS_SELFEND=" BQ01"; t "pick: a job that ends itself is passed over" "$(jobs_pick radiant host)" BQ02
	JOBS_SELFEND=""; jobs_selfend BQ01 x >/dev/null; jobs_selfend BQ01 x >/dev/null; t "selfend: said once" "$JOBS_SELFEND" " BQ01"
	JOBS_SELFEND=""
	fake 1; t "pick: a location job by its mode" "$(jobs_pick radiant host loc),$(jobs_pick radiant host event)" LQ01,EQ01

	fake 1 BQ01; o=$(run 1 jobs_begin radiant host)
	t "begin: a pick the engine would not start is passed over for the next" "$(count "$o" '^ +a radiant quest \(plain\): BQ02'),$(count "$o" '^(RIG|FAIL) ')" 1,0
	fake 1; o=$(run 1b jobs_begin radiant host event "" soft)
	t "begin: an event job started without a place never starts; soft: a WARN, not RIG" "$(verdicts "$o")" "WARN=1 "
	fake 1; o=$(run 1c jobs_begin radiant host event here soft)
	t "begin: an event job started at the host's place starts" "$(count "$o" '^ +a radiant quest \(event\): EQ01'),$(count "$o" '^(RIG|FAIL|WARN) ')" 1,0

	# the whole step: all passes with the mod at work, and fails with each part of it missing
	fake 1; o=$(run 2 step_jobs)
	t "step: all well, no FAIL, RIG or WARN" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	t "step: ... the VM runs each run as the host's, with its references (job, again, rejoin, load job, loc job, event job, shared quest)" "$(count "$o" '^PASS vm: runs .* as the host.s run, its aliases holding')" 7
	t "step: ... each by the host's run (its log), never its own start" "$(count "$o" '^PASS vm: .* runs there by the host.s run')" 7
	t "step: ... each start gave the host's references itself (job, again, load job, loc, event, shared)" "$(count "$o" '^PASS vm: its start gave every reference'),$(count "$o" '^PASS vm: its log says its start gave'),$(count "$o" '^PASS vm: no reference its start gave had to be forced')" 6,6,6
	t "step: ... the location jobs started at the host's locations" "$(count "$o" '^PASS host: says .*.s locations'),$(count "$o" '^PASS vm: its start gave every location'),$(count "$o" '^PASS vm: .*.s location aliases hold the host.s locations')" 2,2,2
	t "step: ... stages both ways, on the job and the shared quest, made by the session's word" "$(count "$o" '^PASS .*was made here by the session.s word')" 4
	t "step: ... the host's stop stopped it in the VM" "$(count "$o" '^PASS vm: BQ01 stops there when the host.s stops')" 1
	t "step: ... begun again, a new run" "$(count "$o" '^PASS host: BQ01 begun again is a new run')" 1
	t "step: ... the rejoin took the job (runsAdopted=)" "$(count "$o" '^PASS vm: took the job its game ran as the host.s run')" 1
	t "step: ... the VM's own job stayed its own" "$(count "$o" '^PASS host: the VM.s own job BQ03 does not run here'),$(count "$o" '^PASS vm: its own job is no run of the session.s')" 1,1
	t "step: ... the job's last stage ended it in the host, and the VM made that stage, completed, before it stopped there" "$(count "$o" '^PASS host: BQ01 stops itself at its last stage 40'),$(count "$o" '^PASS vm: BQ01 stops there when it ends in the host'),$(count "$o" '^PASS vm: made BQ01.s last stage 40 from the session.s word before it stopped there'),$(count "$o" '^PASS vm: BQ01 is completed there as in the host'),$(count "$o" '^PASS host: held its stop until its stages and end were said')" 1,1,1,1,1
	t "step: ... the VM's load of a save that ran a job for a run now over stopped it there" "$(count "$o" '^PASS vm: BQ02 stops there after its load'),$(count "$o" '^PASS vm: stopped it as a job no run claims \(orphansStopped=\)'),$(count "$o" '^PASS vm: its log says it stopped BQ02 as no run.s')" 1,1,1
	# today's behaviour (before this change) fails each new leg: the stop overtakes the job's last stage and the VM forgets
	# it; a job the VM's load brings back runs on forever; a job the host's world no longer has runs on forever
	fake 1; ENDBUG=1; o=$(run 2e step_jobs)
	t "step: a stop that overtakes the job's last stage (the VM stops it without making it) fails the end leg" "$(count "$o" '^FAIL vm: made BQ01.s last stage 40 from the session.s word before it stopped there'),$(count "$o" '^FAIL vm: BQ01 is completed there as in the host')" 1,1
	fake 1; ORPHANBUG=1; o=$(run 2o step_jobs)
	t "step: a job the VM's load brings back running on fails the load leg" "$(count "$o" '^FAIL vm: BQ02 stops there after its load')" 1
	fake 1; STOPSELF=0; o=$(run 2s step_jobs)
	t "step: a last stage that does not stop the job: a WARN, the console stops it, the VM made the stage first" "$(count "$o" '^WARN host: BQ01 stops itself at its last stage 40'),$(count "$o" '^WARN '),$(count "$o" '^(FAIL|RIG|RIGFAULT) '),$(count "$o" '^PASS vm: made BQ01.s last stage 40 from the session.s word before it stopped there')" 1,1,0,1
	fake 1; o=$(run 6 step_jobsreset)
	t "reset: all well, no FAIL, RIG or WARN" "$(count "$o" '^(FAIL|RIG|RIGFAULT|WARN) ')" 0
	t "reset: the VM stopped the job the host's new world does not have" "$(count "$o" '^PASS vm: heard the host.s world is new'),$(count "$o" '^PASS vm: BQ01 stops there after the host.s world is new'),$(count "$o" '^PASS vm: stopped it as a job no run claims'),$(count "$o" '^PASS host: at the main menu')" 1,1,1,1
	fake 1; ORPHANBUG=1; o=$(run 6o step_jobsreset)
	t "reset: a job the host's new world does not have running on in the VM fails" "$(count "$o" '^FAIL vm: BQ01 stops there after the host.s world is new')" 1
	fake 1; SELFENDVM=1; o=$(run 6s step_jobsreset)
	t "reset: a job its own scripts stop in the VM before it is judged left over: RIG (the pick), not FAIL" "$(count "$o" '^(RIG|RIGFAULT) '),$(count "$o" '^FAIL '),$(count "$o" 'BQ01: it stopped in the VM .*a job that ends itself')" 1,0,1
	fake 1; flog vm "Quests: BQ01 stopped here by its own scripts while it ran for a run of the host's (run 0): nothing of it left to stop here"; o=$(run 6t jobs_orphan_check BQ01 0 0 "the host's world is new" 0)
	t "orphan: a job that stopped on its own scripts while the runs were judged (its log says so): RIG, not FAIL" "$(count "$o" '^(RIG|RIGFAULT) .*vm: stopped it as a job no run claims'),$(count "$o" '^FAIL ')" 1,0
	fake 1; o=$(run 6u jobs_orphan_check BQ01 0 0 "the host's world is new" 0)
	t "orphan: a job that stopped with no orphan stop and no own-stop line still fails" "$(count "$o" '^FAIL vm: stopped it as a job no run claims')" 1
	fake 1; dc host "quests start BQ01" >/dev/null; SELFENDVM=1; o=$(run 7 jobs_stop_leg BQ01)
	t "stop: a job its own scripts stopped in the VM first: the host's stop ends the run there (endedHere=), passed over after" "$(count "$o" '^PASS vm: ended the run for the host.s stop'),$(count "$o" '^PASS vm: its log says BQ01 stopped there'),$(count "$o" '^FAIL '),$(count "$o" 'BQ01: it stopped in the VM on its own before')" 1,1,0,1
	# f10 run A: MQGreybeardCall set the rest of its stages itself and ended in the host before the step's stop; the VM had
	# ended its run for that end already (nothing for the stop to add)
	fake 1; dc host "quests start BQ01" >/dev/null; dc host "console stopquest BQ01" >/dev/null; o=$(run 7b jobs_stop_leg BQ01)
	t "stop: a job that ended itself in the host before the stop, the VM's run ended for it: PASS, passed over after, no FAIL" "$(count "$o" '^PASS vm: ended the run when BQ01 ended itself in the host'),$(count "$o" '^FAIL '),$(count "$o" 'BQ01: it ended in the host on its own before the host.s stop')" 1,0,1
	fake 1; dc host "quests start BQ01" >/dev/null; fput host BQ01 running 0; fput host BQ01 live 0; o=$(run 7c jobs_stop_leg BQ01)
	t "stop: a job that ended itself in the host while the VM's run never ended there still fails" "$(count "$o" '^FAIL vm: ended the run when BQ01 ended itself in the host')" 1
	# f10 run A's jobsreset: CR12 ran in the VM for the host's run and its own scripts stopped it there (phase=ended)
	fake 1; dc host "quests start BQ01" >/dev/null; fput vm BQ01 phase ended; fput vm BQ01 running 0
	flog vm "Quests: BQ01 stopped here by its own scripts while it ran for a run of the host's (run 1): nothing of it left to stop here"
	o=$(run 7d jobs_follows BQ01 0 "$(jobs_started_pat BQ01)")
	t "follows: a job the VM ran for the run and its own scripts stopped there: RIG (the pick), passed over, not FAIL" "$(count "$o" '^(RIG|RIGFAULT) .*vm: runs BQ01 as the host.s run'),$(count "$o" '^FAIL '),$(count "$o" 'BQ01: it ran in the VM for the host.s run and its own scripts stopped it')" 1,0,1
	fake 1; dc host "quests start BQ01" >/dev/null; fput vm BQ01 phase ended; fput vm BQ01 running 0; o=$(run 7e jobs_follows BQ01 0 "$(jobs_started_pat BQ01)")
	t "follows: phase=ended with no own-stop line in its log still fails" "$(count "$o" '^FAIL vm: runs BQ01 as the host.s run')" 1
	# gate030o: MQGreybeardCall ended itself in both games (11 s) before the VM held every reference it names
	fake 1; dc host "quests start BQ01" >/dev/null; fput host BQ01 live 0; fput vm BQ01 phase none; fput vm BQ01 running 0
	flog vm "Quests: BQ01 runs here as the host's run 1"; flog vm "Quests: BQ01 stopped here on its own at its end (the host's run 1 of the radiant job is over too)"
	fake 1; o=$(run 7f eval 'jobs_begin() { local q; for q in BQ01 BQ02; do case " $JOBS_SKIP " in *" $q "*) ;; *) JOBS_SKIP="$JOBS_SKIP $q"; JOB=$q; return 0 ;; esac; done; return 1; }; jobs_follows() { [ "$1" = BQ01 ] && { [ "$JOBS_REPICK" = 1 ] && return 2; rig_fault state x y; return 1; }; return 0; }; jobs_start_checks() { echo "checks $1"; }; JOBS_SKIP=; jobs_go radiant 0; echo "rc=$? job=$JOB repick=$JOBS_REPICK"')
	t "go: a job that ends itself gives way to the next, which is tested, the skipped one named" "$(count "$o" '^(RIG|FAIL) '),$(count "$o" '^WARN both: BQ01 runs on.*ended it in both games'),$(count "$o" '^checks BQ02'),$(count "$o" '^rc=0 job=BQ02 repick=0')" 0,1,1,1
	o=$(run 7g eval 'jobs_begin() { JOB=BQ01; }; jobs_follows() { return 2; }; jobs_go radiant 0; echo "rc=$? job=$JOB"')
	t "go: every pick ended itself: RIG, once" "$(count "$o" '^RIG .*a radiant job that runs on'),$(count "$o" '^rc=1 job=$')" 1,1
	fake 1; dc host "quests start BQ01" >/dev/null; fput host BQ01 live 0; fput vm BQ01 phase none; fput vm BQ01 running 0
	flog vm "Quests: BQ01 runs here as the host's run 1"; flog vm "Quests: BQ01 stopped here on its own at its end (the host's run 1 of the radiant job is over too)"
	t "follows: a job over in both games, run and ended in the VM as the host's run: the pick's (_jobs_overboth)" "$(_jobs_overboth BQ01 && echo over)" over
	fake 1; dc host "quests start BQ01" >/dev/null; fput host BQ01 live 0; flog vm "Quests: BQ01 runs here as the host's run 1"
	t "follows: a host run over with no end of it in the VM's log is not" "$(_jobs_overboth BQ01 || echo no)" no
	fake 1; dc host "quests start BQ01" >/dev/null; flog vm "Quests: BQ01 runs here as the host's run 1"; flog vm "Quests: BQ01 stopped here on its own at its end (x)"
	t "follows: a host run still live is not" "$(_jobs_overboth BQ01 || echo no)" no
	fake 2; o=$(run 3 step_jobs)
	t "step: the VM's own start of the same quest never passes for the host's run" "$(count "$o" '^PASS vm: runs .* as the host.s run'),$( [ "$(count "$o" '^FAIL vm: runs BQ01 as the host.s run')" -ge 1 ] && echo failed)" 0,failed
	fake 3; o=$(run 3b step_jobs)
	t "step: a start that took the VM's own picks, made the same by forcing after, fails the start checks" "$( [ "$(count "$o" '^FAIL vm: its start gave every reference')" -ge 3 ] && [ "$(count "$o" '^FAIL vm: its log says its start gave')" -ge 3 ] && [ "$(count "$o" '^FAIL vm: no reference its start gave had to be forced')" -ge 3 ] && echo failed)" failed
	fake 0; o=$(run 4 step_jobs)
	t "step: with nothing reaching the VM it fails" "$( [ "$(count "$o" '^FAIL ')" -ge 2 ] && echo yes)" yes
	fake 1 "" 0 1 1; o=$(run 4b step_jobs)
	t "step: a VM start that keeps its own location fails the location legs (its locations differ), not the reference checks" "$(count "$o" '^FAIL vm: (LQ01|EQ01).s location aliases hold the host.s locations'),$(count "$o" '^FAIL vm: its start gave every location'),$(count "$o" '^FAIL vm: runs .* as the host.s run')" 2,2,0
	fake 1 "" 0 1 0 0 1; o=$(run 4d step_jobs)
	# gate030n: a job with no stage left after its start (MG02MonkSceneQuest: 0 and 200) is the quest's, a WARN, not a RIG
	t "next: no stage left is a WARN and no leg" "$( (QSTAGES=(); warn() { echo "WARN $1: $2"; }; rig_fault() { echo RIG; }; dc() { echo "quest=MG02MonkSceneQuest stages=0,200 done=0,200"; }; jobs_next MG02MonkSceneQuest "the VM's" || echo none) | grep -c '^WARN both: MG02MonkSceneQuest has a stage left to set (the VM.s): none left: .*stages=0,200 done=0,200'),$( (QSTAGES=(); warn() { :; }; dc() { :; }; jobs_next X y || echo none) )" 1,none
	t "step: a host that shares locations with a VM that cannot: a WARN, the plain legs (jobs with a location alias) pass, no location legs" "$(count "$o" '^WARN vm: reads and writes quests. locations'),$(count "$o" '^WARN '),$(count "$o" '^(FAIL|RIG|RIGFAULT) '),$(count "$o" '^PASS vm: runs .* as the host.s run, its aliases holding'),$(count "$o" '^(PASS|FAIL) host: says .*.s locations')" 1,1,0,5,0
	fake 1 "" 0 0; o=$(run 4c step_jobs)
	t "step: a game that cannot share locations is a WARN, and the location legs are not run" "$(count "$o" '^WARN .*reads and writes quests. locations'),$(count "$o" '^(PASS|FAIL) host: says .*.s locations'),$(count "$o" '^(FAIL|RIG)')" 2,0,0
	fake 1 "" 1; o=$(run 5 jobs_own_leg)
	t "own: the VM's own job running in the host fails" "$(count "$o" '^FAIL host: the VM.s own job BQ01 does not run here')" 1

	st() {  # st <quests reply> <n>: jobs_status and jobs_counts of the host on that reply
		S_R=$1; dc() { echo "$S_R"; }
		mkdir -p "$d/s$2"; ( A_OUT=$d/s$2; a_init js >/dev/null; jobs_status host; jobs_counts host; a_summary ) 2>&1
	}
	o=$(st 'installed=1 runs=2 startFailed=0 cannotStart=0 runsGaveUp=0 notLoaded=0 locApart=0 locUnread=0' 1); t "status: all well passes" "$(verdicts "$o")" "PASS=7 "
	o=$(st 'installed=1 runs=2 startFailed=1 cannotStart=1 runsGaveUp=2 notLoaded=3 locApart=1 locUnread=2 lastRun=BQ01_run_4' 2)
	t "status: a failed start, one that could not start, a run given up, a reference not loaded, a location apart, a value no location are WARNs" "$(verdicts "$o")" "PASS=1 WARN=6 "
	o=$(st 'installed=1 made=0' 3); t "status: no runs= is the rig broken" "$(count "$o" '^FAIL .*rig broken \(game\)')" 1

	# the step is wired into the harness: in STEPS after quests and before final, a session step, in the default run
	t "jobs is a step, after quests, before final" "$(case " $STEPS " in *" quests "*"jobs "*"final "*) echo yes;; esac)" yes
	t "jobs needs a session" "$(case " $SESSION_STEPS " in *" jobs "*) echo yes;; esac)" yes
	t "jobs runs by default" "$(case " $OPTIN_STEPS " in *" jobs "*) echo no;; *) echo yes;; esac)" yes
	t "jobs has its line" "$([ -n "${STEP_INFO[jobs]:-}" ] && echo yes)" yes
	t "jobs is not run twice (it starts quests for good)" "$(grep -qE 'RERUN_STEPS=.*jobs' "$(dirname "${BASH_SOURCE[0]}")/../smoke.sh" && echo yes || echo no)" no
	t "jobsreset is the last step of the default run (the host's world after it is a new one)" "$(o=" "; for s in $STEPS; do case " $OPTIN_STEPS " in *" $s "*) ;; *) o="$o$s ";; esac; done; case "$o" in *" jobsreset final ") echo yes;; esac)" yes
	t "jobsreset needs a session, runs by default and has its line" "$(case " $SESSION_STEPS " in *" jobsreset "*) echo s;; esac)$(case " $OPTIN_STEPS " in *" jobsreset "*) ;; *) echo d;; esac)$([ -n "${STEP_INFO[jobsreset]:-}" ] && echo l)" sdl
	[ $bad -eq 0 ] && echo "jobs.sh selftest: all ok" || echo "jobs.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
