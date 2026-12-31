# Prepares the files of Beyond Good & Evil for the PS Vita. Downloads nothing, changes nothing in your game.
#   powershell -ExecutionPolicy Bypass -File .\tools\prepare.ps1 [-Game <game folder>] [-Iris <irisEng zip>] [-Out <folder>]
param([string]$Game, [string]$Iris, [string]$Out)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Out) { $Out = Join-Path $root 'for-the-vita' }
$dest = Join-Path $Out 'irisEng'
$work = Join-Path $root 'build\prepare'
function Stop-Here($text) { Write-Host ''; Write-Host $text -ForegroundColor Red; exit 1 }

Write-Host '1/5  Looking for the game'
$places = @($Game, (Join-Path $root 'game'))
foreach ($k in 'HKLM:\SOFTWARE\WOW6432Node\GOG.com\Games\*', 'HKLM:\SOFTWARE\GOG.com\Games\*') {
    $places += @(Get-ItemProperty $k -ErrorAction SilentlyContinue | Where-Object { $_.gameName -like 'Beyond Good*' } | ForEach-Object { $_.path })
}
$places += 'C:\GOG Games\Beyond Good and Evil', 'C:\Program Files (x86)\GOG Galaxy\Games\Beyond Good and Evil'
if ($Game) { $places = @($Game) }
$from = $places | Where-Object { $_ -and (Test-Path -LiteralPath (Join-Path $_ 'sally_clean.bf')) } | Select-Object -First 1
if (-not $from) { Stop-Here "The game was not found. Add its folder to the command, for example:`n  -Game `"D:\Games\Beyond Good and Evil`"" }
$bf = Join-Path $from 'sally_clean.bf'; $spe = Join-Path $from 'jade.spe'
if (-not (Test-Path -LiteralPath $spe)) { Stop-Here "jade.spe is missing in $from" }
Write-Host "     $from"

if (-not $Iris) { $Iris = Get-ChildItem (Join-Path $root 'game') -Filter 'irisEng-windows*.zip' | Select-Object -First 1 -ExpandProperty FullName }
if (-not $Iris -or -not (Test-Path -LiteralPath $Iris)) { Stop-Here "There is no irisEng-windows-release zip in the folder 'game'." }
New-Item -ItemType Directory -Force $dest, $work | Out-Null
$drive = (Get-Item -LiteralPath $dest).PSDrive
if ($drive.Free -and $drive.Free -lt 3GB -and -not (Test-Path (Join-Path $dest 'sally_clean.bf'))) { Stop-Here "Not enough free space on $($drive.Name): (3 GB needed)" }

Write-Host '2/5  Checking the files (about a minute)'
function Get-Sum($path) { (Get-FileHash -LiteralPath $path -Algorithm SHA1).Hash }
if ((Get-Sum $spe) -ne '1964445CA4CF774925FD069D8AE2C71A9A026005' -or (Get-Sum $bf) -ne '74D8E6FE454D02182CC844147A3E805603243B01') {
    Stop-Here 'This is not the version this port was made for: it needs the GOG version of 2003, not the 20th Anniversary Edition.'
}

Write-Host '3/5  Compiling the scripts of irisEng (a few minutes)'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$bat = Get-ChildItem $work -Recurse -Filter 'compile_ai_sources.bat' | Select-Object -First 1
if (-not $bat) {
    [IO.Compression.ZipFile]::ExtractToDirectory($Iris, $work)
    $bat = Get-ChildItem $work -Recurse -Filter 'compile_ai_sources.bat' | Select-Object -First 1
}
if (-not $bat) { Stop-Here 'This zip is not the Windows version of irisEng.' }
$data = Join-Path $bat.DirectoryName 'data'
$wanted = @(Get-Content (Join-Path $data 'bge_ai_sourcecode_full\behaviours.txt') | Where-Object { $_.Trim() }).Count
if (@(Get-ChildItem $data -Filter '*.ofc').Count -lt $wanted) {
    & cmd.exe /c "`"$($bat.FullName)`"" | Out-Null
}
$scripts = @(Get-ChildItem $data -Filter '*.ofc' | Where-Object { $_.BaseName -match '^[0-9A-Fa-f]{8}$' } | Sort-Object { [Convert]::ToUInt32($_.BaseName, 16) })
if ($scripts.Count -lt $wanted) { Stop-Here "$($scripts.Count) scripts out of $wanted were compiled. See compile_ai_failures.log in $($bat.DirectoryName)" }

Write-Host "4/5  Putting $($scripts.Count) scripts in one file"
New-Item -ItemType Directory -Force (Join-Path $dest 'data\fonts') | Out-Null
$file = [IO.File]::Create((Join-Path $dest 'data\scripts.pak')); $w = New-Object IO.BinaryWriter $file
$w.Write([Text.Encoding]::ASCII.GetBytes('SIDP')); $w.Write([uint32]$scripts.Count)
$at = 8 + 12 * $scripts.Count
foreach ($s in $scripts) { $w.Write([Convert]::ToUInt32($s.BaseName, 16)); $w.Write([uint32]$at); $w.Write([uint32]$s.Length); $at += $s.Length }
foreach ($s in $scripts) { $w.Write([IO.File]::ReadAllBytes($s.FullName)) }
$w.Close()

Write-Host '5/5  Copying the game (2 GB)'
Copy-Item (Join-Path $data 'fonts\*') (Join-Path $dest 'data\fonts') -Force
Copy-Item (Join-Path $root 'tools\engine.ini'), (Join-Path $root 'tools\vita.cfg') $dest -Force
Copy-Item -LiteralPath $spe $dest -Force
$copy = Join-Path $dest 'sally_clean.bf'
if (-not (Test-Path $copy) -or (Get-Item $copy).Length -ne (Get-Item -LiteralPath $bf).Length) { Copy-Item -LiteralPath $bf $copy }
$bonus = Join-Path $from 'BGEMakingOf.bik'
if (Test-Path -LiteralPath $bonus) { Copy-Item -LiteralPath $bonus $dest -Force }
Write-Host ''; Write-Host "Done. Copy the folder irisEng to ux0:data/ on the Vita: $dest" -ForegroundColor Green
if (-not $env:NO_EXPLORER) { Start-Process explorer.exe $Out }
