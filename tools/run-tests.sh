#!/usr/bin/env bash
# run-tests.sh <SkyrimCoopTests> <log> [processes]: every unit test once, shared out over that many processes (one per core
# by default), and one log as if a single process had run them. tools/coverage.sh and build.yml run it (Linux, and Windows in
# Git Bash).
#
# Processes and not threads: the tests share static state. Each runs every n-th test (`--shard i/n`), so the slow ones spread.
# The log holds each process's own, one after another under "== shard i/n", and at the end the whole: "3520 tests, 0 failed".
# That line is written only when every process ended by itself, said how many it ran, ran at least one, and together
# they ran as many as there are.
#
# Exit code: the number of failed tests (98 at most); 99 when a process crashed or ran nothing, or tests are missing; 124 when
# one was stopped after 20 minutes ($TESTS_LIMIT sets another number of seconds). What went wrong is said, with the test's name.
set -uo pipefail

tests=$1 log=$2 n=${3:-$(nproc)}
[[ $n =~ ^[1-9][0-9]*$ ]] || { echo "run-tests.sh: \"$n\" is not a number of processes" >&2; exit 125; }
limit=${TESTS_LIMIT:-1200}
[[ $limit =~ ^[1-9][0-9]*$ ]] || { echo "run-tests.sh: \"$limit\" is not a number of seconds" >&2; exit 125; }
parts=$(mktemp -d) || exit 125
trap 'rm -rf "$parts"' EXIT

pids=()
for ((i = 1; i <= n; i++)); do
	# It ends itself at the limit and says in which test; `timeout` is for one too far gone for that.
	timeout -k 10 $((limit + 30)) "$tests" --shard "$i/$n" --limit "$limit" > "$parts/$i" 2>&1 &
	pids[i]=$!
done

ran=0 failed=0 known=0 all="" broken=0 stopped=0
: > "$log"
for ((i = 1; i <= n; i++)); do
	wait "${pids[i]}"
	code=$?
	{ echo "== shard $i/$n"; cat "$parts/$i"; echo; } >> "$log"
	last=$(tr -d '\r' < "$parts/$i" | grep -aE "^shard $i/$n of [0-9]+: " | tail -n 1)
	of="" r=0 f=0 k=0
	if [[ $last =~ \ of\ ([0-9]+):\ ([0-9]+)\ tests,\ ([0-9]+)\ failed(,\ ([0-9]+)\ known)? ]]; then
		of=${BASH_REMATCH[1]} r=${BASH_REMATCH[2]} f=${BASH_REMATCH[3]} k=${BASH_REMATCH[5]:-0}
	fi
	# timeout's own codes, unless the shard ended by itself with that many failures: then its summary says the same number
	if { [ "$code" = 124 ] || [ "$code" = 137 ]; } && { [ -z "$of" ] || [ "$code" != $((f % 256)) ]; }; then
		# It named the test it was in ("CRASHED in ...: its time was up"); one that could not shows its last lines.
		echo "shard $i/$n was stopped after $limit seconds. Its last lines:"
		tail -n 15 "$parts/$i"
		stopped=1
		continue
	fi
	if [ -z "$of" ]; then
		echo "shard $i/$n ended with no summary (exit code $code): not all of its tests were run. Its last lines:"
		tail -n 5 "$parts/$i"
		broken=1
		continue
	fi
	if [ "$r" = 0 ]; then
		echo "shard $i/$n ran no test"
		broken=1
	elif [ "$code" != $((f % 256)) ]; then
		echo "shard $i/$n said $f failed and ended with exit code $code"
		broken=1
	elif [ "${all:=$of}" != "$of" ]; then
		echo "shard $i/$n shares out $of tests, another $all"
		broken=1
	fi
	ran=$((ran + r)) failed=$((failed + f)) known=$((known + k))
done
[ $stopped = 0 ] || exit 124
if [ $broken = 0 ] && [ "$ran" != "$all" ]; then
	echo "the $n shards ran $ran tests of $all"
	broken=1
fi
[ $broken = 0 ] || exit 99
total="$ran tests, $failed failed"
[ $known = 0 ] || total+=", $known known bugs still failing"
echo "$total" >> "$log"
[ $failed -le 98 ] || failed=98
exit $failed
