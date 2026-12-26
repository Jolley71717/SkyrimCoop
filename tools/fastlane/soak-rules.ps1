# How the soak judges what it read (tools/fastlane/soak.ps1 dot-sources it): plain functions on numbers, no game, no clock.
# tools/fastlane/soak-selftest.ps1 tests each. The bounds are here, with where each comes from.

$SOAK_LIMITS = @{
	# One frame, outside the loads the soak itself asks for. A frame this long is a hitch every player notices.
	FrameMs = 1000
	# Of a burst of arrows shot at the ground, the least part that must have stuck, by the game's own list.
	StuckShare = 0.5
	# A load the soak asked for (coc, fast travel, a save) that has not ended by now is a hang.
	LoadSeconds = 90
	# No answer from the game's main thread for this long, outside a load, is a hang (the channel itself gives up at 12 s).
	HangSeconds = 15
	# Everything that must be back at nothing once the friends are gone has this long to get there.
	SettleSeconds = 30
	# Growth from one quiet point to the next, by the middle slope (Get-Slope), after the warm-up.
	# Memory the game uses (its working set). Measured in the plain game, in no session, over 30 trips and loads in 4
	# minutes: 17 MB a minute after the first round. Twice that and a little.
	WorkingMBPerMinute = 40
	# Memory it has asked for (private bytes) grows with every place loaded, in the plain game too, and does not level off:
	# the same measurement went from 3978 to 8641 MB, 150 MB a load, the same in each of three rounds, while what it used
	# stood still. So it is judged by the load, not by the minute, at twice what was measured.
	PrivateMBPerLoad = 300
	# With less than this left of what Windows can give out, the next load may end the game: the run stops and says so.
	FreeCommitMB = 2048
	# The same for the graphics card. The game keeps more of it with every far trip, without the plugin too (measured), and
	# loses its graphics device on a full card, whatever the plugin does.
	FreeCardMB = 1024
	HandlesPerMinute = 30
	ServerMBPerMinute = 2
	SaveKBPerSave = 200
	# The average frame at the last third of the quiet points against the first third.
	FrameCreep = 1.3
	# The same warning (its numbers left out) this many times in one minute of the run is a loop that spams.
	WarningsPerMinute = 30
	# Quiet points a slope is judged on, after the warm-up ones left out: with fewer it is only shown.
	TrendPoints = 5
	WarmUp = 2
}

# The friends of each cycle and the order of the actions, all from the seed: a deck of every action, shuffled and dealt,
# shuffled again when it runs out, so each comes up as often as any other and none waits longer than two decks. The `weather` cards go
# before and after a `session` in turn, one put in if the cycle has none: once our game came back after its friends, one of
# them keeps the clock. A whole soak must see both (Test-WeatherSeen), whatever the deck deals.
function New-SoakPlan([int]$seed, [string[]]$actions, [int]$cycles, [int]$perCycle, [int]$mostFriends) {
	$rng = New-Object Random($seed)
	$deck = New-Object System.Collections.Generic.Queue[string]
	$plan = @(); $skies = 0
	for ($c = 0; $c -lt $cycles; $c++) {
		$dealt = @()
		while ($dealt.Count -lt $perCycle) {
			if ($deck.Count -eq 0) {
				$left = New-Object System.Collections.Generic.List[string] (, $actions)
				while ($left.Count) { $i = $rng.Next($left.Count); $deck.Enqueue($left[$i]); $left.RemoveAt($i) }
			}
			$dealt += $deck.Dequeue()
		}
		if ($actions -contains 'session') {
			$order = New-Object System.Collections.Generic.List[string]
			foreach ($d in $dealt) {
				$back = $order.IndexOf('session')
				if ($d -ne 'weather') { $order.Add($d) }
				elseif (++$skies % 2) { if ($back -ge 0) { $order.Insert($back, $d) } else { $order.Add($d) } }
				else { if ($back -lt 0) { $order.Add('session') }; $order.Add($d) }
			}
			$dealt = $order.ToArray()
		}
		# the first cycle is a full house (every place on the server taken), the others from two friends up
		$friends = if ($c -eq 0) { $mostFriends } else { $rng.Next(2, $mostFriends + 1) }
		$plan += [pscustomobject]@{ Cycle = $c + 1; Friends = $friends; Actions = $dealt }
	}
	return , $plan
}

# The middle of the slopes between every two points (Theil-Sen), in y per x: one odd point (a cell the game cached, a
# collection that came late) does not move it, as it would a least-squares line.
function Get-Slope([double[]]$x, [double[]]$y) {
	$s = New-Object System.Collections.Generic.List[double]
	for ($i = 0; $i -lt $x.Count; $i++) {
		for ($j = $i + 1; $j -lt $x.Count; $j++) { if ($x[$j] -ne $x[$i]) { $s.Add(($y[$j] - $y[$i]) / ($x[$j] - $x[$i])) } }
	}
	if ($s.Count -eq 0) { return 0.0 }
	$s.Sort()
	$m = [int][Math]::Floor($s.Count / 2)
	if ($s.Count % 2) { return $s[$m] }
	return ($s[$m - 1] + $s[$m]) / 2
}

# One series against its bound: what to print and whether it fails. Too few points: shown, not judged.
function Test-Trend([string]$name, [double[]]$x, [double[]]$y, [double]$bound, [string]$unit, [int]$warmUp = $SOAK_LIMITS.WarmUp, [int]$least = $SOAK_LIMITS.TrendPoints) {
	$n = $y.Count - $warmUp
	if ($n -lt $least) { return [pscustomobject]@{ Name = $name; Judged = $false; Ok = $true; Slope = 0.0; Text = "$name`: $($y.Count) quiet points, $($least + $warmUp) are needed to judge a trend" } }
	$xs = $x[$warmUp..($x.Count - 1)]; $ys = $y[$warmUp..($y.Count - 1)]
	$slope = Get-Slope $xs $ys
	$ok = $slope -le $bound
	$text = [string]::Format([Globalization.CultureInfo]::InvariantCulture, '{0}: {1:0.##} to {2:0.##} over {3} quiet points, {4:+0.##;-0.##;0} {5} (at most {6:0.##})', $name, $ys[0], $ys[-1], $n, $slope, $unit, $bound)
	return [pscustomobject]@{ Name = $name; Judged = $true; Ok = $ok; Slope = $slope; Text = $text }
}

# The frame's average at the end against the start: the thirds' middles.
function Test-FrameCreep([double[]]$frames, [double]$most = $SOAK_LIMITS.FrameCreep) {
	if ($frames.Count -lt 6) { return [pscustomobject]@{ Judged = $false; Ok = $true; Text = "frame time: $($frames.Count) quiet points, 6 are needed to judge a creep" } }
	$k = [int][Math]::Floor($frames.Count / 3)
	$a = @($frames[0..($k - 1)] | Sort-Object)[[int][Math]::Floor($k / 2)]
	$b = @($frames[($frames.Count - $k)..($frames.Count - 1)] | Sort-Object)[[int][Math]::Floor($k / 2)]
	$text = [string]::Format([Globalization.CultureInfo]::InvariantCulture, 'frame time: {0:0.0} ms at the start, {1:0.0} ms at the end (at most {2:0.##} times)', $a, $b, $most)
	return [pscustomobject]@{ Judged = $true; Ok = ($b -le $a * $most -or $b - $a -lt 2); Text = $text }
}

# What must be back at a value once the friends are gone: the ones that are not, as "name=have (wanted want)". A counter
# the reply no longer has counts as not back: a renamed field must not turn a check off.
function Get-NotBack($have, $want) {
	$out = @()
	foreach ($k in ($want.Keys | Sort-Object)) {
		$v = "$($have[$k])"
		if ($v -eq '') { $out += "$k is not in the reply" } elseif ($v -ne "$($want[$k])") { $out += "$k=$v (wanted $($want[$k]))" }
	}
	return , $out
}

# Coverage. $tally: action -> @{ Tried; Landed; Missed; Skipped }. An action that was asked for and never seen to happen
# fails the soak; so does one missed any time; a full run (30 minutes) fails too for one that never came up.
function Test-Coverage($tally, [string[]]$actions, [bool]$full) {
	$fails = @(); $words = @()
	foreach ($a in $actions) {
		$t = $tally[$a]
		if (-not $t -or $t.Tried -eq 0) { $words += "$a 0"; if ($full) { $fails += "$a never came up" }; continue }
		$words += "$a $($t.Landed)/$($t.Tried)"
		if ($t.Landed -eq 0) { $fails += "$a was tried $($t.Tried) times and never took effect" }
		elseif ($t.Missed -gt 0) { $fails += "$a did not take effect $($t.Missed) of $($t.Tried) times" }
	}
	return [pscustomobject]@{ Ok = ($fails.Count -eq 0); Line = 'coverage: ' + ($words -join ', '); Fails = $fails }
}

# The weather changes of a release soak that were seen (another sky than the one before; a skipped one is none): at least
# three, some while our game kept the clock and some while a friend did, as the two go different ways. '' when that holds.
function Test-WeatherSeen([int]$ours, [int]$friends) {
	if ($ours + $friends -ge 3 -and $ours -ge 1 -and $friends -ge 1) { return '' }
	return "too few weather changes were seen: $ours while our game kept the clock, $friends while a friend did (3 in all wanted, both ways)"
}

# Lines of the game's log that end a run at once: an error the mod logs ([E] and [C]), and the warnings of its own
# watches (GameThread.cpp, MainThread.cpp) that say the game stopped or a call ran where it must not. A cell that still lists
# an actor the game freed (CellLists.cpp) crashes it later, so that line is red whatever its level. So is one the game's
# collector did not take (EngineDelete.cpp): it is neither freed nor waited for, and the next load would hide it.
$SOAK_RED = '^\[[^\]]*\] \[[^\]]*\] \[[EC]\]|Game thread: (the tick begun .* has not ended|no tick for|the tick failed)|Main thread: .*(ran off the game''s main thread|pieces of work wait)|STALE ENTRY|given to the game''s collector and not listed'
# How many others the game knows in the session, by `standins` (players=N), wherever they are: a copy that is not here may only
# be in another place. A reply that does not say it is never the number wanted.
function Test-OthersIn([string]$standins, [int]$want) { return $standins -match '(^| )players=(\d+)( |$)' -and [int]$Matches[2] -eq $want }

# How many projectiles came on the game's list of what stuck, and how many of them while another was being added, as `shots` says
# it (landed adds=N met=M). -1 for a reply that does not say it: never enough.
function Get-Landed([string]$shots) {
	if ($shots -match '\| landed adds=(\d+) met=(\d+)( |$)') { return [pscustomobject]@{ Adds = [int]$Matches[1]; Met = [int]$Matches[2] } }
	return [pscustomobject]@{ Adds = -1; Met = -1 }
}
# The arrows each friend looses at once: no more in all than the mod flies at a time (64), and a handful at most.
function Get-Volley([int]$friends) { return [Math]::Min(9, [Math]::Floor(64 / [Math]::Max(1, $friends))) }
# Whether a burst's arrows did stick: a part of them (SOAK_LIMITS.StuckShare), as some hit water, wood or a friend and break or bounce.
function Test-Landed($was, $now, [int]$shot) { return $was.Adds -ge 0 -and $now.Adds -ge 0 -and $now.Adds - $was.Adds -ge $shot * $SOAK_LIMITS.StuckShare }

# Whether our player is at home: the same world, and near where the soak began. No place read is not at home.
function Test-AtHome($at, $home0, [double]$within) {
	return [bool]($at -and $home0 -and $at.World -eq $home0.World -and [Math]::Abs($at.X - $home0.X) -lt $within -and [Math]::Abs($at.Y - $home0.Y) -lt $within)
}
# What the memory guard holds for other plugins' own (src/GuardBlame.h), by its `memguard`: they fail no run, so the verdict names
# them each time. While a game is up that is one kind alone, a plugin's own count released once too often after its free
# (othersreleased); the rest it tells only as the game closes.
function Get-GuardOthers([string]$says) {
	if ($says -match '(^| )wanted=off ') { return 'the memory guard was off: nothing of other plugins'' own was looked for' }
	if ($says -notmatch '(^| )others=(\d+) othersof=(\S+)( |$)') { return 'the memory guard did not say how many findings are other plugins'' own' }
	$how = "$($Matches[2]) ($($Matches[3]))"
	if ($says -match ' othersreleased=(\d+)( |$)') { $how += ", of which a count released once too often after the free: $($Matches[1])" }
	return "the memory guard's findings that are other plugins' own, no fault of this run: $how"
}
# What the guard has found that is nobody else's, by its `memguard`: the number, or '' when it is not at work or a count is missing.
function Get-GuardFound([string]$says) {
	if ($says -notmatch '(^| )in=1 seen=1 found=(\d+) ') { return '' }
	$found = $Matches[2]
	if ($says -notmatch ' others=\d+ othersof=\S+ othersreleased=\d+( |$)') { return '' }
	return $found
}
# Its lines of the findings in a game's log, the first few.
function Get-GuardLines([string]$text) { return , @($text -split "`r?`n" | Where-Object { $_ -match '\[E\] Memory guard: ' } | Select-Object -First 12) }
function Get-RedLines([string]$text) { return , @($text -split "`r?`n" | Where-Object { $_ -match $SOAK_RED }) }

# A spawn of our own (an id made as the game ran: a friend's is a copy here, never one of ours to kill) that this game
# killed for a death the session has: a new horse or summon under a dead one's id. Never right, so each is a fault.
$SOAK_REBORN = 'NPCs: (FF[0-9A-F]{6}) is dead in the session .*lives here'
function Get-RebornKills([string]$text) { return , @($text -split "`r?`n" | Where-Object { $_ -match $SOAK_REBORN }) }

# Who keeps the session's clock, by player id, from the server's own log (common/Server.cpp, clockOwner): the player longest
# in the session. That is not the lowest id: a player who left and comes back gets its old id again, and is the last one in.
# Where the server has named the keeper itself, that word holds until the named one leaves. 0: nobody is in.
function Get-ClockKeeper([string]$serverLog) {
	$in = New-Object System.Collections.Generic.List[int]; $named = 0
	foreach ($m in [regex]::Matches($serverLog, '(?m)^server: player (\d+) (?:(joined) from|(left) \(|does not keep the session''s clock \(player (\d+) does\))')) {
		$id = [int]$m.Groups[1].Value
		if ($m.Groups[4].Success) { $named = [int]$m.Groups[4].Value; continue }
		[void]$in.Remove($id)
		if ($m.Groups[2].Success) { $in.Add($id) }
		if ($named -eq $id) { $named = 0 }
	}
	if ($named) { return $named }
	if ($in.Count) { return $in[0] }
	return 0
}

# An NPC on the way into a seat or a bed or out of it, by `describe`'s sit (0 up, 3 seated and 7 asleep are at rest). The game
# answers our player's use of one such as done and does nothing: no line, no talk (TESNPC::Activate, +3C05C0, reads the same
# bits; seen in a game at sit=2, and a second use once they sat opened the talk). What cannot be read is not such a state.
function Test-SeatMoving([string]$sit) { return $sit -match '^[124568]$' }

# People who never answer our player's use, whatever they do, in no session as in one: Embry in the Sleeping Giant Inn, used at
# rest 17 times over eight visits. A talk with one shows nothing, so the first of the others is taken; '' when there is none.
$SOAK_SILENT = '0003550C'
function Select-Talker([string[]]$picks) {
	foreach ($p in $picks) { $id = [regex]::Match($p, '\bref=([0-9A-F]{8})\b').Groups[1].Value; if ($id -and $SOAK_SILENT -notcontains $id) { return $id } }
	return ''
}

# The dev channel's own words for no answer (lib.ps1, Ask-Dev; the game's, when its main thread does not take a command).
$SOAK_NO_ANSWER = 'error: timed out|the dev channel closed|the dev channel did not answer|error: the dev channel, opening'

# Whether a run is a release soak: 30 minutes of everything on a candidate, with one real game (another one's Steam and
# achievements would be asked by nobody) and a server of its own, nothing planted, nothing let off. Only this one is
# played with Steam on, as players have it; every other run of soak.ps1 is with a game that leaves Steam alone.
function Test-ReleaseSoak([string]$candidate, [double]$minutes, $only, [string]$plant, [bool]$countUnfreed, [int]$residents = 0, [string]$server = '') {
	return (-not $residents -and -not $server -and [bool]$candidate -and $minutes -ge 30 -and -not $only -and -not $plant -and -not $countUnfreed)
}

# What in the game's log, or in its `status`, says that the user's friends could see or enter it: hosting of any kind, a lobby
# made, asked for or gone into. '' when neither does. A status that does not say hosting=0 lobby=0 is not known, so it is said.
$SOAK_STEAM_OPEN = 'Session: hosting \(|Session: joining the host .* through Steam|started from a friend''s invite|First test: asked|Steam: (hosting|joining|joined|asking for|going back into|left(?! alone)) |Steam: accepted connection|Steam: our Steam is back .*(hosting|asking|lobby)|Steam: no answer to our lobby'
function Get-SteamOpen([string]$log, $status = $null) {
	foreach ($l in ($log -split "`r?`n")) { if ($l -match $SOAK_STEAM_OPEN) { return "its log says '$l'" } }
	if ($null -ne $status -and "$status" -notmatch '(^| )hosting=0 lobby=0( |$)') { return "its status does not say hosting=0 lobby=0: '$status'" }
	return ''
}

# A line in the shape the red lines and the warnings are looked for in. A log with none was not read, or is written another
# way now: then finding nothing red in it means nothing.
function Test-LogLine([string]$line) { return $line -match '^\[[^\]]*\] \[[^\]]*\] \[[A-Z]\] ' }

# A warning with its numbers and ids left out, to count one kind.
function Get-WarningKind([string]$line) {
	if ($line -notmatch '^\[[^\]]*\] \[[^\]]*\] \[W\] (.*)$') { return '' }
	return ($Matches[1] -replace '\b[0-9A-Fa-f]{8}\b', '#' -replace '-?[0-9]+(\.[0-9]+)?', '#')
}
