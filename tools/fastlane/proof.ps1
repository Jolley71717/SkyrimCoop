# Which checks of a lane could pass on nothing, judged from its text (fastlane.ps1 reads this file; a lane with one is
# refused, exit 2). A check that nothing happened says something only when the thing it watches was seen to be there: a
# lane once passed "the chair is free again" though nobody had sat, and every `none` once passed on a log it never read.
# docs/FASTLANE.md, "Checks that cannot pass on nothing", has the rules in words.
#
# The rules, for a line of a step:
#   P1  <source> none, and a <source> count that 0 lines would satisfy: a check before it in the same step that shows that
#       source at work (a wait until, a has, a log, a count that wants lines; for the game an engine check too).
#   P2  engine <ref> <field> == 0 (or none, false, 00000000), and a reply /field=0/: somewhere in the lane the same field of the
#       same ref is wanted to be something else. A field that should never leave 0 says so in its label ("never ..." or
#       "not ...") and needs P3 instead.
#   P3  engine <ref> <field> != <value>: a check before it in the same step that shows the same ref has something.
#   P4  a regex that matches an empty line matches everything (or, for a none, can never pass): refused.
#   P5  a $NAME no line before it sets.
#   P6  a none (or a count of 0) whose words are in no text the program writes: the message was reworded or removed, so it
#       can never fail. Only for the lanes of this folder.
#   P7  a lane with no check at all.
$NOTHING_RE = '^(0+(\.0+)?|none|false)$'
$STATE_FIELDS = 'charState', 'wantState', 'life', 'heading', 'x', 'y', 'z', 'rz', '3dx', '3dy', '3dz'  # 0 is a place or a state there, not "nothing"
$SOURCE_DIRS = @{ game = 'src', 'common'; game2 = 'src', 'common'; server = 'server', 'common'; bot = 'bot', 'common' }

# Would a count check hold with no line at all?
function Test-CountHoldsAtZero([string]$op, [int]$n) {
	switch ($op) { '==' { return $n -eq 0 } '!=' { return $n -ne 0 } '<' { return $n -gt 0 } '<=' { return $true } '>' { return $false } '>=' { return $n -eq 0 } }
	return $true
}

# What one line (its words) shows and what it leans on:
#   Shows    the sources and refs it shows to be there when it passes ('game', 'bot:x', 'ref:$COPY', 'ref:samples': what the
#            step's last expect rules recorded, 'ground': a way with nothing solid on it)
#   Fields   the fields it shows to be something ('$COPY|sit', 'reply|taken')
#   Nothing  the fields it wants to be nothing
#   Absent   the source it wants no line of, or ''
#   Not      the ref whose field it wants not to be a value, or ''
#   Check    whether it is a check at all
function Get-LineProof([string[]]$t) {
	# A line of the second game shows that game at work, and its refs are its own: the same id is another body there.
	if ($t[0] -eq 'game2') {
		$p = Get-LineProof $t[1..($t.Count - 1)]
		$p.Shows = @($p.Shows | ForEach-Object { if ($_ -eq 'game') { 'game2' } elseif ($_ -like 'ref:*' -and $_ -ne 'ref:samples') { 'ref:game2 ' + $_.Substring(4) } else { $_ } })
		foreach ($k in 'Fields', 'Nothing') { $p[$k] = @($p[$k] | ForEach-Object { if ($_ -like 'reply|*' -or $_ -like 'samples|*') { $_ } else { "game2 $_" } }) }
		if ($p.Not -and $p.Not -ne 'samples') { $p.Not = "game2 $($p.Not)" }
		return $p
	}
	$p = @{ Shows = @(); Fields = @(); Nothing = @(); Absent = ''; Not = ''; Check = $false }
	$reply = ''
	switch ($t[0]) {
		# the ground, and nothing that stands or walks on it: a none on the game's log needs more than that before it
		'need' { if ($t[1] -eq 'clear') { $p.Check = $true; $p.Shows = @('ground') } }
		'waitfor' { $p.Check = $true; $p.Shows = @($t[1]) }
		'log' { $p.Shows = @($t[2]) }
		'set' { $p.Shows = @('game'); $reply = $t[3] }
		'aim' { $p.Check = $true; $p.Shows = @('game', "ref:$($t[1])") }
		'press' { $p.Shows = @('game', "ref:$($t[1])") }
		'expect' {
			$p.Check = $true
			switch ($t[1]) {
				'reply' { $reply = $t[2] }
				'exit' { }
				'together' { $p.Shows = @('game', 'game2', "ref:$($t[2])", "ref:game2 $($t[3])") }
				'engine' {
					$key = "$($t[2])|$($t[3])"
					if ($t[4] -eq '!=') { if ($t[5] -match $NOTHING_RE) { $p.Shows = @('game', "ref:$($t[2])"); $p.Fields = @($key) } else { $p.Not = $t[2] } }
					elseif ($t[4] -eq '==' -and $t[5] -match $NOTHING_RE -and $t[3] -notin $STATE_FIELDS) { $p.Nothing = @($key) }
					elseif ($t[4] -eq '~' -and '' -match $t[5]) { }
					elseif ($t[4] -in '<', '<=' -or ($t[4] -eq '>=' -and $t[5] -match '^(0|-)')) { $p.Shows = @('game', "ref:$($t[2])") }  # 0 would hold too
					else { $p.Shows = @('game', "ref:$($t[2])"); $p.Fields = @($key) }
				}
				# One field through the samples of the step's last expect rules: "samples" stands for their ref.
				'samples' {
					$key = "samples|$($t[3])"
					if ($t[4] -eq '!=' -and $t[5] -notmatch $NOTHING_RE) { $p.Not = 'samples' }
					elseif ($t[4] -eq '==' -and $t[5] -match $NOTHING_RE -and $t[3] -notin $STATE_FIELDS) { $p.Nothing = @($key) }
					elseif ($t[4] -eq '~' -and '' -match $t[5]) { }
					elseif ($t[4] -in '<', '<=' -or ($t[4] -eq '>=' -and $t[5] -match '^(0|-)')) { $p.Shows = @('ref:samples') }
					else { $p.Shows = @('ref:samples'); $p.Fields = @($key) }
				}
				{ $_ -in 'smooth', 'passes', 'rules' } { $p.Shows = @('game', "ref:$($t[2])"); if ($_ -eq 'rules') { $p.Shows += 'ref:samples' }; if ($_ -eq 'passes') { $p.Fields = @("$($t[2])|$($t[3])") } }
				default {
					if ($t[2] -eq 'none' -or ($t[2] -eq 'count' -and (Test-CountHoldsAtZero $t[4] ([int]$t[5])))) { $p.Absent = $t[1] } else { $p.Shows = @($t[1]) }
				}
			}
		}
	}
	if ($reply) {
		foreach ($m in [regex]::Matches($reply, '([A-Za-z][A-Za-z0-9_]*)=([^\s|]*)')) {
			$k = "reply|$($m.Groups[1].Value)"
			if ($m.Groups[1].Value -in $STATE_FIELDS) { continue }
			if ($m.Groups[2].Value -match '^(0+|none|false)(\W|$)' -and $m.Groups[2].Value -notmatch '^0+\\?\.') { $p.Nothing += $k } else { $p.Fields += $k }
		}
		# a reply that also wants a field to be something shows by itself that the command had something to say
		if ($t[0] -eq 'expect' -and $p.Fields.Count) { $p.Nothing = @() }
	}
	return $p
}
function Get-Regexes([string[]]$t) {
	if ($t[0] -eq 'game2') { return Get-Regexes $t[1..($t.Count - 1)] }
	switch ($t[0]) {
		'waitfor' { return @($t[2]) }
		'log' { return @($t[3]) }
		'set' { return @($t[3]) }
		'expect' {
			if ($t[1] -eq 'reply') { return @($t[2]) }
			if ($t[1] -in 'engine', 'samples' -and $t[4] -eq '~') { return @($t[5]) }
			if ($t.Count -gt 3 -and $t[2] -in 'has', 'none', 'count') { return @($t[3]) }
		}
	}
	return @()
}
# The longest run of plain letters of a regex outside its groups: what a line must hold for it to match.
function Get-PlainWords([string]$re) {
	$s = $re -replace '\$\{?[A-Z][A-Z0-9_]*\}?', "`n"
	while ($s -match '(?<!\\)\((?:[^()\\]|\\.)*\)[*+?]?') { $s = [regex]::Replace($s, '(?<!\\)\((?:[^()\\]|\\.)*\)([*+?]|\{[0-9,]+\})?', "`n") }
	if ($s -match '(?<!\\)\|') { return '' }  # one of several texts: not judged
	$s = [regex]::Replace($s, '\[[^\]]*\]([*+?]|\{[0-9,]+\})?|\\[dwsbDWSB]([*+?]|\{[0-9,]+\})?|(?<!\\)\.([*+?]|\{[0-9,]+\})?|.[*?]', "`n")
	$s = $s -replace '[\^\$+]', "`n" -replace '\\(.)', '$1'
	return (($s -split "`n") | Sort-Object Length -Descending | Select-Object -First 1)
}
$sourceText = @{}
function Get-SourceText([string]$repo, [string]$kind) {
	if (-not $sourceText.ContainsKey($kind)) {
		$all = New-Object Text.StringBuilder
		foreach ($d in $SOURCE_DIRS[$kind]) {
			$at = Join-Path $repo $d
			if (Test-Path $at) { foreach ($f in Get-ChildItem $at -Recurse -File | Where-Object { $_.Extension -in '.cpp', '.h' }) { [void]$all.AppendLine([regex]::Replace([IO.File]::ReadAllText($f.FullName), '(?<!\\)"\s*\r?\n\s*"', '')) } }
		}
		$sourceText[$kind] = $all.ToString()
	}
	return $sourceText[$kind]
}

# Every line that could pass on nothing: "<At>: why". $lines are fastlane.ps1's (Words, Label, At). $repo: the checkout
# whose sources P6 reads, or '' to leave P6 out. $known: the names set before the lane runs.
function Get-ProofFaults($lines, [string]$repo, [string[]]$known) {
	$faults = New-Object System.Collections.ArrayList
	$proofs = @($lines | ForEach-Object { Get-LineProof ([string[]]$_.Words) })
	$somethings = @{}; foreach ($p in $proofs) { foreach ($k in $p.Fields) { $somethings[$k] = $true } }
	$names = @{}; foreach ($n in $known) { $names[$n] = $true }
	$shown = @{}; $checks = 0
	for ($i = 0; $i -lt $proofs.Count; $i++) {
		$t = [string[]]$lines[$i].Words; $p = $proofs[$i]; $at = $lines[$i].At
		if ($t[0] -eq 'step') { $shown = @{}; continue }
		if ($p.Check) { $checks++ }
		if ($t[0] -eq 'game2') { $t = [string[]]$t[1..($t.Count - 1)] }
		for ($w = 1; $w -lt $t.Count; $w++) {
			if (($t[0] -eq 'set' -or $t[0] -eq 'log') -and $w -eq 1) { continue }
			foreach ($m in [regex]::Matches($t[$w], '\$\{?([A-Z][A-Z0-9_]*)\}?')) { if (-not $names.ContainsKey($m.Groups[1].Value)) { [void]$faults.Add("$at`: `$$($m.Groups[1].Value) is set by no line before it"); $names[$m.Groups[1].Value] = $true } }
		}
		if ($t[0] -eq 'set' -or $t[0] -eq 'log') { $names[$t[1]] = $true }
		foreach ($re in Get-Regexes $t) { if ('' -match ($re -replace '\$\{?[A-Z][A-Z0-9_]*\}?', 'X')) { [void]$faults.Add("$at`: /$re/ matches an empty line too, so it judges nothing") } }
		if ($p.Absent) {
			if (-not $shown.ContainsKey($p.Absent)) { [void]$faults.Add("$at`: nothing before it in its step shows $($p.Absent) at work, so it could pass on nothing: put a wait until, has or (for the game) an engine check of the thing it watches before it") }
			$words = Get-PlainWords $t[3]
			if ($repo -and $words -and $words.Trim().Length -ge 4) {
				$kind = ($p.Absent -split ':')[0]
				$quoted = $words.Replace('"', '\"')
				if ((Get-SourceText $repo $kind).IndexOf($quoted, [StringComparison]::OrdinalIgnoreCase) -lt 0) { [void]$faults.Add("$at`: no source of the $kind writes `"$words`", so it can never fail: the message was reworded or removed") }
			}
		}
		$never = $lines[$i].Label -match '^(never|not)\b'
		foreach ($k in $p.Nothing) {
			$ref, $field = $k -split '\|', 2
			if ($somethings.ContainsKey($k)) { continue }
			if ($never -and ($shown.ContainsKey("ref:$ref") -or ($ref -eq 'reply' -and ($shown.ContainsKey('game') -or $shown.ContainsKey('game2'))))) { continue }
			[void]$faults.Add("$at`: no line of the lane wants $field to be anything but nothing$(if ($ref -ne 'reply') { " on $ref" }), so it passes when the thing never happened: check that it is so first (docs/FASTLANE.md)")
		}
		if ($p.Not -and -not $shown.ContainsKey("ref:$($p.Not)")) { [void]$faults.Add("$at`: a != passes on any other value: put a check that shows $($p.Not) in the state it should be in before it, in its step") }
		foreach ($s in $p.Shows) { $shown[$s] = $true }
	}
	if (-not $checks) { [void]$faults.Add('the lane checks nothing: no expect, wait until or aim in it') }
	return , $faults.ToArray()
}
