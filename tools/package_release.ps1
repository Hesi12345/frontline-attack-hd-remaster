param(
    [string]$GameDir = "E:\Frontline Attack\Frontline Attack",
    [string]$OutDir  = (Join-Path $PSScriptRoot "..\dist\FrontlineAttack_HD_Remaster"),
    [switch]$Zip,
    [switch]$QoLOnly,
    [switch]$Rebuild
)

$ErrorActionPreference = "Stop"

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$buildPs1 = Join-Path $repoRoot "tools\proxy_d3d8\build.ps1"
$dllSrc   = Join-Path $repoRoot "tools\proxy_d3d8\build\d3d8.dll"
$iniSrc   = Join-Path $repoRoot "tools\proxy_d3d8\fa_re.ini"
$hdSrc    = Join-Path $GameDir  "hd_textures"
$outFull  = [System.IO.Path]::GetFullPath($OutDir)

Write-Host "=== Frontline Attack: HD Remaster Release Packager ==="

if ($Rebuild -or -not (Test-Path -LiteralPath $dllSrc)) {
    Write-Host "[1/6] Building 32-bit release d3d8.dll..."
    & powershell -ExecutionPolicy Bypass -File $buildPs1
    if ($LASTEXITCODE -ne 0) {
        throw "build.ps1 failed with exit code $LASTEXITCODE"
    }
} else {
    Write-Host "[1/6] Using existing release build: $dllSrc"
}

if (-not (Test-Path -LiteralPath $dllSrc)) {
    throw "Missing release DLL: $dllSrc"
}
if (-not (Test-Path -LiteralPath $iniSrc)) {
    throw "Missing config file: $iniSrc"
}

# Verify PE x86 (0x014C)
$dllBytes = [System.IO.File]::ReadAllBytes($dllSrc)
if ($dllBytes.Length -lt 0x100 -or $dllBytes[0] -ne 0x4D -or $dllBytes[1] -ne 0x5A) {
    throw "Invalid DOS header in $dllSrc"
}
$eLfanew = [System.BitConverter]::ToInt32($dllBytes, 0x3C)
$peSig   = [System.BitConverter]::ToUInt32($dllBytes, $eLfanew)
$machine = [System.BitConverter]::ToUInt16($dllBytes, $eLfanew + 4)
if ($peSig -ne 0x00004550 -or $machine -ne 0x014C) {
    throw ("Expected 32-bit x86 PE (0x014C), got PE=0x{0:X8} Machine=0x{1:X4}" -f $peSig, $machine)
}

# Verify LogVerbose=0 in fa_re.ini
$iniText = [System.IO.File]::ReadAllText($iniSrc)
if ($iniText -notmatch "(?m)^LogVerbose=0\r?$") {
    throw "Source fa_re.ini does not have LogVerbose=0! ($iniSrc)"
}

$readmeContent = @"
================================================================================
FRONTLINE ATTACK: WAR OVER EUROPE — HD REMASTER MOD (Widescreen + QoL + HD Pack)
================================================================================

[PL] WARIANTY PACZKI
-------------------
- FrontlineAttack_HD_Remaster.zip : Pelna paczka (d3d8.dll + fa_re.ini + hd_textures\)
- FrontlineAttack_QoL_Only.zip    : Lekka paczka (d3d8.dll + fa_re.ini) bez tekstur HD
  (przy braku folderu hd_textures\ silnik automatycznie uzywa oryginalnych .tex)

[PL] CO ZAWIERA REMASTER?
--------------------------
- Pelne wsparcie ekranow panoramicznych 16:9 / 21:9 (Widescreen Hor+ + tryb
  okienkowy bez ramki / borderless w natywnej rozdzielczosci pulpitu).
- Plynny limiter klatek QPC (domyslnie 144 FPS) niezalezny od szybkosci gry.
- 16x filtrowanie anizotropowe (16x AF) z ochrona ostrosci UI 2D i efektu wody.
- (Paczka HD) Tekstury HD (.dds DXT1/DXT5 dla swiata 3D/terenu oraz bezstratne
  ARGB8888 dla calego interfejsu 2D, ikon i kursorow).
- Wieksze oddalenie kamery (MaxZoomScale=1.5), odblokowane pochylenie kamery,
  skalowana mgla, brak auto-redukcji detali przy niskim FPS oraz maksymalny
  poziom szczegolowosci modeli (ForceMaxMeshLod=1 + skalowany dystans rysowania).
- Poprawiona czytelnosc czcionek HUD w 1080p/1440p (antyaliasing 32-bit + cien).
- Usprawnienia sterowania: kamera W/A/S/D, otwieranie menu klawiszem ESC,
  zmiana predkosci symulacji w singleplayerze skrotami i widgetem pod kompasem.

[PL] INSTALACJA (METODA "WKLEJ OBOK FA.EXE")
--------------------------------------------
1. Skopiuj zawartosc paczki (d3d8.dll, fa_re.ini oraz opcjonalnie hd_textures\)
   bezposrednio do glownego katalogu gry — obok plikow FA.exe i FA.ex2
   (oryginalne pliki gry oraz folder WDFiles\ pozostaja nienaruszone).
2. Uruchom gre normalnie (FA.exe lub skrot na pulpicie).

[PL] SKROTY KLAWISZOWE I STEROWANIE
-----------------------------------
- W / A / S / D             : przesuwanie kamery na mapie (nie koliduje z czatem
                              ani Ctrl/Alt+klawisz)
- ESC                       : otwarcie/zamkniecie menu HUD podczas misji
- Lewy Alt + [              : przyspieszenie gry w SP (0.5x..4.0x)
- Lewy Alt + ]              : spowolnienie gry w SP
- Lewy Alt + \              : reset tempa gry do 1.0x
  (aliasy na pelnej klawiaturze: Lewy Alt + Num+ / Num- / Num*)
- Ikony >  >>  >>>          : szybki wybor 1.0x / 1.5x / 2.0x pod kompasem

[PL] SZYBKIE WSKAZOWKI DO fa_re.ini
-----------------------------------
- TargetFPS=144             : ustaw docelowe FPS (np. 60, 120, 144 lub 0 = oryginal)
- MaxZoomScale=1.5          : maksymalne oddalenie kamery (1.0 = oryginal, do 4.0)
- FontScale=1.00            : skala czcionek HUD (zakres 0.75 - 1.50, np. 1.15)
- ForceBorderlessWindow=1   : okno bez ramki; ustaw 0 + ForceWindowed=0 dla
                              klasycznego pelnego ekranu
- EnableHdTextures=1        : 1 = uzywaj paczki hd_textures\, 0 = oryginalne .tex
- LogVerbose=0              : 0 = cichy log (start/bledy/podsumowanie),
                              1 = pelna diagnostyka do fa_proxy.log

[PL] DEINSTALACJA
-----------------
Usun z katalogu gry skopiowane pliki i foldery:
  d3d8.dll, fa_re.ini, hd_textures\  (oraz opcjonalnie fa_proxy.log).


================================================================================
[EN] PACKAGE VARIANTS
---------------------
- FrontlineAttack_HD_Remaster.zip : Full package (d3d8.dll + fa_re.ini + hd_textures\)
- FrontlineAttack_QoL_Only.zip    : Lightweight package (d3d8.dll + fa_re.ini), no HD textures
  (when hd_textures\ is missing, the proxy silently falls back to original .tex)

[EN] WHAT IS INCLUDED?
----------------------
- True Widescreen Hor+ aspect ratio + Borderless Windowed mode at native res.
- High-precision QPC frame pacer (default 144 FPS) decoupled from game speed.
- 16x Anisotropic Filtering (preserving crisp 2D UI & water RTT).
- (HD Pack) HD Texture Pack (DXT1/DXT5 world/terrain + lossless ARGB8888 2D UI/icons).
- Increased max camera zoom-out (MaxZoomScale=1.5), unlocked pitch, scaled fog,
  disabled adaptive terrain draw-distance drops, and ForceMaxMeshLod=1 (LOD0).
- Crisp anti-aliased HUD fonts with drop shadow for 1080p/1440p displays.
- Quality-of-Life controls: WASD camera panning, ESC mission menu toggle,
  plus RimWorld-style simulation speed widget & hotkeys in Singleplayer.

[EN] INSTALLATION (DROP NEXT TO FA.EXE)
---------------------------------------
1. Copy d3d8.dll, fa_re.ini, and (optionally) hd_textures\ directly into your
   Frontline Attack installation folder next to FA.exe / FA.ex2.
   (No original executables or WDFiles\ archives are modified.)
2. Launch the game normally.

[EN] CONTROLS & HOTKEYS
-----------------------
- W / A / S / D             : camera panning (disabled in chat/menus & Ctrl/Alt)
- ESC                       : open/close mission HUD menu
- Left Alt + [              : speed up simulation in SP (0.5x -> 4.0x)
- Left Alt + ]              : slow down simulation in SP
- Left Alt + \              : reset simulation speed to 1.0x
  (numpad aliases: Left Alt + Num+ / Num- / Num*)
- >  >>  >>> HUD buttons    : click below the compass for 1.0x / 1.5x / 2.0x

[EN] QUICK fa_re.ini TIPS
-------------------------
- TargetFPS=144             : frame rate cap (60, 120, 144, or 0 = original)
- MaxZoomScale=1.5          : max zoom-out multiplier (1.0 = original)
- FontScale=1.00            : HUD font scale factor (0.75 - 1.50)
- ForceBorderlessWindow=1   : borderless fullscreen; set 0 for exclusive fullscreen
- EnableHdTextures=1        : toggle HD texture replacements (1/0)
- LogVerbose=0              : 0 = minimal log (startup/errors/summary),
                              1 = verbose debug logging to fa_proxy.log

[EN] UNINSTALLATION
-------------------
Delete d3d8.dll, fa_re.ini, hd_textures\ (and optionally fa_proxy.log) from
the game directory.
"@

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

function New-QoLZipPackage {
    param(
        [string]$DistRoot,
        [string]$DllPath,
        [string]$IniPath,
        [string]$ReadmeText
    )
    $stageDir = Join-Path $DistRoot "_qol_stage"
    $qolZip   = Join-Path $DistRoot "FrontlineAttack_QoL_Only.zip"
    if (Test-Path -LiteralPath $stageDir) {
        Remove-Item -LiteralPath $stageDir -Recurse -Force
    }
    if (Test-Path -LiteralPath $qolZip) {
        Remove-Item -LiteralPath $qolZip -Force
    }
    New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
    Copy-Item -LiteralPath $DllPath -Destination (Join-Path $stageDir "d3d8.dll") -Force
    Copy-Item -LiteralPath $IniPath -Destination (Join-Path $stageDir "fa_re.ini") -Force
    [System.IO.File]::WriteAllText((Join-Path $stageDir "README.txt"), ($ReadmeText -replace "`r?`n", "`r`n"), $utf8NoBom)

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $stageDir,
        $qolZip,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false
    )
    Remove-Item -LiteralPath $stageDir -Recurse -Force
    $zSize = (Get-Item -LiteralPath $qolZip).Length
    Write-Host ("  QOL-ONLY ZIP     : {0} -> {1:N2} KiB ({2} B)" -f $qolZip, ($zSize / 1KB), $zSize)
}

if ($QoLOnly) {
    $distParent = Split-Path $outFull -Parent
    New-Item -ItemType Directory -Force -Path $distParent | Out-Null
    New-QoLZipPackage -DistRoot $distParent -DllPath $dllSrc -IniPath $iniSrc -ReadmeText $readmeContent
    Write-Host "SUCCESS: QoL-only release package is ready."
    exit 0
}

if (-not (Test-Path -LiteralPath $hdSrc)) {
    throw "Missing source hd_textures directory: $hdSrc"
}

Write-Host "[2/6] Scanning source hd_textures: $hdSrc"
$srcFiles = Get-ChildItem -LiteralPath $hdSrc -Recurse -File
$srcBump  = $srcFiles | Where-Object { $_.FullName -imatch "\\Textures\\Bump(\\|$)" }
if ($srcBump.Count -gt 0) {
    throw "ERROR: Source hd_textures contains $($srcBump.Count) forbidden Textures\Bump\ files! First: $($srcBump[0].FullName)"
}
$srcNonDds = $srcFiles | Where-Object { $_.Extension -ine ".dds" }
if ($srcNonDds.Count -gt 0) {
    throw "ERROR: Source hd_textures contains $($srcNonDds.Count) non-.dds files! First: $($srcNonDds[0].FullName)"
}
$srcBytesSum = ($srcFiles | Measure-Object Length -Sum).Sum
Write-Host ("  Verified source hd_textures: {0} .dds files ({1:N2} MiB), Textures\Bump\=0" -f $srcFiles.Count, ($srcBytesSum / 1MB))

Write-Host "[3/6] Preparing destination directory: $outFull"
if (Test-Path -LiteralPath $outFull) {
    Remove-Item -LiteralPath $outFull -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $outFull | Out-Null

$dllDst = Join-Path $outFull "d3d8.dll"
$iniDst = Join-Path $outFull "fa_re.ini"
$hdDst  = Join-Path $outFull "hd_textures"
$readmeDst = Join-Path $outFull "README.txt"

Copy-Item -LiteralPath $dllSrc -Destination $dllDst -Force
Copy-Item -LiteralPath $iniSrc -Destination $iniDst -Force

Write-Host "[4/6] Copying hd_textures\ to release directory..."
New-Item -ItemType Directory -Force -Path $hdDst | Out-Null
& robocopy $hdSrc $hdDst /E /NFL /NDL /NJH /NJS /NC /NS /NP | Out-Null
$rc = $LASTEXITCODE
if ($rc -ge 8) {
    throw "robocopy failed with exit code $rc"
}

$dstHdFiles = Get-ChildItem -LiteralPath $hdDst -Recurse -File
$dstBump    = $dstHdFiles | Where-Object { $_.FullName -imatch "\\Textures\\Bump(\\|$)" }
$dstNonDds  = $dstHdFiles | Where-Object { $_.Extension -ine ".dds" }
if ($dstBump.Count -ne 0) {
    throw "Destination hd_textures contains Textures\Bump\ files!"
}
if ($dstNonDds.Count -ne 0) {
    throw "Destination hd_textures contains non-.dds files!"
}
if ($dstHdFiles.Count -ne $srcFiles.Count) {
    throw "Destination .dds count ($($dstHdFiles.Count)) != source count ($($srcFiles.Count))"
}

Write-Host "[5/6] Writing bilingual README.txt (PL + EN)..."
[System.IO.File]::WriteAllText($readmeDst, ($readmeContent -replace "`r?`n", "`r`n"), $utf8NoBom)

$allOutFiles = Get-ChildItem -LiteralPath $outFull -Recurse -File
$totalOutBytes = ($allOutFiles | Measure-Object Length -Sum).Sum
$dllHash = (Get-FileHash -LiteralPath $dllDst -Algorithm SHA256).Hash
$dllSize = (Get-Item -LiteralPath $dllDst).Length
$iniSize = (Get-Item -LiteralPath $iniDst).Length
$readmeSize = (Get-Item -LiteralPath $readmeDst).Length

Write-Host "[6/6] Package verification & summary:"
Write-Host ("  OutDir           : {0}" -f $outFull)
Write-Host ("  d3d8.dll         : {0} B (Machine=0x{1:X4}, SHA256={2})" -f $dllSize, $machine, $dllHash)
Write-Host ("  fa_re.ini        : {0} B (LogVerbose=0 verified)" -f $iniSize)
Write-Host ("  README.txt       : {0} B (PL + EN)" -f $readmeSize)
Write-Host ("  hd_textures\     : {0} .dds files ({1:N2} MiB), Textures\Bump\=0" -f $dstHdFiles.Count, (($dstHdFiles | Measure-Object Length -Sum).Sum / 1MB))
Write-Host ("  TOTAL UNPACKED   : {0} files, {1:N2} MiB ({2} B)" -f $allOutFiles.Count, ($totalOutBytes / 1MB), $totalOutBytes)

if ($Zip) {
    $zipPath = "$outFull.zip"
    if (Test-Path -LiteralPath $zipPath) {
        Remove-Item -LiteralPath $zipPath -Force
    }
    Write-Host "  Creating ZIP archive: $zipPath ..."
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $outFull,
        $zipPath,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false
    )
    $zipBytes = (Get-Item -LiteralPath $zipPath).Length
    $ratio = if ($totalOutBytes -gt 0) { 100.0 * $zipBytes / $totalOutBytes } else { 0.0 }
    Write-Host ("  ZIP ARCHIVE      : {0} -> {1:N2} MiB ({2} B, {3:N1}% of unpacked)" -f $zipPath, ($zipBytes / 1MB), $zipBytes, $ratio)

    $distParent = Split-Path $outFull -Parent
    New-QoLZipPackage -DistRoot $distParent -DllPath $dllSrc -IniPath $iniSrc -ReadmeText $readmeContent
}

Write-Host "SUCCESS: Release package is ready."
