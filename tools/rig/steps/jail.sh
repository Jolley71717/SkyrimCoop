# steps/jail.sh: the rig step `jail`, sourced by steps.sh. Two players serve time in the same hold's jail, and each gets back
# what they were taken in with. Not run in a game yet.
#
#   bash tools/rig/steps/jail.sh selftest      the step's reading and its checks with both games faked
#
# An arrest moves all a player carries into a chest that the hold's crime data names, the same form in both games
# (docs/DESIGN.md, "Containers and loot"): shared as a container is, the first player out took the other's things too, out of
# every copy.
#   1. Both players together, each given things of its own (console additem, set-up), its counts noted.
#   2. The host is jailed, then the VM: `console player.gotojail <crime faction>`, the arrest's own call (PlayerCharacter::
#      GoToPrison, SE 1.7.104 +759E50, from console +3680E0). Each is read in the jail with none of its things, and each game's
#      chest holds its own player's counts and nothing of the friend's: without that the rest says nothing.
#   3. The host serves its time (`console servetime`: ServePrisonTime +75A390; its first call only starts the fade, so it is
#      given once more when the player is still in after JAIL_FADE, said) with the VM still in: it has its counts back, the
#      VM's chest holds what it held; then the VM the same.
#   4. All of it with the VM out first; then each jailed alone with the other free, whose counts never change.
#   5. Each jailed player's `loot`: its moves counted as kept, stash, none sent.
# Not here: a tempered or an enchanted item (the console makes none; unit tests), a bounty and the talk with the guard.
# Serving time passes days; each game's hour is written in the report, not judged (the shared clock may put a friend's back).

JAIL_FACTION=${JAIL_FACTION:-000267EA}  # CrimeFactionWhiterun (Skyrim.esm); the next two are of its crime data
JAIL_CHEST=${JAIL_CHEST:-000267E8}      # the chest a prisoner's things go to (PLCN)
JAIL_CELL=${JAIL_CELL:-0004A376}        # the cell of its jail, where WhiterunPrisonMarker 000267E4 stands
JAIL_ITEMS="0000000F 0001397E 00012E49" # gold, iron daggers, iron armor
declare -A JAIL_GIVE=([host]="500 3 0" [vm]="120 2 1")
JAIL_WAIT=${JAIL_WAIT:-60}              # s: for the load into the jail and out of it
JAIL_FADE=${JAIL_FADE:-10}              # s: after the first servetime, before it is given again

jl_in() { local w; w=$(dc "$1" where); [ "$(field cell "$w")" = "$JAIL_CELL" ]; }
jl_out() { in_world "$1" && ! jl_in "$1"; }
# jl_has <who>: that player's counts of JAIL_ITEMS, "a b c"; jl_chest <who>: that game's chest's; a ? for one not read
jl_has() { local i n o=""; for i in $JAIL_ITEMS; do n=$(field count "$(dc "$1" "drops count $i")"); o="$o ${n:-?}"; done; echo "${o# }"; }
jl_chest() { local i n r o=""; r=$(dc "$1" "loot inv $JAIL_CHEST"); for i in $JAIL_ITEMS; do n=$(loot_count "$r" "$i"); o="$o ${n:-?}"; done; echo "${o# }"; }
_jl_is() { [ "$("$1" "$2")" = "$3" ]; }
# jl_expect <check> <jl_has|jl_chest> <who> <counts>: read so within LOOT_WAIT
jl_expect() {
	if wait_until "$LOOT_WAIT" _jl_is "$2" "$3" "$4"; then pass "$1" "gold, daggers, armor: $4"
	else fail "$1" "gold, daggers, armor: want $4, read $("$2" "$3")"; fi
}
# jl_ready <label>: neither player is in a jail, both chests are empty of the three (a leg that broke off may leave some)
jl_ready() {
	local w c
	for w in host vm; do
		if jl_in "$w"; then rig_fault state "$1: nobody in jail before it" "the $w is"; return 1; fi
		c=$(jl_chest "$w"); [ "$c" = "0 0 0" ] || { rig_fault state "$1: the jail's chests are empty before it" "the $w's holds $c"; return 1; }
	done
}
# jl_give <who>: its things (set-up); its counts then in JL_OWN[who]
declare -A JL_OWN=() JL_SENT=() JL_STASH=()
jl_give() {
	local w=$1 i n c l; read -ra n <<<"${JAIL_GIVE[$w]}"; i=0
	for c in $JAIL_ITEMS; do
		[ "${n[$i]}" = 0 ] || doors_run "$w: given its things (console player.additem, set-up)" "$w" "console player.additem $c ${n[$i]}" ran || return 1
		i=$((i + 1))
	done
	sleep 2; JL_OWN[$w]=$(jl_has "$w"); l=$(dc "$w" loot); JL_SENT[$w]=$(field sent "$l"); JL_STASH[$w]=$(loot_kept "$l" stash)
	[[ ${JL_OWN[$w]} != *\?* && ${JL_OWN[$w]} != "0 "* ]] || { rig_fault state "$w: has things of its own (set-up)" "gold, daggers, armor: ${JL_OWN[$w]}"; return 1; }
	say "$w: carries (gold, daggers, armor): ${JL_OWN[$w]}"
}
# jl_jail <label> <who>: into the jail, stripped, the things in that game's chest; 1 when the set-up did not take
jl_jail() {
	local label=$1 w=$2
	doors_run "$label: the $w is jailed (console player.gotojail, set-up)" "$w" "console player.gotojail $JAIL_FACTION" ran || return 1
	wait_until "$JAIL_WAIT" jl_in "$w" && wait_until "$JAIL_WAIT" in_world "$w" || { rig_fault state "$label: the $w is jailed (console player.gotojail, set-up)" "not in the jail's cell $JAIL_CELL after $JAIL_WAIT s: $(dc "$w" where | cut -c1-120)"; return 1; }
	# not stripped: nothing of this leg can be told (the arrest's own work, not the mod's)
	wait_until "$LOOT_WAIT" _jl_is jl_has "$w" "0 0 0" || { rig_fault state "$label: the $w's things are taken from it" "it still has $(jl_has "$w")"; return 1; }
	pass "$label: the $w is in jail, its things taken" "$(dc "$w" where | cut -c1-60)"
	jl_expect "$label: the $w's game has the $w's things in the jail's chest, no more and no less" jl_chest "$w" "${JL_OWN[$w]}"
}
# jl_serve <label> <who>: serves its time and has its things back
jl_serve() {
	local label=$1 w=$2 l stash sent
	doors_run "$label: the $w serves its time (console servetime)" "$w" "console servetime" ran || return 1
	if ! wait_until "$JAIL_FADE" jl_out "$w"; then
		if jl_in "$w"; then say "$label: the $w: servetime again: the first call starts the fade (+75A390)"; dc "$w" "console servetime" >/dev/null; fi
		wait_until "$JAIL_WAIT" jl_out "$w" || { rig_fault state "$label: the $w serves its time (console servetime)" "still in after $JAIL_WAIT s: $(dc "$w" where | cut -c1-120)"; return 1; }
	fi
	jl_expect "$label: the $w is out with all it was taken in with, and nothing more" jl_has "$w" "${JL_OWN[$w]}"
	jl_expect "$label: ... and its game's chest is empty" jl_chest "$w" "0 0 0"
	l=$(dc "$w" loot); stash=$(loot_kept "$l" stash); sent=$(field sent "$l")
	if is_num "$stash" && is_num "${JL_STASH[$w]}" && [ "$stash" -gt "${JL_STASH[$w]}" ]; then pass "$label: the $w's moves in and out of the chest count as its own (kept= stash)" "${JL_STASH[$w]} -> $stash"
	else fail "$label: the $w's moves in and out of the chest count as its own (kept= stash)" "kept=$(field kept "$l"), stash before ${JL_STASH[$w]}"; fi
	expect_eq "$label: none of the $w's moves sent to its friend (sent=)" "$sent" "${JL_SENT[$w]}"
	for l in host vm; do say "$label: the $l's clock: $(dc "$l" clock | cut -c1-120)"; done
}
# jail_both_way <first out> <second out>: the host jailed first, always
jail_both_way() {
	local a=$1 b=$2 w label="jail: both in, the $1 out first"
	section "$label"
	jl_ready "$label" || return 0
	for w in host vm; do jl_give "$w" || return 0; done
	jl_jail "$label" host && jl_jail "$label" vm || return 0
	jl_expect "$label: the host's chest holds its own still, with the vm's things taken too" jl_chest host "${JL_OWN[host]}"
	jl_serve "$label" "$a" || return 0
	jl_in "$b" || { rig_fault state "$label: the $b is in jail still" "$(dc "$b" where | cut -c1-120)"; return 0; }
	jl_expect "$label: the $b, still in, has its things in its chest still" jl_chest "$b" "${JL_OWN[$b]}"
	jl_serve "$label" "$b"
	jl_expect "$label: the $a's things are the same with both out" jl_has "$a" "${JL_OWN[$a]}"
}
# jail_one_way <who> <the free one>
jail_one_way() {
	local a=$1 b=$2 w label="jail: the $1 alone, the $2 free"
	section "$label"
	jl_ready "$label" || return 0
	for w in host vm; do jl_give "$w" || return 0; done
	jl_jail "$label" "$a" || return 0
	jl_expect "$label: the free $b keeps its things as the $a goes in" jl_has "$b" "${JL_OWN[$b]}"
	jl_expect "$label: the free $b's game has nothing in the chest" jl_chest "$b" "0 0 0"
	jl_serve "$label" "$a"
	jl_expect "$label: ... and as the $a comes out" jl_has "$b" "${JL_OWN[$b]}"
}
# jail_free: whoever a broken leg left in jail is let out, so that the next step finds nobody there
jail_free() {
	local w i
	for w in host vm; do
		jl_in "$w" || continue
		for i in 1 2; do dc "$w" "console servetime" >/dev/null; wait_until "$JAIL_FADE" jl_out "$w" && break; done
		if jl_out "$w"; then healed "jail: the $w let out after a leg that broke off" "servetime"; else rig_unhealed state "jail: the $w let out after a leg that broke off" "$(dc "$w" where | cut -c1-120)"; fi
	done
}
step_jail() {
	leg jail_both_way host vm; jail_free
	leg jail_both_way vm host; jail_free
	leg jail_one_way host vm; jail_free
	leg jail_one_way vm host; jail_free
	gather "after the jail"
}

# ---- self-test: both games faked --------------------------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export VM_SSH SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d)
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }; gather() { :; }; JAIL_WAIT=2; JAIL_FADE=2; LOOT_WAIT=2; FK=$d/fk
	# The fake: <who>.<item> what a player has, <who>.c<item> what its game's chest holds, <who>.jail 1 in. MODE: good; shared (a
	# put or a take is made in the friend's chest too, as before the fix); sent; nostrip; nojail; stays (servetime does nothing).
	v() { cat "$FK/$1" 2>/dev/null || echo 0; }; put() { echo "$2" > "$FK/$1"; }
	fake() { rm -rf "$FK"; mkdir -p "$FK"; MODE=$1; put host.0000000F 7; }
	dc() {
		local w=$1 o i n; o=$(other "$w")
		case "$2" in
			where) [ "$(v $w.jail)" = 1 ] && echo "cell=$JAIL_CELL world=00000000 pos=(1,2,3) menus=HUD_Menu modal=0" || echo "cell=00009732 world=0000003C pos=(1,2,3) menus=HUD_Menu modal=0" ;;
			"drops count "*) echo "count=$(v $w.${2##* })" ;;
			"loot inv "*) echo "ref=$JAIL_CHEST items=3 |$(for i in $JAIL_ITEMS; do n=$(v $w.c$i); [ "$n" = 0 ] || echo -n " $i:$n:misc:shared"; done)" ;;
			loot) echo "installed=1 sent=$(v $w.sent) kept=$([ "$(v $w.stash)" = 0 ] && echo - || echo "quest:1,stash:$(v $w.stash)")" ;;
			clock) echo "day=3 hour=9.00" ;;
			"console player.additem "*) read -r _ _ i n <<<"$2"; put $w.$i $(($(v $w.$i) + n)); echo ran ;;
			"console player.gotojail "*) echo ran; [ $MODE = nojail ] && return; put $w.jail 1; [ $MODE = nostrip ] && return
				for i in $JAIL_ITEMS; do n=$(v $w.$i); put $w.$i 0; put $w.c$i $(($(v $w.c$i) + n)); [ $MODE = shared ] && put $o.c$i $(($(v $o.c$i) + n)); done
				moved $w ;;
			"console servetime") echo ran; [ $MODE = stays ] && return; [ "$(v $w.fade)" = 0 ] && { put $w.fade 1; return; }; put $w.fade 0; put $w.jail 0
				for i in $JAIL_ITEMS; do n=$(v $w.c$i); put $w.$i $(($(v $w.$i) + n)); put $w.c$i 0; [ $MODE = shared ] && put $o.c$i 0; done; moved $w ;;
			*) echo "error: the fake has no '$2'" ;;
		esac
	}
	moved() { if [ $MODE = shared ] || [ $MODE = sent ]; then put $1.sent $(($(v $1.sent) + 3)); fi; [ $MODE = shared ] || put $1.stash $(($(v $1.stash) + 3)); }
	run() { ( A_OUT=$d/o$SRANDOM$SRANDOM; mkdir -p "$A_OUT"; a_init jl >/dev/null; A_RIG_STOPPED=""; "$@" >/dev/null 2>&1; cp "$A_RESULTS" "$d/last"; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}' ); }
	has() { grep -cE "$1" "$d/last"; }
	fake good;    t "both in, both out with their own" "$(run jail_both_way host vm)" "PASS=15 "
	fake good;    t "the VM out first" "$(run jail_both_way vm host)" "PASS=15 "
	fake good;    t "one alone, the other free" "$(run jail_one_way host vm)" "PASS=9 "
	fake good;    t "the whole step" "$(run step_jail | grep -oE 'FAIL|RIG|HEAL')" ""
	fake shared;  run jail_both_way host vm >/dev/null
	t "a chest shared as a container is FAILS: the chest holds the friend's, the first out takes them" "$(has $'^FAIL.*the vm.s game has the vm.s things.*'),$(has '^FAIL.*the host is out with all'),$(has '^FAIL.*the vm, still in, has its things'),$(has '^FAIL.*kept= stash'),$(has '^FAIL.*sent=')" "1,1,1,2,2"
	fake sent;    run jail_one_way vm host >/dev/null; t "a move told to the friend FAILS" "$(has '^FAIL'),$(has '^FAIL.*sent=')" "1,1"
	fake nostrip; t "nothing taken: the rig's, and no pass of what came back" "$(run jail_one_way host vm)$(has '^PASS')" "RIG=1 0"
	fake nojail;  t "a gotojail that does nothing is the rig's" "$(run jail_both_way host vm)" "RIG=1 "
	fake stays;   t "a servetime that does nothing is the rig's" "$(run jail_one_way host vm | grep -oE 'RIG=1|FAIL')" "RIG=1"
	fake good; put vm.c0001397E 4; t "a chest that is not empty before is the rig's" "$(run jail_both_way host vm)" "RIG=1 "
	fake good; put vm.jail 1; put vm.fade 1; t "one left in jail is let out, said" "$(run jail_free)$(v vm.jail)" "HEAL=1 0"
	rm -rf "$d"; [ $bad = 0 ] && echo "jail selftest: all ok" || echo "jail selftest: FAILED"
	exit $bad
fi
