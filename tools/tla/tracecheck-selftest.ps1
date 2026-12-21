# The trace check's own tests (tools/tla/tracecheck.ps1): the recording of a real game under specs/tla/samples, and
# short made-up ones (made up: no game did them). Exit 1 when any fails. Windows PowerShell 5.1 and pwsh 7; run in CI by
# .github/workflows/tla.yml.
$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$check = Join-Path $PSScriptRoot 'tracecheck.ps1'
$specs = Join-Path $PSScriptRoot '../../specs/tla'
$recorded = [IO.File]::ReadAllLines((Resolve-Path (Join-Path $specs 'samples/jump_placed.txt')).ProviderPath)
$table = [IO.File]::ReadAllText((Resolve-Path (Join-Path $specs 'BodyTable.tla')).ProviderPath)
$shell = (Get-Process -Id $PID).Path
$dir = Join-Path ([IO.Path]::GetTempPath()) ('tracecheck-' + [Guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory $dir)
$script:fails = 0

function Test-Trace([string]$name, [string[]]$lines, [int]$code, [string]$says, [string[]]$more = @()) {
	$file = Join-Path $dir 'samples.txt'
	[IO.File]::WriteAllLines($file, $lines)
	$out = & $shell -NoProfile -ExecutionPolicy Bypass -File $check $file @more
	$got = $LASTEXITCODE
	$last = @($out)[-1]
	if ($got -eq $code -and $last -match $says) { Write-Host "ok    $name" }
	else { $script:fails++; Write-Host "FAIL  $name`: exit $got (wanted $code), '$last' (wanted /$says/)" }
}
# Samples 80 ms apart, from "words*count" parts
function New-Samples([double]$from, [string[]]$parts) {
	$t = $from
	foreach ($part in $parts) {
		$words, $count = $part -split '\*'
		for ($i = 0; $i -lt [int]$count; $i++) { "$(($t % 60).ToString('00.000', $inv)) $words"; $t += 0.08 }
	}
}
$free = 'reserved=none gettingOnOff=0'
$foot = "swimming=0 sit=0 mounted=0 $free"
$stand = "charState=0 inJumpState=0 $foot driver=engine"
$dry = 'charState=0 inJumpState=0 swimming=0'
try {
	Test-Trace 'the recording: rejected where the lift begins' $recorded 1 '^TRACE: REJECT first=04\.580 known=04\.662 line=\d+ what=placed on land$'
	$before = @($recorded | Where-Object { $_ -match '^#' -or [string]::CompareOrdinal($_, '04.580') -lt 0 })
	Test-Trace 'the recording before it: a walk, a real fall and its landing are allowed' $before 0 '^TRACE: ALLOWED samples=31 '
	Test-Trace 'the recording with the placing let be: the second jump never ends' $recorded 1 'first=08\.534 .*what=jump never ended$' @('-Skip', 'placed on land')

	Test-Trace 'the engine''s own jump' (New-Samples 1 @("$stand*5", "charState=1 inJumpState=1 $foot driver=engine*1",
			"charState=2 inJumpState=1 $foot driver=engine*10", "charState=0 inJumpState=1 $foot driver=engine*8", "$stand*5")) 0 'ALLOWED samples=29 .*notJudged=none$'
	Test-Trace 'one frame put on its path' (New-Samples 1 @("$stand*5", "charState=0 inJumpState=0 $foot driver=placed*1", "$stand*5")) 0 'ALLOWED'
	Test-Trace 'placed as it falls' (New-Samples 1 @("$stand*3", "charState=2 inJumpState=1 $foot driver=placed*3", "$stand*3")) 1 'first=01\.240 .*what=placed on land$'
	Test-Trace 'a swim, placed in the water' (New-Samples 1 @("$stand*3", "charState=5 inJumpState=0 swimming=1 sit=0 mounted=0 driver=placed*20", "$stand*3")) 0 'ALLOWED'
	Test-Trace 'the swimming bit written by hand' (New-Samples 1 @("$stand*3", "charState=0 inJumpState=0 swimming=1 sit=0 mounted=0 driver=engine*20")) 1 'first=01\.240 .*what=swim bit alone$'
	Test-Trace 'a sit and a stand, as traced' (New-Samples 1 @("$dry sit=0 mounted=0 driver=engine*3", "$dry sit=1 mounted=0 driver=none*1",
			"$dry sit=2 mounted=0 driver=none*44", "$dry sit=3 mounted=0 driver=none*5", "$dry sit=4 mounted=0 driver=none*42", "$dry sit=0 mounted=0 driver=engine*3")) 0 'ALLOWED'
	Test-Trace 'getting up, then seated 80 ms later' (New-Samples 1 @("$dry sit=3 mounted=0 driver=none*3", "$dry sit=4 mounted=0 driver=none*2", "$dry sit=3 mounted=0 driver=none*3")) 1 'first=01\.400 .*what=step of the sit state$'
	Test-Trace 'getting in without end' (New-Samples 1 @("$dry sit=0 mounted=0 driver=engine*3", "$dry sit=2 mounted=0 driver=none*100")) 1 'what=getting in never ended$'
	Test-Trace 'a rider whose graph is in a jump' (New-Samples 1 @("charState=0 inJumpState=1 swimming=0 sit=3 mounted=1 driver=none*30")) 1 'what=jump (never ended|in the saddle)$'
	Test-Trace 'a rider the movement step walks' (New-Samples 1 @("$dry sit=3 mounted=1 driver=engine*10")) 1 'what=walked in the saddle$'
	Test-Trace 'a seat held while in it, let go of as it is left' (New-Samples 1 @("$dry sit=0 mounted=0 reserved=none driver=engine*3", "$dry sit=1 mounted=0 reserved=00012AB3 driver=none*20",
			"$dry sit=3 mounted=0 reserved=00012AB3 driver=none*30", "$dry sit=4 mounted=0 reserved=00012AB3 driver=none*30", "$dry sit=0 mounted=0 reserved=00012AB3 driver=engine*2", "$dry sit=0 mounted=0 reserved=none driver=engine*40")) 0 'ALLOWED'
	Test-Trace 'a seat left held' (New-Samples 1 @("$dry sit=3 mounted=0 reserved=00012AB3 driver=none*5", "$dry sit=0 mounted=0 reserved=00012AB3 driver=engine*40")) 1 'first=01\.400 .*what=seat left held$'
	Test-Trace 'on a horse and off again' (New-Samples 1 @("$dry sit=0 mounted=0 $free driver=engine*3", "$dry sit=2 mounted=1 reserved=none gettingOnOff=1 driver=none*20",
			"$dry sit=3 mounted=1 $free driver=none*200", "$dry sit=4 mounted=1 reserved=none gettingOnOff=1 driver=none*30", "$dry sit=0 mounted=0 $free driver=engine*3")) 0 'ALLOWED'
	Test-Trace 'getting off without end' (New-Samples 1 @("$dry sit=3 mounted=1 $free driver=none*3", "$dry sit=3 mounted=1 reserved=none gettingOnOff=1 driver=none*100")) 1 'first=01\.240 .*what=getting on or off never ended$'
	Test-Trace 'a minute begun in the middle' (New-Samples 59.8 @("$stand*10")) 0 'ALLOWED samples=10 seconds=0\.7 '
	Test-Trace 'fields the samples lack are said' (New-Samples 1 @('charState=0 driver=engine*5')) 0 'notJudged=.*jump never ended.*steps of the sit state$'

	Test-Trace 'a state the table has no word for' (New-Samples 1 @('charState=7*5')) 2 'UNREAD samples: line 1 has charState=7'
	Test-Trace 'too few samples' (New-Samples 1 @("$stand*2")) 2 'UNREAD samples: only 2'

	# the table is the file the spec reads: what is changed in it changes the verdict, and what can't be read stops it
	$other = Join-Path $dir 'BodyTable.tla'
	[IO.File]::WriteAllText($other, ($table -replace '("placed on land".*), 50>>', '$1, 5000>>'))
	Test-Trace 'another limit in the table, another verdict' $recorded 1 'first=08\.534 .*what=jump never ended$' @('-Table', $other)
	[IO.File]::WriteAllText($other, ($table -replace '    <<"sat", "none", 0>>\r?\n', ''))
	Test-Trace 'a step not in the table' (New-Samples 1 @("$dry sit=3 mounted=0 driver=none*3", "$dry sit=0 mounted=0 driver=none*3")) 1 'what=step of the sit state$' @('-Table', $other)
	[IO.File]::WriteAllText($other, ($table -replace '<<"ground", "air", 0>>', '<<"ground", "air", soon>>'))
	Test-Trace 'a row that can''t be read' $recorded 2 'UNREAD table: CtlSteps' @('-Table', $other)
} finally { Remove-Item -Recurse -Force $dir }
if ($script:fails) { Write-Host "tracecheck selftest: $script:fails FAILED"; exit 1 }
Write-Host 'tracecheck selftest: all ok'
exit 0
