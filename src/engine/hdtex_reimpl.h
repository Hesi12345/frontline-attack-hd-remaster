#pragma once
/**
 * hdtex_reimpl.h — Bezpieczny system podmiany tekstur HD (.dds DXT1/DXT3/DXT5/ARGB8888)
 * z katalogu hd_textures\ oraz logika filtrowania anizotropowego (AF 16x).
 *
 * Zasady bezpieczenstwa:
 * - Oryginalny bufor CPU 1x (CTexSurface+0x34) oraz logiczne wymiary (width +0x10,
 *   height +0x14) NIE sa modyfikowane, co chroni statyczne bufory .bss (0x0058FD50,
 *   Banner.tex) oraz dzielenie glifow czcionek UI (0x00745600).
 * - Gdy brak pliku .dds dla danej tekstury, wywolanie spada bezszelestnie do
 *   oryginalnej funkcji D3D8_UploadTexSurface (0x006C1340).
 */

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fa_reimpl {

#ifndef MAX_PATH
#define MAX_PATH 260
#endif

struct HdTexConfig {
    bool enableHdTextures = false;
    bool logVerbose       = false;
    char hdTexturesDir[MAX_PATH] = {};
};

typedef void (*HdTexLogFn)(const char* fmt, ...);

struct DdsInfo {
    uint32_t width             = 0u;
    uint32_t height            = 0u;
    uint32_t mipCount          = 0u;
    uint32_t d3dFormat         = 0u;
    bool     isCompressed      = false;
    bool     swapRB            = false;
    uint32_t blockBytes        = 0u;
    uint32_t pixelBytes        = 0u;
    size_t   dataOffset        = 0u;
    size_t   expectedDataBytes = 0u;
};

struct HdTexSessionStats {
    uint32_t overridesOk        = 0u;
    uint32_t overridesFailed    = 0u;
    uint32_t dxt1Count          = 0u;
    uint32_t dxt3Count          = 0u;
    uint32_t dxt5Count          = 0u;
    uint32_t argbCount          = 0u;
    uint64_t totalBytesUploaded = 0u;
    uint64_t totalUploadTimeUs  = 0u;
};

/**
 * Wylicza efektywny poziom filtrowania anizotropowego na podstawie konfiguracji
 * i mozliwosci urzadzenia D3D8 (D3DCAPS8::MaxAnisotropy + MINFANISOTROPIC).
 * Zwraca 0 lub docelowy poziom z {2, 4, 8, 16} przyciety do capsMaxAniso.
 */
uint32_t ComputeEffectiveAnisoLevel(int requested, uint32_t capsMaxAniso, bool supportsAniso);

/**
 * Regula nadpisania filtra SetTextureStageState:
 * dla stage <= 3 zamienia D3DTSS_MINFILTER(17) == D3DTEXF_LINEAR(2) na
 * D3DTEXF_ANISOTROPIC(3). D3DTEXF_POINT(1) (UI 2D, czcionki, woda RTT) oraz
 * MAGFILTER / MIPFILTER pozostawia nietkniete.
 */
uint32_t ComputeEffectiveTextureFilter(uint32_t stage, uint32_t type, uint32_t value, uint32_t effAniso);

/**
 * Buduje znormalizowana sciezke wzgledna pliku .dds dla tekstury VFS (.tex):
 * - dla pojedynczej klatki: <rel_bez_tex>.dds
 * - dla wielu klatek:       <rel_bez_tex>__NNN.dds (indeks unikalnego sub-obrazu)
 * Odrzuca nazwy puste, dynamiczne ('#...#'), bezwzgledne (':') oraz '..'.
 */
bool BuildHdTexRelativeDdsPath(
    const char* vfsPath,
    uint32_t    uniqueSubIdx,
    bool        isMultiFrame,
    char*       outBuf,
    size_t      outCap);

/** Wylicza rozmiar wiersza (w bajtach) i liczbe wierszy (blokow dla DXT) poziomu mip. */
void ComputeDdsMipLayout(
    const DdsInfo& info,
    uint32_t       level,
    uint32_t&      outRowBytes,
    uint32_t&      outNumRows);

/** Kopiuje jeden wiersz poziomu mip, opcjonalnie zamieniajac kanaly R <-> B (A8B8G8R8 -> A8R8G8B8). */
void CopyDdsMipRow(uint8_t* dst, const uint8_t* src, uint32_t rowBytes, bool swapRB);

/**
 * Waliduje naglowek DDS (128 B) i rozmiar calego lancucha mipmap w buforze.
 * Obsluguje DXT1, DXT3, DXT5 oraz nieskompresowane 32-bit A8R8G8B8 / X8R8G8B8 (POT).
 */
bool ParseAndValidateDdsHeader(const uint8_t* data, size_t size, DdsInfo& out);

/**
 * Sprawdza twarda czarna liste tekstur odczytywanych przez CPU do buforow .bss
 * (np. textures\banner.tex / banner.tex), ktorych nie wolno podmieniac w HD.
 */
bool IsBlacklistedCpuReadbackTexture(const char* vfsPath);

/** Bramka logowania pojedynczych kafelkow [HdTex] Override / fallback. */
bool ShouldLogHdTexVerbose(bool logVerbose);

/** Czy Release() obiektu IDirect3D8 powinien wypisac podsumowanie sesji (pomija obiekty enumeracyjne). */
bool ShouldLogHdTexSummaryOnD3DRelease(bool deviceCreated);

/** Reset, rejestracja, odczyt i jednorazowe logowanie podsumowania sesji HD. */
void ResetHdTexSessionStats();
void RecordHdTexUploadStat(bool ok, uint32_t d3dFormat, uint64_t bytesUploaded, uint64_t elapsedUs);
HdTexSessionStats GetHdTexSessionStats();
bool TryLogHdTexSessionSummary(HdTexLogFn overrideLogFn = nullptr);
void LogHdTexSessionSummary();

/** Negative cache dla uszkodzonych lub nieobslugiwanych plikow .dds. */
void MarkHdTexPathFailed(const char* relPath);
bool IsHdTexPathFailed(const char* relPath);
void ClearHdTexNegativeCache();

const char* DdsFormatName(uint32_t d3dFormat);

void SetHdTexD3D8Caps(bool supportDxt1, bool supportDxt3, bool supportDxt5);
bool InstallHdTexReimplHooks(const HdTexConfig& cfg, HdTexLogFn logFn);
void UninstallHdTexReimplHooks();

} // namespace fa_reimpl
