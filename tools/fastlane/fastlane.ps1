# The fast lane: a feature tested on this one PC in minutes, with no rig. A local SkyrimCoopServer, the real game you have
# running (as one player), and SkyrimCoopBot as the friend (the other player), driven by a scenario in tools/fastlane/*.lane.
# Ported from F4Multiplayer's tools/fastlane.ps1 (the same format and verdicts, docs/FASTLANE.md there and here); what
# differs is Skyrim's: the exes, the dev channel's port and token, and the dev commands it sends (below).
#
#   tools\fastlane\fastlane.ps1 smoke                       # tools\fastlane\smoke.lane
#   tools\fastlane\fastlane.ps1 tools\fastlane\swim.lane    # a scenario by its path
#   tools\fastlane\fastlane.ps1 smoke -NoGame               # the bot and server checks only, even with a game up
#   tools\fastlane\fastlane.ps1 smoke -Check                # read the scenario and say what it would do; starts nothing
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
#
# Exit code: 0 when every check passed (with -NoGame, the game's own SKIPs allowed: the last line then says PARTIAL), 1 on a
# FAIL, 2 when the lane could not run or checked nothing (no build, a scenario that does not read or holds a check that
# could pass on nothing (proof.ps1), a server that did not start), 3 when nothing failed but checks were SKIPped (no game), 4 when
# the lane stopped half-way because its scene was gone (our player died, or a save was loaded that it did not ask for).
#
# The scenario format is F4Multiplayer's rig plan's: one directive a line, '...' is one word ('' inside is one '),
# "-- <label>" ends a line with its name, $NAME is a value set before. docs/FASTLANE.md lists them.
[CmdletBinding(PositionalBinding = $false)]
param(
	[Parameter(Position = 0)][string]$Scenario = '',
	[int]$Port = 0,
	[string]$Mode = 'releasedbg',
	[switch]$NoGame,
	[switch]$KeepLogs,
	[switch]$Check
)

$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$laneDir = $PSScriptRoot

if (-not $Scenario) {
	Write-Host 'Usage: tools\fastlane\fastlane.ps1 <scenario> [-NoGame] [-Check] [-Port N] [-Mode releasedbg] [-KeepLogs]'
	Write-Host "Scenarios in $laneDir`:"
	Get-ChildItem $laneDir -Filter *.lane | ForEach-Object { Write-Host "  $($_.BaseName)" }
	exit 2
}
$path = $Scenario
if (-not (Test-Path $path)) { $path = Join-Path $laneDir "$Scenario.lane" }
if (-not (Test-Path $path)) { Write-Host "fastlane: no scenario $Scenario (looked for $path)"; exit 2 }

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

$SOURCE_RE = '^(game|server|bot:[A-Za-z0-9_-]+)$'
$AIM_RE = '^([0-9A-Fa-f]{1,8}|name:.+|\$\{?[A-Z][A-Z0-9_]*\}?)$'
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
# Why a line (its words) is not a well-formed directive, or ''.
function Test-Line([string[]]$t) {
	$n = $t.Count
	switch ($t[0]) {
		'title' { if ($n -lt 2) { return 'title wants text' } }
		'menu' { if ($n -ne 1) { return 'menu wants nothing after it' } }
		'server' { if ($n -lt 2) { return 'server wants the server''s extra arguments' } }
		'step' { if ($n -ne 2 -or $t[1] -notmatch '^[A-Za-z0-9_.-]+$') { return 'step wants one name (letters, digits, . _ -)' } }
		'need' {
			if ($n -ge 3 -and $t[1] -eq 'clear' -and @($t[2..($n - 1)] | Where-Object { $_ -notmatch '^-?[0-9]+(\.[0-9]+)?,-?[0-9]+(\.[0-9]+)?$' }).Count -eq 0) { return '' }
			if ($n -ne 2 -or $t[1] -ne 'game') { return 'need wants game, or clear <DX,DY> [DX,DY...]' }
		}
		{ $_ -in 'dev', 'dc' } { if ($n -lt 2) { return 'dev wants a dev command' } }
		'set' { if ($n -ne 4 -or $t[1] -notmatch '^[A-Z][A-Z0-9_]*$' -or $t[3] -notmatch '\(') { return 'set wants <NAME> <dev command> <regex with a (group)>' } }
		'log' { if ($n -ne 4 -or $t[1] -notmatch '^[A-Z][A-Z0-9_]*$' -or $t[2] -notmatch $SOURCE_RE -or $t[3] -notmatch '\(') { return 'log wants <NAME> <game|server|bot:name> <regex with a (group)>' } }
		'bot' { if ($n -lt 2 -or $t[1] -notmatch '^[A-Za-z0-9_-]+$' -or ($n % 2) -ne 0) { return 'bot wants <name> [--flag value ...] (SkyrimCoopBot''s flags, in pairs)' } }
		'stop' { if ($n -ne 2 -or $t[1] -notmatch '^bot:[A-Za-z0-9_-]+$') { return 'stop wants bot:<name>' } }
		'wait' {
			if ($n -eq 5 -and $t[1] -eq 'until' -and $t[2] -match $SOURCE_RE -and $t[4] -match '^[0-9]+$') { return '' }
			if ($n -ne 2 -or $t[1] -notmatch '^[0-9]+(\.[0-9]+)?$') { return 'wait wants <seconds> or until <game|server|bot:name> <regex> <seconds>' }
		}
		'waitfor' { if ($n -ne 4 -or $t[1] -notmatch $SOURCE_RE -or $t[3] -notmatch '^[0-9]+$') { return 'waitfor wants <game|server|bot:name> <regex> <seconds>' } }
		'aim' { if ($n -lt 2 -or $n -gt 3 -or $t[1] -notmatch $AIM_RE -or ($n -eq 3 -and $t[2] -notmatch '^[1-9][0-9]*$')) { return 'aim wants <refHex|$NAME|name:text> [tries]' } }
		'press' { if ($n -lt 3 -or $t[1] -notmatch $AIM_RE) { return 'press wants <refHex|$NAME|name:text> <dev command...>' } }
		'expect' {
			if ($n -eq 3 -and $t[1] -eq 'reply') { return '' }
			if ($t[1] -eq 'rules') { return (Read-RulesLine $t).Why }
			if ($t[1] -eq 'samples') {
				if ($n -eq 6 -and $t[2] -match '^(all|some|last)$' -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^(==|!=|<|<=|>|>=|~)$') { return '' }
				return 'expect samples wants all|some|last <field> <op> <value>'
			}
			if ($n -eq 4 -and $t[1] -eq 'log' -and $t[2] -match $SOURCE_RE) { return '' }
			if (($n -eq 6 -or $n -eq 7) -and $t[1] -eq 'engine' -and $t[2] -match $AIM_RE -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^(==|!=|<|<=|>|>=|~)$' -and ($n -eq 6 -or $t[6] -match '^[0-9]+$')) { return '' }
			if (($n -eq 4 -or $n -eq 5) -and $t[1] -eq 'smooth' -and $t[2] -match $AIM_RE -and $t[3] -match '^[0-9]+(\.[0-9]+)?$' -and ($n -eq 4 -or $t[4] -match '^[0-9]+$')) { return '' }
			if ($n -ge 5 -and $t[1] -eq 'passes' -and $t[2] -match $AIM_RE -and $t[3] -match '^[A-Za-z0-9_]+$' -and $t[4] -match '^[^,]+(,[^,]+)+$' -and ($n -eq 5 -or $t[5] -match '^[0-9]+$') -and
				-not ($t | Select-Object -Skip 6 | Where-Object { $_ -notmatch '^[A-Za-z0-9_]+=\S+$' })) { return '' }
			if ($n -eq 4 -and $t[1] -eq 'exit' -and $t[2] -match '^bot:[A-Za-z0-9_-]+$' -and $t[3] -match '^[0-9]+$') { return '' }
			if ($n -eq 4 -and $t[1] -match $SOURCE_RE -and ($t[2] -eq 'has' -or $t[2] -eq 'none')) { return '' }
			if ($n -eq 6 -and $t[1] -match $SOURCE_RE -and $t[2] -eq 'count' -and $t[4] -match '^(==|!=|<|<=|>|>=)$' -and $t[5] -match '^[0-9]+$') { return '' }
			return 'expect wants reply <regex>, log <source> <regex>, rules <ref> <table>, samples all|some|last <field> <op> <value>, engine <ref> <field> <op> <value> [seconds], smooth <ref> <max jitter> [seconds], passes <ref> <field> <v1,v2,...> [seconds] [<field>=<value>...], exit bot:<name> <code>, or <source> has|none <regex>, or <source> count <regex> <op> <n>'
		}
		default { return "unknown directive '$($t[0])'" }
	}
	foreach ($w in $t) {
		try { if ($w -match '[\[\(]') { [void][regex]::new($w) } } catch { return "bad regex $w" }
	}
	return ''
}

$lines = New-Object System.Collections.ArrayList
$title = ''; $serverArgs = @(); $bad = 0; $steps = 0; $ln = 0; $fromMenu = $false
foreach ($raw in [IO.File]::ReadAllLines((Resolve-Path $path))) {
	$ln++
	if ($raw -match '^\s*(#|$)') { continue }
	$body, $label = Split-Label $raw
	$t = Split-Words $body
	if ($null -eq $t) { Write-Host "$path`:$ln`: a quote is not closed"; $bad++; continue }
	$why = Test-Line $t
	if ($why) { Write-Host "$path`:$ln`: $why"; $bad++; continue }
	if ($t[0] -in 'title', 'server', 'menu') {
		if ($steps -gt 0) { Write-Host "$path`:$ln`: $($t[0]) belongs before the first step"; $bad++; continue }
		if ($t[0] -eq 'menu') { $fromMenu = $true } elseif ($t[0] -eq 'title') { $title = ($t[1..($t.Count - 1)] -join ' ') } else { $serverArgs += $t[1..($t.Count - 1)] }
		continue
	}
	if ($t[0] -eq 'step') { $steps++ } elseif ($steps -eq 0) { Write-Host "$path`:$ln`: '$($t[0])' before any step"; $bad++; continue }
	# The shared format's words (docs/FASTLANE.md) on the ones run below: dev is dc, wait until is waitfor, expect log is has.
	if ($t[0] -eq 'dev') { $t[0] = 'dc' }
	if ($t[0] -eq 'wait' -and $t[1] -eq 'until') { $t = @('waitfor') + $t[2..4] }
	if ($t[0] -eq 'expect' -and $t[1] -eq 'log') { $t = @('expect', $t[2], 'has', $t[3]) }
	[void]$lines.Add([pscustomobject]@{ Words = $t; Label = $label; At = "$(Split-Path $path -Leaf):$ln" })
}
if ($steps -eq 0) { Write-Host "$path`: no steps"; $bad++ }
if ($bad) { Write-Host "fastlane: the scenario does not read ($bad above)"; exit 2 }
# A check that could pass on nothing is refused before anything starts.
. (Join-Path $laneDir 'proof.ps1')
$ours = (Split-Path (Resolve-Path $path) -Parent) -eq $laneDir
$unproven = Get-ProofFaults $lines $(if ($ours) { $root } else { '' }) @('PORT', 'HASH', 'X', 'Y', 'Z', 'CELL', 'WS', 'LANES') $fromMenu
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
if ($Port -eq 7780) { Write-Host 'fastlane: port 7780 is for real sessions; pick another'; exit 2 }
if ($Port -eq 0) {
	$probe = New-Object Net.Sockets.UdpClient (New-Object Net.IPEndPoint ([Net.IPAddress]::Loopback, 0))
	$Port = $probe.Client.LocalEndPoint.Port
	$probe.Close()
}
$logDir = Join-Path ([IO.Path]::GetTempPath()) ("skyrimcoop-fastlane-{0}-{1}" -f $Port, (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $logDir | Out-Null

# A process with no window, its output going to a log file as it comes, in a job that kills it when this PowerShell ends
# (even killed before the finally below runs). As tools/botsoak.ps1's.
if (-not ('FastLaneChild' -as [type])) {
	Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;

public class FastLaneChild
{
	public Process Process;
	StreamWriter writer;
	readonly object gate = new object();

	[StructLayout(LayoutKind.Sequential)]
	struct BasicLimits
	{
		public long PerProcessUserTimeLimit;
		public long PerJobUserTimeLimit;
		public uint LimitFlags;
		public UIntPtr MinimumWorkingSetSize;
		public UIntPtr MaximumWorkingSetSize;
		public uint ActiveProcessLimit;
		public UIntPtr Affinity;
		public uint PriorityClass;
		public uint SchedulingClass;
	}

	[StructLayout(LayoutKind.Sequential)]
	struct ExtendedLimits
	{
		public BasicLimits Basic;
		public ulong ReadOperationCount, WriteOperationCount, OtherOperationCount, ReadTransferCount, WriteTransferCount, OtherTransferCount;
		public UIntPtr ProcessMemoryLimit;
		public UIntPtr JobMemoryLimit;
		public UIntPtr PeakProcessMemoryUsed;
		public UIntPtr PeakJobMemoryUsed;
	}

	[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateJobObject(IntPtr attributes, string name);
	[DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int infoClass, ref ExtendedLimits info, uint length);
	[DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

	static readonly IntPtr job = CreateKillOnCloseJob();

	static IntPtr CreateKillOnCloseJob()
	{
		var handle = CreateJobObject(IntPtr.Zero, null);
		if (handle == IntPtr.Zero) return handle;
		var limits = new ExtendedLimits();
		limits.Basic.LimitFlags = 0x2000;  // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
		SetInformationJobObject(handle, 9, ref limits, (uint)Marshal.SizeOf(typeof(ExtendedLimits)));
		return handle;
	}

	public static FastLaneChild Start(string exe, string arguments, string log)
	{
		var run = new FastLaneChild();
		run.writer = new StreamWriter(new FileStream(log, FileMode.Append, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete));
		run.writer.AutoFlush = true;
		var info = new ProcessStartInfo(exe, arguments);
		info.UseShellExecute = false;
		info.CreateNoWindow = true;
		info.RedirectStandardOutput = true;
		info.RedirectStandardError = true;
		run.Process = new Process();
		run.Process.StartInfo = info;
		run.Process.OutputDataReceived += (s, e) => run.Write(e.Data, "");
		run.Process.ErrorDataReceived += (s, e) => run.Write(e.Data, "stderr: ");
		run.Process.Start();
		if (job != IntPtr.Zero) AssignProcessToJobObject(job, run.Process.Handle);
		run.Process.BeginOutputReadLine();
		run.Process.BeginErrorReadLine();
		return run;
	}

	void Write(string line, string prefix)
	{
		if (line == null) return;
		lock (gate) { if (writer != null) writer.WriteLine(prefix + line); }
	}

	public void Close()
	{
		if (!Process.HasExited) { try { Process.Kill(); } catch (InvalidOperationException) { } }
		Process.WaitForExit();
		lock (gate) { if (writer != null) { writer.Dispose(); writer = null; } }
	}
}
'@
}

# From a byte offset when given (a log's length taken earlier), so the text before it is skipped by bytes, not by
# characters: a cut by characters went past the lines written while the game joined whenever the log held any
# non-ASCII text before. A file shorter than the offset (started again) is read whole.
function Read-Text([string]$p, [long]$fromByte = 0) {
	try {
		$fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
		if ($fromByte -gt 0 -and $fromByte -le $fs.Length) { [void]$fs.Seek($fromByte, 'Begin') }
		$reader = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
		$text = $reader.ReadToEnd()
		$reader.Close()
		return $text
	} catch { return '' }
}

# ---- the game's dev channel -------------------------------------------------------------------------------------------------------------
# One connection for the run, as F4's. Skyrim's channel closes a connection quiet for 15 s (src/DevChannel.cpp), so a
# command on a closed one connects again once.
$devPort = if ($env:SKYRIMCOOP_DEV_PORT) { [int]$env:SKYRIMCOOP_DEV_PORT } else { 7791 }
$tokenPath = if ($env:SKYRIMCOOP_DEV_TOKEN) { $env:SKYRIMCOOP_DEV_TOKEN } else { Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition\SKSE\SkyrimCoop_dev.token' }
$dev = $null
function Open-Dev {
	if (-not (Test-Path $tokenPath)) { return "no dev channel token at $tokenPath (is the game running with bDevChannel = true in SkyrimCoop.ini?)" }
	$client = New-Object Net.Sockets.TcpClient
	try {
		$connect = $client.BeginConnect('127.0.0.1', $devPort, $null, $null)
		if (-not $connect.AsyncWaitHandle.WaitOne(2000) -or -not $client.Connected) { $client.Close(); return "nothing answers on the dev channel's port $devPort (is the game running?)" }
		$client.EndConnect($connect)
	} catch { $client.Close(); return "nothing answers on the dev channel's port $devPort (is the game running?)" }
	$stream = $client.GetStream()
	$stream.ReadTimeout = 20000
	$writer = New-Object IO.StreamWriter($stream)
	$writer.NewLine = "`n"
	$writer.AutoFlush = $true
	$reader = New-Object IO.StreamReader($stream)
	try {
		$writer.WriteLine("auth $((Get-Content $tokenPath -Raw).Trim())")
		$answer = $reader.ReadLine()
	} catch { $answer = $null }
	if ($answer -ne 'ok') { $client.Close(); return 'the dev channel refused the token (an old token file from another run?)' }
	$script:dev = [pscustomobject]@{ Client = $client; Writer = $writer; Reader = $reader }
	$script:devUsed = [Diagnostics.Stopwatch]::StartNew()
	return ''
}
# The channel hangs up on a client that says nothing for 15 s (src/DevChannel.cpp), as in a long wait on the server or a bot:
# a connection idle for 10 s is opened again before the command. Never after it: the game may have run a command it did not
# answer, and a second one of it (a press, a cast) is a scene the lane did not ask for. The next command gets a new one.
function Dev([string]$command) {
	$reply = Ask-Dev $command
	if ($command -match '^describe\s') { return Test-SameThing $command $reply }
	return $reply
}
# An id made as the game ran (FF......) is given out again after a load, to a base form as well as to another actor. Which
# thing each one was is kept from the first answer about it (what=base or not, and its handle); an answer about another
# thing is an error, so no check judges it. Asked for by another name (standin, name:) it is learned anew.
$script:known = @{}
function Test-SameThing([string]$command, [string]$reply) {
	$id = Field $reply 'id'
	if ($id -notmatch '^FF[0-9A-Fa-f]{6}$') { return $reply }
	$id = $id.ToUpperInvariant()
	$now = @{ Base = (Field $reply 'what') -eq 'base'; Handle = Field $reply 'handle' }
	$was = $script:known[$id]
	if (-not $was -or $command -notmatch '^describe\s+(0x)?[0-9A-Fa-f]{1,8}\s*$') { $script:known[$id] = $now; return $reply }
	$handles = @($was.Handle, $now.Handle) | Where-Object { $_ -and $_ -ne 'none' }
	if ($was.Base -ne $now.Base -or (@($handles).Count -eq 2 -and $was.Handle -ne $now.Handle)) {
		return "error: $id is another thing now ($(if ($now.Base) { 'a base form' } else { 'another reference' })): the one this lane named is gone and its id was given out again (a load in the lane?)"
	}
	return $reply
}
function Ask-Dev([string]$command) {
	if (-not $script:dev) { return 'error: no game' }
	if (-not $script:devUsed -or $script:devUsed.Elapsed.TotalSeconds -ge 10) {
		$script:dev.Client.Close(); $script:devUsed = $null
		$reopen = Open-Dev
		if ($reopen) { return "error: the dev channel, opening it again: $reopen" }
	}
	try {
		$script:dev.Writer.WriteLine($command)
		$reply = $script:dev.Reader.ReadLine()
		if ($null -ne $reply) { $script:devUsed.Restart(); return $reply }
		$why = 'error: the dev channel closed'
	} catch { $why = "error: the dev channel did not answer ($($_.Exception.Message))" }
	$script:devUsed = $null
	return $why
}
function Field([string]$text, [string]$name) {
	if ($text -match "(^|\s)$([regex]::Escape($name))=([^\s]+)") { return $Matches[2] }
	return ''
}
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

# ---- results ----------------------------------------------------------------------------------------------------------------------------
$counts = @{ PASS = 0; FAIL = 0; SKIP = 0 }
$fails = New-Object System.Collections.ArrayList
$step = ''
function Say([string]$verdict, [string]$what, [string]$why) {
	$counts[$verdict]++
	$color = @{ PASS = 'Green'; FAIL = 'Red'; SKIP = 'Yellow' }[$verdict]
	Write-Host ("  {0,-4}  {1}{2}" -f $verdict, $what, $(if ($why) { ": $why" } else { '' })) -ForegroundColor $color
	if ($verdict -eq 'FAIL') { [void]$fails.Add("$step`: $what`: $why") }
}
function Short-Line([string]$s) { $s = $s.Trim(); if ($s.Length -gt 110) { return $s.Substring(0, 107) + '...' }; return $s }
function Name-Of($line, [string]$fallback) { if ($line.Label) { return $line.Label }; if ($fallback.Length -gt 90) { return $fallback.Substring(0, 87) + '...' }; return $fallback }

# ---- start ------------------------------------------------------------------------------------------------------------------------------
$server = $null
$bots = @{}
$gameUp = $false
$gameLog = ''
$gameLogFrom = 0
$joined = $false
$vars = @{ PORT = "$Port"; LANES = $PSScriptRoot }  # LANES: a bot's --script beside its lane
$failedToRun = $false
$sceneLost = ''
$samplings = 0  # expect rules' files
try {
	$serverLog = Join-Path $logDir 'server.log'
	$arguments = (@('--port', "$Port", '--max-players', '8', '--loopback-only') + $serverArgs) -join ' '
	$server = [FastLaneChild]::Start($serverExe, $arguments, $serverLog)
	$deadline = (Get-Date).AddSeconds(15)
	while ((Get-Date) -lt $deadline -and -not $server.Process.HasExited -and (Read-Text $serverLog) -notmatch 'listening on UDP port') { Start-Sleep -Milliseconds 100 }
	if ((Read-Text $serverLog) -notmatch 'listening on UDP port') { Write-Host "fastlane: the server did not start (see $serverLog)"; $failedToRun = $true; exit 2 }
	Write-Host "lane $(Split-Path $path -Leaf): $title"
	Write-Host "  server on 127.0.0.1:$Port, logs in $logDir"

	# The game, if it is up: in the world, then joined to our server.
	$why = 'not looked for (-NoGame)'
	if (-not $NoGame) { $why = Open-Dev }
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
		$asked = Dev "session join 127.0.0.1:$Port"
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
			# the content hash the game said hello with (src/net/Session.cpp: "Session: said hello (N plugins, load order X)"):
			# the server takes the first player's load order, so the bot's hello must carry the same
			[void](Dev 'log flush')
			$said = [regex]::Matches((Read-Text $gameLog $gameLogFrom), 'said hello \([0-9]+ plugins, load order ([0-9A-Fa-f]{8})\)')
			$vars['HASH'] = if ($said.Count) { $said[$said.Count - 1].Groups[1].Value } else { '0' }
			# where the player stands (`where`: cell=<hex> world=<hex> pos=(x,y,z)): outside, its worldspace; inside, its cell
			$where = Dev 'where'
			if ($where -match 'pos=\(([-0-9.]+),([-0-9.]+),([-0-9.]+)\)') { $vars['X'] = $Matches[1]; $vars['Y'] = $Matches[2]; $vars['Z'] = $Matches[3] }
			$world = Field $where 'world'
			$outside = $world -and $world -notmatch '^0+$'
			$vars['CELL'] = if ($outside) { '0' } else { Field $where 'cell' }
			$vars['WS'] = if ($outside) { $world } else { '0' }
			Write-Host "  the game joined: content hash $($vars['HASH']), at $($vars['X']) $($vars['Y']) $($vars['Z']) (cell $($vars['CELL']), worldspace $($vars['WS']))"
			if (-not $said.Count) { Write-Host "  (no hello line in the game's log: the bot says hash 0, which the server takes only while no one else is in)" -ForegroundColor Yellow }
		}
	}
	if (-not $gameUp) {
		Write-Host "  no game: $why. Every line that needs it is SKIP." -ForegroundColor Yellow
		# Riverwood's bridge (RiverwoodBridge's marker, tools/rig/steps/swim.sh), in Tamriel; any hash: the bot is first in
		$vars['HASH'] = '0'; $vars['X'] = '22583'; $vars['Y'] = '-37847'; $vars['Z'] = '-200'; $vars['CELL'] = '0'; $vars['WS'] = '0000003C'
	}

	# Each source's text since the lane began, as lines.
	function Lines-Of([string]$src) {
		if ($src -eq 'server') { $text = Read-Text $serverLog }
		elseif ($src -eq 'game') {
			if (-not $gameUp) { return $null }
			[void](Dev 'log flush')
			$text = Read-Text $gameLog $gameLogFrom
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
	$sceneRead = 0; $loadsAsked = 0; $loadsSeen = 0; $killAsked = $false
	function Scene-Lost {
		$ls = Lines-Of 'game'
		if (-not $ls) { return '' }
		$new = @($ls | Select-Object -Skip $script:sceneRead)
		$script:sceneRead = [Math]::Max(0, $ls.Count - 1)  # the last may be half a line: read again
		foreach ($l in $new) {
			if ($l -match 'Downed: no help came: our player dies' -and -not $script:killAsked) { return "our player died: $(Short-Line $l)" }
			if ($l -match 'Load: about to load' -and ++$script:loadsSeen -gt $script:loadsAsked) { return "the game loads a save the lane did not ask for: $(Short-Line $l)" }
		}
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
		if ($t[0] -eq 'step') {
			$step = $t[1]; $stopped = ''; $recorded = @(); $shown = @{}
			Write-Host "step $step"
			foreach ($src in @('server', 'game') + @($bots.Keys | ForEach-Object { "bot:$_" })) {
				$ls = Lines-Of $src
				$windowFrom[$src] = if ($ls -and -not $firstStep) { [Math]::Max(0, $ls.Count - 1) } else { 0 }
				$cursor[$src] = $windowFrom[$src]
			}
			$firstStep = $false
			continue
		}
		if ($stopped) { continue }
		# $NAME: its value. One with none (its set was skipped or failed) skips the line.
		$missing = ''
		for ($i = 0; $i -lt $t.Count; $i++) {
			$t[$i] = [regex]::Replace($t[$i], '\$\{?([A-Z][A-Z0-9_]*)\}?', { param($m) $n = $m.Groups[1].Value; if ($vars.ContainsKey($n)) { $vars[$n] } else { $script:missing = $n; $m.Value } })
		}
		$text = $t -join ' '
		if ($missing) { Say $(if ($gameUp) { 'FAIL' } else { 'SKIP' }) (Name-Of $line $text) "`$$missing has no value"; continue }
		$proof = Get-LineProof ([string[]]$line.Words); $passes = $counts.PASS; $failures = $counts.FAIL
		$needsGame = $t[0] -in 'need', 'dc', 'set', 'aim', 'press' -or ($t[0] -in 'waitfor', 'expect', 'log' -and $t[1] -eq 'game') -or ($t[0] -eq 'expect' -and $t[1] -eq 'reply' -and $null -eq $lastReply) -or ($t[0] -eq 'expect' -and $t[1] -in 'engine', 'smooth', 'passes')
		if ($t[0] -eq 'expect' -and $t[1] -in 'rules', 'samples') { $needsGame = $true }
		if ($needsGame -and -not $gameUp) {
			if ($t[0] -eq 'need') { Say 'SKIP' "step $step" 'no game: the rest of the step needs one'; $stopped = 'no game'; continue }
			if ($t[0] -eq 'dc') { $lastReply = $null }
			Say 'SKIP' (Name-Of $line $text) 'no game'
			continue
		}
		# "It is over" or "it never was" stands on what was seen: a field wanted to be something above that never was, or a
		# source nothing in this step has shown at work, leaves nothing to judge.
		$unseen = @($proof.Nothing | Where-Object { $wanted.ContainsKey($_) -and -not $fieldSeen.ContainsKey($_) })
		if ($proof.Absent -and -not $shown.ContainsKey($proof.Absent)) { $unseen += $proof.Absent }
		foreach ($k in $proof.Fields) { $wanted[$k] = $true }
		if ($unseen.Count) { Say 'FAIL' (Name-Of $line $text) "nothing to judge: $(($unseen -replace '\|', ' ') -join ', ') was never seen to be there before it"; continue }
		switch ($t[0]) {
			'need' {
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
				if ($text -match '^dc console (player|0*14)\.kill\b') { $killAsked = $true; $loadsAsked++ }
				$lastReply = Dev ($t[1..($t.Count - 1)] -join ' ')
				Write-Host "        game> $($t[1..($t.Count - 1)] -join ' '): $(if ($lastReply.Length -gt 160) { $lastReply.Substring(0, 160) } else { $lastReply })"
				# set-up the game refused is a scene that is not there; a lane that wants the error reads it with expect reply
				$next = $lines[$lines.IndexOf($line) + 1]
				if ($lastReply -match '^error\b' -and -not ($next -and $next.Words[0] -eq 'expect' -and $next.Words[1] -eq 'reply')) { Say 'FAIL' (Name-Of $line $text) $lastReply; $stopped = 'the game refused a command' }
			}
			'set' {
				$got = Dev $t[2]; $lastReply = $got
				if ($got -match $t[3] -and $Matches[1]) { $vars[$t[1]] = $Matches[1]; Write-Host "        $($t[1]) = $($Matches[1])" }
				else { Say 'FAIL' (Name-Of $line "set $($t[1])") "'$($t[2])' said '$got'"; $stopped = 'a value could not be read' }
			}
			'log' {
				$ls = Lines-Of $t[2]
				$found = @($ls | Select-Object -Skip $windowFrom[$t[2]] | Where-Object { $_ -match $t[3] }) | Select-Object -Last 1
				if ($found -and $found -match $t[3]) { $vars[$t[1]] = $Matches[1]; Write-Host "        $($t[1]) = $($Matches[1]) ($($t[2]))" }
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
			'stop' {
				$b = $bots[$t[1].Substring(4)]
				if ($b) { $b.Run.Close(); Write-Host "        $($t[1]) stopped (exit $($b.Run.Process.ExitCode))" } else { Say 'FAIL' (Name-Of $line $text) 'no such bot' }
			}
			'wait' { Start-Sleep -Milliseconds ([int]([double]$t[1] * 1000)) }
			'waitfor' {
				$src = $t[1]; $deadline = (Get-Date).AddSeconds([int]$t[3]); $hit = $null
				do {
					$ls = Lines-Of $src
					for ($i = [Math]::Max($cursor[$src], $windowFrom[$src]); $ls -and $i -lt $ls.Count; $i++) { if ($ls[$i] -match $t[2]) { $hit = $i; break } }
					if ($null -eq $hit) { Start-Sleep -Milliseconds 500 }
				} while ($null -eq $hit -and (Get-Date) -lt $deadline)
				if ($null -ne $hit) { $cursor[$src] = $hit + 1; Say 'PASS' (Name-Of $line "waitfor $src /$($t[2])/") (Short-Line $ls[$hit]) }
				else { Say 'FAIL' (Name-Of $line "waitfor $src /$($t[2])/") "no such line in $($t[3]) s"; $stopped = 'what it waited for never came' }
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
					$got = Dev "lookat $ref aim"
					if ($got -like 'error*') { break }
					Start-Sleep -Seconds 1
					$got = Dev "pickinfo $ref"; $lastReply = $got
					if ((Field $got 'target') -eq $ref) { break }
				}
				[void](Dev 'lookat stop')
				if ((Field $got 'target') -eq $ref) { Say 'PASS' (Name-Of $line "aim $($t[1])") "try $n`: the crosshair is on $ref" }
				else { Say 'FAIL' (Name-Of $line "aim $($t[1])") "$got (the scenario's aim, not the mod)"; $stopped = 'the crosshair never came onto its reference' }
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
				if ($t[1] -eq 'reply') {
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
						$have = Field $got $field
						$ok = $got -notlike 'error*' -and (Test-Value $have $op $want)
						$left = ($deadline - (Get-Date)).TotalMilliseconds
						if (-not $ok -and $left -gt 0) { Start-Sleep -Milliseconds ([Math]::Min(500, [Math]::Ceiling($left))) }
					} while (-not $ok -and $left -gt 0)
					if ($ok) { Say 'PASS' $what "$field=$have" }
					elseif ($got -like 'error*') { Say 'FAIL' $what $got }
					else { Say 'FAIL' $what "$field=$(if ($have) { $have } else { '(none)' }) in: $(if ($got.Length -gt 200) { $got.Substring(0, 200) } else { $got })" }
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
						$dead = if ($src -eq 'game') { $f = Dev 'log flush'; if ($f -ne 'flushed') { "the game does not answer ($f)" } } elseif ($src -eq 'server' -and $server.Process.HasExited) { "the server ended (exit $($server.Process.ExitCode))" }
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
		if ($gameUp) {
			$sceneLost = Scene-Lost
			if ($sceneLost) { $sceneLost = "step $step`: $sceneLost"; Write-Host "  the scene is gone, nothing more is run: $sceneLost" -ForegroundColor Red; break }
		}
	}
	# Both programs must have lived to the end: one that crashed on the last line fails the lane.
	$step = 'end'
	if ($gameUp) { $f = Dev 'session status'; if (-not (Field $f 'role')) { Say 'FAIL' 'the game still answers' $f } }
	if ($server.Process.HasExited) { Say 'FAIL' 'the server still runs' "it ended (exit $($server.Process.ExitCode))" }
} finally {
	foreach ($b in $bots.Values) { $b.Run.Close() }
	if ($joined) { [void](Dev 'session leave') }
	if ($script:dev) { $script:dev.Client.Close() }
	if ($server) { $server.Close() }
	if (-not $failedToRun) {
		$verdict = if ($sceneLost) { 'STOPPED' } elseif ($counts.FAIL) { 'FAIL' } elseif (-not $counts.PASS) { 'NOTHING CHECKED' } elseif ($counts.SKIP) { 'PARTIAL' } else { 'PASS' }
		$skipped = if ($counts.SKIP) { ", $($counts.SKIP) SKIP$(if (-not $gameUp) { ' (no game: run it again with the game up for those)' })" } else { '' }
		Write-Host ''
		foreach ($f in $fails) { Write-Host "  failed: $f" -ForegroundColor Red }
		if ($sceneLost) { Write-Host "  stopped: $sceneLost" -ForegroundColor Red }
		Write-Host "FASTLANE: $verdict $($counts.PASS) PASS, $($counts.FAIL) FAIL$skipped" -ForegroundColor $(if ($counts.FAIL -or $sceneLost) { 'Red' } else { 'Green' })
		if ($counts.FAIL -or $sceneLost -or $KeepLogs) { Write-Host "  logs: $logDir" } else { Remove-Item -Recurse -Force $logDir -ErrorAction SilentlyContinue }
	}
}
if ($sceneLost) { exit 4 }
if ($counts.FAIL) { exit 1 }
if (-not $counts.PASS) { exit 2 }
if ($counts.SKIP -and -not $NoGame) { exit 3 }
exit 0
