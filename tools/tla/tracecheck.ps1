<#
.SYNOPSIS
Says whether a recorded copy's body only did what the Body spec allows, and names the first step that is not.

    tools\tla\tracecheck.ps1 samples.txt [-All] [-Skip 'placed on land'] [-Table specs\tla\BodyTable.tla]

The samples: one line for each `describe` of one actor, in order, its time first ("04.580", "12:03:04.580" or
"12:03:04.580Z": the seconds may start over each minute), then describe's words (docs/FASTLANE.md): charState,
inJumpState, swimming, sit, mounted, reserved, gettingOnOff, driver; any others are ignored. Lines starting with # are comments. A field a
recording lacks is not judged, and the answer says so.

What is allowed is specs/tla/BodyTable.tla, the module the Body spec reads too: there is no copy of it here.
  Steps     charState and sit: between two samples only what a run of the table's steps can do in that time.
  Limits    a condition that lasts longer than its row's time. It is named by the sample it began at ("first"), and by
            the one where it was certain ("known"). Samples more than -Gap ms apart begin it again.

Exit code: 0 allowed, 1 not allowed, 2 the samples or the table can't be read. The last line is for a program:
  TRACE: ALLOWED samples=N seconds=S notJudged=...
  TRACE: REJECT first=<time> known=<time> line=<line of first> what=<...>
Windows PowerShell 5.1 and pwsh 7. tools/tla/tracecheck-selftest.ps1 checks it.
#>
param(
	[Parameter(Mandatory = $true, Position = 0)][string]$Path,
	[string]$Table = '',
	[string[]]$Skip = @(),
	[int]$Gap = 500,
	[switch]$All
)
$ErrorActionPreference = 'Stop'
if (-not $Table) { $Table = Join-Path $PSScriptRoot '../../specs/tla/BodyTable.tla' }
$inv = [Globalization.CultureInfo]::InvariantCulture
trap { Write-Output "TRACE: UNREAD $($_.Exception.Message)"; exit 2 }
function Stop-Unread([string]$why) { throw $why }

# ---- the table ----
# A set's rows, one a line: <<"a", "b", 0>>. Any other line between its braces is an error, so no row is ever skipped.
function Read-Rows([string[]]$lines, [string]$set, [int]$width) {
	$rows = New-Object System.Collections.ArrayList
	$in = $false; $closed = $false
	foreach ($line in $lines) {
		if (-not $in) { if ($line -match "^$set == \{\s*$") { $in = $true }; continue }
		if ($line -match '^\}\s*$') { $closed = $true; break }
		if ($line -notmatch '^\s*<<(.*)>>,?\s*$') { Stop-Unread "table: $set has a line that is no row: $line" }
		$cells = @($Matches[1] -split ',' | ForEach-Object {
				$c = $_.Trim()
				if ($c -match '^"([^"]*)"$') { $Matches[1] } elseif ($c -match '^\d+$') { [int]$c } else { Stop-Unread "table: $set has a cell that is no word or number: $line" }
			})
		if ($cells.Count -ne $width -or $cells[-1] -isnot [int]) { Stop-Unread "table: $set has a row of another shape: $line" }
		[void]$rows.Add($cells)
	}
	if (-not $closed -or $rows.Count -eq 0) { Stop-Unread "table: no $set in it" }
	, $rows.ToArray()
}
if (-not (Test-Path -LiteralPath $Table)) { Stop-Unread 'table: no such file' }
$tableLines = [IO.File]::ReadAllLines((Resolve-Path -LiteralPath $Table).ProviderPath)
$ctlSteps = Read-Rows $tableLines 'CtlSteps' 3
$seatSteps = Read-Rows $tableLines 'SeatSteps' 3
$limits = Read-Rows $tableLines 'Limits' 10
$fields = @('driver', 'ctl', 'graph', 'bit', 'seat', 'ride', 'held', 'onoff')  # a limit's columns after its name
$Skip = @($Skip | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })  # -File hands 'a,b' over as one word
foreach ($s in $Skip) { if (@($limits | Where-Object { $_[0] -eq $s }).Count -eq 0) { Stop-Unread "no limit is called '$s'" } }

# ---- the samples ----
$words = @{
	ctl  = @{ from = 'charState'; to = @{ '0' = 'ground'; '1' = 'jump'; '2' = 'air'; '3' = 'climb'; '4' = 'fly'; '5' = 'swim' } }
	seat = @{ from = 'sit'; to = @{ '0' = 'none'; '1' = 'in'; '2' = 'in'; '3' = 'sat'; '4' = 'up'; '5' = 'in'; '6' = 'in'; '7' = 'sat'; '8' = 'up' } }
	graph = @{ from = 'inJumpState'; to = @{ '0' = '0'; '1' = '1' } }
	bit  = @{ from = 'swimming'; to = @{ '0' = '0'; '1' = '1' } }
	ride = @{ from = 'mounted'; to = @{ '0' = '0'; '1' = '1' } }
	held = @{ from = 'reserved'; to = @{ 'none' = '0' }; any = '1' }  # any furniture's name: held
	onoff = @{ from = 'gettingOnOff'; to = @{ '0' = '0'; '1' = '1' } }
	driver = @{ from = 'driver'; to = @{ 'engine' = 'engine'; 'placed' = 'placed'; 'none' = 'none' } }
}
if (-not (Test-Path -LiteralPath $Path)) { Stop-Unread 'samples: no such file' }
$samples = New-Object System.Collections.ArrayList
$n = 0; $base = 0.0; $last = $null
foreach ($line in [IO.File]::ReadAllLines((Resolve-Path -LiteralPath $Path).ProviderPath)) {
	$n++
	if ($line -match '^\s*(#|$)') { continue }
	if ($line -notmatch '^\s*((?:(\d+):)?(?:(\d+):)?(\d+(?:\.\d+)?))Z?\s+(.*)$') { Stop-Unread "samples: line $n has no time" }
	$said = $Matches[1]; $rest = $Matches[5]
	$t = 0.0
	foreach ($part in $said -split ':') { $t = $t * 60 + [double]::Parse($part, $inv) }
	# the clock starts over: each minute when only seconds are said, each hour or day with more
	$round = switch (@($said -split ':').Count) { 1 { 60.0 } 2 { 3600.0 } default { 86400.0 } }
	if ($null -ne $last -and $t + $base -lt $last) {
		if ($last - $t - $base -lt $round / 2) { Stop-Unread "samples: line $n is earlier than the one before" }
		$base += $round
	}
	$last = $t + $base
	$s = @{ line = $n; said = $said; at = $last * 1000 }
	foreach ($f in $words.Keys) {
		$s[$f] = $null
		if ($rest -match "(?:^|\s)$($words[$f].from)=(\S+)") {
			$v = $Matches[1]
			if ($words[$f].to.ContainsKey($v)) { $s[$f] = $words[$f].to[$v] }
			elseif ($words[$f].any) { $s[$f] = $words[$f].any }
			elseif ($v -ne 'none') { Stop-Unread "samples: line $n has $($words[$f].from)=$v, which the table has no word for" }
		}
	}
	[void]$samples.Add($s)
}
if ($samples.Count -lt 3) { Stop-Unread "samples: only $($samples.Count) of them, too few to judge" }

# ---- judge ----
# The least time a run of steps takes from one state to another: what each state passed through on the way asks at least.
function Get-Least($steps, [string]$from, [string]$to) {
	$cost = @{ $from = 0 }; $left = $true
	while ($left) {
		$left = $false
		foreach ($r in $steps) {
			if (-not $cost.ContainsKey($r[0])) { continue }
			$c = $cost[$r[0]] + $(if ($r[0] -eq $from) { 0 } else { $r[2] })
			if (-not $cost.ContainsKey($r[1]) -or $c -lt $cost[$r[1]]) { $cost[$r[1]] = $c; $left = $true }
		}
	}
	if ($cost.ContainsKey($to)) { $cost[$to] } else { $null }
}
$found = New-Object System.Collections.ArrayList
$since = @{}  # a limit's name -> the sample its condition began at, and whether it was told
$SLACK = 20   # ms: about a frame, a reading's own time
for ($i = 0; $i -lt $samples.Count; $i++) {
	$s = $samples[$i]
	$was = if ($i) { $samples[$i - 1] } else { $null }
	if ($was) {
		foreach ($pair in @(@('ctl', $ctlSteps, 'the controller'), @('seat', $seatSteps, 'the sit state'))) {
			$a = $was[$pair[0]]; $b = $s[$pair[0]]
			if ($null -eq $a -or $null -eq $b -or $a -eq $b) { continue }
			$least = Get-Least $pair[1] $a $b
			if ($null -eq $least -or $least -gt $s.at - $was.at + $SLACK) {
				$why = if ($null -eq $least) { 'no steps of the table do that' } else { "the table's steps take $least ms at least" }
				[void]$found.Add(@{ first = $s; known = $s; what = "step of $($pair[2])"; why = "$a to $b in $([int]($s.at - $was.at)) ms: $why" })
			}
		}
		if ($s.at - $was.at -gt $Gap) { $since = @{} }
	}
	$now = @{}
	foreach ($r in $limits) {
		if ($Skip -contains $r[0]) { continue }
		$holds = $true
		for ($k = 0; $k -lt $fields.Count -and $holds; $k++) { $holds = $r[$k + 1] -eq '-' -or $r[$k + 1] -eq $s[$fields[$k]] }
		if ($holds) { $now[$r[0]] = $r[$r.Count - 1] }
	}
	foreach ($name in @($since.Keys)) { if (-not $now.ContainsKey($name)) { $since.Remove($name) } }
	foreach ($name in $now.Keys) {
		if (-not $since.ContainsKey($name)) { $since[$name] = @{ first = $s; told = $false } }
		$lasted = $s.at - $since[$name].first.at
		if (-not $since[$name].told -and $lasted -gt $now[$name]) {
			$since[$name].told = $true
			[void]$found.Add(@{ first = $since[$name].first; known = $s; what = $name; why = "held for $([int]$lasted) ms, at most $($now[$name]) allowed" })
		}
	}
}

# ---- say ----
$never = @($fields | Where-Object { $f = $_; @($samples | Where-Object { $null -ne $_[$f] }).Count -eq 0 })
$unjudged = @(foreach ($name in @($limits | ForEach-Object { $_[0] } | Select-Object -Unique)) {
		$can = @($limits | Where-Object { $_[0] -eq $name } | Where-Object {
				$r = $_; @(0..($fields.Count - 1) | Where-Object { $r[$_ + 1] -ne '-' -and $never -contains $fields[$_] }).Count -eq 0 })
		if ($can.Count -eq 0 -or $Skip -contains $name) { $name }
	})
if ($never -contains 'ctl') { $unjudged += 'steps of the controller' }
if ($never -contains 'seat') { $unjudged += 'steps of the sit state' }
$notJudged = if ($unjudged.Count) { $unjudged -join ', ' } else { 'none' }
$span = (($samples[$samples.Count - 1].at - $samples[0].at) / 1000).ToString('0.0', $inv)
if ($unjudged.Count) { Write-Output "not judged (skipped, or a field the samples lack): $notJudged" }
if ($found.Count -eq 0) { Write-Output "TRACE: ALLOWED samples=$($samples.Count) seconds=$span notJudged=$notJudged"; exit 0 }
foreach ($x in $(if ($All) { $found } else { $found[0] })) {
	Write-Output "not allowed: $($x.what): $($x.why); began at $($x.first.said) (line $($x.first.line)), certain at $($x.known.said) (line $($x.known.line))"
}
$x = $found[0]
Write-Output "TRACE: REJECT first=$($x.first.said) known=$($x.known.said) line=$($x.first.line) what=$($x.what)"
exit 1
