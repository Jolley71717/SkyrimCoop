# Is every game archive (.bsa) of a Data folder as long as its own index says? A download cut off half-way leaves one that
# the game still opens: it reads past the end and takes what it gets for a model, and dies far from any fault of ours.
#
#   archives.ps1 <the game's Data folder>     reads only: each archive's index and its length, never what is in it
#   archives.ps1 selftest
#
# One line: "archives: N whole", or "this PC's game files are damaged: <name> (...)" with every one that is. The length is
# all it looks at: bytes gone wrong inside a file of the right length are not seen.
# Exit code: 0 all whole, 1 damaged, 2 not looked at (no such folder, no archive in it, one that can't be read).
param([Parameter(Mandatory, Position = 0)][string]$Data)
$ErrorActionPreference = 'Stop'
if (-not ('GameArchive' -as [type])) {
	Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.IO;

public static class GameArchive
{
	// '' when the file is as long as its index says, else why it is not
	public static string Fault(string path)
	{
		using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
		using (var read = new BinaryReader(file)) {
			long size = file.Length;
			try {
				if (read.ReadUInt32() != 0x00415342) return "it does not begin as an archive";
				uint version = read.ReadUInt32();
				if (version != 104 && version != 105) throw new InvalidDataException("an index of version " + version + ", not known here");
				uint start = read.ReadUInt32(), flags = read.ReadUInt32(), folders = read.ReadUInt32(), files = read.ReadUInt32();
				read.ReadUInt32();  // the folder names' length
				uint names = read.ReadUInt32();
				int  record = version == 105 ? 24 : 16;
				file.Position = start;
				var counts = new uint[Math.Min(folders, (uint)(size / record))];
				for (int i = 0; i < counts.Length; i++) {
					read.ReadUInt64();
					counts[i] = read.ReadUInt32();
					file.Position += record - 12;
				}
				long needs = 0, seen = 0, past = 0;
				for (int i = 0; i < counts.Length; i++) {
					if ((flags & 1) != 0) { int name = read.ReadByte(); file.Position += name; }
					for (uint j = 0; j < counts[i]; j++) {
						read.ReadUInt64();
						long length = read.ReadUInt32() & 0x3FFFFFFF, end = read.ReadUInt32() + length;
						seen++;
						if (end > size) past++;
						if (end > needs) needs = end;
					}
				}
				if (seen != files) return "its index lists " + seen + " files and says " + files;
				if ((flags & 2) != 0) needs = Math.Max(needs, file.Position + names);
				return needs <= size ? "" : size + " bytes long, its index needs " + needs + ": " + past + " of its " + files + " files lie past its end";
			} catch (EndOfStreamException) {
				return size + " bytes long: it ends inside its own index";
			}
		}
	}
}
'@
}
# What is wrong with a Data folder's archives: the line to say, and the exit code
function Read-Archives([string]$folder) {
	if (-not (Test-Path -LiteralPath $folder -PathType Container)) { return @("archives not looked at: no folder $folder", 2) }
	$all = @(Get-ChildItem -LiteralPath $folder -File | Where-Object { $_.Extension -eq '.bsa' } | Sort-Object Name)
	if (-not $all.Count) { return @("archives not looked at: none in $folder", 2) }
	$bad = @()
	foreach ($a in $all) {
		try { $why = [GameArchive]::Fault($a.FullName) } catch { return @("archives not looked at: $($a.Name) can't be read ($($_.Exception.GetBaseException().Message))", 2) }
		if ($why) { $bad += "$($a.Name) ($why)" }
	}
	if ($bad.Count) { return @("this PC's game files are damaged: $($bad -join '; ')", 1) }
	return @("archives: $($all.Count) whole", 0)
}
if ($Data -ne 'selftest') { $line, $code = Read-Archives $Data; Write-Output $line; exit $code }

$work = Join-Path ([IO.Path]::GetTempPath()) "skyrimcoop-archives-$PID"
$failed = 0
# An archive of two folders and three files, 100 bytes each, as the game lays one out
function Write-Archive([string]$name, [uint32]$version = 105, [int]$cut = 0) {
	$m = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter($m)
	$dirs = @(@('a', @('one.nif', 'two.nif')), @('bc', @('three.nif')))
	$record = if ($version -eq 105) { 24 } else { 16 }
	$names = 0; foreach ($d in $dirs) { foreach ($f in $d[1]) { $names += $f.Length + 1 } }
	$body = 36 + 2 * $record; foreach ($d in $dirs) { $body += 2 + $d[0].Length + 16 * $d[1].Count }; $body += $names
	$w.Write([uint32]0x00415342); $w.Write($version); $w.Write([uint32]36); $w.Write([uint32]3); $w.Write([uint32]2); $w.Write([uint32]3); $w.Write([uint32]5); $w.Write([uint32]$names); $w.Write([uint32]0)
	foreach ($d in $dirs) { $w.Write([uint64]1); $w.Write([uint32]$d[1].Count); $w.Write((New-Object byte[] ($record - 12))) }
	foreach ($d in $dirs) {
		$w.Write([byte]($d[0].Length + 1)); $w.Write([Text.Encoding]::ASCII.GetBytes($d[0] + "`0"))
		# the second bit from the top only says "the other way packed than the rest": no part of the length
		foreach ($f in $d[1]) { $w.Write([uint64]2); $w.Write([uint32](100 + 0x40000000)); $w.Write([uint32]$body); $body += 100 }
	}
	foreach ($d in $dirs) { foreach ($f in $d[1]) { $w.Write([Text.Encoding]::ASCII.GetBytes($f + "`0")) } }
	$w.Write((New-Object byte[] 300)); $w.Flush()
	$bytes = $m.ToArray()
	[IO.File]::WriteAllBytes((Join-Path $work $name), [byte[]]$bytes[0..($bytes.Length - 1 - $cut)])
}
function Test-Folder([string]$name, [int]$code, [string]$like) {
	$out = & (Get-Process -Id $PID).Path -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath $work; $got = $LASTEXITCODE
	if ($got -eq $code -and "$out" -like $like) { Write-Host "ok    $name" } else { $script:failed++; Write-Host "FAIL  $name`: exit $got, '$out'; wanted $code, '$like'" -ForegroundColor Red }
}
try {
	Test-Folder 'no such folder: not looked at' 2 'archives not looked at: no folder*'
	New-Item -ItemType Directory $work | Out-Null
	Test-Folder 'no archive there: not looked at, never whole' 2 'archives not looked at: none in*'
	Write-Archive 'new.bsa'; Write-Archive 'old.BSA' 104
	Test-Folder 'both kinds of index, whole to the last byte' 0 'archives: 2 whole'
	Write-Archive 'new.bsa' 105 1
	Test-Folder 'one byte short: named' 1 "this PC's game files are damaged: new.bsa (* its index needs *: 1 of its 3 files lie past its end)"
	Write-Archive 'new.bsa' 105 150
	Test-Folder 'cut in the middle: how many files are gone' 1 '*new.bsa (*: 2 of its 3 files lie past its end)'
	Write-Archive 'old.BSA' 104 340
	Test-Folder 'cut inside its index: named, and the other one still too' 1 "*damaged: new.bsa (*); old.BSA (* bytes long: it ends inside its own index)"
	Remove-Item (Join-Path $work 'old.BSA'); [IO.File]::WriteAllBytes((Join-Path $work 'new.bsa'), (New-Object byte[] 500))
	Test-Folder 'zeros in its place' 1 '*new.bsa (it does not begin as an archive)'
	Write-Archive 'new.bsa' 103
	Test-Folder 'another game''s kind of index: not looked at, never whole' 2 "archives not looked at: new.bsa can't be read (an index of version 103*"
	Write-Archive 'new.bsa'; $held = [IO.File]::Open((Join-Path $work 'new.bsa'), 'Open', 'ReadWrite', 'None')
	try { Test-Folder 'one that can not be read: not looked at' 2 "archives not looked at: new.bsa can't be read*" } finally { $held.Dispose() }
} finally { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
if ($failed) { Write-Host "archives selftest: $failed FAILED"; exit 1 }
Write-Host 'archives selftest: all ok'; exit 0
