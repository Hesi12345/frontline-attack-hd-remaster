#pragma once
/**
 * engine_globals.h — Spis poznanych zmiennych globalnych i funkcji silnika FA.ex2
 * (Frontline Attack: War Over Europe, build PE TimeDateStamp=0x3D6A3BC5, ImageBase=0x00400000).
 *
 * Adresy zweryfikowane w Ghidrze podczas Etapów 2-5.
 */

#include <stdint.h>

#if defined(_WIN32) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif
#ifdef _WIN32
#include <windows.h>
#endif

namespace fa_engine {

template <typename T>
inline T& EngineGlobal(uintptr_t addr) {
    return *reinterpret_cast<T*>(addr);
}

template <typename Fn>
inline Fn EngineFunc(uintptr_t addr) {
    return reinterpret_cast<Fn>(addr);
}

// -----------------------------------------------------------------------------
// Okno, instancja, Direct3D8
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_hInstance          = 0x0085B778; // HINSTANCE z WinMain
constexpr uintptr_t ADDR_g_hMainWnd           = 0x0085B7CC; // HWND glownego okna ("EARTH2150_GAME")
constexpr uintptr_t ADDR_g_pD3D8              = 0x00B68BB0; // IDirect3D8*
constexpr uintptr_t ADDR_g_pD3DDevice8        = 0x00B68B58; // IDirect3DDevice8*
constexpr uintptr_t ADDR_g_D3DPresentParams   = 0x00B68AF8; // D3DPRESENT_PARAMETERS (52 bajty)
constexpr uintptr_t ADDR_g_D3DLastHr          = 0x00B68BB8; // HRESULT ostatniej operacji D3D8
constexpr uintptr_t ADDR_g_IsRendererReady    = 0x00B6A0B8; // int (1 gdy urzadzenie D3D8 zainicjowane)
constexpr uintptr_t ADDR_g_pGraphicsAdapters  = 0x00B69F58; // wyliczone adaptery i tryby

// -----------------------------------------------------------------------------
// Rozdzielczosc, viewport, kamera i macierze projekcji
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_ScreenWidth        = 0x00B69EF8; // uint32_t szerokosc backbuffera (px)
constexpr uintptr_t ADDR_g_ScreenHeight       = 0x00B69EF4; // uint32_t wysokosc backbuffera (px)
constexpr uintptr_t ADDR_g_ScreenWidthF       = 0x00B69F6C; // float szerokosc ekranu
constexpr uintptr_t ADDR_g_ScreenHeightF      = 0x00B69F68; // float wysokosc ekranu
constexpr uintptr_t ADDR_g_HalfWidthPxF       = 0x00B69EF0; // float szerokosc / 2
constexpr uintptr_t ADDR_g_HalfHeightPxF      = 0x00B69EEC; // float wysokosc / 2
constexpr uintptr_t ADDR_g_InvHalfWidthF      = 0x00B69EE8; // float 1.0 / (szerokosc / 2)
constexpr uintptr_t ADDR_g_InvHalfHeightF     = 0x00B69EE4; // float 1.0 / (wysokosc / 2)
constexpr uintptr_t ADDR_g_IsFullscreen       = 0x00B69EE0; // uint32_t flaga trybu pelnoekranowego

// Wartosci pomocnicze viewportu wyliczane w 0x006BAB90 (D3D8_SetupDeviceStatesAndViewport)
constexpr uintptr_t ADDR_g_NegHalfWidthF      = 0x00B69FC4; // float -(Width >> 1)
constexpr uintptr_t ADDR_g_HalfWidthF         = 0x00B69FC8; // float  (Width >> 1)
constexpr uintptr_t ADDR_g_HalfHeightF        = 0x00B69FCC; // float  (Height >> 1)
constexpr uintptr_t ADDR_g_HalfWidthDupF      = 0x00B69FD0; // float  (Width >> 1)

// Macierze D3DX 4x4 (16 floatow) budowane w 0x006DE980 / 0x006DEB90
// UWAGA: w 0x006DE980 i 0x006DEB90 wywolanie D3DXMatrixPerspectiveFovLH (0x007BD3BF)
// ma na sztywno fovY=0x3EF755DC (~0.483077 rad / ~27.68 deg) oraz aspect=0xBFAA3D71 (-1.33f).
constexpr uintptr_t ADDR_g_MatView            = 0x00B69C88; // float[16] D3DXMatrixLookAtLH
constexpr uintptr_t ADDR_g_MatProj            = 0x00B69C48; // float[16] D3DXMatrixPerspectiveFovLH
constexpr uintptr_t ADDR_g_MatViewProj        = 0x00B69C08; // float[16] View * Proj (glowna kamera)
constexpr uintptr_t ADDR_g_MatViewProjAlt     = 0x00B69BC8; // float[16] View * Proj (drugi wariant projekcji)

// Stan kamery uzywany w 0x006DE980 / 0x006DEA80 / 0x006DEB90
constexpr uintptr_t ADDR_g_CameraTargetX      = 0x00B69420; // float cel kamery X
constexpr uintptr_t ADDR_g_CameraTargetY      = 0x00B69424; // float cel kamery Y
constexpr uintptr_t ADDR_g_CameraTargetZ      = 0x00B69418; // float cel kamery Z
constexpr uintptr_t ADDR_g_CameraDistance     = 0x00B69428; // float dystans kamery
constexpr uintptr_t ADDR_g_CamDirCosYaw       = 0x00B6946C; // float składowa X wektora patrzenia
constexpr uintptr_t ADDR_g_CamDirSinYaw       = 0x00B69474; // float składowa Y wektora patrzenia
constexpr uintptr_t ADDR_g_CamDirSinPitch     = 0x00B69478; // float składowa Z (pochylenie)
constexpr uintptr_t ADDR_g_CamDirCosPitch     = 0x00B6947C; // float rzut poziomy cos(pitch)
constexpr uintptr_t ADDR_g_CamNearZ           = 0x0084AAB4; // float near clip plane
constexpr uintptr_t ADDR_g_CamFarZ            = 0x0084AAB0; // float far clip plane (domyslnie 580.0)
constexpr uintptr_t ADDR_g_CamZoomMax         = 0x0084AAD4; // float maksymalne oddalenie kamery (domyslnie 30.0 / camera.dat 20.0)
constexpr uintptr_t ADDR_g_CamZoomMin         = 0x0084AAD8; // float minimalne oddalenie kamery
constexpr uintptr_t ADDR_g_CamZoomLockActive  = 0x00B69D10; // int (1 gdy nadpisany limit oddalenia)
constexpr uintptr_t ADDR_g_CamZoomLockVal     = 0x00B69D14; // float alternatywny limit oddalenia

// -----------------------------------------------------------------------------
// Mgla odleglosciowa / atmosferyczna (CPU + shadery, 0x00707730 / 0x00707FB0 / 0x0070DE60)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_FogFadeBand        = 0x0084C374; // uint32_t szerokosc przejscia mgly (domyslnie 8)
constexpr uintptr_t ADDR_g_FogDrawDistMin     = 0x0084C384; // float minimalny dystans mgly terenu
constexpr uintptr_t ADDR_g_FogDrawDist        = 0x0084C388; // float aktualny dystans mgly terenu (domyslnie 50.0)
constexpr uintptr_t ADDR_g_FogDrawDistMax     = 0x0084C38C; // float maksymalny dystans mgly terenu
constexpr uintptr_t ADDR_g_FogSlope           = 0x010FD498; // float wspolczynnik mgly atmosferycznej (* pow(dist, exp))
constexpr uintptr_t ADDR_g_FogExp             = 0x010FD49C; // float wykladnik mgly atmosferycznej
constexpr uintptr_t ADDR_g_FogOffset          = 0x010FD4A0; // float offset mgly atmosferycznej

// -----------------------------------------------------------------------------
// Zegar, watek symulacji (0x0040A620) i petla glowna (MainLoop 0x0040A380)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_CpuTicksPerMs      = 0x010FD5EC; // uint32_t skalibrowane cykle RDTSC na ms
constexpr uintptr_t ADDR_g_FrameStartTSC      = 0x0085B790; // uint64_t poczatkowy stempel RDTSC klatki
constexpr uintptr_t ADDR_g_SimNextTickTSC     = 0x0085B7B0; // uint64_t stempel nastepnego ticka symulacji
constexpr uintptr_t ADDR_g_SimMaxAheadTSC     = 0x0085B780; // uint64_t okno synchronizacji MainLoop vs symulacja
constexpr uintptr_t ADDR_g_FrameBudgetTicks   = 0x0085B788; // int32_t docelowy budzet klatki w cyklach RDTSC
constexpr uintptr_t ADDR_g_MainLoopSem        = 0x0085B7C0; // HANDLE semafor synchronizacji klatki
constexpr uintptr_t ADDR_g_ExitEvent          = 0x0085B798; // HANDLE zdarzenie wyjscia z petli
constexpr uintptr_t ADDR_g_PauseEvent         = 0x0085B7BC; // HANDLE zdarzenie wstrzymania watku glownego
constexpr uintptr_t ADDR_g_SimThreadHandle    = 0x0085B7A0; // HANDLE uchwyt watku symulacji
constexpr uintptr_t ADDR_g_SimThreadId        = 0x0085B7A4; // DWORD ID watku symulacji
constexpr uintptr_t ADDR_g_Anim20HzCounter      = 0x0085B7C4; // uint32_t licznik 20 Hz aktualizowany w MainLoop
constexpr uintptr_t ADDR_g_GameState          = 0x0083BFA0; // uint32_t stan gry (0=SP kampania, 1=SP potyczka, 2=MP, 3=edytor, 4=menu, 5=init)

// -----------------------------------------------------------------------------
// Wejscie klawiatury, skroty, focus UI (0x00422710 / 0x0049AF20)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_pFocusedWidget     = 0x01102760; // void* aktywne pole tekstowe/widget UI ( != 0 blokuje skroty )
constexpr uintptr_t ADDR_g_ActionToHotkeySlot = 0x00860410; // int32_t[] mapowanie actionId -> indeks slotu w tabeli skrotow
constexpr uintptr_t ADDR_g_HotkeyScanTable    = 0x00860C38; // uint32_t[] (krok 8 B: dikCode = table[slot * 2])
constexpr uintptr_t ADDR_g_DirectInputKeyState= 0x01102858; // uint8_t[256] bufor stanu klawiszy DirectInput (bit 0x80)
constexpr uintptr_t ADDR_g_ModifierKeyScanCodes= 0x00830A50; // uint32_t[6] {0x38,0xB8,0x1D,0x9D,0x2A,0x36} (Alt/Ctrl/Shift)
constexpr uintptr_t ADDR_g_CameraControlFlags   = 0x0082ED74; // uint32_t maska kontroli kamery (0x2000, 0x8000, 0x01000000, 0xC0000000)
constexpr uintptr_t ADDR_g_InputTickDivisor     = 0x0082ED7C; // uint32_t dzielnik tickow okresowych (domyslnie 20)
constexpr uintptr_t ADDR_g_EdgeScrollSpeed      = 0x0082ED80; // float predkosc przesuwu kamery krawedzia (domyslnie 1.0)
constexpr uintptr_t ADDR_g_KeyboardScrollSpeed  = 0x0082ED84; // float predkosc przesuwu/obrotu klawiatura (domyslnie 1.0)
constexpr uintptr_t ADDR_g_InputDelayCountdown  = 0x0085BFF8; // int32_t odliczanie klatek przed 0x004DBB60
constexpr uintptr_t ADDR_g_PendingMenuActionFlag= 0x0085C008; // int32_t flaga oczekujacej akcji UI w 0x00422710
constexpr uintptr_t ADDR_g_PendingMenuActionPtr = 0x0085C00C; // void* dane akcji UI
constexpr uintptr_t ADDR_g_CursorIconId         = 0x0085C014; // int32_t ID aktywnego kursora (0x1c domyslnie, 3 przy obrocie)
constexpr uintptr_t ADDR_g_UiModeState          = 0x0085C064; // int32_t stan UI (<4 = aktywna rozgrywka)
constexpr uintptr_t ADDR_g_CameraFollowParam    = 0x0085C068; // uint32_t parametr sledzenia kamery (0x006DD870)
constexpr uintptr_t ADDR_g_pMainUiRoot          = 0x0085C074; // void* glowny obiekt interfejsu (vcall +0xC0)
constexpr uintptr_t ADDR_g_CameraViewports      = 0x0085C07C; // void*[3] sloty viewportow kamery (PtInRect @ +8)
constexpr uintptr_t ADDR_g_ViewportMaxX         = 0x0085C0A4; // int32_t maksymalna wspolrzedna X kursora
constexpr uintptr_t ADDR_g_ViewportMaxY         = 0x0085C0A8; // int32_t maksymalna wspolrzedna Y kursora
constexpr uintptr_t ADDR_g_pTooltipOrHudCtrl    = 0x0086CB24; // void* obiekt HUD dla 0x004A78D0
constexpr uintptr_t ADDR_g_ActiveCameraIndex    = 0x00B694D8; // int32_t indeks aktywnej kamery (<0 blokuje sterowanie)
constexpr uintptr_t ADDR_g_ModalOverlayFlags    = 0x0085C10C; // uint32_t bit 0x08 = otwarty modalny overlay / briefing / dialog
constexpr uintptr_t ADDR_g_HudDisableMask       = 0x00B212A4; // uint32_t bit 0x4000 = wylaczony HUD / przerywnik
constexpr uintptr_t ADDR_g_MouseButtonFlags     = 0x01102958; // uint32_t maska przyciskow myszy i modyfikatorow (0x04=Shift,0x08=Ctrl,0x20=Alt,0x40=repeat)
constexpr uintptr_t ADDR_g_MousePosX_Fixed8     = 0x0110295C; // int32_t pozycja X myszy * 8
constexpr uintptr_t ADDR_g_MousePosY_Fixed8     = 0x01102960; // int32_t pozycja Y myszy * 8
constexpr uintptr_t ADDR_g_MouseWheelOrExtra    = 0x01102964; // uint32_t dodatkowy stan myszy/kolka

// -----------------------------------------------------------------------------
// Rejestr, VFS, parametry WW2.par i siec
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_hKeyBaseRO         = 0x01100A48; // HKEY baza rejestru tylko do odczytu (HKLM)
constexpr uintptr_t ADDR_g_hKeyBaseRW         = 0x01100A44; // HKEY baza rejestru do zapisu (HKCU)
constexpr uintptr_t ADDR_g_ParametersCRC      = 0x01102C18; // uint32_t CRC32 GUID-a PARAMETERS\WW2.par
constexpr uintptr_t ADDR_g_NetStateFlags      = 0x01102C10; // uint32_t maska bitowa stanu sieci/MP

// Baza zaladowanego pliku PAR\0 (0x004DD720 / 0x004DE200 / 0x004DE360)
constexpr uintptr_t ADDR_g_ParGroupsPtr       = 0x00871FD8; // tablica grup parametrow (Sekcja 1)
constexpr uintptr_t ADDR_g_ParGroupCount      = 0x00871FDC; // int32_t liczba grup w Sekcji 1 (np. 1080)
constexpr uintptr_t ADDR_g_ParTechsPtr        = 0x00871FEC; // tablica badan/technologii (Sekcja 2)
constexpr uintptr_t ADDR_g_ParTechCount       = 0x00871FF0; // int32_t liczba badan w Sekcji 2 (np. 3)

// -----------------------------------------------------------------------------
// Skrypty EarthC (.eco) i tablica API (0x00632DC0 / 0x006B6100 / 0x006B69C0)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_EcoApiTable        = 0x00B685EC; // uintptr_t* tablica adresow funkcji API EarthC
constexpr uintptr_t ADDR_g_EcoApiCount        = 0x00B685F0; // uint32_t liczba zarejestrowanych funkcji API (2878)

// -----------------------------------------------------------------------------
// Kluczowe adresy funkcji FA.ex2 (do hookow / reimplementacji)
// -----------------------------------------------------------------------------
constexpr uintptr_t FN_WinMain                = 0x004090A0;
constexpr uintptr_t FN_MainLoop               = 0x0040A380;
constexpr uintptr_t FN_Simulation_ThreadLoop  = 0x0040A620;
constexpr uintptr_t FN_Simulation_IsPaused    = 0x0040AAA0; // __cdecl () != 0 gdy symulacja wstrzymana (g_NetPauseSimFlag w MP lub g_PauseEvent niesygnalizowany)
constexpr uintptr_t FN_Game_PeriodicTick20    = 0x0041C200;
constexpr uintptr_t FN_UI_DispatchInputEvent  = 0x00421670; // __cdecl (int msg, POINT* ptOrKey, uint32_t modFlags)
constexpr uintptr_t FN_Game_UpdateInputEdge   = 0x00422710;
constexpr uintptr_t FN_UI_CheckModalOverlay   = 0x00427C30;
constexpr uintptr_t FN_Input_GetActiveModifierKey = 0x00468550;
constexpr uintptr_t FN_HudCtrl_OnKeyDown      = 0x0049AEE0; // __thiscall, 2 argi (dikCode, modFlags)
constexpr uintptr_t FN_Input_IsActionKeyDown  = 0x0049AF20;
constexpr uintptr_t FN_Input_DispatchHotkey   = 0x0049AFE0; // __thiscall, 2 argi (dikCode, isKeyDown), ret 0x08
constexpr uintptr_t FN_HudCtrl_CancelModeOrDeselect = 0x0049F4A0; // __thiscall, 1 arg
constexpr uintptr_t FN_HudCtrl_GetMenuBar     = 0x004A27F0; // __thiscall, 0 argow -> *(void**)(this + 0x3EC)
constexpr uintptr_t FN_UI_SetHudOption          = 0x004A78D0; // __thiscall, 1 arg (bool)
constexpr uintptr_t FN_Game_OnDelayCountdownZero = 0x004DBB60;
constexpr uintptr_t FN_Game_PeriodicTick11    = 0x00591A50;
constexpr uintptr_t FN_Game_UpdateSubTick     = 0x00591C40;
constexpr uintptr_t FN_UI_UpdateCursorState   = 0x0059AA30;
constexpr uintptr_t FN_Eco_RegisterAllApiFuncs= 0x00632DC0;
constexpr uintptr_t FN_Audio_UpdateAmbient    = 0x0069A050;
constexpr uintptr_t FN_Eco_LoadAndRelocate    = 0x006B6100;
constexpr uintptr_t FN_Eco_RelocateApiCalls   = 0x006B69C0;
constexpr uintptr_t FN_Eco_Deserialize        = 0x006B6CA0;
constexpr uintptr_t FN_Eco_RegisterApiFunc    = 0x006B7950;
constexpr uintptr_t FN_Eco_RegisterApiFuncEx  = 0x006B7CA0;
constexpr uintptr_t FN_Lan_DeserializeStream  = 0x006B8A50;
constexpr uintptr_t FN_Lan_LoadAllFromVFS     = 0x006B8D20;
constexpr uintptr_t FN_MeshSprite_Deserialize = 0x006C9930;
constexpr uintptr_t FN_Tex_LoadFromVFS        = 0x006CC430;
constexpr uintptr_t FN_Mesh_ReadHeader        = 0x006CFCB0;
constexpr uintptr_t FN_Mesh_WriteHeader       = 0x006CFF70;
constexpr uintptr_t FN_Camera_UpdateTick      = 0x006DB1F0;
constexpr uintptr_t FN_Camera_ApplyTransform  = 0x006DB710;
constexpr uintptr_t FN_Camera_ApplyScrollVel  = 0x006DCCB0;
constexpr uintptr_t FN_Camera_ApplyTilt       = 0x006DCDB0;
constexpr uintptr_t FN_Camera_ApplyRotate     = 0x006DCE10;
constexpr uintptr_t FN_Camera_ApplyZoom       = 0x006DCED0;
constexpr uintptr_t FN_Camera_SetFollowTarget = 0x006DD870;
constexpr uintptr_t FN_Camera_SelectProfile   = 0x006DE1D0;
constexpr uintptr_t FN_Camera_LoadDat         = 0x006DE290;
constexpr uintptr_t FN_Camera_BuildViewProj      = 0x006DE980;
constexpr uintptr_t FN_Camera_BuildViewProjAlt   = 0x006DEA80;
constexpr uintptr_t FN_Camera_WorldToScreenDyn   = 0x006DEB90;
constexpr uintptr_t FN_MeshPart_Deserialize      = 0x006F2240;
constexpr uintptr_t FN_Mesh3D_Deserialize        = 0x006F2E80;
constexpr uintptr_t FN_Tex_ParseFile             = 0x006F84D0;
constexpr uintptr_t FN_Tex_DecodeSubImage        = 0x006F8BE0;
constexpr uintptr_t FN_Tex_DecodeJpegIJL         = 0x006F94C0;
constexpr uintptr_t FN_UI_DispatchControlMsg     = 0x0072D5F0; // __thiscall, 1 arg
constexpr uintptr_t FN_UI_PostInputUpdate        = 0x007500D0;
constexpr uintptr_t FN_UI_HitTestOverlay         = 0x00750140;
constexpr uintptr_t FN_UI_SetFocusedWidget       = 0x007501F0; // __cdecl (void* widget, int flag)
constexpr uintptr_t FN_UI_DispatchKeyDown        = 0x00750C90; // __cdecl (uint32_t vkCode, uint32_t modFlags)
constexpr uintptr_t FN_Menu_OnLButtonDown        = 0x00755BA0; // __thiscall, 3 argi (x, y, flags), ret 0x0C
constexpr uintptr_t FN_Menu_CollapseChildren     = 0x00755E40; // __thiscall, 0 argow
constexpr uintptr_t FN_Input_PollDevices         = 0x00756E60;
constexpr uintptr_t FN_Input_GetMouseDragOrigin  = 0x00757CF0;
constexpr uintptr_t FN_Terrain_SetFogParameters  = 0x00707FB0;
constexpr uintptr_t FN_Terrain_AdjustDrawDist    = 0x0070DE60;
constexpr uintptr_t FN_Timer_ReadTSC             = 0x00718830;
constexpr uintptr_t FN_Timer_CalibrateCpuFreq    = 0x00718840;
constexpr uintptr_t FN_VFS_InitFromRegistry      = 0x0071C560; // __thiscall, 7 argow stosowych (ret 0x1c)
constexpr uintptr_t FN_VFS_MountPattern          = 0x0071DB20; // __thiscall, 2 argi stosowe (ret 0x08)
constexpr uintptr_t FN_VFS_MountArchiveOrDir     = 0x0071E120;
constexpr uintptr_t FN_VFS_LookupEntry           = 0x0071D2D0;
constexpr uintptr_t FN_Net_ExitSession           = 0x00759280;
constexpr uintptr_t FN_Net_UpdateTick            = 0x0075BDC0;
constexpr uintptr_t FN_Frame_Render              = 0x007B47D0;
constexpr uintptr_t FN_D3DXMatrixLookAtLH        = 0x007BD12F;
constexpr uintptr_t FN_D3DXMatrixPerspectiveFovLH = 0x007BD3BF;
constexpr uintptr_t FN_D3DXMatrixMultiply        = 0x007BC241;
constexpr uintptr_t FN_D3DXVec4Transform         = 0x007BC0B8;
constexpr uintptr_t FN_Par_DeserializeFile       = 0x004DD720;

// -----------------------------------------------------------------------------
// Etap 10: Kamera (UpdateTick/ApplyTransform), teren i poziomy (.lnd / .mis)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_CamSlotsPtr           = 0x00B693EC; // void* tablica slotow kamer (krok 0xD0)
constexpr uintptr_t ADDR_g_CamSlotsCount         = 0x00B693F0; // int32_t liczba slotow kamer
constexpr uintptr_t ADDR_g_CameraActiveFlag      = 0x00B69BB0; // int32_t flaga aktywacji aktualizacji kamery
constexpr uintptr_t ADDR_g_CamLastTickTSC        = 0x00B69D38; // uint64_t ostatni stempel RDTSC dla Camera_UpdateTick
constexpr uintptr_t ADDR_g_CamZAccel             = 0x0084AAC0; // float przyspieszenie Z kamery (0.07f)
constexpr uintptr_t ADDR_g_CamZDamp              = 0x0084AAC4; // float tlumienie predkosci Z kamery (0.20f)
constexpr uintptr_t ADDR_g_CamPitchClampFlag     = 0x0084AAC8; // int32_t 1 = uzyj ViewAngleMin/Max, 0 = [0, 1.5533f]
constexpr uintptr_t ADDR_g_CamViewAngleMax       = 0x0084AACC; // float maksymalny kat pochylenia kamery (rad)
constexpr uintptr_t ADDR_g_CamViewAngleMin       = 0x0084AAD0; // float minimalny kat pochylenia kamery (rad)
constexpr uintptr_t ADDR_g_CamBorderMarginFlag   = 0x0084AAEC; // int32_t uwzgledniaj margines terenu z level+0x68
constexpr uintptr_t ADDR_g_LevelSlots            = 0x0086CB70; // void*[4] sloty obiektow poziomu (.lnd)
constexpr uintptr_t ADDR_g_ActiveLevelPtr        = 0x0086CB80; // void* aktualnie aktywny obiekt poziomu
constexpr uintptr_t ADDR_g_TerrainWaterMap       = 0x009676F8; // uint16_t[256*256] mapa wysokosci/wody terenu
constexpr uintptr_t ADDR_g_TerrainHeightMap      = 0x00AEBF10; // uint16_t[256*256] mapa wysokosci terenu
constexpr uintptr_t ADDR_g_CamBoundsOverride     = 0x00B25590; // int32_t[4] nadpisane granice kamery {minX,minY,maxX,maxY}
constexpr uintptr_t ADDR_g_CamBoundsOvActive     = 0x00B255A0; // int32_t flaga aktywnosci g_CamBoundsOverride

constexpr uintptr_t FN_Level_LoadMissionPair     = 0x00476500;
constexpr uintptr_t FN_Level_GetFollowUnitCtrl   = 0x00493550; // __thiscall (ECX=g_pTooltipOrHudCtrl)
constexpr uintptr_t FN_Level_DeserializeLnd      = 0x00582390;
constexpr uintptr_t FN_Level_SerializeMission    = 0x00584240;
constexpr uintptr_t FN_Level_InspectMisAndLnd    = 0x00584CA0;
constexpr uintptr_t FN_Level_LookupWaypoint      = 0x00587390;
constexpr uintptr_t FN_Level_MissionHeaderDeser  = 0x0058E4A0;
constexpr uintptr_t FN_Level_GetPointX           = 0x0061F5F0;
constexpr uintptr_t FN_Level_GetPointY           = 0x0061F670;

// -----------------------------------------------------------------------------
// Etap 11: Frame_Render (0x007B47D0), bufor pierścieniowy i HUD Menu
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_FrameTimeRing         = 0x01103098; // float[4] bufor klatek w Frame_Render
constexpr uintptr_t ADDR_g_FrameTimeRingHead     = 0x011030A8; // int32_t head bufora klatek
constexpr uintptr_t ADDR_g_FrameTimeRingTail     = 0x011030AC; // int32_t tail bufora klatek
constexpr uintptr_t ADDR_g_TerrainDrawDistLock   = 0x010FD434; // int32_t blokada zwiekszania dystansu terenu
constexpr uintptr_t FN_Terrain_AdjustDrawDistance= 0x0070DE60; // __cdecl (float delta)

// -----------------------------------------------------------------------------
// Etap 12: Watek symulacji (Simulation_ThreadLoop @ 0x0040A620)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_SimTickHz             = 0x0082E6E8; // uint32_t bazowa czestotliwosc symulacji (Hz)
constexpr uintptr_t ADDR_g_SimTickHzSaved        = 0x0082E6EC; // uint32_t zapasowa czestotliwosc symulacji SP
constexpr uintptr_t ADDR_g_SimTickStepTSC        = 0x0085B7A8; // uint64_t krok czasowy ticka symulacji (RDTSC)
constexpr uintptr_t ADDR_g_SimResetClockFlag     = 0x0085B7B8; // uint32_t 1 = zresetuj g_SimNextTickTSC przy nastepnym ticku
constexpr uintptr_t ADDR_g_SimTickCounter        = 0x0085B7C8; // uint32_t licznik wykonanych tickow symulacji
constexpr uintptr_t ADDR_g_SimTaskQueue          = 0x0085B888; // void* kolejka zadan watku symulacji (ECX dla 0x007182D0)
constexpr uintptr_t ADDR_g_NetLatencyParam       = 0x01102C8C; // int32_t parametr wyprzedzenia sieciowego (latency/window)
constexpr uintptr_t ADDR_g_NetPauseSimFlag       = 0x01102D50; // int32_t flaga wstrzymania tickow symulacji w MP
constexpr uintptr_t ADDR_g_NetMaxAheadTicks      = 0x01102D7C; // int32_t maksymalne wyprzedzenie tickow w MP
constexpr uintptr_t ADDR_g_NetConfirmedTick      = 0x01102D80; // uint32_t ostatni potwierdzony tick w MP

constexpr uintptr_t FN_Simulation_ControlThread  = 0x0040A990; // __cdecl (int action)
constexpr uintptr_t FN_Simulation_SetTickRate    = 0x0040AF70; // __cdecl (uint32_t hz)
constexpr uintptr_t FN_Simulation_AdjustStep     = 0x0040B0F0; // __cdecl (int delta)
constexpr uintptr_t FN_Simulation_StepTick       = 0x00477C60; // __cdecl (uint32_t flags)
constexpr uintptr_t FN_Camera_UpdateSimSlots     = 0x006DB1A0; // __cdecl ()
constexpr uintptr_t FN_SimQueue_Pump             = 0x007182D0; // __thiscall (int maxItems), ECX=0x0085B888

// -----------------------------------------------------------------------------
// Etap 13: Simulation_StepTick (0x00477C60), podsystemy ticka i predkosc w locie
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_AutosaveEnabled       = 0x0083BFAC; // int32_t 1 = autozapis wlaczony
constexpr uintptr_t ADDR_g_AutosaveMinutes       = 0x0083BFB0; // int32_t interwal autozapisu (minuty)
constexpr uintptr_t ADDR_g_ViewportSlots         = 0x0085C07C; // void*[3] sloty viewportow kamery
constexpr uintptr_t ADDR_g_WorldSimTickCount     = 0x0086CB10; // uint32_t licznik tickow swiata (<3)
constexpr uintptr_t ADDR_g_pLocalHudCtrl         = 0x0086CB24; // void* lokalny kontroler gracza/HUD
constexpr uintptr_t ADDR_g_PlayerSlots           = 0x0086CB30; // void*[16] obiekty graczy (vcall +0x1C)
constexpr uintptr_t ADDR_g_MinimapForceRebuild   = 0x0086CB94; // uint32_t flaga wymuszenia przebudowy minimapy
constexpr uintptr_t ADDR_g_EditorSimTickCount    = 0x0086CBBC; // uint32_t licznik tickow edytora/menu (>=3)

constexpr uintptr_t FN_Viewport_GetSlot          = 0x00402620; // __cdecl (int idx)
constexpr uintptr_t FN_Viewport_GetCameraView    = 0x00402BE0; // __thiscall (int idx)
constexpr uintptr_t FN_Game_PerformAutosave      = 0x00472DB0; // __cdecl ()
constexpr uintptr_t FN_Viewport_GetActiveLevel   = 0x00478040; // __cdecl (int idx)
constexpr uintptr_t FN_Stats_UpdateRollingHistory= 0x004D45B0; // __cdecl ()
constexpr uintptr_t FN_Player_GetActiveLevel     = 0x004EC710; // __thiscall ()
constexpr uintptr_t FN_Level_StepTick            = 0x00585FA0; // __thiscall (uint32_t flags)
constexpr uintptr_t FN_Minimap_RebuildDirtyRect  = 0x00591720; // __cdecl (int,int,int,int,int,int)
constexpr uintptr_t FN_Minimap_FlushAndUpdate    = 0x00591A50; // __cdecl (int arg) [alias FN_Game_PeriodicTick11]
constexpr uintptr_t FN_Campaign_StepEcoScripts   = 0x0059A7F0; // __cdecl (uint32_t flags)
constexpr uintptr_t FN_Mission_CheckDelayedEnd   = 0x0059AB20; // __cdecl ()

// -----------------------------------------------------------------------------
// SpeedHud / Kompas i kolejność renderowania HUD/Kursora w Frame_Render
// -----------------------------------------------------------------------------
// (ADDR_g_pD3DDevice8 zdefiniowane wyzej pod 0x00B68B58)
constexpr uintptr_t ADDR_g_CompassLeft           = 0x0085C088; // int32_t lewa krawedz prostokata kompasu (px)
constexpr uintptr_t ADDR_g_CompassTop            = 0x0085C08C; // int32_t gorna krawedz prostokata kompasu (px)
constexpr uintptr_t ADDR_g_CompassRight          = 0x0085C090; // int32_t prawa krawedz prostokata kompasu (px)
constexpr uintptr_t ADDR_g_CompassBottom         = 0x0085C094; // int32_t dolna krawedz prostokata kompasu (px)

constexpr uintptr_t FN_Hud_UpdateCompassRect     = 0x0041C430; // __cdecl (int vpIdx) wylicza 0085C088..0085C094 (wys.*0.1)
constexpr uintptr_t FN_Hud_RenderCompassAndUI    = 0x00422F40; // __cdecl () rysuje kompas i UI
constexpr uintptr_t FN_Cursor_Render             = 0x007B73A0; // __cdecl (int* renderObj) rysuje kursor myszy
constexpr uintptr_t FN_Cursor_DrawSprite         = 0x007B7850; // __cdecl (...) rysuje sprite kursora bezposrednio na D3D8
constexpr uintptr_t FN_Hud_RenderCompass         = 0x007B85B0; // __cdecl (l,t,r,b,angle) rysuje kompas na D3D8

// -----------------------------------------------------------------------------
// Etap 14: Podsystemy symulacji (Campaign_StepEcoScripts, Mission_CheckDelayedEnd,
//          Stats_UpdateRollingHistory, Level_StepTick @ 0x00585FA0)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_DelayedSoundListPtr   = 0x00B2120C; // void* tablica opoznionych dzwiekow kampanii (krok 0x0C)
constexpr uintptr_t ADDR_g_DelayedSoundCount     = 0x00B21210; // int32_t liczba wpisow opoznionych dzwiekow
constexpr uintptr_t ADDR_g_ActiveMissionIndex    = 0x00B21234; // uint32_t aktywny indeks misji z poziomu
constexpr uintptr_t ADDR_g_MissionUiRefreshFlg   = 0x00B21238; // int32_t flaga odswiezenia UI po zakonczeniu misji
constexpr uintptr_t ADDR_g_MissionEndDeferred    = 0x00B2123C; // int32_t flaga odroczenia konca misji (np. przerywnik)
constexpr uintptr_t ADDR_g_MissionEndPending     = 0x00B21240; // int32_t flaga oczekujacego konca/zmiany misji
constexpr uintptr_t ADDR_g_CampaignEcoDivisors   = 0x00B21244; // uint32_t[8] dzielniki tickow timerow .eco kampanii
constexpr uintptr_t ADDR_g_CampaignEcoParam      = 0x00B21264; // uint32_t parametr przekazywany do zdarzen .eco (1/2)
constexpr uintptr_t ADDR_g_MissionEndResult      = 0x00B21294; // int32_t kod wyniku misji (-1 = brak)
constexpr uintptr_t ADDR_g_pCampaignEcoVm        = 0x00B212AC; // void* maszyna wirtualna skryptow .eco kampanii
constexpr uintptr_t ADDR_g_CampaignEcoEventId    = 0x0083F218; // int32_t oczekujace zdarzenie .eco (-1 = brak)
constexpr uintptr_t ADDR_g_RollingStatBuffers    = 0x00871EA8; // uint32_t[2][9] bufor kroczacych statystyk (krok 0x24)
constexpr uintptr_t ADDR_g_LevelSpatialGrid      = 0x00B1BF10; // void*[64*64] siatka 4x4 kafelkow obiektow poziomu

constexpr uintptr_t FN_Mission_FlushUiState      = 0x00473FE0; // __cdecl ()
constexpr uintptr_t FN_Mission_TriggerEnd        = 0x004740F0; // __cdecl (int result)
constexpr uintptr_t FN_Level_FinishMission       = 0x004777A0; // __cdecl (void* level0, int arg)
constexpr uintptr_t FN_Mission_IsEndBlocked      = 0x00478450; // __cdecl () -> int
constexpr uintptr_t FN_Campaign_OnMissionSwap    = 0x00479690; // __cdecl (uint32_t missionId, int arg)
constexpr uintptr_t FN_Campaign_HasPostAction    = 0x004797C0; // __cdecl () -> int
constexpr uintptr_t FN_Campaign_RunPostAction    = 0x004A72D0; // __cdecl ()
constexpr uintptr_t FN_FxChain_StepTick          = 0x004DA460; // __thiscall (void* level) -> int, ret 4
constexpr uintptr_t FN_RefObjPtr_Release         = 0x00502BE0; // __thiscall () zwalnia *ECX
constexpr uintptr_t FN_Level_StepDelayedEvents   = 0x0058D350; // __thiscall ()
constexpr uintptr_t FN_Level_StepProjectiles     = 0x0058D680; // __thiscall ()
constexpr uintptr_t FN_Weather_StepTick          = 0x00596FB0; // __thiscall (uint32_t flags), ret 4 (ECX=level+0x13C)
constexpr uintptr_t FN_LevelEco_StepTick         = 0x005F0C70; // __thiscall (uint32_t flags), ret 4 (ECX=*(level+0x20))
constexpr uintptr_t FN_Audio_PlaySound2D         = 0x00699B90; // __cdecl (void* snd)
constexpr uintptr_t FN_Audio_PlaySoundChannel    = 0x0069AC30; // __cdecl (void* snd, int ch)
constexpr uintptr_t FN_Sound_LoadOrGetWaveAsset  = 0x006A5C20; // __cdecl (const char* name, int, int) -> void*
constexpr uintptr_t FN_EcoVm_DispatchTimer       = 0x006B45A0; // __stdcall (void* vm, int idx)
constexpr uintptr_t FN_EcoVm_DispatchEvent2      = 0x006B45D0; // __stdcall (void* vm, int ev, uint32_t p1, uint32_t p2)
constexpr uintptr_t FN_EcoVm_DispatchEvent1      = 0x006B4690; // __stdcall (void* vm, int ev, int p1)
constexpr uintptr_t FN_EcoVm_StepFrame           = 0x006B46F0; // __stdcall (void* vm)
constexpr uintptr_t FN_IntArray_SetSize          = 0x006C2500; // __thiscall (int newSize, int growBy, int zeroInit), ret 0x0C
constexpr uintptr_t FN_Engine_AllocZeroed        = 0x00718B90; // __cdecl (uint32_t bytes) -> void*
constexpr uintptr_t FN_Crt_Free                  = 0x007F3D3A; // __cdecl (void* ptr)
constexpr uintptr_t FN_Crt_Memmove               = 0x007F4710; // __cdecl (void* dst, const void* src, size_t n)

// -----------------------------------------------------------------------------
// Etap 15: Podsystemy Level_StepTick (world_reimpl), pogoda i minimapa/FoW
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_RngSeedWeather        = 0x0084D068; // uint32_t seed LCG pogody (Weather_StepTick)
constexpr uintptr_t ADDR_g_MinimapDirtyReset0    = 0x00B2014C; // uint32_t flaga brudnego regionu minimapy [0..3]
constexpr uintptr_t ADDR_g_MinimapSelBoxRect     = 0x00B2015C; // int32_t[4] prostokat zaznaczenia/obszaru na minimapie
constexpr uintptr_t ADDR_g_MinimapSelBoxActive   = 0x00B2016C; // int32_t flaga aktywnosci boxa minimapy
constexpr uintptr_t ADDR_g_MinimapDirtyQueueObj  = 0x00B20178; // IntArray kolejki brudnych kafelkow minimapy
constexpr uintptr_t ADDR_g_MinimapDirtyQueuePtr  = 0x00B2017C; // uint32_t* tablica wpisow kolejki
constexpr uintptr_t ADDR_g_MinimapDirtyQueueCnt  = 0x00B20180; // int32_t liczba wpisow w kolejce minimapy
constexpr uintptr_t ADDR_g_MinimapDirtyTexFlags  = 0x00B20190; // uint32_t[4] flagi brudnych tekstur minimapy
constexpr uintptr_t ADDR_g_MinimapBufLiveArgb    = 0x00B201A0; // uint32_t* bufor live ARGB minimapy (z frustumem)
constexpr uintptr_t ADDR_g_MinimapBufOverlay     = 0x00B201A4; // uint32_t* bufor nakladki/ikon minimapy
constexpr uintptr_t ADDR_g_MinimapBufBaseArgb    = 0x00B201A8; // uint32_t* bufor bazowy ARGB terenu minimapy
constexpr uintptr_t ADDR_g_MinimapBufFogFlags    = 0x00B201AC; // uint32_t* bufor flag widocznosci / FoW minimapy
constexpr uintptr_t ADDR_g_MinimapStrideShift    = 0x00B201B0; // uint32_t log2 szerokosci bufora minimapy
constexpr uintptr_t ADDR_g_MinimapStride         = 0x00B201B4; // uint32_t szerokosc bufora minimapy (w kafelkach)
constexpr uintptr_t ADDR_g_MinimapTexTable       = 0x00B201BC; // uint8_t* struktura tabeli tekstur minimapy
constexpr uintptr_t ADDR_g_MinimapMapRectX0      = 0x00B201C0; // int32_t granica minimapy X0
constexpr uintptr_t ADDR_g_MinimapMapRectY0      = 0x00B201C4; // int32_t granica minimapy Y0
constexpr uintptr_t ADDR_g_MinimapMapRectX1      = 0x00B201C8; // int32_t granica minimapy X1
constexpr uintptr_t ADDR_g_MinimapMapRectY1      = 0x00B201CC; // int32_t granica minimapy Y1
constexpr uintptr_t ADDR_g_MinimapShroudColor    = 0x00B21018; // uint32_t bazowy kolor nieodkrytego terenu minimapy
constexpr uintptr_t ADDR_g_MinimapActiveFlag1    = 0x00B211D8; // int32_t flaga inicjalizacji minimapy
constexpr uintptr_t ADDR_g_MinimapActiveLevel    = 0x00B211DC; // uintptr_t wskaznik poziomu powiazanego z minimapa
constexpr uintptr_t ADDR_g_MinimapActiveFlag2    = 0x00B211E0; // int32_t druga flaga gotowosci minimapy
constexpr uintptr_t ADDR_g_SinTable256           = 0x01100198; // float[256] tablica sinusow silnika
constexpr uintptr_t ADDR_g_CosTable256           = 0x01100598; // float[256] tablica cosinusow silnika

constexpr uintptr_t FN_World_SpawnDelayedObject  = 0x00437A40; // __cdecl (parId, x, y, layer, arg4, owner)
constexpr uintptr_t FN_FxChain_SpawnStageEffect  = 0x004DA6B0; // __thiscall (level, parId, p3, p4), ret 0x10
constexpr uintptr_t FN_TrainChain_StepTick       = 0x0056AC30; // __thiscall (level), ret 4
constexpr uintptr_t FN_ArmoredTrain_StepTickWrap = 0x0056DA90; // __thiscall (level), ret 4 (+0x118)
constexpr uintptr_t FN_TrainWagon_StepTickWrap   = 0x00570780; // __thiscall (level), ret 4 (+0x80)
constexpr uintptr_t FN_Weather_ClearPrecipGrid   = 0x0058CFE0; // __thiscall (ECX=level)
constexpr uintptr_t FN_Minimap_ScanGridAndFog    = 0x0058E140; // __stdcall (rect4, layer, fullClear), ret 0x0C
constexpr uintptr_t FN_Minimap_UpdateCamFrustum  = 0x00591370; // __cdecl ()
constexpr uintptr_t FN_Minimap_DrawSelectionBox  = 0x00592110; // __cdecl (boxRect, flag)
constexpr uintptr_t FN_Weather_UpdateCloudOrFog  = 0x00597F90; // __thiscall (emitter, force), ret 8
constexpr uintptr_t FN_Weather_CleanupEmitter    = 0x00598130; // __thiscall (emitter), ret 4
constexpr uintptr_t FN_Weather_RebuildCounts     = 0x005981F0; // __thiscall ()
constexpr uintptr_t FN_Weather_UpdateAmbientFx   = 0x005986D0; // __thiscall () -> uint32_t
constexpr uintptr_t FN_Weather_SpawnRainSnow     = 0x005989D0; // __thiscall (emitter), ret 4
constexpr uintptr_t FN_Weather_SpawnStormLight   = 0x00598BD0; // __thiscall (emitter), ret 4
constexpr uintptr_t FN_Weather_StepAudioAndSky   = 0x005993D0; // __thiscall ()
constexpr uintptr_t FN_TexSurface_MarkDirtyUpload= 0x006F9320; // __thiscall (ECX=surface)

// -----------------------------------------------------------------------------
// Etap 16: Rdzen hierarchii encji (entity_reimpl), balistyka i obrazenia
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_LocalPlayerMask         = 0x00B211D0; // uint16_t maska bitowa lokalnego gracza dla FoW/minimapy
constexpr uintptr_t ADDR_g_TerrainPassabilityGrid= 0x00A2BEF8; // uint32_t[256*256] bity zajetosci / warstwy terenu
constexpr uintptr_t ADDR_g_MineTriggerGrid       = 0x008CF6F8; // int16_t[] mapa zajetosci kafelkow dla min ladowych
constexpr uintptr_t ADDR_g_ExpLevelThresholds    = 0x00860288; // int32_t[8] (krok 16 B) progi doswiadczenia rang
constexpr uintptr_t ADDR_g_NeutralCapturePlayer  = 0x0086CB68; // uint32_t tryb neutralnego gracza przy porzuceniu pojazdu

constexpr uintptr_t FN_RefObjPtr_DeletingDtor    = 0x00404360; // __thiscall (ECX=&ptr, int freeMem), ret 4
constexpr uintptr_t FN_CCombatUnitBase_StepShield= 0x0042D7B0; // __thiscall (ECX=unit), ret
constexpr uintptr_t FN_CCombatUnitBase_StepTick  = 0x0042D8F0; // __thiscall (uint32_t flags) -> uint32_t, ret 4
constexpr uintptr_t FN_CWorldEntity_PeriodicTick = 0x0042DC30; // __thiscall (uint32_t force), ret 4 (3 B stub C2 04 00)
constexpr uintptr_t FN_CCombatUnitBase_PeriodicTick=0x0042EFE0;// __thiscall (uint32_t force), ret 4
constexpr uintptr_t FN_CCombatUnitBase_AwardXp   = 0x0042F930; // __thiscall (int slot, void* target, int targetPlayer, uint32_t hitRes), ret 0x10
constexpr uintptr_t FN_CCombatUnitBase_TakeDamage= 0x0042CBE0; // vcall +0x564
constexpr uintptr_t FN_CCombatUnitBase_TakeSplash= 0x0042C880; // vcall +0x568
constexpr uintptr_t FN_CGameObject_StepTick      = 0x00482D40; // __thiscall (uint32_t flags) -> uint32_t, ret 4
constexpr uintptr_t FN_CGameObject_Destroy       = 0x00482EE0; // __thiscall (uint32_t overkill, void* killerPlayer), ret 8
constexpr uintptr_t FN_CLandMine_StepTick        = 0x004B1B70; // __thiscall (uint32_t flags) -> uint32_t, ret 4
constexpr uintptr_t FN_CLandMine_Detonate        = 0x004B1EF0; // __thiscall (void* target), ret 4
constexpr uintptr_t FN_CLandMine_PeriodicTick    = 0x004B2050; // __thiscall (uint32_t force), ret 4
constexpr uintptr_t FN_CProjectile_SelectHandler = 0x004B2880; // __thiscall (uint32_t projType), ret 4
constexpr uintptr_t FN_CProjectile_ApplyBeamDmg  = 0x004B4740; // __thiscall (int32_t dmgA, int32_t dmgB), ret 8
constexpr uintptr_t FN_CProjectile_StepTick      = 0x004B56D0; // __thiscall (uint32_t flags) -> uint32_t, ret 4
constexpr uintptr_t FN_CProjectile_StepBeamDoT   = 0x004B5B10; // __thiscall (), ret
constexpr uintptr_t FN_CMobileUnit_StepTick      = 0x0054A0F0; // __thiscall (uint32_t flags) -> uint32_t, ret 4
constexpr uintptr_t FN_CMobileUnit_IsActive180   = 0x0054A180; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_CMobileUnit_IsEcoReady190 = 0x0054A190; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_Armor_ApplyDirectHit      = 0x0055E630;
constexpr uintptr_t FN_Armor_ApplyProjectileHit  = 0x0055E500;
constexpr uintptr_t FN_Armor_ComputeHitSide      = 0x0055E730;

// -----------------------------------------------------------------------------
// Etap 17: Walka, pancerz, obrazenia, XP, balistyka i wieze (combat_reimpl)
// -----------------------------------------------------------------------------
constexpr uintptr_t ADDR_g_TanTable256             = 0x010FFD98; // float[256] tablica tangensow silnika
constexpr uintptr_t ADDR_g_Atan256Table            = 0x0084D090; // int32_t[257] tablica arcus tangens (0..64)
constexpr uintptr_t ADDR_g_TerrainLayerHeightGrid  = 0x00AABF10; // uint16_t[8*256*256] mapa wysokosci warstw terenu

constexpr uintptr_t FN_DebugLogStub_Noop                 = 0x004239F0; // __cdecl (const char*, ...) pusty stub logu
constexpr uintptr_t FN_CCombatUnitBase_GetTargetList     = 0x00431760; // __thiscall () -> void* lista celow
constexpr uintptr_t FN_TargetList_QuickSort              = 0x004368D0; // __thiscall (int lo, int hi), ret 8
constexpr uintptr_t FN_CWeaponTurret_AimElevationAndAzim = 0x0045C880; // __thiscall (const uint16_t* targetPos) -> uint32_t, ret 4
constexpr uintptr_t FN_CWeaponTurret_StepAzimuth         = 0x0045CEC0; // __thiscall (uint32_t packedOrient, int32_t targetAzim) -> uint32_t, ret 8
constexpr uintptr_t FN_CWeaponTurret_LockTarget          = 0x0045D920; // __thiscall (void* target, int32_t param), ret 8
constexpr uintptr_t FN_CWeaponTurret_EvaluateTargetAmmo  = 0x0045F800; // __thiscall (), ret
constexpr uintptr_t FN_CWeaponTurret_StepIdleOrTrack     = 0x0045FB40; // __thiscall (), ret
constexpr uintptr_t FN_CWeaponTurret_StepReloadCooldown  = 0x0045FE60; // __thiscall () -> uint32_t, ret
constexpr uintptr_t FN_CWeaponTurret_CheckLineOfSight    = 0x00462210; // __thiscall (void* target, void* muzzlePos, int32_t p3) -> int8_t, ret 0x0C
constexpr uintptr_t FN_CWeaponTurret_GetReloadBonus      = 0x00464480; // __thiscall () -> uint32_t, ret
constexpr uintptr_t FN_CWeaponTurret_CanTargetAir        = 0x004645F0; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_CWeaponTurret_CanTargetSub        = 0x00464760; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_TargetEntry_CopyCtor              = 0x00464A70; // __thiscall (const void* src), ret 4
constexpr uintptr_t FN_TargetEntry_CopyAssign            = 0x00464AA0; // __thiscall (const void* src) -> void*, ret 4
constexpr uintptr_t FN_CPlayer_GetLevelByIndex           = 0x0047C160; // __thiscall (int32_t slotIdx) -> void*, ret 4
constexpr uintptr_t FN_CSoldier_AddExperience            = 0x004862A0; // __thiscall (uint32_t hitRes, uint32_t* outPromoted) -> int16_t, ret 8
constexpr uintptr_t FN_CProjectile_GetOwnerPlayer        = 0x004B2BC0; // __thiscall () -> void*, ret
constexpr uintptr_t FN_CProjectile_GetWeaponClass        = 0x004B3F10; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_CProjectile_DetonateDirectHit     = 0x004B4590; // __thiscall (void* target, void* pos, void* dir), ret 0x0C
constexpr uintptr_t FN_CProjectile_DetonateTerrainHit    = 0x004B49D0; // __thiscall (void* pos), ret 4
constexpr uintptr_t FN_CProjectile_DetonateSplash        = 0x004B4BB0; // __thiscall (void* target, void* pos, void* dir, int32_t p4), ret 0x10
constexpr uintptr_t FN_CProjectile_StepSplashWave        = 0x004B56E0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepGuidedDirect      = 0x004B5C80; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepHomingRetarget    = 0x004B6810; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepTorpedoLowAlt     = 0x004B6FC0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepHomingArc         = 0x004B7770; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepGravityArc        = 0x004B7F90; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepBombDrop          = 0x004B83D0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepDiveBomb          = 0x004B87C0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepRocketBoostCruise = 0x004B8CA0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepHighArcArtillery  = 0x004B9520; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepVerticalDrop      = 0x004B9FC0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepLinearFixedVel    = 0x004BA1B0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_StepClusterBomb       = 0x004BA3A0; // __thiscall (), ret
constexpr uintptr_t FN_CProjectile_CollideTerrain        = 0x004BD320; // __cdecl (pos, outHit, ignore, hOffset, p5, checkGrid) -> uint32_t
constexpr uintptr_t FN_CProjectile_GetTrailPos           = 0x004BF600; // __thiscall (uint16_t* outPos), ret 4
constexpr uintptr_t FN_CPlayerLevel_GetSlotIndex         = 0x004EC720; // __thiscall () -> int32_t, ret
constexpr uintptr_t FN_CPlayerLevel_AlertUnderAttack     = 0x004EF200; // __thiscall (int32_t p1, void* pos, int32_t p3), ret 0x0C
constexpr uintptr_t FN_CPlayerLevel_OnUnitDamaged        = 0x004EF570; // __thiscall (), ret
constexpr uintptr_t FN_CFxObject_SetPosition             = 0x00559E80; // __thiscall (void* pos, int32_t p2), ret 8

// -----------------------------------------------------------------------------
// Etap 18: Potok tekstur .tex i HD Texture Pack (hdtex_reimpl)
// (FN_Tex_LoadFromVFS = 0x006CC430 zdefiniowane wyzej w pliku)
// -----------------------------------------------------------------------------
constexpr uintptr_t FN_CTexSurface_Cleanup               = 0x006F8090; // __thiscall (ECX=CTexSurface*)
constexpr uintptr_t FN_CTexSurface_Dtor                  = 0x006F8B40; // __thiscall (ECX=CTexSurface*, uint32_t deleteFlags) -> void*, ret 4
constexpr uintptr_t FN_D3D8_UploadTexSurface             = 0x006C1340; // __cdecl (void* surface) -> int32_t

// -----------------------------------------------------------------------------
// Etap 20: Czcionki UI, cienie tekstu i dystanse LOD/rysowania modeli
// -----------------------------------------------------------------------------
constexpr uintptr_t FN_Game_SetDetailsLevel              = 0x004049B0; // __cdecl (int32_t level), ret 0
constexpr uintptr_t FN_CTexture_ComputeSubImageIndex     = 0x0058FD00; // __thiscall (ECX=CTexture*, uint32_t frameKey) -> int32_t, ret 4
constexpr uintptr_t FN_CUIQuad_Draw                      = 0x00743B30; // __thiscall (ECX=CUIQuad*, uint32_t flags), ret 4
constexpr uintptr_t FN_CUIQuad_DrawClipped               = 0x00743DE0; // __thiscall (ECX=CUIQuad*, int32_t yScroll, uint32_t flags) -> uint32_t, ret 8
constexpr uintptr_t FN_UI_Font_Init                      = 0x007440B0; // __thiscall (ECX=CFont*, void* a1, int32_t a2) -> uint32_t, ret 8
constexpr uintptr_t FN_UI_Font_LoadWidths                = 0x007445F0; // __cdecl (HDC, int*, int16_t, int16_t, int, uint32_t, const char*), ret 0
constexpr uintptr_t FN_UI_Font_Rasterize                 = 0x00744F10; // __thiscall (ECX=CFont*, uint32_t chStart, uint32_t chEnd, uint32_t* outBuf, int32_t outPitch), ret 16
constexpr uintptr_t FN_UI_RenderGlyphQuad                = 0x00745600; // __thiscall (ECX=CFont*, ... 9 args), ret 36

constexpr uintptr_t ADDR_IAT_CreateFontA                 = 0x00808040; // GDI32.DLL!CreateFontA w IAT FA.ex2
constexpr uintptr_t ADDR_g_UiScaleY                      = 0x01102764; // float wspolczynnik skali Y UI z dialogs.dat
constexpr uintptr_t ADDR_g_MeshMinDrawDist               = 0x0084BE8C; // float MinDrawDistance 1 (init 50.0f)
constexpr uintptr_t ADDR_g_MeshMidDrawDist               = 0x0084BE90; // float prog posredni (init 266.0f)
constexpr uintptr_t ADDR_g_MeshMaxDrawDist               = 0x0084BE94; // float MinDrawDistance 2 (init 130.0f)
constexpr uintptr_t ADDR_g_MeshLod1DistSq                = 0x0085080C; // float prog kwadratu odl. LOD0->LOD1 (HIGH=625.0f)
constexpr uintptr_t ADDR_g_MeshLod2DistSq                = 0x00850810; // float prog kwadratu odl. LOD1->LOD2 (HIGH=900.0f)

} // namespace fa_engine
