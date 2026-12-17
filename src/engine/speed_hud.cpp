#include "speed_hud.h"
#include "engine_globals.h"
#include "sim_reimpl.h"
#include <math.h>
#include <windows.h>

namespace fa_reimpl {
namespace {

bool          g_speed_hud_enabled     = false;
bool          g_speed_hud_log_verbose = false;
SpeedHudLogFn g_speed_hud_log         = nullptr;

void*         g_hud_device            = nullptr;
int32_t       g_rt_width              = 0;
int32_t       g_rt_height             = 0;
bool          g_frame_render_hooked   = false;
bool          g_rendered_in_frame     = false;
bool          g_fallback_logged       = false;

void*         g_sb_device             = nullptr;
DWORD         g_sb_token              = 0u;
bool          g_sb_error_logged       = false;

// Zweryfikowane sloty vtable IDirect3DDevice8 oraz stale D3D8 (Windows 32-bit x86)
constexpr size_t kDevSlotBeginScene           = 34;
constexpr size_t kDevSlotEndScene             = 35;
constexpr size_t kDevSlotSetViewport          = 40;
constexpr size_t kDevSlotSetRenderState       = 50;
constexpr size_t kDevSlotApplyStateBlock      = 54;
constexpr size_t kDevSlotCaptureStateBlock    = 55;
constexpr size_t kDevSlotDeleteStateBlock     = 56;
constexpr size_t kDevSlotCreateStateBlock     = 57;
constexpr size_t kDevSlotSetTexture           = 61;
constexpr size_t kDevSlotSetTextureStageState = 63;
constexpr size_t kDevSlotDrawPrimitiveUP      = 72;
constexpr size_t kDevSlotSetVertexShader      = 76;
constexpr size_t kDevSlotSetPixelShader       = 88;

constexpr DWORD kD3DSBT_ALL              = 1u;
constexpr DWORD kD3DFVF_XYZRHW_DIFFUSE   = 0x0004u | 0x0040u;
constexpr DWORD kD3DPT_TRIANGLELIST      = 4u;

constexpr DWORD kD3DRS_ZENABLE           = 7u;
constexpr DWORD kD3DRS_SHADEMODE         = 9u;
constexpr DWORD kD3DRS_ZWRITEENABLE      = 14u;
constexpr DWORD kD3DRS_ALPHATESTENABLE   = 15u;
constexpr DWORD kD3DRS_SRCBLEND          = 19u;
constexpr DWORD kD3DRS_DESTBLEND         = 20u;
constexpr DWORD kD3DRS_CULLMODE          = 22u;
constexpr DWORD kD3DRS_DITHERENABLE      = 26u;
constexpr DWORD kD3DRS_ALPHABLENDENABLE  = 27u;
constexpr DWORD kD3DRS_FOGENABLE         = 28u;
constexpr DWORD kD3DRS_SPECULARENABLE    = 29u;
constexpr DWORD kD3DRS_STENCILENABLE     = 52u;
constexpr DWORD kD3DRS_CLIPPING          = 136u;
constexpr DWORD kD3DRS_LIGHTING          = 137u;
constexpr DWORD kD3DRS_COLORVERTEX       = 141u;

constexpr DWORD kD3DCULL_NONE            = 1u;
constexpr DWORD kD3DSHADE_GOURAUD        = 2u;
constexpr DWORD kD3DBLEND_SRCALPHA       = 5u;
constexpr DWORD kD3DBLEND_INVSRCALPHA    = 6u;

constexpr DWORD kD3DTSS_COLOROP          = 1u;
constexpr DWORD kD3DTSS_COLORARG1        = 2u;
constexpr DWORD kD3DTSS_ALPHAOP          = 4u;
constexpr DWORD kD3DTSS_ALPHAARG1        = 5u;
constexpr DWORD kD3DTOP_DISABLE          = 1u;
constexpr DWORD kD3DTOP_SELECTARG1       = 2u;
constexpr DWORD kD3DTA_DIFFUSE           = 0u;

struct HudViewport8 {
    DWORD X;
    DWORD Y;
    DWORD Width;
    DWORD Height;
    float MinZ;
    float MaxZ;
};

struct HudVertex {
    float    x;
    float    y;
    float    z;
    float    rhw;
    uint32_t color;
};

typedef HRESULT (__stdcall* PFN_BeginScene)(void* dev);
typedef HRESULT (__stdcall* PFN_EndScene)(void* dev);
typedef HRESULT (__stdcall* PFN_SetViewport)(void* dev, const HudViewport8* vp);
typedef HRESULT (__stdcall* PFN_SetRenderState)(void* dev, DWORD state, DWORD val);
typedef HRESULT (__stdcall* PFN_ApplyStateBlock)(void* dev, DWORD token);
typedef HRESULT (__stdcall* PFN_CaptureStateBlock)(void* dev, DWORD token);
typedef HRESULT (__stdcall* PFN_DeleteStateBlock)(void* dev, DWORD token);
typedef HRESULT (__stdcall* PFN_CreateStateBlock)(void* dev, DWORD type, DWORD* outToken);
typedef HRESULT (__stdcall* PFN_SetTexture)(void* dev, DWORD stage, void* tex);
typedef HRESULT (__stdcall* PFN_SetTextureStageState)(void* dev, DWORD stage, DWORD type, DWORD val);
typedef HRESULT (__stdcall* PFN_DrawPrimitiveUP)(void* dev, DWORD primType, UINT primCount, const void* data, UINT stride);
typedef HRESULT (__stdcall* PFN_SetVertexShader)(void* dev, DWORD handle);
typedef HRESULT (__stdcall* PFN_SetPixelShader)(void* dev, DWORD handle);

template <typename Fn>
inline Fn DevVCall(void* dev, size_t slot) {
    void** vtbl = *reinterpret_cast<void***>(dev);
    return reinterpret_cast<Fn>(vtbl[slot]);
}

inline int32_t RoundToInt(float v) {
    return static_cast<int32_t>(floorf(v + 0.5f));
}

constexpr size_t kMaxHudVerts = 256u;
constexpr float  kTwoPi       = 6.2831853f;

inline void EmitTriangleColored(
    HudVertex* verts,
    size_t& count,
    float x0, float y0, uint32_t c0,
    float x1, float y1, uint32_t c1,
    float x2, float y2, uint32_t c2)
{
    if (count + 3u > kMaxHudVerts) {
        return;
    }
    verts[count++] = HudVertex{ x0 - 0.5f, y0 - 0.5f, 0.0f, 1.0f, c0 };
    verts[count++] = HudVertex{ x1 - 0.5f, y1 - 0.5f, 0.0f, 1.0f, c1 };
    verts[count++] = HudVertex{ x2 - 0.5f, y2 - 0.5f, 0.0f, 1.0f, c2 };
}

inline void EmitSoftRadialGlow(
    HudVertex* verts,
    size_t& count,
    const SpeedHudRect& rc,
    uint32_t centerColor,
    uint32_t edgeColor)
{
    const float bw = static_cast<float>(rc.right - rc.left);
    const float bh = static_cast<float>(rc.bottom - rc.top);
    const float cx = static_cast<float>(rc.left) + bw * 0.5f;
    const float cy = static_cast<float>(rc.top) + bh * 0.5f;
    const float rx = bw * 0.58f;
    const float ry = bh * 0.54f;

    constexpr int kSegments = 12;
    for (int s = 0; s < kSegments; ++s) {
        const float a0 = (static_cast<float>(s) / static_cast<float>(kSegments)) * kTwoPi;
        const float a1 = (static_cast<float>(s + 1) / static_cast<float>(kSegments)) * kTwoPi;
        EmitTriangleColored(
            verts, count,
            cx, cy, centerColor,
            cx + cosf(a0) * rx, cy + sinf(a0) * ry, edgeColor,
            cx + cosf(a1) * rx, cy + sinf(a1) * ry, edgeColor);
    }
}

inline void EmitVectorArrowGroup(
    HudVertex* verts,
    size_t& count,
    const SpeedHudLayout& layout,
    int iconCount,
    uint32_t fgColor,
    uint32_t outlineColor)
{
    const SpeedHudRect& rc = layout.buttons[iconCount - 1];
    const float bw       = static_cast<float>(rc.right - rc.left);
    const float bh       = static_cast<float>(rc.bottom - rc.top);
    const float triW     = static_cast<float>(layout.triW);
    const float triH     = static_cast<float>(layout.triH);
    const float innerGap = static_cast<float>(layout.innerGap);
    const float totalW   = static_cast<float>(iconCount) * triW + static_cast<float>(iconCount - 1) * innerGap;

    const float startX = static_cast<float>(rc.left) + (bw - totalW) * 0.5f;
    const float cy     = static_cast<float>(rc.top) + bh * 0.5f;
    const float hh     = triH * 0.5f;

    float out = 1.6f * layout.scale;
    if (out < 1.5f) {
        out = 1.5f;
    }

    for (int k = 0; k < iconCount; ++k) {
        const float x0 = startX + static_cast<float>(k) * (triW + innerGap);
        const float x1 = x0 + triW;

        // Najpierw ciemny koncentryczny obrys + lekki cien dla czytelnosci na dowolnym terenie
        EmitTriangleColored(
            verts, count,
            x0 - out, cy - hh - out * 1.25f, outlineColor,
            x1 + out * 1.45f, cy,            outlineColor,
            x0 - out, cy + hh + out * 1.25f, outlineColor);

        // Wlasciwy jasny trojkat wektorowy w srodku
        EmitTriangleColored(
            verts, count,
            x0, cy - hh, fgColor,
            x1, cy,      fgColor,
            x0, cy + hh, fgColor);
    }
}

void SetupOverlayRenderStates(void* dev, int32_t width, int32_t height) {
    const HudViewport8 vp = {
        0u, 0u,
        static_cast<DWORD>(width),
        static_cast<DWORD>(height),
        0.0f, 1.0f
    };
    DevVCall<PFN_SetViewport>(dev, kDevSlotSetViewport)(dev, &vp);
    DevVCall<PFN_SetPixelShader>(dev, kDevSlotSetPixelShader)(dev, 0u);
    DevVCall<PFN_SetVertexShader>(dev, kDevSlotSetVertexShader)(dev, kD3DFVF_XYZRHW_DIFFUSE);

    auto setTex = DevVCall<PFN_SetTexture>(dev, kDevSlotSetTexture);
    setTex(dev, 0u, nullptr);
    setTex(dev, 1u, nullptr);

    auto setTss = DevVCall<PFN_SetTextureStageState>(dev, kDevSlotSetTextureStageState);
    setTss(dev, 0u, kD3DTSS_COLOROP,   kD3DTOP_SELECTARG1);
    setTss(dev, 0u, kD3DTSS_COLORARG1, kD3DTA_DIFFUSE);
    setTss(dev, 0u, kD3DTSS_ALPHAOP,   kD3DTOP_SELECTARG1);
    setTss(dev, 0u, kD3DTSS_ALPHAARG1, kD3DTA_DIFFUSE);
    setTss(dev, 1u, kD3DTSS_COLOROP,   kD3DTOP_DISABLE);
    setTss(dev, 1u, kD3DTSS_ALPHAOP,   kD3DTOP_DISABLE);

    auto setRs = DevVCall<PFN_SetRenderState>(dev, kDevSlotSetRenderState);
    setRs(dev, kD3DRS_ZENABLE,          0u);
    setRs(dev, kD3DRS_ZWRITEENABLE,     0u);
    setRs(dev, kD3DRS_LIGHTING,         0u);
    setRs(dev, kD3DRS_FOGENABLE,        0u);
    setRs(dev, kD3DRS_CULLMODE,         kD3DCULL_NONE);
    setRs(dev, kD3DRS_ALPHATESTENABLE,  0u);
    setRs(dev, kD3DRS_ALPHABLENDENABLE, 1u);
    setRs(dev, kD3DRS_SRCBLEND,         kD3DBLEND_SRCALPHA);
    setRs(dev, kD3DRS_DESTBLEND,        kD3DBLEND_INVSRCALPHA);
    setRs(dev, kD3DRS_STENCILENABLE,    0u);
    setRs(dev, kD3DRS_SPECULARENABLE,   0u);
    setRs(dev, kD3DRS_CLIPPING,         0u);
    setRs(dev, kD3DRS_DITHERENABLE,     0u);
    setRs(dev, kD3DRS_SHADEMODE,        kD3DSHADE_GOURAUD);
    setRs(dev, kD3DRS_COLORVERTEX,      1u);
}

inline bool IsValidCompassRect(const SpeedHudRect& rc, int32_t screenW, int32_t screenH) {
    return (rc.right > rc.left) && (rc.bottom > rc.top) &&
           (rc.left >= 0) && (rc.top >= 0) &&
           (rc.right <= screenW) && (rc.bottom <= screenH);
}

} // namespace

bool ShouldShowSpeedHud(const SpeedHudVisibilityInput& in) {
    if (!in.showSpeedHud) {
        return false;
    }
    if (in.gameState != 0 && in.gameState != 1) {
        return false;
    }
    if (in.uiModeState >= 4) {
        return false;
    }
    if ((in.modalOverlayFlags & 0x08u) != 0u) {
        return false;
    }
    if ((in.cameraControlFlags & 0x01000000u) != 0u || (in.hudDisableMask & 0x4000u) != 0u) {
        return false;
    }
    return true;
}

SpeedHudRect ComputeDefaultCompassRect(int32_t screenW, int32_t screenH) {
    if (screenW <= 0 || screenH <= 0) {
        screenW = 800;
        screenH = 600;
    }
    int32_t sz = static_cast<int32_t>(static_cast<float>(screenH) * 0.1f);
    if (sz < 40) {
        sz = 40;
    }
    if (sz > screenW) {
        sz = screenW;
    }
    SpeedHudRect rc{};
    rc.left   = screenW - sz;
    rc.top    = 0;
    rc.right  = screenW;
    rc.bottom = sz;
    return rc;
}

SpeedHudLayout ComputeSpeedHudLayout(
    int32_t screenW,
    int32_t screenH,
    const SpeedHudRect* compassRect)
{
    if (screenW <= 0 || screenH <= 0) {
        screenW = 800;
        screenH = 600;
    }

    const SpeedHudRect comp = (compassRect != nullptr && IsValidCompassRect(*compassRect, screenW, screenH))
        ? *compassRect
        : ComputeDefaultCompassRect(screenW, screenH);

    float scale = static_cast<float>(screenH) / 1080.0f;
    if (scale < 0.75f) {
        scale = 0.75f;
    } else if (scale > 1.60f) {
        scale = 1.60f;
    }

    const int32_t triH     = RoundToInt(15.0f * scale);
    const int32_t triW     = RoundToInt(9.0f * scale);
    const int32_t innerGap = RoundToInt(2.0f * scale);
    const int32_t hitPadX  = RoundToInt(5.0f * scale);
    const int32_t hitPadY  = RoundToInt(6.0f * scale);
    const int32_t groupGap = RoundToInt(6.0f * scale);
    const int32_t gapBelow = RoundToInt(8.0f * scale);
    const int32_t edgeMarg = RoundToInt(2.0f * scale);

    int32_t btnWidths[3]{};
    for (int i = 0; i < 3; ++i) {
        const int32_t n = i + 1;
        btnWidths[i] = n * triW + (n - 1) * innerGap + 2 * hitPadX;
    }

    const int32_t btnH   = triH + 2 * hitPadY;
    const int32_t totalW = btnWidths[0] + btnWidths[1] + btnWidths[2] + 2 * groupGap;

    const int32_t compassCenterX = (comp.left + comp.right) / 2;
    int32_t panelLeft = compassCenterX - (totalW / 2);
    if (panelLeft + totalW > screenW - edgeMarg) {
        panelLeft = (screenW - edgeMarg) - totalW;
    }
    if (panelLeft < 0) {
        panelLeft = 0;
    }

    int32_t panelTop = comp.bottom + gapBelow;
    if (panelTop + btnH > screenH - edgeMarg) {
        panelTop = (screenH - edgeMarg) - btnH;
        if (panelTop < 0) {
            panelTop = 0;
        }
    }

    SpeedHudLayout out{};
    out.scale        = scale;
    out.triW         = triW;
    out.triH         = triH;
    out.innerGap     = innerGap;
    out.panel.left   = panelLeft;
    out.panel.top    = panelTop;
    out.panel.right  = panelLeft + totalW;
    out.panel.bottom = panelTop + btnH;

    int32_t curX = panelLeft;
    for (int i = 0; i < 3; ++i) {
        out.buttons[i].left   = curX;
        out.buttons[i].top    = panelTop;
        out.buttons[i].right  = curX + btnWidths[i];
        out.buttons[i].bottom = panelTop + btnH;
        curX = out.buttons[i].right + groupGap;
    }
    return out;
}

SpeedHudLayout ComputeLiveSpeedHudLayout(int32_t screenW, int32_t screenH) {
    using namespace fa_engine;
    SpeedHudRect liveCompass{};
    liveCompass.left   = EngineGlobal<int32_t>(ADDR_g_CompassLeft);
    liveCompass.top    = EngineGlobal<int32_t>(ADDR_g_CompassTop);
    liveCompass.right  = EngineGlobal<int32_t>(ADDR_g_CompassRight);
    liveCompass.bottom = EngineGlobal<int32_t>(ADDR_g_CompassBottom);
    return ComputeSpeedHudLayout(screenW, screenH, &liveCompass);
}

bool PointInSpeedHudRect(const SpeedHudRect& rc, int32_t x, int32_t y) {
    return (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom);
}

int HitTestSpeedHud(const SpeedHudLayout& layout, int32_t mouseX, int32_t mouseY) {
    for (int i = 0; i < 3; ++i) {
        if (PointInSpeedHudRect(layout.buttons[i], mouseX, mouseY)) {
            return i;
        }
    }
    return -1;
}

int GetActiveSpeedHudButton(float simSpeedScale) {
    if (!isfinite(simSpeedScale)) {
        return -1;
    }
    if (fabsf(simSpeedScale - 1.0f) <= 0.05f) {
        return 0;
    }
    if (fabsf(simSpeedScale - 1.5f) <= 0.05f) {
        return 1;
    }
    if (fabsf(simSpeedScale - 2.0f) <= 0.05f) {
        return 2;
    }
    return -1;
}

float GetSpeedHudButtonValue(int btnIdx) {
    switch (btnIdx) {
        case 0:  return 1.0f;
        case 1:  return 1.5f;
        case 2:  return 2.0f;
        default: return 1.0f;
    }
}

void ConfigureSpeedHud(bool showSpeedHud, bool logVerbose, SpeedHudLogFn logFn) {
    g_speed_hud_enabled     = showSpeedHud;
    g_speed_hud_log_verbose = logVerbose;
    g_speed_hud_log         = logFn;
    g_sb_error_logged       = false;
    g_fallback_logged       = false;
    g_rendered_in_frame     = false;
}

bool IsSpeedHudEnabled() {
    return g_speed_hud_enabled;
}

bool IsSpeedHudVisibleNow() {
    if (!g_speed_hud_enabled) {
        return false;
    }
    using namespace fa_engine;
    SpeedHudVisibilityInput vis{};
    vis.showSpeedHud       = g_speed_hud_enabled;
    vis.gameState          = EngineGlobal<int32_t>(ADDR_g_GameState);
    vis.uiModeState        = EngineGlobal<int32_t>(ADDR_g_UiModeState);
    vis.modalOverlayFlags  = EngineGlobal<uint32_t>(ADDR_g_ModalOverlayFlags);
    vis.cameraControlFlags = EngineGlobal<uint32_t>(ADDR_g_CameraControlFlags);
    vis.hudDisableMask     = EngineGlobal<uint32_t>(ADDR_g_HudDisableMask);
    return ShouldShowSpeedHud(vis);
}

bool HandleSpeedHudClick(int btnIdx, int32_t mouseX, int32_t mouseY) {
    if (btnIdx < 0 || btnIdx > 2) {
        return false;
    }
    const float prev = GetActiveSimSpeedScale();
    const float next = SetActiveSimSpeedScale(GetSpeedHudButtonValue(btnIdx));
    NotifySimSpeedScaleChanged();
    if (g_speed_hud_log_verbose && g_speed_hud_log != nullptr) {
        g_speed_hud_log("[SpeedHud] Click btn=%d -> SimSpeedScale=%.2fx (prev=%.2fx, pos=%d,%d)",
                        btnIdx, next, prev, static_cast<int>(mouseX), static_cast<int>(mouseY));
    }
    return true;
}

void SetSpeedHudD3D8Device(void* d3dDevice) {
    g_hud_device = d3dDevice;
}

void SetSpeedHudRenderTargetSize(int32_t width, int32_t height) {
    if (width > 0) {
        g_rt_width = width;
    }
    if (height > 0) {
        g_rt_height = height;
    }
}

void SetSpeedHudFrameRenderHooked(bool hooked) {
    g_frame_render_hooked = hooked;
    if (hooked) {
        g_fallback_logged = false;
    }
}

bool ShouldUseSpeedHudPresentFallback() {
    return g_speed_hud_enabled && !g_frame_render_hooked && !g_rendered_in_frame;
}

void RenderSpeedHudInActiveScene() {
    if (!g_speed_hud_enabled) {
        return;
    }
    void* dev = g_hud_device;
    if (dev == nullptr) {
        dev = fa_engine::EngineGlobal<void*>(fa_engine::ADDR_g_pD3DDevice8);
    }
    if (dev == nullptr) {
        return;
    }
    g_rendered_in_frame = true;
    RenderSpeedHudD3D8(dev, g_rt_width, g_rt_height, true);
}

void OnSpeedHudPresent(void* d3dDevice) {
    if (g_rendered_in_frame) {
        g_rendered_in_frame = false;
        return;
    }
    // Jesli Frame_Render (0x007B47D0) jest podpiety, nie uzywamy fallbacku Present
    // (intro i menu gry wywoluja Present bez Frame_Render, co nie swiadczy o bledzie hooka).
    if (!g_speed_hud_enabled || g_frame_render_hooked) {
        return;
    }
    if (!g_fallback_logged && g_speed_hud_log != nullptr) {
        g_fallback_logged = true;
        g_speed_hud_log("[SpeedHud] Frame_Render hook nieaktywny — uzywam fallbacku Present (kursor moze byc pod ikonami).");
    }
    RenderSpeedHudD3D8(d3dDevice, g_rt_width, g_rt_height, false);
}

void RenderSpeedHudD3D8(void* d3dDevice, int32_t screenW, int32_t screenH, bool inActiveScene) {
    if (d3dDevice == nullptr || !IsSpeedHudVisibleNow()) {
        return;
    }

    using namespace fa_engine;
    if (screenW <= 0) {
        screenW = EngineGlobal<int32_t>(ADDR_g_ScreenWidth);
    }
    if (screenH <= 0) {
        screenH = EngineGlobal<int32_t>(ADDR_g_ScreenHeight);
    }
    if (screenW <= 0 || screenH <= 0) {
        return;
    }

    if (g_sb_device != d3dDevice) {
        g_sb_device       = nullptr;
        g_sb_token        = 0u;
        g_sb_error_logged = false;
    }
    if (g_sb_token == 0u) {
        DWORD newToken = 0u;
        const HRESULT hrCreate = DevVCall<PFN_CreateStateBlock>(d3dDevice, kDevSlotCreateStateBlock)(
            d3dDevice, kD3DSBT_ALL, &newToken);
        if (FAILED(hrCreate) || newToken == 0u) {
            if (!g_sb_error_logged && g_speed_hud_log != nullptr) {
                g_sb_error_logged = true;
                g_speed_hud_log("[SpeedHud] WARN: CreateStateBlock(D3DSBT_ALL) failed (hr=0x%08lX); widget skipped.",
                                static_cast<unsigned long>(hrCreate));
            }
            return;
        }
        g_sb_device = d3dDevice;
        g_sb_token  = newToken;
    }

    const SpeedHudLayout layout = ComputeLiveSpeedHudLayout(screenW, screenH);
    const int32_t mx = EngineGlobal<int32_t>(ADDR_g_MousePosX_Fixed8) / 8;
    const int32_t my = EngineGlobal<int32_t>(ADDR_g_MousePosY_Fixed8) / 8;
    const int hoverBtn = (EngineGlobal<const void*>(ADDR_g_pFocusedWidget) == nullptr)
        ? HitTestSpeedHud(layout, mx, my)
        : -1;
    const int activeBtn = GetActiveSpeedHudButton(GetActiveSimSpeedScale());

    HudVertex verts[kMaxHudVerts];
    size_t vertCount = 0u;

    // Delikatna radialna poswiata wylacznie pod aktywna ikona (bez zadnych ramek ani prostokatnego tla)
    if (activeBtn >= 0 && activeBtn < 3) {
        const uint32_t glowCenter = (activeBtn == hoverBtn) ? 0x5CF2CE68u : 0x4CE8BE54u;
        EmitSoftRadialGlow(verts, vertCount, layout.buttons[activeBtn], glowCenter, 0x00E8BE54u);
    }

    // Wylacznie czyste trojkaty wektorowe (>, >>, >>>) z wyraznym ciemnym obrysem
    for (int i = 0; i < 3; ++i) {
        const bool isActive = (i == activeBtn);
        const bool isHover  = (i == hoverBtn);

        uint32_t fgCol      = 0xE0C2CCD6u; // nieaktywny: stonowany stalowo-szary
        uint32_t outlineCol = 0xEC080A0Eu; // wyrazny ciemny obrys

        if (isActive && isHover) {
            fgCol = 0xFFFFE688u;
        } else if (isActive) {
            fgCol = 0xFFFFD45Au; // aktywny: kontrastowy cieply zloty/piaskowy Frontline Attack
        } else if (isHover) {
            fgCol = 0xFFF8FCFFu; // hover: wyraznie rozjasniony symbol
        }

        EmitVectorArrowGroup(verts, vertCount, layout, i + 1, fgCol, outlineCol);
    }

    if (!inActiveScene) {
        const HRESULT hrBegin = DevVCall<PFN_BeginScene>(d3dDevice, kDevSlotBeginScene)(d3dDevice);
        if (FAILED(hrBegin)) {
            return;
        }
    }

    const HRESULT hrCapture = DevVCall<PFN_CaptureStateBlock>(d3dDevice, kDevSlotCaptureStateBlock)(
        d3dDevice, g_sb_token);
    if (FAILED(hrCapture)) {
        if (!inActiveScene) {
            DevVCall<PFN_EndScene>(d3dDevice, kDevSlotEndScene)(d3dDevice);
        }
        if (!g_sb_error_logged && g_speed_hud_log != nullptr) {
            g_sb_error_logged = true;
            g_speed_hud_log("[SpeedHud] WARN: CaptureStateBlock failed (hr=0x%08lX); widget skipped.",
                            static_cast<unsigned long>(hrCapture));
        }
        return;
    }

    SetupOverlayRenderStates(d3dDevice, screenW, screenH);
    if (vertCount >= 3u) {
        DevVCall<PFN_DrawPrimitiveUP>(d3dDevice, kDevSlotDrawPrimitiveUP)(
            d3dDevice,
            kD3DPT_TRIANGLELIST,
            static_cast<UINT>(vertCount / 3u),
            verts,
            static_cast<UINT>(sizeof(HudVertex)));
    }
    DevVCall<PFN_ApplyStateBlock>(d3dDevice, kDevSlotApplyStateBlock)(d3dDevice, g_sb_token);

    if (!inActiveScene) {
        DevVCall<PFN_EndScene>(d3dDevice, kDevSlotEndScene)(d3dDevice);
    }
}

void ReleaseSpeedHudD3D8Resources(void* d3dDevice) {
    if (d3dDevice != nullptr && d3dDevice == g_hud_device) {
        g_hud_device = nullptr;
    }
    if (g_sb_token != 0u) {
        if (d3dDevice != nullptr && d3dDevice == g_sb_device) {
            DevVCall<PFN_DeleteStateBlock>(d3dDevice, kDevSlotDeleteStateBlock)(d3dDevice, g_sb_token);
        }
        g_sb_token  = 0u;
        g_sb_device = nullptr;
    }
}

} // namespace fa_reimpl
