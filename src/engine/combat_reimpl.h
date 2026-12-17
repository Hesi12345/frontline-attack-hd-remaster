#pragma once
/**
 * combat_reimpl.h — Reimplementacja 1:1 podsystemow walki, pancerza, obrazen,
 * doswiadczenia, podstawowej balistyki pociskow i celowania wiez (FA.ex2):
 *   - Armor_ComputeHitSide                  (0x0055E730)
 *   - Armor_ApplyDirectHit                  (0x0055E630)
 *   - Armor_ApplyProjectileHit              (0x0055E500)
 *   - CCombatUnitBase_TakeDamage            (0x0042CBE0)
 *   - CCombatUnitBase_TakeSplashDamage      (0x0042C880)
 *   - CCombatUnitBase_AwardDamageXpAndStats (0x0042F930)
 *   - CSoldier_AddExperience                (0x004862A0)
 *   - CProjectile_SelectFlightHandler       (0x004B2880)
 *   - CProjectile_StepVerticalDrop          (0x004B9FC0)
 *   - CProjectile_StepLinearFixedVel        (0x004BA1B0)
 *   - CProjectile_StepSplashWave            (0x004B56E0)
 *   - CWeaponTurret_EvaluateTargetAndAmmo   (0x0045F800)
 *   - CWeaponTurret_StepIdleOrTrack         (0x0045FB40)
 *   - CWeaponTurret_StepReloadCooldown      (0x0045FE60)
 *   - CWeaponTurret_AimElevationAndAzimuth  (0x0045C880)
 */

#include <stddef.h>
#include <stdint.h>

namespace fa_reimpl {

struct CombatReimplConfig {
    bool reimplCombatSubsystems = false;
    bool logVerbose             = false;
};

struct CombatReimplStatus {
    bool hitSide      = false;
    bool directHit    = false;
    bool projHit      = false;
    bool takeDmg      = false;
    bool splashDmg    = false;
    bool awardXp      = false;
    bool addXp        = false;
    bool selFlight    = false;
    bool vertDrop     = false;
    bool linVel       = false;
    bool splashWave   = false;
    bool evalTgt      = false;
    bool idleScan     = false;
    bool prioScan     = false;
    bool aimElAz      = false;
};

typedef void (*CombatLogFn)(const char* fmt, ...);

// Czyste funkcje pomocnicze (testowalne offline w test_proxy.exe)
int32_t ComputeHitSideFromLocal(
    int32_t      rotX,
    int32_t      rotY,
    int32_t      hitZ,
    int32_t      thisZ,
    uint8_t      relYaw,
    int8_t       pitch,
    uint16_t     halfWPos,
    uint16_t     halfWNeg,
    uint16_t     halfLN,
    uint16_t     halfLS,
    uint16_t     height,
    const float* tanTable256);

int32_t ApplyDirectionalArmorReduction(
    int32_t rawDamage,
    int32_t penetration,
    int32_t armorThreshold,
    int32_t armorReductionPct);

uint8_t ComputeRankFromExperience(
    uint16_t       expValue,
    uint8_t        currentRank,
    const int32_t* thresholdsStrided4,
    uint32_t*      outPromoted);

int32_t ComputeSplashScaledDamage(
    int32_t baseDamage,
    int32_t distSubtile,
    int32_t maxRadiusSubtile);

uint8_t ComputeTurretTargetPriority(
    uint32_t targetTypeMask,
    uint8_t  prioInfantry,
    uint8_t  prioVehicle,
    uint8_t  prioBuilding);

int8_t ComputeElevationAngleByte(
    int32_t        horizDist,
    int32_t        deltaZ,
    const int32_t* atanTable256);

int32_t ComputeAzimuthAngleByte(
    int32_t        dx,
    int32_t        dy,
    const int32_t* atanTable256);

// Reimplementacje 1:1 funkcji FA.ex2
int32_t  __fastcall Reimpl_Armor_ComputeHitSide(void* thisPtr, void* edx, void* proj, const uint16_t* hitPos, const int8_t* hitDir);
uint32_t __fastcall Reimpl_Armor_ApplyDirectHit(void* thisPtr, void* edx, const uint16_t* hitPos, const int8_t* hitDir, uint32_t p3, int32_t dmg, uint32_t p5, int32_t pen, int32_t ignoreArmor, int32_t hitSide);
uint32_t __fastcall Reimpl_Armor_ApplyProjectileHit(void* thisPtr, void* edx, void* proj, const uint16_t* hitPos, const int8_t* hitDir, uint32_t p4, int32_t dmg, uint32_t p6, int32_t pen, uint32_t p8, int32_t hitSide);
uint32_t __fastcall Reimpl_CCombatUnitBase_TakeDamage(void* thisPtr, void* edx, const uint16_t* hitPos, const int8_t* hitDir, uint32_t p3, uint32_t p4, int32_t crewDmg, int32_t pen, int32_t ignoreArmor, int32_t hitSide);
uint32_t __fastcall Reimpl_CCombatUnitBase_TakeSplashDamage(void* thisPtr, void* edx, void* proj, const uint16_t* hitPos, const int8_t* hitDir, uint32_t p4, int32_t hullDmg, int32_t crewDmg, int32_t pen, int32_t fromProj, int32_t hitSide);
void     __fastcall Reimpl_CCombatUnitBase_AwardDamageXpAndStats(void* thisPtr, void* edx, int32_t weaponSlot, void* targetObj, int32_t targetPlayerIdx, uint32_t hitResult);
int16_t  __fastcall Reimpl_CSoldier_AddExperience(void* thisPtr, void* edx, uint32_t hitResult, uint32_t* outPromoted);
void     __fastcall Reimpl_CProjectile_SelectFlightHandler(void* thisPtr, void* edx, uint32_t flightMode);
void     __fastcall Reimpl_CProjectile_StepVerticalDrop(void* thisPtr, void* edx);
void     __fastcall Reimpl_CProjectile_StepLinearFixedVel(void* thisPtr, void* edx);
void     __fastcall Reimpl_CProjectile_StepSplashWave(void* thisPtr, void* edx);
void     __fastcall Reimpl_CWeaponTurret_EvaluateTargetAndAmmo(void* thisPtr, void* edx);
void     __fastcall Reimpl_CWeaponTurret_StepIdleOrTrack(void* thisPtr, void* edx);
uint32_t __fastcall Reimpl_CWeaponTurret_StepReloadCooldown(void* thisPtr, void* edx);
uint32_t __fastcall Reimpl_CWeaponTurret_AimElevationAndAzimuth(void* thisPtr, void* edx, const uint16_t* targetPos);

struct CombatSymbolEntry {
    const void* addr;
    const char* name;
};

// Instalacja / deinstalacja hookow pod ReimplCombatSubsystems=1
bool InstallCombatReimplHooks(const CombatReimplConfig& cfg, CombatLogFn logFn);
void RemoveCombatReimplHooks();
CombatReimplStatus GetCombatReimplStatus();
const CombatSymbolEntry* GetCombatReimplSymbols(size_t* outCount);

} // namespace fa_reimpl
