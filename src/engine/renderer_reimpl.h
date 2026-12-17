#pragma once
/**
 * renderer_reimpl.h — Reimplementacja 1:1 w C++ glownego przebiegu renderowania klatki
 * w FA.ex2 (Frame_Render @ 0x007B47D0) oraz opcjonalnego wylaczenia adaptacyjnego
 * skracania dystansu rysowania terenu (Terrain_AdjustDrawDistance @ 0x0070DE60).
 */

#include <stdint.h>

namespace fa_reimpl {

struct RendererConfig {
    bool  disableAdaptiveDrawDist = false; // true = nie wywoluj 0x0070DE60 w Frame_Render
    bool  showSpeedHud            = false; // true = rysuj SpeedHud w Frame_Render przed kursorem (0x007B73A0)
    bool  forceMaxMeshLod         = false; // true = wymus LOD0 dla piechoty niezaleznie od odleglosci
    bool  scaleMeshDrawDist       = false; // true = skaluj progi rysowania/LOD z MaxZoomScale > 1.0
    bool  scaleFogWithZoom        = false; // informacyjnie, aby nie skalowac mgly podwojnie z camera_reimpl
    float maxZoomScale            = 1.0f;
    bool  logVerbose              = false;
};

using RendererLogFn = void (*)(const char* fmt, ...);

struct FrameTimeRingState {
    float   samples[4];
    int32_t head;
    int32_t tail;
};

struct AdaptiveDrawDistResult {
    bool  evaluatedWindow;
    float frameSeconds;
    float windowMinSeconds;
    bool  shouldAdjust;
    float adjustDelta;
};

/**
 * Czysta, testowalna offline reimplementacja 1:1 koncowki Frame_Render (0x007B5A5C..0x007B5B6F):
 *   - zapisuje czas klatki w sekundach do 4-elementowego bufora pierscieniowego,
 *   - co 3 klatki wyznacza minimum w oknie i przesuwa head,
 *   - gdy gameState != 4 i !disableAdaptiveDrawDist:
 *       * minSec > 0.083333336f (<12 FPS) -> delta = minSec * -25.0f,
 *       * minSec < 0.055555556f (>18 FPS) && drawDistLock == 0 -> delta = 0.25f.
 */
AdaptiveDrawDistResult UpdateFrameTimeRingAndAdaptiveDrawDist(
    FrameTimeRingState& ring,
    uint64_t elapsedTsc,
    uint32_t cpuTicksPerMs,
    int32_t  gameState,
    int32_t  drawDistLock,
    bool     disableAdaptiveDrawDist);

/** Wylicza efektywne kwadraty progow przelaczania LOD0->LOD1 i LOD1->LOD2 modeli. */
void ComputeEffectiveMeshLodDistSq(
    float  baseLod1Sq,
    float  baseLod2Sq,
    bool   forceMaxLod,
    float  zoomScale,
    bool   scaleDrawDist,
    float& outLod1Sq,
    float& outLod2Sq);

/** Skaluje prog rysowania modeli proporcjonalnie do zoomScale, gdy scaleDrawDist == true. */
float ComputeScaledMeshDrawDist(float baseDist, float zoomScale, bool scaleDrawDist);

// Reimplementacja 1:1 funkcji 0x007B47D0 (__cdecl)
void __cdecl Reimpl_Frame_Render(int param_1);

bool InstallRendererReimplHooks(const RendererConfig& cfg, RendererLogFn logFn);
void UninstallRendererReimplHooks();

} // namespace fa_reimpl
