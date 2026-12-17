#include "combat_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <math.h>
#include <string.h>

namespace fa_reimpl {
namespace {

CombatReimplConfig g_combat_cfg{};
CombatReimplStatus g_combat_status{};

fa_hook::InlineHook g_hook_hit_side;
fa_hook::InlineHook g_hook_direct_hit;
fa_hook::InlineHook g_hook_proj_hit;
fa_hook::InlineHook g_hook_take_dmg;
fa_hook::InlineHook g_hook_splash_dmg;
fa_hook::InlineHook g_hook_award_xp;
fa_hook::InlineHook g_hook_add_xp;
fa_hook::InlineHook g_hook_sel_flight;
fa_hook::InlineHook g_hook_vert_drop;
fa_hook::InlineHook g_hook_lin_vel;
fa_hook::InlineHook g_hook_splash_wave;
fa_hook::InlineHook g_hook_eval_tgt;
fa_hook::InlineHook g_hook_idle_scan;
fa_hook::InlineHook g_hook_prio_scan;
fa_hook::InlineHook g_hook_aim_el_az;

typedef void     (__fastcall* PFN_ThisVoid)(void* ecx, void* edx);
typedef int32_t  (__fastcall* PFN_ThisRetI32)(void* ecx, void* edx);
typedef uint32_t (__fastcall* PFN_ThisRetU32)(void* ecx, void* edx);
typedef void*    (__fastcall* PFN_ThisRetPtr)(void* ecx, void* edx);
typedef void     (__fastcall* PFN_ThisVoidU32)(void* ecx, void* edx, uint32_t a1);
typedef void     (__fastcall* PFN_ThisVoidPtr)(void* ecx, void* edx, const void* a1);
typedef void*    (__fastcall* PFN_ThisI32RetPtr)(void* ecx, void* edx, int32_t a1);
typedef void     (__fastcall* PFN_This2U32)(void* ecx, void* edx, uint32_t a1, uint32_t a2);
typedef void     (__fastcall* PFN_This2I32)(void* ecx, void* edx, int32_t a1, int32_t a2);
typedef void     (__fastcall* PFN_ThisPtrU32)(void* ecx, void* edx, void* a1, uint32_t a2);
typedef void     (__fastcall* PFN_ThisPtrI32)(void* ecx, void* edx, void* a1, int32_t a2);
typedef int32_t  (__fastcall* PFN_This2PtrRetI32)(void* ecx, void* edx, void* a1, void* a2);
typedef void     (__fastcall* PFN_ThisPtrU32Ptr)(void* ecx, void* edx, const void* a1, const void* a2);
typedef void     (__fastcall* PFN_ThisMovePos)(void* ecx, void* edx, const void* pos, const void* dir, uint32_t a3);
typedef void     (__fastcall* PFN_ThisAlertAttack)(void* ecx, void* edx, int32_t a1, const void* pos, int32_t a3);
typedef void     (__fastcall* PFN_ThisDetonateDirect)(void* ecx, void* edx, void* tgt, const void* pos, const void* dir);
typedef void     (__fastcall* PFN_ThisDetonateSplash)(void* ecx, void* edx, void* tgt, const void* pos, const void* dir, int32_t a4);
typedef void     (__fastcall* PFN_ThisTurretQuery1)(void* ecx, void* edx, uint32_t a1, uint32_t a2, uint32_t a3);
typedef void*    (__fastcall* PFN_ThisHullQuerySingle)(void* ecx, void* edx, uint32_t mask, uint32_t range, uint32_t team);
typedef void     (__fastcall* PFN_ThisHullQueryMulti)(void* ecx, void* edx, uint32_t mask, uint32_t a2, uint32_t maxCnt, uint32_t range, uint32_t team);
typedef void     (__fastcall* PFN_ThisTurretGetMuzzle)(void* ecx, void* edx, uint32_t a1, void* pos, void* orient, uint32_t a4);
typedef void     (__fastcall* PFN_ThisTurretGetAimOrigin)(void* ecx, void* edx, void* pos, void* outParam);
typedef int8_t   (__fastcall* PFN_ThisCheckLos)(void* ecx, void* edx, void* target, const void* pos, int32_t p3);
typedef uint32_t (__fastcall* PFN_ThisStepAzimuth)(void* ecx, void* edx, int32_t packedOrient, int32_t targetAzim);
typedef uint32_t (__fastcall* PFN_ThisTakeSplash)(void* ecx, void* edx, void* proj, const void* pos, const void* dir, int32_t a4, int32_t hullDmg, int32_t apDmg, int32_t pen, int32_t fromProj, int32_t hitSide);
typedef int32_t  (__fastcall* PFN_ThisTakeCrewDmg)(void* ecx, void* edx, int32_t dmg, int32_t a2, int32_t a3, int32_t a4, void* outA, int32_t* outB);
typedef uint32_t (__cdecl*    PFN_CollideTerrain)(const void* pos, void** outHit, void* ignore, int32_t hOff, int32_t p5, int32_t checkGrid);
typedef int32_t  (__cdecl*    PFN_TargetEntryCmp)(const void* a, const void* b);
typedef void     (__cdecl*    PFN_DebugLogNoop)(const char* fmt, ...);

#pragma pack(push, 1)
struct SplashQueueEntry {
    void*    targetObj;   // +0x00
    int32_t  distSubtile; // +0x04
    int32_t  field_08;    // +0x08
    uint16_t hitPos[3];   // +0x0C
    int8_t   hitDir[3];   // +0x12
    uint8_t  pad_15[3];   // +0x15
};
struct TargetListEntry {
    void*   obj;
    int32_t score;
};
#pragma pack(pop)
static_assert(sizeof(SplashQueueEntry) == 24, "SplashQueueEntry must be 24 bytes");
static_assert(sizeof(TargetListEntry) == 8, "TargetListEntry must be 8 bytes");

inline void ReleaseCombatRef(void* rawObj) {
    if (rawObj == nullptr) {
        return;
    }
    int32_t* obj = reinterpret_cast<int32_t*>(rawObj);
    const int32_t nextRef = obj[2] - 1;
    obj[2] = nextRef;
    if (nextRef == 0) {
        void** vtbl = *reinterpret_cast<void***>(obj);
        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
            reinterpret_cast<PFN_ThisVoid>(vtbl[0x14 / 4])(obj, nullptr);
        }
        reinterpret_cast<PFN_ThisVoidU32>(vtbl[0x0C / 4])(obj, nullptr, 1u);
    }
}

inline void DebugLogHitSide(const char* tag) {
    using namespace fa_engine;
    EngineFunc<PFN_DebugLogNoop>(FN_DebugLogStub_Noop)(tag);
}

inline void GetTileHeightSurface(uint32_t tileX, uint32_t tileY, uint32_t zLayer, uint32_t& outSurfaceZ) {
    using namespace fa_engine;
    const uint32_t xyKey = tileY * 0x100u + tileX;
    const uint32_t passWord = reinterpret_cast<const uint32_t*>(ADDR_g_TerrainPassabilityGrid)[xyKey];
    uint32_t tileType = 0u;
    if (zLayer == 0u) {
        tileType = passWord & 0x0Fu;
    } else {
        const uint32_t bit = (passWord >> ((zLayer + 0x12u) & 0x1Fu)) & 1u;
        tileType = (bit != 0u) ? 0u : 0x0Fu;
    }
    const uint32_t hIdx = (zLayer * 0x100u + tileY) * 0x100u + tileX;
    outSurfaceZ = reinterpret_cast<const uint16_t*>(ADDR_g_TerrainLayerHeightGrid)[hIdx];
    if (((1u << (tileType & 0x1Fu)) & 0x700u) != 0u || tileType == 0x0Eu) {
        const uint32_t waterZ = reinterpret_cast<const uint16_t*>(ADDR_g_TerrainWaterMap)[xyKey] & 0x1FFFu;
        if (outSurfaceZ < waterZ) {
            outSurfaceZ = waterZ;
        }
    }
}

void QuickSortTargetListRange(void* listObj, int32_t lo, int32_t hi) {
    using namespace fa_engine;
    if (hi <= lo) {
        return;
    }
    auto* arr = *reinterpret_cast<TargetListEntry**>(reinterpret_cast<uint8_t*>(listObj) + 0x04);
    auto  cmp = *reinterpret_cast<PFN_TargetEntryCmp*>(reinterpret_cast<uint8_t*>(listObj) + 0x14);
    auto  copyCtor   = EngineFunc<PFN_ThisVoidPtr>(FN_TargetEntry_CopyCtor);
    auto  copyAssign = EngineFunc<PFN_ThisVoidPtr>(FN_TargetEntry_CopyAssign);
    auto  relPtr     = EngineFunc<PFN_ThisVoid>(FN_RefObjPtr_Release);

    TargetListEntry pivot{ nullptr, 0 };
    TargetListEntry tmp{ nullptr, 0 };
    copyCtor(&pivot, nullptr, &arr[lo + (hi - lo) / 2]);

    int32_t i = lo;
    int32_t j = hi;
    while (i < j) {
        while (cmp(&arr[i], &pivot) != 0) {
            ++i;
        }
        while (cmp(&pivot, &arr[j]) != 0) {
            --j;
        }
        if (j < i) {
            break;
        }
        copyCtor(&tmp, nullptr, &arr[i]);
        copyAssign(&arr[i], nullptr, &arr[j]);
        copyAssign(&arr[j], nullptr, &tmp);
        ++i;
        --j;
        relPtr(&tmp, nullptr);
    }

    auto qsortFn = EngineFunc<PFN_This2I32>(FN_TargetList_QuickSort);
    if (lo < j) {
        qsortFn(listObj, nullptr, lo, j);
    }
    if (i < hi) {
        qsortFn(listObj, nullptr, i, hi);
    }
    relPtr(&pivot, nullptr);
}

inline uint32_t BuildTurretTargetMask(void* turretPtr) {
    using namespace fa_engine;
    const uint16_t flags86 = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(turretPtr) + 0x86);
    uint32_t mask = 0u;
    if (static_cast<int8_t>(static_cast<uint8_t>(flags86)) < 0) {
        mask = 5u;
    }
    if ((flags86 & 2u) != 0u) {
        mask |= 2u;
    }
    if (EngineFunc<PFN_ThisRetI32>(FN_CWeaponTurret_CanTargetAir)(turretPtr, nullptr) != 0) {
        mask |= 0x18u;
    }
    if (EngineFunc<PFN_ThisRetI32>(FN_CWeaponTurret_CanTargetSub)(turretPtr, nullptr) != 0) {
        mask |= 0x20u;
    }
    return mask;
}

inline int32_t ClampYawOffsetDiff(int8_t diff) {
    int32_t v = static_cast<int32_t>(diff);
    return (v < 0) ? -v : v;
}

} // namespace

// -----------------------------------------------------------------------------
// Czyste funkcje pomocnicze (testowalne offline)
// -----------------------------------------------------------------------------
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
    const float* tanTable256)
{
    if (tanTable256 == nullptr) {
        return 0;
    }
    const uint8_t tanIdx   = static_cast<uint8_t>(relYaw - 0x40u);
    const float   yawTan   = tanTable256[tanIdx];
    const float   pitchTan = tanTable256[static_cast<uint8_t>(pitch)];

    auto checkWest = [&]() -> int32_t {
        if (pitch < 0) {
            const int32_t dxFace = static_cast<int32_t>(halfWPos) + rotX;
            const int32_t dz = static_cast<int32_t>(static_cast<float>(dxFace) * pitchTan);
            if ((hitZ - dz - thisZ) > static_cast<int32_t>(height)) {
                return 4;
            }
        }
        return 3;
    };
    auto checkSouth = [&]() -> int32_t {
        if (pitch < 0) {
            const int32_t dyFace = rotY - static_cast<int32_t>(halfLS);
            const int32_t dz = static_cast<int32_t>(static_cast<float>(dyFace) * pitchTan);
            if ((dz - thisZ + hitZ) > static_cast<int32_t>(height)) {
                return 4;
            }
        }
        return 2;
    };
    auto checkNorth = [&]() -> int32_t {
        if (pitch < 0) {
            const int32_t dyFace = rotY + static_cast<int32_t>(halfLN);
            const int32_t dz = static_cast<int32_t>(static_cast<float>(dyFace) * pitchTan);
            if ((hitZ - dz - thisZ) > static_cast<int32_t>(height)) {
                return 4;
            }
        }
        return 0;
    };
    auto checkEast = [&]() -> int32_t {
        if (pitch < 0) {
            const int32_t dxFace = static_cast<int32_t>(halfWNeg) - rotX;
            const int32_t dz = static_cast<int32_t>(static_cast<float>(dxFace) * pitchTan);
            if ((dz - thisZ + hitZ) > static_cast<int32_t>(height)) {
                return 4;
            }
        }
        return 1;
    };

    if (relYaw < 0x40u) {
        const int32_t dxFace = static_cast<int32_t>(halfWPos) + rotX;
        const int32_t projY  = static_cast<int32_t>(static_cast<float>(dxFace) * yawTan);
        if ((rotY - projY) < static_cast<int32_t>(halfLS)) {
            return checkWest();
        }
        return checkSouth();
    }
    if (relYaw < 0x80u) {
        const int32_t dxFace = static_cast<int32_t>(halfWPos) + rotX;
        const int32_t projY  = static_cast<int32_t>(static_cast<float>(dxFace) * yawTan);
        if ((rotY - projY) > -static_cast<int32_t>(halfLN)) {
            return checkWest();
        }
        return checkNorth();
    }
    if (relYaw < 0xC0u) {
        const int32_t dxFace = static_cast<int32_t>(halfWNeg) - rotX;
        const int32_t projY  = static_cast<int32_t>(static_cast<float>(dxFace) * yawTan);
        if ((projY + rotY) <= -static_cast<int32_t>(halfLN)) {
            return checkNorth();
        }
        return checkEast();
    }

    const int32_t dxFace = static_cast<int32_t>(halfWNeg) - rotX;
    const int32_t projY  = static_cast<int32_t>(static_cast<float>(dxFace) * yawTan);
    if ((projY + rotY) >= static_cast<int32_t>(halfLS)) {
        return checkSouth();
    }
    return checkEast();
}

int32_t ApplyDirectionalArmorReduction(
    int32_t rawDamage,
    int32_t penetration,
    int32_t armorThreshold,
    int32_t armorReductionPct)
{
    if (penetration < armorThreshold) {
        return ((100 - armorReductionPct) * rawDamage) / 100;
    }
    return rawDamage;
}

uint8_t ComputeRankFromExperience(
    uint16_t       expValue,
    uint8_t        currentRank,
    const int32_t* thresholdsStrided4,
    uint32_t*      outPromoted)
{
    if (outPromoted != nullptr) {
        *outPromoted = 0u;
    }
    if (thresholdsStrided4 == nullptr) {
        return currentRank;
    }
    uint8_t rank = currentRank;
    while (rank < 8u && thresholdsStrided4[static_cast<uint32_t>(rank) * 4u] <= static_cast<int32_t>(expValue)) {
        rank = static_cast<uint8_t>(rank + 1u);
        if (outPromoted != nullptr) {
            *outPromoted = 1u;
        }
    }
    return rank;
}

int32_t ComputeSplashScaledDamage(
    int32_t baseDamage,
    int32_t distSubtile,
    int32_t maxRadiusSubtile)
{
    if (maxRadiusSubtile <= 0) {
        return 0;
    }
    return (baseDamage * (maxRadiusSubtile - distSubtile)) / maxRadiusSubtile;
}

uint8_t ComputeTurretTargetPriority(
    uint32_t targetTypeMask,
    uint8_t  prioInfantry,
    uint8_t  prioVehicle,
    uint8_t  prioBuilding)
{
    if ((targetTypeMask & 0x00010101u) == 0x00010101u) {
        return prioBuilding;
    }
    if ((targetTypeMask & 0x20500101u) == 0x20500101u) {
        return prioInfantry;
    }
    return prioVehicle;
}

int8_t ComputeElevationAngleByte(
    int32_t        horizDist,
    int32_t        deltaZ,
    const int32_t* atanTable256)
{
    if (deltaZ == 0 || atanTable256 == nullptr) {
        return 0;
    }
    if (horizDist == 0) {
        return (deltaZ >= 0) ? 0x40 : -0x40;
    }
    if (deltaZ < 1) {
        if (-deltaZ < horizDist) {
            return static_cast<int8_t>(-static_cast<int8_t>(atanTable256[((-deltaZ) * 256) / horizDist]));
        }
        return static_cast<int8_t>(static_cast<int8_t>(atanTable256[(horizDist * 256) / (-deltaZ)]) - 0x40);
    }
    if (deltaZ < horizDist) {
        return static_cast<int8_t>(atanTable256[(deltaZ * 256) / horizDist]);
    }
    return static_cast<int8_t>(0x40 - static_cast<int8_t>(atanTable256[(horizDist * 256) / deltaZ]));
}

int32_t ComputeAzimuthAngleByte(
    int32_t        dx,
    int32_t        dy,
    const int32_t* atanTable256)
{
    if (atanTable256 == nullptr) {
        return 0;
    }
    if (dy == 0) {
        return (dx >= 0) ? 0x40 : 0xC0;
    }
    if (dx == 0) {
        return (dy >= 0) ? 0x80 : 0x00;
    }
    if (dx < 1) {
        if (dy > 0) {
            if (-dy == dx || -dx < dy) {
                return atanTable256[((-dx) * 256) / dy] + 0x80;
            }
            return 0xC0 - atanTable256[(dy * 256) / (-dx)];
        }
        if (dx < dy) {
            return atanTable256[(dy * 256) / dx] + 0xC0;
        }
        return 0x100 - atanTable256[(dx * 256) / dy];
    }
    if (dy < 1) {
        if (-dy < dx) {
            return static_cast<int32_t>((0x40u - static_cast<uint32_t>(atanTable256[((-dy) * 256) / dx])) & 0xFFu);
        }
        return atanTable256[(dx * 256) / (-dy)] + 0x100;
    }
    if (dy < dx) {
        return atanTable256[(dy * 256) / dx] + 0x40;
    }
    return 0x80 - atanTable256[(dx * 256) / dy];
}

// -----------------------------------------------------------------------------
// 1. Armor_ComputeHitSide @ 0x0055E730 (__thiscall, 3 argi, ret 0xC)
// -----------------------------------------------------------------------------
int32_t __fastcall Reimpl_Armor_ComputeHitSide(
    void*           thisPtr,
    void*           /*edx*/,
    void*           /*proj*/,
    const uint16_t* hitPos,
    const int8_t*   hitDir)
{
    using namespace fa_engine;
    const uint8_t* self = reinterpret_cast<const uint8_t*>(thisPtr);
    const int32_t  dx   = static_cast<int32_t>(hitPos[0]) - static_cast<int32_t>(*reinterpret_cast<const uint16_t*>(self + 0x30));
    const int32_t  dy   = static_cast<int32_t>(hitPos[1]) - static_cast<int32_t>(*reinterpret_cast<const uint16_t*>(self + 0x32));

    const uint8_t negYaw = static_cast<uint8_t>(-static_cast<int8_t>(self[0x36]));
    const float   sinA   = reinterpret_cast<const float*>(ADDR_g_SinTable256)[negYaw];
    const float   cosA   = reinterpret_cast<const float*>(ADDR_g_CosTable256)[negYaw];

    const int32_t rotX = static_cast<int32_t>(lrintf(static_cast<float>(dx) * sinA)) -
                         static_cast<int32_t>(lrintf(static_cast<float>(dy) * cosA));
    const int32_t rotY = static_cast<int32_t>(lrintf(static_cast<float>(dy) * sinA)) +
                         static_cast<int32_t>(lrintf(static_cast<float>(dx) * cosA));

    const uint8_t* meshInfo = *reinterpret_cast<const uint8_t* const*>(self + 0x14);
    const uint8_t  relYaw   = static_cast<uint8_t>(static_cast<uint8_t>(hitDir[0]) - self[0x36]);
    const int32_t  thisZ    = static_cast<int32_t>(*reinterpret_cast<const uint16_t*>(self + 0x34));

    const int32_t side = ComputeHitSideFromLocal(
        rotX, rotY, static_cast<int32_t>(hitPos[2]), thisZ, relYaw, hitDir[1],
        *reinterpret_cast<const uint16_t*>(meshInfo + 0xCA8),
        *reinterpret_cast<const uint16_t*>(meshInfo + 0xCAA),
        *reinterpret_cast<const uint16_t*>(meshInfo + 0xCAC),
        *reinterpret_cast<const uint16_t*>(meshInfo + 0xCAE),
        *reinterpret_cast<const uint16_t*>(meshInfo + 0x1F8),
        reinterpret_cast<const float*>(ADDR_g_TanTable256));

    static const char* const kSideTags[5] = {
        "HitSide-N\n", "HitSide-E\n", "HitSide-S\n", "HitSide-W\n", "HitSide-G\n"
    };
    DebugLogHitSide(kSideTags[(side >= 0 && side <= 4) ? side : 0]);
    return side;
}

// -----------------------------------------------------------------------------
// 2. Armor_ApplyDirectHit @ 0x0055E630 (__thiscall, 8 argow, ret 0x20)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_Armor_ApplyDirectHit(
    void*           thisPtr,
    void*           /*edx*/,
    const uint16_t* hitPos,
    const int8_t*   hitDir,
    uint32_t        p3,
    int32_t         dmg,
    uint32_t        /*p5*/,
    int32_t         pen,
    int32_t         ignoreArmor,
    int32_t         hitSide)
{
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    if ((selfBytes[0x64] & 2u) != 0u && ignoreArmor == 0) {
        if (hitSide == -1) {
            hitSide = ((selfBytes[0x64] & 0x30u) == 0x30u)
                ? 0
                : Reimpl_Armor_ComputeHitSide(thisPtr, nullptr, nullptr, hitPos, hitDir);
        }
        const int32_t armorThresh = *reinterpret_cast<const int32_t*>(parEntry + 0x64 + hitSide * 4);
        const int32_t armorPct    = *reinterpret_cast<const int32_t*>(parEntry + 0x4C + hitSide * 4);
        dmg = ApplyDirectionalArmorReduction(dmg, pen, armorThresh, armorPct);
    }

    const uint16_t prevHp = *reinterpret_cast<const uint16_t*>(selfBytes + 0x4C);
    const int32_t  rawNew = static_cast<int32_t>(prevHp) - dmg;
    const uint16_t newHp  = (rawNew < 0) ? 0u : static_cast<uint16_t>(rawNew);
    *reinterpret_cast<uint16_t*>(selfBytes + 0x4C) = newHp;

    if (static_cast<int16_t>(newHp) < 1) {
        int32_t overkill = dmg - static_cast<int32_t>(prevHp);
        if (overkill > 0xFFFE) {
            overkill = 0xFFFF;
        }
        if ((selfU32[1] & 2u) != 0u && (selfU32[1] & 4u) != 0u) {
            EngineFunc<PFN_This2U32>(FN_CGameObject_Destroy)(thisPtr, nullptr, static_cast<uint32_t>(overkill), 0u);
            return 3u;
        }
    } else if (newHp < (*reinterpret_cast<const uint16_t*>(selfBytes + 0x4E) >> 1) &&
               *reinterpret_cast<const int32_t*>(parEntry + 0x30) != -1) {
        const uint32_t nowTick = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
        if (selfU32[0x1A] + 100u < nowTick) {
            selfU32[0x1A] = nowTick;
            reinterpret_cast<PFN_ThisPtrU32>(vtbl[0x560 / 4])(thisPtr, nullptr, const_cast<uint16_t*>(hitPos), p3);
        }
    }
    return 0u;
}

// -----------------------------------------------------------------------------
// 3. Armor_ApplyProjectileHit @ 0x0055E500 (__thiscall, 9 argow, ret 0x24)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_Armor_ApplyProjectileHit(
    void*           thisPtr,
    void*           /*edx*/,
    void*           proj,
    const uint16_t* hitPos,
    const int8_t*   hitDir,
    uint32_t        p4,
    int32_t         dmg,
    uint32_t        /*p6*/,
    int32_t         pen,
    uint32_t        /*p8*/,
    int32_t         hitSide)
{
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    if ((selfBytes[0x64] & 2u) != 0u) {
        if (hitSide == -1) {
            hitSide = ((selfBytes[0x64] & 0x30u) == 0x30u)
                ? 0
                : Reimpl_Armor_ComputeHitSide(thisPtr, nullptr, proj, hitPos, hitDir);
        }
        const int32_t armorThresh = *reinterpret_cast<const int32_t*>(parEntry + 0x64 + hitSide * 4);
        const int32_t armorPct    = *reinterpret_cast<const int32_t*>(parEntry + 0x4C + hitSide * 4);
        dmg = ApplyDirectionalArmorReduction(dmg, pen, armorThresh, armorPct);
    }

    const uint16_t prevHp = *reinterpret_cast<const uint16_t*>(selfBytes + 0x4C);
    const int32_t  rawNew = static_cast<int32_t>(prevHp) - dmg;
    const uint16_t newHp  = (rawNew < 0) ? 0u : static_cast<uint16_t>(rawNew);
    *reinterpret_cast<uint16_t*>(selfBytes + 0x4C) = newHp;

    if (static_cast<int16_t>(newHp) < 1) {
        int32_t overkill = dmg - static_cast<int32_t>(prevHp);
        if (overkill > 0xFFFE) {
            overkill = 0xFFFF;
        }
        if ((selfU32[1] & 2u) != 0u && (selfU32[1] & 4u) != 0u) {
            void* shooter = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(proj) + 0xD0);
            void* killerOwner = nullptr;
            if (shooter == nullptr) {
                killerOwner = EngineFunc<PFN_ThisRetPtr>(FN_CProjectile_GetOwnerPlayer)(proj, nullptr);
            } else {
                void** shooterVtbl = *reinterpret_cast<void***>(shooter);
                killerOwner = reinterpret_cast<PFN_ThisRetPtr>(shooterVtbl[0x94 / 4])(shooter, nullptr);
            }
            EngineFunc<PFN_This2U32>(FN_CGameObject_Destroy)(
                thisPtr, nullptr, static_cast<uint32_t>(overkill), reinterpret_cast<uintptr_t>(killerOwner));
            return 3u;
        }
    } else if (newHp < (*reinterpret_cast<const uint16_t*>(selfBytes + 0x4E) >> 1) &&
               *reinterpret_cast<const int32_t*>(parEntry + 0x30) != -1) {
        const uint32_t nowTick = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
        if (selfU32[0x1A] + 100u < nowTick) {
            selfU32[0x1A] = nowTick;
            reinterpret_cast<PFN_ThisPtrU32>(vtbl[0x560 / 4])(thisPtr, nullptr, const_cast<uint16_t*>(hitPos), p4);
        }
    }
    return 0u;
}

// -----------------------------------------------------------------------------
// 4. CCombatUnitBase_TakeDamage @ 0x0042CBE0 (__thiscall, 8 argow, ret 0x20)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CCombatUnitBase_TakeDamage(
    void*           thisPtr,
    void*           /*edx*/,
    const uint16_t* hitPos,
    const int8_t*   hitDir,
    uint32_t        p3,
    uint32_t        p4,
    int32_t         crewDmg,
    int32_t         pen,
    int32_t         ignoreArmor,
    int32_t         hitSide)
{
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    auto           getOwner  = reinterpret_cast<PFN_ThisRetPtr>(vtbl[0x94 / 4]);

    if (ignoreArmor == 0) {
        const uint32_t typeMask = reinterpret_cast<PFN_ThisRetU32>(vtbl[0])(thisPtr, nullptr);
        if ((typeMask & 0x00010101u) == 0x00010101u) {
            void* owner = getOwner(thisPtr, nullptr);
            EngineFunc<PFN_ThisAlertAttack>(FN_CPlayerLevel_AlertUnderAttack)(owner, nullptr, 0, selfBytes + 0x30, 0);
        } else {
            reinterpret_cast<PFN_This2U32>(vtbl[0x6A0 / 4])(thisPtr, nullptr, 5u, reinterpret_cast<uintptr_t>(selfBytes + 0x30));
        }
        void* owner = getOwner(thisPtr, nullptr);
        EngineFunc<PFN_ThisVoid>(FN_CPlayerLevel_OnUnitDamaged)(owner, nullptr);
        reinterpret_cast<PFN_ThisVoid>(vtbl[0x61C / 4])(thisPtr, nullptr);
        selfU32[0x3A] = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
    }

    selfI32[2] += 1;
    uint32_t res = 0u;
    if ((selfU32[0x36] & 0x1000u) == 0u) {
        res = Reimpl_Armor_ApplyDirectHit(thisPtr, nullptr, hitPos, hitDir, p3, p4, crewDmg, pen, ignoreArmor, hitSide);
    } else {
        int32_t applyCrewArmor = 0;
        if ((selfBytes[0x64] & 8u) != 0u && ignoreArmor == 0) {
            if (hitSide == -1) {
                hitSide = ((selfBytes[0x64] & 0x70u) == 0x70u)
                    ? 0
                    : Reimpl_Armor_ComputeHitSide(thisPtr, nullptr, nullptr, hitPos, hitDir);
            }
            applyCrewArmor = 1;
        }
        const uint32_t armorRes = Reimpl_Armor_ApplyDirectHit(thisPtr, nullptr, hitPos, hitDir, p3, p4, crewDmg, pen, ignoreArmor, hitSide);
        if (armorRes == 0u) {
            if (applyCrewArmor != 0) {
                const int32_t crewArmorPct = *reinterpret_cast<const int32_t*>(parEntry + 0x7C + hitSide * 4);
                crewDmg = ((100 - crewArmorPct) * crewDmg) / 100;
            }
            uint8_t dummySlot[4] = {};
            int32_t crewKilled = 0;
            const int32_t allCrewDead = reinterpret_cast<PFN_ThisTakeCrewDmg>(vtbl[0x6BC / 4])(
                thisPtr, nullptr, crewDmg, ignoreArmor, 1, 1, dummySlot, &crewKilled);

            if (allCrewDead != 0 &&
                (selfU32[0x36] & 1u) != 0u &&
                (parEntry[0xD0] & 1u) == 0u &&
                (selfBytes[4] & 4u) != 0u) {
                uint8_t* owner = reinterpret_cast<uint8_t*>(getOwner(thisPtr, nullptr));
                if (*reinterpret_cast<int32_t*>(owner + 0x1C) != 0x0E) {
                    void* neutralMgr = EngineGlobal<void*>(ADDR_g_NeutralCapturePlayer);
                    if (neutralMgr != nullptr) {
                        const int32_t slotIdx = EngineFunc<PFN_ThisRetI32>(FN_CPlayerLevel_GetSlotIndex)(owner, nullptr);
                        void* neutralOwner = EngineFunc<PFN_ThisI32RetPtr>(FN_CPlayer_GetLevelByIndex)(neutralMgr, nullptr, slotIdx);
                        if (neutralOwner != nullptr) {
                            uint8_t* curOwner = reinterpret_cast<uint8_t*>(getOwner(thisPtr, nullptr));
                            selfBytes[0xBA] = curOwner[0x1C];
                            void* neutralMgr2 = EngineGlobal<void*>(ADDR_g_NeutralCapturePlayer);
                            const int32_t slotIdx2 = EngineFunc<PFN_ThisRetI32>(FN_CPlayerLevel_GetSlotIndex)(
                                getOwner(thisPtr, nullptr), nullptr);
                            void* neutralOwner2 = EngineFunc<PFN_ThisI32RetPtr>(FN_CPlayer_GetLevelByIndex)(neutralMgr2, nullptr, slotIdx2);
                            reinterpret_cast<PFN_ThisPtrU32>(vtbl[0x6AC / 4])(thisPtr, nullptr, neutralOwner2, 3u);
                        }
                    }
                }
            }
            res = (crewKilled > 0) ? (static_cast<uint32_t>(crewKilled) << 8) : 0u;
        } else {
            const uint32_t aliveCrew = reinterpret_cast<PFN_ThisRetU32>(vtbl[0x674 / 4])(thisPtr, nullptr);
            res = armorRes | ((aliveCrew & 0xFFFFu) << 8);
        }
    }

    ReleaseCombatRef(thisPtr);
    return res;
}

// -----------------------------------------------------------------------------
// 5. CCombatUnitBase_TakeSplashDamage @ 0x0042C880 (__thiscall, 9 argow, ret 0x24)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CCombatUnitBase_TakeSplashDamage(
    void*           thisPtr,
    void*           /*edx*/,
    void*           proj,
    const uint16_t* hitPos,
    const int8_t*   hitDir,
    uint32_t        p4,
    int32_t         hullDmg,
    int32_t         crewDmg,
    int32_t         pen,
    int32_t         fromProj,
    int32_t         hitSide)
{
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    auto           getOwner  = reinterpret_cast<PFN_ThisRetPtr>(vtbl[0x94 / 4]);

    if (fromProj != 0) {
        void* shooter = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(proj) + 0xD0);
        if (shooter == nullptr) {
            const uint8_t* projPar = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<uint8_t*>(proj) + 0x10);
            const int32_t  wClass  = *reinterpret_cast<const int32_t*>(projPar + 0x9C);
            if (wClass == 10 || wClass == 11) {
                const uint32_t typeMask = reinterpret_cast<PFN_ThisRetU32>(vtbl[0])(thisPtr, nullptr);
                if ((typeMask & 0x00010101u) == 0x00010101u) {
                    void* owner = getOwner(thisPtr, nullptr);
                    EngineFunc<PFN_ThisAlertAttack>(FN_CPlayerLevel_AlertUnderAttack)(owner, nullptr, 0, selfBytes + 0x30, 0);
                } else {
                    reinterpret_cast<PFN_This2U32>(vtbl[0x6A0 / 4])(thisPtr, nullptr, 5u, reinterpret_cast<uintptr_t>(selfBytes + 0x30));
                }
                void* owner = getOwner(thisPtr, nullptr);
                EngineFunc<PFN_ThisVoid>(FN_CPlayerLevel_OnUnitDamaged)(owner, nullptr);
            }
        } else {
            const uint32_t typeMask = reinterpret_cast<PFN_ThisRetU32>(vtbl[0])(thisPtr, nullptr);
            if ((typeMask & 0x00010101u) == 0x00010101u) {
                void* owner = getOwner(thisPtr, nullptr);
                EngineFunc<PFN_ThisAlertAttack>(FN_CPlayerLevel_AlertUnderAttack)(owner, nullptr, 0, selfBytes + 0x30, 0);
            } else {
                reinterpret_cast<PFN_This2U32>(vtbl[0x6A0 / 4])(thisPtr, nullptr, 5u, reinterpret_cast<uintptr_t>(selfBytes + 0x30));
            }
            void* owner = getOwner(thisPtr, nullptr);
            EngineFunc<PFN_ThisVoid>(FN_CPlayerLevel_OnUnitDamaged)(owner, nullptr);

            void** shooterVtbl = *reinterpret_cast<void***>(shooter);
            const uint8_t* shooterOwner = reinterpret_cast<const uint8_t*>(
                reinterpret_cast<PFN_ThisRetPtr>(shooterVtbl[0x94 / 4])(shooter, nullptr));
            const uint8_t* myOwner = reinterpret_cast<const uint8_t*>(getOwner(thisPtr, nullptr));
            const bool isAllied = (shooterOwner != nullptr) &&
                ((*reinterpret_cast<const uint16_t*>(*reinterpret_cast<const uint8_t* const*>(shooterOwner + 8) + 0x30) &
                  *reinterpret_cast<const uint16_t*>(myOwner + 0x20)) != 0u);
            if (!isAllied) {
                void* oldAttacker = reinterpret_cast<void*>(selfU32[0x39]);
                selfU32[0x39] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(shooter));
                reinterpret_cast<int32_t*>(shooter)[2] += 1;
                ReleaseCombatRef(oldAttacker);
                reinterpret_cast<PFN_ThisVoid>(vtbl[0x61C / 4])(thisPtr, nullptr);
            }
        }
        if (EngineFunc<PFN_ThisRetI32>(FN_CProjectile_GetWeaponClass)(proj, nullptr) == 0x0D) {
            reinterpret_cast<PFN_ThisVoidU32>(vtbl[0x5F8 / 4])(thisPtr, nullptr, 0u);
        }
        selfU32[0x3A] = EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount);
    }

    selfI32[2] += 1;
    uint32_t res = 0u;
    if ((selfU32[0x36] & 0x1000u) == 0u) {
        res = Reimpl_Armor_ApplyProjectileHit(thisPtr, nullptr, proj, hitPos, hitDir, p4, hullDmg, crewDmg, pen, fromProj, hitSide);
    } else {
        int32_t applyCrewArmor = 0;
        if ((selfBytes[0x64] & 8u) != 0u) {
            if (hitSide == -1) {
                hitSide = ((selfBytes[0x64] & 0x70u) == 0x70u)
                    ? 0
                    : Reimpl_Armor_ComputeHitSide(thisPtr, nullptr, proj, hitPos, hitDir);
            }
            applyCrewArmor = 1;
        }
        const uint32_t armorRes = Reimpl_Armor_ApplyProjectileHit(thisPtr, nullptr, proj, hitPos, hitDir, p4, hullDmg, crewDmg, pen, fromProj, hitSide);
        if (armorRes == 0u) {
            if (applyCrewArmor != 0) {
                const int32_t crewArmorPct = *reinterpret_cast<const int32_t*>(parEntry + 0x7C + hitSide * 4);
                crewDmg = ((100 - crewArmorPct) * crewDmg) / 100;
            }
            uint8_t dummySlot[4] = {};
            int32_t crewKilled = 0;
            const int32_t allCrewDead = reinterpret_cast<PFN_ThisTakeCrewDmg>(vtbl[0x6BC / 4])(
                thisPtr, nullptr, crewDmg, 0, 1, 1, dummySlot, &crewKilled);

            if (allCrewDead != 0 &&
                (selfU32[0x36] & 1u) != 0u &&
                (parEntry[0xD0] & 1u) == 0u &&
                (selfBytes[4] & 4u) != 0u) {
                uint8_t* owner = reinterpret_cast<uint8_t*>(getOwner(thisPtr, nullptr));
                if (*reinterpret_cast<int32_t*>(owner + 0x1C) != 0x0E) {
                    void* neutralMgr = EngineGlobal<void*>(ADDR_g_NeutralCapturePlayer);
                    if (neutralMgr != nullptr) {
                        const int32_t slotIdx = EngineFunc<PFN_ThisRetI32>(FN_CPlayerLevel_GetSlotIndex)(owner, nullptr);
                        void* neutralOwner = EngineFunc<PFN_ThisI32RetPtr>(FN_CPlayer_GetLevelByIndex)(neutralMgr, nullptr, slotIdx);
                        if (neutralOwner != nullptr) {
                            uint8_t* curOwner = reinterpret_cast<uint8_t*>(getOwner(thisPtr, nullptr));
                            selfBytes[0xBA] = curOwner[0x1C];
                            void* neutralMgr2 = EngineGlobal<void*>(ADDR_g_NeutralCapturePlayer);
                            const int32_t slotIdx2 = EngineFunc<PFN_ThisRetI32>(FN_CPlayerLevel_GetSlotIndex)(
                                getOwner(thisPtr, nullptr), nullptr);
                            void* neutralOwner2 = EngineFunc<PFN_ThisI32RetPtr>(FN_CPlayer_GetLevelByIndex)(neutralMgr2, nullptr, slotIdx2);
                            reinterpret_cast<PFN_ThisPtrU32>(vtbl[0x6AC / 4])(thisPtr, nullptr, neutralOwner2, 3u);
                        }
                    }
                }
            }
            res = (crewKilled > 0) ? (static_cast<uint32_t>(crewKilled) << 8) : 0u;
        } else {
            const uint32_t aliveCrew = reinterpret_cast<PFN_ThisRetU32>(vtbl[0x674 / 4])(thisPtr, nullptr);
            res = armorRes | ((aliveCrew & 0xFFFFu) << 8);
        }
    }

    ReleaseCombatRef(thisPtr);
    return res;
}

// -----------------------------------------------------------------------------
// 6. CCombatUnitBase_AwardDamageXpAndStats @ 0x0042F930 (__thiscall, 4 argi, ret 0x10)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CCombatUnitBase_AwardDamageXpAndStats(
    void*    thisPtr,
    void*    /*edx*/,
    int32_t  weaponSlot,
    void*    targetObj,
    int32_t  targetPlayerIdx,
    uint32_t hitResult)
{
    using namespace fa_engine;
    if (targetPlayerIdx < 0) {
        return;
    }

    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    const uint8_t* myOwner   = reinterpret_cast<const uint8_t*>(
        reinterpret_cast<PFN_ThisRetPtr>(vtbl[0x94 / 4])(thisPtr, nullptr));

    const uint16_t enemyMask = *reinterpret_cast<const uint16_t*>(
        *reinterpret_cast<const uint8_t* const*>(myOwner + 8) + 0x48);
    if (((1u << (static_cast<uint8_t>(targetPlayerIdx) & 0x1Fu)) & enemyMask) != 0u &&
        weaponSlot != -1) {
        void*   soldierObj = nullptr;
        int32_t turretObj  = 0;

        if (weaponSlot < 0) {
            void* cand = reinterpret_cast<void*>(selfU32[-weaponSlot + 0x22]);
            if (cand != nullptr) {
                void** candVtbl = *reinterpret_cast<void***>(cand);
                if ((reinterpret_cast<PFN_ThisRetU32>(candVtbl[0])(cand, nullptr) & 0x00010102u) == 0x00010102u) {
                    soldierObj = cand;
                }
            }
            turretObj = static_cast<int32_t>(reinterpret_cast<intptr_t>(soldierObj));
        } else {
            const int32_t slotIdx = weaponSlot / 2;
            bool foundSoldier = false;
            if ((selfU32[0x36] & 8u) != 0u &&
                (selfU32[0x36] & (0x8000u << (static_cast<uint8_t>(slotIdx) & 0x1Fu))) != 0u) {
                const uint16_t* slotTypes = reinterpret_cast<const uint16_t*>(parEntry + 0xD6);
                for (int32_t j = 0; j < 9; ++j) {
                    const uint32_t st = static_cast<uint32_t>(slotTypes[j * 2]);
                    if (st == static_cast<uint32_t>(slotIdx * 4 + 4) ||
                        st == static_cast<uint32_t>(slotIdx * 4 + 5) ||
                        st == static_cast<uint32_t>(slotIdx * 4 + 6) ||
                        st == static_cast<uint32_t>(slotIdx * 4 + 7)) {
                        void* cand = reinterpret_cast<void*>(selfU32[0x24 + j]);
                        if (cand != nullptr) {
                            void** candVtbl = *reinterpret_cast<void***>(cand);
                            if ((reinterpret_cast<PFN_ThisRetU32>(candVtbl[0])(cand, nullptr) & 0x00010102u) == 0x00010102u) {
                                soldierObj = cand;
                                turretObj  = static_cast<int32_t>(reinterpret_cast<intptr_t>(
                                    reinterpret_cast<PFN_ThisI32RetPtr>(vtbl[0x68 / 4])(thisPtr, nullptr, slotIdx)));
                                foundSoldier = true;
                            }
                        }
                        break;
                    }
                }
            }
            if (!foundSoldier) {
                turretObj = static_cast<int32_t>(reinterpret_cast<intptr_t>(
                    reinterpret_cast<PFN_ThisI32RetPtr>(vtbl[0x68 / 4])(thisPtr, nullptr, slotIdx)));
            }
        }

        if (soldierObj != nullptr) {
            uint32_t promoted = 0u;
            const int16_t gained = Reimpl_CSoldier_AddExperience(soldierObj, nullptr, hitResult, &promoted);
            int16_t* totalXpPtr = reinterpret_cast<int16_t*>(selfBytes + 0xBC);
            *totalXpPtr = static_cast<int16_t>(*totalXpPtr + gained);

            const int16_t activeWpn = *reinterpret_cast<const int16_t*>(selfBytes + 0x116);
            if (promoted != 0u && weaponSlot == static_cast<int32_t>(activeWpn) && turretObj != 0) {
                const uint32_t bonus = EngineFunc<PFN_ThisRetU32>(FN_CWeaponTurret_GetReloadBonus)(
                    reinterpret_cast<void*>(static_cast<intptr_t>(turretObj)), nullptr);
                selfU32[0x45] = (bonus & 0xFFFFu) + static_cast<uint32_t>(static_cast<int32_t>(activeWpn) * 0x10000);
            }
            const uint8_t crewCount = selfBytes[0xD5];
            if (crewCount != 0u) {
                const uint16_t avgXp = static_cast<uint16_t>(
                    static_cast<uint32_t>(*reinterpret_cast<const uint16_t*>(selfBytes + 0xBC)) /
                    static_cast<uint32_t>(crewCount));
                selfBytes[0xBE] = ComputeRankFromExperience(
                    avgXp, selfBytes[0xBE],
                    reinterpret_cast<const int32_t*>(ADDR_g_ExpLevelThresholds), nullptr);
            }
        }
    }

    uint8_t* ownerMutable = reinterpret_cast<uint8_t*>(reinterpret_cast<PFN_ThisRetPtr>(vtbl[0x94 / 4])(thisPtr, nullptr));
    if ((hitResult & 2u) != 0u) {
        void**   tgtVtbl  = *reinterpret_cast<void***>(targetObj);
        uint32_t tgtType  = reinterpret_cast<PFN_ThisRetU32>(tgtVtbl[0])(targetObj, nullptr);
        if ((tgtType & 0x00500101u) == 0x00500101u) {
            const uint8_t* tgtOwner = reinterpret_cast<const uint8_t*>(
                reinterpret_cast<PFN_ThisRetPtr>(tgtVtbl[0x94 / 4])(targetObj, nullptr));
            *reinterpret_cast<int32_t*>(ownerMutable + 0x214 + (*reinterpret_cast<const int32_t*>(tgtOwner + 0x1C)) * 4) += 1;
        } else {
            tgtType = reinterpret_cast<PFN_ThisRetU32>(tgtVtbl[0])(targetObj, nullptr);
            if ((tgtType & 0x00010101u) == 0x00010101u) {
                const uint8_t* tgtOwner = reinterpret_cast<const uint8_t*>(
                    reinterpret_cast<PFN_ThisRetPtr>(tgtVtbl[0x94 / 4])(targetObj, nullptr));
                *reinterpret_cast<int32_t*>(ownerMutable + 0x1D4 + (*reinterpret_cast<const int32_t*>(tgtOwner + 0x1C)) * 4) += 1;
            }
        }
    }
    const uint8_t crewKills = static_cast<uint8_t>(hitResult >> 8);
    if (crewKills != 0u) {
        *reinterpret_cast<uint32_t*>(ownerMutable + 0x254 + targetPlayerIdx * 4) += static_cast<uint32_t>(crewKills);
    }
}

// -----------------------------------------------------------------------------
// 7. CSoldier_AddExperience @ 0x004862A0 (__thiscall, 2 argi, ret 0x8)
// -----------------------------------------------------------------------------
int16_t __fastcall Reimpl_CSoldier_AddExperience(
    void*     thisPtr,
    void*     /*edx*/,
    uint32_t  hitResult,
    uint32_t* outPromoted)
{
    using namespace fa_engine;
    uint8_t* selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int16_t  gained    = ((hitResult & 2u) != 0u) ? 3 : 0;
    const uint8_t crewPart = static_cast<uint8_t>(hitResult >> 8);
    if (crewPart != 0u) {
        gained = static_cast<int16_t>(gained + static_cast<int16_t>(crewPart));
    }
    uint16_t* xpPtr = reinterpret_cast<uint16_t*>(selfBytes + 0x13A);
    *xpPtr = static_cast<uint16_t>(*xpPtr + static_cast<uint16_t>(gained));
    selfBytes[0x13C] = ComputeRankFromExperience(
        *xpPtr, selfBytes[0x13C],
        reinterpret_cast<const int32_t*>(ADDR_g_ExpLevelThresholds),
        outPromoted);
    return gained;
}

// -----------------------------------------------------------------------------
// 8. CProjectile_SelectFlightHandler @ 0x004B2880 (__thiscall, 1 arg, ret 0x4)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CProjectile_SelectFlightHandler(void* thisPtr, void* /*edx*/, uint32_t flightMode) {
    using namespace fa_engine;
    uint8_t*  selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t* handlerSlot = reinterpret_cast<uint32_t*>(selfBytes + 0x80);

    switch (flightMode) {
    case 2u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepClusterBomb);      break;
    case 3u:
        *handlerSlot = (*reinterpret_cast<const int32_t*>(selfBytes + 0x88) == 1)
            ? static_cast<uint32_t>(FN_CProjectile_StepGuidedDirect)
            : static_cast<uint32_t>(FN_CProjectile_StepHomingRetarget);
        break;
    case 4u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepRocketBoostCruise); break;
    case 5u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepHighArcArtillery);  break;
    case 6u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepHomingArc);         break;
    case 7u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepBombDrop);          break;
    case 8u:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepDiveBomb);          break;
    case 10u:
    case 13u: *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepBeamDoT);           break;
    case 11u: *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepLinearFixedVel);    break;
    case 14u: *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepGravityArc);        break;
    case 15u: *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepTorpedoLowAlt);     break;
    case 16u: *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepSplashWave);        break;
    default:  *handlerSlot = static_cast<uint32_t>(FN_CProjectile_StepVerticalDrop);      break;
    }
}

// -----------------------------------------------------------------------------
// 9. CProjectile_StepVerticalDrop @ 0x004B9FC0 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CProjectile_StepVerticalDrop(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    uint16_t nextPos[3] = {
        *reinterpret_cast<const uint16_t*>(selfBytes + 0x30),
        *reinterpret_cast<const uint16_t*>(selfBytes + 0x32),
        0u
    };
    const int16_t dropZ = static_cast<int16_t>(
        *reinterpret_cast<const int16_t*>(selfBytes + 0x34) -
        *reinterpret_cast<const int16_t*>(parEntry + 0xB4));
    nextPos[2] = (dropZ < 0) ? 0u : static_cast<uint16_t>(dropZ);

    const uint32_t tileX  = nextPos[0] >> 8;
    const uint32_t tileY  = nextPos[1] >> 8;
    const uint32_t zLayer = nextPos[2] >> 13;
    uint32_t surfZ = 0u;
    GetTileHeightSurface(tileX, tileY, zLayer, surfZ);

    if ((static_cast<uint32_t>(nextPos[2]) & 0x1FFFu) < surfZ) {
        void* hitObj = nullptr;
        EngineFunc<PFN_CollideTerrain>(FN_CProjectile_CollideTerrain)(
            nextPos, &hitObj, nullptr, *reinterpret_cast<const int32_t*>(parEntry + 0xB4), 0, 1);
        selfBytes[0x37] = 0xC0u;
        if (*reinterpret_cast<const int32_t*>(parEntry + 0xC0) == 0) {
            if (hitObj == nullptr) {
                EngineFunc<PFN_ThisVoidPtr>(FN_CProjectile_DetonateTerrainHit)(thisPtr, nullptr, selfBytes + 0x30);
            } else {
                EngineFunc<PFN_ThisDetonateDirect>(FN_CProjectile_DetonateDirectHit)(
                    thisPtr, nullptr, hitObj, selfBytes + 0x30, selfBytes + 0x36);
            }
        } else {
            EngineFunc<PFN_ThisDetonateSplash>(FN_CProjectile_DetonateSplash)(
                thisPtr, nullptr, hitObj, selfBytes + 0x30, selfBytes + 0x36, 0);
        }
        ReleaseCombatRef(hitObj);
    } else {
        reinterpret_cast<PFN_ThisMovePos>(vtbl[0xAC / 4])(thisPtr, nullptr, nextPos, selfBytes + 0x36, 3u);
        if (selfU32[0x56] != 0u) {
            uint16_t trailPos[3] = { 0u, 0u, 0u };
            EngineFunc<PFN_ThisVoidPtr>(FN_CProjectile_GetTrailPos)(thisPtr, nullptr, trailPos);
            EngineFunc<PFN_ThisPtrI32>(FN_CFxObject_SetPosition)(
                reinterpret_cast<void*>(selfU32[0x56]), nullptr, trailPos, 0);
        }
    }
}

// -----------------------------------------------------------------------------
// 10. CProjectile_StepLinearFixedVel @ 0x004BA1B0 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CProjectile_StepLinearFixedVel(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    const int32_t prevTtl = selfI32[0x1E]; // +0x78
    selfI32[0x1E] = prevTtl - 1;
    if (prevTtl < 1) {
        if (*reinterpret_cast<const int32_t*>(parEntry + 0xC0) == 0) {
            EngineFunc<PFN_ThisVoidPtr>(FN_CProjectile_DetonateTerrainHit)(thisPtr, nullptr, selfBytes + 0x30);
        } else {
            EngineFunc<PFN_ThisDetonateSplash>(FN_CProjectile_DetonateSplash)(
                thisPtr, nullptr, nullptr, selfBytes + 0x30, selfBytes + 0x36, 0);
        }
        return;
    }

    uint16_t nextPos[3] = {
        static_cast<uint16_t>(static_cast<int16_t>(selfI32[0x3F]) + *reinterpret_cast<const int16_t*>(selfBytes + 0x30)),
        static_cast<uint16_t>(static_cast<int16_t>(selfI32[0x40]) + *reinterpret_cast<const int16_t*>(selfBytes + 0x32)),
        static_cast<uint16_t>(static_cast<int16_t>(selfI32[0x41]) + *reinterpret_cast<const int16_t*>(selfBytes + 0x34))
    };
    if (static_cast<int16_t>(nextPos[2]) < 0) {
        nextPos[2] = 0u;
    }

    const uint32_t tileX = nextPos[0] >> 8;
    const uint32_t tileY = nextPos[1] >> 8;
    if (tileX != selfBytes[0x31] || tileY != selfBytes[0x33]) {
        const uint8_t* lvl = EngineGlobal<const uint8_t*>(ADDR_g_ActiveLevelPtr);
        if (static_cast<int32_t>(tileX) < *reinterpret_cast<const int32_t*>(lvl + 8) ||
            static_cast<int32_t>(tileY) < *reinterpret_cast<const int32_t*>(lvl + 12) ||
            static_cast<int32_t>(tileX) >= *reinterpret_cast<const int32_t*>(lvl + 16) ||
            static_cast<int32_t>(tileY) >= *reinterpret_cast<const int32_t*>(lvl + 20)) {
            reinterpret_cast<PFN_This2U32>(vtbl[0x34 / 4])(thisPtr, nullptr, 0u, 0u);
            return;
        }
    }

    uint32_t surfZ = 0u;
    GetTileHeightSurface(tileX, tileY, 0u, surfZ);
    if (static_cast<uint32_t>(nextPos[2]) < static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(parEntry + 0xB4)) + surfZ) {
        reinterpret_cast<PFN_ThisMovePos>(vtbl[0xAC / 4])(thisPtr, nullptr, nextPos, selfBytes + 0x36, 3u);
        if (*reinterpret_cast<const int32_t*>(parEntry + 0xC0) == 0) {
            EngineFunc<PFN_ThisVoidPtr>(FN_CProjectile_DetonateTerrainHit)(thisPtr, nullptr, selfBytes + 0x30);
        } else {
            EngineFunc<PFN_ThisDetonateSplash>(FN_CProjectile_DetonateSplash)(
                thisPtr, nullptr, nullptr, selfBytes + 0x30, selfBytes + 0x36, 0);
        }
        return;
    }

    reinterpret_cast<PFN_ThisMovePos>(vtbl[0xAC / 4])(thisPtr, nullptr, nextPos, selfBytes + 0x36, 3u);
    if (selfI32[0x56] != 0) {
        uint16_t trailPos[3] = { 0u, 0u, 0u };
        EngineFunc<PFN_ThisVoidPtr>(FN_CProjectile_GetTrailPos)(thisPtr, nullptr, trailPos);
        EngineFunc<PFN_ThisPtrI32>(FN_CFxObject_SetPosition)(
            reinterpret_cast<void*>(selfI32[0x56]), nullptr, trailPos, 0);
    }
}

// -----------------------------------------------------------------------------
// 11. CProjectile_StepSplashWave @ 0x004B56E0 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CProjectile_StepSplashWave(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    const int32_t prevTtl = selfI32[0x1E]; // +0x78
    selfI32[0x1E] = prevTtl - 1;
    if (prevTtl < 1) {
        reinterpret_cast<PFN_This2U32>(vtbl[0x34 / 4])(thisPtr, nullptr, 0u, 0u);
        return;
    }

    selfI32[0x2F] += 0x40;
    const int32_t waveRadius = selfI32[0x2F];
    const int32_t maxRadius  = (*reinterpret_cast<const int32_t*>(parEntry + 0xC4)) << 8;

    auto applyEntryDamageAndRemove = [&](int32_t idx) {
        auto* entries = *reinterpret_cast<SplashQueueEntry**>(selfBytes + 0xA8);
        SplashQueueEntry& ent = entries[idx];
        void* tgt = ent.targetObj;
        if ((reinterpret_cast<const uint8_t*>(tgt)[4] & 2u) != 0u) {
            void** tgtVtbl = *reinterpret_cast<void***>(tgt);
            auto   getTgtOwner = reinterpret_cast<PFN_ThisRetPtr>(tgtVtbl[0x94 / 4]);
            void*  tgtOwner = getTgtOwner(tgt, nullptr);
            const int32_t tgtPlayerIdx = (tgtOwner == nullptr)
                ? -1
                : *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(tgtOwner) + 0x1C);

            const int32_t scaledHull = ComputeSplashScaledDamage(selfI32[0x4A], ent.distSubtile, maxRadius);
            const int32_t scaledAp   = ComputeSplashScaledDamage(selfI32[0x4B], ent.distSubtile, maxRadius);
            const int32_t pen        = *reinterpret_cast<const int32_t*>(parEntry + 0xD0);

            const uint32_t hitRes = reinterpret_cast<PFN_ThisTakeSplash>(tgtVtbl[0x568 / 4])(
                tgt, nullptr, thisPtr, ent.hitPos, ent.hitDir, ent.field_08,
                scaledHull, scaledAp, pen, 1, -1);

            if ((hitRes & 0xFF00FFFFu) != 0u) {
                void* attacker = reinterpret_cast<void*>(selfI32[0x34]); // +0xD0
                if (attacker != nullptr) {
                    Reimpl_CCombatUnitBase_AwardDamageXpAndStats(
                        attacker, nullptr,
                        static_cast<int32_t>(static_cast<int8_t>(selfBytes[0xDC])),
                        tgt, tgtPlayerIdx, hitRes);
                } else {
                    uint8_t* ownerPlayer = reinterpret_cast<uint8_t*>(selfI32[0x35]); // +0xD4
                    if (ownerPlayer != nullptr && tgtPlayerIdx >= 0) {
                        if ((hitRes & 2u) != 0u) {
                            const uint32_t tmask = reinterpret_cast<PFN_ThisRetU32>(tgtVtbl[0])(tgt, nullptr);
                            if ((tmask & 0x00500101u) == 0x00500101u) {
                                const uint8_t* ko = reinterpret_cast<const uint8_t*>(getTgtOwner(tgt, nullptr));
                                *reinterpret_cast<int32_t*>(ownerPlayer + 0x214 + (*reinterpret_cast<const int32_t*>(ko + 0x1C)) * 4) += 1;
                            } else {
                                const uint32_t tmask2 = reinterpret_cast<PFN_ThisRetU32>(tgtVtbl[0])(tgt, nullptr);
                                if ((tmask2 & 0x00010101u) == 0x00010101u) {
                                    const uint8_t* ko = reinterpret_cast<const uint8_t*>(getTgtOwner(tgt, nullptr));
                                    *reinterpret_cast<int32_t*>(ownerPlayer + 0x1D4 + (*reinterpret_cast<const int32_t*>(ko + 0x1C)) * 4) += 1;
                                }
                            }
                        }
                        const uint8_t crewKills = static_cast<uint8_t>(hitRes >> 8);
                        if (crewKills != 0u) {
                            *reinterpret_cast<uint32_t*>(ownerPlayer + 0x254 + tgtPlayerIdx * 4) += static_cast<uint32_t>(crewKills);
                        }
                    }
                }
            }
        }

        const int32_t tailCount = (selfI32[0x2B] - idx) - 1;
        ReleaseCombatRef(entries[idx].targetObj);
        if (tailCount > 0) {
            memmove(&entries[idx], &entries[idx + 1], static_cast<size_t>(tailCount) * sizeof(SplashQueueEntry));
        }
        selfI32[0x2B] -= 1;
    };

    for (int32_t idx = selfI32[0x2B] - 1; idx >= 0; --idx) {
        auto* entries = *reinterpret_cast<SplashQueueEntry**>(selfBytes + 0xA8);
        if (waveRadius <= entries[idx].distSubtile) {
            break;
        }
        applyEntryDamageAndRemove(idx);
    }

    if (selfI32[0x1E] == 0 && selfI32[0x2B] > 0) {
        for (int32_t idx = selfI32[0x2B] - 1; idx >= 0; --idx) {
            applyEntryDamageAndRemove(idx);
        }
    }
}

// -----------------------------------------------------------------------------
// 12. CWeaponTurret_EvaluateTargetAndAmmo @ 0x0045F800 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CWeaponTurret_EvaluateTargetAndAmmo(void* thisPtr, void* /*edx*/) {
    uint8_t*  selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*  selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    uint32_t* selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**    vtbl      = *reinterpret_cast<void***>(thisPtr);

    auto clearTargetAndResetCooldown = [&](uint32_t reason) {
        ReleaseCombatRef(reinterpret_cast<void*>(selfU32[0x32]));
        selfU32[0x32] = 0u;
        void* hullObj = reinterpret_cast<void*>(selfU32[0x19]);
        void** hullVtbl = *reinterpret_cast<void***>(hullObj);
        reinterpret_cast<PFN_ThisPtrU32>(hullVtbl[0x62C / 4])(hullObj, nullptr, thisPtr, reason);
        selfI32[0x23] = 0x28;
        selfBytes[0x7C] = 6u;
        *reinterpret_cast<int16_t*>(selfBytes + 0x90) = static_cast<int16_t>(selfI32[0x23]);
        const uint16_t f86 = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);
        selfI32[0x20] = ((f86 & 8u) != 0u) ? 0x1E : 0x28;
        reinterpret_cast<PFN_ThisVoid>(vtbl[0x56C / 4])(thisPtr, nullptr);
    };

    auto hasAmmoOrOverride = [&]() -> bool {
        const uint16_t f86 = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);
        return (selfI32[0x2C] <= selfI32[0x28]) || ((f86 & 1u) == 0u) || ((f86 & 0x1000u) != 0u);
    };

    if (selfI32[0x30] == 0) {
        const uint16_t f86 = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);
        if ((f86 & 0x200u) != 0u) {
            if (selfI32[0x2F] != 0 && hasAmmoOrOverride()) {
                ReleaseCombatRef(reinterpret_cast<void*>(selfU32[0x32]));
                selfU32[0x32] = 0u;
                selfI32[0x30] = 1;
                selfI32[0x20] = 10;
                selfI32[0x23] = 0;
                selfBytes[0x7C] = 2u;
                return;
            }
            clearTargetAndResetCooldown(0u);
            return;
        }

        void* tgt = reinterpret_cast<void*>(selfU32[0x32]);
        if (tgt != nullptr) {
            const uint32_t tgtFlags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(tgt) + 4);
            if ((tgtFlags & 2u) != 0u && (tgtFlags & 4u) != 0u) {
                void** tgtVtbl = *reinterpret_cast<void***>(tgt);
                if ((reinterpret_cast<PFN_ThisRetU32>(tgtVtbl[0])(tgt, nullptr) & 0x101u) == 0x101u) {
                    const uint8_t* tgtOwner = reinterpret_cast<const uint8_t*>(
                        reinterpret_cast<PFN_ThisRetPtr>(tgtVtbl[0x94 / 4])(tgt, nullptr));
                    const uint8_t* myOwner  = reinterpret_cast<const uint8_t*>(
                        reinterpret_cast<PFN_ThisRetPtr>(vtbl[0x534 / 4])(thisPtr, nullptr));
                    if (tgtOwner != nullptr) {
                        const uint16_t enemyMask = *reinterpret_cast<const uint16_t*>(
                            *reinterpret_cast<const uint8_t* const*>(myOwner + 8) + 0x48);
                        const uint16_t tgtMask   = *reinterpret_cast<const uint16_t*>(
                            *reinterpret_cast<const uint8_t* const*>(tgtOwner + 8) + 0x30);
                        if ((enemyMask & tgtMask) != 0u && selfI32[0x2F] != 0) {
                            if (hasAmmoOrOverride()) {
                                const int32_t burstState = selfI32[0x3D];
                                selfI32[0x23] = 0;
                                selfI32[0x20] = 10;
                                selfBytes[0x7C] = (burstState == 0) ? 4u : 2u;
                                return;
                            }
                            clearTargetAndResetCooldown(2u);
                            return;
                        }
                    }
                }
            }
        }
        clearTargetAndResetCooldown(0u);
        return;
    }

    if (selfI32[0x2F] != 0) {
        if (hasAmmoOrOverride()) {
            const int32_t burstState = selfI32[0x3D];
            selfI32[0x23] = 0;
            selfI32[0x20] = 10;
            selfBytes[0x7C] = (burstState == 0) ? 4u : 2u;
            return;
        }
        selfI32[0x30] = 0;
        clearTargetAndResetCooldown(2u);
        return;
    }
    selfI32[0x30] = 0;
    clearTargetAndResetCooldown(0u);
}

// -----------------------------------------------------------------------------
// 13. CWeaponTurret_StepIdleOrTrack @ 0x0045FB40 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CWeaponTurret_StepIdleOrTrack(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);

    if (selfI32[0x20] > 0) {
        selfI32[0x20] -= 1;
        return;
    }

    const uint16_t f86 = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);
    selfI32[0x20] = ((f86 & 8u) != 0u) ? 0x1E : 0x28;
    const uint32_t scanMask = BuildTurretTargetMask(thisPtr);

    void* hullObj  = reinterpret_cast<void*>(selfI32[0x19]); // +0x64
    void** hullVtbl = *reinterpret_cast<void***>(hullObj);
    const uint32_t ownerTeam = reinterpret_cast<PFN_ThisRetU32>(vtbl[0x9C / 4])(thisPtr, nullptr);
    const uint32_t maxRange  = *reinterpret_cast<const uint32_t*>(parEntry + 0x7C);

    if ((f86 & 8u) == 0u) {
        void* cand = reinterpret_cast<PFN_ThisHullQuerySingle>(hullVtbl[0x144 / 4])(
            hullObj, nullptr, scanMask, maxRange, ownerTeam);
        if (cand != nullptr) {
            reinterpret_cast<int32_t*>(cand)[2] += 1;
            if (reinterpret_cast<PFN_This2PtrRetI32>(hullVtbl[0x628 / 4])(hullObj, nullptr, thisPtr, cand) == 0) {
                uint16_t muzzlePos[3] = { 0u, 0u, 0u };
                int32_t  aimExtra = 0;
                reinterpret_cast<PFN_ThisTurretGetAimOrigin>(vtbl[0x55C / 4])(thisPtr, nullptr, muzzlePos, &aimExtra);
                if (EngineFunc<PFN_ThisCheckLos>(FN_CWeaponTurret_CheckLineOfSight)(thisPtr, nullptr, cand, muzzlePos, aimExtra) == 5) {
                    EngineFunc<PFN_ThisPtrI32>(FN_CWeaponTurret_LockTarget)(thisPtr, nullptr, cand, -1);
                }
            }
            ReleaseCombatRef(cand);
        }
        return;
    }

    reinterpret_cast<PFN_ThisHullQueryMulti>(hullVtbl[0x128 / 4])(
        hullObj, nullptr, scanMask, 1u, 15u, maxRange, ownerTeam);
    uint8_t* listObj = reinterpret_cast<uint8_t*>(
        EngineFunc<PFN_ThisRetPtr>(FN_CCombatUnitBase_GetTargetList)(hullObj, nullptr));
    const int32_t cnt = *reinterpret_cast<const int32_t*>(listObj + 8);
    if (cnt <= 0) {
        return;
    }

    uint16_t muzzlePos[3] = { 0u, 0u, 0u };
    int32_t  aimExtra = 0;
    reinterpret_cast<PFN_ThisTurretGetAimOrigin>(vtbl[0x55C / 4])(thisPtr, nullptr, muzzlePos, &aimExtra);

    QuickSortTargetListRange(listObj, 0, cnt - 1);

    TargetListEntry* arr = *reinterpret_cast<TargetListEntry**>(listObj + 4);
    auto checkLos   = EngineFunc<PFN_ThisCheckLos>(FN_CWeaponTurret_CheckLineOfSight);
    auto lockTarget = EngineFunc<PFN_ThisPtrI32>(FN_CWeaponTurret_LockTarget);
    for (int32_t i = 0; i < cnt; ++i) {
        if (checkLos(thisPtr, nullptr, arr[i].obj, muzzlePos, aimExtra) == 5) {
            if (i < cnt) {
                lockTarget(thisPtr, nullptr, arr[i].obj, -1);
            }
            break;
        }
    }

    auto relPtr = EngineFunc<PFN_ThisVoid>(FN_RefObjPtr_Release);
    for (int32_t i = 0; i < cnt; ++i) {
        relPtr(&arr[i], nullptr);
    }
    *reinterpret_cast<int32_t*>(listObj + 8) = 0;
}

// -----------------------------------------------------------------------------
// 14. CWeaponTurret_StepReloadCooldown @ 0x0045FE60 (__thiscall, 0 argow, ret)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CWeaponTurret_StepReloadCooldown(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t* selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t* selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**   vtbl      = *reinterpret_cast<void***>(thisPtr);

    const uint16_t f86    = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);
    void*          curTgt = reinterpret_cast<void*>(selfI32[0x32]);
    if ((f86 & 8u) == 0u || curTgt == nullptr) {
        return 0u;
    }

    int16_t* timerPtr = reinterpret_cast<int16_t*>(selfBytes + 0x92);
    const int16_t prevTimer = *timerPtr;
    *timerPtr = static_cast<int16_t>(prevTimer - 1);
    if (prevTimer >= 0) {
        return 0u;
    }

    *timerPtr = 0x3C;
    const uint8_t* parEntry = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    const uint8_t  prioInf  = parEntry[0x7C];
    const uint8_t  prioVeh  = parEntry[0x7D];
    const uint8_t  prioBld  = parEntry[0x7E];

    void** curVtbl = *reinterpret_cast<void***>(curTgt);
    const uint32_t curMask = reinterpret_cast<PFN_ThisRetU32>(curVtbl[0])(curTgt, nullptr);
    const int32_t  curPrio = static_cast<int32_t>(ComputeTurretTargetPriority(curMask, prioInf, prioVeh, prioBld));

    const uint32_t scanMask = BuildTurretTargetMask(thisPtr);
    void*          hullObj  = reinterpret_cast<void*>(selfI32[0x19]);
    void**         hullVtbl = *reinterpret_cast<void***>(hullObj);
    const uint32_t ownerTeam = reinterpret_cast<PFN_ThisRetU32>(vtbl[0x9C / 4])(thisPtr, nullptr);
    const uint32_t maxRange  = *reinterpret_cast<const uint32_t*>(parEntry + 0x7C);

    reinterpret_cast<PFN_ThisHullQueryMulti>(hullVtbl[0x128 / 4])(
        hullObj, nullptr, scanMask, 1u, 15u, maxRange, ownerTeam);
    uint8_t* listObj = reinterpret_cast<uint8_t*>(
        EngineFunc<PFN_ThisRetPtr>(FN_CCombatUnitBase_GetTargetList)(hullObj, nullptr));
    const int32_t cnt = *reinterpret_cast<const int32_t*>(listObj + 8);
    if (cnt <= 0) {
        return 0u;
    }

    uint16_t muzzlePos[3] = { 0u, 0u, 0u };
    int32_t  aimExtra = 0;
    reinterpret_cast<PFN_ThisTurretGetAimOrigin>(vtbl[0x55C / 4])(thisPtr, nullptr, muzzlePos, &aimExtra);

    QuickSortTargetListRange(listObj, 0, cnt - 1);

    TargetListEntry* arr = *reinterpret_cast<TargetListEntry**>(listObj + 4);
    auto checkLos   = EngineFunc<PFN_ThisCheckLos>(FN_CWeaponTurret_CheckLineOfSight);
    auto lockTarget = EngineFunc<PFN_ThisPtrI32>(FN_CWeaponTurret_LockTarget);
    for (int32_t i = 0; i < cnt; ++i) {
        void** candVtbl = *reinterpret_cast<void***>(arr[i].obj);
        const uint32_t cmask = reinterpret_cast<PFN_ThisRetU32>(candVtbl[0])(arr[i].obj, nullptr);
        const int32_t  cprio = static_cast<int32_t>(ComputeTurretTargetPriority(cmask, prioInf, prioVeh, prioBld));
        if (curPrio < cprio) {
            if (checkLos(thisPtr, nullptr, arr[i].obj, muzzlePos, aimExtra) == 5) {
                lockTarget(thisPtr, nullptr, arr[i].obj, -1);
                return 1u;
            }
        }
    }

    for (int32_t i = 0; i < cnt; ++i) {
        ReleaseCombatRef(arr[i].obj);
    }
    *reinterpret_cast<int32_t*>(listObj + 8) = 0;
    return 0u;
}

// -----------------------------------------------------------------------------
// 15. CWeaponTurret_AimElevationAndAzimuth @ 0x0045C880 (__thiscall, 1 arg, ret 0x4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CWeaponTurret_AimElevationAndAzimuth(
    void*           thisPtr,
    void*           /*edx*/,
    const uint16_t* targetPos)
{
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*       selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    const uint8_t* meshInfo  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x14);

    uint32_t alignedElev  = 0u;
    uint16_t muzzlePos[3] = { 0u, 0u, 0u };
    uint8_t  orientBuf[4] = { 0u, 0u, 0u, 0u }; // [0]=yaw, [1]=pitch, [2]=roll
    const uint16_t f86    = *reinterpret_cast<const uint16_t*>(selfBytes + 0x86);

    if ((f86 & 0x40u) == 0u) {
        reinterpret_cast<PFN_ThisTurretGetMuzzle>(vtbl[0x558 / 4])(thisPtr, nullptr, 0u, muzzlePos, orientBuf, 0u);
        if ((f86 & 0x10u) != 0u) {
            const uint16_t rawMaxF = *reinterpret_cast<const uint16_t*>(meshInfo + 0x1C);
            const uint32_t maxFrames = (rawMaxF == 0u) ? 1u : static_cast<uint32_t>(rawMaxF);
            const uint16_t curFrame  = *reinterpret_cast<const uint16_t*>(selfBytes + 0x44);
            if (static_cast<int32_t>(curFrame) < static_cast<int32_t>(maxFrames - 1u)) {
                const uint32_t nextFrame = static_cast<uint32_t>(curFrame) + 1u;
                if (nextFrame < maxFrames) {
                    *reinterpret_cast<uint16_t*>(selfBytes + 0x44) = static_cast<uint16_t>(nextFrame);
                }
                goto check_azimuth;
            }
            selfBytes[0x37] = parEntry[0x64];
        }
        alignedElev = 1u;
    } else {
        reinterpret_cast<PFN_ThisTurretGetMuzzle>(vtbl[0x558 / 4])(thisPtr, nullptr, 0u, muzzlePos, orientBuf, 0u);

        int32_t adx = static_cast<int32_t>(muzzlePos[0]) - static_cast<int32_t>(targetPos[0]);
        if (adx < 0) { adx = -adx; }
        int32_t ady = static_cast<int32_t>(muzzlePos[1]) - static_cast<int32_t>(targetPos[1]);
        if (ady < 0) { ady = -ady; }
        const int32_t horizDist = (adx < ady) ? (adx / 2 + ady) : (ady / 2 + adx);
        const int32_t deltaZ    = static_cast<int32_t>(targetPos[2] & 0x1FFFu) - static_cast<int32_t>(muzzlePos[2] & 0x1FFFu);

        int8_t desiredPitch = ComputeElevationAngleByte(
            horizDist, deltaZ, reinterpret_cast<const int32_t*>(ADDR_g_Atan256Table));
        int8_t curPitch = static_cast<int8_t>(orientBuf[1]);
        int8_t newPitch = curPitch;

        const int8_t  maxPitch = static_cast<int8_t>(selfI32[0x1D]);    // +0x74
        const int8_t  minPitch = static_cast<int8_t>(selfBytes[0x75]);
        const uint8_t rotStep  = selfBytes[0x69];
        const int32_t wpnKind  = *reinterpret_cast<const int32_t*>(parEntry + 0x74);

        switch (wpnKind) {
        case 1:
        case 13: {
            const uint8_t absDiff = static_cast<uint8_t>(ClampYawOffsetDiff(static_cast<int8_t>(curPitch - desiredPitch)));
            if (absDiff <= rotStep) {
                alignedElev = 1u;
                if (maxPitch < desiredPitch) {
                    newPitch = maxPitch;
                } else if (desiredPitch < minPitch) {
                    newPitch = minPitch;
                } else {
                    newPitch = desiredPitch;
                }
                selfBytes[0x37] = static_cast<uint8_t>(newPitch);
                orientBuf[1] = static_cast<uint8_t>(newPitch);
                goto check_azimuth;
            }
            const uint32_t tol = (static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(parEntry + 0x5C)) * 6u) / 5u;
            if (curPitch < desiredPitch) {
                newPitch = static_cast<int8_t>(curPitch + static_cast<int8_t>(rotStep));
                if (maxPitch < newPitch) {
                    newPitch = maxPitch;
                    const uint32_t d = static_cast<uint32_t>(ClampYawOffsetDiff(static_cast<int8_t>(maxPitch - desiredPitch))) & 0xFFu;
                    if (d <= tol) {
                        alignedElev = 1u;
                        selfBytes[0x37] = static_cast<uint8_t>(maxPitch);
                        orientBuf[1] = static_cast<uint8_t>(maxPitch);
                        goto check_azimuth;
                    }
                }
            } else {
                newPitch = static_cast<int8_t>(curPitch - static_cast<int8_t>(rotStep));
                if (newPitch < minPitch) {
                    newPitch = minPitch;
                    const uint32_t d = static_cast<uint32_t>(ClampYawOffsetDiff(static_cast<int8_t>(minPitch - desiredPitch))) & 0xFFu;
                    if (d <= tol) {
                        alignedElev = 1u;
                        selfBytes[0x37] = static_cast<uint8_t>(minPitch);
                        orientBuf[1] = static_cast<uint8_t>(minPitch);
                        goto check_azimuth;
                    }
                }
            }
            break;
        }
        case 2:
        case 3:
        case 6:
        case 7: {
            if (static_cast<int8_t>(selfI32[0x31]) == 1) {
                if (maxPitch < desiredPitch) { desiredPitch = maxPitch; }
                else if (desiredPitch < minPitch) { desiredPitch = minPitch; }
            } else {
                desiredPitch = ((f86 & 4u) == 0u) ? maxPitch : minPitch;
            }
            const uint8_t absDiff = static_cast<uint8_t>(ClampYawOffsetDiff(static_cast<int8_t>(curPitch - desiredPitch)));
            if (absDiff < rotStep) {
                newPitch = (maxPitch < desiredPitch) ? maxPitch : ((desiredPitch < minPitch) ? minPitch : desiredPitch);
                alignedElev = 1u;
                orientBuf[1] = static_cast<uint8_t>(newPitch);
                selfBytes[0x37] = static_cast<uint8_t>(newPitch);
                goto check_azimuth;
            }
            alignedElev = 0u;
            if (curPitch < desiredPitch) {
                newPitch = static_cast<int8_t>(curPitch + static_cast<int8_t>(rotStep));
                if (maxPitch < newPitch) {
                    alignedElev = 1u;
                    orientBuf[1] = static_cast<uint8_t>(maxPitch);
                    selfBytes[0x37] = static_cast<uint8_t>(maxPitch);
                    goto check_azimuth;
                }
            } else {
                newPitch = static_cast<int8_t>(curPitch - static_cast<int8_t>(rotStep));
                if (newPitch < minPitch) {
                    alignedElev = 1u;
                    orientBuf[1] = static_cast<uint8_t>(minPitch);
                    selfBytes[0x37] = static_cast<uint8_t>(minPitch);
                    goto check_azimuth;
                }
            }
            break;
        }
        case 8: {
            if (static_cast<int32_t>(maxPitch) <= static_cast<int32_t>(orientBuf[1])) {
                alignedElev = 1u;
                selfBytes[0x37] = orientBuf[1];
                goto check_azimuth;
            }
            newPitch = static_cast<int8_t>(curPitch + static_cast<int8_t>(selfBytes[0x69]));
            if (maxPitch <= newPitch) {
                alignedElev = 1u;
                selfBytes[0x37] = static_cast<uint8_t>(maxPitch);
                orientBuf[1] = static_cast<uint8_t>(maxPitch);
                goto check_azimuth;
            }
            break;
        }
        default:
            break;
        }

        orientBuf[1] = static_cast<uint8_t>(newPitch);
        selfBytes[0x37] = static_cast<uint8_t>(newPitch);
    }

check_azimuth:
    if ((selfBytes[0x86] & 0x20u) == 0u) {
        return alignedElev & 1u;
    }

    const int32_t dx = static_cast<int32_t>(targetPos[0]) - static_cast<int32_t>(muzzlePos[0]);
    const int32_t dy = static_cast<int32_t>(targetPos[1]) - static_cast<int32_t>(muzzlePos[1]);
    const int32_t targetAzim = ComputeAzimuthAngleByte(
        dx, dy, reinterpret_cast<const int32_t*>(ADDR_g_Atan256Table));

    int32_t packedOrient = 0;
    memcpy(&packedOrient, orientBuf, 4);
    const uint32_t alignedAzim = EngineFunc<PFN_ThisStepAzimuth>(FN_CWeaponTurret_StepAzimuth)(
        thisPtr, nullptr, packedOrient, targetAzim);
    return alignedElev & alignedAzim;
}

bool InstallCombatReimplHooks(const CombatReimplConfig& cfg, CombatLogFn logFn) {
    g_combat_cfg    = cfg;
    g_combat_status = CombatReimplStatus{};
    if (!cfg.reimplCombatSubsystems) {
        return false;
    }

    static const uint8_t kSigHitSide[16]    = { 0x55,0x8B,0xEC,0x83,0xEC,0x28,0x53,0x56,0x8B,0xF1,0x33,0xC0,0x33,0xD2,0x57,0x66 };
    static const uint8_t kSigDirectHit[16]  = { 0x55,0x8B,0xEC,0x53,0x8B,0x5D,0x08,0x56,0x8B,0xF1,0x57,0x8A,0x4E,0x64,0xF6,0xC1 };
    static const uint8_t kSigProjHit[16]    = { 0x55,0x8B,0xEC,0x53,0x8B,0x5D,0x0C,0x56,0x8B,0xF1,0x57,0x8A,0x4E,0x64,0xF6,0xC1 };
    static const uint8_t kSigTakeDmg[16]    = { 0x55,0x8B,0xEC,0x83,0xEC,0x0C,0x56,0x57,0x8B,0x7D,0x20,0x8B,0xF1,0x85,0xFF,0x75 };
    static const uint8_t kSigSplashDmg[16]  = { 0x55,0x8B,0xEC,0x83,0xEC,0x0C,0x8B,0x45,0x24,0x53,0x56,0x57,0x85,0xC0,0x8B,0xF1 };
    static const uint8_t kSigAwardXp[16]    = { 0x55,0x8B,0xEC,0x51,0x53,0x8B,0x5D,0x10,0x56,0x57,0x85,0xDB,0x8B,0xF1,0x0F,0x8C };
    static const uint8_t kSigAddXp[16]      = { 0x55,0x8B,0xEC,0x8B,0x45,0x08,0x53,0x56,0x57,0x33,0xFF,0xA8,0x02,0x74,0x05,0xBF };
    static const uint8_t kSigSelFlight[16]  = { 0x55,0x8B,0xEC,0x8B,0x45,0x08,0x48,0x83,0xF8,0x0F,0x0F,0x87,0xC6,0x00,0x00,0x00 };
    static const uint8_t kSigVertDrop[16]   = { 0x55,0x8B,0xEC,0x83,0xEC,0x18,0x53,0x8B,0xD9,0x56,0x66,0x8B,0x43,0x30,0x66,0x8B };
    static const uint8_t kSigLinVel[16]     = { 0x55,0x8B,0xEC,0x83,0xEC,0x20,0x53,0x56,0x8B,0xF1,0x33,0xDB,0x57,0x8B,0x46,0x78 };
    static const uint8_t kSigSplashWave[16] = { 0x55,0x8B,0xEC,0x83,0xEC,0x18,0x53,0x8B,0xD9,0x56,0x57,0x8B,0x43,0x78,0x85,0xC0 };
    static const uint8_t kSigEvalTgt[16]    = { 0x55,0x8B,0xEC,0x51,0x56,0x8B,0xF1,0x33,0xD2,0x57,0x39,0x96,0xC0,0x00,0x00,0x00 };
    static const uint8_t kSigIdleScan[16]   = { 0x55,0x8B,0xEC,0x83,0xEC,0x24,0x53,0x56,0x57,0x8B,0xF9,0x8B,0x87,0x80,0x00,0x00 };
    static const uint8_t kSigPrioScan[16]   = { 0x55,0x8B,0xEC,0x83,0xEC,0x34,0x53,0x56,0x57,0x8B,0xF9,0x89,0x7D,0xEC,0xF6,0x87 };
    static const uint8_t kSigAimElAz[16]    = { 0x55,0x8B,0xEC,0x83,0xEC,0x14,0x53,0x56,0x8B,0x75,0x08,0x57,0x8B,0xF9,0x33,0xDB };

    CombatReimplStatus& st = g_combat_status;
    st.hitSide    = g_hook_hit_side.Install(fa_engine::FN_Armor_ComputeHitSide, kSigHitSide, 16, 6, reinterpret_cast<void*>(&Reimpl_Armor_ComputeHitSide));
    st.directHit  = g_hook_direct_hit.Install(fa_engine::FN_Armor_ApplyDirectHit, kSigDirectHit, 16, 7, reinterpret_cast<void*>(&Reimpl_Armor_ApplyDirectHit));
    st.projHit    = g_hook_proj_hit.Install(fa_engine::FN_Armor_ApplyProjectileHit, kSigProjHit, 16, 7, reinterpret_cast<void*>(&Reimpl_Armor_ApplyProjectileHit));
    st.takeDmg    = g_hook_take_dmg.Install(fa_engine::FN_CCombatUnitBase_TakeDamage, kSigTakeDmg, 16, 6, reinterpret_cast<void*>(&Reimpl_CCombatUnitBase_TakeDamage));
    st.splashDmg  = g_hook_splash_dmg.Install(fa_engine::FN_CCombatUnitBase_TakeSplash, kSigSplashDmg, 16, 6, reinterpret_cast<void*>(&Reimpl_CCombatUnitBase_TakeSplashDamage));
    st.awardXp    = g_hook_award_xp.Install(fa_engine::FN_CCombatUnitBase_AwardXp, kSigAwardXp, 16, 5, reinterpret_cast<void*>(&Reimpl_CCombatUnitBase_AwardDamageXpAndStats));
    st.addXp      = g_hook_add_xp.Install(fa_engine::FN_CSoldier_AddExperience, kSigAddXp, 16, 6, reinterpret_cast<void*>(&Reimpl_CSoldier_AddExperience));
    st.selFlight  = g_hook_sel_flight.Install(fa_engine::FN_CProjectile_SelectHandler, kSigSelFlight, 16, 6, reinterpret_cast<void*>(&Reimpl_CProjectile_SelectFlightHandler));
    st.vertDrop   = g_hook_vert_drop.Install(fa_engine::FN_CProjectile_StepVerticalDrop, kSigVertDrop, 16, 6, reinterpret_cast<void*>(&Reimpl_CProjectile_StepVerticalDrop));
    st.linVel     = g_hook_lin_vel.Install(fa_engine::FN_CProjectile_StepLinearFixedVel, kSigLinVel, 16, 6, reinterpret_cast<void*>(&Reimpl_CProjectile_StepLinearFixedVel));
    st.splashWave = g_hook_splash_wave.Install(fa_engine::FN_CProjectile_StepSplashWave, kSigSplashWave, 16, 6, reinterpret_cast<void*>(&Reimpl_CProjectile_StepSplashWave));
    st.evalTgt    = g_hook_eval_tgt.Install(fa_engine::FN_CWeaponTurret_EvaluateTargetAmmo, kSigEvalTgt, 16, 5, reinterpret_cast<void*>(&Reimpl_CWeaponTurret_EvaluateTargetAndAmmo));
    st.idleScan   = g_hook_idle_scan.Install(fa_engine::FN_CWeaponTurret_StepIdleOrTrack, kSigIdleScan, 16, 6, reinterpret_cast<void*>(&Reimpl_CWeaponTurret_StepIdleOrTrack));
    st.prioScan   = g_hook_prio_scan.Install(fa_engine::FN_CWeaponTurret_StepReloadCooldown, kSigPrioScan, 16, 6, reinterpret_cast<void*>(&Reimpl_CWeaponTurret_StepReloadCooldown));
    st.aimElAz    = g_hook_aim_el_az.Install(fa_engine::FN_CWeaponTurret_AimElevationAndAzim, kSigAimElAz, 16, 6, reinterpret_cast<void*>(&Reimpl_CWeaponTurret_AimElevationAndAzimuth));

    if (logFn) {
        auto s = [](bool b) -> const char* { return b ? "OK" : "FAIL"; };
        logFn("CombatReimpl: HitSide=%s, DirectHit=%s, ProjHit=%s, TakeDmg=%s, SplashDmg=%s, "
              "AwardXp=%s, AddXp=%s, SelFlight=%s, VertDrop=%s, LinVel=%s, SplashWave=%s, "
              "EvalTgt=%s, IdleScan=%s, PrioScan=%s, AimElAz=%s",
              s(st.hitSide), s(st.directHit), s(st.projHit), s(st.takeDmg), s(st.splashDmg),
              s(st.awardXp), s(st.addXp), s(st.selFlight), s(st.vertDrop), s(st.linVel), s(st.splashWave),
              s(st.evalTgt), s(st.idleScan), s(st.prioScan), s(st.aimElAz));
    }

    return st.hitSide && st.directHit && st.projHit && st.takeDmg && st.splashDmg &&
           st.awardXp && st.addXp && st.selFlight && st.vertDrop && st.linVel && st.splashWave &&
           st.evalTgt && st.idleScan && st.prioScan && st.aimElAz;
}

void RemoveCombatReimplHooks() {
    g_hook_aim_el_az.Uninstall();
    g_hook_prio_scan.Uninstall();
    g_hook_idle_scan.Uninstall();
    g_hook_eval_tgt.Uninstall();
    g_hook_splash_wave.Uninstall();
    g_hook_lin_vel.Uninstall();
    g_hook_vert_drop.Uninstall();
    g_hook_sel_flight.Uninstall();
    g_hook_add_xp.Uninstall();
    g_hook_award_xp.Uninstall();
    g_hook_splash_dmg.Uninstall();
    g_hook_take_dmg.Uninstall();
    g_hook_proj_hit.Uninstall();
    g_hook_direct_hit.Uninstall();
    g_hook_hit_side.Uninstall();
    g_combat_status = CombatReimplStatus{};
}

CombatReimplStatus GetCombatReimplStatus() {
    return g_combat_status;
}

const CombatSymbolEntry* GetCombatReimplSymbols(size_t* outCount) {
    static const CombatSymbolEntry kSymbols[15] = {
        { reinterpret_cast<const void*>(&Reimpl_Armor_ComputeHitSide),                  "Reimpl_Armor_ComputeHitSide" },
        { reinterpret_cast<const void*>(&Reimpl_Armor_ApplyDirectHit),                  "Reimpl_Armor_ApplyDirectHit" },
        { reinterpret_cast<const void*>(&Reimpl_Armor_ApplyProjectileHit),              "Reimpl_Armor_ApplyProjectileHit" },
        { reinterpret_cast<const void*>(&Reimpl_CCombatUnitBase_TakeDamage),            "Reimpl_CCombatUnitBase_TakeDamage" },
        { reinterpret_cast<const void*>(&Reimpl_CCombatUnitBase_TakeSplashDamage),      "Reimpl_CCombatUnitBase_TakeSplashDamage" },
        { reinterpret_cast<const void*>(&Reimpl_CCombatUnitBase_AwardDamageXpAndStats), "Reimpl_CCombatUnitBase_AwardDamageXpAndStats" },
        { reinterpret_cast<const void*>(&Reimpl_CSoldier_AddExperience),                "Reimpl_CSoldier_AddExperience" },
        { reinterpret_cast<const void*>(&Reimpl_CProjectile_SelectFlightHandler),       "Reimpl_CProjectile_SelectFlightHandler" },
        { reinterpret_cast<const void*>(&Reimpl_CProjectile_StepVerticalDrop),          "Reimpl_CProjectile_StepVerticalDrop" },
        { reinterpret_cast<const void*>(&Reimpl_CProjectile_StepLinearFixedVel),        "Reimpl_CProjectile_StepLinearFixedVel" },
        { reinterpret_cast<const void*>(&Reimpl_CProjectile_StepSplashWave),            "Reimpl_CProjectile_StepSplashWave" },
        { reinterpret_cast<const void*>(&Reimpl_CWeaponTurret_EvaluateTargetAndAmmo),   "Reimpl_CWeaponTurret_EvaluateTargetAndAmmo" },
        { reinterpret_cast<const void*>(&Reimpl_CWeaponTurret_StepIdleOrTrack),         "Reimpl_CWeaponTurret_StepIdleOrTrack" },
        { reinterpret_cast<const void*>(&Reimpl_CWeaponTurret_StepReloadCooldown),      "Reimpl_CWeaponTurret_StepReloadCooldown" },
        { reinterpret_cast<const void*>(&Reimpl_CWeaponTurret_AimElevationAndAzimuth),  "Reimpl_CWeaponTurret_AimElevationAndAzimuth" },
    };
    if (outCount != nullptr) {
        *outCount = sizeof(kSymbols) / sizeof(kSymbols[0]);
    }
    return kSymbols;
}

} // namespace fa_reimpl
