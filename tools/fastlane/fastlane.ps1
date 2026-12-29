# The fast lane: a feature tested on this one PC in minutes, with no rig. A local SkyrimCoopServer, the real game you have
# running (as one player), and SkyrimCoopBot as the friend (the other player), driven by a scenario in tools/fastlane/*.lane.
# Ported from F4Multiplayer's tools/fastlane.ps1 (the same format and verdicts, docs/FASTLANE.md there and here); what
# differs is Skyrim's: the exes, the dev channel's port and token, and the dev commands it sends (below).
#
#   tools\fastlane\fastlane.ps1 smoke                       # tools\fastlane\smoke.lane
#   tools\fastlane\fastlane.ps1 tools\fastlane\swim.lane    # a scenario by its path
#   tools\fastlane\fastlane.ps1 smoke -NoGame               # the bot and server checks only, even with a game up
#   tools\fastlane\fastlane.ps1 smoke -Check                # read the scenario and say what it would do; starts nothing
#   tools\fastlane\fastlane.ps1 heal -GoTo 'cow Tamriel -4 -6'   # from the main menu or the world: there first, encounters off
#   tools\fastlane\fastlane.ps1 smoke -Quit                 # the last lane of a game: it is quit with the friends still there, and judged
#   [-Port N] [-Mode releasedbg] [-KeepLogs]
#   tools\fastlane\selftest.ps1                             # the runner against a faked game (no game started)
#
# What it does:
#   1. starts SkyrimCoopServer.exe on 127.0.0.1 (a free port unless -Port, --loopback-only);
#   2. looks for the game: its dev channel (bDevChannel = true in SkyrimCoop.ini; port 7791, the token
#      SkyrimCoop_dev.token in Documents\My Games\Skyrim Special Edition\SKSE; SKYRIMCOOP_DEV_PORT and
#      SKYRIMCOOP_DEV_TOKEN name others) answering `where` with the player in the world. Found, it takes the game out of
#      any session (`session leave`), points it at the server (`session join 127.0.0.1:<port>`) and waits for
#      `session status` to say welcomed=1; the content hash the game said hello with (its log: "load order XXXXXXXX")
#      is the bot's. Not found, every line that needs the game is SKIP and says so;
#   3. runs the scenario's steps, printing PASS, FAIL or SKIP for each check;
#   4. stops the bots and the server, and takes the game out of the session (`session leave`).
# The game is never started by this script: start it, load a save, then run the lane. A lane with `menu` before its first
# step wants the game at its main menu instead, in no session, and says itself what the game joins or hosts (`dev`), and
# the bot's --content-hash and --server (`log`): what is tested is the way from there into a new game.
# A lane that names game2 has a second real game in the session too (docs/FASTLANE.md, "Two games"): its dev channel is
# SKYRIMCOOP_DEV_PORT2 (7792) with the token SKYRIMCOOP_DEV_TOKEN2, as tools/fastlane/games.ps1 starts it.
# Before the first step the game's random encounters are switched off, and a lane is refused by name (exit 2) when one runs
# already or a menu is open (lib.ps1, Get-SceneFault). Before that, the game's archives must be whole (tools/archives.ps1).
#
# Before anything of the lane, the way to its place included, the game must say that it leaves Steam alone and that it keeps
# achievements from the user (lib.ps1, Get-GuardFault): otherwise NOT JUDGED, exit 4, and nothing was played. A lane that touches
# nothing that gives an achievement says so (`awards none -- why`) and is then played on a build that has no such command.
#
# Exit code: 0 when every check passed (with -NoGame, the game's own SKIPs allowed: the last line then says PARTIAL), 1 on a
# FAIL, 2 when the lane could not run or checked nothing (no build, a scenario that does not read or holds a check that
# could pass on nothing (proof.ps1), a server that did not start) or the save is not one for it (NOT JUDGED, need reply), 3 when nothing failed but checks were SKIPped (no game), 4 when
# the lane stopped half-way because its scene was gone (our player died, a save was loaded that it did not ask for, or its
# set-up was not there, or the lane itself is at fault: a bot at a place our player has left, a moveto to nothing) and the game still answers: one that is gone is a FAIL, 1, in every step.
#
# The scenario format is F4Multiplayer's rig plan's: one directive a line, '...' is one word ('' inside is one '),
# "-- <label>" ends a line with its name, $NAME is a value set before. docs/FASTLANE.md lists them.
[CmdletBinding(PositionalBinding = $false)]
param(
	[Parameter(Position = 0)][string]$Scenario = '',
	[int]$Port = 0,
	[string]$Mode = 'releasedbg',
	[string]$GoTo = '',
	[switch]$NoGame,
	[switch]$KeepLogs,
	[switch]$Quit,
	[switch]$Check,
	[string]$Sources = ''  # the self-test's: another tree to compare the build's age with
)

$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$laneDir = $PSScriptRoot

if (-not $Scenario) {
	Write-Host 'Usage: tools\fastlane\fastlane.ps1 <scenario> [-NoGame] [-Check] [-Quit] [-Port N] [-Mode releasedbg] [-KeepLogs]'
	Write-Host "Scenarios in $laneDir`:"
	Get-ChildItem $laneDir -Filter *.lane | ForEach-Object { Write-Host "  $($_.BaseName)" }
	exit 2
}
$path = $Scenario
if (-not (Test-Path $path)) { $path = Join-Path $laneDir "$Scenario.lane" }
if (-not (Test-Path $path)) { Write-Host "fastlane: no scenario $Scenario (looked for $path)"; exit 2 }
if ($Quit -and $NoGame) { Write-Host 'fastlane: -Quit is the end of a game: not with -NoGame'; exit 2 }

# A save the lane makes. One that a death is to load carries a name in the game's own shape (nine parts, the third the mark
# of a game with mods): the reload after a death reads that mark from the name (+159BBC0), and with mods loaded and no mark it
# asks "Do you wish to continue loading this save?" and waits (+627DE0). A console load does not ask.
$deathSave = 'Save1_0000[0-9A-F]{4}_1_4C616E65_SkyrimCoopLane[A-Za-z0-9]*_000001_2026010100000[0-9]_1_1'
$laneSave = "(?:SkyrimCoopLane[A-Za-z0-9]*|$deathSave)"

# ---- reading a scenario -----------------------------------------------------------------------------------------------------------------
# Words split on blanks, '...' one word taken as it is ('' inside it is one '): tools/rig/runplan.sh's tok. A ' opens a
# quote only at a word's start, so an apostrophe inside a word (a title's "player's") is a letter.
function Split-Words([string]$s) {
	$words = New-Object System.Collections.Generic.List[string]
	$w = ''; $q = $false; $have = $false
	for ($i = 0; $i -lt $s.Length; $i++) {
		$c = $s[$i]
		if ($q) {
			if ($c -eq "'") {
				if ($i + 1 -lt $s.Length -and $s[$i + 1] -eq "'") { $w += "'"; $i++ } else { $q = $false }
			} else { $w += $c }
		} elseif ($c -eq "'" -and -not $have) { $q = $true; $have = $true }
		elseif ($c -eq ' ' -or $c -eq "`t") { if ($have) { $words.Add($w) }; $w = ''; $have = $false }
		else { $w += $c; $have = $true }
	}
	if ($q) { return $null }
	if ($have) { $words.Add($w) }
	return , $words.ToArray()
}

# The rest of a line after a " -- " outside quotes is its label: runplan.sh's cut_label.
function Split-Label([string]$s) {
	$q = $false
	for ($i = 0; $i -lt $s.Length; $i++) {
		$c = $s[$i]
		# as Split-Words: a quote opens only at a word's start, and '' inside one is a letter
		if ($q -and $c -eq "'") { if ($i + 1 -lt $s.Length -and $s[$i + 1] -eq "'") { $i++ } else { $q = $false } }
		elseif (-not $q -and $c -eq "'" -and ($i -eq 0 -or $s[$i - 1] -match '\s')) { $q = $true }
		elseif (-not $q -and $i + 1 -lt $s.Length -and $s.Substring($i, 2) -eq '--' -and ($i -eq 0 -or $s[$i - 1] -match '\s') -and ($i + 2 -eq $s.Length -or $s[$i + 2] -match '\s')) {
			return @($s.Substring(0, $i), $s.Substring($i + 2).Trim())
		}
	}
	return @($s, '')
}

$SOURCE_RE = '^(game|game2|server|bot:[A-Za-z0-9_-]+)$'
$AIM_RE = '^([0-9A-Fa-f]{1,8}|name:.+|\$\{?[A-Z][A-Z0-9_]*\}?)$'
# A place's number: written, or a value set before (with something added).
$NUMBER_RE = '^(-?[0-9]+(\.[0-9]+)?|\$[A-Z][A-Z0-9_]*|\$\{[A-Z][A-Z0-9_]*([+-][0-9]+)?\})$'
# The tables `expect rules <ref> <table>` knows: the check that judges samples by it (tools/tla/tracecheck.ps1's words:
# -Rules lists its rules; exit 0 allowed, 1 refused, 2 unread, 3 too sparse) and the table it reads.
$RULE_TABLES = @{
	body = @{ Check = Join-Path $root 'tools\tla\tracecheck.ps1'; Table = Join-Path $root 'specs\tla\BodyTable.tla' }
}
# expect rules <ref> <table> [seconds] [skip <rule>]...: @{ Why; Seconds; Skip }, Why '' when it is well formed, its table
# is known and every rule skipped is one of that table's.
function Read-RulesLine([string[]]$t) {
	$out = @{ Why = ''; Seconds = 10; Skip = @() }
	$usage = 'expect rules wants <ref> <table> [seconds] [skip <rule>]...'
	if ($t.Count -lt 4 -or $t[2] -notmatch $AIM_RE) { $out.Why = $usage; return $out }
	if (-not $RULE_TABLES.ContainsKey($t[3])) { $out.Why = "expect rules: no table '$($t[3])' (there is: $(($RULE_TABLES.Keys | Sort-Object) -join ', '))"; return $out }
	$i = 4
	if ($i -lt $t.Count -and $t[$i] -ne 'skip') {
		if ($t[$i] -notmatch '^[1-9][0-9]*$') { $out.Why = $usage; return $out }
		$out.Seconds = [int]$t[$i]; $i++
	}
	for (; $i -lt $t.Count; $i += 2) {
		if ($t[$i] -ne 'skip' -or $i + 1 -ge $t.Count) { $out.Why = $usage; return $out }
		$out.Skip += $t[$i + 1]
	}
	$table = $RULE_TABLES[$t[3]]
	$known = @(& $table.Check -Rules -Table $table.Table)
	if ($LASTEXITCODE -ne 0) { $out.Why = "expect rules: table '$($t[3])' does not read: $($known[-1])"; return $out }
	foreach ($s in $out.Skip) { if ($known -notcontains $s) { $out.Why = "expect rules: table '$($t[3])' has no rule '$s' (there is: $($known -join '; '))"; return $out } }
	return $out
}
. (Join-Path $PSScriptRoot 'fight.ps1')
# Why a line (its words) is not a well-formed directive, or ''.
function Test-Line([string[]]$t) {
	$n = $t.Count
	if ($t[0] -eq 'game2') {
		if ($n -lt 2 -or $t[1] -notin 'dev', 'dc', 'set', 'aim', 'press', 'place', 'placed', 'fight', 'shoot', 'expect') { return 'game2 wants dev, set, aim, press, place, placed, fight, shoot or expect after it: that line, run in the second game' }
		if ($t[1] -eq 'expect' -and ($n -lt 3 -or $t[2] -notin 'engine', 'smooth', 'rules', 'samples', 'reply')) { return 'game2 expect wants engine, smooth, rules, samples or reply; its log is a source: expect game2 has|none|count' }
		if (($t[1..($n - 1)] -join ' ') -match '^(dev|dc) (console )?(save|savegame|saveandquit|savenow)\b') { return 'the second game saves nothing in a lane: its saves are not looked after' }
		return Test-Line $t[1..($n - 1)]
	}
	switch ($t[0]) {
		'title' { if ($n -lt 2) { return 'title wants text' } }
		'menu' { if ($n -ne 1) { return 'menu wants nothing after it' } }
		'awards' { if ($n -ne 2 -or $t[1] -ne 'none') { return 'awards wants none, and after -- why nothing in the lane can give our player an achievement' } }
		'server' { if ($n -lt 2) { return 'server wants the server''s extra arguments' } }
		'quitsays' { if ($n -ne 2 -or -not $t[1].Trim()) { return 'quitsays wants one text in quotes: what the game''s log says at the quit' } }
		'step' { if ($n -ne 2 -or $t[1] -notmatch '^[A-Za-z0-9_.-]+$') { return 'step wants one name (letters, digits, . _ -)' } }
		'line' { if ($n -ne 2 -or $t[1] -notin 'down', 'up') { return 'line wants down or up' } }
		'restart' { if ($n -ne 2 -or $t[1] -ne 'server') { return 'restart wants server' } }
		'may' { if ($n -ne 2 -or $t[1] -ne 'die') { return 'may wants die (our player''s death to come, one a line)' } }
		'need' {
			if ($n -ge 3 -and $t[1] -eq 'clear' -and @($t[2..($n - 1)] | Where-Object { $_ -notmatch '^-?[0-9]+(\.[0-9]+)?,-?[0-9]+(\.[0-9]+)?$' }).Count -eq 0) { return '' }
			if ($n -eq 3 -and $t[1] -eq 'newest' -and $t[2] -match "^$deathSave$") { return '' }
			if ($n -eq 3 -and $t[1] -eq 'reply') { return '' }
			if ($n -ne 2 -or $t[1] -notin 'game', 'game2') { return 'need wants game, game2, newest Save1_00000000_1_4C616E65_SkyrimCoopLane<name>_000001_20260101000000_1_1 (a death asks before it loads any other name), clear <DX,DY> [DX,DY...], or reply <regex>' }
		}
		{ $_ -in 'dev', 'dc' } {
			if ($n -lt 2) { return 'dev wants a dev command' }
			# the save holds the encounters' switches as the lane set them (lib.ps1): only one of its own name, moved aside at the end
			if (($t[1..($n - 1)] -join ' ') -match '^(console )?(save|savegame|saveandquit)\b' -and ($t[1..($n - 1)] -join ' ') -notmatch "^console save $laneSave$") { return 'a lane saves only as console save SkyrimCoopLane<name>: moved into the run''s folder at its end' }
		}
		'set' { if ($n -ne 4 -or $t[1] -notmatch '^[A-Z][A-Z0-9_]*$' -or $t[3] -notmatch '\(') { return 'set wants <NAME> <dev command> <regex with a (group)>' } }
		'log' { if ($n -ne 4 -or $t[1] -notmatch '^[A-Z][A-Z0-9_]*$' -or $t[2] -notmatch $SOURCE_RE -or $t[3] -notmatch '\(') { return 'log wants <NAME> <game|server|bot:name> <regex with a (group)>' } }
		'bot' { if ($n -lt 2 -or $t[1] -notmatch '^[A-Za-z0-9_-]+$' -or ($n % 2) -ne 0) { return 'bot wants <name> [--flag value ...] (SkyrimCoopBot''s flags, in pairs)' } }
		'plant' { if ($n -lt 2 -or $t[1] -ne 'names') { return 'plant wants names [a player''s name ...]' } }
		'tell' { if ($n -lt 3 -or $t[1] -notmatch '^bot:[A-Za-z0-9_-]+$') { return 'tell wants bot:<name> <a script line without its time> (bot/Script.h; the bot started with --live 1)' } }
		'stop' { if ($n -ne 2 -or $t[1] -notmatch '^bot:[A-Za-z0-9_-]+$') { return 'stop wants bot:<name>' } }
		'wait' {
			if ($n -eq 5 -and $t[1] -eq 'until' -and $t[2] -match $SOURCE_RE -and $t[4] -match '^[0-9]+$') { return '' }
			if ($n -ne 2 -or $t[1] -notmatch '^[0-9]+(\.[0-9]+)?$') { return 'wait wants <seconds> or until <game|server|bot:name> <regex> <seconds>' }
		}
		'watch' {
			if ($n -ge 5 -and $n % 2 -eq 1 -and $t[1] -match '^[1-9][0-9]*$' -and '' -notmatch $t[2]) {
				# What is kept is trimmed, so one kept word has no space around it for the end to match.
				if ($n -eq 5 -and $t[2] -match '^ | $' -and $t[4] -match '^[^|.]*$') { return "watch never ends by '$($t[2])': of the answer it keeps '$($t[4])' alone, with no space around it; keep '^.+$'" }
				return ''
			}
			return 'watch wants <seconds> <regex that ends it> then pairs of <dev command | server | bot:name> <regex of what to keep>'
		}
		'waitfor' { if ($n -ne 4 -or $t[1] -notmatch $SOURCE_RE -or $t[3] -notmatch '^[0-9]+$') { return 'waitfor wants <game|server|bot:name> <regex> <seconds>' } }
		'aim' { if ($n -lt 2 -or $n -gt 3 -or $t[1] -notmatch $AIM_RE -or ($n -eq 3 -and $t[2] -notmatch '^[1-9][0-9]*$')) { return 'aim wants <refHex|$NAME|name:text> [tries]' } }
		'press' { if ($n -lt 3 -or $t[1] -notmatch $AIM_RE) { return 'press wants <refHex|$NAME|name:text> <dev command...>' } }
		{ $_ -in 'fight', 'shoot' } { $why = (Read-FightLine $t).Why; if ($why) { return $why } }
		'place' { if ($n -ne 6 -or $t[1] -notmatch '^([0-9A-Fa-f]{1,8}|\$\{?[A-Z][A-Z0-9_]*\}?)$' -or @($t[2..5] | Where-Object { $_ -notmatch $NUMBER_RE }).Count) { return 'place wants <refHex|$NAME> <x> <y> <z> <angle> (14 is our player)' } }
		'placed' { if ($n -ne 6 -or $t[1] -notmatch "($AIM_RE)|(^standin (\d+|\$\{?[A-Z][A-Z0-9_]*\}?)$)" -or @($t[2..5] | Where-Object { $_ -notmatch $NUMBER_RE }).Count) { return 'placed wants <refHex|$NAME|name:text|''standin N''> <x> <y> <z> <angle>' } }
		'expect' {
			if ($n -eq 3 -and $t[1] -eq 'reply') { return '' }
			if ($n -eq 3 -and $t[1] -eq 'report' -and $t[2] -eq 'clean') { return '' }
			if ($t[1] -eq 'rules') { return (Read-RulesLine $t).Why }
			if ($t[1] -eq 'samples') {
				if ($n -eq 6 -and $t[2] -match '^(all|some|last)$' -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^(==|!=|<|<=|>|>=|~)$') { return '' }
				return 'expect samples wants all|some|last <field> <op> <value>'
			}
			if ($t[1] -eq 'together') {
				if (($n -eq 5 -or $n -eq 6) -and $t[2] -match $AIM_RE -and $t[3] -match $AIM_RE -and $t[4] -match '^[0-9]+$' -and ($n -eq 5 -or $t[5] -match '^[0-9]+$')) { return '' }
				return 'expect together wants <ref in game> <ref in game2> <max units> [seconds]'
			}
			if ($n -eq 4 -and $t[1] -eq 'log' -and $t[2] -match $SOURCE_RE) { return '' }
			if (($n -eq 6 -or $n -eq 7) -and $t[1] -eq 'engine' -and $t[2] -match $AIM_RE -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^(==|!=|<|<=|>|>=|~)$' -and ($n -eq 6 -or $t[6] -match '^[0-9]+$')) { return '' }
			if (($n -eq 4 -or $n -eq 5) -and $t[1] -eq 'smooth' -and $t[2] -match $AIM_RE -and $t[3] -match '^[0-9]+(\.[0-9]+)?$' -and ($n -eq 4 -or $t[4] -match '^[0-9]+$')) { return '' }
			if ($n -ge 5 -and $t[1] -eq 'passes' -and $t[2] -match $AIM_RE -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^[^,]+(,[^,]+)+$' -and ($n -eq 5 -or $t[5] -match '^[0-9]+$') -and
				-not ($t | Select-Object -Skip 6 | Where-Object { $_ -notmatch '^[A-Za-z0-9_]+=\S+$' })) { return '' }
			if ($n -eq 4 -and $t[1] -eq 'exit' -and $t[2] -match '^bot:[A-Za-z0-9_-]+$' -and $t[3] -match '^[0-9]+$') { return '' }
			if ($n -eq 4 -and $t[1] -match $SOURCE_RE -and ($t[2] -eq 'has' -or $t[2] -eq 'none')) { return '' }
			if ($n -eq 6 -and $t[1] -match $SOURCE_RE -and $t[2] -eq 'count' -and $t[4] -match '^(==|!=|<|<=|>|>=)$' -and $t[5] -match '^[0-9]+$') { return '' }
			return 'expect wants reply <regex>, report clean, log <source> <regex>, rules <ref> <table>, samples all|some|last <field> <op> <value>, engine <ref> <field> <op> <value> [seconds], smooth <ref> <max jitter> [seconds], passes <ref> <field> <v1,v2,...> [seconds] [<field>=<value>...], exit bot:<name> <code>, or <source> has|none <regex>, or <source> count <regex> <op> <n>'
		}
		default { return "unknown directive '$($t[0])'" }
	}
	foreach ($w in $t) {
		try { if ($w -match '[\[\(]') { [void][regex]::new($w) } } catch { return "bad regex $w" }
	}
	return ''
}

$lines = New-Object System.Collections.ArrayList
$listens = @{}  # the bots above this line, and whether each reads its standard input (--live 1)
$title = ''; $awardsNone = $false; $quitSays = ''; $serverArgs = @(); $bad = 0; $steps = 0; $ln = 0; $fromMenu = $false
foreach ($raw in [IO.File]::ReadAllLines((Resolve-Path $path))) {
	$ln++
	if ($raw -match '^\s*(#|$)') { continue }
	$body, $label = Split-Label $raw
	$t = Split-Words $body
	if ($null -eq $t) { Write-Host "$path`:$ln`: a quote is not closed"; $bad++; continue }
	if ($t[0] -eq 'dev' -and $label -eq '' -and $raw -match '\s$') { Write-Host "$path`:$ln`: a dev line ends in a blank: a value that went missing (a `$NAME swallowed as the lane was written)?"; $bad++; continue }
	$why = Test-Line $t
	if ($why) { Write-Host "$path`:$ln`: $why"; $bad++; continue }
	if ($t[0] -eq 'awards' -and -not $label) { Write-Host "$path`:$ln`: awards none wants its reason after --"; $bad++; continue }
	if ($t[0] -in 'title', 'server', 'menu', 'quitsays', 'awards') {
		if ($steps -gt 0) { Write-Host "$path`:$ln`: $($t[0]) belongs before the first step"; $bad++; continue }
		if ($t[0] -eq 'menu') { $fromMenu = $true } elseif ($t[0] -eq 'awards') { $awardsNone = $true } elseif ($t[0] -eq 'title') { $title = ($t[1..($t.Count - 1)] -join ' ') } elseif ($t[0] -eq 'quitsays') { $quitSays = $t[1] } else { $serverArgs += $t[1..($t.Count - 1)] }
		continue
	}
	if ($t[0] -eq 'step') { $steps++ } elseif ($steps -eq 0) { Write-Host "$path`:$ln`: '$($t[0])' before any step"; $bad++; continue }
	if ($t[0] -eq 'bot') { $listens[$t[1]] = ($t -join ' ') -match ' --live 1( |$)' }
	if ($t[0] -eq 'tell' -and -not $listens[$t[1].Substring(4)]) { Write-Host "$path`:$ln`: tell wants a line above that starts $($t[1].Substring(4)) with --live 1: no other bot hears it"; $bad++; continue }
	# The shared format's words (docs/FASTLANE.md) on the ones run below: dev is dc, wait until is waitfor, expect log is has.
	if ($t[0] -eq 'dev') { $t[0] = 'dc' } elseif ($t[0] -eq 'game2' -and $t[1] -eq 'dev') { $t[1] = 'dc' }
	if ($t[0] -eq 'wait' -and $t[1] -eq 'until') { $t = @('waitfor') + $t[2..4] }
	if ($t[0] -eq 'expect' -and $t[1] -eq 'log') { $t = @('expect', $t[2], 'has', $t[3]) }
	[void]$lines.Add([pscustomobject]@{ Words = $t; Label = $label; At = "$(Split-Path $path -Leaf):$ln" })
}
if ($steps -eq 0) { Write-Host "$path`: no steps"; $bad++ }
# What gives achievements, in this game: quests' scripts, a level, a skill, what a new game does at Helgen.
if ($awardsNone) {
	$gives = '^(dc|press \S+) (console )?(\S+\.)?(setstage|startquest|completequest|completeallobjectives|caqs|setlevel|advlevel|advskill|incpcs|addachievement|award|load|loadgame|qql|newgame)\b'
	foreach ($l in @($lines | Where-Object { ($_.Words -join ' ') -match $gives })) { Write-Host "$($l.At): awards none, but this can give one: $($l.Words -join ' ')"; $bad++ }
	if ($fromMenu) { Write-Host "$path`: awards none, but a lane from the main menu begins or loads a game"; $bad++ }
}
if ($bad) { Write-Host "fastlane: the scenario does not read ($bad above)"; exit 2 }
# A check that could pass on nothing is refused before anything starts.
. (Join-Path $laneDir 'proof.ps1')
$ours = (Split-Path (Resolve-Path $path) -Parent) -eq $laneDir
$unproven = Get-ProofFaults $lines $(if ($ours) { $root } else { '' }) (@('PORT', 'HASH', 'X', 'Y', 'Z', 'CELL', 'WS', 'LANES') + @($lines | Where-Object { $_.Words[0] -eq 'line' } | ForEach-Object { 'LINE' } | Select-Object -First 1)) $fromMenu
if ($unproven.Count) {
	foreach ($u in $unproven) { Write-Host "  $u" }
	Write-Host "fastlane: refused, $($unproven.Count) check(s) could pass on nothing (docs/FASTLANE.md, `"Checks that cannot pass on nothing`")"
	exit 2
}
if ($Check) {
	Write-Host "lane $(Split-Path $path -Leaf): $title"
	foreach ($l in $lines) { if ($l.Words[0] -eq 'step') { Write-Host "  step $($l.Words[1])" } }
	Write-Host "  $steps steps, $($lines.Count - $steps) lines$(if ($serverArgs) { ', server ' + ($serverArgs -join ' ') })"
	exit 0
}

# ---- the processes ----------------------------------------------------------------------------------------------------------------------
$bin = if ($env:SKYRIMCOOP_FASTLANE_BIN) { $env:SKYRIMCOOP_FASTLANE_BIN } else { Join-Path $root "build\windows\x64\$Mode" }
$serverExe = Join-Path $bin 'SkyrimCoopServer.exe'
$botExe = Join-Path $bin 'SkyrimCoopBot.exe'
foreach ($exe in $serverExe, $botExe) {
	if (-not (Test-Path $exe)) { Write-Host "fastlane: $exe not found (build it first: xmake build -j 4 SkyrimCoopServer SkyrimCoopBot)"; exit 2 }
}
# Files older than what they are built from prove nothing about it: a build that went to another folder or failed leaves the
# last one here. A folder named by the environment is another tree's build, its owner's to judge.
if (-not $env:SKYRIMCOOP_FASTLANE_BIN -or $Sources) {
	$tree = if ($Sources) { $Sources } else { $root }
	foreach ($pair in @($serverExe, 'server'), @($botExe, 'bot')) {
		$from = @('common', $pair[1] | ForEach-Object { Join-Path $tree $_ } | Where-Object { Test-Path $_ })
		if (-not $from.Count) { continue }  # Get-ChildItem with no folder reads the current one
		$newest = Get-ChildItem $from -Recurse -File -Include *.cpp, *.h -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
		if ($newest -and $newest.LastWriteTime -gt (Get-Item $pair[0]).LastWriteTime) { Write-Host "fastlane: $($pair[0]) is older than $($newest.FullName): build it again (releasedbg, or -Mode)"; exit 2 }
	}
}
if ($Port -eq 7780) { Write-Host 'fastlane: port 7780 is for real sessions; pick another'; exit 2 }
if ($Port -eq 0) {
	$probe = New-Object Net.Sockets.UdpClient (New-Object Net.IPEndPoint ([Net.IPAddress]::Loopback, 0))
	$Port = $probe.Client.LocalEndPoint.Port
	$probe.Close()
}
$logDir = Join-Path ([IO.Path]::GetTempPath()) ("skyrimcoop-fastlane-{0}-{1}" -f $Port, (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $logDir | Out-Null
. (Join-Path $PSScriptRoot 'names.ps1')
$namesFile = $null  # plant names

. (Join-Path $PSScriptRoot 'lib.ps1')
# A lane's <ref> as the form id the game's lookat and pickinfo take: hex as eight digits, a name: by describe's id=.
function Resolve-Ref([string]$ref) {
	if ($ref -match '^[0-9A-Fa-f]{1,8}$') { return ([Convert]::ToUInt32($ref, 16)).ToString('X8') }
	$got = Dev "describe $ref"
	$id = Field $got 'id'
	if ($id) { return $id }
	return $got
}
# A field's value against the one wanted: as numbers when both are, else as text (case ignored); ~ is a regex.
function Test-Value([string]$have, [string]$op, [string]$want) {
	if ($have -eq '') { return $false }  # no such field, or no reply: nothing was read, so nothing holds, a != least of all
	if ($op -eq '~') { return $have -match $want }
	$h = 0.0; $w = 0.0
	$numbers = [double]::TryParse($have, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$h) -and
		[double]::TryParse($want, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$w)
	if (-not $numbers) {
		if ($op -eq '==') { return $have -eq $want }
		if ($op -eq '!=') { return $have -ne $want }
		return $false
	}
	switch ($op) { '==' { return $h -eq $w } '!=' { return $h -ne $w } '<' { return $h -lt $w } '<=' { return $h -le $w } '>' { return $h -gt $w } '>=' { return $h -ge $w } }
	return $false
}

# ---- somebody at a place ----------------------------------------------------------------------------------------------------------------
# A scene of a few seconds is judged only when everybody in it stands where it wants them: read twice, a second apart, by the
# engine's own place and facing. Near enough is 20 units sideways, 25 up or down (the ground's own height) and 45 degrees.
function Get-SpotFault([string]$got, [double[]]$want) {
	if ($got -like 'error*' -or $got -match '(^|\s)found=0(\s|$)') { return 'not there' }
	$at = @(foreach ($k in 'x', 'y', 'z', 'rz') { $v = 0.0; if ([double]::TryParse((Field $got $k), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$v)) { $v } })
	if ($at.Count -ne 4) { return 'its place is not said' }
	if ((Field $got '3d') -ne '1') { return 'not drawn' }
	$off = [Math]::Sqrt([Math]::Pow($at[0] - $want[0], 2) + [Math]::Pow($at[1] - $want[1], 2)); $up = [Math]::Abs($at[2] - $want[2])
	$turned = [Math]::Abs($at[3] - $want[3]) % 360; if ($turned -gt 180) { $turned = 360 - $turned }
	if ($off -gt 20) { return "$([Math]::Round($off)) units off" }
	if ($up -gt 25) { return "$([Math]::Round($up)) up or down" }
	if ($turned -gt 45) { return "$([Math]::Round($turned)) degrees turned away" }
	return ''
}
function Read-Spot([string]$got) { return "x=$(Field $got 'x') y=$(Field $got 'y') z=$(Field $got 'z') rz=$(Field $got 'rz') 3d=$(Field $got '3d')" }
# How far it went between the two looks, when it is walking: 0 under 20 units.
function Get-Step([string]$one, [string]$two) {
	$d = @(foreach ($k in 'x', 'y') { $a = 0.0; $b = 0.0; if ([double]::TryParse((Field $one $k), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$a) -and [double]::TryParse((Field $two $k), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$b)) { $a - $b } })
	if ($d.Count -ne 2) { return 0 }
	$step = [Math]::Round([Math]::Sqrt($d[0] * $d[0] + $d[1] * $d[1])); if ($step -ge 20) { return $step } else { return 0 }
}
# Until two looks a second apart are both right, for up to $seconds. @{ Ok; First; Second; Why }: the last two looks.
function Wait-Spot([string]$ref, [double[]]$want, [double]$seconds) {
	$clock = [Diagnostics.Stopwatch]::StartNew()
	do {
		$one = Dev "describe $ref"; $why = Get-SpotFault $one $want
		Start-Sleep -Milliseconds 1000
		$two = Dev "describe $ref"; $then = Get-SpotFault $two $want
		if (-not $why) { $why = $then }
		if (-not $why) { break }
	} while ($clock.Elapsed.TotalSeconds -lt $seconds)
	return @{ Ok = -not $why; First = Read-Spot $one; Second = Read-Spot $two; Why = $(if ($then) { $then } else { $why }); Walked = Get-Step $one $two }
}
# Puts it there once, by the console: our player by its numbers, anybody else beside our player (a moveto also brings one of a
# cell that is not loaded; the first does not hold for that one, which is then not drawn yet: place's second move is for it).
function Move-ToSpot([string]$ref, [double[]]$want) {
	$n = { param($v) ([double]$v).ToString('0.##', [Globalization.CultureInfo]::InvariantCulture) }
	if ($ref -match '^0*14$') {
		$said = @(foreach ($k in 0, 1, 2) { Dev "console player.setpos $('xyz'[$k]) $(& $n $want[$k])" }) + @(Dev "console player.setangle z $(& $n $want[3])")
	} else {
		$me = Dev 'describe 14'; $mine = @(foreach ($k in 'x', 'y', 'z') { $v = 0.0; if ([double]::TryParse((Field $me $k), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$v)) { $v } })
		if ($mine.Count -ne 3) { return "our player's own place is not said ($(Short-Line $me))" }
		$said = @(Dev "console $ref.moveto player $(& $n ($want[0] - $mine[0])) $(& $n ($want[1] - $mine[1])) $(& $n ($want[2] - $mine[2]))")
		$clock = [Diagnostics.Stopwatch]::StartNew()
		while ((Field (Dev "describe $ref") '3d') -ne '1' -and $clock.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 250 }
		$said += @(Dev "console $ref.setangle z $(& $n $want[3])")
	}
	return (@($said | Where-Object { $_ -like 'error*' }) | Select-Object -First 1)
}

# ---- a second game ----
# Everything above about "the game" is one game's: its channel, its log, whether it is up. Use-Game puts the other one's in
# place, so each line runs as it always did, in the game it names.
$usesGame2 = @($lines | Where-Object { $_.Words[0] -eq 'game2' -or $_.Words[1] -eq 'game2' -or ($_.Words[0] -in 'fight', 'shoot' -and $_.Words[-2] -like 'game2 *') -or ($_.Words[0] -eq 'log' -and $_.Words[2] -eq 'game2') -or ($_.Words[0] -eq 'expect' -and $_.Words[1] -eq 'together') }).Count -gt 0
$onGame = 'game'
$perGame = 'dev', 'devUsed', 'devPort', 'tokenPath', 'gameUp', 'gameLog', 'gameLogFrom', 'joined', 'guarded', 'guardLost', 'known', 'namedBy', 'switchesWere', 'markerPut', 'scaleWas',
	'sceneRead', 'loadsAsked', 'loadsSeen', 'deathsAsked', 'deathsOver', 'loading'
$otherGame = @{ dev = $null; devUsed = $null; gameUp = $false; gameLog = ''; gameLogFrom = 0; joined = $false; guarded = $null; guardLost = ''; known = @{}; namedBy = @{}; switchesWere = $null; markerPut = $false; scaleWas = ''
	sceneRead = 0; loadsAsked = 0; loadsSeen = 0; deathsAsked = 0; deathsOver = 0; loading = $false
	devPort = if ($env:SKYRIMCOOP_DEV_PORT2) { [int]$env:SKYRIMCOOP_DEV_PORT2 } else { 7792 }
	tokenPath = if ($env:SKYRIMCOOP_DEV_TOKEN2) { $env:SKYRIMCOOP_DEV_TOKEN2 } else { "$env:LOCALAPPDATA\SkyrimCoopGames\2\Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop_dev.token" } }
function Use-Game([string]$name) {
	if ($name -eq $script:onGame) { return }
	foreach ($k in $perGame) {
		$mine = Get-Variable -Name $k -Scope Script -ValueOnly -ErrorAction SilentlyContinue
		Set-Variable -Name $k -Scope Script -Value $script:otherGame[$k]
		$script:otherGame[$k] = $mine
	}
	$script:onGame = $name
}

# ---- results ----------------------------------------------------------------------------------------------------------------------------
$counts = @{ PASS = 0; FAIL = 0; SKIP = 0 }
$fails = New-Object System.Collections.ArrayList
$step = ''
function Say([string]$verdict, [string]$what, [string]$why) {
	# A step called setup only shows that the lane's own scene works: what fails there is no verdict on the mod, and ends the lane.
	if ($verdict -eq 'FAIL' -and $step -eq 'setup' -and $gameUp) {
		Write-Host "  NO SET-UP  $what`: $why" -ForegroundColor Red
		if (-not $script:unsafe) { $script:unsafe = "the set-up is not there, nothing of the mod was judged: $what" }
		return
	}
	$counts[$verdict]++
	$color = @{ PASS = 'Green'; FAIL = 'Red'; SKIP = 'Yellow' }[$verdict]
	Write-Host ("  {0,-4}  {1}{2}" -f $verdict, $what, $(if ($why) { ": $why" } else { '' })) -ForegroundColor $color
	if ($verdict -eq 'FAIL') { [void]$fails.Add("$step`: $what`: $why") }
}
function Some-Place([string]$s) { return "($(Field $s 'x'), $(Field $s 'y'), $(Field $s 'z'))" }
function Short-Line([string]$s) { $s = $s.Trim(); if ($s.Length -gt 110) { return $s.Substring(0, 107) + '...' }; return $s }
function Name-Of($line, [string]$fallback) { if ($line.Label) { return $line.Label }; if ($fallback.Length -gt 90) { return $fallback.Substring(0, 87) + '...' }; return $fallback }

# ---- start ------------------------------------------------------------------------------------------------------------------------------
$server = $null
$bots = @{}
$wire = $null  # the line to the server, in a lane that cuts it (lib.ps1)
$gameUp = $false
$gameLog = ''
$gameLogFrom = 0
$joined = $false
$vars = @{ PORT = "$Port"; LANES = $PSScriptRoot }  # LANES: a bot's --script beside its lane
$failedToRun = $false
$sceneLost = ''
$notJudged = ''  # why this save is not one the lane can be played on (need reply)
$samplings = 0  # expect rules' files
$ownSaves = @()  # the saves this lane makes
$onlySave = ''   # the one save the game may load by itself (need newest)
$unsafe = ''     # why no death may come now (need newest)
$saveDir = if ($env:SKYRIMCOOP_SAVES) { $env:SKYRIMCOOP_SAVES } else { Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition\Saves' }
# A save is never deleted or written over: a lane that saves does not begin while a file of that name is there (.ess, .skse or
# any other, whatever its capitals), nor when the folder cannot be looked at.
$willSave = @($lines | ForEach-Object { if (($_.Words -join ' ') -match "^dc console save ($laneSave)$") { $Matches[1] } } | Select-Object -Unique)
# `dev savenow auto|quick` has the game write its own Autosave or Quicksave over the oldest: only where there is none yet.
# `savenow on` has it autosave as our player travels, `savenow menu` write a save as the pause menu's New Save does, `savenow script` one as a quest's script does.
$gameSaves = @($lines | ForEach-Object { if (($_.Words -join ' ') -match '^dc savenow (auto|quick|on|menu|script)$') { switch ($Matches[1]) { 'on' { 'autosave' } { $_ -in 'menu', 'script' } { 'save\d+_' } default { "$($_)save" } } } } | Select-Object -Unique) -join '|'
if (($willSave.Count -or $gameSaves) -and -not $NoGame) {
	$there = ''
	try { $there = (@(Get-ChildItem -LiteralPath $saveDir -Recurse -Force -ErrorAction Stop | Where-Object { $willSave -contains ($_.Name -split '\.')[0] -or ($gameSaves -and $_.Name -match "^($gameSaves)") }) | ForEach-Object Name) -join ', '; if ($there) { $there = "a save of the lane's own name is there already ($there): move it away first" } }
	catch { $there = "the saves cannot be looked at ($($_.Exception.Message))" }
	if ($there) { Write-Host "fastlane: $there. Nothing was started"; Remove-Item -Recurse -Force $logDir -ErrorAction SilentlyContinue; exit 2 }
}
# Why the game could load another save than $name by itself, or write one, or ''. The engine loads the last one it saved or
# loaded (+625B90 for +625850's 0xD0000100); the newest in the folder is asked for as well, and the autosaves off.
function Get-SaveFault([string]$name) {
	try {
		$newest = @(Get-ChildItem -LiteralPath $saveDir -Filter '*.ess' -File -Force -ErrorAction Stop | Sort-Object LastWriteTimeUtc -Descending)
		if (-not $newest.Count) { return 'no save is there' }
		if ($newest[0].BaseName -ne $name) { return "the newest save is $($newest[0].Name), not $name" }
		if ($newest.Count -gt 1 -and $newest[1].LastWriteTimeUtc -ge $newest[0].LastWriteTimeUtc) { return "$($newest[1].Name) is as new as $name" }
		foreach ($e in @(@('Skyrim.ini', 'SaveGame', 'bDisableAutoSave', '1'), @('SkyrimPrefs.ini', 'MAIN', 'bSaveOnPause', '0'), @('SkyrimPrefs.ini', 'MAIN', 'bSaveOnTravel', '0'),
				@('SkyrimPrefs.ini', 'MAIN', 'bSaveOnWait', '0'), @('SkyrimPrefs.ini', 'MAIN', 'bSaveOnRest', '0'))) {
			$in = $false; $have = $null
			foreach ($l in [IO.File]::ReadAllLines((Join-Path (Split-Path $saveDir) $e[0]))) {
				if ($l -match '^\s*\[(.+?)\]') { $in = $Matches[1] -eq $e[1] } elseif ($in -and $null -eq $have -and $l -match "^\s*$($e[2])\s*=\s*(.*?)\s*$") { $have = $Matches[1] }
			}
			if ($have -ne $e[3]) { return "the autosaves are not off: $($e[0]) has $($e[2])=$have, not $($e[3])" }
		}
	} catch { return "the saves or the game's ini files cannot be read ($($_.Exception.Message))" }
	return ''
}
try {
	$serverLog = Join-Path $logDir 'server.log'
	$arguments = (@('--port', "$Port", '--max-players', '8', '--loopback-only') + $serverArgs) -join ' '
	$server = [FastLaneChild]::Start($serverExe, $arguments, $serverLog)
	$deadline = (Get-Date).AddSeconds(15)
	while ((Get-Date) -lt $deadline -and -not $server.Process.HasExited -and (Read-Text $serverLog) -notmatch 'listening on UDP port') { Start-Sleep -Milliseconds 100 }
	if ((Read-Text $serverLog) -notmatch 'listening on UDP port') { Write-Host "fastlane: the server did not start (see $serverLog)"; $failedToRun = $true; exit 2 }
	Write-Host "lane $(Split-Path $path -Leaf): $title"
	Write-Host "  server on 127.0.0.1:$Port, logs in $logDir"
	$gamePort = $Port
	if (@($lines | Where-Object { $_.Words[0] -eq 'line' }).Count) {
		$wire = New-Object FastLaneLine $Port
		$gamePort = $wire.Port; $vars["LINE"] = "$gamePort"
		Write-Host "  the game joins through a line the lane cuts, 127.0.0.1:$gamePort"
	}

	# The game, if it is up: in the world, then joined to our server.
	$why = 'not looked for (-NoGame)'
	if (-not $NoGame) { $why = Open-Dev }
	if (-not $why) {
		$fault = Get-GuardFault $awardsNone | Select-Object -Last 1
		if (-not $fault) { $fault = Get-MemoryGuardFault | Select-Object -Last 1 }
		if ($fault) { Write-Host "fastlane: NOT JUDGED, nothing was played: $fault" -ForegroundColor Yellow; $failedToRun = $true; exit 4 }
		Write-Host "  this game leaves Steam alone, and $(if ($awardsNone) { 'the lane touches nothing that gives an achievement' } else { 'keeps achievements from the user' })"
		Write-Host "  $guardSays"
		$fault = Get-ArchiveFault | Select-Object -Last 1
		if ($fault) { Write-Host "fastlane: $fault"; $failedToRun = $true; exit 2 }
	}
	if (-not $why -and $GoTo -and -not $fromMenu) {
		$gone = Enter-Scene $GoTo
		if ($gone) { Write-Host "fastlane: $gone"; $failedToRun = $true; exit 2 }
	}
	if (-not $why -and $fromMenu) {
		$at = Dev 'newgame'
		if ((Field $at 'mainMenu') -ne '1') { $why = "the game is not at its main menu ($at)"; $script:dev.Client.Close(); $script:dev = $null }
	} elseif (-not $why) {
		$where = Dev 'where'
		if ($where -like 'error*' -or $where -like 'not in world*' -or $where -notmatch 'pos=\(') { $why = "the game is not in the world yet ($where)"; $script:dev.Client.Close(); $script:dev = $null }
	}
	if (-not $why) {
		$net = Dev 'session status'
		if ((Field $net 'role') -ne 'none') { [void](Dev 'session leave'); Start-Sleep -Seconds 2 }
		# Whatever this lane hosts, by the menu too, is for this PC alone: no Steam lobby a friend of the user could see or enter.
		$here = Dev 'session here on'
		$hosts = $fromMenu -or @($lines | Where-Object { ($_.Words -join ' ') -match '^(game2 )?dc (session host|steam host|newgame together)\b' }).Count
		if ($here -ne 'here on' -and $hosts -and (Field (Dev 'status') 'steam') -ne 'unavailable') {
			Write-Host "fastlane: this lane hosts, and this game would open it to the user's Steam friends ($here): not begun. An older build is played with bSteam = false"
			$failedToRun = $true; exit 2
		}
		$gameLog = Dev 'log path'
		[void](Dev 'log flush')
		$gameLogFrom = if ($gameLog -notlike 'error*' -and (Test-Path $gameLog)) { (Get-Item $gameLog).Length } else { 0 }
		if ($fromMenu) {
			$joined = $gameUp = $true  # out of whatever session the lane puts it in, at the end
			$vars['CELL'] = '0'; $vars['WS'] = '0000003C'; $vars['X'] = '22583'; $vars['Y'] = '-37847'; $vars['Z'] = '-200'  # by Riverwood's bridge
			Write-Host '  the game is at its main menu'
		}
	}
	if (-not $why -and -not $fromMenu) {
		$asked = Dev "session join 127.0.0.1:$gamePort"
		$deadline = (Get-Date).AddSeconds(30)
		do { Start-Sleep -Milliseconds 500; $net = Dev 'session status' } while ((Get-Date) -lt $deadline -and (Field $net 'welcomed') -ne '1')
		if ((Field $net 'welcomed') -ne '1') {
			$why = "the game was not let into the lane's server in 30 s ($asked; then $net)"
		} else {
			$joined = $true
			$gameUp = $true
			# Our player down or dead from what ran before: they bleed out and the game loads a save in the middle of the lane,
			# which takes every reference it names away. Not a scene to judge anything in.
			$life = Field (Dev 'describe player') 'life'
			if ($life -and $life -ne '0') {
				Write-Host "fastlane: our player is not up (life state $life), left so by what ran before: load a save, then run the lane"
				$failedToRun = $true; exit 2
			}
			$fault = Get-SceneFault | Select-Object -Last 1
			if ($fault) {
				Write-Host "fastlane: the scene is not the lane's own: $fault. Start the game again and give the lane -GoTo, then run it"
				$failedToRun = $true; exit 2
			}
			# the content hash the game said hello with (src/net/Session.cpp: "Session: said hello (N plugins, load order X)"):
			# the server takes the first player's load order, so the bot's hello must carry the same
			[void](Dev 'log flush')
			$said = [regex]::Matches((Read-Text $gameLog $gameLogFrom), 'said hello \([0-9]+ plugins, load order ([0-9A-Fa-f]{8})\)')
			$vars['HASH'] = if ($said.Count) { $said[$said.Count - 1].Groups[1].Value } else { '0' }
			# where the player stands (`where`: cell=<hex> world=<hex> pos=(x,y,z)): outside, its worldspace; inside, its cell
			$place = Get-Place (Dev 'where')
			foreach ($k in $place.Keys) { $vars[$k] = $place[$k] }
			Write-Host "  the game joined: content hash $($vars['HASH']), at $($vars['X']) $($vars['Y']) $($vars['Z']) (cell $($vars['CELL']), worldspace $($vars['WS']))"
			if (-not $said.Count) { Write-Host "  (no hello line in the game's log: the bot says hash 0, which the server takes only while no one else is in)" -ForegroundColor Yellow }
		}
	}
	# The second game, into the same server: a real friend in place of a bot.
	if ($usesGame2) {
		Use-Game 'game2'
		$why2 = 'not looked for (-NoGame)'
		if (-not $NoGame) { $why2 = Open-Dev }
		if (-not $why2) {
			$fault = Get-GuardFault $awardsNone | Select-Object -Last 1  # it is asked what the first was
			if (-not $fault) { $fault = Get-MemoryGuardFault | Select-Object -Last 1 }
			if ($fault) { Write-Host "fastlane: NOT JUDGED, nothing was played: the second game: $fault" -ForegroundColor Yellow; $failedToRun = $true; exit 4 }
		}
		if (-not $why2) { $where = Dev 'where'; if ($where -notmatch 'pos=\(' -or $where -like 'not in world*') { $why2 = "it is not in the world yet ($where)"; $script:dev.Client.Close(); $script:dev = $null } }
		if (-not $why2) {
			if ((Field (Dev 'session status') 'role') -ne 'none') { [void](Dev 'session leave'); Start-Sleep -Seconds 2 }
			$here = Dev 'session here on'
			if ($here -ne 'here on') { Write-Host "fastlane: the second game cannot be kept to this PC ($here): not begun"; $failedToRun = $true; exit 2 }
			$gameLog = Dev 'log path'
			[void](Dev 'log flush')
			$gameLogFrom = if ($gameLog -notlike 'error*' -and (Test-Path $gameLog)) { (Get-Item $gameLog).Length } else { 0 }
			$asked = Dev "session join 127.0.0.1:$Port"
			$deadline = (Get-Date).AddSeconds(30)
			do { Start-Sleep -Milliseconds 500; $net = Dev 'session status' } while ((Get-Date) -lt $deadline -and (Field $net 'welcomed') -ne '1')
			if ((Field $net 'welcomed') -eq '1') { $joined = $true; $gameUp = $true; Write-Host "  the second game joined, as player $(Field $net 'player')" }
			else { $why2 = "it was not let into the lane's server in 30 s ($asked; then $net)" }
		}
		if ($gameUp) {
			$fault = Get-SceneFault | Select-Object -Last 1
			if ($fault) { Write-Host "fastlane: the second game's scene is not the lane's own: $fault. Start it again, then run the lane"; $failedToRun = $true; exit 2 }
		}
		if (-not $gameUp) { Write-Host "  no second game: $why2. Every line that needs it is SKIP." -ForegroundColor Yellow }
		Use-Game 'game'
	}
	if (-not $gameUp) {
		Write-Host "  no game: $why. Every line that needs it is SKIP." -ForegroundColor Yellow
		# Riverwood's bridge (RiverwoodBridge's marker, tools/rig/steps/swim.sh), in Tamriel; any hash: the bot is first in
		$vars['HASH'] = '0'; $vars['X'] = '22583'; $vars['Y'] = '-37847'; $vars['Z'] = '-200'; $vars['CELL'] = '0'; $vars['WS'] = '0000003C'
	}

	# Each source's text since the lane began, as lines.
	function Lines-Of([string]$src) {
		if ($src -eq 'server') { $text = Read-Text $serverLog }
		elseif ($src -in 'game', 'game2') {
			$back = $script:onGame; Use-Game $src
			$up = $script:gameUp
			if ($up) { [void](Dev 'log flush'); $text = Read-Text $script:gameLog $script:gameLogFrom }
			Use-Game $back
			if (-not $up) { return $null }
		} else {
			$b = $bots[$src.Substring(4)]
			if (-not $b) { return @() }
			$text = Read-Text $b.Log
		}
		return , ($text -split "`r?`n")
	}

	# What ends the lane's scene: our player died, or a save is loaded that no line of the lane asked for (a dead player's game
	# loads its last one by itself). What comes after would be judged in another place, so nothing after it is run. The words
	# are the plugin's (src/game/Downed.cpp, src/main.cpp).
	$sceneRead = 0; $loadsAsked = 0; $loadsSeen = 0
	# The deaths the lane means (player.kill, or may die where something else is to kill) and those that ended in their load.
	$deathsAsked = 0; $deathsOver = 0; $loading = $false
	$deathHangs = $false  # a death the lane meant that no load ended: a FAIL, not a lost scene
	# Our player dead (life state 1 or 2) with no line that meant it: the game may never load by itself (its question before a
	# save with no mods mark), and it takes 6 s to ask for the load, so the log alone says it late or not at all.
	# A death that was meant is over by its step's end: one that is not (no load came, or the blow only felled our player) gives
	# no later death leave to come.
	function Find-DeadPlayer([bool]$stepEnds) {
		$open = $script:deathsAsked - $script:deathsOver
		if ($open -gt 0 -and -not $stepEnds) { return '' }
		if ($open -gt 0) { $script:loadsAsked = [Math]::Max($script:loadsSeen, $script:loadsAsked - $open); $script:deathsAsked = $script:deathsOver }
		if ($script:unsafe -or $script:loading) { return '' }
		$life = Field (Dev 'describe player') 'life'
		if ($life -notin '1', '2') { return '' }
		if ($open -le 0) { return "our player died and no line of the lane meant it (life state $life)" }
		if ($step -ne 'setup') { $script:deathHangs = $true }
		Say 'FAIL' 'the death the lane meant ends in a load' "our player is still dead as the step ends (life state $life)"
		return 'our player lies dead, no load came'
	}
	function Scene-Lost {
		if ($script:unsafe) { return $script:unsafe }
		$ls = Lines-Of $script:onGame
		if ($script:guardLost) { return "nothing more may be done with this game: $script:guardLost" }
		if (-not $ls) { return '' }
		$new = @($ls | Select-Object -Skip $script:sceneRead)
		$script:sceneRead = [Math]::Max(0, $ls.Count - 1)  # the last may be half a line: read again
		foreach ($l in $new) {
			if ($l -match 'Downed: no help came: our player dies|Death: (the reload after a death|the death box)' -and $script:deathsAsked -le $script:deathsOver) { return "our player died and no line of the lane meant it: $(Short-Line $l)" }
			if ($l -match 'Load: about to load') { $script:loading = $true; if ($l -match '\(our player is dead\)') { $script:deathsOver++ } }
			if ($l -match $STEAM_ON) { [void](Dev 'session leave'); return "the game went on Steam, where the user's friends could enter: out of the session at once: $(Short-Line $l)" }
			if ($l -match 'Load: (done|failed)') { $script:loading = $false; $fault = Get-AwardsFault $awardsNone; if ($fault) { return "after a load, $fault" } }
			if ($script:onlySave -and $l -match 'Load: about to load "([^"]*)"' -and $Matches[1] -notmatch "^$($script:onlySave)(\.ess)?$") { return "the game loads another save than $($script:onlySave): $(Short-Line $l)" }
			if ($l -match 'Load: about to load' -and ++$script:loadsSeen -gt $script:loadsAsked) { return "the game loads a save the lane did not ask for: $(Short-Line $l)" }
		}
		return ''
	}
	# What ends the lane here, said and named by its step, or nothing: after a line, after one that failed, at a step's end.
	function Get-SceneEnd([string]$after) {
		$back = $script:onGame; $why = ''
		foreach ($g in @('game') + @(if ($usesGame2) { 'game2' })) {
			if ($why) { break }
			Use-Game $g
			if (-not $script:gameUp) { continue }
			$why = Scene-Lost
			if (-not $why -and $after -ne 'line') { $why = Find-DeadPlayer ($after -eq 'step') }
			if ($why -and $g -eq 'game2' -and -not $script:unsafe) { $why = "in the second game, $why" }
		}
		Use-Game $back
		if (-not $why) { return '' }
		Write-Host "  the scene is gone, nothing more is run: step $step`: $why" -ForegroundColor Red
		return "step $step`: $why"
	}

	# Where a bot stands that is given no --cell and --worldspace: with our player. $CELL $WS $X $Y $Z are from the join, so when our
	# player has gone elsewhere since they are read again. The lane's own (set CELL, ...) are never written over: when they name
	# another cell or worldspace than our player's, the friend would stand where nobody sees them, and the lane is to say that it
	# means that. The fault, or nothing.
	$placeOwn = @{}  # those of the five the lane set itself
	function Update-Place([string]$bot) {
		$is = Dev 'where'; $now = Get-Place $is
		if ($is -match '^not in world\b') { Write-Host "        our game is in no world ($is): the bot's place stays as it was"; return '' }  # its main menu, a load
		if (-not $now.Count) { return "bot $bot would start while our player is nowhere: $is" }
		$inside = $now.WS -eq '0'
		$was = "cell $($vars['CELL']), worldspace $($vars['WS']), at $($vars['X']) $($vars['Y']) $($vars['Z'])"
		$same = if ($inside) { (Test-SameId $now.CELL $vars['CELL']) -and (Test-SameId $vars['WS'] '0') } else { Test-SameId $now.WS $vars['WS'] }
		if (-not $same -and ($placeOwn.ContainsKey('CELL') -or $placeOwn.ContainsKey('WS'))) {
			return "bot $bot would start at $was, which the lane set before our player went on to cell $($now.CELL), worldspace $($now.WS), at $($now.X) $($now.Y) $($now.Z): set them again, or give the bot --cell and --worldspace if it is to be elsewhere"
		}
		$far = -not $inside -and ([Math]::Abs([double]$now.X - [double]$vars['X']) -gt 4096 -or [Math]::Abs([double]$now.Y - [double]$vars['Y']) -gt 4096)
		if ($same -and -not $far) { return '' }
		foreach ($k in $now.Keys) { if (-not $placeOwn.ContainsKey($k)) { $vars[$k] = $now[$k] } }
		Write-Host "        our player has gone elsewhere since ($was): from here on it is cell $($vars['CELL']), worldspace $($vars['WS']), at $($vars['X']) $($vars['Y']) $($vars['Z'])"
		return ''
	}
	# The console says ran to a moveto of a reference the game does not hold (one of a cell that is not loaded, not a persistent
	# one) and moves nobody. It takes a word for an editor id, then as hex for an id in the map of all forms (+34BFD0 and +347AC0 by
	# +347400, +1E5860), the map `ref` looks in too (LookupByID). The id not in it, or nothing.
	function Get-LostRef([string]$command) {
		if ($command -notmatch '^\s*console\s+(?:([0-9A-Za-z]+)\.)?moveto\s+([0-9A-Za-z]+)\b') { return '' }
		foreach ($id in $Matches[1], $Matches[2]) { if ($id -match '^(?=.*[0-9])[0-9A-Fa-f]{5,8}$' -and (Dev "ref $id") -match '^error: usage: ref\b') { return $id } }
		return ''
	}

	# ---- the steps ----------------------------------------------------------------------------------------------------------------------
	$windowFrom = @{}   # each source's first line in this step's window
	$cursor = @{}       # each source's line after the last waitfor's find
	$lastReply = $null  # $null after a dc that was skipped
	$recorded = @()     # the samples of this step's last expect rules, for expect samples
	$stopped = ''
	$shown = @{}      # what this step's passed checks have shown to be there, and the fields the lane has seen be something
	$fieldSeen = @{}
	if ($fromMenu -and $gameUp) { $fieldSeen['reply|mainMenu'] = $true }  # read as 1 before the first step
	$wanted = @{}     # the fields a line above this one wanted to be something
	$firstStep = $true  # its window opens at the run's start, so what the game wrote while it joined is seen
	foreach ($line in $lines) {
		$t = [string[]]$line.Words.Clone()
		# the game this line is about: named first (game2 dev ...), or as its source or its need
		Use-Game $(if ($t[0] -eq 'game2' -or $t[1] -eq 'game2' -or ($t[0] -eq 'log' -and $t[2] -eq 'game2')) { 'game2' } else { 'game' })
		if ($t[0] -eq 'game2') { $t = [string[]]$t[1..($t.Count - 1)] }
		if ($t[0] -eq 'step') {
			if (-not $firstStep) { $sceneLost = Get-SceneEnd 'step'; if ($sceneLost) { break } }
			$step = $t[1]; $stopped = ''; $recorded = @(); $shown = @{}
			Write-Host "step $step"
			foreach ($src in @('server', 'game') + @(if ($usesGame2) { 'game2' }) + @($bots.Keys | ForEach-Object { "bot:$_" })) {
				$ls = Lines-Of $src
				$windowFrom[$src] = if ($ls -and -not $firstStep) { [Math]::Max(0, $ls.Count - 1) } else { 0 }
				$cursor[$src] = $windowFrom[$src]
			}
			$firstStep = $false
			continue
		}
		if ($stopped) { continue }
		if ($t[0] -eq 'bot' -and $gameUp -and ($t -notcontains '--cell' -or $t -notcontains '--worldspace')) {
			$laneFault = Update-Place $t[1]
			if ($laneFault) { $unsafe = "the lane's own fault, nothing after it was judged: $laneFault"; $sceneLost = Get-SceneEnd 'line'; break }
		}
		# $NAME: its value; ${NAME+80} a number with that added; ${NAME:} a path with ':' between its numbers (for --do).
		# One with none (its set was skipped or failed) skips the line.
		$missing = ''
		for ($i = 0; $i -lt $t.Count; $i++) {
			$t[$i] = [regex]::Replace($t[$i], '\$\{([A-Z][A-Z0-9_]*)([+-]\d+|:)\}|\$\{?([A-Z][A-Z0-9_]*)\}?', {
				param($m)
				$n = $m.Groups[1].Value + $m.Groups[3].Value; $how = $m.Groups[2].Value
				if (-not $vars.ContainsKey($n)) { $script:missing = $n; return $m.Value }
				if (-not $how) { return $vars[$n] }
				if ($how -eq ':') { return $vars[$n] -replace '[,;]', ':' }
				if ($vars[$n] -notmatch '^-?\d+(\.\d+)?$') { $script:missing = $n; return $m.Value }  # no number: nothing to add to
				return ([double]$vars[$n] + [int]$how).ToString([Globalization.CultureInfo]::InvariantCulture)
			})
		}
		$text = $t -join ' '
		if ($missing) { Say $(if ($gameUp) { 'FAIL' } else { 'SKIP' }) (Name-Of $line $text) "`$$missing has no value"; $sceneLost = Get-SceneEnd 'failure'; if ($sceneLost) { break }; continue }
		$proof = Get-LineProof ([string[]]$line.Words); $passes = $counts.PASS; $failures = $counts.FAIL
		$needsGame = $t[0] -in 'need', 'dc', 'set', 'watch', 'aim', 'press', 'plant', 'place', 'placed', 'fight', 'shoot' -or ($t[0] -in 'waitfor', 'expect' -and $t[1] -in 'game', 'game2') -or ($t[0] -eq 'log' -and $t[2] -in 'game', 'game2') -or ($t[0] -eq 'expect' -and $t[1] -eq 'reply' -and $null -eq $lastReply) -or ($t[0] -eq 'expect' -and $t[1] -in 'engine', 'smooth', 'passes')
		if ($t[0] -eq 'expect' -and $t[1] -in 'rules', 'samples', 'report', 'together') { $needsGame = $true }
		$here = $gameUp -and ($t[0] -ne 'expect' -or $t[1] -ne 'together' -or $otherGame.gameUp)
		if ($needsGame -and -not $here) {
			if ($t[0] -eq 'need') { Say 'SKIP' "step $step" "no $onGame`: the rest of the step needs it"; $stopped = 'no game'; continue }
			if ($t[0] -eq 'dc') { $lastReply = $null }
			Say 'SKIP' (Name-Of $line $text) $(if ($usesGame2) { 'one of the two games is not there' } else { 'no game' })
			continue
		}
		# "It is over" or "it never was" stands on what was seen: a field wanted to be something above that never was, or a
		# source nothing in this step has shown at work, leaves nothing to judge.
		$unseen = @($proof.Nothing | Where-Object { $wanted.ContainsKey($_) -and -not $fieldSeen.ContainsKey($_) })
		if ($proof.Absent -and -not $shown.ContainsKey($proof.Absent)) { $unseen += $proof.Absent }
		foreach ($k in $proof.Fields) { $wanted[$k] = $true }
		if ($unseen.Count) { Say 'FAIL' (Name-Of $line $text) "nothing to judge: $(($unseen -replace '\|', ' ') -join ', ') was never seen to be there before it"; $sceneLost = Get-SceneEnd 'failure'; if ($sceneLost) { break }; continue }
		switch ($t[0]) {
			'need' {
				# What the save must be for the lane to say anything of the mod: another one is no fault, and the lane ends here.
				if ($t[1] -eq 'reply') {
					if ($lastReply -notmatch $t[2]) { $notJudged = "step $step, $(Name-Of $line $text): the game said '$lastReply'" }
					else { Write-Host "        as the lane needs it: $(Name-Of $line $text)" }
				}
				if ($t[1] -eq 'newest') {
					$fault = Get-SaveFault $t[2]
					if ($fault) { Say 'FAIL' (Name-Of $line $text) $fault; $unsafe = "no death may come now: $fault" }
					else { $onlySave = $t[2]; Say 'PASS' (Name-Of $line $text) "$($t[2]) is the newest save, the autosaves are off" }
				}
				# A walk that meets something solid is the place's fault, not the movement's: said as that, and the step ends.
				if ($t[1] -eq 'clear') {
					# Someone standing on the way (an animal, a traveller) is given a while to move on.
					$deadline = (Get-Date).AddSeconds(30)
					do {
						$got = Dev "ground clear $($t[2..($t.Count - 1)] -join ' ')"; $lastReply = $got
						$someone = (Field $got 'clear') -eq '0' -and (Field $got 'actor') -eq '1' -and (Get-Date) -lt $deadline
						if ($someone) { Start-Sleep -Seconds 1 }
					} while ($someone)
					$what = Name-Of $line 'the ground is clear'
					if ((Field $got 'clear') -eq '1' -and (Field $got 'rays') -match '^[1-9]') { Say 'PASS' $what $got }
					elseif ((Field $got 'clear') -eq '0') { Say 'FAIL' $what "the ground is not clear: $got (the scenario's place, not the mod)"; $stopped = 'the ground is not clear' }
					else { Say 'FAIL' $what "the ground could not be looked at: $got"; $stopped = 'the ground could not be looked at' }
				}
			}
			'dc' {
				if ($text -match '^dc (console )?(load|loadgame|qql)\b') { $loadsAsked++ }
				if ($text -match '^dc console (player|0*14)\.kill\b') { $deathsAsked++; $loadsAsked++ }
				if ($text -match "^dc console save ($laneSave)$" -and $ownSaves -notcontains $Matches[1]) { $ownSaves += $Matches[1] }
				$lost = Get-LostRef ($t[1..($t.Count - 1)] -join ' ')
				if ($lost) { $unsafe = "the lane's own fault, nothing after it was judged: '$($t[1..($t.Count - 1)] -join ' ')' moves nobody, the game holds no reference ${lost}: go to its cell first (coc)"; break }
				$lastReply = if ($t.Count -eq 2 -and $t[1] -eq 'memguard') { Read-MemoryGuard } else { Dev ($t[1..($t.Count - 1)] -join ' ') }
				Write-Host "        $onGame> $($t[1..($t.Count - 1)] -join ' '): $(if ($lastReply.Length -gt 160 -and $t[1] -ne 'script') { $lastReply.Substring(0, 160) } else { $lastReply })"
				# set-up the game refused is a scene that is not there; a lane that wants the error reads it with expect reply
				$next = $lines[$lines.IndexOf($line) + 1]
				if ($lastReply -match '^error\b' -and -not ($next -and $next.Words[0] -eq 'expect' -and $next.Words[1] -eq 'reply')) { Say 'FAIL' (Name-Of $line $text) $lastReply; $stopped = 'the game refused a command' }
				# A coc is done once our player is there: the console says ran to it either way (proof.ps1 knows the places).
				$going = Get-Going ($t[1..($t.Count - 1)] -join ' ')
				if ($going -and -not $stopped) {
					$within = if ($env:SKYRIMCOOP_LANE_ARRIVE) { [int]$env:SKYRIMCOOP_LANE_ARRIVE } else { 60 }
					$clock = [Diagnostics.Stopwatch]::StartNew()
					while (-not (Test-Arrived $going ($is = Dev 'where')) -and $clock.Elapsed.TotalSeconds -lt $within) { Start-Sleep -Milliseconds 500 }
					if (Test-Arrived $going $is) { Write-Host "        there: $($going.Name)" }
					else { Say 'FAIL' (Name-Of $line $text) "our player never came to $($going.Name) in $within s: $is"; $stopped = 'our player is not at the place' }
				}
			}
			'set' {
				$got = Dev $t[2]; $lastReply = $got
				if ($got -match $t[3] -and $Matches[1]) {
					$vars[$t[1]] = $Matches[1]
					if ($t[1] -in 'CELL', 'WS', 'X', 'Y', 'Z') { $placeOwn[$t[1]] = $true }
					if ($t[2] -notmatch '^describe\s') { Forget-Thing $Matches[1] }  # named anew here: a thing just made often has a freed stand-in's id
					Write-Host "        $($t[1]) = $($vars[$t[1]])"
				}
				else { Say 'FAIL' (Name-Of $line "set $($t[1])") "'$($t[2])' said '$got'"; $stopped = 'a value could not be read' }
			}
			'log' {
				$ls = Lines-Of $t[2]
				$found = @($ls | Select-Object -Skip $windowFrom[$t[2]] | Where-Object { $_ -match $t[3] }) | Select-Object -Last 1
				if ($found -and $found -match $t[3]) { $vars[$t[1]] = $Matches[1]; Set-ThingFromLog $Matches[1] "$($t[2]) $found"; Write-Host "        $($t[1]) = $($Matches[1]) ($($t[2]))" }
				else { Say 'FAIL' (Name-Of $line "log $($t[1])") "no line /$($t[3])/ in $($t[2])'s window"; $stopped = 'a value could not be read' }
			}
			'bot' {
				$name = $t[1]
				$given = @($t | Select-Object -Skip 2)  # not $t[2..1]: with no flags that range counts down and gives the name again
				$defaults = [ordered]@{ '--server' = "127.0.0.1:$Port"; '--name' = $name; '--content-hash' = $vars['HASH']; '--seconds' = '300';
					'--cell' = $vars['CELL']; '--worldspace' = $vars['WS']; '--x' = $vars['X']; '--y' = $vars['Y']; '--z' = $vars['Z'] }
				$argv = @()
				foreach ($k in $defaults.Keys) { if ($given -notcontains $k) { $argv += $k, $defaults[$k] } }
				$argv += $given
				if ($bots[$name] -and -not $bots[$name].Run.Process.HasExited) { $bots[$name].Run.Close() }
				$log = Join-Path $logDir "bot-$name.log"
				# a second bot of the same name writes on in the first's log: its window is its own lines
				$before = if (Test-Path $log) { [Math]::Max(0, ((Read-Text $log) -split "`r?`n").Count - 1) } else { 0 }
				$bots[$name] = [pscustomobject]@{ Run = [FastLaneChild]::Start($botExe, (($argv | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '), $log); Log = $log }
				$windowFrom["bot:$name"] = $before; $cursor["bot:$name"] = $before
				Write-Host "        bot $name`: SkyrimCoopBot $($argv -join ' ')"
			}
			'plant' {
				$realNames = Get-RealNames @($t | Select-Object -Skip 2)
				$namesFile = New-NamesFile (Split-Path $gameLog) $realNames
				$namesAt = Get-Date
				Write-Host "        in a hang report and a crash log beside the game's: $(Get-KindCounts $realNames) (deleted at the end)"
			}
			'tell' {
				# The bot runs it as it comes and prints "do <line>", or "refused '<line>'": waited for, so what comes after is after it.
				$b = $bots[$t[1].Substring(4)]; $said = $t[2..($t.Count - 1)] -join ' '
				$ls = Lines-Of $t[1]; $from = $ls.Count - 1; $heard = ''
				$there = $b -and -not $b.Run.Process.HasExited -and $b.Run.Say($said)
				$clock = [Diagnostics.Stopwatch]::StartNew()
				while ($there -and -not $heard -and $clock.Elapsed.TotalSeconds -lt 5) {
					Start-Sleep -Milliseconds 20
					$ls = Lines-Of $t[1]
					$heard = @($ls | Select-Object -Skip $from | Where-Object { $_ -match '^(t=\S+ do|refused) ' }) | Select-Object -First 1
				}
				if ($heard -match '^t=') { Write-Host "        $($t[1])> $said" }
				else { Say 'FAIL' (Name-Of $line $text) $(if ($heard) { $heard } elseif ($there) { 'the bot did not do it in 5 s' } else { 'the bot is not there' }); $stopped = 'the bot did not do as told' }
			}
			'stop' {
				$b = $bots[$t[1].Substring(4)]
				if ($b) { $b.Run.Close(); Write-Host "        $($t[1]) stopped (exit $($b.Run.Process.ExitCode))" } else { Say 'FAIL' (Name-Of $line $text) 'no such bot' }
			}
			'may' { $deathsAsked++; $loadsAsked++; Write-Host "        our player may die now$(if ($line.Label) { ": $($line.Label)" })" }
			'restart' {
				# Killed, as a server that crashed: nobody hears a goodbye. The same port, the same arguments, the same log going on.
				$listening = 'listening on UDP port'
				$before = [regex]::Matches((Read-Text $serverLog), $listening).Count
				$server.Close()
				$server = [FastLaneChild]::Start($serverExe, $arguments, $serverLog)
				$deadline = (Get-Date).AddSeconds(15)
				while ((Get-Date) -lt $deadline -and -not $server.Process.HasExited -and [regex]::Matches((Read-Text $serverLog), $listening).Count -le $before) { Start-Sleep -Milliseconds 100 }
				if ([regex]::Matches((Read-Text $serverLog), $listening).Count -gt $before) { Write-Host '        the server was killed and started anew' }
				else { Say 'FAIL' (Name-Of $line $text) 'the server did not start again'; $stopped = 'the server did not start again' }
			}
			'line' { $wire.Down = $t[1] -eq 'down'; Write-Host "        the line to the server is $($t[1]) ($($wire.Passed) packets passed, $($wire.Lost) lost)" }
			'wait' { Start-Sleep -Milliseconds ([int]([double]$t[1] * 1000)) }
			'watch' {
				# What the engine says of several things once a second, one line a reading: of a dev command's answer every match of
				# its regex, of a program's log the newest line in the step's window that matches. A line is shown when it differs from
				# the one before, all are kept in the run's folder. It judges nothing: the last line is the reply for an expect reply.
				$script:samplings++
				$file = Join-Path $logDir ("watch-{0:00}-{1}.txt" -f $script:samplings, $step)
				$clock = [Diagnostics.Stopwatch]::StartNew(); $was = $null
				do {
					$began = $clock.Elapsed.TotalSeconds
					$now = @(for ($i = 3; $i -lt $t.Count; $i += 2) {
						if ($t[$i] -match $SOURCE_RE) {
							$ls = Lines-Of $t[$i]
							$found = @($ls | Select-Object -Skip $windowFrom[$t[$i]] | Where-Object { $_ -match $t[$i + 1] }) | Select-Object -Last 1
							if ($found) { $found.Trim() } else { '-' }
						} else {
							$got = Dev $t[$i]
							$kept = @([regex]::Matches($got, $t[$i + 1]) | ForEach-Object { $_.Value.Trim() })
							if ($kept.Count) { $kept -join ' ' } elseif ($got -like 'error*') { $got } else { '-' }
						}
					}) -join ' | '
					$line1 = "$($began.ToString('000.0', [Globalization.CultureInfo]::InvariantCulture)) $now"
					[IO.File]::AppendAllText($file, "$line1`r`n")
					if ($now -ne $was) { Write-Host "        $line1"; $was = $now }
					$lastReply = $now
					$over = $now -match $t[2]
					$left = 1000 - ($clock.Elapsed.TotalSeconds - $began) * 1000
					if (-not $over -and $left -gt 0) { Start-Sleep -Milliseconds ([int]$left) }
				} while (-not $over -and $clock.Elapsed.TotalSeconds -lt [int]$t[1])
				Write-Host "        watched for $([int]$clock.Elapsed.TotalSeconds) s, $(if ($over) { "until /$($t[2])/" } else { "and /$($t[2])/ never came" }) ($file)"
			}
			'waitfor' {
				$src = $t[1]; $deadline = (Get-Date).AddSeconds([int]$t[3]); $hit = $null
				do {
					$ls = Lines-Of $src
					for ($i = [Math]::Max($cursor[$src], $windowFrom[$src]); $ls -and $i -lt $ls.Count; $i++) { if ($ls[$i] -match $t[2]) { $hit = $i; break } }
					if ($null -eq $hit) { Start-Sleep -Milliseconds 500 }
				} while ($null -eq $hit -and (Get-Date) -lt $deadline)
				if ($null -ne $hit) { $cursor[$src] = $hit + 1; Say 'PASS' (Name-Of $line "waitfor $src /$($t[2])/") (Short-Line $ls[$hit]) }
				else { Say 'FAIL' (Name-Of $line "waitfor $src /$($t[2])/") "no such line in $($t[3]) s"; $stopped = 'what it waited for never came'; if ($src -eq 'game' -and $gameUp) { Write-Host "        menus then: $(Dev 'boxes')" } }
			}
			'aim' {
				# F4's aim (aimat, then crosshair) in Skyrim's words: `lookat <ref> aim` turns the player's view onto the
				# reference with the virtual pad's right stick (src/game/VirtualPad.cpp), and `pickinfo <ref>` reads the
				# crosshair pick's own target (CrosshairPickData). Each try gives the turn a second. Never on it: the
				# scenario's aim is wrong, not the mod.
				$tries = if ($t.Count -gt 2) { [int]$t[2] } else { 6 }
				$ref = Resolve-Ref $t[1]
				$got = "error: no reference $($t[1]) ($ref)"
				for ($n = 0; $ref -match '^[0-9A-F]{8}$' -and $n -lt $tries; $n++) {
					# A thing that lies on the floor has no chest, nor has a dead body: after the first try the floor at it is looked at, and a little
					# past it, so that the crosshair's line crosses it (the rig's drops step does the same).
					$look = "lookat $ref aim"
					if ($n -gt 0 -and $got -notmatch ' dead=0\b') {
						$at = [regex]::Match((Dev "ref $ref"), ' at=\(?(-?[0-9.]+)[, ]+(-?[0-9.]+)'); $me = [regex]::Match((Dev 'where'), 'pos=\((-?[0-9.]+),(-?[0-9.]+)')
						if ($at.Success -and $me.Success) {
							$x = [double]$at.Groups[1].Value; $y = [double]$at.Groups[2].Value; $dx = $x - [double]$me.Groups[1].Value; $dy = $y - [double]$me.Groups[2].Value
							$far = [Math]::Max(1, [Math]::Sqrt($dx * $dx + $dy * $dy)); $past = 8 * (($n - 1) % 5)
							$look = "lookat $([Math]::Round($x + $dx / $far * $past)) $([Math]::Round($y + $dy / $far * $past)) ground"
						}
					}
					$got = Dev $look
					if ($got -like 'error*') { break }
					Start-Sleep -Seconds 1
					$got = Dev "pickinfo $ref"; $lastReply = $got
					# On it as the view still turned is not on it: a view that crosses a chest's lid on its way over it was past it by the press.
					if ((Field $got 'target') -eq $ref) {
						[void](Dev 'lookat stop')
						Start-Sleep -Milliseconds 400
						$got = Dev "pickinfo $ref"; $lastReply = $got
						if ((Field $got 'target') -eq $ref) { break }
					}
				}
				[void](Dev 'lookat stop')
				if ((Field $got 'target') -eq $ref) { Say 'PASS' (Name-Of $line "aim $($t[1])") "try $n`: the crosshair is on $ref" }
				else { Say 'FAIL' (Name-Of $line "aim $($t[1])") "$got (the scenario's aim, not the mod)"; $stopped = 'the crosshair never came onto its reference' }
			}
			{ $_ -in 'fight', 'shoot' } {
				$f = Read-FightLine ([string[]]$t); $what = Name-Of $line $text
				$end = if ($f.Why) { @{ Ok = $false; Why = $f.Why; Reply = '' } } elseif ($t[0] -eq 'fight') { Invoke-Fight $f } else { Invoke-Shoot $f }
				$lastReply = $end.Reply
				if ($end.Ok) { Say 'PASS' $what "$($end.Why): $(Short-Line $end.Reply)" }
				else { Say 'FAIL' $what "$($end.Why) (last: $(Short-Line $end.Reply))"; $stopped = 'a fight did not end as the lane wants it' }
			}
			{ $_ -in 'place', 'placed' } {
				$ref = $t[1]; $want = $null; $what = Name-Of $line $text
				try { $want = [double[]]@($t[2..5] | ForEach-Object { [double]::Parse($_, [Globalization.CultureInfo]::InvariantCulture) }) } catch { Say 'FAIL' $what 'its place is no four numbers'; $stopped = 'no place to stand at'; break }
				$lost = if ($t[0] -eq 'place') { Get-LostRef "console $ref.moveto player" }
				if ($lost) { $unsafe = "the lane's own fault, nothing after it was judged: '$text' moves nobody, the game holds no reference ${lost}: go to its cell first (coc)"; break }
				$looks = @(); $spot = $null
				# put there, then once more when it is not there after all; placed only looks
				foreach ($try in $(if ($t[0] -eq 'place') { 1, 2 } else { 0 })) {
					if ($try) { $refused = Move-ToSpot $ref $want; if ($refused) { $looks += "move $try refused: $refused"; continue } }
					$spot = Wait-Spot $ref $want $(if ($try) { 5 } else { 10 })
					if ($spot.Ok) { break }
					$looks += "$(if ($try) { "after move $try" } else { 'as it stands' }): $($spot.Why), $($spot.First), then $($spot.Second)$(if ($spot.Walked) { " (it walks: $($spot.Walked) units in a second)" })"
					# One who walks off is slowed before the second move. An actor already loaded was seen to keep its old speed after
					# a setav speedmult; a change of what it can carry is meant to have the speed reckoned anew.
					if ($try -eq 1 -and $spot.Walked -and $ref -notmatch '^0*14$') { foreach ($c in 'setav speedmult 1', 'modav carryweight 1', 'modav carryweight -1') { [void](Dev "console $ref.$c") } }
				}
				if ($spot -and $spot.Ok) { Say 'PASS' $what "$($spot.Second), twice$(if ($looks) { "; $($looks -join '; ')" })" }
				else { Say 'FAIL' $what "wanted x=$($want[0]) y=$($want[1]) z=$($want[2]) rz=$($want[3]); $($looks -join '; ')"; $stopped = 'it does not stand where the scene wants it' }
			}
			'press' {
				$ref = Resolve-Ref $t[1]
				$got = if ($ref -match '^[0-9A-F]{8}$') { Dev "pickinfo $ref" } else { "error: no reference $($t[1]) ($ref)" }
				if ((Field $got 'target') -eq $ref) {
					$lastReply = Dev ($t[2..($t.Count - 1)] -join ' ')
					Write-Host "        game> $($t[2..($t.Count - 1)] -join ' ') (on $ref): $lastReply"
				} else { $lastReply = $got; Say 'FAIL' (Name-Of $line "press $($t[1])") "refused: the crosshair is on $(if (Field $got 'target') { Field $got 'target' } else { $got })"; $stopped = 'a press was not on its reference' }
			}
			'expect' {
				if ($t[1] -eq 'report') {
					# The newest bug report since the names were planted, read as a stranger on GitHub would; deleted after.
					$what = Name-Of $line 'the bug report is clean'
					$report = if ($namesFile) { Get-ChildItem (Split-Path $gameLog) -Filter 'SkyrimCoop-report-*.txt' | Where-Object { $_.LastWriteTime -ge $namesAt } | Sort-Object LastWriteTime | Select-Object -Last 1 }
					if (-not $report) { Say 'FAIL' $what "no report was written$(if (-not $namesFile) { ', and no names planted' })"; $stopped = 'no report to read' }
					else {
						$text = Read-Text $report.FullName
						$fault = Get-ReportFault $text $realNames
						if ($fault) { Say 'FAIL' $what $fault } else { Say 'PASS' $what "none of $(Get-KindCounts $realNames) in its $(($text -split "`n").Count) lines" }
						Remove-Item -LiteralPath $report.FullName -Force
					}
				} elseif ($t[1] -eq 'reply') {
					if ($lastReply -and $lastReply -match $t[2]) { Say 'PASS' (Name-Of $line "reply /$($t[2])/") (Short-Line $Matches[0]) } else { Say 'FAIL' (Name-Of $line "reply /$($t[2])/") "got '$lastReply'" }
				} elseif ($t[1] -eq 'engine') {
					# The engine's own state of the reference (dev describe: its place, its 3D, its inventory list), read again
					# each half second for up to [seconds] until it holds, and once more as they are up, so a step need not guess how
					# long the game takes.
					$ref = $t[2]; $field = $t[3]; $op = $t[4]; $want = $t[5]
					$deadline = (Get-Date).AddSeconds($(if ($t.Count -gt 6) { [int]$t[6] } else { 0 }))
					$what = Name-Of $line "engine $ref $field $op $want"
					do {
						$got = Dev "describe $ref"; $lastReply = $got
						$have = Field $got $field; $twice = Get-Twice $got $field
						$ok = -not $twice -and $got -notlike 'error*' -and (Test-Value $have $op $want)
						$left = ($deadline - (Get-Date)).TotalMilliseconds
						if (-not $ok -and -not $twice -and $left -gt 0) { Start-Sleep -Milliseconds ([Math]::Min(500, [Math]::Ceiling($left))) }
					} while (-not $ok -and -not $twice -and $left -gt 0)
					if ($ok) { Say 'PASS' $what "$field=$have" }
					elseif ($twice) { Say 'FAIL' $what "describe names $field twice ($twice): nothing to judge by" }
					elseif ($got -like 'error*') { Say 'FAIL' $what $got }
					else { Say 'FAIL' $what "$field=$(if ($have) { $have } else { '(none)' }) in: $(if ($got.Length -gt 200) { $got.Substring(0, 200) } else { $got })" }
				} elseif ($t[1] -eq 'together') {
					# The same body in two games: where the first has <ref> and where the second has <ref2>, read one right after the
					# other, no farther apart than <max> units. Again each half second for up to [seconds], as expect engine.
					$max = [double]$t[4]; $deadline = (Get-Date).AddSeconds($(if ($t.Count -gt 5) { [int]$t[5] } else { 0 }))
					$what = Name-Of $line "together $($t[2]) $($t[3]) <= $max"
					do {
						$a = Dev "describe $($t[2])"; Use-Game 'game2'; $b = Dev "describe $($t[3])"; Use-Game 'game'; $lastReply = $b
						$off = @('x', 'y', 'z' | ForEach-Object { $p = Field $a $_; $q = Field $b $_; if ($p -ne '' -and $q -ne '') { [double]$p - [double]$q } })
						$far = if ($off.Count -eq 3) { [Math]::Sqrt($off[0] * $off[0] + $off[1] * $off[1] + $off[2] * $off[2]) } else { -1 }
						$ok = $far -ge 0 -and $far -le $max
						if (-not $ok -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
					} while (-not $ok -and (Get-Date) -lt $deadline)
					if ($ok) { Say 'PASS' $what "$([Math]::Round($far, 1)) units apart" }
					elseif ($far -ge 0) { Say 'FAIL' $what "$([Math]::Round($far, 1)) units apart: $(Some-Place $a) in game, $(Some-Place $b) in game2" }
					else { Say 'FAIL' $what "one of them has no place: $(Short-Line $a) | $(Short-Line $b)" }
				} elseif ($t[1] -eq 'rules') {
					# The reference's own state read as fast as the dev channel answers (one describe at a time, each run by the
					# game's next tick: once a frame at most) for [seconds], kept in the run's folder, and judged by the table's
					# own check. Only an answer that found the reference is a sample.
					$ref = $t[2]; $rule = Read-RulesLine $t
					$table = $RULE_TABLES[$t[3]]
					$what = Name-Of $line "rules $ref $($t[3])"
					$script:samplings++
					$file = Join-Path $logDir ("samples-{0:00}-{1}-{2}.txt" -f $script:samplings, $step, $t[3])
					$taken = New-Object System.Collections.Generic.List[string]
					$taken.Add("# lane $(Split-Path $path -Leaf), step $step`: describe, the seconds since the first was asked")
					$clock = [Diagnostics.Stopwatch]::StartNew()
					$asked = 0; $lost = ''; $lastAt = 0.0
					do {
						$got = Dev "describe $ref"; $asked++
						$at = $clock.Elapsed.TotalSeconds
						if ($got -like 'error*' -or $got -match '(^|\s)found=0(\s|$)' -or $got -notmatch '(^|\s)driver=') { $lost = $got; Start-Sleep -Milliseconds 50 }
						else { $taken.Add("$($at.ToString('00.000', [Globalization.CultureInfo]::InvariantCulture)) $got"); $lastAt = $at }
					} while ($clock.Elapsed.TotalSeconds -lt $rule.Seconds)
					$lastReply = $got
					$over = $clock.Elapsed.TotalSeconds - $lastAt
					[IO.File]::WriteAllLines($file, $taken)
					$n = $taken.Count - 1
					$recorded = @($taken | Select-Object -Skip 1)
					$judged = @()
					if ($n) {
						$judged = @(& $table.Check $file -Table $table.Table -Skip $rule.Skip)
						$code = $LASTEXITCODE
					}
					# what a verdict leaves out is always said, on a PASS too
					foreach ($s in $rule.Skip) { Write-Host "        skipped by the lane, not judged: $s" -ForegroundColor Yellow }
					foreach ($j in $judged) { if ($j -like 'not judged*' -or $j -like 'not allowed*' -or $j -like '  *') { Write-Host "        $j" } }
					$kept = "samples in $file"
					$last = if ($judged.Count) { $judged[-1] } else { '' }
					if ($n -eq 0) { Say 'FAIL' $what "no samples in $asked readings: $(if ($lost.Length -gt 160) { $lost.Substring(0, 160) } else { $lost })" }
					elseif ($code -eq 1) {
						$why = @($judged -like 'not allowed: *')[0] -replace '^not allowed: ', ''
						$before = @($judged -like '  before: *')[0] -replace '^\s*before:\s*', ''
						$after = @($judged -like '  refused: *')[0] -replace '^\s*refused:\s*', ''
						Say 'FAIL' $what "$why; before: $before; first refused: $after ($n samples; $kept)"
					}
					elseif ($code -eq 3) { Say 'FAIL' $what "too sparse to judge: $($last -replace '^TRACE: SPARSE ', '') ($n samples of $asked readings; $kept)" }
					elseif ($code -ne 0) { Say 'FAIL' $what "not judged: $last ($kept)" }
					elseif ($over -gt 0.5) { Say 'FAIL' $what "too sparse to judge: no sample for the last $([int]($over * 1000)) ms: $(if ($lost.Length -gt 160) { $lost.Substring(0, 160) } else { $lost }) ($kept)" }
					else { Say 'PASS' $what "$n samples in $($rule.Seconds) s$(if ($rule.Skip.Count) { "; SKIPPED: $($rule.Skip -join ', ')" })$(if ($last -match 'notJudged=(.+)$' -and $Matches[1] -ne 'none') { "; not judged: $($Matches[1])" })" }
				} elseif ($t[1] -eq 'samples') {
					# The last expect rules' samples once more, for one field: all of them (the first that is not), some (at least
					# one) or the last. A sample whose field is none or missing is left out; too few with it is no verdict.
					$what = Name-Of $line "samples $($t[2]) $($t[3]) $($t[4]) $($t[5])"
					$with = @($recorded | Where-Object { $v = Field $_ $t[3]; $v -and $v -ne 'none' })
					if ($recorded.Count -eq 0) { Say 'FAIL' $what 'no expect rules in this step took any samples before it' }
					elseif ($with.Count -lt 10) { Say 'FAIL' $what "only $($with.Count) of $($recorded.Count) samples have $($t[3]): nothing to judge" }
					else {
						$of = "$($with.Count) of $($recorded.Count) samples with $($t[3])"
						$good = @($with | Where-Object { Test-Value (Field $_ $t[3]) $t[4] $t[5] })
						$at = { param($s) "$(($s -split ' ')[0]) $($t[3])=$(Field $s $t[3])" }
						if ($t[2] -eq 'last') {
							$s = $with[$with.Count - 1]
							if (Test-Value (Field $s $t[3]) $t[4] $t[5]) { Say 'PASS' $what (& $at $s) } else { Say 'FAIL' $what "the last is $(& $at $s)" }
						}
						elseif ($t[2] -eq 'some') {
							if ($good.Count) { Say 'PASS' $what "$($good.Count) of them, the first $(& $at $good[0]) ($of)" } else { Say 'FAIL' $what "none of $of, the last $(& $at $with[$with.Count - 1])" }
						}
						elseif ($good.Count -eq $with.Count) { Say 'PASS' $what $of }
						else {
							$badOnes = @($with | Where-Object { -not (Test-Value (Field $_ $t[3]) $t[4] $t[5]) })
							Say 'FAIL' $what "$($badOnes.Count) are not, the first $(& $at $badOnes[0]) ($of)"
						}
					}
				} elseif ($t[1] -eq 'passes') {
					# The engine's own state going through these values, each right after the one before, read as fast as the dev
					# channel answers (about once a frame). It begins as the first value turns into the second (waited for, up to
					# [seconds]); from there any other value, or one of the <field>=<value> that is not so in any reading up to the
					# last value, fails it.
					$ref = $t[2]; $field = $t[3]; $want = $t[4] -split ','
					$until = (Get-Date).AddSeconds($(if ($t.Count -gt 5) { [int]$t[5] } else { 10 }))
					$held = @($t | Select-Object -Skip 6)
					$what = Name-Of $line "passes $ref $field $($t[4])"
					$at = -1; $reads = 0; $why = ''; $seen = ''
					while (-not $why -and $at -lt $want.Count - 1 -and (Get-Date) -lt $until) {
						$got = Dev "describe $ref"; $lastReply = $got
						if ($got -like 'error*') { $why = $got; break }
						$have = Field $got $field
						if ($at -le 0) {
							if ($have -eq $want[0]) { $at = 0; continue }
							if ($at -lt 0) { continue }
						}
						$reads++
						if ($have -ne $want[$at]) {
							if ($have -ne $want[$at + 1]) { $why = "$field went from $($want[$at]) to $have, not $($want[$at + 1])"; break }
							$at++
						}
						foreach ($h in $held) {
							$k, $v = $h -split '=', 2
							if ((Field $got $k) -ne $v) { $why = "$k=$(Field $got $k), not $v, at $field=$have"; break }
						}
					}
					if (-not $why -and $at -lt $want.Count - 1) { $why = "in time $field only got to $(if ($at -lt 0) { "no $($want[0])" } else { $want[$at] })" }
					if ($why) { Say 'FAIL' $what $why } else { Say 'PASS' $what "$field $($want -join ' then '), $reads readings$(if ($held) { ", $($held -join ' ') in each" })" }
				} elseif ($t[1] -eq 'smooth') {
					# How smoothly the reference's 3D moves, from where the engine draws it (describe's 3dx 3dy) read as fast as
					# the dev channel answers over [seconds] (default 3). Its jitter is the farthest one reading went back
					# against the way it went over the whole span: a body that only goes forward is 0. Coarse (a reading is
					# not one per frame): tools/rig/jitter.awk on an engine trace is the exact measure.
					$ref = $t[2]; $max = [double]$t[3]
					$until = (Get-Date).AddSeconds($(if ($t.Count -gt 4) { [int]$t[4] } else { 3 }))
					$secs = if ($t.Count -gt 4) { [int]$t[4] } else { 3 }; $gone = ''
					$pts = New-Object System.Collections.ArrayList
					do {
						$got = Dev "describe $ref"
						if ($got -like 'error*') { $gone = $got; break }
						$x = Field $got '3dx'; $y = Field $got '3dy'
						if (-not $x) { $x = Field $got 'x'; $y = Field $got 'y' }
						if (-not $x -or -not $y) { $gone = $got; break }  # it is not there any more: the readings before are not the whole span
						[void]$pts.Add(@([double]$x, [double]$y))
						Start-Sleep -Milliseconds 30
					} while ((Get-Date) -lt $until)
					$what = Name-Of $line "smooth $ref <= $max"
					if ($gone) { Say 'FAIL' $what "it was gone after $($pts.Count) readings: $(Short-Line $gone)" }
					elseif ($pts.Count -lt [Math]::Max(3, 5 * $secs)) { Say 'FAIL' $what "too few readings ($($pts.Count) in $secs s): a step back between two of them would not be seen" }
					else {
						$dx = $pts[$pts.Count - 1][0] - $pts[0][0]; $dy = $pts[$pts.Count - 1][1] - $pts[0][1]
						$len = [Math]::Sqrt($dx * $dx + $dy * $dy)
						if ($len -lt 10 * $secs) { Say 'FAIL' $what "it hardly moved in $secs s, or it came back to where it began ($([Math]::Round($len, 1)) units in $($pts.Count) readings): nothing to judge" }
						else {
							$worst = 0.0; $most = 0.0
							for ($i = 1; $i -lt $pts.Count; $i++) {
								$along = (($pts[$i][0] - $pts[$i - 1][0]) * $dx + ($pts[$i][1] - $pts[$i - 1][1]) * $dy) / $len
								if (-$along -gt $worst) { $worst = -$along }
								if ($along -gt $most) { $most = $along }
							}
							$msg = "worst step back $([Math]::Round($worst, 1)) u over $($pts.Count) readings, $([Math]::Round($len)) u travelled, longest step on $([Math]::Round($most, 1)) u (shown, not judged)"
							if ($worst -le $max) { Say 'PASS' $what $msg } else { Say 'FAIL' $what $msg }
						}
					}
				} elseif ($t[1] -eq 'exit') {
					$b = $bots[$t[2].Substring(4)]
					if (-not $b) { Say 'FAIL' (Name-Of $line $text) 'no such bot' }
					else {
						if (-not $b.Run.Process.WaitForExit(60000)) { $b.Run.Close() }
						$code = $b.Run.Process.ExitCode
						if ("$code" -eq $t[3]) { Say 'PASS' (Name-Of $line $text) '' } else { Say 'FAIL' (Name-Of $line $text) "exit $code" }
					}
				} else {
					$src = $t[1]
					# Lines-Of gives its lines as one object: taken into a variable first, or -Skip would skip them all
					$all = Lines-Of $src
					$ls = @($all | Select-Object -Skip ([int]$windowFrom[$src]))
					$n = @($ls | Where-Object { $_ -match $t[3] }).Count
					$what = Name-Of $line "$src $($t[2]) /$($t[3])/"
					# A program that ended writes no more lines: nothing it did not write counts for it.
					if ($proof.Absent) {
						$dead = if ($src -in 'game', 'game2') { $f = Dev 'log flush'; if ($f -ne 'flushed') { "the game does not answer ($f)" } } elseif ($src -eq 'server' -and $server.Process.HasExited) { "the server ended (exit $($server.Process.ExitCode))" }
						if ($dead) { Say 'FAIL' $what "$dead`: nothing to judge"; continue }
					}
					# A log with nothing in it in the whole run was not read: no check on it can pass, a none least of all.
					if (@($all | Where-Object { $_ -match '\S' }).Count -eq 0) { Say 'FAIL' $what "$src has no line at all in this run: nothing was looked at"; continue }
					switch ($t[2]) {
						'has' { if ($n -gt 0) { Say 'PASS' $what (Short-Line @($ls | Where-Object { $_ -match $t[3] })[0]) } else { Say 'FAIL' $what "no line matches ($($ls.Count) lines in the step's window)" } }
						'none' { if ($n -eq 0) { Say 'PASS' $what "none in $(@($ls | Where-Object { $_ -match '\S' }).Count) lines" } else { Say 'FAIL' $what "$n lines match, the first: $(@($ls | Where-Object { $_ -match $t[3] })[0])" } }
						'count' {
							$want = [int]$t[5]
							$ok = switch ($t[4]) { '==' { $n -eq $want } '!=' { $n -ne $want } '<' { $n -lt $want } '<=' { $n -le $want } '>' { $n -gt $want } '>=' { $n -ge $want } }
							if ($ok) { Say 'PASS' $what "$n" } else { Say 'FAIL' $what "$n lines, want $($t[4]) $want" }
						}
					}
				}
			}
		}
		if ($counts.PASS -gt $passes -or ($t[0] -in 'set', 'log', 'press' -and $counts.FAIL -eq $failures)) {
			foreach ($s in $proof.Shows) { $shown[$s] = $true }
			foreach ($k in $proof.Fields) { $fieldSeen[$k] = $true }
		}
		if ($stopped) { Write-Host "        (the rest of step $step is not run: $stopped)" }
		$sceneLost = Get-SceneEnd $(if ($counts.FAIL -gt $failures) { 'failure' } else { 'line' })
		if ($sceneLost -or $notJudged) { break }
	}
	Use-Game 'game'
	if ($gameUp) { foreach ($l in @((Lines-Of 'game') | Where-Object { $_ -match 'Talk: the Dialogue Menu is (up|gone)' })) { Write-Host "  a talk in this run: $($l.Trim())" -ForegroundColor Yellow } }
	if (-not $sceneLost) { $sceneLost = Get-SceneEnd 'step' }
	# Both programs must have lived to the end: one that crashed on the last line fails the lane.
	# That is a FAIL in every step, a set-up too: a crash is never "play it again".
	$step = 'end'; $gameDown = $false
	if ($gameUp -and -not $script:guardLost) {
		$f = Dev 'session status'
		# a load no line asked for can hold the game's main thread longer than the channel waits
		$clock = [Diagnostics.Stopwatch]::StartNew()
		while ($sceneLost -and $f -match '^error: timed out' -and $clock.Elapsed.TotalSeconds -lt 60) { Start-Sleep -Milliseconds 500; $f = Dev 'session status' }
		if (-not (Field $f 'role')) { $gameDown = $true; Say 'FAIL' 'the game still answers' $f }
	}
	if ($usesGame2) {
		Use-Game 'game2'
		if ($gameUp -and -not $script:guardLost) { $f2 = Dev 'session status'; if (-not (Field $f2 'role')) { Say 'FAIL' 'the second game still answers' $f2 } }
		Use-Game 'game'
	}
	# After what the lane itself saved is known, and with the bots still in: most players leave with their friends there.
	if ($quitSays -and -not $Quit) { Say 'SKIP' 'the game ends well' 'this lane is about the quit: play it with -Quit' }
	if ($Quit -and -not $gameUp) { Say 'SKIP' 'the game ends well' 'no game' }
	if ($Quit -and $gameUp -and -not $counts.FAIL -and -not $sceneLost) {
		$why = Get-QuitFault $f $quitSays
		if ($why) { Say 'FAIL' 'the game ends well' $why } else { Say 'PASS' 'the game ends well' "gone, SKSE wrote of no crash, $(if ((Field $f 'role') -eq 'none') { 'NO SESSION was left to end: the goodbye is not tested' } else { 'and its session ended first' })" }
		if ($script:gameGone) { $joined = $false; $script:switchesWere = $null; $script:scaleWas = '' }  # nothing left to put back
	}
	if ($server.Process.HasExited) { Say 'FAIL' 'the server still runs' "it ended (exit $($server.Process.ExitCode))" }
} finally {
	foreach ($b in $bots.Values) { $b.Run.Close() }
	foreach ($f in @($namesFile)) { if ($f -and (Test-Path -LiteralPath $f)) { Remove-Item -LiteralPath $f -Force } }
	if ($usesGame2) {
		Use-Game 'game2'
		if ($script:dev -and $gameUp) { Close-Menus }
		if ($joined) { [void](Dev 'session leave'); [void](Dev 'session here off') }
		if ($script:dev) { Remove-Marker; Restore-Encounters; Restore-TimeScale }
		if ($gameUp -and @($lines | Where-Object { ($_.Words -join ' ') -match '^game2 dc (godmode on|console tgm)$' }).Count) { [void](Dev 'godmode off') }
		if ($script:dev) { $script:dev.Client.Close() }
	}
	Use-Game 'game'
	if ($script:dev -and $gameUp) { Close-Menus }  # before the game is told to quit
	if ($joined) { [void](Dev 'session leave'); [void](Dev 'session here off') }
	if ($script:dev) { Remove-Marker; Restore-Encounters }
	if ($gameSaves -and $gameUp) { [void](Dev 'savenow off') }  # whatever stopped the lane
	if ($gameUp -and @($lines | Where-Object { ($_.Words -join ' ') -match '^dc (godmode on|console tgm)$' }).Count) { [void](Dev 'godmode off') }  # no load ends it, and a lane not judged runs no step after it
	$savesKept = $false
	if ($gameSaves -and $gameUp) { $ownSaves += @(Get-ChildItem $saveDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^($gameSaves)" } | ForEach-Object BaseName | Select-Object -Unique) }
	foreach ($own in $ownSaves) {
		foreach ($f in @(Get-ChildItem $saveDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -like "$own.*" })) {
			try { Move-Item -LiteralPath $f.FullName -Destination (Join-Path $logDir $f.Name) -ErrorAction Stop; $savesKept = $true; Write-Host "  the lane's own save $($f.Name) moved to $logDir" }
			catch { Say 'FAIL' "the lane's own save $($f.Name) moved aside" $_.Exception.Message }
		}
	}
	if ($script:dev) { Restore-TimeScale; $script:dev.Client.Close() }
	if ($wire) { $wire.Close() }
	if ($server) { $server.Close() }
	if (-not $failedToRun) {
		if ($gameDown -or $deathHangs) { $sceneLost = '' }  # said as the FAIL it is
		$verdict = if ($sceneLost) { 'STOPPED' } elseif ($counts.FAIL) { 'FAIL' } elseif ($notJudged) { 'NOT JUDGED' } elseif (-not $counts.PASS) { 'NOTHING CHECKED' } elseif ($counts.SKIP) { 'PARTIAL' } else { 'PASS' }
		$skipped = if ($counts.SKIP) { ", $($counts.SKIP) SKIP$(if (-not $gameUp) { ' (no game: run it again with the game up for those)' })" } else { '' }
		Write-Host ''
		foreach ($f in $fails) { Write-Host "  failed: $f" -ForegroundColor Red }
		if ($sceneLost) { Write-Host "  stopped: $sceneLost" -ForegroundColor Red }
		if ($notJudged) { Write-Host "  not judged, this save is not one for this lane: $notJudged" -ForegroundColor Yellow }
		Write-Host "FASTLANE: $verdict $($counts.PASS) PASS, $($counts.FAIL) FAIL$skipped" -ForegroundColor $(if ($counts.FAIL -or $sceneLost) { 'Red' } elseif ($notJudged) { 'Yellow' } else { 'Green' })
		if ($counts.FAIL -or $sceneLost -or $KeepLogs -or $savesKept) { Write-Host "  logs: $logDir" } else { Remove-Item -Recurse -Force $logDir -ErrorAction SilentlyContinue }
	}
}
if ($sceneLost) { exit 4 }
if ($counts.FAIL) { exit 1 }
if ($notJudged -or -not $counts.PASS) { exit 2 }
if ($counts.SKIP -and -not $NoGame) { exit 3 }
exit 0
