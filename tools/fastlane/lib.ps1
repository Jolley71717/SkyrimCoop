# What fastlane.ps1 and soak.ps1 share (dot-sourced by each): a child process whose output goes to a log file and which ends
# with this PowerShell, reading a log while it is written, and the game's dev channel.

# The line between the game and the lane's server, for a lane that cuts it (`line down`, `line up`): the game joins at this
# one's port, and what it and the server send goes through here, or nowhere while it is down. Neither side is told, as when a
# cable is pulled. Each address that sends gets a socket of its own to the server, so a new connection is a new one there.
if (-not ('FastLaneLine' -as [type])) {
	Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;

public class FastLaneLine
{
	readonly Socket front;
	readonly IPEndPoint server;
	readonly Dictionary<string, Socket> ways = new Dictionary<string, Socket>();
	volatile bool down, closed;
	int passed, lost;
	public int Port { get { return ((IPEndPoint)front.LocalEndPoint).Port; } }
	public bool Down { get { return down; } set { down = value; } }
	public int Passed { get { return passed; } }
	public int Lost { get { return lost; } }

	public FastLaneLine(int serverPort)
	{
		server = new IPEndPoint(IPAddress.Loopback, serverPort);
		front = Make();
		Run(() => Pump(front, null));
	}

	static Socket Make()
	{
		var s = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
		s.IOControl(-1744830452, new byte[] { 0, 0, 0, 0 }, null);  // SIO_UDP_CONNRESET off: a closed port at the other end is silence
		s.Bind(new IPEndPoint(IPAddress.Loopback, 0));
		return s;
	}

	static void Run(ThreadStart what) { var t = new Thread(what); t.IsBackground = true; t.Start(); }

	// back: the game's address the server's answers on this socket go to; null for the game's side
	void Pump(Socket from, EndPoint back)
	{
		var data = new byte[65536];
		while (!closed) {
			try {
				EndPoint who = new IPEndPoint(IPAddress.Any, 0);
				var n = from.ReceiveFrom(data, ref who);
				if (down) { Interlocked.Increment(ref lost); continue; }
				Interlocked.Increment(ref passed);
				if (back != null) { front.SendTo(data, n, SocketFlags.None, back); continue; }
				Socket way;
				if (!ways.TryGetValue(who.ToString(), out way)) {
					way = Make();
					ways[who.ToString()] = way;
					var game = who;
					var mine = way;
					Run(() => Pump(mine, game));
				}
				way.SendTo(data, n, SocketFlags.None, server);
			} catch (ObjectDisposedException) { return; } catch (SocketException) { if (closed) { return; } }
		}
	}

	public void Close() { closed = true; front.Close(); foreach (var w in new List<Socket>(ways.Values)) { w.Close(); } }
}
'@
}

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
		info.RedirectStandardInput = true;
		// Its standard input is written in the console's encoding. A UTF-8 console's begins with a byte order mark, which the bot
		// takes for part of the first line it is told: the same encoding without one.
		if (Console.InputEncoding.GetPreamble().Length > 0) { Console.InputEncoding = new System.Text.UTF8Encoding(false); }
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

	// A line on its standard input (the bot's --live 1). False when it is no longer there to read it.
	public bool Say(string line)
	{
		try { Process.StandardInput.WriteLine(line); Process.StandardInput.Flush(); return true; }
		catch (IOException) { return false; }
		catch (InvalidOperationException) { return false; }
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

# Why the running game's own archives can't be trusted, or '': one cut off by a broken download is opened all the same, and the
# game crashes on what it reads past its end, far from any fault of ours (tools/archives.ps1).
function Get-ArchiveFault {
	$data = $env:SKYRIMCOOP_DATA
	if (-not $data) {
		$exe = Get-Process SkyrimSE -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Path
		if (-not $exe) { return 'archives not looked at: no SkyrimSE runs, so its folder is not known' }
		$data = Join-Path (Split-Path $exe) 'Data'
	}
	$said = (& (Get-Process -Id $PID).Path -NoProfile -ExecutionPolicy Bypass -File (Join-Path (Split-Path $PSScriptRoot) 'archives.ps1') $data) -join ' '
	if ($LASTEXITCODE -eq 0 -and $said -match '^archives: [1-9][0-9]* whole$') { Write-Host "  $said"; return '' }
	if ($said) { return $said }
	return 'archives not looked at: no answer from archives.ps1'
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
		$token = (Get-Content $tokenPath -Raw).Trim()
		$writer.WriteLine("auth $token")
		$answer = $reader.ReadLine()
	} catch { $answer = $null }
	if ($answer -ne 'ok') { $client.Close(); return 'the dev channel refused the token (an old token file from another run?)' }
	$script:dev = [pscustomobject]@{ Client = $client; Writer = $writer; Reader = $reader; Token = $token }
	$script:devUsed = [Diagnostics.Stopwatch]::StartNew()
	return ''
}
# The channel hangs up on a client that says nothing for 15 s (src/DevChannel.cpp), as in a long wait on the server or a bot:
# a connection idle for 10 s is opened again before the command. Never after it: the game may have run a command it did not
# answer, and a second one of it (a press, a cast) is a scene the lane did not ask for. The next command gets a new one.
function Dev([string]$command) {
	if ($command -match '^\s*(console\s+)?set\s+timescale\s+to\b') { Save-TimeScale }
	$reply = Ask-Dev $command
	if ($command -match '^\s*pings\s+(un)?mark\b') { Watch-Marker $command $reply }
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
# For an id a thing just made here has: what had it before is gone (a freed stand-in's id is the next one given out).
function Forget-Thing([string]$id) { [void]$script:known.Remove($id.ToUpperInvariant()) }
# A line of a log names an id: another line than the one that named it before tells of another thing (a copy placed under a
# freed one's id). The same line read again names the same thing, and what is known of it stays.
$script:namedBy = @{}
function Set-ThingFromLog([string]$id, [string]$line) {
	$id = $id.ToUpperInvariant()
	if ($script:namedBy[$id] -cne $line) { Forget-Thing $id }
	$script:namedBy[$id] = $line
}
function Ask-Dev([string]$command) {
	if (-not $script:dev) { return 'error: no game' }
	if (-not $script:devUsed -or $script:devUsed.Elapsed.TotalSeconds -ge 10) {
		$script:dev.Client.Close(); $script:devUsed = $null
		$reopen = Open-Dev
		if ($reopen) { return "error: the dev channel, opening it again: $reopen" }
		if ($script:guarded -and $script:guarded.Token -ne $script:dev.Token) {  # each start writes a token of its own: another game than the one asked
			$script:guardLost = Get-GuardFault $script:guarded.Untouched
			if ($script:guardLost) { $script:guardLost = "the game was started again: $script:guardLost"; $script:dev.Client.Close(); $script:devUsed = $null }
		}
		if ($script:guardLost) { return "error: $script:guardLost" }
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

# ---- what no test may do to the user ----------------------------------------------------------------------------------------------------
# Two things a test must never do, asked of the game itself before anything else is done with it, a lane's way there included:
#   - open a session to the user's friends on Steam: this game's log says that Steam is left alone (src/main.cpp), and of no
#     hosting but on this PC or over plain UDP (src/net/Session.cpp);
#   - give the user an achievement, which stays with their account: `keeps awards off` answers that the game's one way to
#     Steam's achievements is shut now (exit=1). It holds until that game ends. A build with no such command is taken only by a
#     lane that says of itself that it touches nothing that gives one (`awards none -- why`).
$script:guarded = $null  # the game that was asked: its token, and whether the lane says it touches nothing
$script:guardLost = ''
$STEAM_ON = 'Session: hosting \((?!direct UDP,|this PC alone,)[^\r\n]*|Steam: ready[^\r\n(]*'
function Get-AwardsFault([bool]$untouched) {
	$deadline = (Get-Date).AddSeconds(30)
	do { $said = Dev 'keeps awards off'; if ($said -notmatch '^error: timed out') { break }; Start-Sleep -Milliseconds 500 } while ((Get-Date) -lt $deadline)
	if ($said -match '^awards=off asked=1 exit=1\b') { return '' }
	if ($said -match '^error: unknown command .?keeps') {
		if ($untouched) { return '' }
		return "this build cannot keep achievements from the user ($said), and the lane does not say that it touches nothing that gives one (awards none -- why)"
	}
	return "achievements are not kept from the user: keeps awards off said '$said', not 'awards=off asked=1 exit=1'"
}
function Get-SteamFault([int]$seconds) {
	$log = Dev 'log path'
	if ($log -like 'error*') { return "the game's log cannot be found ($log): whether it is open to the user's Steam friends is not known" }
	$deadline = (Get-Date).AddSeconds($seconds)
	while ($true) {
		[void](Dev 'log flush')
		$text = Read-Text $log  # this start's alone: the last one's is moved aside as the game starts (src/Log.cpp)
		$on = [regex]::Match($text, $STEAM_ON)
		if ($on.Success) { return "this game is on Steam, where the user's friends could see or enter what a lane hosts: its log says '$($on.Value)'" }
		if ($text.Contains('Steam: left alone (bSteam = false)')) { return '' }
		if ((Get-Date) -ge $deadline) { return "the game's log does not say 'Steam: left alone (bSteam = false)': the user's friends could see or enter what a lane hosts" }
		Start-Sleep -Milliseconds 500
	}
}
# Why nothing may be done with this game, or ''. At the first contact, and again when another game answers.
function Get-GuardFault([bool]$untouched) {
	$script:guarded = $null
	$why = Get-SteamFault 15
	if (-not $why) { $why = Get-AwardsFault $untouched }
	if (-not $why) { $script:guarded = @{ Token = $script:dev.Token; Untouched = $untouched } }
	return $why
}

# What the memory guard says. It counts a finding a moment before it has judged whose it is, so anything but found=0 is asked
# for once more.
function Read-MemoryGuard {
	$says = "$(Dev 'memguard' | Select-Object -Last 1)"
	if ($says -match ' found=0 ' -or $says -like 'error: unknown command*') { return $says }
	Start-Sleep -Milliseconds 500
	return "$(Dev 'memguard' | Select-Object -Last 1)"
}

# The memory guard of a test run (src/game/MemoryGuard.h; docs/DESIGN.md, "The memory guard"): why a run is not to be judged,
# or ''. The game's ini wanted it and it is not in, or it has seen none of the game's memory: then no fault found says nothing.
# One that is off by the ini, and a build from before it, wanted none; $script:guardSays is what the run's log says of it, and
# $script:guardReply the game's own words.
function Get-MemoryGuardFault {
	$says = Read-MemoryGuard; $script:guardReply = $says
	if ($says -like 'error: unknown command*') { $script:guardSays = 'this build has no memory guard'; return '' }
	$script:guardSays = "the memory guard: $says"
	if ($says -match '(^| )wanted=off ') { return '' }
	if ($says -match '(^| )in=1 seen=1 ') { return '' }
	return "the memory guard was wanted (sMemoryGuard) and is not at work: $says"
}

# ---- a scene of the lane's own ----------------------------------------------------------------------------------------------------------
# The game rolls travellers, thieves and dragons onto the player's road: a trigger box there (its script WETriggerScript)
# sends a story event as the player steps in, and the story manager starts one of the encounter quests (WERJ02's thief asks
# for gold, his talk open over the lane, then fights). The lanes' usual ground, cell Tamriel -4,-6, lies inside such a box
# (000DD9C4): every arrival there rolls one. All those nodes want the game's own global WEEnabled to be 1, and the couriers',
# pickpockets' and mourners' want WIEventsEnabled: at 0 nothing new starts. What runs already runs on, so they are off before
# the player gets there (Enter-Scene), and back as they were at the lane's end (Restore-Encounters): a save holds them. A lane's own save, made
# with them off, is deleted then (fastlane.ps1).
$script:switchesWere = $null
function Stop-Encounters {
	if (-not $script:switchesWere) {
		$was = Dev 'encounters'  # a build that can't say: the game's own values, 1 and 1
		$script:switchesWere = @($(if ($was -match '(^|\s)switch=(\d+)') { $Matches[2] } else { '1' }), $(if ($was -match '(^|\s)eventSwitch=(\d+)') { $Matches[2] } else { '1' }))
	}
	[void](Dev 'console set WEEnabled to 0'); [void](Dev 'console set WIEventsEnabled to 0')
	$now = Dev 'encounters'
	Write-Host "  the game's random encounters switched off (WEEnabled, WIEventsEnabled): $now"
	return $now
}
# Shuts what a lane left open: the game told to quit with a chest open crashed in its own shutdown (+1193E50, the menus' memory; read in the
# game's code, seen once). By the pad's B, as a player would; pressed only while such a menu is open, as B in the world opens another.
$script:shutsByB = '^(ContainerMenu|InventoryMenu|BarterMenu|MagicMenu|MapMenu|StatsMenu|Journal_Menu|TweenMenu|FavoritesMenu|GiftMenu|Crafting_Menu|Book_Menu|Lockpicking_Menu|Sleep/Wait_Menu|Dialogue_Menu|Training_Menu)$'
function Close-Menus {
	$had = ''
	for ($i = 0; $i -lt 12; $i++) {
		$open = @((Field (Dev 'where') 'menus') -split ',' | Where-Object { $_ -match $script:shutsByB }) -join ','
		if (-not $open) { break }; if (-not $had) { $had = $open }
		[void](Dev 'pad button b'); Start-Sleep -Milliseconds 700
	}
	if ($had) { Write-Host "  the lane left $had open: $(if ($open) { "STILL OPEN: $open" } else { 'shut' })" }
}
# Quits the game (qqq) and says what was wrong with its end, or ''. SKSE's own log is the judge: Windows gives a game that
# crashed as it ended the exit code 0 as often as not. SKSE writes of a crash only with its minidumps on, so with them off
# nothing is known and that is said. $status: `session status` before it. A game in a session must have ended it first (the
# log's "Session: ended, the game quits"), or its friends wait for the time-out. $script:gameGone: whether it has ended.
# $says: what the game's log must say from the quit on (a lane's `quitsays`), or ''.
function Get-QuitFault([string]$status, [string]$says = '') {
	$script:gameGone = $false
	$owner = if ($env:SKYRIMCOOP_LANE_GAME) { [int]$env:SKYRIMCOOP_LANE_GAME } else { (Get-NetTCPConnection -LocalPort $devPort -State Listen -ErrorAction SilentlyContinue | Select-Object -First 1).OwningProcess }
	$ours = Dev 'log path'
	$skse = Join-Path (Split-Path $ours -Parent) 'skse64.log'
	$process = if ($owner) { Get-Process -Id $owner -ErrorAction SilentlyContinue }
	if (-not $process) { return "no process on this PC holds the dev channel's port" }
	[void]$process.Handle  # keeps the exit code readable once it has ended
	if ((Read-Text $skse) -notmatch 'minidumps enabled') { return 'not quit: SKSE writes of a crash only with WriteMinidumps=1 under [Debug] in Data\SKSE\SKSE.ini, and this game was started without it' }
	$before = (Read-Text $ours).Length
	Close-Menus
	[void](Dev 'console qqq')
	if (-not $process.WaitForExit(60000)) { return 'it still runs 60 s after qqq' }
	$script:gameGone = $true
	Start-Sleep -Milliseconds 700
	$line = [regex]::Match((Read-Text $skse), '(?m)^.*has crashed[^\r\n]*').Value.Trim()
	if ($line) { return "SKSE: $line (exit code 0x$($process.ExitCode.ToString('X8')))" }
	if ($process.ExitCode) { return "exit code 0x$($process.ExitCode.ToString('X8'))" }
	if ((Field $status 'role') -ne 'none') {
		$said = [regex]::Match((Read-Text $ours), '(?m)Session: ended, the game quits(.*?)\s*$')
		if (-not $said.Success) { return 'its log does not say that it ended the session before the shutdown' }
		if ($said.Groups[1].Value) { return "its session ended,$($said.Groups[1].Value)" }
	}
	if ($says) {
		$log = Read-Text $ours
		if (-not $log.Substring([Math]::Min($before, $log.Length)).Contains($says)) { return "its log does not say at the quit: $says" }
	}
	return ''
}
function Restore-Encounters {
	if (-not $script:switchesWere) { return }
	$we, $wi = $script:switchesWere; $script:switchesWere = $null
	[void](Dev "console set WEEnabled to $we"); [void](Dev "console set WIEventsEnabled to $wi")
	Write-Host "  the game's random encounters as they were (WEEnabled $we, WIEventsEnabled $wi)"
}
# A map marker of our player's own that a lane put there (`pings mark`) goes into saves: it is taken off at the lane's end,
# however that came. Kept as put there until the game says it is gone; a command that was not answered may have run.
$script:markerPut = $false
function Watch-Marker([string]$command, [string]$reply) {
	if ($reply -match '^done marker=\(handle=0{8} ') { $script:markerPut = $false }
	elseif ($command -match '^\s*pings\s+mark\b' -and $reply -match '^(done|error: (timed out|the dev channel))') { $script:markerPut = $true }
}
function Remove-Marker {
	if (-not $script:markerPut) { return }
	$reply = Dev 'pings unmark'
	Write-Host "  the lane's own map marker taken off: $reply"
	if ($script:markerPut) { Write-Host '  THE LANE''S MAP MARKER MAY STILL BE ON THE MAP: take it off (pings unmark, or on the map itself) before anything is saved' -ForegroundColor Red }
}
# A lane that sets the game's timescale (a clock that hardly runs is one it can judge) has it put back at its end, however
# that came: a save holds it. What it was is asked of the game before the first change; not told, it is the game's own 20.
$script:scaleWas = ''
function Save-TimeScale {
	if ($script:scaleWas) { return }
	$was = Field (Ask-Dev 'clock') 'scale'
	$script:scaleWas = if ($was -match '^\d+(\.\d+)?$' -and [double]::Parse($was, [cultureinfo]::InvariantCulture) -gt 0) { $was } else { '20' }
}
function Restore-TimeScale {
	if (-not $script:scaleWas) { return }
	$reply = Dev "console set timescale to $script:scaleWas"
	if ($reply -match '^ran') { Write-Host "  the game's timescale as it was ($script:scaleWas)"; $script:scaleWas = '' }
	else { Write-Host "  THE GAME'S TIMESCALE MAY STILL BE THE LANE'S ($reply): set timescale to $script:scaleWas before anything is saved" -ForegroundColor Red }
}
# Why the scene is not the lane's own, by name, or '': an encounter that runs, the switch still on, a menu over the game. A
# load's own menus are given 10 s to go. A build from before the `encounters` command can only be asked for its menus.
function Get-SceneFault {
	$now = Stop-Encounters | Select-Object -Last 1
	if ($now -like 'error: unknown command*') { Write-Host '  NOT LOOKED FOR: this build has no `encounters` command, so an encounter that runs is not seen' -ForegroundColor Yellow }
	elseif ($now -notmatch '(^|\s)of=[1-9]') { return "the game does not say which encounters run ($now)" }
	else {
		$runs = Field $now 'running'
		$named = @($runs -split ',').Count; $of = [int](Field $now 'of')
		if ($runs -ne 'none' -and $of -gt 1 -and $named -ge $of) { return "this build's encounters command names $named of $of quests as running: it takes quests that never started for running ones" }
		if ($runs -ne 'none') { return "the game's random encounter $runs runs here" }
		if ((Field $now 'switch') -ne '0' -or (Field $now 'eventSwitch') -ne '0') { return "the game's random encounters could not be switched off ($now)" }
	}
	$deadline = (Get-Date).AddSeconds(10)
	do {
		$where = Dev 'where'
		$menus = Field $where 'menus'
		$over = @($menus -split ',' | Where-Object { $_ -and $_ -notin 'none', 'HUD_Menu' })
		if ($menus -and -not $over.Count) { return '' }
		Start-Sleep -Milliseconds 500
	} while ((Get-Date) -lt $deadline)
	if (-not $menus) { return "the game does not say which menus are open ($where)" }
	$with = Field (Dev 'encounters') 'talk'
	return "a menu is open: $($over -join ', ')$(if ($with -and $with -ne 'none') { ", with $with" })"
}
# Into the world, or to another place in it, with the encounters off before the player steps on any road: by Riverwood's inn,
# a cell with no such box. $go is the console's own words (cow Tamriel -4 -6). '' when there, else what went wrong.
function Enter-Scene([string]$go) {
	foreach ($to in 'coc RiverwoodSleepingGiantInn', $go) {
		$before = (Dev 'where') -replace '\sheading=.*$', ''
		$said = Dev "console $to"
		if ($said -like 'error*') { return "console $to`: $said" }
		$deadline = (Get-Date).AddSeconds(120); $there = $false
		do {
			Start-Sleep -Seconds 2
			$now = (Dev 'where') -replace '\sheading=.*$', ''
			$there = $now -match 'pos=\(' -and $(if ($to -eq $go) { $now -ne $before } else { $now -match 'world=0+\s' }) -and (Dev 'describe player') -match '\b3d=1\b'
		} while (-not $there -and (Get-Date) -lt $deadline)
		if (-not $there) { return "console $to`: not there in 120 s ($now)" }
		if ($to -ne $go) { [void](Stop-Encounters) }
	}
	return ''
}
