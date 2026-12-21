#!/bin/bash
# lint-checks.sh [--selftest | files...]: the rig's checks that would pass when nothing was read, as far as a line shows it
# (tools/rig/steps.sh and steps/*.sh). A game that does not answer gives an empty reply and a log that was not read gives
# no line; each rule is a way a check takes that for "all well":
#   log0   a count of log lines fed to a check through wc -l or grep -c: an unread log counts 0. Use log_count (empty then),
#          expect_log_none, or _none_in.
#   same   `[ "$a" = "$b" ]` then pass, with nothing on the line that says either was read: two empty readings are equal.
#          Use expect_eq (it fails on two empty ones), or is_num "$a" / -n "$a" first.
#   gone   pass when a reading is empty or a look for something fails (`[ -z "$(...)" ]`, `if ! look_for ...; then pass`):
#          true of a game that says nothing too. Check the reply was a reply first.
# A line that is right as it is says why: `# proof: <what shows the thing was read>`, on it or on the line above.
# What it cannot see (a check whose scene never happened) is assert.sh's at run time: expect_zero, expect_none_of.
# Exit code: 0 none, 1 some found (or the selftest failed), 2 nothing was looked at.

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
			if (said != "" && !excused) printf "%s:%d: %s: %s\n", FILENAME, FNR, said, substr(code, 1, 170)
			test = (code ~ /then$/) ? code : ""
			above = (line ~ /^[[:space:]]*#/) ? line : ""
		}' "$@"
}

if [ "${1:-}" = --selftest ]; then
	d=$(mktemp -d); bad=0
	t() {  # t <what> <want: a rule or none> <lines>
		local got; printf '%s\n' "$3" > "$d/x.sh"; got=$(scan "$d/x.sh" | cut -d: -f3 | tr -d ' \n'); got=${got:-none}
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
	rm -rf "$d"; [ $bad = 0 ] && echo "lint-checks selftest: all ok" || echo "lint-checks selftest: FAILED"
	exit $bad
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 2
[ $# -gt 0 ] || set -- tools/rig/steps.sh tools/rig/steps/*.sh
for f in "$@"; do [ -s "$f" ] || { echo "lint-checks: no such file: $f"; exit 2; }; done
found=$(scan "$@")
if [ -n "$found" ]; then
	printf '%s\n' "$found"
	echo "lint-checks: $(grep -c . <<<"$found") check(s) that would pass when nothing was read (the rules are at the top of tools/lint-checks.sh)"
	exit 1
fi
echo "lint-checks: $# file(s), no check that passes when nothing was read"
