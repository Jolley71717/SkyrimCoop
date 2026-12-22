#!/bin/bash
# selftest-sound.sh: what start.ps1 does to the sound's setting (-SoundOnly), on ini files made here; no game.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ps=$(command -v pwsh || command -v powershell) || { echo "FAIL no PowerShell on this machine: start.ps1's sound setting not tested"; exit 1; }
path() { if command -v cygpath >/dev/null; then cygpath -w "$1"; else echo "$1"; fi; }
bad=0; d=$(mktemp -d); i=$d/Skyrim.ini; b=$i.skyrimcoop-before-noaudio
t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
ini() { rm -f "$i" "$b"; printf '[General]\r\nsLanguage=ENGLISH\r\n%b' "$1" > "$i"; }
run() { "$ps" -NoProfile -ExecutionPolicy Bypass -File "$(path "$here/start.ps1")" -SoundOnly -IniPath "$(path "$i")" "$@" | tr -d '\r'; }
now() { grep -a bEnableAudio "$i" | tr -d '\r'; }
ini ''; o=$(run -NoAudio); t "asked off: off, the ini kept beside it" "$(now),$([ -f "$b" ] && echo kept)" "bEnableAudio=0,kept"
o=$(run); t "the next start: our 0 is put back to on" "$(now),$(grep -c 'turned back on' <<<"$o")" "bEnableAudio=1,1"
o=$(run); t "... and on stays on" "$(now),$(grep -c 'the sound is on' <<<"$o")" "bEnableAudio=1,1"
# a run's restore puts back the ini it found, with our 0 in it: still ours
sed -i 's/bEnableAudio=1/bEnableAudio=0/' "$i"; run >/dev/null; t "our 0 come back with a run's restore: on again" "$(now)" "bEnableAudio=1"
ini '[Audio]\r\nbEnableAudio=0\r\n'; o=$(run); t "the user's own 0 stays, and is said" "$(now),$(grep -c 'not ours' <<<"$o")" "bEnableAudio=0,1"
run -NoAudio >/dev/null; o=$(run); t "the user's own 0 under one of ours stays too" "$(now),$(grep -c 'was before' <<<"$o")" "bEnableAudio=0,1"
rm -rf "$d"; [ $bad = 0 ] && echo "sound selftest: all ok" || echo "sound selftest: FAILED"
exit $bad
