#!/bin/bash
# lint-engine-direct.sh: flags new code in src/game that changes the game's state directly (a field, a flag, a graph
# event, a raw offset) where the engine may have its own function for that change. The engine's function usually does
# more than the write: SetSneaking +6AEE40 also sets iIsInSneak and drops the cached movement values (+692580), the
# AIProcess sit setter +7246A0 also frees the furniture's reservation, SetFailed +3D03D0 also clears kActive and shows
# the notice. A direct write skips all of that (AGENTS.md, "Engine work").
#
# A flagged line passes only when it, or the line above it, says why the direct write is right and cites the engine:
#     // engine-direct: <why>, +RVA
# where +RVA (5 to 7 hex digits) is the engine function that is skipped on purpose, or the engine's own raw write of
# the same field. The tag can't prove the reason; the review checks it (AGENTS.md, "Review").
#
# What it flags (comments are ignored; one rule per line, the first that matches):
#   actor-state   actorState1/actorState2 bitfields, boolFlags/boolBits set, reset or assigned
#   engine-field  wantState, fallStartHeight, sitSleepState, knockState, lifeState assigned
#   form-flags    formFlags, ->flags (assigned, set or reset), data.flags.set/reset: form, ref, quest and cached flags
#   engine-list   pushes into the engine's subtitle or marker lists
#   placement     SetPosition, SetAngle, data.angle written (not in ActorEngine.cpp, which is the mover)
#   graph         NotifyAnimationGraph, SetGraphVariable*
#   raw-offset    a write through a cast of base + 0x.., memcpy into a game object
#   quick         *Quick( calls (StopInteractingQuick, PutActorOnMountQuick, ...)
#   quest-running TESQuest::IsRunning(), a read: CommonLib's is true of a quest that never started. QuestFlags::Runs asks
#                 for the flag the engine reads (+3321D0)
#   dead-killer   Actor::GetKiller(), a read: CommonLib's names nobody for anyone dead. NpcSync's KillerRef reads the field the
#                 engine's kill sets (+6A9E50)
#
# Sites that existed before this check are listed in tools/engine-direct-baseline.txt (file|rule|line text), so only
# new ones fail. A baselined line that is edited is a new line and needs its tag. Fixing a listed site: run
# --update-baseline so the list shrinks.
#
# Usage (from anywhere in the repository):
#   tools/lint-engine-direct.sh                 added lines in src/game, working tree against the merge base with
#                                               origin/main
#   tools/lint-engine-direct.sh --base <ref>    the same against <ref>
#   tools/lint-engine-direct.sh --staged        added lines in the index (the pre-commit hook)
#   tools/lint-engine-direct.sh --all           every site in src/game against the baseline (CI: needs no history)
#   tools/lint-engine-direct.sh --update-baseline   rewrite the baseline from the working tree's untagged sites
#   tools/lint-engine-direct.sh --report        counts by rule: baselined (open) and tagged sites
#   tools/lint-engine-direct.sh --selftest      its own tests, in a throwaway repository
#   --baseline <file>                           another baseline file (the selftest uses it)
# Exit code: 0 clean, 1 new untagged sites, 2 a usage or git error, or a check that did not run to its end (never a pass).
# bash 4.4 or newer, grep and sed only: Git Bash and Linux; macOS needs a newer bash than its own 3.2.

set -u
export LC_ALL=C

RULE_NAMES=(actor-state engine-field form-flags engine-list placement graph raw-offset quick quest-running dead-killer)
RULE_RES=(
	'actorState[12]\.[A-Za-z_][A-Za-z0-9_]*[[:space:]]*[|&^]?=([^=]|$)|(boolFlags|boolBits)(\.(set|reset)\(|[[:space:]]*[|&^]?=([^=]|$))|(^|[{;(])[[:space:]]*auto[[:space:]]*&[[:space:]]*[A-Za-z_][A-Za-z0-9_]*[[:space:]]*=[^;=]*(actorState[12]|boolFlags|boolBits)[[:space:]]*;'
	'(->|\.)(wantState|fallStartHeight|sitSleepState|knockState|lifeState)[[:space:]]*=([^=]|$)'
	'(^|[^A-Za-z0-9_])formFlags[[:space:]]*[|&^]?=([^=]|$)|->flags(\.(set|reset)\(|[[:space:]]*[|&^]?=([^=]|$))|data\.flags\.(set|reset)\('
	'(subtitles|markers|mapMarkers)\.(push_back|emplace_back)\('
	'(->|\.)(SetPosition|SetAngle)\(|data\.angle(\.[xyz])?[[:space:]]*[-+*/]?=([^=]|$)'
	'NotifyAnimationGraph\(|SetGraphVariable[A-Za-z]*\('
	'reinterpret_cast<[^>]*\*>\([^;]*\+[[:space:]]*0x[0-9A-Fa-f]+\)[[:space:]]*[-+|&^]?=([^=]|$)|\*[[:space:]]*\([A-Za-z0-9_: ]+\*\)[[:space:]]*\([^;]*\+[[:space:]]*0x[0-9A-Fa-f]+\)[[:space:]]*[-+|&^]?=([^=]|$)|memcpy\([[:space:]]*(reinterpret_cast<[^c>][^>]*\*>|&?[A-Za-z_][A-Za-z0-9_]*->)'
	'[A-Za-z]Quick\('
	'(->|\.)IsRunning\(\)'
	'(->|\.)GetKiller\(\)'
)
TAG_RE='//[[:space:]]*engine-direct:.*\+[0-9A-Fa-f]{5,7}([^0-9A-Fa-f]|$)'
SRC_DIR=src/game
EXT_RE='\.(cpp|cc|h|hpp|inl)$'

die() { echo "lint-engine-direct: $*" >&2; exit 2; }

# An older bash has no mapfile or associative arrays: it would read no files and look clean.
[ "${BASH_VERSINFO[0]}" -gt 4 ] || { [ "${BASH_VERSINFO[0]}" -eq 4 ] && [ "${BASH_VERSINFO[1]}" -ge 4 ]; } ||
	die "needs bash 4.4 or newer, this is $BASH_VERSION"

self=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")
mode=diff base=origin/main baseline=
while [ $# -gt 0 ]; do
	case $1 in
		--base) [ $# -ge 2 ] || die "--base needs a ref"; base=$2; shift ;;
		--staged) mode=staged ;;
		--all) mode=all ;;
		--update-baseline) mode=update ;;
		--report) mode=report ;;
		--selftest) mode=selftest ;;
		--baseline) [ $# -ge 2 ] || die "--baseline needs a file"; baseline=$2; shift ;;
		-h|--help) sed -n '2,/^# Exit code/p' "$self" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) die "unknown option $1 (see --help)" ;;
	esac
	shift
done

# ---------------------------------------------------------------------------------------------------------------- selftest
if [ "$mode" = selftest ]; then
	t=$(mktemp -d) || die "mktemp failed"
	trap 'rm -rf "$t"' EXIT
	fails=0
	check() { # check <name> <expected exit> <expected text or ""> <unexpected text or ""> -- args...
		local name=$1 want=$2 has=$3 hasnt=$4 out rc
		shift 5
		out=$(cd "$t/repo" && bash "$self" --baseline "$t/repo/base.txt" "$@" 2>&1); rc=$?
		if [ "$rc" != "$want" ] || { [ -n "$has" ] && ! grep -q -F -- "$has" <<< "$out"; } ||
			{ [ -n "$hasnt" ] && grep -q -F -- "$hasnt" <<< "$out"; }; then
			echo "selftest FAILED: $name (exit $rc, wanted $want)"; echo "$out" | sed 's/^/    /'; fails=$((fails + 1))
		else
			echo "selftest ok: $name"
		fi
	}
	mkdir -p "$t/repo/src/game" && cd "$t/repo" || die "selftest setup"
	git init -q . && git config user.email selftest@example.invalid && git config user.name selftest &&
		git config core.autocrlf false || die "git init"
	printf '%s\n' 'void Old(RE::Actor* a) {' '	a->GetActorRuntimeData().actorState1.sneaking = 1;' '}' > src/game/Old.cpp
	printf '%s\n' 'void Mover(RE::Actor* a) {' '	a->SetPosition(p, true);' '}' > src/game/ActorEngine.cpp
	: > base.txt
	git add -A && git commit -q -m base && git branch -q basebr || die "git commit"

	check "an old site is not flagged in diff mode" 0 "" "Old.cpp" -- --base basebr
	check "an old site fails --all with an empty baseline" 1 "Old.cpp:2" "" -- --all
	bash "$self" --baseline "$t/repo/base.txt" --update-baseline > /dev/null 2>&1
	grep -q -F 'src/game/Old.cpp|actor-state|a->GetActorRuntimeData().actorState1.sneaking = 1;' base.txt ||
		{ echo "selftest FAILED: --update-baseline wrote:"; sed 's/^/    /' base.txt; fails=$((fails + 1)); }
	check "--all passes with the baseline" 0 "" "" -- --all

	cat > src/game/New.cpp <<'EOF'
void New(RE::Actor* a, RE::TESQuest* q) {
	a->GetActorRuntimeData().actorState1.sitSleepState = RE::SIT_SLEEP_STATE::kNormal;
	a->NotifyAnimationGraph("SneakStart");
	a->SetGraphVariableBool("bInJumpState", false);
	q->data.flags.set(RE::QuestFlag::kFailed);
	q->formFlags |= 0x4000;
	controller->wantState = 5;
	a->StopInteractingQuick(true);
	*reinterpret_cast<std::uint32_t*>(base + 0x204) = 1;
	std::memcpy(reinterpret_cast<std::byte*>(alias) + 0x10, bytes, 4);
	manager->subtitles.push_back(entry);
	a->data.angle.x = 0.0f;
	a->SetAngle(angle);
	if (controller->wantState == 5) {}
	const auto v = *reinterpret_cast<const std::uint32_t*>(base + 0x3C);
	// a->NotifyAnimationGraph("only a comment");
	Call(); // NotifyAnimationGraph( after the code
	a->SetPosition(p, true);  // engine-direct: placed once at spawn, as MoveTo does, +A5D370
	// engine-direct: the engine writes this bit raw itself, +6E1490
	a->GetActorRuntimeData().actorState1.walking = 1;
	// engine-direct: no rva here
	a->NotifyAnimationGraph("JumpLandEnd");
	auto& flags = a->GetActorRuntimeData().boolFlags;
	const auto& data = a->GetActorRuntimeData().boolFlags;
	logs::info("lifeState={} wantState = {}", 1, 2);
	const auto lifeState = a->AsActorState();
	cached->flags.set(RE::CachedValues::Flags::kActorIsGhost);
	if (quest->IsRunning()) {}
	if (QuestFlags::Runs(*quest)) {}
	const auto by = a->GetKiller();
	const auto field = KillerRef(a);
}
EOF
	out=$(bash "$self" --baseline "$t/repo/base.txt" --base basebr 2>&1); rc=$?
	for want in "New.cpp:2: [actor-state]" "New.cpp:3: [graph]" "New.cpp:4: [graph]" "New.cpp:5: [form-flags]" \
		"New.cpp:6: [form-flags]" "New.cpp:7: [engine-field]" "New.cpp:8: [quick]" "New.cpp:9: [raw-offset]" \
		"New.cpp:10: [raw-offset]" "New.cpp:11: [engine-list]" "New.cpp:12: [placement]" "New.cpp:13: [placement]" \
		"New.cpp:22: [graph]" "New.cpp:23: [actor-state]" "New.cpp:27: [form-flags]" "New.cpp:28: [quest-running]" "New.cpp:30: [dead-killer]" "17 new engine-direct site(s)"; do
		grep -q -F -- "$want" <<< "$out" || { echo "selftest FAILED: diff mode did not say '$want'"; fails=$((fails + 1)); }
	done
	for nope in "New.cpp:14:" "New.cpp:15:" "New.cpp:16:" "New.cpp:17:" "New.cpp:18:" "New.cpp:20:" "New.cpp:24:" "New.cpp:25:" "New.cpp:26:" "New.cpp:29:"; do
		grep -q -F -- "$nope" <<< "$out" && { echo "selftest FAILED: diff mode flagged '$nope'"; fails=$((fails + 1)); }
	done
	[ "$rc" = 1 ] || { echo "selftest FAILED: diff mode exit $rc, wanted 1"; fails=$((fails + 1)); }
	[ $fails -eq 0 ] && echo "selftest ok: diff mode flags each rule, honours tags, comments, reads and ==" ||
		echo "$out" | sed 's/^/    /'

	rm -f src/game/New.cpp
	printf '%s\n' 'void Old(RE::Actor* a) {' '	a->GetActorRuntimeData().actorState1.sneaking = 1;' \
		'	a->GetActorRuntimeData().actorState1.sneaking = 1;' '}' > src/game/Old.cpp
	check "a copy of a baselined line is new" 1 "Old.cpp:3: [actor-state]" "" -- --base basebr
	printf '%s\n' 'void Old(RE::Actor* a) {' '	a->GetActorRuntimeData().actorState1.sneaking = 0;' '}' > src/game/Old.cpp
	check "an edited baselined line is new" 1 "Old.cpp:2: [actor-state]" "" -- --base basebr
	printf '%s\n' 'void Mover(RE::Actor* a) {' '	a->SetPosition(p, true);' '	a->SetPosition(q, true);' '}' > src/game/ActorEngine.cpp
	git checkout -q -- src/game/Old.cpp
	check "ActorEngine.cpp may place" 0 "" "ActorEngine" -- --base basebr

	printf '%s\n' 'void Staged(RE::Actor* a) {' '	a->NotifyAnimationGraph("x");' '}' > src/game/Staged.cpp
	check "an unstaged file is not checked with --staged" 0 "" "Staged.cpp" -- --staged
	git add src/game/Staged.cpp
	printf '%s\n' 'void Staged(RE::Actor* a) {' '	// engine-direct: fixed in the tree, not staged, +123456' '	a->NotifyAnimationGraph("x");' '}' > src/game/Staged.cpp
	check "--staged reads the index, not the tree" 1 "Staged.cpp:2: [graph]" "" -- --staged
	git add src/game/Staged.cpp
	check "--staged passes a tagged line" 0 "" "Staged.cpp" -- --staged
	printf '%s\r\n' 'void Crlf(RE::Actor* a) {' '	a->SetGraphVariableInt("i", 1);' '}' > src/game/Crlf.cpp
	check "CRLF lines are read" 1 "Crlf.cpp:2: [graph] a->SetGraphVariableInt(\"i\", 1);" "" -- --base basebr
	check "a bad option is a usage error" 2 "unknown option" "" -- --nope
	check "--report counts the baseline" 0 "actor-state" "" -- --report

	mkdir -p "$t/bin"
	printf '%s\n' '#!/bin/bash' 'case " $* " in *" -H "*) exit 2 ;; esac' "exec '$(command -v grep)' \"\$@\"" > "$t/bin/grep"
	chmod +x "$t/bin/grep"
	out=$(PATH="$t/bin:$PATH" bash "$self" --baseline "$t/repo/base.txt" --all 2>&1); rc=$?
	if [ "$rc" = 2 ]; then echo "selftest ok: a search that breaks is not a pass"; else
		echo "selftest FAILED: a search that breaks (exit $rc, wanted 2)"; echo "$out" | sed 's/^/    /'; fails=$((fails + 1)); fi
	git rm -r -q -f src/game && rm -rf src/game
	check "--all with no source files is not a pass" 2 "no source files" "" -- --all

	[ $fails -eq 0 ] && { echo "lint-engine-direct selftest: all ok"; exit 0; }
	echo "lint-engine-direct selftest: $fails FAILED"; exit 1
fi

# ------------------------------------------------------------------------------------------------------------------- setup
root=$(git rev-parse --show-toplevel 2> /dev/null) || die "not in a git repository"
cd "$root" || die "cannot enter $root"
[ -n "$baseline" ] || baseline=tools/engine-direct-baseline.txt
tmp=$(mktemp -d) || die "mktemp failed"
finished=0  # set where a verdict was reached; ending anywhere else is an error, not a pass
trap 'rc=$?; rm -rf "$tmp"; [ $finished = 1 ] || { [ $rc = 2 ] || echo "lint-engine-direct: stopped before its verdict" >&2; exit 2; }' EXIT

scan_root=.          # where the files are read from (the index copy for --staged)
declare -A added=()  # "file:n" -> 1, the lines to judge (diff modes)
files=()

read_added() { # the added line numbers of a -U0 diff on stdin
	local l cur= h c d i
	while IFS= read -r l; do
		l=${l%$'\r'}
		case $l in
			'+++ b/'*) cur=${l#+++ b/} ;;
			'+++ '*) cur= ;;
			'@@ '*)
				[ -n "$cur" ] || continue
				h=${l#*+}; h=${h%% *}
				c=${h%%,*}; d=1; [[ $h == *,* ]] && d=${h#*,}
				for ((i = c; i < c + d; i++)); do added["$cur:$i"]=1; done ;;
		esac
	done
}

case $mode in
	diff)
		git rev-parse -q --verify "$base^{commit}" > /dev/null || die "no base ref '$base' (fetch it, or pass --base <ref>)"
		mb=$(git merge-base "$base" HEAD) || die "no merge base between $base and HEAD"
		mapfile -t files < <(git -c core.quotePath=false diff --name-only --diff-filter=ACMR "$mb" -- "$SRC_DIR" | grep -E "$EXT_RE")
		read_added < <(git -c core.quotePath=false diff -U0 --no-color --no-ext-diff --diff-filter=ACMR "$mb" -- "$SRC_DIR")
		# Files not yet added to git are new in full.
		while IFS= read -r f; do
			files+=("$f")
			n=$(grep -c '' "$f"); for ((i = 1; i <= n; i++)); do added["$f:$i"]=1; done
		done < <(git -c core.quotePath=false ls-files -o --exclude-standard -- "$SRC_DIR" | grep -E "$EXT_RE")
		;;
	staged)
		mapfile -t files < <(git -c core.quotePath=false diff --cached --name-only --diff-filter=ACMR -- "$SRC_DIR" | grep -E "$EXT_RE")
		if [ ${#files[@]} -gt 0 ]; then
			git checkout-index --prefix="$tmp/idx/" -- "${files[@]}" || die "could not read the index"
			scan_root=$tmp/idx
		fi
		read_added < <(git -c core.quotePath=false diff --cached -U0 --no-color --no-ext-diff --diff-filter=ACMR -- "$SRC_DIR")
		;;
	all|update|report)
		mapfile -t files < <(git -c core.quotePath=false ls-files -co --exclude-standard -- "$SRC_DIR" | grep -E "$EXT_RE")
		[ ${#files[@]} -gt 0 ] || die "no source files found in $SRC_DIR"
		;;
esac

# ------------------------------------------------------------------------------------------------------------------- scan
# hits: file, line number, rule, trimmed text; only for untagged code (comments stripped).
hf=() hn=() hr=() ht=()
declare -A tagged=() current=() based=()
ntagged_rule=()
if [ ${#files[@]} -gt 0 ]; then
	all_re=$(IFS='|'; echo "${RULE_RES[*]}")
	(cd "$scan_root" && grep -n -H -E -- "$TAG_RE" "${files[@]}" 2> /dev/null) > "$tmp/tags"
	[ $? -le 1 ] || die "could not search the source for tags"
	while IFS= read -r l; do
		rest=${l#*:}; tagged["${l%%:*}:${rest%%:*}"]=1
	done < "$tmp/tags"
	(cd "$scan_root" && grep -n -H -E -- "$all_re" "${files[@]}" 2> /dev/null) > "$tmp/raw"
	[ $? -le 1 ] || die "could not search the source"
	i=0
	: > "$tmp/code"
	while IFS= read -r l; do
		f=${l%%:*}; rest=${l#*:}; n=${rest%%:*}; text=${rest#*:}; text=${text%$'\r'}
		code=${text%%//*}
		trimmed=${code#"${code%%[![:space:]]*}"}
		case $trimmed in ''|'*'|'* '*|'*	'*|'*/'*|'/*'*) continue ;; esac
		hf[i]=$f; hn[i]=$n
		t2=${text#"${text%%[![:space:]]*}"}; ht[i]=${t2%"${t2##*[![:space:]]}"}
		printf '%s\n' "$code" >> "$tmp/code"
		i=$((i + 1))
	done < "$tmp/raw"
	# String literals are blanked, so a log format such as "lifeState={}" is not a write. Line k of the code file is hit
	# k - 1.
	sed -E 's/"([^"\\]|\\.)*"/""/g' "$tmp/code" > "$tmp/code2"
	for r in "${!RULE_NAMES[@]}"; do
		while IFS= read -r k; do
			idx=$((k - 1))
			[ -n "${hr[idx]:-}" ] || hr[idx]=${RULE_NAMES[r]}
		done < <(grep -n -E -- "${RULE_RES[r]}" "$tmp/code2" | cut -d: -f1)
	done
fi

for r in "${!RULE_NAMES[@]}"; do ntagged_rule[r]=0; done
keep=()  # indexes of untagged hits that count
for i in "${!hf[@]}"; do
	rule=${hr[i]:-}
	[ -n "$rule" ] || continue
	if [ "$rule" = placement ] && [[ ${hf[i]} == */ActorEngine.cpp ]]; then continue; fi
	if [ -n "${tagged[${hf[i]}:${hn[i]}]:-}" ] || [ -n "${tagged[${hf[i]}:$((hn[i] - 1))]:-}" ]; then
		for r in "${!RULE_NAMES[@]}"; do [ "${RULE_NAMES[r]}" = "$rule" ] && ntagged_rule[r]=$((ntagged_rule[r] + 1)); done
		continue
	fi
	key="${hf[i]}|$rule|${ht[i]}"
	current[$key]=$((${current[$key]:-0} + 1))
	keep+=("$i")
done

if [ "$mode" = update ]; then
	{
		echo "# Engine-direct sites that predate tools/lint-engine-direct.sh: file|rule|line text, one line per site."
		echo "# Each is an open question for review (AGENTS.md, \"Engine work\"): tag it with its reason and +RVA, or call the"
		echo "# engine's own function, then run tools/lint-engine-direct.sh --update-baseline. Never add a line by hand."
		for i in "${keep[@]}"; do echo "${hf[i]}|${hr[i]}|${ht[i]}"; done | sort
	} > "$baseline"
	echo "lint-engine-direct: wrote $baseline with ${#keep[@]} site(s)"
	finished=1; exit 0
fi

if [ -f "$baseline" ]; then
	while IFS= read -r l; do
		l=${l%$'\r'}
		case $l in ''|'#'*) continue ;; esac
		based[$l]=$((${based[$l]:-0} + 1))
	done < "$baseline"
elif [ "$mode" != staged ] || [ ${#files[@]} -gt 0 ]; then
	echo "lint-engine-direct: no baseline at $baseline; every site counts as new" >&2
fi

if [ "$mode" = report ]; then
	echo "rule           open (baselined)  tagged"
	for r in "${!RULE_NAMES[@]}"; do
		n=0
		for k in "${!based[@]}"; do [[ $k == *"|${RULE_NAMES[r]}|"* ]] && n=$((n + based[$k])); done
		printf '%-14s %16s  %6s\n' "${RULE_NAMES[r]}" "$n" "${ntagged_rule[r]}"
	done
	finished=1; exit 0
fi

# -------------------------------------------------------------------------------------------------------------- verdict
# A site fails when it is judged (an added line, or every line with --all) and its file holds more untagged copies of
# that exact line than the baseline lists.
bad=0
declare -A over=()
for i in "${keep[@]}"; do
	[ "$mode" = all ] || [ -n "${added[${hf[i]}:${hn[i]}]:-}" ] || continue
	key="${hf[i]}|${hr[i]}|${ht[i]}"
	[ "${current[$key]}" -gt "${based[$key]:-0}" ] || continue
	[ "$mode" = all ] && [ -n "${over[$key]:-}" ] && continue
	over[$key]=1
	echo "${hf[i]}:${hn[i]}: [${hr[i]}] ${ht[i]}"
	bad=$((bad + 1))
done

if [ "$mode" = all ]; then
	stale=0
	for k in "${!based[@]}"; do [ "${based[$k]}" -gt "${current[$k]:-0}" ] && stale=$((stale + 1)); done
	[ $stale -gt 0 ] && echo "lint-engine-direct: $stale baseline line(s) no longer in the tree; run --update-baseline to drop them" >&2
fi

if [ $bad -gt 0 ]; then
	cat >&2 << EOF
lint-engine-direct: $bad new engine-direct site(s). Each changes the game's state directly where the engine may have
its own function. Read what the engine does (the decompile, AGENTS.md "Engine work"), then either call the engine's
function, or keep the write and say why on that line or the line above:
    // engine-direct: <why>, +RVA
(+RVA is the engine function skipped on purpose, or the engine's own raw write of the same field.)
EOF
	finished=1; exit 1
fi
finished=1; exit 0
