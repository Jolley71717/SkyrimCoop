# games.ps1 tested with a faked game: no real game is started and the real game folder is not touched. A small program
# stands in for the loader and the game: it loads the test plugin (so the file is in use, as in a game), reads the port
# from SkyrimCoop.ini, writes the log lines a start waits for into the folder it is told is its Documents, and speaks
# enough of the dev channel to quit on `console qqq`. FAKE_MODE makes it crash, hang or never read its settings.
# What is checked: SkyrimCoop.ini, SkyrimCoop.dll and SkyrimCoopTwin.dll are as they were after a clean stop, a crash, a hang
# and a start script killed at each stage; and the user's own Documents folder of the game is never written.
#   tools\fastlane\games-selftest.ps1      exit 0 all came out as they should, 1 one did not
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'games.ps1'
$work = Join-Path ([IO.Path]::GetTempPath()) ('skyrimcoop-games-selftest-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$game = Join-Path $work 'game'; $root = Join-Path $work 'homes'; $plugins = Join-Path $game 'Data\SKSE\Plugins'
[void](New-Item -ItemType Directory -Force $plugins)
$exe = 'FakeSkyrim' + $PID
Add-Type -OutputType ConsoleApplication -OutputAssembly (Join-Path $game "$exe.exe") -TypeDefinition @'
using System; using System.IO; using System.Net; using System.Net.Sockets; using System.Runtime.InteropServices; using System.Text.RegularExpressions; using System.Threading;
public class FakeSkyrim {
	[DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryW(string p);
	public static void Main() {
		string mode = Environment.GetEnvironmentVariable("FAKE_MODE") ?? "";
		LoadLibraryW(Path.GetFullPath(@"Data\SKSE\Plugins\SkyrimCoopTwin.dll"));
		var held = !File.Exists(@"Data\SKSE\Plugins\SkyrimCoop.dll") ? null : File.Open(@"Data\SKSE\Plugins\SkyrimCoop.dll", FileMode.Open, FileAccess.Read, FileShare.Read);
		string skse = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), @"My Games\Skyrim Special Edition\SKSE");
		if (mode == "deaf") { Thread.Sleep(20000); return; }
		Thread.Sleep(1000);
		var port = int.Parse(Regex.Match(File.ReadAllText(@"Data\SKSE\Plugins\SkyrimCoop.ini"), @"(?m)^iDevChannelPort = (\d+)").Groups[1].Value);
		string log = Path.Combine(skse, "SkyrimCoop.log");
		File.WriteAllText(Path.Combine(skse, "SkyrimCoop_dev.token"), "t");
		File.WriteAllText(log, "Config: dev channel on (port " + port + ")\n");
		if (mode == "crash") { Thread.Sleep(1500); Environment.Exit(5); }
		Thread.Sleep(1500);
		File.AppendAllText(log, "Game data loaded (3 plugins read)\nGame thread: the first tick ran\n");
		var l = new TcpListener(IPAddress.Loopback, port); l.Start();
		var until = DateTime.Now.AddSeconds(150);
		while (DateTime.Now < until) {
			if (!l.Pending()) { Thread.Sleep(50); continue; }
			using (var c = l.AcceptTcpClient()) { var s = c.GetStream(); var r = new StreamReader(s); var w = new StreamWriter(s); w.AutoFlush = true; r.ReadLine(); w.WriteLine("ok"); var q = r.ReadLine(); w.WriteLine("ran"); if (q == "console qqq" && mode != "hang") return; }
		}
	}
}
'@
Add-Type -OutputType ConsoleApplication -OutputAssembly (Join-Path $game 'skse64_loader.exe') -TypeDefinition "public class Loader { public static void Main() { var i = new System.Diagnostics.ProcessStartInfo(System.IO.Path.GetFullPath(`"$exe.exe`")); i.UseShellExecute = false; System.Diagnostics.Process.Start(i); } }"
$ini = Join-Path $plugins 'SkyrimCoop.ini'; $dll = Join-Path $plugins 'SkyrimCoop.dll'; $twin = Join-Path $plugins 'SkyrimCoopTwin.dll'; $new = Join-Path $work 'new.dll'
[IO.File]::WriteAllBytes($ini, [Text.Encoding]::UTF8.GetBytes("# mine`r`nsPlayerName = J" + [char]0xF6 + "`niDevChannelPort = 7791`nsPassword = x"))
[IO.File]::WriteAllText($dll, 'the mod that was there'); [IO.File]::WriteAllText($new, 'the mod under test')
$iniHash = (Get-FileHash $ini).Hash; $dllHash = (Get-FileHash $dll).Hash
$docs = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition'
$shell = (Get-Process -Id $PID).Path
$common = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $script)
$tail = @('-Root', $root, '-Game', $game, '-ExeName', $exe, '-BasePort', '17790')
$failed = 0; $listHash = (Get-FileHash (Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition\Plugins.txt')).Hash
function Check([string]$what, [bool]$ok, [string]$why = '') { if ($ok) { Write-Host "ok    $what" } else { $script:failed++; Write-Host "FAIL  $what $why" -ForegroundColor Red } }
function Games([string[]]$a) { $out = & $shell @common @a @tail 2>&1 | Out-String; $script:code = $LASTEXITCODE; return $out.Trim() }
function As-It-Was([string]$when, [int]$seconds = 0) {
	$until = (Get-Date).AddSeconds($seconds)
	do {
		$why = @()
		if (-not (Test-Path $ini) -or (Get-FileHash $ini).Hash -ne $iniHash) { $why += 'SkyrimCoop.ini differs' }
		if (-not (Test-Path $dll) -or (Get-FileHash $dll).Hash -ne $dllHash) { $why += 'SkyrimCoop.dll differs' }
		if (Test-Path $twin) { $why += 'SkyrimCoopTwin.dll is there' }
		if (@(Get-ChildItem $plugins).Count -ne 2) { $why += "files: $((Get-ChildItem $plugins).Name -join ', ')" }
		if ($why) { Start-Sleep -Milliseconds 500 }
	} while ($why -and (Get-Date) -lt $until)
	Check "$when`: everything as it was" (-not $why) ($why -join '; ')
}
function End-Fakes { Get-Process $exe -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue;  <# one that is dying already may refuse #> Start-Sleep -Milliseconds 800 }
# A start in a process of its own, killed once $at holds.
function Kill-Start([string]$when, [scriptblock]$at, [string]$mode, [string[]]$with = @('-Dll', $new)) {
	$env:FAKE_MODE = $mode
	$p = Start-Process $shell -ArgumentList (($common + @('start', '1') + $with + $tail | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' ') -PassThru -WindowStyle Hidden
	$until = (Get-Date).AddSeconds(60); while (-not (& $at) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 20 }
	$changed = (Get-FileHash $ini).Hash -ne $iniHash -or (Test-Path $twin) -or -not (Test-Path $dll)
	$p.Kill(); $p.WaitForExit()
	Check "$when`: something was changed when it was killed" $changed
}
try {
	$env:FAKE_MODE = ''
	$said = Games 'start', '1', '-Dll', $new
	Check 'a start: up' ($code -eq 0 -and $said -match 'game 1: up') $said
	Check '... the mod under test is in, the ini is back already' ((Get-FileHash $dll).Hash -eq (Get-FileHash $new).Hash -and (Get-FileHash $ini).Hash -eq $iniHash -and (Test-Path $twin))
	$said = Games 'start', '2', '-Dll', $new
	Check 'a second one beside it: up' ($code -eq 0 -and $said -match 'game 2: up' -and @(Get-Process $exe -ErrorAction SilentlyContinue).Count -eq 2) $said
	$said = Games 'stop', '1'
	Check 'stopping one leaves the other and its files' ($code -eq 0 -and @(Get-Process $exe -ErrorAction SilentlyContinue).Count -eq 1 -and (Test-Path $twin)) $said
	$said = Games 'stop', 'all'; Check 'stop all' ($code -eq 0 -and $said -match 'game 2 quit') $said
	As-It-Was 'after a clean stop'

	$env:FAKE_MODE = 'crash'
	$said = Games 'start', '1', '-Dll', $new
	Check 'a game that dies as it starts: exit 1, said' ($code -eq 1 -and $said -match 'then the game quit') $said
	As-It-Was 'after a crash, with no stop asked' 20

	$env:FAKE_MODE = 'deaf'
	$said = Games 'start', '1', '-Dll', $new, '-WaitSeconds', '5'
	Check 'a game that never reads its settings: exit 1' ($code -eq 1 -and $said -match 'has not read its settings') $said
	End-Fakes; As-It-Was 'after it' 20

	Kill-Start 'killed as the ini was changed' { (Get-FileHash $ini -ErrorAction SilentlyContinue).Hash -ne $iniHash } 'deaf'
	Start-Sleep 4; Check '... the ini is back though a game still runs' ((Get-FileHash $ini).Hash -eq $iniHash)
	End-Fakes; As-It-Was '... and once it is gone' 20

	Kill-Start 'killed with the game up' { $g = Get-Process $exe -ErrorAction SilentlyContinue; $g -and (Get-Content (Join-Path $root '1\game.txt')) -match "^$($g.Id) " } 'hang'
	Start-Sleep 5; Check '... the ini is back while the game hangs' ((Get-FileHash $ini).Hash -eq $iniHash)
	End-Fakes; As-It-Was '... and once it is gone' 20

	# started without the mod, and without the test plugin
	$env:FAKE_MODE = 'hang'
	$said = Games 'start', '1', '-NoMod', '-NoTwin', '-Plain', '-WaitSeconds', '4'
	Check 'without the mod: it is out, no test plugin is in' (-not (Test-Path $dll) -and -not (Test-Path $twin) -and $said -match 'no window yet') $said
	$said = Games 'stop', '1', '-QuitSeconds', '2'
	$mine = Join-Path $root '1\Documents\My Games\Skyrim Special Edition'
	$list = Join-Path $root '1\AppData\Local\Skyrim Special Edition\Plugins.txt'; $theirs = Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition\Plugins.txt'
	$named = @(Get-Content $theirs | Where-Object { $_ -match '^\*' })  # none on: nothing to switch off here, and the check says so by failing
	Check '... with -Plain no mod is on, and loose files are off' ($named.Count -gt 0 -and @(Get-Content $list | Where-Object { $_ -match '^\*' }).Count -eq 0 -and (Get-Content (Join-Path $mine 'Skyrim.ini')) -contains 'bInvalidateOlderFiles=0') "on for the user: $($named.Count)"
	Check '... and the user''s own list is untouched' ((Get-FileHash $theirs).Hash -eq $listHash)
	Check '... its sound is on at volume 0' ((Get-Content (Join-Path $mine 'Skyrim.ini')) -contains 'bEnableAudio=1' -and @(Get-Content (Join-Path $mine 'SkyrimPrefs.ini') | Where-Object { $_ -match '^fAudioMasterVolume=' }) -join ',' -eq 'fAudioMasterVolume=0.0000')
	Check '... one that hangs: its stacks are written, then it is ended' ($code -eq 1 -and @(Get-ChildItem (Join-Path $root '1') -Filter 'stacks-*.txt' | Where-Object { (Get-Content $_.FullName -Raw) -match 'thread \d+' }).Count -eq 1 -and -not (Get-Process $exe -ErrorAction SilentlyContinue)) $said
	As-It-Was '... after it' 20
	Kill-Start 'killed with the mod taken out' { -not (Test-Path $dll) } 'hang' @('-NoMod', '-NoTwin')
	End-Fakes; As-It-Was '... and once it is gone' 20

	# the guard killed as well: the next start or a restore does it
	Kill-Start 'the guard killed too' { (Get-FileHash $ini -ErrorAction SilentlyContinue).Hash -ne $iniHash } 'deaf'
	Get-CimInstance Win32_Process -Filter "Name='powershell.exe' OR Name='pwsh.exe'" | Where-Object { $_.CommandLine -match ' guard ' -and $_.CommandLine -match [regex]::Escape($root) } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
	End-Fakes
	$said = Games 'restore'; Check '... restore says so' ($code -eq 0 -and $said -match 'as it was') $said
	As-It-Was '... after restore'

	# someone else's files are theirs
	$env:FAKE_MODE = ''
	$said = Games 'start', '1', '-Dll', $new; End-Fakes
	[IO.File]::WriteAllText($dll, 'the mod someone else put there'); $theirs = (Get-FileHash $dll).Hash
	Start-Sleep 5
	[void](Games 'restore'); Check 'a mod someone else has put there since is left alone' ((Get-FileHash $dll).Hash -eq $theirs)
	Check "the user's Documents folder of the game was not used" (@(Get-ChildItem $docs -Recurse -Filter 'SkyrimCoopTwin.log' -ErrorAction SilentlyContinue).Count -eq 0)
} finally {
	$env:FAKE_MODE = $null; End-Fakes; Start-Sleep 4
	Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "games-selftest: $(if ($failed) { "$failed FAILED" } else { 'all as it should be' })"
exit [int][bool]$failed
