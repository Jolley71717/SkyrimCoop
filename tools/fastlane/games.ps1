# Starts and stops real games for the fast lane, one or two at a time on this one PC (docs/FASTLANE.md, "Two games").
#
#   games.ps1 start 1              the first game, dev channel on 127.0.0.1:7791
#   games.ps1 start 2              a second one beside it, dev channel on 7792
#   games.ps1 stop 2 | stop all    asks it to quit by its own console (qqq) and says how it went
#   games.ps1 status               which of ours run, their ports and token files
#   games.ps1 env                  the lines that point fastlane.ps1 at them
#   [-Width 960] [-Height 540] [-Sound] [-WaitSeconds 240] [-Root <folder>]
#
# Each game has a home of its own (<Root>\1, <Root>\2; %LOCALAPPDATA%\SkyrimCoopGames unless said): Windows' answer to
# "where are the documents and the app data" follows USERPROFILE, which is set for that game only. So its ini files, saves,
# SKSE co-saves, logs, player id and dev token are its own, and the user's saves are neither read nor written. The ini files
# and the plugin list are copied from the user's at each start, then set for a small window; the saves are never copied.
#
# What two games would still share, and what is done about it:
#   the one-window check   SkyrimCoopTwin.dll (twin/twin.cpp), test-only, in the plugins folder only from start to stop
#   SkyrimCoop.ini         in the game's folder, read once as the plugin loads: written for this game, then put back byte
#                          for byte as soon as this game's log says it was read
# Steam is left alone: both games run on the account that is signed in, as Steam allows or not.
#
# Take the game lock first (PC-SHARING): this script does not. It never stops a game it did not start.
# Exit code: 0 done, 1 it did not work (said why), 2 used wrongly or not safe to begin.
[CmdletBinding()]
param(
	[Parameter(Position = 0)][ValidateSet('start', 'stop', 'status', 'env')][string]$Action = 'status',
	[Parameter(Position = 1)][ValidateSet('1', '2', 'all')][string]$Which = 'all',
	[int]$Width = 960,
	[int]$Height = 540,
	[switch]$Sound,
	[int]$WaitSeconds = 240,
	[string]$Root = (Join-Path $env:LOCALAPPDATA 'SkyrimCoopGames'),
	[string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Skyrim Special Edition'
)
$ErrorActionPreference = 'Stop'
$plugins = Join-Path $Game 'Data\SKSE\Plugins'
$ini = Join-Path $plugins 'SkyrimCoop.ini'
$twinInGame = Join-Path $plugins 'SkyrimCoopTwin.dll'
$MARK = '# written by tools/fastlane/games.ps1 for one start; the file as it was is put back by it'
$latin = [Text.Encoding]::GetEncoding(28591)  # every byte is one character and back: nothing in a file is changed by reading it

function Home-Of([int]$n) { return Join-Path $Root "$n" }
function Skse-Of([int]$n) { return Join-Path (Home-Of $n) 'Documents\My Games\Skyrim Special Edition\SKSE' }
function Port-Of([int]$n) { return 7790 + $n }
function Read-Shared([string]$p) {
	try { $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite, Delete') } catch { return '' }
	try { return (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
}
# The game this script started as number n, when it still runs: its process id and start time were written down.
function Game-Of([int]$n) {
	$f = Join-Path (Home-Of $n) 'game.txt'
	if (-not (Test-Path -LiteralPath $f)) { return $null }
	$id, $began = ([IO.File]::ReadAllText($f)).Trim() -split '\s+'
	$p = Get-Process -Id ([int]$id) -ErrorAction SilentlyContinue
	if ($p -and $p.ProcessName -eq 'SkyrimSE' -and "$($p.StartTime.Ticks)" -eq $began) { return $p }
	return $null
}
function Ask([int]$n, [string]$line) {
	$c = New-Object Net.Sockets.TcpClient
	try {
		$c.Connect('127.0.0.1', (Port-Of $n)); $s = $c.GetStream(); $s.ReadTimeout = 15000
		$w = New-Object IO.StreamWriter($s); $w.NewLine = "`n"; $w.AutoFlush = $true; $r = New-Object IO.StreamReader($s)
		$w.WriteLine("auth $((Read-Shared (Join-Path (Skse-Of $n) 'SkyrimCoop_dev.token')).Trim())"); [void]$r.ReadLine()
		$w.WriteLine($line); return $r.ReadLine()
	} catch { return "error: $($_.Exception.Message)" } finally { $c.Close() }
}
# key=value in a section of an ini's text; the section is added when it is not there.
function Set-Key([string]$text, [string]$section, [string]$key, [string]$value) {
	$lines = New-Object System.Collections.Generic.List[string] (, [string[]]($text -split "`r?`n"))
	$at = $lines.FindIndex([Predicate[string]] { param($l) $l.Trim() -eq "[$section]" })
	if ($at -lt 0) { $lines.Add("[$section]"); $at = $lines.Count - 1 }
	for ($i = $at + 1; $i -lt $lines.Count -and $lines[$i] -notmatch '^\s*\['; ) {
		if ($lines[$i] -match "^\s*$([regex]::Escape($key))\s*=") { $lines.RemoveAt($i) } else { $i++ }
	}
	$lines.Insert($at + 1, "$key=$value")
	return $lines -join "`r`n"
}
function Restore-ModIni {
	$keep = Join-Path $Root 'SkyrimCoop.ini.keep'
	if (-not (Test-Path -LiteralPath $keep)) { return }
	# only over what this script wrote: a file someone else put there since is theirs
	if (-not (Test-Path -LiteralPath $ini) -or [IO.File]::ReadAllText($ini, $latin).StartsWith($MARK)) { [IO.File]::WriteAllBytes($ini, [IO.File]::ReadAllBytes($keep)) }
	Remove-Item -LiteralPath $keep -Force
}
function Remove-Twin {
	# a loaded DLL cannot be deleted: it goes with the last game that has it
	if (Test-Path -LiteralPath $twinInGame) { try { Remove-Item -LiteralPath $twinInGame -Force } catch { return $false } }
	return $true
}
function Build-Twin {
	$source = Join-Path $PSScriptRoot 'twin\twin.cpp'
	$out = Join-Path $Root 'twin'; [void](New-Item -ItemType Directory -Force $out)
	$dll = Join-Path $out 'SkyrimCoopTwin.dll'
	if ((Test-Path -LiteralPath $dll) -and (Get-Item -LiteralPath $dll).LastWriteTimeUtc -gt (Get-Item -LiteralPath $source).LastWriteTimeUtc) { return $dll }
	$vs = & (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe') -products * -latest -property installationPath
	$cmd = Join-Path $out 'build.cmd'
	[IO.File]::WriteAllText($cmd, "@echo off`r`ncd /d `"%~dp0`"`r`ncall `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul`r`ncl /nologo /std:c++20 /W4 /WX /EHsc /O2 /MT /LD `"$source`" /Fe:SkyrimCoopTwin.dll`r`n", [Text.Encoding]::Default)
	$said = & $cmd
	if ($LASTEXITCODE -ne 0) { throw "SkyrimCoopTwin.dll does not build: $($said -join ' ')" }
	return $dll
}

function Start-Game([int]$n) {
	if (Game-Of $n) { Write-Host "game $n runs already"; return 2 }
	if (Get-Process Fallout4 -ErrorAction SilentlyContinue) { Write-Host 'Fallout 4 is running: not beside it'; return 2 }
	if (-not (Get-Process steam -ErrorAction SilentlyContinue)) { Write-Host 'Steam is not running: start it (signed in) first'; return 2 }
	$running = @(Get-Process SkyrimSE -ErrorAction SilentlyContinue)
	$ours = @(1, 2 | ForEach-Object { Game-Of $_ } | Where-Object { $_ } | ForEach-Object { $_.Id })
	$theirs = @($running | Where-Object { $ours -notcontains $_.Id })
	if ($theirs.Count) { Write-Host "a game is running that this script did not start (process $($theirs[0].Id)): not beside it"; return 2 }

	$myHome = Home-Of $n; $skse = Skse-Of $n; $games = Split-Path $skse -Parent
	$local = Join-Path $myHome 'AppData\Local\Skyrim Special Edition'
	foreach ($d in $skse, $local, (Join-Path $myHome 'AppData\Roaming'), (Join-Path $myHome 'AppData\LocalLow')) { [void](New-Item -ItemType Directory -Force $d) }
	$userGames = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition'
	$userLocal = Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition'

	# The game's own settings: the user's, with a small window, running on unfocused, no autosaves and no start command.
	$text = [IO.File]::ReadAllText((Join-Path $userGames 'Skyrim.ini'), $latin) -replace '(?m)^\s*sStartingConsoleCommand\s*=[^\r\n]*\r?\n', ''
	$text = Set-Key $text 'General' 'bAlwaysActive' '1'
	$text = Set-Key $text 'Audio' 'bEnableAudio' $(if ($Sound) { '1' } else { '0' })
	[IO.File]::WriteAllText((Join-Path $games 'Skyrim.ini'), $text, $latin)
	$prefs = [IO.File]::ReadAllText((Join-Path $userGames 'SkyrimPrefs.ini'), $latin)
	foreach ($kv in @('bFull Screen', '0'), @('bBorderless', '0'), @('iSize W', "$Width"), @('iSize H', "$Height"), @('iVSyncPresentInterval', '1'), @('iLocation X', "$(($n - 1) * ($Width + 20))"), @('iLocation Y', '40')) {
		$prefs = Set-Key $prefs 'Display' $kv[0] $kv[1]
	}
	foreach ($k in 'bSaveOnPause', 'bSaveOnTravel', 'bSaveOnWait', 'bSaveOnRest') { $prefs = Set-Key $prefs 'MAIN' $k '0' }
	[IO.File]::WriteAllText((Join-Path $games 'SkyrimPrefs.ini'), $prefs, $latin)
	foreach ($f in 'Plugins.txt', 'loadorder.txt', 'ContentCatalog.txt') {
		if (Test-Path -LiteralPath (Join-Path $userLocal $f)) { Copy-Item -LiteralPath (Join-Path $userLocal $f) -Destination (Join-Path $local $f) -Force }
	}

	$dll = Build-Twin
	if (-not (Test-Path -LiteralPath $twinInGame)) { Copy-Item -LiteralPath $dll -Destination $twinInGame }
	$twinLog = Join-Path $skse 'SkyrimCoopTwin.log'
	if (Test-Path -LiteralPath $twinLog) { Remove-Item -LiteralPath $twinLog -Force }

	Restore-ModIni  # one left by a start that was cut off
	$keep = Join-Path $Root 'SkyrimCoop.ini.keep'
	[IO.File]::WriteAllBytes($keep, [IO.File]::ReadAllBytes($ini))
	$log = Join-Path $skse 'SkyrimCoop.log'
	$was = @{}
	$state = 'the game was not started'
	$began = Get-Date
	try {
		$mod = [IO.File]::ReadAllText($ini, $latin)
		foreach ($kv in @('bDevChannel', 'true'), @('iDevChannelPort', "$(Port-Of $n)"), @('bSteam', 'false'), @('bHost', 'false'), @('sServerAddress', ''), @('sPassword', ''), @('sPlayerName', "Game$n")) {
			$mod = [regex]::Replace($mod, "(?m)^\s*$($kv[0])\s*=[^\r\n]*\r?\n?", '')
			$mod = $mod.TrimEnd() + "`n$($kv[0]) = $($kv[1])`n"
		}
		[IO.File]::WriteAllText($ini, "$MARK`n$mod", $latin)

		# This game's own folders, by the environment it is started with, and proved before it is: a PC whose folders do not
		# follow USERPROFILE would put this game's files among the user's.
		foreach ($k in 'USERPROFILE', 'LOCALAPPDATA', 'APPDATA', 'SKYRIMCOOP_TWIN') { $was[$k] = [Environment]::GetEnvironmentVariable($k) }
		$env:USERPROFILE = $myHome; $env:LOCALAPPDATA = Join-Path $myHome 'AppData\Local'; $env:APPDATA = Join-Path $myHome 'AppData\Roaming'; $env:SKYRIMCOOP_TWIN = '1'
		$told = & powershell -NoProfile -Command "[Environment]::GetFolderPath('MyDocuments'); [Environment]::GetFolderPath('LocalApplicationData')"
		if ($told[0] -ne (Join-Path $myHome 'Documents') -or $told[1] -ne (Join-Path $myHome 'AppData\Local')) { Write-Host "this PC's folders do not follow USERPROFILE ($($told -join ', ')): not started"; return 2 }
		$info = New-Object Diagnostics.ProcessStartInfo (Join-Path $Game 'skse64_loader.exe')
		$info.WorkingDirectory = $Game; $info.UseShellExecute = $false; $info.CreateNoWindow = $true
		$began = Get-Date
		[void][Diagnostics.Process]::Start($info)
		foreach ($k in $was.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) }

		$p = $null; $read = $false; $state = 'no game process came'
		while (((Get-Date) - $began).TotalSeconds -lt $WaitSeconds) {
			Start-Sleep -Milliseconds 500
			if (-not $p) {
				$p = Get-Process SkyrimSE -ErrorAction SilentlyContinue | Where-Object { $running.Id -notcontains $_.Id } | Select-Object -First 1
				if (-not $p) { continue }
				[IO.File]::WriteAllText((Join-Path $myHome 'game.txt'), "$($p.Id) $($p.StartTime.Ticks)")
				$state = 'the game runs; the mod has not read its settings yet'
			}
			if ($p.HasExited) { $state = "$state; then the game quit"; break }
			if (-not (Test-Path -LiteralPath $log) -or (Get-Item -LiteralPath $log).LastWriteTime -lt $began) { continue }
			$text = Read-Shared $log
			if (-not $read -and $text -match 'dev channel on \(port ([0-9]+)\)') {
				$read = $true
				Restore-ModIni
				if ($Matches[1] -ne "$(Port-Of $n)") { $state = "the mod read the settings of another start (port $($Matches[1]))"; break }
				$state = 'the mod read its settings; the game data is not loaded yet'
			}
			if ($read -and $text -match 'Game thread: the first tick ran' -and $text -match 'Game data loaded') { $state = 'up'; break }
		}
	} finally {
		foreach ($k in $was.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) }
		Restore-ModIni
	}
	$twin = (Read-Shared $twinLog).Trim() -replace "`r?`n", '; '
	Write-Host "game $n`: $state, $([int]((Get-Date) - $began).TotalSeconds) s after the start; one-window check: $(if ($twin) { $twin } else { 'the test plugin said nothing (see skse64.log)' })"
	if ($state -ne 'up') { return 1 }
	return 0
}

function Stop-Game([int]$n) {
	$p = Game-Of $n
	if (-not $p) { Write-Host "game $n does not run"; return 0 }
	$handle = $p.Handle  # held, so the exit code can be read after
	$said = Ask $n 'console qqq'
	if ($p.WaitForExit(60000)) {
		$crash = @(Get-ChildItem -LiteralPath (Skse-Of $n) -Filter 'crash-*' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $p.StartTime })
		Write-Host "game $n quit, exit code $($p.ExitCode)$(if ($crash.Count) { ", with a crash log: $($crash[-1].Name)" })"
		Remove-Item -LiteralPath (Join-Path (Home-Of $n) 'game.txt') -Force
		if ($crash.Count) { return 1 }
		return 0
	}
	Write-Host "game $n did not quit in 60 s after qqq ($said): stopped, as this script started it"
	$p.Kill(); [void]$p.WaitForExit(10000)
	Remove-Item -LiteralPath (Join-Path (Home-Of $n) 'game.txt') -Force
	return 1
}

[void](New-Item -ItemType Directory -Force $Root)
$numbers = if ($Which -eq 'all') { 1, 2 } else { @([int]$Which) }
$code = 0
switch ($Action) {
	'start' {
		if (-not (Test-Path -LiteralPath $ini)) { Write-Host "no $ini`: install the mod first"; exit 2 }
		foreach ($n in $numbers) { $code = Start-Game $n; if ($code) { break } }
	}
	'stop' {
		foreach ($n in $numbers) { $c = Stop-Game $n; if ($c) { $code = $c } }
		Restore-ModIni
		if (-not (Game-Of 1) -and -not (Game-Of 2)) {
			Start-Sleep -Seconds 1
			if (-not (Remove-Twin)) { Write-Host "SkyrimCoopTwin.dll could not be taken out of the plugins folder: run stop again"; $code = 1 }
		}
	}
	'status' {
		foreach ($n in $numbers) { $p = Game-Of $n; Write-Host "game $n`: $(if ($p) { "runs, process $($p.Id), dev channel 127.0.0.1:$(Port-Of $n)" } else { 'does not run' }), files in $(Skse-Of $n)" }
	}
	'env' {
		"`$env:SKYRIMCOOP_DEV_PORT = '$(Port-Of 1)'; `$env:SKYRIMCOOP_DEV_TOKEN = '$(Join-Path (Skse-Of 1) 'SkyrimCoop_dev.token')'"
		"`$env:SKYRIMCOOP_DEV_PORT2 = '$(Port-Of 2)'; `$env:SKYRIMCOOP_DEV_TOKEN2 = '$(Join-Path (Skse-Of 2) 'SkyrimCoop_dev.token')'"
	}
}
exit $code
