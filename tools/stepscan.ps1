# stepscan.ps1 -Data <game Data folder>
# Reads the masters and the scripts of Skyrim Special Edition as tools/questscan.ps1 does (nothing is written) and lists
# every stage of a quest a session may share that opens a menu, turns a faction hostile, puts the player in or out of a
# faction, starts a fight with the player or lays a crime on them, itself or through what it calls and sets, with counts:
# what a friend's quest step can do on our screen and around us (tools/stepscan.cs).
param([Parameter(Mandatory)][string]$Data)
$ErrorActionPreference = 'Stop'
[System.Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'Idle'
Add-Type -Path (Join-Path $PSScriptRoot 'questscan.cs'), (Join-Path $PSScriptRoot 'stepscan.cs') -ReferencedAssemblies System.Core
[StepScan]::Run($Data)
