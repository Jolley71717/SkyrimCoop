# The soak (tools/fastlane/soak.ps1) tested without the game: its rules on made-up numbers, then whole runs against a faked
# game that has a fault planted, which the soak must name, and one with none, which must pass.
#
# The faked game is a process of its own (this script with -Fake), so its memory and handles are really its own. It speaks
# the dev channel, a command a tick at 60 ticks a second, and sits in the session through a real SkyrimCoopBot, so the
# server and the friends are the real ones (build them first: SkyrimCoopServer, SkyrimCoopBot). It has a copy for each
# player its bot says is here, writes a log and saves; what a real game would hear from a friend about the weather it
# reads in the soak's own action log.
#
#   tools\fastlane\soak-selftest.ps1 [-Mode releasedbg] [-Quick] [-Case "stall"]      -Quick: the rules only, no processes; -Case: the whole runs whose name matches
#
# Exit code: 0 when every case came out as it should, 1 when one did not.
[CmdletBinding()]
param([string]$Mode = 'releasedbg', [switch]$Quick, [string]$Case = '', [string]$Fake = '', [string]$Work = '')

$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$bin = if ($env:SKYRIMCOOP_FASTLANE_BIN) { $env:SKYRIMCOOP_FASTLANE_BIN } else { Join-Path $root "build\windows\x64\$Mode" }

# ---- the faked game --------------------------------------------------------------------------------------------------------------------
if ($Fake) {
	. (Join-Path $PSScriptRoot 'lib.ps1')
	Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

public class FakeSoakGame
{
	readonly string plant, work, token, logPath, saves, botExe;
	readonly Stopwatch clock = Stopwatch.StartNew();
	readonly List<byte[]> leaked = new List<byte[]>();
	readonly List<IDisposable> leakedHandles = new List<IDisposable>();
	readonly HashSet<string> here = new HashSet<string>();
	readonly HashSet<string> stuck = new HashSet<string>();
	Process bot;
	string us = "0", hour = "8.000", sky = "", place = "3C";
	int talks, uses, looks, slip; bool talkOpen;  // the inn's one NPC, and our player's talk with it
	int saveCount, joins, loads, guardAsked;
	double nextLeak;
	bool planted, left; int said, seen;  // said: how often it was asked its status since the first friend came

	public FakeSoakGame(string plant, string work, string botExe)
	{
		this.plant = plant; this.work = work; this.botExe = botExe;
		token = File.ReadAllText(Path.Combine(work, "dev.token")).Trim();
		logPath = Path.Combine(work, "SkyrimCoop.log");
		saves = Path.Combine(work, "saves");
		File.WriteAllText(logPath, plant == "steam" ? "" : plant.StartsWith("on") ? "[13:00:00.000] [1    ] [I] Steam: ready (someone); flat path, app 489830, logged on true\n" : "[13:00:00.000] [1    ] [I] Steam: left alone (bSteam = false)\n");
		if (plant == "guardfound") Log("E", "Memory guard: finding 1, on thread 1: a planted finding");
		if (plant == "onhosts") Log("I", "Session: hosting (friends join through Steam, up to 8 players)");
	}

	void Log(string level, string line) { File.AppendAllText(logPath, (plant == "mute" ? level + ": " : "[13:00:00.000] [1    ] [" + level + "] ") + line + "\n"); }
	// 60 a second; creeping: each minute adds 16 ms to a frame
	long Ticks { get { var s = clock.Elapsed.TotalSeconds; return (long)(plant == "creep" ? 3600 * Math.Log(1 + s / 60) : s * 60); } }

	public void Run()
	{
		// The first start of a process can take over a second, which would be a stall of the fake's own: done once before.
		var warm = new ProcessStartInfo(botExe, "--no-such-flag 1");
		warm.UseShellExecute = false; warm.CreateNoWindow = true; warm.RedirectStandardOutput = true; warm.RedirectStandardError = true;
		using (var p = Process.Start(warm)) { if (!p.WaitForExit(3000)) p.Kill(); }
		var listener = new TcpListener(IPAddress.Loopback, 0);
		listener.Start();
		File.WriteAllText(Path.Combine(work, "port"), ((IPEndPoint)listener.LocalEndpoint).Port.ToString());
		while (true) {
			using (var client = listener.AcceptTcpClient()) {
				try {
					var stream = client.GetStream();
					var reader = new StreamReader(stream, Encoding.ASCII);
					var writer = new StreamWriter(stream, Encoding.ASCII);
					writer.NewLine = "\n"; writer.AutoFlush = true;
					if (reader.ReadLine() != "auth " + token) { writer.WriteLine("error: bad token"); continue; }
					writer.WriteLine("ok");
					string line;
					while ((line = reader.ReadLine()) != null) {
						var tick = Ticks;
						while (Ticks == tick) { Thread.Sleep(1); }  // the next tick answers
						Plant();
						writer.WriteLine(Answer(line.Trim()));
					}
				} catch (IOException) { }
			}
		}
	}

	long tickLost, freed;
	string we = "2", wi = "0";  // the encounters' switches, as a lane may have left them
	// The planted faults that come by themselves, once the first friends have been in.
	void Plant()
	{
		if (joins < 4) return;
		if (plant == "leak" && clock.Elapsed.TotalSeconds > nextLeak) {
			nextLeak = clock.Elapsed.TotalSeconds + 1;
			var b = new byte[5 << 20];
			for (int i = 0; i < b.Length; i += 4096) b[i] = 1;
			leaked.Add(b);
		}
		if (plant == "handles" && clock.Elapsed.TotalSeconds > nextLeak) {
			nextLeak = clock.Elapsed.TotalSeconds + 1;
			for (int i = 0; i < 10; i++) leakedHandles.Add(new ManualResetEvent(false));
		}
		if (plant == "spam" && clock.Elapsed.TotalSeconds > nextLeak) {
			nextLeak = clock.Elapsed.TotalSeconds + 1;
			for (int i = 0; i < 40; i++) Log("W", "NPCs: FF000801 is " + i + ".5 u off (planted)");
		}
		if (planted) return;
		if (plant == "vandal") { planted = true; File.WriteAllText(Path.Combine(saves, "Mine.ess"), "not mine any more"); }
		if (plant == "stall") { planted = true; var t = Ticks; Thread.Sleep(1800); tickLost += Ticks - t; }
		if (plant == "hang") { planted = true; Thread.Sleep(3600000); }
		if (plant == "crash") { Environment.Exit(3); }
		if (plant == "red") { planted = true; Log("E", "Players: a planted error"); }
		if (plant == "stale") { planted = true; Log("E", "Cells: STALE ENTRY LEFT: FF000801 was given to the game to free and cell 000096F3 still lists its address (1 so far)"); }
		if (plant == "lost") { planted = true; Log("W", "the renderer's device: removed, reason 887A0005"); Thread.Sleep(3600000); }
	}

	bool inSession;
	void Heard(string line)
	{
		if (line == null) return;
		lock (here) {
			// The bot says the session's sky when it is another than the one it said last, also over a leave: so it is kept here
			// as our game comes back, when the server says the same sky again.
			var m = Regex.Match(line, "^sky of player \\d+ world \\w+ weather (\\w+)");
			if (m.Success) { sky = m.Groups[1].Value; return; }
			m = Regex.Match(line, "^welcomed as player (\\d+)");
			if (m.Success) { us = m.Groups[1].Value; here.Clear(); Log("I", "Session: in the session as player " + us); }
			m = Regex.Match(line, "^player (\\d+) is here");
			if (m.Success) { here.Add(m.Groups[1].Value); joins++; Log("I", "Players: player " + m.Groups[1].Value + " joined"); }
			m = Regex.Match(line, "^player (\\d+) left");
			if (m.Success) elders.Remove(m.Groups[1].Value);
			if (m.Success && here.Remove(m.Groups[1].Value) && plant == "leftover" && joins > 6 && stuck.Count == 0) { stuck.Add(m.Groups[1].Value); }
		}
	}

	// The same player comes back later, so its connection is only shut: the bot stays and joins again under its own id.
	void Leave()
	{
		if (bot != null) bot.StandardInput.WriteLine("leave");
		inSession = false;
		lock (here) { elders.Clear(); elders.UnionWith(here); here.Clear(); us = "0"; }
	}

	// The longest in keeps the clock: a friend who was here when our game left, once it is back (under its old id, as the
	// server gives it out: so the lowest id says nothing), until that friend leaves.
	readonly HashSet<string> elders = new HashSet<string>();
	bool WeKeepTheClock() { lock (here) return elders.Count == 0; }

	string Weather()
	{
		if (plant == "deaf") return "0010A230";
		if (!WeKeepTheClock()) return sky == "" ? "0010A230" : sky;
		var weather = "0010A230";
		try {
			using (var f = new FileStream(Path.Combine(work, "out", "actions.log"), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
				foreach (Match m in Regex.Matches(new StreamReader(f).ReadToEnd(), "< (?:askweather \\w+ (\\w+)|endweather)")) weather = m.Groups[1].Success ? m.Groups[1].Value : "0010A230";
		} catch (IOException) { }
		return weather;
	}

	// All the arrows the friends were told to loose, by the soak's own list of what it told them.
	int Loosed()
	{
		var all = 0;
		try {
			using (var f = new FileStream(Path.Combine(work, "out", "actions.log"), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
				foreach (Match m in Regex.Matches(new StreamReader(f).ReadToEnd(), "< shoot \\w+ \\w+ \\w+ (\\d+)")) all += int.Parse(m.Groups[1].Value);
		} catch (IOException) { }
		return all;
	}

	string KeepersHour()
	{
		var at = "8.0";
		try {
			using (var f = new FileStream(Path.Combine(work, "out", "actions.log"), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
				foreach (Match m in Regex.Matches(new StreamReader(f).ReadToEnd(), "< clock \\w+ \\w+ (\\d+)")) at = m.Groups[1].Value + ".010";
		} catch (IOException) { }
		return at;
	}

	string Answer(string c)
	{
		var w = c.Split(' ');
		int count; bool isHere; string leaving;
		lock (here) { count = here.Count + stuck.Count; isHere = w.Length == 3 && here.Contains(w[2]); }
		if (plant == "blind") count = 0;
		// marked for deletion and not freed: gone at the next look, unless that is what is planted (keeps: until a load)
		var graves = Math.Max(0, joins - freed);
		if (plant != "unfreed" && plant != "keeps") freed = joins;
		leaving = (plant == "renamed" ? "going=" : "leaving=") + graves + " (disabled=0 deleted=" + graves + " held=0)";
		switch (w[0]) {
		case "status":
			if (plant == "onstatus" && joins > 0 && ++said < 4 && said != 2) return "error: timed out waiting for the main thread";
			return "skyrimcoop protocol=46 ticks=" + (plant == "frozen" ? 5 : Ticks - tickLost) + " frameHook=on offThread=0 postedMost=1 hosting=0 lobby=" + ((plant == "lobby" || plant == "onlobby") && joins > 0 || plant == "onendlobby" && left ? "1" : "0") + " members=0";
		case "where":
			if (plant == "onearly" && ++seen == 1) Log("I", "Steam: hosting lobby 5");  // after the first look, before the run reads the log
			return (place == "inn" ? "cell=000133C6 world=00000000" : "cell=00009732 world=0000003C") + " pos=(1000,2000,-50) heading=0 menus=HUD_Menu";
		case "talk":
			if (w.Length > 1) return "ref=0001347A dist=300 of=1";
			return "talks=" + talks + " menu=" + (talkOpen ? 1 : 0);
		case "use":  // a busy NPC: refused twice, then not; a deaf one: always
			uses++;
			// as the game does with an NPC on the way into a seat: taken, and nothing comes of it
			if ((plant == "sitting" && looks < 4) || plant == "restless") return "used";
			if (plant == "slips" && uses == 1) { slip = 1; return "used"; }
			if (plant == "silent" && uses == 1) return "used";
			if (plant == "never" || (plant == "busy" && uses < 3)) return "error: the game refused it";
			talks++; talkOpen = true; return "used";
		case "pad": talkOpen = false; return "ok";
		case "log": if (w[1] == "path" && plant == "guardend") Log("E", "Memory guard: finding 1, on thread 1: a planted finding"); return w[1] == "path" ? logPath : "flushed";
		case "session":
			if (w.Length == 1 || w[1] == "status") return "role=" + (inSession ? "friend" : "none") + " connection=" + (inSession ? "up" : "down") + " welcomed=" + (us == "0" ? 0 : 1) + " player=" + us;
			if (w[1] == "leave") {
				Leave(); if (joins > 0) left = true;
				if (plant == "hosts" && joins > 0) Log("I", "Session: hosting (friends join through Steam, up to 8 players)");
				if (plant == "endcrash" && joins > 0) { bot.Kill(); Environment.Exit(3); }
				if (plant == "endred" && joins > 0) Log("E", "Players: a planted error at the end");
				return "left role=none";
			}
			inSession = true;
			if (bot != null) { bot.StandardInput.WriteLine("rejoin"); Log("I", "Session: said hello (3 plugins, load order 1234ABCD)"); return "joining role=friend connection=connecting"; }
			var info = new ProcessStartInfo(botExe, "--server " + w[2] + " --name fakegame --content-hash 1234ABCD --live 1 --seconds 100000 --cell 0 --worldspace 3C --x 1000 --y 2000 --z -50");
			info.UseShellExecute = false; info.CreateNoWindow = true; info.RedirectStandardInput = true; info.RedirectStandardOutput = true;
			bot = Process.Start(info);
			bot.OutputDataReceived += (s, e) => Heard(e.Data);
			bot.BeginOutputReadLine();
			Log("I", "Session: said hello (3 plugins, load order 1234ABCD)");
			return "joining role=friend connection=connecting";
		case "standins": return "players=" + count + " standins=" + count + " " + leaving + " lost=0 detachedNow=0 detachedBack=0";
		case "keeps":
			if (plant == "loaddies" && loads > 0) { bot.Kill(); Environment.Exit(3); }
			return plant == "awards" || plant == "onendawards" && left || (plant == "awardsload" && loads > 0) ? "awards=on asked=0 exit=0 stopped=0" : "awards=off asked=1 exit=1 stopped=0";
		case "memguard":
			guardAsked++;  // once at the start; anything but found=0 is asked for twice
			if (plant == "guardlost" && guardAsked > 1) return "wanted=copy in=1 seen=1 ";
			if (plant == "guardfound" || (plant == "guardend" && guardAsked > 1) || (plant == "guardblip" && guardAsked == 2)) return "wanted=copy in=1 seen=1 found=1 followed=0 written=1 writtenmost=20 others=0 othersof=none othersreleased=0 made=1";
			return plant == "unguarded" ? "wanted=copy in=0 seen=0 found=0 why=(planted)" : plant == "unseen" ? "wanted=copy in=1 seen=0 found=0" : plant == "guardoff" ? "wanted=off in=0 seen=0 found=0" : "wanted=copy in=1 seen=1 found=0 followed=0 written=0 writtenmost=20 " + (plant == "others" ? "others=108 othersof=skee64.dll:107,b.dll:1 othersreleased=106" : "others=0 othersof=none othersreleased=0") + " made=1";
		case "collect": return plant == "keeps" ? "error: unknown command collect" : "actors: given=" + (plant == "ungiven" ? 0 : joins) + " freed=" + (plant == "ungiven" ? 0 : plant == "unfreed" ? 0 : Math.Max(0, joins - (plant == "lostcount" && joins > 3 ? 1 : 0))) + " waiting=0 | items: given=0 freed=0 waiting=0 | markers: given=0 freed=0 waiting=0 | cells: placed=" + joins + " staleFound=0 staleLeft=" + (plant == "staleleft" && joins > 3 ? 1 : 0);
		case "strays": return "strays=0 standins=" + count + " held=0 presetActors=" + count;
		case "refs": return "installed=1 book=0 outstanding=0 pending=0 held=0";
		case "loot": return "installed=1 out=0 waiting=0 again=0 sent=0";
		case "drops": return "installed=1 lying=0 copies=0 pending=0 reported=0 unconfirmed=0";
		case "shots": { var loosed = Loosed(); return "shots active=1 | ours seen=0 | theirs in=" + loosed + " launched=" + loosed + " queued=0 | flying live=0" + (plant == "uncounted" ? "" : " | landed adds=" + (plant == "bounce" ? 0 : loosed) + " met=" + loosed / 9); }
		case "npcs": return w.Length == 1 ? "active=1 loaded=0 run=0 copies=0 shown=0 spawnCopies=0" : "npcs=0";
		case "ride": return "ours on=0 mount=none | rides sent=0";
		case "ground": return "path=1000,2200,-50;1200,2400,-50 points=2";
		case "describe":
			if (c == "describe 0001347A") looks++;
			var sit = plant == "restless" || (plant == "sitting" && looks < 4) || slip-- > 0 ? 2 : 3;
			if (c == "describe 0001347A") return "what=ref found=1 id=0001347A 3d=1 combat=0 target=none life=0 fade=0 scene=000F2D3C commandedBy=none paralyzed=0 talking=0 sit=" + sit;
			return isHere ? "what=standin found=1 id=FF000801 3d=1" : "what=standin found=0";
		case "clock":
			if (w.Length == 3) return "weather=" + (w[2] == "rain" ? "0010A7A8" : w[2] == "cloudy" ? "0010A7A7" : w[2] == "clear" ? "0010A7A6" : "0010A7A5") + " kind=" + w[2] + " of=4";
			var weather = Weather();
			if (!WeKeepTheClock()) return "ready=1 hour=" + KeepersHour() + " weather=" + weather + " owner=0 asked=00000000";
			return "ready=1 hour=" + hour + " weather=" + weather + " asked=" + (weather == "0010A230" ? "00000000" : weather);
		case "encounters":
			if (plant == "noenc") return "error: unknown command encounters";
			return "switch=" + (plant == "encoff" ? "0" : we) + " running=none of=29 eventSwitch=" + wi + " events=none ofEvents=12 talk=none";
		case "console":
			if (w[1] == "coc") {
				place = w[2] == "RiverwoodSleepingGiantInn" ? "inn" : "3C";
				if (plant == "reborn" && place == "inn") { Log("I", "NPCs: FF000ECC is dead in the session (player 0's kill) and lives here again (it rose here after it died): killed"); }
			}
			if (w[1] == "save") {
				saveCount++;
				File.WriteAllBytes(Path.Combine(saves, w[2] + ".ess"), new byte[500000 + (plant == "saves" ? saveCount * 2000000 : saveCount * 100)]);
				Log("I", "Save: saving \"" + w[2] + "\"");
			}
			if (w[1] == "load") { if (plant == "loadleak") leaked.Add(new byte[400 << 20]); Log("I", "Load: about to load \"" + w[2] + "\""); Thread.Sleep(1500); Log("I", "Load: done"); loads++; if (plant != "unfreed") freed = joins; }
			if (w[1] == "load" && plant == "encload") we = "0";
			if (w[1] == "set" && w[2] == "WEEnabled") { if (plant != "encoff" && we != "0") we = w[4]; return "ran"; }
			if (w[1] == "set" && w[2] == "WIEventsEnabled") { if (plant != "evoff") wi = w[4]; return "ran"; }
			if (w[1] == "set" && plant == "refuses") return "error: planted";
			if (w[1] == "set") hour = w[4] + ".010";
			return "ran";
		}
		return "error: unknown command " + w[0];
	}
}
'@
	(New-Object FakeSoakGame($Fake, $Work, (Join-Path $bin 'SkyrimCoopBot.exe'))).Run()
	exit 0
}

# ---- the rules -------------------------------------------------------------------------------------------------------------------------
. (Join-Path $PSScriptRoot 'soak-rules.ps1')
$failed = 0; $cases = 0
function Check([string]$name, [bool]$ok, [string]$why = '') {
	$script:cases++
	if ($ok) { Write-Host "ok    $name" } else { $script:failed++; Write-Host "FAIL  $name$(if ($why) { ": $why" })" -ForegroundColor Red }
}

. (Join-Path $PSScriptRoot 'lib.ps1')
[void](Test-SameThing 'describe standin 2' 'what=standin:2 id=FF000801 handle=00100801')
Check 'an id given out again is refused, until the new thing is named' ((Test-SameThing 'describe FF000801' 'what=ref id=FF000801 handle=00200801') -like 'error: FF000801 is another thing now*')
Forget-Thing 'ff000801'
Check 'a thing just made with a freed one''s id is judged as itself' ((Test-SameThing 'describe FF000801' 'what=ref id=FF000801 handle=00200801 3d=1') -like 'what=ref*3d=1')
Set-ThingFromLog 'FF000B47' 'game [1] a copy FF000B47 of the horse'
[void](Test-SameThing 'describe FF000B47' 'what=ref id=FF000B47 handle=00100B47')
Set-ThingFromLog 'FF000B47' 'game [1] a copy FF000B47 of the horse'
Check 'an id the same line of the log names again is still the first thing''s' ((Test-SameThing 'describe FF000B47' 'what=ref id=FF000B47 handle=00200B47') -like 'error: FF000B47 is another thing now*')
Set-ThingFromLog 'ff000b47' 'game [2] a copy FF000B47 of the wolf'
Check 'an id a later line of the log gives to a new thing is judged as that one' ((Test-SameThing 'describe FF000B47' 'what=ref id=FF000B47 handle=00200B47 3d=1') -like 'what=ref*3d=1')
Check 'and that one is guarded in its turn' ((Test-SameThing 'describe FF000B47' 'what=ref id=FF000B47 handle=00300B47') -like 'error: FF000B47 is another thing now*')

# the server's own lines, as it wrote them in a soak
$came = { param([int[]]$ids) ($ids | ForEach-Object { "server: player $_ joined from udp 127.0.0.1:54865 (2 in the session)" }) -join "`r`n" }
$went = "`r`nserver: player 1 left (disconnected)`r`nserver: the 21 NPC(s) player 1 ran are nobody's now`r`n"
$word = "`r`nserver: player 1 does not keep the session's clock (player 9 does): its clock is not passed on"
Check 'an NPC is on the way into a seat or out of it, or at rest' (-not (@('1', '2', '4', '5', '6', '8') | Where-Object { -not (Test-SeatMoving $_) }) -and -not (@('0', '3', '7', '', 'none') | Where-Object { Test-SeatMoving $_ }))
Check 'only the full run on a candidate is a release soak' ((Test-ReleaseSoak 'x.txt' 30 @() '' $false) -and -not (Test-ReleaseSoak '' 30 @() '' $false) -and -not (Test-ReleaseSoak 'x.txt' 29 @() '' $false) -and -not (Test-ReleaseSoak 'x.txt' 30 @('talk') '' $false) -and -not (Test-ReleaseSoak 'x.txt' 30 @() 'deaf' $false) -and -not (Test-ReleaseSoak 'x.txt' 30 @() '' $true))
Check 'a run with another real game, or on a server of another PC, is not' (-not (Test-ReleaseSoak 'x.txt' 30 @() '' $false 1) -and -not (Test-ReleaseSoak 'x.txt' 30 @() '' $false 0 'host:7777') -and (Test-ReleaseSoak 'x.txt' 30 @() '' $false 0 ''))
Check 'one who never answers is not talked with: the next is, or nobody' ((Select-Talker @('ref=0003550C dist=90 of=2', 'ref=0001347A dist=300 of=2')) -eq '0001347A' -and (Select-Talker @('ref=0003550C dist=90 of=1')) -eq '' -and (Select-Talker @('none', '')) -eq '')
$ours = "[1] [1] [I] Steam: ready (someone); flat path`n[1] [1] [I] Session: joining an address over UDP`n[1] [1] [I] Steam: left alone (bSteam = false)"
Check 'Steam ready, or left alone, and a session over UDP are not open to friends' (-not (Get-SteamOpen $ours 'ticks=1 hosting=0 lobby=0 members=0') -and -not (Get-SteamOpen $ours))
Check 'hosting, a lobby, an invite, and a status that does not say are' (-not (@('Session: hosting (this PC alone, up to 8 players)', 'Session: joining the host X through Steam', 'Steam: asking for a lobby', 'Steam: joined lobby 1', 'First test: asked Steam for a friends-only lobby') | Where-Object { -not (Get-SteamOpen "$ours`n[1] [1] [I] $_") }) -and -not (@('hosting=1 lobby=0', 'hosting=0 lobby=5', 'ticks=1', '') | Where-Object { -not (Get-SteamOpen $ours $_) }))
Check 'three weather changes seen, both ways, are enough' (-not (Test-WeatherSeen 2 1) -and -not (Test-WeatherSeen 1 2))
Check 'two are not, nor three with one side alone keeping the clock' ((Test-WeatherSeen 1 1) -and (Test-WeatherSeen 3 0) -and (Test-WeatherSeen 0 3))
Check 'the clock is ours while we are longest in' ((Get-ClockKeeper (& $came 1, 9, 10)) -eq 1)
Check 'our game back under its old id is the last one in: the friend longest in keeps it' ((Get-ClockKeeper ((& $came 1, 9, 10) + $went + (& $came 1))) -eq 9)
Check 'and ours again once the friends who stayed have left' ((Get-ClockKeeper ((& $came 1, 9) + $went + (& $came 1, 12) + $word + "`r`nserver: player 9 left (disconnected)")) -eq 1)
Check 'the server''s own word on it holds' ((Get-ClockKeeper ((& $came 1, 8, 9) + $word)) -eq 9)
Check 'with nobody in it is nobody''s' ((Get-ClockKeeper ((& $came 1) + $went)) -eq 0 -and (Get-ClockKeeper '') -eq 0)
$born = '[04:39:54.668] [50348] [I] NPCs: FF000ECC is dead in the session (player 0''s kill) and lives here again (it rose here after it died): killed'
Check 'a new NPC of ours killed for an old one''s death is named' ((Get-RebornKills $born).Count -eq 1)
Check 'an NPC of the load order killed as it loaded is right, not named' ((Get-RebornKills ($born -replace 'FF000ECC', '00013485')).Count -eq 0 -and (Get-RebornKills '[04:39:54.668] [50348] [I] NPCs: FF000ECC (player 1''s spawn) died here (killer: player 0)').Count -eq 0)

$all = 'a', 'b', 'c', 'd', 'e', 'f', 'g'
$SOAK_ALL = @([regex]::Matches((Get-Content (Join-Path $PSScriptRoot 'soak.ps1') | Where-Object { $_.StartsWith('$ACTIONS = ') }), '\w+(?='')') | ForEach-Object { $_.Value })
$poor = @(foreach ($s in @(896547) + 1..200) {
	$theirs = 0; $ours = 0
	foreach ($c in (New-SoakPlan $s $SOAK_ALL 23 6 7)) { $back = $false; foreach ($a in $c.Actions) { if ($a -eq 'session') { $back = $true } elseif ($a -eq 'weather') { if ($back) { $theirs++ } else { $ours++ } } } }
	if (Test-WeatherSeen $ours $theirs) { "$s ($ours/$theirs)" }
})
Check 'in as many cycles as a release soak has, the weather comes up both ways, whatever the seed' ($SOAK_ALL.Count -gt 20 -and $poor.Count -eq 0) "seeds $($poor -join ', ')"
$p1 = New-SoakPlan 7 $all 20 3 7; $p2 = New-SoakPlan 7 $all 20 3 7; $p3 = New-SoakPlan 8 $all 20 3 7
$flat = { param($p) ($p | ForEach-Object { "$($_.Friends):$($_.Actions -join ',')" }) -join ' ' }
Check 'the same seed gives the same plan' ((& $flat $p1) -eq (& $flat $p2))
Check 'another seed another' ((& $flat $p1) -ne (& $flat $p3))
Check 'the first cycle is a full house' ($p1[0].Friends -eq 7)
$dealt = @($p1 | ForEach-Object { $_.Actions })
Check 'every action comes in every deck' (@($dealt[0..6] | Sort-Object -Unique).Count -eq 7 -and @($dealt[7..13] | Sort-Object -Unique).Count -eq 7)

$t = [double[]](0..11)
Check 'a flat series with noise passes' (Test-Trend 'm' $t @($t | ForEach-Object { 3000 + (($_ * 37) % 11) * 8 }) 20 'MB').Ok
Check 'a series that settles in the warm-up passes' (Test-Trend 'm' $t @(1000, 2500, 3000, 3010, 3005, 3015, 3010, 3012, 3008, 3014, 3011, 3013) 20 'MB').Ok
Check 'a steady leak over the bound fails' (-not (Test-Trend 'm' $t @($t | ForEach-Object { 3000 + $_ * 30 + (($_ * 37) % 11) * 4 }) 20 'MB').Ok)
Check 'one odd point does not make a leak' (Test-Trend 'm' $t @($t | ForEach-Object { if ($_ -eq 10) { 4500 } else { 3000 } }) 20 'MB').Ok
Check 'too few points: said, not judged' (-not (Test-Trend 'm' ([double[]](0..4)) ([double[]](1, 2, 3, 4, 500)) 20 'MB').Judged)
Check 'frames twice as long at the end fail' (-not (Test-FrameCreep @(16.7, 16.6, 16.8, 20, 24, 27, 33, 34, 33)).Ok)
Check 'frames that stay pass' (Test-FrameCreep @(16.7, 16.6, 16.8, 17, 16.5, 16.7, 16.9, 16.6, 16.7)).Ok
$back = Get-NotBack @{ a = '0'; b = '2'; c = '' } @{ a = '0'; b = '0'; c = '0' }
Check 'a counter not back and one no longer said are both named' ($back.Count -eq 2 -and ($back -join ';') -match 'b=2.*c is not in the reply') ($back -join ';')
$tally = @{ a = @{ Tried = 3; Landed = 3; Missed = 0; Skipped = 0 }; b = @{ Tried = 2; Landed = 0; Missed = 0; Skipped = 2 }; c = @{ Tried = 0; Landed = 0; Missed = 0; Skipped = 0 } }
$cover = Test-Coverage $tally @('a', 'b', 'c') $false
Check 'an action only ever skipped fails the coverage' (-not $cover.Ok -and "$($cover.Fails)" -match 'b was tried 2 times and never took effect') "$($cover.Fails)"
Check 'one that never came up fails a full run only' ("$($cover.Fails)" -notmatch 'c never' -and "$((Test-Coverage $tally @('a', 'b', 'c') $true).Fails)" -match 'c never came up')
$log = "[13:14:54.957] [3772 ] [I] Players: player 2 joined`n[13:14:54.957] [3772 ] [W] Text: a key 12`n[13:14:54.957] [3772 ] [W] Game thread: the tick begun 3000 ms ago has not ended`n[13:14:54.957] [3772 ] [E] Save: no"
Check 'red lines: an error and a stopped tick, not a plain warning' ((Get-RedLines $log).Count -eq 2)
$stale = 'Cells: STALE ENTRY LEFT: FF000801 was given to the game to free and cell 000096F3 still lists its address (1 so far)'
Check 'the memory guard: another plugin''s own is no red line, a finding is' ((Get-RedLines "[13:14:54.957] [3772 ] [W] Memory guard: another plugin's own, a.dll, 1: found as the game closed`n[13:14:54.957] [3772 ] [E] Memory guard: finding 1, on thread 1: a block").Count -eq 1)
Check 'the memory guard: a reply that does not say how many are other plugins'' own is said to' ((Get-GuardOthers 'wanted=copy in=1 seen=1 found=0') -match 'did not say' -and (Get-GuardOthers '') -match 'did not say')
$counts = 'wanted=copy in=1 seen=1 found=0 followed=0 others=2 othersof=a.dll:2 othersreleased=2 made=1'
Check 'the memory guard: its count is read' ((Get-GuardFound $counts) -eq '0' -and (Get-GuardFound ($counts -replace 'found=0', 'found=18446744073709551615')) -eq '18446744073709551615')
Check 'the memory guard: not at work, or any count missing, is no count' (@('', 'error: no answer', ($counts -replace 'in=1', 'in=0'), ($counts -replace 'seen=1', 'seen=0'), ($counts -replace ' found=0', ''), ($counts -replace ' others=2', ''), ($counts -replace ' othersof=\S+', ''), ($counts -replace ' othersreleased=2', '')) | Where-Object { Get-GuardFound $_ }).Count.Equals(0)
Check 'red lines: a stale entry in a cell''s list, at any level' ((Get-RedLines "[13:14:54.957] [3772 ] [E] $stale`n[13:14:54.957] [3772 ] [W] $stale`n[13:14:54.957] [3772 ] [I] $stale").Count -eq 3 -and (Get-RedLines '[13:14:54.957] [3772 ] [I] cells: placed=9 staleFound=0 staleLeft=0').Count -eq 0)
Check 'red lines: one the game''s collector did not take, though only a warning' ((Get-RedLines "[13:14:54.957] [3772 ] [W] Delete: FF000801 was given to the game's collector and not listed").Count -eq 1)
Check 'the storm: the ones who left are out of the session, by its number of players' (Test-OthersIn 'players=4 standins=0 leaving=3 (disabled=0 deleted=0 held=3)' 4)
Check 'the storm: one who did not leave is seen, though no copy is here; so is a reply with no number' (-not (Test-OthersIn 'players=5 standins=0 leaving=3 (disabled=0 deleted=0 held=3)' 4) -and -not (Test-OthersIn 'standins=4' 4) -and -not (Test-OthersIn '' 0))
$some = Get-Landed 'shots active=1 | flying live=0 | landed adds=40 met=3'; $more = Get-Landed 'shots active=1 | flying live=0 | landed adds=103 met=9 | aim reaimed=0'
Check 'the arrows: enough of a burst stuck, by the game''s own count' ($more.Met -eq 9 -and (Test-Landed $some $more 63))
Check 'the arrows: none stuck, or a build that does not count them, is no burst' (-not (Test-Landed $some $some 63) -and -not (Test-Landed (Get-Landed 'shots active=1 | flying live=0') $more 63) -and -not (Test-Landed $some (Get-Landed '') 63))
Check 'the arrows: never more at once than fly at a time' ((Get-Volley 7) -eq 9 -and (Get-Volley 2) -eq 9 -and (Get-Volley 8) -eq 8 -and (Get-Volley 0) -eq 9)
$homeAt = [pscustomobject]@{ World = '0000003C'; X = 1000.0; Y = 2000.0 }
Check 'home: near where the soak began' (Test-AtHome ([pscustomobject]@{ World = '0000003C'; X = 1500.0; Y = 1800.0 }) $homeAt 3000)
Check 'home: not in the inn, not far off, not where nothing is read' (-not (Test-AtHome ([pscustomobject]@{ World = '0'; X = 1000.0; Y = 2000.0 }) $homeAt 3000) -and -not (Test-AtHome ([pscustomobject]@{ World = '0000003C'; X = 9000.0; Y = 2000.0 }) $homeAt 3000) -and -not (Test-AtHome $null $homeAt 3000))
Check 'a line in the log''s shape counts as read, another does not' ((Test-LogLine '[13:14:54.957] [3772 ] [I] Players: x') -and -not (Test-LogLine 'I: Players: x') -and -not (Test-LogLine ''))
Check 'a warning''s kind leaves its numbers out' ((Get-WarningKind '[13:14:54.957] [3772 ] [W] NPCs: FF000801 lost 3.5 u') -eq (Get-WarningKind '[13:14:55.000] [1 ] [W] NPCs: FF0008A2 lost 12 u'))

# ---- whole runs ------------------------------------------------------------------------------------------------------------------------
$base = Join-Path ([IO.Path]::GetTempPath()) ('skyrimcoop-soak-selftest-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
function Test-Run([string]$name, [string]$plant, [double]$minutes, [string]$only, [int]$code, [string[]]$has, [int]$perCycle = 2, [string]$soakPlant = '', [string]$savesAfter = 'mine', [switch]$CountUnfreed) {
	if ($Case -and $name -notmatch $Case) { return }
	$work = Join-Path $base "$plant$(Get-Random -Maximum 9999)"
	[void](New-Item -ItemType Directory -Force (Join-Path $work 'saves'))
	Set-Content (Join-Path $work 'dev.token') ([Guid]::NewGuid().ToString('N')) -Encoding ascii
	# saves that are there already: a named one, and an autosave
	Set-Content (Join-Path $work 'saves\Mine.ess') 'mine' -Encoding ascii
	Set-Content (Join-Path $work 'saves\Autosave1.ess') 'auto' -Encoding ascii
	$fakeGame = Start-Process powershell -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Fake $plant -Work `"$work`" -Mode $Mode" -PassThru -WindowStyle Hidden
	try {
		for ($i = 0; $i -lt 200 -and -not (Test-Path (Join-Path $work 'port')); $i++) { Start-Sleep -Milliseconds 100 }
		$env:SKYRIMCOOP_DEV_PORT = (Get-Content (Join-Path $work 'port') -Raw).Trim()
		$env:SKYRIMCOOP_DEV_TOKEN = Join-Path $work 'dev.token'
		$env:SKYRIMCOOP_SAVES = Join-Path $work 'saves'
		$env:SKYRIMCOOP_SOAK_FAKE = $(if ($plant -like 'on*') { 'steam' } else { '' })  # as a release soak has it
		$planted = @(if ($soakPlant) { '-Plant'; $soakPlant }) + @(if ($CountUnfreed) { '-CountUnfreed' })
		$out = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'soak.ps1') -Minutes $minutes -Seed 11 -Only $only -PerCycle $perCycle -MostFriends 3 -Mode $Mode @planted -Out (Join-Path $work 'out') 2>&1 | Out-String -Width 400
		$got = $LASTEXITCODE
		$out += "`n$(Get-Content (Join-Path $work 'out\actions.log') -Raw -ErrorAction SilentlyContinue)"  # each step is said there only
		$bad = @()
		if ($got -ne $code) { $bad += "exit $got, wanted $code" }
		foreach ($h in $has + 'seed 11') { if ($out -notmatch $h) { $bad += "no line matching /$h/" } }
		$left = @(Get-ChildItem (Join-Path $work 'saves') | ForEach-Object { $_.Name }) -join ' '
		if ($left -ne 'Autosave1.ess Mine.ess') { $bad += "the saves are now: $left" }
		$mine = (Get-Content (Join-Path $work 'saves\Mine.ess') -Raw).Trim()
		if ($mine -ne $savesAfter) { $bad += "the player's own save now holds: $mine" }
		Check $name ($bad.Count -eq 0) ($bad -join '; ')
		if ($bad) { Write-Host (($out -split "`r?`n" | ForEach-Object { "      | $_" }) -join "`n") }
	} finally {
		if (-not $fakeGame.HasExited) { & taskkill /F /T /PID $fakeGame.Id 2>&1 | Out-Null }
		foreach ($v in 'SKYRIMCOOP_DEV_PORT', 'SKYRIMCOOP_DEV_TOKEN', 'SKYRIMCOOP_SAVES', 'SKYRIMCOOP_SOAK_FAKE') { Remove-Item "Env:$v" -ErrorAction SilentlyContinue }
	}
}
if (-not $Quick) {
	try {
		Test-Run 'nothing planted: PASS, every action seen' 'none' 3.5 'rejoin,burst,crash,session,save,weather' 0 @('soak: PASS', 'looked at: [1-9]\d* lines of the game.s log, [1-9]\d* frames, [1-9]\d* quiet points', 'back at 0 after having been above it: .*actors not freed.*stand-ins not freed', 'back at 0 after having been above it: .*server players, stand-ins', 'memory in use \(MB\).*\(at most', 'coverage: rejoin [1-9]', 'saves the run made, removed \([1-9]') 3
		Test-Run 'a game that does not say it leaves Steam alone: not begun' 'steam' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: the game.s log does not say .Steam: left alone')
		Test-Run 'a game that does not keep achievements from the user: not begun' 'awards' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: achievements are not kept from the user')
		Test-Run 'a memory guard that was wanted and is not in: not begun' 'unguarded' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: the memory guard was wanted .*why=\(planted\)')
		Test-Run 'a memory guard that sees nothing: not begun' 'unseen' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: the memory guard was wanted .*in=1 seen=0')
		Test-Run 'a memory guard turned off: played, and said' 'guardoff' 0.3 'rejoin' 0 @('soak: PASS', 'the memory guard: wanted=off', 'the memory guard was off: nothing of other plugins') 1
		Test-Run 'a finding of the memory guard before the start: not begun, and its line said' 'guardfound' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: the memory guard had found something before the start: .*found=1 ', 'Memory guard: finding 1, .*a planted finding')
		Test-Run 'the memory guard gives no count at the end: not judged' 'guardlost' 0.3 'rejoin' 2 @('soak: NOT JUDGED, the memory guard.s count was not read', 'cannot be read at the end: wanted=copy in=1 seen=1') 1
		Test-Run 'a finding the run read no red line of: FAIL by the count at the end, and its line said' 'guardend' 0.3 'rejoin' 1 @('soak: FAIL, 1 fault', 'the memory guard has found something \(1\)', 'lines in the game.s log:\s+\[.*Memory guard: finding 1, .*a planted finding') 1
		Test-Run 'a count above 0 for one answer, its finding not judged yet: asked again, PASS' 'guardblip' 0.3 'rejoin' 0 @('soak: PASS') 1
		Test-Run 'findings that are other plugins'' own: played, and the verdict names them' 'others' 0.3 'rejoin' 0 @('soak: PASS', 'other plugins. own, no fault of this run: 108 \(skee64\.dll:107,b\.dll:1\), of which a count released once too often after the free: 106') 1
		$wasOpen = 'soak: NOT JUDGED, the game was open to Steam friends', 'was closed at once'
		Test-Run 'Steam on as in a release soak, nothing hosted: PASS, looked at to the end and after each load' 'on' 1 'rejoin,save' 0 @('soak: PASS', 'a release soak: Steam is on; the game hosts nothing', 'Steam: on; looked at \d{2,} times, the end among them: hosted nothing, in no lobby; achievements kept from the user, asked ([3-9]|\d{2,}) times') 2
		Test-Run 'Steam on and hosting as it starts: the game is closed, nothing played' 'onhosts' 1 'rejoin' 2 @('soak: NOT JUDGED, nothing was played: the game was open to the user.s Steam friends during the first look, and was closed at once')
		Test-Run 'Steam on and a lobby in the middle: the game is closed, not judged' 'onlobby' 1 'rejoin' 2 ($wasOpen + 'hosting=0 lobby=1', 'Steam friends during (?!the end)')
		Test-Run 'Steam on and a lobby only at the end: the game is closed, not judged' 'onendlobby' 0.3 'rejoin' 2 ($wasOpen + 'during the end') 1
		Test-Run 'Steam left alone and a lobby all the same: the game is closed, not judged' 'lobby' 1 'rejoin' 2 ($wasOpen + 'hosting=0 lobby=1', 'Steam friends during (?!the end)')
		Test-Run 'the log says hosting though the status does not: the game is closed, not judged' 'hosts' 1 'session' 2 ($wasOpen + 'its log says .*Session: hosting', 'Steam friends during (?!the end)') 1
		Test-Run 'Steam on and a lobby made and left before the run reads the log: the game is closed at the end, not judged' 'onearly' 0.3 'rejoin' 2 ($wasOpen + 'during the end', 'hosting lobby 5') 1
		Test-Run 'a status that is not said: FAIL, and nobody says the game was open' 'onstatus' 0.3 'rejoin' 1 @('the game did not say its status during') 1
		Test-Run 'achievements open only at the end: not judged' 'onendawards' 0.3 'rejoin' 2 @('soak: NOT JUDGED, achievements were not kept from the user', 'awards=on asked=0 exit=0', 'during the end') 1
		Test-Run 'a game that dies as its achievements are asked after a load: FAIL, not "not judged"' 'loaddies' 1 'save' 1 @('the game ended by itself') 1
		Test-Run 'achievements open again after a load: not judged' 'awardsload' 1 'save' 2 @('soak: NOT JUDGED, achievements were not kept from the user', "awards=on asked=0 exit=0.*exit=1'\s*[\r\n]") 1
		Test-Run 'a planted leak of memory: FAIL' 'leak' 3.5 'rejoin,weather' 1 @('FAIL  memory in use')
		Test-Run 'more asked for at each load than the plain game does: FAIL' 'loadleak' 3 'save' 1 @('FAIL  memory asked for') 1
		Test-Run 'nearly nothing left for the game to ask for: the run ends' 'none' 1 'rejoin' 2 @('soak: NOT JUDGED, this PC.s limit', 'Windows has only 1000 MB left') 1 'commit'
		Test-Run 'a full graphics card: the run ends, naming the card' 'none' 1 'rejoin' 2 @('soak: NOT JUDGED, this PC.s limit', '500 MB of the graphics card is free') 1 'card'
		Test-Run 'a graphics device lost on a full card: this PC''s limit, not judged' 'lost' 2 'rejoin,weather' 2 @('soak: NOT JUDGED, this PC.s limit', 'lost its graphics device, with 500 MB') 2 'cardlost'
		Test-Run 'a graphics device lost with room on the card: FAIL' 'lost' 2 'rejoin,weather' 1 @('no longer answers|the game hangs')
		Test-Run 'the random encounters stay off: not judged' 'encoff' 0.2 'rejoin' 2 @('soak: NOT JUDGED, the game.s random encounters were not on', 'switch=0 .*eventSwitch=1') 1
		Test-Run 'only the couriers'' switch stays off: not judged' 'evoff' 0.2 'rejoin' 2 @('soak: NOT JUDGED, the game.s random encounters were not on', 'switch=1 .*eventSwitch=0') 1
		Test-Run 'a load that brings them off for good: not judged' 'encload' 1 'save' 2 @('the game.s random encounters are on: switch=1', 'soak: NOT JUDGED, the game.s random encounters were not on') 1
		Test-Run 'a build that does not know the encounters: not judged' 'noenc' 0.2 'rejoin' 2 @('soak: NOT JUDGED, the game.s random encounters were not on', 'unknown command encounters') 1
		Test-Run 'a planted leak of handles: FAIL' 'handles' 3.5 'rejoin,weather' 1 @('FAIL  handles')
		Test-Run 'a planted stall: the run ends, naming the frame' 'stall' 2 'rejoin,weather' 1 @('a frame of 1[0-9]{3} ms', 'the last actions')
		Test-Run 'a planted hang: the run ends' 'hang' 2 'rejoin,weather' 1 @('no longer answers|the game hangs')
		Test-Run 'a game that ends by itself: the run ends' 'crash' 2 'rejoin,weather' 1 @('the game ended by itself|no longer answers')
		Test-Run 'a planted red line: the run ends' 'red' 2 'rejoin,weather' 1 @('a red line in the game.s log', 'a planted error')
		Test-Run 'the storm: PASS, and seen' 'none' 1.2 'storm' 0 @('soak: PASS', 'coverage: storm [1-9]', 'who left while we were in are out of the session', 'seen: our player is home again', 'are here again after \d rounds at once') 1
		Test-Run 'arrows at once: PASS, and counted' 'none' 1 'arrows' 0 @('soak: PASS', 'coverage: arrows [1-9]', 'arrows at once: [1-9]\d* shot in \d+ bursts, [1-9]\d* stuck, [1-9]\d* of them while another') 1
		Test-Run 'arrows that never stick: FAIL' 'bounce' 0.5 'arrows' 1 @('arrows did not take effect') 1
		Test-Run 'a build that does not count what stuck: FAIL' 'uncounted' 0.5 'arrows' 1 @('arrows did not take effect') 1
		Test-Run 'a planted stale entry: the run ends' 'stale' 2 'rejoin,weather' 1 @('a red line in the game.s log', 'STALE ENTRY LEFT')
		Test-Run 'a stale entry only counted: the run ends at the quiet point' 'staleleft' 1 'rejoin' 1 @('after the last friend left: .*stale entries left=1') 1
		Test-Run 'one given and never freed: the run ends at the quiet point' 'lostcount' 1 'rejoin' 1 @('after the last friend left: .*actors given and never freed=1') 1
		Test-Run 'a copy left behind: the run ends at the quiet point' 'leftover' 3 'rejoin,crash' 1 @('after the last friend left: .*stand-ins=1')
		Test-Run 'an action that never lands: FAIL' 'deaf' 1 'rejoin,weather' 1 @('weather did not take effect', 'weather was tried \d+ times and never took effect')
		Test-Run 'a counter the game no longer says: FAIL' 'renamed' 1 'rejoin' 1 @('stand-ins leaving is not in the reply') 1
		Test-Run 'frames that get longer and longer: FAIL' 'creep' 4 'rejoin' 1 @('FAIL  frame time') 1
		Test-Run 'a warning over and over: FAIL' 'spam' 0.6 'rejoin' 1 @('FAIL  a warning \d+ times') 1
		Test-Run 'a save that was there changed: FAIL' 'vandal' 0.3 'rejoin' 1 @('FAIL  a save that was there changed: Mine.ess') 1 '' 'not mine any more'
		Test-Run 'the server''s memory growing: FAIL' 'none' 3.5 'rejoin' 1 @('FAIL  server memory') 1 'servermem'
		Test-Run 'the server gone: the run ends' 'none' 1 'rejoin' 1 @('FAIL  the server ended') 1 'server'
		Test-Run 'a bot gone by itself: the run ends' 'none' 1 'rejoin' 1 @('FAIL  a friend.s bot ended by itself') 1 'bot'
		Test-Run 'friends that do nothing: every action missed' 'none' 1.2 'rejoin,burst,crash,session' 1 @('rejoin was tried \d+ times and never', 'burst was tried \d+ times and never', 'crash was tried \d+ times and never', 'session was tried \d+ times and never') 4 'deaf'
		Test-Run 'the clock kept by a friend after our game left and came back: PASS' 'none' 1.2 'session,weather' 0 @('soak: PASS', 'weather changes seen: \d+ while our game kept the clock, ([3-9]|[1-9]\d+) while a friend did; 0 skipped', 'keeps the clock \(player \d+, longest in\)', "seen: it is \d+ o.clock, as there") 6
		Test-Run 'a busy NPC is asked again: PASS, each refusal said with its state' 'busy' 0.8 'talk' 0 @('soak: PASS', 'refused or passed over our player.s use of the NPC 2 times first', 'not taken: talk .*try 1: 0001347A combat=0 .*fade=0 scene=000F2D3C') 1
		Test-Run 'an NPC that never talks: FAIL' 'never' 0.8 'talk' 1 @('talk did not take effect', 'not taken: talk .*try 3') 1
		Test-Run 'an NPC sitting down is waited for: PASS, said with its state' 'sitting' 0.8 'talk' 0 @('soak: PASS', 'waited for: combat=0 .*sit=2', 'talks with it after, once it was at rest') 1
		Test-Run 'an NPC that began to sit as it was used is asked again: PASS' 'slips' 0.8 'talk' 0 @('soak: PASS', 'passed over our player.s use of the NPC 1 times first', 'not taken: talk .*try 1: nothing came, .*sit=2') 1
		Test-Run 'an NPC at rest and no talk: FAIL, though the next use opens it' 'silent' 0.8 'talk' 1 @('FAIL  a use of 0001347A at rest opened nothing in 12 s: before combat=0 .*sit=3; after combat=0 .*sit=3', 'used once more: the talk came', 'talk did not take effect') 1
		Test-Run 'an NPC that never comes to rest: FAIL' 'restless' 0.8 'talk' 1 @('talk did not take effect', 'waited for: ') 1
		Test-Run 'a new horse killed for the death of the one whose id it got: FAIL' 'reborn' 0.8 'talk' 1 @('FAIL  a new NPC of our own was killed') 1
		# The checks that look for something bad must have looked at something.
		Test-Run 'a log in another shape: FAIL, not "no red lines"' 'mute' 1 'rejoin' 1 @('gained no line it could read') 1
		Test-Run 'a tick count that stands still: FAIL, not "no long frame"' 'frozen' 1 'rejoin' 1 @('counted no frame') 1
		Test-Run 'copies never counted, even with friends in: FAIL, not "none left behind"' 'blind' 0.3 'rejoin' 1 @('never counted above 0.*stand-ins') 1
		Test-Run 'a game that goes down after the last cycle: FAIL' 'endcrash' 0.2 'rejoin' 1 @('the game was down at the end') 1
		Test-Run 'a server that goes down after the last cycle: FAIL' 'none' 0.2 'rejoin' 1 @('the server was down at the end') 1 'serverend'
		Test-Run 'a red line after the last cycle: FAIL' 'endred' 0.2 'rejoin' 1 @('a red line in the game.s log as the run ended') 1
		Test-Run 'a command the game refuses: FAIL' 'refuses' 0.2 'weather' 1 @('the game refused a command') 1
		Test-Run 'deleted copies that stay in memory: the run ends at the quiet point' 'unfreed' 0.3 'rejoin' 1 @('after the last friend left: .*stand-ins not freed=[1-9]') 1
		Test-Run 'no copy ever given to the game to free: FAIL, not "none left"' 'ungiven' 0.3 'rejoin' 1 @('never counted above 0.*stand-ins not freed') 1
		Test-Run 'a build that does not say what it gave: FAIL' 'keeps' 0.3 'rejoin' 1 @('actors not freed is not in the reply') 1
		Test-Run 'the same build, its deleted copies only counted: PASS once a load freed them' 'keeps' 1 'rejoin,save' 0 @('soak: PASS', 'at the quiet points .*[1-9]') 2 '' 'mine' -CountUnfreed
		Test-Run 'only counted, and no load frees them: FAIL' 'unfreed' 1 'rejoin,save' 1 @('deleted stand-ins and the game freed none') 2 '' 'mine' -CountUnfreed
		Test-Run 'saves that grow: FAIL' 'saves' 1.5 'save' 1 @('FAIL  save size') 3
	} finally { Remove-Item -Recurse -Force $base -ErrorAction SilentlyContinue }
}

Write-Host ''
if ($failed) { Write-Host "soak-selftest: $failed of $cases cases failed" -ForegroundColor Red; exit 1 }
Write-Host "soak-selftest: all $cases cases came out as they should" -ForegroundColor Green
exit 0
