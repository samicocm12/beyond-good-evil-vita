# Builds build\BeyondGoodEvil-Vita-Installer.exe with the C# compiler of Windows. Needs build\BeyondGoodEvil.vpk, or -Vpk <file>.
param([string]$Vpk)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot); $build = Join-Path $root 'build'
if (-not $Vpk) { $Vpk = Join-Path $build 'BeyondGoodEvil.vpk' }
$png = Join-Path $root 'vita\vita\sce_sys\icon0.png'
foreach ($f in $Vpk, $png) { if (-not (Test-Path -LiteralPath $f)) { throw "Missing: $f" } }
New-Item -ItemType Directory -Force $build | Out-Null
# An .ico that holds the picture of the bubble as it is.
$image = [IO.File]::ReadAllBytes($png); $ico = Join-Path $build 'installer.ico'
$w = New-Object IO.BinaryWriter ([IO.File]::Create($ico))
foreach ($v in 0, 1, 1) { $w.Write([uint16]$v) }
foreach ($v in 128, 128, 0, 0) { $w.Write([byte]$v) }
$w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$image.Length); $w.Write([uint32]22); $w.Write($image); $w.Close()
# The installer takes only this very VPK, which it finds beside it.
$sum = Join-Path $build 'Package.cs'
"static class Package { public const string Sum = `"$((Get-FileHash $Vpk -Algorithm SHA256).Hash.ToLowerInvariant())`"; }" | Set-Content $sum -Encoding utf8
$out = Join-Path $build 'BeyondGoodEvil-Vita-Installer.exe'
& "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /optimize /codepage:65001 "/out:$out" "/win32icon:$ico" `
    "/resource:$(Join-Path $root 'tools\engine.ini'),engine.ini" "/resource:$(Join-Path $root 'tools\vita.cfg'),vita.cfg" "/resource:$png,icon" `
    /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll `
    (Join-Path $PSScriptRoot 'Installer.cs') $sum
if ($LASTEXITCODE) { throw 'Not built.' }
Get-Item $out | Select-Object Name, Length
