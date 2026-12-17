#pragma once
/**
 * sim_reimpl.h — Reimplementacja 1:1 w C++ watku symulacji FA.ex2
 * (Simulation_ThreadLoop @ 0x0040A620, __stdcall), glownego dispatchera ticka
 * (Simulation_StepTick @ 0x00477C60, __cdecl) oraz opcjonalnego skalowania
 * tempa symulacji [Gameplay] SimSpeedScale i zmiany predkosci w locie
 * ([Gameplay] EnableSpeedHotkeys) w trybie singleplayer.
 */

#include <stdint.h>
#include <windows.h>

namespace fa_reimpl {

constexpr float kMinSimSpeedScale = 0.25f;
constexpr float kMaxSimSpeedScale = 4.00f;

struct SimConfig {
    float simSpeedScale       = 1.0f;  // 1.0 = zachowanie 1:1; automatycznie pomijane w multiplayerze (g_GameState == 2)
    bool  enableSpeedHotkeys  = false; // true = LAlt+[/]/\ zmieniaja SimSpeedScale w locie (tylko SP)
    bool  showSpeedHud        = false; // true = minimalistyczny widget HUD wyboru predkosci (tylko SP)
    bool  reimplSimSubsystems = false; // true = aktywuje porty 1:1 podsystemow kampanii/statystyk/poziomu
    bool  logVerbose          = false;
};

using SimLogFn = void (*)(const char* fmt, ...);

enum class SpeedHotkeyAction : int {
    PassThrough = 0,
    Increase    = 1,
    Decrease    = 2,
    Reset       = 3
};

struct SpeedHotkeyGuardInput {
    bool           enableSpeedHotkeys;
    int            msg;
    uint32_t       dikCode;
    uint32_t       modFlags;
    bool           keyAlreadyLatched;
    const uint8_t* kbdState;
    int32_t        gameState;
    uint32_t       modalOverlayFlags;
    const void*    focusedWidget;
};

/**
 * Zwraca true wylacznie dla aktywnej sesji multiplayer (g_GameState == 2).
 * Wartosci FA.ex2: 0=SP kampania, 1=SP potyczka, 2=multiplayer, 3=edytor, 4=menu, 5=init.
 */
bool IsMultiplayerGameState(uint32_t gameState);

/**
 * Ogranicza wspolczynnik SimSpeedScale do bezpiecznego zakresu [0.25, 4.0].
 * Wartosci niefinitywne lub <= 0.0 zwracaja 1.0f.
 */
float ClampSimSpeedScale(float scale);

/**
 * Bezpieczny atomowy odczyt i zapis aktualnego SimSpeedScale (uzywany w locie przez skroty).
 */
float GetActiveSimSpeedScale();
float SetActiveSimSpeedScale(float scale);
void NotifySimSpeedScaleChanged();

/**
 * Przesuwa SimSpeedScale wzdluz predefiniowanych krokow:
 *   {0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f}.
 * delta > 0 -> nastepny wyzszy, delta < 0 -> nastepny nizszy, delta == 0 -> 1.0f.
 */
float StepSimSpeedScalePreset(float currentScale, int delta);

/**
 * Ocenia, czy wcisniecie klawisza powinno zmienic aktywne SimSpeedScale w locie.
 * Uzywa bezkolizyjnych kombinacji z Lewym Altem (DIK_LALT = 0x38):
 *   LAlt + [ (0x1A) lub Num+ (0x4E) -> Increase (szybciej)
 *   LAlt + ] (0x1B) lub Num- (0x4A) -> Decrease (wolniej)
 *   LAlt + \ (0x2B) lub Num* (0x37) -> Reset (1.0x)
 * Blokuje w MP (gameState == 2), w menu/edytorze (>= 3), przy otwartym czacie, modalach i auto-repeat (keyAlreadyLatched).
 */
SpeedHotkeyAction EvaluateSpeedHotkeyAction(const SpeedHotkeyGuardInput& in);

/**
 * Stosuje akcje zmiany predkosci, resetuje zegar g_SimNextTickTSC (jesli hook aktywny)
 * i zapisuje krotki wpis do fa_proxy.log.
 */
bool ApplySpeedHotkeyAction(SpeedHotkeyAction action, uint32_t dikCode = 0u);

/**
 * Oblicza flagi podsystemow dla biezacego ticka w Simulation_StepTick (0x00477C60):
 *   bit 1 (0x02): co 21 tickow lub wymuszenie minimapy
 *   bit 2 (0x04): gdy minimapRebuildFlag != 0
 *   bit 0 (0x01): co 19 tickow lub gdy minimapRebuildFlag != 0
 */
uint32_t ComputeSimStepFlags(uint32_t worldTickCount, uint32_t initialFlags, uint32_t minimapRebuildFlag);

/**
 * Sprawdza warunek uruchomienia autozapisu w Simulation_StepTick (0x00477C60):
 *   autosaveEnabled != 0 && autosaveMinutes != 0 && simTickHz != 0 &&
 *   (worldTickCount % (simTickHz * autosaveMinutes * 60) == 0).
 */
bool ShouldTriggerAutosave(
    uint32_t worldTickCount,
    int32_t  autosaveEnabled,
    int32_t  autosaveMinutes,
    uint32_t simTickHz);

/**
 * Oblicza bazowy krok RDTSC jednego ticka symulacji w arytmetyce 64-bitowej:
 * (uint64_t)(cpuTicksPerMs * 1000ULL) / simHz (zabezpieczone przed dzieleniem przez zero).
 */
uint64_t ComputeBaseSimStepTsc(uint32_t cpuTicksPerMs, uint32_t simHz);

/**
 * Oblicza g_NetMaxAheadTicks = (int32_t)((double)simHz * 0.05f * (double)netLatencyParam),
 * zgodnie z 0x0040A620 (__ftol na 0x00808700 = 0.05f).
 */
int32_t ComputeNetMaxAheadTicks(uint32_t simHz, int32_t netLatencyParam);

/**
 * Oblicza efektywny krok RDTSC jednego ticka symulacji.
 * Gdy trwa gra sieciowa (IsMultiplayerGameState(gameState) -> gameState == 2),
 * zawsze zwraca bazowy krok 1:1 niezaleznie od simSpeedScale.
 */
uint64_t ComputeEffectiveSimStepTsc(
    uint64_t baseStepTsc,
    float    simSpeedScale,
    uint32_t gameState);

/**
 * Decyduje, czy w trybie singleplayer zresetowac g_SimNextTickTSC do aktualnego RDTSC:
 *  - dla SimSpeedScale == 1.0 zwraca zawsze true (zachowanie 1:1 oryginalu),
 *  - dla niestandardowego tempa SP zwraca true tylko po fladze resetu lub duzym dryfie (> 4x effectiveStepTsc).
 */
bool ShouldResetSimClockInSp(
    uint32_t simResetClockFlag,
    uint64_t simNextTickTsc,
    uint64_t nowTsc,
    uint64_t effectiveStepTsc,
    float    simSpeedScale);

/**
 * Decyduje, czy po snie w Simulation_ThreadLoop czekac na kolejna klatke renderera (MainLoop),
 * gdy g_SimMaxAheadTSC == 0. Przy SimSpeedScale > 1.0 w singleplayerze zwraca false, aby
 * nie ograniczac tickow symulacji do 1 ticka na klatke obrazu.
 */
bool ShouldWaitForNextRenderFrame(
    uint64_t simMaxAheadTsc,
    uint64_t savedFrameStart,
    uint64_t currentFrameStart,
    uint32_t gameState,
    float    simSpeedScale);

/**
 * Oblicza liczbe milisekund snu / wyprzedzenia z roznicy TSC:
 * (int32_t)((int64_t)(nextTickTsc - nowTsc) / (int64_t)cpuTicksPerMs).
 */
int32_t ComputeSimSleepMs(uint64_t nextTickTsc, uint64_t nowTsc, uint32_t cpuTicksPerMs);

// Etap 14: Czyste helpery testowalne offline dla podsystemow kampanii, statystyk i Level_StepTick
struct LevelAreaTimerEntry {
    uint32_t field0;
    uint32_t field4;
    uint32_t field8;
    uint32_t fieldC;
    int32_t  ticksRemaining;
    uint32_t field14;
};
static_assert(sizeof(LevelAreaTimerEntry) == 0x18, "Nieprawidlowy rozmiar LevelAreaTimerEntry");

struct SpatialGridRange {
    int32_t minCellX;
    int32_t maxCellX;
    int32_t minCellY;
    int32_t maxCellY;
};

/**
 * Wyznacza maske 8 timerow skryptu .eco kampanii (0..7) aktywnych w biezacym ticku swiata
 * (Campaign_StepEcoScripts @ 0x0059A7F0).
 */
uint32_t EvalCampaignEcoTimerMask(uint32_t worldTick, const uint32_t divisors[8]);

/**
 * Wylicza nowa pojemnosc tablicy historii statystyk przy powiekszaniu (Stats_UpdateRollingHistory @ 0x004D45B0).
 */
int32_t ComputeStatsHistoryNextCapacity(int32_t newSize, int32_t curCap, int32_t growBy);

/**
 * Aktualizuje liczniki tablicy strefowej poziomu (0x00585FA0, krok 0x18):
 *   - wpisy z ticksRemaining < 0 sa stale (nietkniete),
 *   - wpisy >= 0 sa dekrementowane; gdy wynik <= 0, wpis jest usuwany przez przesuniecie ogona.
 * Zwraca nowa liczbe aktywnych wpisow.
 */
int32_t StepLevelAreaTimers(LevelAreaTimerEntry* entries, int32_t count);

/**
 * Wylicza zakres komorek siatki 4x4 (0x00B1BF10) dla granic poziomu [minX, minY, maxX, maxY).
 */
SpatialGridRange ComputeLevelSpatialGridBounds(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY);

// Reimplementacja 1:1 funkcji 0x0040A620 (__stdcall, przekazywana do _beginthreadex)
DWORD __stdcall Reimpl_Simulation_ThreadLoop(void* unusedParam);

// Reimplementacja 1:1 funkcji 0x00477C60 (__cdecl)
uint32_t __cdecl Reimpl_Simulation_StepTick(uint32_t param_1);

// Reimplementacje 1:1 podsystemow Etapu 14:
uint32_t __cdecl Reimpl_Campaign_StepEcoScripts(void);
void __cdecl Reimpl_Mission_CheckDelayedEnd(void);
void __cdecl Reimpl_Stats_UpdateRollingHistory(void);
uint32_t __fastcall Reimpl_Level_StepTick(void* thisPtr, void* edx, uint32_t flags);

void SetSimLogConfigForTest(bool logVerbose, SimLogFn logFn);

bool InstallSimReimplHooks(const SimConfig& cfg, SimLogFn logFn);
void UninstallSimReimplHooks();

} // namespace fa_reimpl
