# The fast lane's runner tested against a faked game: no game is started. A small TCP server here speaks the game's dev
# channel (auth <token>, then a line a command, one line back) well enough for the runner: `where`, `session status |
# join | leave`, `log path | flush` (a log file of its own, with the hello line a join writes), `describe` (a player, a
# stand-in, a horse by name:), `lookat`, `pickinfo`, `console`, `swim find`, `ride order` and `standins`. Its stand-in's
# fields are set from the lane itself with `dev 'fake set <field> <value>'`, its 3D's walk with `dev 'fake smooth
# good|back|still'` (each describe moves it 10 units on, or now and then 30 back) and whether lookat brings the
# crosshair on with `dev 'fake aim on|off'`. `dev 'fake body <ms>:<field>=<value>,...;<ms>:...'` plays fields over time from
# its first describe on (gone=1: no such reference), a describe answered each `fake pace <ms>`. `fake ground <answer>` is what
# `ground clear` says from then on, `fake walker <n>` puts someone on the way for its next n answers.
# The server and the bot are the real ones (build them first: xmake build -j 4 SkyrimCoopServer SkyrimCoopBot).
#
#   tools\fastlane\selftest.ps1 [-Mode releasedbg]
#
# Exit code: 0 when every case came out as it should, 1 when one did not.
[CmdletBinding()]
param([string]$Mode = 'releasedbg')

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
	bool joined, aim = true;
	int looks;
	string smooth = "good";
	int reads;
	string[] body = null;
	int pace = 0;
	string ground = "clear=1 points=3 rays=21";
	int walkers = 0;
	System.Diagnostics.Stopwatch played;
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
		File.WriteAllText(logPath, "SkyrimCoop log (fake)\n");
		listener = new TcpListener(IPAddress.Loopback, 0);
		listener.Start();
		thread = new Thread(Serve);
		thread.IsBackground = true;
		thread.Start();
	}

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
					var reader = new StreamReader(stream, Encoding.ASCII);
					var writer = new StreamWriter(stream, Encoding.ASCII);
					writer.NewLine = "\n";
					writer.AutoFlush = true;
					var first = reader.ReadLine();
					if (first != "auth " + token) { writer.WriteLine("error: bad token"); continue; }
					writer.WriteLine("ok");
					string line;
					while ((line = reader.ReadLine()) != null) {
						lock (heard) { heard.Add(line); }
						writer.WriteLine(Answer(line.Trim()));
					}
				}
			} catch { }
		}
	}

	static string F(double v) { return v.ToString("0.0", CultureInfo.InvariantCulture); }

	string StandIn()
	{
		reads++;
		if (smooth == "good") { y3d += 10; }
		else if (smooth == "back") { y3d += (reads % 4 == 0) ? -30 : 10; }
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
		foreach (var kv in standIn) { sb.Append(" " + kv.Key + "=" + kv.Value); }
		return sb.ToString();
	}

	string Answer(string c)
	{
		var w = c.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
		if (w.Length == 0) { return "error: empty"; }
		switch (w[0]) {
		case "where":
			return "cell=00000000 world=0000003C pos=(1000.0,2000.0,-50.0) heading=0 flags=0";
		case "session":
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
			return "error: usage: session [host | join <host[:port]> | leave | status]";
		case "log":
			if (w.Length == 2 && w[1] == "path") { return logPath; }
			if (w.Length == 2 && w[1] == "flush") { return "flushed"; }
			return "error: usage: log [path | flush]";
		case "fake":
			if (w.Length == 4 && w[1] == "set") { standIn[w[2]] = w[3]; return "set"; }
			if (w.Length == 3 && w[1] == "body") { body = w[2] == "off" ? null : w[2].Split(';'); played = null; standIn.Remove("gone"); return "body"; }
			if (w.Length == 3 && w[1] == "pace") { pace = int.Parse(w[2]); return "pace " + pace; }
			if (w.Length == 3 && w[1] == "walker") { walkers = int.Parse(w[2]); return "walker"; }
			if (w.Length >= 3 && w[1] == "ground") { ground = c.Substring(c.IndexOf("ground ") + 7); return "ground"; }
			if (w.Length == 3 && w[1] == "smooth") { smooth = w[2]; return "smooth " + smooth; }
			if (w.Length == 3 && w[1] == "aim") { aim = w[2] == "on"; looks = 0; return "aim " + w[2]; }
			if (w.Length >= 3 && w[1] == "log") { Log(c.Substring(c.IndexOf("log ") + 4)); return "logged"; }
			return "error: fake set <field> <value> | fake smooth good|back|still | fake aim on|off | fake log <line>";
		case "describe":
			if (w.Length < 2) { return "error: usage"; }
			var what = c.Substring(9).Trim().ToLowerInvariant();
			if (what == "player" || what == "14" || what == "00000014") { return "what=player found=1 id=00000014 3d=1 x=1000.0 y=2000.0 z=-50.0 charState=0 driver=engine"; }
			if (what == "standin" || what == "standin 2" || what == "ff000801") { return StandIn(); }
			if (what == "name:horse" || what == "1abcd" || what == "0001abcd") { return "what=name found=1 id=0001ABCD 3d=1 rider=none mounted=0"; }
			return "what=" + what + " found=0";
		case "lookat":
			if (w.Length >= 2 && w[1] == "stop") { return "stopped looking"; }  // the view stays where it turned to
			if (w.Length >= 2 && (w[1] == "0001ABCD" || w[1] == "FF000801")) { looks++; return "looking at " + w[1]; }
			return "error: no such reference";
		case "pickinfo":
			if (w.Length != 2) { return "error: usage: pickinfo <refHex>"; }
			return "ref=" + w[1] + " loaded3D=1 player=150 pick: target=" + (aim && looks >= 2 ? w[1] : "none") + " targetActor=none grab=none hit=(0,0,0)";
		case "console":
			return "ran";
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
$game = New-Object FakeSkyrimGame($token, (Join-Path $work 'SkyrimCoop.log'))
$env:SKYRIMCOOP_DEV_TOKEN = $tokenFile

function Write-Lane([string]$name, [string]$text) {
	$p = Join-Path $work "$name.lane"
	Set-Content -Path $p -Value $text -Encoding ascii
	return $p
}

$failed = 0
$cases = 0
# One case: the runner on a lane, its exit code and lines its output must (and must not) hold.
function Test-Case([string]$name, [string[]]$argv, [int]$code, [string[]]$has = @(), [string[]]$hasNot = @(), [int]$devPort = 0) {
	$script:cases++
	$env:SKYRIMCOOP_DEV_PORT = if ($devPort) { "$devPort" } else { "$($game.Port)" }
	$out = & powershell -NoProfile -ExecutionPolicy Bypass -File $runner @argv -Mode $Mode 2>&1 | Out-String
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
	Test-Case 'no game: the bot and server checks pass, the game lines SKIP' @($basic) 0 @('PASS.*the bot is welcomed', 'PASS.*the server took it', 'SKIP', 'no game', 'PASS.*the bot ended well') @('  FAIL  ') $nothing
	Test-Case '-NoGame with a game up: the same' @($basic, '-NoGame') 0 @('PASS.*the bot is welcomed', 'SKIP', 'not looked for') @('  FAIL  ')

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
	if (-not ($game.heard -contains 'session leave')) { $failed++; Write-Host 'FAIL  the runner took the game out of the session at the end: no session leave heard' -ForegroundColor Red } else { Write-Host 'ok    the runner took the faked game out of the session at the end' }
	$cases++

	$engineFail = Write-Lane 'engine-fail' @"
title an engine field that never comes is a FAIL
step one
need game
dev 'fake set charState 0'
set COPY 'describe standin' 'id=([0-9A-F]{8})'
expect engine `$COPY charState == 5 1 -- never swims
"@
	Test-Case 'an engine field that never comes: FAIL, exit 1' @($engineFail) 1 @('FAIL.*never swims', 'charState=0')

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

	# A log with no line in the whole run was not read: a none on it is a FAIL, not a pass on nothing.
	$empty = Write-Lane 'empty' @"
title a none on a log that was never written is a FAIL
step one
need game
expect bot:nobody none 'anything' -- nothing looked at
"@
	Test-Case 'none on a source with no lines at all: FAIL, exit 1' @($empty) 1 @('FAIL.*nothing looked at.*has no line at all')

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

	$aimFail = Write-Lane 'aim-fail' @"
title a crosshair that never comes on its reference is a FAIL, and the press after it does not run
step one
need game
dev 'fake aim off'
aim name:horse 2 -- never on
press name:horse console 'activate' -- not pressed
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
"@
	Test-Case 'need clear: PASS on clear ground, a FAIL naming what is met, a FAIL on no answer' @($ground) 1 @('PASS +a clear way: clear=1', 'PASS +runs after it', 'PASS +someone who moves on: clear=1',
		'FAIL +a way with a rock: the ground is not clear: clear=0 along=128 .*base=00012345', 'FAIL +no answer: the ground could not be looked at: error: no physics') @('does not run after')
	Test-Case 'need clear with no game: SKIP' @($ground) 0 @('SKIP') @('  FAIL  ', '  PASS  ') $nothing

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

	Test-Case 'expect rules with no game: SKIP' @($rulesPass) 0 @('SKIP') @('  FAIL  ', '  PASS  ') $nothing

	foreach ($case in @(@('no such table', 'expect rules 14 soul 5', "no table 'soul' \(there is: body\)"), @('no such rule', "expect rules 14 body 5 skip 'placed on land' skip 'placed on sea'", "has no rule 'placed on sea'"),
			@('samples with no such word', 'expect samples most charState == 0', 'expect samples wants'), @('a way of one word', 'need clear 300', 'need wants game, or clear'),
			@('a skip with no rule', 'expect rules 14 body skip', 'expect rules wants'), @('no table', 'expect rules 14', 'expect rules wants'))) {
		$bad = Write-Lane 'rules-unread' "title one that does not read`nstep one`n$($case[1])"
		Test-Case "expect rules, $($case[0]): exit 2 in -Check" @($bad, '-Check') 2 @($case[2], 'does not read')
	}
} finally {
	$game.Stop()
	Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
	Remove-Item Env:SKYRIMCOOP_DEV_PORT -ErrorAction SilentlyContinue
	Remove-Item Env:SKYRIMCOOP_DEV_TOKEN -ErrorAction SilentlyContinue
}

Write-Host ''
if ($failed) { Write-Host "selftest: $failed of $cases cases failed" -ForegroundColor Red; exit 1 }
Write-Host "selftest: all $cases cases came out as they should" -ForegroundColor Green
exit 0
