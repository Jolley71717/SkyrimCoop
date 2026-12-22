#!/bin/bash
# steps/maps.sh: the rig step `maps` (docs/DESIGN.md "Map markers shared" and "Friends on the compass and the map"),
# sourced by steps.sh. A place one player discovers is discovered, and can be fast travelled to, on the other's map; each
# friend is drawn on the other's compass, over their head as a name, and on the world and local maps. Not run in a game
# yet.
#
#   step_maps                                  the step
#   bash tools/rig/steps/maps.sh selftest      the step's reading and its checks with both games faked (CI runs it)
#
# Markers, each way (the finder finds, the other is told), both players put together in SMOKE_CELL first (coc):
#   1. A marker neither map has: `mapshare near MAPS_FAR lacking` in the finder's game (MapShare::Command: the markers
#      of its worldspace it cannot fast travel to, nearest first), the nearest the other's `mapshare ref` reads
#      travel=0 too. None is a set-up missing (rig_setup).
#   2. The finder discovers it. The VM walks to it (`walkto <x> <y>`: real movement) when it is within MAPS_WALK, as a
#      player finds a place: the game's discovery (SE 1.7.104 +7607F0) sets visible and fast travel on each marker of
#      its worldspace within the marker's own radius of the player and shows "discovered". Further, or for the host, the
#      game's own call a quest makes to show a place (`mapshare add`: ObjectReference.AddToMap(true), the same flags).
#      The finder's own map must read it visible=1 travel=1 within MAPS_WAIT (not: the input, RIG).
#   3. The other's map reads it visible=1 travel=1 within MAPS_WAIT (MapShare reads each map every 2 s), its applied=
#      up by one or more.
# Friends drawn (`markers`: FriendMarkers::Command), each way (the watcher reads, the friend stands):
#   4. The friend walks MAPS_APART east of the watcher (`walkto <x> <y>`). The watcher's compass draws them (`markers`
#      compass part: frames rising, "player <n> x=<x>") where the compass puts a heading: from the watcher's camera
#      yaw= and the compass's width= and span=, the friend's bearing from the watcher (both `where`) gives an x; the one
#      drawn must be within MAPS_COMPASS_DEG of it. And the game's own compass shows them (`markers` engine part: the
#      compass's update hooked, the friend's id in friends=, frames rising, targets= at least 1: the engine's marker of
#      their stand-in added to the compass's own, so any HUD draws it), each way: both games.
#   5. The watcher puts its crosshair on the stand-in (`lookat <stand-in> aim`: the right stick): its names part draws
#      the friend ("player <n> at=(x,y)").
#   6. The watcher opens its map with its Quick Map key (`pad unplug`, `keys press m`): MapMenu up, its world part
#      drawn with the friend on it; then the local map (`keys press l`, again until the map has flown in and takes it:
#      mp_local): the local part draws the friend (at= or off);
#      the map shut again (`keys press m`, then b until no menu).
#   7. The friend goes inside (coc MAPS_INSIDE: console placement, said): the watcher's compass and world map draw them
#      at the way in (" wayIn").
#   8. Both put back together in SMOKE_CELL (coc).
# Not on the rig: the map's notice ("<friend> found <place>": its words are not read back), a marker of another
# worldspace, a friend's name past LABEL_RANGE.

MAPS_FAR=${MAPS_FAR:-60000}            # u: the markers looked for within this of the finder
MAPS_WALK=${MAPS_WALK:-6000}           # u: a marker the VM walks to when it is within this; further, the game's call
MAPS_WALK_WAIT=${MAPS_WALK_WAIT:-90}   # s: the walk to it
MAPS_WAIT=${MAPS_WAIT:-15}             # s: for a map to read a marker so (the share reads each map every 2 s)
MAPS_APART=${MAPS_APART:-900}          # u: the friend from the watcher for the compass (a bearing a few units of drift do not swing)
MAPS_NAME_NEAR=${MAPS_NAME_NEAR:-150}    # u: the friend walks back this near for the names (the crosshair picks only within fActivatePickLength, 180 by default; f14: 900 u off read on=none)
MAPS_COMPASS_DEG=${MAPS_COMPASS_DEG:-12}  # degrees: the compass's spot of the friend from the bearing the rig works out
MAPS_DRAW_WAIT=${MAPS_DRAW_WAIT:-8}    # s: for a part to draw the friend
MAPS_LOCAL_TRIES=${MAPS_LOCAL_TRIES:-6}  # presses of l to switch the map to its local map (dropped while the camera flies in)
MAPS_LOCAL_WAIT=${MAPS_LOCAL_WAIT:-2}  # s: after each, for the local part to be drawn
MAPS_INSIDE=${MAPS_INSIDE:-RiverwoodSleepingGiantInn}  # an interior near SMOKE_CELL with a load door out to it

# ---- the reading, free of the rig (selftest) ----------------------------------------------------------------------

# mp_lines <reply "head | line | line">: its lines after the head, one a line
mp_lines() { sed 's/ | /\n/g' <<<"$1" | tail -n +2; }
# mp_line <reply> <ref>: that marker's line in it
mp_line() { mp_lines "$1" | grep -m1 "^ref=$2 "; }
# mp_pick <finder's mapshare near lacking> <other's mapshare near lacking>: the nearest marker both lack; 1 when none
mp_pick() {
	local line id o
	while IFS= read -r line; do
		[ "$(field travel "$line")" = 0 ] || continue
		id=$(field ref "$line")
		o=$(mp_line "$2" "$id") || continue
		[ "$(field travel "$o")" = 0 ] || continue
		echo "$id"; return 0
	done < <(mp_lines "$1")
	return 1
}
# mp_found <mapshare ref reply>: the map has it visible and fast-travelable
mp_found() { [ "$(field visible "$1")" = 1 ] && [ "$(field travel "$1")" = 1 ]; }
# mp_part <markers reply> <compass|names|world|local>: that part ("compass frames=N ...")
mp_part() { sed 's/ | /\n/g' <<<"$1" | grep -m1 "^$2 "; }
# mp_spot <part>: its first friend drawn ("player N x=X[ pinned][ wayIn]" or "player N at=(x,y)[ wayIn]" or "player N off")
mp_spot() { grep -oE 'player [0-9]+ (x=-?[0-9]+( pinned)?|at=\(-?[0-9]+,-?[0-9]+\)|off)( wayIn)?' <<<"$1" | head -1; }
# mp_frames <part>: how many times it was drawn
mp_frames() { field frames "$1"; }
# mp_expect_x <watcher "x y z"> <friend "x y z"> <yaw deg> <span deg> <width>: where the compass draws the friend
# (MarkerRules: Bearing = atan2(dx, dy), relative = wrap(bearing - yaw), x = relative / half * halfWidth, pinned at an
# end past half; halfWidth = width / 2 - 6, the marker's half size)
mp_expect_x() {
	awk -v a="$1" -v b="$2" -v yaw="$3" -v span="$4" -v w="$5" 'BEGIN {
		split(a, p, " "); split(b, q, " "); pi = atan2(0, -1)
		r = atan2(q[1] - p[1], q[2] - p[2]) - yaw * pi / 180
		while (r > pi) r -= 2 * pi; while (r <= -pi) r += 2 * pi
		half = span / 2 * pi / 180; hw = w / 2 - 6
		if (r > half) r = half; if (r < -half) r = -half
		printf "%.0f\n", r / half * hw }'
}
# mp_slack <span deg> <width>: MAPS_COMPASS_DEG as compass units
mp_slack() { awk -v span="$1" -v w="$2" -v d="$MAPS_COMPASS_DEG" 'BEGIN { printf "%.0f\n", d / (span / 2) * (w / 2 - 6) }'; }

# ---- the checks (each reads both games through dc) ----------------------------------------------------------------

mp_ref() { dc "$1" "mapshare ref $2"; }
mp_has() { mp_found "$(mp_ref "$1" "$2")"; }
mp_n() { field "$2" "$(dc "$1" mapshare)"; }
# mp_drawn <who> <part> <frames before> [wayIn]: that part was drawn again, with the friend on it (at the way in)
mp_drawn() {
	local p s; p=$(mp_part "$(dc "$1" markers)" "$2"); s=$(mp_spot "$p")
	is_num "$(mp_frames "$p")" && [ "$(mp_frames "$p")" -gt "$3" ] && [ -n "$s" ] || return 1
	[ "${4:-}" != wayIn ] || [[ $s == *" wayIn" ]]
}
mp_menu() { [[ $(dc "$1" where) == *MapMenu* ]]; }
# mp_shown <who> <part> <frames before>: that part was drawn again (the local part counts only while the local map shows)
mp_shown() { local n; n=$(mp_frames "$(mp_part "$(dc "$1" markers)" "$2")"); is_num "$n" && [ "$n" -gt "$3" ]; }
# mp_local <watcher> <local frames before>: its open map switched to the local map (l: the LocalMap user event, PC
# controlmap 0x26). The game drops that event until the map's camera has flown in: MapMenu's LocalMap toggle (SE 1.7.104
# +99ED20, from its user-event message +99C180 case 7) acts only while the camera at +304A0 is in a World state
# (+996A00), not the Transition it opens in (its arrival callback +99F000 turns the markers on). So l is pressed again
# until the local part is drawn: one taken goes local, one dropped does nothing.
mp_local() {
	local w=$1 lf=$2 n
	for ((n = 0; n < MAPS_LOCAL_TRIES; n++)); do
		dc "$w" 'keys press l 100' >/dev/null
		wait_until "$MAPS_LOCAL_WAIT" mp_shown "$w" local "$lf" && return 0
	done
	return 1
}

# mp_way <finder> <other>: the finder discovers a marker both lack; the other's map has it after
mp_way() {
	local f=$1 o=$2 fl ol id line at r how applied0
	section "maps: the $f discovers a place, the $o's map has it"
	fl=$(dc "$f" "mapshare near $MAPS_FAR lacking"); ol=$(dc "$o" "mapshare near $MAPS_FAR lacking")
	[[ $fl == near=* ]] || { rig_broken game "$f: lists the markers it lacks" "$(cut -c1-160 <<<"$fl")"; return 1; }
	[[ $ol == near=* ]] || { rig_broken game "$o: lists the markers it lacks" "$(cut -c1-160 <<<"$ol")"; return 1; }
	id=$(mp_pick "$fl" "$ol") || { rig_setup state "both: a marker near the $f neither map has" "$f: $(cut -c1-300 <<<"$fl")"; return 1; }
	line=$(mp_line "$fl" "$id"); at=$(xyz ' at=' "$line")
	applied0=$(mp_n "$o" applied)
	is_num "$applied0" || { rig_broken game "$o: counts the markers it was told" "$(dc "$o" mapshare | cut -c1-160)"; return 1; }
	how="the game's own call (AddToMap)"
	if [ "$f" = vm ] && is_num "$(field dist "$line")" && [ "$(field dist "$line")" -le "$MAPS_WALK" ] && [ -n "$at" ]; then
		how="walking to it"
		still "$f"
		r=$(dc "$f" "walkto ${at% *} 0.8 300 $MAPS_WALK_WAIT")
		if [[ $r == walking* ]]; then
			wait_until "$MAPS_WALK_WAIT" mp_has "$f" "$id"; still "$f"
		else rig_fault input "$f: walks to the marker $id" "walkto replied '$r'"; fi
		if ! mp_has "$f" "$id"; then
			rig_fault walk "$f: discovers $id by walking to it" "not discovered: $(mp_ref "$f" "$id"); the game's own call instead"
			how="the game's own call (AddToMap), after the walk did not find it"
		fi
	fi
	if ! mp_has "$f" "$id"; then
		r=$(dc "$f" "mapshare add $id")
		[[ $r == adding* ]] || { rig_broken input "$f: puts $id on its map (AddToMap)" "mapshare add replied '$r'"; return 1; }
	fi
	if wait_until "$MAPS_WAIT" mp_has "$f" "$id"; then pass "$f: discovers $id ($how)" "$(mp_ref "$f" "$id")"
	else rig_fault input "$f: discovers $id ($how)" "its map: $(mp_ref "$f" "$id")"; return 1; fi
	if wait_until "$MAPS_WAIT" mp_has "$o" "$id"; then pass "$o: its map has the place the $f found, fast-travelable" "$(mp_ref "$o" "$id")"
	else fail "$o: its map has the place the $f found, fast-travelable" "its map: $(mp_ref "$o" "$id"); $(dc "$o" mapshare | cut -c1-200)"; return 1; fi
	expect_ge "$o: put it on its map itself (applied=)" "$(mp_n "$o" applied)" $((applied0 + 1))
}

# mp_compass <watcher>: the friend walks east of the watcher; the watcher's compass draws them at their bearing
mp_compass() {
	local w=$1 f wp r p frames0 s x want slack span width yaw
	f=$(other "$w")
	section "maps: the $w's compass, names and maps draw the $f"
	for r in "$w" "$f"; do still "$r"; shut_menus "$r" || true; done
	wp=$(pos_of "$w"); [ -n "$wp" ] || { rig_broken game "$w: says where it stands" "$(dc "$w" where | cut -c1-120)"; return 1; }
	set -- $wp
	r=$(dc "$f" "walkto $(awk -v x="$1" -v a="$MAPS_APART" 'BEGIN { printf "%d", x + a }') $(printf '%.0f' "$2") 0.6 80 20")
	[[ $r == walking* ]] && walk_wait "$f" 20 || rig_fault input "$f: walks $MAPS_APART u east of the $w" "walkto replied '$r'"
	frames0=$(mp_frames "$(mp_part "$(dc "$w" markers)" compass)")
	is_num "$frames0" || { rig_broken game "$w: reads its markers" "$(dc "$w" markers | cut -c1-160)"; return 1; }
	if ! wait_until "$MAPS_DRAW_WAIT" mp_drawn "$w" compass "$frames0"; then
		fail "$w: its compass draws the $f" "$(mp_part "$(dc "$w" markers)" compass | cut -c1-200)"
	else
		p=$(mp_part "$(dc "$w" markers)" compass); s=$(mp_spot "$p")
		x=$(sed -n 's/.* x=\(-\?[0-9]*\).*/\1/p' <<<"$s")
		span=$(field span "$(dc "$w" markers)"); width=$(field width "$p"); yaw=$(field yaw "$p")
		if is_num "$x" && is_num "$span" && is_num "$width" && is_num "$yaw"; then
			want=$(mp_expect_x "$(pos_of "$w")" "$(pos_of "$f")" "$yaw" "$span" "$width"); slack=$(mp_slack "$span" "$width")
			expect_le "$w: its compass draws the $f at their bearing (x=$x, the bearing's $want)" "$(awk -v a="$x" -v b="$want" 'BEGIN { d = a - b; print (d < 0 ? -d : d) }')" "$slack" "compass units"
		else
			fail "$w: its compass draws the $f at their bearing" "not read: $(cut -c1-200 <<<"$p")"
		fi
	fi
	mp_engine_check "$w" "$f" "$(sed -n 's/^player \([0-9]*\).*/\1/p' <<<"$s")"
}

# mp_engine_has <who> <player id> <frames before>: the game's own compass showed that friend (the `markers` engine part:
# frames rising, the id in friends=, targets= at least 1: the compass's own count of the markers it was handed)
mp_engine_has() {
	local p; p=$(mp_part "$(dc "$1" markers)" engine)
	[ "$(field hooked "$p")" = 1 ] && is_num "$(field frames "$p")" && [ "$(field frames "$p")" -gt "$3" ] || return 1
	[[ ",$(field friends "$p")," == *",$2,"* ]] && is_num "$(field targets "$p")" && [ "$(field targets "$p")" -ge 1 ]
}
# mp_engine_check <watcher> <friend> <friend's player id>: the watcher's own compass shows the friend's stand-in (the
# engine's marker, not only ours drawn on it): its update hooked, the friend added, the compass handed it
mp_engine_check() {
	local w=$1 f=$2 id=$3 p frames0
	p=$(mp_part "$(dc "$w" markers)" engine); frames0=$(field frames "$p")
	if [ -z "$id" ] || ! is_num "$frames0"; then
		fail "$w: the game's own compass shows the $f (its marker added to the compass's)" "friend id ${id:-not read}; $(cut -c1-200 <<<"${p:-no engine part}")"
		return
	fi
	if wait_until "$MAPS_DRAW_WAIT" mp_engine_has "$w" "$id" "$frames0"; then
		pass "$w: the game's own compass shows the $f (its marker added to the compass's)" "$(mp_part "$(dc "$w" markers)" engine)"
	else
		fail "$w: the game's own compass shows the $f (its marker added to the compass's)" "$(mp_part "$(dc "$w" markers)" engine | cut -c1-200)"
	fi
}

# mp_names <watcher>: the crosshair on the friend's stand-in; the names part draws them
mp_names() {
	local w=$1 f id frames0 r
	f=$(other "$w")
	id=$(field standin "$(dc "$w" standins)")
	[[ $id =~ ^[0-9A-F]{8}$ ]] && [ "$id" != 00000000 ] || { fail "$w: has its stand-in of the $f" "$(dc "$w" standins | cut -c1-160)"; return 1; }
	# the friend walks back near: a crosshair picks nothing past fActivatePickLength (f14: 900 u off, on=none)
	local wp; wp=$(pos_of "$w")
	if [ -n "$wp" ]; then
		set -- $wp
		r=$(dc "$f" "walkto $(printf %.0f "$1") $(printf %.0f "$2") 0.6 $((MAPS_NAME_NEAR - 40)) 20")
		[[ $r == walking* ]] && walk_wait "$f" 20
	fi
	local apart; apart=$(dist2 "$(pos_of "$w")" "$(pos_of "$f")")
	if ! is_num "$apart" || awk -v d="$apart" -v n="$MAPS_NAME_NEAR" 'BEGIN { exit !(d > n + 60) }'; then
		rig_fault walk "$w: the $f walks back within $MAPS_NAME_NEAR u for the names (set-up)" "${apart:-?} u apart: ${WALK_END:-no walk}"; return 1
	fi
	frames0=$(mp_frames "$(mp_part "$(dc "$w" markers)" names)")
	dc "$w" "lookat $id aim" >/dev/null
	if wait_until "$MAPS_DRAW_WAIT" mp_drawn "$w" names "${frames0:-0}"; then pass "$w: names the $f over their head, its crosshair on them" "$(mp_part "$(dc "$w" markers)" names | cut -c1-160)"
	else fail "$w: names the $f over their head, its crosshair on them" "$(mp_part "$(dc "$w" markers)" names | cut -c1-200); aim: $(dc "$w" lookat | cut -c1-120)"; fi
	dc "$w" "lookat stop" >/dev/null
}

# mp_map <watcher> [wayIn]: the watcher's world map, then its local map, draw the friend (at the way in)
mp_map() {
	local w=$1 in=${2:-} f wf lf
	f=$(other "$w")
	wf=$(mp_frames "$(mp_part "$(dc "$w" markers)" world)"); lf=$(mp_frames "$(mp_part "$(dc "$w" markers)" local)")
	dc "$w" 'pad unplug' >/dev/null; sleep 1
	dc "$w" 'keys press m 100' >/dev/null
	if ! wait_until 8 mp_menu "$w"; then rig_fault input "$w: opens its map (m)" "$(dc "$w" where | cut -c1-160)"; shut_menus "$w" || true; return 1; fi
	pass "$w: opens its map (m)" "$(dc "$w" where | grep -oE 'menus=[^ ]*')"
	if wait_until "$MAPS_DRAW_WAIT" mp_drawn "$w" world "${wf:-0}" "$in"; then pass "$w: its world map draws the $f${in:+ at the way in}" "$(mp_part "$(dc "$w" markers)" world | cut -c1-160)"
	else fail "$w: its world map draws the $f${in:+ at the way in}" "$(mp_part "$(dc "$w" markers)" world | cut -c1-200)"; fi
	if [ -z "$in" ]; then
		if ! mp_local "$w" "${lf:-0}"; then fail "$w: its local map draws the $f (l)" "not local after $MAPS_LOCAL_TRIES presses of l: $(mp_part "$(dc "$w" markers)" local | cut -c1-160)"
		elif wait_until "$MAPS_DRAW_WAIT" mp_drawn "$w" local "${lf:-0}"; then pass "$w: its local map draws the $f (l)" "$(mp_part "$(dc "$w" markers)" local | cut -c1-160)"
		else fail "$w: its local map draws the $f (l)" "$(mp_part "$(dc "$w" markers)" local | cut -c1-200)"; fi
	fi
	dc "$w" 'keys press m 100' >/dev/null; sleep 1
	shut_menus "$w" || rig_unhealed input "$w: shuts its map" "$(dc "$w" where | cut -c1-160)"
}

# mp_inside <watcher>: the friend goes inside; the watcher's compass and world map draw them at the way in
mp_inside() {
	local w=$1 f frames0
	f=$(other "$w")
	doors_run "$f: goes inside $MAPS_INSIDE (coc: console placement)" "$f" "console coc $MAPS_INSIDE" ran || return 1
	sleep 5; wait_until 60 in_world "$f" || { rig_unhealed state "$f: inside $MAPS_INSIDE" "$(dc "$f" where | cut -c1-120)"; return 1; }
	frames0=$(mp_frames "$(mp_part "$(dc "$w" markers)" compass)")
	if wait_until "$MAPS_DRAW_WAIT" mp_drawn "$w" compass "${frames0:-0}" wayIn; then pass "$w: its compass draws the $f, inside, at the way in" "$(mp_spot "$(mp_part "$(dc "$w" markers)" compass)")"
	else fail "$w: its compass draws the $f, inside, at the way in" "$(mp_part "$(dc "$w" markers)" compass | cut -c1-200)"; fi
	mp_map "$w" wayIn
}

step_maps() {
	local w
	section "maps: both together in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL" || return
	mp_way vm host
	mp_way host vm
	for w in host vm; do
		section "maps: both together in $SMOKE_CELL ($w watches)"
		doors_coc "$SMOKE_CELL" || return
		mp_compass "$w"
		mp_names "$w"
		mp_map "$w"
		mp_inside "$w"
	done
	section "maps: both back in $SMOKE_CELL"
	doors_coc "$SMOKE_CELL"
}

# ---- self-test: the reading, both games faked ---------------------------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init mapstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	MAPS_WAIT=2 MAPS_DRAW_WAIT=2 MAPS_WALK_WAIT=2 MAPS_LOCAL_TRIES=3 MAPS_LOCAL_WAIT=1

	# replies in the formats the plugin writes (MapShare::Command, FriendMarkers::Command)
	L1='ref=000B6CDF visible=1 travel=0 world=0000003C at=(8249,-57383,0) dist=13549 named=1'
	L2='ref=00016232 visible=0 travel=0 world=0000003C at=(1482,-41162,0) dist=16967 named=1'
	L3='ref=000D9531 visible=0 travel=0 world=0000003C at=(17800,-47300,0) dist=600 named=0'
	t "pick: the nearest both lack" "$(mp_pick "near=2 | $L1 | $L2" "near=2 | $L1 | $L2")" 000B6CDF
	t "pick: one the other has is passed over" "$(mp_pick "near=2 | $L1 | $L2" "near=2 | ${L1/travel=0/travel=1} | $L2")" 00016232
	t "pick: one the other does not list is passed over" "$(mp_pick "near=2 | $L1 | $L2" "near=1 | $L2")" 00016232
	t "pick: none" "$(mp_pick "near=1 | $L1" "near=0" || echo none)" none
	t "found" "$(mp_found "${L1/travel=0/travel=1}" && echo yes)" yes
	t "found: seen, not travelled to, is not" "$(mp_found "$L1" || echo no)" no
	MK='hooks hud=1 map=1 friends=1 here=(cell 00000000 map 0000003C) span=180 | compass frames=120 compass object width=600 yaw=90 player 2 x=-147 | names frames=40 HUD player 2 at=(640,300) | world frames=0 world map | local frames=0 local map camera=none'
	t "part: compass" "$(mp_part "$MK" compass | cut -c1-17)" "compass frames=12"
	t "frames" "$(mp_frames "$(mp_part "$MK" compass)")" 120
	t "spot: compass" "$(mp_spot "$(mp_part "$MK" compass)")" "player 2 x=-147"
	t "spot: names" "$(mp_spot "$(mp_part "$MK" names)")" "player 2 at=(640,300)"
	t "spot: none" "$(mp_spot "$(mp_part "$MK" world)")" ""
	t "spot: pinned and inside" "$(mp_spot 'compass frames=3 c width=600 yaw=0 player 3 x=294 pinned wayIn')" "player 3 x=294 pinned wayIn"
	t "spot: local off" "$(mp_spot 'local frames=3 local map camera=yes player 2 off')" "player 2 off"
	# looking east (yaw 90): a friend due north is a quarter turn left, the compass's left end; due east, its middle
	t "expect: ahead is the middle" "$(mp_expect_x '0 0 0' '900 0 0' 90 180 600)" 0
	t "expect: a quarter turn left is the left end" "$(mp_expect_x '0 0 0' '0 900 0' 90 180 600)" -294
	t "expect: half a quarter right" "$(mp_expect_x '0 0 0' '900 -900 0' 90 180 600)" 147
	t "expect: behind is pinned at an end" "$(mp_expect_x '0 0 0' '-900 -10 0' 90 180 600 | tr -d -)" 294
	t "slack: 12 degrees of 90 on 294 units" "$(mp_slack 180 600)" 39
	# the engine part (FriendMarkers::Command): the game's own compass handed the friend's marker
	EN='hooks hud=1 map=1 friends=1 here=(cell 00000000 map 0000003C) span=180 | compass frames=120 compass object width=600 yaw=90 player 2 x=-147 engine | engine hooked=1 frames=130 added=40 refused=0 friends=2 targets=3 | names frames=40 HUD'
	t "engine: the part" "$(field targets "$(mp_part "$EN" engine)")" 3
	t "engine: the spot still read with engine" "$(mp_spot "$(mp_part "$EN" compass)")" "player 2 x=-147"
	t "engine: shown" "$(dc() { echo "$EN"; }; mp_engine_has host 2 100 && echo yes)" yes
	t "engine: not another friend" "$(dc() { echo "${EN/friends=2/friends=3,12}"; }; mp_engine_has host 2 100 || echo no)" no
	t "engine: one of several" "$(dc() { echo "${EN/friends=2/friends=3,2}"; }; mp_engine_has host 2 100 && echo yes)" yes
	t "engine: no new frame" "$(dc() { echo "$EN"; }; mp_engine_has host 2 130 || echo no)" no
	t "engine: not hooked" "$(dc() { echo "${EN/hooked=1/hooked=0}"; }; mp_engine_has host 2 100 || echo no)" no
	t "engine: the compass handed nothing" "$(dc() { echo "${EN/targets=3/targets=0}"; }; mp_engine_has host 2 100 || echo no)" no
	t "engine: none added" "$(dc() { echo "${EN/friends=2/friends=-}"; }; mp_engine_has host 2 100 || echo no)" no

	# Both games faked: each map's markers (have.<who>: the refs it can travel to), the share (SHARE=1 a marker found in
	# one game reaches the other), and the walk (WALKFIND=1 the walk discovers it).
	fake() {
		FK=$d/fake; rm -rf "$FK"; mkdir -p "$FK"; SHARE=$1; WALKFIND=${2:-1}
		for w in host vm; do : > "$FK/$w.have"; echo 0 > "$FK/$w.applied"; done
	}
	give() { grep -qx "$2" "$FK/$1.have" || echo "$2" >> "$FK/$1.have"; if [ "$SHARE" = 1 ] && ! grep -qx "$2" "$FK/$(other "$1").have"; then echo "$2" >> "$FK/$(other "$1").have"; echo $(($(cat "$FK/$(other "$1").applied") + 1)) > "$FK/$(other "$1").applied"; fi; }
	line() { local l; for l in "$L1" "$L2" "$L3"; do [[ $l == "ref=$2 "* ]] || continue; if grep -qx "$2" "$FK/$1.have"; then l=${l/visible=0/visible=1}; echo "${l/travel=0/travel=1}"; else echo "$l"; fi; done; }
	dc() {
		local w=$1 c=$2 l out="" n=0
		case "$c" in
			"mapshare near"*" lacking") for l in 000D9531 000B6CDF 00016232; do grep -qx "$l" "$FK/$w.have" && continue; out+=" | $(line "$w" "$l")"; n=$((n + 1)); done; echo "near=$n$out" ;;
			"mapshare ref "*) line "$w" "${c#mapshare ref }" ;;
			"mapshare add "*) give "$w" "${c#mapshare add }"; echo "adding ${c#mapshare add } (AddToMap)" ;;
			mapshare) echo "share=1 markers=300 visible=10 discovered=5 baselined=1 reported=1 heard=1 session=2 waiting=0 applied=$(cat "$FK/$w.applied") failed=0 notices=0" ;;
			"walkto 17800 -47300 "*) [ "$WALKFIND" = 1 ] && give "$w" 000D9531; echo "walking to (17800,-47300)" ;;
			walkto) echo "not walking; arrived" ;;
			"walkto stop"|"pad off") echo ok ;;
			*) echo "error: the fake has no '$c'" ;;
		esac
	}
	run() { local sd=$d/r$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init mt >/dev/null; "${@:2}"; a_summary ) 2>&1; }
	verdicts() { grep -oE '^(PASS|FAIL|WARN|RIG|RIGFAULT) ' <<<"$1" | tr -d ' ' | sort | uniq -c | awk '{printf "%s=%s ", $2, $1}'; }

	fake 1; o=$(run 1 mp_way vm host)
	t "way: the VM walks to a near one, the host's map has it" "$(verdicts "$o")" "PASS=3 "
	t "way: ... found by walking" "$(grep -c '^PASS vm: discovers 000D9531 (walking to it)' <<<"$o")" 1
	fake 1; o=$(run 2 mp_way host vm)
	t "way: the host by the game's call, the VM's map has it" "$(verdicts "$o")" "PASS=3 "
	t "way: ... the game's call" "$(grep -c "^PASS host: discovers 000D9531 (the game's own call" <<<"$o")" 1
	fake 0; o=$(run 3 mp_way vm host)
	t "way: nothing shared fails on the other" "$(grep -c '^FAIL host: its map has the place' <<<"$o")" 1
	fake 1 0; o=$(run 4 mp_way vm host)
	t "way: a walk that finds nothing is RIG, then the game's call" "$(grep -c '^RIG .*vm: discovers 000D9531 by walking' <<<"$o"),$(grep -c '^PASS vm: discovers 000D9531 (the game.s own call (AddToMap), after the walk' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,1,0
	fake 1; for l in 000D9531 000B6CDF 00016232; do echo $l >> "$FK/host.have"; done; o=$(run 5 mp_way vm host)
	t "way: none both lack is a set-up missing" "$(grep -c '^RIGFAULT .*a marker near the vm neither map has' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0

	# the compass: the friend walks east of the watcher, who looks east; drawn at its middle (or not)
	cfake() {
		CX=$1 CF=$d/cframes; echo 10 > "$CF"
		dc() {
			case "$2" in
				where) if [ "$1" = host ]; then echo "cell=00000000 world=0000003C pos=(0,0,0) heading=0 menus=HUD_Menu modal=0"; else echo "cell=00000000 world=0000003C pos=(900,0,0) heading=0 menus=HUD_Menu modal=0"; fi ;;
				markers) echo $(($(cat "$CF") + 5)) > "$CF"; echo "hooks hud=1 map=1 friends=1 here=(cell 00000000 map 0000003C) span=180 | compass frames=$(cat "$CF") compass object width=600 yaw=90${CX:+ player 2 x=$CX} | engine hooked=1 frames=$(cat "$CF") added=1 refused=0 friends=${CE:-2} targets=1 | names frames=0 HUD | world frames=0 w | local frames=0 l" ;;
				"walkto "[0-9]*) echo "walking" ;;
				walkto) echo "not walking; arrived" ;;
				*) echo ok ;;
			esac
		}
	}
	cfake 4; o=$(run c1 mp_compass host); t "compass: drawn at the friend's bearing, and on the game's own compass, passes" "$(verdicts "$o")" "PASS=2 "
	CE=- cfake 4; o=$(CE=- run c4 mp_compass host); t "compass: the game's own compass not showing the friend fails" "$(grep -c '^FAIL host: the game.s own compass shows the vm' <<<"$o"),$(grep -c '^PASS host: its compass draws the vm at their bearing' <<<"$o")" 1,1
	cfake -200; o=$(run c2 mp_compass host); t "compass: drawn off the bearing fails" "$(grep -c '^FAIL host: its compass draws the vm at their bearing' <<<"$o")" 1
	cfake ""; o=$(run c3 mp_compass host); t "compass: not drawn fails" "$(grep -c '^FAIL host: its compass draws the vm' <<<"$o")" 1

	# the map: opened with m, the friend on the world and local maps. Like the game, the first <drop> presses of l are
	# dropped (the camera still flying in); the world part is drawn while it is not local, the local part while it is
	mfake() {
		MW=$1 MD=${2:-0} MO=$d/mopen ML=$d/mlocal MF=$d/mframes MLF=$d/mlframes MP=$d/lpresses; rm -f "$MO" "$ML"; echo 0 > "$MF"; echo 0 > "$MLF"; echo 0 > "$MP"
		dc() {
			case "$2" in
				where) if [ -e "$MO" ]; then echo "cell=00000000 world=0000003C pos=(0,0,0) menus=HUD_Menu,MapMenu modal=0"; else echo "cell=00000000 world=0000003C pos=(0,0,0) menus=HUD_Menu modal=0"; fi ;;
				"keys press m 100") if [ -e "$MO" ]; then rm -f "$MO" "$ML"; else touch "$MO"; fi; echo pressed ;;
				"keys press l 100") echo $(($(cat "$MP") + 1)) > "$MP"; [ -e "$MO" ] && [ "$(cat "$MP")" -gt "$MD" ] && touch "$ML"; echo pressed ;;
				markers) local s=""; [ -e "$MO" ] && [ "$MW" = 1 ] && s=" player 2 at=(10,20)"
					if [ -e "$ML" ]; then echo $(($(cat "$MLF") + 1)) > "$MLF"; elif [ -e "$MO" ]; then echo $(($(cat "$MF") + 1)) > "$MF"; fi
					echo "hooks hud=1 map=1 friends=1 here=(cell 00000000 map 0000003C) span=180 | compass frames=1 c | names frames=0 HUD | world frames=$(cat "$MF") world map$s | local frames=$(cat "$MLF") local map camera=yes$s" ;;
				*) echo ok ;;
			esac
		}
	}
	mfake 1; o=$(run m1 mp_map vm); t "map: opened, the friend on both maps, shut" "$(verdicts "$o")" "PASS=3 "
	mfake 1 2; o=$(run m3 mp_map vm); t "map: l dropped while the map flies in is pressed again" "$(verdicts "$o"),$(cat "$MP")" "PASS=3 ,3"
	mfake 1 9; o=$(run m4 mp_map vm); t "map: never local fails, l pressed MAPS_LOCAL_TRIES times" "$(grep -c '^FAIL vm: its local map draws the host (l).*not local after 3 presses' <<<"$o"),$(cat "$MP")" 1,3
	mfake 0; o=$(run m2 mp_map vm); t "map: the friend not drawn fails on both maps" "$(grep -c '^FAIL vm: its world map draws' <<<"$o"),$(grep -c '^FAIL vm: its local map draws' <<<"$o")" 1,1

	# the step is wired into the harness: in STEPS before final, a session step, in the default run
	t "maps is a step, before final" "$(case " $STEPS " in *" maps "*" final "*) echo yes;; esac)" yes
	t "maps needs a session" "$(case " $SESSION_STEPS " in *" maps "*) echo yes;; esac)" yes
	t "maps runs by default" "$(case " $OPTIN_STEPS " in *" maps "*) echo no;; *) echo yes;; esac)" yes
	t "maps has its line" "$([ -n "${STEP_INFO[maps]:-}" ] && echo yes)" yes
	[ $bad -eq 0 ] && echo "maps.sh selftest: all ok" || echo "maps.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
