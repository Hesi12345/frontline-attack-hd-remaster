# Frontline Attack: War Over Europe — Modding Quickstart

Praktyczny przewodnik po narzędziach CLI z katalogu `tools/` oraz testowaniu modyfikacji na **luźnych plikach** w izolowanym katalogu roboczym (bez modyfikowania oryginalnych archiwów `.wd` w `WDFiles\` ani wpisów w rejestrze Windows).

> [!IMPORTANT]
> Pracuj zawsze na **kopii gry** (np. w folderze testowym `tmp_test\` lub oddzielnej kopii poza katalogiem oryginału) i nie nadpisuj oryginalnych archiwów `WDFiles\*.wd`.

---

## 1. Narzędzia CLI (Python 3 — czysta biblioteka standardowa)

### `wdtool.py` — archiwa `.wd` (`WDFiles\*.wd`)
```powershell
# Lista zawartości archiwum
py -3 tools\wdtool\wdtool.py list WDFiles\Parameters.wd

# Rozpakowanie całego archiwum + zapis metadanych (flagi, GUID, u32, FILETIME) do wd_manifest.json
py -3 tools\wdtool\wdtool.py extract WDFiles\Parameters.wd -o tmp_test\extracted_params

# Złożenie archiwum z powrotem z katalogu i manifestu
py -3 tools\wdtool\wdtool.py pack tmp_test\extracted_params -o tmp_test\Parameters_repacked.wd

# Weryfikacja identyczności (metadane + bajty po dekompresji)
py -3 tools\wdtool\wdtool.py verify WDFiles\Parameters.wd tmp_test\Parameters_repacked.wd
```

### `partool.py` — statystyki jednostek, broni i technologii (`WW2.par`)
```powershell
# Bezstratny eksport do JSON (opcjonalnie --annotate z nazwami pól z tools\partool\par_schema.json)
py -3 tools\partool\partool.py export tmp_test\extracted_params\PARAMETERS\WW2.par --annotate -o tmp_test\WW2.json

# Kompilacja zmodyfikowanego JSON z powrotem do binarnego pliku .par
py -3 tools\partool\partool.py import tmp_test\WW2.json -o tmp_test\WW2_mod.par

# Weryfikacja SHA256 bajt po bajcie (bez edycji JSON daje 100% SHA256 MATCH)
py -3 tools\partool\partool.py verify tmp_test\extracted_params\PARAMETERS\WW2.par tmp_test\WW2_mod.par
```

### `lantool.py` — teksty i lokalizacje (`.lan` z `WDFiles\Language.wd`)
```powershell
# Eksport do bezstratnego JSON
py -3 tools\lantool\lantool.py export tmp_test\lan_samples\Language\Language.lan -o tmp_test\Language.json

# Kompilacja z powrotem do binarnego .lan
py -3 tools\lantool\lantool.py import tmp_test\Language.json -o tmp_test\Language_mod.lan

# Weryfikacja SHA256 bajt po bajcie
py -3 tools\lantool\lantool.py verify tmp_test\lan_samples\Language\Language.lan tmp_test\Language_mod.lan
```

### `textool.py` — tekstury `.tex` (`Textures.wd`, `Interface.wd`, `InterfaceEx.wd`)
```powershell
# Podgląd nagłówka, formatu pikseli, sub-obrazów i liczby mipmap
py -3 tools\textool\textool.py info tmp_test\tex_samples\GER_Vehicles_09.tex

# Eksport warstwy bazowej (mip 0) do PNG
py -3 tools\textool\textool.py to-png tmp_test\tex_samples\GER_Vehicles_09.tex -o tmp_test\GER_Vehicles_09.png

# Eksport konkretnego kafelka/sub-obrazu i poziomu mipmapy (np. z atlasów Interface.wd)
py -3 tools\textool\textool.py to-png tmp_test\tex_samples\menu.tex --sub-index 2 --mip 0 -o tmp_test\menu_sub2.png

# Pakowanie własnego PNG HD z powrotem do nieskompresowanego .tex (BGRA 8888 + opcjonalne mipmapy)
py -3 tools\textool\textool.py from-png tmp_test\GER_Vehicles_09_hd.png --format 8888 --mips 4 -o tmp_test\GER_Vehicles_09_hd.tex
```

### `mshtool.py` — modele 3D `.msh` (`WDFiles\Meshes.wd`) -> `.obj` + `.mtl` + `.png`
```powershell
# Inspekcja nagłówka, sub-meshy, kości/pivotów i przypisanych tekstur
py -3 tools\mshtool\mshtool.py info tmp_test\msh_samples\GER_CC1CJ.msh

# Eksport samej geometrii 3D do Wavefront .obj (z grupami sub-meshy, UV i normalnymi)
py -3 tools\mshtool\mshtool.py to-obj tmp_test\msh_samples\GER_CC1CJ.msh -o tmp_test\GER_CC1CJ.obj

# Eksport .obj razem z materiałem .mtl i automatycznym dekodowaniem tekstur diffuse .tex -> .png
py -3 tools\mshtool\mshtool.py to-obj tmp_test\msh_samples\NEU_FACTORY_GER.msh -o tmp_test\msh_textured\NEU_FACTORY_GER.obj --with-mtl --tex-wd WDFiles\Textures.wd

# Skan walidujący wszystkich plików .msh w archiwum
py -3 tools\mshtool\mshtool.py scan-wd WDFiles\Meshes.wd
```

### `ecotool/disasm_eco.py` — skrypty misji i AI (`.eco` z `WDFiles\Scripts.wd`)
```powershell
# Szybkie podsumowanie wywołań EarthC API i używanych stringów
py -3 tools\ecotool\disasm_eco.py tmp_test\eco_samples\Scripts\Campaigns\GER\Missions\Ger_1_1.eco --calls-summary

# Pełny disassembler Sekcji 7 z nazwami API z tools\ecotool\eco_api_table.json do pliku
py -3 tools\ecotool\disasm_eco.py tmp_test\eco_samples\Scripts\Campaigns\GER\Missions\Ger_1_1.eco --all --out tmp_test\Ger_1_1_annotated.txt
```

### `leveltool/inspect_level.py` — mapy terenu `.lnd` i misje `.mis` (`WDFiles\Levels.wd`)
```powershell
# Inspekcja pliku terenu .lnd (wymiary, margines, zakres wysokości, woda)
py -3 tools\leveltool\inspect_level.py "tmp_test\levels_samples\Levels\!GER_1_1.lnd"

# Inspekcja misji .mis z listą waypointów (np. dla GetPointX/GetPointY w .eco) i 10 pierwszymi obiektami
py -3 tools\leveltool\inspect_level.py "tmp_test\levels_samples\Levels\!GER_1_1.mis" --list-waypoints --list-objects 10

# Pełna walidacja wszystkich par .lnd/.mis w archiwum .wd
py -3 tools\leveltool\inspect_level.py --scan-wd WDFiles\Levels.wd
```

### `leveltool/leveltool.py` — bezstratny edytor misji `.mis` i terenu `.lnd` (`WDFiles\Levels.wd`)
```powershell
# Bezstratny eksport misji .mis do JSON (nagłówek, 16 graczy, waypointy wp1/wp2, obiekty startowe)
py -3 tools\leveltool\leveltool.py export-mis "tmp_test\levels_samples\Levels\!GER_1_1.mis" -o tmp_test\GER_1_1_mis.json

# Kompilacja zmodyfikowanego JSON z powrotem do binarnego .mis
py -3 tools\leveltool\leveltool.py import-mis tmp_test\GER_1_1_mis.json -o tmp_test\GER_1_1_mod.mis

# Weryfikacja SHA256 bajt po bajcie (bez edycji JSON daje 100% SHA256 MATCH)
py -3 tools\leveltool\leveltool.py verify "tmp_test\levels_samples\Levels\!GER_1_1.mis" tmp_test\GER_1_1_mod.mis

# Bezstratny eksport terenu .lnd do katalogu (lnd_meta.json, heightmap.raw, layer1..3.raw, water_map.raw, heightmap_preview.png)
py -3 tools\leveltool\leveltool.py export-lnd "tmp_test\levels_samples\Levels\!GER_1_1.lnd" -o tmp_test\lnd_roundtrip\GER_1_1

# Kompilacja zmodyfikowanych siatek z katalogu z powrotem do binarnego .lnd
py -3 tools\leveltool\leveltool.py import-lnd tmp_test\lnd_roundtrip\GER_1_1 -o tmp_test\lnd_roundtrip\GER_1_1_rebuilt.lnd

# Weryfikacja SHA256 bajt po bajcie dla pliku .lnd
py -3 tools\leveltool\leveltool.py verify-lnd "tmp_test\levels_samples\Levels\!GER_1_1.lnd" tmp_test\lnd_roundtrip\GER_1_1_rebuilt.lnd
```
Kolumny obiektów `object_9col` / `object_13col` w JSON: `x, y, layer, direction (0..255), owner_player (0..15; 14=neutral), hp_percent (0..100), experience (0..1020), construction_percent (0..100), ammo_percent (-1 lub 0..100), par_id` (+ opcjonalnie `extra[4]`).
W `.lnd` siatka `heightmap.raw` oraz `water_map.raw` to surowe `uint16` LE (`width * height`), a `layer1.raw`..`layer3.raw` to surowe `uint8` (`width * height`).

### `audiotool/audiotool.py` — edytor deskryptorów `.wpk` i muzyki `.tws`
```powershell
# Bezstratny eksport deskryptora dźwięków .wpk do JSON i kompilacja z powrotem
py -3 tools\audiotool\audiotool.py export-wpk tmp_test\audio_samples\EXP_BUILDING_B.wpk -o tmp_test\audio_roundtrip\EXP_BUILDING_B.json
py -3 tools\audiotool\audiotool.py import-wpk tmp_test\audio_roundtrip\EXP_BUILDING_B.json -o tmp_test\audio_roundtrip\EXP_BUILDING_B_rebuilt.wpk
py -3 tools\audiotool\audiotool.py verify-wpk tmp_test\audio_samples\EXP_BUILDING_B.wpk tmp_test\audio_roundtrip\EXP_BUILDING_B_rebuilt.wpk

# Eksport muzyki .tws -> standardowy .mp2 i pakowanie z powrotem do .tws (walidacja MPEG-1 Layer II 160 kbps 44100 Hz Stereo + bajt 0x00)
py -3 tools\audiotool\audiotool.py to-mp2 tmp_test\audio_samples\Ambient.tws -o tmp_test\audio_roundtrip\Ambient.mp2
py -3 tools\audiotool\audiotool.py from-mp2 tmp_test\audio_roundtrip\Ambient.mp2 -o tmp_test\audio_roundtrip\Ambient_rebuilt.tws
py -3 tools\audiotool\audiotool.py verify-tws tmp_test\audio_samples\Ambient.tws tmp_test\audio_roundtrip\Ambient_rebuilt.tws
```

### `videotool/videotool.py` — konwersja i podgląd wideo `.twv` (`WDFiles\Video.wd`)
```powershell
# Skan i walidacja wszystkich 23 plikow .twv wewnatrz WDFiles\Video.wd (read-only)
py -3 tools\videotool\videotool.py scan-wd WDFiles\Video.wd

# Szczegoly naglowka i klatek pojedynczego pliku .twv
py -3 tools\videotool\videotool.py info tmp_test\video_samples\Tank_1.twv

# Przepakowanie .twv -> standardowy MPEG-1 Video (.m1v, odtwarzalny w VLC / FFmpeg)
py -3 tools\videotool\videotool.py to-m1v tmp_test\video_samples\Intro3.twv -o tmp_test\video_out\Intro3.m1v

# Eksport wybranej klatki I (z .twv lub .m1v) do bezstratnego PNG czystym Pythonem
py -3 tools\videotool\videotool.py export-frame tmp_test\video_samples\Tank_1.twv --frame 0 -o tmp_test\video_out\Tank_1_f0.png
```

---

## 2. Testowanie modów na luźnych plikach (`UseLocalDataPath=1`)

Silnik `FA.ex2` sprawdza najpierw **luźne pliki na dysku** względem swojego katalogu roboczego (`DataPath`), a dopiero potem archiwa `WDFiles\*.wd` (potwierdzone w `VFS_MountArchiveOrDirectory` `0x0071E120`).
Dzięki `proxy_d3d8.dll` + `fa_re.ini` możesz testować zmiany **bez pakowania `.wd`** i bez wpływu na oryginalną instalację gry:

1. Skopiuj `tools\proxy_d3d8\build\d3d8.dll` oraz `tools\proxy_d3d8\fa_re.ini` do **katalogu kopii testowej gry** (obok `FA.ex2` / `FA.exe`).
2. Ustaw w `fa_re.ini`:
   ```ini
   [Isolation]
   UseLocalDataPath=1
   ```
   Opcjonalnie do wygodnego testowania na nowoczesnym monitorze włącz też w `[Display]` / `[Controls]`:
   ```ini
   [Display]
   ForceBorderlessWindow=1
   FixAspectRatio=1
   MaxZoomScale=1.5
   ScaleFogWithZoom=1
   UnlockCameraPitch=1

   [Controls]
   EnableWasdCamera=1
   SuppressWasdUnitHotkeys=1
   ```
3. Umieść zmodyfikowany plik w strukturze VFS bezpośrednio w katalogu kopii testowej gry, zachowując dokładną ścieżkę względną z archiwum `.wd`:
   - statystyki jednostek: `<kopia_gry>\Parameters\WW2.par`
   - tekstura HD: `<kopia_gry>\Textures\GER_Vehicles_09.tex`
   - tłumaczenia: `<kopia_gry>\Language\Language.lan`
   - skrypt misji/jednostki: `<kopia_gry>\Scripts\...`
4. Uruchom kopię testową i sprawdź `fa_proxy.log`:
   - `isFAEx2=1` potwierdza rozpoznanie `FA.ex2`,
   - `UseLocalDataPath=1: VFS hooks installed` potwierdza odcięcie od `DataPath` w rejestrze Windows i montowanie wyłącznie z lokalnego folderu kopii testowej (z automatycznym odfiltrowaniem katalogów deweloperskich typu `tools\`, `tmp_test\`, `src\`, `ghidra_proj\`).

> [!TIP]
> Dla skryptów i parametrów (`Parameters\WW2.par`) w trybie **singleplayer** zmiana `WW2.par` ładuje się normalnie — obliczone przy starcie `g_ParametersCRC` (`0x01102C18`) służy do weryfikacji spójności sesji multiplayer (nie blokuje lokalnego SP).
