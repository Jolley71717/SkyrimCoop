# What fastlane.ps1 and soak.ps1 share (dot-sourced by each): a child process whose output goes to a log file and which ends
# with this PowerShell, reading a log while it is written, and the game's dev channel.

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
	return ''
}
function Dev([string]$command) {
	if (-not $script:dev) { return 'error: no game' }
	for ($try = 0; $try -lt 2; $try++) {
		try {
			$script:dev.Writer.WriteLine($command)
			$reply = $script:dev.Reader.ReadLine()
			if ($null -ne $reply) { return $reply }
			$why = 'error: the dev channel closed'
		} catch { $why = "error: the dev channel did not answer ($($_.Exception.Message))" }
		if ($try -eq 0) {
			$script:dev.Client.Close()
			$reopen = Open-Dev
			if ($reopen) { return "$why; opening it again: $reopen" }
		}
	}
	return $why
}
function Field([string]$text, [string]$name) {
	if ($text -match "(^|\s)$([regex]::Escape($name))=([^\s]+)") { return $Matches[2] }
	return ''
}
