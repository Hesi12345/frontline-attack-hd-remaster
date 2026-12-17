#include "input_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include "sim_reimpl.h"
#include "speed_hud.h"
#include <math.h>

namespace fa_reimpl {
namespace {

InputReimplConfig   g_input_cfg{};
InputLogFn          g_input_log = nullptr;
fa_hook::InlineHook g_hook_action_key;
fa_hook::InlineHook g_hook_dispatch_hotkey;
fa_hook::InlineHook g_hook_update_input;
fa_hook::InlineHook g_hook_ui_dispatch_input;

typedef int      (__fastcall* PFN_Input_DispatchHotkey)(void* thisPtr, void* edx, int dikCode, int isKeyDown);
typedef uint32_t (__cdecl*    PFN_UI_DispatchInputEvent)(int msg, uint32_t* ptOrKey, uint32_t modFlags);
typedef int      (__fastcall* PFN_Menu_OnLButtonDown)(void* thisPtr, void* edx, int x, int y, uint32_t flags);

// Konwencje wywolan funkcji wolanych z 0x00422710 (zweryfikowane w bin/FA.ex2)
typedef void (__cdecl* PFN_Camera_SetFollowTarget)(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g);
typedef void (__fastcall* PFN_UI_SetHudOption)(void* thisPtr, void* edx, uint32_t flag);
typedef void (__fastcall* PFN_UI_DispatchControlMsg)(void* thisPtr, void* edx, void* arg);
typedef int  (__fastcall* PFN_UI_VCall_C0)(void* thisPtr, void* edx, uint32_t msgId);
typedef void (__cdecl* PFN_Input_PollDevices)(uint32_t param1);
typedef int  (__cdecl* PFN_UI_CheckModalOverlay)(void);
typedef void (__cdecl* PFN_UI_UpdateCursorState)(void);
typedef void (__cdecl* PFN_UI_PostInputUpdate)(uint32_t param1);
typedef int  (__cdecl* PFN_Input_GetMouseDragOrigin)(uint32_t btnMask, int32_t* outX, int32_t* outY);
typedef int  (__cdecl* PFN_UI_HitTestOverlay)(int32_t x, int32_t y);
typedef void (__cdecl* PFN_Camera_ApplyFloat)(int camIdx, float val);
typedef void (__cdecl* PFN_Camera_ApplyScrollVel)(int camIdx, float vx, float vy);
typedef uint32_t (__cdecl* PFN_Input_IsActionKeyDown)(int actionId);
typedef void (__cdecl* PFN_Game_PeriodicTick)(uint32_t arg);
typedef void (__cdecl* PFN_Game_UpdateSubTick)(void);
typedef int  (__cdecl* PFN_Simulation_IsPaused)(void);

constexpr float kMouseDragNegScale = -0.033333335f; // 0xBD088889 w FA.ex2
constexpr float kMouseDragPosScale =  0.033333335f; // 0x3D088889 w FA.ex2

inline float ComputeEdgeAxis(int32_t pos, int32_t maxDim, int32_t& outClamped) {
    if (pos < 1) {
        outClamped = 0;
        return -1.0f;
    }
    const int32_t margin = maxDim >> 3;
    outClamped = pos;
    if (pos < margin) {
        return static_cast<float>(pos - margin) / static_cast<float>(margin);
    }
    const int32_t hiStart = (maxDim * 7) >> 3;
    if (pos < hiStart) {
        return 0.0f;
    }
    const int32_t maxMinus1 = maxDim - 1;
    if (pos < maxMinus1) {
        return static_cast<float>(pos - hiStart) / static_cast<float>(margin);
    }
    outClamped = maxMinus1;
    return 1.0f;
}

// Kody skanowania DirectInput (DIK_*)
constexpr uint32_t kDikW      = 0x11;
constexpr uint32_t kDikA      = 0x1E;
constexpr uint32_t kDikS      = 0x1F;
constexpr uint32_t kDikD      = 0x20;
constexpr uint32_t kDikLCtrl  = 0x1D;
constexpr uint32_t kDikRCtrl  = 0x9D;
constexpr uint32_t kDikLAlt   = 0x38;
constexpr uint32_t kDikRAlt   = 0xB8;
constexpr uint32_t kDikLShift = 0x2A;
constexpr uint32_t kDikRShift = 0x36;

constexpr int kActionCamLeft  = 0x88;
constexpr int kActionCamRight = 0x89;
constexpr int kActionCamUp    = 0x8A;
constexpr int kActionCamDown  = 0x8B;

} // namespace

uint8_t EvaluateCameraActionKey(
    int actionId,
    const void* focusedWidget,
    int32_t gameState,
    const int32_t* actionToSlot,
    const uint32_t* hotkeyTable,
    const uint8_t* kbdState,
    bool enableWasd)
{
    if (focusedWidget != nullptr || gameState >= 4 || actionId < 0 || actionId >= 512) {
        return 0;
    }
    if (!actionToSlot || !hotkeyTable || !kbdState) {
        return 0;
    }

    const int32_t slot = actionToSlot[actionId];
    if (slot != -1) {
        const uint32_t dik = hotkeyTable[slot * 2];
        if (dik != 0 && dik < 256) {
            if ((kbdState[dik] & 0x80) != 0) {
                return 1;
            }
        }
    }

    if (enableWasd) {
        const bool ctrlHeld = ((kbdState[kDikLCtrl] & 0x80) != 0) || ((kbdState[kDikRCtrl] & 0x80) != 0);
        const bool altHeld  = ((kbdState[kDikLAlt]  & 0x80) != 0) || ((kbdState[kDikRAlt]  & 0x80) != 0);
        if (!ctrlHeld && !altHeld) {
            uint32_t wasdDik = 0;
            switch (actionId) {
                case kActionCamLeft:  wasdDik = kDikA; break;
                case kActionCamRight: wasdDik = kDikD; break;
                case kActionCamUp:    wasdDik = kDikW; break;
                case kActionCamDown:  wasdDik = kDikS; break;
                default: break;
            }
            if (wasdDik != 0 && (kbdState[wasdDik] & 0x80) != 0) {
                return 1;
            }
        }
    }

    return 0;
}

bool ShouldSuppressWasdUnitHotkey(
    int dikCode,
    const void* focusedWidget,
    int32_t gameState,
    const uint8_t* kbdState,
    bool enableWasd,
    bool suppressWasdHotkeys)
{
    if (!enableWasd || !suppressWasdHotkeys) {
        return false;
    }
    if (focusedWidget != nullptr || gameState >= 4) {
        return false;
    }
    const bool isWasd = (dikCode == static_cast<int>(kDikW) ||
                         dikCode == static_cast<int>(kDikA) ||
                         dikCode == static_cast<int>(kDikS) ||
                         dikCode == static_cast<int>(kDikD));
    if (!isWasd) {
        return false;
    }
    if (kbdState != nullptr) {
        const uint32_t modifiers[6] = {
            kDikLAlt, kDikRAlt, kDikLCtrl, kDikRCtrl, kDikLShift, kDikRShift
        };
        for (uint32_t modDik : modifiers) {
            if ((kbdState[modDik] & 0x80) != 0) {
                return false;
            }
        }
    }
    return true;
}

CameraScrollResult ComputeEdgeAndKeyboardScroll(
    int32_t mouseX,
    int32_t mouseY,
    int32_t maxX,
    int32_t maxY,
    uint32_t cameraControlFlags,
    float edgeScrollSpeed,
    float keyboardScrollSpeed,
    float userScrollScale,
    bool keyLeft,
    bool keyRight,
    bool keyUp,
    bool keyDown)
{
    CameraScrollResult res{};
    const float ex = ComputeEdgeAxis(mouseX, maxX, res.clampedX);
    const float ey = ComputeEdgeAxis(mouseY, maxY, res.clampedY);

    const bool scrollBlocked = (cameraControlFlags & 0x01000000u) != 0;
    const bool activeEdge = (fabsf(ex) >= 1.0f) || (fabsf(ey) >= 1.0f);

    if (activeEdge) {
        res.usedEdgeScroll = true;
        if (scrollBlocked) {
            res.vx = 0.0f;
            res.vy = 0.0f;
        } else {
            res.vx = edgeScrollSpeed * ex;
            res.vy = edgeScrollSpeed * ey;
        }
    } else if (scrollBlocked) {
        res.vx = 0.0f;
        res.vy = 0.0f;
    } else {
        if (keyLeft) {
            res.vx = -keyboardScrollSpeed;
        } else if (keyRight) {
            res.vx = keyboardScrollSpeed;
        } else {
            res.vx = 0.0f;
        }

        if (keyUp) {
            res.vy = -keyboardScrollSpeed;
        } else if (keyDown) {
            res.vy = keyboardScrollSpeed;
        } else {
            res.vy = 0.0f;
        }
    }

    res.vx *= userScrollScale;
    res.vy *= userScrollScale;
    return res;
}

EscMenuAction EvaluateEscMenuAction(const EscMenuGuardInput& in) {
    if (!in.escOpensMenu || in.msg != 0x100 || (in.dikCode & 0xFFu) != 0x01u) {
        return EscMenuAction::PassThrough;
    }
    // W modFlags istotne bity w dolnym bajcie: Shift=0x04, Ctrl=0x08, Alt=0x20, KeyRepeat=0x80
    // (bit 0x40 oznacza dowolny klawisz w kolejce, a gorne 24 bity w wywolaniach z 0x00757AE7 nie sa zerowane).
    if ((in.modFlags & 0xACu) != 0u) {
        return EscMenuAction::PassThrough;
    }
    if (in.kbdState != nullptr) {
        const uint32_t modifiers[6] = {
            kDikLCtrl, kDikRCtrl, kDikLAlt, kDikRAlt, kDikLShift, kDikRShift
        };
        for (uint32_t modDik : modifiers) {
            if ((in.kbdState[modDik] & 0x80) != 0) {
                return EscMenuAction::PassThrough;
            }
        }
    }
    if (in.gameState >= 4 || in.uiModeState >= 4 || in.hudCtrl == nullptr || in.menuBar == nullptr) {
        return EscMenuAction::PassThrough;
    }
    if (in.activeSubmenu != nullptr) {
        const bool focusInHudMenu = (in.focusedWidget == nullptr) ||
                                    (in.focusedWidget == in.menuBar) ||
                                    (in.focusedWidget == in.menuBtn) ||
                                    (in.focusedWidget == in.activeSubmenu);
        return focusInHudMenu ? EscMenuAction::CloseHudMenu : EscMenuAction::PassThrough;
    }
    if (in.focusedWidget != nullptr) {
        return EscMenuAction::PassThrough;
    }
    // W UI_CheckModalOverlay (0x00427C30) bit 0x08 w g_ModalOverlayFlags blokuje tylko przy g_GameState == 0.
    if ((in.gameState == 0 && (in.modalOverlayFlags & 0x08u) != 0u) ||
        (in.cameraControlFlags & 0x01000000u) != 0u ||
        (in.hudDisableMask & 0x4000u) != 0u) {
        return EscMenuAction::PassThrough;
    }
    if (in.hudBuildMode1D0 != 0 || in.hudOrderMode25C != 0) {
        return EscMenuAction::PassThrough;
    }
    if (in.menuBtn == nullptr) {
        return EscMenuAction::PassThrough;
    }
    return EscMenuAction::OpenHudMenu;
}

uint32_t __cdecl Reimpl_Input_IsActionKeyDown(int actionId) {
    using namespace fa_engine;
    const void* focused      = EngineGlobal<const void*>(ADDR_g_pFocusedWidget);
    const int32_t gameState  = EngineGlobal<int32_t>(ADDR_g_GameState);
    const auto* actionToSlot = reinterpret_cast<const int32_t*>(ADDR_g_ActionToHotkeySlot);
    const auto* hotkeyTable  = reinterpret_cast<const uint32_t*>(ADDR_g_HotkeyScanTable);
    const auto* kbdState     = reinterpret_cast<const uint8_t*>(ADDR_g_DirectInputKeyState);

    return static_cast<uint32_t>(EvaluateCameraActionKey(
        actionId,
        focused,
        gameState,
        actionToSlot,
        hotkeyTable,
        kbdState,
        g_input_cfg.enable_wasd_camera));
}

int __fastcall Reimpl_Input_DispatchHotkey(void* thisPtr, void* /*edx*/, int dikCode, int isKeyDown) {
    using namespace fa_engine;
    const void* focused     = EngineGlobal<const void*>(ADDR_g_pFocusedWidget);
    const int32_t gameState = EngineGlobal<int32_t>(ADDR_g_GameState);
    const auto* kbdState    = reinterpret_cast<const uint8_t*>(ADDR_g_DirectInputKeyState);

    if (ShouldSuppressWasdUnitHotkey(
            dikCode,
            focused,
            gameState,
            kbdState,
            g_input_cfg.enable_wasd_camera,
            g_input_cfg.suppress_wasd_unit_hotkeys)) {
        return 0;
    }

    auto orig = g_hook_dispatch_hotkey.Trampoline<PFN_Input_DispatchHotkey>();
    return orig ? orig(thisPtr, nullptr, dikCode, isKeyDown) : 0;
}

void __cdecl Reimpl_Game_UpdateInputAndEdgeScroll(uint32_t param_1) {
    using namespace fa_engine;

    auto& camFlags = EngineGlobal<uint32_t>(ADDR_g_CameraControlFlags);
    const auto activeCam = EngineGlobal<int32_t>(ADDR_g_ActiveCameraIndex);

    // 1. Sledzenie jednostki przez kamere (gdy ustawiony bit 0x8000 w camFlags)
    if ((static_cast<int16_t>(camFlags) < 0) && (activeCam >= 0)) {
        EngineFunc<PFN_Camera_SetFollowTarget>(FN_Camera_SetFollowTarget)(
            0xBF800000u,
            0xBF800000u,
            0xBF800000u,
            EngineGlobal<uint32_t>(ADDR_g_CameraFollowParam),
            0xBF800000u,
            0u,
            1u);
    }

    // 2. Oczekujace komunikaty UI (0x0085C008 / 0x0085C074)
    auto& pendingUiFlag = EngineGlobal<int32_t>(ADDR_g_PendingMenuActionFlag);
    if (pendingUiFlag != 0) {
        pendingUiFlag = 0;
        void* mainUiRoot = EngineGlobal<void*>(ADDR_g_pMainUiRoot);
        if (mainUiRoot != nullptr) {
            auto* vtbl = *reinterpret_cast<void***>(mainUiRoot);
            auto vcallC0 = reinterpret_cast<PFN_UI_VCall_C0>(vtbl[0xC0 / 4]);
            int ctrlObj = vcallC0(mainUiRoot, nullptr, 0x2124u);
            if (ctrlObj != 0) {
                void* hudCtrl = EngineGlobal<void*>(ADDR_g_pTooltipOrHudCtrl);
                if (hudCtrl != nullptr) {
                    const uint32_t zeroFlag = (EngineGlobal<int32_t*>(ADDR_g_PendingMenuActionPtr)[2] == 0) ? 1u : 0u;
                    EngineFunc<PFN_UI_SetHudOption>(FN_UI_SetHudOption)(hudCtrl, nullptr, zeroFlag);
                }
                EngineFunc<PFN_UI_DispatchControlMsg>(FN_UI_DispatchControlMsg)(
                    reinterpret_cast<void*>(ctrlObj), nullptr, reinterpret_cast<void*>(ADDR_g_PendingMenuActionPtr));
            }
        }
    }

    // 3. Odczyt urzadzen wejscia i wspolrzednych kursora (fixed-point * 8)
    EngineFunc<PFN_Input_PollDevices>(FN_Input_PollDevices)(param_1);
    const uint32_t savedWheel = EngineGlobal<uint32_t>(ADDR_g_MouseWheelOrExtra);
    const uint8_t mouseBtns   = EngineGlobal<uint8_t>(ADDR_g_MouseButtonFlags);
    auto& mouseX8             = EngineGlobal<int32_t>(ADDR_g_MousePosX_Fixed8);
    auto& mouseY8             = EngineGlobal<int32_t>(ADDR_g_MousePosY_Fixed8);
    int32_t curX = mouseX8 / 8;
    int32_t curY = mouseY8 / 8;
    EngineGlobal<int32_t>(ADDR_g_CursorIconId) = 0x1C;

    const int32_t maxX = EngineGlobal<int32_t>(ADDR_g_ViewportMaxX);
    const int32_t maxY = EngineGlobal<int32_t>(ADDR_g_ViewportMaxY);

    // 4. Okno modalne UI blokuje sterowanie kamera i klampuje kursor do [0..maxX/Y]
    if (EngineFunc<PFN_UI_CheckModalOverlay>(FN_UI_CheckModalOverlay)() != 0) {
        int32_t cx = mouseX8 / 8;
        int32_t cy = mouseY8 / 8;
        if (cx < 0) cx = 0;
        if (maxX <= cx) cx = maxX;
        if (cy < 0) cy = 0;
        if (maxY <= cy) cy = maxY;
        mouseX8 = cx * 8;
        mouseY8 = cy * 8;
        EngineFunc<PFN_UI_UpdateCursorState>(FN_UI_UpdateCursorState)();
        EngineFunc<PFN_UI_PostInputUpdate>(FN_UI_PostInputUpdate)(param_1);
        return;
    }

    const int32_t uiModeState = EngineGlobal<int32_t>(ADDR_g_UiModeState);
    auto** viewports          = reinterpret_cast<uint8_t**>(ADDR_g_CameraViewports);
    auto getDragOrigin        = EngineFunc<PFN_Input_GetMouseDragOrigin>(FN_Input_GetMouseDragOrigin);
    auto hitTestOverlay       = EngineFunc<PFN_UI_HitTestOverlay>(FN_UI_HitTestOverlay);
    auto applyRotate          = EngineFunc<PFN_Camera_ApplyFloat>(FN_Camera_ApplyRotate);
    auto applyTilt            = EngineFunc<PFN_Camera_ApplyFloat>(FN_Camera_ApplyTilt);
    auto applyZoom            = EngineFunc<PFN_Camera_ApplyFloat>(FN_Camera_ApplyZoom);

    // 5. Obracanie / pochylanie / zoom kamery przeciaganiem myszy (PPM=2, SPM=0x10)
    if ((uiModeState < 4) && ((camFlags & 0xC0000000u) == 0u) && ((camFlags & 0x01000000u) == 0u)) {
        int32_t dragX = 0, dragY = 0;
        if (getDragOrigin(2u, &dragX, &dragY) != 0) {
            for (int vpIdx = 2; vpIdx >= 0; --vpIdx) {
                uint8_t* vp = viewports[vpIdx];
                if (vp != nullptr && *reinterpret_cast<int32_t*>(vp + 0x18) != 0) {
                    POINT pt{dragX, dragY};
                    if (PtInRect(reinterpret_cast<const RECT*>(vp + 8), pt) != 0) {
                        if (hitTestOverlay(dragX, dragY) == 0) {
                            if (static_cast<int16_t>(camFlags) < 0) {
                                curX = dragX;
                            } else {
                                applyRotate(vpIdx, static_cast<float>(curX - dragX) * kMouseDragPosScale);
                                if (curX != dragX) {
                                    EngineGlobal<int32_t>(ADDR_g_CursorIconId) = 3;
                                    curX = dragX;
                                }
                            }
                            if ((camFlags & 0x2000u) == 0u) {
                                if ((mouseBtns & 1u) == 0u) {
                                    applyTilt(vpIdx, 0.0f);
                                    applyZoom(vpIdx, static_cast<float>(curY - dragY) * kMouseDragPosScale);
                                    curY = dragY;
                                } else {
                                    applyTilt(vpIdx, static_cast<float>(curY - dragY) * kMouseDragPosScale);
                                    curY = dragY;
                                    applyZoom(vpIdx, 0.0f);
                                }
                            } else {
                                applyTilt(vpIdx, 0.0f);
                                applyZoom(vpIdx, static_cast<float>(curY - dragY) * kMouseDragNegScale);
                                curY = dragY;
                            }
                        }
                        break;
                    }
                }
            }
        }

        if (getDragOrigin(0x10u, &dragX, &dragY) != 0) {
            for (int vpIdx = 2; vpIdx >= 0; --vpIdx) {
                uint8_t* vp = viewports[vpIdx];
                if (vp != nullptr && *reinterpret_cast<int32_t*>(vp + 0x18) != 0) {
                    POINT pt{dragX, dragY};
                    if (PtInRect(reinterpret_cast<const RECT*>(vp + 8), pt) != 0) {
                        if (hitTestOverlay(dragX, dragY) == 0) {
                            if ((camFlags & 0x2000u) == 0u) {
                                applyZoom(vpIdx, 0.0f);
                                applyTilt(vpIdx, static_cast<float>(curY - dragY) * kMouseDragPosScale);
                            } else {
                                applyTilt(vpIdx, 0.0f);
                                applyZoom(vpIdx, static_cast<float>(curY - dragY) * kMouseDragNegScale);
                            }
                            curY = dragY;
                            curX = dragX;
                        }
                        break;
                    }
                }
            }
        }
    }

    // 6. Krawedzie ekranu + klawiatura (strzalki / opcjonalnie WASD + CameraScrollSpeed)
    const float edgeSpeed = EngineGlobal<float>(ADDR_g_EdgeScrollSpeed);
    const float kbdSpeed  = EngineGlobal<float>(ADDR_g_KeyboardScrollSpeed);

    int32_t outX = curX;
    int32_t outY = curY;

    if ((uiModeState <= 3) && ((camFlags & 0xC0000000u) == 0u) && (activeCam >= 0)) {
        auto isActionDown = g_hook_action_key.installed
            ? &Reimpl_Input_IsActionKeyDown
            : EngineFunc<PFN_Input_IsActionKeyDown>(FN_Input_IsActionKeyDown);

        const bool kLeft  = (isActionDown(0x88) != 0);
        const bool kRight = (!kLeft) && (isActionDown(0x89) != 0);
        const bool kUp    = (isActionDown(0x8A) != 0);
        const bool kDown  = (!kUp) && (isActionDown(0x8B) != 0);

        const CameraScrollResult scroll = ComputeEdgeAndKeyboardScroll(
            curX,
            curY,
            maxX,
            maxY,
            camFlags,
            edgeSpeed,
            kbdSpeed,
            g_input_cfg.camera_scroll_speed,
            kLeft,
            kRight,
            kUp,
            kDown);

        outX = scroll.clampedX;
        outY = scroll.clampedY;

        EngineFunc<PFN_Camera_ApplyScrollVel>(FN_Camera_ApplyScrollVel)(activeCam, scroll.vx, scroll.vy);
        for (int vpIdx = 0; vpIdx < 3; ++vpIdx) {
            uint8_t* vp = viewports[vpIdx];
            if (vp != nullptr && *reinterpret_cast<int32_t*>(vp + 4) != activeCam) {
                EngineFunc<PFN_Camera_ApplyScrollVel>(FN_Camera_ApplyScrollVel)(vpIdx, 0.0f, 0.0f);
            }
        }

        if ((camFlags & 0x01000000u) == 0u) {
            if (isActionDown(0x8C) != 0) {
                if ((camFlags & 0x2000u) == 0u) {
                    applyTilt(activeCam, -kbdSpeed);
                } else {
                    applyZoom(activeCam, kbdSpeed);
                }
            } else if (isActionDown(0x8D) != 0) {
                if ((camFlags & 0x2000u) == 0u) {
                    applyTilt(activeCam, kbdSpeed);
                } else {
                    applyZoom(activeCam, -kbdSpeed);
                }
            } else if (isActionDown(0x8E) != 0) {
                applyZoom(activeCam, -kbdSpeed);
            } else if (isActionDown(0x8F) != 0) {
                applyZoom(activeCam, kbdSpeed);
            } else if (static_cast<int16_t>(camFlags) >= 0) {
                if (isActionDown(0x90) != 0) {
                    applyRotate(activeCam, -kbdSpeed);
                } else if (isActionDown(0x91) != 0) {
                    applyRotate(activeCam, kbdSpeed);
                }
            }
        }
    } else {
        ComputeEdgeAxis(curX, maxX, outX);
        ComputeEdgeAxis(curY, maxY, outY);
    }

    // 7. Zapis pozycji myszy i okresowe ticki gry
    mouseX8 = outX * 8;
    mouseY8 = outY * 8;
    EngineGlobal<uint32_t>(ADDR_g_MouseWheelOrExtra) = savedWheel;

    const uint32_t animCounter = EngineGlobal<uint32_t>(ADDR_g_Anim20HzCounter);
    const uint32_t tickDiv     = EngineGlobal<uint32_t>(ADDR_g_InputTickDivisor);
    if (tickDiv != 0 && (animCounter % tickDiv) == 0u) {
        EngineFunc<PFN_Game_PeriodicTick>(FN_Game_PeriodicTick20)(0u);
    }

    auto& delayCnt = EngineGlobal<int32_t>(ADDR_g_InputDelayCountdown);
    if (delayCnt != 0) {
        --delayCnt;
        if (delayCnt == 0) {
            EngineFunc<PFN_Game_PeriodicTick>(FN_Game_OnDelayCountdownZero)(0u);
        }
    }

    if (EngineGlobal<int32_t>(ADDR_g_GameState) < 4) {
        EngineFunc<PFN_Game_UpdateSubTick>(FN_Game_UpdateSubTick)();
        if (EngineFunc<PFN_Simulation_IsPaused>(FN_Simulation_IsPaused)() != 0 &&
            (animCounter % 0x0Bu) == 0u) {
            EngineFunc<PFN_Game_PeriodicTick>(FN_Game_PeriodicTick11)(0u);
        }
    }

    EngineFunc<PFN_UI_UpdateCursorState>(FN_UI_UpdateCursorState)();
    EngineFunc<PFN_UI_PostInputUpdate>(FN_UI_PostInputUpdate)(param_1);
}

uint32_t __cdecl Reimpl_UI_DispatchInputEvent(int msg, uint32_t* ptOrKey, uint32_t modFlags) {
    using namespace fa_engine;

    static bool s_speed_hud_mouse_captured = false;
    if (g_input_cfg.show_speed_hud) {
        if (!IsSpeedHudVisibleNow() || EngineGlobal<const void*>(ADDR_g_pFocusedWidget) != nullptr) {
            s_speed_hud_mouse_captured = false;
        } else if (ptOrKey != nullptr && (msg == 0x201 || msg == 0x202 || msg == 0x203 || msg == 0x210)) {
            const SpeedHudLayout layout = ComputeLiveSpeedHudLayout(
                EngineGlobal<int32_t>(ADDR_g_ScreenWidth),
                EngineGlobal<int32_t>(ADDR_g_ScreenHeight));
            const int32_t mx = static_cast<int32_t>(ptOrKey[0]);
            const int32_t my = static_cast<int32_t>(ptOrKey[1]);
            const bool inPanel = PointInSpeedHudRect(layout.panel, mx, my);

            if (msg == 0x201 || msg == 0x203) {
                if (inPanel) {
                    s_speed_hud_mouse_captured = true;
                    const int btn = HitTestSpeedHud(layout, mx, my);
                    if (btn >= 0) {
                        HandleSpeedHudClick(btn, mx, my);
                    }
                    return 1u;
                }
            } else if (msg == 0x210) {
                if (s_speed_hud_mouse_captured || inPanel) {
                    return 1u;
                }
            } else if (msg == 0x202) {
                if (s_speed_hud_mouse_captured || inPanel) {
                    s_speed_hud_mouse_captured = false;
                    return 1u;
                }
            }
        }
    }

    static bool s_speed_key_latched[6] = {};
    auto speedKeySlot = [](uint32_t dik) -> int {
        switch (dik & 0xFFu) {
            case 0x1Au: return 0; // DIK_LBRACKET '['
            case 0x1Bu: return 1; // DIK_RBRACKET ']'
            case 0x2Bu: return 2; // DIK_BACKSLASH '\'
            case 0x4Eu: return 3; // DIK_ADD Num+
            case 0x4Au: return 4; // DIK_SUBTRACT Num-
            case 0x37u: return 5; // DIK_MULTIPLY Num*
            default:    return -1;
        }
    };

    if (g_input_cfg.enable_speed_hotkeys && ptOrKey != nullptr) {
        const uint32_t dik = ptOrKey[0] & 0xFFu;
        const int slot = speedKeySlot(dik);
        if (msg == 0x101) {
            if (dik == 0x38u) { // LAlt puszczony -> odblokuj wszystkie zatrzaski
                for (bool& latched : s_speed_key_latched) {
                    latched = false;
                }
            } else if (slot >= 0) {
                s_speed_key_latched[slot] = false;
            }
        } else if (msg == 0x100 && slot >= 0) {
            const auto* kbdState = reinterpret_cast<const uint8_t*>(ADDR_g_DirectInputKeyState);
            const bool laltDown  = (kbdState[0x38] & 0x80u) != 0u;
            const bool ctrlDown  = ((modFlags & 0x08u) != 0u) || (((kbdState[0x1D] | kbdState[0x9D]) & 0x80u) != 0u);
            const bool shiftDown = ((modFlags & 0x04u) != 0u) || (((kbdState[0x2A] | kbdState[0x36]) & 0x80u) != 0u);
            const bool wasLatched = s_speed_key_latched[slot];

            SpeedHotkeyGuardInput spdGuard{};
            spdGuard.enableSpeedHotkeys = true;
            spdGuard.msg                = msg;
            spdGuard.dikCode            = dik;
            spdGuard.modFlags           = modFlags;
            spdGuard.keyAlreadyLatched  = wasLatched;
            spdGuard.kbdState           = kbdState;
            spdGuard.gameState          = EngineGlobal<int32_t>(ADDR_g_GameState);
            spdGuard.modalOverlayFlags  = EngineGlobal<uint32_t>(ADDR_g_ModalOverlayFlags);
            spdGuard.focusedWidget      = EngineGlobal<const void*>(ADDR_g_pFocusedWidget);

            const SpeedHotkeyAction spdAct = EvaluateSpeedHotkeyAction(spdGuard);

            if (g_input_cfg.log_verbose && g_input_log && laltDown) {
                const char* decName =
                    (spdAct == SpeedHotkeyAction::Increase) ? "Increase" :
                    (spdAct == SpeedHotkeyAction::Decrease) ? "Decrease" :
                    (spdAct == SpeedHotkeyAction::Reset)    ? "Reset" : "PassThrough";
                g_input_log(
                    "[SimSpeedGuard] msg=0x%X dik=0x%02X mod=0x%02X lalt=%d ctrl=%d shift=%d "
                    "latched=%d gs=%d modal=0x%X focus=%p -> %s",
                    msg,
                    static_cast<unsigned>(dik),
                    static_cast<unsigned>(modFlags & 0xFFu),
                    laltDown ? 1 : 0,
                    ctrlDown ? 1 : 0,
                    shiftDown ? 1 : 0,
                    wasLatched ? 1 : 0,
                    static_cast<int>(spdGuard.gameState),
                    static_cast<unsigned>(spdGuard.modalOverlayFlags),
                    spdGuard.focusedWidget,
                    decName);
            }

            if (spdAct != SpeedHotkeyAction::PassThrough) {
                s_speed_key_latched[slot] = true;
                ApplySpeedHotkeyAction(spdAct, dik);
                return 1u;
            }
            if (wasLatched && laltDown && !ctrlDown && !shiftDown &&
                (spdGuard.gameState == 0 || spdGuard.gameState == 1)) {
                return 1u;
            }
        }
    }

    const bool isEscKeyMsg = (ptOrKey != nullptr) &&
                             ((msg == 0x100) || (msg == 0x101)) &&
                             (((ptOrKey[0] & 0xFFu) == 0x01u) || ((ptOrKey[1] & 0xFFu) == 0x1Bu));

    if (g_input_cfg.esc_opens_menu && isEscKeyMsg) {
        uint8_t* hudCtrl     = EngineGlobal<uint8_t*>(ADDR_g_pTooltipOrHudCtrl);
        int32_t* menuBar     = hudCtrl ? *reinterpret_cast<int32_t**>(hudCtrl + 0x3EC) : nullptr;
        int32_t* menuBtn     = nullptr;
        int32_t* activeSub   = nullptr;
        if (menuBar != nullptr) {
            activeSub = reinterpret_cast<int32_t*>(menuBar[0x21]);
            const int32_t childCount = menuBar[0x1C];
            auto** children = reinterpret_cast<int32_t**>(menuBar[0x1B]);
            if (childCount > 0 && children != nullptr) {
                menuBtn = children[0];
            }
        }

        EscMenuGuardInput guard{};
        guard.escOpensMenu       = g_input_cfg.esc_opens_menu;
        guard.msg                = msg;
        guard.dikCode            = ptOrKey[0];
        guard.modFlags           = modFlags;
        guard.kbdState           = reinterpret_cast<const uint8_t*>(ADDR_g_DirectInputKeyState);
        guard.gameState          = EngineGlobal<int32_t>(ADDR_g_GameState);
        guard.uiModeState        = EngineGlobal<int32_t>(ADDR_g_UiModeState);
        guard.modalOverlayFlags  = EngineGlobal<uint32_t>(ADDR_g_ModalOverlayFlags);
        guard.cameraControlFlags = EngineGlobal<uint32_t>(ADDR_g_CameraControlFlags);
        guard.hudDisableMask     = EngineGlobal<uint32_t>(ADDR_g_HudDisableMask);
        guard.hudCtrl            = hudCtrl;
        guard.hudBuildMode1D0    = hudCtrl ? hudCtrl[0x1D0] : 0;
        guard.hudOrderMode25C    = hudCtrl ? hudCtrl[0x25C] : 0;
        guard.focusedWidget      = EngineGlobal<const void*>(ADDR_g_pFocusedWidget);
        guard.menuBar            = menuBar;
        guard.menuBtn            = menuBtn;
        guard.activeSubmenu      = activeSub;

        const EscMenuAction action = EvaluateEscMenuAction(guard);
        int cx = 0;
        int cy = 0;
        if (menuBtn != nullptr) {
            cx = (menuBtn[8] + menuBtn[10]) / 2;
            cy = (menuBtn[9] + menuBtn[11]) / 2;
        }

        const void* actBefore = activeSub;
        if (action == EscMenuAction::OpenHudMenu && menuBtn != nullptr) {
            auto* vtbl = *reinterpret_cast<void***>(menuBtn);
            auto onLBtnDown = reinterpret_cast<PFN_Menu_OnLButtonDown>(vtbl[0x58 / 4]);
            onLBtnDown(menuBtn, nullptr, cx, cy, 0u);
            // W 0x00754970(1) OnFocus nadpisuje menuBar[0x21] = menuBar, przez co 0x00755BA0 pomija
            // odslanianie dzieci; drugie wywolanie wchodzi w aktywny tryb i otwiera dropdown 1:1 z kliknieciem.
            if (menuBar != nullptr && menuBar[0x21] != reinterpret_cast<int32_t>(menuBtn)) {
                onLBtnDown(menuBtn, nullptr, cx, cy, 0u);
            }
        } else if (action == EscMenuAction::CloseHudMenu && activeSub != nullptr) {
            auto* vtbl = *reinterpret_cast<void***>(activeSub);
            auto onLBtnDown = reinterpret_cast<PFN_Menu_OnLButtonDown>(vtbl[0x58 / 4]);
            onLBtnDown(activeSub, nullptr, -1, -1, 0u);
        }
        const void* actAfter = menuBar ? reinterpret_cast<const void*>(menuBar[0x21]) : nullptr;

        if (g_input_cfg.log_verbose && g_input_log) {
            const char* actionName =
                (action == EscMenuAction::OpenHudMenu)  ? "OpenHudMenu" :
                (action == EscMenuAction::CloseHudMenu) ? "CloseHudMenu" : "PassThrough";
            g_input_log(
                "[EscMenu] msg=0x%X dik=0x%X vk=0x%X mod=0x%02X(raw=0x%08X) gs=%d ui=%d "
                "modal=0x%X camF=0x%08X hudMask=0x%X b1D0=%u o25C=%u focus=%p hud=%p bar=%p btn=%p "
                "actBefore=%p actAfter=%p cx=%d cy=%d -> %s",
                msg,
                static_cast<unsigned>(ptOrKey[0]),
                static_cast<unsigned>(ptOrKey[1]),
                static_cast<unsigned>(modFlags & 0xFFu),
                static_cast<unsigned>(modFlags),
                static_cast<int>(guard.gameState),
                static_cast<int>(guard.uiModeState),
                static_cast<unsigned>(guard.modalOverlayFlags),
                static_cast<unsigned>(guard.cameraControlFlags),
                static_cast<unsigned>(guard.hudDisableMask),
                static_cast<unsigned>(guard.hudBuildMode1D0),
                static_cast<unsigned>(guard.hudOrderMode25C),
                guard.focusedWidget,
                guard.hudCtrl,
                guard.menuBar,
                guard.menuBtn,
                actBefore,
                actAfter,
                cx,
                cy,
                actionName);
        }

        if (action == EscMenuAction::OpenHudMenu || action == EscMenuAction::CloseHudMenu) {
            return 1u;
        }
    }

    auto orig = g_hook_ui_dispatch_input.Trampoline<PFN_UI_DispatchInputEvent>();
    return orig ? orig(msg, ptOrKey, modFlags) : 0u;
}

bool InstallInputReimplHooks(const InputReimplConfig& cfg, InputLogFn log) {
    g_input_cfg = cfg;
    g_input_log = log;

    const bool wantScrollOrWasd =
        g_input_cfg.enable_wasd_camera ||
        (fabsf(g_input_cfg.camera_scroll_speed - 1.0f) > 0.001f);
    const bool wantSuppressHook =
        g_input_cfg.enable_wasd_camera && g_input_cfg.suppress_wasd_unit_hotkeys;
    const bool wantUiDispatchHook =
        g_input_cfg.esc_opens_menu || g_input_cfg.enable_speed_hotkeys || g_input_cfg.show_speed_hud;

    bool okAction = true;
    bool okUpdateInput = true;
    if (wantScrollOrWasd) {
        // Prolog 0x0049AF20 (Input_IsActionKeyDown) zweryfikowany w bin/FA.ex2:
        // 55 8b ec a1 60 27 10 01 85 c0 75 32 83 3d a0 bf
        static const uint8_t kSigInputActionKey[16] = {
            0x55, 0x8B, 0xEC, 0xA1, 0x60, 0x27, 0x10, 0x01,
            0x85, 0xC0, 0x75, 0x32, 0x83, 0x3D, 0xA0, 0xBF
        };

        okAction = g_hook_action_key.Install(
            fa_engine::FN_Input_IsActionKeyDown,
            kSigInputActionKey,
            sizeof(kSigInputActionKey),
            8,
            reinterpret_cast<void*>(&Reimpl_Input_IsActionKeyDown));

        // Prolog 0x00422710 (Game_UpdateInputAndEdgeScroll) zweryfikowany w bin/FA.ex2:
        // 55 8B EC 83 EC 1C A1 74 ED 82 00 84 E4 79 2F A1 (stealLen=6: push ebp; mov ebp,esp; sub esp,1c)
        static const uint8_t kSigUpdateInput[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0xA1, 0x74,
            0xED, 0x82, 0x00, 0x84, 0xE4, 0x79, 0x2F, 0xA1
        };
        okUpdateInput = g_hook_update_input.Install(
            fa_engine::FN_Game_UpdateInputEdge,
            kSigUpdateInput,
            sizeof(kSigUpdateInput),
            6,
            reinterpret_cast<void*>(&Reimpl_Game_UpdateInputAndEdgeScroll));
    }

    bool okSuppress = true;
    if (wantSuppressHook) {
        // Prolog 0x0049AFE0 (Input_DispatchHotkey) zweryfikowany w bin/FA.ex2:
        // 55 8B EC 83 EC 08 89 4D FC E8 52 D4 FD FF 85 C0 (stealLen=9 przed call @ +9, ret 8)
        static const uint8_t kSigDispatchHotkey[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x89, 0x4D,
            0xFC, 0xE8, 0x52, 0xD4, 0xFD, 0xFF, 0x85, 0xC0
        };
        okSuppress = g_hook_dispatch_hotkey.Install(
            fa_engine::FN_Input_DispatchHotkey,
            kSigDispatchHotkey,
            sizeof(kSigDispatchHotkey),
            9,
            reinterpret_cast<void*>(&Reimpl_Input_DispatchHotkey));
    }

    bool okUiDispatchHook = true;
    if (wantUiDispatchHook) {
        // Prolog 0x00421670 (UI_DispatchInputEvent) zweryfikowany w bin/FA.ex2:
        // 55 8b ec 83 ec 08 a1 74 ed 82 00 53 f7 d0 56 57 (stealLen=6: push ebp; mov ebp,esp; sub esp,8)
        static const uint8_t kSigDispatchInput[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0xA1, 0x74,
            0xED, 0x82, 0x00, 0x53, 0xF7, 0xD0, 0x56, 0x57
        };
        okUiDispatchHook = g_hook_ui_dispatch_input.Install(
            fa_engine::FN_UI_DispatchInputEvent,
            kSigDispatchInput,
            sizeof(kSigDispatchInput),
            6,
            reinterpret_cast<void*>(&Reimpl_UI_DispatchInputEvent));
    }

    if (log) {
        log("InputReimpl: actionHook=%s, updateInputHook=%s, suppressHook=%s, uiDispatchHook=%s "
            "(EnableWasdCamera=%d, SuppressWasdUnitHotkeys=%d, CameraScrollSpeed=%.2f, EscOpensMenu=%d, EnableSpeedHotkeys=%d, ShowSpeedHud=%d)",
            wantScrollOrWasd ? (okAction ? "OK" : "FAILED") : "off",
            wantScrollOrWasd ? (okUpdateInput ? "OK" : "FAILED") : "off",
            wantSuppressHook ? (okSuppress ? "OK" : "FAILED") : "off",
            wantUiDispatchHook ? (okUiDispatchHook ? "OK" : "FAILED") : "off",
            g_input_cfg.enable_wasd_camera ? 1 : 0,
            g_input_cfg.suppress_wasd_unit_hotkeys ? 1 : 0,
            g_input_cfg.camera_scroll_speed,
            g_input_cfg.esc_opens_menu ? 1 : 0,
            g_input_cfg.enable_speed_hotkeys ? 1 : 0,
            g_input_cfg.show_speed_hud ? 1 : 0);
    }
    return okAction && okSuppress && okUpdateInput && okUiDispatchHook;
}

void UninstallInputReimplHooks() {
    g_hook_ui_dispatch_input.Uninstall();
    g_hook_update_input.Uninstall();
    g_hook_dispatch_hotkey.Uninstall();
    g_hook_action_key.Uninstall();
    g_input_log = nullptr;
}

} // namespace fa_reimpl
