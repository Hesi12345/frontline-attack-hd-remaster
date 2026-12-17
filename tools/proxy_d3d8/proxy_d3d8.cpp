#include "d3d8_min.h"
#include "inline_hook.h"
#include "engine_globals.h"
#include "camera_reimpl.h"
#include "timer_reimpl.h"
#include "input_reimpl.h"
#include "renderer_reimpl.h"
#include "sim_reimpl.h"
#include "world_reimpl.h"
#include "entity_reimpl.h"
#include "combat_reimpl.h"
#include "hdtex_reimpl.h"
#include "ui_reimpl.h"
#include "speed_hud.h"
#include "re_config_defaults.h"
#include "vfs_filter.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

namespace {

// -----------------------------------------------------------------------------
// Konfiguracja fa_re.ini i sciezki
// -----------------------------------------------------------------------------
struct ProxyConfig {
    int   log_verbose                = fa_reimpl::kDefaultLogVerbose;
    int   use_local_data_path        = fa_reimpl::kDefaultUseLocalDataPath;
    int   force_windowed             = fa_reimpl::kDefaultForceWindowed;
    int   force_borderless           = fa_reimpl::kDefaultForceBorderlessWindow;
    int   fix_aspect_ratio           = fa_reimpl::kDefaultFixAspectRatio;
    float fov_scale                  = fa_reimpl::kDefaultFovScale;
    float max_zoom_scale             = fa_reimpl::kDefaultMaxZoomScale;
    int   scale_fog_with_zoom        = fa_reimpl::kDefaultScaleFogWithZoom;
    int   unlock_camera_pitch        = fa_reimpl::kDefaultUnlockCameraPitch;
    int   anisotropic_filtering      = fa_reimpl::kDefaultAnisotropicFiltering;
    int   enable_hd_textures         = fa_reimpl::kDefaultEnableHdTextures;
    int   force_max_mesh_lod         = fa_reimpl::kDefaultForceMaxMeshLod;
    int   scale_mesh_draw_dist       = fa_reimpl::kDefaultScaleMeshDrawDist;
    int   font_shadow                = fa_reimpl::kDefaultFontShadow;
    int   font_shadow_offset         = fa_reimpl::kDefaultFontShadowOffset;
    int   font_quality               = fa_reimpl::kDefaultFontQuality;
    float font_scale                 = fa_reimpl::kDefaultFontScale;
    int   enable_wasd_camera         = fa_reimpl::kDefaultEnableWasdCamera;
    int   suppress_wasd_unit_hotkeys = fa_reimpl::kDefaultSuppressWasdUnitHotkeys;
    float camera_scroll_speed        = fa_reimpl::kDefaultCameraScrollSpeed;
    int   esc_opens_menu             = fa_reimpl::kDefaultEscOpensMenu;
    int   target_fps                 = fa_reimpl::kDefaultTargetFps;
    int   log_frame_stats            = fa_reimpl::kDefaultLogFrameStats;
    int   disable_adaptive_draw_dist = fa_reimpl::kDefaultDisableAdaptiveDrawDist;
    float sim_speed_scale            = fa_reimpl::kDefaultSimSpeedScale;
    int   enable_speed_hotkeys       = fa_reimpl::kDefaultEnableSpeedHotkeys;
    int   show_speed_hud             = fa_reimpl::kDefaultShowSpeedHud;
    int   reimpl_sim_subsystems      = fa_reimpl::kDefaultReimplSimSubsystems;
    int   reimpl_entity_subsystems   = fa_reimpl::kDefaultReimplEntitySubsystems;
    int   reimpl_combat_subsystems   = fa_reimpl::kDefaultReimplCombatSubsystems;
};

ProxyConfig         g_cfg;
HMODULE             g_real_d3d8 = nullptr;
HMODULE             g_self_module = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_exception_filter = nullptr;
bool                g_exception_filter_installed = false;
volatile LONG       g_in_crash_handler = 0;
CRITICAL_SECTION    g_lock;
char                g_dll_dir[MAX_PATH]  = "";
char                g_exe_dir[MAX_PATH]  = "";
char                g_host_exe[MAX_PATH] = "";
char                g_log_path[MAX_PATH] = "fa_proxy.log";
char                g_ini_path[MAX_PATH] = "fa_re.ini";
HANDLE              g_log_file           = INVALID_HANDLE_VALUE;
bool                g_ini_auto_created   = false;
fa_hook::HostPeInfo g_host_pe;
bool                g_is_fa_ex2 = false;

// Stan hookow VFS
fa_hook::InlineHook g_hook_vfs_init;
fa_hook::InlineHook g_hook_vfs_mount;
DWORD g_vfs_mount_depth_tls = TLS_OUT_OF_INDEXES;
bool  g_in_vfs_init         = false;
bool  g_vfs_mounted_local   = false;

typedef IDirect3D8* (__stdcall* PFN_Direct3DCreate8)(UINT SDKVersion);

// Oryginalne konwencje __thiscall z FA.ex2 emulowane przez __fastcall (ECX=this, EDX=dummy):
// 0x0071C560: ret 0x1c (7 argumentow stosowych)
typedef void (__fastcall* PFN_VFS_InitFromRegistry)(
    void* thisPtr, void* edx,
    void* a1, void* a2, void* a3, void* a4,
    const char* a5, const char* a6, const char* a7);

// 0x0071DB20: ret 0x08 (2 argumenty stosowe)
typedef void (__fastcall* PFN_VFS_MountPattern)(
    void* thisPtr, void* edx,
    const char* baseDir, const char* pattern);

// Identyfikatory COM
const GUID kIID_IUnknown   = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID kIID_IDirect3D8 = {0x1DD9E8DA, 0x1C77, 0x4D40, {0xB0, 0xCF, 0x98, 0xFE, 0xFD, 0xFF, 0x95, 0x12}};

enum ExportIdx {
    EXP_MAX_WIN_SHIM = 0,
    EXP_VAL_PS       = 1,
    EXP_VAL_VS       = 2,
    EXP_DEBUG_MUTE   = 3,
    EXP_CREATE8      = 4,
    EXP_COUNT        = 5
};

const char* const kExportNames[EXP_COUNT] = {
    "Direct3D8EnableMaximizedWindowedModeShim",
    "ValidatePixelShader",
    "ValidateVertexShader",
    "DebugSetMute",
    "Direct3DCreate8"
};

FARPROC g_exports[EXP_COUNT] = {};

void LogLine(const char* fmt, ...) {
    EnterCriticalSection(&g_lock);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        g_log_file = CreateFileA(
            g_log_path,
            FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
    }
    if (g_log_file != INVALID_HANDLE_VALUE) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char lineBuf[2048];
        int pos = snprintf(lineBuf, sizeof(lineBuf),
                           "[%04u-%02u-%02u %02u:%02u:%02u.%03u] ",
                           st.wYear, st.wMonth, st.wDay,
                           st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        if (pos < 0) {
            pos = 0;
        }
        if (static_cast<size_t>(pos) < sizeof(lineBuf) - 2u) {
            va_list ap;
            va_start(ap, fmt);
            int msgLen = vsnprintf(lineBuf + pos, sizeof(lineBuf) - static_cast<size_t>(pos) - 2u, fmt, ap);
            va_end(ap);
            if (msgLen > 0) {
                const size_t avail = sizeof(lineBuf) - static_cast<size_t>(pos) - 2u;
                pos += (static_cast<size_t>(msgLen) < avail) ? msgLen : static_cast<int>(avail);
            }
        }
        lineBuf[pos++] = '\n';
        lineBuf[pos]   = '\0';
        DWORD written  = 0u;
        WriteFile(g_log_file, lineBuf, static_cast<DWORD>(pos), &written, nullptr);
    }
    LeaveCriticalSection(&g_lock);
}

#define LogVerbose(...) do { if (g_cfg.log_verbose) LogLine(__VA_ARGS__); } while (0)

bool IsReadableAddress(uintptr_t addr, size_t size) {
    if (addr == 0u || size == 0u) {
        return false;
    }
    uintptr_t cur = addr;
    const uintptr_t end = addr + size;
    if (end < addr) {
        return false;
    }
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            return false;
        }
        if (mbi.State != MEM_COMMIT) {
            return false;
        }
        const DWORD prot = mbi.Protect;
        if ((prot & (PAGE_GUARD | PAGE_NOACCESS)) != 0u) {
            return false;
        }
        const DWORD baseProt = prot & 0xFFu;
        const bool readable =
            (baseProt == PAGE_READONLY) ||
            (baseProt == PAGE_READWRITE) ||
            (baseProt == PAGE_WRITECOPY) ||
            (baseProt == PAGE_EXECUTE_READ) ||
            (baseProt == PAGE_EXECUTE_READWRITE) ||
            (baseProt == PAGE_EXECUTE_WRITECOPY);
        if (!readable) {
            return false;
        }
        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) {
            return false;
        }
        cur = regionEnd;
    }
    return true;
}

bool FormatAddressInfo(uintptr_t addr, char* buf, size_t cap) {
    if (buf == nullptr || cap == 0u) {
        return false;
    }
    buf[0] = '\0';
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr),
            &mod) || mod == nullptr) {
        snprintf(buf, cap, "unknown");
        return false;
    }

    char path[MAX_PATH] = {};
    const char* baseName = "module";
    if (GetModuleFileNameA(mod, path, sizeof(path)) > 0u) {
        const char* slash = strrchr(path, '\\');
        baseName = slash ? (slash + 1) : path;
    }
    const uintptr_t rva = addr - reinterpret_cast<uintptr_t>(mod);

    if (mod == g_self_module) {
        size_t symCount = 0u;
        const fa_reimpl::CombatSymbolEntry* syms = fa_reimpl::GetCombatReimplSymbols(&symCount);
        const char* bestName = nullptr;
        uintptr_t   bestDiff = 0x2000u;
        for (size_t i = 0u; i < symCount; ++i) {
            const uintptr_t symAddr = reinterpret_cast<uintptr_t>(syms[i].addr);
            if (symAddr <= addr && (addr - symAddr) < bestDiff) {
                bestDiff = addr - symAddr;
                bestName = syms[i].name;
            }
        }
        if (bestName != nullptr) {
            snprintf(buf, cap, "%s+0x%08lX [%s+0x%lX]",
                     baseName, static_cast<unsigned long>(rva),
                     bestName, static_cast<unsigned long>(bestDiff));
            return true;
        }
    }

    snprintf(buf, cap, "%s+0x%08lX", baseName, static_cast<unsigned long>(rva));
    return true;
}

LONG WINAPI ProxyUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    if (InterlockedCompareExchange(&g_in_crash_handler, 1, 0) != 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (g_log_file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(g_log_file);
    }

    FILE* fp = fopen(g_log_path, "a");
    if (fp != nullptr) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const char* tsFmt = "[%04u-%02u-%02u %02u:%02u:%02u.%03u] ";

        if (ep != nullptr && ep->ExceptionRecord != nullptr) {
            const EXCEPTION_RECORD* er = ep->ExceptionRecord;
            const uintptr_t exAddr = reinterpret_cast<uintptr_t>(er->ExceptionAddress);
            char addrBuf[256] = {};
            FormatAddressInfo(exAddr, addrBuf, sizeof(addrBuf));

            fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(fp, "=== UNHANDLED EXCEPTION ===\n");
            fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(fp, "  ExceptionCode=0x%08lX, ExceptionFlags=0x%08lX, ExceptionAddress=0x%08lX (%s)\n",
                    static_cast<unsigned long>(er->ExceptionCode),
                    static_cast<unsigned long>(er->ExceptionFlags),
                    static_cast<unsigned long>(exAddr),
                    addrBuf);

            if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2u) {
                const ULONG_PTR op = er->ExceptionInformation[0];
                const char* opStr = (op == 0u) ? "READ" : ((op == 1u) ? "WRITE" : ((op == 8u) ? "DEP" : "OTHER"));
                fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
                fprintf(fp, "  AccessViolation: op=%s (%lu), TargetAddress=0x%08lX\n",
                        opStr,
                        static_cast<unsigned long>(op),
                        static_cast<unsigned long>(er->ExceptionInformation[1]));
            }
        }

        if (ep != nullptr && ep->ContextRecord != nullptr) {
            const CONTEXT* ctx = ep->ContextRecord;
            char eipBuf[256] = {};
            FormatAddressInfo(static_cast<uintptr_t>(ctx->Eip), eipBuf, sizeof(eipBuf));
            fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(fp, "  Registers: EAX=0x%08lX EBX=0x%08lX ECX=0x%08lX EDX=0x%08lX ESI=0x%08lX EDI=0x%08lX\n",
                    static_cast<unsigned long>(ctx->Eax),
                    static_cast<unsigned long>(ctx->Ebx),
                    static_cast<unsigned long>(ctx->Ecx),
                    static_cast<unsigned long>(ctx->Edx),
                    static_cast<unsigned long>(ctx->Esi),
                    static_cast<unsigned long>(ctx->Edi));
            fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(fp, "             EBP=0x%08lX ESP=0x%08lX EIP=0x%08lX (%s) EFLAGS=0x%08lX\n",
                    static_cast<unsigned long>(ctx->Ebp),
                    static_cast<unsigned long>(ctx->Esp),
                    static_cast<unsigned long>(ctx->Eip),
                    eipBuf,
                    static_cast<unsigned long>(ctx->EFlags));

            const uintptr_t sp = static_cast<uintptr_t>(ctx->Esp);
            fprintf(fp, tsFmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(fp, "  Stack ESP[0..15]:\n");
            for (int i = 0; i < 16; ++i) {
                const uintptr_t slotAddr = sp + static_cast<uintptr_t>(i * 4);
                if (!IsReadableAddress(slotAddr, 4u)) {
                    fprintf(fp, "    ESP+0x%02X (0x%08lX): <unreadable>\n",
                            i * 4, static_cast<unsigned long>(slotAddr));
                    break;
                }
                const uint32_t val = *reinterpret_cast<const uint32_t*>(slotAddr);
                char valBuf[256] = {};
                if (FormatAddressInfo(static_cast<uintptr_t>(val), valBuf, sizeof(valBuf))) {
                    fprintf(fp, "    ESP+0x%02X: 0x%08lX (%s)\n",
                            i * 4, static_cast<unsigned long>(val), valBuf);
                } else {
                    fprintf(fp, "    ESP+0x%02X: 0x%08lX\n",
                            i * 4, static_cast<unsigned long>(val));
                }
            }
        }

        fflush(fp);
        fclose(fp);
    }

    if (g_prev_exception_filter != nullptr) {
        return g_prev_exception_filter(ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void InitPathsAndConfig(HINSTANCE hinstDLL) {
    char mod_path[MAX_PATH] = {};
    if (GetModuleFileNameA(hinstDLL, mod_path, MAX_PATH) > 0) {
        char* slash = strrchr(mod_path, '\\');
        if (slash) {
            *(slash + 1) = '\0';
            snprintf(g_dll_dir, sizeof(g_dll_dir), "%s", mod_path);
            snprintf(g_log_path, sizeof(g_log_path), "%sfa_proxy.log", g_dll_dir);
            snprintf(g_ini_path, sizeof(g_ini_path), "%sfa_re.ini", g_dll_dir);
        }
    }

    char exe_path[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
        snprintf(g_host_exe, sizeof(g_host_exe), "%s", exe_path);
        char* slash = strrchr(exe_path, '\\');
        if (slash) {
            // FA.ex2 w VFS_InitFromRegistry (0x0071C560) ucina separator przed wywolaniem
            // VFS_MountPattern(baseDir, ">"), wiec g_exe_dir nie ma koncowego '\'.
            *slash = '\0';
            snprintf(g_exe_dir, sizeof(g_exe_dir), "%s", exe_path);
        }
    }

    fa_hook::ReadHostPeInfo(g_host_pe);
    g_is_fa_ex2 = fa_hook::IsFAEx2PeInfo(g_host_pe);

    // Jesli obok d3d8.dll nie istnieje jeszcze fa_re.ini, utworz go z domyslnym
    // nowoczesnym presetem (bez nadpisywania istniejacego pliku uzytkownika).
    g_ini_auto_created = fa_reimpl::EnsureDefaultFaReIniExists(g_ini_path);

    g_cfg.log_verbose         = GetPrivateProfileIntA("General",   "LogVerbose",            fa_reimpl::kDefaultLogVerbose,            g_ini_path);
    g_cfg.use_local_data_path = GetPrivateProfileIntA("Isolation", "UseLocalDataPath",      fa_reimpl::kDefaultUseLocalDataPath,      g_ini_path);
    g_cfg.force_windowed      = GetPrivateProfileIntA("Display",   "ForceWindowed",         fa_reimpl::kDefaultForceWindowed,         g_ini_path);
    g_cfg.force_borderless    = GetPrivateProfileIntA("Display",   "ForceBorderlessWindow", fa_reimpl::kDefaultForceBorderlessWindow, g_ini_path);
    g_cfg.fix_aspect_ratio    = GetPrivateProfileIntA("Display",   "FixAspectRatio",        fa_reimpl::kDefaultFixAspectRatio,        g_ini_path);

    char fov_buf[64] = {};
    GetPrivateProfileStringA("Display", "FovScale", "1.0", fov_buf, sizeof(fov_buf), g_ini_path);
    char* endptr = nullptr;
    float parsed_fov = strtof(fov_buf, &endptr);
    if (endptr == fov_buf || parsed_fov < 0.25f || parsed_fov > 3.0f || isnan(parsed_fov)) {
        parsed_fov = fa_reimpl::kDefaultFovScale;
    }
    g_cfg.fov_scale = parsed_fov;

    char zoom_buf[64] = {};
    GetPrivateProfileStringA("Display", "MaxZoomScale", "1.5", zoom_buf, sizeof(zoom_buf), g_ini_path);
    char* zoom_end = nullptr;
    float parsed_zoom = strtof(zoom_buf, &zoom_end);
    if (zoom_end == zoom_buf || parsed_zoom < 0.5f || parsed_zoom > 4.0f || isnan(parsed_zoom)) {
        parsed_zoom = fa_reimpl::kDefaultMaxZoomScale;
    }
    g_cfg.max_zoom_scale = parsed_zoom;

    g_cfg.scale_fog_with_zoom        = GetPrivateProfileIntA("Display",  "ScaleFogWithZoom",        fa_reimpl::kDefaultScaleFogWithZoom,        g_ini_path);
    g_cfg.unlock_camera_pitch        = GetPrivateProfileIntA("Display",  "UnlockCameraPitch",       fa_reimpl::kDefaultUnlockCameraPitch,       g_ini_path);
    g_cfg.anisotropic_filtering      = GetPrivateProfileIntA("Display",  "AnisotropicFiltering",    fa_reimpl::kDefaultAnisotropicFiltering,    g_ini_path);
    g_cfg.enable_hd_textures         = GetPrivateProfileIntA("Display",  "EnableHdTextures",        fa_reimpl::kDefaultEnableHdTextures,        g_ini_path);
    g_cfg.force_max_mesh_lod         = GetPrivateProfileIntA("Display",  "ForceMaxMeshLod",         fa_reimpl::kDefaultForceMaxMeshLod,         g_ini_path);
    g_cfg.scale_mesh_draw_dist       = GetPrivateProfileIntA("Display",  "ScaleMeshDrawDist",       fa_reimpl::kDefaultScaleMeshDrawDist,       g_ini_path);

    g_cfg.font_shadow                = GetPrivateProfileIntA("UI",       "FontShadow",              fa_reimpl::kDefaultFontShadow,              g_ini_path);
    g_cfg.font_shadow_offset         = fa_reimpl::ClampFontShadowOffset(
        GetPrivateProfileIntA("UI", "FontShadowOffset", fa_reimpl::kDefaultFontShadowOffset, g_ini_path));
    g_cfg.font_quality               = GetPrivateProfileIntA("UI",       "FontQuality",             fa_reimpl::kDefaultFontQuality,             g_ini_path);
    {
        char fscale_buf[64] = {};
        GetPrivateProfileStringA("UI", "FontScale", "1.00", fscale_buf, sizeof(fscale_buf), g_ini_path);
        char* fscale_end = nullptr;
        float parsed_fscale = strtof(fscale_buf, &fscale_end);
        if (fscale_end == fscale_buf || !isfinite(parsed_fscale)) {
            parsed_fscale = fa_reimpl::kDefaultFontScale;
        }
        g_cfg.font_scale = fa_reimpl::ClampFontScale(parsed_fscale);
    }

    g_cfg.enable_wasd_camera         = GetPrivateProfileIntA("Controls", "EnableWasdCamera",        fa_reimpl::kDefaultEnableWasdCamera,        g_ini_path);
    g_cfg.suppress_wasd_unit_hotkeys = GetPrivateProfileIntA("Controls", "SuppressWasdUnitHotkeys", fa_reimpl::kDefaultSuppressWasdUnitHotkeys, g_ini_path);

    char scroll_buf[64] = {};
    GetPrivateProfileStringA("Controls", "CameraScrollSpeed", "1.0", scroll_buf, sizeof(scroll_buf), g_ini_path);
    char* scroll_end = nullptr;
    float parsed_scroll = strtof(scroll_buf, &scroll_end);
    if (scroll_end == scroll_buf || parsed_scroll < 0.25f || parsed_scroll > 4.0f || isnan(parsed_scroll)) {
        parsed_scroll = fa_reimpl::kDefaultCameraScrollSpeed;
    }
    g_cfg.camera_scroll_speed = parsed_scroll;

    g_cfg.esc_opens_menu             = GetPrivateProfileIntA("Controls",    "EscOpensMenu",            fa_reimpl::kDefaultEscOpensMenu,            g_ini_path);
    g_cfg.target_fps                 = GetPrivateProfileIntA("Performance", "TargetFPS",               fa_reimpl::kDefaultTargetFps,               g_ini_path);
    g_cfg.log_frame_stats            = GetPrivateProfileIntA("Performance", "LogFrameStats",           fa_reimpl::kDefaultLogFrameStats,           g_ini_path);
    g_cfg.disable_adaptive_draw_dist = GetPrivateProfileIntA("Performance", "DisableAdaptiveDrawDist", fa_reimpl::kDefaultDisableAdaptiveDrawDist, g_ini_path);

    char sim_buf[64] = {};
    GetPrivateProfileStringA("Gameplay", "SimSpeedScale", "1.0", sim_buf, sizeof(sim_buf), g_ini_path);
    char* sim_end = nullptr;
    float parsed_sim = strtof(sim_buf, &sim_end);
    if (sim_end == sim_buf || !isfinite(parsed_sim) || parsed_sim < 0.25f || parsed_sim > 4.0f) {
        parsed_sim = fa_reimpl::kDefaultSimSpeedScale;
    }
    g_cfg.sim_speed_scale       = parsed_sim;
    g_cfg.enable_speed_hotkeys  = GetPrivateProfileIntA("Gameplay", "EnableSpeedHotkeys",  fa_reimpl::kDefaultEnableSpeedHotkeys,  g_ini_path);
    g_cfg.show_speed_hud           = GetPrivateProfileIntA("Gameplay", "ShowSpeedHud",           fa_reimpl::kDefaultShowSpeedHud,           g_ini_path);
    g_cfg.reimpl_sim_subsystems    = GetPrivateProfileIntA("Gameplay", "ReimplSimSubsystems",    fa_reimpl::kDefaultReimplSimSubsystems,    g_ini_path);
    g_cfg.reimpl_entity_subsystems = GetPrivateProfileIntA("Gameplay", "ReimplEntitySubsystems", fa_reimpl::kDefaultReimplEntitySubsystems, g_ini_path);
    g_cfg.reimpl_combat_subsystems = GetPrivateProfileIntA("Gameplay", "ReimplCombatSubsystems", fa_reimpl::kDefaultReimplCombatSubsystems, g_ini_path);
}

// -----------------------------------------------------------------------------
// Hooki VFS (UseLocalDataPath=1)
// -----------------------------------------------------------------------------
struct VfsMountDepthGuard {
    int prevDepth = 0;
    VfsMountDepthGuard() {
        if (g_vfs_mount_depth_tls != TLS_OUT_OF_INDEXES) {
            prevDepth = static_cast<int>(reinterpret_cast<uintptr_t>(TlsGetValue(g_vfs_mount_depth_tls)));
            TlsSetValue(g_vfs_mount_depth_tls, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(prevDepth + 1)));
        }
    }
    ~VfsMountDepthGuard() {
        if (g_vfs_mount_depth_tls != TLS_OUT_OF_INDEXES) {
            TlsSetValue(g_vfs_mount_depth_tls, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(prevDepth)));
        }
    }
};

void __fastcall Hook_VFS_MountPattern(void* thisPtr, void* /*edx*/, const char* baseDir, const char* pattern) {
    auto orig = g_hook_vfs_mount.Trampoline<PFN_VFS_MountPattern>();
    if (!orig) {
        return;
    }

    const int depth = (g_vfs_mount_depth_tls != TLS_OUT_OF_INDEXES)
        ? static_cast<int>(reinterpret_cast<uintptr_t>(TlsGetValue(g_vfs_mount_depth_tls)))
        : 0;

    if (depth > 0) {
        if (fa_vfs::ShouldSkipWorkspaceSubdir(g_exe_dir, baseDir, pattern)) {
            LogVerbose("VFS_MountPattern[depth=%d]: skipping workspace dir ('%s', '%s')",
                       depth,
                       baseDir ? baseDir : "(null)",
                       pattern ? pattern : "(null)");
            return;
        }
        VfsMountDepthGuard guard;
        orig(thisPtr, nullptr, baseDir, pattern);
        return;
    }

    if (g_in_vfs_init) {
        if (!g_vfs_mounted_local) {
            g_vfs_mounted_local = true;
            LogLine("VFS_MountPattern[depth=0]: redirecting ('%s', '%s') -> ('%s', '>')",
                    baseDir ? baseDir : "(null)",
                    pattern ? pattern : "(null)",
                    g_exe_dir);
            VfsMountDepthGuard guard;
            orig(thisPtr, nullptr, g_exe_dir, ">");
        } else {
            LogVerbose("VFS_MountPattern[depth=0]: skipping extra registry mount ('%s', '%s')",
                       baseDir ? baseDir : "(null)",
                       pattern ? pattern : "(null)");
        }
        return;
    }

    VfsMountDepthGuard guard;
    orig(thisPtr, nullptr, baseDir, pattern);
}

void __fastcall Hook_VFS_InitFromRegistry(
    void* thisPtr, void* /*edx*/,
    void* a1, void* a2, void* a3, void* a4,
    const char* a5, const char* a6, const char* a7)
{
    auto orig_init  = g_hook_vfs_init.Trampoline<PFN_VFS_InitFromRegistry>();

    g_in_vfs_init       = true;
    g_vfs_mounted_local = false;
    LogVerbose("VFS_InitFromRegistry: entering (subkey='%s', val='%s')",
               a5 ? a5 : "(null)", a7 ? a7 : "(null)");

    if (orig_init) {
        orig_init(thisPtr, nullptr, a1, a2, a3, a4, a5, a6, a7);
    }
    g_in_vfs_init = false;

    if (!g_vfs_mounted_local && g_exe_dir[0] != '\0') {
        g_vfs_mounted_local = true;
        LogLine("VFS_InitFromRegistry: DataPath missing/empty, mounting local ('%s', '>')", g_exe_dir);
        Hook_VFS_MountPattern(thisPtr, nullptr, g_exe_dir, ">");
    }
}

void InstallEngineHooksIfEnabled() {
    const bool need_vfs   = (g_cfg.use_local_data_path != 0);
    const bool need_cam   = (g_cfg.fix_aspect_ratio != 0 ||
                             fabsf(g_cfg.fov_scale - 1.0f) > 0.001f ||
                             fabsf(g_cfg.max_zoom_scale - 1.0f) > 0.001f ||
                             g_cfg.scale_fog_with_zoom != 0 ||
                             g_cfg.unlock_camera_pitch != 0);
    const bool need_timer = (g_cfg.target_fps > 0 || g_cfg.log_frame_stats != 0);
    const bool need_input = (g_cfg.enable_wasd_camera != 0 ||
                             fabsf(g_cfg.camera_scroll_speed - 1.0f) > 0.001f ||
                             g_cfg.esc_opens_menu != 0 ||
                             g_cfg.enable_speed_hotkeys != 0 ||
                             g_cfg.show_speed_hud != 0);
    const bool need_renderer = (g_cfg.disable_adaptive_draw_dist != 0 ||
                                g_cfg.show_speed_hud != 0 ||
                                g_cfg.force_max_mesh_lod != 0 ||
                                (g_cfg.scale_mesh_draw_dist != 0 && g_cfg.max_zoom_scale > 1.0f));
    const bool need_sim      = (fabsf(g_cfg.sim_speed_scale - 1.0f) > 0.001f ||
                                g_cfg.enable_speed_hotkeys != 0 ||
                                g_cfg.show_speed_hud != 0 ||
                                g_cfg.reimpl_sim_subsystems != 0);
    const bool need_entity   = (g_cfg.reimpl_entity_subsystems != 0);
    const bool need_combat   = (g_cfg.reimpl_combat_subsystems != 0);
    const bool need_hdtex    = (g_cfg.enable_hd_textures != 0);
    const bool need_ui       = (g_cfg.font_shadow != 0 ||
                                g_cfg.font_quality != 0 ||
                                fabsf(g_cfg.font_scale - 1.0f) > 0.001f);
    if (!need_vfs && !need_cam && !need_timer && !need_input && !need_renderer && !need_sim && !need_entity && !need_combat && !need_hdtex && !need_ui) {
        return;
    }

    if (!g_is_fa_ex2) {
        LogLine("EngineHooks: host PE does not match FA.ex2 — hooks skipped. "
                "actual(machine=0x%04X, ts=0x%08X, entry=0x%08X, base=0x%08X, size=0x%08X) vs "
                "expected(machine=0x%04X, ts=0x%08X, entry=0x%08X, size=0x%08X).",
                g_host_pe.machine, g_host_pe.timeDateStamp, g_host_pe.entryRva,
                g_host_pe.imageBase, g_host_pe.sizeOfImage,
                (unsigned)IMAGE_FILE_MACHINE_I386,
                fa_hook::FA_EX2_TIMESTAMP, fa_hook::FA_EX2_ENTRY_RVA, fa_hook::FA_EX2_SIZE_OF_IMAGE);
        return;
    }

    fa_reimpl::ConfigureSpeedHud(g_cfg.show_speed_hud != 0, g_cfg.log_verbose != 0, &LogLine);

    if (need_vfs) {
        static const uint8_t kSigInitFromRegistry[16] = {
            0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x68, 0x53, 0x8B,
            0xD9, 0x56, 0x33, 0xF6, 0xB9, 0x11, 0x00, 0x00
        };
        static const uint8_t kSigMountPattern[16] = {
            0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x18, 0x05, 0x00,
            0x00, 0x53, 0x8B, 0x5D, 0x0C, 0x56, 0x57, 0x68
        };

        bool ok1 = g_hook_vfs_init.Install(
            fa_engine::FN_VFS_InitFromRegistry,
            kSigInitFromRegistry, sizeof(kSigInitFromRegistry), 6,
            reinterpret_cast<void*>(&Hook_VFS_InitFromRegistry));

        bool ok2 = g_hook_vfs_mount.Install(
            fa_engine::FN_VFS_MountPattern,
            kSigMountPattern, sizeof(kSigMountPattern), 9,
            reinterpret_cast<void*>(&Hook_VFS_MountPattern));

        if (ok1 && ok2) {
            LogLine("UseLocalDataPath=1: VFS hooks installed (local root='%s').", g_exe_dir);
        } else {
            LogLine("UseLocalDataPath=1: FAILED to install VFS hooks (init=%d, mount=%d); reverting.",
                    ok1 ? 1 : 0, ok2 ? 1 : 0);
            g_hook_vfs_mount.Uninstall();
            g_hook_vfs_init.Uninstall();
        }
    }

    if (need_cam) {
        fa_reimpl::CameraReimplConfig camCfg;
        camCfg.fix_aspect_ratio    = (g_cfg.fix_aspect_ratio != 0);
        camCfg.fov_scale           = g_cfg.fov_scale;
        camCfg.max_zoom_scale      = g_cfg.max_zoom_scale;
        camCfg.scale_fog_with_zoom = (g_cfg.scale_fog_with_zoom != 0);
        camCfg.unlock_camera_pitch = (g_cfg.unlock_camera_pitch != 0);
        camCfg.log_verbose         = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallCameraReimplHooks(camCfg, &LogLine);
    }

    if (need_timer) {
        fa_reimpl::TimerReimplConfig timerCfg;
        timerCfg.target_fps      = g_cfg.target_fps;
        timerCfg.log_frame_stats = (g_cfg.log_frame_stats != 0);
        fa_reimpl::InstallTimerReimplHooks(timerCfg, &LogLine);
    }

    if (need_input) {
        fa_reimpl::InputReimplConfig inputCfg;
        inputCfg.enable_wasd_camera         = (g_cfg.enable_wasd_camera != 0);
        inputCfg.suppress_wasd_unit_hotkeys = (g_cfg.suppress_wasd_unit_hotkeys != 0);
        inputCfg.camera_scroll_speed        = g_cfg.camera_scroll_speed;
        inputCfg.esc_opens_menu             = (g_cfg.esc_opens_menu != 0);
        inputCfg.enable_speed_hotkeys       = (g_cfg.enable_speed_hotkeys != 0);
        inputCfg.show_speed_hud             = (g_cfg.show_speed_hud != 0);
        inputCfg.log_verbose                = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallInputReimplHooks(inputCfg, &LogLine);
    }

    if (need_renderer) {
        fa_reimpl::RendererConfig rendererCfg;
        rendererCfg.disableAdaptiveDrawDist = (g_cfg.disable_adaptive_draw_dist != 0);
        rendererCfg.showSpeedHud            = (g_cfg.show_speed_hud != 0);
        rendererCfg.forceMaxMeshLod         = (g_cfg.force_max_mesh_lod != 0);
        rendererCfg.scaleMeshDrawDist       = (g_cfg.scale_mesh_draw_dist != 0);
        rendererCfg.scaleFogWithZoom        = (g_cfg.scale_fog_with_zoom != 0);
        rendererCfg.maxZoomScale            = g_cfg.max_zoom_scale;
        rendererCfg.logVerbose              = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallRendererReimplHooks(rendererCfg, &LogLine);
    }

    if (need_sim) {
        fa_reimpl::SimConfig simCfg;
        simCfg.simSpeedScale       = g_cfg.sim_speed_scale;
        simCfg.enableSpeedHotkeys  = (g_cfg.enable_speed_hotkeys != 0);
        simCfg.showSpeedHud        = (g_cfg.show_speed_hud != 0);
        simCfg.reimplSimSubsystems = (g_cfg.reimpl_sim_subsystems != 0);
        simCfg.logVerbose          = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallSimReimplHooks(simCfg, &LogLine);
    }

    if (g_cfg.reimpl_sim_subsystems != 0) {
        fa_reimpl::WorldReimplConfig worldCfg;
        worldCfg.reimplSimSubsystems = true;
        worldCfg.logVerbose          = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallWorldReimplHooks(worldCfg, &LogLine);
    }

    if (need_entity) {
        fa_reimpl::EntityReimplConfig entityCfg;
        entityCfg.reimplEntitySubsystems = true;
        entityCfg.logVerbose             = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallEntityReimplHooks(entityCfg, &LogLine);
    }

    if (need_combat) {
        fa_reimpl::CombatReimplConfig combatCfg;
        combatCfg.reimplCombatSubsystems = true;
        combatCfg.logVerbose             = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallCombatReimplHooks(combatCfg, &LogLine);
    }

    if (need_hdtex) {
        fa_reimpl::HdTexConfig hdCfg{};
        hdCfg.enableHdTextures = true;
        hdCfg.logVerbose       = (g_cfg.log_verbose != 0);
        if (g_dll_dir[0] != '\0') {
            snprintf(hdCfg.hdTexturesDir, sizeof(hdCfg.hdTexturesDir), "%shd_textures", g_dll_dir);
        } else {
            snprintf(hdCfg.hdTexturesDir, sizeof(hdCfg.hdTexturesDir), "hd_textures");
        }
        fa_reimpl::InstallHdTexReimplHooks(hdCfg, &LogLine);
    }

    if (need_ui) {
        fa_reimpl::UiConfig uiCfg;
        uiCfg.fontShadow       = (g_cfg.font_shadow != 0);
        uiCfg.fontShadowOffset = g_cfg.font_shadow_offset;
        uiCfg.fontQuality      = (g_cfg.font_quality != 0);
        uiCfg.fontScale        = g_cfg.font_scale;
        uiCfg.logVerbose       = (g_cfg.log_verbose != 0);
        fa_reimpl::InstallUiReimplHooks(uiCfg, &LogLine);
    }
}

// -----------------------------------------------------------------------------
// Ladowanie prawdziwego SysWOW64\d3d8.dll
// -----------------------------------------------------------------------------
bool EnsureRealD3D8() {
    EnterCriticalSection(&g_lock);
    if (!g_real_d3d8) {
        char sys_dir[MAX_PATH] = {};
        UINT n = GetSystemDirectoryA(sys_dir, MAX_PATH);
        char dll_path[MAX_PATH] = {};
        if (n > 0 && n < MAX_PATH - 16) {
            snprintf(dll_path, sizeof(dll_path), "%s\\d3d8.dll", sys_dir);
        } else {
            snprintf(dll_path, sizeof(dll_path), "C:\\Windows\\SysWOW64\\d3d8.dll");
        }
        g_real_d3d8 = LoadLibraryA(dll_path);
        if (g_real_d3d8) {
            for (int i = 0; i < EXP_COUNT; ++i) {
                g_exports[i] = GetProcAddress(g_real_d3d8, kExportNames[i]);
            }
        }
        LeaveCriticalSection(&g_lock);
        LogVerbose("Loaded real d3d8.dll from '%s' -> %p (Direct3DCreate8=%p)",
                   dll_path, (void*)g_real_d3d8, (void*)g_exports[EXP_CREATE8]);
        return g_real_d3d8 != nullptr;
    }
    LeaveCriticalSection(&g_lock);
    return true;
}

void FormatBehaviorFlags(DWORD f, char* buf, size_t cap) {
    snprintf(buf, cap, "%s%s%s%s%s%s",
             (f & D3DCREATE_FPU_PRESERVE) ? "FPU_PRESERVE|" : "",
             (f & D3DCREATE_MULTITHREADED) ? "MULTITHREADED|" : "",
             (f & D3DCREATE_PUREDEVICE) ? "PUREDEVICE|" : "",
             (f & D3DCREATE_SOFTWARE_VERTEXPROCESSING) ? "SW_VP|" : "",
             (f & D3DCREATE_HARDWARE_VERTEXPROCESSING) ? "HW_VP|" : "",
             (f & D3DCREATE_MIXED_VERTEXPROCESSING) ? "MIXED_VP|" : "");
    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] == '|') {
        buf[len - 1] = '\0';
    } else if (len == 0) {
        snprintf(buf, cap, "NONE");
    }
}

void ApplyWindowedOverride(IDirect3D8* realD3D, UINT adapter, HWND hFocusWindow, D3DPRESENT_PARAMETERS* pp) {
    if (!pp || (g_cfg.force_windowed == 0 && g_cfg.force_borderless == 0)) {
        return;
    }

    D3DDISPLAYMODE mode = {};
    if (SUCCEEDED(realD3D->GetAdapterDisplayMode(adapter, &mode)) && mode.Format != 0) {
        if (!pp->Windowed || pp->BackBufferFormat != mode.Format) {
            LogVerbose("DisplayOverride: desktop mode %ux%u@%uHz fmt=%u (%s)",
                       mode.Width, mode.Height, mode.RefreshRate, mode.Format, D3DFmtName(mode.Format));
            pp->BackBufferFormat = mode.Format;
        }
    }

    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    pp->FullScreen_PresentationInterval = 0;

    HWND wnd = pp->hDeviceWindow ? pp->hDeviceWindow : hFocusWindow;
    if (wnd && IsWindow(wnd)) {
        int w = static_cast<int>(pp->BackBufferWidth > 0 ? pp->BackBufferWidth : (mode.Width > 0 ? mode.Width : 800));
        int h = static_cast<int>(pp->BackBufferHeight > 0 ? pp->BackBufferHeight : (mode.Height > 0 ? mode.Height : 600));

        LONG exStyle = GetWindowLongA(wnd, GWL_EXSTYLE);
        exStyle &= ~WS_EX_TOPMOST;
        SetWindowLongA(wnd, GWL_EXSTYLE, exStyle);

        if (g_cfg.force_borderless != 0) {
            DWORD style = WS_POPUP | WS_VISIBLE;
            SetWindowLongA(wnd, GWL_STYLE, static_cast<LONG>(style));
            SetWindowPos(wnd, HWND_NOTOPMOST, 0, 0, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            LogLine("DisplayOverride: ForceBorderlessWindow applied (%dx%d, hwnd=%p)", w, h, (void*)wnd);
        } else {
            DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
            SetWindowLongA(wnd, GWL_STYLE, static_cast<LONG>(style));
            RECT rc = {0, 0, w, h};
            AdjustWindowRectEx(&rc, style, FALSE, static_cast<DWORD>(exStyle));
            SetWindowPos(wnd, HWND_NOTOPMOST, 40, 40, rc.right - rc.left, rc.bottom - rc.top,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    LogLine("DisplayOverride: ForceWindowed applied (client %dx%d, outer %ldx%ld, hwnd=%p)",
                    w, h, rc.right - rc.left, rc.bottom - rc.top, (void*)wnd);
        }
    }
}

// -----------------------------------------------------------------------------
// Hooki vtable IDirect3DDevice8 (Release/Reset/Present/SetTextureStageState)
// -----------------------------------------------------------------------------
typedef ULONG   (__stdcall* PFN_DevAddRef)(void* self);
typedef ULONG   (__stdcall* PFN_DevRelease)(void* self);
typedef HRESULT (__stdcall* PFN_DevReset)(void* self, D3DPRESENT_PARAMETERS* pPresentationParameters);
typedef HRESULT (__stdcall* PFN_DevPresent)(
    void* self, const RECT* pSourceRect, const RECT* pDestRect, HWND hDestWindowOverride, const void* pDirtyRegion);
typedef HRESULT (__stdcall* PFN_DevSetTextureStageState)(void* self, DWORD Stage, DWORD Type, DWORD Value);

void**                      g_dev_vtable       = nullptr;
PFN_DevAddRef               g_orig_dev_addref  = nullptr;
PFN_DevRelease              g_orig_dev_release = nullptr;
PFN_DevReset                g_orig_dev_reset   = nullptr;
PFN_DevPresent              g_orig_dev_present = nullptr;
PFN_DevSetTextureStageState g_orig_dev_set_tss = nullptr;
void*                       g_hooked_device    = nullptr;
int32_t                     g_bb_width         = 0;
int32_t                     g_bb_height        = 0;
uint32_t                    g_eff_aniso        = 0u;
IDirect3D8*                 g_caps_d3d8        = nullptr;
UINT                        g_caps_adapter     = 0u;
D3DDEVTYPE                  g_caps_devtype     = 1u;

void RefreshDxtCaps(
    IDirect3D8* realD3D,
    UINT adapter,
    D3DDEVTYPE devType,
    const D3DPRESENT_PARAMETERS* pp)
{
    if (realD3D == nullptr) {
        return;
    }
    D3DFORMAT adapterFmt = (pp != nullptr && pp->BackBufferFormat != 0u)
        ? pp->BackBufferFormat : 0u;
    if (adapterFmt == 0u) {
        D3DDISPLAYMODE dmode{};
        if (SUCCEEDED(realD3D->GetAdapterDisplayMode(adapter, &dmode)) && dmode.Format != 0u) {
            adapterFmt = dmode.Format;
        } else {
            adapterFmt = 22u; // D3DFMT_X8R8G8B8
        }
    }
    const bool supDxt1 = SUCCEEDED(realD3D->CheckDeviceFormat(adapter, devType, adapterFmt, 0u, D3DRTYPE_TEXTURE, D3DFMT_DXT1));
    const bool supDxt3 = SUCCEEDED(realD3D->CheckDeviceFormat(adapter, devType, adapterFmt, 0u, D3DRTYPE_TEXTURE, D3DFMT_DXT3));
    const bool supDxt5 = SUCCEEDED(realD3D->CheckDeviceFormat(adapter, devType, adapterFmt, 0u, D3DRTYPE_TEXTURE, D3DFMT_DXT5));
    fa_reimpl::SetHdTexD3D8Caps(supDxt1, supDxt3, supDxt5);
    LogVerbose("  D3D8 DXT Caps (adapterFmt=%u %s): DXT1=%d DXT3=%d DXT5=%d",
               static_cast<unsigned>(adapterFmt), D3DFmtName(adapterFmt),
               supDxt1 ? 1 : 0, supDxt3 ? 1 : 0, supDxt5 ? 1 : 0);
}

void ApplyAnisoMaxForStages(void* dev, uint32_t effAniso) {
    if (dev == nullptr || g_orig_dev_set_tss == nullptr || effAniso <= 1u) {
        return;
    }
    for (DWORD stage = 0u; stage < 4u; ++stage) {
        g_orig_dev_set_tss(dev, stage, D3DTSS_MAXANISOTROPY, effAniso);
    }
}

HRESULT __stdcall Hook_Dev_SetTextureStageState(void* self, DWORD Stage, DWORD Type, DWORD Value) {
    DWORD effVal = Value;
    if (self == g_hooked_device && g_eff_aniso > 1u && g_orig_dev_set_tss != nullptr) {
        effVal = fa_reimpl::ComputeEffectiveTextureFilter(Stage, Type, Value, g_eff_aniso);
        if (effVal != Value) {
            g_orig_dev_set_tss(self, Stage, D3DTSS_MAXANISOTROPY, g_eff_aniso);
        }
    }
    return g_orig_dev_set_tss ? g_orig_dev_set_tss(self, Stage, Type, effVal) : E_FAIL;
}

bool PatchVtableSlot(void** vtbl, size_t idx, void* newFn, void** outOrig) {
    if (!vtbl || !newFn) {
        return false;
    }
    DWORD oldProt = 0;
    if (!VirtualProtect(&vtbl[idx], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        return false;
    }
    if (outOrig != nullptr && *outOrig == nullptr) {
        *outOrig = vtbl[idx];
    }
    vtbl[idx] = newFn;
    DWORD dummy = 0;
    VirtualProtect(&vtbl[idx], sizeof(void*), oldProt, &dummy);
    return true;
}

ULONG __stdcall Hook_Dev_Release(void* self) {
    if (self == g_hooked_device && g_orig_dev_addref != nullptr && g_orig_dev_release != nullptr) {
        g_orig_dev_addref(self);
        const ULONG curRef = g_orig_dev_release(self);
        if (curRef <= 1u) {
            fa_reimpl::ReleaseSpeedHudD3D8Resources(self);
            g_hooked_device = nullptr;
        }
    }
    return g_orig_dev_release ? g_orig_dev_release(self) : 0u;
}

HRESULT __stdcall Hook_Dev_Reset(void* self, D3DPRESENT_PARAMETERS* pp) {
    if (self == g_hooked_device) {
        fa_reimpl::ReleaseSpeedHudD3D8Resources(self);
    }
    const HRESULT hr = g_orig_dev_reset ? g_orig_dev_reset(self, pp) : E_FAIL;
    if (SUCCEEDED(hr) && self == g_hooked_device) {
        if (pp != nullptr) {
            if (pp->BackBufferWidth > 0u) {
                g_bb_width = static_cast<int32_t>(pp->BackBufferWidth);
            }
            if (pp->BackBufferHeight > 0u) {
                g_bb_height = static_cast<int32_t>(pp->BackBufferHeight);
            }
        }
        fa_reimpl::SetSpeedHudRenderTargetSize(g_bb_width, g_bb_height);
        ApplyAnisoMaxForStages(self, g_eff_aniso);
        RefreshDxtCaps(g_caps_d3d8, g_caps_adapter, g_caps_devtype, pp);
    }
    return hr;
}

HRESULT __stdcall Hook_Dev_Present(
    void* self,
    const RECT* pSourceRect,
    const RECT* pDestRect,
    HWND hDestWindowOverride,
    const void* pDirtyRegion)
{
    if (self == g_hooked_device && g_cfg.show_speed_hud != 0) {
        fa_reimpl::OnSpeedHudPresent(self);
    }
    return g_orig_dev_present
        ? g_orig_dev_present(self, pSourceRect, pDestRect, hDestWindowOverride, pDirtyRegion)
        : E_FAIL;
}

void InstallDeviceVtableHooks(IDirect3DDevice8* dev, int32_t width, int32_t height, uint32_t effAniso) {
    if (!dev) {
        return;
    }
    EnterCriticalSection(&g_lock);
    g_hooked_device = dev;
    g_bb_width      = width;
    g_bb_height     = height;
    g_eff_aniso     = effAniso;
    fa_reimpl::SetSpeedHudD3D8Device(dev);
    fa_reimpl::SetSpeedHudRenderTargetSize(width, height);
    void** vtbl = *reinterpret_cast<void***>(dev);
    bool installedNow = false;
    if (vtbl != nullptr && g_dev_vtable == nullptr) {
        g_orig_dev_addref = reinterpret_cast<PFN_DevAddRef>(vtbl[1]);
        const bool okRel  = PatchVtableSlot(vtbl, 2,  reinterpret_cast<void*>(&Hook_Dev_Release),
                                            reinterpret_cast<void**>(&g_orig_dev_release));
        const bool okRst  = PatchVtableSlot(vtbl, 14, reinterpret_cast<void*>(&Hook_Dev_Reset),
                                            reinterpret_cast<void**>(&g_orig_dev_reset));
        const bool okPres = PatchVtableSlot(vtbl, 15, reinterpret_cast<void*>(&Hook_Dev_Present),
                                            reinterpret_cast<void**>(&g_orig_dev_present));
        const bool okTss  = PatchVtableSlot(vtbl, 63, reinterpret_cast<void*>(&Hook_Dev_SetTextureStageState),
                                            reinterpret_cast<void**>(&g_orig_dev_set_tss));
        if (okRel && okRst && okPres && okTss) {
            g_dev_vtable = vtbl;
            installedNow = true;
        } else {
            if (g_orig_dev_release) PatchVtableSlot(vtbl, 2,  reinterpret_cast<void*>(g_orig_dev_release), nullptr);
            if (g_orig_dev_reset)   PatchVtableSlot(vtbl, 14, reinterpret_cast<void*>(g_orig_dev_reset), nullptr);
            if (g_orig_dev_present) PatchVtableSlot(vtbl, 15, reinterpret_cast<void*>(g_orig_dev_present), nullptr);
            if (g_orig_dev_set_tss) PatchVtableSlot(vtbl, 63, reinterpret_cast<void*>(g_orig_dev_set_tss), nullptr);
            g_orig_dev_addref  = nullptr;
            g_orig_dev_release = nullptr;
            g_orig_dev_reset   = nullptr;
            g_orig_dev_present = nullptr;
            g_orig_dev_set_tss = nullptr;
        }
    }
    if (installedNow && effAniso > 1u) {
        ApplyAnisoMaxForStages(dev, effAniso);
    }
    LeaveCriticalSection(&g_lock);
    if (installedNow) {
        LogLine("  DeviceVtableHooks: installed (Release/Reset/Present/SetTSS[63], bb=%dx%d, aniso=%lux)",
                static_cast<int>(width), static_cast<int>(height), static_cast<unsigned long>(effAniso));
    }
}

void UninstallDeviceVtableHooks() {
    EnterCriticalSection(&g_lock);
    if (g_dev_vtable != nullptr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(g_dev_vtable, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.State == MEM_COMMIT) {
            if (g_orig_dev_release) PatchVtableSlot(g_dev_vtable, 2,  reinterpret_cast<void*>(g_orig_dev_release), nullptr);
            if (g_orig_dev_reset)   PatchVtableSlot(g_dev_vtable, 14, reinterpret_cast<void*>(g_orig_dev_reset), nullptr);
            if (g_orig_dev_present) PatchVtableSlot(g_dev_vtable, 15, reinterpret_cast<void*>(g_orig_dev_present), nullptr);
            if (g_orig_dev_set_tss) PatchVtableSlot(g_dev_vtable, 63, reinterpret_cast<void*>(g_orig_dev_set_tss), nullptr);
        }
        g_dev_vtable       = nullptr;
        g_orig_dev_addref  = nullptr;
        g_orig_dev_release = nullptr;
        g_orig_dev_reset   = nullptr;
        g_orig_dev_present = nullptr;
        g_orig_dev_set_tss = nullptr;
    }
    g_hooked_device = nullptr;
    g_eff_aniso     = 0u;
    g_caps_d3d8     = nullptr;
    LeaveCriticalSection(&g_lock);
}

// -----------------------------------------------------------------------------
// Proxy IDirect3D8 z poprawnym COM refcountingiem
// -----------------------------------------------------------------------------
class ProxyIDirect3D8 final : public IDirect3D8 {
public:
    explicit ProxyIDirect3D8(IDirect3D8* real) : real_(real), ref_(1), m_deviceCreated(false) {}

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) {
            return E_POINTER;
        }
        if (IsEqualGUID(riid, kIID_IUnknown) || IsEqualGUID(riid, kIID_IDirect3D8)) {
            *ppvObj = static_cast<IDirect3D8*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, ppvObj);
    }

    ULONG __stdcall AddRef() override {
        real_->AddRef();
        LONG proxy_ref = InterlockedIncrement(&ref_);
        LogVerbose("IDirect3D8::AddRef() -> proxy_ref=%ld", proxy_ref);
        return static_cast<ULONG>(proxy_ref);
    }

    ULONG __stdcall Release() override {
        ULONG real_ref = real_->Release();
        LONG proxy_ref = InterlockedDecrement(&ref_);
        if (proxy_ref <= 0) {
            if (g_caps_d3d8 == real_) {
                g_caps_d3d8 = nullptr;
            }
            if (fa_reimpl::ShouldLogHdTexSummaryOnD3DRelease(m_deviceCreated)) {
                fa_reimpl::LogHdTexSessionSummary();
            }
            LogLine("IDirect3D8::Release() -> proxy_ref=%ld, real_ref=%lu, devCreated=%d, deleting proxy",
                    proxy_ref, (unsigned long)real_ref, m_deviceCreated ? 1 : 0);
            delete this;
            return 0;
        }
        LogVerbose("IDirect3D8::Release() -> proxy_ref=%ld, real_ref=%lu",
                   proxy_ref, (unsigned long)real_ref);
        return static_cast<ULONG>(proxy_ref);
    }

    HRESULT __stdcall RegisterSoftwareDevice(void* pInitializeFunction) override {
        return real_->RegisterSoftwareDevice(pInitializeFunction);
    }

    UINT __stdcall GetAdapterCount() override {
        return real_->GetAdapterCount();
    }

    HRESULT __stdcall GetAdapterIdentifier(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier) override {
        return real_->GetAdapterIdentifier(Adapter, Flags, pIdentifier);
    }

    UINT __stdcall GetAdapterModeCount(UINT Adapter) override {
        return real_->GetAdapterModeCount(Adapter);
    }

    HRESULT __stdcall EnumAdapterModes(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode) override {
        return real_->EnumAdapterModes(Adapter, Mode, pMode);
    }

    HRESULT __stdcall GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode) override {
        return real_->GetAdapterDisplayMode(Adapter, pMode);
    }

    HRESULT __stdcall CheckDeviceType(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat,
                                      D3DFORMAT BackBufferFormat, BOOL Windowed) override {
        if ((g_cfg.force_windowed != 0 || g_cfg.force_borderless != 0) && !Windowed) {
            D3DDISPLAYMODE mode = {};
            if (SUCCEEDED(real_->GetAdapterDisplayMode(Adapter, &mode)) && mode.Format != 0) {
                return real_->CheckDeviceType(Adapter, CheckType, mode.Format, mode.Format, TRUE);
            }
        }
        return real_->CheckDeviceType(Adapter, CheckType, DisplayFormat, BackBufferFormat, Windowed);
    }

    HRESULT __stdcall CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat,
                                        DWORD Usage, DWORD RType, D3DFORMAT CheckFormat) override {
        return real_->CheckDeviceFormat(Adapter, DeviceType, AdapterFormat, Usage, RType, CheckFormat);
    }

    HRESULT __stdcall CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat,
                                                 BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType) override {
        return real_->CheckDeviceMultiSampleType(Adapter, DeviceType, SurfaceFormat, Windowed, MultiSampleType);
    }

    HRESULT __stdcall CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat,
                                             D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) override {
        return real_->CheckDepthStencilMatch(Adapter, DeviceType, AdapterFormat, RenderTargetFormat, DepthStencilFormat);
    }

    HRESULT __stdcall GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps) override {
        return real_->GetDeviceCaps(Adapter, DeviceType, pCaps);
    }

    HMONITOR __stdcall GetAdapterMonitor(UINT Adapter) override {
        return real_->GetAdapterMonitor(Adapter);
    }

    HRESULT __stdcall CreateDevice(
        UINT Adapter,
        D3DDEVTYPE DeviceType,
        HWND hFocusWindow,
        DWORD BehaviorFlags,
        D3DPRESENT_PARAMETERS* pPresentationParameters,
        IDirect3DDevice8** ppReturnedDeviceInterface) override
    {
        char flags_str[128] = {};
        FormatBehaviorFlags(BehaviorFlags, flags_str, sizeof(flags_str));

        if (pPresentationParameters) {
            LogLine(
                "CreateDevice(Adapter=%u, DeviceType=%u, hFocusWindow=%p, BehaviorFlags=0x%08lX [%s])",
                Adapter, DeviceType, (void*)hFocusWindow, (unsigned long)BehaviorFlags, flags_str);
            LogVerbose(
                "  Original PresentParams: %ux%u, Format=%u (%s), BackBuffers=%u, MultiSample=%u, SwapEffect=%u, "
                "hDevWnd=%p, Windowed=%d, AutoDepth=%d, DepthFmt=%u (%s), Flags=0x%08lX, Refresh=%u Hz, Interval=0x%X",
                pPresentationParameters->BackBufferWidth,
                pPresentationParameters->BackBufferHeight,
                pPresentationParameters->BackBufferFormat,
                D3DFmtName(pPresentationParameters->BackBufferFormat),
                pPresentationParameters->BackBufferCount,
                pPresentationParameters->MultiSampleType,
                pPresentationParameters->SwapEffect,
                (void*)pPresentationParameters->hDeviceWindow,
                pPresentationParameters->Windowed,
                pPresentationParameters->EnableAutoDepthStencil,
                pPresentationParameters->AutoDepthStencilFormat,
                D3DFmtName(pPresentationParameters->AutoDepthStencilFormat),
                (unsigned long)pPresentationParameters->Flags,
                pPresentationParameters->FullScreen_RefreshRateInHz,
                pPresentationParameters->FullScreen_PresentationInterval);

            if (g_cfg.force_windowed != 0 || g_cfg.force_borderless != 0) {
                ApplyWindowedOverride(real_, Adapter, hFocusWindow, pPresentationParameters);
                LogVerbose(
                    "  Modified PresentParams: %ux%u, Format=%u (%s), Windowed=%d, Refresh=%u Hz, Interval=0x%X",
                    pPresentationParameters->BackBufferWidth,
                    pPresentationParameters->BackBufferHeight,
                    pPresentationParameters->BackBufferFormat,
                    D3DFmtName(pPresentationParameters->BackBufferFormat),
                    pPresentationParameters->Windowed,
                    pPresentationParameters->FullScreen_RefreshRateInHz,
                    pPresentationParameters->FullScreen_PresentationInterval);
            }
        } else {
            LogLine("CreateDevice(Adapter=%u, DeviceType=%u, pPresentationParameters=NULL)", Adapter, DeviceType);
        }

        if (g_cfg.show_speed_hud != 0 && g_is_fa_ex2 && (BehaviorFlags & D3DCREATE_PUREDEVICE) != 0u) {
            BehaviorFlags &= ~D3DCREATE_PUREDEVICE;
            LogLine("  SpeedHud=1: stripped D3DCREATE_PUREDEVICE (0x10) so CaptureStateBlock works cleanly");
        }

        uint32_t effAniso = 0u;
        if (g_is_fa_ex2) {
            D3DCAPS8 caps{};
            if (SUCCEEDED(real_->GetDeviceCaps(Adapter, DeviceType, &caps))) {
                const bool supportsAniso = (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) != 0u;
                effAniso = fa_reimpl::ComputeEffectiveAnisoLevel(
                    g_cfg.anisotropic_filtering, caps.MaxAnisotropy, supportsAniso);
                LogLine("  AnisotropicFiltering: requested=%d, capsMax=%lu, minfAniso=%d -> active=%lux",
                        g_cfg.anisotropic_filtering,
                        static_cast<unsigned long>(caps.MaxAnisotropy),
                        supportsAniso ? 1 : 0,
                        static_cast<unsigned long>(effAniso));
            }
            RefreshDxtCaps(real_, Adapter, DeviceType, pPresentationParameters);
            g_caps_d3d8    = real_;
            g_caps_adapter = Adapter;
            g_caps_devtype = DeviceType;
        }

        HRESULT hr = real_->CreateDevice(
            Adapter, DeviceType, hFocusWindow, BehaviorFlags,
            pPresentationParameters, ppReturnedDeviceInterface);

        LogLine("  -> CreateDevice HRESULT=0x%08lX, ppDevice=%p",
                (unsigned long)hr,
                ppReturnedDeviceInterface ? (void*)*ppReturnedDeviceInterface : nullptr);

        if (SUCCEEDED(hr) && ppReturnedDeviceInterface != nullptr && *ppReturnedDeviceInterface != nullptr) {
            m_deviceCreated = true;
            if (g_is_fa_ex2 &&
                (g_cfg.show_speed_hud != 0 || effAniso > 1u || g_cfg.enable_hd_textures != 0)) {
                const int32_t bbW = (pPresentationParameters && pPresentationParameters->BackBufferWidth > 0u)
                    ? static_cast<int32_t>(pPresentationParameters->BackBufferWidth) : 0;
                const int32_t bbH = (pPresentationParameters && pPresentationParameters->BackBufferHeight > 0u)
                    ? static_cast<int32_t>(pPresentationParameters->BackBufferHeight) : 0;
                InstallDeviceVtableHooks(*ppReturnedDeviceInterface, bbW, bbH, effAniso);
            }
        }
        return hr;
    }

private:
    IDirect3D8* real_;
    volatile LONG ref_;
    bool m_deviceCreated = false;
};

} // namespace

extern "C" FARPROC __cdecl ResolveExportByIndex(int idx)
#if defined(__clang__) || defined(__GNUC__)
__asm__("_ResolveExportByIndex")
#endif
;

extern "C" FARPROC __cdecl ResolveExportByIndex(int idx) {
    if (!EnsureRealD3D8() || idx < 0 || idx >= EXP_COUNT) {
        return nullptr;
    }
    return g_exports[idx];
}

extern "C" IDirect3D8* __stdcall Proxy_Direct3DCreate8(UINT SDKVersion) {
    if (!EnsureRealD3D8() || !g_exports[EXP_CREATE8]) {
        LogLine("Direct3DCreate8(SDKVersion=%u) FAILED: real Direct3DCreate8 not loaded", SDKVersion);
        return nullptr;
    }
    auto real_fn = reinterpret_cast<PFN_Direct3DCreate8>(g_exports[EXP_CREATE8]);
    IDirect3D8* real_d3d = real_fn(SDKVersion);
    LogVerbose("Direct3DCreate8(SDKVersion=%u [0x%X]) -> real IDirect3D8=%p", SDKVersion, SDKVersion, (void*)real_d3d);
    if (!real_d3d) {
        return nullptr;
    }
    return new ProxyIDirect3D8(real_d3d);
}

#if defined(_MSC_VER) && !defined(__clang__)
#define DEFINE_THUNK(name, idx) \
    extern "C" __declspec(naked) void name(void) { \
        __asm { push idx } \
        __asm { call ResolveExportByIndex } \
        __asm { add esp, 4 } \
        __asm { test eax, eax } \
        __asm { jz fail } \
        __asm { jmp eax } \
        __asm { fail: ret } \
    }
#else
#define DEFINE_THUNK(name, idx) \
    extern "C" __attribute__((naked)) void name(void) { \
        __asm__ volatile( \
            "pushl %0\n\t" \
            "call _ResolveExportByIndex\n\t" \
            "addl $4, %%esp\n\t" \
            "testl %%eax, %%eax\n\t" \
            "jz 1f\n\t" \
            "jmpl *%%eax\n\t" \
            "1:\n\t" \
            "ret\n\t" \
            : \
            : "i"(idx) \
        ); \
    }
#endif

DEFINE_THUNK(Proxy_Direct3D8EnableMaximizedWindowedModeShim, EXP_MAX_WIN_SHIM)
DEFINE_THUNK(Proxy_ValidatePixelShader, EXP_VAL_PS)
DEFINE_THUNK(Proxy_ValidateVertexShader, EXP_VAL_VS)
DEFINE_THUNK(Proxy_DebugSetMute, EXP_DEBUG_MUTE)

extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpReserved) {
    (void)lpReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_self_module = hinstDLL;
        InitializeCriticalSection(&g_lock);
        g_vfs_mount_depth_tls = TlsAlloc();
        DisableThreadLibraryCalls(hinstDLL);
        InitPathsAndConfig(hinstDLL);
        if (g_is_fa_ex2) {
            g_prev_exception_filter = SetUnhandledExceptionFilter(&ProxyUnhandledExceptionFilter);
            g_exception_filter_installed = true;
        }
        LogLine("proxy_d3d8 attached: host='%s' (Machine=0x%04X, TimeDateStamp=0x%08X, EntryRVA=0x%08X, ImageBase=0x%08X, SizeOfImage=0x%08X, isFAEx2=%d)",
                g_host_exe, g_host_pe.machine, g_host_pe.timeDateStamp, g_host_pe.entryRva,
                g_host_pe.imageBase, g_host_pe.sizeOfImage, g_is_fa_ex2 ? 1 : 0);
        if (g_ini_auto_created) {
            LogLine("  Auto-created default config file: '%s'", g_ini_path);
        }
        LogVerbose("  config ini='%s' (UseLocalDataPath=%d, ForceWindowed=%d, ForceBorderlessWindow=%d, FixAspectRatio=%d, FovScale=%.3f, MaxZoomScale=%.3f, ScaleFogWithZoom=%d, UnlockCameraPitch=%d, AnisotropicFiltering=%d, EnableHdTextures=%d, ForceMaxMeshLod=%d, ScaleMeshDrawDist=%d, FontShadow=%d, FontShadowOffset=%d, FontQuality=%d, FontScale=%.2f, EnableWasdCamera=%d, SuppressWasdUnitHotkeys=%d, CameraScrollSpeed=%.2f, EscOpensMenu=%d, TargetFPS=%d, LogFrameStats=%d, DisableAdaptiveDrawDist=%d, SimSpeedScale=%.2f, EnableSpeedHotkeys=%d, ShowSpeedHud=%d, ReimplSimSubsystems=%d, ReimplEntitySubsystems=%d, ReimplCombatSubsystems=%d)",
                   g_ini_path, g_cfg.use_local_data_path, g_cfg.force_windowed,
                   g_cfg.force_borderless, g_cfg.fix_aspect_ratio, g_cfg.fov_scale,
                   g_cfg.max_zoom_scale, g_cfg.scale_fog_with_zoom, g_cfg.unlock_camera_pitch,
                   g_cfg.anisotropic_filtering, g_cfg.enable_hd_textures,
                   g_cfg.force_max_mesh_lod, g_cfg.scale_mesh_draw_dist,
                   g_cfg.font_shadow, g_cfg.font_shadow_offset, g_cfg.font_quality, g_cfg.font_scale,
                   g_cfg.enable_wasd_camera, g_cfg.suppress_wasd_unit_hotkeys,
                   g_cfg.camera_scroll_speed, g_cfg.esc_opens_menu,
                   g_cfg.target_fps, g_cfg.log_frame_stats, g_cfg.disable_adaptive_draw_dist,
                   g_cfg.sim_speed_scale, g_cfg.enable_speed_hotkeys, g_cfg.show_speed_hud,
                   g_cfg.reimpl_sim_subsystems, g_cfg.reimpl_entity_subsystems, g_cfg.reimpl_combat_subsystems);
        InstallEngineHooksIfEnabled();
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        if (g_exception_filter_installed) {
            SetUnhandledExceptionFilter(g_prev_exception_filter);
            g_prev_exception_filter = nullptr;
            g_exception_filter_installed = false;
        }
        UninstallDeviceVtableHooks();
        fa_reimpl::ReleaseSpeedHudD3D8Resources(nullptr);
        fa_reimpl::UninstallUiReimplHooks();
        fa_reimpl::UninstallHdTexReimplHooks();
        fa_reimpl::RemoveCombatReimplHooks();
        fa_reimpl::UninstallEntityReimplHooks();
        fa_reimpl::UninstallWorldReimplHooks();
        fa_reimpl::UninstallSimReimplHooks();
        fa_reimpl::UninstallRendererReimplHooks();
        fa_reimpl::UninstallInputReimplHooks();
        fa_reimpl::UninstallTimerReimplHooks();
        fa_reimpl::UninstallCameraReimplHooks();
        g_hook_vfs_mount.Uninstall();
        g_hook_vfs_init.Uninstall();
        if (g_vfs_mount_depth_tls != TLS_OUT_OF_INDEXES) {
            TlsFree(g_vfs_mount_depth_tls);
            g_vfs_mount_depth_tls = TLS_OUT_OF_INDEXES;
        }
        if (g_real_d3d8) {
            FreeLibrary(g_real_d3d8);
            g_real_d3d8 = nullptr;
        }
        EnterCriticalSection(&g_lock);
        if (g_log_file != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(g_log_file);
            CloseHandle(g_log_file);
            g_log_file = INVALID_HANDLE_VALUE;
        }
        LeaveCriticalSection(&g_lock);
        DeleteCriticalSection(&g_lock);
    }
    return TRUE;
}
