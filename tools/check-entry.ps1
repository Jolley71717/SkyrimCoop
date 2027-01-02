# Whether a built SkyrimCoop.dll starts and ends at the plugin's own entry point (src/PluginEntry.cpp): without it every static
# of the plugin is destroyed after the game has taken its engine down, and one that holds an engine object crashes the quit.
# And whether it brings Microsoft's C++ runtime along (xmake.lua): a DLL that asks Windows for the PC's own msvcp140.dll or
# vcruntime140.dll does not start on a PC where that is missing or too old.
#   tools\check-entry.ps1 -Dll build\windows\x64\releasedbg\SkyrimCoop.dll
# Reads the file only. Exit code: 0 both hold, 1 one does not, 2 the file could not be read.
param([Parameter(Mandatory)][string]$Dll)

$ErrorActionPreference = 'Stop'
try {
	$b = [IO.File]::ReadAllBytes((Resolve-Path $Dll).Path)
	$pe = [BitConverter]::ToInt32($b, 0x3C)
	if ([BitConverter]::ToUInt32($b, $pe) -ne 0x4550 -or [BitConverter]::ToUInt16($b, $pe + 24) -ne 0x20B) { throw 'not a 64-bit Windows program' }
	$entry = [BitConverter]::ToUInt32($b, $pe + 40)
	$sections = [BitConverter]::ToUInt16($b, $pe + 6)
	$first = $pe + 24 + [BitConverter]::ToUInt16($b, $pe + 20)
	function Get-Offset([uint32]$rva) {
		for ($i = 0; $i -lt $sections; $i++) {
			$at = $first + 40 * $i
			$start = [BitConverter]::ToUInt32($b, $at + 12)
			if ($rva -ge $start -and $rva -lt $start + [BitConverter]::ToUInt32($b, $at + 16)) { return [int]($rva - $start + [BitConverter]::ToUInt32($b, $at + 20)) }
		}
		throw "no section holds address $rva"
	}
	$ours = $null
	$table = [BitConverter]::ToUInt32($b, $pe + 24 + 112)
	if ($table) {
		$t = Get-Offset $table
		$functions = Get-Offset ([BitConverter]::ToUInt32($b, $t + 28))
		$names = Get-Offset ([BitConverter]::ToUInt32($b, $t + 32))
		$ordinals = Get-Offset ([BitConverter]::ToUInt32($b, $t + 36))
		for ($i = 0; $i -lt [BitConverter]::ToUInt32($b, $t + 24); $i++) {
			$n = Get-Offset ([BitConverter]::ToUInt32($b, $names + 4 * $i))
			$end = [Array]::IndexOf($b, [byte]0, $n)
			if ([Text.Encoding]::ASCII.GetString($b, $n, $end - $n) -ceq 'SkyrimCoopEntry') { $ours = [BitConverter]::ToUInt32($b, $functions + 4 * [BitConverter]::ToUInt16($b, $ordinals + 2 * $i)) }
		}
	}
	$runtime = @()
	$asked = 0
	# The DLLs Windows loads with it (directory 1, 20 bytes each, the name at 12) and those loaded at their first call (13, 32 bytes, at 4).
	foreach ($kind in @(@(1, 20, 12), @(13, 32, 4))) {
		$table = [BitConverter]::ToUInt32($b, $pe + 24 + 112 + 8 * $kind[0])
		if (-not $table) { continue }
		for ($at = Get-Offset $table; $name = [BitConverter]::ToUInt32($b, $at + $kind[2]); $at += $kind[1]) {
			$n = Get-Offset $name
			$dll = [Text.Encoding]::ASCII.GetString($b, $n, [Array]::IndexOf($b, [byte]0, $n) - $n)
			$asked++
			if ($dll -match '^(msvcp|vcruntime|concrt|api-ms-win-crt-|ucrtbase)') { $runtime += $dll }
		}
	}
	if (-not $asked) { throw 'it names no DLL it needs' }
} catch {
	Write-Host "check-entry: $Dll could not be read: $($_.Exception.Message)" -ForegroundColor Red
	exit 2
}
if ($null -eq $ours -or $ours -ne $entry) {
	Write-Host "check-entry: FAIL: the DLL's entry point ($('{0:X}' -f $entry)) is not SkyrimCoopEntry$(if ($null -eq $ours) { ', which it does not hold' }) (src/PluginEntry.cpp, /ENTRY in xmake.lua)" -ForegroundColor Red
	exit 1
}
Write-Host "check-entry: ok, the DLL's entry point is SkyrimCoopEntry"
if ($runtime) {
	Write-Host "check-entry: FAIL: the DLL needs the PC's own C++ runtime: $($runtime -join ', ') (build.c++.msvc.runtime in xmake.lua)" -ForegroundColor Red
	exit 1
}
Write-Host "check-entry: ok, the C++ runtime is in the DLL ($asked others needed, none of them the runtime)"
exit 0
