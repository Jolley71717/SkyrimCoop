# rolls.ps1 -Bin <folder> [-Game <game folder>] [-Old] [-Out <folder>]
# The fast lane of the shared enemy rolls (docs/DESIGN.md, "Shared enemy rolls"): a real game started twice into one session
# that goes on between (the local server and a bot of another level keep it up), so the same cell is rolled by two games,
# each with a new world and a player of another level; and once the session is over, the same cell played alone.
# fastlane.ps1 reads scenarios for a game that is running; this one starts and ends the game itself, for its plugins.
#
# -Bin   SkyrimCoop.dll (which must be the one installed), SkyrimCoopServer.exe and SkyrimCoopBot.exe, all of one build
# -Old   a build from before protocol 49 (0.3.0): it has no `level` and no `rolls`, so what those say is not asked. Its checks
#        of what stands in the cell are the same ones, and are to FAIL: that is the lane's proof. Such a build cannot keep
#        achievements from the user either and this script sets our player's level, so it is stopped before anything is done
#
# What stands in the cell is read in a way every version has: each pick of the lane's own list carries as much gold as its
# number (tools/fastlane/rollsplugin.cs, which writes the lane's two plugins from the game's own files).
#
# Before it: no game running, Steam up, bDevChannel = true, bSteam = false and no password in SkyrimCoop.ini. It adds
# SCRolls.esp and SCRollsChange.esp to the game's Data and to Plugins.txt and takes both out again, Plugins.txt back byte
# for byte. It loads no save, writes none and deletes none: an autosave
# the game makes of these worlds meanwhile is named at the end and left where it is.
#
# Exit code: 0 every check passed, 1 a FAIL, 2 the lane did not run to its end, or was NOT JUDGED: a game that does not say it
# leaves Steam alone and keeps achievements from the user (lib.ps1, Get-GuardFault).
param(
	[Parameter(Mandatory = $true)][string]$Bin,
	[string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Skyrim Special Edition',
	[switch]$Old,
	[string]$Out = (Join-Path ([IO.Path]::GetTempPath()) "SkyrimCoop-rolls-$PID"),
	[int]$Port = 27790
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'lib.ps1')
[void](New-Item -ItemType Directory -Force $Out)
$data = Join-Path $Game 'Data'
$pluginsTxt = Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition\Plugins.txt'
$saves = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition\Saves'
$OURS = 'SCRolls.esp', 'SCRollsChange.esp'
$LEVELS = 1, 2, 4, 6, 8, 12, 16, 20, 24, 30  # the picks' own levels, as rollsplugin.cs has them
$EACH = 8
$script:fails = 0; $script:passes = 0

function Judge([bool]$ok, [string]$what, [string]$seen) {
	if ($ok) { $script:passes++; Write-Host "  PASS  $what`: $seen" -ForegroundColor Green }
	else { $script:fails++; Write-Host "  FAIL  $what`: $seen" -ForegroundColor Red }
}
# Run a command until its answer fits, or the time is over: the last answer.
function Until([string]$command, [string]$pattern, [int]$seconds) {
	$deadline = (Get-Date).AddSeconds($seconds)
	do { $said = Dev $command; if ($said -match $pattern) { return $said }; Start-Sleep -Milliseconds 700 } while ((Get-Date) -lt $deadline)
	return $said
}
function Need([string]$command, [string]$pattern, [int]$seconds, [string]$what) {
	$said = Until $command $pattern $seconds
	if ($said -notmatch $pattern) { throw "$what`: $command said: $said" }
	return $said
}
function Say-Console([string]$line) { $said = Dev "console $line"; if ($said -ne 'ran') { throw "console $line`: $said" } }
# Into a cell by its editor id, and there: our player's 3D up, no loading screen.
function Enter-Cell([string]$name, [string]$id) {
	Say-Console "coc $name"
	[void](Need 'where' "cell=$id .*menus=(none|HUD_Menu)(\s|$)" 120 "into $name")
	[void](Need 'describe player' '\b3d=1\b' 30 "our player in $name")
	Start-Sleep -Seconds 4  # the cell's actors get their processes
}
function Start-Game([string[]]$plugins) {
	[IO.File]::WriteAllBytes($pluginsTxt, $script:pluginsWere)
	$tail = [Text.Encoding]::ASCII.GetString($script:pluginsWere, [Math]::Max(0, $script:pluginsWere.Length - 1), [Math]::Min(1, $script:pluginsWere.Length))
	[IO.File]::AppendAllText($pluginsTxt, $(if ($tail -eq "`n") { '' } else { "`r`n" }) + (($plugins | ForEach-Object { "*$_`r`n" }) -join ''))
	& (Join-Path $PSScriptRoot '..\rig\start.ps1') -Game $Game *>&1 | Out-File (Join-Path $Out 'start.txt') -Append
	$script:mine = Get-Process SkyrimSE -ErrorAction SilentlyContinue
	if (-not $script:mine) { throw "the game did not start: $(Join-Path $Out 'start.txt')" }
	Start-Sleep -Seconds 8
	$why = Open-Dev
	if ($why) { throw $why }
	$why = Get-GuardFault $false | Select-Object -Last 1  # each start is another game: asked before anything is done with it
	if ($why) { throw "NOT JUDGED, nothing was done with this game: $why" }
	foreach ($one in $plugins) { if ((Dev "forms place $one") -notmatch 'full:') { throw "$one is not loaded: $(Dev "forms place $one")" } }
	$found = Dev 'forms find SCRolls.esp 900'
	if ($found -notmatch '\b([0-9A-Fa-f]{2})000900\b') { throw "the lane's cell: $found" }
	$script:own = $Matches[1].ToUpperInvariant()
}
function Stop-Game([string]$tag) {
	if (-not $script:mine) { return }
	[void](Dev 'log flush')
	$log = Dev 'log path'
	if (Test-Path -LiteralPath $log) { Copy-Item -LiteralPath $log (Join-Path $Out "game-$tag.log") -Force }
	[void](Dev 'console qqq')
	$script:mine | Wait-Process -Timeout 60 -ErrorAction SilentlyContinue
	if (Get-Process -Id $script:mine.Id -ErrorAction SilentlyContinue) { Write-Host '  the game this lane started did not quit in 60 s: stopped'; Stop-Process -Id $script:mine.Id -Force }
	$script:mine = $null
	Start-Sleep -Seconds 3
}
# A world of its own with our player at a level, no fight, no harm.
function New-World([int]$level) {
	Say-Console 'coc RiverwoodSleepingGiantInn'
	[void](Need 'where' 'cell=[0-9A-F]{8} world=0+ .*menus=(none|HUD_Menu)(\s|$)' 120 'into the inn')
	[void](Need 'describe player' '\b3d=1\b' 30 'our player in the inn')
	[void](Stop-Encounters)
	Say-Console "player.setlevel $level"; Say-Console 'tgm'; Say-Console 'tcai'
}
function Join-Session([int]$level) {
	if ((Dev "session join 127.0.0.1:$Port") -like 'error*') { throw 'session join' }
	[void](Need 'session status' 'welcomed=1' 30 'into the session')
	if (-not $Old) { [void](Need 'rolls' "level=$level " 15 "the session's level") } else { Start-Sleep -Seconds 4 }
}
# The bot's level, and that it said it.
function Bot-Level([int]$level) {
	if ($Old) { return }
	[void]$bot.Say("rolllevel $level")
	Start-Sleep -Seconds 1
	if ((Read-Text (Join-Path $Out 'bot.log')) -notmatch "(?m)^\S*\s*do rolllevel $level\b") { throw "the bot did not take 'rolllevel $level': $(Join-Path $Out 'bot.log')" }
}
function Ref([int]$number) { return '{0}{1:X6}' -f $script:own, $number }
# Which pick each of the lane's own levelled NPCs is, by the gold it carries.
function Read-Picks([string]$tag) {
	$picks = [ordered]@{}
	foreach ($first in 0xA00, 0xA10) {
		for ($i = 0; $i -lt $EACH; $i++) {
			$ref = Ref ($first + $i)
			$said = Until "loot inv $ref" '0000000F:(\d+)' 10
			if ($said -notmatch '0000000F:(\d+)') { throw "$ref carries no gold, so what it was rolled as is not known: $said" }
			$picks[$ref] = [int]$Matches[1]
		}
	}
	$held = Ref 0xA30
	$said = Until "loot inv $held" '0000000F:(\d+)' 10
	if ($said -notmatch '0000000F:(\d+)') { throw "$held carries no gold: $said" }
	$picks[$held] = [int]$Matches[1]
	Write-Host "  $tag`: $(($picks.Values) -join ' ')"
	return $picks
}
# The base game's levelled bandits by the record each was rolled as (`rolls list`: from protocol 49 on).
function Read-Bandits([string]$tag) {
	$list = Dev 'rolls list'
	$bandits = [ordered]@{}
	for ($i = 0; $i -lt $EACH; $i++) {
		$ref = Ref (0xA20 + $i)
		if ($list -notmatch "\b$ref`:([0-9A-F]{8}):") { throw "$ref is not in: $list" }
		$bandits[$ref] = $Matches[1]
	}
	Write-Host "  $tag, the base game's: $(($bandits.Values) -join ' ')"
	return $bandits
}
# Those of the cell that are on the list of what a session rolled above our level (`rolls list` marks them with a +).
function Read-Noted {
	return @([regex]::Matches((Dev 'rolls list'), '\b([0-9A-F]{8}):[0-9A-F]{8}:\d+\+') | ForEach-Object { $_.Groups[1].Value })
}
# The game's log from a place in it, and that place.
function Log-Size { [void](Dev 'log flush'); return (Get-Item -LiteralPath (Dev 'log path')).Length }
function Read-Log([long]$from) { [void](Dev 'log flush'); return (Read-Text (Dev 'log path') $from) }
function Same($a, $b) { return @($a.Keys | Where-Object { $a[$_] -ne $b[$_] }).Count }
function Level-Of([int]$pick) { return $LEVELS[$pick - 1] }

$server = $null; $bot = $null; $script:mine = $null; $script:killed = $null; $script:pluginsWere = $null; $began = Get-Date; $done = $false
try {
	if (Get-Process SkyrimSE, Fallout4 -ErrorAction SilentlyContinue) { throw 'a game is running' }
	foreach ($file in 'SkyrimCoop.dll', 'SkyrimCoopServer.exe', 'SkyrimCoopBot.exe') { if (-not (Test-Path (Join-Path $Bin $file))) { throw "no $file in $Bin" } }
	$installed = Join-Path $data 'SKSE\Plugins\SkyrimCoop.dll'
	if ((Get-FileHash $installed).Hash -ne (Get-FileHash (Join-Path $Bin 'SkyrimCoop.dll')).Hash) { throw "the installed SkyrimCoop.dll is not $Bin's" }
	foreach ($one in $OURS) { if (Test-Path (Join-Path $data $one)) { throw "$one is in the game's Data already: left by another run?" } }
	Add-Type -Language CSharp -ReferencedAssemblies System.Core -TypeDefinition ((Get-Content -Raw (Join-Path $PSScriptRoot '..\questscan.cs')) + "`n" +
		((Get-Content -Raw (Join-Path $PSScriptRoot 'rollsplugin.cs')) -replace '(?m)^using .*$', ''))
	$script:pluginsWere = [IO.File]::ReadAllBytes($pluginsTxt)
	[RollsPlugin]::Write($data, $data)

	$server = [FastLaneChild]::Start((Join-Path $Bin 'SkyrimCoopServer.exe'), "--port $Port --loopback-only", (Join-Path $Out 'server.log'))
	Start-Sleep -Seconds 1
	# with a load order, as every game has: beside a bot that names none, the server turns the game away as one with other plugins
	$bot = [FastLaneChild]::Start((Join-Path $Bin 'SkyrimCoopBot.exe'), "--server 127.0.0.1:$Port --name Bot --plugins Skyrim.esm --cell 0 --worldspace 0000003C --x 0 --y 0 --z 0 --live 1", (Join-Path $Out 'bot.log'))
	Start-Sleep -Seconds 2
	if ((Read-Text (Join-Path $Out 'bot.log')) -notmatch 'welcomed as player') { throw 'the bot is not in the session' }
	[void]$bot.Say('')  # Windows PowerShell puts a byte-order mark before the first line: on its own, not on a verb

	Write-Host "1. the first game: our player is level 8, the friend 40"
	Bot-Level 40
	Start-Game @('SCRolls.esp')
	New-World 8
	Join-Session 24
	Enter-Cell 'SCRollsCell' "$($script:own)000900"
	$first = Read-Picks 'first game'
	$high = @($first.Values | Where-Object { (Level-Of $_) -gt 9 }).Count
	Judge ($high -ge 1) 'enemies are of the session''s level (24), not our player''s (8)' "$high of $($first.Count) picks are of a level above 9"
	$kinds = @($first.Values | Sort-Object -Unique).Count
	Judge ($kinds -ge 3) 'they are rolled, not all one' "$kinds different picks"
	if (-not $Old) { $bandits = Read-Bandits 'first game' }

	Write-Host '2. what the session made harder, once it is over'
	$harder = @($first.Keys | Where-Object { (Level-Of $first[$_]) -gt 9 -and $_ -ne (Ref 0xA30) })
	$dead = $harder | Select-Object -First 1; $touched = $harder | Select-Object -Skip 1 -First 1
	if ($harder.Count -ge 2) {
		Say-Console "$dead.kill"
		[void](Need "describe $dead" '\bdead=1\b' 10 'one of them killed')
		$script:killed = $dead
		Say-Console 'player.additem F 5'
		if ((Dev "loot put $touched F 1") -like 'error*') { throw "a coin given to $touched" }
		if (-not $Old) { $said = Until "rolls ref $touched" 'touched=1' 10; Judge ($said -match 'harder=1 touched=1') 'one our player gave a coin is noted' $said }
	}
	if (-not $Old) { $noted = @(Read-Noted); $from = Log-Size }
	Enter-Cell 'RiverwoodSleepingGiantInn' '[0-9A-F]{8}'
	[void](Dev 'session leave')
	[void](Need 'session status' 'role=none' 15 'out of the session')
	Start-Sleep -Seconds 3
	Enter-Cell 'SCRollsCell' "$($script:own)000900"
	if ($harder.Count -lt 2) { Judge $false 'what a session made harder is put back' "only $($harder.Count) were harder: nothing to judge" }
	else {
		$alone = Read-Picks 'alone again'
		foreach ($kind in @(@{ First = 0xA00; What = 'with the Respawn flag' }, @{ First = 0xA10; What = 'without it' })) {
			$these = @($harder | Where-Object { $n = [Convert]::ToInt32($_.Substring(2), 16); $n -ge $kind.First -and $n -lt $kind.First + $EACH -and $_ -ne $dead -and $_ -ne $touched })
			if (-not $these.Count) { Write-Host "  no pick of a level above ours $($kind.What) but the dead and the given-to: the log's word below is all there is"; continue }
			$left = @($these | Where-Object { (Level-Of $alone[$_]) -gt 9 })
			Judge ($left.Count -eq 0) "in a zone that never resets, those $($kind.What) are of our player's level again" "$($these.Count) were harder, $($left.Count) still are"
		}
		Judge ((Dev "describe $dead") -match '\bdead=1\b' -and $alone[$dead] -eq $first[$dead]) 'the dead one stays dead, and who it was' "$dead pick $($first[$dead]) then, $($alone[$dead]) now"
		Judge ($alone[$touched] -eq $first[$touched] + 1) 'the one our player gave a coin is left as it was, coin and all' "$($first[$touched]) gold then, $($alone[$touched]) now"
		$held = Ref 0xA30
		Judge ($alone[$held] -eq $first[$held]) 'the one a quest holds is left as it was' "pick $($first[$held]) then, $($alone[$held]) now"
		if (-not $Old) {
			# Who was put back is the game's log's word, one line each: a new roll at our player's level can give the pick that stood
			# there before, and whether the cell was let go of can't be asked of a reference that stays known.
			$log = Read-Log $from
			$backs = @([regex]::Matches($log, '\b([0-9A-F]{8}) was rolled above our level in a session: brought back') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
			$stay = @($dead, $touched, $held)
			$due = @($noted | Where-Object { $stay -notcontains $_ })
			$missed = @($due | Where-Object { $backs -notcontains $_ })
			$wrong = @($backs | Where-Object { $stay -contains $_ })
			Judge ($due.Count -ge 1 -and $missed.Count -eq 0 -and $wrong.Count -eq 0) 'the plugin put back every one on the list but the dead, the given-to and the quest''s' "$($noted.Count) were on it, $($backs.Count) put back; missed: $($missed -join ' '); put back though they should stay: $($wrong -join ' ')"
			$heldSaid = Dev "rolls ref $held"
			Judge ((Level-Of $first[$held]) -le 9 -or $heldSaid -match 'harder=1') 'the quest''s was on the list, and passed over' $heldSaid
		}
	}
	Stop-Game 'first'

	Write-Host '3. a second game in the same session: a new world, our player level 30, and a plugin that changes a list of the base game'
	Bot-Level 18
	Start-Game $OURS
	New-World 30
	Join-Session 24
	Enter-Cell 'SCRollsCell' "$($script:own)000900"
	$second = Read-Picks 'second game'
	$apart = @($first.Keys | Where-Object { $_ -ne $script:killed -and $first[$_] -ne $second[$_] })
	Judge ($apart.Count -eq 0) 'both games met the same enemies, of a list a plugin adds' "$($apart.Count) of $($first.Count) differ $($apart -join ' ')"
	if ($script:killed) {
		$body = Until "describe $script:killed" '\bdead=1\b' 15
		Judge ($body -match '\bdead=1\b' -and $second[$script:killed] -eq $first[$script:killed]) 'one killed before this game came lies here as the one it was' "$script:killed pick $($first[$script:killed]) then, $($second[$script:killed]) now$(if ($body -notmatch '\bdead=1\b') { ', and it lives' })"
	}
	if (-not $Old) {
		$banditsNow = Read-Bandits 'second game'
		$apart = Same $bandits $banditsNow
		Judge ($apart -eq 0) 'and of a list this game alone has changed' "$apart of $EACH differ"
		$said = Dev 'rolls'
		# Its own dice gave the plugin's list alike, so only the changed list's were taken from the session.
		Judge ($said -match "\brolled=(\d+) took=(\d+) " -and [int]$Matches[1] -ge $first.Count + $EACH -and [int]$Matches[2] -eq $EACH) 'by its own dice where the lists are alike, by the session''s word where not' $said
	}
	Stop-Game 'second'
	$done = $true
} catch {
	Write-Host "  STOPPED  $($_.Exception.Message)" -ForegroundColor Red
} finally {
	Stop-Game 'last'
	if ($bot) { $bot.Close() }
	if ($server) { $server.Close() }
	if ($script:pluginsWere) {
		[IO.File]::WriteAllBytes($pluginsTxt, $script:pluginsWere)
		foreach ($one in $OURS) { $path = Join-Path $data $one; if (Test-Path $path) { Remove-Item -LiteralPath $path -Force } }
		Get-ChildItem $saves -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $began } | ForEach-Object { Write-Host "  a save the game wrote meanwhile, left there: $($_.Name)" }
	}
}
Write-Host "ROLLS $(if (-not $done) { 'STOPPED' } elseif ($script:fails) { 'FAIL' } else { 'PASS' }): $($script:passes) passed, $($script:fails) failed; logs in $Out"
if (-not $done) { exit 2 }
if ($script:fails) { exit 1 }
exit 0
