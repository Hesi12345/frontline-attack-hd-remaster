#include "world_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <math.h>
#include <string.h>

namespace fa_reimpl {
namespace {

WorldReimplConfig   g_world_cfg{};
fa_hook::InlineHook g_hook_level_eco;
fa_hook::InlineHook g_hook_weather;
fa_hook::InlineHook g_hook_delayed_events;
fa_hook::InlineHook g_hook_fx_chain;
fa_hook::InlineHook g_hook_projectiles;
fa_hook::InlineHook g_hook_minimap_rebuild;
fa_hook::InlineHook g_hook_minimap_flush;

// Zweryfikowane konwencje wywolan funkcji podsystemow swiata i minimapy w bin/FA.ex2
typedef void     (__stdcall*  PFN_EcoVmStepFrame)(void* vm);
typedef void     (__stdcall*  PFN_EcoVmDispatchTimer)(void* vm, int32_t timerIdx);

typedef void     (__fastcall* PFN_ThiscallVoid)(void* ecx, void* edx);
typedef uint32_t (__fastcall* PFN_ThiscallRetU32)(void* ecx, void* edx);
typedef void     (__fastcall* PFN_WeatherEmitterVoid)(void* ecx, void* edx, void* emitter);
typedef void     (__fastcall* PFN_WeatherCloudOrFog)(void* ecx, void* edx, void* emitter, int32_t force);
typedef void     (__fastcall* PFN_WeatherEmitterDtor)(void* ecx, void* edx, int32_t freeMem);

typedef void     (__cdecl*    PFN_WorldSpawnDelayed)(
    uint32_t parId, uint32_t x, uint32_t y, uint32_t layer, uint32_t arg4, uint32_t owner);
typedef void     (__fastcall* PFN_FxChainSpawnEffect)(
    void* ecx, void* edx, void* levelPtr, uint32_t parId, uint32_t p3, uint32_t p4);

typedef uint32_t (__fastcall* PFN_EntityGetTypeFlags)(void* ecx, void* edx);
typedef int32_t  (__fastcall* PFN_TrainWrapStep)(void* ecx, void* edx, void* levelPtr);
typedef void     (__fastcall* PFN_RefObjPreDestroy)(void* ecx, void* edx);
typedef void     (__fastcall* PFN_RefObjDeletingDtor)(void* ecx, void* edx, int32_t freeMem);

typedef void     (__stdcall*  PFN_MinimapScanGrid)(const int32_t* rect4, int32_t layer, int32_t fullClear);
typedef void     (__cdecl*    PFN_MinimapDrawBox)(void* boxRect, int32_t flag);
typedef void     (__cdecl*    PFN_MinimapUpdateCam)(void);
typedef void     (__fastcall* PFN_IntArraySetSize)(void* ecx, void* edx, int32_t newSize, int32_t growBy, int32_t zeroInit);

inline void ReleaseRefCountedObj(void* rawObj) {
    if (rawObj == nullptr) {
        return;
    }
    int32_t* obj = reinterpret_cast<int32_t*>(rawObj);
    const int32_t prevRef = obj[2];
    obj[2] = prevRef - 1;
    if (prevRef - 1 == 0) {
        void** vtbl = *reinterpret_cast<void***>(obj);
        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
            reinterpret_cast<PFN_RefObjPreDestroy>(vtbl[0x14 / 4])(obj, nullptr);
        }
        reinterpret_cast<PFN_RefObjDeletingDtor>(vtbl[0x0C / 4])(obj, nullptr, 1);
    }
}

inline void FillU32(uint32_t* dst, uint32_t count, uint32_t value) {
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] = value;
    }
}

inline void MaskU32(uint32_t* dst, uint32_t count, uint32_t mask) {
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] &= mask;
    }
}

} // namespace

uint8_t ComputeLevelEcoTimerMask(uint32_t levelTick, const uint32_t divisors[8]) {
    if (divisors == nullptr) {
        return 0u;
    }
    uint8_t mask = 0u;
    for (int i = 0; i < 8; ++i) {
        if (divisors[i] != 0u && (levelTick % divisors[i]) == 0u) {
            mask = static_cast<uint8_t>(mask | static_cast<uint8_t>(1u << i));
        }
    }
    return mask;
}

int32_t ComputeWeatherEmitterIntensity(
    uint8_t phase,
    int32_t elapsed,
    int32_t rampUp,
    int32_t rampDown,
    int32_t endTick,
    int32_t maxIntensity)
{
    if (phase == 0u) {
        if (rampUp < elapsed || rampUp == 0) {
            return maxIntensity;
        }
        return (maxIntensity * elapsed) / rampUp;
    }
    if (phase == 1u) {
        return maxIntensity;
    }
    if (phase == 2u) {
        if (rampDown == 0) {
            return 0;
        }
        return ((endTick - elapsed) * maxIntensity) / rampDown;
    }
    return 0;
}

void ComputeWeatherWindResult(
    int32_t  sumX,
    int32_t  sumY,
    int32_t& outX,
    int32_t& outY,
    int32_t& outMag)
{
    const double sq = static_cast<double>(sumX) * static_cast<double>(sumX)
                    + static_cast<double>(sumY) * static_cast<double>(sumY);
    const int32_t rawMag = static_cast<int32_t>(sqrt(sq));
    int32_t scaledMag = (rawMag * 15) / 10;
    if (scaledMag > 15) {
        scaledMag = 15;
    }
    if (rawMag < 1) {
        outX = 0;
        outY = 0;
    } else {
        outX = (scaledMag * sumX) / rawMag;
        outY = (scaledMag * sumY) / rawMag;
    }
    outMag = scaledMag;
}

void AlignMinimapDirtyRect4(
    int32_t  x0,
    int32_t  y0,
    int32_t  x1,
    int32_t  y1,
    int32_t& outX0,
    int32_t& outY0,
    int32_t& outX1,
    int32_t& outY1)
{
    outX0 = x0 & ~3;
    outY0 = y0 & ~3;
    outX1 = ((x1 - 1) & ~3) + 4;
    outY1 = ((y1 - 1) & ~3) + 4;
}

int32_t CoalesceMinimapDirtyQueue(
    const uint32_t*  entries,
    int32_t          count,
    MinimapDirtyBox* outBoxes,
    int32_t          maxBoxes)
{
    if (entries == nullptr || count <= 0 || outBoxes == nullptr || maxBoxes <= 0) {
        return 0;
    }

    uint32_t first = entries[0];
    uint32_t minX  = first & 0xFFu;
    uint32_t maxX  = minX;
    uint32_t minY  = (first >> 8) & 0xFFu;
    uint32_t maxY  = minY;
    int32_t  outCount = 0;

    for (int32_t i = 1; i < count; ++i) {
        const uint32_t cur  = entries[i];
        const uint32_t diff = cur ^ first;
        if ((diff & 0x0FFF0000u) == 0u) {
            if (static_cast<uint8_t>(diff) != 0u) {
                const uint32_t x = cur & 0xFFu;
                if (x < minX) { minX = x; }
                if (x > maxX) { maxX = x; }
            }
            if (static_cast<uint8_t>(diff >> 8) != 0u) {
                const uint32_t y = (cur >> 8) & 0xFFu;
                if (y < minY) { minY = y; }
                if (y > maxY) { maxY = y; }
            }
        } else {
            if (outCount < maxBoxes) {
                outBoxes[outCount++] = MinimapDirtyBox{ minX, minY, maxX + 1u, maxY + 1u };
            }
            first = cur;
            minX  = cur & 0xFFu;
            maxX  = minX;
            minY  = (cur >> 8) & 0xFFu;
            maxY  = minY;
        }
    }

    if (outCount < maxBoxes) {
        outBoxes[outCount++] = MinimapDirtyBox{ minX, minY, maxX + 1u, maxY + 1u };
    }
    return outCount;
}

uint32_t ComputeMinimapTexTableSlot(const uint8_t* table, uint32_t idx) {
    if (table == nullptr) {
        return 0u;
    }
    const uint32_t mask0C = *reinterpret_cast<const uint32_t*>(table + 0x0C);
    const uint32_t mask10 = *reinterpret_cast<const uint32_t*>(table + 0x10);
    const uint32_t mask18 = *reinterpret_cast<const uint32_t*>(table + 0x18);

    const uint32_t partA = (((idx >> 24) & 0x0Fu) >> table[0x1F]) << table[0x1E];
    const uint32_t partB = ((idx >> 16) & mask18) << table[0x20];
    const uint32_t partC = ((idx >> 12) & mask10) << table[0x1D];
    const uint32_t partD = (idx & mask0C) << table[0x1C];
    return partA | partB | partC | partD;
}

// -----------------------------------------------------------------------------
// 1. LevelEco_StepTick @ 0x005F0C70 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_LevelEco_StepTick(void* thisPtr, void* /*edx*/, uint32_t /*flags*/) {
    using namespace fa_engine;
    uint8_t* self = reinterpret_cast<uint8_t*>(thisPtr);
    *reinterpret_cast<uint32_t*>(self + 0x4C) = 1u;

    void* vm = *reinterpret_cast<void**>(self + 0x48);
    if (vm != nullptr) {
        EngineFunc<PFN_EcoVmStepFrame>(FN_EcoVm_StepFrame)(vm);
        const uint8_t* levelObj = *reinterpret_cast<const uint8_t* const*>(self + 0x50);
        const uint32_t levelTick = *reinterpret_cast<const uint32_t*>(levelObj + 0x74);
        const uint32_t* divisors = reinterpret_cast<const uint32_t*>(self + 0xA8);
        auto dispatchTimer = EngineFunc<PFN_EcoVmDispatchTimer>(FN_EcoVm_DispatchTimer);
        for (int32_t i = 0; i < 8; ++i) {
            if ((levelTick % divisors[i]) == 0u) {
                dispatchTimer(vm, i);
            }
        }
    }
    return 0u;
}

// -----------------------------------------------------------------------------
// 2. Weather_StepTick @ 0x00596FB0 (__thiscall, 1 arg, ret 4, ECX = level+0x13C)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_Weather_StepTick(void* thisPtr, void* /*edx*/, uint32_t /*flags*/) {
    using namespace fa_engine;
    uint8_t* self = reinterpret_cast<uint8_t*>(thisPtr);

    const bool hasActivePrecip =
        (*reinterpret_cast<int32_t*>(self + 0x38) != 0) ||
        (*reinterpret_cast<int32_t*>(self + 0x3C) != 0);

    int32_t precipReset = 0;
    if (hasActivePrecip) {
        int32_t countdown = *reinterpret_cast<int32_t*>(self + 0x40);
        *reinterpret_cast<int32_t*>(self + 0x40) = countdown - 1;
        if (countdown < 1) {
            *reinterpret_cast<int32_t*>(self + 0x3C) = 0;
            precipReset = 1;
            const int32_t rateFlag = *reinterpret_cast<int32_t*>(self + 0x24);
            *reinterpret_cast<int32_t*>(self + 0x40) = (rateFlag > 0) ? 0x28 : 0x3C;
            void* levelPtr = *reinterpret_cast<void**>(self + 0x08);
            EngineFunc<PFN_ThiscallVoid>(FN_Weather_ClearPrecipGrid)(levelPtr, nullptr);
        }
    }

    int32_t windTriggered = 0;
    int32_t windSumX = 0;
    int32_t windSumY = 0;
    if (*reinterpret_cast<int32_t*>(self + 0x34) > 0) {
        int32_t windCd = *reinterpret_cast<int32_t*>(self + 0x4C);
        *reinterpret_cast<int32_t*>(self + 0x4C) = windCd - 1;
        if (windCd < 1) {
            uint8_t* level = *reinterpret_cast<uint8_t**>(self + 0x08);
            *reinterpret_cast<int32_t*>(self + 0x4C) = 0x5A;
            windTriggered = 1;
            *reinterpret_cast<int32_t*>(level + 0x124) = 0;
            *reinterpret_cast<int32_t*>(level + 0x128) = 0;
            *reinterpret_cast<int32_t*>(level + 0x12C) = 0;
            *reinterpret_cast<int32_t*>(level + 0x130) = 0;
            *reinterpret_cast<int32_t*>(level + 0x134) = 0;
            *reinterpret_cast<int32_t*>(level + 0x138) = 0;
        }
    }

    int32_t emitterCount = *reinterpret_cast<int32_t*>(self + 0x14);
    int32_t idx = 0;
    constexpr int32_t kEmitterStride = 0x60;

    while (idx < emitterCount) {
        uint8_t* base = *reinterpret_cast<uint8_t**>(self + 0x10);
        uint8_t* em   = base + idx * kEmitterStride;
        const uint8_t type = em[0x04];

        bool shouldStep = false;
        if (hasActivePrecip && (type == 0u || type == 1u)) {
            *reinterpret_cast<int32_t*>(em + 0x48) += 1;
            shouldStep = (precipReset != 0);
        } else if (type == 4u) {
            *reinterpret_cast<int32_t*>(em + 0x48) += 1;
            shouldStep = (windTriggered != 0);
        } else {
            const int32_t elapsed = *reinterpret_cast<int32_t*>(em + 0x48) + 1;
            *reinterpret_cast<int32_t*>(em + 0x48) = elapsed;
            shouldStep = (elapsed == *reinterpret_cast<int32_t*>(em + 0x4C));
        }

        if (!shouldStep) {
            ++idx;
            continue;
        }

        const int32_t elapsed  = *reinterpret_cast<int32_t*>(em + 0x48);
        const int32_t rampUp   = *reinterpret_cast<int32_t*>(em + 0x18);
        const int32_t rampDown = *reinterpret_cast<int32_t*>(em + 0x20);
        const int32_t maxInt   = *reinterpret_cast<int32_t*>(em + 0x24);
        const int32_t holdEnd  = *reinterpret_cast<int32_t*>(em + 0x38);
        const int32_t endTick  = *reinterpret_cast<int32_t*>(em + 0x3C);

        if (elapsed < rampUp) {
            em[0x40] = 0u;
        } else if (elapsed < holdEnd) {
            em[0x40] = 1u;
        } else if (elapsed < endTick) {
            em[0x40] = 2u;
        } else {
            EngineFunc<PFN_WeatherEmitterVoid>(FN_Weather_CleanupEmitter)(self, nullptr, em);
            void** vtbl = *reinterpret_cast<void***>(em);
            reinterpret_cast<PFN_WeatherEmitterDtor>(vtbl[0x0C / 4])(em, nullptr, 0);

            const int32_t tailCount = (*reinterpret_cast<int32_t*>(self + 0x14) - idx) - 1;
            if (tailCount > 0) {
                uint8_t* arrBase = *reinterpret_cast<uint8_t**>(self + 0x10);
                uint8_t* dst     = arrBase + idx * kEmitterStride;
                memmove(dst, dst + kEmitterStride, static_cast<size_t>(tailCount) * kEmitterStride);
            }
            --emitterCount;
            *reinterpret_cast<int32_t*>(self + 0x14) -= 1;
            EngineFunc<PFN_ThiscallVoid>(FN_Weather_RebuildCounts)(self, nullptr);
            continue;
        }

        int32_t stepDelay = 1;
        switch (type) {
        case 0u:
            EngineFunc<PFN_WeatherCloudOrFog>(FN_Weather_UpdateCloudOrFog)(self, nullptr, em, precipReset);
            stepDelay = 0x28;
            break;
        case 1u:
            EngineFunc<PFN_WeatherCloudOrFog>(FN_Weather_UpdateCloudOrFog)(self, nullptr, em, precipReset);
            stepDelay = 0x3C;
            break;
        case 2u:
        case 3u: {
            const int32_t intensity = ComputeWeatherEmitterIntensity(
                em[0x40], elapsed, rampUp, rampDown, endTick, maxInt);
            *reinterpret_cast<int32_t*>(em + 0x50) = intensity;
            if (intensity == 0) {
                stepDelay = 0x14;
            } else {
                if (type == 2u) {
                    EngineFunc<PFN_WeatherEmitterVoid>(FN_Weather_SpawnRainSnow)(self, nullptr, em);
                } else {
                    EngineFunc<PFN_WeatherEmitterVoid>(FN_Weather_SpawnStormLight)(self, nullptr, em);
                }
                const int32_t denom = (*reinterpret_cast<int32_t*>(em + 0x14)) * intensity;
                const int32_t numer = (type == 2u) ? 400 : 500;
                const int32_t basePeriod = (denom != 0) ? (numer / denom) : 1;
                if (basePeriod < 2) {
                    stepDelay = 1;
                } else {
                    uint32_t seed = EngineGlobal<uint32_t>(ADDR_g_RngSeedWeather);
                    seed = seed * 0x343FDu + 0x269EC3u;
                    EngineGlobal<uint32_t>(ADDR_g_RngSeedWeather) = seed;
                    const int32_t rnd = static_cast<int32_t>((seed >> 16) & 0x7FFFu);
                    stepDelay = (rnd % basePeriod) + (basePeriod / 2);
                }
            }
            break;
        }
        case 4u: {
            const int32_t intensity = ComputeWeatherEmitterIntensity(
                em[0x40], elapsed, rampUp, rampDown, endTick, maxInt);
            *reinterpret_cast<int32_t*>(em + 0x50) = intensity;
            const uint8_t angleByte = em[0x2C];
            const float cosV = reinterpret_cast<const float*>(ADDR_g_CosTable256)[angleByte];
            const float sinV = reinterpret_cast<const float*>(ADDR_g_SinTable256)[angleByte];
            windSumX += static_cast<int32_t>(cosV * static_cast<float>(intensity));
            windSumY -= static_cast<int32_t>(sinV * static_cast<float>(intensity));
            stepDelay = 0x5A;
            break;
        }
        default:
            stepDelay = 1;
            break;
        }

        uint8_t* updatedEm = *reinterpret_cast<uint8_t**>(self + 0x10) + idx * kEmitterStride;
        *reinterpret_cast<int32_t*>(updatedEm + 0x44) = *reinterpret_cast<int32_t*>(updatedEm + 0x48);
        *reinterpret_cast<int32_t*>(updatedEm + 0x4C) = *reinterpret_cast<int32_t*>(updatedEm + 0x48) + stepDelay;
        ++idx;
    }

    if (windTriggered != 0) {
        int32_t outX = 0, outY = 0, outMag = 0;
        ComputeWeatherWindResult(windSumX, windSumY, outX, outY, outMag);
        uint8_t* level = *reinterpret_cast<uint8_t**>(self + 0x08);
        *reinterpret_cast<int32_t*>(level + 0x124) = outX;
        *reinterpret_cast<int32_t*>(level + 0x130) = outX;
        *reinterpret_cast<int32_t*>(level + 0x128) = outY;
        *reinterpret_cast<int32_t*>(level + 0x134) = outY;
        *reinterpret_cast<int32_t*>(level + 0x12C) = outMag;
        *reinterpret_cast<int32_t*>(level + 0x138) = outMag;
    }

    int32_t ambCd = *reinterpret_cast<int32_t*>(self + 0x48);
    *reinterpret_cast<int32_t*>(self + 0x48) = ambCd - 1;
    if (ambCd < 1) {
        *reinterpret_cast<int32_t*>(self + 0x48) = 0x3C;
        if (*reinterpret_cast<int32_t*>(self + 0x28) > 0 ||
            *reinterpret_cast<int32_t*>(self + 0x44) != 0) {
            *reinterpret_cast<uint32_t*>(self + 0x44) =
                EngineFunc<PFN_ThiscallRetU32>(FN_Weather_UpdateAmbientFx)(self, nullptr);
        }
    }

    int32_t skyCd = *reinterpret_cast<int32_t*>(self + 0x58);
    *reinterpret_cast<int32_t*>(self + 0x58) = skyCd - 1;
    if (skyCd < 1) {
        *reinterpret_cast<int32_t*>(self + 0x58) = 0x14;
        EngineFunc<PFN_ThiscallVoid>(FN_Weather_StepAudioAndSky)(self, nullptr);
    }

    return 1u;
}

// -----------------------------------------------------------------------------
// 3. Level_StepDelayedEvents @ 0x0058D350 (__thiscall, 0 arg, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_Level_StepDelayedEvents(void* levelPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t* level = reinterpret_cast<uint8_t*>(levelPtr);
    int32_t count = *reinterpret_cast<int32_t*>(level + 0x1F0);
    int32_t idx   = 0;
    constexpr int32_t kEventStride = 0x1C;

    while (idx < count) {
        uint8_t* arrBase = *reinterpret_cast<uint8_t**>(level + 0x1EC);
        uint32_t* entry  = reinterpret_cast<uint32_t*>(arrBase + idx * kEventStride);
        const int32_t prevTicks = static_cast<int32_t>(entry[6]);
        entry[6] = static_cast<uint32_t>(prevTicks - 1);

        if (prevTicks < 1) {
            EngineFunc<PFN_WorldSpawnDelayed>(FN_World_SpawnDelayedObject)(
                entry[0], entry[1], entry[2], entry[3], entry[4], entry[5]);

            const int32_t tailCount = (*reinterpret_cast<int32_t*>(level + 0x1F0) - idx) - 1;
            if (tailCount > 0) {
                uint8_t* curBase = *reinterpret_cast<uint8_t**>(level + 0x1EC);
                uint8_t* dst     = curBase + idx * kEventStride;
                memmove(dst, dst + kEventStride, static_cast<size_t>(tailCount) * kEventStride);
            }
            --count;
            *reinterpret_cast<int32_t*>(level + 0x1F0) -= 1;
        } else {
            ++idx;
        }
    }
}

// -----------------------------------------------------------------------------
// 4. FxChain_StepTick @ 0x004DA460 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_FxChain_StepTick(void* thisPtr, void* /*edx*/, void* levelPtr) {
    using namespace fa_engine;
    uint8_t* self = reinterpret_cast<uint8_t*>(thisPtr);
    const int32_t prevTick   = *reinterpret_cast<int32_t*>(self + 0x20);
    int32_t       targetTick = *reinterpret_cast<int32_t*>(self + 0x24);
    *reinterpret_cast<int32_t*>(self + 0x20) = prevTick + 1;

    if (prevTick == targetTick) {
        auto spawnStage = EngineFunc<PFN_FxChainSpawnEffect>(FN_FxChain_SpawnStageEffect);
        while (targetTick == prevTick) {
            const uint32_t stage = *reinterpret_cast<uint32_t*>(self + 0x28);
            if (stage > 7u) {
                return 0u;
            }
            const uint8_t* par = *reinterpret_cast<const uint8_t* const*>(self + 0x10);
            const uintptr_t baseOff = 0x54u + static_cast<uintptr_t>(stage) * 0x14u;
            const uint32_t parId = *reinterpret_cast<const uint32_t*>(par + baseOff + 0x00u);
            const uint32_t p3    = *reinterpret_cast<const uint32_t*>(par + baseOff + 0x08u);
            const uint32_t p4    = *reinterpret_cast<const uint32_t*>(par + baseOff + 0x0Cu);

            spawnStage(self, nullptr, levelPtr, parId, p3, p4);
            if (stage == 7u) {
                return 0u;
            }

            const uint8_t* parAfter = *reinterpret_cast<const uint8_t* const*>(self + 0x10);
            const int32_t nextParId = *reinterpret_cast<const int32_t*>(parAfter + baseOff + 0x14u);
            if (nextParId == -1) {
                return 0u;
            }
            *reinterpret_cast<uint32_t*>(self + 0x28) = stage + 1u;
            targetTick = *reinterpret_cast<const int32_t*>(parAfter + baseOff + 0x18u);
            *reinterpret_cast<int32_t*>(self + 0x24) = targetTick;
        }
    }
    return 1u;
}

// -----------------------------------------------------------------------------
// 5. Level_StepProjectiles @ 0x0058D680 (__thiscall, 0 arg, ret) [pociagi/wagony]
// -----------------------------------------------------------------------------
void __fastcall Reimpl_Level_StepProjectiles(void* levelPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t* level = reinterpret_cast<uint8_t*>(levelPtr);
    int32_t count  = *reinterpret_cast<int32_t*>(level + 0x218);
    int32_t idx    = 0;

    while (idx < count) {
        void** arr  = *reinterpret_cast<void***>(level + 0x214);
        void*  obj  = arr[idx];
        void** vtbl = *reinterpret_cast<void***>(obj);
        const uint32_t typeFlags = reinterpret_cast<PFN_EntityGetTypeFlags>(vtbl[0])(obj, nullptr);

        int32_t keepAlive = 0;
        if ((typeFlags & 0x00100201u) == 0x00100201u) {
            keepAlive = EngineFunc<PFN_TrainWrapStep>(FN_TrainWagon_StepTickWrap)(obj, nullptr, level);
        } else {
            keepAlive = EngineFunc<PFN_TrainWrapStep>(FN_ArmoredTrain_StepTickWrap)(obj, nullptr, level);
        }

        if (keepAlive == 0) {
            void** curArr = *reinterpret_cast<void***>(level + 0x214);
            const int32_t tailCount = (*reinterpret_cast<int32_t*>(level + 0x218) - idx) - 1;
            ReleaseRefCountedObj(curArr[idx]);

            if (tailCount > 0) {
                void** arrNow = *reinterpret_cast<void***>(level + 0x214);
                memmove(&arrNow[idx], &arrNow[idx + 1], static_cast<size_t>(tailCount) * sizeof(void*));
            }
            --count;
            *reinterpret_cast<int32_t*>(level + 0x218) -= 1;
        } else {
            ++idx;
        }
    }
}

// -----------------------------------------------------------------------------
// 6. Minimap_RebuildDirtyRect @ 0x00591720 (__cdecl)
// -----------------------------------------------------------------------------
uint32_t __cdecl Reimpl_Minimap_RebuildDirtyRect(
    int32_t x0,
    int32_t y0,
    int32_t x1,
    int32_t y1,
    int32_t /*unused*/,
    int32_t fullClear)
{
    using namespace fa_engine;
    const uint32_t shroudColor = EngineGlobal<uint32_t>(ADDR_g_MinimapShroudColor);
    const uintptr_t activeLvl  = EngineGlobal<uintptr_t>(ADDR_g_MinimapActiveLevel);

    if (EngineGlobal<int32_t>(ADDR_g_MinimapActiveFlag1) == 0 ||
        EngineGlobal<int32_t>(ADDR_g_MinimapActiveFlag2) == 0 ||
        activeLvl == 0u) {
        return 0u;
    }

    EngineGlobal<uintptr_t>(ADDR_g_ActiveLevelPtr) = activeLvl;

    const uint32_t stride      = EngineGlobal<uint32_t>(ADDR_g_MinimapStride);
    const uint32_t strideShift = EngineGlobal<uint32_t>(ADDR_g_MinimapStrideShift) & 0x1Fu;
    uint32_t* bufLive          = EngineGlobal<uint32_t*>(ADDR_g_MinimapBufLiveArgb);
    uint32_t* bufOverlay       = EngineGlobal<uint32_t*>(ADDR_g_MinimapBufOverlay);
    uint32_t* bufBase          = EngineGlobal<uint32_t*>(ADDR_g_MinimapBufBaseArgb);
    uint32_t* bufFog           = EngineGlobal<uint32_t*>(ADDR_g_MinimapBufFogFlags);

    int32_t scanX0 = 0, scanY0 = 0, scanX1 = 0, scanY1 = 0;

    if (x0 < 0) {
        const uint32_t totalTiles = stride * stride;
        if (fullClear == 0) {
            FillU32(bufOverlay, totalTiles, 0u);
            MaskU32(bufFog, totalTiles, 0x0C000000u);
        } else {
            FillU32(bufLive, totalTiles, shroudColor);
            FillU32(bufBase, totalTiles, shroudColor);
            FillU32(bufOverlay, totalTiles, 0u);
            MaskU32(bufFog, totalTiles, 0x04000000u);
            EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyTexFlags) = 1u;
        }
        EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyReset0 + 0x00u) = 0u;
        EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyReset0 + 0x04u) = 0u;
        EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyReset0 + 0x08u) = 0u;
        EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyReset0 + 0x0Cu) = 0u;
        EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyTexFlags + 4u) = 1u;

        scanX0 = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectX0);
        scanY0 = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectY0);
        scanX1 = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectX1);
        scanY1 = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectY1);
    } else {
        AlignMinimapDirtyRect4(x0, y0, x1, y1, scanX0, scanY0, scanX1, scanY1);
        const int32_t mapX0   = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectX0);
        const int32_t mapY0   = EngineGlobal<int32_t>(ADDR_g_MinimapMapRectY0);
        const int32_t relX0   = scanX0 - mapX0;
        const int32_t relEndY = scanY1 - mapY0;
        const uint32_t spanX  = static_cast<uint32_t>((scanX1 - mapX0) - relX0);

        for (int32_t ry = scanY0 - mapY0; ry < relEndY; ++ry) {
            const int32_t off = (ry << strideShift) + relX0;
            if (fullClear == 0) {
                FillU32(bufOverlay + off, spanX, 0u);
                MaskU32(bufFog + off, spanX, 0x0C000000u);
            } else {
                FillU32(bufLive + off, spanX, shroudColor);
                FillU32(bufBase + off, spanX, shroudColor);
                FillU32(bufOverlay + off, spanX, 0u);
                MaskU32(bufFog + off, spanX, 0x04000000u);
                EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyTexFlags) = 1u;
            }
            EngineGlobal<uint32_t>(ADDR_g_MinimapDirtyTexFlags + 4u) = 1u;
        }
    }

    const int32_t lvlMinX = *reinterpret_cast<const int32_t*>(activeLvl + 0x08u);
    const int32_t lvlMinY = *reinterpret_cast<const int32_t*>(activeLvl + 0x0Cu);
    const int32_t lvlMaxX = *reinterpret_cast<const int32_t*>(activeLvl + 0x10u);
    const int32_t lvlMaxY = *reinterpret_cast<const int32_t*>(activeLvl + 0x14u);

    if (scanX0 < lvlMinX) { scanX0 = lvlMinX; }
    if (scanY0 < lvlMinY) { scanY0 = lvlMinY; }
    int32_t clampedX1 = scanX1 + 1;
    if (lvlMaxX <= clampedX1) { clampedX1 = lvlMaxX; }
    int32_t clampedY1 = scanY1 + 1;
    if (lvlMaxY <= clampedY1) { clampedY1 = lvlMaxY; }

    const uint8_t lvlFlags = *reinterpret_cast<const uint8_t*>(activeLvl + 0x30u);
    auto scanGrid = EngineFunc<PFN_MinimapScanGrid>(FN_Minimap_ScanGridAndFog);

    if ((lvlFlags & 0x20u) != 0u) {
        const int32_t rect[4] = { scanX0, scanY0, clampedX1, clampedY1 };
        scanGrid(rect, 0, fullClear);
    }
    if ((lvlFlags & 0x40u) != 0u) {
        const int32_t rect[4] = { scanX0, scanY0, clampedX1, clampedY1 };
        scanGrid(rect, 1, fullClear);
    }

    if (EngineGlobal<int32_t>(ADDR_g_MinimapSelBoxActive) != 0) {
        EngineFunc<PFN_MinimapDrawBox>(FN_Minimap_DrawSelectionBox)(
            reinterpret_cast<void*>(ADDR_g_MinimapSelBoxRect), 1);
    }
    return 1u;
}

// -----------------------------------------------------------------------------
// 7. Minimap_FlushAndUpdate @ 0x00591A50 (__cdecl)
// -----------------------------------------------------------------------------
uint32_t __cdecl Reimpl_Minimap_FlushAndUpdate() {
    using namespace fa_engine;
    const uint8_t* texTable = EngineGlobal<const uint8_t*>(ADDR_g_MinimapTexTable);
    if (texTable == nullptr) {
        return 0u;
    }

    const int32_t qCount = EngineGlobal<int32_t>(ADDR_g_MinimapDirtyQueueCnt);
    if (qCount != 0) {
        const uint32_t* qPtr = EngineGlobal<const uint32_t*>(ADDR_g_MinimapDirtyQueuePtr);
        if (qPtr != nullptr && qCount > 0) {
            uint32_t first = qPtr[0];
            uint32_t minX  = first & 0xFFu;
            uint32_t maxX  = minX;
            uint32_t minY  = (first >> 8) & 0xFFu;
            uint32_t maxY  = minY;

            for (int32_t i = 1; i < qCount; ++i) {
                const uint32_t cur  = qPtr[i];
                const uint32_t diff = cur ^ first;
                if ((diff & 0x0FFF0000u) == 0u) {
                    if (static_cast<uint8_t>(diff) != 0u) {
                        const uint32_t x = cur & 0xFFu;
                        if (x < minX) { minX = x; }
                        if (x > maxX) { maxX = x; }
                    }
                    if (static_cast<uint8_t>(diff >> 8) != 0u) {
                        const uint32_t y = (cur >> 8) & 0xFFu;
                        if (y < minY) { minY = y; }
                        if (y > maxY) { maxY = y; }
                    }
                } else {
                    Reimpl_Minimap_RebuildDirtyRect(
                        static_cast<int32_t>(minX),
                        static_cast<int32_t>(minY),
                        static_cast<int32_t>(maxX + 1u),
                        static_cast<int32_t>(maxY + 1u),
                        -1, 0);
                    first = cur;
                    minX  = cur & 0xFFu;
                    maxX  = minX;
                    minY  = (cur >> 8) & 0xFFu;
                    maxY  = minY;
                }
            }
            Reimpl_Minimap_RebuildDirtyRect(
                static_cast<int32_t>(minX),
                static_cast<int32_t>(minY),
                static_cast<int32_t>(maxX + 1u),
                static_cast<int32_t>(maxY + 1u),
                -1, 0);
        }
        EngineFunc<PFN_IntArraySetSize>(FN_IntArray_SetSize)(
            reinterpret_cast<void*>(ADDR_g_MinimapDirtyQueueObj), nullptr, 0, -1, 1);
    }

    const int32_t camIdx = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
    if (camIdx >= 0 && camIdx < 3) {
        const auto* vpSlots = reinterpret_cast<const uint8_t* const*>(ADDR_g_ViewportSlots);
        const uint8_t* vp = vpSlots[camIdx];
        if (vp != nullptr) {
            const int32_t subIdx = *reinterpret_cast<const int32_t*>(vp + 0x1C);
            const uint8_t* subObj = *reinterpret_cast<const uint8_t* const*>(vp + 0x20 + subIdx * 4);
            if (subObj != nullptr) {
                const int32_t camSlot = *reinterpret_cast<const int32_t*>(subObj + 0x08);
                const uint8_t* camSlots = EngineGlobal<const uint8_t*>(ADDR_g_CamSlotsPtr);
                const int32_t lvlIdx = *reinterpret_cast<const int32_t*>(camSlots + camSlot * 0xD0 + 0x8C);
                const auto* lvlSlots = reinterpret_cast<const uintptr_t*>(ADDR_g_LevelSlots);
                if (EngineGlobal<uintptr_t>(ADDR_g_MinimapActiveLevel) == lvlSlots[lvlIdx]) {
                    EngineFunc<PFN_MinimapUpdateCam>(FN_Minimap_UpdateCamFrustum)();
                }
            }
        }
    }

    const uint8_t* curTexTable = EngineGlobal<const uint8_t*>(ADDR_g_MinimapTexTable);
    auto* dirtyTexFlags = reinterpret_cast<uint32_t*>(ADDR_g_MinimapDirtyTexFlags);
    auto uploadSurface = EngineFunc<PFN_ThiscallVoid>(FN_TexSurface_MarkDirtyUpload);

    for (uint32_t i = 0u; i < 4u; ++i) {
        if (dirtyTexFlags[i] != 0u) {
            const uint32_t slot = ComputeMinimapTexTableSlot(curTexTable, i);
            void* const* texArr = *reinterpret_cast<void* const* const*>(curTexTable + 0x28);
            uploadSurface(texArr[slot], nullptr);
            dirtyTexFlags[i] = 0u;
        }
    }
    return 0u;
}

bool InstallWorldReimplHooks(const WorldReimplConfig& cfg, WorldLogFn logFn) {
    g_world_cfg = cfg;
    if (!cfg.reimplSimSubsystems) {
        return false;
    }

    // Prologi zweryfikowane w bin/FA.ex2 (stealLen >= 5 bez relatywnych skokow)
    static const uint8_t kSigLevelEco[16] = {
        0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x48, 0xC7, 0x47,
        0x4C, 0x01, 0x00, 0x00, 0x00, 0x85, 0xC0, 0x74
    };
    static const uint8_t kSigWeather[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x30, 0x53, 0x8B,
        0xD9, 0x56, 0x33, 0xF6, 0x39, 0x73, 0x38, 0x75
    };
    static const uint8_t kSigDelayedEvents[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x8B,
        0xD9, 0x56, 0x33, 0xF6, 0x8B, 0x83, 0xF0, 0x01
    };
    static const uint8_t kSigFxChain[16] = {
        0x55, 0x8B, 0xEC, 0x51, 0x53, 0x56, 0x8B, 0xF1,
        0x57, 0x8B, 0x46, 0x20, 0x8B, 0x4E, 0x24, 0x3B
    };
    static const uint8_t kSigProjectiles[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x8B,
        0xD9, 0x56, 0x33, 0xF6, 0x8B, 0x83, 0x18, 0x02
    };
    static const uint8_t kSigMinimapRebuild[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0xA1, 0xD8,
        0x11, 0xB2, 0x00, 0x56, 0x33, 0xF6, 0x3B, 0xC6
    };
    static const uint8_t kSigMinimapFlush[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0xA1, 0xBC,
        0x01, 0xB2, 0x00, 0x85, 0xC0, 0x0F, 0x84, 0xD0
    };

    const bool okEco = g_hook_level_eco.Install(
        fa_engine::FN_LevelEco_StepTick, kSigLevelEco, sizeof(kSigLevelEco), 6,
        reinterpret_cast<void*>(&Reimpl_LevelEco_StepTick));
    const bool okWeather = g_hook_weather.Install(
        fa_engine::FN_Weather_StepTick, kSigWeather, sizeof(kSigWeather), 6,
        reinterpret_cast<void*>(&Reimpl_Weather_StepTick));
    const bool okDelayed = g_hook_delayed_events.Install(
        fa_engine::FN_Level_StepDelayedEvents, kSigDelayedEvents, sizeof(kSigDelayedEvents), 6,
        reinterpret_cast<void*>(&Reimpl_Level_StepDelayedEvents));
    const bool okFx = g_hook_fx_chain.Install(
        fa_engine::FN_FxChain_StepTick, kSigFxChain, sizeof(kSigFxChain), 6,
        reinterpret_cast<void*>(&Reimpl_FxChain_StepTick));
    const bool okProj = g_hook_projectiles.Install(
        fa_engine::FN_Level_StepProjectiles, kSigProjectiles, sizeof(kSigProjectiles), 6,
        reinterpret_cast<void*>(&Reimpl_Level_StepProjectiles));
    const bool okMiniRebuild = g_hook_minimap_rebuild.Install(
        fa_engine::FN_Minimap_RebuildDirtyRect, kSigMinimapRebuild, sizeof(kSigMinimapRebuild), 6,
        reinterpret_cast<void*>(&Reimpl_Minimap_RebuildDirtyRect));
    const bool okMiniFlush = g_hook_minimap_flush.Install(
        fa_engine::FN_Minimap_FlushAndUpdate, kSigMinimapFlush, sizeof(kSigMinimapFlush), 6,
        reinterpret_cast<void*>(&Reimpl_Minimap_FlushAndUpdate));

    if (logFn) {
        logFn("WorldReimpl: LevelEco(0x005F0C70)=%s, Weather(0x00596FB0)=%s, DelayedEv(0x0058D350)=%s, "
              "FxChain(0x004DA460)=%s, Trains(0x0058D680)=%s, MinimapRebuild(0x00591720)=%s, MinimapFlush(0x00591A50)=%s",
              okEco ? "OK" : "FAILED",
              okWeather ? "OK" : "FAILED",
              okDelayed ? "OK" : "FAILED",
              okFx ? "OK" : "FAILED",
              okProj ? "OK" : "FAILED",
              okMiniRebuild ? "OK" : "FAILED",
              okMiniFlush ? "OK" : "FAILED");
    }

    return okEco && okWeather && okDelayed && okFx && okProj && okMiniRebuild && okMiniFlush;
}

void UninstallWorldReimplHooks() {
    g_hook_minimap_flush.Uninstall();
    g_hook_minimap_rebuild.Uninstall();
    g_hook_projectiles.Uninstall();
    g_hook_fx_chain.Uninstall();
    g_hook_delayed_events.Uninstall();
    g_hook_weather.Uninstall();
    g_hook_level_eco.Uninstall();
}

} // namespace fa_reimpl
