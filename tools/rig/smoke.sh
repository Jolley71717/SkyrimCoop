#!/bin/bash
# smoke.sh [--only step,...] [--skip step,...] [--build <folder>] [--cell <cell>] [--join url|dev|url-first] [--keep]
#          [--no-encounter-watch]
# smoke.sh --list | --restore <run folder> | --accept-ini <run folder> (only on the host's user's word) | --selftest
#
# The functional test of two games of Skyrim with a verdict: named steps (steps.sh), each a set of asserting checks read
# from both games' developer channels and plugin logs, both directions wherever something moves; a summary that ends in
# VERDICT: PASS, FAIL or RIG (assert.sh); an exit code that is the number of failed checks (0 = PASS). Fast checks of
# what the mod does, not a soak: a full run is about ten minutes. tools/rig/README.md says how to read it, and how each
# new feature adds its own step.
#
# What a run does, in order:
#   1. backs up both machines' Skyrim.ini and SkyrimPrefs.ini, copies both Saves folders whole (each file's SHA-256
#      checked against the copy's) and notes both SkyrimCoop.dll; a copy that is not whole stops the run
#   2. --build <folder>: installs that build on both machines (install.sh; both games closed first)
#   3. closes a game left running, turns the game's autosaves off in both machines' ini files and reads them back (else
#      the run stops), then starts both games (start.sh --cell <cell>: coc from the main menu, never Continue or Load),
#      and stops at once if the host's game has loaded a save since it started (on every run, whatever steps are picked)
#   4. marks both plugin logs and the crash logs, then runs the steps, each behind a state guard: a player out of the
#      world is put back with coc, a walk left going is stopped, games not in one session are joined again (each a HEAL);
#      a game under 20 ticks a second (its display asleep?) or a state that stays wrong is a RIGFAULT and the step is not
#      run. A step that meets a rig fault (a walk that never got going, a press that never reached the game) runs once
#      more, its lines from the fault on set aside (VOID). Two rig-broken failures stop the run (the breaker).
#      All along, a watch reads the host's `downed` every 2 s (steps.sh down_watch): its player down (a step let it be
#      hurt to 0) closes the host's game before the bleed-out can end in a death and a loaded save, and stops the run
#      (rig broken); each step's guard checks both games the same way. The downed step alone pauses it for its own down
#      of the host's player (steps.sh down_pause: never past 12 s before the bleed-out ends); each step's end ends a pause.
#   5. restores, always, even after a stop or Ctrl-C: pads off, sessions left, the VM's test save moved aside (never
#      deleted), leftover join tasks removed; then (unless --keep) both games closed, both ini files put back byte for
#      byte, --build's install undone and both DLLs checked to be the ones from before, start.ps1's game tasks removed
#      from the VM, and both Saves folders compared with how they were. A changed save is only reported: nothing in a
#      Saves folder is put back, overwritten or deleted by this script (its own test save is moved aside, above).
#   6. the summary and the verdict.
#
# --only/--skip pick steps by name (--list shows them). --cell (default Riverwood) is where coc puts the players.
# --join dev (the default, about 17 s a join) tells the VM's game the lobby id; --join url gives the VM's Steam the
# lobby's steam://joinlobby address, the path an accepted invite takes (about 2 min a join, rejoins too: the menu group
# and the soak pass it; a run whose --only names menu and that names no join takes url). --join url-first: url for the run's
# first join (menu's, or join's when menu is not run), dev for every rejoin after it: one invite's path a run, short rejoins. --keep leaves both games
# running and in the world after the run; the rest of the restore (the ini files, --build's install undone and both DLLs
# checked, the game tasks, the Saves listings) is then done by --restore <run folder>, once both games are closed.
# --no-encounter-watch lets a build without the developer channel's `encounters` be tested: without the switch the preflight
# stops there, as the run could not see a random encounter walk into a step. The summary says it was given.
# CHECK_DLL=<md5> fails the run unless both machines run that build.
#
# Hold the rig: bash $STAGE/rigq.sh take <name>, then SKYRIMCOOP_RIG_OWNER=<name>. Fallout 4 must not be running.
join_asked=${JOIN:-}   # a JOIN from the environment, before steps.sh gives its default
. "$(dirname "${BASH_SOURCE[0]}")/assert.sh"
. "$RIG/crashlib.sh"
. "$RIG/steps.sh"
set -u

only=""; skip=""; build=""; keep=""; mode=run; restore_from=""
while [ $# -gt 0 ]; do
	case "$1" in
	--only) only=${2//,/ }; shift ;;
	--skip) skip=${2//,/ }; shift ;;
	--build) build=$2; shift ;;
	--cell) SMOKE_CELL=$2; shift ;;
	--join) JOIN=$2; join_asked=$2; shift ;;
	--keep) keep=1 ;;
	--list) mode=list ;;
	--restore) mode=restore; restore_from=$2; shift ;;
	--accept-ini) mode=accept; restore_from=$2; shift ;;
	--selftest) mode=selftest ;;
	--no-encounter-watch) NO_ENCOUNTER_WATCH=1 ;;
	*) sed -n '2,4p' "$0"; exit 2 ;;
	esac
	shift
done
for s in $only $skip; do case " $STEPS " in *" $s "*) ;; *) echo "no step '$s' (steps: $STEPS)"; exit 2 ;; esac; done
# the menu group keeps the invite's path: --only naming menu, with no join asked for, joins by steam://joinlobby
case " $only " in *" menu "*) [ -n "$join_asked" ] || { JOIN=url; echo "--only names menu: --join url (an invite's path)"; } ;; esac
case $JOIN in url|dev|url-first) ;; *) echo "--join url, dev or url-first"; exit 2 ;; esac
[[ $SMOKE_CELL =~ ^[A-Za-z0-9_]+$ ]] || { echo "--cell takes a cell's editor id (letters, digits and _ only)"; exit 2; }
[ -n "$(place_row "$SMOKE_CELL")" ] || { echo "--cell $SMOKE_CELL: no such row in tools/rig/places.sh, so nobody could tell whether a player got there: add it"; exit 2; }
[ -z "$build" ] || { [ -f "$build/SkyrimCoop.dll" ] && [ -f "$build/SkyrimCoop.pdb" ]; } || { echo "--build: no SkyrimCoop.dll and SkyrimCoop.pdb in '$build'"; exit 2; }
# a step runs unless --skip names it; with --only, only those named; a step of OPTIN_STEPS (steps.sh) only when --only names it
selected() { case " $skip " in *" $1 "*) return 1 ;; esac; if [ -z "$only" ]; then case " $OPTIN_STEPS " in *" $1 "*) return 1 ;; esac; return 0; fi; case " $only " in *" $1 "*) return 0 ;; esac; return 1; }

if [ $mode = list ]; then
	for s in $STEPS; do printf '  %-12s %s\n' "$s" "${STEP_INFO[$s]}"; done
	exit 0
fi

# --- backup and restore ----------------------------------------------------------------------------------------
INIS="Skyrim.ini SkyrimPrefs.ini"
_md5s_host() { (cd "$HOST_MYGAMES" && md5sum $INIS 2>/dev/null) | awk '{print $2, $1}'; }
_md5s_vm() { vmssh "\$d = \"\$env:USERPROFILE\\Documents\\My Games\\Skyrim Special Edition\"; foreach (\$f in 'Skyrim.ini', 'SkyrimPrefs.ini') { if (Test-Path \"\$d\\\$f\") { \$f + ' ' + (Get-FileHash -Algorithm MD5 -LiteralPath \"\$d\\\$f\").Hash.ToLower() } }"; }
# Names, sizes and times of a Saves folder, sorted; kept in the run's folder and compared, never printed (a save's name
# can hold a character's name).
_saves_host() { (cd "$HOST_MYGAMES/Saves" 2>/dev/null && find . -maxdepth 1 -type f -printf '%f\t%s\t%T@\n' | sort); }
_saves_vm() { vmssh '$d = "$env:USERPROFILE\Documents\My Games\Skyrim Special Edition\Saves"; Get-ChildItem $d -File -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { "{0}`t{1}`t{2}" -f $_.Name, $_.Length, $_.LastWriteTimeUtc.Ticks }' | sort; }
# SHA-256 of every file of a Saves folder, its subfolders' too, sorted, with no names (a name's letters can come through
# ssh in another code page); then one line "files <count>". "files none" when there is no such folder; nothing at all when
# ssh gave no answer, so a lost link never reads as an empty folder.
_sha_dir() { [ -d "$1" ] || { echo "files none"; return; }; (cd "$1" && find . -type f -exec sha256sum -b {} + | sed 's/^\\//' | cut -c1-64 | sort | awk '{print} END {print "files " NR}'); }
_saves_sha_host() { _sha_dir "$HOST_MYGAMES/Saves"; }
_saves_sha_vm() { vmssh '$d = "$env:USERPROFILE\Documents\My Games\Skyrim Special Edition\Saves"; if (-not (Test-Path -LiteralPath $d)) { "files none"; exit }; $h = @(Get-ChildItem -LiteralPath $d -File -Recurse -Force -ErrorAction Stop | ForEach-Object { (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName -ErrorAction Stop).Hash.ToLower() } | Sort-Object); $h; "files " + $h.Count' | LC_ALL=C sort; }
_saves_fetch_host() { cp -rp "$HOST_MYGAMES/Saves" "$1/"; }
_saves_fetch_vm() { vmscp -r "$VM_SSH:$VM_MYGAMES/Saves" "$1/"; }
# saves_copy host|vm <backup folder>: that machine's Saves folder copied whole into <backup folder>/<machine>/Saves, and
# the copy's hashes the same as the folder's, read after the copy (a save written meanwhile fails it). 1 when it is not.
saves_copy() {
	local w=$1 to=$2/$1 want got
	lock_keepalive
	want=$(_saves_sha_$w | LC_ALL=C sort); [[ $want == *"files "* ]] || return 1
	[ "$want" = "files none" ] && { echo "$want" > "$2/$w-saves.sha256"; return 0; }
	_saves_fetch_$w "$to" 2>/dev/null || return 1
	lock_keepalive
	got=$(_sha_dir "$to/Saves" | LC_ALL=C sort); want=$(_saves_sha_$w | LC_ALL=C sort)
	[ "$got" = "$want" ] || return 1
	echo "$got" > "$2/$w-saves.sha256"
}
saves_count() { sed -n 's/^files //p' "$1"; }

# The game's autosaves, off for a run (the steps wait, travel and open menus, and an autosave takes the place of the
# oldest one). Read in SE 1.7.104's code: every autosave (wait, rest, travel, the timed one, a script's) checks
# bDisableAutoSave:SaveGame of Skyrim.ini (+623160, +625B90), off by default; the four bSaveOn of SkyrimPrefs.ini's [MAIN] (+741370 rest,
# +7414C0 wait, +988600 the timed one, when the menu opens) are set to 0 as well, so either file alone is enough.
# fAutosaveEveryXMins is left as it is: 0 does not turn the timed autosave off, it makes it due at every menu opened
# (+6233C0: minutes since the last save > the setting). What is left is a script's forced save (bAllowScriptedForceSave).
AUTOSAVE_OFF="Skyrim.ini:SaveGame:bDisableAutoSave=1 SkyrimPrefs.ini:MAIN:bSaveOnPause=0 SkyrimPrefs.ini:MAIN:bSaveOnWait=0 SkyrimPrefs.ini:MAIN:bSaveOnRest=0 SkyrimPrefs.ini:MAIN:bSaveOnTravel=0"
# ini_get <file> <section> <key>: the values the key has in that section (names in any case), one space between
ini_get() { LC_ALL=C awk -v s="[$2]" -v k="$3" '{ sub(/\r$/, "") } /^[ \t]*\[/ { t = $0; gsub(/^[ \t]+|[ \t]+$/, "", t); in_s = tolower(t) == tolower(s); next }
	in_s && (i = index($0, "=")) { n = substr($0, 1, i - 1); v = substr($0, i + 1); gsub(/[ \t]/, "", n); gsub(/^[ \t]+|[ \t]+$/, "", v); if (tolower(n) == tolower(k)) out = out (out == "" ? "" : " ") v } END { print out }' "$1"; }
# ini_set <file> <section> <key> <value>: the key set in that section: each line of it replaced, or one added right under
# the section's head, or the section added at the end. Every other line stays as it is.
ini_set() {
	LC_ALL=C awk -v s="[$2]" -v k="$3" -v val="$4" 'BEGIN { BINMODE = 3 } { l = $0; cr = sub(/\r$/, "", l) ? "\r" : ""; if (NR == 1) eol = cr; line[NR] = $0; t = l; gsub(/^[ \t]+|[ \t]+$/, "", t)
		if (t ~ /^\[/) { in_s = tolower(t) == tolower(s); if (in_s && !head) head = NR }
		else if (in_s && (i = index(l, "="))) { n = substr(l, 1, i - 1); gsub(/[ \t]/, "", n); if (tolower(n) == tolower(k)) { line[NR] = k "=" val cr; done = 1 } } }
		END { for (j = 1; j <= NR; j++) { printf "%s\n", line[j]; if (!done && j == head) printf "%s=%s%s\n", k, val, eol }
			if (!done && !head) printf "%s%s\n%s=%s%s\n", s, eol, k, val, eol }' "$1" > "$1.new" && cat "$1.new" > "$1" && rm -f "$1.new"
}
_ini_fetch() { if [ "$1" = host ]; then cp "$HOST_MYGAMES/$2" "$3"; else vmscp "$VM_SSH:$VM_MYGAMES/$2" "$3"; fi; }
_ini_put() { if [ "$1" = host ]; then cp "$3" "$HOST_MYGAMES/$2"; else vmscp "$3" "$VM_SSH:$VM_MYGAMES/$2"; fi; }
# autosave_left <host|vm>: the settings of AUTOSAVE_OFF that do not read as they must in that machine's files, read afresh
autosave_left() {
	local d f e k v; d=$(mktemp -d)
	for f in $INIS; do _ini_fetch "$1" "$f" "$d/$f" 2>/dev/null || echo -n "$f (not read) "; done
	for e in $AUTOSAVE_OFF; do IFS=: read -r f e k <<<"$e"; v=${k#*=}; k=${k%%=*}
		[ -f "$d/$f" ] && [ "$(ini_get "$d/$f" "$e" "$k")" != "$v" ] && echo -n "$k "; done
	rm -rf "$d"
}
# autosaves_off: both machines' ini files set so and read back, with both games closed (a game reads them as it starts);
# the run stops when a game will not close or a setting does not read back. restore_ini puts the files back.
autosaves_off() {
	local w d f e s k left
	if ! games_down; then bash "$RIG/start.sh" stop --ours > "$A_OUT/stop-before-ini.log" 2>&1; healed "set-up: both games closed" "one was left running: its autosaves can only be turned off before it starts"; fi
	wait_until 30 games_down || { _rig_stop "autosaves not off" "a game still runs 30 s after start.sh stop (or the VM gives no answer): the ini files are read as a game starts"; return 1; }
	d=$(mktemp -d)
	for w in host vm; do
		for f in $INIS; do
			_ini_fetch $w "$f" "$d/$f" 2>/dev/null || continue
			for e in $AUTOSAVE_OFF; do [ "${e%%:*}" = "$f" ] || continue; IFS=: read -r _ s k <<<"$e"; ini_set "$d/$f" "$s" "${k%%=*}" "${k#*=}"; done
			_ini_put $w "$f" "$d/$f" 2>/dev/null
		done
		left=$(autosave_left $w)
		[ -z "$left" ] || { rm -rf "$d"; _rig_stop "autosaves not off" "$w: not read back as set: $left(a run would write autosaves over the old ones)"; return 1; }
	done
	rm -rf "$d"
	pass "set-up: the game's autosaves are off on both machines" "read back from both ini files"
}
# a cut copy could never be put back: each copy against the md5 of the file it was taken from
ini_copies_good() { local w; for w in host vm; do diff <(cd "$1/$w" && md5sum $INIS 2>/dev/null | awk '{print $2, $1}' | tr -d '*') <(tr -d '*\r' < "$1/$w.md5") >/dev/null || return 1; done; }
smoke_backup() {
	local b=$A_OUT/backup f w
	mkdir -p "$b/host" "$b/vm"
	for f in $INIS; do cp -p "$HOST_MYGAMES/$f" "$b/host/" 2>/dev/null; vmscp "$VM_SSH:$VM_MYGAMES/$f" "$b/vm/" 2>/dev/null; done
	_md5s_host > "$b/host.md5"; _md5s_vm > "$b/vm.md5"
	_saves_host > "$b/host-saves.tsv"; _saves_vm > "$b/vm-saves.tsv"
	dll_md5 host > "$b/host-dll.md5"; dll_md5 vm > "$b/vm-dll.md5"
	for w in host vm; do
		saves_copy $w "$b" || { _rig_stop "no backup of the saves" "the $w's Saves folder could not be copied whole into $b/$w (not read, no room, or a save written meanwhile): nothing is changed without a backup"; return 1; }
	done
	pass "backup: both machines' Saves folders, whole" "host $(saves_count "$b/host-saves.sha256") files, VM $(saves_count "$b/vm-saves.sha256"), each copy's SHA-256 the same"
	if [ "$(wc -l < "$b/host.md5")" = 2 ] && [ "$(wc -l < "$b/vm.md5")" = 2 ] && [ -s "$b/host/Skyrim.ini" ] && [ -s "$b/vm/Skyrim.ini" ] && [ -s "$b/host/SkyrimPrefs.ini" ] && [ -s "$b/vm/SkyrimPrefs.ini" ] && ini_copies_good "$b"; then
		: > "$b/whole"; BACKUP_OK=1
		pass "backup: both machines' Skyrim.ini and SkyrimPrefs.ini" "$b ($(wc -l < "$b/host-saves.tsv") host saves and $(wc -l < "$b/vm-saves.tsv") VM saves listed)"
	else
		_rig_stop "no backup" "the ini files of both machines could not all be copied into $b: nothing is changed without a backup"
	fi
}
# restore_ini <backup folder>: puts back both ini files, byte for byte, each machine on its own: one that fails or gives no
#     answer never keeps the other from its files. The files as they are now are copied first, into <the restore's
#     folder>/ini-before-restore/<machine>: a setting somebody changed since the run is not lost. A copy that fails, and that
#     machine's files are left; a missing or empty file has nothing to keep. A machine whose files are back is marked in the
#     run folder (ini-restored-host, ini-restored-vm), and a second --restore leaves its files alone; not while a game runs
#     there: it read "autosaves off" and may write it back as it quits.
restore_ini() { local w; for w in host vm; do _restore_ini_on $w "$1"; done; }
_restore_ini_on() {
	local w=$1 b=$2 f n lens run to=$A_OUT/ini-before-restore/$1 name="restore: the $([ "$1" = vm ] && echo VM || echo host)'s ini files are as before the run"; run=$(dirname "$b")
	[ ! -e "$run/ini-restored-$w" ] || { pass "$name" "settled already ($(cat "$run/ini-restored-$w")): left as they are now"; return; }
	mkdir -p "$to"; lens=$(_ini_lens_$w | tr -d '\r')
	for f in $INIS; do
		n=$(awk -v f="$f" '$1 == f {print $2}' <<<"$lens")
		case $n in
		"") fail "$name" "no answer about $f on the $w: nothing was overwritten there"; return ;;
		none|0) ;;
		*) _ini_fetch $w "$f" "$to/$f" 2>/dev/null && [ "$(wc -c < "$to/$f" | tr -d ' ')" = "$n" ] || { fail "$name" "$f as it is now could not be copied into $to: nothing was overwritten there"; return; } ;;
		esac
	done
	[ -z "$(ls "$to")" ] || echo "restore: the $w's ini files as they were just now are kept in $to (a setting changed since the run is there)"
	for f in $INIS; do [ -s "$b/$w/$f" ] && ! cmp -s "$b/$w/$f" "$to/$f" && _ini_put $w "$f" "$b/$w/$f" 2>/dev/null; done
	diff <(_md5s_$w) "$b/$w.md5" >/dev/null || { fail "$name" "their md5 differ from $b/$w.md5 after putting the backup back. If this can never pass: $(accept_way "$run")"; return; }
	_closed $w || { fail "$name" "they are back, but a game runs there (or it can't be told): it may have read autosaves off, and write that as it quits. Quit it from its own menu, then --restore again"; return; }
	date '+put back %Y-%m-%d %H:%M:%S' > "$run/ini-restored-$w"
	pass "$name" "byte for byte"
}
_closed() { awards_gone "$1"; }
# _ini_lens_<machine>: each ini file with its size, or "none" when there is no such file; nothing when there is no answer
_ini_lens_host() { local f; for f in $INIS; do if [ -e "$HOST_MYGAMES/$f" ]; then echo "$f $(wc -c < "$HOST_MYGAMES/$f" | tr -d ' ')"; else echo "$f none"; fi; done; }
_ini_lens_vm() { vmssh "\$d = \"\$env:USERPROFILE\\Documents\\My Games\\Skyrim Special Edition\"; foreach (\$f in 'Skyrim.ini', 'SkyrimPrefs.ini') { if (Test-Path \"\$d\\\$f\") { \$f + ' ' + (Get-Item -Force -LiteralPath \"\$d\\\$f\").Length } else { \$f + ' none' } }"; }
# the way past a restore that can never pass. It leaves the settings as they are, so on the host it is its user's to decide.
accept_way() { echo "bash tools/rig/smoke.sh --accept-ini $1 leaves both machines' ini files as they are now and counts them as settled; ONLY ON THE WORD OF THE HOST'S USER, as these are their settings (autosaves may be off)"; }
accept_ini() {
	local w
	[ -e "$1/backup/whole" ] || { echo "--accept-ini: no whole backup in '$1': nothing to accept"; return 2; }
	for w in host vm; do [ -e "$1/ini-restored-$w" ] || { date '+accepted as they were, not put back, %Y-%m-%d %H:%M:%S' > "$1/ini-restored-$w"; echo "$w: ini files accepted as they are; the backup stays in $1/backup/$w"; }; done
}
# the host's process list that can't be read is not "no game" (awards.sh)
games_down() { awards_gone host && ! running_vm "$GAME_EXE"; }
# open_game: what to say of a game that is still open as a run's files are to go back. One the rig did not start is somebody's
# own: never "start.sh stop", which would kill it.
open_game() {
	local g; g=$(awards_game host)
	if [ -z "$g" ]; then echo "whether a Skyrim runs on the host can't be told (its process list gave no answer): try again"
	elif [ -n "$(awards_foreign host)" ]; then echo "SOMEBODY'S OWN SKYRIM IS OPEN ON THE HOST. It runs with autosaves OFF and with this run's test build: save by hand, then quit it from its own menu"
	else echo "a game still runs (or the VM gives no answer): bash tools/rig/start.sh stop --ours closes the rig's own"; fi
}
# unrestored <checks folder>: the newest earlier run whose backup was whole and whose ini files were never put back. A new
# run's backup would take its "autosaves off" for the normal state.
unrestored() {
	local d
	for d in $(ls -dt "$1"/skyrim-smoke-*/ 2>/dev/null); do d=${d%/}; [ -e "$d/backup/whole" ] && [ ! -e "$d/restored" ] && { [ ! -e "$d/ini-restored-host" ] || [ ! -e "$d/ini-restored-vm" ]; } && { echo "$d"; return; }; done
}
# builds_left <checks folder>: earlier runs whose test build was never taken out: their install records are still live
# (install.sh undo renames a record). Only a run with the "whole" mark: --restore of an older folder would put its ini files back again.
builds_left() {
	local d live; live=$(ls "$STAGE/skyrim-install" 2>/dev/null; vmssh "Get-ChildItem '$VM_DIR' -File -Filter 'vm-record-*.tsv' -ErrorAction SilentlyContinue | ForEach-Object { \$_.Name }" | tr -d '\r')
	for d in "$1"/skyrim-smoke-*/; do d=${d%/}; [ -s "$d/build-record" ] && [ -e "$d/backup/whole" ] && [ ! -e "$d/restored" ] && grep -qxE "(host|vm)-record-$(cat "$d/build-record")\.tsv" <<<"$live" && echo "$d"; done
}

SMOKE_ENDED=""
smoke_restore() {
	[ -n "$SMOKE_ENDED" ] && return; SMOKE_ENDED=1
	[ -n "${DOWN_FLAG:-}" ] && : > "$DOWN_FLAG.off"   # the watch of the host's downed ends (the restore leaves the session)
	local b=$A_OUT/backup w r stamp
	section "restore"
	if [ -z "${BACKUP_OK:-}" ]; then warn "restore: nothing to put back" "the run stopped before its backup was whole: it changed nothing on either machine, and leaves them as they are"; return; fi
	# the host's user may have opened a Skyrim of their own since the rig's ended: it is told nothing from here on (dc), and
	# stop --ours leaves it open
	r=$(awards_foreign host); [ -z "$r" ] || { echo "$r" > "$A_OUT/awards-lost"; warn "restore: the host's game is ours" "$r"; }
	stall_check "as the run ends, after ${STEP_BEFORE:-the start}"   # steps/ready.sh: a game that stopped is dumped before anything closes it
	for w in host vm; do life_end $w "the end of the run"; done
	mirror_apart_undo   # steps/mirror.sh: the faces the run set apart put back, in memory
	forms_restore   # steps/forms.sh: the VM's load order put back if that step left it changed (it closes the VM's game then)
	for w in host vm; do still $w; encounters_back $w; done   # a soak on these games (--keep) has them, as real play does
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null
	stamp=$(date +%Y%m%d-%H%M%S)
	# the VM's test save: moved aside into the project's folder on the VM, never deleted
	r=$(vmssh "\$d = \"\$env:USERPROFILE\\Documents\\My Games\\Skyrim Special Edition\\Saves\"; \$m = '$VM_DIR\\saves-moved-$stamp'; \$f = @(Get-ChildItem \$d -File -Filter '$SAVE_NAME.*' -ErrorAction SilentlyContinue); if (\$f.Count) { New-Item -ItemType Directory -Force \$m | Out-Null; \$f | Move-Item -Destination \$m }; 'moved ' + \$f.Count")
	[[ $r == moved* ]] && pass "restore: the VM's test save is moved aside" "${r#moved } file(s) into $VM_DIR\\saves-moved-$stamp" || warn "restore: the VM's test save is moved aside" "no answer over ssh: look in the VM's Saves for $SAVE_NAME.*"
	vm_tasks_gone "SkyrimCoop-Join-*" "no join task left on the VM"
	if [ -n "$keep" ]; then
		compare_saves "$b"
		echo "--keep: both games left running. Once they are closed: bash tools/rig/smoke.sh --restore $A_OUT"
	else
		bash "$RIG/start.sh" stop --ours >/dev/null 2>&1
		# a game still up writes its ini as it quits and holds its DLL: the rest waits for --restore once it is closed
		if wait_until 30 games_down; then pass "restore: both games closed" ""; restore_closed "$b"
		else r=$(open_game); fail "restore: both games closed" "$r"
			echo "restore: the ini files, the install and the DLLs are not put back yet. $r. Then: bash tools/rig/smoke.sh --restore $A_OUT"; fi
	fi
}
# vm_tasks_gone <task name pattern> <check>: the VM's scheduled tasks of that name are removed (a join task names the
# host's Steam id; start.ps1 leaves one task per game it starts)
vm_tasks_gone() {
	local r
	r=$(vmssh "\$t = @(Get-ScheduledTask -TaskName '$1' -ErrorAction SilentlyContinue); \$t | Unregister-ScheduledTask -Confirm:\$false -ErrorAction SilentlyContinue; 'removed ' + \$t.Count")
	[[ $r == removed* ]] && pass "restore: $2" "${r#removed } removed" || warn "restore: $2" "no answer over ssh"
}
# saves_changed <listing before> <listing now>: what changed, in counts (a save's name is never printed)
saves_changed() { awk -F'\t' 'NR == FNR { a[$1] = $0; next } { if (!($1 in a)) n++; else if (a[$1] != $0) c++; delete a[$1] } END { for (k in a) g++; printf "%d new, %d changed, %d gone", n, c, g }' "$1" "$2"; }
# move_new_saves <backup folder>: with SMOKE_NEW_SAVES=move (play rounds, where a new game together makes each player's
# own first save), a save that is new in the run is moved, never deleted, into $STAGE/<run folder>-moved-saves (the VM's
# into $VM_DIR\<run folder>-moved-saves) and counted, before the folders are compared. A changed or gone save is still
# reported and left as it is. Without it, nothing is moved.
_new_saves() { awk -F'\t' 'NR == FNR { a[$1]; next } !($1 in a) { print $1 }' "$1" "$2"; }
_saves_move_vm() { local list; list=$(paste -sd'|' "$1" | sed "s/'/''/g"); vmssh "\$d = \"\$env:USERPROFILE\\Documents\\My Games\\Skyrim Special Edition\\Saves\"; \$t = '$2'; New-Item -ItemType Directory -Force \$t | Out-Null; \$n = 0; '$list'.Split('|') | ForEach-Object { Move-Item -LiteralPath (Join-Path \$d \$_) -Destination \$t -ErrorAction SilentlyContinue; if (\$?) { \$n++ } }; 'moved ' + \$n"; }
move_new_saves() {
	[ "${SMOKE_NEW_SAVES:-}" = move ] || return 0
	local b=$1 run h n=0 c f r; run=$(basename "$(dirname "$b")"); h=$(mktemp)
	_new_saves "$b/host-saves.tsv" <(_saves_host) > "$h"
	if [ -s "$h" ]; then mkdir -p "$STAGE/$run-moved-saves"
		while IFS= read -r f; do mv -n -- "$HOST_MYGAMES/Saves/$f" "$STAGE/$run-moved-saves/" && [ ! -e "$HOST_MYGAMES/Saves/$f" ] && n=$((n + 1)); done < "$h"
		c=$(wc -l < "$h"); [ $n -eq $c ] && pass "restore: the host's new saves are moved aside" "$n file(s) into $STAGE/$run-moved-saves" || fail "restore: the host's new saves are moved aside" "only $n of $c moved into $STAGE/$run-moved-saves (one of that name there already?): the rest are still in the Saves folder"; fi
	_new_saves "$b/vm-saves.tsv" <(_saves_vm) > "$h"
	if [ -s "$h" ]; then r=$(_saves_move_vm "$h" "$VM_DIR\\$run-moved-saves" | tr -d '\r')
		# proof: r is compared only when it starts with "moved", the VM's own answer; the list c counts is not empty (-s above)
		c=$(wc -l < "$h"); if [[ $r != moved* ]]; then warn "restore: the VM's new saves are moved aside" "no answer over ssh"; elif [ "${r#moved }" = "$c" ]; then pass "restore: the VM's new saves are moved aside" "$c file(s) into $VM_DIR\\$run-moved-saves"; else fail "restore: the VM's new saves are moved aside" "only ${r#moved } of $c moved into $VM_DIR\\$run-moved-saves: the rest are still in the Saves folder"; fi; fi
	rm -f "$h"
}
# compare_saves <backup folder>: the host's saves never change in a run; the VM's only by its test save, moved aside. A
# change is reported and left as it is: what to do with a save is the maintainer's to say, and the copies are there.
compare_saves() {
	local b=$1
	move_new_saves "$b"
	if diff -q <(_saves_host) "$b/host-saves.tsv" >/dev/null; then pass "restore: the host's Saves folder is as before" "$(wc -l < "$b/host-saves.tsv") files, unchanged"
	elif [ "${mode:-}" = restore ]; then warn "restore: the host's Saves folder is as before" "it changed since the run's start: $(saves_changed "$b/host-saves.tsv" <(_saves_host)). Saves made after the run are its user's own; nothing was touched, the copies from before are in $b/host/Saves"
	else fail "restore: the host's Saves folder is as before" "it changed in the run (the host's game must never save): $(saves_changed "$b/host-saves.tsv" <(_saves_host)). Nothing was put back; the copies from before are in $b/host/Saves"; fi
	if diff -q <(_saves_vm) "$b/vm-saves.tsv" >/dev/null; then pass "restore: the VM's Saves folder is as before" "$(wc -l < "$b/vm-saves.tsv") files, unchanged"
	else warn "restore: the VM's Saves folder is as before" "it changed in the run, with autosaves off: $(saves_changed "$b/vm-saves.tsv" <(_saves_vm)). Nothing was put back; the copies from before are in $b/vm/Saves: look before the next run"; fi
}
# restore_closed <backup folder>: the restore once both games are closed, at the end of a run or later by --restore after
# --keep: both ini files byte for byte, the build's install undone (when the run tried one: the run folder's
# "build-record" file names its install record, written before the install began, so a half-done install is undone
# too) and both DLLs the ones from before, start.ps1's game tasks removed, the tunnel closed, both Saves
# folders compared. The run folder is then marked "restored", so it is never put back twice (a second install.sh undo
# would take out an older install), but only when this restore had no FAIL: a failed undo or DLL check can be tried
# again with --restore.
restore_closed() {
	local b=$1 r run fails0; run=$(dirname "$b")
	fails0=$(grep -c '^FAIL' "$A_RESULTS" 2>/dev/null); fails0=${fails0:-0}
	restore_ini "$b"
	if [ -s "$run/build-record" ]; then
		bash "$RIG/install.sh" undo --record "$(cat "$run/build-record")" --missing-ok > "$A_OUT/install-undo.log" 2>&1 && pass "restore: the build's install undone" "" || fail "restore: the build's install undone" "install.sh undo failed: $A_OUT/install-undo.log"
	fi
	expect_eq "restore: the host's SkyrimCoop.dll is the one from before" "$(dll_md5 host)" "$(cat "$b/host-dll.md5")"
	expect_eq "restore: the VM's SkyrimCoop.dll is the one from before" "$(dll_md5 vm)" "$(cat "$b/vm-dll.md5")"
	vm_tasks_gone "SkyrimCoop-Game-*" "no game task left on the VM"
	r=$(tunnel_pid); [ -n "$r" ] && taskkill //PID "$r" //F >/dev/null 2>&1
	compare_saves "$b"
	r=$(grep -c '^FAIL' "$A_RESULTS" 2>/dev/null); r=${r:-0}
	if [ "$r" -eq "$fails0" ]; then date '+%Y-%m-%d %H:%M:%S' > "$run/restored"
	else echo "restore: $((r - fails0)) check(s) failed; $run is not marked restored, so --restore $run can try again"; fi
}
a_on_stop() {  # a run stopped by the breaker or a signal: the crash scan, then the restore
	[ -n "${CRASH_SCANNED:-}" ] || [ ! -f "$A_OUT/crash-before-host.txt" ] || { CRASH_SCANNED=1; crash_scan "at the stop"; }
	smoke_restore
}

if [ $mode = accept ]; then rig_guard || exit 2; accept_ini "$restore_from"; exit $?; fi

if [ $mode = restore ]; then
	[ -f "$restore_from/backup/host.md5" ] || { echo "--restore: no backup in '$restore_from'"; exit 2; }
	[ ! -e "$restore_from/restored" ] || { echo "--restore: '$restore_from' was put back already ($(cat "$restore_from/restored")): nothing to do"; exit 2; }
	[ -e "$restore_from/backup/whole" ] || { echo "--restore: '$restore_from' has no mark of a whole backup: it may be older than the user's own files of today. Nothing was put back; its copies are in $restore_from/backup"; exit 2; }
	rig_guard || exit 2
	games_down || { echo "--restore: nothing put back yet, a game writes its ini as it quits. $(open_game)"; exit 2; }
	A_OUT=$restore_from/restore-$(date +%Y%m%d-%H%M%S); a_init restore >/dev/null; section "restore"
	restore_closed "$restore_from/backup"; a_summary
fi

# --- the run ---------------------------------------------------------------------------------------------------
if [ $mode = run ]; then
	rig_guard || exit 2
	one_smoke || exit 2
	a_init smoke
	JOIN_MARK=$A_OUT/joined-once; rm -f "$JOIN_MARK"   # --join url-first: made at the run's first session (steps.sh join_way)
	a_log_to "$A_OUT/run.log"   # a tee that Ctrl-C does not kill, so the restore still runs and is logged
	# a TERM from the watch of the host's downed (steps.sh down_watch) stops the run as rig broken; any other signal is an
	# interrupted run
	DOWN_FLAG=$A_OUT/host-downed
	smoke_signal() { trap '' INT TERM PIPE; down_stopped "$DOWN_FLAG" || a_interrupted; exit 1; }
	trap smoke_signal INT TERM
	lock_keepalive
	section "set-up"
	no_fallout || _rig_stop "Fallout 4 runs" "Fallout 4 runs on the rig: one game at a time"
	left=$(awards_foreign); [ -z "$left" ] || _rig_stop "a game the rig may not touch" "$left"
	left=$(unrestored "$CHECKS"); [ -z "$left" ] || _rig_stop "an earlier run was never restored" "$left: the ini files still have its autosaves off, and this run's backup would take that for normal. First: bash tools/rig/smoke.sh --restore $left . If that can never pass: $(accept_way "$left")"
	left=$(builds_left "$CHECKS" | paste -sd' '); [ -z "$left" ] || warn "set-up: no earlier run's test build is left installed" "never taken out: $left (smoke.sh --restore <run folder> does it, both games closed)"
	smoke_backup
	forms_heal      # steps/forms.sh: a load order an earlier run left changed is put back before the games start (or the run stops)
	if [ -n "$build" ]; then
		games_down || bash "$RIG/start.sh" stop --ours > "$A_OUT/stop-before-install.log" 2>&1
		# the run's own install record, named before the install begins: the restore (now, or --restore after --keep)
		# undoes whatever of it was written, also when the install stopped half way, and puts back what was there before
		rec=smoke-$(basename "$A_OUT" | tr -c 'A-Za-z0-9_\n-' _); echo "$rec" > "$A_OUT/build-record"; echo "$build" > "$A_OUT/build"
		if bash "$RIG/install.sh" --build "$build" --record "$rec" > "$A_OUT/install.log" 2>&1; then
			pass "set-up: the build is installed on both" "$(md5sum < "$build/SkyrimCoop.dll" | cut -d' ' -f1)"
		else _rig_stop "install failed" "install.sh --build $build failed: $A_OUT/install.log"; fi
		CHECK_DLL=${CHECK_DLL:-$(md5sum < "$build/SkyrimCoop.dll" | cut -d' ' -f1)}
	fi
	autosaves_off
	sides=""
	running_host "$GAME_EXE" || sides="host"
	running_vm "$GAME_EXE" || sides="$sides vm"
	if [ -n "$sides" ]; then
		flag=""; [ "$sides" = host ] && flag=--host-only; [ "$sides" = " vm" ] && flag=--vm-only
		if bash "$RIG/start.sh" --cell "$SMOKE_CELL" $flag > "$A_OUT/start.log" 2>&1; then healed "set-up: both games running" "started:$sides (start.sh --cell $SMOKE_CELL)"
		else rig_unhealed game "set-up: both games running" "start.sh failed for$sides: $(tail -3 "$A_OUT/start.log" | tr '\n' ' ' | cut -c1-200)"; _rig_stop "the games did not start" "see $A_OUT/start.log"; fi
	fi
	# starting a game may put an ini back from a backup of its own (start.ps1): the files it started with are read once more
	for w in host vm; do left=$(autosave_left $w); [ -z "$left" ] || _rig_stop "autosaves not off" "$w: its game started with them on: $left"; done
	# every run, whatever steps are picked: a host game that loaded a save (the maintainer's own?) is not run on
	no_host_load "set-up: "
	vm_token_fetch && tunnel || rig_broken ssh "set-up: the VM's dev channel is reachable" "no token read, or no tunnel made"
	awards_guard "set-up" && pass "set-up: achievements are kept from both players" "keeps awards off: exit=1 in both games; asked again around every step and after each load"
	log_mark host; log_mark vm; crash_mark
	for w in host vm; do life_begin $w; done   # steps/card.sh: each game's memory, and the card both share
	card_watch $$ &
	down_watch $$ "$DOWN_FLAG" &

	# run <step>: one step behind the state guard; a rig fault in a step that can run again runs it once more
	RERUN_STEPS="see move_vm move_host gait"
	run() {
		local s=$1 first sig
		selected "$s" || return 0
		[ -n "$A_RIG_STOPPED" ] && return 0
		lock_keepalive
		stall_check "before $s, after ${STEP_BEFORE:-the start}" || { _rig_stop "a game stopped" "$STALL_SEEN's main thread does not answer"; return 0; }
		awards_guard "before $s" || return 0
		if [ "$s" != final ]; then card_room "$s" "" "$(case " $CARD_LONG " in *" $s "*) echo fresh ;; esac)" || return 0; fi
		CARD_SINCE=$(date +%s)
		case " world join preflight final " in *" $s "*) ;; *) guard_world "$s" || return 0 ;; esac
		case " $SESSION_STEPS " in *" $s "*) guard_session "$s" || return 0 ;; esac
		a_attempt_mark; first=$A_ATTEMPT_LINE; "step_$s"; down_resume; shields_settle "$s"   # a pause of the watch (steps/downed.sh) ends with its step
		awards_guard "after $s" || return 0
		life_step "$s"; for w in host vm; do [ -n "${LIFE_FROM[$w]}" ] || life_begin $w; done   # a step that started a game itself
		STEP_BEFORE=$s
		case " $RERUN_STEPS " in *" $s "*) ;; *) return 0 ;; esac
		if [ -z "$A_RIG_STOPPED" ] && sig=$(a_attempt_rig); then
			a_attempt_void
			healed "$s: run again after a rig fault" "$sig"
			# the second attempt starts from a checked state too (a walk that stuck is stopped, both in the world)
			guard_world "$s" || return 0
			A_AGAIN=1; a_attempt_mark; "step_$s"; down_resume; shields_settle "$s"; A_AGAIN=""
			awards_guard "after $s" || return 0
			if [ -z "$A_RIG_STOPPED" ] && sig=$(a_attempt_rig); then
				a_attempt_void "$first"
				rig_unhealed walk "$s: a rig fault in both attempts" "$sig"
			fi
		fi
	}
	# guard_world <step>: both players in the world with no box open and nothing walking; put right where it can be. Then
	# both games at a frame rate that lets the step's timing mean something (guard_rate: a slow game is the rig's fault)
	guard_world() {
		local w
		for w in host vm; do
			[ "$(dc $w ping)" = pong ] || { rig_broken game "state before $1: $w answers" "its dev channel gives no answer"; return 1; }
			[[ $(dc $w walkto) == walking* ]] && { still $w; healed "state before $1" "$w: a walk left going was stopped"; }
			dc $w 'pad off' >/dev/null
			if in_world $w || wait_until 20 in_world $w; then clear_menus $w "$1" || return 1; encounters_off $w "$1"; continue; fi
			if [[ $(dc $w where) == "not in world"* ]]; then place $w "state before $1: $w in the world" || return 1
			elif close_boxes $w "state before $1: $w in the world"; then continue
			else rig_unhealed state "state before $1: $w in the world" "a box stays open: $(dc $w where | grep -o 'menus=.*')"; return 1; fi
		done
		guard_down "$1" || return 1
		guard_rate "$1"
	}
	# guard_session <step>: both games in one session; joined again once if not (a HEAL), else the run stops: nothing
	# after this point can be checked without a session
	guard_session() {
		local r
		joined_both && return 0
		dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
		if r=$(session_up); then healed "state before $1" "the two games put in one session again"; return 0; fi
		_rig_stop "no session" "the two games could not be put in one session before $1 ($r)"
		return 1
	}

	for s in $STEPS; do run "$s"; done
	[ -z "${CRASH_SCANNED:-}" ] && ! selected final && { CRASH_SCANNED=1; section "crash logs"; crash_scan "end"; }
	selected final && CRASH_SCANNED=1
	smoke_restore
	a_summary
fi

# --- self-test: the script's own wiring, no rig ------------------------------------------------------------------
if [ $mode = selftest ]; then
	bad=0; me=$RIG/smoke.sh
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	export VM_SSH SKYRIMCOOP_STAGE
	t "--list names every step" "$(bash "$me" --list | awk '{print $1}' | tr '\n' ' ')" "$STEPS "
	bash "$me" --only nosuchstep >/dev/null 2>&1; t "--only with an unknown step is refused" "$?" 2
	bash "$me" --skip see,nosuch >/dev/null 2>&1; t "--skip with an unknown step is refused" "$?" 2
	bash "$me" --join carrier >/dev/null 2>&1; t "--join other than url, dev or url-first is refused" "$?" 2
	( JOIN=url-first; JOIN_MARK=$(mktemp -u); w1=$(join_way); welcomed() { :; }; dc() { echo "players=1"; }; field() { echo 1; }
	  joined_both; w2=$(join_way); rm -f "$JOIN_MARK"; echo "$w1 $w2" ) > "${TMPDIR:-/tmp}/uf.$$"
	t "--join url-first: url for the first join, dev once a session is made" "$(cat "${TMPDIR:-/tmp}/uf.$$")" "url dev"; rm -f "${TMPDIR:-/tmp}/uf.$$"
	t "--join url and dev keep their way" "$(JOIN=url join_way) $(JOIN=dev join_way)" "url dev"
	bash "$me" --cell 'Riverwood;x' >/dev/null 2>&1; t "--cell with other characters is refused" "$?" 2
	bash "$me" --cell RiftenExterior01 >/dev/null 2>&1; t "--cell that is no cell of places.sh is refused" "$?" 2
	bash "$me" --build /nonexistent >/dev/null 2>&1; t "--build without a DLL is refused" "$?" 2
	rd=$(mktemp -d); bash "$me" --restore "$rd" >/dev/null 2>&1; t "--restore of a folder with no backup is refused" "$?" 2
	mkdir -p "$rd/backup"; : > "$rd/backup/host.md5"; echo "2026-11-22 10:00:00" > "$rd/restored"
	o=$(bash "$me" --restore "$rd" 2>&1); r=$?
	t "--restore of a run folder put back already is refused (no second install undo)" "$r" 2
	case "$o" in *"put back already"*) echo "ok   ... saying why";; *) echo "FAIL ... saying why: [$o]"; bad=1;; esac
	rm -rf "$rd"
	# restore_closed marks the folder restored only when its own checks all passed (a failed undo can be tried again)
	rd=$(mktemp -d); mkdir -p "$rd/backup"; echo aaa > "$rd/backup/host-dll.md5"; echo aaa > "$rd/backup/vm-dll.md5"
	rc() { ( A_OUT=$rd/r$1; RC_DLL=$2; a_init rc >/dev/null; echo "FAIL	earlier	a check before the restore	x" >> "$A_RESULTS"
		restore_ini() { :; }; dll_md5() { echo "$RC_DLL"; }; vm_tasks_gone() { :; }; tunnel_pid() { :; }; compare_saves() { :; }
		restore_closed "$rd/backup" ) >/dev/null 2>&1; }
	rc 1 bbb; [ ! -e "$rd/restored" ] && echo "ok   restore_closed: a DLL check failed, the folder is not marked restored" || { echo "FAIL restore_closed marked a failed restore"; bad=1; }
	rc 2 aaa; [ -e "$rd/restored" ] && echo "ok   restore_closed: a whole restore marks the folder (a FAIL from before the restore does not count)" || { echo "FAIL restore_closed did not mark a whole restore"; bad=1; }
	# restore_closed undoes the run's own install record when one was named, also after an install that stopped half way
	mkdir -p "$rd/fake"; printf '%s\n' 'echo "$*" >> "$(dirname "$0")/args"' > "$rd/fake/install.sh"; rm -f "$rd/restored"
	echo smoke-x > "$rd/build-record"; ( RIG=$rd/fake; rc 3 aaa ); r=$(cat "$rd/fake/args" 2>/dev/null)
	t "restore_closed: the run's install record is undone, missing machines allowed" "$r" "undo --record smoke-x --missing-ok"
	rm -rf "$rd"
	# the saves' copies and the autosave settings, both machines faked as folders
	sd=$(mktemp -d)
	fake() { HOST_MYGAMES=$sd/h; V=$sd/v; A_OUT=$sd/run$1; rm -rf "$A_OUT" "$sd/h" "$sd/v"; mkdir -p "$A_OUT/backup/host" "$A_OUT/backup/vm" "$sd/h/Saves/sub" "$sd/v/Saves"; a_init savestest >/dev/null; A_OUT=$sd/run$1
		printf '[General]\r\nsLanguage=ENGLISH\r\n' | tee "$sd/h/Skyrim.ini" > "$sd/v/Skyrim.ini"
		printf '[Display]\r\niSize W=1280\r\n[MAIN]\r\nfGamma=1.0\r\nbSaveOnPause=0\r\nbSaveOnTravel=1\r\nbSaveOnWait=1\r\nbSaveOnRest=1\r\n[SaveGame]\r\nfAutosaveEveryXMins=15.0000\r\n' | tee "$sd/h/SkyrimPrefs.ini" > "$sd/v/SkyrimPrefs.ini"
		echo one > "$sd/h/Saves/Save 1.ess"; echo two > "$sd/h/Saves/sub/b.ess"; echo vm > "$sd/v/Saves/Autosave1.ess"
		_rig_stop() { echo "STOP $1" >> "$sd/stops"; }; : > "$sd/stops"; pass() { echo "PASS $1 ($2)"; }; fail() { echo "FAIL $1 ($2)"; }; warn() { echo "WARN $1 ($2)"; }; healed() { echo "HEAL $1"; }; lock_keepalive() { :; }; sleep() { :; }
		dll_md5() { echo x; }; games_down() { return 0; }; _closed() { return 0; }
		_ini_lens_vm() { local HOST_MYGAMES=$V; _ini_lens_host; }
		_md5s_vm() { (cd "$V" && md5sum $INIS) | awk '{print $2, $1}' | tr -d '*'; }; _md5s_host() { (cd "$HOST_MYGAMES" && md5sum $INIS) | awk '{print $2, $1}' | tr -d '*'; }
		_saves_vm() { (cd "$V/Saves" && find . -maxdepth 1 -type f -printf '%f\t%s\t%T@\n' | sort); }; _saves_sha_vm() { _sha_dir "$V/Saves"; }
		vmscp() { local r=; [ "$1" = -r ] && { r=-r; shift; }; local a=${1/#"$VM_SSH:$VM_MYGAMES"/$V} c=${2/#"$VM_SSH:$VM_MYGAMES"/$V}; cp -p $r "$a" "$c"; }; }
	o=$( (fake 1; smoke_backup; echo "ok=${BACKUP_OK:-}"; cat "$sd/stops") 2>&1 )
	t "backup: both Saves folders copied whole, and the ini files" "$(grep -c '^PASS backup' <<<"$o") $(grep -o 'ok=.*' <<<"$o") $(grep -c STOP <<<"$o")" "2 ok=1 0"
	t "... the copies are there, a subfolder's too" "$(cat "$sd/run1/backup/host/Saves/Save 1.ess" "$sd/run1/backup/host/Saves/sub/b.ess" "$sd/run1/backup/vm/Saves/Autosave1.ess" 2>/dev/null | tr '\n' ' ')" "one two vm "
	case "$o" in *"host 2 files, VM 1,"*) echo "ok   ... counted, not named";; *) echo "FAIL ... counted: [$o]"; bad=1;; esac
	o=$( (fake 2; _saves_fetch_vm() { mkdir -p "$1/Saves"; echo cut > "$1/Saves/Autosave1.ess"; }; smoke_backup; echo "ok=${BACKUP_OK:-}"; cat "$sd/stops") 2>&1 )
	t "backup: a copy that differs stops the run, nothing changed" "$(grep -E '^(ok=|STOP)' <<<"$o" | tr '\n' ' ')" "ok= STOP no backup of the saves "
	o=$( (fake 3; _saves_sha_vm() { :; }; smoke_backup; echo "ok=${BACKUP_OK:-}"; cat "$sd/stops") 2>&1 )
	t "backup: no answer from the VM is not an empty folder: the run stops" "$(grep -E '^(ok=|STOP)' <<<"$o" | tr '\n' ' ')" "ok= STOP no backup of the saves "
	o=$( (fake 4; rm -r "$V/Saves"; smoke_backup; echo "ok=${BACKUP_OK:-}"; cat "$sd/stops") 2>&1 )
	t "backup: a machine with no Saves folder has nothing to copy" "$(grep -E '^(ok=|STOP)' <<<"$o" | tr '\n' ' ')" "ok=1 "
	o=$( (fake 5; smoke_backup; autosaves_off; cat "$sd/stops"; for w in h v; do ini_get "$sd/$w/Skyrim.ini" SaveGame bDisableAutoSave; for k in Pause Wait Rest Travel; do ini_get "$sd/$w/SkyrimPrefs.ini" main bsaveon$k; done; ini_get "$sd/$w/SkyrimPrefs.ini" SaveGame fAutosaveEveryXMins; done | tr '\n' ' '; echo; grep -c $'\r$' "$sd/v/SkyrimPrefs.ini"; grep -vc $'\r$' "$sd/v/Skyrim.ini"; restore_ini "$A_OUT/backup"; cmp "$sd/v/SkyrimPrefs.ini" "$A_OUT/backup/vm/SkyrimPrefs.ini" && echo back) 2>&1 )
	t "autosaves: off in both machines' files, the timer left alone" "$(grep '^1 0' <<<"$o")" "1 0 0 0 0 15.0000 1 0 0 0 0 15.0000 "
	t "... the files' line ends kept" "$(grep -xE '[0-9]+' <<<"$o" | tr '\n' ' ')" "10 0 "
	t "... and the restore puts them back byte for byte" "$(grep -c '^PASS restore' <<<"$o") $(grep -x back <<<"$o")" "2 back"
	o=$( (fake 6; _ini_put() { [ "$1" = vm ] || cp "$3" "$HOST_MYGAMES/$2"; }; autosaves_off; cat "$sd/stops") 2>&1 )
	t "autosaves: a file that does not read back stops the run" "$(grep -cE '^PASS' <<<"$o") $(grep STOP <<<"$o")" "0 STOP autosaves not off"
	o=$( (fake 7; games_down() { return 1; }; RIG=$sd/none; wait_until() { return 1; }; autosaves_off; cat "$sd/stops"; cmp -s "$sd/h/SkyrimPrefs.ini" "$sd/v/SkyrimPrefs.ini" && grep -c 'bSaveOnWait=1' "$sd/h/SkyrimPrefs.ini") 2>&1 )
	t "autosaves: a game that will not close stops the run, its files untouched" "$(grep STOP <<<"$o") $(tail -1 <<<"$o")" "STOP autosaves not off 1"
	o=$( (fake 8; smoke_backup >/dev/null; echo new > "$V/Saves/Autosave2.ess"; echo longer > "$V/Saves/Autosave1.ess"; rm "$HOST_MYGAMES/Saves/Save 1.ess"; compare_saves "$A_OUT/backup"; ls "$V/Saves" | wc -l; ls "$HOST_MYGAMES/Saves") 2>&1 )
	case "$o" in *"FAIL restore: the host's"*"0 new, 0 changed, 1 gone"*"WARN restore: the VM's"*"1 new, 1 changed, 0 gone"*) echo "ok   compare_saves: changed saves are reported in counts";; *) echo "FAIL compare_saves: [$o]"; bad=1;; esac
	t "... no save named, none put back" "$(grep -c 'ess' <<<"$o") $(tail -2 <<<"$o" | tr -d ' ' | tr '\n' ' ')" "0 2 sub "
	o=$( (fake 9; smoke_backup >/dev/null; STAGE=$sd/stage; VM_DIR=$sd/vmdir; SMOKE_NEW_SAVES=move
		_saves_move_vm() { local t=${2//\\//}; mkdir -p "$t"; n=0; while IFS= read -r f; do mv "$V/Saves/$f" "$t/" && n=$((n + 1)); done < "$1"; echo "moved $n"; }
		echo new > "$HOST_MYGAMES/Saves/Save2.ess"; echo new > "$HOST_MYGAMES/Saves/Save2.skse"; echo new > "$V/Saves/Save3.ess"; echo longer > "$V/Saves/Autosave1.ess"
		compare_saves "$A_OUT/backup"; { ls "$sd/stage/run9-moved-saves"; ls "$sd/vmdir/run9-moved-saves"; } | tr '\n' ' '; echo; ls "$HOST_MYGAMES/Saves" | tr '\n' ' ') 2>&1 )
	case "$o" in *"PASS restore: the host's new saves are moved aside (2 file(s)"*"PASS restore: the VM's new saves are moved aside (1 file(s)"*"PASS restore: the host's Saves folder is as before"*"WARN restore: the VM's"*"0 new, 1 changed, 0 gone"*) echo "ok   compare_saves with SMOKE_NEW_SAVES=move: new saves moved aside and counted, a changed one still reported";; *) echo "FAIL compare_saves move: [$o]"; bad=1;; esac
	t "... moved, not deleted, the old saves left" "$(tail -2 <<<"$o" | tr '\n' '|')" "Save2.ess Save2.skse Save3.ess |Save 1.ess sub |"
	o=$( (fake 10; smoke_backup >/dev/null; STAGE=$sd/stage; SMOKE_NEW_SAVES=move; _saves_move_vm() { echo "moved 0"; }
		echo new > "$HOST_MYGAMES/Saves/Save4.ess"; mkdir -p "$sd/stage/run10-moved-saves"; echo there > "$sd/stage/run10-moved-saves/Save4.ess"; echo new > "$V/Saves/Save5.ess"
		move_new_saves "$A_OUT/backup"; cat "$HOST_MYGAMES/Saves/Save4.ess" "$sd/stage/run10-moved-saves/Save4.ess") 2>&1 )
	case "$o" in *"FAIL restore: the host's new saves are moved aside (only 0 of 1"*"FAIL restore: the VM's new saves are moved aside (only 0 of 1"*) echo "ok   move_new_saves: a save not moved fails, on both machines";; *) echo "FAIL move_new_saves partial: [$o]"; bad=1;; esac
	t "... and nothing is overwritten" "$(tail -2 <<<"$o" | tr '\n' ' ')" "new there "
	l=$(mktemp); printf '%s\n' "J'zargo.ess" "Save6.ess" > "$l"; o=$(vmssh() { printf '%s' "$1"; }; _saves_move_vm "$l" 'C:\x\run-moved-saves'); rm -f "$l"
	case "$o" in *"'J''zargo.ess|Save6.ess'.Split('|')"*) echo "ok   _saves_move_vm: an apostrophe in a save name is doubled in PowerShell's quotes";; *) echo "FAIL _saves_move_vm quoting: [$o]"; bad=1;; esac
	# somebody's own game and settings on the host
	o=$( (fake 11; smoke_backup >/dev/null; autosaves_off >/dev/null; printf 'mine=1\r\n' >> "$HOST_MYGAMES/SkyrimPrefs.ini"; restore_ini "$A_OUT/backup"; grep -c mine "$A_OUT/ini-before-restore/host/SkyrimPrefs.ini"; grep -c mine "$HOST_MYGAMES/SkyrimPrefs.ini"
		printf 'mine=2\r\n' >> "$HOST_MYGAMES/SkyrimPrefs.ini"; restore_ini "$A_OUT/backup" >/dev/null; grep -c mine=2 "$HOST_MYGAMES/SkyrimPrefs.ini") 2>&1 )
	t "restore: a setting changed since the run is kept in a copy, said where; a second restore leaves the files alone" "$(grep -xE '[0-9]+' <<<"$o" | tr '\n' ' ')$(grep -c "the host's.*kept in .*run11/ini-before-restore/host" <<<"$o")" "1 0 1 1"
	o=$( (fake 12; smoke_backup >/dev/null; autosaves_off >/dev/null; : > "$A_OUT/ini-before-restore"; restore_ini "$A_OUT/backup"; grep -c 'bSaveOnWait=0' "$HOST_MYGAMES/SkyrimPrefs.ini"; ls "$A_OUT" | grep -c ini-restored-) 2>&1 )
	t "restore: no copy, nothing overwritten, not marked" "$(grep -c '^FAIL restore: .*nothing was overwritten there' <<<"$o") $(tail -2 <<<"$o" | tr '\n' ' ')" "2 1 0 "
	# each machine on its own
	marks() { ls "$A_OUT" | grep ini-restored- | tr '\n' ' '; }
	o=$( (fake 14; smoke_backup >/dev/null; autosaves_off >/dev/null; rm "$HOST_MYGAMES/SkyrimPrefs.ini"; : > "$V/Skyrim.ini"; restore_ini "$A_OUT/backup" >/dev/null; marks; cmp "$HOST_MYGAMES/SkyrimPrefs.ini" "$A_OUT/backup/host/SkyrimPrefs.ini" && cmp "$V/Skyrim.ini" "$A_OUT/backup/vm/Skyrim.ini" && echo back) 2>&1 )
	t "restore: a deleted file and an empty one have nothing to keep: the backup is put back" "$(tr '\n' ' ' <<<"$o")" "ini-restored-host ini-restored-vm back "
	o=$( (fake 15; smoke_backup >/dev/null; autosaves_off >/dev/null; _ini_lens_vm() { :; }; vmscp() { return 1; }; restore_ini "$A_OUT/backup"; marks; ini_get "$HOST_MYGAMES/SkyrimPrefs.ini" MAIN bSaveOnWait) 2>&1 )
	t "restore: the VM silent, the host's files are back and marked all the same" "$(grep -c "^FAIL restore: the VM's" <<<"$o") $(tail -1 <<<"$o")" "1 ini-restored-host 1"
	o=$( (fake 16; smoke_backup >/dev/null; autosaves_off >/dev/null; _closed() { [ $1 = vm ]; }; restore_ini "$A_OUT/backup"; marks) 2>&1 )
	t "restore: a game opened on the host meanwhile: back, but not marked" "$(grep -c "^FAIL restore: the host's.*a game runs there" <<<"$o") $(tail -1 <<<"$o")" "1 ini-restored-vm "
	o=$( (fake 17; _ini_n=0; cp() { command cp "$@"; [[ "$*" != *"/h/SkyrimPrefs.ini"*backup* ]] || echo cut > "$sd/run17/backup/host/SkyrimPrefs.ini"; }; smoke_backup; [ -e "$A_OUT/backup/whole" ] && echo whole; cat "$sd/stops") 2>&1 )
	t "backup: an ini copy that differs from its file is no whole backup, the run stops" "$(grep -cx whole <<<"$o") $(grep STOP <<<"$o")" "0 STOP no backup"
	mkdir -p "$sd/a/backup"; r=$(accept_ini "$sd/a" >/dev/null; echo $?); : > "$sd/a/backup/whole"
	o=$(env -u SKYRIMCOOP_SKIP_LOCK_CHECK SKYRIMCOOP_RIG_OWNER=someone bash "$me" --accept-ini "$sd/a" 2>&1); t "--accept-ini: refused without the rig's lock, nothing marked" "$? $(ls "$sd/a" | grep -c ini-restored)" "2 0"
	mkdir -p "$sd/old/backup/host" "$sd/mg"; echo old | tee "$sd/old/backup/host/Skyrim.ini" > "$sd/old/backup/host.md5"; echo mine > "$sd/mg/Skyrim.ini"
	o=$(HOST_MYGAMES=$sd/mg SKYRIMCOOP_SKIP_LOCK_CHECK=1 bash "$me" --restore "$sd/old" 2>&1); ro=$?
	t "--restore of a folder with no mark of a whole backup: exit 2, no file changed, said where the copies are" "$ro $(cat "$sd/mg/Skyrim.ini") $(ls "$sd/old" | tr '\n' ' ')$(grep -c "no mark of a whole backup.*Nothing was put back.*$sd/old/backup" <<<"$o")" "2 mine backup 1"
	o=$(SKYRIMCOOP_SKIP_LOCK_CHECK=1 bash "$me" --accept-ini "$sd/a" 2>&1); t "--accept-ini: refused without a whole backup; else both machines are settled, and it says how" "$r $(grep -c 'accepted as they are' <<<"$o") $(cat "$sd/a"/ini-restored-* 2>/dev/null | grep -c 'accepted as they were, not put back')" "2 2 2"
	t "... named in the stop, in the README and only on the user's word" "$(grep '_rig_stop "an earlier run was' "$me" | grep -v '^	t ' | grep -c 'accept_way "$left"') $(accept_way x | grep -c "ONLY ON THE WORD OF THE HOST'S USER") $(grep -c -- '--accept-ini.*word' "$RIG/README.md")" "1 1 1"
	mkdir -p "$sd/b/skyrim-smoke-1" "$sd/b/skyrim-smoke-2" "$sd/b/skyrim-smoke-3" "$sd/bs/skyrim-install"; for f in 1 2 3 4; do mkdir -p "$sd/b/skyrim-smoke-$f/backup"; echo r$f > "$sd/b/skyrim-smoke-$f/build-record"; [ $f = 4 ] || : > "$sd/b/skyrim-smoke-$f/backup/whole"; done; : > "$sd/bs/skyrim-install/host-record-r1.tsv"; : > "$sd/bs/skyrim-install/host-record-r4.tsv"; : > "$sd/bs/skyrim-install/host-record-r2.tsv.undone-1"
	t "a test build never taken out is found on either machine, one undone or from before the mark is not" "$( (STAGE=$sd/bs; VM_DIR=x; vmssh() { printf 'vm-record-r3.tsv\r\n'; }; builds_left "$sd/b") | xargs -n1 basename | tr '\n' ' ')" "skyrim-smoke-1 skyrim-smoke-3 "
	t "... and is a warning at set-up" "$(sed -n '/^if \[ $mode = run/,/^fi/p' "$me" | grep -c 'builds_left "$CHECKS".*warn ')" 1
	t "the restore's folder has the date in its name" "$(grep -c 'restore-$(date +%Y%m%d-%H%M%S)' "$me")" 2
	o=$( (fake 13; smoke_backup >/dev/null; echo new > "$HOST_MYGAMES/Saves/Mine.ess"; mode=restore; compare_saves "$A_OUT/backup") 2>&1 )
	t "--restore: saves made after the run are a warning" "$(grep -c "^WARN restore: the host's.*1 new" <<<"$o") $(grep -c '^FAIL' <<<"$o")" "1 0"
	og() { ( STAGE=$sd/og; mkdir -p "$STAGE"; echo "11 22" > "$STAGE/skyrim-started-host"; G=$1; awards_game() { echo "$G"; }; running_host() { return 1; }; running_vm() { return 1; }; sleep() { :; }; games_down && echo down || open_game ); }
	t "games_down: a failed process list on the host is not 'no game'" "$(og none) $(og "" | grep -c "can't be told")" "down 1"
	o=$(og "33 44"); t "somebody's own game: autosaves off, test build, save by hand, its own menu, and no start.sh stop" "$(grep -c 'autosaves OFF.*test build: save by hand, then quit it from its own menu' <<<"$o") $(grep -c 'start.sh' <<<"$o")" "1 0"
	t "... the rig's own: stop --ours" "$(og "11 22" | grep -c 'stop --ours')" 1
	t "... said by the end of a run and by --restore" "$(grep -cE '^	*(else r=\$\(open_game\); fail|games_down \|\| \{ echo "--restore.*\$\(open_game\))' "$me")" 2
	mkdir -p "$sd/c/skyrim-smoke-1/backup" "$sd/c/skyrim-smoke-2/backup" "$sd/c/skyrim-smoke-3/backup"; : > "$sd/c/skyrim-smoke-1/backup/whole"; : > "$sd/c/skyrim-smoke-2/backup/whole"; : > "$sd/c/skyrim-smoke-2/restored"; : > "$sd/c/skyrim-smoke-1/ini-restored-vm"
	t "an earlier run never restored is found (one machine is enough), one restored or with no whole backup is not" "$(basename "$(unrestored "$sd/c")") $(: > "$sd/c/skyrim-smoke-1/ini-restored-host"; unrestored "$sd/c")" "skyrim-smoke-1 "
	t "... and stops a new run before its backup" "$(sed -n '/^if \[ $mode = run/,/^fi/p' "$me" | grep -A3 'unrestored "$CHECKS"' | grep -cE '_rig_stop|^	smoke_backup')" 2
	rm -rf "$sd"
	t "the run turns autosaves off after the backup and before a game starts" "$(sed -n '/^if \[ $mode = run/,/^fi/p' "$me" | grep -oE '^	(smoke_backup|autosaves_off|running_host)' | tr -d '\t' | tr '\n' ' ')" "smoke_backup autosaves_off running_host "
	grep -q 'a_log_to "$A_OUT/run.log"' "$me" && ! grep -qE '^[^#]*exec > >\(tee ' "$me" && echo "ok   the run's log goes through a_log_to (a tee Ctrl-C does not kill)" || { echo "FAIL the run's log does not go through a_log_to"; bad=1; }
	o=$(env -u SKYRIMCOOP_SKIP_LOCK_CHECK SKYRIMCOOP_RIG_OWNER=someone bash "$me" --only see 2>&1); r=$?   # never a real run
	t "a run without the rig's lock is refused" "$r" 2; case "$o" in *"nobody holds the rig"*) echo "ok   ... saying why";; *) echo "FAIL ... saying why: [$o]"; bad=1;; esac
	t "run() ends any pause of the watch after each step it runs" "$(sed -n '/^	run() {/,/^	}/p' "$me" | grep -c '"step_$s"; down_resume')" 2
	t "run() takes back what a step left of its shields" "$(sed -n '/^	run() {/,/^	}/p' "$me" | grep -c 'shields_settle "$s"')" 2
	for s in $STEPS; do grep -q "\`$s\`" "$RIG/README.md" || { echo "FAIL README.md does not describe step $s"; bad=1; }; done
	echo "ok   README.md names every step"
	only=""; skip="see"; selected see && { echo "FAIL selected: a skipped step"; bad=1; } || echo "ok   selected: a skipped step is not run"
	only="see move_vm"; skip=""; selected move_vm && ! selected join && echo "ok   selected: --only" || { echo "FAIL selected: --only"; bad=1; }
	only=""; skip=""; selected forms && { echo "FAIL selected: an opt-in step runs unnamed"; bad=1; } || echo "ok   selected: an opt-in step (forms) is not run unless --only names it"
	only="join forms"; selected forms && echo "ok   selected: ... and is run when named" || { echo "FAIL selected: a named opt-in step"; bad=1; }
	[ $bad -eq 0 ] && echo "smoke.sh selftest: all ok" || echo "smoke.sh selftest: FAILED"
	exit $bad
fi
