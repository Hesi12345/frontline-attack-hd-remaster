#include "ui_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <math.h>
#include <mutex>
#include <string.h>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fa_reimpl {
namespace {

struct FontAtlasMeta {
    uint32_t fgColor = 0xFFFFFFFFu;
};

#ifdef _WIN32

UiConfig g_ui_cfg{};
UiLogFn  g_ui_log = nullptr;

fa_hook::InlineHook g_hook_glyph_quad;
fa_hook::InlineHook g_hook_quad_draw;
fa_hook::InlineHook g_hook_quad_draw_clipped;
fa_hook::InlineHook g_hook_font_init;
fa_hook::InlineHook g_hook_font_load_widths;
fa_hook::InlineHook g_hook_font_rasterize;

typedef void* (__fastcall* PFN_UI_RenderGlyphQuad)(
    void* ecx, void* edx,
    uint32_t ch, int32_t x, int32_t y, float* clipRect,
    uint32_t vertexColor, uint32_t param6, uint32_t flagsPacked,
    int32_t param8, int32_t param9);

typedef void (__fastcall* PFN_CUIQuad_Draw)(void* ecx, void* edx, uint32_t flags);
typedef uint32_t (__fastcall* PFN_CUIQuad_DrawClipped)(void* ecx, void* edx, int32_t yScroll, uint32_t flags);
typedef uint32_t (__fastcall* PFN_UI_Font_Init)(void* ecx, void* edx, void* strObj, int32_t strLen);
typedef void (__cdecl* PFN_UI_Font_LoadWidths)(
    HDC hdc, int32_t* widthBuf, int16_t height, int16_t weight,
    int32_t italic, uint32_t charset, const char* faceName);
typedef uint32_t (__fastcall* PFN_UI_Font_Rasterize)(
    void* ecx, void* edx, uint32_t chStart, uint32_t chEnd, uint32_t* outBuf, int32_t outPitch);

typedef HFONT (WINAPI* PFN_CreateFontA)(
    int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight,
    DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut, DWORD iCharSet,
    DWORD iOutPrecision, DWORD iClipPrecision, DWORD iQuality, DWORD iPitchAndFamily,
    LPCSTR pszFaceName);

PFN_UI_RenderGlyphQuad g_orig_glyph_quad        = nullptr;
PFN_CUIQuad_Draw       g_orig_quad_draw         = nullptr;
PFN_CUIQuad_DrawClipped g_orig_quad_draw_clipped = nullptr;
PFN_UI_Font_Init       g_orig_font_init         = nullptr;
PFN_UI_Font_LoadWidths g_orig_font_load_widths  = nullptr;
PFN_UI_Font_Rasterize  g_orig_font_rasterize    = nullptr;
PFN_CreateFontA        g_orig_create_font_a     = nullptr;
bool                   g_iat_create_font_patched = false;

std::mutex                              g_ui_mutex;
std::unordered_map<void*, FontAtlasMeta> g_font_atlas_map;

thread_local bool g_in_quad_shadow = false;
thread_local bool g_in_font_init   = false;

void RegisterFontAtlasTex(void* texPtr, uint32_t fgColor) {
    if (texPtr == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    g_font_atlas_map[texPtr] = FontAtlasMeta{ fgColor };
}

bool LookupFontAtlasMeta(void* texPtr, FontAtlasMeta& outMeta) {
    if (texPtr == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    auto it = g_font_atlas_map.find(texPtr);
    if (it == g_font_atlas_map.end()) {
        return false;
    }
    outMeta = it->second;
    return true;
}

HFONT WINAPI Hook_CreateFontA(
    int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight,
    DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut, DWORD iCharSet,
    DWORD iOutPrecision, DWORD iClipPrecision, DWORD iQuality, DWORD iPitchAndFamily,
    LPCSTR pszFaceName)
{
    DWORD effQuality = iQuality;
    if (g_in_font_init && g_ui_cfg.fontQuality) {
        // Wymuszamy czysty antyaliasing GDI zamiast ClearType (silnik rasteryzuje do bitmapy RGBA).
        effQuality = ANTIALIASED_QUALITY;
    }
    return g_orig_create_font_a
        ? g_orig_create_font_a(
              cHeight, cWidth, cEscapement, cOrientation, cWeight,
              bItalic, bUnderline, bStrikeOut, iCharSet,
              iOutPrecision, iClipPrecision, effQuality, iPitchAndFamily, pszFaceName)
        : nullptr;
}

bool PatchCreateFontAIat(bool install) {
    void** iatSlot = reinterpret_cast<void**>(fa_engine::ADDR_IAT_CreateFontA);
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(iatSlot, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT) {
        return false;
    }
    if (install) {
        if (g_iat_create_font_patched) {
            return true;
        }
        if (*iatSlot == nullptr) {
            return false;
        }
        DWORD oldProt = 0;
        if (!VirtualProtect(iatSlot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            return false;
        }
        g_orig_create_font_a = reinterpret_cast<PFN_CreateFontA>(*iatSlot);
        *iatSlot = reinterpret_cast<void*>(&Hook_CreateFontA);
        DWORD dummy = 0;
        VirtualProtect(iatSlot, sizeof(void*), oldProt, &dummy);
        g_iat_create_font_patched = true;
        return true;
    } else {
        if (!g_iat_create_font_patched || g_orig_create_font_a == nullptr) {
            return true;
        }
        DWORD oldProt = 0;
        if (VirtualProtect(iatSlot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            *iatSlot = reinterpret_cast<void*>(g_orig_create_font_a);
            DWORD dummy = 0;
            VirtualProtect(iatSlot, sizeof(void*), oldProt, &dummy);
        }
        g_orig_create_font_a      = nullptr;
        g_iat_create_font_patched = false;
        return true;
    }
}

void* __fastcall Hook_UI_RenderGlyphQuad(
    void* ecx, void* edx,
    uint32_t ch, int32_t x, int32_t y, float* clipRect,
    uint32_t vertexColor, uint32_t param6, uint32_t flagsPacked,
    int32_t param8, int32_t param9)
{
    void* quad = g_orig_glyph_quad
        ? g_orig_glyph_quad(ecx, edx, ch, x, y, clipRect, vertexColor, param6, flagsPacked, param8, param9)
        : nullptr;

    if (quad != nullptr && ecx != nullptr) {
        void*    fontTex = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(quad) + 0x04);
        uint32_t fgColor = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(ecx) + 0x48);
        RegisterFontAtlasTex(fontTex, fgColor);
    }
    return quad;
}

void __fastcall Hook_CUIQuad_Draw(void* ecx, void* edx, uint32_t flags) {
    if (!g_orig_quad_draw) {
        return;
    }
    if (g_ui_cfg.fontShadow && !g_in_quad_shadow && ecx != nullptr) {
        uint8_t*       q       = reinterpret_cast<uint8_t*>(ecx);
        void*          tex     = *reinterpret_cast<void**>(q + 0x04);
        const uint16_t flags38 = *reinterpret_cast<const uint16_t*>(q + 0x38);
        FontAtlasMeta  meta{};
        if (tex != nullptr && (flags38 & 0x4000u) == 0u && LookupFontAtlasMeta(tex, meta)) {
            uint32_t* colPtr  = reinterpret_cast<uint32_t*>(q + 0x30);
            uint32_t  origCol = *colPtr;
            uint32_t  shCol   = 0u;
            if (ComputeFontShadowColor(origCol, meta.fgColor, shCol)) {
                int32_t* rc = reinterpret_cast<int32_t*>(q + 0x08);
                const int32_t origRc[4] = { rc[0], rc[1], rc[2], rc[3] };
                const int32_t off = ClampFontShadowOffset(g_ui_cfg.fontShadowOffset);

                rc[0] += off;
                rc[1] += off;
                rc[2] += off;
                rc[3] += off;
                *colPtr = shCol;

                g_in_quad_shadow = true;
                g_orig_quad_draw(ecx, edx, flags);
                g_in_quad_shadow = false;

                rc[0] = origRc[0];
                rc[1] = origRc[1];
                rc[2] = origRc[2];
                rc[3] = origRc[3];
                *colPtr = origCol;
            }
        }
    }
    g_orig_quad_draw(ecx, edx, flags);
}

uint32_t __fastcall Hook_CUIQuad_DrawClipped(void* ecx, void* edx, int32_t yScroll, uint32_t flags) {
    if (!g_orig_quad_draw_clipped) {
        return 0u;
    }
    if (g_ui_cfg.fontShadow && !g_in_quad_shadow && ecx != nullptr) {
        uint8_t*       q       = reinterpret_cast<uint8_t*>(ecx);
        void*          tex     = *reinterpret_cast<void**>(q + 0x04);
        const uint16_t flags38 = *reinterpret_cast<const uint16_t*>(q + 0x38);
        FontAtlasMeta  meta{};
        if (tex != nullptr && (flags38 & 0x4000u) == 0u && LookupFontAtlasMeta(tex, meta)) {
            uint32_t* colPtr  = reinterpret_cast<uint32_t*>(q + 0x30);
            uint32_t  origCol = *colPtr;
            uint32_t  shCol   = 0u;
            if (ComputeFontShadowColor(origCol, meta.fgColor, shCol)) {
                int32_t* x1Ptr = reinterpret_cast<int32_t*>(q + 0x08);
                int32_t* x2Ptr = reinterpret_cast<int32_t*>(q + 0x10);
                const int32_t origX1 = *x1Ptr;
                const int32_t origX2 = *x2Ptr;
                const int32_t off    = ClampFontShadowOffset(g_ui_cfg.fontShadowOffset);

                *x1Ptr += off;
                *x2Ptr += off;
                *colPtr = shCol;

                g_in_quad_shadow = true;
                g_orig_quad_draw_clipped(ecx, edx, yScroll + off, flags);
                g_in_quad_shadow = false;

                *x1Ptr  = origX1;
                *x2Ptr  = origX2;
                *colPtr = origCol;
            }
        }
    }
    return g_orig_quad_draw_clipped(ecx, edx, yScroll, flags);
}

uint32_t __fastcall Hook_UI_Font_Init(void* ecx, void* edx, void* strObj, int32_t strLen) {
    if (!g_orig_font_init) {
        return 0u;
    }
    const float fontScale = ClampFontScale(g_ui_cfg.fontScale);
    const bool  doScale   = (fabsf(fontScale - 1.0f) > 0.001f);

    float origUiScaleY = 1.0f;
    if (doScale) {
        origUiScaleY = fa_engine::EngineGlobal<float>(fa_engine::ADDR_g_UiScaleY);
        fa_engine::EngineGlobal<float>(fa_engine::ADDR_g_UiScaleY) = origUiScaleY * fontScale;
    }

    g_in_font_init = true;
    const uint32_t res = g_orig_font_init(ecx, edx, strObj, strLen);
    g_in_font_init = false;

    if (doScale) {
        fa_engine::EngineGlobal<float>(fa_engine::ADDR_g_UiScaleY) = origUiScaleY;
    }

    // Rejestrujemy wszystkie utworzone strony atlasu tej czcionki na wypadek bezposredniego uzycia.
    if (res != 0u && ecx != nullptr) {
        const uint8_t* fBytes  = reinterpret_cast<const uint8_t*>(ecx);
        void* const*   texArr  = *reinterpret_cast<void* const* const*>(fBytes + 0x52078u);
        const uint32_t fgColor = *reinterpret_cast<const uint32_t*>(fBytes + 0x48u);
        if (texArr != nullptr) {
            for (int i = 0; i < 64 && texArr[i] != nullptr; ++i) {
                RegisterFontAtlasTex(texArr[i], fgColor);
            }
        }
    }
    return res;
}

void __cdecl Hook_UI_Font_LoadWidths(
    HDC hdc, int32_t* widthBuf, int16_t height, int16_t weight,
    int32_t italic, uint32_t charset, const char* faceName)
{
    const float fontScale = ClampFontScale(g_ui_cfg.fontScale);
    if (g_in_font_init && fabsf(fontScale - 1.0f) > 0.001f && hdc != nullptr && widthBuf != nullptr) {
        // Przy zmienionym FontScale omijamy stary FontsCache\*.tmp (bez psucia domyslnych plikow cache)
        // i wyliczamy swieze szerokosci bezposrednio z biezacej czcionki GDI.
        for (UINT start = 0u; start < 0xFFFFu; start += 256u) {
            UINT count = 256u;
            if (start + count > 0xFFFFu) {
                count = 0xFFFFu - start;
            }
            const UINT last = start + count - 1u;
            if (!GetCharWidthW(hdc, start, last, reinterpret_cast<LPINT>(widthBuf + start))) {
                for (UINT ch = start; ch <= last; ++ch) {
                    int w = 0;
                    if (!GetCharWidthW(hdc, ch, ch, &w)) {
                        w = 0;
                    }
                    widthBuf[ch] = w;
                }
            }
        }
        widthBuf[0xFFFF] = 0;
        return;
    }

    if (g_orig_font_load_widths) {
        g_orig_font_load_widths(hdc, widthBuf, height, weight, italic, charset, faceName);
    }
}

void PaintAaGlyphPass(
    uint32_t*       surfPixels,
    uint32_t        surfPitchPixels,
    int32_t         dstBaseX,
    int32_t         dstBaseY,
    const uint32_t* dibPixels,
    int32_t         dibWidth,
    int32_t         glyphW,
    int32_t         glyphH,
    uint32_t        srcColor)
{
    for (int32_t r = 0; r < glyphH; ++r) {
        uint32_t*       dstRow = surfPixels + static_cast<size_t>(dstBaseY + r) * surfPitchPixels + dstBaseX;
        const uint32_t* srcRow = dibPixels + static_cast<size_t>(r) * static_cast<size_t>(dibWidth);
        for (int32_t c = 0; c < glyphW; ++c) {
            const uint32_t px  = srcRow[c];
            const uint8_t  r8  = static_cast<uint8_t>((px >> 16) & 0xFFu);
            const uint8_t  g8  = static_cast<uint8_t>((px >> 8) & 0xFFu);
            const uint8_t  b8  = static_cast<uint8_t>(px & 0xFFu);
            uint8_t        cov = (r8 > g8) ? r8 : g8;
            if (b8 > cov) {
                cov = b8;
            }
            if (cov != 0u) {
                dstRow[c] = BlendAntialiasedGlyphPixel(dstRow[c], srcColor, cov);
            }
        }
    }
}

uint32_t __fastcall Hook_UI_Font_Rasterize(
    void* ecx, void* edx, uint32_t chStart, uint32_t chEnd, uint32_t* outBuf, int32_t outPitch)
{
    if (!g_ui_cfg.fontQuality || ecx == nullptr) {
        return g_orig_font_rasterize ? g_orig_font_rasterize(ecx, edx, chStart, chEnd, outBuf, outPitch) : 0u;
    }

    uint8_t*       fontBytes = reinterpret_cast<uint8_t*>(ecx);
    HFONT          hFont     = *reinterpret_cast<HFONT*>(fontBytes + 0x04);
    const int32_t  tmHeight  = *reinterpret_cast<const int32_t*>(fontBytes + 0x08);
    const int32_t  maxGlyphW = *reinterpret_cast<const int32_t*>(fontBytes + 0x58);
    const uint32_t fgColor   = *reinterpret_cast<const uint32_t*>(fontBytes + 0x48);
    const uint32_t shColor   = *reinterpret_cast<const uint32_t*>(fontBytes + 0x4C);
    const int8_t   shX       = *reinterpret_cast<const int8_t*>(fontBytes + 0x52064);
    const int8_t   shY       = *reinterpret_cast<const int8_t*>(fontBytes + 0x52065);
    void* const*   texArr    = *reinterpret_cast<void* const* const*>(fontBytes + 0x52078u);

    if (hFont == nullptr || tmHeight <= 0 || maxGlyphW <= 0 || texArr == nullptr) {
        return g_orig_font_rasterize ? g_orig_font_rasterize(ecx, edx, chStart, chEnd, outBuf, outPitch) : 0u;
    }

    HDC memDc = CreateCompatibleDC(nullptr);
    if (memDc == nullptr) {
        return g_orig_font_rasterize ? g_orig_font_rasterize(ecx, edx, chStart, chEnd, outBuf, outPitch) : 0u;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = maxGlyphW;
    bmi.bmiHeader.biHeight      = -tmHeight; // Top-down DIB (y=0 u gory)
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void*   dibBits = nullptr;
    HBITMAP hDib    = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0u);
    if (hDib == nullptr || dibBits == nullptr) {
        if (hDib != nullptr) {
            DeleteObject(hDib);
        }
        DeleteDC(memDc);
        return g_orig_font_rasterize ? g_orig_font_rasterize(ecx, edx, chStart, chEnd, outBuf, outPitch) : 0u;
    }

    HGDIOBJ oldBmp  = SelectObject(memDc, hDib);
    HGDIOBJ oldFont = SelectObject(memDc, hFont);
    SetBkColor(memDc, RGB(0, 0, 0));
    SetTextColor(memDc, RGB(255, 255, 255));
    SetBkMode(memDc, OPAQUE);
    SetMapMode(memDc, MM_TEXT);
    SetTextAlign(memDc, TA_LEFT | TA_TOP | TA_NOUPDATECP);

    typedef int32_t (__fastcall* PFN_ComputeSubImageIndex)(void* ctex, void* edx, uint32_t frameKey);
    typedef void    (__fastcall* PFN_TexSurfaceMarkDirty)(void* surf, void* edx);
    auto computeSubIdxFn = reinterpret_cast<PFN_ComputeSubImageIndex>(fa_engine::FN_CTexture_ComputeSubImageIndex);
    auto markDirtyFn     = reinterpret_cast<PFN_TexSurfaceMarkDirty>(fa_engine::FN_TexSurface_MarkDirtyUpload);

    const int32_t shOffX = (shX > 0) ? static_cast<int32_t>(shX) : 0;
    const int32_t shOffY = (shY > 0) ? static_cast<int32_t>(shY) : 0;
    const int32_t fgOffX = (shX <= 0) ? -static_cast<int32_t>(shX) : 0;
    const int32_t fgOffY = (shY <= 0) ? -static_cast<int32_t>(shY) : 0;
    const bool    hasNativeShadow = (shX != 0 || shY != 0);

    const uint32_t startCh = chStart & 0xFFFFu;
    const uint32_t endCh   = chEnd & 0xFFFFu;
    const uint8_t  curBarW = fontBytes[99];

    uint32_t* const dibPx = reinterpret_cast<uint32_t*>(dibBits);
    const size_t    dibClearBytes = static_cast<size_t>(maxGlyphW) * static_cast<size_t>(tmHeight) * 4u;

    for (uint32_t c = startCh; c <= endCh; ++c) {
        const uint16_t texSlot = *reinterpret_cast<const uint16_t*>(fontBytes + 0x5Fu + c * 5u);
        void*          ctex    = texArr[texSlot];
        if (ctex == nullptr) {
            break;
        }

        memset(dibBits, 0, dibClearBytes);

        if (c == 1u) {
            const int32_t barW = (static_cast<int32_t>(curBarW) < maxGlyphW)
                ? static_cast<int32_t>(curBarW)
                : maxGlyphW;
            if (barW > 0) {
                uint32_t* botRow = dibPx + static_cast<size_t>(tmHeight - 1) * static_cast<size_t>(maxGlyphW);
                for (int32_t px = 0; px < barW; ++px) {
                    botRow[px] = 0x00FFFFFFu;
                }
            }
        } else if (c != 10u) {
            WCHAR wch = static_cast<WCHAR>((c == 0xF0u) ? L' ' : c);
            if (wch != 0) {
                TextOutW(memDc, 0, 0, &wch, 1);
            }
        }

        const int32_t gx = static_cast<int32_t>(fontBytes[0x5Cu + c * 5u]);
        const int32_t gy = static_cast<int32_t>(fontBytes[0x5Du + c * 5u]);
        int32_t       gw = static_cast<int32_t>(fontBytes[0x5Eu + c * 5u]);
        if (gw > maxGlyphW) {
            gw = maxGlyphW;
        }

        if (gw > 0) {
            if (outBuf == nullptr) {
                uint8_t*      ctexBytes = reinterpret_cast<uint8_t*>(ctex);
                const int32_t subIdx    = computeSubIdxFn(ctex, nullptr, 0u);
                void**        subArr    = *reinterpret_cast<void***>(ctexBytes + 0x28);
                void*         surf      = (subArr != nullptr) ? subArr[subIdx] : nullptr;
                if (surf != nullptr) {
                    uint8_t*       surfBytes = reinterpret_cast<uint8_t*>(surf);
                    const uint32_t surfW     = *reinterpret_cast<const uint32_t*>(surfBytes + 0x10);
                    const uint32_t surfH     = *reinterpret_cast<const uint32_t*>(surfBytes + 0x14);
                    uint32_t*      surfPx    = *reinterpret_cast<uint32_t**>(surfBytes + 0x34);
                    if (surfPx != nullptr &&
                        static_cast<int32_t>(gx + gw + (shOffX > fgOffX ? shOffX : fgOffX)) <= static_cast<int32_t>(surfW) &&
                        static_cast<int32_t>(gy + tmHeight + (shOffY > fgOffY ? shOffY : fgOffY)) <= static_cast<int32_t>(surfH)) {
                        int32_t* lockNest = reinterpret_cast<int32_t*>(ctexBytes + 0x08);
                        ++(*lockNest);
                        if (hasNativeShadow) {
                            PaintAaGlyphPass(surfPx, surfW, gx + shOffX, gy + shOffY, dibPx, maxGlyphW, gw, tmHeight, shColor);
                        }
                        PaintAaGlyphPass(surfPx, surfW, gx + fgOffX, gy + fgOffY, dibPx, maxGlyphW, gw, tmHeight, fgColor);
                        if (--(*lockNest) == 0) {
                            markDirtyFn(surf, nullptr);
                        }
                    }
                }
            } else {
                const uint32_t pitchPx = static_cast<uint32_t>(outPitch);
                if (hasNativeShadow) {
                    PaintAaGlyphPass(outBuf, pitchPx, gx + shOffX, gy + shOffY, dibPx, maxGlyphW, gw, tmHeight, shColor);
                }
                PaintAaGlyphPass(outBuf, pitchPx, gx + fgOffX, gy + fgOffY, dibPx, maxGlyphW, gw, tmHeight, fgColor);
            }
        }

        uint32_t*     maskPtr = reinterpret_cast<uint32_t*>(fontBytes + 0x50060u + (c >> 6) * 8u);
        const uint64_t bit    = 1ULL << (c & 63u);
        maskPtr[0] |= static_cast<uint32_t>(bit & 0xFFFFFFFFu);
        maskPtr[1] |= static_cast<uint32_t>(bit >> 32);
    }

    SelectObject(memDc, oldFont);
    SelectObject(memDc, oldBmp);
    DeleteObject(hDib);
    DeleteDC(memDc);
    return 1u;
}

#endif // _WIN32

} // namespace

int ClampFontShadowOffset(int offset) {
    if (offset < 1) return 1;
    if (offset > 3) return 3;
    return offset;
}

float ClampFontScale(float scale) {
    if (isnan(scale)) {
        return 1.0f;
    }
    if (scale < 0.75f) return 0.75f;
    if (scale > 1.50f) return 1.50f;
    return scale;
}

uint32_t ComputeRgbLuminance(uint32_t argb) {
    const uint32_t r = (argb >> 16) & 0xFFu;
    const uint32_t g = (argb >> 8) & 0xFFu;
    const uint32_t b = argb & 0xFFu;
    return (77u * r + 150u * g + 29u * b) >> 8;
}

uint32_t ModulateArgbColors(uint32_t c1, uint32_t c2) {
    if (c2 == 0xFFFFFFFFu) {
        return c1;
    }
    if (c1 == 0xFFFFFFFFu) {
        return c2;
    }
    uint32_t out = 0u;
    for (int shift = 0; shift <= 24; shift += 8) {
        const uint32_t a = (c1 >> shift) & 0xFFu;
        const uint32_t b = (c2 >> shift) & 0xFFu;
        const uint32_t m = (a * b + 127u) / 255u;
        out |= (m << shift);
    }
    return out;
}

bool ComputeFontShadowColor(uint32_t vertexColor, uint32_t fontFgColor, uint32_t& outShadowColor) {
    const uint32_t eff   = ModulateArgbColors(vertexColor, fontFgColor);
    const uint32_t origA = (eff >> 24) & 0xFFu;
    if (origA == 0u) {
        return false;
    }
    if (ComputeRgbLuminance(eff) < 48u) {
        return false;
    }
    const uint32_t shadowA = (origA * 210u) / 255u;
    if (shadowA == 0u) {
        return false;
    }
    outShadowColor = (shadowA << 24);
    return true;
}

uint32_t BlendAntialiasedGlyphPixel(uint32_t dstRgba, uint32_t srcColor, uint8_t coverage) {
    if (coverage == 0u) {
        return dstRgba;
    }
    const uint32_t srcA    = (srcColor >> 24) & 0xFFu;
    const uint32_t srcAEff = (srcA * static_cast<uint32_t>(coverage) + 127u) / 255u;
    if (srcAEff == 0u) {
        return dstRgba;
    }
    const uint32_t dstA = (dstRgba >> 24) & 0xFFu;
    if (dstA == 0u) {
        return (srcAEff << 24) | (srcColor & 0x00FFFFFFu);
    }
    if (srcAEff >= 255u) {
        return srcColor;
    }

    const uint32_t invSrcA   = 255u - srcAEff;
    const uint32_t dstWeight = (dstA * invSrcA + 127u) / 255u;
    uint32_t       outA      = srcAEff + dstWeight;
    if (outA > 255u) {
        outA = 255u;
    }
    if (outA == 0u) {
        return 0u;
    }

    uint32_t out = (outA << 24);
    for (int shift = 0; shift <= 16; shift += 8) {
        const uint32_t s = (srcColor >> shift) & 0xFFu;
        const uint32_t d = (dstRgba >> shift) & 0xFFu;
        uint32_t       c = (s * srcAEff + d * dstWeight + (outA / 2u)) / outA;
        if (c > 255u) {
            c = 255u;
        }
        out |= (c << shift);
    }
    return out;
}

bool InstallUiReimplHooks(const UiConfig& cfg, UiLogFn logFn) {
#ifdef _WIN32
    g_ui_cfg                  = cfg;
    g_ui_cfg.fontShadowOffset = ClampFontShadowOffset(cfg.fontShadowOffset);
    g_ui_cfg.fontScale        = ClampFontScale(cfg.fontScale);
    g_ui_log                  = logFn;

    const bool needScale  = (fabsf(g_ui_cfg.fontScale - 1.0f) > 0.001f);
    const bool needInit   = g_ui_cfg.fontShadow || g_ui_cfg.fontQuality || needScale;
    if (!needInit) {
        return true;
    }

    static const uint8_t kSigGlyphQuad[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x28, 0x8B, 0x45,
        0x24, 0x53, 0x56, 0x57, 0x85, 0xC0, 0x8B, 0xF1
    };
    static const uint8_t kSigQuadDraw[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x53, 0x8B,
        0x1D, 0xC4, 0xB7, 0x85, 0x00, 0x56, 0x8B, 0xF1
    };
    static const uint8_t kSigQuadDrawClipped[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x53, 0x8B,
        0x1D, 0xC4, 0xB7, 0x85, 0x00, 0x56, 0x8B, 0xF1
    };
    static const uint8_t kSigFontInit[16] = {
        0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x24, 0x02, 0x00,
        0x00, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x57, 0x8B
    };
    static const uint8_t kSigFontLoadWidths[16] = {
        0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x18, 0x01, 0x00,
        0x00, 0xA1, 0xA0, 0x09, 0x10, 0x01, 0x53, 0x56
    };
    static const uint8_t kSigFontRasterize[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x48, 0x53, 0x56,
        0x8B, 0xF1, 0x57, 0x8B, 0x46, 0x40, 0x85, 0xC0
    };

    bool okTag  = true;
    bool okDraw = true;
    bool okClip = true;
    if (g_ui_cfg.fontShadow) {
        okTag = g_hook_glyph_quad.Install(
            fa_engine::FN_UI_RenderGlyphQuad, kSigGlyphQuad, sizeof(kSigGlyphQuad), 6u,
            reinterpret_cast<void*>(&Hook_UI_RenderGlyphQuad));
        okDraw = g_hook_quad_draw.Install(
            fa_engine::FN_CUIQuad_Draw, kSigQuadDraw, sizeof(kSigQuadDraw), 6u,
            reinterpret_cast<void*>(&Hook_CUIQuad_Draw));
        okClip = g_hook_quad_draw_clipped.Install(
            fa_engine::FN_CUIQuad_DrawClipped, kSigQuadDrawClipped, sizeof(kSigQuadDrawClipped), 6u,
            reinterpret_cast<void*>(&Hook_CUIQuad_DrawClipped));
        g_orig_glyph_quad        = okTag  ? g_hook_glyph_quad.Trampoline<PFN_UI_RenderGlyphQuad>() : nullptr;
        g_orig_quad_draw         = okDraw ? g_hook_quad_draw.Trampoline<PFN_CUIQuad_Draw>() : nullptr;
        g_orig_quad_draw_clipped = okClip ? g_hook_quad_draw_clipped.Trampoline<PFN_CUIQuad_DrawClipped>() : nullptr;
    }

    const bool okInit = g_hook_font_init.Install(
        fa_engine::FN_UI_Font_Init, kSigFontInit, sizeof(kSigFontInit), 9u,
        reinterpret_cast<void*>(&Hook_UI_Font_Init));
    g_orig_font_init = okInit ? g_hook_font_init.Trampoline<PFN_UI_Font_Init>() : nullptr;

    bool okIat    = false;
    bool okRaster = false;
    if (g_ui_cfg.fontQuality) {
        okIat = PatchCreateFontAIat(true);
        if (okIat) {
            okRaster = g_hook_font_rasterize.Install(
                fa_engine::FN_UI_Font_Rasterize, kSigFontRasterize, sizeof(kSigFontRasterize), 6u,
                reinterpret_cast<void*>(&Hook_UI_Font_Rasterize));
            g_orig_font_rasterize = okRaster ? g_hook_font_rasterize.Trampoline<PFN_UI_Font_Rasterize>() : nullptr;
            if (!okRaster) {
                PatchCreateFontAIat(false);
                okIat = false;
            }
        }
    }

    bool okWidths = false;
    if (needScale) {
        okWidths = g_hook_font_load_widths.Install(
            fa_engine::FN_UI_Font_LoadWidths, kSigFontLoadWidths, sizeof(kSigFontLoadWidths), 9u,
            reinterpret_cast<void*>(&Hook_UI_Font_LoadWidths));
        g_orig_font_load_widths = okWidths ? g_hook_font_load_widths.Trampoline<PFN_UI_Font_LoadWidths>() : nullptr;
    }

    if (logFn) {
        logFn("UiReimpl: GlyphTag=%s, QuadDraw=%s, QuadClip=%s, FontInit=%s, CreateFontIAT=%s, RasterAA=%s, Widths=%s "
              "(FontShadow=%d, Offset=%d, Quality=%d, Scale=%.2f)",
              g_ui_cfg.fontShadow ? (okTag ? "OK" : "FAILED") : "OFF",
              g_ui_cfg.fontShadow ? (okDraw ? "OK" : "FAILED") : "OFF",
              g_ui_cfg.fontShadow ? (okClip ? "OK" : "FAILED") : "OFF",
              okInit ? "OK" : "FAILED",
              g_ui_cfg.fontQuality ? (okIat ? "OK" : "FAILED") : "OFF",
              g_ui_cfg.fontQuality ? (okRaster ? "OK" : "FAILED") : "OFF",
              needScale ? (okWidths ? "OK" : "FAILED") : "OFF",
              g_ui_cfg.fontShadow ? 1 : 0,
              g_ui_cfg.fontShadowOffset,
              g_ui_cfg.fontQuality ? 1 : 0,
              g_ui_cfg.fontScale);
    }

    return okTag && okDraw && okClip && okInit &&
           (!g_ui_cfg.fontQuality || (okIat && okRaster)) &&
           (!needScale || okWidths);
#else
    (void)cfg;
    (void)logFn;
    return false;
#endif
}

void UninstallUiReimplHooks() {
#ifdef _WIN32
    g_hook_font_load_widths.Uninstall();
    g_hook_font_rasterize.Uninstall();
    PatchCreateFontAIat(false);
    g_hook_font_init.Uninstall();
    g_hook_quad_draw_clipped.Uninstall();
    g_hook_quad_draw.Uninstall();
    g_hook_glyph_quad.Uninstall();

    g_orig_font_load_widths  = nullptr;
    g_orig_font_rasterize    = nullptr;
    g_orig_font_init         = nullptr;
    g_orig_quad_draw_clipped = nullptr;
    g_orig_quad_draw         = nullptr;
    g_orig_glyph_quad        = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        g_font_atlas_map.clear();
    }
#endif
}

} // namespace fa_reimpl
