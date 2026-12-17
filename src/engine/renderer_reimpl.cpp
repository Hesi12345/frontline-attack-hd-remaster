#include "renderer_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include "speed_hud.h"
#include <math.h>
#include <stddef.h>

namespace fa_reimpl {
namespace {

RendererConfig      g_renderer_cfg{};
fa_hook::InlineHook g_hook_frame_render;
fa_hook::InlineHook g_hook_details_level;

struct LodFloatState {
    bool  initialized = false;
    float baseValue   = 0.0f;
    float lastApplied = 0.0f;
};

LodFloatState g_lod1_state{};
LodFloatState g_lod2_state{};
LodFloatState g_mesh_min_state{};
LodFloatState g_mesh_mid_state{};
LodFloatState g_mesh_max_state{};
LodFloatState g_rfog_min_state{};
LodFloatState g_rfog_dist_state{};
LodFloatState g_rfog_max_state{};

constexpr float kForcedMaxLodDistSq = 1.0e9f;

void ApplyLodFloatNonCompounding(uintptr_t addr, LodFloatState& st, float newValue, bool active) {
    if (!active) {
        return;
    }
    float* ptr = reinterpret_cast<float*>(addr);
    const float cur = *ptr;
    if (!st.initialized || fabsf(cur - st.lastApplied) > 1e-3f) {
        st.baseValue   = cur;
        st.initialized = true;
    }
    st.lastApplied = newValue;
    *ptr           = newValue;
}

void ApplyMeshLodAndDrawDistOverrides() {
    using namespace fa_engine;
    const float zoom = g_renderer_cfg.maxZoomScale;

    if (g_renderer_cfg.forceMaxMeshLod) {
        ApplyLodFloatNonCompounding(ADDR_g_MeshLod1DistSq, g_lod1_state, kForcedMaxLodDistSq, true);
        ApplyLodFloatNonCompounding(ADDR_g_MeshLod2DistSq, g_lod2_state, kForcedMaxLodDistSq, true);
    } else if (g_renderer_cfg.scaleMeshDrawDist && zoom > 1.0f && !isnan(zoom)) {
        const float cur1 = EngineGlobal<float>(ADDR_g_MeshLod1DistSq);
        const float cur2 = EngineGlobal<float>(ADDR_g_MeshLod2DistSq);
        if (!g_lod1_state.initialized || fabsf(cur1 - g_lod1_state.lastApplied) > 1e-3f) {
            g_lod1_state.baseValue   = cur1;
            g_lod1_state.initialized = true;
        }
        if (!g_lod2_state.initialized || fabsf(cur2 - g_lod2_state.lastApplied) > 1e-3f) {
            g_lod2_state.baseValue   = cur2;
            g_lod2_state.initialized = true;
        }
        float out1 = 0.0f, out2 = 0.0f;
        ComputeEffectiveMeshLodDistSq(
            g_lod1_state.baseValue, g_lod2_state.baseValue,
            false, zoom, true, out1, out2);
        g_lod1_state.lastApplied = out1;
        g_lod2_state.lastApplied = out2;
        EngineGlobal<float>(ADDR_g_MeshLod1DistSq) = out1;
        EngineGlobal<float>(ADDR_g_MeshLod2DistSq) = out2;
    }

    if (g_renderer_cfg.scaleMeshDrawDist && zoom > 1.0f && !isnan(zoom)) {
        auto scaleAddr = [zoom](uintptr_t addr, LodFloatState& st) {
            float* ptr = reinterpret_cast<float*>(addr);
            const float cur = *ptr;
            if (!st.initialized || fabsf(cur - st.lastApplied) > 1e-3f) {
                st.baseValue   = cur;
                st.initialized = true;
            }
            const float scaled = ComputeScaledMeshDrawDist(st.baseValue, zoom, true);
            st.lastApplied     = scaled;
            *ptr               = scaled;
        };

        scaleAddr(ADDR_g_MeshMinDrawDist, g_mesh_min_state);
        scaleAddr(ADDR_g_MeshMidDrawDist, g_mesh_mid_state);
        scaleAddr(ADDR_g_MeshMaxDrawDist, g_mesh_max_state);

        if (!g_renderer_cfg.scaleFogWithZoom) {
            scaleAddr(ADDR_g_FogDrawDistMin, g_rfog_min_state);
            scaleAddr(ADDR_g_FogDrawDist, g_rfog_dist_state);
            scaleAddr(ADDR_g_FogDrawDistMax, g_rfog_max_state);
        }
    }
}

void __cdecl Hook_Game_SetDetailsLevel(int level) {
    typedef void (__cdecl* PFN_SetDetailsLevel)(int);
    auto orig = g_hook_details_level.Trampoline<PFN_SetDetailsLevel>();
    if (orig) {
        orig(level);
    }
    ApplyMeshLodAndDrawDistOverrides();
}

// Konwencje wywolan funkcji uzywanych przez Frame_Render (0x007B47D0),
// zweryfikowane bezposrednio na kodzie maszynowym bin/FA.ex2.
typedef int      (__cdecl*    PFN_IntVoid)(void);
typedef void     (__cdecl*    PFN_VoidVoid)(void);
typedef void     (__cdecl*    PFN_VoidInt)(int a1);
typedef int      (__cdecl*    PFN_IntInt)(int a1);
typedef void     (__cdecl*    PFN_VoidIntInt)(int a1, int a2);
typedef void*    (__cdecl*    PFN_AllocSurface)(int w, int h, int fmt, int a4, int a5, int a6);
typedef void*    (__cdecl*    PFN_TexLoadFromVFS)(void* namePtr, int a2, int a3);
typedef int*     (__cdecl*    PFN_RenderStateCreate)(void* namePtr, int a2);
typedef void     (__cdecl*    PFN_CameraGetEyePos)(float* x, float* y, float* z);
typedef void     (__cdecl*    PFN_CameraSetFollow)(float x, float y, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7);
typedef void     (__cdecl*    PFN_RenderObjUpdate)(int* obj);
typedef void     (__cdecl*    PFN_RenderInitPass)(int** outObj);
typedef void     (__cdecl*    PFN_HudDrawText)(int x, int y, const char* text);
typedef int      (__cdecl*    PFN_Sprintf)(char* buf, const char* fmt, ...);
typedef uint64_t (__cdecl*    PFN_ReadTSC)(void);
typedef void     (__cdecl*    PFN_AdjustDrawDist)(float delta);

typedef int      (__cdecl*    PFN_BeginSceneWrap)(float* vec4, int flag);
typedef void     (__cdecl*    PFN_EndSceneWrap)(int flag);
typedef void     (__cdecl*    PFN_SetShaderConstVec)(float* vec4);
typedef void     (__cdecl*    PFN_DrawQuad10)(float x1, float x2, float y1, float y2,
                                             uint32_t u1, uint32_t v1, uint32_t u2, uint32_t v2,
                                             uint32_t color, uint32_t zBits);

// 6 funkcji __thiscall wywolywanych z Frame_Render:
typedef int  (__fastcall* PFN_HudCtrl_GetStateFlag8)(void* ecx, void* edx);
typedef void (__fastcall* PFN_Surface_SetState)(void* ecx, void* edx, uint32_t a1, uint32_t a2, uint32_t a3);
typedef void (__fastcall* PFN_Surface_Commit)(void* ecx, void* edx);
typedef void (__fastcall* PFN_StateObj_Release)(void* ecx, void* edx);
typedef void (__fastcall* PFN_Overlay3D_Pass)(void* ecx, void* edx, int a1);
typedef void (__fastcall* PFN_Overlay3D_Flush)(void* ecx, void* edx);
typedef void (__fastcall* PFN_RefObj_PreDestroy)(void* ecx, void* edx);
typedef void (__fastcall* PFN_RefObj_DeletingDtor)(void* ecx, void* edx, int freeMem);
typedef void (__stdcall*  PFN_RenderTarget_Bind)(void* self, uint32_t a1, uint32_t a2, uint32_t a3);

constexpr float kLowFpsFrameSecThreshold  = 0.083333336f; // 1.0 / 12.0 s (< 12 FPS)
constexpr float kHighFpsFrameSecThreshold = 0.055555556f; // 1.0 / 18.0 s (> 18 FPS)
constexpr float kFrameWindowInitMin       = 10000.0f;
constexpr float kLowFpsDrawDistScale      = -25.0f;
constexpr float kHighFpsDrawDistStep      = 0.25f;

inline void ReleaseRenderRefObj(int32_t* obj) {
    if (obj == nullptr) {
        return;
    }
    const int32_t prevRef = obj[2];
    obj[2] = prevRef - 1;
    if (prevRef - 1 == 0) {
        auto* vtbl = *reinterpret_cast<void***>(obj);
        if ((reinterpret_cast<const uint8_t*>(obj + 1)[0] & 1u) != 0u) {
            auto preDestroy = reinterpret_cast<PFN_RefObj_PreDestroy>(vtbl[0x14 / 4]);
            preDestroy(obj, nullptr);
        }
        auto dtor = reinterpret_cast<PFN_RefObj_DeletingDtor>(vtbl[0x0C / 4]);
        dtor(obj, nullptr, 1);
    }
}

inline void ClearSurfaceGridSlots() {
    using namespace fa_engine;
    auto& d1 = EngineGlobal<int32_t>(0x011031D4);
    if (d1 > 0) {
        d1 = 0;
    }
    for (uintptr_t addr = 0x011030D0; addr < 0x011031C0; addr += 20) {
        auto& val = EngineGlobal<int32_t>(addr);
        if (val > 0) {
            val = 0;
        }
    }
    auto& d2 = EngineGlobal<int32_t>(0x011031C0);
    if (d2 > 0) {
        d2 = 0;
    }
}

} // namespace

AdaptiveDrawDistResult UpdateFrameTimeRingAndAdaptiveDrawDist(
    FrameTimeRingState& ring,
    uint64_t elapsedTsc,
    uint32_t cpuTicksPerMs,
    int32_t  gameState,
    int32_t  drawDistLock,
    bool     disableAdaptiveDrawDist)
{
    AdaptiveDrawDistResult out{};

    const int32_t writeSlot = ring.tail;
    ring.tail = (ring.tail + 1) & 3;
    const float denom = static_cast<float>(cpuTicksPerMs) * 1000.0f;
    out.frameSeconds = (denom > 0.0f)
        ? (static_cast<float>(elapsedTsc) / denom)
        : 0.0f;
    ring.samples[writeSlot] = out.frameSeconds;

    float minSec = kFrameWindowInitMin;
    const int32_t count = ((ring.tail - ring.head) + 4) & 3;
    if (count == 3) {
        out.evaluatedWindow = true;
        for (int i = 0; i < 3; ++i) {
            const int32_t idx = (ring.head + i) & 3;
            if (ring.samples[idx] < minSec) {
                minSec = ring.samples[idx];
            }
        }
        ring.head = (ring.head + 1) & 3;
    }
    out.windowMinSeconds = minSec;

    if (!disableAdaptiveDrawDist && gameState != 4) {
        if (kLowFpsFrameSecThreshold < minSec) {
            out.shouldAdjust = true;
            out.adjustDelta  = minSec * kLowFpsDrawDistScale;
        } else if ((minSec < kHighFpsFrameSecThreshold) && (drawDistLock == 0)) {
            out.shouldAdjust = true;
            out.adjustDelta  = kHighFpsDrawDistStep;
        }
    }

    return out;
}

void ComputeEffectiveMeshLodDistSq(
    float  baseLod1Sq,
    float  baseLod2Sq,
    bool   forceMaxLod,
    float  zoomScale,
    bool   scaleDrawDist,
    float& outLod1Sq,
    float& outLod2Sq)
{
    if (forceMaxLod) {
        outLod1Sq = kForcedMaxLodDistSq;
        outLod2Sq = kForcedMaxLodDistSq;
        return;
    }
    if (scaleDrawDist && zoomScale > 1.0f && !isnan(zoomScale)) {
        const float sq = zoomScale * zoomScale;
        outLod1Sq = baseLod1Sq * sq;
        outLod2Sq = baseLod2Sq * sq;
        return;
    }
    outLod1Sq = baseLod1Sq;
    outLod2Sq = baseLod2Sq;
}

float ComputeScaledMeshDrawDist(float baseDist, float zoomScale, bool scaleDrawDist) {
    if (scaleDrawDist && zoomScale > 1.0f && !isnan(zoomScale)) {
        return baseDist * zoomScale;
    }
    return baseDist;
}

void __cdecl Reimpl_Frame_Render(int param_1) {
    using namespace fa_engine;

    const HWND mainWnd = EngineGlobal<HWND>(ADDR_g_hMainWnd);
    if (EngineGlobal<int32_t>(ADDR_g_IsRendererReady) == 0 || GetForegroundWindow() != mainWnd) {
        return;
    }

    ApplyMeshLodAndDrawDistOverrides();

    EngineGlobal<uint32_t>(0x00B68C94) = 0;
    auto readTsc = EngineFunc<PFN_ReadTSC>(FN_Timer_ReadTSC);
    uint64_t frameTsc = readTsc();

    auto beginScene     = EngineGlobal<PFN_BeginSceneWrap>(0x00B6A13C);
    auto endScene       = EngineGlobal<PFN_EndSceneWrap>(0x00B6A140);
    auto presentFrame   = EngineGlobal<PFN_VoidVoid>(0x00B6A1B0);
    auto drawQuadA      = EngineGlobal<PFN_DrawQuad10>(0x00B69F48);
    auto drawQuadB      = EngineGlobal<PFN_DrawQuad10>(0x00B69FF4);
    auto rstate20       = EngineGlobal<PFN_VoidVoid>(0x00B6A120);
    auto rstate24       = EngineGlobal<PFN_VoidVoid>(0x00B6A124);
    auto rstate2C       = EngineGlobal<PFN_VoidInt>(0x00B6A12C);
    auto rstate30       = EngineGlobal<PFN_VoidInt>(0x00B6A130);
    auto rstate34       = EngineGlobal<PFN_VoidInt>(0x00B6A134);
    auto rstate38       = EngineGlobal<PFN_VoidInt>(0x00B6A138);
    auto rstate54       = EngineGlobal<PFN_VoidInt>(0x00B6A154);
    auto rstate74       = EngineGlobal<PFN_VoidIntInt>(0x00B6A174);
    auto setShaderVec84 = EngineGlobal<PFN_SetShaderConstVec>(0x00B6A184);

    if (EngineGlobal<int32_t>(0x01103684) == 0) {
        if (param_1 == 0) {
            const int isPaused = EngineFunc<PFN_IntVoid>(FN_Simulation_IsPaused)();
            EngineGlobal<uint32_t>(0x00B7D9B0) = (isPaused == 0) ? 1u : 0u;
        }

        const int32_t activeCam = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
        float lightVec[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        const int32_t camLimit = EngineGlobal<int32_t>(0x00B69BBC);
        if (activeCam >= 0 && camLimit >= 0) {
            for (int32_t i = 0; i <= camLimit; ++i) {
                if (i == activeCam) {
                    continue;
                }
                const int32_t slotIdx = (i == camLimit) ? activeCam : i;
                if (EngineFunc<PFN_IntInt>(0x006DD150)(slotIdx) != 0) {
                    EngineFunc<PFN_VoidVoid>(0x007ABE80)();
                    if (EngineGlobal<int32_t>(ADDR_g_GameState) < 4 &&
                        EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex) >= 0 &&
                        EngineFunc<PFN_IntVoid>(0x006F6FB0)() == 2) {
                        lightVec[0] = EngineGlobal<float>(0x0110361C);
                        lightVec[1] = EngineGlobal<float>(0x01103620);
                        lightVec[2] = EngineGlobal<float>(0x01103624);
                        lightVec[3] = 1.0f;
                    } else {
                        lightVec[0] = 0.0f;
                        lightVec[1] = 0.0f;
                        lightVec[2] = 0.0f;
                    }
                    EngineFunc<PFN_IntInt>(0x006DD150)(activeCam);
                    break;
                }
            }
        }

        EngineFunc<PFN_VoidVoid>(0x006E11A0)();
        const float lightScale = EngineGlobal<float>(0x00B6A0DC);
        lightVec[0] *= lightScale;
        lightVec[1] *= lightScale;
        lightVec[2] *= lightScale;
        lightVec[3] = 1.0f;
        EngineGlobal<int32_t>(0x00B6A0E8) += 1;

        if (beginScene(lightVec, 1) != 0) {
            EngineFunc<PFN_VoidInt>(0x006E10D0)(1);
            if (EngineGlobal<int32_t>(ADDR_g_GameState) == 5) {
                EngineFunc<PFN_VoidInt>(0x004782A0)(4);
            }
            EngineFunc<PFN_VoidVoid>(0x007B7B30)();
            EngineFunc<PFN_VoidVoid>(0x006CD0E0)();
            EngineFunc<PFN_VoidVoid>(0x006E0EA0)();
            EngineGlobal<int32_t>(0x00B69F4C) = 0;
            EngineGlobal<int32_t>(0x00B6A0BC) += 1;

            int32_t* renderObj = nullptr;
            const int32_t mouseX = EngineGlobal<int32_t>(ADDR_g_MousePosX_Fixed8) / 8;
            const int32_t mouseY = EngineGlobal<int32_t>(ADDR_g_MousePosY_Fixed8) / 8;
            EngineGlobal<float>(0x00B69400) = static_cast<float>(mouseX);
            float mouseYf = static_cast<float>(mouseY);
            if (0.0f < EngineGlobal<float>(ADDR_g_NegHalfWidthF)) {
                mouseYf = EngineGlobal<float>(ADDR_g_ScreenHeightF) - mouseYf;
            }
            EngineGlobal<float>(0x00B693FC) = mouseYf;

            const uint8_t sceneMode = EngineGlobal<uint8_t>(0x0085C0BC);
            if (sceneMode == 0x14u) {
                for (uintptr_t a = 0x00B6A044; a <= 0x00B6A070; a += 4) {
                    EngineGlobal<uint32_t>(a) = 0x3F800000u;
                }
            } else if (sceneMode == 0x30u) {
                const uint32_t fillVal = EngineGlobal<uint32_t>(0x0085C0C4);
                for (uintptr_t a = 0x00B6A014; a <= 0x00B6A070; a += 4) {
                    EngineGlobal<uint32_t>(a) = fillVal;
                }
            }

            if (EngineGlobal<int32_t>(ADDR_g_GameState) < 4 && EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex) >= 0) {
                void* hudCtrl = EngineGlobal<void*>(ADDR_g_pTooltipOrHudCtrl);
                if (hudCtrl != nullptr) {
                    const int res8 = EngineFunc<PFN_HudCtrl_GetStateFlag8>(FN_Level_GetFollowUnitCtrl)(hudCtrl, nullptr);
                    if (res8 != 0) {
                        EngineGlobal<uint32_t>(0x01103580) = *reinterpret_cast<uint32_t*>(
                            *reinterpret_cast<uintptr_t*>(static_cast<uintptr_t>(res8) + 8) + 0x38);
                    }
                }

                int32_t firstPass = 1;
                const int32_t primaryCam = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);
                const int32_t totalCams  = EngineGlobal<int32_t>(0x00B69BBC);
                RECT camRect{};

                for (int32_t camIdx = 0; camIdx <= totalCams; ++camIdx) {
                    if (camIdx == primaryCam) {
                        continue;
                    }
                    const int32_t slotIdx = (camIdx == totalCams) ? primaryCam : camIdx;
                    if (EngineFunc<PFN_IntInt>(0x006DD150)(slotIdx) == 0) {
                        continue;
                    }

                    EngineGlobal<int32_t>(0x00B69F50) = 0;
                    EngineGlobal<int32_t>(0x00B6A0E8) += 1;
                    EngineFunc<PFN_VoidVoid>(0x007ABE80)();
                    EngineFunc<PFN_IntVoid>(0x00755C80)();

                    camRect.left   = EngineGlobal<LONG>(0x00B69B74);
                    camRect.top    = EngineGlobal<LONG>(0x00B69B78);
                    camRect.right  = EngineGlobal<LONG>(0x00B69B7C);
                    camRect.bottom = EngineGlobal<LONG>(0x00B69B80);

                    float testY = EngineGlobal<float>(0x00B693FC);
                    if (0.0f < EngineGlobal<float>(ADDR_g_NegHalfWidthF)) {
                        testY = EngineGlobal<float>(ADDR_g_ScreenHeightF) - testY;
                    }
                    POINT pt{};
                    pt.y = static_cast<LONG>(testY);
                    pt.x = static_cast<LONG>(EngineGlobal<float>(0x00B69400));
                    if (PtInRect(&camRect, pt) == 0) {
                        EngineGlobal<int32_t>(0x0110365C) = 0;
                        EngineFunc<PFN_VoidVoid>(0x006F60B0)();
                    } else {
                        EngineFunc<PFN_VoidVoid>(0x006F6080)();
                        EngineGlobal<int32_t>(0x0110365C) = 1;
                    }
                    EngineFunc<PFN_IntVoid>(0x006F6FB0)();

                    const float vpScale = EngineGlobal<float>(0x00B6A0DC);
                    float vpLight[4] = {
                        EngineGlobal<float>(0x0110361C) * vpScale,
                        EngineGlobal<float>(0x01103620) * vpScale,
                        EngineGlobal<float>(0x01103624) * vpScale,
                        1.0f
                    };
                    setShaderVec84(vpLight);

                    EngineGlobal<uint32_t>(0x0084BEC8) = 0xFFFFFFFEu;
                    EngineGlobal<uint32_t>(0x0084BED0) = 0xFFFFFFFEu;
                    EngineGlobal<uint32_t>(0x0084BEC4) = 0xFFFFFFFFu;
                    EngineGlobal<uint32_t>(0x0084BECC) = 0xFFFFFFFFu;

                    const uintptr_t camSlotsBase = EngineGlobal<uintptr_t>(ADDR_g_CamSlotsPtr);
                    const uintptr_t camMetaBase  = EngineGlobal<uintptr_t>(0x00B69BB8);
                    const int32_t camSlotId = *reinterpret_cast<int32_t*>(
                        camMetaBase + 0x30 + EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex) * 0x48);
                    const uintptr_t camObj = camSlotsBase + static_cast<uintptr_t>(camSlotId) * 0xD0;
                    const float shakeAmp = *reinterpret_cast<float*>(camObj + 0xC0);

                    if (0.0f < shakeAmp &&
                        EngineFunc<PFN_IntVoid>(FN_Simulation_IsPaused)() == 0 &&
                        *reinterpret_cast<int32_t*>(camObj + 0xB8) == 0) {
                        EngineFunc<PFN_VoidInt>(0x006DE130)(EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex));
                        const float curTgtX = EngineGlobal<float>(ADDR_g_CameraTargetX);
                        const float curTgtY = EngineGlobal<float>(ADDR_g_CameraTargetY);
                        const float shakeAmp2 = *reinterpret_cast<float*>(camObj + 0xC0);

                        auto rnd = EngineFunc<PFN_IntVoid>(0x007F4A52);
                        int32_t r1 = rnd() & static_cast<int32_t>(0x800000FFu);
                        if (r1 < 0) {
                            r1 = ((r1 - 1) | static_cast<int32_t>(0xFFFFFF00u)) + 1;
                        }
                        const float dy = static_cast<float>(0x80 - r1) * shakeAmp2 * 0.00043402778f + curTgtY;

                        int32_t r2 = rnd() & static_cast<int32_t>(0x800000FFu);
                        if (r2 < 0) {
                            r2 = ((r2 - 1) | static_cast<int32_t>(0xFFFFFF00u)) + 1;
                        }
                        const float dx = static_cast<float>(0x80 - r2) * shakeAmp2 * 0.00043402778f + curTgtX;

                        EngineFunc<PFN_CameraSetFollow>(FN_Camera_SetFollowTarget)(
                            dx, dy, 0xBF800000u, 0xBF800000u, 0xBF800000u, 0xFFFFFFFFu, 1u);
                    }

                    *reinterpret_cast<float*>(camObj + 0xC0) =
                        static_cast<float>(EngineGlobal<int32_t>(0x01103668));
                    const uint32_t leftU   = EngineGlobal<uint32_t>(0x00B69B74);
                    EngineGlobal<int32_t>(0x01103668) = 0;

                    if (firstPass == 0) {
                        const uint32_t topU    = EngineGlobal<uint32_t>(0x00B69B78);
                        const uint32_t rightU  = EngineGlobal<uint32_t>(0x00B69B7C);
                        const uint32_t bottomU = EngineGlobal<uint32_t>(0x00B69B80);
                        float cVec[3] = { 0.0f, 0.0f, 0.0f };
                        if (EngineFunc<PFN_IntVoid>(0x006F6FB0)() == 2) {
                            cVec[0] = EngineGlobal<float>(0x0110361C);
                            cVec[1] = EngineGlobal<float>(0x01103620);
                            cVec[2] = EngineGlobal<float>(0x01103624);
                        }
                        const float bgScale = EngineGlobal<float>(0x00B6A0DC);
                        cVec[0] *= bgScale;
                        cVec[1] *= bgScale;
                        cVec[2] *= bgScale;

                        rstate54(0);
                        rstate30(0);
                        union { float f; uint32_t u; } zBits;
                        zBits.f = EngineGlobal<float>(0x00B69F44) - 0.001f;
                        const int32_t c2 = static_cast<int32_t>(cVec[2]);
                        const int32_t c1 = static_cast<int32_t>(cVec[1]);
                        const int32_t c0 = static_cast<int32_t>(cVec[0]);
                        const uint32_t bgColor =
                            (static_cast<uint32_t>((c2 * 0x100 + c1) * 0x100 + c0)) | 0xFF000000u;

                        drawQuadA(
                            static_cast<float>(leftU),
                            static_cast<float>(rightU),
                            static_cast<float>(topU),
                            static_cast<float>(bottomU),
                            0u, 0u, 0u, 0u,
                            bgColor,
                            zBits.u);
                        rstate30(1);
                    }

                    firstPass = 0;
                    EngineFunc<PFN_IntVoid>(0x00755C80)();
                    EngineGlobal<int32_t>(0x00B69D80) = 0;
                    EngineFunc<PFN_Overlay3D_Flush>(0x006FF0A0)(reinterpret_cast<void*>(0x00B89A90), nullptr);
                    EngineGlobal<uint32_t>(0x0084C20C) |= 0x20u;

                    float eyeX = 0.0f, eyeZ = 0.0f, eyeY = 0.0f;
                    EngineFunc<PFN_CameraGetEyePos>(0x006DD730)(&eyeX, &eyeZ, &eyeY);
                    rstate2C(0);
                    rstate34(0);

                    int* rtObj = EngineGlobal<int*>(0x011031E0);
                    if (rtObj == nullptr) {
                        const uintptr_t rtCfg = EngineGlobal<uintptr_t>(0x0110360C);
                        if (rtCfg != 0 && *reinterpret_cast<int32_t*>(rtCfg + 8) != 0) {
                            int* newRt = EngineFunc<PFN_RenderStateCreate>(0x006CF830)(
                                reinterpret_cast<void*>(rtCfg + 0x0C), -1);
                            if (EngineGlobal<int*>(0x011031E0) != nullptr) {
                                EngineFunc<PFN_StateObj_Release>(0x006CFB70)(
                                    EngineGlobal<void*>(0x011031E0), nullptr);
                            }
                            EngineGlobal<int*>(0x011031E0) = newRt;
                        }
                    } else {
                        const float a = EngineGlobal<float>(0x01100598);
                        const float b = EngineGlobal<float>(0x01100198);
                        EngineGlobal<float>(0x00B69B28)    = -a;
                        EngineGlobal<float>(0x00B69B50)    = eyeX;
                        EngineGlobal<uint32_t>(0x00B69D0C) = 0u;
                        EngineGlobal<float>(0x00B69B24)    = -(b * b);
                        EngineGlobal<float>(0x00B69B20)    = b * a;
                        EngineGlobal<uint32_t>(0x00B69D28) = 0u;
                        EngineGlobal<float>(0x00B69B54)    = eyeZ;
                        EngineGlobal<float>(0x00B69B58)    = eyeY;
                        EngineGlobal<uint32_t>(0x00B69B5C) = 0x3F800000u;
                        EngineGlobal<float>(0x00B69B38)    = -(a * b);
                        EngineGlobal<float>(0x00B69B48)    = b * b;
                        EngineGlobal<float>(0x00B69B44)    = a * a + b * (-(a * b));
                        EngineGlobal<float>(0x00B69B34)    = b * a - (-(a * b)) * a;
                        EngineGlobal<float>(0x00B69B40)    = a * b + b * a * a;
                        EngineGlobal<float>(0x00B69B30)    = b * b - a * a * a;

                        auto* rtVtbl = *reinterpret_cast<void***>(rtObj);
                        auto bindTarget = reinterpret_cast<PFN_RenderTarget_Bind>(rtVtbl[0x18 / 4]);
                        bindTarget(rtObj, 0u, 0u, 0u);
                    }

                    rstate34(1);
                    rstate2C(1);
                    EngineGlobal<uint32_t>(0x0084C20C) &= 0xFFFFFFDFu;

                    EngineFunc<PFN_VoidVoid>(0x0070D6E0)();
                    EngineFunc<PFN_VoidIntInt>(0x007AFD80)(
                        (EngineGlobal<int32_t>(ADDR_g_GameState) == 3) ? 1 : 0, 0);
                    EngineFunc<PFN_VoidInt>(0x00706660)(6);
                    rstate38(0);
                    EngineFunc<PFN_VoidIntInt>(0x007B0520)(0, 3);
                    EngineFunc<PFN_RenderInitPass>(0x007B12E0)(&renderObj);
                    EngineFunc<PFN_VoidVoid>(0x0070D4B0)();
                    EngineFunc<PFN_VoidVoid>(0x0070D660)();
                    EngineFunc<PFN_VoidInt>(0x00706660)(1);
                    EngineFunc<PFN_VoidVoid>(0x00706790)();
                    EngineFunc<PFN_VoidInt>(0x006BF5E0)(1);
                    EngineFunc<PFN_VoidVoid>(0x007B3420)();
                    EngineFunc<PFN_Overlay3D_Pass>(0x006FED70)(reinterpret_cast<void*>(0x00B89A90), nullptr, 0);
                    EngineFunc<PFN_Overlay3D_Flush>(0x006FF0A0)(reinterpret_cast<void*>(0x00B89A90), nullptr);
                    rstate38(1);

                    EngineGlobal<int32_t>(0x010FD458) = 1;
                    if (EngineGlobal<int32_t>(0x0085081C) != 0) {
                        EngineFunc<PFN_VoidVoid>(0x007B2640)();
                    }
                    if (EngineGlobal<int32_t>(0x00850820) != 0) {
                        EngineFunc<PFN_VoidVoid>(0x007B3020)();
                    }
                    EngineGlobal<int32_t>(0x010FD458) = 0;

                    EngineFunc<PFN_VoidVoid>(0x00710100)();
                    EngineFunc<PFN_VoidVoid>(0x00710400)();
                    EngineFunc<PFN_VoidInt>(0x006BF5E0)(1);

                    EngineGlobal<uint32_t>(0x0084C20C) |= 0x10u;
                    rstate38(0);
                    EngineFunc<PFN_VoidVoid>(0x007B0B60)();
                    rstate38(1);
                    EngineGlobal<uint32_t>(0x0084C20C) &= 0xFFFFFFEFu;

                    rstate38(0);
                    rstate38(0);
                    EngineFunc<PFN_VoidIntInt>(0x007B0520)(3, 4);
                    EngineFunc<PFN_VoidIntInt>(0x007B0520)(4, 8);
                    EngineFunc<PFN_VoidIntInt>(0x007B0520)(8, 12);
                    EngineFunc<PFN_VoidVoid>(0x0070D4B0)();
                    EngineFunc<PFN_VoidVoid>(0x0070D660)();
                    rstate38(0);
                    EngineFunc<PFN_Overlay3D_Pass>(0x006FED70)(reinterpret_cast<void*>(0x00B89A90), nullptr, 0);
                    EngineFunc<PFN_Overlay3D_Flush>(0x006FF0A0)(reinterpret_cast<void*>(0x00B89A90), nullptr);

                    EngineFunc<PFN_RenderObjUpdate>(0x007B35F0)(renderObj);
                    EngineFunc<PFN_VoidVoid>(0x0070C190)();
                    EngineFunc<PFN_VoidVoid>(0x0070C900)();
                    ClearSurfaceGridSlots();
                    rstate38(0);

                    const uint32_t rTop    = EngineGlobal<uint32_t>(0x00B69B78);
                    const uint32_t rLeft   = EngineGlobal<uint32_t>(0x00B69B74);
                    const uint32_t rRight  = EngineGlobal<uint32_t>(0x00B69B7C);
                    const uint32_t rBottom = EngineGlobal<uint32_t>(0x00B69B80);

                    if (camIdx != totalCams) {
                        rstate54(0);
                        rstate24();
                        rstate30(0);
                        rstate2C(1);
                        drawQuadB(
                            static_cast<float>(rLeft),
                            static_cast<float>(rRight),
                            static_cast<float>(rTop),
                            static_cast<float>(rBottom),
                            0u, 0u, 0u, 0u, 0u, 0x3A83126Fu);
                        rstate30(1);
                        rstate20();
                    }

                    if (EngineGlobal<int32_t>(0x01103638) != 0 && camIdx >= 0 && camIdx <= 3) {
                        static constexpr uint32_t kCamBorderColors[4] = {
                            0x400000FFu, 0x4000FF00u, 0x40FF0000u, 0x40404040u
                        };
                        rstate54(0);
                        rstate24();
                        drawQuadA(
                            static_cast<float>(static_cast<uint32_t>(camRect.left)),
                            static_cast<float>(static_cast<uint32_t>(camRect.right)),
                            static_cast<float>(static_cast<uint32_t>(camRect.top)),
                            static_cast<float>(static_cast<uint32_t>(camRect.bottom)),
                            0u, 0u, 0u, 0u,
                            kCamBorderColors[camIdx],
                            0x3A03126Fu);
                    }
                }

                rstate30(1);
                rstate20();
                EngineFunc<PFN_IntInt>(0x006DD150)(primaryCam);
            }

            const int32_t auxCount = EngineGlobal<int32_t>(0x01103678);
            for (int32_t i = 0; i < auxCount; ++i) {
                void* surfObj = EngineFunc<PFN_AllocSurface>(0x006CC0A0)(0x40, 0x40, 1, 0, 0, -1);
                EngineFunc<PFN_Surface_SetState>(0x006CC8B0)(surfObj, nullptr, 0u, 0x1000u, 0u);
                if (surfObj != nullptr) {
                    EngineFunc<PFN_Surface_Commit>(0x006CC950)(surfObj, nullptr);
                }
            }

            EngineGlobal<int32_t>(0x00B69F50) = 0;
            EngineGlobal<uint32_t>(0x0084C20C) |= 1u;
            EngineFunc<PFN_VoidVoid>(0x00422F40)();
            EngineGlobal<uint32_t>(0x0084C20C) &= 0xFFFFFFFEu;

            char debugBuf[272] = {};
            const bool hexMode =
                (EngineGlobal<int8_t>(0x01102882) < 0) ||
                (EngineGlobal<int8_t>(0x0110288E) < 0);
            const char* fmtXY = hexMode
                ? reinterpret_cast<const char*>(0x00850FB4)
                : reinterpret_cast<const char*>(0x00850FC8);
            auto engineSprintf = EngineFunc<PFN_Sprintf>(0x007F3F7F);
            auto hudDrawText   = EngineFunc<PFN_HudDrawText>(0x006F7E40);
            engineSprintf(debugBuf, fmtXY,
                EngineGlobal<int32_t>(0x00B69D1C),
                EngineGlobal<int32_t>(0x00B69D20));
            hudDrawText(3, 8, debugBuf);

            engineSprintf(debugBuf,
                reinterpret_cast<const char*>(0x00850FA0),
                EngineGlobal<int32_t>(0x00B68C94));
            hudDrawText(0x1E, 0x23, debugBuf);

            EngineFunc<PFN_VoidVoid>(0x006F7A10)();
            EngineFunc<PFN_VoidInt>(0x006BF5E0)(1);

            // Rysuj SpeedHud wewnatrz aktywnej sceny: po HUD/kompasie (0x00422F40) i konsoli (0x006F7A10),
            // a bezposrednio PRZED rysowaniem kursora myszy (0x007B73A0 -> 0x007B7850), aby kursor byl zawsze na wierzchu.
            if (g_renderer_cfg.showSpeedHud) {
                RenderSpeedHudInActiveScene();
            }

            if (EngineGlobal<int32_t>(0x008507EC) != 0) {
                EngineFunc<PFN_RenderObjUpdate>(0x007B73A0)(renderObj);
            }

            int32_t* prevObj = EngineGlobal<int32_t*>(0x00B69B60);
            EngineGlobal<int32_t*>(0x00B69B60) = renderObj;
            if (renderObj != nullptr) {
                renderObj[2] += 1;
            }
            ReleaseRenderRefObj(prevObj);

            EngineFunc<PFN_VoidVoid>(0x007B6FC0)();

            if (EngineGlobal<int32_t>(0x011035A4) != 0) {
                EngineFunc<PFN_Surface_SetState>(0x006CC8B0)(
                    EngineGlobal<void*>(0x011035A4), nullptr, 0u, 0x1000u, 0u);
                rstate24();
                drawQuadB(
                    static_cast<float>(EngineGlobal<int32_t>(0x01103594)),
                    static_cast<float>(EngineGlobal<int32_t>(0x0110359C)),
                    static_cast<float>(EngineGlobal<int32_t>(0x01103598)),
                    static_cast<float>(EngineGlobal<int32_t>(0x011035A0)),
                    0u, 0x3F800000u, 0u, 0x3F800000u, 0xFFFFFFFFu, 0x3A83126Fu);
            }

            const uintptr_t texCfg = EngineGlobal<uintptr_t>(0x011035D8);
            if (texCfg != 0 && *reinterpret_cast<int32_t*>(texCfg + 8) != 0) {
                void* texObj = EngineFunc<PFN_TexLoadFromVFS>(FN_Tex_LoadFromVFS)(
                    reinterpret_cast<void*>(texCfg + 0x0C), 1, 0);
                EngineFunc<PFN_Surface_SetState>(0x006CC8B0)(
                    texObj, nullptr, 0u, 0x1000u, 0u);
                rstate74(0, 0);
                drawQuadB(0.0f, 256.0f, 0.0f, 256.0f,
                          0u, 0x3F800000u, 0u, 0x3F800000u, 0xFFFFFFFFu, 0x3A83126Fu);
                rstate74(1, 0);
                if (texObj != nullptr) {
                    EngineFunc<PFN_Surface_Commit>(0x006CC950)(texObj, nullptr);
                }
            }

            if (EngineGlobal<int32_t>(0x01103660) != 0) {
                EngineFunc<PFN_VoidVoid>(0x007B6940)();
            }

            if (EngineGlobal<int32_t>(0x01103658) != 0) {
                const uint32_t uVal   = EngineGlobal<uint32_t>(0x00B6A110);
                const float vPlus1    = EngineGlobal<float>(0x00B6A118) + 1.0f;
                const float offX      = EngineGlobal<float>(0x00B6A100);
                const float offY      = EngineGlobal<float>(0x00B6A108);
                const uint32_t zBits  = (EngineGlobal<int32_t>(0x0084AD34) == 0) ? 0x3F000000u : 0x3A83126Fu;
                union { float f; uint32_t u; } vBits;
                vBits.f = vPlus1;

                for (uint32_t i = 0; i < 16; ++i) {
                    EngineFunc<PFN_Surface_SetState>(0x006CC8B0)(
                        EngineGlobal<void*>(0x0110358C), nullptr, i << 12, 0x1000u, 0u);
                    const int32_t row = static_cast<int32_t>(i >> 2) * 0x40;
                    const int32_t col = static_cast<int32_t>(i & 3u) * 0x40;
                    drawQuadA(
                        static_cast<float>(col + 100) + offX,
                        static_cast<float>(col + 132) + offY,
                        static_cast<float>(row + 100) + offX,
                        static_cast<float>(row + 132) + offY,
                        uVal, vBits.u, uVal, vBits.u, 0xFFFFFFFFu, zBits);
                }
            }

            EngineGlobal<int32_t>(0x00B69D80) = 0;
            void (*cb)() = EngineGlobal<void (*)(void)>(0x00B69D64);
            if (cb != nullptr) {
                cb();
            }
            frameTsc = readTsc() - frameTsc;
            endScene(1);
            presentFrame();
            EngineFunc<PFN_VoidVoid>(0x006E1A70)();
            ReleaseRenderRefObj(renderObj);
        }
    } else {
        EngineGlobal<int32_t>(0x00B6A0E8) += 1;
        float zeroVec[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        if (beginScene(zeroVec, 0) != 0) {
            EngineFunc<PFN_VoidVoid>(0x00422F40)();
            void (*cb)() = EngineGlobal<void (*)(void)>(0x00B69D64);
            if (cb != nullptr) {
                cb();
            }
            frameTsc = readTsc() - frameTsc;
            endScene(1);
            presentFrame();
            EngineFunc<PFN_VoidVoid>(0x006E1A70)();
        }
    }

    if (EngineGlobal<uint32_t>(ADDR_g_CpuTicksPerMs) == 0u) {
        EngineFunc<PFN_VoidVoid>(FN_Timer_CalibrateCpuFreq)();
    }

    FrameTimeRingState ring{};
    for (int i = 0; i < 4; ++i) {
        ring.samples[i] = EngineGlobal<float>(ADDR_g_FrameTimeRing + static_cast<uintptr_t>(i) * 4);
    }
    ring.head = EngineGlobal<int32_t>(ADDR_g_FrameTimeRingHead);
    ring.tail = EngineGlobal<int32_t>(ADDR_g_FrameTimeRingTail);

    const AdaptiveDrawDistResult res = UpdateFrameTimeRingAndAdaptiveDrawDist(
        ring,
        frameTsc,
        EngineGlobal<uint32_t>(ADDR_g_CpuTicksPerMs),
        EngineGlobal<int32_t>(ADDR_g_GameState),
        EngineGlobal<int32_t>(ADDR_g_TerrainDrawDistLock),
        g_renderer_cfg.disableAdaptiveDrawDist);

    for (int i = 0; i < 4; ++i) {
        EngineGlobal<float>(ADDR_g_FrameTimeRing + static_cast<uintptr_t>(i) * 4) = ring.samples[i];
    }
    EngineGlobal<int32_t>(ADDR_g_FrameTimeRingHead) = ring.head;
    EngineGlobal<int32_t>(ADDR_g_FrameTimeRingTail) = ring.tail;

    if (res.shouldAdjust) {
        EngineFunc<PFN_AdjustDrawDist>(FN_Terrain_AdjustDrawDistance)(res.adjustDelta);
    }
}

bool InstallRendererReimplHooks(const RendererConfig& cfg, RendererLogFn logFn) {
    g_renderer_cfg = cfg;
    g_lod1_state = LodFloatState{};
    g_lod2_state = LodFloatState{};
    g_mesh_min_state = LodFloatState{};
    g_mesh_mid_state = LodFloatState{};
    g_mesh_max_state = LodFloatState{};
    g_rfog_min_state = LodFloatState{};
    g_rfog_dist_state = LodFloatState{};
    g_rfog_max_state = LodFloatState{};

    // Prolog Frame_Render @ 0x007B47D0 zweryfikowany w bin/FA.ex2:
    // 55 8B EC 81 EC 78 02 00 00 A1 B8 A0 B6 00 56 33 (stealLen=9: push ebp; mov ebp,esp; sub esp,0x278)
    static const uint8_t kSigFrameRender[16] = {
        0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x78, 0x02, 0x00,
        0x00, 0xA1, 0xB8, 0xA0, 0xB6, 0x00, 0x56, 0x33
    };
    // Prolog Game_SetDetailsLevel @ 0x004049B0:
    // 55 8B EC A1 C4 A0 B6 00 8B 4D 08 56 8B F0 83 E6 (stealLen=8: push ebp; mov ebp,esp; mov eax,[00b6a0c4])
    static const uint8_t kSigSetDetailsLevel[16] = {
        0x55, 0x8B, 0xEC, 0xA1, 0xC4, 0xA0, 0xB6, 0x00,
        0x8B, 0x4D, 0x08, 0x56, 0x8B, 0xF0, 0x83, 0xE6
    };

    const bool ok = g_hook_frame_render.Install(
        fa_engine::FN_Frame_Render,
        kSigFrameRender,
        sizeof(kSigFrameRender),
        9,
        reinterpret_cast<void*>(&Reimpl_Frame_Render));

    bool okDetails = true;
    const bool needLodHook = g_renderer_cfg.forceMaxMeshLod ||
        (g_renderer_cfg.scaleMeshDrawDist && g_renderer_cfg.maxZoomScale > 1.0f);
    if (needLodHook) {
        okDetails = g_hook_details_level.Install(
            fa_engine::FN_Game_SetDetailsLevel,
            kSigSetDetailsLevel,
            sizeof(kSigSetDetailsLevel),
            8,
            reinterpret_cast<void*>(&Hook_Game_SetDetailsLevel));
        ApplyMeshLodAndDrawDistOverrides();
    }

    SetSpeedHudFrameRenderHooked(ok);

    if (logFn) {
        const float curLod1 = fa_engine::EngineGlobal<float>(fa_engine::ADDR_g_MeshLod1DistSq);
        const float curLod2 = fa_engine::EngineGlobal<float>(fa_engine::ADDR_g_MeshLod2DistSq);
        logFn("RendererReimpl: Frame_Render(0x007B47D0)=%s, DetailsLevel(0x004049B0)=%s "
              "(DisableAdaptiveDrawDist=%d, ShowSpeedHud=%d, ForceMaxMeshLod=%d, ScaleMeshDrawDist=%d, LOD1Sq=%.0f, LOD2Sq=%.0f)",
              ok ? "OK" : "FAILED",
              needLodHook ? (okDetails ? "OK" : "FAILED") : "OFF",
              g_renderer_cfg.disableAdaptiveDrawDist ? 1 : 0,
              g_renderer_cfg.showSpeedHud ? 1 : 0,
              g_renderer_cfg.forceMaxMeshLod ? 1 : 0,
              g_renderer_cfg.scaleMeshDrawDist ? 1 : 0,
              curLod1,
              curLod2);
    }
    return ok && (!needLodHook || okDetails);
}

void UninstallRendererReimplHooks() {
    SetSpeedHudFrameRenderHooked(false);
    g_hook_details_level.Uninstall();
    g_hook_frame_render.Uninstall();
}

} // namespace fa_reimpl
