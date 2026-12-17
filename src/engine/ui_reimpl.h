#pragma once
/**
 * ui_reimpl.h — Poprawa czytelnosci czcionek UI w 1440p (cien, jakosc GDI
 * ANTIALIASED_QUALITY z 32-bitowym rasteryzerem glifow oraz opcjonalne skalowanie
 * rozmiaru czcionek z bezpiecznym ominieciem starego FontsCache).
 */

#include <stdint.h>

namespace fa_reimpl {

struct UiConfig {
    bool  fontShadow       = false;
    int   fontShadowOffset = 1;
    bool  fontQuality      = false;
    float fontScale        = 1.0f;
    bool  logVerbose       = false;
};

using UiLogFn = void (*)(const char* fmt, ...);

/** Przycina przesuniecie cienia do bezpiecznego zakresu [1..3] px. */
int ClampFontShadowOffset(int offset);

/** Przycina mnoznik rozmiaru czcionki do [0.75..1.50]; NaN -> 1.0f. */
float ClampFontScale(float scale);

/** Wylicza przyblizona luminancje RGB (0..255): (77*R + 150*G + 29*B) >> 8. */
uint32_t ComputeRgbLuminance(uint32_t argb);

/** Moduluje dwa kolory 32-bit (kanaly niezalezne od kolejnosci R/B). */
uint32_t ModulateArgbColors(uint32_t c1, uint32_t c2);

/**
 * Wyznacza kolor cienia (czarny z proporcjonalna alfa) dla zadanego koloru wierzcholka
 * oraz koloru czcionki. Zwraca false (brak cienia), gdy alfa == 0 lub tekst jest
 * bardzo ciemny (luminancja < 48), aby nie psuc ciemnych napisow na jasnym tle.
 */
bool ComputeFontShadowColor(uint32_t vertexColor, uint32_t fontFgColor, uint32_t& outShadowColor);

/** Wygladzane blendowanie pojedynczego piksela glifu (Porter-Duff straight-alpha over). */
uint32_t BlendAntialiasedGlyphPixel(uint32_t dstRgba, uint32_t srcColor, uint8_t coverage);

bool InstallUiReimplHooks(const UiConfig& cfg, UiLogFn logFn);
void UninstallUiReimplHooks();

} // namespace fa_reimpl
