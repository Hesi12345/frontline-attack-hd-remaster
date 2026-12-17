#pragma once
/**
 * speed_hud.h — Opcjonalny, minimalistyczny widget HUD wyboru predkosci
 * symulacji w stylu RimWorld (> = 1.0x, >> = 1.5x, >>> = 2.0x) zakotwiczony
 * bezposrednio pod kompasem, rysowany wektorowo w Frame_Render przed kursorem
 * i zsynchronizowany dwukierunkowo z SimReimpl.
 */

#include <stdint.h>

namespace fa_reimpl {

struct SpeedHudRect {
    int32_t left   = 0;
    int32_t top    = 0;
    int32_t right  = 0;
    int32_t bottom = 0;
};

struct SpeedHudLayout {
    SpeedHudRect panel{};
    SpeedHudRect buttons[3]{};
    float        scale    = 1.0f;
    int32_t      triW     = 9;
    int32_t      triH     = 15;
    int32_t      innerGap = 2;
};

struct SpeedHudVisibilityInput {
    bool     showSpeedHud       = false;
    int32_t  gameState          = 4;
    int32_t  uiModeState        = 4;
    uint32_t modalOverlayFlags  = 0u;
    uint32_t cameraControlFlags = 0u;
    uint32_t hudDisableMask     = 0u;
};

typedef void (*SpeedHudLogFn)(const char* fmt, ...);

/**
 * Zwraca true WYLACZNIE gdy:
 *   showSpeedHud == true, aktywna misja/potyczka SP (gameState == 0 || gameState == 1),
 *   uiModeState < 4, brak okna modalnego/briefingu ((modalOverlayFlags & 0x08) == 0),
 *   brak przerywnika ((cameraControlFlags & 0x01000000) == 0 && (hudDisableMask & 0x4000) == 0).
 */
bool ShouldShowSpeedHud(const SpeedHudVisibilityInput& in);

/**
 * Wylicza domyslny prostokat kompasu z FA.ex2 (0x0041C430):
 * rozmiar = (int)(screenH * 0.1f), prawy gorny rog ekranu.
 */
SpeedHudRect ComputeDefaultCompassRect(int32_t screenW, int32_t screenH);

/**
 * Wylicza pozycje grup ikon (> = 1.0x, >> = 1.5x, >>> = 2.0x) wycentrowanych
 * bezposrednio pod dolna krawedzia kompasu (compassRect lub domyslnego kompasu).
 */
SpeedHudLayout ComputeSpeedHudLayout(
    int32_t screenW,
    int32_t screenH,
    const SpeedHudRect* compassRect = nullptr);

/**
 * Wariant czytajacy biezacy prostokat kompasu z globali FA.ex2 (0x0085C088..0x0085C094)
 * z bezpiecznym fallbackiem do ComputeDefaultCompassRect.
 */
SpeedHudLayout ComputeLiveSpeedHudLayout(int32_t screenW, int32_t screenH);

bool PointInSpeedHudRect(const SpeedHudRect& rc, int32_t x, int32_t y);

/**
 * Zwraca indeks przycisku (0..2) pod kursorem lub -1.
 */
int HitTestSpeedHud(const SpeedHudLayout& layout, int32_t mouseX, int32_t mouseY);

/**
 * Zwraca indeks aktywnego przycisku (0 dla ~1.0x, 1 dla ~1.5x, 2 dla ~2.0x)
 * lub -1 dla innych predkosci ustawionych klawiatura (np. 0.5x, 3.0x, 4.0x).
 */
int GetActiveSpeedHudButton(float simSpeedScale);

/**
 * Zwraca mnoznik predkosci powiazany z indeksem przycisku (0->1.0f, 1->1.5f, 2->2.0f).
 */
float GetSpeedHudButtonValue(int btnIdx);

void ConfigureSpeedHud(bool showSpeedHud, bool logVerbose, SpeedHudLogFn logFn);
bool IsSpeedHudEnabled();
bool IsSpeedHudVisibleNow();
bool HandleSpeedHudClick(int btnIdx, int32_t mouseX, int32_t mouseY);

void SetSpeedHudD3D8Device(void* d3dDevice);
void SetSpeedHudRenderTargetSize(int32_t width, int32_t height);
void SetSpeedHudFrameRenderHooked(bool hooked);
bool ShouldUseSpeedHudPresentFallback();
void RenderSpeedHudInActiveScene();
void OnSpeedHudPresent(void* d3dDevice);
void RenderSpeedHudD3D8(void* d3dDevice, int32_t screenW, int32_t screenH, bool inActiveScene);
void ReleaseSpeedHudD3D8Resources(void* d3dDevice);

} // namespace fa_reimpl
