#pragma once
/**
 * entity_reimpl.h — Reimplementacja 1:1 rdzenia hierarchii encji swiata (FA.ex2):
 *   - CGameObject_StepTick        (0x00482D40)
 *   - CWorldEntity_PeriodicTick   (0x0042DC30, referencyjny 3 B stub — niehookowany)
 *   - CCombatUnitBase_StepTick    (0x0042D8F0)
 *   - CCombatUnitBase_PeriodicTick(0x0042EFE0)
 *   - CMobileUnit_StepTick        (0x0054A0F0)
 *   - CProjectile_StepTick        (0x004B56D0)
 *   - CProjectile_StepBeamDoT     (0x004B5B10)
 *   - CLandMine_StepTick          (0x004B1B70)
 *   - CLandMine_PeriodicTick      (0x004B2050)
 */

#include <stdint.h>

namespace fa_reimpl {

struct EntityReimplConfig {
    bool reimplEntitySubsystems = false;
    bool logVerbose             = false;
};

typedef void (*EntityLogFn)(const char* fmt, ...);

// Czyste funkcje pomocnicze (testowalne offline w test_proxy.exe)
uint16_t AdvanceAnimFrameWrap(uint16_t curFrame, uint16_t maxFrames);

uint16_t ComputeCombatUnitRegenHp(
    uint16_t curHp,
    uint16_t maxHp,
    int16_t  baseRegen,
    uint16_t statusFlags37,
    uint8_t  crewByteDf);

uint16_t ComputeUnitFowMask(
    bool     alwaysVisible,
    uint16_t ownerOwnMask,
    uint16_t ownerAlliedMask,
    uint16_t tempRevealMask,
    bool     tempRevealActive,
    int8_t   extraPlayerA,
    int8_t   extraPlayerB);

int32_t ComputeDirectionalArmorDamage(
    int32_t rawDamage,
    int32_t penetration,
    int32_t armorThreshold,
    int32_t armorReductionPct);

uint16_t ComputeKillExperienceGain(uint32_t hitResult);

// Reimplementacje 1:1 funkcji FA.ex2
uint32_t __fastcall Reimpl_CGameObject_StepTick(void* thisPtr, void* edx, uint32_t flags);
void     __fastcall Reimpl_CWorldEntity_PeriodicTick(void* thisPtr, void* edx, uint32_t force);
uint32_t __fastcall Reimpl_CCombatUnitBase_StepTick(void* thisPtr, void* edx, uint32_t flags);
void     __fastcall Reimpl_CCombatUnitBase_PeriodicTick(void* thisPtr, void* edx, uint32_t force);
uint32_t __fastcall Reimpl_CMobileUnit_StepTick(void* thisPtr, void* edx, uint32_t flags);
uint32_t __fastcall Reimpl_CProjectile_StepTick(void* thisPtr, void* edx, uint32_t flags);
void     __fastcall Reimpl_CProjectile_StepBeamDoT(void* thisPtr, void* edx);
uint32_t __fastcall Reimpl_CLandMine_StepTick(void* thisPtr, void* edx, uint32_t flags);
void     __fastcall Reimpl_CLandMine_PeriodicTick(void* thisPtr, void* edx, uint32_t force);

// Instalacja / deinstalacja hookow pod ReimplEntitySubsystems=1
bool InstallEntityReimplHooks(const EntityReimplConfig& cfg, EntityLogFn logFn);
void UninstallEntityReimplHooks();

} // namespace fa_reimpl
