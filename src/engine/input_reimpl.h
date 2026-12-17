#pragma once
/**
 * input_reimpl.h — Reimplementacja 1:1 w C++ odczytu klawiszy sterowania kamera
 * w FA.ex2 (Input_IsActionKeyDown @ 0x0049AF20, wolanej z Game_UpdateInputAndEdgeScroll
 * @ 0x00422710) z opcjonalna obsluga W/A/S/D.
 */

#include <stdint.h>

namespace fa_reimpl {

struct InputReimplConfig {
    bool  enable_wasd_camera         = false; // false = zachowanie 1:1, true = W/A/S/D jak strzalki kamery
    bool  suppress_wasd_unit_hotkeys = false; // gdy enable_wasd_camera==true: blokuje gołe skroty jednostek W/A/S/D
    float camera_scroll_speed        = 1.0f;  // 1.0 = zachowanie 1:1 (zakres 0.25..4.0)
    bool  esc_opens_menu             = false; // true = ESC w trakcie misji otwiera/zamyka pasek Menu HUD
    bool  enable_speed_hotkeys       = false; // true = LAlt+[/]/\ zmieniaja SimSpeedScale w locie (SP)
    bool  show_speed_hud             = false; // true = klikniecia mysza na widgecie SpeedHud zmieniaja SimSpeedScale (SP)
    bool  log_verbose                = false; // true = log diagnostyczny [EscMenu] dla zdarzen ESC
};

enum class EscMenuAction : int {
    PassThrough  = 0,
    OpenHudMenu  = 1,
    CloseHudMenu = 2
};

struct EscMenuGuardInput {
    bool           escOpensMenu;
    int            msg;
    uint32_t       dikCode;
    uint32_t       modFlags;
    const uint8_t* kbdState;
    int32_t        gameState;
    int32_t        uiModeState;
    uint32_t       modalOverlayFlags;
    uint32_t       cameraControlFlags;
    uint32_t       hudDisableMask;
    const void*    hudCtrl;
    uint8_t        hudBuildMode1D0;
    uint8_t        hudOrderMode25C;
    const void*    focusedWidget;
    const void*    menuBar;
    const void*    menuBtn;
    const void*    activeSubmenu;
};

struct CameraScrollResult {
    float   vx;
    float   vy;
    int32_t clampedX;
    int32_t clampedY;
    bool    usedEdgeScroll;
};

typedef void (*InputLogFn)(const char* fmt, ...);

/**
 * Czysta funkcja ewaluacji akcji kamery (latwa do testow jednostkowych offline):
 *   actionId: 0x88=Left, 0x89=Right, 0x8A=Up, 0x8B=Down, 0x8C..0x91=Zoom/Tilt/Rotate.
 * Blokuje klawisze, gdy aktywny jest widget edycji tekstu (`focusedWidget != nullptr`)
 * lub gdy gra jest w menu (`gameState >= 4`).
 */
uint8_t EvaluateCameraActionKey(
    int actionId,
    const void* focusedWidget,
    int32_t gameState,
    const int32_t* actionToSlot,
    const uint32_t* hotkeyTable,
    const uint8_t* kbdState,
    bool enableWasd);

/**
 * Czysta funkcja sprawdzajaca, czy dyspozytor skrotow jednostek (0x0049AFE0) powinien
 * wyciszyc klawisz W/A/S/D, aby przesuwanie kamery z zaznaczonym czolgiem nie wywolywalo
 * przypadkiem akcji Wall/Attack/Stop/DivideSquad.
 * Przepuszcza kombinacje z Ctrl/Alt/Shift oraz aktywne pola tekstowe/menu.
 */
bool ShouldSuppressWasdUnitHotkey(
    int dikCode,
    const void* focusedWidget,
    int32_t gameState,
    const uint8_t* kbdState,
    bool enableWasd,
    bool suppressWasdHotkeys);

/**
 * Czysta funkcja obliczajaca wektor przesuwania kamery (strefa krawedzi 1/8 ekranu
 * z priorytetem nad klawiatura) + klampowanie wspolrzednych kursora z 0x00422710.
 */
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
    bool keyDown);

/**
 * Czysta funkcja straznikow QoL EscOpensMenu: decyduje, czy nacisniecie ESC (WM_KEYDOWN=0x100, DIK=0x01)
 * ma otworzyc pasek Menu HUD, zamknac otwarte podmenu Menu, czy przejsc natywnie przez silnik
 * (czat/dialogi/menu glowne/tryb budowy/modyfikatory/key-repeat).
 */
EscMenuAction EvaluateEscMenuAction(const EscMenuGuardInput& in);

// Reimplementacja 1:1 funkcji 0x0049AF20 (__cdecl)
uint32_t __cdecl Reimpl_Input_IsActionKeyDown(int actionId);

// Hook funkcji 0x0049AFE0 (Input_DispatchHotkey: __thiscall, ret 0x08)
int __fastcall Reimpl_Input_DispatchHotkey(void* thisPtr, void* edx, int dikCode, int isKeyDown);

// Pelna reimplementacja 1:1 funkcji 0x00422710 (Game_UpdateInputAndEdgeScroll: __cdecl)
void __cdecl Reimpl_Game_UpdateInputAndEdgeScroll(uint32_t param_1);

// Hook dyspozytora wejscia UI 0x00421670 (UI_DispatchInputEvent: __cdecl, zwraca 1=obsluzono / 0=zignorowano)
uint32_t __cdecl Reimpl_UI_DispatchInputEvent(int msg, uint32_t* ptOrKey, uint32_t modFlags);

bool InstallInputReimplHooks(const InputReimplConfig& cfg, InputLogFn log);
void UninstallInputReimplHooks();

} // namespace fa_reimpl
