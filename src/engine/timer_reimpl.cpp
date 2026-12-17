#include "timer_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"

#if defined(_WIN32) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace fa_reimpl {
namespace {

constexpr int kMinTargetFps = 1;
constexpr int kMaxTargetFps = 1000;
constexpr double kStatsLogIntervalSec = 5.0;

TimerReimplConfig   g_timer_cfg{};
TimerLogFn          g_timer_log = nullptr;
fa_hook::InlineHook g_hook_mainloop;
FramePacer          g_frame_pacer;
FrameStatsAccumulator g_frame_stats;

int ClampTargetFps(int fps) {
    if (fps <= 0) {
        return 0;
    }
    if (fps < kMinTargetFps) {
        return kMinTargetFps;
    }
    if (fps > kMaxTargetFps) {
        return kMaxTargetFps;
    }
    return fps;
}

int64_t QueryQpcNow() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

int64_t QueryQpcFreq() {
    LARGE_INTEGER li{};
    QueryPerformanceFrequency(&li);
    return (li.QuadPart > 0) ? li.QuadPart : 10000000LL;
}

} // namespace

void FrameStatsAccumulator::Reset(int64_t freq, int64_t nowQpc) {
    qpc_freq     = (freq > 0) ? freq : 10000000LL;
    window_start = nowQpc;
    last_frame   = nowQpc;
    frame_count  = 0;
    min_ms       = 0.0;
    max_ms       = 0.0;
    initialized  = true;
}

bool FrameStatsAccumulator::OnFrame(int64_t nowQpc,
                                    double* outAvgFps,
                                    double* outAvgMs,
                                    double* outMinMs,
                                    double* outMaxMs,
                                    uint64_t* outFrames) {
    if (!initialized) {
        Reset(QueryQpcFreq(), nowQpc);
        return false;
    }

    const double invFreqMs = 1000.0 / static_cast<double>(qpc_freq);
    const double dtMs = static_cast<double>(nowQpc - last_frame) * invFreqMs;
    last_frame = nowQpc;

    if (frame_count == 0) {
        min_ms = dtMs;
        max_ms = dtMs;
    } else {
        if (dtMs < min_ms) {
            min_ms = dtMs;
        }
        if (dtMs > max_ms) {
            max_ms = dtMs;
        }
    }
    frame_count++;

    const double elapsedSec = static_cast<double>(nowQpc - window_start) / static_cast<double>(qpc_freq);
    if (elapsedSec < kStatsLogIntervalSec || frame_count == 0) {
        return false;
    }

    const double avgFps = static_cast<double>(frame_count) / elapsedSec;
    const double avgMs  = (elapsedSec * 1000.0) / static_cast<double>(frame_count);
    if (outAvgFps) *outAvgFps = avgFps;
    if (outAvgMs)  *outAvgMs  = avgMs;
    if (outMinMs)  *outMinMs  = min_ms;
    if (outMaxMs)  *outMaxMs  = max_ms;
    if (outFrames) *outFrames = frame_count;

    // Rozpocznij nowe okno pomiarowe zachowujac last_frame
    window_start = nowQpc;
    frame_count  = 0;
    min_ms       = 0.0;
    max_ms       = 0.0;
    return true;
}

void FramePacer::Init(int fps, int64_t freq, int64_t nowQpc) {
    target_fps     = ClampTargetFps(fps);
    qpc_freq       = (freq > 0) ? freq : QueryQpcFreq();
    interval_ticks = (target_fps > 0) ? (qpc_freq / static_cast<int64_t>(target_fps)) : 0;
    if (interval_ticks < 1 && target_fps > 0) {
        interval_ticks = 1;
    }
    const int64_t base = (nowQpc > 0) ? nowQpc : QueryQpcNow();
    next_deadline  = base + interval_ticks;
    initialized    = true;
}

int64_t FramePacer::ComputeSleepTicksAndAdvance(int64_t nowQpc) {
    if (!initialized || target_fps <= 0 || interval_ticks <= 0) {
        return 0;
    }
    int64_t remaining = next_deadline - nowQpc;
    if (remaining <= 0) {
        // Jesli opoznienie przekroczylo 2 okresy (np. po Alt-Tab), zresetuj baze zamiast nadrabiac klatki
        if (remaining < -interval_ticks * 2) {
            next_deadline = nowQpc + interval_ticks;
        } else {
            next_deadline += interval_ticks;
        }
        return 0;
    }
    next_deadline += interval_ticks;
    return remaining;
}

void FramePacer::WaitForNextFrame() {
    if (!initialized) {
        Init(g_timer_cfg.target_fps);
    }
    if (target_fps <= 0 || interval_ticks <= 0) {
        return;
    }

    int64_t targetTick = next_deadline;
    int64_t now = QueryQpcNow();
    if (now < targetTick) {
        const int64_t remaining = targetTick - now;
        const int64_t sleepMs = (remaining * 1000LL) / qpc_freq;
        if (sleepMs >= 2) {
            Sleep(static_cast<DWORD>(sleepMs - 1));
        }
        while (QueryQpcNow() < targetTick) {
            YieldProcessor();
        }
        now = QueryQpcNow();
    }

    // Wyznacz deadline kolejnej klatki bez dryfu i bez kumulacji po dlugiej pauzie
    if (now - targetTick > interval_ticks * 2) {
        next_deadline = now + interval_ticks;
    } else {
        next_deadline = targetTick + interval_ticks;
    }
}

namespace {

/**
 * Ustawia rozdzielczosc timera systemowego na 1 ms na czas trwania MainLoop
 * (poza loader-lockiem DllMain), aby Sleep(ms - 1) w FramePacer dzialal precyzyjnie
 * rowniez dla 120/144 FPS.
 */
struct WinmmTimerPeriodGuard {
    typedef UINT (WINAPI *PFN_TimePeriod)(UINT uPeriod);
    HMODULE        hWinmm   = nullptr;
    PFN_TimePeriod fnBegin  = nullptr;
    PFN_TimePeriod fnEnd    = nullptr;
    bool           active   = false;

    explicit WinmmTimerPeriodGuard(bool enable) {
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

    ~WinmmTimerPeriodGuard() {
        if (active && fnEnd) {
            fnEnd(1);
        }
        if (hWinmm) {
            FreeLibrary(hWinmm);
        }
    }
};

} // namespace

void __cdecl Reimpl_MainLoop() {
    using namespace fa_engine;
    WinmmTimerPeriodGuard timerPeriodGuard(g_timer_cfg.target_fps > 0);

    typedef uint64_t (__cdecl *PFN_TimerReadTSC)();
    typedef int      (__cdecl *PFN_TimerCalibrate)();
    typedef void     (__cdecl *PFN_NetExitSession)();
    typedef void     (__cdecl *PFN_NetUpdateTick)();
    typedef void     (__cdecl *PFN_GameUpdateInput)(int);
    typedef void     (__cdecl *PFN_CameraUpdateTick)();
    typedef void     (__cdecl *PFN_FrameRender)(int);
    typedef void     (__cdecl *PFN_AudioUpdate)(int);

    auto fnReadTsc       = EngineFunc<PFN_TimerReadTSC>(FN_Timer_ReadTSC);
    auto fnCalibrate     = EngineFunc<PFN_TimerCalibrate>(FN_Timer_CalibrateCpuFreq);
    auto fnNetExit       = EngineFunc<PFN_NetExitSession>(FN_Net_ExitSession);
    auto fnNetUpdate     = EngineFunc<PFN_NetUpdateTick>(FN_Net_UpdateTick);
    auto fnInputUpdate   = EngineFunc<PFN_GameUpdateInput>(FN_Game_UpdateInputEdge);
    auto fnCameraUpdate  = EngineFunc<PFN_CameraUpdateTick>(FN_Camera_UpdateTick);
    auto fnFrameRender   = EngineFunc<PFN_FrameRender>(FN_Frame_Render);
    auto fnAudioUpdate   = EngineFunc<PFN_AudioUpdate>(FN_Audio_UpdateAmbient);

    uint64_t last20HzTsc = 0;
    MSG msg{};
    msg.message = WM_PAINT; // 0x0F w oryginale przed pierwsza iteracja

    auto handleQuitExit = [&]() {
        if (EngineGlobal<uint32_t>(ADDR_g_GameState) == 2) {
            fnNetExit();
        }
        HANDLE exitEvent = EngineGlobal<HANDLE>(ADDR_g_ExitEvent);
        if (WaitForSingleObject(exitEvent, 0) != WAIT_OBJECT_0) {
            SetEvent(exitEvent);
            DWORD simTid = EngineGlobal<DWORD>(ADDR_g_SimThreadId);
            HANDLE simHandle = EngineGlobal<HANDLE>(ADDR_g_SimThreadHandle);
            if (simTid != GetCurrentThreadId() && simHandle != nullptr) {
                WaitForSingleObject(simHandle, INFINITE);
            }
        }
    };

    for (;;) {
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                handleQuitExit();
                return;
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (msg.message == WM_QUIT) {
            handleQuitExit();
            return;
        }

        HANDLE mainSem = EngineGlobal<HANDLE>(ADDR_g_MainLoopSem);
        WaitForSingleObject(mainSem, INFINITE);

        EngineGlobal<uint64_t>(ADDR_g_FrameStartTSC) = fnReadTsc();
        if (EngineGlobal<uint32_t>(ADDR_g_GameState) != 2) {
            fnNetUpdate();
        }

        fnInputUpdate(0);
        fnCameraUpdate();

        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                // Oryginalny kod wychodzi przez wspolna etykiete LAB_0040a5cf
                handleQuitExit();
                return;
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (msg.message == WM_QUIT) {
            handleQuitExit();
            return;
        }

        fnFrameRender(0);

        if (EngineGlobal<int32_t>(ADDR_g_CpuTicksPerMs) == 0) {
            fnCalibrate();
        }
        int32_t ticksPerMs = EngineGlobal<int32_t>(ADDR_g_CpuTicksPerMs);
        uint64_t nowTsc = fnReadTsc();
        if (last20HzTsc + static_cast<uint64_t>(static_cast<uint32_t>(ticksPerMs * 50)) < nowTsc) {
            EngineGlobal<uint32_t>(ADDR_g_Anim20HzCounter) += 1;
            last20HzTsc = fnReadTsc();
        }

        HANDLE exitEvent  = EngineGlobal<HANDLE>(ADDR_g_ExitEvent);
        HANDLE pauseEvent = EngineGlobal<HANDLE>(ADDR_g_PauseEvent);
        if (WaitForSingleObject(exitEvent, 0) == WAIT_OBJECT_0 ||
            WaitForSingleObject(pauseEvent, 0) != WAIT_OBJECT_0) {
            fnAudioUpdate(0);
        }

        const uint64_t prevSimNextTick = EngineGlobal<uint64_t>(ADDR_g_SimNextTickTSC);
        ReleaseSemaphore(mainSem, 1, nullptr);

        if (g_timer_cfg.target_fps > 0) {
            g_frame_pacer.WaitForNextFrame();
        } else {
            if (EngineGlobal<int32_t>(ADDR_g_CpuTicksPerMs) == 0) {
                fnCalibrate();
            }
            ticksPerMs = EngineGlobal<int32_t>(ADDR_g_CpuTicksPerMs);
            const int32_t nowLo   = static_cast<int32_t>(fnReadTsc());
            const int32_t budget  = EngineGlobal<int32_t>(ADDR_g_FrameBudgetTicks);
            const int32_t startLo = static_cast<int32_t>(EngineGlobal<uint64_t>(ADDR_g_FrameStartTSC));
            int32_t sleepMs = ((budget - nowLo) + startLo) / ticksPerMs;
            if (sleepMs < 1) {
                sleepMs = 0;
            }
            Sleep(static_cast<DWORD>(sleepMs));

            if (EngineGlobal<uint64_t>(ADDR_g_SimMaxAheadTSC) == 0 &&
                prevSimNextTick == EngineGlobal<uint64_t>(ADDR_g_SimNextTickTSC)) {
                while (WaitForSingleObject(pauseEvent, 0) == WAIT_OBJECT_0) {
                    Sleep(0);
                    if (prevSimNextTick != EngineGlobal<uint64_t>(ADDR_g_SimNextTickTSC)) {
                        break;
                    }
                }
            }
        }

        if (g_timer_cfg.log_frame_stats && g_timer_log) {
            double avgFps = 0.0;
            double avgMs  = 0.0;
            double minMs  = 0.0;
            double maxMs  = 0.0;
            uint64_t frames = 0;
            if (g_frame_stats.OnFrame(QueryQpcNow(), &avgFps, &avgMs, &minMs, &maxMs, &frames)) {
                g_timer_log("[FrameStats] avg_fps=%.2f avg_ms=%.2f min_ms=%.2f max_ms=%.2f frames=%llu",
                            avgFps, avgMs, minMs, maxMs, static_cast<unsigned long long>(frames));
            }
        }
    }
}

bool InstallTimerReimplHooks(const TimerReimplConfig& cfg, TimerLogFn log) {
    g_timer_cfg = cfg;
    g_timer_cfg.target_fps = ClampTargetFps(cfg.target_fps);
    g_timer_log = log;

    const int64_t freq = QueryQpcFreq();
    const int64_t now  = QueryQpcNow();
    g_frame_pacer.Init(g_timer_cfg.target_fps, freq, now);
    g_frame_stats.Reset(freq, now);

    // Prolog MainLoop (0x0040A380):
    // 55 8b ec 83 ec 24 53 33 c0 56 57 89 45 f8 89 45
    static const uint8_t kSigMainLoop[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0x53, 0x33,
        0xC0, 0x56, 0x57, 0x89, 0x45, 0xF8, 0x89, 0x45
    };

    const bool ok = g_hook_mainloop.Install(
        fa_engine::FN_MainLoop,
        kSigMainLoop,
        sizeof(kSigMainLoop),
        6,
        reinterpret_cast<void*>(&Reimpl_MainLoop));

    if (ok && log) {
        log("TimerReimpl: MainLoop hook installed (TargetFPS=%d, LogFrameStats=%d, QPC_Freq=%lld)",
            g_timer_cfg.target_fps,
            g_timer_cfg.log_frame_stats ? 1 : 0,
            static_cast<long long>(freq));
    } else if (!ok && log) {
        log("TimerReimpl: failed to install MainLoop hook");
    }
    return ok;
}

void UninstallTimerReimplHooks() {
    g_hook_mainloop.Uninstall();
}

} // namespace fa_reimpl
