# triggerscan.ps1 [-Data <game Data folder>] [-Plugins <a.esm,b.esl,...>]
# What every trigger area of the game's own files does to whoever walks in, and whether a session sets it off for everyone
# (docs/DESIGN.md, "Trigger areas"): one line a script, its verdict, how many placed references carry it, and why. Reads the
# official masters (or -Plugins: those files too, each with its own archive); writes nothing. Idle priority, some seconds.
param([string]$Data = 'F:\SteamLibrary\steamapps\common\Skyrim Special Edition\Data', [string[]]$Plugins = @())
$ErrorActionPreference = 'Stop'
[System.Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'Idle'
Add-Type -Path (Join-Path $PSScriptRoot 'questscan.cs'), (Join-Path $PSScriptRoot 'triggerscan.cs') -ReferencedAssemblies System.Core
$all = [string[]]$null
if ($Plugins.Count) { $all = [string[]](@([SkyrimFiles]::MASTERS) + @($Plugins | ForEach-Object { $_ -split ',' } | Where-Object { $_ })) }
[TriggerScan]::Load($Data, $all)
[TriggerScan]::Report()
