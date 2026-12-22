#!/bin/bash
# steps/looks.sh: the rig step `looks` (docs/DESIGN.md, "Its face" and "What it is"), sourced by steps.sh: a friend's face
# shows the picture (skin tone, make-up, war paint) their own game shows, and a friend who becomes a vampire is still there.
#
#   step_looks                                  the step (in the default run, late: a changed race is no start for the steps that read a face)
#   bash tools/rig/steps/looks.sh selftest      its reading and its checks with both games faked
#
# What it does:
#   1. The host's face is given a paint and a skin tone of its own (`faces distinct 4`), the VM's a paint (`1`): set-up,
#      said. The faces the run's start set apart (mirror_apart) are put back for it, and set apart again after.
#      Each stand-in's head is drawn by the game's own head building (painted=1). `faces picture` writes, in each game, the
#      picture our own face shows and the one the friend's shows (read back from the graphics card, beside the log). The
#      watcher's of the friend must be the mover's own, compared on a grid of 16 by 16. The two own pictures must not be
#      the same by that rule, or a match would prove nothing (the rig's set-up).
#   2. Each way, the mover becomes a vampire (console `player.setrace`): the watcher's stand-in is there, of the vampire's
#      race, with a face; then the mover is a Nord again, and so is it.
#   3. The game's texture leak is mended in both games: by ours (fix=on) or by the other mod (fix=theirs), said which.
# The faces are put back at the end. Nothing is saved.

LOOKS_WAIT=${LOOKS_WAIT:-30}     # s: for a changed face or race to be shown (faces: 12, and a new 3D)
LOOKS_MEAN=${LOOKS_MEAN:-2}      # of 255: the most the pictures of one face may differ by on the average of all cells ...
LOOKS_WORST=${LOOKS_WORST:-8}     # ... and in the worst cell's worst colour (both the plugin's own rule, src/game/FacePicture.h)
LOOKS_SETS=${LOOKS_SETS:-"host:4 vm:1"}   # the faces distinct sets: 4 has a skin tone of its own, so the two pictures are far apart
LOOKS_VAMPIRE=${LOOKS_VAMPIRE:-"NordRaceVampire 088794"}   # the race's editor ID, its form in Skyrim.esm
LOOKS_NORD=${LOOKS_NORD:-"NordRace 013746"}

# looks_cells <bmp>: the mean of each colour in each cell of a 16 by 16 grid, one a line; nothing for no such picture
looks_cells() {
	local w h row
	[ -s "$1" ] && [ "$(head -c 2 "$1")" = BM ] || return 1
	read -r w h < <(od -An -v -tu4 -j18 -N8 "$1")
	[ "${w:-0}" -ge 16 ] && [ "${h:-0}" -ge 16 ] || return 1
	row=$(((w * 3 + 3) / 4 * 4))
	[ "$(wc -c < "$1")" -ge $((54 + row * h)) ] || return 1
	od -An -v -tu1 -j54 -N$((row * h)) -w$row "$1" | awk -v w="$w" -v h="$h" '
		{ r = int((NR - 1) * 16 / h); for (x = 0; x < w; x++) { k = r * 16 + int(x * 16 / w); n[k]++; for (c = 1; c <= 3; c++) s[k * 3 + c] += $(x * 3 + c) } }
		END { for (k = 0; k < 256; k++) for (c = 1; c <= 3; c++) printf "%.2f\n", s[k * 3 + c] / n[k] }'
}
# looks_off <bmp> <bmp>: how far apart two pictures are, 0 to 255: the mean over all cells and colours, and the worst; ? when
# one is none. looks_alike <mean> <worst>: one face, by the plugin's own rule
looks_alike() { is_num "$1" && is_num "$2" && _cmp "$1" '<=' "$LOOKS_MEAN" && _cmp "$2" '<=' "$LOOKS_WORST"; }
looks_off() {
	local a b
	a=$(looks_cells "$1") && b=$(looks_cells "$2") || { echo "?"; return 1; }
	paste <(echo "$a") <(echo "$b") | awk '{ d = $1 - $2; if (d < 0) d = -d; t += d; if (d > m) m = d; n++ } END { if (n == 768) printf "%.1f %.1f\n", t / n, m; else print "?" }'
}
# looks_fetch <who> <dir>: that game's two pictures of the last `faces picture`, as <who>-ours.bmp and <who>-friend.bmp
looks_fetch() {
	local n
	for n in ours friend; do
		if [ "$1" = host ]; then cp "$HOST_SKSE/SkyrimCoop_face_$n.bmp" "$2/$1-$n.bmp" 2>/dev/null || return 1
		else vmscp "$VM_SSH:$VM_SKSE/SkyrimCoop_face_$n.bmp" "$2/$1-$n.bmp" 2>/dev/null || return 1; fi
	done
}
LOOKS_REPLY=
looks_pictured() { LOOKS_REPLY=$(dc "$1" 'faces picture'); [ "$(field saved "$LOOKS_REPLY")" = 2 ]; }
looks_painted() { [ "$(fc_field "$1" painted)" = 1 ]; }
# looks_wears <watcher> <mover>: its stand-in wears the face the mover's game sent last
looks_wears() { local h; h=$(fc_sent "$2") && fc_wears "$1" "$h"; }
looks_is() { local r; r=$(dc "$1" 'describe standin'); [[ $r == *found=1* ]] && [ "$(field race "$r")" = "Skyrim.esm:$2" ] && [ "$(field 3d "$r")" = 1 ] && [ "$(field face3d "$r")" = 1 ]; }
looks_own() { [ "$(field race "$(dc "$1" 'describe player')")" = "Skyrim.esm:$2" ]; }   # the mover's own race, in its own game
looks_says() { local r; r=$(dc "$1" 'describe standin'); echo "found=$(field found "$r") race=$(field race "$r") 3d=$(field 3d "$r") face3d=$(field face3d "$r")"; }

looks_paint() {
	local w m r d apart off ok=1
	section "looks: a friend's face shows the picture their own game shows (skin tone, make-up, paint)"
	for m in $LOOKS_SETS; do
		w=${m%%:*}; dc "$w" 'faces distinct undo' >/dev/null   # the run's own set-up of the faces, set again below
		r=$(dc "$w" "faces distinct ${m#*:}")
		[[ $r == distinct\ set=* ]] || { rig_setup state "$w: its player's face given a paint of its own" "$(cut -c1-160 <<<"$r")"; ok=0; }
	done
	if [ "$ok" = 1 ]; then
		say "looks: both players' faces painted for the run (faces distinct $LOOKS_SETS)"
		sleep 5   # the face settles: two reads a second apart
		for w in host vm; do
			m=$(other "$w")
			if wait_until "$LOOKS_WAIT" looks_wears "$w" "$m" && wait_until "$LOOKS_WAIT" looks_painted "$w"; then
				pass "$w: its stand-in of the $m has the $m's new face, drawn by the game's own head building" "painted=1"
			else fail "$w: its stand-in of the $m has the $m's new face, drawn by the game's own head building" "$(fc_said "$(fc_friend "$(dc "$w" faces)")" | cut -c1-240) painted=$(fc_field "$w" painted)"; fi
		done
		sleep 3
		d=${A_OUT:?}/looks; mkdir -p "$d"
		for w in host vm; do
			wait_until 10 looks_pictured "$w"; r=$LOOKS_REPLY
			if [[ $r == "error: the friend's face"* ]]; then fail "$w: the friend's face has a picture to show" "$(cut -c1-160 <<<"$r")"; ok=0
			elif [ "$(field saved "$r")" = 2 ] && looks_fetch "$w" "$d"; then say "looks: $w: $(cut -c1-200 <<<"$r")"
			else rig_setup state "$w: writes its two pictures" "$(cut -c1-160 <<<"$r")"; ok=0; fi
		done
	fi
	if [ "$ok" = 1 ]; then
		apart=$(looks_off "$d/host-ours.bmp" "$d/vm-ours.bmp")
		if [ "$apart" != "?" ] && ! looks_alike $apart; then
			pass "looks: the two players' own pictures differ, so a match says something" "mean and worst cell $apart of 255 apart"
			for m in host vm; do
				w=$(other "$m")
				off=$(looks_off "$d/$m-ours.bmp" "$d/$w-friend.bmp")
				if looks_alike $off; then pass "$w: the $m's face shows the very picture the $m's own game shows" "mean and worst cell $off of 255 apart"
				else fail "$w: the $m's face shows the very picture the $m's own game shows" "mean and worst cell $off of 255 apart, at most $LOOKS_MEAN and $LOOKS_WORST"; fi
			done
		else rig_setup state "looks: the two players' own pictures differ" "mean and worst cell $apart of 255 apart: the same by the rule"; fi
	fi
	for w in host vm; do dc "$w" 'faces distinct undo' >/dev/null; done
	mirror_apart   # as the run's start has them
}

looks_vampire() {
	local m=$1 w r race
	w=$(other "$m")
	section "looks: the $m's player becomes a vampire and is still there for the $w"
	if ! wait_until "$LOOKS_WAIT" looks_is "$w" "${LOOKS_NORD#* }"; then
		rig_setup state "$w: the $m's stand-in is a Nord with a face before" "$(looks_says "$w")"; return
	fi
	pass "$w: the $m's stand-in is a Nord with a face before" "$(looks_says "$w")"
	for race in "$LOOKS_VAMPIRE" "$LOOKS_NORD"; do
		r=$(dc "$m" "console player.setrace ${race% *}")
		[ "$r" = ran ] || { rig_broken input "$m: becomes a ${race% *} (console)" "'$r'"; return; }
		wait_until 10 looks_own "$m" "${race#* }" || { rig_setup state "$m: its own player is a ${race% *}" "race=$(field race "$(dc "$m" 'describe player')")"; return; }
		if wait_until "$LOOKS_WAIT" looks_is "$w" "${race#* }"; then pass "$w: the $m is there as a ${race% *}, with a face" "$(looks_says "$w")"
		else fail "$w: the $m is there as a ${race% *}, with a face" "$(looks_says "$w")"; fi
	done
}

looks_leak() {
	local w r f
	section "looks: the game's texture leak is mended in both games"
	for w in host vm; do
		r=$(dc "$w" textures); f=$(field fix "$r")
		# ours counts what it let go: installed alone proves nothing this late in a run
		[ "$f" = on ] && [ "$(field freed "$r")" = 0 ] && f=on-idle
		case "$f" in
			on|theirs) pass "$w: the game's texture leak is mended, by $([ "$f" = on ] && echo ours || echo "the other mod's plugin")" "$(cut -c1-120 <<<"$r")" ;;
			*) fail "$w: the game's texture leak is mended, by ours or the other mod's plugin" "$(cut -c1-160 <<<"$r")" ;;
		esac
	done
}

step_looks() {
	local w
	for w in host vm; do still $w; done
	looks_paint
	looks_vampire vm
	looks_vampire host
	looks_leak
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	: "${VM_SSH:=selftest-no-vm}"; export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
	. "$(dirname "${BASH_SOURCE[0]}")/../steps.sh"
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init lookstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	LOOKS_WAIT=2

	# lb <file> <size> <level>: a grey picture, its left half brighter by 80
	lb() {
		local n=$2 b i
		le() { printf "\\x$(printf %02x $(($1 & 255)))\\x$(printf %02x $((($1 >> 8) & 255)))\\x$(printf %02x $((($1 >> 16) & 255)))\\x00"; }
		{ printf BM; le $((54 + n * n * 3)); le 0; le 54; le 40; le "$n"; le "$n"; head -c 28 /dev/zero
			for ((i = 0; i < n; i++)); do
				for b in $(($3 + 80)) "$3"; do head -c $((n * 3 / 2)) /dev/zero | tr '\0' "\\$(printf %03o "$b")"; done
			done; } > "$1"
	}
	lb "$d/a.bmp" 32 100; lb "$d/b.bmp" 64 102; lb "$d/c.bmp" 32 40; head -c 200 "$d/a.bmp" > "$d/cut.bmp"
	t "off: one face in two sizes" "$(looks_off "$d/a.bmp" "$d/b.bmp")" "2.0 2.0"
	t "off: another face" "$(looks_off "$d/a.bmp" "$d/c.bmp")" "60.0 60.0"
	t "off: a picture cut short is none, never a match" "$(looks_off "$d/cut.bmp" "$d/cut.bmp")" "?"
	t "off: no picture" "$(looks_off "$d/none.bmp" "$d/a.bmp")" "?"

	# Both games faked. LK: ok; other (the VM shows another picture of the host); preset (not drawn by the head building);
	# alike (both players look the same); gone (the friend turned vampire is not there, 0.3.0); leak (nothing mends the leak)
	HOST_SKSE=$d/skse; mkdir -p "$HOST_SKSE"; LKD=$d   # looks_paint has a d of its own
	fake_looks() {
		LK=$1; echo 013746 > "$LKD/race.host"; echo 013746 > "$LKD/race.vm"; : > "$LKD/apart.host"; : > "$LKD/apart.vm"; mirror_apart() { :; }
		vmscp() { case "$1" in *ours*) cp "$LKD/$([ "$LK" = alike ] && echo a || echo c).bmp" "$2" ;; *) cp "$LKD/$([ "$LK" = other ] && echo c || echo b).bmp" "$2" ;; esac; }
		cp "$LKD/a.bmp" "$HOST_SKSE/SkyrimCoop_face_ours.bmp"; cp "$LKD/$([ "$LK" = alike ] && echo a || echo c).bmp" "$HOST_SKSE/SkyrimCoop_face_friend.bmp"
		still() { :; }
		dc() { local r; case "$2" in
			"faces distinct undo") [ -e "$LKD/apart.$1" ] && echo "put back set=0" || echo "error: nothing made distinct"; rm -f "$LKD/apart.$1" ;;
			"faces distinct "*) [ -e "$LKD/apart.$1" ] && { echo "error: already distinct (faces distinct undo first)"; return; }; : > "$LKD/apart.$1"; echo "distinct set=${2##* } tintColors=1:2" ;;
			"faces picture") [ "$LK$1" = blankvm ] && echo "error: the friend's face's picture: no texture" || echo "same=0 saved=2" ;;
			"describe player") echo "what=player race=Skyrim.esm:$(cat "$LKD/race.$1")" ;;
			faces) echo "read=1 hash=AAAAAAAA sessionHash=5AAAAAAA sentHash=AAAAAAAA | facesGivenUp=0 | player 2 face=BBBBBBBB sessionFace=5AAAAAAA in=2 fit=own ownBase=1 agree=1 shown3d=1 painted=$([ "$LK" = preset ] && echo 0 || echo 1)" ;;
			"console player.setrace NordRaceVampire") [ "$LK" = norace ] || echo 088794 > "$LKD/race.$1"; echo ran ;;
			"console player.setrace NordRace") echo 013746 > "$LKD/race.$1"; echo ran ;;
			"describe standin") r=$(cat "$LKD/race.$(other "$1")"); if [ "$LK" = gone ] && [ "$r" = 088794 ]; then echo "what=standin found=0"; else echo "what=standin found=1 race=Skyrim.esm:$r 3d=1 face3d=1"; fi ;;
			textures) echo "fix=$([ "$LK" = leak ] && echo off || { [ "$1" = vm ] && echo theirs || echo on; }) freed=$([ "$LK" = idle ] && echo 0 || echo 120) held=0 cardMB=900 grewMB=0" ;;
			*) echo "error: the fake has no '$2'" ;; esac; }
		( A_OUT=$LKD/lk$1; mkdir -p "$A_OUT"; a_init lk >/dev/null; step_looks >/dev/null; cut -f1 "$A_RESULTS" | sort | uniq -c | awk '{printf "%s:%s ", $2, $1}' )
	}
	t "looks: all of it works" "$(fake_looks ok)" "PASS:13 "
	t "looks: another picture on the friend's face fails" "$(fake_looks other | grep -o 'FAIL:[0-9]*')" FAIL:1
	t "looks: a head not drawn by the game's own building fails, both ways" "$(fake_looks preset | grep -o 'FAIL:[0-9]*')" FAIL:2
	t "looks: two players who look the same prove nothing: the rig's, never a PASS of it" "$(fake_looks alike)" "PASS:10 RIGFAULT:1 "
	t "looks: a friend gone once a vampire fails, both ways" "$(fake_looks gone | grep -o 'FAIL:[0-9]*')" FAIL:2
	t "looks: a leak nobody mends fails, in both" "$(fake_looks leak | grep -o 'FAIL:[0-9]*')" FAIL:2

	t "looks: a friend's face with no picture fails" "$(fake_looks blank | grep -o 'FAIL:[0-9]*')" FAIL:1
	t "looks: a race that never changed is the rig's, not the mod's" "$(fake_looks norace)" "PASS:9 RIGFAULT:2 "
	t "looks: the leak's mend installed, nothing let go: fails" "$(fake_looks idle | grep -o 'FAIL:[0-9]*')" FAIL:1
	t "looks is a step, before final" "$(case " $STEPS " in *" looks "*"final "*) echo yes ;; esac)" yes
	t "looks needs a session" "$(case " $SESSION_STEPS " in *" looks "*) echo yes ;; esac)" yes
	t "looks has its line" "$([ -n "${STEP_INFO[looks]:-}" ] && echo yes)" yes
	[ $bad -eq 0 ] && echo "looks.sh selftest: all ok" || echo "looks.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
