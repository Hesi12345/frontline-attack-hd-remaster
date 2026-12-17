#pragma once
/**
 * timer_reimpl.h — Reimplementacja 1:1 w C++ petli glownej MainLoop (0x0040A380),
 * precyzyjnego limitera FPS na QueryPerformanceCounter oraz statystyk klatek.
 */

#include <stdint.h>

namespace fa_reimpl {

struct TimerReimplConfig {
    int  target_fps      = 0;     // 0 = oryginalny RDTSC + Sleep (1:1 z FA.ex2), >0 = QPC FramePacer
    bool log_frame_stats = false; // true = loguj sredni FPS i czas klatki co ~5 sekund
};

typedef void (*TimerLogFn)(const char* fmt, ...);

/**
 * Lekki licznik statystyk czasu klatek oparty o zegar QPC.
 * Wydzielony jako czysta klasa pomocnicza ulatwiajaca testy jednostkowe offline.
 */
struct FrameStatsAccumulator {
    int64_t  qpc_freq       = 0;
    int64_t  window_start   = 0;
    int64_t  last_frame     = 0;
    uint64_t frame_count    = 0;
    double   min_ms         = 0.0;
    double   max_ms         = 0.0;
    bool     initialized    = false;

    void Reset(int64_t freq, int64_t nowQpc);
    // Zwraca true, gdy minelo >= 5.0 s od poczatku okna i wypelnia out* statystykami.
    bool OnFrame(int64_t nowQpc,
                 double* outAvgFps,
                 double* outAvgMs,
                 double* outMinMs,
                 double* outMaxMs,
                 uint64_t* outFrames);
};

/**
 * Precyzyjny frame-pacer hybrydowy (Sleep(ms - 1) + krotki spin-wait na QPC).
 */
struct FramePacer {
    int64_t qpc_freq        = 0;
    int64_t interval_ticks  = 0;
    int64_t next_deadline   = 0;
    int     target_fps      = 0;
    bool    initialized     = false;

    void Init(int fps, int64_t freq = 0, int64_t nowQpc = 0);
    // Wersja testowalna bez blokowania (wylicza czy/ile czekac i aktualizuje deadline).
    int64_t ComputeSleepTicksAndAdvance(int64_t nowQpc);
    void WaitForNextFrame();
};

// Reimplementacja 1:1 petli glownej FA.ex2 (0x0040A380)
void __cdecl Reimpl_MainLoop();

bool InstallTimerReimplHooks(const TimerReimplConfig& cfg, TimerLogFn log);
void UninstallTimerReimplHooks();

} // namespace fa_reimpl
