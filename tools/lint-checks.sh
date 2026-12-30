#!/bin/bash
# lint-checks.sh [--selftest | --wanted | files...]: the rig's checks that would pass when nothing was read, as far as a line shows it
# (tools/rig/steps.sh and steps/*.sh). A game that does not answer gives an empty reply and a log that was not read gives
# no line; each rule is a way a check takes that for "all well":
#   log0   a count of log lines fed to a check through wc -l or grep -c: an unread log counts 0. Use log_count (empty then),
#          expect_log_none, or _none_in.
#   same   `[ "$a" = "$b" ]` then pass, with nothing on the line that says either was read: two empty readings are equal.
#          Use expect_eq (it fails on two empty ones), or is_num "$a" / -n "$a" first.
#   gone   pass when a reading is empty or a look for something fails (`[ -z "$(...)" ]`, `if ! look_for ...; then pass`):
#          true of a game that says nothing too. Check the reply was a reply first.
#   name   a scratch file named by $RANDOM: two cases can draw the same number, and one then reads what the other wrote. Use
#          $SRANDOM$SRANDOM (bash 5.1 and later).
#   want   expect_eq or expect_match with nothing for its wanted value (`""`, `" "`, `"${x:-}"`, or left out): a healthy empty
#          answer and no answer are the same. Read the reply, then compare a word (sprint_word: none; drops_word: gone).
#          No proof excuses it: expect_eq fails on it in a run. `--wanted` lists every wanted value that is a reading.
# A line that is right as it is says why: `# proof: <what shows the thing was read>`, on it or on the line above.
# What it cannot see (a check whose scene never happened) is assert.sh's at run time: expect_zero, expect_none_of.
# Exit code: 0 none, 1 some found (or the selftest failed), 2 nothing was looked at.

wants() {  # wants <fault|reading> <files...>: "file:line: want: the wanted value and the call" of each expect_eq and expect_match
	awk -v mode="$1" '
		# the words of a call from i on, as the shell splits them: quotes, $( ), ${ } and their nesting
		function split_call(s, i,   st, w, c, two, top) {
			n = 0; w = ""; st = ""; begun = 0
			for (; i <= length(s); i++) {
				c = substr(s, i, 1); two = substr(s, i, 2); top = substr(st, length(st), 1)
				if (top == "S") { if (c == SQ) st = substr(st, 1, length(st) - 1); w = w c; continue }
				if (c == "\\") { w = w two; begun = 1; i++; continue }
				if (two == "$(") { st = st "P"; w = w two; begun = 1; i++; continue }
				if (two == "${") { st = st "B"; w = w two; begun = 1; i++; continue }
				if (c == "\"") { st = (top == "D") ? substr(st, 1, length(st) - 1) : st "D"; w = w c; begun = 1; continue }
				if (top == "" && c ~ /[ \t]/) { if (begun) word[++n] = w; w = ""; begun = 0; continue }
				if (top == "" && c ~ /[;|&)]/) break
				if ((top == "" || top == "P") && c == SQ) { st = st "S"; w = w c; begun = 1; continue }
				if (top == "P" && c == "(") st = st "P"
				if ((top == "P" && c == ")") || (top == "B" && c == "}")) st = substr(st, 1, length(st) - 1)
				w = w c; begun = 1
			}
			if (begun) word[++n] = w
			return n
		}
		BEGIN { SQ = sprintf("%c", 39) }
		{
			line = $0; sub(/\r$/, "", line)
			if (held == "") { at = FNR; if (line ~ /^[[:space:]]*#/) next }
			line = held line; held = ""
			if (line ~ /\\$/) { held = substr(line, 1, length(line) - 1) " "; next }
			rest = line; from = 1
			while (match(rest, /(^|[ \t;{(&|])expect_(eq|match)[ \t]+/)) {
				from += RSTART + RLENGTH - 1; got = split_call(line, from); rest = substr(line, from)
				bare = got >= 3 ? word[3] : ""; gsub(/["\t ]/, "", bare); gsub(SQ, "", bare); sub(/^\$$/, "", bare)
				if (bare ~ /^\$[{][A-Za-z_0-9]+:?-[}]$/) bare = ""
				if (mode == "fault" && bare == "") printf "%s:%d: want: %s\n", FILENAME, at, substr(line, from, 160)
				if (mode == "reading" && word[3] ~ /\$/ && word[3] !~ /^\$[(][(]/) printf "%s:%d: %s\n", FILENAME, at, word[3]
			}
		}' "${@:2}"
}

scan() {  # scan <files...>: "file:line: rule: the line" each
	awk '
		FNR == 1 { above = ""; test = "" }
		{
			line = $0; sub(/\r$/, "", line)
			code = line; sub(/^[[:space:]]+/, "", code)
			excused = (line above) ~ /# proof: [^ ]/
			if (code ~ /^#/) { above = line; next }
			said = ""
			if (code ~ /(expect_(zero|eq|le)|final_vm_deaths) .*(log_since_mark|logdelta-).*(wc -l|grep -[a-zA-Z]*c)/ && code !~ /\[ -s /) said = "log0"
			if (code ~ /(expect_(zero|eq|le)|final_vm_deaths) .*grep -[a-zA-Z]*c.*logdelta-/ && code !~ /\[ -s /) said = "log0"
			# the test whose "then" is a pass: on this line, or on the one before it
			t = ""
			if (code ~ /then pass /) { t = code; sub(/then pass .*/, "", t) }
			else if (code ~ /^pass / && test != "") t = test
			if (t != "") {
				if (t ~ /(^|[[:space:]])\[ "\$[^"]*("\$[^"]*"[^"]*)*" = "\$/ && t !~ /is_num|-n "|=~|== \*|expect_/) said = "same"
				if (t ~ /\[ -z "\$/ && t !~ /-n "|is_num|error/) said = "gone"
				if (t ~ /^(el)?if ! [a-z_]+/ && t !~ /! is_num/ && t !~ /-n "|(&&|if) is_num/) said = "gone"
			}
			if (code ~ /\/[A-Za-z_.-]*[$][{]?RANDOM/) said = "name"
			if (said != "" && !excused) printf "%s:%d: %s: %s\n", FILENAME, FNR, said, substr(code, 1, 170)
			test = (code ~ /then$/) ? code : ""
			above = (line ~ /^[[:space:]]*#/) ? line : ""
		}' "$@"
}

if [ "${1:-}" = --selftest ]; then
	d=$(mktemp -d); bad=0
	t() {  # t <what> <want: a rule or none> <lines>
		local got; printf '%s\n' "$3" > "$d/x.sh"; got=$({ scan "$d/x.sh"; wants fault "$d/x.sh"; } | cut -d: -f3 | tr -d ' \n'); got=${got:-none}
		if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: got $got, want $2"; bad=1; fi
	}
	t "a count of an unread log" log0 $'\texpect_zero "host: never loaded" "$(log_since_mark host \'Load:\' | wc -l)"'
	t "... by grep -c of the run's file" log0 $'\texpect_zero "host: never loaded" "$(grep -caE \'Load:\' "$A_OUT/logdelta-host.txt")"'
	t "... by log_count is right" none $'\texpect_eq "host: never loaded" "$(log_count host \'Load:\')" "$n0"'
	t "two readings the same" same $'\tif [ "$c1" = "$c0" ]; then pass "x" "$c1"; else fail "x" "$c1"; fi'
	t "... the pass on the next line" same $'\tif [ "$c1" = "$c0" ]; then\n\t\tpass "x" "$c1"'
	t "... each read in the test" same $'\tif [ "$(field a "$r")" = "$(field b "$r")" ]; then pass "x"; fi'
	t "... with a number asked for first is right" none $'\tif is_num "$c0" && [ "$c1" = "$c0" ]; then pass "x" "$c1"; fi'
	t "... against a word is right" none $'\tif [ "$c1" = 1 ]; then pass "x" "$c1"; fi'
	t "... not a pass is no check" none $'\tif [ "$c1" = "$c0" ]; then say "x"; fi'
	t "nothing listed" gone $'\tif [ -z "$(row "$(dc host list)" 5)" ]; then\n\t\tpass "x" ""'
	t "a look that fails" gone $'\tif ! asks "$w" "$id"; then pass "x"; fi'
	t "... after the reply was seen to be one is right" none $'\tif [ -n "$r" ] && [ -z "$(row "$r" 5)" ]; then pass "x" ""; fi'
	t "... after a look that held is right" none $'\tif has room "$w" && ! has start "$w"; then pass "x"; fi'
	t "a line with its proof said" none $'\t# proof: the wait above saw it there\n\tif ! asks "$w" "$id"; then pass "x"; fi'
	t "... an empty one is none" gone $'\t# proof: \n\tif ! asks "$w" "$id"; then pass "x"; fi'
	t "a scratch file by a small random number" name $'\tA_OUT=$d/fw$RANDOM; mkdir -p "$A_OUT"'
	t "... by a large one is right" none $'\tA_OUT=$d/fw$SRANDOM$SRANDOM; mkdir -p "$A_OUT"'
	# the three a round failed on, on healthy games
	t "an empty wanted value: at rest, no sprint" want $'\texpect_eq "$label: at rest, the stand-in shows no sprint" "$(field shown "$(dc "$watcher" standins)" | tr -cd \'r\')" ""'
	t "... a returned drop" want $'\texpect_eq "vm: lists its returned drop $id no more" "$(drops_line "$(dc vm \'drops list\')" "$id")" ""'
	t "... a drop after a load" want $'\texpect_eq "vm: lists its own drop no more after the load" "$(drops_line "$(dc vm \'drops list\')" "$id")" ""'
	t "... in single quotes, after a test, more behind it" want $'\t[ -n "$x" ] && expect_eq "a" "$b" \'\' || return'
	t "... blanks" want $'\texpect_eq "a" "$b" " "'
	t "... left out" want $'\texpect_eq "a" "$b"; next "c"'
	t "... an empty default" want $'\texpect_eq "a" "$b" "${c:-}"'
	t "... on the next line" want $'\texpect_eq "a" "$b" \\\n\t\t""'
	t "... no proof excuses it" want $'\t# proof: it was there\n\texpect_eq "a" "$b" ""'
	t "... a match for nothing" want $'\texpect_match "a" "$b" ""'
	t "a word, a number, a reading are right" none $'\texpect_eq "a; b" "$(f "$x" "")" gone\n\texpect_eq "a" "$b" $((n + 1))\n\texpect_eq "a" "$(f "")" "$(g "$(dc vm "h")" "")"'
	rm -rf "$d"; [ $bad = 0 ] && echo "lint-checks selftest: all ok" || echo "lint-checks selftest: FAILED"
	exit $bad
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 2
wanted=0; [ "${1:-}" = --wanted ] && { wanted=1; shift; }
[ $# -gt 0 ] || set -- tools/rig/steps.sh tools/rig/smoke.sh tools/rig/steps/*.sh
for f in "$@"; do [ -s "$f" ] || { echo "lint-checks: no such file: $f"; exit 2; }; done
[ $wanted = 1 ] && { wants reading "$@"; exit 0; }
found=$(scan "$@"; wants fault "$@")
if [ -n "$found" ]; then
	printf '%s\n' "$found"
	echo "lint-checks: $(grep -c . <<<"$found") check(s) that would pass when nothing was read (the rules are at the top of tools/lint-checks.sh)"
	exit 1
fi
echo "lint-checks: $# file(s), no check that passes when nothing was read"
