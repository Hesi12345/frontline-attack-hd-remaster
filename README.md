# Frontline Attack: War Over Europe — HD Remaster & Reverse Engineering

A modern Direct3D 8 proxy (`d3d8.dll`), engine modernization suite, HD Texture & Lossless UI Remaster, and Python 3 modding toolchain for **Frontline Attack: War Over Europe** (*World War II: Panzer Claws*, 2002, Reality Pump / TopWare Interactive).

> **Wersja polska:** Poniżej znajduje się pełna dokumentacja projektu po angielsku oraz skrócony opis instalacji i skrótów po polsku.

---

## Features

### Display, Performance & Rendering
- **Borderless Windowed & True Widescreen Hor+**: Native desktop resolution support (`16:9` / `21:9` / `2560x1440`) with mathematically verified right-handed `Hor+` projection (`camera_reimpl`), preventing stretched UI or clipped FOV.
- **High-FPS QPC Frame Pacer (`TargetFPS=144`)**: Replaces the 2002 `RDTSC + Sleep` frame limiter with a decoupled `QueryPerformanceCounter` frame pacer — runs smoothly at 60/120/144+ FPS without accelerating unit movement or simulation speed.
- **16x Anisotropic Filtering (`AnisotropicFiltering=16`)**: Forces sharp anisotropic filtering on 3D geometry and terrain while automatically preserving `D3DTEXF_POINT` for 2D UI panels, bitmap fonts, and water RTT shaders.
- **Full Mesh Detail & Draw Distance (`ForceMaxMeshLod=1`, `ScaleMeshDrawDist=1`, `DisableAdaptiveDrawDist=1`)**: Prevents LOD downgrades and adaptive terrain draw-distance drops when zooming out (`MaxZoomScale=1.5`).

### Visual & UI Remaster
- **Runtime HD Texture Override (`hdtex_reimpl`)**: Loads loose `.dds` replacements (`DXT1`, `DXT5`, `ARGB8888`) from `hd_textures\` without modifying `WDFiles\`, complete with negative caching, sequential WinAPI reads, and zero-stall background-safe VFS filtering.
- **HD Texture & Lossless UI Pipeline (`tools/textool/hdtex_tool.py`)**: Supports `4x -> 2x` Lanczos supersampling for world/terrain (`DXT1`/`DXT5`) and **1-mip lossless `ARGB8888`** packing for 2D UI panels, icons, and cursors.
- **Crisp HUD Typography (`ui_reimpl`)**: Upgrades bitmap font rasterization to 32-bit `ANTIALIASED_QUALITY`, adds luminance-aware drop shadows (`FontShadow=1`), and supports HUD `FontScale`.

### Camera & Quality-of-Life Controls
- **Extended Camera (`MaxZoomScale=1.5`, `ScaleFogWithZoom=1`, `UnlockCameraPitch=1`)**: Zoom out farther with proportionally scaled atmospheric/terrain fog and wider tilt angles.
- **WASD Camera & Unit Hotkey Guard (`EnableWasdCamera=1`, `SuppressWasdUnitHotkeys=1`)**: Pan the camera with `W/A/S/D` without triggering unit hotkeys (`Wall`/`Attack`/`Stop`/`DivideSquad`), automatically bypassed inside chat, menus, or when `Ctrl`/`Alt` is held.
- **`ESC` Mission Menu Toggle (`EscOpensMenu=1`)**: Opens/closes the in-mission HUD menu bar cleanly with `ESC` while respecting modal dialogs, chat input, and build/order cancellation.
- **Singleplayer Simulation Speed Control (`ShowSpeedHud=1`, `EnableSpeedHotkeys=1`)**: Clickable RimWorld-style `>` (`1.0x`), `>>` (`1.5x`), `>>>` (`2.0x`) vector HUD widget anchored below the compass, synchronized with `Left Alt + [` / `]` / `\` (`0.5x–4.0x`; strictly disabled in multiplayer).

---

## Installation (for Players)

Download a release archive from **GitHub Releases**:
1. **`FrontlineAttack_HD_Remaster.zip`** — Complete pack (`d3d8.dll` + `fa_re.ini` + `hd_textures\` with 5,549 upscaled world/terrain & lossless UI `.dds` textures).
2. **`FrontlineAttack_QoL_Only.zip`** — Lightweight engine/QoL fixes only (`d3d8.dll` + `fa_re.ini`), using the game's original `.tex` textures.

**Steps:**
1. Extract the archive contents directly into your *Frontline Attack* folder (next to `FA.exe` and `FA.ex2`).
   - No original `.exe` files or `WDFiles\*.wd` archives are modified.
2. Launch `FA.exe` normally.
3. **Uninstall:** Delete `d3d8.dll`, `fa_re.ini`, and `hd_textures\` (plus optional `fa_proxy.log`) from your game directory.

> **[PL] Instalacja w 3 krokach:** Rozpakuj wybraną paczkę (`FrontlineAttack_HD_Remaster.zip` lub lekką `FrontlineAttack_QoL_Only.zip`) bezpośrednio do katalogu gry obok `FA.exe` / `FA.ex2` i uruchom grę normalnie. Odinstalowanie polega na usunięciu skopiowanych plików (`d3d8.dll`, `fa_re.ini`, `hd_textures\`).

---

## Hotkeys & Key `fa_re.ini` Options

### In-Game Shortcuts
| Action | Shortcut | Notes |
|---|---|---|
| Pan Camera | `W` / `A` / `S` / `D` | Automatically disabled in chat, menus, or with `Ctrl`/`Alt` |
| Toggle Mission Menu | `ESC` | Opens/closes bottom HUD menu bar during active missions |
| Speed Up Simulation (SP) | `Left Alt + [` (or `Left Alt + Num+`) | Steps through `0.5x -> 1.0x -> 1.5x -> 2.0x -> 3.0x -> 4.0x` |
| Slow Down Simulation (SP) | `Left Alt + ]` (or `Left Alt + Num-`) | Decreases speed in Singleplayer only |
| Reset Simulation Speed | `Left Alt + \` (or `Left Alt + Num*`) | Resets speed to `1.0x` |
| Speed HUD Widget | Click `>` / `>>` / `>>>` | Anchored cleanly underneath the top-right compass |

### Useful `fa_re.ini` Settings
| Section & Key | Default | Purpose |
|---|---|---|
| `[General] LogVerbose` | `0` | `0` = errors, init & session summary; `1` = full debug log to `fa_proxy.log` |
| `[Display] ForceBorderlessWindow` | `1` | `1` = borderless fullscreen at desktop res (`0` + `ForceWindowed=0` = exclusive fullscreen) |
| `[Display] FixAspectRatio` | `1` | `1` = true widescreen `Hor+` aspect ratio |
| `[Display] MaxZoomScale` | `1.5` | Camera max zoom-out multiplier (`1.0` = vanilla, safe up to `4.0`) |
| `[Display] AnisotropicFiltering` | `16` | `0` or `2`/`4`/`8`/`16` anisotropic filtering |
| `[Display] EnableHdTextures` | `1` | `1` = load `.dds` overrides from `hd_textures\` (silent fallback if folder missing) |
| `[UI] FontScale` | `1.00` | Scales HUD fonts (`0.75`–`1.50`) |
| `[Performance] TargetFPS` | `144` | QPC frame rate limit (`0` = original `RDTSC` limiter) |

---

## For Developers & Modders

### Building `d3d8.dll` (32-bit x86)
Requires **Zig** (`0.17.1+`, used with `-target x86-windows-gnu`), **MinGW-w64** (`i686-w64-mingw32-g++`), or **MSVC x86 (`cl.exe`)**:
```powershell
powershell -ExecutionPolicy Bypass -File tools\proxy_d3d8\build.ps1
```
Output is written to `tools/proxy_d3d8/build/d3d8.dll`.

### Packaging Release Archives
Run from the repository root (requires `hd_textures\` in your game directory for the full pack, or use `-QoLOnly` without textures):
```powershell
# Full HD Remaster ZIP + QoL-Only ZIP
powershell -ExecutionPolicy Bypass -File tools\package_release.ps1 -Zip

# Lightweight QoL-Only ZIP only
powershell -ExecutionPolicy Bypass -File tools\package_release.ps1 -QoLOnly
```

### Python 3 Modding CLI Suite (`tools/`)
Pure Python 3 standard-library tools for lossless inspection and editing of Reality Pump formats (see [docs/MODDING_QUICKSTART.md](docs/MODDING_QUICKSTART.md) for examples):
- `tools/wdtool/wdtool.py` — Extract, list, repack (`SHA256`-verified round-trip), and verify `.wd` archives.
- `tools/partool/partool.py` — Lossless `WW2.par` <-> annotated JSON round-trip editor for unit/weapon stats.
- `tools/lantool/lantool.py` — Lossless `.lan` localization <-> JSON converter.
- `tools/textool/textool.py` & `hdtex_tool.py` — `.tex` decoder/exporter + multithreaded Lanczos/DXT/ARGB8888 `.dds` pack builder.
- `tools/mshtool/mshtool.py` — `.msh` inspector, `.obj`/`.mtl` exporter, and angle-threshold smooth normal + TBN recomputer.
- `tools/leveltool/leveltool.py` — Lossless `.lnd` terrain & `.mis` mission editor.
- `tools/audiotool/audiotool.py` — `.wpk` / `.tws` audio pack & voice-stream extractor/rebuilder.
- `tools/videotool/videotool.py` — `.twv` MPEG-1 video converter.
- `tools/ecotool/disasm_eco.py` — EarthC `.eco` x86 script disassembler & API symbol annotator (`eco_api_table.json`).

### Reverse Engineering Reference
- [docs/REIMP_MAP.md](docs/REIMP_MAP.md) — Engine subsystem reverse-engineering & C++ reimplementation map (`FA.ex2`).
- [analysis/symbols_FA.ex2.csv](analysis/symbols_FA.ex2.csv) — Verified `FA.ex2` function & global symbol table (Ghidra-ready via `scripts/ApplySymbols.java`).

---

## Disclaimer

This is an unofficial, fan-made reverse-engineering and engine modernization project for educational, preservation, and quality-of-life purposes.
It requires a **legally owned copy** of *Frontline Attack: War Over Europe* (Reality Pump / TopWare Interactive).
**No copyrighted original game executables, archives (`.wd`), textures, 3D models, audio files, missions, or scripts are included in this repository.**
