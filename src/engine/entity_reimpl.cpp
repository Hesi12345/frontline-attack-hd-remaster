#include "entity_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <string.h>

namespace fa_reimpl {
namespace {

EntityReimplConfig  g_entity_cfg{};
fa_hook::InlineHook g_hook_game_obj_step;
fa_hook::InlineHook g_hook_combat_step;
fa_hook::InlineHook g_hook_combat_per;
fa_hook::InlineHook g_hook_mobile_step;
fa_hook::InlineHook g_hook_proj_step;
fa_hook::InlineHook g_hook_proj_beam;
fa_hook::InlineHook g_hook_mine_step;
fa_hook::InlineHook g_hook_mine_per;

typedef void     (__fastcall* PFN_ThiscallVoid)(void* ecx, void* edx);
typedef int32_t  (__fastcall* PFN_ThiscallRetI32)(void* ecx, void* edx);
typedef uint32_t (__fastcall* PFN_ThiscallRetU32)(void* ecx, void* edx);
typedef uint16_t (__fastcall* PFN_ThiscallRetU16)(void* ecx, void* edx);
typedef uint8_t* (__fastcall* PFN_ThiscallRetPtr)(void* ecx, void* edx);
typedef void     (__fastcall* PFN_ThiscallVoidU32)(void* ecx, void* edx, uint32_t a1);
typedef uint32_t (__fastcall* PFN_ThiscallU32RetU32)(void* ecx, void* edx, uint32_t a1);
typedef void     (__fastcall* PFN_ThiscallVoidPtr)(void* ecx, void* edx, void* a1);
typedef void     (__fastcall* PFN_ThiscallVoid2U32)(void* ecx, void* edx, uint32_t a1, uint32_t a2);
typedef int32_t  (__fastcall* PFN_MineTileMatch)(void* ecx, void* edx, uint32_t x, uint32_t y, uint32_t zLayer);
typedef void     (__fastcall* PFN_RefObjPtrRelease)(void* ecx, void* edx, int32_t freeSelf);
typedef void     (__stdcall*  PFN_EcoVmStepFrame)(void* vm);
typedef void     (__fastcall* PFN_BeamApplyDmg)(void* ecx, void* edx, int32_t dmgA, int32_t dmgB);
typedef void     (__fastcall* PFN_MineDetonate)(void* ecx, void* edx, void* target);

inline void ReleaseEntityRef(void* rawObj) {
    if (rawObj == nullptr) {
        return;
    }
    int32_t* obj = reinterpret_cast<int32_t*>(rawObj);
    const int32_t nextRef = obj[2] - 1;
    obj[2] = nextRef;
    if (nextRef == 0) {
        void** vtbl = *reinterpret_cast<void***>(obj);
        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
            reinterpret_cast<PFN_ThiscallVoid>(vtbl[0x14 / 4])(obj, nullptr);
        }
        reinterpret_cast<PFN_ThiscallVoidU32>(vtbl[0x0C / 4])(obj, nullptr, 1u);
    }
}

} // namespace

uint16_t AdvanceAnimFrameWrap(uint16_t curFrame, uint16_t maxFrames) {
    const uint16_t next = static_cast<uint16_t>(curFrame + 1u);
    const uint16_t lim  = (maxFrames == 0u) ? 1u : maxFrames;
    return (next == lim) ? 0u : next;
}

uint16_t ComputeCombatUnitRegenHp(
    uint16_t curHp,
    uint16_t maxHp,
    int16_t  baseRegen,
    uint16_t statusFlags37,
    uint8_t  crewByteDf)
{
    int16_t delta = baseRegen;
    if ((statusFlags37 & 0x0404u) != 0u) {
        delta = static_cast<int16_t>(static_cast<uint16_t>(crewByteDf & 0x0Fu) * baseRegen);
    }
    const uint16_t next = static_cast<uint16_t>(static_cast<int16_t>(curHp) + delta);
    return (next > maxHp) ? maxHp : next;
}

uint16_t ComputeUnitFowMask(
    bool     alwaysVisible,
    uint16_t ownerOwnMask,
    uint16_t ownerAlliedMask,
    uint16_t tempRevealMask,
    bool     tempRevealActive,
    int8_t   extraPlayerA,
    int8_t   extraPlayerB)
{
    if (alwaysVisible) {
        return 0xFFFFu;
    }
    uint16_t mask = tempRevealActive
        ? static_cast<uint16_t>(tempRevealMask | ownerAlliedMask)
        : ownerAlliedMask;
    mask = static_cast<uint16_t>(mask | ownerOwnMask);
    if (extraPlayerA < 0) {
        if (extraPlayerB >= 0) {
            mask = static_cast<uint16_t>(mask | static_cast<uint16_t>(1u << (static_cast<uint8_t>(extraPlayerB) & 0x1Fu)));
        }
    } else {
        mask = static_cast<uint16_t>(mask | static_cast<uint16_t>(1u << (static_cast<uint8_t>(extraPlayerA) & 0x1Fu)));
    }
    return mask;
}

int32_t ComputeDirectionalArmorDamage(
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

uint16_t ComputeKillExperienceGain(uint32_t hitResult) {
    uint16_t xp = ((hitResult & 2u) != 0u) ? 3u : 0u;
    const uint8_t dmgPart = static_cast<uint8_t>(hitResult >> 8);
    if (dmgPart != 0u) {
        xp = static_cast<uint16_t>(xp + dmgPart);
    }
    return xp;
}

// -----------------------------------------------------------------------------
// 1. CGameObject_StepTick @ 0x00482D40 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CGameObject_StepTick(void* thisPtr, void* /*edx*/, uint32_t /*flags*/) {
    uint8_t* self = reinterpret_cast<uint8_t*>(thisPtr);
    uint16_t* curFramePtr = reinterpret_cast<uint16_t*>(self + 0x40);
    const uint8_t* meshInfo = *reinterpret_cast<const uint8_t* const*>(self + 0x14);
    const uint16_t maxFrames = *reinterpret_cast<const uint16_t*>(meshInfo + 0x18);
    *curFramePtr = AdvanceAnimFrameWrap(*curFramePtr, maxFrames);
    return 1u;
}

// -----------------------------------------------------------------------------
// 2. CWorldEntity_PeriodicTick @ 0x0042DC30 (3 B stub C2 04 00 — referencja C++)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CWorldEntity_PeriodicTick(void* /*thisPtr*/, void* /*edx*/, uint32_t /*force*/) {
}

// -----------------------------------------------------------------------------
// 3. CCombatUnitBase_StepTick @ 0x0042D8F0 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CCombatUnitBase_StepTick(void* thisPtr, void* /*edx*/, uint32_t flags) {
    using namespace fa_engine;
    if (Reimpl_CGameObject_StepTick(thisPtr, nullptr, flags) == 0u) {
        return 0u;
    }

    uint8_t*  selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t* selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**    vtbl      = *reinterpret_cast<void***>(thisPtr);

    void* pendingObj = reinterpret_cast<void*>(selfU32[0x3C]);
    if (pendingObj != nullptr) {
        int32_t* pRef = reinterpret_cast<int32_t*>(pendingObj);
        pRef[2] += 1;
        ReleaseEntityRef(reinterpret_cast<void*>(selfU32[0x3C]));
        selfU32[0x3C] = 0u;
        reinterpret_cast<PFN_ThiscallVoidPtr>(vtbl[0x654 / 4])(thisPtr, nullptr, pendingObj);
        ReleaseEntityRef(pendingObj);
    }

    if (selfBytes[0xE0] == 1u && (selfU32[0x36] & 0x4000u) != 0u) {
        EngineFunc<PFN_ThiscallVoid>(FN_CCombatUnitBase_StepShield)(thisPtr, nullptr);
    }

    if ((EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount) & 0x0Fu) == 0u &&
        (selfBytes[0x04] & 0x10u) != 0u) {
        const uint8_t* parEntry = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
        const int16_t  baseRegen = *reinterpret_cast<const int16_t*>(parEntry + 0x48);
        const uint16_t status37  = *reinterpret_cast<const uint16_t*>(selfBytes + 0xDC);
        const uint8_t  crewDf    = selfBytes[0xDF];
        uint16_t*      hpPtr     = reinterpret_cast<uint16_t*>(selfBytes + 0x4C);
        const uint16_t maxHp     = reinterpret_cast<PFN_ThiscallRetU16>(vtbl[0xE0 / 4])(thisPtr, nullptr);
        *hpPtr = ComputeCombatUnitRegenHp(*hpPtr, maxHp, baseRegen, status37, crewDf);
    }

    for (int32_t i = 0; i < 4; ++i) {
        void* addon = reinterpret_cast<void*>(selfU32[0x20 + i]);
        if (addon != nullptr && (selfU32[0x36] & (0x8000u << static_cast<uint32_t>(i))) != 0u) {
            void** addonVtbl = *reinterpret_cast<void***>(addon);
            reinterpret_cast<PFN_ThiscallU32RetU32>(addonVtbl[0xA4 / 4])(addon, nullptr, flags);
        }
    }

    for (int32_t i = 0; i < 9; ++i) {
        void* subSlot = reinterpret_cast<void*>(selfU32[0x24 + i]);
        if (subSlot != nullptr) {
            void** subVtbl = *reinterpret_cast<void***>(subSlot);
            reinterpret_cast<PFN_ThiscallU32RetU32>(subVtbl[0xA4 / 4])(subSlot, nullptr, flags);
        }
    }

    if ((flags & 1u) != 0u) {
        reinterpret_cast<PFN_ThiscallVoid>(vtbl[0x684 / 4])(thisPtr, nullptr);
    }
    return 1u;
}

// -----------------------------------------------------------------------------
// 4. CCombatUnitBase_PeriodicTick @ 0x0042EFE0 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CCombatUnitBase_PeriodicTick(void* thisPtr, void* /*edx*/, uint32_t /*force*/) {
    using namespace fa_engine;
    uint8_t*       selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    uint32_t*      selfU32   = reinterpret_cast<uint32_t*>(thisPtr);
    void**         vtbl      = *reinterpret_cast<void***>(thisPtr);
    const uint8_t* parEntry  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
    auto           getOwner  = reinterpret_cast<PFN_ThiscallRetPtr>(vtbl[0x94 / 4]);

    const bool alwaysVisible = (parEntry[0x94] & 1u) != 0u;
    uint16_t newVisMask = 0xFFFFu;

    if (!alwaysVisible) {
        bool tempActive = false;
        if (selfU32[0x33] != 0u) {
            const uint32_t expiry = static_cast<uint32_t>(*reinterpret_cast<const uint16_t*>(selfBytes + 0xD0)) + selfU32[0x33];
            if (EngineGlobal<uint32_t>(ADDR_g_WorldSimTickCount) > expiry) {
                selfU32[0x33] = 0u;
            } else {
                tempActive = true;
            }
        }
        const uint8_t* owner = getOwner(thisPtr, nullptr);
        newVisMask = ComputeUnitFowMask(
            false,
            *reinterpret_cast<const uint16_t*>(owner + 0x20),
            *reinterpret_cast<const uint16_t*>(owner + 0x22),
            *reinterpret_cast<const uint16_t*>(selfBytes + 0xD2),
            tempActive,
            static_cast<int8_t>(selfBytes[0xBA]),
            static_cast<int8_t>(selfBytes[0xBB]));
    }

    const uint16_t localMask = EngineGlobal<uint16_t>(ADDR_g_LocalPlayerMask);
    uint16_t* prevVisPtr = reinterpret_cast<uint16_t*>(selfBytes + 0xC0);
    uint16_t* curVisPtr  = reinterpret_cast<uint16_t*>(selfBytes + 0x66);
    if ((*prevVisPtr & localMask) != 0u && (*curVisPtr & localMask) == 0u) {
        reinterpret_cast<PFN_ThiscallVoidU32>(vtbl[0x5B4 / 4])(thisPtr, nullptr, 0u);
    }

    *prevVisPtr = *curVisPtr;
    *curVisPtr  = newVisMask;

    uint16_t* curStealthPtr  = reinterpret_cast<uint16_t*>(selfBytes + 0xC2);
    uint16_t* prevStealthPtr = reinterpret_cast<uint16_t*>(selfBytes + 0xC4);
    *prevStealthPtr = *curStealthPtr;

    if (selfBytes[0x48] == 0u && (parEntry[0x94] & 4u) != 0u) {
        const uint8_t* owner = getOwner(thisPtr, nullptr);
        const uint16_t ownerMask = static_cast<uint16_t>(
            *reinterpret_cast<const uint16_t*>(owner + 0x20) |
            *reinterpret_cast<const uint16_t*>(owner + 0x22));
        *curStealthPtr = static_cast<uint16_t>(*curStealthPtr | static_cast<uint16_t>(~ownerMask));
    } else {
        *curStealthPtr = 0u;
    }

    *reinterpret_cast<uint16_t*>(selfBytes + 0xC8) = *reinterpret_cast<uint16_t*>(selfBytes + 0xC6);
    *reinterpret_cast<uint16_t*>(selfBytes + 0xC6) = 0u;
    *reinterpret_cast<uint16_t*>(selfBytes + 0xDC) = static_cast<uint16_t>(selfBytes[0xDC]) << 8;
}

// -----------------------------------------------------------------------------
// 5. CMobileUnit_StepTick @ 0x0054A0F0 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CMobileUnit_StepTick(void* thisPtr, void* /*edx*/, uint32_t flags) {
    using namespace fa_engine;
    void**    vtbl    = *reinterpret_cast<void***>(thisPtr);
    uint32_t* selfU32 = reinterpret_cast<uint32_t*>(thisPtr);

    if (reinterpret_cast<PFN_ThiscallRetI32>(vtbl[0x6CC / 4])(thisPtr, nullptr) == 0) {
        return 0u;
    }
    if (Reimpl_CCombatUnitBase_StepTick(thisPtr, nullptr, flags) == 0u) {
        return 0u;
    }

    auto checkActive = EngineFunc<PFN_ThiscallRetI32>(FN_CMobileUnit_IsActive180);
    const int32_t orderOk = (checkActive(thisPtr, nullptr) == 0)
        ? reinterpret_cast<PFN_ThiscallRetI32>(vtbl[0x6D4 / 4])(thisPtr, nullptr)
        : reinterpret_cast<PFN_ThiscallRetI32>(vtbl[0x6D0 / 4])(thisPtr, nullptr);
    if (orderOk == 0) {
        return 0u;
    }

    if (checkActive(thisPtr, nullptr) == 0 &&
        EngineFunc<PFN_ThiscallRetI32>(FN_CMobileUnit_IsEcoReady190)(thisPtr, nullptr) == 0) {
        return 1u;
    }

    void* unitEcoVm = reinterpret_cast<void*>(selfU32[0x46]); // offset +0x118
    if (unitEcoVm != nullptr) {
        EngineFunc<PFN_EcoVmStepFrame>(FN_EcoVm_StepFrame)(unitEcoVm);
    }
    return 1u;
}

// -----------------------------------------------------------------------------
// 6. CProjectile_StepTick @ 0x004B56D0 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CProjectile_StepTick(void* thisPtr, void* /*edx*/, uint32_t /*flags*/) {
    uint8_t* self = reinterpret_cast<uint8_t*>(thisPtr);
    auto stepHandler = *reinterpret_cast<PFN_ThiscallVoid*>(self + 0x80);
    stepHandler(thisPtr, nullptr);
    return 1u;
}

// -----------------------------------------------------------------------------
// 7. CProjectile_StepBeamDoT @ 0x004B5B10 (__thiscall, 0 arg, ret)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CProjectile_StepBeamDoT(void* thisPtr, void* /*edx*/) {
    using namespace fa_engine;
    uint8_t* selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t* selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    void**   vtbl      = *reinterpret_cast<void***>(thisPtr);

    const int32_t prevTtl = selfI32[0x1E]; // +0x78
    selfI32[0x1E] = prevTtl - 1;
    if (prevTtl - 1 < 1) {
        void* target = reinterpret_cast<void*>(selfI32[0x32]); // +0xC8
        if (target != nullptr &&
            ((reinterpret_cast<const uint8_t*>(target)[4] & 2u) != 0u) &&
            (selfI32[0x25] < selfI32[0x4A] || selfI32[0x27] < selfI32[0x4B])) {
            int32_t remA = selfI32[0x4A] - selfI32[0x25];
            if (remA < 0) { remA = 0; }
            int32_t remB = selfI32[0x4B] - selfI32[0x27];
            if (remB < 0) { remB = 0; }
            EngineFunc<PFN_BeamApplyDmg>(FN_CProjectile_ApplyBeamDmg)(thisPtr, nullptr, remA, remB);
        }
        reinterpret_cast<PFN_ThiscallVoid2U32>(vtbl[0x34 / 4])(thisPtr, nullptr, 0u, 0u);
        return;
    }

    const int8_t cooldown = static_cast<int8_t>(selfBytes[0x91]);
    if (cooldown == 0) {
        selfBytes[0x91] = 4u;
        void* target = reinterpret_cast<void*>(selfI32[0x32]);
        if (target != nullptr) {
            if ((reinterpret_cast<const uint8_t*>(target)[4] & 2u) == 0u) {
                ReleaseEntityRef(target);
                selfI32[0x32] = 0;
                selfBytes[0x91] = 0xFFu;
                return;
            }
            int32_t tickA = 0;
            if (selfI32[0x25] < selfI32[0x4A]) {
                tickA = selfI32[0x26];
                selfI32[0x25] += tickA;
            }
            int32_t tickB = 0;
            if (selfI32[0x27] < selfI32[0x4B]) {
                tickB = selfI32[0x28];
                selfI32[0x27] += tickB;
            }
            if (tickA > 0 || tickB > 0) {
                EngineFunc<PFN_BeamApplyDmg>(FN_CProjectile_ApplyBeamDmg)(thisPtr, nullptr, tickA, tickB);
            }
        }
    } else {
        selfBytes[0x91] = static_cast<uint8_t>(cooldown - 1);
    }
}

// -----------------------------------------------------------------------------
// 8. CLandMine_StepTick @ 0x004B1B70 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
uint32_t __fastcall Reimpl_CLandMine_StepTick(void* thisPtr, void* /*edx*/, uint32_t flags) {
    using namespace fa_engine;
    if (Reimpl_CGameObject_StepTick(thisPtr, nullptr, flags) == 0u) {
        return 0u;
    }

    uint8_t*  selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    int32_t*  selfI32   = reinterpret_cast<int32_t*>(thisPtr);
    const int32_t prevScan = selfI32[0x1F]; // +0x7C
    selfI32[0x1F] = prevScan - 1;
    if (prevScan >= 1) {
        return 1u;
    }

    selfI32[0x1F] = 6;
    const uint32_t tileX  = selfBytes[0x31];
    const uint32_t tileY  = selfBytes[0x33];
    const uint16_t zLayer = *reinterpret_cast<const uint16_t*>(selfBytes + 0x34) >> 13;
    const uint32_t xyKey  = (tileY << 8) | tileX;

    const uint32_t passWord = reinterpret_cast<const uint32_t*>(ADDR_g_TerrainPassabilityGrid)[xyKey];
    const uint32_t passShift = static_cast<uint32_t>(static_cast<uint8_t>(zLayer * 3u + 12u) & 0x1Fu);
    const uint32_t mineWord = static_cast<uint32_t>(
        reinterpret_cast<const int16_t*>(ADDR_g_MineTriggerGrid)[(static_cast<uint32_t>(zLayer) << 16) | xyKey]);

    if (((passWord >> passShift) & 7u) == 0u && mineWord == 0u) {
        return 1u;
    }

    void** gridCellPtr = reinterpret_cast<void**>(ADDR_g_LevelSpatialGrid) +
        (static_cast<int32_t>(tileY) >> 2) * 0x40 +
        (static_cast<int32_t>(tileX) >> 2);

    void* lastCandidate = nullptr;
    int32_t idx = -1;

    while (true) {
        uint8_t* listObj = reinterpret_cast<uint8_t*>(*gridCellPtr);
        if (listObj == nullptr) {
            break;
        }
        int32_t count = *reinterpret_cast<int32_t*>(listObj + 8);
        if (count <= idx) {
            break;
        }
        idx += 1;

        while (true) {
            if (count <= idx) {
                ReleaseEntityRef(lastCandidate);
                return 1u;
            }
            void** arr = *reinterpret_cast<void***>(listObj + 4);
            if ((reinterpret_cast<const uint8_t*>(arr[idx])[4] & 1u) != 0u) {
                break;
            }
            const int32_t tailCount = (count - idx) - 1;
            EngineFunc<PFN_RefObjPtrRelease>(FN_RefObjPtr_DeletingDtor)(&arr[idx], nullptr, 0);
            if (tailCount > 0) {
                void** curArr = *reinterpret_cast<void***>(listObj + 4);
                memmove(&curArr[idx], &curArr[idx + 1], static_cast<size_t>(tailCount) * sizeof(void*));
            }
            *reinterpret_cast<int32_t*>(listObj + 8) -= 1;
            listObj = reinterpret_cast<uint8_t*>(*gridCellPtr);
            count   = *reinterpret_cast<int32_t*>(listObj + 8);
        }

        void* gridElem = (*reinterpret_cast<void***>(listObj + 4))[idx];
        void** elemVtbl = *reinterpret_cast<void***>(gridElem);
        void* candidate = reinterpret_cast<PFN_ThiscallRetPtr>(elemVtbl[0x5C / 4])(gridElem, nullptr);
        if (candidate != nullptr) {
            reinterpret_cast<int32_t*>(candidate)[2] += 1;
        }
        ReleaseEntityRef(lastCandidate);
        lastCandidate = candidate;

        void** candVtbl = *reinterpret_cast<void***>(candidate);
        if (reinterpret_cast<PFN_ThiscallRetI32>(candVtbl[0x558 / 4])(candidate, nullptr) == 0) {
            continue;
        }
        if (reinterpret_cast<PFN_ThiscallRetI32>(candVtbl[0xBC / 4])(candidate, nullptr) != 0 &&
            reinterpret_cast<PFN_ThiscallRetI32>(candVtbl[0xC0 / 4])(candidate, nullptr) == 0) {
            continue;
        }

        const uint8_t* mineOwner = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x78);
        const uint8_t* candOwner = reinterpret_cast<PFN_ThiscallRetPtr>(candVtbl[0x94 / 4])(candidate, nullptr);
        if (candOwner == nullptr) {
            continue;
        }
        const uint16_t enemyMask = *reinterpret_cast<const uint16_t*>(*reinterpret_cast<const uint8_t* const*>(mineOwner + 8) + 0x48);
        const uint16_t candMask  = *reinterpret_cast<const uint16_t*>(*reinterpret_cast<const uint8_t* const*>(candOwner + 8) + 0x30);
        if ((enemyMask & candMask) == 0u) {
            continue;
        }

        const uint8_t* candBytes = reinterpret_cast<const uint8_t*>(candidate);
        bool tileHit = false;
        if ((candBytes[0x64] & 1u) != 0u) {
            const uint32_t cx = *reinterpret_cast<const uint16_t*>(candBytes + 0x30) >> 8;
            const uint32_t cy = *reinterpret_cast<const uint16_t*>(candBytes + 0x32) >> 8;
            const uint16_t cz = *reinterpret_cast<const uint16_t*>(candBytes + 0x34) >> 13;
            tileHit = (cx == tileX && cy == tileY && cz == zLayer);
        } else {
            tileHit = (reinterpret_cast<PFN_MineTileMatch>(candVtbl[0x540 / 4])(
                candidate, nullptr, tileX, tileY, zLayer) != 0);
        }
        if (!tileHit) {
            continue;
        }

        const uint32_t candParClass = *reinterpret_cast<const uint32_t*>(
            *reinterpret_cast<const uint8_t* const*>(candBytes + 0x10) + 0x98);
        const uint32_t candType = reinterpret_cast<PFN_ThiscallRetU32>(candVtbl[0])(candidate, nullptr);
        const uint8_t* minePar  = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x10);
        const uint32_t mineTrigMask = *reinterpret_cast<const uint32_t*>(minePar + 0x9C);

        bool shouldDetonate = false;
        if ((candType & 0x00010101u) == 0x00010101u) {
            shouldDetonate = ((mineTrigMask & 1u) != 0u);
        } else if (candParClass != 0u && candParClass != 3u) {
            const uint32_t wantBit = ((candType & 0x20500101u) == 0x20500101u) ? 2u : 1u;
            shouldDetonate = ((mineTrigMask & wantBit) != 0u);
        }

        if (shouldDetonate) {
            EngineFunc<PFN_MineDetonate>(FN_CLandMine_Detonate)(thisPtr, nullptr, candidate);
            ReleaseEntityRef(candidate);
            return 0u;
        }
    }

    ReleaseEntityRef(lastCandidate);
    return 1u;
}

// -----------------------------------------------------------------------------
// 9. CLandMine_PeriodicTick @ 0x004B2050 (__thiscall, 1 arg, ret 4)
// -----------------------------------------------------------------------------
void __fastcall Reimpl_CLandMine_PeriodicTick(void* thisPtr, void* /*edx*/, uint32_t /*force*/) {
    using namespace fa_engine;
    uint8_t*  selfBytes = reinterpret_cast<uint8_t*>(thisPtr);
    void**    vtbl      = *reinterpret_cast<void***>(thisPtr);
    uint16_t* prevVis   = reinterpret_cast<uint16_t*>(selfBytes + 0x80);
    uint16_t* curVis    = reinterpret_cast<uint16_t*>(selfBytes + 0x66);
    const uint16_t localMask = EngineGlobal<uint16_t>(ADDR_g_LocalPlayerMask);

    if ((*prevVis & localMask) != 0u && (*curVis & localMask) == 0u) {
        reinterpret_cast<PFN_ThiscallVoidU32>(vtbl[0x5B4 / 4])(thisPtr, nullptr, 0u);
    }

    *prevVis = *curVis;
    const uint8_t* owner = *reinterpret_cast<const uint8_t* const*>(selfBytes + 0x78);
    *curVis = static_cast<uint16_t>(
        *reinterpret_cast<const uint16_t*>(owner + 0x20) |
        *reinterpret_cast<const uint16_t*>(owner + 0x22));
}

bool InstallEntityReimplHooks(const EntityReimplConfig& cfg, EntityLogFn logFn) {
    g_entity_cfg = cfg;
    if (!cfg.reimplEntitySubsystems) {
        return false;
    }

    static const uint8_t kSigGameObjStep[16] = {
        0x8B, 0x41, 0x14, 0x66, 0xFF, 0x41, 0x40, 0x66,
        0x8B, 0x51, 0x40, 0x66, 0x8B, 0x40, 0x18, 0x66
    };
    static const uint8_t kSigCombatStep[16] = {
        0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x56, 0x50,
        0x8B, 0xF1, 0xE8, 0x41, 0x54, 0x05, 0x00, 0x85
    };
    static const uint8_t kSigCombatPer[16] = {
        0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x46, 0x10, 0xF6,
        0x80, 0x94, 0x00, 0x00, 0x00, 0x01, 0x74, 0x07
    };
    static const uint8_t kSigMobileStep[16] = {
        0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x8B, 0x06,
        0xFF, 0x90, 0xCC, 0x06, 0x00, 0x00, 0x85, 0xC0
    };
    static const uint8_t kSigProjStep[16] = {
        0xFF, 0x91, 0x80, 0x00, 0x00, 0x00, 0xB8, 0x01,
        0x00, 0x00, 0x00, 0xC2, 0x04, 0x00, 0x90, 0x90
    };
    static const uint8_t kSigProjBeam[16] = {
        0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x56, 0x78, 0x4A,
        0x8B, 0xC2, 0x89, 0x56, 0x78, 0x85, 0xC0, 0x7F
    };
    static const uint8_t kSigMineStep[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0x8B, 0x45,
        0x08, 0x53, 0x56, 0x57, 0x8B, 0xF1, 0x50, 0x89
    };
    static const uint8_t kSigMinePer[16] = {
        0x66, 0xA1, 0xD0, 0x11, 0xB2, 0x00, 0x56, 0x8B,
        0xF1, 0x66, 0x85, 0x86, 0x80, 0x00, 0x00, 0x00
    };

    const bool okGameObj = g_hook_game_obj_step.Install(
        fa_engine::FN_CGameObject_StepTick, kSigGameObjStep, sizeof(kSigGameObjStep), 7,
        reinterpret_cast<void*>(&Reimpl_CGameObject_StepTick));
    const bool okCombatStep = g_hook_combat_step.Install(
        fa_engine::FN_CCombatUnitBase_StepTick, kSigCombatStep, sizeof(kSigCombatStep), 6,
        reinterpret_cast<void*>(&Reimpl_CCombatUnitBase_StepTick));
    const bool okCombatPer = g_hook_combat_per.Install(
        fa_engine::FN_CCombatUnitBase_PeriodicTick, kSigCombatPer, sizeof(kSigCombatPer), 7,
        reinterpret_cast<void*>(&Reimpl_CCombatUnitBase_PeriodicTick));
    const bool okMobileStep = g_hook_mobile_step.Install(
        fa_engine::FN_CMobileUnit_StepTick, kSigMobileStep, sizeof(kSigMobileStep), 6,
        reinterpret_cast<void*>(&Reimpl_CMobileUnit_StepTick));
    const bool okProjStep = g_hook_proj_step.Install(
        fa_engine::FN_CProjectile_StepTick, kSigProjStep, sizeof(kSigProjStep), 6,
        reinterpret_cast<void*>(&Reimpl_CProjectile_StepTick));
    const bool okProjBeam = g_hook_proj_beam.Install(
        fa_engine::FN_CProjectile_StepBeamDoT, kSigProjBeam, sizeof(kSigProjBeam), 7,
        reinterpret_cast<void*>(&Reimpl_CProjectile_StepBeamDoT));
    const bool okMineStep = g_hook_mine_step.Install(
        fa_engine::FN_CLandMine_StepTick, kSigMineStep, sizeof(kSigMineStep), 6,
        reinterpret_cast<void*>(&Reimpl_CLandMine_StepTick));
    const bool okMinePer = g_hook_mine_per.Install(
        fa_engine::FN_CLandMine_PeriodicTick, kSigMinePer, sizeof(kSigMinePer), 6,
        reinterpret_cast<void*>(&Reimpl_CLandMine_PeriodicTick));

    if (logFn) {
        // CWorldEntity_PeriodicTick (0x0042DC30) ma zaledwie 3 B (C2 04 00) — pominiety bezpiecznie
        logFn("EntityReimpl: GameObj=%s, WorldEntPer=SKIP(3B), CombatStep=%s, CombatPer=%s, "
              "MobileStep=%s, ProjStep=%s, ProjBeam=%s, MineStep=%s, MinePer=%s",
              okGameObj ? "OK" : "FAILED",
              okCombatStep ? "OK" : "FAILED",
              okCombatPer ? "OK" : "FAILED",
              okMobileStep ? "OK" : "FAILED",
              okProjStep ? "OK" : "FAILED",
              okProjBeam ? "OK" : "FAILED",
              okMineStep ? "OK" : "FAILED",
              okMinePer ? "OK" : "FAILED");
    }

    return okGameObj && okCombatStep && okCombatPer && okMobileStep &&
           okProjStep && okProjBeam && okMineStep && okMinePer;
}

void UninstallEntityReimplHooks() {
    g_hook_mine_per.Uninstall();
    g_hook_mine_step.Uninstall();
    g_hook_proj_beam.Uninstall();
    g_hook_proj_step.Uninstall();
    g_hook_mobile_step.Uninstall();
    g_hook_combat_per.Uninstall();
    g_hook_combat_step.Uninstall();
    g_hook_game_obj_step.Uninstall();
}

} // namespace fa_reimpl
