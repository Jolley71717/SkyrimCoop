# The lane words `fight` and `shoot` (docs/FASTLANE.md, "A fight of the lane's own"): our player fights by real input, the virtual pad,
# until something the game itself says is so. It passes only when the game had shown a blow or an arrow of ours before that: a boss who
# moves on by himself, or a thing that ends by its own clock, is no pass. Every way out is named, and none is waited for without end.
# Read by fastlane.ps1 after lib.ps1; Dev, Field and Use-Game are the runner's.

$FIGHT_REFS_RE = '^([0-9A-Fa-f]{1,8}|\$\{?[A-Z][A-Z0-9_]*\}?)(,([0-9A-Fa-f]{1,8}|\$\{?[A-Z][A-Z0-9_]*\}?))*$'
$FIGHT_FAR = 40   # seconds without getting nearer to somebody out of reach
$FIGHT_LEAP = 300 # units further off than we had come: he flew or was moved away, and the way to him begins anew
$FIGHT_GONE = 20  # ... and with nobody of them there

# fight <ref>[,<ref>...] <seconds> [reach <units>] until <dev command> <regex>
# shoot <ref>[,<ref>...] <arrows> [within <seconds>] until <dev command> <regex>
# @{ Why; Refs; Most; Reach; Ask; Of; Until }: Why '' when well formed. The question goes to the game that fights unless it begins with
# `game ` or `game2 `.
function Read-FightLine([string[]]$t) {
	$usage = if ($t[0] -eq 'fight') { 'fight wants <ref>[,<ref>...] <seconds, 1 to 600> [reach <units>] until <dev command> <regex>' } else { 'shoot wants <ref>[,<ref>...] <arrows, 1 to 60> [within <seconds, 2 to 300>] until <dev command> <regex>' }
	$f = @{ Why = $usage; Refs = @(); Most = 0; Within = 0; Reach = 130.0; Ask = ''; Of = ''; Until = '' }
	if ($t.Count -lt 6 -or $t[1] -notmatch $FIGHT_REFS_RE -or $t[2] -notmatch '^[1-9][0-9]{0,2}$') { return $f }
	$f.Refs = @($t[1] -split ','); $f.Most = [int]$t[2]
	if ($f.Most -gt $(if ($t[0] -eq 'fight') { 600 } else { 60 })) { return $f }
	$i = 3
	if ($t[0] -eq 'fight' -and $t[3] -eq 'reach') {
		if ($t[4] -notmatch '^[1-9][0-9]{1,3}$') { return $f }
		$f.Reach = [double]$t[4]; $i = 5
	}
	if ($t[0] -eq 'shoot' -and $t[3] -eq 'within') {
		if ($t[4] -notmatch '^[1-9][0-9]{0,2}$' -or [int]$t[4] -lt 2 -or [int]$t[4] -gt 300) { return $f }
		$f.Within = [int]$t[4]; $i = 5
	}
	if ($t.Count -ne $i + 3 -or $t[$i] -ne 'until' -or -not $t[$i + 1].Trim()) { return $f }
	$f.Ask = $t[$i + 1]; $f.Until = $t[$i + 2]
	if ($f.Ask -match '^(game2?) (.+)$') { $f.Of = $Matches[1]; $f.Ask = $Matches[2] }
	try { if ('' -match $f.Until) { return $f } } catch { return $f }
	$f.Why = ''
	return $f
}

function Read-Number([string]$text, [string]$name) {
	$v = 0.0
	if ([double]::TryParse((Field $text $name), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$v)) { return $v }
	return $null
}
# How far apart two describe answers stand along the ground, and how high; $null when one of them has no place.
function Get-Between([string]$one, [string]$two) {
	$d = @(foreach ($k in 'x', 'y', 'z') { $a = Read-Number $one $k; $b = Read-Number $two $k; if ($null -eq $a -or $null -eq $b) { return $null }; $a - $b })
	return @{ Flat = [Math]::Sqrt($d[0] * $d[0] + $d[1] * $d[1]); Up = [Math]::Abs($d[2]) }
}
# A field an answer names twice with two values, as "a, b", or ''. Field takes the first, so a check of it would judge by chance.
function Get-Twice([string]$text, [string]$name) {
	$all = @([regex]::Matches($text, "(?:^|\s)$([regex]::Escape($name))=([^\s]+)") | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
	if ($all.Count -gt 1) { return $all -join ', ' }
	return ''
}
# What is asked, of the game it is about.
function Ask-Until($f) {
	$back = $script:onGame
	if ($f.Of) { Use-Game $f.Of }
	try { return Dev $f.Ask } finally { if ($f.Of) { Use-Game $back } }
}
# Why our player can't go on, or ''.
function Get-OurEnd([string]$me) {
	$life = Field $me 'life'
	if ($life -in '1', '2') { return 'our player died' }
	if ($life -in '7', '8') { return 'our player is down' }
	if ($me -like 'error*' -or (Field $me 'found') -ne '1') { return "our player is not there ($me)" }
	return ''
}
function Stop-Fighting {
	foreach ($c in 'walkto stop', 'pathto stop', 'lookat stop', 'pad off') {
		$said = Dev $c
		if ($said -like 'error*') { Write-Host "        $c`: $said" -ForegroundColor Yellow }
	}
}
# Presses the attack and looks at the one struck for as long as the blow lasts: whether their health fell, or they did. Several looks, as
# one with no health left may be deleted a second later. $before: their describe from before the press.
function Test-Blow([string]$ref, [string]$before, [int]$hold, [int]$lasts) {
	$had = Read-Number $before 'health'; $hit = $false
	$clock = [Diagnostics.Stopwatch]::StartNew()
	[void](Dev "pad trigger r 1 $hold")
	while ($clock.ElapsedMilliseconds -lt $lasts) {
		if (-not $hit) {
			$now = Dev "describe $ref"; $has = Read-Number $now 'health'
			$hit = (Field $now 'dead') -eq '1' -or ($null -ne $had -and $null -ne $has -and $has -lt $had)
		}
		Start-Sleep -Milliseconds 100
	}
	return $hit
}
# How many shots of our own player's the game has launched (`shots`, less those of the NPCs run here); $null outside a session, where
# the mod does not look for them.
function Get-OurShots {
	$said = Dev 'shots'
	if ((Field $said 'active') -ne '1') { return $null }
	$n = @(foreach ($k in 'seen', 'npc', 'coalesced', 'dropped') { Read-Number $said $k })
	if ($n.Count -ne 4 -or $n -contains $null) { return $null }
	return $n[0] - $n[1] - $n[2] - $n[3]
}

# The nearest of them that is there and alive, as @{ Ref; Far; Is }, or $null.
function Get-Nearest([string]$me, $refs) {
	$best = $null
	foreach ($ref in $refs) {
		$it = Dev "describe $ref"
		if ((Field $it 'found') -ne '1' -or (Field $it '3d') -ne '1' -or (Field $it 'dead') -eq '1' -or (Field $it 'disabled') -eq '1') { continue }
		$far = Get-Between $me $it
		if ($far -and ($null -eq $best -or $far.Flat + $far.Up -lt $best.Far.Flat + $best.Far.Up)) { $best = @{ Ref = $ref; Far = $far; Is = $it } }
	}
	return $best
}

# Fights until it is so. @{ Ok; Why; Reply }: Why names how it ended.
function Invoke-Fight($f) {
	$reply = Ask-Until $f
	if ($reply -match $f.Until) { return @{ Ok = $false; Why = "it was so before the first blow: $reply"; Reply = $reply } }
	$refs = @($f.Refs | ForEach-Object { ([Convert]::ToUInt32($_, 16)).ToString('X8') })
	$clock = [Diagnostics.Stopwatch]::StartNew(); $seen = 0.0; $near = 0.0; $best = [double]::MaxValue; $target = ''
	$blows = 0; $hits = 0; $moving = ''; $moves = 0; $why = ''
	$log = { param($s) Write-Host ("        {0,5:0.0} s  {1}" -f $clock.Elapsed.TotalSeconds, $s) }
	try {
		while ($true) {
			$now = $clock.Elapsed.TotalSeconds
			$reply = Ask-Until $f
			if ($reply -match $f.Until) {
				if ($hits) { return @{ Ok = $true; Why = "after $blows blows, $hits of them seen to hurt, and $([Math]::Round($now)) s"; Reply = $reply } }
				$why = "it was so with no blow of ours that hurt anybody (of $blows)"; break
			}
			if ($reply -like 'error*') { $why = "it can't be asked: $reply"; break }
			if ($now -ge $f.Most) { $why = "$($f.Most) s are over after $blows blows"; break }
			$me = Dev 'describe 14'
			$why = Get-OurEnd $me; if ($why) { break }
			# the nearest of them that is there and alive
			$who = Get-Nearest $me $refs
			$pick = if ($who) { $who.Ref } else { '' }; $is = if ($who) { $who.Far }; $picked = if ($who) { $who.Is } else { '' }
			if (-not $pick) {
				if ($moving) { Stop-Fighting; $moving = '' }
				if ($now - $seen -ge $FIGHT_GONE) { $why = "nobody of $($refs -join ', ') was there and alive for $FIGHT_GONE s, after $blows blows"; break }
				Start-Sleep -Milliseconds 300; continue
			}
			$seen = $now
			if ($pick -ne $target) { & $log "on $pick, $([Math]::Round($is.Flat)) away, health $(Field $picked 'health'), after $blows blows, $hits seen to hurt"; $target = $pick; $best = [double]::MaxValue; $near = $now; if ($moving) { Stop-Fighting; $moving = '' } }
			if ($is.Flat -le $f.Reach -and $is.Up -le 150) {
				if ($moving) { Stop-Fighting; $moving = '' }
				$near = $now; $best = $is.Flat; $moves = 0
				[void](Dev "lookat $pick aim")
				$blows++
				# a press, and every fifth time held: a power blow
				$hurt = if ($blows % 5) { Test-Blow $pick $picked 130 650 } else { Test-Blow $pick $picked 900 1500 }
				if ($hurt) { $hits++ }
				continue
			}
			# out of reach: straight at them, and by the game's own path when that gets stuck
			if ($is.Flat + $is.Up -lt $best - 30) { $best = $is.Flat + $is.Up; $near = $now }
			elseif ($is.Flat + $is.Up -gt $best + $FIGHT_LEAP) { $best = $is.Flat + $is.Up; $near = $now }
			elseif ($now - $near -ge $FIGHT_FAR) { $why = "$pick could not be reached for $FIGHT_FAR s: $([Math]::Round($is.Flat)) units off, $([Math]::Round($is.Up)) up or down, after $blows blows"; break }
			$walk = if ($moving) { Dev $moving } else { '' }
			if (-not $moving -or $walk -match '^not ' ) {
				[void](Dev 'lookat stop')
				$moving = if ($moves++ % 2) { 'pathto' } else { 'walkto' }
				$said = Dev "$moving $pick 1 $([Math]::Max(60, [Math]::Round($f.Reach * 0.7))) 15"
				if ($said -like 'error*') { & $log "$moving`: $said"; $moving = '' }
			}
			Start-Sleep -Milliseconds 300
		}
	} finally { Stop-Fighting }
	return @{ Ok = $false; Why = $why; Reply = $reply }
}

# Shoots arrows until it is so: each is drawn to the full as the view is on it (3 degrees), then looked for up to 3 s. It must still have
# been not so as the game counted the arrow gone: asked all through the draw, and the count is read between two questions.
# Of several, each arrow is for the nearest that is there and alive; one the view did not come onto (he flew off) costs that draw only.
function Invoke-Shoot($f) {
	$reply = Ask-Until $f
	if ($reply -match $f.Until) { return @{ Ok = $false; Why = "it was so before the first arrow: $reply"; Reply = $reply } }
	$refs = @($f.Refs | ForEach-Object { ([Convert]::ToUInt32($_, 16)).ToString('X8') }); $ref = $refs[0]; $left = 0; $blind = 0; $seen = 0.0; $clock = [Diagnostics.Stopwatch]::StartNew(); $why = ''
	if ($null -eq (Get-OurShots)) { return @{ Ok = $false; Why = 'the game counts arrows in a session only'; Reply = $reply } }
	$over = { $f.Within -and $clock.Elapsed.TotalSeconds -ge $f.Within }
	try {
		for ($n = 1; $n -le $f.Most; $n++) {
			$me = Dev 'describe 14'
			$why = Get-OurEnd $me; if ($why) { break }
			if ($refs.Count -gt 1) {
				$who = Get-Nearest $me $refs
				if (-not $who) {
					if (& $over) { break }
					if ($clock.Elapsed.TotalSeconds - $seen -ge $FIGHT_GONE) { $why = "nobody of $($refs -join ', ') was there and alive for $FIGHT_GONE s, $left arrows had left"; break }
					Start-Sleep -Milliseconds 300; $n--; continue
				}
				$ref = $who.Ref; $seen = $clock.Elapsed.TotalSeconds
			}
			$look = Dev "lookat $ref aim"
			if ($look -like 'error*') { $why = "it can't be looked at: $look"; break }
			$aimed = [Diagnostics.Stopwatch]::StartNew(); $on = $false
			while (-not $on -and $aimed.Elapsed.TotalSeconds -lt 5) {
				$look = Dev 'lookat'
				$off = Read-Number $look 'off'; $up = Read-Number $look 'pitchOff'
				$on = $null -ne $off -and $null -ne $up -and [Math]::Abs($off) -le 3 -and [Math]::Abs($up) -le 3
				if (-not $on) { Start-Sleep -Milliseconds 100 }
			}
			if (-not $on -and $refs.Count -gt 1) { $blind++; if (& $over) { break }; continue }
			if (-not $on) { $why = "the view never came onto it in 5 s: $look"; break }
			if (& $over) { break }
			$had = Get-OurShots; $gone = $false
			[void](Dev 'pad trigger r 1 1400')
			$flies = [Diagnostics.Stopwatch]::StartNew()
			do {
				$reply = Ask-Until $f
				if ($reply -match $f.Until) {
					$at = [Math]::Round($clock.Elapsed.TotalSeconds, 1)
					if ($gone -or $left) { return @{ Ok = $true; Why = "with arrow $(if ($gone) { $n } else { $n - 1 }), $at s after the first was aimed"; Reply = $reply } }
					$why = "it was so before an arrow of ours had left, $at s after the first was aimed"; break
				}
				if (-not $gone) { $now = Get-OurShots; $gone = $null -ne $now -and $null -ne $had -and $now -gt $had }
				Start-Sleep -Milliseconds 80
			} while ($flies.Elapsed.TotalSeconds -lt 4.4 -and -not (& $over))
			if ($why) { break }
			if ($reply -like 'error*') { $why = "it can't be asked: $reply"; break }
			if ($gone) { $left++ }
		}
		if (-not $why) { $why = if (& $over) { "$($f.Within) s are over, $left arrows had left" } else { "$($f.Most) draws, $left arrows that left, changed nothing$(if ($blind) { " (the view did not come onto it $blind times)" })" } }
	} finally { Stop-Fighting }
	return @{ Ok = $false; Why = $why; Reply = $reply }
}
