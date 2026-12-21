# Does the C++ you changed compile? Syntax only (cl /Zs), one file at a time, at below-normal priority: no build, no
# object files, nothing written in the worktree. Run it before every push (AGENTS.md).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools/check-compile.ps1 [files...] [-Ref <ref>] [-Max 12] [-Root <worktree>] [-Warnings]
#
# files   .cpp or .h, from the root of the worktree. Without any: what changed since the merge base with -Ref
#         (origin/fix/rel030-shots, else origin/main), uncommitted and new files included.
# -Max    a changed header is checked through the sources that include it: at most this many of them, each header and each
#         target first, the rest named as not checked. A changed .cpp is always checked. -Max 0: every one.
# -Root   another worktree to check (default: the one this script is in)
#
# The flags are the real ones: xmake writes them out (its compile_commands), into a cache folder outside the worktree, so
# a fresh worktree with no build folder works (it needs its submodule: git submodule update --init). That takes about six
# seconds and is kept until xmake.lua or the list of source files changes. The plugin's sources (src/) are checked too.
#
# Time a file, printed for each: about 2 to 10 s of processor time (common/Server.cpp 5 s; src/ the longest), the same by the
# clock while the PC has a core free. It runs below normal priority, so on a PC with every core busy (a game and other work)
# a file has taken over a minute: that is waiting, not compiling.
#
# It cannot see: a function declared and never defined (the linker's), whether a test passes, and what gcc alone refuses
# (tests.yml builds the tests, the server and the bot with it).
#
# Exit code: 0 every file asked for was checked and compiles; 1 a compile error; 2 nothing was checked; 3 a file you asked
# for or changed was not checked (no source of any target includes it).
param(
	[Parameter(Position = 0, ValueFromRemainingArguments = $true)][string[]]$Files = @(),
	[string]$Ref = '',
	[int]$Max = 12,
	[string]$Root = '',
	[switch]$Warnings
)
$ErrorActionPreference = 'Stop'
function Stop-Unchecked([string]$why) { Write-Host "check-compile: NOTHING CHECKED: $why"; exit 2 }

if (-not $Root) { $Root = Split-Path $PSScriptRoot -Parent }
if (-not (Test-Path -LiteralPath (Join-Path $Root 'xmake.lua'))) { Stop-Unchecked "no xmake.lua in $Root" }
$Root = (Resolve-Path -LiteralPath $Root).ProviderPath.TrimEnd('\')
function Get-Git([string[]]$a) {
	$out = & git -C $Root @a
	if ($LASTEXITCODE -ne 0) { Stop-Unchecked "git $($a -join ' ') failed" }
	return @($out | Where-Object { $_ })
}
# "tests\X.cpp", "./tests/X.cpp" and a full path all become "tests/X.cpp"
function Get-Rel([string]$f) {
	$full = [IO.Path]::GetFullPath($(if ([IO.Path]::IsPathRooted($f)) { $f } else { Join-Path $Root $f }))
	if (-not $full.StartsWith("$Root\", 'OrdinalIgnoreCase')) { Stop-Unchecked "$f is not in $Root" }
	return $full.Substring($Root.Length + 1).Replace('\', '/')
}

# What to check
$gone = @()
if ($Files.Count) {
	$asked = @($Files | ForEach-Object { Get-Rel $_ } | Select-Object -Unique)
	foreach ($f in $asked) { if (-not (Test-Path -LiteralPath (Join-Path $Root $f) -PathType Leaf)) { Stop-Unchecked "no such file: $f" } }
	$from = 'the files named'
} else {
	if (-not $Ref) {
		$Ref = 'origin/main'
		& git -C $Root rev-parse -q --verify 'origin/fix/rel030-shots^{commit}' | Out-Null
		if ($LASTEXITCODE -eq 0) { $Ref = 'origin/fix/rel030-shots' }
	}
	$base = @(Get-Git @('merge-base', $Ref, 'HEAD'))[0]
	$asked = @(Get-Git @('-c', 'core.quotepath=off', 'diff', '--no-renames', '--name-only', '--diff-filter=d', $base)) +
		@(Get-Git @('-c', 'core.quotepath=off', 'ls-files', '--others', '--exclude-standard'))
	$gone = @(Get-Git @('-c', 'core.quotepath=off', 'diff', '--no-renames', '--name-only', '--diff-filter=D', $base))
	$from = "changed since $($base.Substring(0, 8)) (the merge base with $Ref)"
}
$isCode = { $_ -match '\.(cpp|h)$' -and $_ -notlike 'lib/*' }
$asked = @($asked | Where-Object $isCode | Select-Object -Unique)
$gone = @($gone | Where-Object { $_ -match '\.h$' -and $_ -notlike 'lib/*' })  # a deleted header breaks who still includes it
if (-not $asked.Count -and -not $gone.Count) { Stop-Unchecked "no .cpp or .h among $from" }

# xmake's own flags, kept in a cache folder outside the worktree
$sources = @(Get-ChildItem -LiteralPath (@('src', 'common', 'server', 'bot', 'tests', 'tools') | ForEach-Object { Join-Path $Root $_ } | Where-Object { Test-Path $_ }) -Recurse -File -Include *.cpp -Name | Sort-Object)
$sha = [Security.Cryptography.SHA1]::Create()
function Get-Hash([string]$s) { return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($s))) -replace '-').Substring(0, 12).ToLower() }
if (-not (Test-Path -LiteralPath (Join-Path $Root 'lib/commonlibsse-ng/xmake.lua'))) { Stop-Unchecked 'the library is missing, run: git submodule update --init' }
$cache = Join-Path $env:LOCALAPPDATA "SkyrimCoop-check-compile\$(Get-Hash $Root.ToLower())"
$key = Get-Hash ("2`n" + [IO.File]::ReadAllText((Join-Path $Root 'xmake.lua')) + [IO.File]::ReadAllText((Join-Path $Root 'lib/commonlibsse-ng/xmake.lua')) + ($sources -join "`n"))
$db = Join-Path $cache "$key.json"
if (-not (Test-Path -LiteralPath $db)) {
	$xmake = (Get-Command xmake -ErrorAction SilentlyContinue | Select-Object -First 1).Source
	if (-not $xmake) { $xmake = Join-Path $env:ProgramFiles 'xmake\xmake.exe' }
	if (-not (Test-Path -LiteralPath $xmake)) { Stop-Unchecked 'xmake is not installed' }
	[void](New-Item -ItemType Directory -Force $cache)
	Get-ChildItem -LiteralPath $cache -Filter *.json | Remove-Item -Force
	$kept = $env:XMAKE_CONFIGDIR
	$env:XMAKE_CONFIGDIR = Join-Path $cache 'config'  # not the worktree's own .xmake: a build there keeps its settings
	$tmp = Join-Path $cache "out-$PID"
	Push-Location -LiteralPath $Root
	try {
		$ErrorActionPreference = 'Continue'
		$said = & $xmake f -y -P . -m releasedbg -p windows -a x64 -o (Join-Path $cache 'build') --skyrim_se=y --skyrim_ae=y --skyrim_vr=n --skse_patch_safety=n
		if ($LASTEXITCODE -eq 0) { $said = & $xmake project -y -P . -k compile_commands $tmp }
		$code = $LASTEXITCODE
	} finally { $ErrorActionPreference = 'Stop'; Pop-Location; $env:XMAKE_CONFIGDIR = $kept }
	if ($code -ne 0 -or -not (Test-Path -LiteralPath "$tmp\compile_commands.json")) { $said | Write-Host; Stop-Unchecked 'xmake could not write out the compile flags (above)' }
	Move-Item -Force -LiteralPath "$tmp\compile_commands.json" $db
	Remove-Item -Recurse -Force -LiteralPath $tmp
}
$flags = @{}  # source -> its compile arguments
foreach ($e in (Get-Content -Raw -LiteralPath $db | ConvertFrom-Json)) {
	$f = $e.file.Replace('\', '/')
	if ($f -notlike 'lib/*' -and $f -match '^(src|common|server|bot|tests|tools)/') { $flags[$f] = @($e.arguments) }
}
if (-not $flags.Count) { Stop-Unchecked 'xmake named no source of ours' }

# Who includes what: every "..." include of our own files, looked for beside the file and then in our include folders
$goneSet = @{}; foreach ($g in $gone) { $goneSet[$g.ToLower()] = $g }
$includes = @{}
function Get-Includes([string]$rel) {
	if ($includes.ContainsKey($rel)) { return $includes[$rel] }
	$found = @()
	$path = Join-Path $Root $rel
	if (Test-Path -LiteralPath $path) {
		foreach ($m in [regex]::Matches([IO.File]::ReadAllText($path), '(?m)^[ \t]*#[ \t]*include[ \t]*"([^"]+)"')) {
			foreach ($dir in @((Split-Path $rel -Parent), 'src', 'common')) {
				$full = [IO.Path]::GetFullPath((Join-Path (Join-Path $Root $dir) $m.Groups[1].Value))
				if (-not $full.StartsWith("$Root\", 'OrdinalIgnoreCase')) { continue }
				$r = $full.Substring($Root.Length + 1).Replace('\', '/')
				if ((Test-Path -LiteralPath $full -PathType Leaf) -or $goneSet.ContainsKey($r.ToLower())) { $found += $r; break }
			}
		}
	}
	$includes[$rel] = $found
	return $found
}
$reach = @{}  # source -> { header (lower case) -> how many includes away }
foreach ($s in $flags.Keys) {
	$seen = @{}; $next = @(Get-Includes $s)
	$fi = @($flags[$s] | Where-Object { $_ -match '^[/-]FI' })
	if ($fi) { $next += "$($s.Split('/')[0])/pch.h" }
	for ($depth = 1; $next.Count; $depth++) {
		$here = $next; $next = @()
		foreach ($h in $here) { if (-not $seen.ContainsKey($h.ToLower())) { $seen[$h.ToLower()] = $depth; $next += @(Get-Includes $h) } }
	}
	$reach[$s] = $seen
}

$todo = New-Object Collections.Generic.List[string]  # the quick ones first: a plugin source takes 10 seconds, the others 3
$unchecked = @()  # asked for, and no way to check it
foreach ($f in $asked | Where-Object { $_ -like '*.cpp' } | Sort-Object { $_ -like 'src/*' }, { $_ }) {
	$known = @($flags.Keys | Where-Object { $_ -eq $f })
	if ($known.Count) { $todo.Add($known[0]) } else { $unchecked += "$f (in no target of xmake.lua)" }
}
$headers = @(@($asked | Where-Object { $_ -like '*.h' }) + $gone | Select-Object -Unique)
$need = @{}; $users = @{}
foreach ($h in $headers) {
	$k = $h.ToLower()
	$by = @($flags.Keys | Where-Object { $reach[$_].ContainsKey($k) })
	if (-not $by.Count) { if ($h -notin $gone) { $unchecked += "$h (no source includes it)" }; continue }
	foreach ($s in $by) {
		$users[$s] = 1
		$need["$k|$($s.Split('/')[0])"] = 1  # each header once in each target that uses it: their flags differ
	}
}
foreach ($s in $todo) { $users.Remove($s); foreach ($k in @($need.Keys)) { if ($s.Split('/')[0] -eq $k.Split('|')[1] -and $reach[$s].ContainsKey($k.Split('|')[0])) { $need.Remove($k) } } }
$named = $todo.Count
$left = @($users.Keys)
while ($left.Count -and ($Max -le 0 -or $todo.Count - $named -lt $Max)) {
	# next: the one that covers most headers not yet seen in its target, then the one closest to the changed headers
	$best = $left | Sort-Object @{ e = { $s = $_; @($need.Keys | Where-Object { $p = $_.Split('|'); $p[1] -eq $s.Split('/')[0] -and $reach[$s].ContainsKey($p[0]) }).Count }; Descending = $true },
		@{ e = { $s = $_; ($headers | ForEach-Object { $reach[$s][$_.ToLower()] } | Where-Object { $_ } | Measure-Object -Minimum).Minimum } }, @{ e = { $_ -like 'src/*' } }, @{ e = { $_ } } | Select-Object -First 1
	$todo.Add($best); $left = @($left | Where-Object { $_ -ne $best })
	foreach ($k in @($need.Keys)) { $p = $k.Split('|'); if ($p[1] -eq $best.Split('/')[0] -and $reach[$best].ContainsKey($p[0])) { $need.Remove($k) } }
}
Write-Host "check-compile: $($asked.Count + $gone.Count) C++ file(s), $from; $($todo.Count) source(s) to check"
if (-not $todo.Count) { $unchecked | ForEach-Object { Write-Host "  not checked: $_" }; Stop-Unchecked 'no source to compile for them' }

# The compiler's own environment, from the Visual Studio xmake chose
$cl = $flags[$todo[0]][0]
$vc = $cl -replace '\\Tools\\MSVC\\.*$'
$ver = [regex]::Match($cl, '\\MSVC\\([\d.]+)\\').Groups[1].Value
$bat = "$vc\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path -LiteralPath $cl) -or -not (Test-Path -LiteralPath $bat)) { Stop-Unchecked "no compiler at $cl" }
$inc = cmd /d /c "`"$bat`" -vcvars_ver=$ver >nul 2>&1 && set INCLUDE" | Where-Object { $_ -like 'INCLUDE=*' } | Select-Object -First 1
if (-not $inc) { Stop-Unchecked "$bat gave no INCLUDE" }

function Get-Quoted([string]$a) { return '"' + (($a -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"' }
$me = [Diagnostics.Process]::GetCurrentProcess(); $prio = $me.PriorityClass
$keptInc = $env:INCLUDE; $bad = @(); $done = 0; $warned = 0
$rsp = Join-Path $cache "args-$PID.rsp"
Push-Location -LiteralPath $Root
try {
	$me.PriorityClass = 'BelowNormal'  # the compiler takes it over
	$env:INCLUDE = $inc.Substring(8)
	foreach ($s in $todo) {
		# the same flags, less the static analysis (/analyze, 2.5 times the time) and what writes files: no object, no .pdb, and the precompiled header read as a plain one (/FI stays)
		$a = @($flags[$s] | Select-Object -Skip 1 | Where-Object { $_ -notmatch '^[/-](c$|Zi$|ZI$|FS$|Fd|Fo|Yu|Yc|Fp|d1trimfile|analyze)' -and $_.Replace('\', '/') -ne $s })
		[IO.File]::WriteAllLines($rsp, [string[]](@('/Zs') + $a + @($s.Replace('/', '\')) | ForEach-Object { Get-Quoted $_ }), (New-Object Text.UTF8Encoding($true)))
		$t = [Diagnostics.Stopwatch]::StartNew()
		$out = @(& $cl "@$rsp"); $code = $LASTEXITCODE
		$name = Split-Path $s -Leaf
		$read = @($out | Where-Object { $_.Trim() -eq $name }).Count  # cl names each source it reads
		# every error with its notes; warnings are counted, in our own files only (-Warnings prints them)
		$lines = @(); $keep = $true; $w = 0
		foreach ($l in $out) {
			if (-not $l.Trim() -or $l.Trim() -eq $name) { continue }
			if ($l -match "\bwarning C\d+") { $keep = $false; if ($l -notmatch "^\s*(lib[\\/]|[A-Za-z]:)") { $w++; if ($Warnings) { $lines += $l } } }
			elseif ($l -match "\berror C\d+|\b(fatal error|Command line error)\b") { $keep = $true }
			if ($keep) { $lines += $l }
		}
		$warned += $w
		if ($code -eq 0 -and $read) { $done++; Write-Host ("  ok    {0}  ({1:n1} s{2})" -f $s, $t.Elapsed.TotalSeconds, $(if ($w) { ", $w warning(s)" })) }
		else { $done++; $bad += $s; Write-Host ("  FAIL  {0}  (cl exit code {1})" -f $s, $code) }
		$lines | Select-Object -First 16 | ForEach-Object { $l = $_.Trim(); Write-Host "        $($l.Substring(0, [Math]::Min(300, $l.Length)))" }
		if ($lines.Count -gt 16) { Write-Host "        ... and $($lines.Count - 16) more lines" }
	}
} finally {
	$env:INCLUDE = $keptInc; $me.PriorityClass = $prio; Pop-Location
	Remove-Item -Force -LiteralPath $rsp -ErrorAction SilentlyContinue
}

if ($left.Count) { Write-Host "  NOT checked, over -Max ${Max}: $($left.Count) more source(s) that include a changed header: $((@($left | Sort-Object) | Select-Object -First 8) -join ', ')$(if ($left.Count -gt 8) { ', ...' })" }
$unchecked | ForEach-Object { Write-Host "  NOT checked: $_" }
$tail = "$done checked, $($left.Count) including source(s) left out, $($unchecked.Count) file(s) with no way to check, $warned warning(s)"
if ($bad.Count) { Write-Host "check-compile: FAILED, $($bad.Count) of $done do not compile: $($bad -join ', ') ($tail)"; exit 1 }
if ($unchecked.Count) { Write-Host "check-compile: INCOMPLETE ($tail)"; exit 3 }
Write-Host "check-compile: every source checked compiles ($tail). Syntax only: not linked, no test run."
exit 0
