#pragma once
/**
 * re_config_defaults.h — Domyslny nowoczesny preset konfiguracji fa_re.ini
 * oraz bezpieczne automatyczne tworzenie pliku bez nadpisywania ustawien uzytkownika.
 *
 * Kazda opcje mozna recznie ustawic w fa_re.ini na 0 / 1.0, aby przywrocic
 * w 100% oryginalne zachowanie 1:1 silnika FA.ex2.
 */

#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fa_reimpl {

constexpr int   kDefaultLogVerbose              = 0;
constexpr int   kDefaultUseLocalDataPath        = 1;
constexpr int   kDefaultForceWindowed           = 0;
constexpr int   kDefaultForceBorderlessWindow   = 1;
constexpr int   kDefaultFixAspectRatio          = 1;
constexpr float kDefaultFovScale                = 1.0f;
constexpr float kDefaultMaxZoomScale            = 1.5f;
constexpr int   kDefaultScaleFogWithZoom        = 1;
constexpr int   kDefaultUnlockCameraPitch       = 1;
constexpr int   kDefaultAnisotropicFiltering    = 16;
constexpr int   kDefaultEnableHdTextures        = 1;
constexpr int   kDefaultForceMaxMeshLod         = 1;
constexpr int   kDefaultScaleMeshDrawDist       = 1;
constexpr int   kDefaultFontShadow              = 1;
constexpr int   kDefaultFontShadowOffset        = 1;
constexpr int   kDefaultFontQuality             = 1;
constexpr float kDefaultFontScale               = 1.0f;
constexpr int   kDefaultEnableWasdCamera        = 1;
constexpr int   kDefaultSuppressWasdUnitHotkeys = 1;
constexpr float kDefaultCameraScrollSpeed       = 1.0f;
constexpr int   kDefaultEscOpensMenu            = 1;
constexpr int   kDefaultTargetFps               = 144;
constexpr int   kDefaultLogFrameStats           = 0;
constexpr int   kDefaultDisableAdaptiveDrawDist = 1;
constexpr float kDefaultSimSpeedScale           = 1.0f;
constexpr int   kDefaultEnableSpeedHotkeys      = 1;
constexpr int   kDefaultShowSpeedHud            = 1;
constexpr int   kDefaultReimplSimSubsystems     = 0;
constexpr int   kDefaultReimplEntitySubsystems  = 0;
constexpr int   kDefaultReimplCombatSubsystems  = 0;

inline const char* GetDefaultFaReIniContent() {
    return
        "[General]\r\n"
        "; 1 = szczegolowe logowanie do fa_proxy.log (w tym per-tekstura [HdTex] Override),\r\n"
        "; 0 = tylko bledy, inicjalizacja i zbiorcze [HdTex] Session summary\r\n"
        "LogVerbose=0\r\n"
        "\r\n"
        "[Isolation]\r\n"
        "; 1 = przekieruj montowanie VFS (WDFiles\\ i luzne pliki) na katalog z ktorego uruchomiono gre zamiast DataPath z rejestru\r\n"
        "UseLocalDataPath=1\r\n"
        "\r\n"
        "[Display]\r\n"
        "; 1 = wymus tryb okienkowy (z ramka) w CreateDevice\r\n"
        "ForceWindowed=0\r\n"
        "; 1 = wymus tryb okienkowy bez ramki (borderless) w CreateDevice (ma priorytet nad ForceWindowed)\r\n"
        "ForceBorderlessWindow=1\r\n"
        "; 1 = dynamicznie poprawia aspect ratio kamery (-W/H zamiast -1.33f) dla ekranow panoramicznych (Hor+)\r\n"
        "FixAspectRatio=1\r\n"
        "; opcjonalny mnoznik pionowego FOV (domyslnie 1.0, zalecany zakres 0.5 - 2.0)\r\n"
        "FovScale=1.0\r\n"
        "; opcjonalny mnoznik maksymalnego oddalenia kamery i farZ (1.0 = oryginal, zalecane np. 1.5 lub 2.0)\r\n"
        "MaxZoomScale=1.5\r\n"
        "; 1 = skaluj dystans mgly terenu i wspolczynnik mgly atmosferycznej razem z MaxZoomScale > 1.0\r\n"
        "ScaleFogWithZoom=1\r\n"
        "; 1 = rozszerz bezpiecznie zakres pochylenia kamery (z gory i nisko pod katem filmowym)\r\n"
        "UnlockCameraPitch=1\r\n"
        "; 0 = oryginalne filtrowanie liniowe, 2/4/8/16 = wymus filtrowanie anizotropowe (16x AF z ochrona UI 2D / POINT)\r\n"
        "AnisotropicFiltering=16\r\n"
        "; 1 = wlacz ladowanie luznych tekstur HD (.dds DXT1/DXT5/ARGB8888) z katalogu hd_textures\\ obok d3d8.dll\r\n"
        "EnableHdTextures=1\r\n"
        "; 1 = wymus zawsze najwyzszy detal modeli 3D (LOD0) dla piechoty niezaleznie od odleglosci kamery\r\n"
        "ForceMaxMeshLod=1\r\n"
        "; 1 = skaluj progi rysowania i LOD modeli 3D razem z MaxZoomScale > 1.0 (brak przedwczesnego znikania obiektow)\r\n"
        "ScaleMeshDrawDist=1\r\n"
        "\r\n"
        "[UI]\r\n"
        "; 1 = czytelny cien pod jasnymi napisami HUD/menu (pomija ciemny tekst o luminancji < 48)\r\n"
        "FontShadow=1\r\n"
        "; przesuniecie cienia w pikselach (1..3)\r\n"
        "FontShadowOffset=1\r\n"
        "; 1 = wymusza ANTIALIASED_QUALITY (4) w CreateFontA + 32-bit rasteryzacje glifow zamiast 1-bit\r\n"
        "FontQuality=1\r\n"
        "; opcjonalny mnoznik rozmiaru czcionek (1.00 = oryginal, zakres 0.75 - 1.50; przy != 1.00 omija FontsCache)\r\n"
        "FontScale=1.00\r\n"
        "\r\n"
        "[Controls]\r\n"
        "; 1 = obsluga W/A/S/D do przesuwania kamery (wylaczona w menu i podczas pisania w polach tekstowych oraz przy Ctrl/Alt)\r\n"
        "EnableWasdCamera=1\r\n"
        "; 1 = gdy aktywne razem z EnableWasdCamera=1, blokuje domyslne skroty jednostek W/A/S/D bez modyfikatorow (Wall/Attack/Stop/DivideSquad), zachowujac Ctrl/Alt/Shift+klawisz oraz czat/menu\r\n"
        "SuppressWasdUnitHotkeys=1\r\n"
        "; mnoznik predkosci przesuwania kamery (krawedz ekranu + klawiatura/WASD; domyslnie 1.0, zakres 0.25 - 4.0)\r\n"
        "CameraScrollSpeed=1.0\r\n"
        "; 1 = nacisniecie ESC w trakcie aktywnej misji otwiera/zamyka pasek Menu HUD (nie ingeruje w czat, dialogi, menu glowne ani anulowanie trybu budowy)\r\n"
        "EscOpensMenu=1\r\n"
        "\r\n"
        "[Performance]\r\n"
        "; 0 = oryginalny limiter RDTSC + Sleep (1:1 z FA.ex2), >0 = precyzyjny frame-pacer QPC (np. 60, 120, 144)\r\n"
        "TargetFPS=144\r\n"
        "; 1 = loguj sredni FPS oraz min/avg/max czas klatki co ~5 sekund do fa_proxy.log\r\n"
        "LogFrameStats=0\r\n"
        "; 1 = wylacza automatyczne zmniejszanie/zwiekszanie dystansu rysowania terenu w Frame_Render (<12 / >18 FPS; zalecane przy MaxZoomScale >= 1.5)\r\n"
        "DisableAdaptiveDrawDist=1\r\n"
        "\r\n"
        "[Gameplay]\r\n"
        "; 1.0 = oryginalne tempo watku symulacji (1:1 z FA.ex2). Zakres 0.25-4.0 (tylko singleplayer; w MP wymuszane jest 1.0)\r\n"
        "SimSpeedScale=1.0\r\n"
        "; 1 = zmiana SimSpeedScale w locie w singleplayerze (bez kolizji ze skrotami gry):\r\n"
        ";     Lewy Alt + [ (szybciej: 0.5 -> 1.0 -> 1.5 -> 2.0 -> 3.0 -> 4.0), Lewy Alt + ] (wolniej), Lewy Alt + \\ (reset 1.0x)\r\n"
        ";     (aliasy dla pelnych klawiatur: Lewy Alt + Num+ / Num- / Num*)\r\n"
        "EnableSpeedHotkeys=1\r\n"
        "; 1 = minimalistyczny widget HUD w prawym gornym rogu ekranu pod kompasem (> = 1.0x, >> = 1.5x, >>> = 2.0x; tylko singleplayer)\r\n"
        "ShowSpeedHud=1\r\n"
        "; 1 = aktywuj eksperymentalne porty C++ 1:1 podsystemow symulacji i swiata (0 = bezpieczny tryb release; SimSpeedScale/ShowSpeedHud nadal dzialaja)\r\n"
        "ReimplSimSubsystems=0\r\n"
        "; 1 = aktywuj eksperymentalne porty C++ 1:1 rdzenia hierarchii encji (0 = bezpieczny tryb release)\r\n"
        "ReimplEntitySubsystems=0\r\n"
        "; 1 = aktywuj eksperymentalne porty C++ 1:1 walki, pancerza, obrazen, XP, pociskow i wiez (0 = bezpieczny tryb release)\r\n"
        "ReimplCombatSubsystems=0\r\n";
}

/**
 * Tworzy domyslny plik fa_re.ini wylacznie wtedy, gdy plik jeszcze nie istnieje
 * (CREATE_NEW — atomowo gwarantuje brak nadpisania konfiguracji uzytkownika).
 * Zwraca true, jesli utworzono nowy plik, false jesli juz istnial lub wystapil blad zapisu.
 */
inline bool EnsureDefaultFaReIniExists(const char* iniPath) {
#ifdef _WIN32
    if (iniPath == nullptr || iniPath[0] == '\0') {
        return false;
    }
    HANDLE hFile = CreateFileA(
        iniPath,
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    const char* content = GetDefaultFaReIniContent();
    const DWORD totalBytes = static_cast<DWORD>(strlen(content));
    DWORD written = 0u;
    const BOOL ok = WriteFile(hFile, content, totalBytes, &written, nullptr);
    CloseHandle(hFile);
    return (ok != FALSE) && (written == totalBytes);
#else
    (void)iniPath;
    return false;
#endif
}

} // namespace fa_reimpl
