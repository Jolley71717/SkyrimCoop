<#
.SYNOPSIS
Says whether a recorded copy's body only did what the Body spec allows, and names the first step that is not.

    tools\tla\tracecheck.ps1 samples.txt [-All] [-Skip 'placed on land'] [-Table specs\tla\BodyTable.tla]
    tools\tla\tracecheck.ps1 -Rules        # the names of the rules, one a line: what -Skip takes

The samples: one line for each `describe` of one actor, in order, its time first ("04.580", "12:03:04.580" or
"12:03:04.580Z": the seconds may start over each minute), then describe's words (docs/FASTLANE.md): charState,
inJumpState, swimming, sit, mounted, driver, seatPuts; any others are ignored. Lines starting with # are comments. A field a
recording lacks is not judged, and the answer says so.

What is allowed is specs/tla/BodyTable.tla, the module the Body spec reads too: there is no copy of it here.
  Steps     charState and sit: between two samples only what a run of the table's steps can do in that time.
            A step of PutSteps (from standing straight to seated) holds only where seatPuts, how often we have put the body
            in a seat, grew between the two samples. Without that word, or with the same count, the engine seated it.
  Limits    a condition that lasts longer than its row's time. It is named by the sample it began at ("first"), and by
            the one where it was certain ("known"). Samples more than -Gap ms apart begin it again.
  Snaps     a placement of a body the engine still walks for us (stepBy=ours) is a snap, one frame by design. Two of them
            in samples next to each other, frames apart, are not a long placing: it takes three placements with no engine
            frame seen between. A body placed with the engine's step not ours (stepBy ai or -), or a recording without
            stepBy, is judged by the row's time alone.
  Sparse    samples too far apart to judge by are no pass: two more than -Gap ms apart, or half of them more than a
            fifth of -Gap. A step not allowed is said all the same.

Exit code: 0 allowed, 1 not allowed, 2 the samples or the table can't be read, 3 too sparse. The last line is for a
program:
  TRACE: ALLOWED samples=N seconds=S skipped=... notJudged=...
  TRACE: REJECT first=<time> known=<time> line=<line of first> what=<...>
  TRACE: SPARSE ...
  TRACE: UNREAD ...
Before a REJECT: the rule and why, then the sample before the first refused, that one, and the one where it was certain.
Windows PowerShell 5.1 and pwsh 7. tools/tla/tracecheck-selftest.ps1 checks it.
#>
param(
	[Parameter(Position = 0)][string]$Path = '',
	[string]$Table = '',
	[string[]]$Skip = @(),
	[int]$Gap = 500,
	[switch]$All,
	[switch]$Rules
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
$putSteps = Read-Rows $tableLines 'PutSteps' 3
$limits = Read-Rows $tableLines 'Limits' 8
$fields = @('driver', 'ctl', 'graph', 'bit', 'seat', 'ride')  # a limit's columns after its name
$Skip = @($Skip | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })  # -File hands 'a,b' over as one word
$STEP_RULES = @{ ctl = 'step of the controller'; seat = 'step of the sit state' }
$ruleNames = @($limits | ForEach-Object { $_[0] } | Select-Object -Unique) + @($STEP_RULES.ctl, $STEP_RULES.seat)
if ($Rules) { Write-Output $ruleNames; exit 0 }
foreach ($s in $Skip) { if ($ruleNames -notcontains $s) { Stop-Unread "no rule is called '$s'" } }
if (-not $Path) { Stop-Unread 'samples: no file named' }

# ---- the samples ----
$words = [ordered]@{
	ctl  = @{ from = 'charState'; to = @{ '0' = 'ground'; '1' = 'jump'; '2' = 'air'; '3' = 'climb'; '4' = 'fly'; '5' = 'swim' } }
	seat = @{ from = 'sit'; to = @{ '0' = 'none'; '1' = 'wants'; '2' = 'in'; '3' = 'sat'; '4' = 'up'; '5' = 'wants'; '6' = 'in'; '7' = 'sat'; '8' = 'up' } }
	graph = @{ from = 'inJumpState'; to = @{ '0' = '0'; '1' = '1' } }
	bit  = @{ from = 'swimming'; to = @{ '0' = '0'; '1' = '1' } }
	ride = @{ from = 'mounted'; to = @{ '0' = '0'; '1' = '1' } }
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
	$s = @{ line = $n; said = $said; at = $last * 1000; raw = @() }
	foreach ($f in $words.Keys) {
		$s[$f] = $null
		if ($rest -match "(?:^|\s)$($words[$f].from)=(\S+)") {
			$v = $Matches[1]
			$s.raw += "$($words[$f].from)=$v"
			if ($words[$f].to.ContainsKey($v)) { $s[$f] = $words[$f].to[$v] }
			elseif ($v -ne 'none') { Stop-Unread "samples: line $n has $($words[$f].from)=$v, which the table has no word for" }
		}
	}
	$s.stepBy = if ($rest -match '(?:^|\s)stepBy=(\S+)') { $Matches[1] } else { '' }
	$s.placedAge = if ($rest -match '(?:^|\s)placedAge=(\d+)') { [int]$Matches[1] } else { $null }
	$s.puts = if ($rest -match '(?:^|\s)seatPuts=(\d+)') { [int]$Matches[1] } else { $null }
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
$placedRules = @($limits | Where-Object { $_[1] -eq 'placed' } | ForEach-Object { $_[0] })
$SLACK = 20   # ms: about a frame, a reading's own time
for ($i = 0; $i -lt $samples.Count; $i++) {
	$s = $samples[$i]
	$was = if ($i) { $samples[$i - 1] } else { $null }
	if ($was) {
		foreach ($pair in @(@('ctl', $ctlSteps), @('seat', $seatSteps))) {
			if ($Skip -contains $STEP_RULES[$pair[0]]) { continue }
			$a = $was[$pair[0]]; $b = $s[$pair[0]]
			if ($null -eq $a -or $null -eq $b -or $a -eq $b) { continue }
			$put = $pair[0] -eq 'seat' -and $null -ne $was.puts -and $null -ne $s.puts -and $s.puts -gt $was.puts
			$least = Get-Least $(if ($put) { $pair[1] + $putSteps } else { $pair[1] }) $a $b
			if ($null -eq $least -or $least -gt $s.at - $was.at + $SLACK) {
				$why = if ($null -eq $least) { 'no steps of the table do that' } else { "the table's steps take $least ms at least" }
				if ($pair[0] -eq 'seat' -and -not $put -and @($putSteps | Where-Object { $_[0] -eq $a -and $_[1] -eq $b }).Count) {
					$why += "; only a seating of ours does it, and seatPuts $(if ($null -eq $s.puts) { 'is not in the samples' } else { "stayed $($s.puts)" })"
				}
				[void]$found.Add(@{ first = $s; known = $s; what = $STEP_RULES[$pair[0]]; why = "$a to $b in $([int]($s.at - $was.at)) ms: $why" })
			}
		}
		if ($s.at - $was.at -gt $Gap) { $since = @{} }
	}
	$now = @{}
	foreach ($r in $limits) {
		if ($Skip -contains $r[0]) { continue }
		$holds = $true
		for ($k = 0; $k -lt $fields.Count -and $holds; $k++) { $holds = $r[$k + 1] -eq '-' -or $r[$k + 1] -eq $s[$fields[$k]] }
		if ($holds) { $now[$r[0]] = $r[7] }
	}
	foreach ($name in @($since.Keys)) { if (-not $now.ContainsKey($name)) { $since.Remove($name) } }
	foreach ($name in $now.Keys) {
		if (-not $since.ContainsKey($name)) { $since[$name] = @{ first = $s; told = $false; snaps = $true; placings = 0 } }
		$run = $since[$name]
		# snaps: every sample so far a placement of a body the engine walks for us; placings: how many placements were seen
		# (one placement read again is a frame older)
		if ($s.driver -ne 'placed' -or $s.stepBy -ne 'ours') { $run.snaps = $false }
		if ($run.first -eq $s -or $null -eq $s.placedAge -or $null -eq $was.placedAge -or $s.placedAge -le $was.placedAge) { $run.placings++ }
		$lasted = $s.at - $run.first.at
		if (-not $run.told -and $lasted -gt $now[$name] -and -not ($placedRules -contains $name -and $run.snaps -and $run.placings -lt 3)) {
			$run.told = $true
			[void]$found.Add(@{ first = $run.first; known = $s; what = $name; why = "held for $([int]$lasted) ms, at most $($now[$name]) allowed" })
		}
	}
}

# ---- say ----
$never = @($fields | Where-Object { $f = $_; @($samples | Where-Object { $null -ne $_[$f] }).Count -eq 0 })
$unjudged = @(foreach ($name in @($limits | ForEach-Object { $_[0] } | Select-Object -Unique)) {
		$can = @($limits | Where-Object { $_[0] -eq $name } | Where-Object {
				$r = $_; @(0..($fields.Count - 1) | Where-Object { $r[$_ + 1] -ne '-' -and $never -contains $fields[$_] }).Count -eq 0 })
		if ($can.Count -eq 0 -and $Skip -notcontains $name) { $name }
	})
foreach ($f in 'ctl', 'seat') { if ($never -contains $f -and $Skip -notcontains $STEP_RULES[$f]) { $unjudged += $STEP_RULES[$f] } }
$skipped = if ($Skip.Count) { $Skip -join ', ' } else { 'none' }
$notJudged = if ($unjudged.Count) { $unjudged -join ', ' } else { 'none' }
$span = (($samples[$samples.Count - 1].at - $samples[0].at) / 1000).ToString('0.0', $inv)
if ($Skip.Count) { Write-Output "skipped: $skipped" }
if ($unjudged.Count) { Write-Output "not judged (the samples lack a field): $notJudged" }
if ($found.Count -eq 0) {
	$gaps = @(for ($i = 1; $i -lt $samples.Count; $i++) { [int]($samples[$i].at - $samples[$i - 1].at) })
	$worst = 0
	for ($i = 1; $i -lt $gaps.Count; $i++) { if ($gaps[$i] -gt $gaps[$worst]) { $worst = $i } }
	$half = @($gaps | Sort-Object)[[int][Math]::Floor($gaps.Count / 2)]
	if ($gaps[$worst] -gt $Gap) { Write-Output "TRACE: SPARSE $($gaps[$worst]) ms with no sample from $($samples[$worst].said), at most $Gap can be judged"; exit 3 }
	if ($half -gt $Gap / 5) { Write-Output "TRACE: SPARSE half the samples are $half ms or more apart, at most $($Gap / 5) can be judged"; exit 3 }
	Write-Output "TRACE: ALLOWED samples=$($samples.Count) seconds=$span skipped=$skipped notJudged=$notJudged"
	exit 0
}
foreach ($x in $(if ($All) { $found } else { $found[0] })) {
	Write-Output "not allowed: $($x.what): $($x.why); began at $($x.first.said) (line $($x.first.line)), certain at $($x.known.said) (line $($x.known.line))"
	$i = $samples.IndexOf($x.first)
	Write-Output "  before:  $(if ($i) { "$($samples[$i - 1].said) $($samples[$i - 1].raw -join ' ')" } else { 'none (the samples begin so)' })"
	Write-Output "  refused: $($x.first.said) $($x.first.raw -join ' ')"
	if ($x.known -ne $x.first) { Write-Output "  certain: $($x.known.said) $($x.known.raw -join ' ')" }
}
$x = $found[0]
Write-Output "TRACE: REJECT first=$($x.first.said) known=$($x.known.said) line=$($x.first.line) what=$($x.what)"
exit 1
