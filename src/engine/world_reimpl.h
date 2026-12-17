#pragma once
/**
 * world_reimpl.h — Reimplementacja 1:1 podsystemow swiata wywolywanych
 * z Level_StepTick (0x00585FA0) oraz minimapy/mgly wojny z Simulation_StepTick:
 *   - LevelEco_StepTick       (0x005F0C70)
 *   - Weather_StepTick        (0x00596FB0)
 *   - Level_StepDelayedEvents (0x0058D350)
 *   - FxChain_StepTick        (0x004DA460)
 *   - Level_StepProjectiles   (0x0058D680) [pociagi/wagony i ich lancuchy]
 *   - Minimap_RebuildDirtyRect(0x00591720)
 *   - Minimap_FlushAndUpdate  (0x00591A50)
 */

#include <stdint.h>

namespace fa_reimpl {

struct WorldReimplConfig {
    bool reimplSimSubsystems = false;
    bool logVerbose          = false;
};

struct MinimapDirtyBox {
    uint32_t x0 = 0u;
    uint32_t y0 = 0u;
    uint32_t x1 = 0u;
    uint32_t y1 = 0u;
};

typedef void (*WorldLogFn)(const char* fmt, ...);

// Czyste funkcje pomocnicze (testowalne offline w test_proxy.exe)
uint8_t ComputeLevelEcoTimerMask(uint32_t levelTick, const uint32_t divisors[8]);

int32_t ComputeWeatherEmitterIntensity(
    uint8_t phase,
    int32_t elapsed,
    int32_t rampUp,
    int32_t rampDown,
    int32_t endTick,
    int32_t maxIntensity);

void ComputeWeatherWindResult(
    int32_t  sumX,
    int32_t  sumY,
    int32_t& outX,
    int32_t& outY,
    int32_t& outMag);

void AlignMinimapDirtyRect4(
    int32_t  x0,
    int32_t  y0,
    int32_t  x1,
    int32_t  y1,
    int32_t& outX0,
    int32_t& outY0,
    int32_t& outX1,
    int32_t& outY1);

int32_t CoalesceMinimapDirtyQueue(
    const uint32_t*  entries,
    int32_t          count,
    MinimapDirtyBox* outBoxes,
    int32_t          maxBoxes);

uint32_t ComputeMinimapTexTableSlot(const uint8_t* table, uint32_t idx);

// Reimplementacje 1:1 funkcji FA.ex2
uint32_t __fastcall Reimpl_LevelEco_StepTick(void* thisPtr, void* edx, uint32_t flags);
uint32_t __fastcall Reimpl_Weather_StepTick(void* thisPtr, void* edx, uint32_t flags);
void     __fastcall Reimpl_Level_StepDelayedEvents(void* levelPtr, void* edx);
uint32_t __fastcall Reimpl_FxChain_StepTick(void* thisPtr, void* edx, void* levelPtr);
void     __fastcall Reimpl_Level_StepProjectiles(void* levelPtr, void* edx);
uint32_t __cdecl    Reimpl_Minimap_RebuildDirtyRect(
    int32_t  x0,
    int32_t  y0,
    int32_t  x1,
    int32_t  y1,
    int32_t  unused,
    int32_t  fullClear);
uint32_t __cdecl    Reimpl_Minimap_FlushAndUpdate();

// Instalacja / deinstalacja hookow pod ReimplSimSubsystems=1
bool InstallWorldReimplHooks(const WorldReimplConfig& cfg, WorldLogFn logFn);
void UninstallWorldReimplHooks();

} // namespace fa_reimpl
