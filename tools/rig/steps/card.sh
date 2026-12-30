# steps/card.sh: the graphics card both games share, and each game's memory over its life; sourced by steps.sh.
# The VM's game draws on the host PC's one card. A game keeps some 0.9 GB more after each far trip, with or without the mod
# (measured), and with 123 MB left the VM's game lost its graphics device (887A0005) and stopped: a rig fault that read as
# the mod's hang. So the card's free memory is read before each step and after each trip:
#   under CARD_LOW               the run stops as a rig fault with that reason (verdict RIG), never as a failure of the mod
#   under CARD_NEED (a trip both games make: CARD_TRIP)   the host's game is started afresh; still under it, the VM's too
#   before the steps of the far trips (CARD_LONG)         the host's game is started afresh whatever is free
# A game that stopped with "device removed" in its log is the rig's fault when the card ran full in that step, the mod's when not.
# A restart must hide no leak of ours: each game's memory at the start and the end of each of its lives is in the summary.
#   bash tools/rig/steps/card.sh selftest
CARD_LOW=${CARD_LOW:-1024}      # MB
CARD_NEED=${CARD_NEED:-2048}    # MB
CARD_TRIP=${CARD_TRIP:-3072}    # MB: two games' growth in one trip, and CARD_LOW still free after it
CARD_LONG=${CARD_LONG:-"loadprobe travel"}
CARD_REMOVED="the renderer's device: removed"   # what the plugin says of a lost device (src/game/GameThread.cpp)
CARD_SINCE=0                    # when the step (the trip) began, epoch s
declare -A LIFE_N=() LIFE_FROM=() LIFE_T=() LIFE_STEPS=() LIFE_TRIPS=()

# card_free: the card's free memory, MB; nothing when not read
card_free() { nvidia-smi --query-gpu=memory.free --format=csv,noheader,nounits 2>/dev/null | head -1 | grep -oE '^[0-9]+'; }
_card_note() { local f; f=$(card_free); is_num "$f" && echo "$(date +%s) $f" >> "$A_OUT/card.tsv"; echo "$f"; }
# card_watch <pid of the run>: a reading each 5 s in the run's folder until the run ends
card_watch() { while kill -0 "$1" 2>/dev/null; do _card_note >/dev/null; sleep 5; done; }
# card_lowest: the least free since the step began, now included
card_lowest() { _card_note >/dev/null; awk -v s="$CARD_SINCE" '$1 >= s && (m == "" || $2 < m) { m = $2 } END { print m }' "$A_OUT/card.tsv" 2>/dev/null; }

# card_stop <when> <MB free>: the run ends as the rig's fault. Called from the restore itself, it only says so.
card_stop() {
	local why="$1: $2 MB of the graphics card both games share is free (at least $CARD_LOW wanted): games lose their graphics device on a full card, whatever the mod does"
	if [ -n "${SMOKE_ENDED:-}" ]; then record RIGFAULT "the graphics card has room" "$why"; return 1; fi
	rig_stop "the graphics card is full" "$why"
	return 1
}
# card_ready: the preflight's: the card can be read at all (without that a full one would pass for a hang of the mod's)
card_ready() {
	local f; f=$(_card_note)
	if ! is_num "$f"; then rig_stop "the graphics card's free memory is not read" "nvidia-smi gives none on the host PC"; return 1; fi
	[ "$f" -ge "$CARD_LOW" ] || { card_stop "at the preflight" "$f"; return 1; }
	pass "the graphics card has room" "$f MB free"
}

# card_room <before what> [<MB needed> [fresh]]: 0 when there is room, made by starting games afresh where needed (CARD_AGAIN=1
# then: they are in the world and out of a session); fresh: the host's always, unless it has run nothing yet
card_room() {
	local what=$1 need=${2:-$CARD_NEED} f w
	CARD_AGAIN=0
	f=$(_card_note); is_num "$f" || { sleep 2; f=$(_card_note); }
	is_num "$f" || { rig_stop "the graphics card's free memory is not read" "before $what: nvidia-smi gives none"; return 1; }
	[ "$f" -ge "$CARD_LOW" ] || { card_stop "before $what" "$f"; return 1; }
	for w in host vm; do
		if [ "$f" -ge "$need" ] && { [ "$w" = vm ] || [ "${3:-}" != fresh ]; }; then continue; fi
		[ -n "${LIFE_STEPS[$w]:-}" ] || continue   # it has run nothing since its start: starting it again gives nothing back
		game_again "$w" "$what, $f MB of the card free" || return 1
		CARD_AGAIN=1; f=$(_card_note); is_num "$f" || f=0
		[ "$f" -ge "$CARD_LOW" ] || { card_stop "before $what, the $w's game just started afresh" "$f"; return 1; }
	done
	[ "$f" -ge "$need" ] || say "the graphics card: $f MB free before $what, with both games fresh ($need wanted): on it goes, over $CARD_LOW"
	return 0
}
# card_trip <what>: before a trip both games make inside a step: room for it, and both in one session again after a restart
card_trip() {
	local r
	card_room "$1" "$CARD_TRIP" || return 1
	CARD_SINCE=$(date +%s)
	for r in host vm; do LIFE_TRIPS[$r]=$((${LIFE_TRIPS[$r]:-0} + 1)); LIFE_STEPS[$r]=${LIFE_STEPS[$r]:-trips}; done
	[ "$CARD_AGAIN" = 1 ] || return 0
	r=$(session_up) || { _rig_stop "no session" "the two games could not be put in one session again before $1 ($r)"; return 1; }
	gather "$1"   # steps/ready.sh: both together, each with its stand-in
}
# card_left <after what>: the card after a trip: full ends the run as the rig's
card_left() { local f; f=$(_card_note); ! is_num "$f" || [ "$f" -ge "$CARD_LOW" ] || card_stop "after $1" "$f"; }

# life_begin <who> / life_end <who> <why>: that game's memory as a life of it begins and ends, a row of lives.tsv each life
_life_mem() { local m; m=$(mem_read "$1"); echo "$(field private "$m") $(field gpu "$m") $(card_free)"; }
life_begin() { LIFE_N[$1]=$((${LIFE_N[$1]:-0} + 1)); LIFE_FROM[$1]=$(_life_mem "$1"); LIFE_T[$1]=$SECONDS; LIFE_STEPS[$1]=""; LIFE_TRIPS[$1]=0; }
life_end() {
	[ -n "${LIFE_FROM[$1]:-}" ] || return 0
	echo "$1|${LIFE_N[$1]}|${LIFE_FROM[$1]}|$(_life_mem "$1")|$(((SECONDS - ${LIFE_T[$1]}) / 60))|${LIFE_TRIPS[$1]}|${LIFE_STEPS[$1]# }|$2" >> "$A_OUT/lives.tsv"
	LIFE_FROM[$1]=""
}
# life_step <step>: both games have run it
life_step() { local w; for w in host vm; do LIFE_STEPS[$w]="${LIFE_STEPS[$w]:-} $1"; done; }
# life_summary: the lives, for the summary (assert.sh, a_summary)
life_summary() {
	[ -s "$A_OUT/lives.tsv" ] || return 0
	echo "each game's memory at its start and its end, MB (private / on the card / the card's free; a game grows some 900 a far trip by itself):"
	awk -F'|' 'function v(s) { return s == "" ? "?" : s }
		function m(s, a, n) { n = split(s, a, / /); return v(a[1]) " / " v(a[2]) " / " v(a[3]) }
		{ split($3, a, / /); split($4, b, / /); g = (a[1] != "" && b[1] != "") ? sprintf("%+d", b[1] - a[1]) : "not read"
		  printf "  %s, life %s: %s -> %s (private %s), %s min, %s far trip(s) together; ran:%s; ended: %s\n", $1, $2, m($3), m($4), g, $5, $6, ($7 == "" ? " nothing" : " " $7), $8 }' "$A_OUT/lives.tsv"
}

# game_again <who> <why>: that game closed and started afresh in SMOKE_CELL, its log up to there kept, out of any session
game_again() {
	local w=$1 what="the $1's game started afresh" left log="$A_OUT/again-$1-${LIFE_N[$1]:-0}.log"
	section "$what: $2"
	life_end "$w" "started afresh before $2"
	log_keep "$w"
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null
	bash "$RIG/start.sh" stop --ours "--$w-only" > "$log" 2>&1
	if ! bash "$RIG/start.sh" "--$w-only" --cell "$SMOKE_CELL" >> "$log" 2>&1; then _rig_stop "the $w's game did not start again" "see $log"; return 1; fi
	if [ "$w" = vm ]; then vm_token_fetch && tunnel || { _rig_stop "the VM's dev channel can't be reached" "after its game was started afresh"; return 1; }; fi
	log_fresh "$w"
	if declare -F autosave_left >/dev/null; then
		left=$(autosave_left "$w"); [ -z "$left" ] || { _rig_stop "autosaves not off" "$w: its game started afresh with them on: $left"; return 1; }
	fi
	[ "$w" = vm ] || no_host_load "started afresh: " || return 1
	SHIELD_GIVEN[$w]=0; SHIELD_POINTS[$w]=""   # a new game's player: none of ours on it
	life_begin "$w"
	mirror_inline mirror_apart
	healed "$what" "before $2 (each life's memory is in the summary)"
}

# ---- self-test: the card, both games faked --------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export VM_SSH SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d)
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	# run <free now> <free once the host is afresh> <... the VM too> <command...>: results, then who was started again, then the verdict
	run() { ( export F=$d/c$SRANDOM$SRANDOM; mkdir -p "$F"; A_OUT=$F/out; a_init c >/dev/null; A_RIG_STOPPED=""; echo "$1" > "$F/free"; H=$2 V=$3; shift 3
		nvidia-smi() { cat "$F/free"; }; mem_read() { echo "private=$((3000 + $(wc -l < "$F/again") * 10)) gpu=2000"; }; : > "$F/again"
		dc() { [ "$2" = where ] && [ "$1" = "${SILENT:-}" ] && { echo "error: timed out waiting for the game's main thread"; return; }; echo "cell=1"; }
		stall_dump() { echo written; }; log_since_mark() { echo "${LOG:-}" | grep -aE -- "$2"; }; log_keep() { :; }; log_fresh() { :; }
		game_again() { life_end "$1" "afresh"; echo "$1" >> "$F/again"; [ "$1" = host ] && echo "$H" > "$F/free" || echo "$V" > "$F/free"; life_begin "$1"; healed "$1 afresh" x; }
		session_up() { echo up >> "$F/again"; }; gather() { echo gather >> "$F/again"; }
		life_begin host; life_begin vm; [ -n "${NEW:-}" ] || life_step see
		( eval "$1"; echo "rc=$?"; pass x y; a_summary ) > "$F/out.txt" 2>&1
		echo "$(tr '\n' ' ' < "$F/again")$(grep -o '^rc=.' "$F/out.txt") $(grep -oE '^VERDICT: [A-Z]+' "$F/out.txt" | cut -c10-)"; cp "$F/out.txt" "$d/last" ); }
	t "room: nothing done" "$(run 6000 0 0 'card_room x')" "rc=0 PASS"
	t "under 2 GB: the host's game afresh, said" "$(run 1900 5000 0 'card_room x'),$(grep -c '^  host afresh' "$d/last")" "host rc=0 PASS,1"
	t "... still under it: the VM's too" "$(run 1900 1950 6000 'card_room x')" "host vm rc=0 PASS"
	t "... both afresh and still under it, over 1 GB: on it goes" "$(run 1900 1500 1600 'card_room x')" "host vm rc=0 PASS"
	t "a game that ran nothing yet is not started again" "$(NEW=1 run 1900 5000 0 'card_room x')" "rc=0 PASS"
	t "before the far trips: the host's, whatever is free, not the VM's" "$(run 8000 8500 0 'card_room x "" fresh')" "host rc=0 PASS"
	t "under 1 GB: the run stops as the rig's, not the mod's" "$(run 1000 9000 0 'card_room x')$(grep -c '^FAILED:' "$d/last"),$(grep -c 'the graphics card is full: .*1000 MB' "$d/last" | sed 's/^[1-9].*/said/')" " RIG0,said"
	t "... after a start afresh too" "$(run 1900 900 0 'card_room x')" "host  RIG"
	t "a card that is not read stops it, as the rig's" "$(run "" 0 0 'card_room x')$(run "No devices were found" 0 0 card_ready)" " RIG RIG"
	t "the preflight reads it" "$(run 6000 0 0 card_ready),$(run 500 0 0 card_ready),$(declare -f step_preflight | grep -c 'card_ready || return')" "rc=0 PASS, RIG,1"
	t "a trip wants 3 GB, and one session after a start afresh" "$(run 2500 6000 0 'card_trip x')" "host up gather rc=0 PASS"
	t "a trip that filled the card stops the run after it, as the rig's" "$(run 900 0 0 'card_left x'),$(run 1100 0 0 'card_left x')" " RIG,rc=0 PASS"
	t "... none is started with room" "$(run 3100 0 0 'card_trip x')" "rc=0 PASS"
	# a game that stopped with its device lost
	GONE="[W] Game thread: no tick for 20 s; the renderer's device: removed, reason 887A0005"
	t "stopped, device lost, card full: the rig's; the step's failures set aside, said" "$(SILENT=vm LOG=$GONE run 123 0 0 'a_attempt_mark; fail mirror z; stall_check y')$(grep -c '^FAILED:' "$d/last"),$(grep -c 'set aside' "$d/last" | sed 's/^[1-9].*/said/'),$(grep -c 'graphics device.*123 MB' "$d/last" | sed 's/^[1-9].*/said/')" " RIG0,said,said"
	t "... a failure of an earlier step stays one" "$(SILENT=vm LOG=$GONE run 123 0 0 'fail early z; a_attempt_mark; stall_check y')" " FAIL"
	t "... full a moment ago, freed by the loss: the rig's too" "$(SILENT=vm LOG=$GONE run 5000 0 0 'CARD_SINCE=$(date +%s); echo "$CARD_SINCE 123" >> "$A_OUT/card.tsv"; stall_check y')" " RIG"
	t "... full in an earlier step only: a FAIL" "$(SILENT=vm LOG=$GONE run 5000 0 0 'CARD_SINCE=$(date +%s); echo "$((CARD_SINCE - 100)) 123" >> "$A_OUT/card.tsv"; stall_check y')" "rc=1 FAIL"
	t "device lost with the card free: a FAIL that says so" "$(SILENT=vm LOG=$GONE run 5000 0 0 'stall_check y'),$(grep -c 'removed, reason 887A0005, with 5000 MB' "$d/last")" "rc=1 FAIL,1"
	t "stopped with a full card, its device not lost: a FAIL" "$(SILENT=vm LOG="the renderer's device: not removed" run 123 0 0 'stall_check y')" "rc=1 FAIL"
	t "in the restore it is written down and the restore goes on" "$(SILENT=vm LOG=$GONE run 123 0 0 'SMOKE_ENDED=1; stall_check y')" "rc=1 RIG"
	# the lives
	t "each life is in the summary, its growth said" "$(run 1900 5000 0 'card_room x; life_end host end; life_end vm end' >/dev/null; grep -E '^  (host|vm), life' "$d/last" | sed 's/ min.*ran:/ ran:/' | tr '\n' '|')" "  host, life 1: 3000 / 2000 / 1900 -> 3000 / 2000 / 1900 (private +0), 0 ran: see; ended: afresh|  host, life 2: 3010 / 2000 / 5000 -> 3010 / 2000 / 5000 (private +0), 0 ran: nothing; ended: end|  vm, life 1: 3000 / 2000 / 1900 -> 3010 / 2000 / 5000 (private +10), 0 ran: see; ended: end|"
	t "... one not read is a ?, not a 0" "$(run 6000 0 0 'mem_read() { :; }; life_end vm end' >/dev/null; grep -c -- '-> ? / ? / 6000 (private not read)' "$d/last")" 1
	# the log of a life before is kept for the checks after it
	t "the log before a start afresh is still read after it" "$( A_OUT=$d/lk; mkdir -p "$A_OUT"; . "$RIG/assert.sh"; HOST_SKSE=$d/skse; mkdir -p "$HOST_SKSE"; L=$HOST_SKSE/SkyrimCoop.log
		printf 'first life\nbefore\n' > "$L"; log_mark host; echo fault-one >> "$L"; log_keep host; printf 'second life\nfault-two\n' > "$L"; log_fresh host; echo fault-three >> "$L"
		log_since_mark host 'fault|before' | tr '\n' ' '; log_mark host; echo fault-four >> "$L"; log_since_mark host fault )" "fault-one fault-two fault-three fault-four"
	t "wired: before each step, after each, at the start and the end; loadprobe before each trip" "$(grep -c 'card_room "\$s"' "$RIG/smoke.sh"),$(grep -c 'life_step "\$s"' "$RIG/smoke.sh"),$(grep -o 'life_begin \$w;' "$RIG/smoke.sh" | wc -l),$(grep -c 'life_end \$w "the end' "$RIG/smoke.sh"),$(grep -c 'card_watch \$\$' "$RIG/smoke.sh"),$(declare -f lp_together lp_phase | grep -c 'lp_room '),$(declare -f step_travel | grep -c 'card_trip ')" "1,1,2,1,1,3,3"
	rm -rf "$d"; [ $bad = 0 ] && echo "card selftest: all ok" || echo "card selftest: FAILED"
	exit $bad
fi
