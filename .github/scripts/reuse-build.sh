#!/usr/bin/env bash
# reuse-build.sh: lets a build folder restored from an earlier run be built on, so that only what changed is compiled
# (build.yml and tests.yml).
#
#   reuse-build.sh keep <folder> <toolchain>   before the folder is saved: notes what it was built from, in <folder>/.built-from
#                                              (the toolchain, then every file of the commit with its git hash)
#   reuse-build.sh take <folder> <toolchain>   after it was restored: makes it usable for this checkout, or deletes it
#   reuse-build.sh selftest
#
# A checkout gives every file the time of now, so xmake would take all of them for changed and compile everything again.
# Here every file gets one old time, and only those whose hash is not the noted one keep now. The list is compared, not the
# commits: a pull request is built from a merge commit of GitHub's own, which can be gone by the next push.
#
# Whatever can't be told for certain deletes the folder: a full build is always right. So does a change to
#   the toolchain (compiler, runner image, xmake: what the workflow passes in)
#   the build's own rules, the library, a precompiled header (FULL below), or a header of ours that one of those includes:
#   what a file gets through a precompiled header is not in the compiler's list of what that file includes
#   the set of files, where that can change what other files compile to or leave something behind: a source file or header
#   gone or renamed (its object, and the counts gcov reads beside it, would stay), a header added (another file's #include
#   can find it now instead of the one it found before)
set -euo pipefail

FULL='^(xmake\.lua|\.gitmodules|\.gitattributes|lib|lib/.*|tools/xwin\.lua|tools/coverage\.sh|(src|tests)/pch\.h|\.github/workflows/(build|tests)\.yml|\.github/scripts/reuse-build\.sh)$'
SOURCE='\.(cpp|cc|cxx|c|h|hpp|hxx|inl|ipp|rc|asm)$'
HEADER='\.(h|hpp|hxx|inl|ipp)$'

files() { git -c core.quotePath=false ls-tree -r HEAD; }  # "<mode> <type> <hash><tab><path>"; a submodule is its commit

# The precompiled headers' own includes from this repository, and theirs, by name: one path a line.
through_pch() {
	local tree todo=(src/pch.h tests/pch.h) seen=$'\n' file name
	tree=$(git -c core.quotePath=false ls-files)
	while [ ${#todo[@]} -gt 0 ]; do
		file=${todo[0]}
		todo=("${todo[@]:1}")
		[ -f "$file" ] || continue
		while IFS= read -r name; do
			[ -n "$name" ] || continue
			while IFS= read -r file; do
				case "$seen" in *$'\n'"$file"$'\n'*) continue ;; esac
				seen+=$file$'\n'
				todo+=("$file")
				echo "$file"
			done < <(name=${name##*/} awk -F/ '$NF == ENVIRON["name"]' <<< "$tree")
		done < <(sed -nE 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^>"]+)[>"].*/\1/p' "$file")
	done
}

keep() {
	{ echo "toolchain $2"; files; echo end; } > "$1/.built-from.new"
	mv "$1/.built-from.new" "$1/.built-from"
	echo "noted what $1 was built from: $(($(wc -l < "$1/.built-from") - 2)) files"
}

take() {
	local folder=$1 from=$1/.built-from changes why kind path n=0
	drop() { echo "full build: $*"; rm -rf "$folder"; }
	[ -s "$from" ] || { drop "no earlier build"; return; }
	[ "$(tail -n 1 "$from")" = end ] || { drop "the earlier build's list of files is cut short"; return; }
	[ "$(head -n 1 "$from")" = "toolchain $2" ] || { drop "another toolchain: $(head -n 1 "$from")"; return; }
	# "changed|added|gone<tab><path>"
	changes=$(files | awk -F'\t' '
		FNR == NR { if (FNR > 1 && $0 != "end") was[$2] = $1; next }
		{ if (!($2 in was)) print "added\t" $2; else if (was[$2] != $1) print "changed\t" $2; delete was[$2] }
		END { for (p in was) print "gone\t" p }' "$from" -) || { drop "the lists of files could not be compared"; return; }
	why=$(pch=$(through_pch) full=$FULL source=$SOURCE header=$HEADER awk -F'\t' '
		BEGIN { full = ENVIRON["full"]; source = ENVIRON["source"]; header = ENVIRON["header"]; split(ENVIRON["pch"], p, "\n"); for (i in p) in_pch[p[i]] = 1 }
		$2 ~ full || $2 in in_pch || ($1 == "gone" && $2 ~ source) || ($1 == "added" && $2 ~ header) { print $2 " " $1; exit }' <<< "$changes")
	[ -z "$why" ] || { drop "$why"; return; }
	git ls-files -z --recurse-submodules | xargs -0 touch -h -d '2020-01-01 00:00:00'
	while IFS=$'\t' read -r kind path; do
		[ -n "$kind" ] || continue
		n=$((n + 1))
		if [ "$kind" != gone ]; then touch -- "$path"; fi
	done <<< "$changes"
	rm -f "$from"  # noted again only once this build is whole
	echo "reusing the earlier build: $n file(s) changed since"
	[ $n = 0 ] || sed -n '1,40s/^/  /p' <<< "$changes"
}

selftest() {
	local d bad=0 me
	me=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/reuse-build.sh
	d=$(mktemp -d)
	git init -q "$d/r"
	cd "$d/r"
	commit() { git add -A && git -c user.name=t -c user.email=t@example.invalid -c commit.gpgsign=false commit -q --allow-empty -m x; }
	mkdir -p src tests tools docs
	for f in xmake.lua src/a.cpp src/a.h src/b.cpp src/pch.h tests/t.cpp "docs/two words.md"; do echo "$f" > "$f"; done
	printf '#include <vector>\n#include "Test.h"\n' > tests/pch.h
	echo '#include "../src/Deep.h"' > tests/Test.h
	echo deep > src/Deep.h
	echo build/ > .gitignore
	commit
	git tag base
	# t <name> <wanted: reused|full> <wanted: the files that keep now> <a change to the checkout> [<toolchain>] [<a change to the folder>]
	t() {
		local said got new
		git checkout -q -f base && git clean -fdq
		rm -rf build && mkdir build && echo object > build/a.o
		bash "$me" keep build "gcc 14" > /dev/null
		eval "${6:-:}"
		eval "$4"
		commit
		find . -path ./.git -prune -o -path ./build -prune -o -type f -exec touch {} +
		said=$(bash "$me" take build "${5:-gcc 14}")
		got=full
		if [ -e build/a.o ]; then got=reused; fi
		new=""
		if [ $got = reused ]; then new=$(find . -path ./.git -prune -o -path ./build -prune -o -type f -newermt 2021-01-01 -print | sort | sed 's|^\./||' | paste -sd,); fi
		if [ "$got" = "$2" ] && [ "$new" = "$3" ] && [ ! -e build/.built-from ]; then echo "ok   $1"
		else echo "FAIL $1: $got, new: [$new], said: $said"; bad=1; fi
	}
	t "nothing changed" reused "" ":"
	t "a source file changed" reused src/a.cpp "echo x >> src/a.cpp"
	t "a header changed" reused src/a.h "echo x >> src/a.h"
	t "a source file added" reused tests/n.cpp "echo x > tests/n.cpp"
	t "a document with a space in its name changed" reused "docs/two words.md" "echo x >> 'docs/two words.md'"
	t "a document gone" reused "" "rm 'docs/two words.md'"
	t "changed and changed back" reused "" "echo x >> src/a.cpp; commit; git checkout -q base -- src/a.cpp"
	t "a source file gone" full "" "rm src/b.cpp"
	t "a source file renamed" full "" "mv src/b.cpp src/c.cpp"
	t "a header gone" full "" "rm src/a.h"
	t "a header added" full "" "echo x > src/n.h"
	t "the build's rules changed" full "" "echo x >> xmake.lua"
	t "a precompiled header changed" full "" "echo x >> src/pch.h"
	t "a header the precompiled one includes changed" full "" "echo x >> tests/Test.h"
	t "a header it includes through another changed" full "" "echo x >> src/Deep.h"
	t "a library added" full "" "mkdir -p lib && echo x > lib/x"
	t "the workflow added" full "" "mkdir -p .github/workflows && echo x > .github/workflows/tests.yml"
	t "another toolchain" full "" ":" "gcc 15"
	t "no list in the folder" full "" ":" "" "rm build/.built-from"
	t "a list cut short" full "" ":" "" "sed -i '\$d' build/.built-from"
	cd /
	rm -rf "$d"
	[ $bad = 0 ] && echo "reuse-build.sh selftest: all ok" || echo "reuse-build.sh selftest: FAILED"
	return $bad
}

case "${1:-}" in
keep | take)
	[ $# = 3 ] && [ -n "$2" ] && [ -n "$3" ] || { echo "usage: reuse-build.sh $1 <folder> <toolchain>" >&2; exit 2; }
	"$@"
	;;
selftest) selftest ;;
*) echo "usage: reuse-build.sh keep|take <folder> <toolchain> | selftest" >&2; exit 2 ;;
esac
