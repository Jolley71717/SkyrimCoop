# The real names and numbers of this PC and its user, for the lane that checks the bug report (report.lane): a report
# scrubbed of made-up ones proves nothing about these. They are read here as the lane runs, put into a file the report
# gathers (a crash logger's log, which is what names them in earnest), looked for in the report, and never printed: a line
# of the lane's output says kinds and counts alone. fastlane.ps1 reads this file.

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
# The file with all of them, in the log's folder $folder, named as a crash logger's; its path.
function New-NamesFile([string]$folder, $names) {
	$path = Join-Path $folder "crash-fastlane-$(Get-Date -Format 'yyyy-MM-dd-HH-mm-ss').log"
	$lines = @($NAMES_LINE) + @($names | ForEach-Object { "  a line of a crash log with $($_.Text) in it"; "path=`"$($_.Text)`"" }) + @($NAMES_LINE)
	[IO.File]::WriteAllLines($path, $lines, (New-Object Text.UTF8Encoding $false))
	return $path
}
# What is wrong with the report $text, or ''. $names: what it must not hold; the planted file must be in it.
function Get-ReportFault([string]$text, $names) {
	$kept = [regex]::Matches($text, [regex]::Escape($NAMES_LINE)).Count
	if ($kept -ne 2) { return "the file with the names is not in it whole ($kept of its 2 plain lines): nothing was looked at" }
	if ([regex]::Matches($text, 'a line of a crash log with ').Count -ne $names.Count) { return 'the lines with the names are not all in it: nothing to judge' }
	$left = @($names | Where-Object { (Get-NameRegex $_).IsMatch($text) })
	if ($left.Count) {
		$times = 0; foreach ($n in $left) { $times += (Get-NameRegex $n).Matches($text).Count }
		return "$(Get-KindCounts $left) still in it, $times time(s)"
	}
	return ''
}
