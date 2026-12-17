param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'build')
)

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$outDll  = Join-Path $OutDir 'd3d8.dll'
$src      = Join-Path $PSScriptRoot 'proxy_d3d8.cpp'
$camSrc      = Join-Path $PSScriptRoot '..\..\src\engine\camera_reimpl.cpp'
$timerSrc    = Join-Path $PSScriptRoot '..\..\src\engine\timer_reimpl.cpp'
$inputSrc    = Join-Path $PSScriptRoot '..\..\src\engine\input_reimpl.cpp'
$rendererSrc = Join-Path $PSScriptRoot '..\..\src\engine\renderer_reimpl.cpp'
$simSrc      = Join-Path $PSScriptRoot '..\..\src\engine\sim_reimpl.cpp'
$worldSrc    = Join-Path $PSScriptRoot '..\..\src\engine\world_reimpl.cpp'
$entitySrc   = Join-Path $PSScriptRoot '..\..\src\engine\entity_reimpl.cpp'
$combatSrc   = Join-Path $PSScriptRoot '..\..\src\engine\combat_reimpl.cpp'
$hdTexSrc    = Join-Path $PSScriptRoot '..\..\src\engine\hdtex_reimpl.cpp'
$uiSrc       = Join-Path $PSScriptRoot '..\..\src\engine\ui_reimpl.cpp'
$speedHudSrc = Join-Path $PSScriptRoot '..\..\src\engine\speed_hud.cpp'
$def         = Join-Path $PSScriptRoot 'd3d8.def'
$engInc      = Join-Path $PSScriptRoot '..\..\src\engine'

$zig = Get-Command zig -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue
if (-not $zig) {
    $zig = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\zig.zig*" -Recurse -Filter 'zig.exe' -ErrorAction SilentlyContinue |
           Select-Object -First 1 -ExpandProperty FullName
}

if ($zig) {
    Write-Host "[BUILD] Using zig c++ (-target x86-windows-gnu): $zig"
    & $zig c++ -target x86-windows-gnu -shared -O2 -Wall -Wextra -std=c++17 `
        "-I$engInc" $src $camSrc $timerSrc $inputSrc $rendererSrc $simSrc $worldSrc $entitySrc $combatSrc $hdTexSrc $uiSrc $speedHudSrc $def -lole32 -lgdi32 -o $outDll
    exit $LASTEXITCODE
}

$mingw = Get-Command i686-w64-mingw32-g++ -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue
if ($mingw) {
    Write-Host "[BUILD] Using MinGW-w64 x86: $mingw"
    & $mingw -shared -O2 -Wall -Wextra -std=c++17 `
        "-I$engInc" '-Wl,--kill-at' -static-libgcc -static-libstdc++ `
        $src $camSrc $timerSrc $inputSrc $rendererSrc $simSrc $worldSrc $entitySrc $combatSrc $hdTexSrc $uiSrc $speedHudSrc $def -lole32 -lgdi32 -o $outDll
    exit $LASTEXITCODE
}

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue
if ($cl) {
    Write-Host "[BUILD] Using MSVC cl.exe: $cl"
    & $cl /nologo /O2 /W4 /EHsc /LD "/I$engInc" $src $camSrc $timerSrc $inputSrc $rendererSrc $simSrc $worldSrc $entitySrc $combatSrc $hdTexSrc $uiSrc $speedHudSrc /Fe:$outDll /link /DEF:$def ole32.lib gdi32.lib
    exit $LASTEXITCODE
}

Write-Error "Nie znaleziono kompilatora 32-bit x86 (zig / i686-w64-mingw32-g++ / MSVC cl.exe x86)."
exit 1
