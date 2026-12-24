# Starts Skyrim through SKSE on this machine and waits until the plugin is up, with nobody at the keyboard. Run on that
# machine (start.sh runs it on the host, and over ssh on the VM with -ViaTask).
#
#   start.ps1 -Game <game folder> [-Cell <cell>] [-NoAudio] [-WaitSeconds 240] [-ViaTask <in-vm-run.ps1>]
#   start.ps1 -RestoreIni          puts Skyrim.ini back as it was before a start with -Cell
#   start.ps1 -SoundOnly -IniPath <file> [-NoAudio]   only the sound's setting, in that ini (selftest-sound.ps1)
#
# - The game is started with skse64_loader.exe from the game folder (SKSE 2.2.3 and later need no Steam loader; Steam
#   must be running and signed in). A start without Steam gets no Steam in the game, and the first test then fails.
# - -Cell loads a cell from the main menu with no character creation: Skyrim runs Skyrim.ini [General]
#   sStartingConsoleCommand at the main menu, so "coc <cell>" there is what typing it in the console would be. Without
#   -Cell the game stays at the main menu, which is enough for the Steam test. Skyrim.ini is backed up before the key
#   is set (*.skyrimcoop-before-start) and put back by -RestoreIni, or by the next start without -Cell.
# - The sound is on, as a player's is: the rig's VM has a sound device (a virtual cable). -NoAudio turns it off
#   (Skyrim.ini [Audio] bEnableAudio=0) for a machine whose game dies on its audio thread seconds after the start (a null
#   call, no plugin frame), as the VM's did while it had no device. The first time it is set the ini is backed up as
#   *.skyrimcoop-before-noaudio, and that backup marks the 0 as ours: a start without -NoAudio then puts the setting
#   back as the backup has it (on, when it does not say). A 0 with no such backup is the user's own, and stays. The
#   backup is kept: a run's restore puts the ini back byte for byte, our 0 with it. Both are done before -Cell's backup.
# - A game that dies in its first 60 s with a new crash log whose call stack has no SkyrimCoop frame is started once
#   more, and the retry and the crash log's name are said. Two such deaths in a row end the start (the rig's circuit
#   breaker): a game that can't start is the rig's to fix, not a test's to retry.
# - -ViaTask: an ssh session cannot show a window, so on the VM the loader is started on the logged-in desktop by the
#   rig's scheduled-task helper (F4Multiplayer's in-vm-run.ps1).
# - Done when SkyrimCoop.log is new and says "Game data loaded" and the tick ran; the log's last lines are shown.
param(
	[string]$Game = '',
	[string]$Cell = '',
	[switch]$NoAudio,
	[int]$WaitSeconds = 240,
	[string]$ViaTask = '',
	[switch]$RestoreIni,
	[switch]$SoundOnly,
	[string]$IniPath = ''
)
$ErrorActionPreference = 'Stop'

$documents = [Environment]::GetFolderPath('MyDocuments')
if (-not $documents) {
	# a Linux runner has none: -SoundOnly works on the ini it is given, the rest is for Windows
	if (-not $SoundOnly) { throw 'No Documents folder: the game keeps its ini and logs there' }
	$documents = [IO.Path]::GetTempPath()
}
$myGames = Join-Path $documents 'My Games\Skyrim Special Edition'
$skyrimIni = Join-Path $myGames 'Skyrim.ini'
if ($SoundOnly) {
	if (-not $IniPath) { throw '-SoundOnly takes -IniPath' }
	$skyrimIni = $IniPath
}
$before = "$skyrimIni.skyrimcoop-before-start"
$beforeNoAudio = "$skyrimIni.skyrimcoop-before-noaudio"
$skse = Join-Path $myGames 'SKSE'
$log = Join-Path $skse 'SkyrimCoop.log'
$skseLog = Join-Path $skse 'skse64.log'
$EARLY_SECONDS = 60

function Restore-Ini {
	if (Test-Path -LiteralPath $before) {
		Move-Item -LiteralPath $before -Destination $skyrimIni -Force
		'Skyrim.ini put back as it was before the start with -Cell'
	}
}

# Sets a_key=a_value in section a_section of Skyrim.ini (adding the section if missing); true when the file changed.
function Set-IniKey([string]$a_section, [string]$a_key, [string]$a_value) {
	$lines = [System.Collections.Generic.List[string]]::new([IO.File]::ReadAllLines($skyrimIni))
	$at = $lines.FindIndex([Predicate[string]] { param($l) $l -match "^\s*\[$([regex]::Escape($a_section))\]\s*$" })
	if ($at -lt 0) { $lines.Add("[$a_section]"); $at = $lines.Count - 1 }
	$end = $lines.FindIndex($at + 1, [Predicate[string]] { param($l) $l -match '^\s*\[' })
	if ($end -lt 0) { $end = $lines.Count }
	for ($i = $at + 1; $i -lt $end; $i++) {
		if ($lines[$i] -match "^\s*$([regex]::Escape($a_key))\s*=\s*(.*?)\s*$") {
			if ($Matches[1] -eq $a_value) { return $false }
			$lines[$i] = "$a_key=$a_value"
			[IO.File]::WriteAllLines($skyrimIni, $lines, [Text.Encoding]::Default)
			return $true
		}
	}
	$lines.Insert($at + 1, "$a_key=$a_value")
	[IO.File]::WriteAllLines($skyrimIni, $lines, [Text.Encoding]::Default)
	return $true
}

# a_key's value in section a_section of an ini file; $null when it is not there.
function Get-IniKey([string]$a_path, [string]$a_section, [string]$a_key) {
	$in = $false
	foreach ($line in [IO.File]::ReadAllLines($a_path)) {
		if ($line -match '^\s*\[(.*)\]\s*$') { $in = $Matches[1] -eq $a_section; continue }
		if ($in -and $line -match "^\s*$([regex]::Escape($a_key))\s*=\s*(.*?)\s*$") { return $Matches[1] }
	}
	return $null
}

# The sound's setting for this start (-NoAudio, above), and what was done, said.
function Set-Sound {
	if ($NoAudio) {
		if (-not (Test-Path -LiteralPath $beforeNoAudio)) { Copy-Item -LiteralPath $skyrimIni -Destination $beforeNoAudio }
		if (Set-IniKey 'Audio' 'bEnableAudio' '0') { 'Skyrim.ini: the sound turned off for this start, as asked ([Audio] bEnableAudio=0)' } else { 'Skyrim.ini: the sound is off already, as asked ([Audio] bEnableAudio=0)' }
		return
	}
	$now = Get-IniKey $skyrimIni 'Audio' 'bEnableAudio'
	if ($now -ne '0') { 'Skyrim.ini: the sound is on'; return }
	if (-not (Test-Path -LiteralPath $beforeNoAudio)) { 'Skyrim.ini: the sound is OFF by a setting that is not ours ([Audio] bEnableAudio=0, no *.skyrimcoop-before-noaudio): left as it is'; return }
	$was = Get-IniKey $beforeNoAudio 'Audio' 'bEnableAudio'
	if ($was -eq '0') { 'Skyrim.ini: the sound is OFF, and was before an earlier start of ours turned it off: left as it is'; return }
	if ($null -eq $was) { $was = '1' }
	Set-IniKey 'Audio' 'bEnableAudio' $was | Out-Null
	"Skyrim.ini: the sound turned back on ([Audio] bEnableAudio=$was; an earlier start of ours had turned it off)"
}

# The call stack of a crash log, without the module list (which always names SkyrimCoop.dll).
function Get-CrashStack([string]$a_path) {
	$text = Get-Content -LiteralPath $a_path -Raw
	if ($text -match '(?s)CALL STACK[^\n]*\n(.*?)\n\s*REGISTERS:') { return $Matches[1] }
	return ($text -split 'MODULES:')[0]
}

if ($SoundOnly) { Set-Sound; exit 0 }

if ($RestoreIni) {
	if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) { throw 'Skyrim is running: the game writes Skyrim.ini as it quits; stop it first' }
	Restore-Ini
	exit 0
}

$loader = Join-Path $Game 'skse64_loader.exe'
if (-not (Test-Path -LiteralPath $loader)) { throw "No skse64_loader.exe in '$Game' (install.sh first)" }
if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) { throw 'Skyrim is running already' }
if (Get-Process Fallout4 -ErrorAction SilentlyContinue) { throw 'Fallout 4 is running: one game at a time' }
if (-not (Get-Process steam -ErrorAction SilentlyContinue)) { throw 'Steam is not running: start it (signed in) first' }
if (-not (Test-Path -LiteralPath $skyrimIni)) { throw "No ${skyrimIni}: run firststart.ps1 first" }

# Into the ini the game is left with, not a -Cell start's changed copy: that is put back first.
Restore-Ini
Set-Sound

if ($Cell) {
	if ($Cell -notmatch '^[A-Za-z0-9_]+$') { throw "'$Cell' is not a cell's editor id" }
	if (-not (Test-Path -LiteralPath $before)) { Copy-Item -LiteralPath $skyrimIni -Destination $before }
	$lines = [System.Collections.Generic.List[string]]::new()
	foreach ($line in [IO.File]::ReadAllLines($skyrimIni)) { if ($line -notmatch '^\s*sStartingConsoleCommand\s*=') { $lines.Add($line) } }
	$general = $lines.FindIndex([Predicate[string]] { param($l) $l -match '^\s*\[General\]\s*$' })
	if ($general -lt 0) { $lines.Insert(0, '[General]'); $general = 0 }
	$lines.Insert($general + 1, "sStartingConsoleCommand=coc $Cell")
	[IO.File]::WriteAllLines($skyrimIni, $lines, [Text.Encoding]::Default)
	"Skyrim.ini: sStartingConsoleCommand=coc $Cell"
}

for ($attempt = 1; ; $attempt++) {
	$started = Get-Date
	"launching $loader"  # start.sh reads it: from here on the game that runs is the rig's own. A refusal comes before it
	if ($ViaTask) {
		& $ViaTask -Name "SkyrimCoop-Game-$(Get-Date -Format HHmmss)" -Exe $loader
	} else {
		Start-Process -FilePath $loader -WorkingDirectory $Game | Out-Null
		"started $loader"
	}

	$deadline = $started.AddSeconds($WaitSeconds)
	$state = 'no game process yet'
	$seen = $false
	while ((Get-Date) -lt $deadline) {
		Start-Sleep -Seconds 3
		$game = Get-Process SkyrimSE -ErrorAction SilentlyContinue
		if (-not $game) {
			if ($seen) { $state = 'the game quit'; break }
			$state = 'no SkyrimSE process'; continue
		}
		$seen = $true
		if (-not (Test-Path -LiteralPath $log) -or (Get-Item -LiteralPath $log).LastWriteTime -lt $started) { $state = 'the game runs; no new SkyrimCoop.log (SKSE did not load the plugin yet, or refused it: see skse64.log)'; continue }
		$text = Get-Content -LiteralPath $log -Raw
		if ($text -match 'Not loaded\.') { $state = 'the plugin refused to load (its log says why)'; break }
		if ($text -notmatch 'Game data loaded') { $state = 'the plugin is loaded; the game data is not yet'; continue }
		if ($text -notmatch 'Game thread: the first tick ran') { $state = 'game data loaded; the tick has not run yet'; continue }
		$state = 'up'
		if ($Cell) { Start-Sleep -Seconds 20 }  # the cell's load, after the menu; its end has no line of ours yet
		break
	}
	"state: $state ($([int]((Get-Date) - $started).TotalSeconds) s after the start)"
	if ($state -eq 'up' -or (Get-Process SkyrimSE -ErrorAction SilentlyContinue)) { break }

	# Did it die early, in a crash that isn't ours?
	$crash = Get-ChildItem -LiteralPath $skse -Filter 'crash-*.log' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $started } |
		Sort-Object LastWriteTime | Select-Object -Last 1
	if (-not $crash) { break }
	$after = [int]($crash.LastWriteTime - $started).TotalSeconds
	$stack = Get-CrashStack $crash.FullName
	$ours = $stack -match 'SkyrimCoop'
	$sound = ''
	if (-not $NoAudio -and -not $ours -and $after -le $EARLY_SECONDS) {
		$sound = if ($stack -match '(?i)xaudio|x3daudio|audioses|mmdevapi') { 'IT DIED ON ITS AUDIO THREAD (its call stack names the audio library): VM_NO_AUDIO=1 starts the VM with its sound off, for this round' } else { 'its sound was on; if this goes on, VM_NO_AUDIO=1 starts the VM with its sound off, for one round' }
	}
	if ($after -gt $EARLY_SECONDS -or $ours) {
		"the game crashed $after s after the start: $($crash.Name)$(if ($ours) { ', with a SkyrimCoop frame in its call stack' })"
		break
	}
	if ($sound) { $sound }
	if ($attempt -ge 2) {
		"the game died again $after s after the start ($($crash.Name), no SkyrimCoop frame): two in a row, stopping (circuit breaker; the rig needs looking at)"
		break
	}
	"the game died $after s after the start ($($crash.Name), no SkyrimCoop frame in its call stack): starting it once more"
	Start-Sleep -Seconds 5
}
if (Test-Path -LiteralPath $skseLog) { 'skse64.log, its last lines:'; Get-Content -LiteralPath $skseLog | Select-Object -Last 6 | ForEach-Object { "  $_" } }
if (Test-Path -LiteralPath $log) { 'SkyrimCoop.log, its last lines:'; Get-Content -LiteralPath $log | Select-Object -Last 15 | ForEach-Object { "  $_" } }
if ($state -ne 'up') { exit 1 }
