<#
Where every thread of a running program stands, as module+offset: what a game that does not quit is waiting for.
  tools\fastlane\stacks.ps1 -Id <process id> [-Out <file>]
Reads only; each thread is held for the moment its stack is walked. Uses Windows' own dbghelp and downloads no symbols:
a system function is named by the nearest exported name, which can be a neighbour's. SkyrimSE.exe+RVA is what the
comments in src/ cite. The windows and the main thread (the oldest) come first.
#>
param([Parameter(Mandatory)][int]$Id, [string]$Out = '')
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { Write-Host 'stacks: needs a 64-bit PowerShell'; exit 2 }
Add-Type @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public static class StackReader {
	[DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int id);
	[DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenThread(uint access, bool inherit, int id);
	[DllImport("kernel32.dll")] static extern uint SuspendThread(IntPtr t);
	[DllImport("kernel32.dll")] static extern uint ResumeThread(IntPtr t);
	[DllImport("kernel32.dll")] static extern bool GetThreadContext(IntPtr t, IntPtr context);
	[DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
	[DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryW(string name);
	[DllImport("kernel32.dll", CharSet = CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr m, string name);
	[DllImport("dbghelp.dll", CharSet = CharSet.Unicode)] static extern bool SymInitializeW(IntPtr p, string path, bool invade);
	[DllImport("dbghelp.dll")] static extern uint SymSetOptions(uint o);
	[DllImport("dbghelp.dll")] static extern bool SymCleanup(IntPtr p);
	[DllImport("dbghelp.dll")] static extern bool SymFromAddr(IntPtr p, ulong address, out ulong off, IntPtr symbol);
	[DllImport("dbghelp.dll")] static extern bool StackWalk64(uint machine, IntPtr p, IntPtr t, IntPtr frame, IntPtr context, IntPtr read, IntPtr table, IntPtr module, IntPtr translate);
	public static string[] names; public static ulong[] bases, ends;
	static IntPtr process;
	public static string Open(int id) {
		process = OpenProcess(0x0410, false, id);  // query and read
		if (process == IntPtr.Zero) return "the process cannot be opened (error " + Marshal.GetLastWin32Error() + ")";
		SymSetOptions(0x2 | 0x4 | 0x200 | 0x80000);  // undecorated, deferred, no error boxes, no prompts
		return SymInitializeW(process, Environment.SystemDirectory, true) ? "" : "dbghelp did not start (error " + Marshal.GetLastWin32Error() + ")";
	}
	public static void Close() { SymCleanup(process); CloseHandle(process); }
	static string Name(ulong a) {
		for (int i = 0; i < names.Length; i++) if (a >= bases[i] && a < ends[i]) {
			var line = names[i] + "+" + (a - bases[i]).ToString("X");
			IntPtr s = Marshal.AllocHGlobal(88 + 512); for (int k = 0; k < 600; k += 4) Marshal.WriteInt32(s, k, 0);
			Marshal.WriteInt32(s, 0, 88); Marshal.WriteInt32(s, 80, 500); ulong off;  // SYMBOL_INFO: its size, and room for a name
			if (SymFromAddr(process, a, out off, s) && off < 0x2000) line += " (" + Marshal.PtrToStringAnsi(new IntPtr(s.ToInt64() + 84)) + "+" + off.ToString("X") + ")";
			Marshal.FreeHGlobal(s); return line;
		}
		return a.ToString("X");
	}
	public static string[] Walk(int id, int most) {
		var o = new List<string>(); IntPtr t = OpenThread(0x004A, false, id);  // suspend, read its registers, query
		if (t == IntPtr.Zero) return new[] { "(cannot be opened)" };
		IntPtr raw = Marshal.AllocHGlobal(1232 + 16), c = new IntPtr((raw.ToInt64() + 15) & ~15L), f = Marshal.AllocHGlobal(264);
		for (int k = 0; k < 1232; k += 4) Marshal.WriteInt32(c, k, 0); for (int k = 0; k < 264; k += 4) Marshal.WriteInt32(f, k, 0);
		Marshal.WriteInt32(c, 0x30, 0x10000B);  // CONTEXT_FULL
		IntPtr help = LoadLibraryW("dbghelp.dll"), table = GetProcAddress(help, "SymFunctionTableAccess64"), module = GetProcAddress(help, "SymGetModuleBase64");
		if (SuspendThread(t) == 0xFFFFFFFF) { CloseHandle(t); return new[] { "(cannot be held)" }; }
		var at = new List<ulong>();
		try {
			if (GetThreadContext(t, c)) {
				int[] reg = { 0xF8, 0xA0, 0x98 }, slot = { 0, 32, 48 };  // Rip, Rbp, Rsp -> AddrPC, AddrFrame, AddrStack
				for (int k = 0; k < 3; k++) { Marshal.WriteInt64(f, slot[k], Marshal.ReadInt64(c, reg[k])); Marshal.WriteInt32(f, slot[k] + 12, 3); }
				while (at.Count < most && StackWalk64(0x8664, process, t, f, c, IntPtr.Zero, table, module, IntPtr.Zero)) { ulong pc = (ulong)Marshal.ReadInt64(f, 0); if (pc == 0) break; at.Add(pc); }
			}
		} finally { ResumeThread(t); CloseHandle(t); Marshal.FreeHGlobal(raw); Marshal.FreeHGlobal(f); }
		foreach (var a in at) o.Add(Name(a)); return o.ToArray();
	}
}
'@
$p = Get-Process -Id $Id -ErrorAction SilentlyContinue
if (-not $p) { Write-Host "stacks: no process $Id"; exit 1 }
$mods = @($p.Modules)
[StackReader]::names = [string[]]@($mods | ForEach-Object { $_.ModuleName })
[StackReader]::bases = [uint64[]]@($mods | ForEach-Object { [uint64]$_.BaseAddress.ToInt64() })
[StackReader]::ends = [uint64[]]@($mods | ForEach-Object { [uint64]($_.BaseAddress.ToInt64() + $_.ModuleMemorySize) })
$why = [StackReader]::Open($Id)
if ($why) { Write-Host "stacks: $why"; exit 1 }
$lines = @("$($p.ProcessName) $Id at $(Get-Date -Format HH:mm:ss): $($p.Threads.Count) threads, answering its window: $($p.Responding)")
# threads that stand in the same place are told once
$seen = [ordered]@{}
foreach ($t in @($p.Threads | Sort-Object { try { $_.StartTime } catch { [datetime]::MaxValue } }, Id)) {
	$stack = [StackReader]::Walk($t.Id, 60) -join "`n    "
	if (-not $seen.Contains($stack)) { $seen[$stack] = @() }
	$seen[$stack] += $t.Id
}
[StackReader]::Close()
foreach ($s in $seen.Keys) { $lines += "thread $($seen[$s][0..([Math]::Min(5, $seen[$s].Count - 1))] -join ', ')$(if ($seen[$s].Count -gt 6) { " and $($seen[$s].Count - 6) more" }):"; $lines += "    $s" }
if ($Out) { [IO.File]::WriteAllText($Out, ($lines -join "`n") + "`n"); Write-Host "stacks: $($p.Threads.Count) threads written to $Out" } else { $lines }
exit 0
