#include "sim_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <atomic>
#include <math.h>
#include <objbase.h>

namespace fa_reimpl {
namespace {

SimConfig           g_sim_cfg{};
SimLogFn            g_sim_log = nullptr;
fa_hook::InlineHook g_hook_sim_thread_loop;
fa_hook::InlineHook g_hook_sim_step_tick;
fa_hook::InlineHook g_hook_campaign_step_eco;
fa_hook::InlineHook g_hook_mission_delayed_end;
fa_hook::InlineHook g_hook_stats_rolling_history;
fa_hook::InlineHook g_hook_level_step_tick;
std::atomic<float>  g_active_sim_speed_scale{1.0f};

typedef uint64_t (__cdecl*    PFN_ReadTSC)(void);
typedef void     (__cdecl*    PFN_VoidVoid)(void);
typedef int      (__cdecl*    PFN_IntVoid)(void);
typedef void     (__cdecl*    PFN_VoidInt)(int a1);
typedef void     (__cdecl*    PFN_VoidPtr)(void* ptr);
typedef void     (__cdecl*    PFN_VoidPtrInt)(void* ptr, int a2);
typedef void     (__cdecl*    PFN_VoidUInt)(uint32_t a1);
typedef void     (__cdecl*    PFN_VoidUIntInt)(uint32_t a1, int a2);
typedef void*    (__cdecl*    PFN_LoadWaveAsset)(const char* name, int a2, int a3);
typedef void*    (__cdecl*    PFN_AllocZeroed)(uint32_t bytes);
typedef void*    (__cdecl*    PFN_Memmove)(void* dst, const void* src, uint32_t n);
typedef void*    (__cdecl*    PFN_Viewport_GetSlot)(int idx);
typedef void*    (__cdecl*    PFN_Viewport_GetActiveLevel)(int idx);
typedef void     (__cdecl*    PFN_Minimap_Rebuild)(int a1, int a2, int a3, int a4, int a5, int a6);
typedef void     (__stdcall*  PFN_EcoVm_StepFrame)(void* vm);
typedef void     (__stdcall*  PFN_EcoVm_DispatchTimer)(void* vm, int idx);
typedef void     (__stdcall*  PFN_EcoVm_DispatchEvent1)(void* vm, int evType, int p1);
typedef void     (__stdcall*  PFN_EcoVm_DispatchEvent2)(void* vm, int evType, uint32_t p1, uint32_t p2);
typedef void     (__fastcall* PFN_SimQueue_Pump)(void* ecx, void* edx, int maxItems);
typedef void     (__fastcall* PFN_ObjStepTick1C)(void* ecx, void* edx, uint32_t flags);
typedef void     (__fastcall* PFN_ObjStepTickUInt)(void* ecx, void* edx, uint32_t arg);
typedef void     (__fastcall* PFN_Level_StepTick)(void* ecx, void* edx, uint32_t flags);
typedef void     (__fastcall* PFN_ThisCallVoid)(void* ecx, void* edx);
typedef void     (__fastcall* PFN_ThisCallInt)(void* ecx, void* edx, int arg);
typedef int      (__fastcall* PFN_FxChain_StepTick)(void* ecx, void* edx, void* level);
typedef void     (__fastcall* PFN_IntArray_SetSize)(void* ecx, void* edx, int newSize, int growBy, int zeroInit);
typedef void*    (__fastcall* PFN_ThisVoid)(void* ecx, void* edx);
typedef int      (__fastcall* PFN_Viewport_GetCameraView)(void* ecx, void* edx, int idx);

struct DelayedSoundEntry {
    int32_t  ticksRemaining;
    int32_t* refCountedName;
    int32_t  channel;
};
static_assert(sizeof(DelayedSoundEntry) == 0x0C, "Nieprawidlowy rozmiar DelayedSoundEntry");

struct SpatialGridBucket {
    uint32_t reserved0;
    void**   items;
    int32_t  count;
};

inline void ReleaseRefObjPtrSlot(void** slot) {
    if (slot == nullptr) {
        return;
    }
    int32_t* obj = *reinterpret_cast<int32_t**>(slot);
    if (obj != nullptr) {
        const int32_t nextRef = obj[2] - 1;
        obj[2] = nextRef;
        if (nextRef == 0) {
            auto* vtbl = *reinterpret_cast<void***>(obj);
            if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
                reinterpret_cast<PFN_ThisCallVoid>(vtbl[0x14 / 4])(obj, nullptr);
            }
            reinterpret_cast<PFN_ThisCallInt>(vtbl[0x0C / 4])(obj, nullptr, 1);
        }
    }
}

inline void ReleaseRefCountedString(int32_t* refStr, PFN_VoidPtr crtFree) {
    if (refStr != nullptr) {
        const int32_t nextRef = refStr[0] - 1;
        refStr[0] = nextRef;
        if (nextRef == 0) {
            crtFree(refStr);
        }
    }
}

constexpr float kNetAheadFpsFactor = 0.05f; // 0x00808700 w FA.ex2
constexpr int   kMaxSpCatchupTicks = 4;     // maksymalna liczba tickow w jednym zamknieciu g_MainLoopSem

constexpr float kSpeedPresets[] = { 0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f };
constexpr int   kNumSpeedPresets = static_cast<int>(sizeof(kSpeedPresets) / sizeof(kSpeedPresets[0]));

struct SimWinmmTimerGuard {
    typedef UINT (WINAPI* PFN_TimePeriod)(UINT uPeriod);
    HMODULE        hWinmm  = nullptr;
    PFN_TimePeriod fnBegin = nullptr;
    PFN_TimePeriod fnEnd   = nullptr;
    bool           active  = false;

    explicit SimWinmmTimerGuard(bool enable) {
        if (!enable) {
            return;
        }
        hWinmm = LoadLibraryA("winmm.dll");
        if (!hWinmm) {
            return;
        }
        fnBegin = reinterpret_cast<PFN_TimePeriod>(GetProcAddress(hWinmm, "timeBeginPeriod"));
        fnEnd   = reinterpret_cast<PFN_TimePeriod>(GetProcAddress(hWinmm, "timeEndPeriod"));
        if (fnBegin && fnEnd && fnBegin(1) == 0) {
            active = true;
        }
    }

    ~SimWinmmTimerGuard() {
        if (active && fnEnd) {
            fnEnd(1);
        }
        if (hWinmm) {
            FreeLibrary(hWinmm);
        }
    }
};

inline void* LookupActiveCameraLevelPtr() {
    using namespace fa_engine;
    const int32_t camIdx = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
    if (camIdx < 0 || camIdx >= 3) {
        return nullptr;
    }
    auto* viewportSlots = reinterpret_cast<void**>(ADDR_g_ViewportSlots);
    void* vp = viewportSlots[camIdx];
    if (vp == nullptr) {
        return nullptr;
    }
    const int32_t viewSlotIdx = *reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(vp) + 0x1C);
    const int32_t camView = *reinterpret_cast<int32_t*>(
        reinterpret_cast<uintptr_t>(vp) + 0x20 + static_cast<uintptr_t>(viewSlotIdx) * 4u);
    if (camView == 0) {
        return nullptr;
    }
    auto getSlot = EngineFunc<PFN_Viewport_GetSlot>(FN_Viewport_GetSlot);
    auto getView = EngineFunc<PFN_Viewport_GetCameraView>(FN_Viewport_GetCameraView);
    void* vpObj = getSlot(-1);
    const int viewPtr = getView(vpObj, nullptr, -1);
    const int32_t camSlotId = *reinterpret_cast<int32_t*>(static_cast<uintptr_t>(viewPtr) + 8u);
    const uintptr_t camSlotsBase = EngineGlobal<uintptr_t>(ADDR_g_CamSlotsPtr);
    const int32_t levelIdx = *reinterpret_cast<int32_t*>(
        camSlotsBase + static_cast<uintptr_t>(camSlotId) * 0xD0u + 0x8Cu);
    auto** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
    return levelSlots[levelIdx];
}

} // namespace

bool IsMultiplayerGameState(uint32_t gameState) {
    return gameState == 2u;
}

float ClampSimSpeedScale(float scale) {
    if (!isfinite(scale) || scale <= 0.0f) {
        return 1.0f;
    }
    if (scale < kMinSimSpeedScale) {
        return kMinSimSpeedScale;
    }
    if (scale > kMaxSimSpeedScale) {
        return kMaxSimSpeedScale;
    }
    return scale;
}

float GetActiveSimSpeedScale() {
    return ClampSimSpeedScale(g_active_sim_speed_scale.load(std::memory_order_relaxed));
}

float SetActiveSimSpeedScale(float scale) {
    const float clamped = ClampSimSpeedScale(scale);
    g_active_sim_speed_scale.store(clamped, std::memory_order_relaxed);
    return clamped;
}

void NotifySimSpeedScaleChanged() {
    if (g_hook_sim_thread_loop.installed) {
        fa_engine::EngineGlobal<uint32_t>(fa_engine::ADDR_g_SimResetClockFlag) = 1u;
    }
}

float StepSimSpeedScalePreset(float currentScale, int delta) {
    if (delta == 0) {
        return 1.0f;
    }
    const float cur = ClampSimSpeedScale(currentScale);
    constexpr float kEps = 0.001f;
    if (delta > 0) {
        for (int i = 0; i < kNumSpeedPresets; ++i) {
            if (kSpeedPresets[i] > cur + kEps) {
                return kSpeedPresets[i];
            }
        }
        return kSpeedPresets[kNumSpeedPresets - 1];
    }
    for (int i = kNumSpeedPresets - 1; i >= 0; --i) {
        if (kSpeedPresets[i] < cur - kEps) {
            return kSpeedPresets[i];
        }
    }
    return kSpeedPresets[0];
}

SpeedHotkeyAction EvaluateSpeedHotkeyAction(const SpeedHotkeyGuardInput& in) {
    if (!in.enableSpeedHotkeys || in.msg != 0x100 || in.keyAlreadyLatched) {
        return SpeedHotkeyAction::PassThrough;
    }

    const uint32_t dik = in.dikCode & 0xFFu;
    const bool isInc = (dik == 0x1Au || dik == 0x4Eu); // '[' lub Num+
    const bool isDec = (dik == 0x1Bu || dik == 0x4Au); // ']' lub Num-
    const bool isRst = (dik == 0x2Bu || dik == 0x37u); // '\' lub Num*
    if (!isInc && !isDec && !isRst) {
        return SpeedHotkeyAction::PassThrough;
    }

    // Wymagamy wylacznie Lewego Alta (DIK_LALT = 0x38), bez Ctrl (0x1D/0x9D) i Shift (0x2A/0x36).
    // Uwaga: bit 0x40 w modFlags (g_MouseButtonFlags) oznacza w silniku "dowolny klawisz trzymany",
    // dlatego nie wolno po nim filtrowac kombinacji dwuklawiszowych LAlt+klawisz.
    const bool hasKbd = (in.kbdState != nullptr);
    const bool laltDown = hasKbd
        ? ((in.kbdState[0x38] & 0x80u) != 0u)
        : ((in.modFlags & 0x20u) != 0u);
    const bool ctrlDown = ((in.modFlags & 0x08u) != 0u) ||
                          (hasKbd && (((in.kbdState[0x1D] | in.kbdState[0x9D]) & 0x80u) != 0u));
    const bool shiftDown = ((in.modFlags & 0x04u) != 0u) ||
                           (hasKbd && (((in.kbdState[0x2A] | in.kbdState[0x36]) & 0x80u) != 0u));
    if (!laltDown || ctrlDown || shiftDown) {
        return SpeedHotkeyAction::PassThrough;
    }

    // Tylko aktywna misja/potyczka singleplayer (gameState 0 lub 1), poza czatem i modalami
    if (in.gameState != 0 && in.gameState != 1) {
        return SpeedHotkeyAction::PassThrough;
    }
    if (in.focusedWidget != nullptr || (in.modalOverlayFlags & 0x08u) != 0u) {
        return SpeedHotkeyAction::PassThrough;
    }

    if (isInc) {
        return SpeedHotkeyAction::Increase;
    }
    if (isDec) {
        return SpeedHotkeyAction::Decrease;
    }
    return SpeedHotkeyAction::Reset;
}

bool ApplySpeedHotkeyAction(SpeedHotkeyAction action, uint32_t dikCode) {
    if (action == SpeedHotkeyAction::PassThrough) {
        return false;
    }
    const uint32_t dik = dikCode & 0xFFu;
    const float prev = GetActiveSimSpeedScale();
    float next = prev;
    const char* keyName = "LAlt+\\";
    if (action == SpeedHotkeyAction::Increase) {
        next = StepSimSpeedScalePreset(prev, +1);
        keyName = (dik == 0x4Eu) ? "LAlt+Num+" : "LAlt+[";
    } else if (action == SpeedHotkeyAction::Decrease) {
        next = StepSimSpeedScalePreset(prev, -1);
        keyName = (dik == 0x4Au) ? "LAlt+Num-" : "LAlt+]";
    } else if (action == SpeedHotkeyAction::Reset) {
        next = StepSimSpeedScalePreset(prev, 0);
        keyName = (dik == 0x37u) ? "LAlt+Num*" : "LAlt+\\";
    }

    SetActiveSimSpeedScale(next);
    NotifySimSpeedScaleChanged();
    if (g_sim_cfg.logVerbose && g_sim_log != nullptr) {
        g_sim_log("[SimSpeed] %s -> SimSpeedScale=%.2fx (prev=%.2fx)", keyName, next, prev);
    }
    return true;
}

void SetSimLogConfigForTest(bool logVerbose, SimLogFn logFn) {
    g_sim_cfg.logVerbose = logVerbose;
    g_sim_log            = logFn;
}

uint32_t ComputeSimStepFlags(uint32_t worldTickCount, uint32_t initialFlags, uint32_t minimapRebuildFlag) {
    uint32_t flags = initialFlags;
    if ((worldTickCount % 21u) == 0u) {
        flags |= 2u;
    }
    if (minimapRebuildFlag != 0u) {
        flags |= 6u;
    }
    if ((worldTickCount % 19u) == 0u || minimapRebuildFlag != 0u) {
        flags |= 1u;
    }
    return flags;
}

bool ShouldTriggerAutosave(
    uint32_t worldTickCount,
    int32_t  autosaveEnabled,
    int32_t  autosaveMinutes,
    uint32_t simTickHz) {
    if (autosaveEnabled == 0 || autosaveMinutes == 0 || simTickHz == 0u) {
        return false;
    }
    const uint32_t intervalTicks = simTickHz * static_cast<uint32_t>(autosaveMinutes) * 60u;
    if (intervalTicks == 0u) {
        return false;
    }
    return (worldTickCount % intervalTicks) == 0u;
}

uint64_t ComputeBaseSimStepTsc(uint32_t cpuTicksPerMs, uint32_t simHz) {
    const uint32_t safeHz = (simHz == 0u) ? 20u : simHz;
    return (static_cast<uint64_t>(cpuTicksPerMs) * 1000ULL) / static_cast<uint64_t>(safeHz);
}

int32_t ComputeNetMaxAheadTicks(uint32_t simHz, int32_t netLatencyParam) {
    const double val = static_cast<double>(simHz) *
                       static_cast<double>(kNetAheadFpsFactor) *
                       static_cast<double>(netLatencyParam);
    return static_cast<int32_t>(val);
}

uint64_t ComputeEffectiveSimStepTsc(
    uint64_t baseStepTsc,
    float    simSpeedScale,
    uint32_t gameState) {
    if (IsMultiplayerGameState(gameState)) {
        return baseStepTsc;
    }
    const float clamped = ClampSimSpeedScale(simSpeedScale);
    if (fabsf(clamped - 1.0f) <= 0.001f) {
        return baseStepTsc;
    }
    const double scaled = static_cast<double>(baseStepTsc) / static_cast<double>(clamped);
    if (scaled < 1.0) {
        return 1ULL;
    }
    return static_cast<uint64_t>(scaled + 0.5);
}

bool ShouldResetSimClockInSp(
    uint32_t simResetClockFlag,
    uint64_t simNextTickTsc,
    uint64_t nowTsc,
    uint64_t effectiveStepTsc,
    float    simSpeedScale) {
    const float clamped = ClampSimSpeedScale(simSpeedScale);
    if (fabsf(clamped - 1.0f) <= 0.001f) {
        return true;
    }
    if (simResetClockFlag != 0u) {
        return true;
    }
    const uint64_t maxDrift = (effectiveStepTsc > (UINT64_MAX / 4ULL))
        ? UINT64_MAX
        : (effectiveStepTsc * 4ULL);
    const uint64_t diff = (nowTsc >= simNextTickTsc)
        ? (nowTsc - simNextTickTsc)
        : (simNextTickTsc - nowTsc);
    return diff > maxDrift;
}

bool ShouldWaitForNextRenderFrame(
    uint64_t simMaxAheadTsc,
    uint64_t savedFrameStart,
    uint64_t currentFrameStart,
    uint32_t gameState,
    float    simSpeedScale) {
    if (simMaxAheadTsc != 0ULL || savedFrameStart != currentFrameStart) {
        return false;
    }
    if (!IsMultiplayerGameState(gameState) && ClampSimSpeedScale(simSpeedScale) > 1.001f) {
        return false;
    }
    return true;
}

int32_t ComputeSimSleepMs(uint64_t nextTickTsc, uint64_t nowTsc, uint32_t cpuTicksPerMs) {
    if (cpuTicksPerMs == 0) {
        return 0;
    }
    const int64_t delta = static_cast<int64_t>(nextTickTsc - nowTsc);
    return static_cast<int32_t>(delta / static_cast<int64_t>(cpuTicksPerMs));
}

uint32_t EvalCampaignEcoTimerMask(uint32_t worldTick, const uint32_t divisors[8]) {
    if (divisors == nullptr) {
        return 0u;
    }
    uint32_t mask = 0u;
    for (int i = 0; i < 8; ++i) {
        if (divisors[i] != 0u && (worldTick % divisors[i]) == 0u) {
            mask |= (1u << i);
        }
    }
    return mask;
}

int32_t ComputeStatsHistoryNextCapacity(int32_t newSize, int32_t curCap, int32_t growBy) {
    int32_t step = growBy;
    if (step == 0) {
        step = newSize / 8;
        if (step < 4) {
            step = 4;
        } else if (step > 1024) {
            step = 1024;
        }
    }
    int32_t nextCap = step + curCap;
    if (nextCap < 2) {
        nextCap = 1;
    }
    return nextCap;
}

int32_t StepLevelAreaTimers(LevelAreaTimerEntry* entries, int32_t count) {
    if (entries == nullptr || count <= 0) {
        return count < 0 ? 0 : count;
    }
    int32_t idx = 0;
    while (idx < count) {
        const int32_t prev = entries[idx].ticksRemaining;
        if (prev < 0) {
            ++idx;
            continue;
        }
        const int32_t next = prev - 1;
        entries[idx].ticksRemaining = next;
        if (next > 0) {
            ++idx;
            continue;
        }
        const int32_t tail = (count - idx) - 1;
        for (int32_t j = 0; j < tail; ++j) {
            entries[idx + j] = entries[idx + j + 1];
        }
        --count;
    }
    return count;
}

SpatialGridRange ComputeLevelSpatialGridBounds(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY) {
    SpatialGridRange r{};
    r.minCellX = minX >> 2;
    r.maxCellX = maxX >> 2;
    r.minCellY = minY >> 2;
    r.maxCellY = maxY >> 2;
    return r;
}

uint32_t __cdecl Reimpl_Campaign_StepEcoScripts(void) {
    using namespace fa_engine;

    auto stepEcoVm      = EngineFunc<PFN_EcoVm_StepFrame>(FN_EcoVm_StepFrame);
    auto dispatchTimer  = EngineFunc<PFN_EcoVm_DispatchTimer>(FN_EcoVm_DispatchTimer);
    auto dispatchEv1    = EngineFunc<PFN_EcoVm_DispatchEvent1>(FN_EcoVm_DispatchEvent1);
    auto dispatchEv2    = EngineFunc<PFN_EcoVm_DispatchEvent2>(FN_EcoVm_DispatchEvent2);
    auto onMissionSwap  = EngineFunc<PFN_VoidUIntInt>(FN_Campaign_OnMissionSwap);
    auto finishMission  = EngineFunc<PFN_VoidPtrInt>(FN_Level_FinishMission);
    auto hasPostAction  = EngineFunc<PFN_IntVoid>(FN_Campaign_HasPostAction);
    auto runPostAction  = EngineFunc<PFN_VoidVoid>(FN_Campaign_RunPostAction);
    auto loadWaveAsset  = EngineFunc<PFN_LoadWaveAsset>(FN_Sound_LoadOrGetWaveAsset);
    auto playSound2D    = EngineFunc<PFN_VoidPtr>(FN_Audio_PlaySound2D);
    auto playSoundCh    = EngineFunc<PFN_VoidPtrInt>(FN_Audio_PlaySoundChannel);
    auto crtFree        = EngineFunc<PFN_VoidPtr>(FN_Crt_Free);

    void* ecoVm = EngineGlobal<void*>(ADDR_g_pCampaignEcoVm);
    if (ecoVm != nullptr) {
        stepEcoVm(ecoVm);
        const uint32_t worldTick = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
        const auto* divisors = reinterpret_cast<const uint32_t*>(ADDR_g_CampaignEcoDivisors);
        const uint32_t mask = EvalCampaignEcoTimerMask(worldTick, divisors);
        for (int i = 0; i < 8; ++i) {
            if ((mask & (1u << i)) != 0u) {
                dispatchTimer(ecoVm, i + 4);
            }
        }
        int32_t& pendingEv = EngineGlobal<int32_t>(ADDR_g_CampaignEcoEventId);
        if (pendingEv >= 0) {
            dispatchEv1(ecoVm, 0, pendingEv);
            pendingEv = -1;
            EngineGlobal<int32_t>(ADDR_g_MissionUiRefreshFlg) = 1;
        }
    }

    auto** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
    void* level0 = levelSlots[0];
    if (EngineGlobal<int32_t>(ADDR_g_MissionEndPending) != 0) {
        EngineGlobal<int32_t>(ADDR_g_MissionEndPending)  = 0;
        EngineGlobal<int32_t>(ADDR_g_MissionEndDeferred) = 0;
        EngineGlobal<int32_t>(ADDR_g_MissionEndResult)   = -1;

        if (level0 != nullptr) {
            const uintptr_t missionHdr = *reinterpret_cast<uintptr_t*>(
                reinterpret_cast<uintptr_t>(level0) + 0x20u);
            const uint32_t missionId = *reinterpret_cast<uint32_t*>(missionHdr + 0x90u);
            EngineGlobal<uint32_t>(ADDR_g_ActiveMissionIndex) = missionId;

            onMissionSwap(missionId, -1);

            ecoVm = EngineGlobal<void*>(ADDR_g_pCampaignEcoVm);
            const uint32_t ecoParam = EngineGlobal<uint32_t>(ADDR_g_CampaignEcoParam);
            if (ecoVm != nullptr) {
                dispatchEv2(ecoVm, 1, ecoParam, missionId);
            }
            finishMission(level0, 0);
            ecoVm = EngineGlobal<void*>(ADDR_g_pCampaignEcoVm);
            if (ecoVm != nullptr) {
                dispatchEv2(ecoVm, 2, EngineGlobal<uint32_t>(ADDR_g_CampaignEcoParam), missionId);
            }
            EngineGlobal<int32_t>(ADDR_g_MissionUiRefreshFlg) = 1;
            if (hasPostAction() != 0) {
                runPostAction();
            }

            int32_t& sndCount = EngineGlobal<int32_t>(ADDR_g_DelayedSoundCount);
            if (sndCount > 0) {
                auto* entries = EngineGlobal<DelayedSoundEntry*>(ADDR_g_DelayedSoundListPtr);
                for (int32_t i = 0; i < sndCount; ++i) {
                    ReleaseRefCountedString(entries[i].refCountedName, crtFree);
                    entries[i].refCountedName = nullptr;
                }
                sndCount = 0;
            }
        }
    }

    int32_t& sndCount = EngineGlobal<int32_t>(ADDR_g_DelayedSoundCount);
    int32_t idx = 0;
    while (idx < sndCount) {
        auto* entries = EngineGlobal<DelayedSoundEntry*>(ADDR_g_DelayedSoundListPtr);
        const int32_t prevTicks = entries[idx].ticksRemaining;
        entries[idx].ticksRemaining = prevTicks - 1;
        if (prevTicks < 1) {
            const char* nameStr = reinterpret_cast<const char*>(entries[idx].refCountedName) + 0x0Cu;
            void* soundObj = loadWaveAsset(nameStr, 1, 0);
            const int32_t channel = entries[idx].channel;
            if (channel == -1) {
                playSound2D(soundObj);
            } else {
                playSoundCh(soundObj, channel);
            }

            ReleaseRefCountedString(entries[idx].refCountedName, crtFree);
            entries[idx].refCountedName = nullptr;

            const int32_t tail = (sndCount - idx) - 1;
            for (int32_t j = 0; j < tail; ++j) {
                entries[idx + j] = entries[idx + j + 1];
            }
            --sndCount;

            if (soundObj != nullptr) {
                auto* vtbl = *reinterpret_cast<void***>(soundObj);
                reinterpret_cast<PFN_ThisCallVoid>(vtbl[0x10 / 4])(soundObj, nullptr);
            }
        } else {
            ++idx;
        }
    }
    return 0u;
}

void __cdecl Reimpl_Mission_CheckDelayedEnd(void) {
    using namespace fa_engine;

    auto isEndBlocked = EngineFunc<PFN_IntVoid>(FN_Mission_IsEndBlocked);
    auto triggerEnd   = EngineFunc<PFN_VoidInt>(FN_Mission_TriggerEnd);
    auto flushUiState = EngineFunc<PFN_VoidVoid>(FN_Mission_FlushUiState);

    const int32_t wasDeferred = EngineGlobal<int32_t>(ADDR_g_MissionEndDeferred);
    if (EngineGlobal<int32_t>(ADDR_g_MissionEndPending) != 0 &&
        EngineGlobal<int32_t>(ADDR_g_MissionEndResult) != -1) {
        if (EngineGlobal<int32_t>(ADDR_g_MissionEndDeferred) != 0) {
            EngineGlobal<int32_t>(ADDR_g_MissionEndDeferred) = 0;
            EngineGlobal<int32_t>(ADDR_g_MissionEndPending)  = 0;
        }
        auto** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
        void* level0 = levelSlots[0];
        if (isEndBlocked() == 0 && level0 != nullptr) {
            const uintptr_t missionHdr = *reinterpret_cast<uintptr_t*>(
                reinterpret_cast<uintptr_t>(level0) + 0x20u);
            if (*reinterpret_cast<int32_t*>(missionHdr + 0x90u) != 0) {
                triggerEnd(EngineGlobal<int32_t>(ADDR_g_MissionEndResult));
            }
        }
        if (wasDeferred != 0) {
            EngineGlobal<int32_t>(ADDR_g_MissionEndDeferred) = 1;
            EngineGlobal<int32_t>(ADDR_g_MissionEndPending)  = 1;
        }
    }

    if (EngineGlobal<int32_t>(ADDR_g_MissionUiRefreshFlg) == 0) {
        return;
    }
    EngineGlobal<int32_t>(ADDR_g_MissionUiRefreshFlg) = 0;
    flushUiState();
}

void __cdecl Reimpl_Stats_UpdateRollingHistory(void) {
    using namespace fa_engine;

    auto allocZeroed  = EngineFunc<PFN_AllocZeroed>(FN_Engine_AllocZeroed);
    auto crtFree      = EngineFunc<PFN_VoidPtr>(FN_Crt_Free);
    auto crtMemmove   = EngineFunc<PFN_Memmove>(FN_Crt_Memmove);
    auto arraySetSize = EngineFunc<PFN_IntArray_SetSize>(FN_IntArray_SetSize);

    auto* base = reinterpret_cast<uint32_t*>(ADDR_g_RollingStatBuffers);
    for (int bufIdx = 0; bufIdx < 2; ++bufIdx) {
        uint32_t* rec = base + bufIdx * 9;
        void* arrayObj = reinterpret_cast<void*>(rec + 3);

        auto* oldData = reinterpret_cast<int32_t*>(static_cast<uintptr_t>(rec[4]));
        const uint32_t winLen = rec[2];
        rec[8] = static_cast<uint32_t>(static_cast<int32_t>(rec[8]) - oldData[winLen - 1u]);

        const int32_t prevSize = static_cast<int32_t>(rec[5]);
        const int32_t newSize  = prevSize - 1;
        rec[5] = static_cast<uint32_t>(newSize);

        if (newSize < 1) {
            if (rec[4] == 0u) {
                auto* buf = reinterpret_cast<int32_t*>(allocZeroed(4u));
                rec[4] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf));
                buf[0] = 0;
                rec[6] = 1u;
                rec[5] = 1u;
            } else if (static_cast<int32_t>(rec[6]) < 1) {
                const int32_t nextCap = ComputeStatsHistoryNextCapacity(
                    newSize, static_cast<int32_t>(rec[6]), static_cast<int32_t>(rec[7]));
                auto* newBuf = reinterpret_cast<uint32_t*>(allocZeroed(static_cast<uint32_t>(nextCap) * 4u));
                const auto* curBuf = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(rec[4]));
                const int32_t copyCnt = (newSize > 0) ? newSize : 0;
                for (int32_t k = 0; k < copyCnt; ++k) {
                    newBuf[k] = curBuf[k];
                }
                for (int32_t k = copyCnt; k < 1; ++k) {
                    newBuf[k] = 0u;
                }
                crtFree(reinterpret_cast<void*>(static_cast<uintptr_t>(rec[4])));
                rec[4] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(newBuf));
                rec[5] = 1u;
                rec[6] = static_cast<uint32_t>(nextCap);
            } else {
                if (newSize >= 0 && newSize < 1) {
                    auto* curBuf = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(rec[4]));
                    curBuf[newSize] = 0u;
                }
                rec[5] = 1u;
            }
        } else {
            arraySetSize(arrayObj, nullptr, prevSize, -1, 1);
            auto* curBuf = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(rec[4]));
            crtMemmove(curBuf + 1, curBuf, static_cast<uint32_t>(newSize) * 4u);
            curBuf[0] = 0u;
        }

        auto* finalBuf = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(rec[4]));
        finalBuf[0] = 0u;
    }
}

uint32_t __fastcall Reimpl_Level_StepTick(void* thisPtr, void* /*edx*/, uint32_t flags) {
    using namespace fa_engine;

    auto levelEcoStep   = EngineFunc<PFN_ObjStepTickUInt>(FN_LevelEco_StepTick);
    auto weatherStep    = EngineFunc<PFN_ObjStepTickUInt>(FN_Weather_StepTick);
    auto delayedStep    = EngineFunc<PFN_ThisCallVoid>(FN_Level_StepDelayedEvents);
    auto fxStep         = EngineFunc<PFN_FxChain_StepTick>(FN_FxChain_StepTick);
    auto projStep       = EngineFunc<PFN_ThisCallVoid>(FN_Level_StepProjectiles);

    auto* levelBytes = reinterpret_cast<uint8_t*>(thisPtr);
    *reinterpret_cast<int32_t*>(levelBytes + 0x74u) += 1;

    void* levelEcoObj = *reinterpret_cast<void**>(levelBytes + 0x20u);
    levelEcoStep(levelEcoObj, nullptr, flags);

    const SpatialGridRange grid = ComputeLevelSpatialGridBounds(
        *reinterpret_cast<int32_t*>(levelBytes + 0x08u),
        *reinterpret_cast<int32_t*>(levelBytes + 0x0Cu),
        *reinterpret_cast<int32_t*>(levelBytes + 0x10u),
        *reinterpret_cast<int32_t*>(levelBytes + 0x14u));

    auto** spatialGrid = reinterpret_cast<SpatialGridBucket**>(ADDR_g_LevelSpatialGrid);

    if ((flags & 2u) != 0u) {
        const uint32_t periodicArg = (flags & 0xFFu) >> 2 & 1u;
        for (int32_t cy = grid.minCellY; cy < grid.maxCellY; ++cy) {
            for (int32_t cx = grid.minCellX; cx < grid.maxCellX; ++cx) {
                SpatialGridBucket* bucket = spatialGrid[cy * 64 + cx];
                if (bucket == nullptr) {
                    continue;
                }
                for (int32_t i = 0; i < bucket->count; ++i) {
                    while (i < bucket->count) {
                        auto* obj = reinterpret_cast<int32_t*>(bucket->items[i]);
                        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
                            break;
                        }
                        ReleaseRefObjPtrSlot(&bucket->items[i]);
                        const int32_t tail = (bucket->count - i) - 1;
                        for (int32_t j = 0; j < tail; ++j) {
                            bucket->items[i + j] = bucket->items[i + j + 1];
                        }
                        bucket->count -= 1;
                    }
                    if (i >= bucket->count) {
                        break;
                    }
                    auto* obj = reinterpret_cast<int32_t*>(bucket->items[i]);
                    if (obj[0x0F] == 0) {
                        auto* vtbl = *reinterpret_cast<void***>(obj);
                        reinterpret_cast<PFN_ObjStepTickUInt>(vtbl[0x56C / 4])(obj, nullptr, periodicArg);
                    }
                }
            }
        }
    }

    const uint32_t mainObjFlags = flags & 0xFFFFFFFBu;
    for (int32_t cy = grid.minCellY; cy < grid.maxCellY; ++cy) {
        for (int32_t cx = grid.minCellX; cx < grid.maxCellX; ++cx) {
            SpatialGridBucket* bucket = spatialGrid[cy * 64 + cx];
            if (bucket == nullptr) {
                continue;
            }
            for (int32_t i = 0; i < bucket->count; ++i) {
                while (i < bucket->count) {
                    auto* obj = reinterpret_cast<int32_t*>(bucket->items[i]);
                    if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
                        break;
                    }
                    ReleaseRefObjPtrSlot(&bucket->items[i]);
                    const int32_t tail = (bucket->count - i) - 1;
                    for (int32_t j = 0; j < tail; ++j) {
                        bucket->items[i + j] = bucket->items[i + j + 1];
                    }
                    bucket->count -= 1;
                }
                if (i >= bucket->count) {
                    break;
                }
                auto* obj = reinterpret_cast<int32_t*>(bucket->items[i]);
                if (obj[0x0F] == 0) {
                    obj[2] += 1;
                    auto* vtbl = *reinterpret_cast<void***>(obj);
                    reinterpret_cast<PFN_ObjStepTickUInt>(vtbl[0xA4 / 4])(obj, nullptr, mainObjFlags);
                    const int32_t nextRef = obj[2] - 1;
                    obj[2] = nextRef;
                    if (nextRef == 0) {
                        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
                            reinterpret_cast<PFN_ThisCallVoid>(vtbl[0x14 / 4])(obj, nullptr);
                        }
                        reinterpret_cast<PFN_ThisCallInt>(vtbl[0x0C / 4])(obj, nullptr, 1);
                    }
                }
            }
        }
    }

    weatherStep(levelBytes + 0x13Cu, nullptr, mainObjFlags);
    delayedStep(thisPtr, nullptr);

    int32_t& fxCount = *reinterpret_cast<int32_t*>(levelBytes + 0x204u);
    int32_t fxLimit = fxCount;
    int32_t fxIdx = 0;
    while (fxIdx < fxLimit) {
        auto** fxList = *reinterpret_cast<void***>(levelBytes + 0x200u);
        if (fxStep(fxList[fxIdx], nullptr, thisPtr) == 0) {
            ReleaseRefObjPtrSlot(&fxList[fxIdx]);
            const int32_t tail = (fxCount - fxIdx) - 1;
            for (int32_t j = 0; j < tail; ++j) {
                fxList[fxIdx + j] = fxList[fxIdx + j + 1];
            }
            fxCount -= 1;
            fxLimit -= 1;
        } else {
            ++fxIdx;
        }
    }

    projStep(thisPtr, nullptr);

    auto* areaTimers = *reinterpret_cast<LevelAreaTimerEntry**>(levelBytes + 0x4Cu);
    int32_t& areaTimerCount = *reinterpret_cast<int32_t*>(levelBytes + 0x50u);
    areaTimerCount = StepLevelAreaTimers(areaTimers, areaTimerCount);
    return 0u;
}

uint32_t __cdecl Reimpl_Simulation_StepTick(uint32_t param_1) {
    using namespace fa_engine;

    auto performAutosave   = EngineFunc<PFN_VoidVoid>(FN_Game_PerformAutosave);
    auto checkDelayedEnd   = EngineFunc<PFN_VoidVoid>(FN_Mission_CheckDelayedEnd);
    auto stepEcoScripts    = EngineFunc<PFN_VoidUInt>(FN_Campaign_StepEcoScripts);
    auto updateRollingStat = EngineFunc<PFN_VoidVoid>(FN_Stats_UpdateRollingHistory);
    auto levelStepTick     = EngineFunc<PFN_Level_StepTick>(FN_Level_StepTick);
    auto getFollowCtrl     = EngineFunc<PFN_ThisVoid>(FN_Level_GetFollowUnitCtrl);
    auto playerGetLevel    = EngineFunc<PFN_ThisVoid>(FN_Player_GetActiveLevel);
    auto rebuildMinimap    = EngineFunc<PFN_Minimap_Rebuild>(FN_Minimap_RebuildDirtyRect);
    auto flushMinimap      = EngineFunc<PFN_VoidInt>(FN_Minimap_FlushAndUpdate);
    auto getViewportSlot   = EngineFunc<PFN_Viewport_GetSlot>(FN_Viewport_GetSlot);
    auto getCameraView     = EngineFunc<PFN_Viewport_GetCameraView>(FN_Viewport_GetCameraView);
    auto getViewportLevel  = EngineFunc<PFN_Viewport_GetActiveLevel>(FN_Viewport_GetActiveLevel);

    const uint32_t curState = EngineGlobal<uint32_t>(ADDR_g_GameState);

    if (curState < 3u) {
        const uint32_t prevWorldTick = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
        const uint32_t nextWorldTick = prevWorldTick + 1u;
        EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount) = nextWorldTick;

        if (ShouldTriggerAutosave(
                nextWorldTick,
                EngineGlobal<int32_t>(ADDR_g_AutosaveEnabled),
                EngineGlobal<int32_t>(ADDR_g_AutosaveMinutes),
                EngineGlobal<uint32_t>(ADDR_g_SimTickHz))) {
            performAutosave();
        }

        checkDelayedEnd();
        stepEcoScripts(param_1);

        const uint32_t minimapRebuildSaved = EngineGlobal<uint32_t>(ADDR_g_MinimapForceRebuild);
        const uint32_t stepFlags = ComputeSimStepFlags(prevWorldTick, param_1, minimapRebuildSaved);

        updateRollingStat();

        auto** playerSlots = reinterpret_cast<void**>(ADDR_g_PlayerSlots);
        for (int i = 0; i < 16; ++i) {
            void* player = playerSlots[i];
            if (player != nullptr) {
                auto* vtbl = *reinterpret_cast<void***>(player);
                auto fnStep1C = reinterpret_cast<PFN_ObjStepTick1C>(vtbl[0x1C / 4]);
                fnStep1C(player, nullptr, stepFlags);
            }
        }

        auto** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
        for (int i = 0; i < 4; ++i) {
            void* level = levelSlots[i];
            if (level != nullptr) {
                EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = level;
                levelStepTick(level, nullptr, stepFlags);
            }
        }

        void* hudCtrl = EngineGlobal<void*>(ADDR_g_pLocalHudCtrl);
        if (hudCtrl != nullptr && getFollowCtrl(hudCtrl, nullptr) != nullptr) {
            void* followCtrl = getFollowCtrl(hudCtrl, nullptr);
            EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = playerGetLevel(followCtrl, nullptr);
            auto* vtbl = *reinterpret_cast<void***>(hudCtrl);
            auto fnHudStep1C = reinterpret_cast<PFN_ObjStepTick1C>(vtbl[0x1C / 4]);
            fnHudStep1C(hudCtrl, nullptr, stepFlags);
        }

        if (minimapRebuildSaved != 0u && LookupActiveCameraLevelPtr() != nullptr) {
            rebuildMinimap(-1, -1, -1, -1, -1, 1);
            EngineGlobal<uint32_t>(ADDR_g_MinimapForceRebuild) = 0u;
        }

        if ((prevWorldTick % 11u) == 0u) {
            if (EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex) < 0) {
                return 0u;
            }
            const int32_t camIdx = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
            auto* viewports = reinterpret_cast<void**>(ADDR_g_ViewportSlots);
            if (camIdx < 3 && viewports[camIdx] != nullptr &&
                getCameraView(viewports[camIdx], nullptr, -1) != 0) {
                if (LookupActiveCameraLevelPtr() != nullptr) {
                    flushMinimap(0);
                }
            }
        }

        const int32_t camIdx = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
        auto* viewports = reinterpret_cast<void**>(ADDR_g_ViewportSlots);
        if (camIdx >= 0 && camIdx < 3 && viewports[camIdx] != nullptr) {
            const uint8_t* vp = reinterpret_cast<const uint8_t*>(getViewportSlot(-1));
            const int32_t viewIdx = *reinterpret_cast<const int32_t*>(vp + 0x1C);
            if (*reinterpret_cast<const int32_t*>(vp + 0x20 + static_cast<uintptr_t>(viewIdx) * 4u) != 0) {
                if (LookupActiveCameraLevelPtr() != nullptr) {
                    EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = LookupActiveCameraLevelPtr();
                    return 0u;
                }
                EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = nullptr;
            }
        }
        return 0u;
    }

    // Galaz >= 3 (edytor / menu)
    const uint32_t editorTick = EngineGlobal<uint32_t>(ADDR_g_EditorSimTickCount) + 1u;
    EngineGlobal<uint32_t>(ADDR_g_EditorSimTickCount) = editorTick;

    void* hudCtrl = EngineGlobal<void*>(ADDR_g_pLocalHudCtrl);
    void* followCtrl = getFollowCtrl(hudCtrl, nullptr);
    EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = playerGetLevel(followCtrl, nullptr);
    void* hudCtrlAgain = EngineGlobal<void*>(ADDR_g_pLocalHudCtrl);
    auto* vtbl = *reinterpret_cast<void***>(hudCtrlAgain);
    auto fnHudStep1C = reinterpret_cast<PFN_ObjStepTick1C>(vtbl[0x1C / 4]);
    fnHudStep1C(hudCtrlAgain, nullptr, param_1);

    if ((editorTick % 11u) == 0u) {
        flushMinimap(0);
    }

    void* vp = getViewportSlot(-1);
    if (vp != nullptr) {
        void* vp2 = getViewportSlot(-1);
        if (getCameraView(vp2, nullptr, -1) != 0) {
            if (LookupActiveCameraLevelPtr() != nullptr) {
                EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = getViewportLevel(-1);
            }
        }
    }
    return 0u;
}

DWORD __stdcall Reimpl_Simulation_ThreadLoop(void* /*unusedParam*/) {
    using namespace fa_engine;

    auto readTSC       = EngineFunc<PFN_ReadTSC>(FN_Timer_ReadTSC);
    auto calibrateCpu  = EngineFunc<PFN_VoidVoid>(FN_Timer_CalibrateCpuFreq);
    auto simQueuePump  = EngineFunc<PFN_SimQueue_Pump>(FN_SimQueue_Pump);
    auto netUpdateTick = EngineFunc<PFN_VoidVoid>(FN_Net_UpdateTick);
    auto audioUpdate   = EngineFunc<PFN_VoidInt>(FN_Audio_UpdateAmbient);
    auto camSimUpdate  = EngineFunc<PFN_VoidVoid>(FN_Camera_UpdateSimSlots);
    auto simStepTick   = EngineFunc<PFN_VoidUInt>(FN_Simulation_StepTick);

    volatile uint32_t& cpuTicksPerMs    = EngineGlobal<uint32_t>(ADDR_g_CpuTicksPerMs);
    volatile uint32_t& gameState        = EngineGlobal<uint32_t>(ADDR_g_GameState);
    volatile uint32_t& simTickHz        = EngineGlobal<uint32_t>(ADDR_g_SimTickHz);
    volatile uint32_t& simTickHzSaved   = EngineGlobal<uint32_t>(ADDR_g_SimTickHzSaved);
    volatile uint64_t& frameStartTSC    = EngineGlobal<uint64_t>(ADDR_g_FrameStartTSC);
    volatile uint64_t& simMaxAheadTSC   = EngineGlobal<uint64_t>(ADDR_g_SimMaxAheadTSC);
    volatile uint64_t& simTickStepTSC   = EngineGlobal<uint64_t>(ADDR_g_SimTickStepTSC);
    volatile uint64_t& simNextTickTSC   = EngineGlobal<uint64_t>(ADDR_g_SimNextTickTSC);
    volatile uint32_t& simResetClock    = EngineGlobal<uint32_t>(ADDR_g_SimResetClockFlag);
    volatile uint32_t& simTickCounter   = EngineGlobal<uint32_t>(ADDR_g_SimTickCounter);
    volatile int32_t&  netLatencyParam  = EngineGlobal<int32_t>(ADDR_g_NetLatencyParam);
    volatile int32_t&  netPauseSimFlag  = EngineGlobal<int32_t>(ADDR_g_NetPauseSimFlag);
    volatile int32_t&  netMaxAheadTicks = EngineGlobal<int32_t>(ADDR_g_NetMaxAheadTicks);
    volatile uint32_t& netConfirmedTick = EngineGlobal<uint32_t>(ADDR_g_NetConfirmedTick);

    HANDLE pauseEvent = EngineGlobal<HANDLE>(ADDR_g_PauseEvent);
    HANDLE exitEvent  = EngineGlobal<HANDLE>(ADDR_g_ExitEvent);
    HANDLE mainSem    = EngineGlobal<HANDLE>(ADDR_g_MainLoopSem);
    void*  simQueue   = reinterpret_cast<void*>(ADDR_g_SimTaskQueue);

    HANDLE waitStartup[2] = { pauseEvent, exitEvent };
    HANDLE waitSem[2]     = { mainSem, exitEvent };

    SimWinmmTimerGuard timerGuard(
        GetActiveSimSpeedScale() > 1.001f || g_sim_cfg.enableSpeedHotkeys || g_sim_cfg.showSpeedHud);

    CoInitialize(nullptr);

    uint64_t nextTick = readTSC();
    const uint32_t initHz = simTickHz;
    simNextTickTSC = nextTick;
    if (!IsMultiplayerGameState(gameState)) {
        simTickHzSaved = initHz;
    }
    if (cpuTicksPerMs == 0u) {
        calibrateCpu();
        nextTick = simNextTickTSC;
    }
    simNextTickTSC   = nextTick;
    simTickStepTSC   = ComputeBaseSimStepTsc(cpuTicksPerMs, initHz);
    simResetClock    = 1u;
    netMaxAheadTicks = ComputeNetMaxAheadTicks(initHz, netLatencyParam);

    bool loggedSpScale  = false;
    bool loggedMpBypass = false;

    DWORD waitRes = WaitForMultipleObjects(2, waitStartup, FALSE, INFINITE);
    if (waitRes == WAIT_OBJECT_0) {
        do {
            DWORD semRes = WaitForMultipleObjects(2, waitSem, FALSE, INFINITE);
            if (semRes != WAIT_OBJECT_0 || WaitForSingleObject(exitEvent, 0) == WAIT_OBJECT_0) {
                break;
            }

            uint64_t savedFrameStart = 0;
            uint32_t lastCurState = gameState;
            float    lastCfgScale = GetActiveSimSpeedScale();
            int catchupTicks = 0;

            while (true) {
                const uint32_t curState = gameState;
                const float cfgScale = GetActiveSimSpeedScale();
                lastCurState = curState;
                lastCfgScale = cfgScale;
                const bool isMp = IsMultiplayerGameState(curState);
                const bool customSpSpeed = (!isMp && fabsf(cfgScale - 1.0f) > 0.001f);

                uint64_t baseStep = simTickStepTSC;
                if (baseStep == 0ULL) {
                    baseStep = ComputeBaseSimStepTsc(cpuTicksPerMs, simTickHz);
                }
                const uint64_t effectiveStep = ComputeEffectiveSimStepTsc(baseStep, cfgScale, curState);

                if (!isMp) {
                    const uint64_t nowForReset = readTSC();
                    if (ShouldResetSimClockInSp(simResetClock, simNextTickTSC, nowForReset, effectiveStep, cfgScale)) {
                        simNextTickTSC = nowForReset;
                        simResetClock = 0u;
                    }
                } else if (simResetClock != 0u) {
                    simNextTickTSC = readTSC();
                    simResetClock = 0u;
                }

                simQueuePump(simQueue, nullptr, -1);

                if (isMp) {
                    netUpdateTick();
                }

                audioUpdate(0);
                camSimUpdate();

                if (!isMp ||
                    (simTickCounter < static_cast<uint32_t>(static_cast<int32_t>(netConfirmedTick) + netMaxAheadTicks) &&
                     netPauseSimFlag == 0)) {
                    simStepTick(0u);
                }

                if (isMp && !loggedMpBypass && fabsf(cfgScale - 1.0f) > 0.001f && g_sim_log != nullptr) {
                    loggedMpBypass = true;
                    g_sim_log("SimReimpl: wykryto sesje multiplayer (gameState=2) -> wymuszono SimSpeedScale=1.0 (1:1).");
                } else if (customSpSpeed && !loggedSpScale && g_sim_cfg.logVerbose && g_sim_log != nullptr) {
                    loggedSpScale = true;
                    g_sim_log("SimReimpl: aktywne skalowanie SP (gameState=%u, baseStep=%llu, effectiveStep=%llu, SimSpeedScale=%.2f)",
                              curState,
                              static_cast<unsigned long long>(baseStep),
                              static_cast<unsigned long long>(effectiveStep),
                              cfgScale);
                }

                simNextTickTSC += effectiveStep;
                simTickCounter = simTickCounter + 1u;
                ++catchupTicks;

                if (cpuTicksPerMs == 0u) {
                    calibrateCpu();
                }

                uint64_t nowTsc = readTSC();
                const int32_t sleepMs = ComputeSimSleepMs(simNextTickTSC, nowTsc, cpuTicksPerMs);
                savedFrameStart = frameStartTSC;

                if (sleepMs >= 0) {
                    break;
                }
                if (customSpSpeed && catchupTicks >= kMaxSpCatchupTicks) {
                    break;
                }

                nowTsc = readTSC();
                const uint64_t maxAhead = simMaxAheadTSC;
                if (maxAhead == 0ULL ||
                    (frameStartTSC + maxAhead < nowTsc) ||
                    WaitForSingleObject(exitEvent, 0) == WAIT_OBJECT_0 ||
                    WaitForSingleObject(pauseEvent, 0) != WAIT_OBJECT_0) {
                    break;
                }
            }

            if (WaitForSingleObject(exitEvent, 0) == WAIT_OBJECT_0) {
                break;
            }

            ReleaseSemaphore(mainSem, 1, nullptr);

            if (cpuTicksPerMs == 0u) {
                calibrateCpu();
            }

            const int32_t sleepMsAfter = ComputeSimSleepMs(simNextTickTSC, readTSC(), cpuTicksPerMs);
            if (sleepMsAfter < 1 || simResetClock != 0u) {
                if (WaitForSingleObject(pauseEvent, 0) == WAIT_OBJECT_0) {
                    Sleep(0);
                }
            } else {
                WaitForSingleObject(exitEvent, static_cast<DWORD>(sleepMsAfter));
            }

            if (ShouldWaitForNextRenderFrame(simMaxAheadTSC, savedFrameStart, frameStartTSC, lastCurState, lastCfgScale)) {
                while (savedFrameStart == frameStartTSC) {
                    Sleep(0);
                    if (WaitForSingleObject(exitEvent, 0) == WAIT_OBJECT_0) {
                        break;
                    }
                }
            }

            waitRes = WaitForMultipleObjects(2, waitStartup, FALSE, INFINITE);
        } while (waitRes == WAIT_OBJECT_0);
    }

    CoUninitialize();
    return 0;
}

bool InstallSimReimplHooks(const SimConfig& cfg, SimLogFn logFn) {
    g_sim_cfg = cfg;
    g_sim_cfg.simSpeedScale = SetActiveSimSpeedScale(cfg.simSpeedScale);
    g_sim_log = logFn;

    // 16-bajtowy prolog Simulation_ThreadLoop @ 0x0040A620 w FA.ex2:
    //   55             push ebp
    //   8B EC          mov  ebp, esp
    //   83 EC 18       sub  esp, 0x18
    //   A1 BC B7 85 00 mov  eax, [0x0085B7BC]
    //   8B 0D C0 B7 85 mov  ecx, [0x0085B7C0] (+ bajt 00)
    static const uint8_t kExpectedSimLoopProlog[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0xA1, 0xBC,
        0xB7, 0x85, 0x00, 0x8B, 0x0D, 0xC0, 0xB7, 0x85
    };

    const bool okLoop = g_hook_sim_thread_loop.Install(
        fa_engine::FN_Simulation_ThreadLoop,
        kExpectedSimLoopProlog,
        sizeof(kExpectedSimLoopProlog),
        6,
        reinterpret_cast<void*>(&Reimpl_Simulation_ThreadLoop));

    // 16-bajtowy prolog Simulation_StepTick @ 0x00477C60 w FA.ex2:
    //   55             push ebp
    //   8B EC          mov  ebp, esp
    //   A1 A0 BF 83 00 mov  eax, [0x0083BFA0]
    //   57             push edi
    //   83 F8 03 ...   cmp  eax, 3 (stealLen=8: 55 8B EC A1 A0 BF 83 00)
    static const uint8_t kExpectedSimStepProlog[16] = {
        0x55, 0x8B, 0xEC, 0xA1, 0xA0, 0xBF, 0x83, 0x00,
        0x57, 0x83, 0xF8, 0x03, 0x0F, 0x8C, 0xC9, 0x00
    };

    const bool okStep = g_hook_sim_step_tick.Install(
        fa_engine::FN_Simulation_StepTick,
        kExpectedSimStepProlog,
        sizeof(kExpectedSimStepProlog),
        8,
        reinterpret_cast<void*>(&Reimpl_Simulation_StepTick));

    bool okEco   = true;
    bool okEnd   = true;
    bool okStats = true;
    bool okLevel = true;
    if (g_sim_cfg.reimplSimSubsystems) {
        static const uint8_t kSigCampaignEco[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0xA1, 0xAC,
            0x12, 0xB2, 0x00, 0x53, 0x33, 0xDB, 0x56, 0x3B
        };
        static const uint8_t kSigDelayedEnd[16] = {
            0xA1, 0x40, 0x12, 0xB2, 0x00, 0x85, 0xC0, 0x74,
            0x6B, 0x83, 0x3D, 0x94, 0x12, 0xB2, 0x00, 0xFF
        };
        static const uint8_t kSigStatsRolling[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x56,
            0x57, 0xB8, 0xA8, 0x1E, 0x87, 0x00, 0xEB, 0x03
        };
        static const uint8_t kSigLevelStep[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0x8B, 0x45,
            0x08, 0x53, 0x8B, 0xD9, 0x56, 0x57, 0x50, 0x8B
        };

        okEco = g_hook_campaign_step_eco.Install(
            fa_engine::FN_Campaign_StepEcoScripts,
            kSigCampaignEco, sizeof(kSigCampaignEco), 6,
            reinterpret_cast<void*>(&Reimpl_Campaign_StepEcoScripts));
        okEnd = g_hook_mission_delayed_end.Install(
            fa_engine::FN_Mission_CheckDelayedEnd,
            kSigDelayedEnd, sizeof(kSigDelayedEnd), 5,
            reinterpret_cast<void*>(&Reimpl_Mission_CheckDelayedEnd));
        okStats = g_hook_stats_rolling_history.Install(
            fa_engine::FN_Stats_UpdateRollingHistory,
            kSigStatsRolling, sizeof(kSigStatsRolling), 6,
            reinterpret_cast<void*>(&Reimpl_Stats_UpdateRollingHistory));
        okLevel = g_hook_level_step_tick.Install(
            fa_engine::FN_Level_StepTick,
            kSigLevelStep, sizeof(kSigLevelStep), 6,
            reinterpret_cast<void*>(&Reimpl_Level_StepTick));
    }

    if (logFn != nullptr) {
        logFn("SimReimpl: Simulation_ThreadLoop(0x0040A620)=%s, Simulation_StepTick(0x00477C60)=%s, "
              "Subsystems(Eco=%s, End=%s, Stats=%s, Level=%s) "
              "(SimSpeedScale=%.2f, EnableSpeedHotkeys=%d, ShowSpeedHud=%d, ReimplSimSubsystems=%d)",
              okLoop ? "OK" : "FAIL",
              okStep ? "OK" : "FAIL",
              g_sim_cfg.reimplSimSubsystems ? (okEco ? "OK" : "FAIL") : "off",
              g_sim_cfg.reimplSimSubsystems ? (okEnd ? "OK" : "FAIL") : "off",
              g_sim_cfg.reimplSimSubsystems ? (okStats ? "OK" : "FAIL") : "off",
              g_sim_cfg.reimplSimSubsystems ? (okLevel ? "OK" : "FAIL") : "off",
              g_sim_cfg.simSpeedScale,
              g_sim_cfg.enableSpeedHotkeys ? 1 : 0,
              g_sim_cfg.showSpeedHud ? 1 : 0,
              g_sim_cfg.reimplSimSubsystems ? 1 : 0);
    }
    return okLoop && okStep && okEco && okEnd && okStats && okLevel;
}

void UninstallSimReimplHooks() {
    g_hook_level_step_tick.Uninstall();
    g_hook_stats_rolling_history.Uninstall();
    g_hook_mission_delayed_end.Uninstall();
    g_hook_campaign_step_eco.Uninstall();
    g_hook_sim_step_tick.Uninstall();
    g_hook_sim_thread_loop.Uninstall();
}

} // namespace fa_reimpl
