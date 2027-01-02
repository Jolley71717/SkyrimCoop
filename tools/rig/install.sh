#!/bin/bash
# install.sh [--build <folder>] [--record <name>] [--host-only | --vm-only]
#                         puts SKSE64, the Address Library file, Crash Logger and the plugin into both machines' Skyrim folders
# install.sh undo [--record <name>] [--missing-ok] [--host-only | --vm-only]
#                         takes out exactly what that install put in
#
# --record <name> keeps an install's record apart from the usual one (host-record-<name>.tsv, vm-record-<name>.tsv), so
# it can go over an install that is still in, and its undo puts back exactly what was there (smoke.sh --build does
# this). --missing-ok: a machine with no such record has nothing to undo (an install that stopped before writing there).
#
# Steps: check the three downloads' hashes; unpack them with 7-Zip into a new folder of their own under
# $STAGE/skyrim-install (nothing from them is run); pick the files the game needs into a payload laid out like the game
# folder, with the plugin from the build and the rig's ini (the shipped one with bDevChannel = true); list its hashes;
# then install.ps1 on the host and, over ssh, on the VM (it checks the list, backs up what it replaces and records
# every file it writes). Both games must be closed. Hold the rig (rigq.sh take <name>, SKYRIMCOOP_RIG_OWNER=<name>).
#
# What goes where (the game folder on each machine):
#   skse64_loader.exe, skse64_1_7_104.dll        <game>\                  (SKSE64 2.3.1; on 1.5.97 SKSE64 2.0.20's loader,
#                                                                          skse64_1_5_97.dll and skse64_steam_loader.dll)
#   Data\Scripts\*.pex, Data\Scripts\Source\*.psc <game>\Data\Scripts\     (SKSE's own scripts)
#   versionlib-1-7-104-0.bin                      <game>\Data\SKSE\Plugins\ (Address Library v13; only this game's file,
#                                                                          version-1-5-97-0.bin on 1.5.97)
#   CrashLogger.dll, CrashLogger.pdb, msdia140.dll <game>\Data\SKSE\Plugins\ (Crash Logger 1.27.0)
#   SkyrimCoop.dll, SkyrimCoop.pdb, SkyrimCoop.ini <game>\Data\SKSE\Plugins\
#   the texts (dist/lang)                        <game>\Data\SKSE\Plugins\SkyrimCoop\lang\
#   Menu.swf (the mod's menu; a build without one has no menu) <game>\Data\Interface\SkyrimCoop\
# Each machine gets the kit for the SkyrimSE.exe in its game folder (1.7.104.0 or 1.5.97.0), so a round can mix the two.
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"
set -u

DL=$STAGE/skyrim-downloads
SEVENZIP=${SEVENZIP:-/c/Program Files/7-Zip/7z.exe}
# The files as the maintainer downloaded them on 2026-11-21. A new version is a new hash here, read and checked first.
SKSE_SHA=7bad616ed360823a027f8828801d91e3a4aa2eacd952023af7f3e31adb2ae250        # SKSE64 2.3.1 (Nexus 30379)
ADDR_SHA=be0c7c07fb63fd1c1403690d4797c7a8fdf8799118acceb605f285d7b0ee055f        # Address Library All in One (1.7.104.0) v13 (Nexus 32444)
CRASH_SHA=eb112aa69b4e4f595a0230e43f7f080dbdc533647d4986fc042692f461baaad3       # CrashLogger_1.27.0.7z (GitHub, MIT)
SKSE_SE_SHA=46f70b963b22e3c242bac45e1716c39349798fba5b74c978419a10d604b542d7     # SKSE64 2.0.20 for 1.5.97 (skse.silverlock.org; maintainer's OK 2026-12-19)
WORK=$STAGE/skyrim-install

mode=install; build=$REPO/build/windows/x64/releasedbg; host=1; vmside=1; record=""; missing_ok=""
while [ $# -gt 0 ]; do
	case "$1" in
	undo) mode=undo ;;
	--build) build=$2; shift ;;
	--record) record=$2; shift ;;
	--missing-ok) missing_ok=1 ;;
	--host-only) vmside=0 ;;
	--vm-only) host=0 ;;
	*) sed -n '2,5p' "$0"; exit 2 ;;
	esac
	shift
done
[ -z "$record" ] || [[ $record =~ ^[A-Za-z0-9_-]+$ ]] || { say "--record takes letters, digits, - and _ only"; exit 2; }
HOST_RECORD=$WORK/host-record${record:+-$record}.tsv
VM_RECORD=$VM_DIR/vm-record${record:+-$record}.tsv

rig_guard || exit 1
no_fallout || exit 1
if [ $host = 1 ] && running_host "$GAME_EXE"; then say "refusing: Skyrim runs on the host"; exit 1; fi
if [ $vmside = 1 ] && running_vm "$GAME_EXE"; then say "refusing: Skyrim runs on the VM"; exit 1; fi
winpath() { cygpath -w "$1"; }
# prune: takes out what no later step reads, on each machine this run touches. The payload and unpack folders are
# copies made for one install (the host keeps each payload's hash list); a backup or removed folder older than the
# newest $PRUNE_KEEP goes too, but never a backup a live record (one not yet undone) still names. Without this every
# install left ~240 MB on the VM, and 80 of them filled its disk (2026-12-18).
PRUNE_KEEP=${PRUNE_KEEP:-3}
prune() {
	if [ $host = 1 ]; then
		rm -rf "$WORK"/unpack-*/ "$WORK"/payload-*/
		local live d; live=$(cat "$WORK"/host-record*.tsv 2>/dev/null | grep -oE 'backup-[0-9]{8}-[0-9]{6}' | sort -u)
		for k in backup removed; do
			ls -d "$WORK"/$k-[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9]/ 2>/dev/null | sort | head -n -"$PRUNE_KEEP" | while read -r d; do
				grep -qx "$(basename "$d")" <<<"$live" || rm -rf "$d"; done; done
	fi
	if [ $vmside = 1 ]; then
		vmssh "\$d='$VM_DIR'; if (Test-Path \$d) { Get-ChildItem \$d -Directory -Filter 'payload-*' | Remove-Item -Recurse -Force; \$live=@(Get-ChildItem \$d -File -Filter 'vm-record*.tsv' | Where-Object { \$_.Name -match '\.tsv\$' } | Get-Content | ForEach-Object { if (\$_ -match 'backup-\d{8}-\d{6}') { \$matches[0] } }); foreach (\$k in 'backup','removed') { \$all=@(Get-ChildItem \$d -Directory -Filter (\$k + '-*') | Where-Object { \$_.Name -match '^[a-z]+-\d{8}-\d{6}\$' } | Sort-Object Name); if (\$all.Count -gt $PRUNE_KEEP) { \$all[0..(\$all.Count - $PRUNE_KEEP - 1)] | Where-Object { \$live -notcontains \$_.Name } | Remove-Item -Recurse -Force } } }; 'vm: pruned, ' + [math]::Floor((Get-PSDrive C).Free/1GB) + ' GB free'"
	fi
}

if [ $mode = undo ]; then
	rc=0
	# both machines are looked at before either is touched: a later install on top of this one is undone first (install.ps1).
	# A VM that gives no answer doesn't keep the host from its undo; its own undo then fails below.
	if [ $host = 1 ] && [ -e "$HOST_RECORD" ]; then
		powershell -NoProfile -ExecutionPolicy Bypass -File "$(winpath "$RIG/install.ps1")" -Game "$(winpath "$HOST_GAME")" -Later -Record "$(winpath "$HOST_RECORD")" || { say "host: undo refused, neither machine was touched"; exit 1; }
	fi
	vm_ready=1
	if [ $vmside = 1 ]; then
		vmscp "$RIG/install.ps1" "$VM_SSH:$VM_DIR/install.ps1" || vm_ready=0   # the one there may be older, without this look
		look=$(vmssh "if (Test-Path $VM_RECORD) { powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/install.ps1 -Game '$VM_GAME' -Later -Record $VM_RECORD; 'vm look ' + \$LASTEXITCODE } else { 'vm look 0' }" | tr -d '\r'); echo "$look"
		case "$look" in *"vm look 0"*) ;; *"vm look "*) say "vm: undo refused, neither machine was touched"; exit 1 ;; *) vm_ready=0 ;; esac
		[ $vm_ready = 1 ] || { say "vm: no look at its records (no answer): not undone there"; rc=1; }
	fi
	vmrc=$rc; rc=0
	if [ $host = 1 ] && [ -n "$missing_ok" ] && [ ! -e "$HOST_RECORD" ]; then say "host: no record $HOST_RECORD, nothing to undo"
	elif [ $host = 1 ]; then
		powershell -NoProfile -ExecutionPolicy Bypass -File "$(winpath "$RIG/install.ps1")" -Game "$(winpath "$HOST_GAME")" -Undo -Record "$(winpath "$HOST_RECORD")" || rc=1
		[ $rc = 0 ] && mv -f "$HOST_RECORD" "$HOST_RECORD.undone-$(date +%Y%m%d-%H%M%S)"
	fi
	if [ $vmside = 1 ] && [ $vmrc = 0 ]; then
		# no record on the VM: an error, or with --missing-ok nothing to undo; a VM that gives no answer is a failed undo
		none="'vm: no record $VM_RECORD'; 'vm undo FAILED'"; [ -n "$missing_ok" ] && none="'vm: no record, nothing to undo'; 'vm undo ok'"
		vmssh "if (-not (Test-Path $VM_RECORD)) { $none } else { powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/install.ps1 -Game '$VM_GAME' -Undo -Record $VM_RECORD; if (\$LASTEXITCODE -eq 0) { Move-Item $VM_RECORD ('$VM_RECORD.undone-' + (Get-Date -Format yyyyMMdd-HHmmss)); 'vm undo ok' } else { 'vm undo FAILED' } }" | tee /dev/stderr | grep -q 'vm undo ok' || rc=1
	fi
	[ $vmrc = 0 ] || rc=1
	[ $rc = 0 ] && prune
	exit $rc
fi

# one download each, with the hash it had when it was approved
pick() {  # pick <folder> <pattern> <sha256>: prints the file; fails unless exactly one matches and its hash is right
	local found=("$DL/$1"/$2) h
	[ ${#found[@]} = 1 ] && [ -f "${found[0]}" ] || { say "want exactly one $2 in $DL/$1, found ${#found[@]}" >&2; return 1; }
	h=$(sha256sum "${found[0]}" | cut -c1-64)
	[ "$h" = "$3" ] || { say "$(basename "${found[0]}"): sha256 $h, not the approved $3: not installed" >&2; return 1; }
	printf '%s\n' "${found[0]}"
}
# kit <SkyrimSE.exe version>: SKSE's download folder, its sha, its folder in the archive, its game-folder files and the
# Address Library file for that version
kit() {
	case "$1" in
	1.7.104.0) K_DL=skse64; K_SHA=$SKSE_SHA; K_DIR=skse64_2_03_01; K_FILES="skse64_loader.exe skse64_1_7_104.dll"; K_ADDR=versionlib-1-7-104-0.bin ;;
	1.5.97.0) K_DL=skse64-1597; K_SHA=$SKSE_SE_SHA; K_DIR=skse64_2_00_20; K_FILES="skse64_loader.exe skse64_1_5_97.dll skse64_steam_loader.dll"; K_ADDR=version-1-5-97-0.bin ;;
	*) say "SkyrimSE.exe '$1': the rig has no SKSE for that version (1.7.104.0 and 1.5.97.0)" >&2; return 1 ;;
	esac
}
VER_PS='(Get-Item -LiteralPath "@@\SkyrimSE.exe").VersionInfo.FileVersion'
host_ver=""; vm_ver=""
if [ $host = 1 ]; then host_ver=$(powershell -NoProfile -Command "${VER_PS//@@/$(winpath "$HOST_GAME")}" | tr -d '\r'); kit "$host_ver" || exit 1; fi
if [ $vmside = 1 ]; then vm_ver=$(vmssh "${VER_PS//@@/${VM_GAME//\//\\}}"); kit "$vm_ver" || exit 1; fi
vers=$(printf '%s\n' $host_ver $vm_ver | sort -u)
for v in $vers; do kit "$v"; pick $K_DL '*.7z' $K_SHA >/dev/null || exit 1; done
addr=$(pick addresslibrary '*.zip' $ADDR_SHA) || exit 1
crash=$(pick crashlogger 'CrashLogger_*.7z' $CRASH_SHA) || exit 1
for f in SkyrimCoop.dll SkyrimCoop.pdb; do [ -f "$build/$f" ] || { say "no $f in $build (build first, or --build <folder of a build.yml artifact>)"; exit 1; }; done
[ -x "$SEVENZIP" ] || { say "no 7-Zip at $SEVENZIP"; exit 1; }
say "downloads checked: SKSE64, Address Library, Crash Logger (sha256 as approved); host game ${host_ver:--}, VM game ${vm_ver:--}"

stamp=$(date +%Y%m%d-%H%M%S)
unpack=$WORK/unpack-$stamp
mkdir -p "$unpack/addr" "$unpack/crash" || exit 1
"$SEVENZIP" x -y -bso0 -bsp0 -o"$(winpath "$unpack/addr")" "$(winpath "$addr")" || exit 1
"$SEVENZIP" x -y -bso0 -bsp0 -o"$(winpath "$unpack/crash")" "$(winpath "$crash")" || exit 1
need() { [ -f "$1" ] || { say "the archive does not hold $1 where expected: its layout changed; nothing installed"; exit 1; }; }
for f in CrashLogger.dll CrashLogger.pdb msdia140.dll; do need "$unpack/crash/SKSE/Plugins/$f"; done

# payload_for <version>: that version's game-folder files in $WORK/payload-$stamp-<version>, its hash list beside it
payload_for() {
	kit "$1" || exit 1
	local payload=$WORK/payload-$stamp-$1 sk=$unpack/skse-$1 f nscripts
	mkdir -p "$sk" "$payload/Data/SKSE/Plugins" "$payload/Data/Scripts" || exit 1
	"$SEVENZIP" x -y -bso0 -bsp0 -o"$(winpath "$sk")" "$(winpath "$(pick $K_DL '*.7z' $K_SHA)")" || exit 1
	for f in $K_FILES; do need "$sk/$K_DIR/$f"; cp -p "$sk/$K_DIR/$f" "$payload/"; done
	need "$unpack/addr/SKSE/Plugins/$K_ADDR"
	cp -rp "$sk/$K_DIR/Data/Scripts/." "$payload/Data/Scripts/"
	cp -p "$unpack/addr/SKSE/Plugins/$K_ADDR" "$payload/Data/SKSE/Plugins/"
	cp -p "$unpack/crash/SKSE/Plugins/CrashLogger.dll" "$unpack/crash/SKSE/Plugins/CrashLogger.pdb" "$unpack/crash/SKSE/Plugins/msdia140.dll" "$payload/Data/SKSE/Plugins/"
	cp -p "$build/SkyrimCoop.dll" "$build/SkyrimCoop.pdb" "$payload/Data/SKSE/Plugins/"
	# the movie file the mod's menu is drawn on
	if [ -f "$build/Menu.swf" ]; then
		mkdir -p "$payload/Data/Interface/SkyrimCoop" && cp -p "$build/Menu.swf" "$payload/Data/Interface/SkyrimCoop/" || exit 1
	fi
	# the mod's texts in every language, as the release has them
	mkdir -p "$payload/Data/SKSE/Plugins/SkyrimCoop/lang" && cp -p "$REPO"/dist/lang/*.txt "$payload/Data/SKSE/Plugins/SkyrimCoop/lang/" || exit 1
	# the rig's ini: the shipped one with the developer channel on
	sed -e 's/^bDevChannel = false/bDevChannel = true/' -e 's/^bShareTriggerAreas = false/bShareTriggerAreas = true/' "$REPO/dist/SkyrimCoop.ini" > "$payload/Data/SKSE/Plugins/SkyrimCoop.ini"
	grep -q '^bDevChannel = true' "$payload/Data/SKSE/Plugins/SkyrimCoop.ini" || { say "could not turn the developer channel on in the rig's ini"; exit 1; }
	nscripts=$(find "$payload/Data/Scripts" -type f | wc -l)
	[ "$nscripts" -gt 50 ] || { say "only $nscripts SKSE script files: the archive's layout changed?"; exit 1; }
	(cd "$payload" && find . -type f | sed 's|^\./||' | sort | while read -r f; do sha256sum "$f"; done) > "$payload.sha256"
	say "payload for $1 ready: $(wc -l < "$payload.sha256") files ($nscripts SKSE scripts), list $payload.sha256"
}
for v in $vers; do payload_for "$v"; done

rc=0
if [ $host = 1 ]; then
	say "host: installing into the game folder"
	payload=$WORK/payload-$stamp-$host_ver
	powershell -NoProfile -ExecutionPolicy Bypass -File "$(winpath "$RIG/install.ps1")" -Game "$(winpath "$HOST_GAME")" -Payload "$(winpath "$payload")" \
		-Expect "$(winpath "$payload.sha256")" -Record "$(winpath "$HOST_RECORD")" || { say "host install FAILED (above)"; rc=1; }
fi
if [ $vmside = 1 ] && [ $rc = 0 ]; then
	say "vm: copying the payload and installing"
	vmssh "New-Item -ItemType Directory -Force '$VM_DIR' | Out-Null; 'ok'" | grep -q ok || { say "vm: ssh gives no answer"; exit 1; }
	free=$(vmssh "[math]::Floor((Get-PSDrive C).Free/1GB)"); [ "${free:-0}" -ge 2 ] 2>/dev/null || { say "vm: only ${free:-?} GB free on C: (2 wanted): not copying"; prune; exit 1; }
	p=payload-$stamp-$vm_ver
	vmscp -r "$WORK/$p" "$VM_SSH:$VM_DIR/" && vmscp "$WORK/$p.sha256" "$RIG/install.ps1" "$VM_SSH:$VM_DIR/" || { say "vm: copying FAILED"; exit 1; }
	vmssh "powershell -NoProfile -ExecutionPolicy Bypass -File $VM_DIR/install.ps1 -Game '$VM_GAME' -Payload $VM_DIR/$p -Expect $VM_DIR/$p.sha256 -Record $VM_RECORD; 'exit ' + \$LASTEXITCODE" \
		| tee "$WORK/vm-install-$stamp.log" | grep -q '^exit 0' || { say "vm install FAILED: $WORK/vm-install-$stamp.log"; rc=1; }
	cat "$WORK/vm-install-$stamp.log"
fi
prune
[ $rc = 0 ] && say "installed. Undo: bash tools/rig/install.sh undo${record:+ --record $record}" || say "install did not finish; what was written is in the records, and undo takes it out"
exit $rc
