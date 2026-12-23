# Builds the test plugin (README.md) into build\testmod, laid out as the game's Data folder: SCTest.esp, Scripts\*.pex
# and CoopRules\SCTest.esp.txt.
# Needs no Creation Kit, no compiler of the game's scripts and no game; changes nothing in one. Reads what it wrote back with
# the quest scan's reader (tools\questscan.cs), so a script the game could not read does not come out of here.
#   tools\testmod\build.ps1 [-Out <folder>] [-Show]       -Show: each script's code, as read back
param([string]$Out = '', [switch]$Show)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\testmod' }
[void](New-Item -ItemType Directory -Force $Out)
$Out = (Resolve-Path $Out).Path
Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'make.cs')))
Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $root 'tools\questscan.cs'))) -ReferencedAssemblies System.Core
[TestMod]::Write($Out)
[void](New-Item -ItemType Directory -Force (Join-Path $Out 'CoopRules'))
Copy-Item (Join-Path $PSScriptRoot 'SCTest.esp.txt') (Join-Path $Out 'CoopRules') -Force

$quests = New-Object 'Collections.Generic.Dictionary[uint32,SkyrimFiles+Quest]'
[SkyrimFiles]::Quests((Join-Path $Out 'SCTest.esp'), 1, $quests)
if ($quests.Count -eq 0) { throw 'SCTest.esp holds no quest that can be read back' }
foreach ($q in $quests.Values) {
	$objs = $null
	$funcs = [SkyrimFiles]::Pex([IO.File]::ReadAllBytes((Join-Path $Out "Scripts\$($q.FragmentScript).pex")), [ref]$objs)
	$names = @($funcs | ForEach-Object Name)
	$lost = @($q.Stages | Where-Object { "Fragment_$($_.Index)" -notin $names })
	if ($objs[0].Name -ne $q.FragmentScript -or $objs[0].Parent -ne 'Quest' -or $lost.Count) { throw "$($q.Edid): its script does not read back" }
	'{0:X8} {1}: type {2}, flags {3:X4}, stages {4}' -f $q.Id, $q.Edid, $q.Type, $q.Flags, (@($q.Stages | ForEach-Object Index) -join ',')
	if ($Show) { foreach ($f in $funcs) { "  $($f.Name)"; foreach ($i in $f.Code) { "    $([SkyrimFiles]::Text($i))" } } }
}
