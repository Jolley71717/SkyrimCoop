#!/bin/bash
# lint-threads.sh: finds functions that change the game without asking which thread they run on. The game's own threads
# update actors, projectiles and menus beside each other, and our hooks and callbacks run on whichever of them called
# (docs/DESIGN.md, "Which thread a hook runs on"). A write from the wrong one is a crash or a hang that comes once a
# week, so every function that writes says, before its first write, one of (src/MainThread.h):
#     if (!MainThread::Allowed("Module: what")) { return; }           off the main thread it is left out and counted
#     if (!MainThread::MayWrite(a_actor, "Module: what")) { return; }  the same, but our hook of that actor's own update may
#     const MainThread::OwnUpdate own{ a_this };                      the hook of an object's own update, itself
#     MainThread::Assert("Module: what");                             logged and counted, and done: only where leaving it
#                                                                     out does more harm (a save's or a world's end)
#     MainThread::Post(...)                                           handed to the main thread
#     // thread: <why>                                                none of these: why this thread is right (its callers
#                                                                     ask, it only reads, the engine's own call of it)
# A tag can't prove its reason; the review checks it (AGENTS.md, "Review").
#
# It judges every function that writes, not only those a hook reaches: which are reached can't be told by reading names
# (function pointers, lambdas and virtual calls hide it), and a function no hook reaches today costs one line.
#
# What it can't see:
#   - a write it has no pattern for (WRITES below), or one through a function pointer whose type is not named ..Fn or .._t;
#   - whether a guard stands on every way to the write: it asks only that one comes before the first write in the function;
#   - whether a tag is true, or whether the actor MayWrite names is the one written;
#   - reads: a read of what another thread changes is a fault too.
# A complete answer is a compiler's: Clang's Thread Safety Analysis with the main thread as a capability
# (docs/DESIGN.md). The project is built with MSVC, which has none.
#
# Usage (from anywhere in the repository):
#   tools/lint-threads.sh                    every function of src against the baseline (CI; needs no history)
#   tools/lint-threads.sh --staged           the same on what is staged (the pre-commit hook)
#   tools/lint-threads.sh --update-baseline  rewrite the baseline from the working tree
#   tools/lint-threads.sh --report           counts: guarded, tagged, open
#   tools/lint-threads.sh --selftest         its own tests, in a throwaway repository
#   --baseline <file>                        another baseline (tools/threads-baseline.txt: file|function, never by hand)
# Exit code: 0 clean, 1 functions to fix, 2 a usage or git error, or a check that read nothing (never a pass).
# bash, git, grep and any awk: Git Bash, Linux, macOS.

set -u
export LC_ALL=C

# One pattern: the engine calls and fields that change the game, as this code writes them.
WRITES='(->|\.)(SetPosition|SetAngle|SetHeading|MoveTo|PlaceObjectAtMe|Disable|Enable|SetDelete|SetLocked|SetOpenState|ActivateRef|SetActivationBlocked)\('
WRITES+='|(->|\.)(NotifyAnimationGraph|SetGraphVariable[A-Za-z]*|RestoreActorValue|SetActorValue|ModActorValue|DamageActorValue)\('
WRITES+='|(->|\.)(EquipObject|EquipSpell|EquipShout|UnequipObject|AddObjectToContainer|RemoveItem|DropObject|AddSpell|RemoveSpell|AddShout|DrawWeaponMagicHands)\('
WRITES+='|(->|\.)(UpdateNoAI|KillImpl|KillImmediate|Resurrect|SetLifeState|StopInteractingQuick|PutActorOnMountQuick|Dismount|StopCombat|StartCombat)\('
WRITES+='|(->|\.)(PlayIdle|SetupSpecialIdle|StopCurrentIdle|KnockExplosion|DoReset3D|Update3DPosition|SetRunOncePackage|PutCreatedPackage|SetAIDriven)\('
WRITES+='|(->|\.)(SetLinearVelocity|SetAngularVelocity|SetPositionAndRotation|SetMotionType|SetCollisionLayer|SetWeather|ForceWeather)\('
WRITES+='|(->|\.)(CastSpellImmediate|InterruptCast|AddTarget|AddPoison|SetEnchantment|SetDisplayName|SetOverrideName|SetExtraFlags|SetObjectToFollow)\('
WRITES+='|(->|\.)(UpdateHairColor|SetHairColor|ApplyEffectShader|ApplyArtObject|ForceRefIntoAlias|EnsureQuestStarted|AddLock|AddChange|RemoveChanges)\('
WRITES+='|(->|\.)(CompileAndRun|DispatchMethodCall[0-9]*|DispatchStaticCall)\(|[Qq]uest->Reset\(|Projectile::Launch\(|[^A-Za-z]Projectile::Launch\('
WRITES+='|actorState[12]\.[A-Za-z_]+ *[|&^]?=[^=]|(boolFlags|boolBits)(\.(set|reset)\(| *[|&^]?=[^=])|(->|\.)(wantState|fallStartHeight|sitSleepState|knockState|lifeState|formFlags) *[|&^]?=[^=]'
WRITES+='|data\.angle(\.[xyz])? *[-+]?=[^=]|subtitles\.(push_back|emplace)|(gameHour|gameDaysPassed|timeScale|global)->value *[-+]?=[^=]'
WRITES+='|REL::Relocation<([A-Za-z_:]*(Fn|func_t|_t))\*?> *[A-Za-z_]+\{ *(REL::RelocationID|RELOCATION_ID)\('

die() { echo "lint-threads: $*" >&2; exit 2; }

self=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")
reader=$(dirname "$self")/lint-threads.awk
mode=all baseline=
while [ $# -gt 0 ]; do
	case $1 in
		--all) mode=all ;;
		--staged) mode=staged ;;
		--update-baseline) mode=update ;;
		--report) mode=report ;;
		--selftest) mode=selftest ;;
		--baseline) [ $# -ge 2 ] || die "--baseline needs a file"; baseline=$2; shift ;;
		-h|--help) sed -n '2,/^# bash, git/p' "$self" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) die "unknown option $1 (see --help)" ;;
	esac
	shift
done
[ -f "$reader" ] || die "no $reader"

# ---------------------------------------------------------------------------------------------------------------- selftest
if [ "$mode" = selftest ]; then
	t=$(mktemp -d) || die "mktemp failed"
	trap 'rm -rf "$t"' EXIT
	fails=0
	check() { # check <name> <expected exit> <words it must say, or ""> <words it must not, or ""> -- args...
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
	file() { { echo 'namespace X'; echo '{'; cat; echo '}'; } > "src/game/$1.cpp"; } # a source file with stdin in a namespace
	mkdir -p "$t/repo/src/game" && cd "$t/repo" || die "selftest setup"
	git init -q . && git config user.email selftest@example.invalid && git config user.name selftest &&
		git config core.autocrlf false || die "git init"
	: > base.txt
	check "no source files is not a pass" 2 "no source files" "" --
	file Quiet <<< $'	void Reads(RE::Actor* a)\n	{\n		(void)a->GetPosition();\n	}'
	check "source with no writes at all is not a pass" 2 "no write" "" --

	file Hook <<'END'
	void UpdateHook(RE::Actor* a_this, float a_delta)
	{
		originalUpdate(a_this, a_delta);
		a_this->SetPosition({ 1.0f, 2.0f, 3.0f }, true);
		a_this->SetHeading(1.0f);
	}
END
	check "a hook that writes and asks nothing" 1 "src/game/Hook.cpp:6: UpdateHook: a_this->SetPosition" "" --
	check "a function is said once" 1 "1 function(s)" "SetHeading" --
	bash "$self" --baseline "$t/repo/base.txt" --update-baseline > /dev/null 2>&1
	grep -q -x -F 'src/game/Hook.cpp|UpdateHook' base.txt || { echo "selftest FAILED: the baseline: $(cat base.txt)"; fails=$((fails + 1)); }
	check "the baseline lets it be" 0 "" "Hook.cpp" --
	file Hook <<< $'	void Other(RE::Actor* a)\n	{\n		a->Disable();\n	}'
	check "another function of that file is new" 1 "Hook.cpp:5: Other" "" --
	check "the baseline's own line is said to be gone" 1 "no longer" "" --
	: > base.txt; rm src/game/Hook.cpp

	file Good <<'END'
	void A(RE::Actor* a) { if (!MainThread::Allowed("X: a")) { return; } a->Disable(); }

	void B(RE::Actor* a)
	{
		if (!MainThread::MayWrite(a, "X: b")) { return; }
		a->SetHeading(1.0f);
	}

	void C(RE::Actor* a_this)
	{
		const MainThread::OwnUpdate own{ a_this };
		a_this->UpdateNoAI(0.0f);
	}

	void D(RE::Actor* a, bool a_again = false)
	{
		MainThread::Assert("X: d");
		a->SetDelete(true);
	}

	void E(std::uint32_t a_id)
	{
		MainThread::Post([a_id] {
			Find(a_id)->Enable(false);
		});
	}

	bool F(RE::Actor* a)
	{
		// thread: its callers ask (B)
		return a->NotifyAnimationGraph("x");
	}

	template <class T>
	void G(T* a_this)
	{
		// a_this->Disable();
		logs::info("x->Disable() and SetPosition(");
		const bool still = a_this->actorState1.sneaking == 1;
	}
END
	check "each guard, a tag, comments, strings and reads pass" 0 "" "" --

	file Bad <<'END'
	void Late(RE::Actor* a)
	{
		a->Disable();
		if (!MainThread::Allowed("X: late")) { return; }
	}

	void After(RE::Actor* a)
	{
		if (!MainThread::Allowed("X: after")) { return; }
		a->Disable();
	}

	void NoReason(RE::Actor* a)
	{
		// thread:
		a->Enable(false);
	}

	bool Raw(RE::Actor* a, const std::vector<int>* a_parts = nullptr)
	{
		using func_t = bool (*)(RE::Actor*);
		static REL::Relocation<func_t> func{ REL::RelocationID(1, 2) };
		return func(a);
	}

	template <std::size_t I>
	void
		Split(RE::Actor* a,
			int b)
	{
		a->GetActorRuntimeData().boolFlags.set(RE::Actor::BOOL_FLAGS::kX);
	}

	struct Sink
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			a_event->target->SetDelete(true);
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	const auto stray = [](RE::Actor* a) {
		a->formFlags |= 0x4000;
	};
END
	out=$(bash "$self" --baseline "$t/repo/base.txt" 2>&1); rc=$?
	for want in "Bad.cpp:5: Late:" "Bad.cpp:18: NoReason:" "Bad.cpp:24: Raw:" "Bad.cpp:33: Split:" "Bad.cpp:40: ProcessEvent:" \
		"Bad.cpp:46: (outside a function):" "6 function(s)"; do
		grep -q -F -- "$want" <<< "$out" || { echo "selftest FAILED: it did not say '$want'"; fails=$((fails + 1)); rc=0; }
	done
	if [ "$rc" = 1 ]; then echo "selftest ok: a guard too late, a tag with no reason, a raw engine call, a sink, a lambda"; else
		echo "$out" | sed 's/^/    /'; fails=$((fails + 1)); fi

	sed -i.was 's/$/\r/' src/game/Bad.cpp && rm -f src/game/Bad.cpp.was
	check "CRLF lines are read" 1 "Bad.cpp:18: NoReason" "" --
	git add src/game/Good.cpp
	check "--staged reads the index alone" 0 "" "Bad.cpp" -- --staged
	git add src/game/Bad.cpp && rm src/game/Bad.cpp
	check "--staged reads a staged file the tree lacks" 1 "Bad.cpp:5: Late" "" -- --staged
	git rm -q --cached src/game/Bad.cpp
	check "--report counts" 0 "guarded 5, tagged 1, open 0" "" -- --report
	check "a bad option is a usage error" 2 "unknown option" "" -- --nope
	[ $fails -eq 0 ] && { echo "lint-threads selftest: all ok"; exit 0; }
	echo "lint-threads selftest: $fails FAILED"; exit 1
fi

# ------------------------------------------------------------------------------------------------------------------- scan
root=$(git rev-parse --show-toplevel 2> /dev/null) || die "not in a git repository"
cd "$root" || die "cannot enter $root"
[ -n "$baseline" ] || baseline=$root/tools/threads-baseline.txt
tmp=$(mktemp -d) || die "mktemp failed"
trap 'rm -rf "$tmp"' EXIT

if [ "$mode" = staged ]; then
	git -c core.quotePath=false ls-files -- src | grep -E '\.(cpp|cc|h|hpp|inl)$' > "$tmp/files"
	[ -s "$tmp/files" ] || die "no source files in src"
	git checkout-index --stdin --prefix="$tmp/idx/" < "$tmp/files" || die "could not read the index"
	cd "$tmp/idx" || die "could not read the index"
else
	git -c core.quotePath=false ls-files -co --exclude-standard -- src | grep -E '\.(cpp|cc|h|hpp|inl)$' | sort -u |
		while IFS= read -r f; do [ -f "$f" ] && printf '%s\n' "$f"; done > "$tmp/files"
	[ -s "$tmp/files" ] || die "no source files in src"
fi
files=()
while IFS= read -r f; do files+=("$f"); done < "$tmp/files"
LINT_WRITES=$WRITES awk -f "$reader" "${files[@]}" > "$tmp/hits" || die "could not read the source"
[ -s "$tmp/hits" ] || die "found no write in ${#files[@]} files: the check read nothing"

# One line a function: open when any of its writes comes before a guard and a tag.
awk -F'|' '{ k = $1 "|" $2; if (!(k in how)) { order[++n] = k; how[k] = $5; at[k] = $4; text[k] = $3 }
	else if ($5 == "open" && how[k] != "open") { how[k] = "open"; at[k] = $4; text[k] = $3 } }
	END { for (i = 1; i <= n; i++) { k = order[i]; print how[k] "|" k "|" at[k] "|" text[k] } }' "$tmp/hits" > "$tmp/functions"
grep '^open|' "$tmp/functions" | cut -d'|' -f2,3 | sort > "$tmp/open"

case $mode in
	report)
		count() { grep -c "^$1|" "$tmp/functions"; }
		echo "functions of src that write the game: guarded $(count guarded), tagged $(count tagged), open $(count open)"
		exit 0 ;;
	update)
		{
			echo "# Functions that write the game and ask no thread (tools/lint-threads.sh): file|function. Each is an open"
			echo "# question; fix it, then run tools/lint-threads.sh --update-baseline. Never add a line by hand."
			cat "$tmp/open"
		} > "$baseline"
		echo "lint-threads: wrote $baseline with $(grep -c '' "$tmp/open") function(s)"
		exit 0 ;;
esac

if [ -f "$baseline" ]; then tr -d '\r' < "$baseline" | grep -v -e '^#' -e '^$' | sort > "$tmp/base"; else
	: > "$tmp/base"; echo "lint-threads: no baseline at $baseline; every open function counts" >&2; fi
gone=$(comm -13 "$tmp/open" "$tmp/base" | grep -c '')
[ "$gone" -gt 0 ] && echo "lint-threads: $gone line(s) of the baseline no longer hold; run --update-baseline to drop them" >&2
comm -23 "$tmp/open" "$tmp/base" > "$tmp/new"
[ -s "$tmp/new" ] || exit 0
awk -F'|' 'NR == FNR { new[$0] = 1; next } $1 == "open" && (($2 "|" $3) in new) { print $2 ":" $4 ": " $3 ": " $5 }' "$tmp/new" "$tmp/functions"
cat >&2 << END
lint-threads: $(grep -c '' "$tmp/new") function(s) change the game without asking which thread they run on. Before the first write, one of:
    if (!MainThread::Allowed("Module: what")) { return; }
    if (!MainThread::MayWrite(a_actor, "Module: what")) { return; }   (called from our hook of that actor's update)
    // thread: <why this thread is right>
src/MainThread.h has the others; docs/DESIGN.md, "Which thread a hook runs on", has each hook's.
END
exit 1
