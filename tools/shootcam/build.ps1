# Builds ShootCam.dll and ShootCam.pdb into -Out from this folder's committed source, and writes their SHA-256 beside them.
# It is no target of xmake.lua: nothing of SkyrimCoop's build or packages knows it.
#   -Tree  a built SkyrimCoop checkout with the same CommonLibSSE-NG commit: its library and its compile flags are used
#          (run tools/check-compile.ps1 -Root <tree> there first)
#   -Out   an empty folder, or one of an earlier build
param([Parameter(Mandatory)][string]$Tree, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path; $Tree = (Resolve-Path $Tree).Path
if (git -C $root status --porcelain -- tools/shootcam src/DevLine.h src/pch.h) { throw 'the source is not committed' }
$commit = (git -C $root rev-parse HEAD).Trim()
$want = (git -C $root rev-parse HEAD:lib/commonlibsse-ng).Trim()
if ((git -C "$Tree\lib\commonlibsse-ng" rev-parse HEAD).Trim() -ne $want) { throw "$Tree has another CommonLibSSE-NG" }
if ((git -C $root hash-object src/pch.h) -ne (git -C $Tree hash-object src/pch.h)) { throw "$Tree has another src/pch.h" }

$vs = & (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe') -products * -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2]) } }

$flags = $null
foreach ($f in Get-ChildItem "$env:LOCALAPPDATA\SkyrimCoop-check-compile" -Recurse -Filter *.json | Where-Object { $_.Directory.Name -ne 'config' } | Sort-Object LastWriteTime -Descending) {
	if (-not ((Get-Content $f.FullName -TotalCount 40) -match 'SkyrimCoop')) { continue }
	$j = Get-Content $f.FullName -Raw | ConvertFrom-Json
	if ($j[0].directory -replace '/', '\' -eq $Tree) { $flags = $j; break }
}
if (-not $flags) { throw "no compile flags of ${Tree}: run its tools/check-compile.ps1 first" }
$e = $flags | Where-Object { $_.file -replace '\\', '/' -like '*src/game/Console.cpp' } | Select-Object -First 1
$cl = $e.arguments[0]
$a = @($e.arguments | Select-Object -Skip 1 | Where-Object { $_ -notmatch '^[/-](c$|Zi$|ZI$|Z7$|FS$|Fd|Fo|Yu|Yc|Fp|d1trimfile|analyze)' -and ($_ -replace '\\', '/') -notlike '*Console.cpp' })
[void](New-Item -ItemType Directory -Force $Out); $Out = (Resolve-Path $Out).Path
$all = $a + @('/c', '/Z7', "/d1trimfile:$root\", "/d1trimfile:$Tree\", "/DSHOOTCAM_COMMIT=`"$commit`"", "/Fo$Out\ShootCam.obj", "$PSScriptRoot\ShootCam.cpp")
function Get-Quoted([string]$a) { return '"' + (($a -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"' }
[IO.File]::WriteAllText("$Out\cl.rsp", (($all | ForEach-Object { Get-Quoted $_ }) -join "`n"))
Push-Location $Tree
try { & $cl /nologo "@$Out\cl.rsp"; if ($LASTEXITCODE) { throw 'cl failed' } } finally { Pop-Location }
$packages = @($e.arguments | Where-Object { $_ -match '(spdlog|directxtk).*\\include$' } | ForEach-Object { ($_ -replace '^[/-](external:)?I:?', '' -replace '\\include$', '\lib') } | ForEach-Object { (Get-ChildItem "$_\*.lib").FullName })
$system = 'ws2_32', 'advapi32', 'bcrypt', 'd3d11', 'd3dcompiler', 'dbghelp', 'dxgi', 'ole32', 'shell32', 'user32', 'version', 'kernel32', 'gdi32' | ForEach-Object { "$_.lib" }
& (Join-Path (Split-Path $cl) 'link.exe') /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:%_PDB% "/OUT:$Out\ShootCam.dll" "/PDB:$Out\ShootCam.pdb" "$Out\ShootCam.obj" "$Tree\build\windows\x64\releasedbg\commonlibsse-ng.lib" $packages $system
if ($LASTEXITCODE) { throw 'link failed' }
Remove-Item "$Out\cl.rsp", "$Out\ShootCam.obj", "$Out\ShootCam.exp", "$Out\ShootCam.lib" -ErrorAction SilentlyContinue
$sums = 'ShootCam.dll', 'ShootCam.pdb' | ForEach-Object { "$((Get-FileHash "$Out\$_" -Algorithm SHA256).Hash.ToLower())  $_" }
[IO.File]::WriteAllText("$Out\SHA256.txt", "commit $commit`n$($sums -join "`n")`n")
Get-Content "$Out\SHA256.txt"
