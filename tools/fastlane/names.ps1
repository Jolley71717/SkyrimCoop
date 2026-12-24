# The real names and numbers of this PC and its user, for the lane that checks the bug report (report.lane): a report
# scrubbed of made-up ones proves nothing about these. They are read here as the lane runs, put into a file the report
# gathers, looked for in the report, and never printed: a line of the lane's output says kinds and counts alone. The game is
# off Steam in a lane, so the mod doesn't know the user's Steam name: that one is only in a crash logger's log, which the
# report must leave out for that very reason, and say so. fastlane.ps1 reads this file.

# Every name, as @{ Kind; Text; Word }. Word: matched as a whole word. $players: the players' names of this session.
function Get-RealNames([string[]]$players) {
	$out = New-Object System.Collections.ArrayList
	$add = { param($kind, $text, $word) if ($text -and $text.Length -ge 3 -and -not ($out | Where-Object { $_.Text -eq $text })) { [void]$out.Add([pscustomobject]@{ Kind = $kind; Text = [string]$text; Word = [bool]$word }) } }
	$profileDir = [Environment]::GetFolderPath('UserProfile')
	& $add 'user folder' $profileDir $false
	& $add 'user folder' $profileDir.Replace('\', '/') $false
	& $add 'user folder' $profileDir.Replace('\', '\\') $false
	& $add 'Windows user' ([Environment]::UserName) $true
	& $add 'computer' ([Environment]::MachineName) $true
	$steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
	$users = if ($steam) { Join-Path $steam 'config\loginusers.vdf' }
	if ($users -and (Test-Path $users)) {
		$text = [IO.File]::ReadAllText($users, [Text.Encoding]::UTF8)
		foreach ($m in [regex]::Matches($text, '"(7656119[0-9]{10})"\s*\{([^}]*)\}')) {
			$id = $m.Groups[1].Value; $account = [uint64]$id - 76561197960265728
			& $add 'Steam id' $id $true
			& $add 'Steam id' "[U:1:$account]" $false
			& $add 'Steam id' "STEAM_0:$($account % 2):$([Math]::Floor($account / 2))" $false
			# the account the game runs under: its name is the one the others see
			if ($m.Groups[2].Value -match '"MostRecent"\s*"1"' -and $m.Groups[2].Value -match '"PersonaName"\s*"([^"]+)"') { & $add 'Steam name' $Matches[1] $true }
		}
	}
	foreach ($ip in @(Get-NetIPAddress -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress -notmatch '^(127\.|::1$)' })) { & $add 'address' ($ip.IPAddress -replace '%.*$', '') $true }
	foreach ($p in $players) { & $add 'player' $p $true }
	return , $out.ToArray()
}
function Get-NameRegex($name) {
	$re = [regex]::Escape($name.Text)
	if ($name.Word) { $re = '(?<![\p{L}\p{N}_])' + $re + '(?![\p{L}\p{N}_])' }
	return [regex]::new($re, 'IgnoreCase')
}
function Get-KindCounts($names) { return (@($names | Group-Object Kind | ForEach-Object { "$($_.Count) $($_.Name)" }) -join ', ') }

$NAMES_LINE = 'fastlane: this line has no name in it and stays'
$LOGGER_LINE = 'fastlane: a crash logger wrote this'
# The two files, in the log's folder $folder; their paths. One named as the mod's own hang report: all the names a game off
# Steam can know. One named as a crash logger's: every one.
function New-NamesFile([string]$folder, $names) {
	$now = Get-Date; $utf8 = New-Object Text.UTF8Encoding $false
	$linesOf = { param($some) $some | ForEach-Object { "  a line of a crash log with $($_.Text) in it"; "path=`"$($_.Text)`"" } }
	$hang = Join-Path $folder "SkyrimCoop-hang-$($now.ToString('yyyy-MM-dd_HH-mm-ss')).txt"
	[IO.File]::WriteAllLines($hang, [string[]](@($NAMES_LINE) + @(& $linesOf @($names | Where-Object { $_.Kind -ne 'Steam name' })) + @($NAMES_LINE)), $utf8)
	$logger = Join-Path $folder "crash-fastlane-$($now.ToString('yyyy-MM-dd-HH-mm-ss')).log"
	[IO.File]::WriteAllLines($logger, [string[]](@($LOGGER_LINE) + @(& $linesOf $names) + @($LOGGER_LINE)), $utf8)
	return $hang, $logger
}
# What is wrong with the report $text, or ''. $names: what it must not hold; the first planted file must be in it, and of the
# crash logger's its name alone, with the reason.
function Get-ReportFault([string]$text, $names) {
	$kept = [regex]::Matches($text, [regex]::Escape($NAMES_LINE)).Count
	if ($kept -ne 2) { return "the file with the names is not in it whole ($kept of its 2 plain lines): nothing was looked at" }
	if ($text.Contains($LOGGER_LINE)) { return "a crash logger's log is in it, with the user's Steam name not known" }
	if ($text -notmatch "a crash logger's newest crash log: crash-fastlane-[-0-9]+\.log is left out: ") { return "it doesn't say that a crash logger's log is left out" }
	if ([regex]::Matches($text, 'a line of a crash log with ').Count -ne @($names | Where-Object { $_.Kind -ne 'Steam name' }).Count) { return 'the lines with the names are not all in it: nothing to judge' }
	$left = @($names | Where-Object { (Get-NameRegex $_).IsMatch($text) })
	if ($left.Count) {
		$times = 0; foreach ($n in $left) { $times += (Get-NameRegex $n).Matches($text).Count }
		return "$(Get-KindCounts $left) still in it, $times time(s)"
	}
	return ''
}
