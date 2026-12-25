#!/bin/bash
# selftest-undo.sh: install.ps1 and install.sh undo with two installs on top of each other, in folders made here; no game, no VM.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ps=$(command -v pwsh || command -v powershell) || { echo "FAIL no PowerShell on this machine: the undo was not tested"; exit 1; }
path() { if command -v cygpath >/dev/null; then cygpath -w "$1"; else echo "$1"; fi; }
bad=0; d=$(mktemp -d); G=$d/game; W=$d/stage/skyrim-install; mkdir -p "$G" "$W" "$d/p1" "$d/p2" "$d/p3" "$d/bin"
t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
run() { "$ps" -NoProfile -ExecutionPolicy Bypass -File "$(path "$here/install.ps1")" -Game "$(path "$G")" "$@" 2>&1 | tr -d '\r'; return "${PIPESTATUS[0]}"; }
rec() { path "$W/host-record$1.tsv"; }
state() { (cd "$G" && for f in a.txt b.txt c.txt; do echo -n "$f=$(cat $f 2>/dev/null) "; done); }
undone() { mv "$W/host-record$1.tsv" "$W/host-record$1.tsv.undone-1"; }
: > "$G/SkyrimSE.exe"; echo users > "$G/a.txt"
echo old > "$d/p1/a.txt"; echo old > "$d/p1/b.txt"; echo old > "$d/p2/a.txt"; echo new > "$d/p2/b.txt"; echo alone > "$d/p3/c.txt"
run -Payload "$(path "$d/p1")" -Record "$(rec "")" >/dev/null; sleep 1.2
run -Payload "$(path "$d/p2")" -Record "$(rec -baseline)" >/dev/null; sleep 1.2
run -Payload "$(path "$d/p3")" -Record "$(rec -other)" >/dev/null
t "two installs on top of each other, a third with other files" "$(state)" "a.txt=old b.txt=new c.txt=alone "
# through install.sh: the same refusal, before either machine is touched
for p in tasklist; do printf '#!/bin/bash\n' > "$d/bin/$p"; done
printf '#!/bin/bash\nexec "%s" "$@"\n' "$ps" > "$d/bin/powershell"
command -v cygpath >/dev/null || printf '#!/bin/bash\necho "${@: -1}"\n' > "$d/bin/cygpath"
printf '%s\n' '#!/bin/bash' 'echo "scp" >> "$D/told"; [ "${VM:-up}" = up ]' > "$d/bin/scp"
printf '%s\n' '#!/bin/bash' '[ "${VM:-up}" != down ] || exit 255' 'case "$*" in *-Later*) echo look >> "$D/told"; [ "${VM:-up}" = later ] && echo "vm look 1" || echo "vm look 0" ;; *-Undo*) echo undo >> "$D/told"; echo "vm undo ok" ;; esac' > "$d/bin/ssh"
chmod +x "$d/bin/"*
sh() { : > "$d/told"; D=$d PATH="$d/bin:$PATH" VM=${VM:-up} VM_SSH=fake HOST_GAME=$G SKYRIMCOOP_STAGE=$d/stage SKYRIMCOOP_SKIP_LOCK_CHECK=1 bash "$here/install.sh" undo "$@" > "$d/out" 2>&1; }
sh; r=$?
t "install.sh undo of the older one: refused, the newer record named, no file changed, the VM's undo not begun" "$r $(grep -c 'REFUSED, nothing touched.*Newer installs are undone first: host-record-baseline.tsv' "$d/out") $(state)$(grep -c undo "$d/told")" "1 1 a.txt=old b.txt=new c.txt=alone 0"
t "... and the way on is named, for a newer one whose undo can't finish" "$(grep -c "rename that record to .*undone-.* by hand, only on the word of the host's user" "$d/out")" 1
t "... an install without a file in common is not named" "$(grep -c 'host-record-other' "$d/out")" 0
VM=later sh --record baseline; r=$?
t "a later install on the VM only: the host is not touched either" "$r $(state)$(grep -c undo "$d/told")" "1 a.txt=old b.txt=new c.txt=alone 0"
o=$(run -Undo -Record "$(rec "")"); r=$?; t "install.ps1 -Undo by itself refuses too" "$r $(grep -c REFUSED <<<"$o") $(state)" "1 1 a.txt=old b.txt=new c.txt=alone "
VM=down sh --record baseline; r=$?
t "the VM silent: the host's newest is undone all the same, the whole undo counts as failed" "$r $(state)$([ -e "$W/host-record-baseline.tsv" ] && echo live)" "1 a.txt=old b.txt=old c.txt=alone "
sh; r=$?; t "with the newer one undone, the older goes too, and the user's own file is back" "$r $(state)" "0 a.txt=users b.txt= c.txt=alone "
# records of another folder, and one that can't be read
run -Payload "$(path "$d/p1")" -Record "$(rec -x)" >/dev/null
printf '# SkyrimCoop rig install 2099-01-01T00:00:00 into Z:\\Other\r\n# h\r\na.txt\tx\t-\r\n' > "$W/host-record-elsewhere.tsv"
run -Later -Record "$(rec -x)" >/dev/null; t "a later install into another game folder is no reason" "$?" 0
printf 'a.txt\tx\t-\r\n' > "$W/host-record-broken.tsv"; o=$(run -Later -Record "$(rec -x)"); t "a record whose time can't be read, with the same file: refused" "$? $(grep -c 'host-record-broken.tsv (installed at a time' <<<"$o")" "1 1"
rm -f "$W"/*.tsv
# a record of one folder, undone with another as the game's folder
rm -f "$G/b.txt"; mkdir -p "$d/Second"; : > "$d/Second/SkyrimSE.exe"; echo theirs > "$d/Second/a.txt"
run -Payload "$(path "$d/p1")" -Record "$(rec -first)" >/dev/null; cp "$d/p1/a.txt" "$d/Second/a.txt"; before=$(state)
o=$("$ps" -NoProfile -ExecutionPolicy Bypass -File "$(path "$here/install.ps1")" -Game "$(path "$d/Second")" -Undo -Record "$(rec -first)" 2>&1); r=$?
t "a record of another folder: refused, no file changed in either" "$r $(grep -c 'REFUSED.*is an install into' <<<"$o") $(cat "$d/Second/a.txt") $([ "$(state)" = "$before" ] && echo same)" "1 1 old same"
G=$d/Second/../game/ run -Undo -Record "$(rec -first)" >/dev/null; t "the same folder written differently is the same" "$? $(cat "$G/b.txt" 2>/dev/null)" "0 "
rm -rf "$d"; [ $bad = 0 ] && echo "undo selftest: all ok" || echo "undo selftest: FAILED"
exit $bad
