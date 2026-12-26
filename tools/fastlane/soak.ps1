# The soak: 30 minutes of what hours of play do over and over, against one real game (docs/RELEASING.md, "The soak";
# docs/FASTLANE.md, "The soak"). Up to seven SkyrimCoopBot friends join, ride, swim, fight, drop, talk, go down, travel,
# leave and come back around the running game while it changes cells, travels, saves and loads; the order comes from a
# seed, so a run that fails can be run again.
#
#   tools\fastlane\soak.ps1 [-Minutes 30] [-Seed N] [-Only ride,save] [-Candidate dist\out\<the rc's manifest>]
#
# Before it: start the game with bDevChannel = true and open the console's `coc RiverwoodBridge` from the main menu, or
# load a save of a character that may change (it is given health and gold, travels, fights and is saved). The game's own
# autosaves are put back at the end as they were. The script never starts the game, and ends it only when it is open to Steam
# friends (below).
#
# Steam and achievements: a release soak (-Candidate, the full 30 minutes, everything in it) is played with Steam on, as players
# have it (bSteam = true, bHost = false). It must host nothing and be in no lobby, which is looked at as it starts, all the while
# and at the end. Every other run wants a game that leaves Steam alone (bSteam = false), and looks for the same. Should a game be
# open to friends, it is closed at once and the run is not judged. In every run achievements are kept from the user, and the game
# is asked again after each load (lib.ps1, Get-AwardsFault): one that does not say so is not judged either.
#
# Each cycle: friends join; some actions from a shuffled deck; the friends leave, each its own way; then everything that
# belongs to them must be gone (the quiet point) and the game's memory, handles and frame time are read there, always at
# the same place with nobody in, so two quiet points can be compared. An action counts only when the game's own state,
# its log or the server says it happened.
#
# It ends at once, with the last actions, the seed and every log kept, on: the game or the server gone, no answer from the
# game's main thread, a red line in its log (soak-rules.ps1), a frame over the limit, something left behind at a quiet
# point. An action that did not take effect is a FAIL too, but the run goes on to see the rest.
#
# -Residents N: that many other real games play along (tools/rig): the server listens for other PCs, the soak waits for
# them to be near, and N players and stand-ins are what "nobody in" means. -Server HOST:PORT joins a server that is up
# (the other PC's own soak).
#
# -Plant does something wrong on purpose, so the checks can be seen to fail in a real game too. deaf: what the friends are
# told (and the few things only our game does) is not done, so every action must be missed; stay: one friend stays past the
# first cycle, riding, with a spawn, a drop and a talk, so the quiet point must name them; server, bot: that process is
# ended; serverend: the server is, after the last cycle; servermem: the server's memory is read as growing. It can never pass as a release soak.
#
# Exit code: 0 PASS, 1 FAIL, 2 could not run, or not judged, no pass: this PC's limit ended it (memory, the graphics card),
# the game's random encounters were not on, or what no test may do to the user was not kept from them (Steam, achievements).
[CmdletBinding()]
param(
	[double]$Minutes = 30,
	[int]$Seed = 0,
	[string[]]$Only = @(),
	[string]$Candidate = '',   # the rc's manifest: with a full PASS on its DLL, soak-verdict.txt is written beside it
	[int]$Residents = 0,
	[string]$Server = '',
	[int]$Port = 0,
	[string]$Mode = 'releasedbg',
	[string]$Out = '',         # where the logs go (a new folder in TEMP)
	[string]$Saves = '',       # the game's Saves folder
	[int]$PerCycle = 6,
	[int]$MostFriends = 7,
	[ValidateSet('', 'deaf', 'stay', 'server', 'serverend', 'bot', 'servermem', 'commit', 'card', 'cardlost')]
	[string]$Plant = '',       # a fault put in on purpose, to see the soak's checks fail: never a real run (below)
	[switch]$CountUnfreed,     # for a build before the fix that frees them: deleted copies still in memory are counted, not a FAIL (never a release soak)
	[switch]$PlanOnly          # prints the seed's plan and ends
)

$ErrorActionPreference = 'Stop'
[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. (Join-Path $PSScriptRoot 'lib.ps1')
. (Join-Path $PSScriptRoot 'soak-rules.ps1')

$ACTIONS = 'rejoin', 'ride', 'swim', 'fight', 'spawn', 'cells', 'travel', 'door', 'down', 'save', 'drops', 'loot', 'talk', 'weather', 'shots', 'burst', 'session', 'crash', 'sit', 'downleave', 'loadleave', 'storm', 'arrows'
$names = $ACTIONS
if ($Only) { $names = @($Only -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }
foreach ($n in $names) { if ($ACTIONS -notcontains $n) { Write-Host "soak: no action '$n' (there are: $($ACTIONS -join ', '))"; exit 2 } }
if ($Seed -eq 0) { $Seed = Get-Random -Minimum 1 -Maximum 1000000 }
$plan = New-SoakPlan $Seed $names 400 $PerCycle ([Math]::Min($MostFriends, 7 - $Residents))
if ($PlanOnly) { foreach ($c in $plan[0..14]) { Write-Host "cycle $($c.Cycle): $($c.Friends) friends: $($c.Actions -join ' ')" }; exit 0 }

$bin = if ($env:SKYRIMCOOP_FASTLANE_BIN) { $env:SKYRIMCOOP_FASTLANE_BIN } else { Join-Path $root "build\windows\x64\$Mode" }
$serverExe = Join-Path $bin 'SkyrimCoopServer.exe'
$botExe = Join-Path $bin 'SkyrimCoopBot.exe'
foreach ($exe in $serverExe, $botExe) { if (-not (Test-Path $exe)) { Write-Host "soak: $exe not found (build SkyrimCoopServer and SkyrimCoopBot first)"; exit 2 } }
if ($Port -eq 7780) { Write-Host 'soak: port 7780 is for real sessions; pick another'; exit 2 }
if ($Port -eq 0) {
	$probe = New-Object Net.Sockets.UdpClient (New-Object Net.IPEndPoint ([Net.IPAddress]::Loopback, 0))
	$Port = $probe.Client.LocalEndPoint.Port; $probe.Close()
}
if (-not $Saves) { $Saves = if ($env:SKYRIMCOOP_SAVES) { $env:SKYRIMCOOP_SAVES } else { Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition\Saves' } }
$logDir = if ($Out) { $Out } else { Join-Path ([IO.Path]::GetTempPath()) ("skyrimcoop-soak-{0}-{1}" -f $Seed, (Get-Date -Format 'yyyyMMdd-HHmmss')) }
[void](New-Item -ItemType Directory -Force $logDir)
$logDir = (Resolve-Path $logDir).Path
$actionLog = Join-Path $logDir 'actions.log'
$sampleLog = Join-Path $logDir 'samples.csv'
$serverLog = Join-Path $logDir 'server.log'
Set-Content $sampleLog 'second,quiet,friends,privateMB,workingMB,handles,threads,frameMs,worstMs,serverMB,standins,leaving' -Encoding ascii

$clock = [Diagnostics.Stopwatch]::StartNew()
# Every line goes to actions.log; one that begins with two spaces is a detail, only there.
function Note([string]$line, [string]$color = 'Gray') {
	$at = '{0:00}:{1:00}.{2:0}' -f [Math]::Floor($clock.Elapsed.TotalMinutes), $clock.Elapsed.Seconds, [Math]::Floor($clock.Elapsed.Milliseconds / 100)
	Add-Content $actionLog "$at $line" -Encoding utf8
	if (-not $line.StartsWith('  ')) { Write-Host "$at $line" -ForegroundColor $color }
}
$faults = New-Object System.Collections.Generic.List[string]
function Fault([string]$what) { $faults.Add($what); Note "FAIL  $what" 'Red' }
# Ends the run: the catch at the bottom reports it.
function Stop-Soak([string]$what) {
	if (Test-CardLost) { Stop-Limit "$what`: the game lost its graphics device, with $($card.Least) MB of the graphics card free at the least ($($SOAK_LIMITS.FreeCardMB) wanted): games lose it on a full card, whatever the mod does" }
	Fault $what; throw 'soak: stopped'
}
# What is not the mod's fault, this PC's own limit most often: the run ends and is not judged (exit 2). Faults seen before
# it stay faults.
$limit = ''; $limitIs = ''
function Stop-Limit([string]$what, [string]$is = "this PC's limit") { $script:limit = $what; $script:limitIs = $is; Note "NOT JUDGED  $what"; throw 'soak: stopped' }
# What no test may do to the user (lib.ps1): the game open to their Steam friends, or an achievement.
$release = Test-ReleaseSoak $Candidate $Minutes $Only $Plant $CountUnfreed $Residents $Server
$steam = @{ On = $release; Looks = 0; Ended = $false }; $awards = @{ Read = 0; Last = 'not asked' }
# Closes a game that is open to friends, at once: no goodbye, nothing more is asked of it.
function Close-Open([string]$why) {
	try { $game.Kill(); [void]$game.WaitForExit(15000) } catch {}
	$closed = $game.HasExited
	$script:limit = "the game was open to the user's Steam friends during $current$(if ($closed) { ', and was closed at once' } else { ', AND COULD NOT BE CLOSED: close it by hand' }): $why"
	$script:limitIs = 'the game was open to Steam friends'
	Note "NOT JUDGED  $limit" 'Red'
}
function Test-Open([string]$log, $status) {
	$why = Get-SteamOpen $log $status; $steam.Looks++
	if ($why) { Close-Open $why; throw 'soak: stopped' }
}
# A game that is gone or hangs is the mod's fault, not an answer about achievements: `status` judges that (Ask), and one more
# time when the question itself got no answer.
function Test-Awards {
	[void](Look 'status')
	$no = Get-AwardsFault $false | Select-Object -Last 1
	if ($no -match $SOAK_NO_ANSWER) { [void](Look 'status'); $no = Get-AwardsFault $false | Select-Object -Last 1 }
	if ($no) { Stop-Limit $no 'achievements were not kept from the user' }
	$awards.Read++; $awards.Last = 'kept'
}
# Why a release soak may not begin with this game, or '': Steam is on, nothing is hosted, no lobby, and achievements are kept off.
# The one exception to Get-GuardFault, which every other run asks instead.
function Get-ReleaseFault {
	$gameLog = Dev 'log path'
	if ($gameLog -like 'error*') { return "the game's log cannot be found ($gameLog)" }
	$status = Dev 'status'; $till = (Get-Date).AddSeconds(15)
	do { [void](Dev 'log flush'); $text = Read-Text $gameLog; if ($text -match 'Steam: ready \(') { break }; Start-Sleep -Milliseconds 500 } while ((Get-Date) -lt $till)
	$current = 'the first look'; $till = (Get-Date).AddSeconds(15)
	while ($status -like 'error*' -and (Get-Date) -lt $till) { Start-Sleep -Milliseconds 500; $status = Dev 'status' }
	if ($status -like 'error*') { return "the game does not say its status, so whether it is open to the user's Steam friends is not known: $status" }
	$open = Get-SteamOpen $text $status; $steam.Looks++
	if ($open) { Close-Open $open; return $limit }
	if ($text -notmatch 'Steam: ready \(') { return "a release soak is played with Steam on, and the game's log does not say 'Steam: ready'" }
	$fault = Get-AwardsFault $false | Select-Object -Last 1
	if (-not $fault) { $script:guarded = @{ Token = $script:dev.Token; Untouched = $false } }  # another game that answers later is not this one: it is refused
	return $fault
}
$card = @{ First = -1; Last = -1; Least = -1 }  # the graphics card's free memory, MB; -1: not read
function Test-CardLost {
	return ($card.Least -ge 0 -and $card.Least -lt $SOAK_LIMITS.FreeCardMB -and $gameLog -and ($gameText.ToString() + (Read-Text $gameLog $gameLogAt)) -match "the renderer's device: removed")
}

# ---- the game --------------------------------------------------------------------------------------------------------------------------
$game = $null; $gameLog = ''; $gameLogAt = 0L; $gameText = New-Object Text.StringBuilder
$loading = $false; $doing = $false; $lastTicks = -1L; $lastAt = 0.0; $nextSample = 0.0
$frames = @{ Ms = 0.0; Ticks = 0L; Worst = 0.0 }
$worst = @{ Ms = 0.0; At = '' }
$looked = @{ LogLines = 0; Frames = 0L }; $lookedAt = @{ LogLines = 0; Frames = 0L }  # what the checks had to go on
$current = 'the start'; $why = ''; $left = @(); $wolves = @()
$warnings = @{}; $serverChild = $null; $serverUp = $false
$friends = New-Object System.Collections.Generic.List[object]
$quiet = New-Object System.Collections.Generic.List[object]
$unfreed = @{ Last = 0; Most = 0; Freed = 0; Quiet = @() }  # deleted stand-ins the game has not freed yet
$saved = New-Object System.Collections.Generic.List[object]

function Test-Game { if ($game.HasExited) { Stop-Soak "the game ended by itself (exit code $($game.ExitCode)) during $current`: a crash" } }
# One command. The dev channel answers from the game's main thread, or says after 12 s that it did not.
function Ask([string]$command, [bool]$tell = $true) {
	$t0 = $clock.Elapsed.TotalMilliseconds
	$reply = Dev $command
	if ($guardLost) { Stop-Limit $guardLost 'another game answered' }
	$took = $clock.Elapsed.TotalMilliseconds - $t0
	# The game answers at its next tick, so an answer that took long is a long frame, whatever was asked: most of the run's
	# questions are not `status`, and a stall under one of them would go unseen by Read-Frame.
	if (-not $loading -and $reply -notlike 'error: timed out waiting*' -and $reply -notlike '*the dev channel closed*' -and $reply -notlike '*the dev channel did not answer*' -and $reply -notlike 'error: the dev channel, opening*') {
		if ($took -gt $frames.Worst) { $frames.Worst = $took }
		if ($took -gt $worst.Ms) { $worst.Ms = $took; $worst.At = "$current ($command)" }
		if ($took -gt $SOAK_LIMITS.FrameMs) { Stop-Soak "a frame of $([int]$took) ms (at most $($SOAK_LIMITS.FrameMs)) during $current ($command)" }
	}
	if ($reply -like 'error: timed out waiting*') {
		$from = $clock.Elapsed.TotalSeconds - 12
		$most = if ($loading) { $SOAK_LIMITS.LoadSeconds } else { $SOAK_LIMITS.HangSeconds }
		while ($reply -like 'error: timed out waiting*') {
			Test-Game
			if ($clock.Elapsed.TotalSeconds - $from -ge $most) { Stop-Soak "the game hangs: its main thread has not answered for $([int]($clock.Elapsed.TotalSeconds - $from)) s during $current ($command)" }
			$reply = Dev 'status'
		}
		$reply = Dev $command
	}
	if ($reply -like '*the dev channel closed*' -or $reply -like '*the dev channel did not answer*' -or $reply -like 'error: the dev channel, opening*') {
		Start-Sleep -Milliseconds 1500
		Test-Game
		Stop-Soak "the game no longer answers during $current`: $reply"
	}
	if ($tell -and $reply -like 'error*') { Fault "the game refused a command during $current`: $command`: $reply" }
	if ($tell) { Note "  > $command"; Note "    $(if ($reply.Length -gt 600) { $reply.Substring(0, 600) + '...' } else { $reply })" }
	return $reply
}
function Look([string]$command) { return (Ask $command $false) }
# A command that is itself what an action checks, left out when that is planted.
function Ask-Deed([string]$command) { if ($Plant -eq 'deaf') { Note "  not done (planted): $command"; return '' }; return (Ask $command) }
# `status` carries the game's tick count: two answers a tick or two apart with much wall time between them are one long
# frame; many ticks between them is this script having been busy, not the game.
function Read-Frame {
	$status = Look 'status'
	if ($status -like 'error*') { Stop-Soak "the game did not say its status during $current`: $status" }
	Test-Open '' $status
	$ticks = Field $status 'ticks'
	$now = $clock.Elapsed.TotalMilliseconds
	if ($ticks -eq '') { Stop-Soak 'status no longer says ticks=' }
	$t = [long]$ticks
	if ($lastTicks -ge 0 -and $t -ge $lastTicks -and -not $loading) {
		$dt = $now - $lastAt; $n = $t - $lastTicks
		$frames.Ms += $dt; $frames.Ticks += $n; $looked.Frames += $n
		if ($n -le 2) {
			if ($dt -gt $frames.Worst) { $frames.Worst = $dt }
			if ($dt -gt $worst.Ms) { $worst.Ms = $dt; $worst.At = $current }
			if ($dt -gt $SOAK_LIMITS.FrameMs) { Stop-Soak "a frame of $([int]$dt) ms (at most $($SOAK_LIMITS.FrameMs)) during $current" }
		}
	}
	$script:lastTicks = $t; $script:lastAt = $now
}
# After a load or a wait of our own: the next answer starts the frame clock again.
function Reset-Frame { $script:lastTicks = -1L }

# What the game's log has gained: kept, read for red lines, its warnings counted by kind.
function Read-GameLog {
	[void](Look 'log flush')
	$text = Read-Text $gameLog $gameLogAt
	$end = $text.LastIndexOf("`n")
	if ($end -lt 0) { return }
	$text = $text.Substring(0, $end + 1)
	$script:gameLogAt += [Text.Encoding]::UTF8.GetByteCount($text)
	[void]$gameText.Append($text)
	Test-Open $text $null
	if ($text -match 'Load: (done|failed)') { Test-Awards }
	foreach ($line in ($text -split "`r?`n")) {
		if (Test-LogLine $line) { $looked.LogLines++ }  # only a line in the shape the red lines are looked for in counts
		$kind = Get-WarningKind $line
		if ($kind) { $warnings[$kind] = 1 + [int]$warnings[$kind] }
	}
	foreach ($l in (Get-RebornKills $text)) { Fault "a new NPC of our own was killed for the death of the one whose id it got, during $current`: $l" }
	$red = Get-RedLines $text
	if ($red.Count) { Stop-Soak "a red line in the game's log during $current`: $($red[0])" }
}
function Get-Books {
	$m = [regex]::Matches((Read-Text $serverLog), 'server: books ([^\r\n]+)')
	if ($m.Count) { return $m[$m.Count - 1].Groups[1].Value }
	return ''
}
$samples = New-Object System.Collections.ArrayList  # the first and the last
function Take-Sample([bool]$isQuiet = $false) {
	Test-Game
	if ($serverUp -and $serverChild.Process.HasExited) { Stop-Soak "the server ended (exit code $($serverChild.Process.ExitCode)) during $current" }
	foreach ($f in $friends) { if (-not $f.Ending -and $f.Child.Process.HasExited) { Stop-Soak "a friend's bot ended by itself (exit code $($f.Child.Process.ExitCode), $($f.Log))" } }
	Read-GameLog
	$game.Refresh()
	$copies = Look 'standins'
	$s = [pscustomobject]@{
		Second = $clock.Elapsed.TotalSeconds; PrivateMB = $game.PrivateMemorySize64 / 1MB; WorkingMB = $game.WorkingSet64 / 1MB; Loads = $loads; Handles = [double]$game.HandleCount
		FrameMs = $(if ($frames.Ticks) { $frames.Ms / $frames.Ticks } else { 0.0 }); WorstMs = $frames.Worst; ServerMB = 0.0; Books = ''
	}
	if ($samples.Count -lt 2) { [void]$samples.Add($s) } else { $samples[1] = $s }
	if ($serverUp -and $Plant -ne 'server') { $serverChild.Process.Refresh(); $s.ServerMB = $serverChild.Process.PrivateMemorySize64 / 1MB; $s.Books = Get-Books }
	$waiting = (Get-Leaving $copies).Deleted
	if ($waiting -lt $unfreed.Last) { $unfreed.Freed += $unfreed.Last - $waiting }
	$unfreed.Last = $waiting; $unfreed.Most = [Math]::Max($unfreed.Most, $waiting)
	Add-Content $sampleLog ('{0:0},{1},{2},{3:0.0},{4:0.0},{5},{6},{7:0.00},{8:0.0},{9:0.00},{10},{11}' -f $s.Second, [int]$isQuiet, $friends.Count, $s.PrivateMB, $s.WorkingMB, $s.Handles, $game.Threads.Count, $s.FrameMs, $s.WorstMs, $s.ServerMB, (Field $copies 'standins'), (Field $copies 'leaving')) -Encoding ascii
	$frames.Ms = 0.0; $frames.Ticks = 0L; $frames.Worst = 0.0
	$free = Get-FreeCard
	if ($free -ge 0) {
		$card.Last = $free
		if ($card.First -lt 0) { $card.First = $free }
		if ($card.Least -lt 0 -or $free -lt $card.Least) { $card.Least = $free }
	}
	Reset-Frame
	return $s
}

# What Windows can still give out to programs, in MB (memory and page file together).
function Get-FreeCommit { return (Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory / 1KB }

# The graphics card's free memory in MB; -1 when it cannot be read (no nvidia-smi).
function Get-FreeCard {
	if ($Plant -eq 'card' -or ($Plant -eq 'cardlost' -and -not $isQuiet)) { return 500 }  # $isQuiet: Take-Sample's
	if (-not (Get-Command nvidia-smi -ErrorAction SilentlyContinue)) { return -1 }
	try { $free = [string](& nvidia-smi --query-gpu=memory.free --format=csv,noheader,nounits | Select-Object -First 1) } catch { return -1 }
	if ($free -match '^\s*(\d+)\s*$') { return [int]$Matches[1] }
	return -1
}

# Time goes by with the game watched: its frames all the while, a sample every 5 s. With a condition, until it holds
# (true) or the seconds are over (false).
function Pump([double]$seconds, [scriptblock]$until = $null) {
	if ($Plant -eq 'deaf' -and $doing -and $until -and -not $loading) { $seconds = [Math]::Min($seconds, 8) }  # it will not come
	$end = $clock.Elapsed.TotalSeconds + $seconds
	$nextLook = 0.0
	while ($true) {
		if ($until -and $clock.Elapsed.TotalSeconds -ge $nextLook) {
			$holds = @(& $until)
			if ($holds.Count -and $holds[-1]) { Reset-Frame; return $true }
			Reset-Frame; $nextLook = $clock.Elapsed.TotalSeconds + 0.4
		}
		if ($clock.Elapsed.TotalSeconds -ge $end) { return $false }
		Read-Frame
		if ($clock.Elapsed.TotalSeconds -ge $nextSample) { [void](Take-Sample); $script:nextSample = $clock.Elapsed.TotalSeconds + 5 }
	}
}
# The game's log since a mark, for a line it writes when something happened.
function Get-Mark { Read-GameLog; return $gameText.Length }
function Test-LogSince([int]$mark, [string]$re) { Read-GameLog; return [regex]::IsMatch($gameText.ToString($mark, $gameText.Length - $mark), $re) }

function Get-Where {
	$w = Look 'where'
	if ($w -notmatch 'pos=\(([-0-9.]+),([-0-9.]+),([-0-9.]+)\)') { return $null }
	$x = [double]$Matches[1]; $y = [double]$Matches[2]; $z = [double]$Matches[3]
	$world = Field $w 'world'
	if ($world -match '^0*$') { return [pscustomobject]@{ Cell = (Field $w 'cell'); World = '0'; X = $x; Y = $y; Z = $z } }
	return [pscustomobject]@{ Cell = '0'; World = $world; X = $x; Y = $y; Z = $z }
}
# The game's random encounters (thieves, dragons, travellers) are part of real play, and the lanes and the rig switch them
# off, which a save keeps: on at the start and after each load (a save may bring its own), and read back. `encounters`:
# src/game/Encounters.h.
$encounters = @{ Read = 0; Last = '' }
function Set-Encounters {
	[void](Ask 'console set WEEnabled to 1' $false); [void](Ask 'console set WIEventsEnabled to 1' $false)
	$now = Look 'encounters'
	$encounters.Last = $now
	if ((Field $now 'switch') -ne '1' -or (Field $now 'eventSwitch') -ne '1') { Stop-Limit "the game's random encounters are not on ($now): switch=1 and eventSwitch=1 are wanted" "the game's random encounters were not on" }
	$encounters.Read++
}
# A load of ours: the command, then until the player is somewhere that fits. No frame limit while it lasts, but an end.
$loads = 0
function Invoke-Load([string]$command, [scriptblock]$there) {
	$script:loading = $true
	$script:loads++
	$reply = Ask $command
	if ($reply -like 'error*') { $script:loading = $false; return $false }
	Start-Sleep -Milliseconds 700
	if (-not (Pump $SOAK_LIMITS.LoadSeconds $there)) { Stop-Soak "a load that did not end in $($SOAK_LIMITS.LoadSeconds) s: $command" }
	[void](Pump 2.5)  # the first frames in a new place belong to its loading
	Set-Encounters
	Test-Awards
	$script:loading = $false
	Reset-Frame
	return $true
}
function Test-Near($at, [double]$x, [double]$y, [double]$within) { return ($at -and [Math]::Abs($at.X - $x) -lt $within -and [Math]::Abs($at.Y - $y) -lt $within) }
function Go-Home {
	$at = Get-Where
	if ($at -and $at.World -eq $home0.World -and (Test-Near $at $home0.X $home0.Y 600)) { return }
	[void](Invoke-Load 'console coc RiverwoodBridge' { $w = Get-Where; $w -and $w.World -eq $home0.World -and (Test-Near $w $home0.X $home0.Y 3000) })
}
function Enter-Inn { return (Invoke-Load 'console coc RiverwoodSleepingGiantInn' { $w = Get-Where; $w -and $w.World -eq '0' -and $w.Cell -notmatch '^0*$' }) }

# ---- the friends -----------------------------------------------------------------------------------------------------------------------
$botsMade = 0
function New-Friend {
	$script:botsMade++
	$name = "friend$botsMade"
	$log = Join-Path $logDir "bot-$name.log"
	$at = Get-Where
	$dx = (($botsMade * 97) % 5 - 2) * 90; $dy = 260 + (($botsMade * 53) % 4) * 80
	$arguments = "--server $serverAddress --name $name --content-hash $hash --live 1 --seconds 100000 --cell $($at.Cell) --worldspace $($at.World) --x $($at.X + $dx) --y $($at.Y + $dy) --z $($at.Z)"
	$f = [pscustomobject]@{ Name = $name; Child = [FastLaneChild]::Start($botExe, $arguments, $log); Log = $log; Dx = $dx; Dy = $dy; Ending = $false }
	$friends.Add($f)
	Tell $f 'stand'
	return $f
}
function Tell($f, [string]$line) {
	if ($Plant -eq 'deaf' -and $line -notmatch '^(stand|quit)$') { Note "  $($f.Name) is not told (planted): $line"; return }
	Note "  $($f.Name) < $line"
	if (-not $f.Child.Say($line)) { Stop-Soak "a friend's bot no longer listens ($($f.Log))" }
}
function Count-In($f, [string]$re) { return ([regex]::Matches((Read-Text $f.Log), $re)).Count }
function Get-Id($f) {
	$m = [regex]::Matches((Read-Text $f.Log), 'welcomed as player ([0-9]+)')
	if ($m.Count) { return $m[$m.Count - 1].Groups[1].Value }
	return ''
}
function Get-Copy($f) { $id = Get-Id $f; if (-not $id) { return '' }; return (Look "describe standin $id") }
# Gone is what the game says (found=0), never an answer that could not be read.
function Test-Gone([string]$id) { return ($id -and (Field (Look "describe standin $id") 'found') -eq '0') }
function Test-Here($f) { $c = Get-Copy $f; return ((Field $c 'found') -eq '1' -and (Field $c '3d') -eq '1') }
function Test-AllHere { foreach ($f in $friends) { if (-not (Test-Here $f)) { return $false } }; return $true }
# A friend beside the player again, walking back and forth over the land (or standing).
function Set-Beside($f, [bool]$walk = $true) {
	$at = Get-Where
	if ($at.World -eq '0') { Tell $f "place $($at.Cell) 0 $($at.X + $f.Dx / 4) $($at.Y + $f.Dy / 6) $($at.Z)"; return }
	$points = @()
	$path = Field (Look "ground $($f.Dx),$($f.Dy) $(-$f.Dx),$($f.Dy + 300)") 'path'
	if ($path) { $points = @(($path -split ';' | Where-Object { $_ }) -replace ',', ' ') }
	$first = if ($points.Count) { $points[0] } else { "$($at.X + $f.Dx) $($at.Y + $f.Dy) $($at.Z)" }
	Tell $f "place 0 $($at.World) $first"
	if ($walk -and $points.Count -gt 1) { Tell $f 'speed 150'; Tell $f "loop $($points -join ' ')" }
}
function Seen([string]$what, [bool]$ok) { Note "  $(if ($ok) { 'seen' } else { 'NOT SEEN' }): $what"; if (-not $ok) { $script:why = $what }; return $ok }
# A check of something the next release fixes: looked at and said, never judged. The summary names each with its count, so
# none is forgotten; when its fix is in, `Later` becomes `Seen` again.
$later = [ordered]@{}
function Later([string]$what, [bool]$ok) {
	if (-not $later.Contains($what)) { $later[$what] = @{ Seen = 0; Not = 0 } }
	if ($ok) { $later[$what].Seen++ } else { $later[$what].Not++ }
	Note "  $(if ($ok) { 'seen' } else { 'not seen' }), not judged: $what"
}
# Out by a goodbye and in again: the copy goes, and one comes once it is welcomed again.
function Invoke-Rejoin($f, [string]$in) {
	$old = Get-Id $f
	$welcomes = Count-In $f 'welcomed as player'
	Tell $f 'leave'
	$ok = Seen "$in`: the leaver's copy goes" (Pump 15 { Test-Gone $old })
	Tell $f 'rejoin'
	return ((Seen "$in`: a copy comes for the one back" (Pump 25 { (Count-In $f 'welcomed as player') -gt $welcomes -and (Test-Here $f) })) -and $ok)
}

# ---- the actions -----------------------------------------------------------------------------------------------------------------------
# Each gives 'landed', 'missed' (it was done and the game did not show it) or 'skipped' (nothing here to do it with).
function Outcome([bool]$ok) { if ($ok) { return 'landed' }; return 'missed' }
function Number([string]$text, [string]$name) { $v = Field $text $name; if ($v -match '^-?[0-9.]+$') { return [double]$v }; return -1.0 }
function Parts([string]$text) { return @($text -split ' \| ') }
function Part([string]$text, [string]$first) { foreach ($p in (Parts $text)) { if ($p.StartsWith($first)) { return $p } }; return '' }
function Get-Npcs {
	foreach ($part in (Parts (Look 'npcs list'))) {
		if ($part -match '^([0-9A-F]{8})(?: spawner=(\d+))? local=([0-9A-F]{8}) owner=(\d+) role=(\w+) kind=(\S+) at=(\S+) dead=(\d) child=(\d) weapon=\d combat=(\d)') {
			[pscustomobject]@{ Id = $Matches[1]; Spawner = $Matches[2]; Local = $Matches[3]; Role = $Matches[5]; Kind = $Matches[6]; Dead = $Matches[8]; Combat = $Matches[10] }
		}
	}
}
# A horse our game makes for the ride (console, set-up), shared as our player's own: the nearest placed one may be a
# carriage's, which the engine lets nobody mount (seen in the game: our own player's activation did nothing either).
function Get-Horse {
	$base = Field (Ask 'ride base') 'base'
	if ($base -notmatch '^[0-9A-F]{8}$') { return '' }
	$had = @(Get-Npcs | ForEach-Object { $_.Local })
	[void](Ask "console player.placeatme $base 1")
	$script:madeHorse = $null
	if (-not (Pump 12 { $script:madeHorse = @(Get-Npcs | Where-Object { $_.Kind -eq 'horse' -and $_.Role -eq 'run' -and $_.Spawner -and $had -notcontains $_.Local })[0]; $madeHorse })) { return '' }
	$local = $madeHorse.Local
	Forget-Thing $local  # often the id of a stand-in freed a moment ago
	if (Pump 10 { (Field (Look "describe $local") '3d') -eq '1' }) { return $local }
	Note "  the horse $local never stood here drawn: $(Look "describe $local")"
	[void](Ask "console $local.disable"); [void](Ask "console $local.markfordelete")
	return ''
}
# It goes, once nobody is on it (a horse deleted under its rider is a crash).
function Remove-Horse([string]$horse) {
	if (-not (Pump 10 { (Field (Look "describe $horse") 'rider') -eq 'none' })) { return (Seen "the horse $horse has no rider, so it can go" $false) }
	[void](Ask "console $horse.disable"); [void](Ask "console $horse.markfordelete")
	return (Seen 'the horse is gone' (Pump 15 { @(Get-Npcs | Where-Object { $_.Local -eq $horse }).Count -eq 0 }))
}
# A rider mounts from beside its horse, standing.
function Set-AtHorse($f, [string]$horse) {
	[void](Pump 3)  # it was just brought: the engine sets it down beside the player
	if ((Look "describe $horse") -notmatch ' pos=\(([-0-9.]+),([-0-9.]+),([-0-9.]+)\)') { return }
	Tell $f 'stand'
	Tell $f "at $([double]$Matches[1] + 80) $($Matches[2]) $($Matches[3])"
	[void](Pump 1.5)
}

$DO = @{}
$DO.rejoin = { param($f, $rng)
	Outcome (Invoke-Rejoin $f 'walking')
}
$DO.ride = { param($f, $rng)
	$horse = Get-Horse
	if (-not $horse) { return 'skipped' }
	$ride = "mount $($madeHorse.Id) $($madeHorse.Spawner)"
	Set-AtHorse $f $horse
	Tell $f $ride
	if (-not (Seen 'the friend is in the saddle' (Pump 20 { (Field (Get-Copy $f) 'mounted') -eq '1' }))) { Tell $f 'dismount'; $was = $why; [void](Remove-Horse $horse); $script:why = $was; return 'missed' }
	$on = Seen 'the horse has its rider on it' (Pump 10 { (Field (Look "describe $horse") 'rider') -like 'standin:*' })
	Confirm-Counted 'riders wanted', 'server rides'
	[void](Pump 3)
	$ok = (Invoke-Rejoin $f 'in the saddle') -and $on
	$ok = (Seen 'the horse has no rider left on it' (Pump 10 { (Field (Look "describe $horse") 'rider') -eq 'none' })) -and $ok
	Set-AtHorse $f $horse
	Tell $f $ride
	$ok = (Seen 'in the saddle again' (Pump 20 { (Field (Get-Copy $f) 'mounted') -eq '1' })) -and $ok
	Tell $f 'dismount'
	$ok = (Seen 'off the horse' (Pump 20 { (Field (Get-Copy $f) 'mounted') -eq '0' })) -and $ok
	$ok = (Remove-Horse $horse) -and $ok
	Outcome $ok
}
$DO.swim = { param($f, $rng)
	if ((Ask 'swim find 4096') -notmatch 'spot=\(([-0-9]+),([-0-9]+)\)') { return 'skipped' }
	$x = [int]$Matches[1]; $y = [int]$Matches[2]
	Tell $f "at $x $y $((Get-Where).Z)"
	$ok = Pump 10 { (Field (Get-Copy $f) 'waterZ') -match '^-?[0-9]+$' }
	$z = Field (Get-Copy $f) 'waterZ'
	if (-not $ok) { Set-Beside $f; return 'skipped' }
	Tell $f 'depth 100'; Tell $f 'swim on'; Tell $f "loop $($x - 150) $y $z $($x + 150) $y $z"
	$ok = Seen 'the friend swims' (Pump 15 { (Field (Get-Copy $f) 'swimming') -eq '1' })
	$ok = (Invoke-Rejoin $f 'swimming') -and $ok
	$ok = (Seen 'swimming again' (Pump 15 { (Field (Get-Copy $f) 'swimming') -eq '1' })) -and $ok
	Tell $f 'swim off'; Tell $f 'depth 0'; Set-Beside $f
	$ok = (Seen 'on land again' (Pump 15 { (Field (Get-Copy $f) 'swimming') -eq '0' })) -and $ok
	Outcome $ok
}
$DO.fight = { param($f, $rng)
	$had = @(Get-Npcs | ForEach-Object { $_.Local })
	[void](Ask 'console player.placeatme 00023ABE 2')  # wolves
	$ok = Seen 'two wolves are here, run by this game' (Pump 10 { $script:wolves = @(Get-Npcs | Where-Object { $_.Local -like 'FF*' -and $_.Role -eq 'run' -and $had -notcontains $_.Local }); $script:wolves.Count -ge 2 })
	$ids = @($wolves | ForEach-Object { $_.Local })
	Set-Beside $f $false
	Tell $f 'draw on'; Tell $f 'swing'
	$ok = (Seen 'they fight' (Pump 15 { @(Get-Npcs | Where-Object { $ids -contains $_.Local -and $_.Combat -eq '1' }).Count -gt 0 })) -and $ok
	Tell $f 'swing'; [void](Pump 2); Tell $f 'swing'
	$ok = (Invoke-Rejoin $f 'in a fight') -and $ok
	foreach ($w in $ids) { [void](Ask "console $w.kill") }
	$ok = (Seen 'both are dead' (Pump 10 { @(Get-Npcs | Where-Object { $ids -contains $_.Local -and $_.Dead -eq '1' }).Count -eq 2 })) -and $ok
	[void](Pump 2)
	foreach ($w in $ids) { [void](Ask "console $w.disable"); [void](Ask "console $w.markfordelete") }
	$ok = (Seen 'their bodies are gone' (Pump 15 { @(Get-Npcs | Where-Object { $ids -contains $_.Local }).Count -eq 0 })) -and $ok
	Tell $f 'draw off'; [void](Ask 'console player.restoreav health 100000')
	Set-Beside $f
	Outcome $ok
}
$DO.spawn = { param($f, $rng)
	$n = $rng.Next(1, 4); $id = Get-Id $f
	Tell $f 'stand'
	for ($i = 0; $i -lt $n; $i++) { Tell $f 'spawn 00068D6E' }  # a plain horse, as tools/rig's made step
	$ok = Seen "$n of the friend's spawns have copies here" (Pump 20 { @(Get-Npcs | Where-Object { $_.Spawner -eq $id -and $_.Role -eq 'copy' -and $_.Local -like 'FF*' }).Count -eq $n })
	Confirm-Counted 'npc copies'
	if ($rng.Next(2)) { Tell $f 'despawn' } else { $ok = (Invoke-Rejoin $f 'its spawns out') -and $ok }
	$ok = (Seen 'their copies are gone' (Pump 15 { @(Get-Npcs | Where-Object { $_.Spawner -eq $id }).Count -eq 0 })) -and $ok
	Set-Beside $f
	Outcome $ok
}
$DO.cells = { param($f, $rng)
	if (-not (Enter-Inn)) { return 'missed' }
	$along = @($friends | Where-Object { $_ -eq $f -or $rng.Next(2) })
	$stay = @($friends | Where-Object { $along -notcontains $_ })
	foreach ($a in $along) { Set-Beside $a $false }
	$ok = Seen "the $($along.Count) who came along are in the inn" (Pump 25 { foreach ($a in $along) { if (-not (Test-Here $a)) { return $false } }; $true })
	if ($stay.Count) { $ok = (Seen "none of the $($stay.Count) who stayed is in it" (Pump 10 { foreach ($a in $stay) { if (-not (Test-Gone (Get-Id $a))) { return $false } }; $true })) -and $ok }
	Go-Home
	foreach ($a in $along) { Set-Beside $a }
	$ok = (Seen 'all are here outside again' (Pump 30 { Test-AllHere })) -and $ok
	Outcome $ok
}
$DO.travel = { param($f, $rng)
	$far = @((Parts (Ask 'mapshare near 45000')) | Where-Object { $_ -match '^ref=' -and (Number $_ 'dist') -gt 8000 })
	if (-not $far.Count) { return 'skipped' }
	$to = $far[$rng.Next($far.Count)]
	$ref = Field $to 'ref'
	if ($to -notmatch 'lands=\(([-0-9]+),([-0-9]+),([-0-9]+)\)') { return 'skipped' }
	$x = [double]$Matches[1]; $y = [double]$Matches[2]
	if ((Field $to 'travel') -ne '1') { [void](Ask "mapshare add $ref"); [void](Pump 1.5) }
	if (-not (Invoke-Load "travel go $ref" { Test-Near (Get-Where) $x $y 3000 })) { return 'missed' }
	Set-Beside $f $false
	$ok = Seen "the friend who followed to $ref is here" (Pump 25 { Test-Here $f })
	Go-Home
	Set-Beside $f
	$ok = (Seen 'all are here at home again' (Pump 30 { Test-AllHere })) -and $ok
	Outcome $ok
}
$DO.door = { param($f, $rng)
	if (-not (Enter-Inn)) { return 'missed' }
	Set-Beside $f $false
	$doors = @((Parts (Ask 'refs near 6000 door')) | Where-Object { $_ -match '^ref=' -and (Field $_ 'locked') -notmatch '^(1|yes)$' -and (Field $_ 'open') -match '^(0|1|yes|no)$' })
	if (-not $doors.Count) { Go-Home; Set-Beside $f; return 'skipped' }
	$door = Field $doors[$rng.Next($doors.Count)] 'ref'
	$was = Field (Ask "ref $door") 'open'
	Tell $f "door $door $(if ($was -match '^(1|yes)$') { 'close' } else { 'open' })"
	$ok = Seen 'the door the friend moved moved here' (Pump 12 { $o = Field (Look "ref $door") 'open'; $o -and $o -ne $was })
	[void](Pump 2)
	$heard = Count-In $f "door $door open"
	[void](Ask "use $door")
	$ok = (Seen 'the player moved it back' (Pump 12 { (Field (Look "ref $door") 'open') -eq $was })) -and $ok
	$ok = (Seen 'and the friend was told' (Pump 8 { (Count-In $f "door $door open") -gt $heard })) -and $ok
	Go-Home
	Set-Beside $f
	$ok = (Seen 'all are here at home again' (Pump 30 { Test-AllHere })) -and $ok
	Outcome $ok
}
$DO.down = { param($f, $rng)
	$d = Ask 'downed'
	if (-not (Seen 'the mod holds our player up (oursOn=1)' ((Field $d 'oursOn') -eq '1'))) { return 'missed' }
	$at = Get-Where
	Tell $f "at $($at.X + 60) $($at.Y + 60) $($at.Z)"
	Tell $f 'helpall on'
	[void](Pump 2)
	[void](Ask "console player.damageav health $([int](Number $d 'health') + 60)")
	$ok = Seen 'our player is down' (Pump 8 { (Number (Look 'downed') 'downs') -gt (Number $d 'downs') })
	$helped = Pump 30 { $n = Look 'downed'; (Number $n 'gotUp') -gt (Number $d 'gotUp') -and (Field $n 'phase') -eq 'up' }
	$ok = (Seen 'and helped up by the friend' $helped) -and $ok
	if (-not $helped) {  # nobody helped: the player dies at 45 s and the game loads the last save, one of ours
		$script:loading = $true
		[void](Pump 60 { (Number (Look 'downed') 'bledOut') -gt (Number $d 'bledOut') })
		[void](Pump 25)
		[void](Pump 60 { (Get-Where) -and (Field (Look 'downed') 'phase') -eq 'up' })
		$script:loading = $false; Reset-Frame
	}
	Tell $f 'helpall off'
	[void](Ask 'console player.restoreav health 100000')
	$id = Get-Id $f
	Tell $f 'down waiting'
	$ok = (Seen 'the friend is down here' (Pump 12 { (Field (Part (Look 'downed') "friend player=$id ") 'kneeling') -eq '1' })) -and $ok
	Tell $f 'down up'
	$ok = (Seen 'the friend is up again' (Pump 12 { $n = Look 'downed'; (Field $n 'phase') -and (Field (Part $n "friend player=$id ") 'kneeling') -ne '1' })) -and $ok
	Set-Beside $f
	Outcome $ok
}
$DO.save = { param($f, $rng)
	$ridden = ''; $horse = ''
	if ($rng.Next(2)) {  # a save with a friend in the saddle
		$horse = Get-Horse
		if ($horse) { Set-AtHorse $f $horse; Tell $f "mount $($madeHorse.Id) $($madeHorse.Spawner)"; if (Pump 20 { (Field (Get-Copy $f) 'mounted') -eq '1' }) { $ridden = ', a friend in the saddle' } }
	}
	$name = "SCSoak_${Seed}_$($saved.Count + 1)"; $file = Join-Path $Saves "$name.ess"
	$mark = Get-Mark
	$script:loading = $true  # the engine writes a save in one frame
	[void](Ask "console save $name")
	$there = Pump 20 { (Test-Path $file) -and (Get-Item $file).Length -gt 0 }
	[void](Pump 1.5)
	$script:loading = $false; Reset-Frame
	if (-not (Seen "the save is written and the mod saw it$ridden" ($there -and (Test-LogSince $mark "Save: saving ""$name")))) { Tell $f 'dismount'; return 'missed' }
	$saved.Add([pscustomobject]@{ Name = $name; KB = (Get-Item $file).Length / 1KB })
	[void](Pump 2)
	$mark = Get-Mark
	if (-not (Invoke-Load "console load $name" { (Test-LogSince $mark 'Load: (done|failed)') -and (Get-Where) })) { return 'missed' }
	$ok = Seen 'the load is done' (Test-LogSince $mark 'Load: done')
	[void](Read-Left)  # what this load made the mod forget is read at once, so that nothing lost later is taken for it
	$ok = (Seen 'still in the session' (Pump 15 { (Field (Look 'session status') 'welcomed') -eq '1' })) -and $ok
	Tell $f 'dismount'
	foreach ($a in $friends) { Set-Beside $a }
	$ok = (Seen 'all are here after the load' (Pump 40 { Test-AllHere })) -and $ok
	if ($horse) { $ok = (Remove-Horse $horse) -and $ok }
	# the same answer must count the friends' own copies, or its strays=0 says nothing
	$ok = (Seen 'the save brought back no copy of a friend' (Pump 10 { $s = Look 'strays'; (Field $s 'strays') -eq '0' -and (Field $s 'standins') -eq "$($friends.Count + $Residents)" })) -and $ok
	Outcome $ok
}
$DO.drops = { param($f, $rng)
	$n = $rng.Next(2, 60)
	Tell $f 'stand'
	$lay = Count-In $f 'drop \d+ of 0000000F lies'
	Tell $f "drop F $n"
	$ok = Pump 12 { (Count-In $f 'drop \d+ of 0000000F lies') -gt $lay }
	$all = [regex]::Matches((Read-Text $f.Log), 'drop (\d+) of 0000000F lies')
	$drop = if ($ok) { $all[$all.Count - 1].Groups[1].Value } else { 'none' }
	if (-not (Seen "the friend's $n gold lies here" ($ok -and (Pump 12 { (Field (Part (Look 'drops list') "id=$drop ") 'copy') -match '^[0-9A-F]{8}$' })))) { Set-Beside $f; return 'missed' }
	Confirm-Counted 'drops lying', 'drops copies', 'server drops'
	$had = Number (Ask 'drops count F') 'count'
	[void](Ask "drops take $drop")
	$ok = Seen 'our player has it' (Pump 12 { (Number (Look 'drops count F') 'count') -eq $had + $n })
	$took = Count-In $f 'gone to player \d+ \(ours\)'
	Tell $f 'takedrops on'
	[void](Ask "drops drop F $n")
	$ok = (Seen 'the friend took what our player dropped' (Pump 15 { (Count-In $f 'gone to player \d+ \(ours\)') -gt $took })) -and $ok
	Tell $f 'takedrops off'
	$ok = (Seen 'nothing lies here any more' (Pump 10 { (Field (Look 'drops') 'lying') -eq '0' })) -and $ok
	Set-Beside $f
	Outcome $ok
}
$DO.loot = { param($f, $rng)
	$chests = @((Parts (Ask 'loot near 12000')) | Where-Object { $_ -match '^ref=' -and (Field $_ 'kind') -eq 'container' -and (Field $_ 'loaded') -eq '1' -and (Field $_ 'vendor') -eq '0' -and (Field $_ 'storage') -eq '0' })
	if (-not $chests.Count) { return 'skipped' }
	$chest = Field $chests[$rng.Next([Math]::Min(5, $chests.Count))] 'ref'
	$sent = Number (Ask 'loot') 'sent'
	$put = Ask-Deed "loot put $chest F 7"
	$ok = Seen 'gold put in a chest is told to the session' (($put -like 'put*') -and (Pump 10 { $l = Look 'loot'; (Number $l 'sent') -gt $sent -and (Field $l 'out') -eq '0' }))
	$sent = Number (Ask 'loot') 'sent'
	$took = Ask-Deed "loot take $chest F 7"
	$ok = (Seen 'and taken out again' (($took -like 'took*') -and (Pump 10 { $l = Look 'loot'; (Number $l 'sent') -gt $sent -and (Field $l 'out') -eq '0' }))) -and $ok
	Outcome $ok
}
# What the game's own answer to our player's use of an NPC goes by (TESNPC::Activate), said when it refuses.
function Get-TalkState([string]$npc) {
	$d = Look "describe $npc"
	return ((@('combat', 'target', 'life', 'fade', 'scene', 'commandedBy', 'paralyzed', 'talking', 'sit') | ForEach-Object { "$_=$(if (Field $d $_) { Field $d $_ } else { '?' })" }) -join ' ')
}
$refusals = New-Object System.Collections.Generic.List[string]  # uses the game refused, or took and did nothing with as the NPC was sitting down or getting up, each with its state then
$DO.talk = { param($f, $rng)
	if (-not (Enter-Inn)) { return 'missed' }
	Set-Beside $f $false
	[void](Pump 3)
	$first = Ask 'talk pick'
	$npc = Select-Talker @($first; for ($k = 1; $k -lt [int](Number $first 'of'); $k++) { Look "talk pick $k" })
	if (-not $npc) { Go-Home; Set-Beside $f; return 'skipped' }
	$id = Get-Id $f
	Tell $f "talk $npc"
	$ok = Seen 'the friend talks with an NPC' (Pump 10 { (Read-Text $f.Log) -match "talk $npc holder $id \(ours\)" })
	Confirm-Counted 'server talks'
	Tell $f "untalk $npc"
	[void](Pump 2)
	$talks = Number (Ask 'talk') 'talks'
	# An NPC can be busy for a moment. In a fight, a scene, a fade the game says no; one on the way into a seat or out of it
	# it says yes to and does nothing (Test-SeatMoving). A player asks again, and so does this, for 20 s: it uses the NPC only
	# at rest, and again only when the state read just before or just after the use says why nothing came. Each such time is
	# said with the state. A use of an NPC at rest that opens nothing is a miss, whatever a later one does.
	$till = $clock.Elapsed.TotalSeconds + 20; $times = 0; $waits = 0; $talking = $false; $silent = ''
	do {
		[void](Ask "console player.moveto $npc"); [void](Pump 1.5)
		$state = Get-TalkState $npc
		if (Test-SeatMoving (Field $state 'sit')) { $waits++; if ($waits -eq 1) { Note "  on the way into a seat or out of it, waited for: $state" }; [void](Pump 0.5); continue }
		$reply = Ask "use $npc" $false; $times++; $after = Get-TalkState $npc
		Note "  > use $npc"; Note "    $reply"; Note "    before: $state"; Note "    after:  $after"
		if ($reply -match '^error: the game refused it') { $refusals.Add("$current, try $times`: $npc $after"); Note "  the game refused the talk (try $times): $after"; continue }
		if ($reply -like 'error*') { Fault "the game refused a command during $current`: use $npc`: $reply"; break }
		$talking = Pump $(if (Test-SeatMoving (Field $after 'sit')) { 3 } else { 12 }) { $n = Look 'talk'; (Number $n 'talks') -gt $talks -and (Field $n 'menu') -eq '1' }
		if ($talking) { break }
		if (Test-SeatMoving (Field $after 'sit')) { $refusals.Add("$current, try $times`: nothing came, on the way into a seat or out of it: $npc $after"); Note "  nothing came of the use (try $times), the NPC was on the way into a seat or out of it"; continue }
		$silent = "a use of $npc at rest opened nothing in 12 s: before $state; after $after; now $(Get-TalkState $npc)"
		break
	} while ($clock.Elapsed.TotalSeconds -lt $till)
	if ($silent) {
		Fault "$silent ($current)"
		# for the record only: does another use open it?
		[void](Ask "console player.moveto $npc"); [void](Pump 1.5); [void](Ask "use $npc" $false)
		Note "  used once more: $(if (Pump 5 { (Field (Look 'talk') 'menu') -eq '1' }) { 'the talk came' } else { 'nothing again' }): $(Get-TalkState $npc)"
	}
	$ok = (Seen "our player talks with it after$(if ($times -gt 1) { ", asked $times times" })$(if ($waits) { ", once it was at rest" })" $talking) -and $ok
	[void](Pump 3)
	$ok = (Seen 'and leaves the talk' (Pump 25 { if ((Field (Look 'talk') 'menu') -eq '0') { $true } else { [void](Look 'pad button b'); $false } })) -and $ok
	Go-Home
	Set-Beside $f
	$ok = (Seen 'all are here at home again' (Pump 30 { Test-AllHere })) -and $ok
	Outcome $ok
}
$skies = @{ Ours = 0; Friends = 0 }  # weather changes that landed, by who kept the clock
$DO.weather = { param($f, $rng)
	# not the weather that shows already: that one is not shared, and seeing it would say nothing
	$kinds = @('rain', 'cloudy', 'clear', 'snow'); $first = $rng.Next(4); $shows = Field (Look 'clock') 'weather'; $want = ''
	for ($i = 0; $i -lt 4 -and ($want -notmatch '^[0-9A-F]{8}$' -or $want -eq $shows); $i++) { $kind = $kinds[($first + $i) % 4]; $want = Field (Ask "clock pick $kind") 'weather' }
	if ($want -notmatch '^[0-9A-F]{8}$' -or $want -eq $shows) { return 'skipped' }
	$hour = $rng.Next(6, 21)
	# The sky is the clock keeper's: a friend's weather magic is asked of that game alone, and everyone's sky follows it.
	$ours = [int](Number (Look 'session status') 'player')
	$ids = @{}; foreach ($a in $friends) { $n = Get-Id $a; if ($n) { $ids[[int]$n] = $a } }
	# a server elsewhere (-Server) has no log here: the one whose clock our game hears, else ours
	$keeper = if ($Server) { [int](Number (Look 'clock') 'owner') } else { Get-ClockKeeper (Read-Text $serverLog) }
	if ($keeper -le 0) { $keeper = $ours }
	if ($keeper -ne $ours -and -not $ids[$keeper]) {
		Note "  another real game keeps the clock (player $keeper): the friend's weather is asked of it"
		Tell $f "askweather 3C $want once"
		$ok = Seen "the friend's weather ($kind) is over us too" (Pump 60 { (Field (Look 'clock') 'weather') -eq $want })
		if ($ok) { $skies.Friends++ }
		return (Outcome $ok)
	}
	if ($keeper -ne $ours) {
		$k = $ids[$keeper]
		Note "  $($k.Name) keeps the clock (player $keeper, longest in): the weather is asked of it, and our sky and hour follow it"
		Tell $k "clock 3C $(Field (Look 'clock') 'weather') 12"
		$ok = $true
		if ($k -ne $f) {
			$asked = "weather asked by player $(Get-Id $f) $want once"; $had = Count-In $k $asked
			Tell $f "askweather 3C $want once"
			$ok = Seen "the friend's weather ($kind) is asked of the friend who keeps the clock" (Pump 15 { (Count-In $k $asked) -gt $had })
		} else { Tell $k "clock 3C $want 12" }  # its own weather magic is its own sky: asked of nobody
		$ok = (Seen "and that sky is ours too" (Pump 60 { (Field (Look 'clock') 'weather') -eq $want })) -and $ok
		if ($k -ne $f) { Tell $f 'endweather' }
		Tell $k "clock 3C $want $hour"
		$ok = (Seen "it is $hour o'clock, as there" (Pump 20 { [Math]::Abs((Number (Look 'clock') 'hour') - $hour) -lt 0.6 })) -and $ok
		if ($ok) { $skies.Friends++ }
		return (Outcome $ok)
	}
	Tell $f "askweather 3C $want once"
	$ok = Seen "the friend's weather ($kind) is over us too" (Pump 15 { (Field (Look 'clock') 'weather') -eq $want })
	Tell $f 'endweather'
	$ok = (Seen 'and is let go' (Pump 15 { (Field (Look 'clock') 'asked') -eq '00000000' })) -and $ok
	[void](Ask "console set gamehour to $hour")
	$ok = (Seen "it is $hour o'clock" (Pump 8 { [Math]::Abs((Number (Look 'clock') 'hour') - $hour) -lt 0.6 })) -and $ok
	if ($ok) { $skies.Ours++ }
	Outcome $ok
}
$DO.shots = { param($f, $rng)
	$n = $rng.Next(3, 9)
	Tell $f 'draw on'
	$had = Number (Part (Ask 'shots') 'theirs') 'launched'
	Tell $f "shoot 3BE11 13985 1397D $n"  # iron arrows from a hunting bow
	$ok = Seen "$n arrows of the friend's fly here" (Pump 10 { (Number (Part (Look 'shots') 'theirs') 'launched') -ge $had + $n })
	Confirm-Counted 'arrows flying'
	$ok = (Seen 'and none is left in the air' (Pump 40 { (Field (Part (Look 'shots') 'flying') 'live') -eq '0' })) -and $ok
	Tell $f 'draw off'
	Outcome $ok
}
$DO.burst = { param($f, $rng)
	$rounds = $rng.Next(2, 5)
	$was = @{}; foreach ($a in $friends) { $was[$a.Name] = Count-In $a 'welcomed as player' }
	for ($i = 0; $i -lt $rounds; $i++) {  # faster than a copy can be made: joins and leaves run into each other
		foreach ($a in $friends) { Tell $a 'leave'; Tell $a 'rejoin' }
		[void](Pump ($rng.Next(3, 25) / 10.0))
	}
	# each welcomed again: one that never left is not back
	$ok = Seen "all $($friends.Count) left and are here again after $rounds rounds at once" (Pump 45 { foreach ($a in $friends) { if ((Count-In $a 'welcomed as player') -le $was[$a.Name]) { return $false } }; Test-AllHere })
	$want = $friends.Count + $Residents
	$ok = (Seen 'and none of them twice' (Pump 15 { (Field (Look 'standins') 'standins') -eq "$want" -and (Field (Look 'strays') 'strays') -eq '0' })) -and $ok
	foreach ($a in $friends) { Set-Beside $a }
	Outcome $ok
}
$DO.session = { param($f, $rng)
	[void](Ask-Deed 'session leave')
	$ok = Seen 'our game left: no friend is left in its world' (Pump 20 { $s = Look 'standins'; (Field $s 'standins') -eq '0' -and (Get-Leaving $s).ToGo -eq '0' -and (Field (Look 'strays') 'strays') -eq '0' })
	if ($ok) { Join-Session }
	$ok = (Seen 'back in the session, all are here' (Pump 40 { Test-AllHere })) -and $ok
	Outcome $ok
}
# Leaving in the middle of something, where the copy is held by more than its walk: in a chair, down on its knees, while our
# own game changes cells. (In the saddle, in a fight and in the water: in ride, fight and swim.)
$DO.sit = { param($f, $rng)
	if (-not (Enter-Inn)) { return 'missed' }
	Set-Beside $f $false
	$seat = Ask 'sit find sit 4000'
	if ($seat -notmatch 'furniture id=([0-9A-F]{8}) base=([0-9A-F]{8}).* x=(-?\d+) y=(-?\d+) z=(-?\d+)') { Go-Home; Set-Beside $f; return 'skipped' }
	$sit = "sit $($Matches[1]) $($Matches[2])"; $by = "at $([int]$Matches[3] + 40) $($Matches[4]) $($Matches[5])"
	Tell $f $by; [void](Pump 2)
	Tell $f $sit
	# what a stand-in does with a chair is fixed after 0.3.0: only the leaving is judged
	Later 'sit: the friend sits' (Pump 12 { (Field (Get-Copy $f) 'sit') -eq '3' })
	$ok = Invoke-Rejoin $f 'told to sit'
	Tell $f $by; [void](Pump 2)
	Tell $f $sit
	Later 'sit: and sits there again' (Pump 12 { (Field (Get-Copy $f) 'sit') -eq '3' })
	Tell $f 'getup'
	Later 'sit: and gets up' (Pump 12 { (Field (Get-Copy $f) 'sit') -eq '0' })
	Go-Home
	Set-Beside $f
	$ok = (Seen 'all are here at home again' (Pump 30 { Test-AllHere })) -and $ok
	Outcome $ok
}
$DO.downleave = { param($f, $rng)
	$id = Get-Id $f
	Tell $f 'stand'
	Tell $f 'down waiting'
	$ok = Seen 'the friend is down here' (Pump 12 { (Field (Part (Look 'downed') "friend player=$id ") 'kneeling') -eq '1' })
	$ok = (Invoke-Rejoin $f 'down') -and $ok
	Tell $f 'down up'
	$id = Get-Id $f
	$ok = (Seen 'up again' (Pump 12 { $n = Look 'downed'; (Field $n 'phase') -and (Field (Part $n "friend player=$id ") 'kneeling') -ne '1' })) -and $ok
	Tell $f 'down waiting'; [void](Pump ($rng.Next(1, 9) / 10.0))  # and once more on the way down, not on the knees yet
	$ok = (Invoke-Rejoin $f 'on the way down') -and $ok
	Tell $f 'down up'
	$id = Get-Id $f
	$ok = (Seen 'the friend stands' (Pump 12 { $n = Look 'downed'; (Field $n 'phase') -and (Field (Part $n "friend player=$id ") 'kneeling') -ne '1' })) -and $ok
	Set-Beside $f
	Outcome $ok
}
$DO.loadleave = { param($f, $rng)
	$old = Get-Id $f
	$welcomes = Count-In $f 'welcomed as player'
	# one goes in the moment our game starts to load, the others stand where the cell is let go of
	Tell $f 'leave'
	if (-not (Enter-Inn)) { return 'missed' }
	$ok = Seen 'the one who left as we went in is gone' (Pump 15 { Test-Gone $old })
	Tell $f 'rejoin'
	Set-Beside $f $false
	$ok = (Seen 'and is back with us in the inn' (Pump 25 { (Count-In $f 'welcomed as player') -gt $welcomes -and (Test-Here $f) })) -and $ok
	$old = Get-Id $f
	$welcomes = Count-In $f 'welcomed as player'
	Tell $f 'leave'
	Go-Home
	$ok = (Seen 'gone again as we went out' (Pump 15 { Test-Gone $old })) -and $ok
	Tell $f 'rejoin'
	Set-Beside $f
	$ok = (Seen 'and all are here outside' (Pump 40 { (Count-In $f 'welcomed as player') -gt $welcomes -and (Test-AllHere) })) -and $ok
	Outcome $ok
}
# What once crashed the game: our player goes into the inn, some friends leave meanwhile (their copies stay in the cell outside,
# left alone), and as our player comes back out all are thrown out and made anew at once, several times over.
$DO.storm = { param($f, $rng)
	$away = @($friends | Where-Object { $_ -eq $f -or $rng.Next(2) })
	$was = @{}; foreach ($a in $friends) { $was[$a.Name] = Count-In $a 'welcomed as player' }
	$all = $friends.Count + $Residents
	if (-not (Enter-Inn)) { return 'missed' }
	# by the players in the session: the copies outside are out of sight from in here, whoever leaves
	$ok = Seen "all $all are in the session as we are in" (Pump 15 { Test-OthersIn (Look 'standins') $all })
	foreach ($a in $away) { Tell $a 'leave' }
	$ok = (Seen "the $($away.Count) who left while we were in are out of the session" (Pump 15 { Test-OthersIn (Look 'standins') ($all - $away.Count) })) -and $ok
	Go-Home
	$ok = (Seen 'our player is home again' (Test-AtHome (Get-Where) $home0 3000)) -and $ok
	$rounds = $rng.Next(3, 6)
	for ($i = 0; $i -lt $rounds; $i++) {
		foreach ($a in $friends) { if ($i -or $away -notcontains $a) { Tell $a 'leave' }; Tell $a 'rejoin' }
		[void](Pump ($rng.Next(3, 25) / 10.0))
	}
	foreach ($a in $friends) { Set-Beside $a }
	$ok = (Seen "all $($friends.Count) are here again after $rounds rounds at once" (Pump 45 { foreach ($a in $friends) { if ((Count-In $a 'welcomed as player') -le $was[$a.Name]) { return $false } }; Test-AllHere })) -and $ok
	$ok = (Seen 'and none of them twice' (Pump 15 { (Field (Look 'standins') 'standins') -eq "$all" -and (Field (Look 'strays') 'strays') -eq '0' })) -and $ok
	Outcome $ok
}
# What crashed another candidate: arrows of many friends that stick at the same moment. The game keeps a list of what stuck, and
# adds to it from several threads at once. Every friend looses a handful at the ground before it, all in the same moment, a few
# times over; the game's own count says how many came on that list, and how many of them while another was being added.
$landing = @{ Shot = 0; Added = 0; Met = 0; Bursts = 0 }
$DO.arrows = { param($f, $rng)
	foreach ($a in $friends) { Set-Beside $a $false; Tell $a 'draw on' }
	[void](Pump 2)
	$was = Get-Landed (Look 'shots'); $each = Get-Volley $friends.Count; $bursts = $rng.Next(3, 6); $ok = $true
	for ($i = 0; $i -lt $bursts; $i++) {
		$had = Number (Part (Look 'shots') 'theirs') 'launched'
		$down = -1 * (75, 60, 45)[$rng.Next(3)]
		foreach ($a in $friends) { Tell $a "shoot 3BE11 13985 1397D $each $down" }
		$ok = (Seen "$each arrows of each of the $($friends.Count) fly here at once" (Pump 10 { (Number (Part (Look 'shots') 'theirs') 'launched') -ge $had + $each * $friends.Count })) -and $ok
		$ok = (Seen 'and none is left in the air' (Pump 20 { (Field (Part (Look 'shots') 'flying') 'live') -eq '0' })) -and $ok
	}
	$now = Get-Landed (Look 'shots'); $shot = $bursts * $each * $friends.Count
	$ok = (Seen "of $shot arrows $($now.Adds - $was.Adds) stuck where they hit, $($now.Met - $was.Met) of them as another did" (Test-Landed $was $now $shot)) -and $ok
	if ($was.Adds -ge 0 -and $now.Adds -ge 0) { $landing.Shot += $shot; $landing.Added += $now.Adds - $was.Adds; $landing.Met += $now.Met - $was.Met; $landing.Bursts += $bursts }
	foreach ($a in $friends) { Tell $a 'draw off'; Set-Beside $a }
	Outcome $ok
}
$DO.crash = { param($f, $rng)
	$old = Get-Id $f
	$goes = "server: player $old left \("
	$gone = [regex]::Matches((Read-Text $serverLog), $goes).Count
	$f.Ending = $true
	if ($Plant -ne 'deaf') { $f.Child.Close() }  # no goodbye: the server has to notice
	$ok = Seen 'the copy of a friend whose game died goes' (Pump 60 { Test-Gone $old })
	# The server gives the place away once it has noticed too: a full one lets nobody in before that.
	if ($serverUp) { $ok = (Seen 'and the server lets go of their place' (Pump 60 { [regex]::Matches((Read-Text $serverLog), $goes).Count -gt $gone })) -and $ok }
	else { [void](Pump 45) }  # another PC's server: its log is not here, and it lets go by then
	$f.Child.Close()
	[void]$friends.Remove($f)
	$new = New-Friend
	$ok = (Seen 'and another friend comes' (Pump 30 { Test-Here $new })) -and $ok
	Set-Beside $new
	Outcome $ok
}

function Join-Session {
	$mark = Get-Mark
	[void](Ask "session join $serverAddress")
	if (-not (Pump 30 { (Field (Look 'session status') 'welcomed') -eq '1' })) { Stop-Soak "the game was not let into the soak's server in 30 s: $(Look 'session status')" }
	Read-GameLog
	$m = [regex]::Matches($gameText.ToString($mark, $gameText.Length - $mark), 'said hello \([0-9]+ plugins, load order ([0-9A-Fa-f]{8})\)')
	if ($m.Count) { $script:hash = $m[$m.Count - 1].Groups[1].Value }
}

# Stand-ins on their way out: disabled ones wait a moment to be deleted, deleted ones for the game to free them, which takes
# a moment too: all must be over at a quiet point (-CountUnfreed: the second only counted). Those held are in a cell the
# game keeps in memory and is not in: they go when it is entered again or let go of, so they are only said.
function Get-Leaving([string]$s) {
	# its own names, as `standins` says them: leaving=N (disabled=a deleted=b held=c). A held one may be disabled too, so
	# those still to go here are the ones neither deleted nor held.
	if ($s -match ' leaving=(\d+) \(disabled=\d+ deleted=(\d+) held=(\d+)\)') { return [pscustomobject]@{ ToGo = "$([int]$Matches[1] - [int]$Matches[2] - [int]$Matches[3])"; Deleted = [int]$Matches[2]; Held = [int]$Matches[3] } }
	return [pscustomobject]@{ ToGo = ''; Deleted = -1; Held = -1 }
}
# What must be back at nothing once the friends are gone, as the game and the server count it now.
function Read-Left {
	$s = Look 'standins'; $r = Look 'refs'; $l = Look 'loot'; $d = Look 'drops'; $shots = Look 'shots'; $b = Get-Books
	$have = @{
		'stand-ins' = (Field $s 'standins'); 'stand-ins leaving' = (Get-Leaving $s).ToGo; 'players known' = (Field $s 'players')
		'strays' = (Field (Look 'strays') 'strays'); 'refs outstanding' = (Field $r 'outstanding')
		'loot out' = (Field $l 'out'); 'loot waiting' = (Field $l 'waiting'); 'loot again' = (Field $l 'again')
		'drops lying' = (Field $d 'lying'); 'drops copies' = (Field $d 'copies'); 'drops pending' = (Field $d 'pending'); 'drops unconfirmed' = (Field $d 'unconfirmed')
		'arrows flying' = (Field (Part $shots 'flying') 'live'); 'shots queued' = (Field (Part $shots 'theirs') 'queued')
		'npc copies' = (Field (Look 'npcs') 'shown'); 'riders wanted' = "$([regex]::Matches((Look 'ride'), ' \| rider ').Count)"
	}
	if (-not $CountUnfreed) {
		# What was given to the game to free, by kind (src/game/Collect.h). Given is the proof that there was something.
		$loadsDone = [regex]::Matches($gameText.ToString(), 'Load: done').Count
		$c = Look 'collect'
		foreach ($kind in 'actors', 'items') {
			$part = Part $c "$kind`:"
			$have["$kind not freed"] = Field $part 'waiting'
			if ((Number $part 'given') -gt 0) { $counted["$kind not freed"] = 1 }
			# Freed must reach given. A load takes the whole world, and the mod then forgets those it still waited for
			# (EngineDelete::Forget): how many is read after each load, and only they may be missing.
			$short = (Number $part 'given') - (Number $part 'freed')
			if ($forgotten.Loads -ne $loadsDone) { $forgotten[$kind] = $short - (Number $part 'waiting') }
			$have["$kind given and never freed"] = if ((Field $part 'given') -and (Field $part 'freed')) { "$($short - $forgotten[$kind])" } else { '' }
		}
		$forgotten.Loads = $loadsDone
		# What the cells' lists still hold of actors that are gone (src/game/CellLists.h): never any.
		$part = Part $c 'cells:'
		$have['stale entries found'] = Field $part 'staleFound'; $have['stale entries left'] = Field $part 'staleLeft'
		$have['stand-ins not freed'] = "$((Get-Leaving $s).Deleted)"
		if ($counted['actors not freed']) { $counted['stand-ins not freed'] = 1 }
	}
	if ($serverUp) {
		$have['server players'] = "$([int](Number $b 'players') - 1)"
		foreach ($k in 'rides', 'talks', 'offers', 'drops') { $have["server $k"] = Field $b $k }
	}
	foreach ($k in $have.Keys) { $watched[$k] = $true; if ("$($have[$k])" -match '^[1-9]') { $counted[$k] = 1 + [int]$counted[$k] } }
	return $have
}
# A counter seen at 0 at the quiet point proves something only if it was seen above 0 while there was something to count.
# Each is looked at when it should be (the server says its books every 2 s); the verdict fails one that never was.
$counted = @{}; $shouldCount = @{}; $watched = @{}
$forgotten = @{ Loads = -1; actors = 0; items = 0 }
function Confirm-Counted([string[]]$keys) {
	foreach ($k in $keys) { if ($serverUp -or $k -notlike 'server *') { $shouldCount[$k] = $true } }
	$most = Pump 6 { $h = Read-Left; @($keys | Where-Object { $shouldCount[$_] -and "$($h[$_])" -notmatch '^[1-9]' }).Count -eq 0 }
	Note "  counted above 0: $(@($keys | Where-Object { $counted[$_] }) -join ', ')$(if (-not $most) { ' (not all at once)' })"
}
# Nobody in: everything of theirs must be gone, then the numbers that are compared from cycle to cycle.
function Wait-Quiet {
	Go-Home
	$ok = Pump $SOAK_LIMITS.SettleSeconds {
		$have = Read-Left
		$want = @{}
		foreach ($k in @($have.Keys)) { $want[$k] = '0' }
		$want['stand-ins'] = "$Residents"; $want['players known'] = "$Residents"
		# another real game has its own NPCs, rides, arrows and drops
		if ($Residents) { foreach ($k in 'npc copies', 'riders wanted', 'arrows flying', 'shots queued', 'drops lying', 'drops copies', 'server rides', 'server talks', 'server offers', 'server drops') { $want.Remove($k) } }
		if ($serverUp) { $want['server players'] = "$Residents" }
		$script:left = Get-NotBack $have $want
		$left.Count -eq 0
	}
	if (-not $ok) { Stop-Soak "$($SOAK_LIMITS.SettleSeconds) s after the last friend left: $($left -join ', ')" }
	[void](Pump 3)
	[void](Take-Sample)
	$script:nextSample = $clock.Elapsed.TotalSeconds + 10
	[void](Pump 5)  # frames with nobody in, for the frame time
	$s = Take-Sample $true
	if ($Plant -eq 'servermem') { $s.ServerMB += 5 * $quiet.Count }
	# What the checks of this cycle looked at: none of them may pass on nothing.
	$n = $looked.LogLines - $lookedAt.LogLines; $k = $looked.Frames - $lookedAt.Frames
	if ($n -le 0) { Stop-Soak 'the game''s log gained no line it could read since the last quiet point: its red lines were not looked for' }
	if ($k -le 0 -or $s.FrameMs -le 0) { Stop-Soak 'the game counted no frame since the last quiet point: no frame time was judged' }
	$commit = Get-FreeCommit
	if ($Plant -eq 'commit') { $commit = 1000 }
	if ($commit -lt $SOAK_LIMITS.FreeCommitMB) { Stop-Limit ('Windows has only {0:0} MB left to give out (memory and page file), the game holds {1:0}: close other programs, start the game anew and run again' -f $commit, $s.PrivateMB) }
	Note $(if ($card.Last -ge 0) { "the graphics card: $($card.Last) MB free" } else { 'the graphics card''s free memory is not read (nvidia-smi gives none): a full card would not be told from a fault of the mod' })
	if ($card.Last -ge 0 -and $card.Last -lt $SOAK_LIMITS.FreeCardMB) { Stop-Limit "$($card.Last) MB of the graphics card is free (at least $($SOAK_LIMITS.FreeCardMB) wanted): games lose their graphics device on a full card, whatever the mod does. Start the game anew and run again" }
	if ($s.PrivateMB -le 0 -or $s.WorkingMB -le 0 -or $s.Handles -le 0) { Stop-Soak 'the game''s memory and handles read as nothing' }
	$lookedAt.LogLines = $looked.LogLines; $lookedAt.Frames = $looked.Frames
	$quiet.Add($s)
	$now = Get-Leaving (Look 'standins')
	$unfreed.Quiet += $now.Deleted
	Note ('quiet: memory {8:0} MB in use of {0:0} asked for after {9} loads, {1} handles, frame {2:0.0} ms, server {3:0.0} MB, {6} copies deleted and not freed, {7} left in a cell not loaded; looked at {4} log lines, {5} frames' -f $s.PrivateMB, $s.Handles, $s.FrameMs, $s.ServerMB, $n, $k, $now.Deleted, $now.Held, $s.WorkingMB, $s.Loads)
}

# ---- the run --------------------------------------------------------------------------------------------------------------------------
$tally = @{}; foreach ($a in $names) { $tally[$a] = @{ Tried = 0; Landed = 0; Missed = 0; Skipped = 0 } }
$hash = '0'; $home0 = $null; $ran = $false
$serverAddress = if ($Server) { $Server } else { "127.0.0.1:$Port" }
$savesBefore = @{}; $savesKept = Join-Path $logDir 'saves-before'
$manifest = @{}; $started = 0.0; $guardAtEnd = ''; $guardWanted = $false
Note "soak: seed $Seed, $Minutes minutes, actions $($names -join ' '); logs in $logDir"
try {
	$owner = @(Get-NetTCPConnection -LocalPort $devPort -State Listen -ErrorAction SilentlyContinue)
	if ($owner.Count) {
		$game = Get-Process -Id $owner[0].OwningProcess
		[void]$game.Handle  # keeps the exit code readable once it has ended
		if ($env:SKYRIMCOOP_SOAK_FAKE -eq 'steam' -and $game.ProcessName -eq 'powershell') { $steam.On = $true }  # the self-test's faked game, never a real one
	}
	$no = Open-Dev
	if ($no) { Write-Host "soak: $no"; exit 2 }
	if (-not $game) { Write-Host "soak: no process on this PC holds the dev channel's port $devPort (run the soak on the game's own PC: it reads its memory)"; exit 2 }
	if ($steam.On) { $no = Get-ReleaseFault | Select-Object -Last 1 } else { $no = Get-GuardFault $false | Select-Object -Last 1 }
	if (-not $no) { $no = Get-MemoryGuardFault | Select-Object -Last 1 }
	$found = @()
	if (-not $no) {
		$guardWanted = $guardReply -notlike 'error: unknown command*' -and $guardReply -notmatch '(^| )wanted=off '
		if ($guardWanted -and (Get-GuardFound $guardReply) -ne '0') {
			[void](Dev 'log flush'); $found = Get-GuardLines (Read-Text (Dev 'log path'))
			$no = if (Get-GuardFound $guardReply) { "the memory guard had found something before the start: $guardReply" } else { "the memory guard's counts cannot be read: $guardReply" }
		}
	}
	if ($no) { Write-Host "soak: NOT JUDGED, nothing was played: $no"; foreach ($l in $found) { Write-Host "  $l" }; exit 2 }
	$awards.Read++
	Note $guardSays
	$dll = @($game.Modules | Where-Object { $_.ModuleName -eq 'SkyrimCoop.dll' } | ForEach-Object { $_.FileName })
	$dllHash = if ($dll.Count) { (Get-FileHash $dll[0] -Algorithm SHA256).Hash.ToLower() } else { '' }
	Note $(if ($steam.On) { 'a release soak: Steam is on; the game hosts nothing and is in no lobby, and keeps achievements from the user' } else { 'the game leaves Steam alone, and keeps achievements from the user' })
	Note "the game: $($game.ProcessName), its SkyrimCoop.dll $(if ($dllHash) { $dllHash } else { 'not found' })"
	if ($Candidate) {
		foreach ($l in (Get-Content $Candidate)) { if ($l -match '^([a-z0-9_]+)=(.*)$') { $manifest[$Matches[1]] = $Matches[2].Trim() } }
		if (-not $dllHash -or "$($manifest['dll_sha256'])" -ne $dllHash) { Write-Host "soak: the game runs a DLL ($dllHash) that is not the candidate's ($($manifest['dll_sha256']))"; exit 2 }
	}
	$where = Dev 'where'
	if ($where -notmatch 'pos=\(') { Write-Host "soak: the game is not in the world yet ($where): coc RiverwoodBridge from the main menu, or load a save"; exit 2 }
	# The saves that are there: listed, and the ones the game writes over by itself (auto and quick saves) copied, to be put back.
	if (Test-Path $Saves) {
		foreach ($s in (Get-ChildItem $Saves -File)) {
			$savesBefore[$s.Name] = (Get-FileHash $s.FullName -Algorithm SHA256).Hash
			if ($s.Name -match '^(auto|quick)') { [void](New-Item -ItemType Directory -Force $savesKept); Copy-Item $s.FullName $savesKept }
		}
	}
	$ran = $true
	if ((Field (Dev 'session status') 'role') -ne 'none') { [void](Dev 'session leave'); Start-Sleep -Seconds 2 }
	$gameLog = Dev 'log path'
	[void](Dev 'log flush')
	$gameLogAt = (Get-Item $gameLog).Length

	if (-not $Server) {
		$arguments = "--port $Port --max-players 8 --books 2$(if (-not $Residents) { ' --loopback-only' })"
		$serverChild = [FastLaneChild]::Start($serverExe, $arguments, $serverLog)
		for ($i = 0; $i -lt 150 -and (Read-Text $serverLog) -notmatch 'listening on UDP port'; $i++) { Start-Sleep -Milliseconds 100 }
		if ((Read-Text $serverLog) -notmatch 'listening on UDP port') { Write-Host "soak: the server did not start (see $serverLog)"; exit 2 }
		$serverUp = $true
	}
	$loading = $true; Set-Encounters; $loading = $false
	Note "the game's random encounters are on: $($encounters.Last)"
	# Home: the bridge in Riverwood, with water, land, people and an inn at hand; health enough that a wolf is no death.
	[void](Invoke-Load 'console coc RiverwoodBridge' { $w = Get-Where; $w -and $w.World -ne '0' })
	$home0 = Get-Where
	[void](Ask 'console player.setav health 2000')
	[void](Ask 'console player.additem F 1000')
	# a save to fall back on, should our player die: without one the game would load whatever save there is
	$loading = $true
	[void](Ask "console save SCSoak_${Seed}_0")
	if (-not (Pump 20 { Test-Path (Join-Path $Saves "SCSoak_${Seed}_0.ess") })) { Stop-Soak "the game wrote no save SCSoak_${Seed}_0 in $Saves" }
	[void](Pump 1.5)
	$loading = $false; Reset-Frame
	Join-Session
	if ($Residents) {
		Note "waiting for $Residents other game(s) to join $serverAddress and come near"
		if (-not (Pump 300 { (Field (Look 'standins') 'standins') -eq "$Residents" })) { Stop-Soak "$Residents other game(s) were to play along and were not near in 5 minutes" }
	}
	Note "in the session: content hash $hash, home at $([int]$home0.X) $([int]$home0.Y) $([int]$home0.Z)"
	Wait-Quiet

	$started = $clock.Elapsed.TotalMinutes
	foreach ($cycle in $plan) {
		if ($clock.Elapsed.TotalMinutes - $started -ge $Minutes) { break }
		$current = "cycle $($cycle.Cycle)'s joins"
		Note "cycle $($cycle.Cycle): $($cycle.Friends) friends, $($cycle.Actions -join ' ')" 'Cyan'
		while ($friends.Count -lt $cycle.Friends) { [void](New-Friend) }
		if (-not (Pump 45 { Test-AllHere })) { Fault "cycle $($cycle.Cycle): $($cycle.Friends) friends joined and not all have a copy here after 45 s: $(@($friends | Where-Object { -not (Test-Here $_) } | ForEach-Object { $_.Name }) -join ', ')" }
		foreach ($f in $friends) { Set-Beside $f }
		Confirm-Counted 'stand-ins', 'players known', 'server players'
		$i = 0
		foreach ($action in $cycle.Actions) {
			if ($clock.Elapsed.TotalMinutes - $started -ge $Minutes) { break }
			$i++
			# an action's own numbers do not hang on how the ones before it went
			$rng = New-Object Random ([int](([long]$Seed * 7919 + $cycle.Cycle * 101 + $i) % 2147483647))
			$f = $friends[$rng.Next($friends.Count)]
			$current = "$action (cycle $($cycle.Cycle), $($f.Name))"
			$why = ''
			$t0 = $clock.Elapsed.TotalSeconds
			$tally[$action].Tried++
			Note "  $action with $($f.Name)"
			$doing = $true
			$result = @(& $DO[$action] $f $rng)[-1]
			$doing = $false
			if ($result -eq 'landed') { $tally[$action].Landed++ } elseif ($result -eq 'skipped') { $tally[$action].Skipped++ } else { $tally[$action].Missed++; Fault "$action did not take effect (cycle $($cycle.Cycle), $($f.Name)): not seen: $why" }
			Note ('{0} with {1}: {2}, {3:0} s' -f $action, $f.Name, $result, ($clock.Elapsed.TotalSeconds - $t0))
		}
		$current = "cycle $($cycle.Cycle)'s end"
		$rng = New-Object Random ([int](([long]$Seed + $cycle.Cycle) % 2147483647))
		$dies = $rng.Next($friends.Count * 2)  # in about every other cycle one of them is gone with no goodbye
		if ($Plant -eq 'server') { $serverChild.Close(); [void](Pump 8) }
		if ($Plant -eq 'bot') { $friends[0].Child.Close(); [void](Pump 8) }
		$stays = $null
		if ($Plant -eq 'stay') {
			$stays = $friends[0]; [void]$friends.Remove($stays); Set-Beside $stays $false
			Tell $stays 'spawn 00068D6E'; Tell $stays 'drop F 5'
			$npc = @(Get-Npcs | Where-Object { $_.Role -eq 'run' })[0]
			if ($npc) { Tell $stays "talk $($npc.Id)" }
			$horse = Get-Horse; if ($horse) { Tell $stays "mount $($madeHorse.Id) $($madeHorse.Spawner)" }
		}
		for ($k = 0; $k -lt $friends.Count; $k++) {
			$friends[$k].Ending = $true
			if ($k -eq $dies) { Note "  $($friends[$k].Name) killed"; $friends[$k].Child.Close() } else { Tell $friends[$k] 'quit' }
		}
		if ($serverUp) { [void](Pump $(if ($Plant) { 5 } else { 60 }) { (Field (Get-Books) 'players') -eq "$(1 + $Residents)" }) } else { [void](Pump 30) }
		foreach ($f in $friends) {
			$f.Child.Close()
			$no = [regex]::Match((Read-Text $f.Log), "(?m)^refused '[^\r\n]*")
			if ($no.Success) { Fault "the soak's own script: a bot did not understand a line: $($no.Value)" }
		}
		$friends.Clear()
		Wait-Quiet
	}
} catch {
	if ("$_" -ne 'soak: stopped') { Fault "the soak's own script: $_ (line $($_.InvocationInfo.ScriptLineNumber)) during $current" }
} finally {
	if ($ran) {
		$ErrorActionPreference = 'Continue'
		# A game or a server that is down at the end is a FAIL, also when it went after the last sample.
		if (-not $game.HasExited) { [void](Dev 'session leave'); [void](Dev 'log flush'); if ($Plant -eq 'serverend') { $serverChild.Close() }; Start-Sleep -Milliseconds 1500 }
		if (-not $game.HasExited) {
			$current = 'the end'; $status = Dev 'status'
			if ($status -like 'error*') { $status = $null }  # a game that does not answer: its log alone, and the end is not looked at
			# a release soak's log from its first line: what came between the first look and the run's own reading counts too
			$open = Get-SteamOpen (Read-Text $gameLog $(if ($steam.On) { 0 } else { $gameLogAt })) $status; $steam.Looks++
			if ($open) { Close-Open $open } elseif ($null -ne $status) {
				$steam.Ended = $true
				# a load after the last look at the log (a death's) is judged by this one too
				[void](Get-MemoryGuardFault); $guardAtEnd = $guardReply; Note "at the end, $guardSays"
				$no = Get-AwardsFault $false | Select-Object -Last 1
				if (-not $no) { $awards.Read++; $awards.Last = 'kept' }
				elseif ($no -match $SOAK_NO_ANSWER) { $awards.Last = 'no answer'; Start-Sleep -Milliseconds 1500; if (-not $game.HasExited) { Fault "the game no longer answers at the end: $no" } }
				else {
					$awards.Last = 'not kept'
					if (-not $limit) { $limit = "$no, during the end"; $limitIs = 'achievements were not kept from the user'; Note "NOT JUDGED  $limit" 'Red' }
				}
			}
		}
		if ($game.HasExited -and -not $limit -and "$faults" -notmatch 'the game (ended|no longer)') { Fault "the game was down at the end (exit code $($game.ExitCode))" }
		if ($serverUp -and $serverChild.Process.HasExited -and "$faults" -notmatch 'the server ended') { Fault "the server was down at the end (exit code $($serverChild.Process.ExitCode))" }
		$tail = Get-RedLines (Read-Text $gameLog $gameLogAt)
		if ($tail.Count -and -not $faults.Count -and -not $limit) { Fault "a red line in the game's log as the run ended: $($tail[0])" }
		foreach ($f in $friends) { $f.Child.Close() }
		if ($serverChild) { $serverChild.Close() }
		if ($gameLog) { Set-Content (Join-Path $logDir 'game.log') ($gameText.ToString() + (Read-Text $gameLog $gameLogAt)) -Encoding utf8 }

		# The saves: the run's own go, what the game wrote over is put back, and anything else that changed is said.
		if (Test-Path $Saves) {
			$own = @()
			foreach ($s in (Get-ChildItem $Saves -File | Where-Object { -not $savesBefore.ContainsKey($_.Name) })) {
				if ($s.Name -match "^(SCSoak_${Seed}_|auto|quick)") { Remove-Item $s.FullName; $own += $s.Name } else { Note "a new save this run did not name, left alone: $($s.Name)" }
			}
			Note "saves the run made, removed ($($own.Count) files): $($own -join ', ')"
			foreach ($n in $savesBefore.Keys) {
				$p = Join-Path $Saves $n
				if ((Test-Path $p) -and (Get-FileHash $p -Algorithm SHA256).Hash -eq $savesBefore[$n]) { continue }
				if (Test-Path (Join-Path $savesKept $n)) { Copy-Item (Join-Path $savesKept $n) $p -Force; Note "put back as it was: $n" } else { Fault "a save that was there changed: $n" }
			}
		}
	}
}

# ---- the verdict ----------------------------------------------------------------------------------------------------------------------
$full = $Minutes -ge 30 -and -not $Only -and -not $Plant -and -not $CountUnfreed
Note "Steam: $(if ($steam.On) { 'on' } else { 'left alone' }); looked at $($steam.Looks) times$(if ($steam.Ended) { ', the end among them: hosted nothing, in no lobby' }); achievements kept from the user, asked $($awards.Read) times, after each load and at the end; the last answer: $($awards.Last)"
if (-not $steam.Ended -and -not $limit -and -not $faults.Count) { Fault 'whether the game was open to Steam friends was not looked at as the run ended' }
if ($awards.Last -ne 'kept' -and -not $limit -and -not $faults.Count) { Fault 'whether achievements were kept from the user was not said as the run ended' }
if (-not $CountUnfreed) { $shouldCount['stand-ins not freed'] = $true; if ($tally['drops'] -and $tally['drops'].Landed) { $shouldCount['items not freed'] = $true } }
Note "looked at: $($looked.LogLines) lines of the game's log, $($looked.Frames) frames, $($quiet.Count) quiet points"
if (-not $limit -and ($looked.LogLines -eq 0 -or $looked.Frames -eq 0 -or $quiet.Count -eq 0)) { Fault 'a check had nothing to look at (above): the run proves nothing' }
$blind = @($shouldCount.Keys | Where-Object { -not $counted[$_] } | Sort-Object)
if ($blind.Count -and -not $limit) { Fault "never counted above 0 while there was something to count, so their 0 at the quiet points proves nothing: $($blind -join ', ')" }
Note "back at 0 after having been above it: $(@($counted.Keys | Sort-Object) -join ', ')"
Note "the game's random encounters: read as on $($encounters.Read) times, at the start and after each load; the last answer: $($encounters.Last)"
if ($Residents) { Note $(if ($env:SKYRIMCOOP_SOAK_ENCOUNTERS -eq 'both') { "both games' encounter switches were read as on before the start (tools/rig/soak.sh)" } else { "the other game's encounter switches were not seen: this run says nothing of them (tools/rig/soak.sh sees to both)" }) }
$unseen = @($watched.Keys | Where-Object { -not $counted[$_] } | Sort-Object)
if ($unseen.Count) { Note "never seen above 0, so their 0 says nothing about this run: $($unseen -join ', ')" }
Note "seed $Seed; $($quiet.Count) quiet points; $botsMade friends came; worst frame outside loads $([int]$worst.Ms) ms ($($worst.At))"
if ($samples.Count) {
	$a = $samples[0]; $z = $samples[1]
	Note ('the game from the first look to the last ({0:0.0} minutes, {1} loads): asked for {2:0} to {3:0} MB, in use {4:0} to {5:0} MB; the graphics card''s free memory {6}' -f (($z.Second - $a.Second) / 60), ($z.Loads - $a.Loads), $a.PrivateMB, $z.PrivateMB, $a.WorkingMB, $z.WorkingMB, $(if ($card.First -ge 0) { "$($card.First) to $($card.Last) MB, $($card.Least) at the least" } else { 'not read' }))
}
Note "deleted stand-ins the game had not freed yet: $($unfreed.Most) at most, at the quiet points $($unfreed.Quiet -join ' '); $($unfreed.Freed) freed, $($saved.Count) saves loaded"
if ($saved.Count -and $unfreed.Most -gt 0 -and $unfreed.Freed -eq 0) { Fault "$($unfreed.Most) deleted stand-ins and the game freed none, even with $($saved.Count) loads: something holds them" }
if ($quiet.Count) {
	$t = [double[]]@($quiet | ForEach-Object { $_.Second / 60 })
	$checks = @(
		(Test-Trend 'memory in use (MB)' $t @($quiet | ForEach-Object { $_.WorkingMB }) $SOAK_LIMITS.WorkingMBPerMinute 'MB a minute'),
		(Test-Trend 'memory asked for (MB)' @($quiet | ForEach-Object { $_.Loads }) @($quiet | ForEach-Object { $_.PrivateMB }) $SOAK_LIMITS.PrivateMBPerLoad 'MB a load'),
		(Test-Trend 'handles' $t @($quiet | ForEach-Object { $_.Handles }) $SOAK_LIMITS.HandlesPerMinute 'a minute')
	)
	if ($serverUp) { $checks += Test-Trend 'server memory (MB)' $t @($quiet | ForEach-Object { $_.ServerMB }) $SOAK_LIMITS.ServerMBPerMinute 'MB a minute' }
	if ($saved.Count) { $checks += Test-Trend 'save size (KB)' @(1..$saved.Count) @($saved | ForEach-Object { $_.KB }) $SOAK_LIMITS.SaveKBPerSave 'KB a save' 0 3 }
	$checks += Test-FrameCreep @($quiet | ForEach-Object { $_.FrameMs })
	foreach ($c in $checks) { if (-not $c.Ok) { Fault $c.Text } else { Note $c.Text } }
	if ($full -and -not $limit -and -not $faults.Count -and @($checks | Where-Object { -not $_.Judged }).Count) { Fault 'a full run with too few points to judge a trend' }
	Note "server books at the first quiet point: $($quiet[0].Books)"
	Note "server books at the last: $($quiet[$quiet.Count - 1].Books)"
}
foreach ($w in ($warnings.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 8)) {
	if ($w.Value -gt $SOAK_LIMITS.WarningsPerMinute * [Math]::Max(1, $clock.Elapsed.TotalMinutes)) { Fault "a warning $($w.Value) times: $($w.Key)" } else { Note "warning, $($w.Value) times: $($w.Key)" }
}
if ($tally['talk'] -and $tally['talk'].Tried) {
	Note "talks: $($tally['talk'].Landed) of $($tally['talk'].Tried) came; the game refused or passed over our player's use of the NPC $($refusals.Count) times first (asked again, as a player would)"
	foreach ($r in $refusals) { Note "  not taken: $r" }
}
foreach ($k in $later.Keys) { Note "not judged until its fix is in: $k (seen $($later[$k].Seen), not seen $($later[$k].Not))" }
if ($tally['weather'] -and $tally['weather'].Tried) {
	Note "weather changes seen: $($skies.Ours) while our game kept the clock, $($skies.Friends) while a friend did; $($tally['weather'].Skipped) skipped, not counted"
}
if ($tally['arrows'] -and $tally['arrows'].Tried) {
	Note "arrows at once: $($landing.Shot) shot in $($landing.Bursts) bursts, $($landing.Added) stuck, $($landing.Met) of them while another was being added to the game's list"
}
$few = Test-WeatherSeen $skies.Ours $skies.Friends
if ($full -and -not $limit -and $few) { Fault $few }
$coverage = Test-Coverage $tally $names $full
Note $coverage.Line
Note (Get-GuardOthers $guardAtEnd)
foreach ($c in $coverage.Fails) { if (-not $limit -and $c -notmatch 'did not take effect') { Fault $c } }  # those were said as they happened
# The guard's own count: a red line is not enough, as one may have come before the run read the log, and after 200 there are none.
$guardLines = @()
if ($guardWanted) {
	$found = Get-GuardFound $guardAtEnd
	if ($found -and $found -ne '0') {
		Fault "the memory guard has found something ($found): $guardAtEnd"
		$guardLines = Get-GuardLines (Read-Text $gameLog)
	} elseif (-not $found -and -not $limit -and -not $faults.Count) {
		$limit = "what the memory guard found cannot be read at the end: $(if ($guardAtEnd) { $guardAtEnd } else { 'it was not asked' })"; $limitIs = "the memory guard's count was not read"
	}
}
if ($faults.Count) {
	Write-Host "soak: FAIL, $($faults.Count) fault(s), seed $Seed" -ForegroundColor Red
	foreach ($x in $faults) { Write-Host "  $x" -ForegroundColor Red }
	if ($guardLines.Count) { Write-Host "the memory guard's lines in the game's log:"; foreach ($l in $guardLines) { Write-Host "  $l" } }
	Write-Host 'the last actions:'
	Get-Content $actionLog | Where-Object { $_ -match '^\S+   ?(>|seen|NOT SEEN|friend|[a-z]+ with)' } | Select-Object -Last 15 | ForEach-Object { Write-Host "  $_" }
	Write-Host "again: tools\fastlane\soak.ps1 -Minutes $Minutes -Seed $Seed$(if ($Only) { " -Only $($names -join ',')" }); logs in $logDir"
	exit 1
}
if ($limit) {
	Write-Host "soak: NOT JUDGED, $limitIs, no fault of the mod, seed $Seed, logs in $logDir" -ForegroundColor Yellow
	Write-Host "  $limit"
	exit 2
}
Write-Host "soak: PASS$(if (-not $full) { ' (a short or partial run: not a release soak)' }), seed $Seed, logs in $logDir" -ForegroundColor Green
if ($Candidate -and $full -and -not $release) { Write-Host 'no verdict written: a release soak is one real game with a server of its own (no -Residents, no -Server)' }
if ($release) {
	$verdict = Join-Path (Split-Path (Resolve-Path $Candidate) -Parent) 'soak-verdict.txt'
	Set-Content $verdict "commit=$($manifest['commit'])", "dll_sha256=$($manifest['dll_sha256'])", 'verdict=PASS', "seed=$Seed", "minutes=$Minutes" -Encoding ascii
	Write-Host "verdict written: $verdict"
}
exit 0
