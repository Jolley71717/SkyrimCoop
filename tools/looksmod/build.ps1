# Builds the test clothes and hair (README.md) into build\looksmod, laid out as the game's Data folder. Needs no Creation Kit, no
# mesh tool and no game; changes nothing in one, and downloads nothing.
#   tools\looksmod\build.ps1 [-Out <folder>]
param([string]$Out = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\looksmod' }
[void](New-Item -ItemType Directory -Force $Out)
$Out = (Resolve-Path $Out).Path
Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'make.cs')))
[LooksMod]::Write($Out)
