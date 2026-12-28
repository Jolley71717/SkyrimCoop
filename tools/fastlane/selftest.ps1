# The fast lane's runner tested against a faked game: no game is started. A small TCP server here speaks the game's dev
# channel (auth <token>, then a line a command, one line back) well enough for the runner: `where`, `session status |
# join | leave`, `log path | flush` (a log file of its own, with the hello line a join writes), `describe` (a player, a
# stand-in, a horse by name:), `lookat`, `pickinfo`, `console`, `swim find`, `ride order` and `standins`. Its stand-in's
# fields are set from the lane itself with `dev 'fake set <field> <value>'`, its 3D's walk with `dev 'fake smooth
# good|back|still'` (each describe moves it 10 units on, or now and then 30 back), its going after n reads with `dev 'fake gone
# <n>'`, the game's own end with `dev 'fake crash'` and whether lookat brings the crosshair on with `dev 'fake aim on|off'`.
# `dev 'fake body <ms>:<field>=<value>,...;<ms>:...'` plays fields over time from its first describe on (gone=1: no such
# reference), a describe answered each `fake pace <ms>`. `fake ground <answer>` is what `ground clear` says from then on,
# `fake walker <n>` puts someone on the way for its next n answers.
# The server and the bot are the real ones (build them first: xmake build -j 4 SkyrimCoopServer SkyrimCoopBot).
#
#   tools\fastlane\selftest.ps1 [-Mode releasedbg] [-ReadOnly]
#
# -ReadOnly: only the cases that read a lane (-Check): no server, no bot, no build needed. The Linux tests run those.
#
# Exit code: 0 when every case came out as it should, 1 when one did not.
[CmdletBinding()]
param([string]$Mode = 'releasedbg', [switch]$ReadOnly)

$ErrorActionPreference = 'Stop'
$runner = Join-Path $PSScriptRoot 'fastlane.ps1'

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;

public class FakeSkyrimGame
{
	TcpListener listener;
	Thread thread;
	string token, logPath;
	public string LogPath { get { return logPath; } }
	public volatile bool crashed;  // from the next command on it answers nothing and takes no connection
	bool joined, aim = true;
	public bool menu;
	int blows, fallsAt, steps;  // presses of the attack trigger; how many of them the foe (0001348A) takes (fake foe <n>); walks begun
	int quick, alone;  // presses that were no draw of a bow; after so many questions (fake blows) it falls by itself (fake alone <n>)
	bool misses, deletes, lying, deaf, early;  // nothing hurts it; it is gone right after its death was seen; no session counts arrows; it falls as the bow is drawn
	List<System.Diagnostics.Stopwatch> drawn = new List<System.Diagnostics.Stopwatch>();
	int Arrows() { int n = 0; foreach (var d in drawn) { if (d.ElapsedMilliseconds >= 1400) { n++; } } return n; }
	int Struck() { int n = quick; foreach (var d in drawn) { if (d.ElapsedMilliseconds >= 1900) { n++; } } return misses ? 0 : n; }  // an arrow flies for half a second
	bool Fell() { return (fallsAt > 0 && Struck() >= fallsAt) || (alone < 0) || (early && drawn.Count > 0); }
	int looks, onces;  // onces: how often `fake once` came
	string smooth = "good";
	int reads, goneIn;
	bool gone;
	string[] body = null;
	int pace = 0;
	string ground = "clear=1 points=3 rays=21";
	int walkers = 0;
	System.Diagnostics.Stopwatch played;
	string[] jump = null;  // charState:driver a reading, then as set
	int jumpAt;
	double x3d = 1000, y3d = 2000;
	public Dictionary<string, string> standIn = new Dictionary<string, string>();
	public List<string> heard = new List<string>();
	public int Port { get { return ((IPEndPoint)listener.LocalEndpoint).Port; } }

	public FakeSkyrimGame(string token, string logPath)
	{
		this.token = token;
		this.logPath = logPath;
		standIn["3d"] = "1"; standIn["charState"] = "0"; standIn["swimming"] = "0"; standIn["inWater"] = "0";
		standIn["driver"] = "engine"; standIn["mounted"] = "0"; standIn["airborne"] = "0"; standIn["heading"] = "0";
		Restart();
		listener = new TcpListener(IPAddress.Loopback, 0);
		listener.Start();
		thread = new Thread(Serve);
		thread.IsBackground = true;
		thread.Start();
	}

	public void Calm() { walks = 0; strolls = false; }
	public void Restart() { File.WriteAllText(logPath, "SkyrimCoop log (fake)\n" + steam + "\n"); }  // a log of its own, as each start has

	public void Stop() { try { listener.Stop(); } catch { } }

	void Log(string line) { lock (this) { File.AppendAllText(logPath, line + "\n"); } }

	void Serve()
	{
		while (true) {
			TcpClient client;
			try { client = listener.AcceptTcpClient(); } catch { return; }
			try {
				using (client) {
					var stream = client.GetStream();
					stream.ReadTimeout = 15000;  // as src/DevChannel.cpp: a client quiet for 15 s is hung up on
					var reader = new StreamReader(stream, Encoding.ASCII);
					var writer = new StreamWriter(stream, Encoding.ASCII);
					writer.NewLine = "\n";
					writer.AutoFlush = true;
					var first = reader.ReadLine();
					if (crashed) { continue; }
					if (first != "auth " + token) { writer.WriteLine("error: bad token"); continue; }
					writer.WriteLine("ok");
					string line;
					while ((line = reader.ReadLine()) != null) {
						if (crashed) { break; }
						lock (heard) { heard.Add(line); }
						if (line.Trim().StartsWith("fake restart")) {  // gone, and another game is up: its token, its log, and what it answers of achievements
							token = Guid.NewGuid().ToString("N"); File.WriteAllText(tokenFile, token);
							if (line.Contains(" ")  && line.Trim().Length > 13) { awards = line.Trim().Substring(13); }
							joined = false; Restart(); break;
						}
						if (line.Trim() == "fake once") { onces++; break; }  // ran, and the channel is gone before its answer
						writer.WriteLine(Answer(line.Trim()));
					}
				}
			} catch { }
		}
	}

	public System.Diagnostics.Process process;  // what the lane takes for the game's process: qqq ends it
	public string goodbye = "";  // what follows "ended, the game quits" as it goes; null: it says nothing of its session
	public string quitLine = "";  // one more line its log has at the quit
	public string skseLog, lastWords = "";      // SKSE's log, and what it says as the game ends
	public string life = "0";    // our player's life state
	public string encounter = "none", menus = "HUD_Menu", talk = "none";  // the encounter that runs, the menus open, the talk's NPC
	public string steam = "Steam: left alone (bSteam = false)", awards = "awards=off asked=1 exit=1 stopped=0";  // what its log says of Steam as it starts; what keeps awards off answers
	public string tokenFile = "";  // where a game started again writes the token of its own
	public bool   oldBuild, stuckSwitch;  // no `encounters` command; WEEnabled stays 1
	public bool   namesAll;  // a build that takes a quest that never started for one that runs, as one of ours did
	public string saves = "", savedWith = "";  // where its console save writes
	public const string ROAD = "cell=00000000 world=0000003C pos=(1000.0,2000.0,-50.0)", INN = "cell=000133C6 world=00000000 pos=(1.0,2.0,0.0)";
	public string here = ROAD;  // where our player is, as `where` says it; "" is the main menu
	string        next = null;  // where the next console coc or cow leads (fake leads), once; without it a coc leads to the inn, a cow to the road
	string        weOn = "1", wiOn = "1";
	public string Switches { get { return weOn + " " + wiOn; } }
	bool   reused;        // FF000801 is a base form now
	int    busy;          // so many answers to session status come too late (fake busy)
	// somebody who can be put at a place (fake walks <n>: after each of the next n movetos it stands elsewhere; -1 always)
	double hx = 5000, hy = 5000, hz = 0, ha = 0;
	int    walks;
	bool   strolls;  // it walks home, 84 units a look, until what it can carry has changed (fake strolls)
	string missing = "";  // a reference the game does not hold (fake missing)

	static string F(double v) { return v.ToString("0.0", CultureInfo.InvariantCulture); }

	// The quests behind WEEnabled as a game holds them, by their flags: most never started (the start-game flag 0x10 clear, the
	// enabled flag 0x1 clear), one was stopped, and `encounter` runs.
	string Encounters()
	{
		var flags = new SortedDictionary<string, int>(StringComparer.Ordinal) { { "WERJ02", 0 }, { "WERoad03", 0 }, { "WERoad05", 0x100 }, { "WEDL01", 0x80 } };
		if (encounter != "none") { flags[encounter] = 0x1; }
		var runs = new List<string>();
		foreach (var q in flags) { if (namesAll || (q.Value & 0x1) != 0) { runs.Add(q.Key); } }
		return (runs.Count == 0 ? "none" : string.Join(",", runs)) + " of=" + flags.Count;
	}

	string StandIn()
	{
		reads++;
		if (smooth == "good") { y3d += 10; }
		else if (smooth == "back") { y3d += (reads % 8 == 0) ? -30 : 10; }
		if (goneIn > 0 && --goneIn == 0) { gone = true; }
		if (gone) { return "what=standin found=0"; }
		if (pace > 0) { Thread.Sleep(pace); }
		if (body != null) {
			if (played == null) { played = System.Diagnostics.Stopwatch.StartNew(); }
			foreach (var at in body) {
				var cut = at.IndexOf(':');
				if (played.ElapsedMilliseconds < int.Parse(at.Substring(0, cut))) { break; }
				foreach (var set in at.Substring(cut + 1).Split(',')) { var kv = set.Split('='); standIn[kv[0]] = kv[1]; }
			}
			if (standIn.ContainsKey("gone") && standIn["gone"] == "1") { return "what=standin found=0"; }
		}
		var sb = new StringBuilder("what=standin found=1 id=FF000801 x=" + F(x3d) + " y=" + F(y3d) + " z=0.0 3dx=" + F(x3d) + " 3dy=" + F(y3d) + " 3dz=0.0");
		if (jump != null) { var now = jump[Math.Min(jumpAt++, jump.Length - 1)].Split(':'); standIn["charState"] = now[0]; standIn["driver"] = now[1]; }
		foreach (var kv in standIn) { sb.Append(" " + kv.Key + "=" + kv.Value); }
		return sb.ToString();
	}

	string Answer(string c)
	{
		var w = c.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
		if (w.Length == 0) { return "error: empty"; }
		switch (w[0]) {
		case "where":
			if (here == "") { return "not in world menus=Main_Menu modal=0"; }
			return here + " heading=0 flags=0 menus=" + menus + " modal=0";
		case "encounters":
			if (oldBuild) { return "error: unknown command (encounters)"; }
			return "switch=" + weOn + " running=" + Encounters() + " eventSwitch=" + wiOn + " events=none ofEvents=20 talk=" + talk;
		case "session":
			if (busy > 0 && w.Length == 2 && w[1] == "status") { busy--; return "error: timed out waiting for the game's main thread (fake)"; }
			if (w.Length == 1 || w[1] == "status") { return "role=" + (joined ? "friend connection=up welcomed=1 player=1" : "none connection=down welcomed=0 player=0") + " steamPath=none"; }
			if (w[1] == "leave") { joined = false; Log("Session: left"); return "left role=none"; }
			if (w[1] == "join" && w.Length == 3) {
				if (joined) { return "error: in a session already: session leave first"; }
				joined = true;
				Log("Session: joining an address over UDP");
				Log("Session: said hello (3 plugins, load order 1234ABCD)");
				Log("Session: in the session as player 1");
				return "joining role=friend connection=connecting";
			}
			if (w.Length == 3 && w[1] == "here" && !oldBuild) { return "here " + w[2]; }
			return "error: usage: session [host | join <host[:port]> | leave | status]";
		case "keeps":
			return c == "keeps awards off" ? awards : "error: usage";
		case "newgame":
			return "room=closed members=0 opening=0 inWorld=" + (menu ? "0 mainMenu=1" : "1 mainMenu=0");
		case "log":
			if (w.Length == 2 && w[1] == "path") { return logPath; }
			if (w.Length == 2 && w[1] == "flush") { return "flushed"; }
			return "error: usage: log [path | flush]";
		case "fake":
			if (w.Length == 4 && w[1] == "set") { standIn[w[2]] = w[3].Replace('_', ' '); return "set"; }
			if (w.Length == 3 && w[1] == "reused") { reused = w[2] == "on"; return "reused " + w[2]; }
			if (w.Length == 3 && w[1] == "body") { body = w[2] == "off" ? null : w[2].Split(';'); played = null; standIn.Remove("gone"); return "body"; }
			if (w.Length == 3 && w[1] == "pace") { pace = int.Parse(w[2]); return "pace " + pace; }
			if (w.Length == 3 && w[1] == "walker") { walkers = int.Parse(w[2]); return "walker"; }
			if (w.Length >= 3 && w[1] == "ground") { ground = c.Substring(c.IndexOf("ground ") + 7); return "ground"; }
			if (w.Length == 3 && w[1] == "smooth") { smooth = w[2]; return "smooth " + smooth; }
			if (w.Length == 3 && w[1] == "jump") { jump = w[2] == "off" ? null : w[2].Split(','); jumpAt = 0; return "jump"; }
			if (w.Length == 3 && w[1] == "aim") { aim = w[2] == "on"; looks = 0; return "aim " + w[2]; }
			if (w.Length >= 3 && w[1] == "awards") { awards = c.Substring(c.IndexOf("awards ") + 7); return "awards"; }
			if (w.Length == 3 && w[1] == "foe") { fallsAt = int.Parse(w[2]); blows = steps = quick = alone = 0; misses = deletes = lying = deaf = early = false; drawn.Clear(); hx = 5000; hy = 5000; hz = 0; return "foe"; }
			if (w.Length == 2 && w[1] == "blows") { if (alone > 0 && --alone == 0) { alone = -1; } return "blows=" + blows + " steps=" + steps + " fell=" + (Fell() ? 1 : 0); }
			if (w.Length == 3 && w[1] == "alone") { alone = int.Parse(w[2]); return "alone"; }
			if (w.Length == 2 && w[1] == "misses") { misses = true; return "misses"; }
			if (w.Length == 2 && w[1] == "deletes") { deletes = true; return "deletes"; }
			if (w.Length == 2 && w[1] == "deaf") { deaf = true; return "deaf"; }
			if (w.Length == 2 && w[1] == "early") { early = true; return "early"; }
			if (w.Length == 3 && w[1] == "life") { life = w[2]; return "ok"; }
			if (w.Length >= 3 && w[1] == "log") { Log(c.Substring(c.IndexOf("log ") + 4)); return "logged"; }
			if (w.Length == 3 && w[1] == "gone") { goneIn = int.Parse(w[2]); gone = false; return "gone in " + w[2]; }
			if (w.Length >= 3 && w[1] == "leads") { next = c.Substring(c.IndexOf("leads ") + 6); return "leads"; }
			if (w.Length == 3 && w[1] == "busy") { busy = int.Parse(w[2]); return "busy"; }
			if (w.Length == 2 && w[1] == "menu") { here = ""; return "menu"; }
			if (w.Length == 2 && w[1] == "strolls") { strolls = true; return "strolls"; }
			if (w.Length == 3 && w[1] == "walks") { walks = int.Parse(w[2]); return "walks"; }
			if (w.Length == 3 && w[1] == "missing") { missing = w[2]; return "missing"; }
			if (w.Length == 2 && w[1] == "crash") { crashed = true; return "crashing"; }
			if (w.Length == 2 && w[1] == "onces") { return "onces=" + onces; }
			return "error: fake set <field> <value> | fake smooth good|back|still | fake aim on|off | fake log <line>";
		case "describe":
			if (w.Length < 2) { return "error: usage"; }
			var what = c.Substring(9).Trim().ToLowerInvariant();
			if (what == "player" || what == "14" || what == "00000014") { return "what=player found=1 id=00000014 3d=1 x=1000.0 y=2000.0 z=-50.0 charState=0 driver=engine life=" + life; }
			if (what == "1348a") { what = "0001348a"; }
			if (what == "0001348a" && lying) { return "what=" + what + " found=0"; }
			if (what == "0001348a") { if (deletes && Fell()) { lying = true; } if (strolls) { hx -= 84; } return "what=ref found=1 id=0001348A x=" + F(hx) + " y=" + F(hy) + " z=" + F(hz) + " rz=" + F(ha) + " 3d=1 dead=" + (Fell() ? 1 : 0) + " health=" + (100 - Struck()); }
			if (what == "ff000801" && reused) { return "what=base found=1 id=FF000801 face=58E81D07 charState=0"; }
			if (what == "standin" || what == "standin 2" || what == "ff000801") { return StandIn(); }
			if (what == "name:horse" || what == "1abcd" || what == "0001abcd") { return "what=name found=1 id=0001ABCD 3d=1 rider=none mounted=0"; }
			return "what=" + what + " found=0";
		case "walkto":
			if (w.Length == 1) { return "not walking; last: arrived"; }
			if (w[1] == "0001348A") { steps++; hx = 1060; hy = 2000; hz = -50; return "walking"; }  // it is the foe that comes here
			return w[1] == "stop" ? "stopped; last: arrived" : "error: no such reference";
		case "pathto": return "stopped";
		case "shots": return "shots active=" + (deaf ? 0 : 1) + " hooked=1/1 | ours seen=" + (7 + Arrows()) + " sent=7 byKind=- npc=3 dual=0 coalesced=2 dropped=1 notOurs=0";
		case "lookat":
			if (w.Length == 1) { return "looking off=" + (aim ? "0.4" : "40.0") + " pitchOff=-0.2 on=" + (aim ? 1 : 0); }
			if (w[1] == "0001348A") { return "looking at " + w[1]; }
			if (w.Length >= 2 && w[1] == "stop") { return "stopped looking"; }  // the view stays where it turned to
			if (w.Length >= 2 && (w[1] == "0001ABCD" || w[1] == "FF000801")) { looks++; return "looking at " + w[1]; }
			return "error: no such reference";
		case "pickinfo":
			if (w.Length != 2) { return "error: usage: pickinfo <refHex>"; }
			return "ref=" + w[1] + " loaded3D=1 player=150 pick: target=" + (aim && looks >= 2 ? w[1] : "none") + " targetActor=none grab=none hit=(0,0,0)";
		case "godmode": File.AppendAllText(Path.Combine(saves, "..", "godmode"), c + "\n"); return "godmode=" + (c == "godmode on" ? "1 was=0" : "0 was=1");
		case "use": menus = "ContainerMenu,HUD_Menu"; return "used";
		case "pad": if (c.StartsWith("pad trigger r ")) { blows++; if (w.Length > 4 && int.Parse(w[4]) >= 1400) { drawn.Add(System.Diagnostics.Stopwatch.StartNew()); } else { quick++; } } if (c == "pad button b" && menus != "HUD_Menu") { menus = "HUD_Menu"; File.AppendAllText(Path.Combine(saves, "..", "shut"), c + "\n"); } return "ok";
		case "savenow": if (c == "savenow off") { File.WriteAllText(Path.Combine(saves, "..", "savenow-off"), ""); return "autosaves as they were"; } File.WriteAllText(Path.Combine(saves, c == "savenow menu" || c == "savenow script" ? "Save7_0A.ess" : "Quicksave0.ess"), "save"); return "asked";
		case "console":
			if (c == "console qqq" && process != null) { File.AppendAllText(skseLog, lastWords + "\n"); if (joined && goodbye != null) { Log("Session: ended, the game quits" + goodbye); } if (quitLine != "") { Log(quitLine); } joined = false; crashed = true; File.WriteAllText(skseLog + ".end", ""); return "ran"; }
			if (c == "console set WEEnabled to 0" && !stuckSwitch) { weOn = "0"; }
			if (c == "console set WIEventsEnabled to 0") { wiOn = "0"; }
			if (c == "console set WEEnabled to 1") { weOn = "1"; }
			if (c == "console set WIEventsEnabled to 1") { wiOn = "1"; }
			if (c.StartsWith("console 0001348A.moveto player ") && w.Length == 6) {
				hx = 1000 + double.Parse(w[3], CultureInfo.InvariantCulture); hy = 2000 + double.Parse(w[4], CultureInfo.InvariantCulture); hz = -50 + double.Parse(w[5], CultureInfo.InvariantCulture);
				if (walks != 0) { if (walks > 0) { walks--; } hx -= 225; hy -= 38; }
			}
			if (c == "console 0001348A.modav carryweight -1") { strolls = false; }
			if (c.StartsWith("console 0001348A.setangle z ")) { ha = double.Parse(w[3], CultureInfo.InvariantCulture) - 360; }  // the same way, as the engine may say it
			if (w.Length == 3 && w[1] == "save") { savedWith = weOn; File.WriteAllText(Path.Combine(saves, w[2] + ".ess"), "save"); File.WriteAllText(Path.Combine(saves, w[2] + ".skse"), ""); File.WriteAllText(Path.Combine(saves, w[2] + ".ess.bak"), "the one before"); }
			if (w.Length > 1 && (w[1] == "coc" || w[1] == "cow")) {
				here = next ?? (w[1] == "coc" ? INN : ROAD); next = null;
				if (w[1] == "cow" && weOn == "1") { encounter = "WERoad03"; }  // the road's trigger box rolls one
			}
			return "ran";  // to any name, as the game does
		case "ref":
			if (w.Length == 2 && w[1] != missing) { return "ref=" + w[1] + " base=00012345"; }
			return "error: usage: ref <hex id of a reference loaded here>";  // the plugin's words (src/game/WorldObjects.cpp)
		case "standins":
			return "stand-ins moved by the engine";
		case "swim":
			return "spot=(1100,2300) depth=320 dist=320 radius=4096 looked=200 from=(1000,2000)";
		case "ground":
			if (w.Length > 1 && w[1] == "clear" && walkers > 0) { walkers--; return "clear=0 along=64 at=1300,2064,20 over=70 actor=1 ref=0001ABCD base=00012345"; }
			return w.Length > 1 && w[1] == "clear" ? ground : "path=1300,2000,-50 points=1 steepest=0";
		case "ride":
			return "horse id=0001ABCD base=00012345 loaded=1 dist=900";
		}
		return "error: unknown command " + w[0];
	}
}
'@

$work = Join-Path ([IO.Path]::GetTempPath()) ("skyrimcoop-fastlane-selftest-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $work | Out-Null
$tokenFile = Join-Path $work 'dev.token'
$token = [Guid]::NewGuid().ToString('N')
Set-Content -Path $tokenFile -Value $token -Encoding ascii
$game = New-Object FakeSkyrimGame($token, (Join-Path $work 'SkyrimCoop.log')); $game.tokenFile = $tokenFile
$env:SKYRIMCOOP_DEV_TOKEN = $tokenFile
# The faked game's Data folder: an archive of one file, 100 bytes long, whole; or cut off when a case wants it
$env:SKYRIMCOOP_DATA = Join-Path $work 'Data'; New-Item -ItemType Directory -Path $env:SKYRIMCOOP_DATA | Out-Null
function Write-Archive([int]$cut = 0) {
	$m = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter($m)
	foreach ($n in 0x00415342, 105, 36, 3, 1, 1, 2, 6, 0) { $w.Write([uint32]$n) }
	$w.Write([uint64]1); $w.Write([uint32]1); $w.Write((New-Object byte[] 12))
	$w.Write([byte]2); $w.Write([byte[]](97, 0)); $w.Write([uint64]2); $w.Write([uint32]100); $w.Write([uint32]85); $w.Write([Text.Encoding]::ASCII.GetBytes("a.nif`0")); $w.Write((New-Object byte[] 100)); $w.Flush()
	[IO.File]::WriteAllBytes((Join-Path $env:SKYRIMCOOP_DATA 'one.bsa'), [byte[]]$m.ToArray()[0..($m.Length - 1 - $cut)])
}
Write-Archive
# the second game of a lane with two, with a token of its own
$token2File = Join-Path $work 'dev2.token'
$token2 = [Guid]::NewGuid().ToString('N')
Set-Content -Path $token2File -Value $token2 -Encoding ascii
$game2 = New-Object FakeSkyrimGame($token2, (Join-Path $work 'SkyrimCoop2.log'))
$env:SKYRIMCOOP_DEV_TOKEN2 = $token2File
$env:SKYRIMCOOP_DEV_PORT2 = "$($game2.Port)"

function Write-Lane([string]$name, [string]$text) {
	$p = Join-Path $work "$name.lane"
	Set-Content -Path $p -Value $text -Encoding ascii
	return $p
}

$failed = 0
$cases = 0
$shell = (Get-Process -Id $PID).Path  # this one's own: Windows PowerShell, or pwsh on Linux
# One case: the runner on a lane, its exit code and lines its output must (and must not) hold.
function Test-Case([string]$name, [string[]]$argv, [int]$code, [string[]]$has = @(), [string[]]$hasNot = @(), [int]$devPort = 0) {
	if ($ReadOnly -and $argv -notcontains '-Check') { return }
	$script:cases++
	$env:SKYRIMCOOP_DEV_PORT = if ($devPort) { "$devPort" } else { "$($game.Port)" }
	$out = & $shell -NoProfile -ExecutionPolicy Bypass -File $runner @argv -Mode $Mode 2>&1 | Out-String
	$got = $LASTEXITCODE
	$why = @()
	if ($got -ne $code) { $why += "exit $got, wanted $code" }
	foreach ($h in $has) { if ($out -notmatch $h) { $why += "no line matching /$h/" } }
	foreach ($h in $hasNot) { if ($out -match $h) { $why += "a line matching /$h/" } }
	if ($why) {
		$script:failed++
		Write-Host "FAIL  $name`: $($why -join '; ')" -ForegroundColor Red
		Write-Host ($out -split "`r?`n" | ForEach-Object { "      | $_" } | Out-String)
	} else {
		Write-Host "ok    $name"
	}
}

try {
	# Every lane in tools/fastlane reads.
	foreach ($lane in Get-ChildItem $PSScriptRoot -Filter *.lane) {
		Test-Case "the lane $($lane.Name) reads (-Check)" @($lane.FullName, '-Check') 0 @('lane ', 'steps')
	}

	# A lane that does not read: exit 2, saying where.
	$bad = Write-Lane 'bad' @"
title a lane that does not read
step one
expect engine 14 3d ==
frobnicate the game
"@
	Test-Case 'a lane that does not read is exit 2' @($bad, '-Check') 2 @('does not read')
	$blank = Write-Lane 'blank' "title a value swallowed as the lane was written`nstep one`nneed game`ndev drops ref "
	Test-Case 'a dev line that ends in a blank is refused' @($blank, '-Check') 2 @('blank\.lane:4: a dev line ends in a blank')
	$whole = Write-Lane 'whole' "title the same with its value, and a label after two blanks`nstep one`nneed game`ndev drops ref 12345678`nexpect reply 'found=1'`ndev drops  -- what it says"
	Test-Case 'and one that does not is taken' @($whole, '-Check') 0
	$noline = Write-Lane 'noline' "title joins through a line it never cuts`nstep one`nneed game`ndev session join 127.0.0.1:`$LINE`nwait until game 'Drops: told' 5"
	Test-Case '$LINE in a lane with no line directive is refused' @($noline, '-Check') 2 @('\$LINE is set by no line before it')

	# fight and shoot: what does not read, and every end there is.
	foreach ($no in "fight 1348A until 'fake blows' 'fell=1'", "fight 1348A 601 until 'fake blows' 'fell=1'", "fight 1348A 30 until 'fake blows' 'x*'", "shoot 1348A,x 3 until 'fake blows' 'fell=1'", "shoot 1348A 61 until 'fake blows' 'fell=1'", "shoot 1348A 0 until 'fake blows' 'fell=1'", "shoot 1348A 2 within 1 until 'fake blows' 'fell=1'") {
		Test-Case "a line that does not read: $no" @((Write-Lane 'nofight' "title t`nstep one`nneed game`n$no"), '-Check') 2 @(' wants <ref>')
	}
	$fight = Write-Lane 'fight' @"
title a fight of our player's own
step won
need game
dev fake foe 6
fight BAD01,1348A 30 reach 200 until 'describe 1348A' ' dead=1' -- it falls
dev fake blows
expect reply 'blows=6 steps=1 ' -- by six blows, once we were there
step already
need game
fight 1348A 30 until 'describe 1348A' ' dead=1' -- it lies there
dev fake foe 1 -- not run
step time
need game
dev fake foe 0
fight 1348A 3 until 'fake blows' 'fell=1' -- it never falls
step down
need game
dev fake life 8
fight 1348A 30 until 'fake blows' 'fell=1' -- we fall
step shot
need game
dev fake life 0
dev fake foe 2
shoot 1348A 3 until 'fake blows' 'fell=1' -- the second arrow
step many
need game
dev fake foe 2
shoot BAD01,1348A 3 until 'fake blows' 'fell=1' -- the one who is there
step missed
need game
dev fake foe 9
shoot 1348A 1 until 'fake blows' 'fell=1' -- one is too few
step blind
need game
dev fake aim off
shoot 1348A 1 until 'fake blows' 'fell=1' -- it is never aimed at
step flown
need game
shoot BAD01,1348A 2 until 'fake blows' 'fell=1' -- none is aimed at
step nobody
need game
shoot BAD01,BAD02 2 within 3 until 'fake blows' 'fell=1' -- nobody is there
step last
need game
dev fake aim on
dev fake foe 0
"@
	# Each of these passed once with nothing of ours in it.
	$alone = Write-Lane 'alone' @"
title what falls by itself is no fight won
step walks
need game
dev fake foe 0
dev fake alone 2
fight 1348A 30 until 'fake blows' 'fell=1' -- it fell as we came
step misses
need game
dev fake foe 0
dev fake misses
dev fake alone 5
fight 1348A 30 until 'fake blows' 'fell=1' -- no blow hurt it
step early
need game
dev fake foe 0
dev fake early
shoot 1348A 2 until 'fake blows' 'fell=1' -- the bow was still drawn
step deaf
need game
dev fake foe 1
dev fake deaf
shoot 1348A 2 until 'fake blows' 'fell=1' -- nobody counts the arrow
step slow
need game
dev fake foe 9
shoot 1348A 5 within 3 until 'fake blows' 'fell=1' -- too late
step twice
need game
dev fake set swimming 1_swimming=told
set COPY 'describe standin' 'id=([0-9A-F]{8})'
expect engine `$COPY swimming == 1 -- it is said twice
step deleted
need game
dev fake set swimming 0
dev fake foe 1
dev fake deletes
fight 1348A 30 until 'fake blows' 'fell=1' -- one blow, and it is gone
step last
need game
dev fake foe 0
"@
	Test-Case 'fight and shoot: nothing of ours in it is a FAIL' @($alone) 1 @('FAIL +it fell as we came: it was so with no blow of ours that hurt anybody \(of 0\)', 'FAIL +no blow hurt it: it was so with no blow of ours that hurt anybody \(of [1-9]', 'FAIL +the bow was still drawn: it was so before an arrow of ours had left', 'FAIL +nobody counts the arrow: the game counts arrows in a session only', 'FAIL +too late: 3 s are over', 'FAIL +it is said twice: describe names swimming twice', 'PASS +one blow, and it is gone: after 1 blows, 1 of them')
	Test-Case 'fight and shoot: each ends, and says how' @($fight) 1 @('PASS +it falls: after 6 blows, 6 of them', 'PASS +by six blows', 'FAIL +it lies there: it was so before the first blow', 'FAIL +it never falls: 3 s are over after [1-9]', 'FAIL +we fall: our player is down', 'PASS +the second arrow: with arrow 2', 'PASS +the one who is there: with arrow 2', 'FAIL +none is aimed at: 2 draws, 0 arrows that left, changed nothing \(the view did not come onto it 2 times\)', 'FAIL +nobody is there: 3 s are over, 0 arrows', 'FAIL +one is too few: 1 draws, 1 arrows that left, changed nothing', 'FAIL +it is never aimed at: the view never came onto it in 5 s') @('> fake foe 1:')

	# No game (nothing on the dev channel's port): the bot and server checks run, the game's are SKIP, exit 0.
	$free = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0); $free.Start(); $nothing = $free.LocalEndpoint.Port; $free.Stop()
	$basic = Write-Lane 'basic' @"
title the bot and the server, the lines for the game skipped without one
step join
bot friend --radius 100 --seconds 6
wait until bot:friend 'welcomed as player ([0-9]+)' 15 -- the bot is welcomed
wait until server 'server: player [0-9]+ joined' 10 -- the server took it
need game
expect engine 14 3d == 1
step leave
expect exit bot:friend 0 -- the bot ended well
wait until server 'server: player [0-9]+ left' 10
"@
	Test-Case 'no game: the bot and server checks pass, the game lines SKIP: PARTIAL, exit 3' @($basic) 3 @('FASTLANE: PARTIAL', 'PASS.*the bot is welcomed', 'PASS.*the server took it', 'SKIP', 'no game', 'PASS.*the bot ended well') @('  FAIL  ') $nothing
	Test-Case '-NoGame with a game up: the same, asked for: exit 0' @($basic, '-NoGame') 0 @('FASTLANE: PARTIAL', 'PASS.*the bot is welcomed', 'SKIP', 'not looked for') @('  FAIL  ')

	# tell: a bot with --live 1 does it as it comes; a line it can't read, a bot that has gone and one that does not listen fail.
	$tell = Write-Lane 'tell' @"
title a bot told what to do as the lane goes
step one
bot friend --live 1 --radius 0 --seconds 30
wait until bot:friend 'welcomed as player ([0-9]+)' 15 -- the bot is welcomed
tell bot:friend goto 1000,2000,-50
expect bot:friend has 'do goto 1000 2000 -50' -- it goes
tell bot:friend quit
expect exit bot:friend 0 -- it ended well
step two
tell bot:friend stand -- told once gone
step three
bot other --live 1 --radius 0 --seconds 30
wait until bot:other 'welcomed as player ([0-9]+)' 15 -- the other is welcomed
tell bot:other fly -- no such verb
expect bot:other has 'welcomed' -- not run
"@
	Test-Case 'tell: done as it comes; a bot that has gone and a word it does not know: FAIL' @($tell, '-NoGame') 1 @('bot:friend> goto', 'PASS +it goes', 'PASS +it ended well', 'FAIL +told once gone: the bot is not there', 'FAIL +no such verb: refused ', '2 FAIL') @('PASS +not run')
	Test-Case 'tell: a bot without --live 1 is refused' @((Write-Lane 'deaf' "title a bot that does not listen`nstep one`nbot b --seconds 3`nwait until bot:b 'welcomed' 9`ntell bot:b stand"), '-Check') 2 @('tell wants a line above that starts b with --live 1')

	# A bot's getup with nothing to get up from is its exit code 6, so a lane can't pass on it; out of a knock and a seat it is 0.
	$getup = Write-Lane 'getup' @"
title a get-up that did nothing is said
step nothing
bot idle --seconds 3 --do 1:getup
wait until bot:idle 'error: getup refused' 15 -- the bot says so
expect exit bot:idle 0 -- and does not end well
step both
bot held --seconds 4 --do 1:sit:1341E:1338C;1.5:knock:push;2:getup
wait until bot:held 'do getup' 15
expect exit bot:held 0 -- up from both
"@
	Test-Case 'a getup with nothing to get up from: exit code 6, a FAIL; from a seat and a knock: 0' @($getup, '-NoGame') 1 @('PASS +the bot says so', 'FAIL +and does not end well: .*6', 'PASS +up from both')

	# The faked game: joined to the lane's server, its hash taken for the bot; engine, smooth, aim and press pass.
	$pass = Write-Lane 'pass' @"
title every kind of check against the faked game
step join
bot friend --radius 100 --seconds 8
wait until bot:friend 'welcomed as player ([0-9]+)' 15 -- the bot is welcomed
need game
dev 'fake log Players: player 2 joined (fake)' -- a line the faked game writes now
wait until game 'Players: player [0-9]+ joined' 5 -- the game said so
expect engine 14 3d == 1 -- the player drawn
set COPY 'describe standin' 'id=([0-9A-F]{8})' -- the stand-in
dev 'fake set charState 5'
expect engine `$COPY charState == 5 3 -- swimming state
expect engine `$COPY driver == engine -- moved by the engine
expect engine `$COPY driver ~ '^(engine|placed)$' -- a regex
dev 'fake smooth good'
expect smooth `$COPY 5 2 -- smooth
set HORSE 'ride order' 'horse id=([0-9A-F]{8})' -- a horse
aim name:horse 4 -- the crosshair onto it by name
press name:horse console 'activate' -- a press on it
expect reply '^ran$' -- the press ran
aim `$HORSE 4 -- by its id too
step leave
expect exit bot:friend 0 -- the bot ended well
"@
	Test-Case 'the faked game: engine, smooth, aim and press pass' @($pass) 0 @('the game joined: content hash 1234ABCD', 'PASS.*the game said so', 'PASS.*swimming state', 'PASS.*a regex', 'PASS.*smooth', 'PASS.*the crosshair onto it by name', 'PASS.*the press ran', 'PASS.*by its id too', 'PASS.*the bot ended well') @('  FAIL  ', '  SKIP  ')
	if ($ReadOnly) { } elseif (-not ($game.heard -contains 'session leave')) { $failed++; Write-Host 'FAIL  the runner took the game out of the session at the end: no session leave heard' -ForegroundColor Red } else { Write-Host 'ok    the runner took the faked game out of the session at the end' }
	$cases++

	# A lane from the main menu: the runner joins the game to nothing, the lane does; in a world it is not run.
	$menu = Write-Lane 'menu' @"
title from the main menu
menu
step one
need game
dev 'session join 127.0.0.1:`$PORT'
log HASH game 'load order ([0-9A-F]{8})' -- what the game said hello with
bot friend --content-hash `$HASH --seconds 3
wait until bot:friend 'welcomed as player ([0-9]+)' 15 -- the bot is welcomed
"@
	Test-Case 'a lane from the main menu, the game in a world: its lines SKIP, and that is no pass' @($menu) 2 @('not at its main menu', 'SKIP', 'NOTHING CHECKED') @('  FAIL  ')
	$game.menu = $true
	Test-Case 'a lane from the main menu: it joins the game itself' @($menu) 0 @('at its main menu', 'HASH = 1234ABCD', 'PASS.*the bot is welcomed') @('  FAIL  ', 'the game joined:')
	$game.menu = $false

	# Every script here that opens the developer channel itself asks the game first (lib.ps1, Get-GuardFault).
	foreach ($script in Get-ChildItem (Split-Path $PSScriptRoot) -Recurse -Filter *.ps1 | Where-Object { $_.Name -notin 'lib.ps1', 'selftest.ps1', 'soak-selftest.ps1' }) {
		$text = [IO.File]::ReadAllLines($script.FullName)
		$opens = @(0..($text.Count - 1) | Where-Object { $text[$_] -match '^[^#]*=\s*Open-Dev\b|^[^#]*\{\s*\$why = Open-Dev\b' })
		if (-not $opens.Count) { continue }
		$cases++
		$bare = @($opens | Where-Object { -not (($text[$_..([Math]::Min($_ + 4, $text.Count - 1))] -join "`n") -match '(?m)^[^#]*= Get-GuardFault ') })
		if ($bare.Count) { $failed++; Write-Host "FAIL  $($script.Name) opens the developer channel at line $($bare[0] + 1) and does not ask Get-GuardFault next" -ForegroundColor Red } else { Write-Host "ok    $($script.Name) asks what no test may do to the user, at each of its $($opens.Count) opening(s)" }
	}

	# What no test may do to the user: a game that is on Steam or gives achievements is not played, not even the way to the lane's place.
	if (-not $ReadOnly) {
		$mark = 'awards none -- it only looks at our player'
		$plain = Write-Lane 'guard' "title a lane that says nothing of achievements`nstep one`nneed game`nexpect engine 14 3d == 1 -- drawn"
		$marked = Write-Lane 'guard-marked' "title a lane that touches nothing`n$mark`nstep one`nneed game`nexpect engine 14 3d == 1 -- drawn"
		$okSteam = $game.steam; $okAwards = $game.awards; $unknown = 'error: unknown command keeps'
		$guards = @(
			@{ Name = 'both said'; Code = 0; Has = 'leaves Steam alone, and keeps achievements from the user' },
			@{ Name = 'Steam on'; Steam = 'Steam: ready (friend-1); flat path'; Has = "NOT JUDGED, nothing was played: this game is on Steam.*Steam: ready" },
			@{ Name = 'Steam on, a marked lane'; Lane = $marked; Steam = 'Steam: ready (friend-1); flat path'; Has = 'NOT JUDGED, nothing was played: this game is on Steam' },
			@{ Name = 'it hosted for Steam friends before'; Steam = "$okSteam`nSession: hosting (friends join through Steam, up to 4 players)"; Has = 'NOT JUDGED, nothing was played: this game is on Steam.*friends join through Steam' },
			@{ Name = 'it hosted on this PC before'; Code = 0; Steam = "$okSteam`nSession: hosting (this PC alone, up to 4 players)`nSession: hosting (direct UDP, up to 4 players)"; Has = 'PASS +drawn' },
			@{ Name = 'nothing said of Steam'; Steam = 'something else'; Has = "NOT JUDGED, nothing was played: the game's log does not say 'Steam: left alone" },
			@{ Name = 'achievements on'; Awards = 'awards=on asked=0 exit=0 stopped=0'; Has = 'NOT JUDGED, nothing was played: achievements are not kept' },
			@{ Name = 'an earlier build of the command, whose word means less'; Awards = 'awards=off asked=1'; Has = 'NOT JUDGED, nothing was played: achievements are not kept' },
			@{ Name = '... and a marked lane does not help it'; Lane = $marked; Awards = 'awards=off asked=1'; Has = 'NOT JUDGED, nothing was played: achievements are not kept' },
			@{ Name = 'a build with no such command'; Awards = $unknown; Has = 'NOT JUDGED, nothing was played: this build cannot keep achievements' },
			@{ Name = '... and a marked lane is played'; Code = 0; Lane = $marked; Awards = $unknown; Has = 'the lane touches nothing that gives an achievement' })
		foreach ($g in $guards) {
			$game.steam = if ($g.Steam) { $g.Steam } else { $okSteam }; $game.awards = if ($g.Awards) { $g.Awards } else { $okAwards }; $game.Restart(); $game.heard.Clear()
			$play = $null -ne $g.Code; $lane = if ($g.Lane) { $g.Lane } else { $plain }
			Test-Case "guard: $($g.Name)" (@($lane) + @(if (-not $play) { '-GoTo', 'cow Tamriel -4 -6' })) $(if ($play) { 0 } else { 4 }) @($g.Has) @(if (-not $play) { '  PASS  ', '  FAIL  ', 'step one' })
			$did = @($game.heard | Where-Object { $_ -match '^(console|session)' }); $cases++
			if ([bool]$did.Count -ne $play) { $failed++; Write-Host "FAIL  guard: $($g.Name): the game was $(if ($play) { 'asked nothing' } else { "told: $($did -join '; ')" })" -ForegroundColor Red } else { Write-Host "ok    guard: ... and $(if ($play) { 'then it is played' } else { 'the game was told to do nothing' })" }
		}
		$game.steam = $okSteam; $game.awards = $okAwards; $game.Restart()
		$onSteam = Write-Lane 'guard-host' "title it hosts for Steam friends`nstep one`nneed game`ndev 'fake log Session: hosting (friends join through Steam, up to 4 players)'`nexpect engine 14 3d == 1 -- not reached"
		$game.heard.Clear()
		Test-Case 'guard: the game hosts for Steam friends in the lane: out of the session at once' @($onSteam) 4 @('stopped: .*the game went on Steam') @('not reached')
		$cases++; $said = @($game.heard); $at = [array]::IndexOf($said, 'fake log Session: hosting (friends join through Steam, up to 4 players)')
		if ($at -lt 0 -or @($said | Select-Object -Skip $at | Select-Object -First 4) -notcontains 'session leave') { $failed++; Write-Host "FAIL  guard: no session leave right after it: $($said -join '; ')" -ForegroundColor Red } else { Write-Host 'ok    guard: ... and session leave came right after it' }
		foreach ($r in @(@('', 0, 'PASS +still there', 'the game was started again'), @(' awards=on asked=0 exit=0 stopped=0', 4, 'stopped: .*the game was started again: achievements are not kept', 'still there'))) {
			$again = Write-Lane 'guard-again' "title another game answers`nstep one`nneed game`nexpect engine 14 3d == 1 -- there`ndev 'fake restart$($r[0])'`nexpect reply '^error: the dev channel closed'`nexpect engine 14 3d == 1 -- still there"
			$game.Restart(); $game.awards = $okAwards; $game.heard.Clear()
			Test-Case "guard: the game is started again in the lane, achievements $(if ($r[1]) { 'on' } else { 'off' })" @($again) $r[1] @('PASS +there', $r[2]) @($r[3])
			$cases++; $n = @($game.heard | Where-Object { $_ -eq 'keeps awards off' }).Count
			if ($n -lt 2) { $failed++; Write-Host "FAIL  guard: the new game was not asked ($n)" -ForegroundColor Red } else { Write-Host 'ok    guard: ... and the new game was asked too' }
		}
		$game.awards = $okAwards; $game.Restart()
		$loads = Write-Lane 'guard-load' "title a load that opens them again`nstep one`nneed game`nexpect engine 14 3d == 1 -- before`ndev 'fake awards awards=on asked=0 exit=0 stopped=0'`ndev 'fake log Load: done'`nexpect engine 14 3d == 1 -- not reached"
		Test-Case 'guard: after a load achievements are no longer kept: the lane ends' @($loads) 4 @('PASS +before', 'stopped: .*after a load, achievements are not kept') @('not reached')
		$game.awards = $okAwards; $game.Restart()
	}
	Test-Case 'awards none with no reason is refused' @((Write-Lane 'awards-bare' "title a`nawards none`nstep one`nneed game`nexpect engine 14 3d == 1"), '-Check') 2 @('awards none wants its reason')
	Test-Case 'awards with another word is refused' @((Write-Lane 'awards-word' "title a`nawards some -- why`nstep one`nneed game`nexpect engine 14 3d == 1"), '-Check') 2 @('awards wants none')
	foreach ($gives in "dev console setstage MQ101 10", "dev console player.advskill onehanded 100", "dev 'console player.setlevel 50'", "dev console load SkyrimCoopLaneX") {
		Test-Case "awards none in a lane with '$gives' is refused" @((Write-Lane 'awards-gives' "title a`nawards none -- why`nstep one`nneed game`n$gives`nexpect engine 14 3d == 1"), '-Check') 2 @('awards none, but this can give one')
	}
	Test-Case 'awards none in a lane from the main menu is refused' @((Write-Lane 'awards-menu' "title a`nmenu`nawards none -- why`nstep one`nneed game`nexpect engine 14 3d == 1"), '-Check') 2 @('a lane from the main menu begins or loads a game')

	# A lane that hosts, on a game that can't keep it to this PC and has Steam: not begun, or the user's friends could come in.
	$hosting = Write-Lane 'hosting' @"
title hosts
step one
need game
dev session host
expect reply 'role=friend'
"@
	if (-not $ReadOnly) { $game.oldBuild = $true }
	Test-Case 'a lane that hosts, on a build that would open it to Steam friends: refused' @($hosting) 2 @("open it to the user's Steam friends", 'not begun') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.oldBuild = $false }
	Test-Case 'a lane that hosts, kept to this PC: it runs' @($hosting) 1 @('FAIL') @('not begun')

	# The line to the server: a bot through it is cut off for good while it is down, and one through it once it is up joins.
	$cut = Write-Lane 'line' @"
title the line to the server is cut and made again
step one
bot friend --server 127.0.0.1:`$LINE --radius 0 --seconds 60
wait until server 'server: player [0-9]+ joined' 15 -- in, through the line
line down
wait until server 'server: player [0-9]+ left' 45 -- cut off
line up
bot again --server 127.0.0.1:`$LINE --radius 0 --seconds 10
wait until server 'server: player [0-9]+ joined' 15 -- in once more
"@
	Test-Case 'line down cuts the game off, line up lets it in' @($cut, '-NoGame') 0 @('PASS.*in, through the line', 'PASS.*cut off', 'PASS.*in once more', 'packets passed') @('  FAIL  ')
	$anew = Write-Lane 'restart' @"
title the server is started anew
step one
bot friend --radius 0 --seconds 60
wait until server 'server: player [0-9]+ joined' 15 -- in the first one
stop bot:friend
restart server
bot again --radius 0 --seconds 10
wait until server 'server: player [0-9]+ joined' 15 -- in the second one
"@
	Test-Case 'restart server: another server at the same place' @($anew, '-NoGame') 0 @('PASS.*in the first one', 'killed and started anew', 'PASS.*in the second one') @('  FAIL  ')
	$badLine = Write-Lane 'line-unread' "title a line that is neither`nstep one`nline sideways"
	Test-Case 'line wants down or up' @($badLine, '-Check') 2 @('line wants down or up')

	$engineFail = Write-Lane 'engine-fail' @"
title an engine field that never comes is a FAIL
step one
need game
dev 'fake set charState 0'
set COPY 'describe standin' 'id=([0-9A-F]{8})'
expect engine `$COPY charState == 5 1 -- never swims
"@
	Test-Case 'an engine field that never comes: FAIL, exit 1' @($engineFail) 1 @('FAIL.*never swims', 'charState=0')

	$engineLate = Write-Lane 'engine-late' @"
title a field is read once more as its time is up
step one
need game
set COPY 'describe standin' 'id=([0-9A-F]{8})'
dev 'fake body 0:late=0;800:late=1;1700:late=2'
expect engine `$COPY late == 1 1 -- there after 0.8 s of 1
expect engine `$COPY late == 2 0 -- not there yet
dev 'fake body off'
"@
	Test-Case 'an engine field that comes in the last half second is seen, one that comes later is not' @($engineLate) 1 @('PASS.*there after 0.8 s of 1', 'FAIL.*not there yet')

	# has, none and count see a later step's lines (they once saw none after the first step, so every none passed).
	$window = Write-Lane 'window' @"
title a later step's log lines are seen, the step before's are not
step one
need game
dev 'fake log Early: a line of the first step'
step two
need game
dev 'fake log Late: a line of the second step'
wait 1
expect game has 'Late: ' -- has sees it
expect game count 'Late: ' == 1 -- count sees it once
expect game none 'Early: ' -- the first step's is outside
expect game none 'Late: ' -- none sees it
"@
	Test-Case 'has, none and count in a later step: its own lines and no others' @($window) 1 @('PASS.*has sees it', 'PASS.*count sees it once', 'PASS.*the first step.s is outside.*none in [1-9][0-9]* lines', 'FAIL.*none sees it')

	# A check that could pass on nothing is refused before anything starts (proof.ps1): one lane a rule, each with one fault,
	# and beside it the same lane with the proof put in, which reads.
	$refusals = @(
		@('none with nothing shown before it', "expect game none 'boom'", 'shows game at work', "expect game has 'fine'`nexpect game none 'boom'"),
		@('none on a bot no line has shown', "bot b --seconds 3`nexpect bot:b none 'boom'", 'shows bot:b at work', "bot b --seconds 3`nwait until bot:b 'welcomed' 9`nexpect bot:b none 'boom'"),
		@('a count 0 lines satisfy', "expect game count 'boom' <= 3", 'shows game at work', "expect game count 'boom' >= 1`nexpect game count 'boom' <= 3"),
		@('a proof in the step before', "expect game has 'fine'`nstep two`nexpect game none 'boom'", 'shows game at work', "step two`nexpect game has 'fine'`nexpect game none 'boom'"),
		@('a field wanted 0 that nothing wants otherwise', "expect engine FF000801 sit == 0 5", 'sit to be anything but nothing', "expect engine FF000801 sit == 3 5`nexpect engine FF000801 sit == 0 5"),
		@('... wanted only at most something, which 0 is', "expect engine FF000801 depth <= 9 5`nexpect engine FF000801 depth == 0 5", 'depth to be anything but nothing', "expect engine FF000801 depth > 9 5`nexpect engine FF000801 depth == 0 5"),
		@('a reply the same: the chair free again', "dev 'sit marks'`nexpect reply 'taken=0 '", 'taken to be anything but nothing', "set BY 'sit marks' 'taken=1 by=([0-9]+)'`ndev 'sit marks'`nexpect reply 'taken=0 '"),
		@('a never with nothing shown of its ref', "expect engine FF000801 hurt == 0 -- never hurt", 'hurt to be anything but nothing', "expect engine FF000801 3d == 1`nexpect engine FF000801 hurt == 0 -- never hurt"),
		@('a != with nothing shown of its ref', "expect engine FF000801 driver != engine", 'passes on any other value', "expect engine FF000801 mounted == 1`nexpect engine FF000801 driver != engine"),
		@('a regex every line matches', "expect game has '.*'", 'matches an empty line too', "expect game has 'fine'"),
		@('a name no line sets', "expect engine `$COPYY 3d == 1", 'COPYY is set by no line', "set COPYY 'describe standin' 'id=([0-9A-F]+)'`nexpect engine `$COPYY 3d == 1"),
		@('clear ground shows the ground, and no friend on it', "need clear 300,0`nexpect game none 'boom'", 'shows game at work', "need clear 300,0`nexpect engine FF000801 3d == 1`nexpect game none 'boom'"),
		@('a sample field wanted 0 that nothing wants otherwise', "expect rules 14 body`nexpect samples last swimming == 0", 'swimming to be anything but nothing', "expect rules 14 body`nexpect samples some swimming == 1`nexpect samples last swimming == 0"),
		@('a never in samples no rules recorded', "expect samples all hurt == 0 -- never hurt", 'hurt to be anything but nothing', "expect rules 14 body`nexpect samples all hurt == 0 -- never hurt"),
		@('a fight wanted of one who is restrained', "set WHO 'where' 'id=([0-9A-F]+)'`ndev console `$WHO.setrestrained 1`nstep two`nneed game`ndev console `$WHO.startcombat player`nexpect engine `$WHO combat == 1", 'the engine starts no fight for a restrained actor', "set WHO 'where' 'id=([0-9A-F]+)'`ndev console `$WHO.setrestrained 1`nstep two`nneed game`ndev console `$WHO.setrestrained 0`ndev console `$WHO.startcombat player`nexpect engine `$WHO combat == 1"),
		@('no check at all', "wait 1", 'the lane checks nothing', "expect game has 'fine'"))
	foreach ($r in $refusals) {
		$n = $refusals.IndexOf($r)
		Test-Case "refused: $($r[0])" @((Write-Lane "refuse$n" "title $($r[0])`nstep one`n$($r[1])"), '-Check') 2 @([regex]::Escape($r[2]), 'fastlane: refused, 1 check')
		Test-Case "... and with its proof it reads" @((Write-Lane "proven$n" "title $($r[0])`nstep one`n$($r[3])"), '-Check') 0 @('steps') @('refused')
	}

	# A none on words no source writes any more (judged for this repository's own lanes only).
	# What `menu` shows, and what it does not: each refused, and its twin that reads.
	$hello = "log HASH game 'load order ([0-9A-F]{8})'"
	$menuRefusals = @(
		@('menu: $HASH, which no line read', "menu`nstep one`nbot b --content-hash `$HASH`nwait until bot:b 'welcomed' 9", 'HASH is set by no line before it', "menu`nstep one`n$hello`nbot b --content-hash `$HASH`nwait until bot:b 'welcomed' 9"),
		@('menu: a bot that would say no load order', "menu`nstep one`nbot b --seconds 3`nwait until bot:b 'welcomed' 9", 'in a menu lane $HASH is set by no line before it', "menu`nstep one`n$hello`nbot b --seconds 3`nwait until bot:b 'welcomed' 9"),
		@('menu: the menu is no line of the game''s log', "menu`nstep one`nexpect game none 'boom'", 'shows game at work', "menu`nstep one`nexpect game has 'fine'`nexpect game none 'boom'"),
		@('out of the main menu, in a lane that never was in it', "step one`ndev 'newgame'`nexpect reply 'mainMenu=0'", 'mainMenu to be anything but nothing', "menu`nstep one`ndev 'newgame'`nexpect reply 'mainMenu=0'"))
	foreach ($r in $menuRefusals) {
		$n = $menuRefusals.IndexOf($r)
		Test-Case "refused: $($r[0])" @((Write-Lane "menurefuse$n" "title $($r[0])`n$($r[1])"), '-Check') 2 @([regex]::Escape($r[2]), 'fastlane: refused, 1 check')
		Test-Case "... and with its proof it reads" @((Write-Lane "menuproven$n" "title $($r[0])`n$($r[3])"), '-Check') 0 @('steps') @('refused')
	}
	. (Join-Path $PSScriptRoot 'proof.ps1')
	$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
	foreach ($w in @(@('server: the message nobody writes', 1), @('server: player [0-9]+ joined', 0))) {
		$ls = @(@('step', 'one'), @('waitfor', 'server', 'server: player', '5'), @('expect', 'server', 'none', $w[0])) | ForEach-Object { [pscustomobject]@{ Words = $_; Label = ''; At = 'x' } }
		$got = Get-ProofFaults $ls $repo @()
		$cases++
		if ($got.Count -eq $w[1]) { Write-Host "ok    a none on '$($w[0])': $($w[1]) refused" } else { $failed++; Write-Host "FAIL  a none on '$($w[0])': $($got -join '; ')" -ForegroundColor Red }
	}

	# The proof is there in the lane but fails as it runs: what stands on it is a FAIL too, never a PASS.
	$unseen = Write-Lane 'unseen' @"
title a chair nobody sat in is not free again
step one
need game
expect engine FF000801 3d == 1 -- there
dev 'fake set sit 0'
expect engine FF000801 sit == 3 1 -- sits
expect engine FF000801 sit == 0 1 -- up again
expect engine FF000801 nosuch != 5 -- a field that is not there
step two
need game
wait until game 'never written' 1 -- never comes
expect game none 'boom' -- not reached
"@
	Test-Case 'a proof that fails takes what stands on it with it' @($unseen) 1 @('PASS.*there: 3d=1', 'FAIL.*sits: sit=0', 'FAIL.*up again: nothing to judge', 'FAIL.*a field that is not there') @('PASS.*up again', 'PASS.*not reached')
	$notShown = Write-Lane 'not-shown' @"
title a log check that failed shows nothing for the none after it
step one
need game
expect game has 'never written' -- fails
expect game none 'boom' -- stands on it
"@
	Test-Case 'a none after a failed has: FAIL' @($notShown) 1 @('FAIL.*stands on it: nothing to judge') @('^  PASS ')

	$refused = Write-Lane 'refused' @"
title a command the game refuses is a FAIL and stops its step, unless the lane reads the error
step one
need game
dev 'frobnicate'
expect reply '^error: unknown' -- the error asked for
dev 'frobnicate' -- set-up
expect engine 14 3d == 1 -- after it
"@
	Test-Case 'a command the game refuses: FAIL, the rest of the step not run' @($refused) 1 @('PASS.*the error asked for', 'FAIL.*set-up: error: unknown command') @('after it')

	$twice = Write-Lane 'twice' @"
title a second bot of one name is not welcomed by the first one's line
step one
bot b --radius 100 --seconds 3
wait until bot:b 'welcomed as player ([0-9]+)' 15 -- the first
expect exit bot:b 0 -- it left
bot b --server 127.0.0.1:9 --radius 100 --seconds 4
wait until bot:b 'welcomed as player ([0-9]+)' 3 -- the second
"@
	Test-Case 'a second bot of the same name: its own lines only' @($twice, '-NoGame') 1 @('PASS.*the first', 'FAIL.*the second: no such line')

	$noFlags = Write-Lane 'no-flags' @"
title a bot line with no flags starts the bot
step one
bot b
wait until bot:b 'welcomed as player ([0-9]+)' 15 -- it is welcomed
"@
	Test-Case 'a bot with no flags starts, its own name no stray word' @($noFlags, '-NoGame') 0 @('PASS.*it is welcomed', '--seconds 300') @('  FAIL  ')

	$quiet = Write-Lane 'quiet' @"
title the game answers after a wait longer than its channel keeps a quiet client
step one
need game
expect engine 14 3d == 1 -- before
wait 17
dev 'fake onces'
expect reply '^onces=' -- after a quiet wait
"@
	Test-Case 'a game quiet for 17 s answers the next command' @($quiet) 0 @('PASS.*before', 'PASS.*after a quiet wait')

	$once = Write-Lane 'once' @"
title a command the channel closed on is not sent again
step one
need game
dev 'fake once'
expect reply '^error: the dev channel closed' -- the close is said
dev 'fake onces'
expect reply '^onces=1$' -- it ran once
"@
	Test-Case 'a command whose answer never came is not run twice, and the next one is answered' @($once) 0 @('PASS.*the close is said', 'PASS.*it ran once')

	$goes = Write-Lane 'goes' @"
title a stand-in that goes half-way was not smooth
step one
need game
dev 'fake smooth good'
dev 'fake gone 20'
expect smooth FF000801 5 2 -- goes
"@
	Test-Case 'a 3D that is gone half-way: FAIL' @($goes) 1 @('FAIL.*goes: it was gone after')
	$back = Write-Lane 'back' "title puts the stand-in back`nstep one`nneed game`ndev 'fake gone 100000'`nexpect engine FF000801 3d == 1 -- back"
	Test-Case 'the stand-in is back' @($back) 0 @('FASTLANE: PASS')

	$smoothFail = Write-Lane 'smooth-fail' @"
title a 3D that steps back is a FAIL
step one
need game
dev 'fake smooth back'
expect smooth FF000801 5 2 -- hitches back
"@
	Test-Case 'a 3D stepping back 30 against a max of 5: FAIL, exit 1' @($smoothFail) 1 @('FAIL.*hitches back')

	$stillFail = Write-Lane 'still-fail' @"
title a 3D that does not move is a FAIL
step one
need game
dev 'fake smooth still'
expect smooth FF000801 5 1 -- never moves
"@
	Test-Case 'a 3D that does not move: FAIL, exit 1' @($stillFail) 1 @('FAIL.*never moves')

	$passes = Write-Lane 'passes' @"
title a state that goes through its values, one that skips one, and one placed on the way
step good
need game
dev 'fake jump 2:engine,0:placed,0:engine,1:engine,2:engine,2:engine,0:engine'
expect passes FF000801 charState 0,1,2,0 3 driver=engine -- a whole jump
step skips
dev 'fake jump 0:engine,2:engine,0:engine'
expect passes FF000801 charState 0,1,2,0 3 -- no take-off
step placed
dev 'fake jump 0:engine,1:engine,2:placed,0:engine'
expect passes FF000801 charState 0,1,2,0 3 driver=engine -- placed in the air
step never
dev 'fake jump 0:engine'
expect passes FF000801 charState 0,1,2,0 1 -- never jumps
dev 'fake jump off'
"@
	Test-Case 'a state through its values passes; skipping one, another driver on the way, or never starting: FAIL, exit 1' @($passes) 1 @('PASS.*a whole jump', 'FAIL.*no take-off: charState went from 0 to 2, not 1', 'FAIL.*placed in the air: driver=placed, not engine, at charState=2', 'FAIL.*never jumps: in time charState only got to 0')

	$aimFail = Write-Lane 'aim-fail' @"
title a crosshair that never comes on its reference is a FAIL, and the press after it does not run
step one
need game
dev 'fake aim off'
aim name:horse 2 -- never on
press name:horse console 'activate' -- not pressed
step again
need game
dev 'fake aim on' -- as it was, for the cases after this one
"@
	Test-Case 'an aim never on its reference: FAIL, exit 1, the rest of the step not run' @($aimFail) 1 @('FAIL.*never on') @('PASS.*not pressed')

	$missing = Write-Lane 'missing' @"
title a set that finds nothing is a FAIL and stops its step
step one
need game
set NOPE 'describe name:nobody' 'id=([0-9A-F]{8})' -- no one by that name
expect engine `$NOPE 3d == 1 -- uses it
"@
	Test-Case 'a set that finds nothing: FAIL, exit 1, the rest of the step not run' @($missing) 1 @('FAIL.*no one by that name', 'a value could not be read') @('PASS.*uses it')

	# An id given out again after a load is not the stand-in the lane named, whatever the new thing's fields say.
	$reused = Write-Lane 'reused' @"
title an id that is another thing now is never judged
step one
need game
dev 'fake set charState 0'
dev 'fake set handle 00100801'
set COPY 'describe standin' 'id=([0-9A-F]{8})'
expect engine `$COPY charState == 0 -- the stand-in itself
dev 'fake reused on'
expect engine `$COPY charState == 0 -- a base form now
dev 'fake reused off'
expect engine `$COPY charState == 0 -- itself again
dev 'fake set handle 00200801'
expect engine `$COPY charState == 0 -- another reference now
expect smooth `$COPY 5 1 -- smooth of another
set COPY 'describe standin' 'id=([0-9A-F]{8})'
expect engine `$COPY charState == 0 -- named anew
"@
	Test-Case 'an id given out again: a FAIL that says so, though the value fits; named anew it is judged' @($reused) 1 @('PASS +the stand-in itself', 'FAIL +a base form now: error: FF000801 is another thing now \(a base form\)',
		'PASS +itself again', 'FAIL +another reference now: error: FF000801 is another thing now \(another reference\)', 'FAIL +smooth of another: .*another thing', 'PASS +named anew')

	# ${NAME+80} and ${NAME:}: a place and a path as --do wants them; a sum with what is no number has no value.
	$sums = Write-Lane 'sums' @"
title a number with something added, and a path for --do
step sums
need game
set WX 'where' 'pos=\((-?[0-9.]+)' -- where our player stands
set WZ 'where' ',(-?[0-9.]+)\)' -- how high
set WAY 'where' 'pos=\((.+)\) heading' -- as a path
bot friend --x `${WX+80} --y 0 --z 0 --do '0:stand;1:path:`${WAY:};2:goto:`${WX+80}:0:`${WZ-80};3:quit' --seconds 20
wait until bot:friend 'do path 1000.0 2000.0 -50.0$' 15 -- the path
wait until bot:friend 'do goto 1080 0 -130$' 10 -- the sums
step out
expect exit bot:friend 0 -- the bot ended well
"@
	Test-Case 'a number with something added, a path with colons' @($sums) 0 @('PASS.*the path', 'PASS.*the sums') @('  FAIL  ', '  SKIP  ')
	$nosum = Write-Lane 'nosum' @"
title a sum with what is no number
step sums
need game
set WAY 'where' 'pos=\((.+)\) heading'
dev 'fake log `${WAY+80}' -- the sum
expect reply 'logged'
"@
	Test-Case 'a sum with what is no number: FAIL' @($nosum) 1 @('WAY has no value') @('PASS.*the sum')

	# A build older than its sources is not run; one newer is.
	if (-not $ReadOnly) {
		$tree = Join-Path $work 'tree'; New-Item -ItemType Directory -Force (Join-Path $tree 'bot') | Out-Null
		$source = Join-Path $tree 'bot\main.cpp'; Set-Content $source '// a source' -Encoding ascii
		(Get-Item $source).LastWriteTime = (Get-Date).AddDays(1)
		$short = Write-Lane 'short' @"
title one check
step one
need game
dev 'where'
expect reply 'pos=' -- where it stands
"@
		Test-Case 'a bot older than its source: not run, exit 2' @($short, '-Sources', $tree) 2 @('SkyrimCoopBot.exe is older than .*main.cpp') @('  PASS  ')
		(Get-Item $source).LastWriteTime = (Get-Date).AddYears(-5)
		Test-Case 'a bot newer than its source: run' @($short, '-Sources', $tree) 0 @('PASS +where it stands', 'FASTLANE: PASS')
	}

	# Our player down from the lane before: nothing is judged, and it says why.
	if (-not $ReadOnly) { $game.life = '7' }
	Test-Case 'our player down at the start: not run, exit 2' @($pass) 2 @('our player is not up \(life state 7\)') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.life = '0' }

	# The game's own files damaged: no lane, and said so, not a crash later that reads as ours.
	if (-not $ReadOnly) { Write-Archive 40 }
	Test-Case 'an archive of the game''s cut off: refused by its name, exit 2' @($pass) 2 @('this PC''s game files are damaged: one\.bsa \(145 bytes long, its index needs 185: 1 of its 1 files') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { Remove-Item (Join-Path $env:SKYRIMCOOP_DATA 'one.bsa') }
	Test-Case 'no archive to look at is not taken for whole ones, exit 2' @($pass) 2 @('archives not looked at: none in') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { Write-Archive }
	Test-Case 'whole again: the lane runs' @($pass) 0 @('archives: 1 whole', 'FASTLANE: PASS')

	# What a lane switched off is as it was at its end, and its own save, made meanwhile, is moved aside; another's is not touched.
	$saveDir = Join-Path $work 'saves'; New-Item -ItemType Directory -Path $saveDir | Out-Null
	Set-Content -Path (Join-Path $saveDir 'SkyrimCoopLane2.ess') -Value 'another one'; Set-Content -Path (Join-Path $saveDir 'Mine.ess') -Value 'the user''s'
	$game.saves = $saveDir; $env:SKYRIMCOOP_SAVES = $saveDir
	$saving = Write-Lane 'saving' @"
title a lane that saves
step one
need game
expect engine 14 3d == 1
dev console save SkyrimCoopLane
wait 1
"@
	Test-Case 'a lane that saves: its save moved aside, the encounters back on' @($saving) 0 @('own save SkyrimCoopLane\.ess moved to .*skyrimcoop-fastlane-', 'own save SkyrimCoopLane\.skse moved to', 'own save SkyrimCoopLane\.ess\.bak moved to', 'as they were \(WEEnabled 1, WIEventsEnabled 1\)')
	if (-not $ReadOnly) {
		$cases++
		$left = (Get-ChildItem $saveDir | Sort-Object Name | ForEach-Object Name) -join ' '
		if ($left -eq 'Mine.ess SkyrimCoopLane2.ess' -and $game.Switches -eq '1 1' -and $game.savedWith -eq '0') { Write-Host 'ok    the other saves are there, the faked game''s switches are back at 1' } else { $failed++; Write-Host "FAIL  after a lane that saves: saves '$left', switches '$($game.Switches)'" -ForegroundColor Red }
	}
	# Never over a save that is there, whatever file of that name and whatever its capitals; nor without having looked.
	foreach ($name in 'SkyrimCoopLane.ess', 'skyrimcooplane.SKSE', 'SKYRIMCOOPLANE.ess.bak') {
		if (-not $ReadOnly) { Set-Content -Path (Join-Path $saveDir $name) -Value 'there before' }
		Test-Case "a lane that saves, $name there already: refused, exit 2" @($saving) 2 @("own name is there already \($([regex]::Escape($name))\)") @('  PASS  ', 'server on')
		if (-not $ReadOnly) { if ((Get-Content (Join-Path $saveDir $name)) -ne 'there before') { $failed++; Write-Host "FAIL  $name was touched" -ForegroundColor Red }; Remove-Item (Join-Path $saveDir $name) }
	}
	# The game's own quicksave goes over the player's: only in a folder that has none, and moved aside like the lane's own.
	$quick = Write-Lane 'quick' @"
title a lane that has the game quicksave
step one
need game
expect engine 14 3d == 1
dev savenow quick
wait 1
"@
	Test-Case 'a lane that quicksaves: the save moved aside' @($quick) 0 @('own save Quicksave0\.ess moved to .*skyrimcoop-fastlane-')
	$off = Join-Path $saveDir '..\savenow-off'
	if (-not $ReadOnly) { if (-not (Test-Path $off)) { $failed++; Write-Host 'FAIL  the autosaves were not put back at the end' -ForegroundColor Red } else { Remove-Item $off } }
	$menu = Write-Lane 'menusave' @"
title a lane that saves as the pause menu does
step one
need game
expect engine 14 3d == 1
dev savenow menu
wait 1
"@
	Test-Case 'a lane that saves as the pause menu does: the save moved aside' @($menu) 0 @('own save Save7_0A\.ess moved to .*skyrimcoop-fastlane-')
	$script = Write-Lane 'scriptedsave' @"
title a lane that saves as a quest's script does
step one
need game
expect engine 14 3d == 1
dev savenow script
wait 1
"@
	Test-Case 'a lane that saves as a script does: the save moved aside' @($script) 0 @('own save Save7_0A\.ess moved to .*skyrimcoop-fastlane-')
	if (-not $ReadOnly) { Set-Content -Path (Join-Path $saveDir 'Quicksave3.ess') -Value 'the user''s' }
	Test-Case 'a lane that quicksaves, a quicksave there already: refused, exit 2' @($quick) 2 @('own name is there already \(Quicksave3\.ess\)') @('  PASS  ', 'server on')
	if (-not $ReadOnly) { Remove-Item (Join-Path $saveDir 'Quicksave3.ess') }
	$env:SKYRIMCOOP_SAVES = Join-Path $work 'no-such-folder'
	Test-Case 'a lane that saves, the saves cannot be looked at: refused, exit 2' @($saving) 2 @('the saves cannot be looked at') @('  PASS  ', 'server on')
	$env:SKYRIMCOOP_SAVES = $saveDir

	# The game loads by itself after a death: only the lane's own save, the newest there, with the autosaves off.
	$inis = @((Join-Path $work 'Skyrim.ini'), (Join-Path $work 'SkyrimPrefs.ini'))
	function Write-Inis([string]$auto, [string]$wait) {
		if ($ReadOnly) { return }
		Set-Content $inis[0] "[SaveGame]`r`nbDisableAutoSave=$auto"; Set-Content $inis[1] "[MAIN]`r`nbSaveOnPause=0`r`nbSaveOnTravel=0`r`nbSaveOnWait=$wait`r`nbSaveOnRest=0"
	}
	$dies = Write-Lane 'dies' @"
title a lane whose player dies
step one
need game
dev console save Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1
need newest Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1 -- safe to die
dev console player.kill
dev 'fake log Load: about to load "Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1.ess" (our player is dead)'
expect engine 14 3d == 1 -- its own save came up
dev console player.kill
dev 'fake log Load: about to load "Mine.ess" (our player is dead)'
expect engine 14 3d == 1 -- judged in another scene
"@
	Write-Inis 1 0
	Test-Case 'a death that loads the lane''s save goes on; one that loads another stops it at once, exit 4' @($dies) 4 @('PASS +safe to die', 'PASS +its own save came up', 'loads another save than Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1') @('judged in another scene')
	foreach ($case in @(@('the autosaves on', 0, 0, 'bDisableAutoSave=0'), @('a save on waiting', 1, 1, 'bSaveOnWait=1'))) {
		Write-Inis $case[1] $case[2]
		Test-Case "$($case[0]): no death, exit 4" @($dies) 4 @('FAIL +safe to die', [regex]::Escape($case[3]), 'no death may come now') @('player\.kill', 'its own save came up')
	}
	Write-Inis 1 0
	if (-not $ReadOnly) { (Get-Item (Join-Path $saveDir 'Mine.ess')).LastWriteTime = (Get-Date).AddHours(1) }
	Test-Case 'another save is newer: no death, exit 4' @($dies) 4 @('the newest save is Mine\.ess, not Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1') @('player\.kill', 'its own save came up')
	if (-not $ReadOnly) { (Get-Item (Join-Path $saveDir 'Mine.ess')).LastWriteTime = (Get-Date).AddHours(-1); Remove-Item $inis }
	Test-Case 'no ini to read back: no death, exit 4' @($dies) 4 @('ini files cannot be read') @('player\.kill')
	$byName = Write-Lane 'death-name' (([IO.File]::ReadAllText($dies)) -replace 'Save1_00000000_1_4C616E65_SkyrimCoopLane_000001_20260101000000_1_1', 'SkyrimCoopLane')
	Test-Case 'a death that is to load a save without the mods mark in its name does not read: exit 2' @($byName, '-Check') 2 @('a death asks before it loads any other name')
	# A death no line meant: the lane stops by the log's word of it, and by the life state where the log has none.
	$felled = Write-Lane 'felled' @"
title a lane whose player is killed by someone
step one
need game
dev 'fake log Death: the reload after a death: the last save "Mine" is this character''s (00000000): loaded as the game does'
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'our player killed by someone, no load after it: stopped, exit 4' @($felled) 4 @('no line of the lane meant it: ') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	$quiet = Write-Lane 'felled-quietly' @"
title a lane whose player is killed and the log has no word of it yet
step one
need game
dev 'fake life 2'
expect engine 14 3d == 7 -- fails as our player is dead
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'our player dead at a FAIL: stopped, exit 4' @($quiet) 4 @('meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	foreach ($rest in 'step two', '') {
		$passing = Write-Lane 'felled-passing' @"
title a lane that passes with a dead player
step one
need game
dev 'fake life 2'
expect engine 14 3d == 1 -- passes all the same
$rest
$(if ($rest) { "need game`nexpect engine 14 3d == 1 -- judged with our player dead" })
"@
		Test-Case "our player dead at $(if ($rest) { 'a step''s end' } else { 'the lane''s end' }): stopped, exit 4" @($passing) 4 @('PASS +passes all the same', 'meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
		if (-not $ReadOnly) { $game.life = '0' }
	}
	# One death is meant by one line: the next one stops the lane.
	foreach ($how in 'may die -- nobody helps', 'dev console player.kill') {
		$meant = Write-Lane 'meant' @"
title a lane that means one death
step one
need game
$how
dev 'fake life 2'
dev 'fake log Death: the reload after a death: the last save "Mine" is this character''s (00000000): loaded as the game does'
expect engine 14 3d == 1 -- judged with a death that was meant
dev 'fake log Load: about to load "Mine.ess" (our player is dead)'
dev 'fake life 0'
dev 'fake log Load: done'
step two
need game
expect engine 14 3d == 1 -- alive again
dev 'fake log Death: the reload after a death: the last save "Mine" is this character''s (00000000): loaded as the game does'
expect engine 14 3d == 1 -- judged after a second death
"@
		Test-Case "a death meant by '$how': goes on, and a second one stops it, exit 4" @($meant) 4 @('PASS +judged with a death that was meant', 'PASS +alive again', 'no line of the lane meant it: ') @('judged after a second death')
		if (-not $ReadOnly) { $game.life = '0' }
	}
	# A death that was meant and that no load ends is over with its step: a FAIL there, and no leave for a later one.
	$hangs = Write-Lane 'meant-hangs' @"
title a lane whose player stays dead
step one
need game
expect engine 14 3d == 1 -- up before it
dev console player.kill
dev 'fake life 2'
step two
need game
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'a meant death that no load ends: a FAIL at the step''s end, exit 1' @($hangs) 1 @('FAIL +the death the lane meant ends in a load: .*life state 2', 'FASTLANE: FAIL') @('judged with our player dead', 'STOPPED')
	if (-not $ReadOnly) { $game.life = '0' }
	$unused = Write-Lane 'meant-unused' @"
title a lane whose blow only fells our player
step one
need game
dev console player.kill
expect engine 14 3d == 1 -- up again
step two
need game
dev 'fake life 2'
expect engine 14 3d == 7 -- fails as our player is dead
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'a death meant in one step and never come: none is meant in the next, exit 4' @($unused) 4 @('PASS +up again', 'meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	$later = Write-Lane 'meant-load' @"
title a lane whose death loads without the word of it
step one
need game
dev console player.kill
dev 'fake log Load: about to load "Save3.ess"'
dev 'fake log Load: done'
step two
need game
dev 'console load Save3'
dev 'fake log Load: about to load "Save3.ess"'
dev 'fake log Load: done'
expect engine 14 3d == 1 -- it goes on
"@
	Test-Case 'a meant death whose load does not say our player is dead: a later load of the lane is still its own' @($later) 0 @('PASS +it goes on') @('STOPPED')
	$loadFails = Write-Lane 'load-fails' @"
title a lane whose load fails
step one
need game
dev 'console load Save3'
dev 'fake log Load: about to load "Save3.ess"'
dev 'fake log Load: failed'
dev 'fake life 2'
expect engine 14 3d == 7 -- fails as our player is dead
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'our player dead at a FAIL after a load that failed: stopped, exit 4' @($loadFails) 4 @('meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	$noValue = Write-Lane 'felled-no-value' @"
title a lane that fails for want of a value, our player dead
step one
need game
set LOST 'where' 'nowhere=([0-9]+)'
step two
need game
dev 'fake life 2'
expect engine `$LOST 3d == 1 -- fails with no value
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'our player dead at a FAIL for want of a value: stopped, exit 4' @($noValue) 4 @('FAIL +fails with no value', 'meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	$noProof = Write-Lane 'felled-no-proof' @"
title a lane that fails for want of proof, our player dead
step one
need game
expect engine 14 mounted == 1 1 -- never seen mounted
step two
need game
dev 'fake life 2'
expect engine 14 mounted == 0 -- nothing to judge it by
expect engine 14 3d == 1 -- judged with our player dead
"@
	Test-Case 'our player dead at a FAIL for want of proof: stopped, exit 4' @($noProof) 4 @('FAIL +nothing to judge it by: nothing to judge', 'meant it \(life state 2\)', 'STOPPED') @('judged with our player dead')
	if (-not $ReadOnly) { $game.life = '0' }
	$mayBad = Write-Lane 'may-bad' "title a may with no die`nstep one`nneed game`nmay fall"
	Test-Case 'may with another word does not read: exit 2' @($mayBad, '-Check') 2 @('may wants die')
	# place: somebody put where the scene wants them, once more when they are not there, else the lane says where they stood.
	$put = Write-Lane 'place' @"
title somebody is put at a place
step setup
need game
place 0001348A 1000 2270 -45 270 -- he stands right
placed 0001348A 1005 2265 -40 280 -- and is seen there
dev 'fake walks 1'
place 0001348A 1000 2270 -45 270 -- he walked off the first time
step after
need game
expect engine 14 3d == 1 -- judged with him in place
"@
	Test-Case 'place: right at once, and right after a second move: PASS, and says so' @($put) 0 @('PASS +he stands right: x=1000.0 y=2270.0 z=-45.0 rz=-90.0 3d=1, twice\r?\n', 'PASS +and is seen there', 'PASS +he walked off the first time: .*twice; after move 1: 228 units off, x=775.0 y=2232.0', 'judged with him in place') @('NO SET-UP')
	$putBad = Write-Lane 'place-bad' @"
title somebody who never stands there
step setup
need game
dev 'fake walks -1'
place 0001348A 1000 2270 -45 270 -- he keeps walking off
step after
need game
expect engine 14 3d == 1 -- judged without him
"@
	Test-Case 'place: wrong after both moves: stopped, with both places read, exit 4' @($putBad) 4 @('NO SET-UP +he keeps walking off: wanted x=1000 y=2270 z=-45 rz=270; after move 1: 228 units off, x=775.0 .*; after move 2: 228 units off, x=775.0', 'STOPPED') @('judged without him', '  FAIL  ')
	if (-not $ReadOnly) { $game.Calm() }
	$putHome = Write-Lane 'place-home' "title somebody on his way home`nstep setup`nneed game`ndev 'fake strolls'`nplace 0001348A 1000 2270 -45 270 -- he is made to stay`nstep after`nneed game`nexpect engine 14 3d == 1 -- judged with him in place"
	Test-Case 'place: one who walks off is said to walk, slowed, and moved again: PASS' @($putHome) 0 @('PASS +he is made to stay: x=1000.0 .*twice; after move 1: .*\(it walks: 84 units in a second\)') @('NO SET-UP')
	foreach ($off in @{ At = '1000 2300 -45 270'; Why = '30 units off' }, @{ At = '1000 2270 -10 270'; Why = '35 up or down' }, @{ At = '1000 2270 -45 180'; Why = '90 degrees turned away' }) {
		$look = Write-Lane 'placed-bad' "title somebody who stands wrong`nstep setup`nneed game`nplace 0001348A 1000 2270 -45 270`nplaced 0001348A $($off.At) -- where he should be"
		Test-Case "placed: $($off.Why) is not there: exit 4" @($look) 4 @("NO SET-UP +where he should be: .*as it stands: $($off.Why)") @('  FAIL  ')
	}
	$putWords = Write-Lane 'place-words' "title a place with no facing`nstep one`nneed game`nplace 0001348A 1000 2270 -45"
	Test-Case 'place without its four numbers does not read: exit 2' @($putWords, '-Check') 2 @('place wants')

	# The set-up step's failure is the lane's, never the mod's.
	$noSetup = Write-Lane 'no-setup' @"
title a lane whose set-up is not there
step setup
need game
wait until game 'Load: about to load .Never' 1 -- the lane's own scene
step one
need game
expect engine 14 3d == 1 -- judged without a set-up
"@
	Test-Case 'a set-up that is not there: stopped as that, no FAIL, exit 4' @($noSetup) 4 @('NO SET-UP +the lane''s own scene', 'menus then:', 'nothing of the mod was judged', 'STOPPED [0-9]+ PASS, 0 FAIL') @('judged without a set-up', '  FAIL  ')
	$saveBad = Write-Lane 'save-bad' @"
title a lane that saves over another name
step one
dev console save MySave
"@
	Test-Case 'a lane that saves under another name does not read: exit 2' @($saveBad, '-Check') 2 @('saves only as console save SkyrimCoopLane')

	# The scene is the lane's own, or the lane is refused by the name of what is in it.
	$plain = Write-Lane 'plain' @"
title one check of our player
step one
need game
expect engine 14 3d == 1
"@
	if (-not $ReadOnly) { $game.encounter = 'WERJ02' }
	Test-Case 'a random encounter runs at the start: refused by its name, exit 2' @($pass) 2 @('random encounter WERJ02 runs here') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.encounter = 'none' }
	Test-Case 'quests that never started or were stopped are no encounter: the lane runs' @($plain) 0 @('switch=0 running=none of=4', 'FASTLANE: PASS')
	if (-not $ReadOnly) { $game.namesAll = $true }
	Test-Case 'a build that names every quest as running: the build is at fault, not the scene, exit 2' @($plain) 2 @('names 4 of 4 quests as running') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.namesAll = $false; $game.menus = 'Dialogue_Menu,HUD_Menu'; $game.talk = 'FF0008C5' }
	Test-Case 'a menu open at the start: refused by its name and whom it is with, exit 2' @($pass) 2 @('a menu is open: Dialogue_Menu, with FF0008C5') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.menus = ''; $game.talk = 'none' }
	Test-Case 'a game that says no menus at all is refused, not taken for none open' @($pass) 2 @('does not say which menus') @('  PASS  ', '  FAIL  ')
	if (-not $ReadOnly) { $game.menus = 'HUD_Menu'; $game.oldBuild = $true }
	Test-Case 'a build with no encounters command: run, and said' @($plain) 0 @('NOT LOOKED FOR: this build has no', 'FASTLANE: PASS')
	if (-not $ReadOnly) { $game.oldBuild = $false; $game.here = '' }
	Test-Case '-GoTo from the main menu: the encounters off before the road, none rolled there' @($plain, '-GoTo', 'cow Tamriel -4 -6') 0 @('switched off', 'switch=0 running=none', 'FASTLANE: PASS')
	if (-not $ReadOnly) { $stuck = New-Object FakeSkyrimGame((Get-Content $tokenFile -Raw).Trim(), (Join-Path $work 'stuck.log')); $stuck.stuckSwitch = $true; $stuck.here = '' }
	Test-Case 'the switch does not take: the encounter the road rolled is named, exit 2' @($pass, '-GoTo', 'cow Tamriel -4 -6') 2 @('random encounter WERoad03 runs here') @('  PASS  ', '  FAIL  ') $(if ($ReadOnly) { 0 } else { $stuck.Port })
	if (-not $ReadOnly) { $stuck.here = [FakeSkyrimGame]::ROAD; $stuck.encounter = 'none' }
	Test-Case 'the switch does not take and nothing runs yet: refused all the same' @($pass) 2 @('could not be switched off') @('  PASS  ', '  FAIL  ') $(if ($ReadOnly) { 0 } else { $stuck.Port })
	if (-not $ReadOnly) { $stuck.Stop(); $game.here = [FakeSkyrimGame]::ROAD; $game.encounter = 'none' }

	# expect rules: samples of the faked stand-in judged by the Body spec's table.
	$whole = 'charState=0,wantState=11,inJumpState=0,swimming=0,sit=0,mounted=0,driver=engine,stepBy=ours,placedAge=none'
	$rulesPass = Write-Lane 'rules-pass' @"
title a body the table allows: a jump of the engine's own, and one snap
step one
need game
dev 'fake pace 15'
dev 'fake body 0:$whole;300:charState=1,inJumpState=1;330:charState=2;900:charState=0;1500:inJumpState=0'
expect rules FF000801 body 2 -- the engine's jump
dev 'fake body 0:$whole'
expect rules FF000801 body 1 skip 'placed on land' skip 'step of the sit state' -- with two rules skipped
step two
dev 'fake body 0:driver=engine'
"@
	Test-Case 'expect rules, a body the table allows: PASS, the samples counted, each skipped rule said' @($rulesPass) 0 @('PASS +the engine''s jump: [0-9]+ samples in 2 s\s', 'skipped by the lane, not judged: placed on land', 'skipped by the lane, not judged: step of the sit state', 'PASS +with two rules skipped: .*SKIPPED: placed on land, step of the sit state') @('  FAIL  ', 'not judged \(the samples')

	$rulesBad = Write-Lane 'rules-bad' @"
title a planted fault: placed by us while its controller stands, then falls beside the placing
step one
need game
dev 'fake pace 15'
dev 'fake body 0:$whole;500:driver=placed,stepBy=ai,placedAge=1,inJumpState=1;800:charState=2;1200:charState=0,driver=engine'
expect rules FF000801 body 2 -- the planted fault
dev 'fake body 0:$whole;500:sit=3'
expect rules FF000801 body 1 -- seated at once
dev 'fake body 0:$whole;500:driver=placed,stepBy=ai,placedAge=1;900:driver=engine'
expect rules FF000801 body 1 skip 'placed on land' -- the same with its rule skipped
"@
	Test-Case 'expect rules, a planted fault: FAIL, exit 1, with the rule, the time and the values before and after' @($rulesBad, '-KeepLogs') 1 @(
		'FAIL +the planted fault: placed on land: held for [0-9]+ ms.*began at 00\.[5-6][0-9]+.*before: 00\.[4-5][0-9]+ .*driver=engine.*first refused: 00\.[5-6][0-9]+ .*driver=placed.*samples in .*samples-01-one-body\.txt',
		'FAIL +seated at once: step of the sit state: none to sat', 'PASS +the same with its rule skipped: .*SKIPPED: placed on land')

	$rulesNone = Write-Lane 'rules-none' @"
title nothing to judge is never a pass
step one
need game
dev 'fake pace 15'
expect rules 00ABCDEF body 1 -- no such reference
dev 'fake body 0:$whole;400:gone=1'
expect rules FF000801 body 2 -- gone midway
dev 'fake body 0:$whole;400:gone=1;1200:gone=0'
expect rules FF000801 body 2 -- gone for a while
dev 'fake body 0:$whole'
dev 'fake pace 250'
expect rules FF000801 body 3 -- a slow channel
"@
	Test-Case 'expect rules, no samples, a hole in them, too few a second: each a FAIL that says so' @($rulesNone) 1 @(
		'FAIL +no such reference: no samples in [0-9]+ readings', 'FAIL +gone midway: too sparse to judge: no sample for the last', 'FAIL +gone for a while: too sparse to judge: [0-9]+ ms with no sample from',
		'FAIL +a slow channel: too sparse to judge: half the samples are') @('  PASS  ')

	$rulesLack = Write-Lane 'rules-lack' @"
title a field describe lacks is said
step one
need game
dev 'fake pace 15'
dev 'fake body 0:$whole,sit=none,swimming=none'
expect rules FF000801 body 1 -- a body with fields missing
"@
	Test-Case 'expect rules, fields missing: PASS that names the rules not judged' @($rulesLack) 0 @('not judged \(the samples lack a field\): ', 'PASS +a body with fields missing: [0-9]+ samples.*not judged: swim bit alone, swim state alone, .*step of the sit state')

	# need clear: a walk with something solid on it is a FAIL that says so, and nothing of the step after it runs.
	$ground = Write-Lane 'ground' @"
title a way that is not clear is said, and not taken for a movement fault
step clear
need game
need clear 300,0 300,1500 -- a clear way
expect engine 14 3d == 1 -- runs after it
dev 'fake walker 2'
need clear 300,0 300,1500 -- someone who moves on
step rock
need game
dev 'fake ground clear=0 along=128 at=1300,2128,20 over=70 actor=0 ref=0001ABCD base=00012345'
need clear 300,0 300,1500 -- a way with a rock
expect engine 14 3d == 1 -- does not run after the rock
step unread
need game
dev 'fake ground error: no physics world here'
need clear 300,0 300,1500 -- no answer
expect engine 14 3d == 1 -- does not run after no answer
step no-rays
need game
dev 'fake ground clear=1 points=3 rays=0'
need clear 300,0 300,1500 -- clear, but no ray cast
"@
	Test-Case 'need clear: PASS on clear ground, a FAIL naming what is met, a FAIL on no answer' @($ground) 1 @('PASS +a clear way: clear=1', 'PASS +runs after it', 'PASS +someone who moves on: clear=1',
		'FAIL +a way with a rock: the ground is not clear: clear=0 along=128 .*base=00012345', 'FAIL +no answer: the ground could not be looked at: error: no physics', 'FAIL +clear, but no ray cast: the ground could not be looked at') @('does not run after')
	Test-Case 'need clear with no game: SKIP, nothing checked, exit 2' @($ground) 2 @('SKIP', 'NOTHING CHECKED') @('  FAIL  ', '  PASS  ') $nothing

	# need reply: a save the lane can't be played on ends it there, not judged: no FAIL, no pass, and nothing after it runs.
	$fits = Write-Lane 'fits' @"
title a save the lane can be played on, and one it can't
step fits
need game
expect engine 14 3d == 1 -- a check before it
dev 'fake ground quest=DA06 completed=0 current=0 done=0 seen=-'
dev 'ground clear 1,0'
need reply 'current=0 done=(-|0) ' -- not begun
expect engine 14 3d == 1 -- runs on a save that fits
step begun
need game
dev 'fake ground quest=DA06 completed=0 current=10 done=0,10 seen=-'
dev 'ground clear 1,0'
need reply 'current=0 done=(-|0) ' -- begun already
expect engine 14 3d == 1 -- does not run on it
step after
need game
expect engine 14 3d == 1 -- does not run in a later step
"@
	Test-Case 'need reply: a save that does not fit is NOT JUDGED, exit 2, and ends the lane' @($fits) 2 @('as the lane needs it: not begun', 'PASS +runs on a save that fits',
		'not judged, this save is not one for this lane: step begun, begun already: .*done=0,10', 'FASTLANE: NOT JUDGED [1-9][0-9]* PASS, 0 FAIL') @('  FAIL  ', 'does not run')
	# God mode is taken off by the runner, whatever ended the lane: no step runs after a need reply that does not fit.
	$god = Write-Lane 'godmode' "title a lane in god mode that is not judged`nstep one`nneed game`nexpect engine 14 3d == 1`ndev godmode on`nneed reply '^godmode=1 '`ndev 'fake ground done=5 '`ndev 'ground clear 1,0'`nneed reply 'done=0 ' -- begun already"
	$said = Join-Path $saveDir '..\godmode'
	if (-not $ReadOnly) { Remove-Item $said -ErrorAction SilentlyContinue }
	Test-Case 'a lane in god mode that is not judged' @($god) 2 @('FASTLANE: NOT JUDGED')
	if (-not $ReadOnly -and (@(Get-Content $said -ErrorAction SilentlyContinue) -join ',') -ne 'godmode on,godmode off') { $failed++; Write-Host 'FAIL  god mode was not taken off at the end' -ForegroundColor Red }
	# The console's tgm only toggles: whichever way the lane left it, it ends off.
	$tgm = Write-Lane 'tgm' "title a lane in god mode by the console`nstep one`nneed game`nexpect engine 14 3d == 1`ndev console tgm`n"
	if (-not $ReadOnly) { Remove-Item $said -ErrorAction SilentlyContinue }
	Test-Case "a lane in god mode by the console's tgm" @($tgm) 0 @('FASTLANE: PASS')
	if (-not $ReadOnly -and (@(Get-Content $said -ErrorAction SilentlyContinue) -join ',') -ne 'godmode off') { $failed++; Write-Host "FAIL  god mode by the console's tgm was not taken off at the end" -ForegroundColor Red }
	# A menu the lane left open is shut, a failed step's too: once, and only while it is open.
	$shut = Join-Path $saveDir '..\shut'
	$chest = Write-Lane 'menu-left' "title a lane that fails with a chest open`nstep one`nneed game`ndev use 0003A7C3`nexpect engine 14 3d == 7 -- a fault"
	if (-not $ReadOnly) { Remove-Item $shut -ErrorAction SilentlyContinue }
	Test-Case 'a lane that fails with a menu open: it is shut' @($chest) 1 @('the lane left ContainerMenu open: shut', 'FASTLANE: FAIL')
	if (-not $ReadOnly -and (@(Get-Content $shut -ErrorAction SilentlyContinue) -join ',') -ne 'pad button b') { $failed++; Write-Host 'FAIL  the menu the lane left open was not shut once' -ForegroundColor Red }
	if (-not $ReadOnly) { $game.menus = 'HUD_Menu' }
	$fault = Write-Lane 'fits-fault' "title a fault before it stays a fault`nstep one`nneed game`nexpect engine 14 3d == 7 -- a fault`ndev 'fake ground done=5 '`ndev 'ground clear 1,0'`nneed reply 'done=0 ' -- begun already"
	Test-Case 'need reply after a FAIL: the lane still fails' @($fault) 1 @('FAIL +a fault', 'not judged, this save', 'FASTLANE: FAIL')

	# expect samples: one field through the last expect rules' samples.
	$samples = Write-Lane 'samples' @"
title one field through the samples
step early
need game
expect samples all charState == 0 -- before any rules
step one
need game
dev 'fake pace 15'
dev 'fake body 0:$whole,pathOff=3.0,few=none;400:pathOff=90.5;700:pathOff=2.0'
expect rules FF000801 body 1
expect samples all charState == 0 -- all stand
expect samples some pathOff >= 90 -- some far off
expect samples last pathOff <= 5 -- back at the last
expect samples all pathOff <= 40 -- never far off
expect samples some pathOff >= 200 -- never that far
expect samples last pathOff >= 5 -- far at the last
expect samples all few == 1 -- a field that is none
step two
need game
expect samples all charState == 0 -- the step before's samples
"@
	Test-Case 'expect samples: all, some and last hold or FAIL with the first sample that is not; nothing to look at is a FAIL' @($samples) 1 @('FAIL +before any rules: no expect rules in this step',
		'PASS +all stand: [0-9]+ of [0-9]+ samples', 'PASS +some far off: .*first 00\.[0-9]+ pathOff=90\.5', 'PASS +back at the last: .*pathOff=2\.0', 'FAIL +never far off: [0-9]+ are not, the first 00\.[4-5][0-9]+ pathOff=90\.5',
		'FAIL +never that far: none of', 'FAIL +far at the last: the last is .*pathOff=2\.0', 'FAIL +a field that is none: only 0 of', 'FAIL +the step before''s samples: no expect rules in this step')

	# swim.lane's own line for a body drawn upright again, on what its recordings say of bodyRise: 88 at their end, 28 to 33
	# in the middle of the swim. One that ends there is a FAIL.
	$upright = (Select-String -Path (Join-Path $PSScriptRoot 'swim.lane') -Pattern '^expect samples last bodyRise .*drawn upright again').Line
	$drawn = Write-Lane 'drawn-upright' @"
title a body drawn upright again, and one still lying
step out
need game
dev 'fake pace 15'
dev 'fake body 0:$whole,bodyRise=83;300:bodyRise=28;700:bodyRise=88'
expect rules FF000801 body 1
$upright
step lying
need game
dev 'fake body 0:$whole,bodyRise=83;300:bodyRise=33;700:bodyRise=28'
expect rules FF000801 body 1
$upright
"@
	Test-Case 'swim.lane''s drawn upright again: PASS at 88 degrees, FAIL on a recording that ends lying at 28' @($drawn) 1 @('PASS +drawn upright again.*bodyRise=88', 'FAIL +drawn upright again.*the last is .*bodyRise=28')

	Test-Case 'expect rules with no game: SKIP, nothing checked, exit 2' @($rulesPass) 2 @('SKIP', 'NOTHING CHECKED') @('  FAIL  ', '  PASS  ') $nothing

	# watch: once a second, several things on one line, until its regex; the last reading is the reply.
	$watch = Write-Lane 'watch' @"
title several things watched
step one
need game
dev 'fake body off' -- no recording of an earlier case plays over what is set here
dev 'fake set sit 0'
watch 3 'sit=3' 'describe standin' ' sit=\S+| life=\S+' 'where' 'cell=\S+' server 'listening on UDP port'
expect reply 'sit=0 .*cell=\S+ .*listening on UDP' -- its last reading
dev 'fake set sit 3'
watch 30 'sit=3' 'describe standin' ' sit=\S+' 'where' 'nothing like it'
expect reply 'sit=3 \| -$' -- ended by its regex
"@
	Test-Case 'watch: readings until its regex or its time, the last one judged' @($watch) 0 @('watched for [34] s, and /sit=3/ never came', 'PASS +its last reading', 'watched for [01] s, until /sit=3/', 'PASS +ended by its regex') @('  FAIL  ')
	$bad = Write-Lane 'watch-trimmed' "title one that never ends`nstep one`nwatch 5 ' role=run ' 'npcs 14' 'role=\S+ '"
	Test-Case 'watch, a space around the one word kept: exit 2 in -Check' @($bad, '-Check') 2 @('watch never ends by')
	foreach ($case in @(@('no pair', "watch 5 'x=1' 'where'"), @('an end that matches nothing at all', "watch 5 'x*' 'where' 'cell'"))) {
		$bad = Write-Lane 'watch-unread' "title one that does not read`nstep one`n$($case[1])"
		Test-Case "watch, $($case[0]): exit 2 in -Check" @($bad, '-Check') 2 @('watch wants <seconds>', 'does not read')
	}

	foreach ($case in @(@('no such table', 'expect rules 14 soul 5', "no table 'soul' \(there is: body\)"), @('no such rule', "expect rules 14 body 5 skip 'placed on land' skip 'placed on sea'", "has no rule 'placed on sea'"),
			@('samples with no such word', 'expect samples most charState == 0', 'expect samples wants'), @('a way of one word', 'need clear 300', 'need wants game, game2, newest Save1_00000000_1_4C616E65_SkyrimCoopLane<name>_'),
			@('a skip with no rule', 'expect rules 14 body skip', 'expect rules wants'), @('no table', 'expect rules 14', 'expect rules wants'))) {
		$bad = Write-Lane 'rules-unread' "title one that does not read`nstep one`n$($case[1])"
		Test-Case "expect rules, $($case[0]): exit 2 in -Check" @($bad, '-Check') 2 @($case[2], 'does not read')
	}

	# Our player dies, or the game loads a save nobody asked for: the scene is gone, and nothing after it is run.
	$lost = @(@('our player dies', 'Downed: no help came: our player dies (1 kill(s) asked)'), @('a load by the game itself', 'Load: about to load "Autosave1.ess" (our player is dead)'),
		@('a load nobody asked for', 'Load: about to load "Save3.ess"'))
	foreach ($case in $lost) {
		$gone = Write-Lane 'scene-lost' @"
title the scene is lost half-way
step one
need game
expect engine 14 3d == 1 -- it runs
dev 'fake log $($case[1])'
expect engine 14 3d == 1 -- judged in another scene
step two
need game
expect engine 14 3d == 1 -- and so is this
"@
		Test-Case "$($case[0]): the lane stops there, exit 4" @($gone) 4 @('PASS.*it runs', 'FASTLANE: STOPPED', 'step one: ') @('judged in another scene', 'and so is this')
	}
	$asked = Write-Lane 'load-asked' @"
title a load the lane asks for is no loss
step one
need game
dev 'console load Save3'
dev 'fake log Load: about to load "Save3.ess"'
expect engine 14 3d == 1 -- it goes on
"@
	Test-Case 'a load the lane asks for: it goes on' @($asked) 0 @('PASS.*it goes on') @('STOPPED')

	$dying = Write-Lane 'death-asked' @"
title a lane about dying
step one
need game
dev console player.kill
dev 'fake log Load: about to load "Save3.ess" (our player is dead)'
expect engine 14 3d == 1 -- after its kill
may die -- nobody helps
dev 'fake log Downed: no help came: our player dies (1 kill(s) asked)'
dev 'fake log Load: about to load "Save3.ess" (our player is dead)'
expect engine 14 3d == 1 -- after the bleed-out
dev 'fake log Load: about to load "Save3.ess"'
expect engine 14 3d == 1 -- judged in another scene
"@
	Test-Case 'a lane that kills our player: the load after a bleed-out is asked for, one more is not, exit 4' @($dying) 4 @('PASS.*after its kill', 'PASS.*after the bleed-out', 'FASTLANE: STOPPED') @('judged in another scene')

	# A lane that goes somewhere: a name that is no cell is refused before anything starts, and one the game did not take us
	# to is a FAIL, though the console said ran.
	foreach ($case in @(@('coc to no cell', 'dev console coc RiftenExterior01', "coc 'RiftenExterior01': no cell of that name"), @('coc to nothing', "dev 'console coc'", "coc '': no cell of that name"),
			@('coc to a value', "set X where 'pos=\(([0-9]+)'`ndev 'console coc `$X'", 'no cell of that name'), @('cow to no known world', "dev 'console cow Tamrel 10 0'", "cow 'Tamrel 10 0': wants a worldspace"),
			@('cow with no y', "dev 'console cow Tamriel 10'", "cow 'Tamriel 10': wants"), @('coc in a set', "set X 'console coc Riverwood' '(ran)'", 'on a dev line of its own'))) {
		$lane = Write-Lane 'no-place' "title it goes nowhere`nstep one`nneed game`n$($case[1])`nexpect engine 14 3d == 1 -- it runs"
		Test-Case "$($case[0]): refused in -Check" @($lane, '-Check') 2 @([regex]::Escape($case[2]), 'fastlane: refused, 1 check')
		Test-Case "... and in a run, before anything starts" @($lane) 2 @('fastlane: refused, 1 check') @('  PASS  ', 'server on')
	}
	$env:SKYRIMCOOP_LANE_ARRIVE = '2'
	$places = @(@('coc RiverwoodSleepingGiantInn', 'cell=000133C6 world=00000000 pos=(1.0,2.0,3.0)', 'cell=00000000 world=0000003C pos=(18000.0,-46000.0,0.0)'),
		@('coc RiverwoodBridge', 'cell=000096F3 world=0000003C pos=(21000.0,-40000.0,0.0)', 'cell=000096F3 world=0001A26F pos=(21000.0,-40000.0,0.0)'),
		@('cow Tamriel -4 -6', 'cell=00000000 world=0000003C pos=(-15000.0,-23000.0,0.0)', 'cell=00000000 world=0000003C pos=(1000.0,-23000.0,0.0)'))
	foreach ($case in $places) {
		$lane = Write-Lane 'goes' "title it goes there`nstep one`nneed game`ndev 'fake leads $($case[1])'`ndev 'console $($case[0])' -- set-up`nexpect engine 14 3d == 1 -- it runs"
		Test-Case "$($case[0]), and it is there: goes on" @($lane) 0 @('there: ', 'PASS +it runs')
		$lane = Write-Lane 'elsewhere' "title it is elsewhere`nstep one`nneed game`ndev 'fake leads $($case[2])'`ndev 'console $($case[0])' -- set-up`nexpect engine 14 3d == 1 -- it runs"
		Test-Case "$($case[0]), and it is elsewhere: FAIL, the rest of the step not run" @($lane) 1 @('FAIL +set-up: our player never came to ') @('it runs')
	}
	Remove-Item Env:SKYRIMCOOP_LANE_ARRIVE

	# A bot with no place of its own stands with our player, wherever they have gone since the join; the runner says what it gave.
	$game.here = $game.GetType()::ROAD
	foreach ($case in @(
			@('into a cell since the join: with our player there', "dev 'fake leads cell=000133C6 world=00000000 pos=(1.0,2.0,3.0)'`ndev console coc RiverwoodSleepingGiantInn", '', '000133C6 --worldspace 0 --x 1\.0 --y 2\.0 --z 3\.0'),
			@('far off outdoors since the join: with our player there', "dev 'fake leads cell=00000000 world=0000003C pos=(41984.0,512.0,-4300.0)'`ndev console cow Tamriel 10 0", '', '0 --worldspace 0000003C --x 41984\.0 --y 512\.0 --z -4300\.0'),
			@('a step off since the join: at the join''s place still', "dev 'fake leads cell=00000000 world=0000003C pos=(1100.0,2100.0,-50.0)'`ndev console cow Tamriel 0 0", '', '0 --worldspace 0000003C --x 1000\.0 --y 2000\.0 --z -50\.0'),
			@('elsewhere, and the bot has a place of its own: that one', "dev 'fake leads cell=000133C6 world=00000000 pos=(1.0,2.0,3.0)'`ndev console coc RiverwoodSleepingGiantInn", ' --cell 1A26F --worldspace 0', '--x 1000\.0 --y 2000\.0 --z -50\.0 --cell 1A26F --worldspace 0'))) {
		$lane = Write-Lane 'bot-place' "title a bot with our player`nstep one`nneed game`n$($case[1])`nbot friend$($case[2]) --seconds 1`nexpect engine 14 3d == 1 -- it goes on"
		Test-Case "our player went $($case[0])" @($lane) 0 @("bot friend: SkyrimCoopBot .*$($case[3])", 'PASS +it goes on')
		if (-not $ReadOnly) { $game.here = $game.GetType()::ROAD }
	}
	$atMenu = Write-Lane 'bot-menu' "title a bot while our game is at its main menu`nstep one`nneed game`ndev 'fake menu'`nbot friend --seconds 1`nexpect engine 14 3d == 1 -- it goes on"
	Test-Case 'a bot while our game is at its main menu: the place it had, no stop' @($atMenu) 0 @('in no world \(not in world menus=Main_Menu', 'bot friend: SkyrimCoopBot .*0 --worldspace 0000003C --x 1000\.0 --y 2000\.0', 'PASS +it goes on') @('STOPPED')
	if (-not $ReadOnly) { $game.here = $game.GetType()::ROAD }
	$slow = Write-Lane 'slow-load' "title a load nobody asked for that holds the game`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs`ndev 'fake busy 3'`ndev 'fake log Load: about to load `"Mine.ess`"'`nexpect engine 14 3d == 1 -- judged in another scene"
	Test-Case 'a stopped lane whose game answers late, in a long load: exit 4, not a game that is gone' @($slow) 4 @('did not ask for', 'STOPPED') @('the game still answers', 'judged in another scene')
	$stale = Write-Lane 'bot-stale' @"
title a bot at a place our player has left
step one
need game
set CELL 'where' 'cell=([0-9A-Fa-f]+)'
set WS 'where' 'world=([0-9A-Fa-f]+)'
dev 'fake leads cell=000133C6 world=00000000 pos=(1.0,2.0,3.0)'
dev console coc RiverwoodSleepingGiantInn
bot friend --seconds 1
expect engine 14 3d == 1 -- judged with nobody there
"@
	Test-Case 'a bot at a place the lane set and our player has left: the lane''s fault with both places, exit 4' @($stale) 4 @('the lane''s own fault', 'worldspace 0000003C, at .* went on to cell 000133C6, worldspace 0', 'STOPPED') @('judged with nobody there', 'bot friend: SkyrimCoopBot')
	if (-not $ReadOnly) { $game.here = $game.GetType()::ROAD }
	foreach ($case in @(@('player.moveto 0005622B', '0005622B'), @('0001E7D6.moveto player', '0001E7D6'))) {
		$lane = Write-Lane 'moveto-nothing' "title a moveto to nothing`nstep one`nneed game`ndev 'fake missing $($case[1])'`ndev console player.moveto 00013485 -- one that is there`ndev console $($case[0])`nexpect engine 14 3d == 1 -- judged where our player is not"
		Test-Case "$($case[0]), and the game holds no such reference: the lane's fault, exit 4" @($lane) 4 @('player\.moveto 00013485: ran', "the lane's own fault.*no reference $($case[1])", 'STOPPED') @('judged where our player is not', "$([regex]::Escape($case[0])): ran")
	}

	# Last: the game ends under the lane. Nothing it did not write after that counts for it.
	# two games: each line goes to the game it names, and their logs and values are their own
	$two = Write-Lane 'two' @'
title two games
step both
need game
need game2
dev 'fake set inWater 1'
game2 dev 'fake set charState 3'
set ONE 'describe standin' 'id=([0-9A-F]{8})'
expect engine $ONE inWater == 1 -- the first game's own value
game2 set COPY 'describe standin' 'id=([0-9A-F]{8})'
game2 expect engine $COPY charState == 3 -- the second game's own value
dev 'fake log only the first says this'
game2 dev 'fake log only the second says this'
wait until game2 'only the second' 3 -- the second game's log
expect game has 'only the first' -- the first game's log
expect game2 none 'only the first' -- not in the second's
game2 expect rules $COPY body 2 -- the second game's samples
game2 expect samples some charState == 3 -- of the second game
expect together 14 14 10 -- the same place in both
expect together 14 $COPY 10 -- not the same place
'@
	Test-Case 'two games: each line in the game it names' @($two) 1 @('the second game joined', "PASS.*the first game's own value: inWater=1", "PASS.*the second game's own value: charState=3", "PASS.*the second game's log", "PASS.*the first game's log", "PASS.*not in the second's", 'PASS.*of the second game', 'PASS.*the same place in both: 0 units', 'FAIL.*not the same place: [0-9.]+ units apart', 'game2> fake set charState 3') @("FAIL.*own value", 'SKIP')
	$keep2 = $env:SKYRIMCOOP_DEV_PORT2; $env:SKYRIMCOOP_DEV_PORT2 = "$nothing"
	$half = Write-Lane 'half' @'
title one game of two
step one
expect engine 14 3d == 1 -- the first alone
game2 expect engine 14 3d == 1 -- the second is asked
expect together 14 14 10 -- both are asked
step rest
need game2
expect engine 14 3d == 1 -- not reached
'@
	Test-Case 'the second game not there: its lines SKIP, exit 3' @($half) 3 @('no second game', 'PASS.*the first alone', 'SKIP.*the second is asked', 'SKIP.*both are asked', 'SKIP.*step rest: no game2') @('  FAIL  ', 'PASS.*not reached')
	$env:SKYRIMCOOP_DEV_PORT2 = $keep2
	$proof2 = Write-Lane 'proof2' "title x`nstep one`nexpect engine 14 3d == 1`nexpect game2 none 'said hello'"
	Test-Case 'a none on the second game wants proof of the second, not the first' @($proof2, '-Check') 2 @('shows game2 at work')
	$proof3 = Write-Lane 'proof3' "title x`nstep one`nexpect engine 14 sit == 3`ngame2 expect engine 14 sit == 0"
	Test-Case 'nothing in one game is not proved by something in the other' @($proof3, '-Check') 2 @('wants sit to be anything but nothing')
	$bad2 = Write-Lane 'bad2' "title x`nstep one`ngame2 bot x --run 1"
	Test-Case 'game2 before what is no line for a game: does not read' @($bad2, '-Check') 2 @('game2 wants dev, set')
	$crash2 = Write-Lane 'crash2' "title x`nstep one`ngame2 expect engine 14 3d == 1 -- it runs`ngame2 dev 'fake crash'"
	Test-Case 'the second game gone at the end: FAIL' @($crash2) 1 @('PASS.*it runs', 'FAIL.*the second game still answers')

	$crash = Write-Lane 'crash' @"
title a game that went down wrote nothing bad
step one
need game
expect engine 14 3d == 1 -- it runs
dev 'fake crash'
expect game none 'boom' -- nothing bad
"@
	Test-Case 'a none on the log of a game that went down: FAIL, and so is the end' @($crash) 1 @('PASS.*it runs', 'FAIL.*nothing bad: the game does not answer', 'FAIL.*the game still answers')
	$game.crashed = $false
	$crashEnd = Write-Lane 'crash-end' "title a game that goes down on the last line`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs`ndev 'fake crash'"
	Test-Case 'a game that went down on the last line: FAIL' @($crashEnd) 1 @('PASS.*it runs', 'FAIL.*the game still answers')

	# The words for the bots and the bug report (names.ps1). The judge gets made-up names: the real ones are the lane's.
	$tell = Write-Lane 'tell-no-line' "title a tell with nothing to say`nstep one`nneed game`ntell bot:friend"
	Test-Case 'tell with no line: exit 2 in -Check' @($tell, '-Check') 2 @('tell wants bot:<name>')
	$plant = Write-Lane 'plant-what' "title a plant of nothing known`nstep one`nneed game`nplant trees"
	Test-Case 'plant of something else: exit 2 in -Check' @($plant, '-Check') 2 @('plant wants names')
	. (Join-Path $PSScriptRoot 'names.ps1')
	$made = @([pscustomobject]@{ Kind = 'Windows user'; Text = 'mira'; Word = $true }, [pscustomobject]@{ Kind = 'user folder'; Text = 'C:\Users\mira'; Word = $false }, [pscustomobject]@{ Kind = 'Steam name'; Text = 'Marigold'; Word = $true })
	$files = @(New-NamesFile $work $made); $logger = [IO.File]::ReadAllText($files[1])
	$left = "  a crash logger's newest crash log: $(Split-Path $files[1] -Leaf) is left out: it may hold your Steam name"
	$planted = "$left`n$([IO.File]::ReadAllText($files[0]))"
	$cases++; if ($planted.Contains('Marigold') -or -not $logger.Contains('Marigold')) { $failed++; Write-Host 'FAIL  the Steam name goes into the crash log alone' -ForegroundColor Red } else { Write-Host 'ok    the Steam name goes into the crash log alone' }
	$clean = $planted.Replace('C:\Users\mira', '%USERPROFILE%').Replace('mira', '%USERNAME%')
	foreach ($case in @(
			@('a clean report', "head`n$clean`nMiranda came", '^$'),
			@('one with a name left', "head`n$clean`nMIRA came", '^1 Windows user still in it, 1 time'),
			@('one nothing was taken out of', $planted, '^1 user folder, 1 Windows user still in it|^1 Windows user, 1 user folder still in it'),
			@('one without the planted file', 'head', 'nothing was looked at'),
			@('one with the crash log in it', "$clean`n$logger", 'log is in it'),
			@('one that says nothing of the crash log', $clean.Replace($left, ''), "doesn't say"),
			@('one with the Steam name left', "$clean`nby Marigold", '^1 Steam name still in it, 1 time'),
			@('one whose lines with names were dropped', "$left`n$NAMES_LINE`n$NAMES_LINE", 'nothing to judge'))) {
		$cases++
		$got = Get-ReportFault $case[1] $made
		if ($got -notmatch $case[2]) { $failed++; Write-Host "FAIL  the report's judge, $($case[0]): '$got'" -ForegroundColor Red } else { Write-Host "ok    the report's judge, $($case[0])" }
	}

	$game.crashed = $false
	$crashSetup = Write-Lane 'crash-setup' "title a game that goes down in the set-up`nstep setup`nneed game`ndev 'fake crash'`nexpect engine 14 3d == 1 -- the lane's own scene`nstep one`nneed game`nexpect engine 14 3d == 1 -- judged without a game"
	Test-Case 'a game that went down in a set-up: FAIL, exit 1, never only stopped' @($crashSetup) 1 @('NO SET-UP +the lane''s own scene', 'FAIL.*the game still answers', 'FASTLANE: FAIL') @('judged without a game', 'STOPPED')
	$game.crashed = $false

	# -Quit: the game is quit at the lane's end, and SKSE's log says whether it crashed.
	$quitLane = Write-Lane 'quit' "title a game that is quit at the end`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs"
	$leftLane = Write-Lane 'quit-left' "title a game that is quit with no session`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs`ndev session leave"
	$deadLane = Write-Lane 'quit-dead' "title a lane that is stopped is not quit`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs`ndev 'fake life 2'"
	$saysLane = Write-Lane 'quit-says' "title a lane about the quit`nquitsays 'Quit: done with it'`nstep one`nneed game`nexpect engine 14 3d == 1 -- it runs"
	$game.skseLog = Join-Path $work 'skse64.log'
	$enders = @(
			@{ Name = 'a game that ends well: PASS'; Log = 'minidumps enabled'; Words = 'clean'; Code = 0; Has = 'PASS.*the game ends well.*its session ended first' },
			@{ Name = 'a lane that had left its session: PASS, and says what it did not test'; Log = 'minidumps enabled'; Words = 'clean'; Left = $true; Code = 0; Has = 'PASS.*the game ends well.*NO SESSION was left' },
			@{ Name = 'goodbyes that took too long: FAIL'; Log = 'minidumps enabled'; Words = 'clean'; Bye = ' (its goodbyes took too long: not waited for)'; Code = 1; Has = 'FAIL.*the game ends well: its session ended, .*too long' },
			@{ Name = 'a game that crashes as it is quit: FAIL'; Log = 'minidumps enabled'; Words = 'Skyrim has crashed. A minidump is being written'; Code = 1; Has = 'FAIL.*the game ends well: SKSE: Skyrim has crashed' },
			@{ Name = 'a game started without SKSE.s minidumps: not judged, FAIL'; Log = 'no dumps'; Words = 'clean'; Code = 1; Has = 'FAIL.*the game ends well: not quit' },
			@{ Name = 'a game that ends with an error code and no word of SKSE.s: FAIL'; Log = 'minidumps enabled'; Words = 'clean'; Exit = 5; Code = 1; Has = 'FAIL.*the game ends well: exit code 0x00000005' },
			@{ Name = 'a game that leaves its friends without a goodbye: FAIL'; Log = 'minidumps enabled'; Words = 'clean'; Mute = $true; Code = 1; Has = 'FAIL.*the game ends well: its log does not say' },
			@{ Name = 'a lane that was stopped: not judged, exit 4'; Log = 'minidumps enabled'; Words = 'clean'; Dead = $true; Code = 4; Has = 'STOPPED'; Not = 'the game ends well' },
			@{ Name = 'the log says what the lane wants of the quit: PASS'; Log = 'minidumps enabled'; Words = 'clean'; Says = $true; Line = 'Quit: done with it (fake)'; Code = 0; Has = 'PASS.*the game ends well' },
			@{ Name = 'the log does not say it: FAIL'; Log = 'minidumps enabled'; Words = 'clean'; Says = $true; Code = 1; Has = 'FAIL.*the game ends well: its log does not say at the quit: Quit: done with it' },
			@{ Name = 'the log said it before the quit only: FAIL'; Log = 'minidumps enabled'; Words = 'clean'; Says = $true; Early = 'Quit: done with it'; Code = 1; Has = 'FAIL.*the game ends well: its log does not say at the quit' })
	foreach ($end in $enders) {
		$game.crashed = $false; $game.lastWords = $end.Words; if ($end.Mute) { $game.goodbye = [NullString]::Value } else { $game.goodbye = "$($end.Bye)" }
		$game.quitLine = "$($end.Line)"
		Set-Content $game.LogPath "SkyrimCoop log (fake)`n$($game.steam)`n$($end.Early)"
		$gone = "$($game.skseLog).end"; Remove-Item $gone -ErrorAction SilentlyContinue
		Set-Content $game.skseLog $end.Log
		$game.process = [Diagnostics.Process]::Start((New-Object Diagnostics.ProcessStartInfo -Property @{ FileName = $shell; Arguments = "-NoProfile -Command `"for (`$i = 0; `$i -lt 600 -and -not (Test-Path '$gone'); `$i++) { Start-Sleep -Milliseconds 200 }; exit $([int]$end.Exit)`""; UseShellExecute = $false; CreateNoWindow = $true }))
		$env:SKYRIMCOOP_LANE_GAME = $game.process.Id
		Test-Case "quit: $($end.Name)" @($(if ($end.Left) { $leftLane } elseif ($end.Dead) { $deadLane } elseif ($end.Says) { $saysLane } else { $quitLane }), '-Quit') $end.Code @($end.Has) @($end.Not | Where-Object { $_ })
		$game.life = '0'
		if (-not $game.process.HasExited) { $game.process.Kill() }
	}
	Remove-Item Env:SKYRIMCOOP_LANE_GAME; $game.process = $null; $game.crashed = $false; $game.quitLine = ''
	Test-Case 'quit: a lane about the quit played without -Quit: SKIP, never a silent pass' @($saysLane) 3 @('SKIP.*the game ends well.*play it with -Quit')
	Test-Case 'quit: quitsays with no text, and after a step: refused' @((Write-Lane 'quit-nosay' "title no text`nquitsays`nstep one`nquitsays 'x'"), '-Check') 2 @('quitsays wants one text', 'quitsays belongs before the first step')
	Test-Case 'quit: no game there: SKIP, never a silent pass' @($basic, '-Quit') 3 @('SKIP.*the game ends well') @() $nothing
	Test-Case 'quit: not with -NoGame' @($quitLane, '-Quit', '-NoGame') 2 @('not with -NoGame')
} finally {
	$game.Stop(); $game2.Stop()
	Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
	Remove-Item Env:SKYRIMCOOP_DEV_PORT, Env:SKYRIMCOOP_DATA -ErrorAction SilentlyContinue
	Remove-Item Env:SKYRIMCOOP_DEV_TOKEN -ErrorAction SilentlyContinue
	Remove-Item Env:SKYRIMCOOP_LANE_ARRIVE -ErrorAction SilentlyContinue
}

Write-Host ''
if ($failed) { Write-Host "selftest: $failed of $cases cases failed" -ForegroundColor Red; exit 1 }
Write-Host "selftest: all $cases cases came out as they should" -ForegroundColor Green
exit 0
