# Puts a prepared payload into one machine's Skyrim folder, or takes it out again. Run on that machine; install.sh
# prepares the payload (SKSE64, the Address Library file, Crash Logger, the plugin and its ini) and runs this on the
# host and, over ssh, on the VM.
#
#   install.ps1 -Game <game folder> -Payload <folder laid out like the game folder> -Record <file> [-Expect <hash list>]
#   install.ps1 -Game <game folder> -Undo -Record <file>
#
#   install.ps1 -Game <game folder> -Later -Record <file>    (only looks whether an undo would be refused)
#
# Install: every file of the payload is copied to the same place under the game folder and its hash checked after. A
# file that was there already is first copied to a backup folder beside the record; the record lists every file
# written, its hash and its backup, one line each, and every folder made for them. Nothing is written while the game
# runs.
# Undo: every file in the record that still has the hash we wrote is moved out of the game folder (into the record's
# "removed" folder, never deleted) and its backup, if any, put back; a file that changed since is left alone and named.
# It refuses, before touching anything, a record of an install into another folder, and while a later install into the same folder has a file in common with it.
# The folders the install made are taken out once empty. Nothing outside the record is touched.
param(
	[Parameter(Mandatory)] [string]$Game,
	[string]$Payload = '',
	[Parameter(Mandatory)] [string]$Record,
	[string]$Expect = '',  # install.sh's hash list of the payload: checked before anything is written
	[switch]$Undo,
	[switch]$Later         # only look whether -Undo would be refused for a later install's sake; exit 1 when it would
)
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath (Join-Path $Game 'SkyrimSE.exe'))) { throw "No SkyrimSE.exe in $Game" }
if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) { throw 'Skyrim is running: stop it first' }
if (Get-Process Fallout4 -ErrorAction SilentlyContinue) { throw 'Fallout 4 is running: the rig runs one game at a time' }
$Game = (Resolve-Path -LiteralPath $Game).Path
$recordDir = Split-Path -Parent $Record
function Hash([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }

# One folder, however it was written: other slashes, a slash at the end, .. in it, capitals (compared with -ne)
function Same-Form([string]$folder) {
	if (-not $folder) { return '' }
	try { $folder = [IO.Path]::GetFullPath($folder) } catch { }
	$folder.Replace('/', '\').TrimEnd('\')
}
# A record's file paths, the time and the game folder of its first line; $null for the time when that can't be read
function Read-Record([string]$path) {
	$text = @(Get-Content -LiteralPath $path); $made = $null; $into = ''
	if ($text.Count -and $text[0] -match 'rig install (\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d) into (.+)$') { $made = $matches[1]; $into = Same-Form $matches[2].Trim() }
	@{ Made = $made; Into = $into; Files = @($text | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object { ($_ -split "`t")[0] }) }
}
# Installs lie on top of each other: undone out of turn, an older one takes out files a newer one still counts on, or
# puts its old copies over them. So the live records (not renamed "undone") written later beside this one, into the
# same game folder, with a file in common: those are undone first. One whose first line can't be read counts as later.
if ($Undo -or $Later) {
	if (-not (Test-Path -LiteralPath $Record)) { throw "No record at $Record" }
	$mine = Read-Record $Record; $over = @()
	if ($mine.Into -ne (Same-Form $Game)) {
		"REFUSED, nothing touched: $(Split-Path -Leaf $Record) is an install into $(if ($mine.Into) { $mine.Into } else { 'a folder its first line does not tell' }), not into $Game"
		exit 1
	}
	foreach ($other in Get-ChildItem -LiteralPath $recordDir -File | Where-Object { $_.Name -match '^(host|vm)-record.*\.tsv$' -and $_.Name -ne (Split-Path -Leaf $Record) }) {
		$its = Read-Record $other.FullName
		if ($its.Made -and $mine.Made -and ($its.Made -le $mine.Made -or $its.Into -ne $mine.Into)) { continue }
		$both = @($its.Files | Where-Object { $mine.Files -contains $_ })
		if ($both.Count) { $over += "$($other.Name) (installed $(if ($its.Made) { $its.Made } else { 'at a time that can not be read' }), $($both.Count) of the same files, $($both[0]) among them)" }
	}
	if ($over.Count) {
		"REFUSED, nothing touched: later installs lie on top of $(Split-Path -Leaf $Record). Newer installs are undone first: $($over -join '; ')"
		"If a newer one's undo can't finish because files of it were changed since: look at the files that undo lists, then rename that record to <its name>.undone-<date> by hand, only on the word of the host's user"
		exit 1
	}
	if ($Later) { "no later install lies on top of $(Split-Path -Leaf $Record)"; exit 0 }
}

if ($Undo) {
	$removed = Join-Path $recordDir ("removed-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
	$kept = 0; $back = 0; $gone = 0; $dirs = @()
	foreach ($line in Get-Content -LiteralPath $Record) {
		if ($line.StartsWith("#dir`t")) { $dirs += $line.Substring(5); continue }
		if (-not $line -or $line.StartsWith('#')) { continue }
		$rel, $hash, $backup = $line -split "`t"
		$target = Join-Path $Game $rel
		if (-not (Test-Path -LiteralPath $target)) { "gone already: $rel"; $gone++ }
		elseif ((Hash $target) -ne $hash) { "CHANGED since install, left alone: $rel"; $kept++; continue }
		else {
			$to = Join-Path $removed $rel
			New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
			Move-Item -LiteralPath $target -Destination $to
		}
		if ($backup -and $backup -ne '-') {
			Copy-Item -LiteralPath $backup -Destination $target -Force
			if ((Hash $target) -ne (Hash $backup)) { throw "restoring $rel from its backup: the hash differs after the copy" }
			$back++
		}
	}
	# The folders the install made, deepest first (each was recorded after its parent), taken out only when empty
	$dirsGone = 0
	[array]::Reverse($dirs)
	foreach ($rel in $dirs) {
		$dir = Join-Path $Game $rel
		if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
		if (@(Get-ChildItem -LiteralPath $dir -Force).Count -eq 0) { Remove-Item -LiteralPath $dir; $dirsGone++ }
		else { "folder not empty, left: $rel" }
	}
	"undone: our files moved to $removed; $back earlier files put back; $kept changed files left alone; $gone were gone already; $dirsGone empty folders the install made taken out"
	if ($kept -gt 0) { exit 1 }
	exit 0
}

if (-not $Payload) { throw '-Payload is needed to install' }
if (Test-Path -LiteralPath $Record) { throw "A record is already at ${Record}: undo that install first (-Undo), or name a new record" }
$Payload = (Resolve-Path -LiteralPath $Payload).Path
# The payload as install.sh made it (a copy over ssh must not be trusted blind): "<sha256>  <relative path>" lines
if ($Expect) {
	$listed = 0
	foreach ($line in Get-Content -LiteralPath $Expect) {
		if (-not $line.Trim()) { continue }
		$hash = $line.Substring(0, 64).ToLowerInvariant(); $rel = $line.Substring(64).TrimStart(' ', '*').Replace('/', '\')
		$file = Join-Path $Payload $rel
		if (-not (Test-Path -LiteralPath $file)) { throw "the payload lacks $rel" }
		if ((Hash $file) -ne $hash) { throw "the payload's $rel is not the file install.sh made (hash differs)" }
		$listed++
	}
	$present = @(Get-ChildItem -LiteralPath $Payload -Recurse -File).Count
	if ($present -ne $listed) { throw "the payload holds $present files, its list $listed" }
	"payload checked: $listed files, every hash as listed"
}
$backupDir = Join-Path $recordDir ("backup-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $recordDir | Out-Null
$lines = @("# SkyrimCoop rig install $(Get-Date -Format s) into $Game", "# relative path`tsha256 written`tbackup of what was there before (- for none)")
$written = 0; $replaced = 0
foreach ($file in Get-ChildItem -LiteralPath $Payload -Recurse -File) {
	$rel = $file.FullName.Substring($Payload.Length).TrimStart('\', '/')
	$target = Join-Path $Game $rel
	$want = Hash $file.FullName
	$backup = '-'
	if (Test-Path -LiteralPath $target) {
		# Backed up even when it is the same file: undo then puts back exactly what was there, whoever put it there.
		$backup = Join-Path $backupDir $rel
		New-Item -ItemType Directory -Force (Split-Path -Parent $backup) | Out-Null
		Copy-Item -LiteralPath $target -Destination $backup
		if ((Hash $backup) -ne (Hash $target)) { throw "backing up ${rel}: the hash differs after the copy" }
		$replaced++
	}
	# Folders made for it are recorded ("#dir", parents first), so undo can take them out again when they are empty
	$made = @(); $dir = Split-Path -Parent $target
	while (-not (Test-Path -LiteralPath $dir)) { $made = @($dir) + $made; $dir = Split-Path -Parent $dir }
	New-Item -ItemType Directory -Force (Split-Path -Parent $target) | Out-Null
	foreach ($d in $made) { $lines += "#dir`t" + $d.Substring($Game.Length).TrimStart('\') }
	Copy-Item -LiteralPath $file.FullName -Destination $target -Force
	if ((Hash $target) -ne $want) { throw "copying ${rel}: the hash differs after the copy" }
	$lines += "$rel`t$want`t$backup"
	# written as it goes: an install stopped half way can still be undone
	Set-Content -LiteralPath $Record -Value $lines -Encoding utf8
	$written++
}
"installed $written files into $Game ($replaced replaced, their old copies in $backupDir); record: $Record"
