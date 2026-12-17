#include "hdtex_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <mutex>
#include <stdio.h>
#include <string.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fa_reimpl {
namespace {

constexpr uint32_t kD3DFmtA8R8G8B8 = 21u;
constexpr uint32_t kD3DFmtX8R8G8B8 = 22u;
constexpr uint32_t kD3DFmtDxt1     = 0x31545844u; // "DXT1"
constexpr uint32_t kD3DFmtDxt3     = 0x33545844u; // "DXT3"
constexpr uint32_t kD3DFmtDxt5     = 0x35545844u; // "DXT5"
constexpr uint32_t kD3DFmtDx10     = 0x30315844u; // "DX10"

constexpr uint32_t kD3DPoolManaged = 1u;
constexpr size_t   kDevSlotCreateTexture = 20u;
constexpr size_t   kTexSlotLockRect      = 16u;
constexpr size_t   kTexSlotUnlockRect    = 17u;
constexpr size_t   kComSlotRelease       = 2u;

constexpr uint32_t kD3DTssMinFilter     = 17u;
constexpr uint32_t kD3DTexfLinear       = 2u;
constexpr uint32_t kD3DTexfAnisotropic  = 3u;

constexpr uint32_t kDdsMagic            = 0x20534444u; // "DDS "
constexpr uint32_t kDdpfAlphaPixels     = 0x00000001u;
constexpr uint32_t kDdpfFourCC          = 0x00000004u;
constexpr uint32_t kDdpfRgb             = 0x00000040u;

struct D3DLockedRect8 {
    int32_t Pitch;
    void*   pBits;
};

typedef HRESULT (__stdcall* PFN_CreateTexture)(
    void* dev, UINT width, UINT height, UINT levels, DWORD usage,
    uint32_t format, uint32_t pool, void** outTex);

inline uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline bool IsPowerOfTwo(uint32_t v) {
    return (v != 0u) && ((v & (v - 1u)) == 0u);
}

inline char ToLowerAscii(char c) {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

inline std::string ToLowerString(const char* s) {
    std::string res;
    if (!s) {
        return res;
    }
    res.reserve(strlen(s));
    for (size_t i = 0; s[i] != '\0'; ++i) {
        char c = s[i];
        if (c == '/') {
            c = '\\';
        }
        res.push_back(ToLowerAscii(c));
    }
    return res;
}

inline std::string NormalizeRelLowerPath(const char* s) {
    std::string res = ToLowerString(s);
    size_t lead = 0u;
    while (lead < res.size() && res[lead] == '\\') {
        ++lead;
    }
    if (lead > 0u) {
        res.erase(0u, lead);
    }
    return res;
}

std::mutex                      g_stats_mutex;
HdTexSessionStats               g_stats{};
bool                            g_summary_logged = false;

std::mutex                      g_neg_mutex;
std::unordered_set<std::string> g_failed_dds;

#ifdef _WIN32

constexpr int64_t kMaxDdsFileBytes = 64LL * 1024LL * 1024LL;

HdTexConfig g_cfg{};
HdTexLogFn  g_log = nullptr;

bool g_hooks_installed = false;
bool g_caps_dxt1       = false;
bool g_caps_dxt3       = false;
bool g_caps_dxt5       = false;

fa_hook::InlineHook g_hook_tex_load;
fa_hook::InlineHook g_hook_surf_cleanup;
fa_hook::InlineHook g_hook_surf_dtor;
fa_hook::InlineHook g_hook_upload_surf;

typedef void*   (__cdecl*    PFN_Tex_LoadFromVFS)(const char* vfsPath, int fallbackFlag, const char* altName);
typedef void    (__fastcall* PFN_CTexSurface_Cleanup)(void* thisPtr, void* edx);
typedef void*   (__fastcall* PFN_CTexSurface_Dtor)(void* thisPtr, void* edx, uint32_t deleteFlags);
typedef int32_t (__cdecl*    PFN_D3D8_UploadTexSurface)(void* surface);

PFN_Tex_LoadFromVFS       g_orig_tex_load     = nullptr;
PFN_CTexSurface_Cleanup   g_orig_surf_cleanup = nullptr;
PFN_CTexSurface_Dtor      g_orig_surf_dtor    = nullptr;
PFN_D3D8_UploadTexSurface g_orig_upload_surf  = nullptr;

CRITICAL_SECTION g_hdtex_lock{};
bool             g_hdtex_lock_init = false;

std::mutex           g_io_mutex;
std::vector<uint8_t> g_io_buf;

// lower_rel_dds -> relative path on disk (zachowana wielkosc liter z dysku)
std::unordered_map<std::string, std::string> g_dds_files;
// CTexSurface* -> relative path on disk
std::unordered_map<void*, std::string>       g_surface_map;

void ScanHdTexturesTreeRec(const std::string& rootDir, const std::string& relSubDir) {
    std::string pattern = rootDir;
    if (!relSubDir.empty()) {
        pattern += "\\";
        pattern += relSubDir;
    }
    pattern += "\\*";

    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) {
            continue;
        }
        std::string nextRel = relSubDir.empty() ? std::string(fd.cFileName) : (relSubDir + "\\" + fd.cFileName);
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            ScanHdTexturesTreeRec(rootDir, nextRel);
        } else {
            const size_t len = nextRel.size();
            if (len >= 4u) {
                const char* ext = nextRel.c_str() + (len - 4u);
                if (ToLowerAscii(ext[0]) == '.' &&
                    ToLowerAscii(ext[1]) == 'd' &&
                    ToLowerAscii(ext[2]) == 'd' &&
                    ToLowerAscii(ext[3]) == 's') {
                    std::string low = ToLowerString(nextRel.c_str());
                    g_dds_files[low] = nextRel;
                }
            }
        }
    } while (FindNextFileA(hFind, &fd) != FALSE);

    FindClose(hFind);
}

void ScanHdTexturesRoot() {
    g_dds_files.clear();
    if (g_cfg.hdTexturesDir[0] == '\0') {
        return;
    }
    std::string root = g_cfg.hdTexturesDir;
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) {
        root.pop_back();
    }
    const DWORD attr = GetFileAttributesA(root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        return;
    }
    ScanHdTexturesTreeRec(root, std::string());
}

inline void UnregisterSurface(void* surface) {
    if (!g_hdtex_lock_init || surface == nullptr) {
        return;
    }
    EnterCriticalSection(&g_hdtex_lock);
    g_surface_map.erase(surface);
    LeaveCriticalSection(&g_hdtex_lock);
}

inline bool LookupSurfaceOverrideRelPath(void* surface, std::string& outRelPath) {
    if (!g_hdtex_lock_init || surface == nullptr) {
        return false;
    }
    EnterCriticalSection(&g_hdtex_lock);
    auto it = g_surface_map.find(surface);
    if (it != g_surface_map.end()) {
        outRelPath = it->second;
        LeaveCriticalSection(&g_hdtex_lock);
        return true;
    }
    LeaveCriticalSection(&g_hdtex_lock);
    return false;
}

bool IsDdsFormatSupportedByDevice(uint32_t d3dFmt) {
    if (d3dFmt == kD3DFmtA8R8G8B8 || d3dFmt == kD3DFmtX8R8G8B8) {
        return true;
    }
    if (d3dFmt == kD3DFmtDxt1) return g_caps_dxt1;
    if (d3dFmt == kD3DFmtDxt3) return g_caps_dxt3;
    if (d3dFmt == kD3DFmtDxt5) return g_caps_dxt5;
    return false;
}

bool ReadFileToVector(const char* fullPath, std::vector<uint8_t>& outBuf) {
    if (fullPath == nullptr || fullPath[0] == '\0') {
        return false;
    }
    const int needed = MultiByteToWideChar(CP_ACP, 0u, fullPath, -1, nullptr, 0);
    if (needed <= 0) {
        return false;
    }
    std::wstring wPath(static_cast<size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_ACP, 0u, fullPath, -1, &wPath[0], needed) <= 0) {
        return false;
    }

    HANDLE hFile = CreateFileW(
        wPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart < 128 || li.QuadPart > kMaxDdsFileBytes) {
        CloseHandle(hFile);
        return false;
    }
    const size_t total = static_cast<size_t>(li.QuadPart);
    outBuf.resize(total);
    size_t offset = 0u;
    while (offset < total) {
        const DWORD chunk = static_cast<DWORD>(total - offset);
        DWORD readBytes = 0u;
        if (!ReadFile(hFile, outBuf.data() + offset, chunk, &readBytes, nullptr) || readBytes == 0u) {
            CloseHandle(hFile);
            outBuf.clear();
            return false;
        }
        offset += readBytes;
    }
    CloseHandle(hFile);
    return true;
}

uint64_t QueryElapsedUs(const LARGE_INTEGER& t0, const LARGE_INTEGER& t1) {
    static LARGE_INTEGER s_freq{};
    if (s_freq.QuadPart == 0) {
        QueryPerformanceFrequency(&s_freq);
    }
    if (s_freq.QuadPart <= 0 || t1.QuadPart <= t0.QuadPart) {
        return 0u;
    }
    return static_cast<uint64_t>((t1.QuadPart - t0.QuadPart) * 1000000LL / s_freq.QuadPart);
}

void ReleaseComObject(void* obj) {
    if (!obj) {
        return;
    }
    typedef ULONG (__stdcall* PFN_Release)(void* self);
    void** vtbl = *reinterpret_cast<void***>(obj);
    if (vtbl && vtbl[kComSlotRelease]) {
        reinterpret_cast<PFN_Release>(vtbl[kComSlotRelease])(obj);
    }
}

void* __cdecl Hook_Tex_LoadFromVFS(const char* vfsPath, int fallbackFlag, const char* altName) {
    void* tex = g_orig_tex_load ? g_orig_tex_load(vfsPath, fallbackFlag, altName) : nullptr;
    if (tex == nullptr || !g_cfg.enableHdTextures || g_dds_files.empty()) {
        return tex;
    }

    const uint8_t* texBytes = reinterpret_cast<const uint8_t*>(tex);
    const uint8_t* strObj   = *reinterpret_cast<const uint8_t* const*>(texBytes + 0x48);
    const char*    canonPath = (strObj != nullptr)
        ? reinterpret_cast<const char*>(strObj + 0x0C)
        : vfsPath;
    if (canonPath == nullptr || canonPath[0] == '\0' || canonPath[0] == '#' ||
        IsBlacklistedCpuReadbackTexture(canonPath)) {
        return tex;
    }

    void* const*  subArr   = *reinterpret_cast<void* const* const*>(texBytes + 0x28);
    const int32_t subCount = *reinterpret_cast<const int32_t*>(texBytes + 0x2C);
    if (subArr == nullptr || subCount <= 0 || subCount > 4096) {
        return tex;
    }

    // Zbieramy unikalne CTexSurface* w kolejnosci wystapienia (pomijamy aliasy).
    std::vector<void*> uniqueSurfaces;
    uniqueSurfaces.reserve(static_cast<size_t>(subCount));
    for (int32_t i = 0; i < subCount; ++i) {
        void* s = subArr[i];
        if (s == nullptr) {
            continue;
        }
        bool dup = false;
        for (void* prev : uniqueSurfaces) {
            if (prev == s) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            uniqueSurfaces.push_back(s);
        }
    }

    if (uniqueSurfaces.empty()) {
        return tex;
    }

    const bool isMultiFrame = (uniqueSurfaces.size() > 1u);
    std::vector<std::pair<void*, std::string>> toInsert;

    for (size_t idx = 0u; idx < uniqueSurfaces.size(); ++idx) {
        char relBuf[MAX_PATH] = {};
        if (!BuildHdTexRelativeDdsPath(
                canonPath, static_cast<uint32_t>(idx), isMultiFrame, relBuf, sizeof(relBuf))) {
            continue;
        }
        const std::string lowKey = ToLowerString(relBuf);
        auto found = g_dds_files.find(lowKey);
        if (found != g_dds_files.end()) {
            toInsert.emplace_back(uniqueSurfaces[idx], found->second);
        }
    }

    if (!toInsert.empty() && g_hdtex_lock_init) {
        EnterCriticalSection(&g_hdtex_lock);
        for (const auto& kv : toInsert) {
            g_surface_map[kv.first] = kv.second;
        }
        LeaveCriticalSection(&g_hdtex_lock);
    }
    return tex;
}

void __fastcall Hook_CTexSurface_Cleanup(void* thisPtr, void* edx) {
    UnregisterSurface(thisPtr);
    if (g_orig_surf_cleanup) {
        g_orig_surf_cleanup(thisPtr, edx);
    }
}

void* __fastcall Hook_CTexSurface_Dtor(void* thisPtr, void* edx, uint32_t deleteFlags) {
    UnregisterSurface(thisPtr);
    return g_orig_surf_dtor ? g_orig_surf_dtor(thisPtr, edx, deleteFlags) : thisPtr;
}

int32_t __cdecl Hook_D3D8_UploadTexSurface(void* surface) {
    if (!g_cfg.enableHdTextures || g_dds_files.empty() || surface == nullptr) {
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }

    uint8_t*       surfBytes = reinterpret_cast<uint8_t*>(surface);
    const uint32_t subFlags  = *reinterpret_cast<const uint32_t*>(surfBytes + 0x08);
    if ((subFlags & 0x2000u) != 0u) {
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }

    std::string relPath;
    if (!LookupSurfaceOverrideRelPath(surface, relPath)) {
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }
    if (IsHdTexPathFailed(relPath.c_str())) {
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }

    void*          existingTex    = *reinterpret_cast<void**>(surfBytes + 0x44);
    const uint32_t targetQuality  = *reinterpret_cast<const uint32_t*>(surfBytes + 0x3C);
    const uint32_t uploadedQuality= *reinterpret_cast<const uint32_t*>(surfBytes + 0x40);
    if (existingTex != nullptr && targetQuality <= uploadedQuality) {
        // Jesli tekstura HD jest juz na GPU (np. przy fladze przeladowania 0x4000),
        // nie dopuszczamy do nadpisania jej buforem CPU 1x przez oryginalny uploader.
        fa_engine::EngineGlobal<int32_t>(fa_engine::ADDR_g_D3DLastHr) = 0;
        return 1;
    }

    void* dev = fa_engine::EngineGlobal<void*>(fa_engine::ADDR_g_pD3DDevice8);
    if (dev == nullptr) {
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }

    char fullPath[MAX_PATH] = {};
    snprintf(fullPath, sizeof(fullPath), "%s\\%s", g_cfg.hdTexturesDir, relPath.c_str());

    enum class UploadFailReason {
        None = 0,
        ReadFailed,
        InvalidDds,
        UnsupportedFormat,
        CreateTextureFailed,
        LockRectFailed
    };

    UploadFailReason failReason = UploadFailReason::None;
    DdsInfo          info{};
    HRESULT          lastHr = 0;
    void*            newTex = nullptr;
    size_t           fileBytesCount = 0u;

    LARGE_INTEGER t0{};
    LARGE_INTEGER t1{};
    QueryPerformanceCounter(&t0);

    {
        std::lock_guard<std::mutex> ioLock(g_io_mutex);
        if (!ReadFileToVector(fullPath, g_io_buf)) {
            failReason = UploadFailReason::ReadFailed;
        } else if (!ParseAndValidateDdsHeader(g_io_buf.data(), g_io_buf.size(), info)) {
            failReason = UploadFailReason::InvalidDds;
        } else if (!IsDdsFormatSupportedByDevice(info.d3dFormat)) {
            failReason = UploadFailReason::UnsupportedFormat;
        } else {
            fileBytesCount = g_io_buf.size();
            void** devVtbl = *reinterpret_cast<void***>(dev);
            auto   createTexFn = reinterpret_cast<PFN_CreateTexture>(devVtbl[kDevSlotCreateTexture]);
            lastHr = createTexFn(
                dev, info.width, info.height, info.mipCount, 0u,
                info.d3dFormat, kD3DPoolManaged, &newTex);
            if (FAILED(lastHr) || newTex == nullptr) {
                newTex = nullptr;
                failReason = UploadFailReason::CreateTextureFailed;
            } else {
                void** texVtbl = *reinterpret_cast<void***>(newTex);
                typedef HRESULT (__stdcall* PFN_TexLockRect)(void*, UINT, D3DLockedRect8*, const RECT*, DWORD);
                typedef HRESULT (__stdcall* PFN_TexUnlockRect)(void*, UINT);
                auto lockFn   = reinterpret_cast<PFN_TexLockRect>(texVtbl[kTexSlotLockRect]);
                auto unlockFn = reinterpret_cast<PFN_TexUnlockRect>(texVtbl[kTexSlotUnlockRect]);

                size_t srcOff = info.dataOffset;
                bool uploadOk = true;
                for (uint32_t lvl = 0u; lvl < info.mipCount; ++lvl) {
                    uint32_t rowBytes = 0u;
                    uint32_t numRows  = 0u;
                    ComputeDdsMipLayout(info, lvl, rowBytes, numRows);

                    D3DLockedRect8 lr{};
                    lastHr = lockFn(newTex, lvl, &lr, nullptr, 0u);
                    if (FAILED(lastHr) || lr.pBits == nullptr || lr.Pitch < static_cast<int32_t>(rowBytes)) {
                        uploadOk = false;
                        break;
                    }

                    uint8_t*       dst = reinterpret_cast<uint8_t*>(lr.pBits);
                    const uint8_t* src = g_io_buf.data() + srcOff;
                    for (uint32_t r = 0u; r < numRows; ++r) {
                        CopyDdsMipRow(dst + static_cast<size_t>(r) * static_cast<size_t>(lr.Pitch),
                                      src + static_cast<size_t>(r) * static_cast<size_t>(rowBytes),
                                      rowBytes,
                                      info.swapRB);
                    }
                    unlockFn(newTex, lvl);
                    srcOff += static_cast<size_t>(rowBytes) * static_cast<size_t>(numRows);
                }

                if (!uploadOk) {
                    ReleaseComObject(newTex);
                    newTex = nullptr;
                    failReason = UploadFailReason::LockRectFailed;
                }
            }
        }
    }

    if (failReason != UploadFailReason::None) {
        MarkHdTexPathFailed(relPath.c_str());
        RecordHdTexUploadStat(false, info.d3dFormat, 0u, 0u);
        if (failReason == UploadFailReason::CreateTextureFailed) {
            fa_engine::EngineGlobal<int32_t>(fa_engine::ADDR_g_D3DLastHr) = static_cast<int32_t>(lastHr);
        }
        if (ShouldLogHdTexVerbose(g_cfg.logVerbose) && g_log != nullptr) {
            switch (failReason) {
                case UploadFailReason::ReadFailed:
                    g_log("[HdTex] Read failed for '%s', falling back to 1x .tex", relPath.c_str());
                    break;
                case UploadFailReason::InvalidDds:
                    g_log("[HdTex] Invalid DDS '%s', falling back to 1x .tex", relPath.c_str());
                    break;
                case UploadFailReason::UnsupportedFormat:
                    g_log("[HdTex] Unsupported DDS format %s for '%s', falling back to 1x .tex",
                          DdsFormatName(info.d3dFormat), relPath.c_str());
                    break;
                case UploadFailReason::CreateTextureFailed:
                    g_log("[HdTex] CreateTexture(%ux%u %s) failed hr=0x%08lX for '%s', fallback",
                          static_cast<unsigned>(info.width), static_cast<unsigned>(info.height),
                          DdsFormatName(info.d3dFormat), static_cast<unsigned long>(lastHr), relPath.c_str());
                    break;
                case UploadFailReason::LockRectFailed:
                    g_log("[HdTex] LockRect upload failed for '%s', falling back to 1x .tex", relPath.c_str());
                    break;
                default:
                    break;
            }
        }
        return g_orig_upload_surf ? g_orig_upload_surf(surface) : 0;
    }

    void* oldTex = *reinterpret_cast<void**>(surfBytes + 0x44);
    if (oldTex != nullptr) {
        ReleaseComObject(oldTex);
    }
    *reinterpret_cast<void**>(surfBytes + 0x44)     = newTex;
    *reinterpret_cast<uint32_t*>(surfBytes + 0x40)  = targetQuality;
    fa_engine::EngineGlobal<int32_t>(fa_engine::ADDR_g_D3DLastHr) = 0;

    QueryPerformanceCounter(&t1);
    const uint64_t elapsedUs = QueryElapsedUs(t0, t1);
    const uint64_t uploadedBytes = (info.expectedDataBytes > 0u)
        ? static_cast<uint64_t>(info.expectedDataBytes)
        : static_cast<uint64_t>(fileBytesCount);
    RecordHdTexUploadStat(true, info.d3dFormat, uploadedBytes, elapsedUs);

    if (ShouldLogHdTexVerbose(g_cfg.logVerbose) && g_log != nullptr) {
        g_log("[HdTex] Override '%s' -> %ux%u %s mips=%u",
              relPath.c_str(), static_cast<unsigned>(info.width), static_cast<unsigned>(info.height),
              DdsFormatName(info.d3dFormat), static_cast<unsigned>(info.mipCount));
    }
    return 1;
}

#endif // _WIN32

} // namespace

uint32_t ComputeEffectiveAnisoLevel(int requested, uint32_t capsMaxAniso, bool supportsAniso) {
    if (requested <= 1 || !supportsAniso || capsMaxAniso <= 1u) {
        return 0u;
    }
    uint32_t tier = 2u;
    if (requested >= 16) {
        tier = 16u;
    } else if (requested >= 8) {
        tier = 8u;
    } else if (requested >= 4) {
        tier = 4u;
    }
    if (tier > capsMaxAniso) {
        tier = capsMaxAniso;
    }
    return (tier > 1u) ? tier : 0u;
}

uint32_t ComputeEffectiveTextureFilter(uint32_t stage, uint32_t type, uint32_t value, uint32_t effAniso) {
    if (effAniso > 1u && stage <= 3u && type == kD3DTssMinFilter && value == kD3DTexfLinear) {
        return kD3DTexfAnisotropic;
    }
    return value;
}

bool IsBlacklistedCpuReadbackTexture(const char* vfsPath) {
    if (vfsPath == nullptr || vfsPath[0] == '\0') {
        return false;
    }
    const std::string norm = NormalizeRelLowerPath(vfsPath);
    return (norm == "textures\\banner.tex") ||
           (norm == "banner.tex") ||
           (norm == "textures\\banner") ||
           (norm == "banner");
}

bool ShouldLogHdTexVerbose(bool logVerbose) {
    return logVerbose;
}

bool ShouldLogHdTexSummaryOnD3DRelease(bool deviceCreated) {
    return deviceCreated;
}

void ResetHdTexSessionStats() {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    g_stats = HdTexSessionStats{};
    g_summary_logged = false;
}

void RecordHdTexUploadStat(bool ok, uint32_t d3dFormat, uint64_t bytesUploaded, uint64_t elapsedUs) {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    if (!ok) {
        ++g_stats.overridesFailed;
        return;
    }
    ++g_stats.overridesOk;
    g_stats.totalBytesUploaded += bytesUploaded;
    g_stats.totalUploadTimeUs  += elapsedUs;
    if (d3dFormat == kD3DFmtDxt1) {
        ++g_stats.dxt1Count;
    } else if (d3dFormat == kD3DFmtDxt3) {
        ++g_stats.dxt3Count;
    } else if (d3dFormat == kD3DFmtDxt5) {
        ++g_stats.dxt5Count;
    } else if (d3dFormat == kD3DFmtA8R8G8B8 || d3dFormat == kD3DFmtX8R8G8B8) {
        ++g_stats.argbCount;
    }
}

HdTexSessionStats GetHdTexSessionStats() {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    return g_stats;
}

bool TryLogHdTexSessionSummary(HdTexLogFn overrideLogFn) {
#ifdef _WIN32
    HdTexSessionStats snap{};
    HdTexLogFn logFn = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_stats_mutex);
        logFn = overrideLogFn ? overrideLogFn : g_log;
        if (g_summary_logged || logFn == nullptr) {
            return false;
        }
        if (!g_cfg.enableHdTextures && g_stats.overridesOk == 0u && g_stats.overridesFailed == 0u) {
            return false;
        }
        g_summary_logged = true;
        snap = g_stats;
    }
    const double uploadedMiB = static_cast<double>(snap.totalBytesUploaded) / (1024.0 * 1024.0);
    const double totalMs     = static_cast<double>(snap.totalUploadTimeUs) / 1000.0;
    logFn("[HdTex] Session summary: overrides=%u (DXT1=%u, DXT3=%u, DXT5=%u, ARGB=%u), failed=%u, uploaded=%.1f MiB, total_ms=%.1f",
          static_cast<unsigned>(snap.overridesOk),
          static_cast<unsigned>(snap.dxt1Count),
          static_cast<unsigned>(snap.dxt3Count),
          static_cast<unsigned>(snap.dxt5Count),
          static_cast<unsigned>(snap.argbCount),
          static_cast<unsigned>(snap.overridesFailed),
          uploadedMiB,
          totalMs);
    return true;
#else
    (void)overrideLogFn;
    return false;
#endif
}

void LogHdTexSessionSummary() {
    (void)TryLogHdTexSessionSummary(nullptr);
}

void MarkHdTexPathFailed(const char* relPath) {
    if (relPath == nullptr || relPath[0] == '\0') {
        return;
    }
    std::string key = NormalizeRelLowerPath(relPath);
    if (!key.empty()) {
        std::lock_guard<std::mutex> lk(g_neg_mutex);
        g_failed_dds.insert(key);
    }
}

bool IsHdTexPathFailed(const char* relPath) {
    if (relPath == nullptr || relPath[0] == '\0') {
        return false;
    }
    const std::string key = NormalizeRelLowerPath(relPath);
    if (key.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lk(g_neg_mutex);
    return g_failed_dds.find(key) != g_failed_dds.end();
}

void ClearHdTexNegativeCache() {
    std::lock_guard<std::mutex> lk(g_neg_mutex);
    g_failed_dds.clear();
}

bool BuildHdTexRelativeDdsPath(
    const char* vfsPath,
    uint32_t    uniqueSubIdx,
    bool        isMultiFrame,
    char*       outBuf,
    size_t      outCap)
{
    if (vfsPath == nullptr || vfsPath[0] == '\0' || outBuf == nullptr || outCap == 0u) {
        return false;
    }
    if (vfsPath[0] == '#') {
        return false;
    }
    if (IsBlacklistedCpuReadbackTexture(vfsPath)) {
        return false;
    }

    char norm[MAX_PATH] = {};
    size_t ni = 0u;
    size_t si = 0u;
    while (vfsPath[si] == '\\' || vfsPath[si] == '/') {
        ++si;
    }
    for (; vfsPath[si] != '\0'; ++si) {
        char c = vfsPath[si];
        if (c == ':') {
            return false;
        }
        if (c == '/') {
            c = '\\';
        }
        if (ni + 16u >= sizeof(norm)) {
            return false;
        }
        norm[ni++] = c;
    }
    norm[ni] = '\0';
    if (ni == 0u) {
        return false;
    }
    if (strstr(norm, "..") != nullptr) {
        return false;
    }

    // Usun rozszerzenie .tex (case-insensitive)
    if (ni >= 4u &&
        norm[ni - 4u] == '.' &&
        ToLowerAscii(norm[ni - 3u]) == 't' &&
        ToLowerAscii(norm[ni - 2u]) == 'e' &&
        ToLowerAscii(norm[ni - 1u]) == 'x') {
        norm[ni - 4u] = '\0';
        ni -= 4u;
    }
    if (ni == 0u) {
        return false;
    }

    int written = 0;
    if (!isMultiFrame) {
        written = snprintf(outBuf, outCap, "%s.dds", norm);
    } else {
        written = snprintf(outBuf, outCap, "%s__%03u.dds", norm, static_cast<unsigned>(uniqueSubIdx));
    }
    return written > 0 && static_cast<size_t>(written) < outCap;
}

void ComputeDdsMipLayout(
    const DdsInfo& info,
    uint32_t       level,
    uint32_t&      outRowBytes,
    uint32_t&      outNumRows)
{
    uint32_t mw = (level < 31u) ? (info.width >> level) : 0u;
    uint32_t mh = (level < 31u) ? (info.height >> level) : 0u;
    if (mw == 0u) mw = 1u;
    if (mh == 0u) mh = 1u;

    if (info.isCompressed) {
        const uint32_t bw = (mw + 3u) / 4u;
        const uint32_t bh = (mh + 3u) / 4u;
        outRowBytes = bw * info.blockBytes;
        outNumRows  = bh;
    } else {
        outRowBytes = mw * info.pixelBytes;
        outNumRows  = mh;
    }
}

void CopyDdsMipRow(uint8_t* dst, const uint8_t* src, uint32_t rowBytes, bool swapRB) {
    if (!dst || !src || rowBytes == 0u) {
        return;
    }
    if (!swapRB) {
        memcpy(dst, src, rowBytes);
        return;
    }
    for (uint32_t i = 0u; i + 3u < rowBytes; i += 4u) {
        dst[i + 0u] = src[i + 2u];
        dst[i + 1u] = src[i + 1u];
        dst[i + 2u] = src[i + 0u];
        dst[i + 3u] = src[i + 3u];
    }
}

bool ParseAndValidateDdsHeader(const uint8_t* data, size_t size, DdsInfo& out) {
    out = DdsInfo{};
    if (data == nullptr || size < 128u) {
        return false;
    }
    if (ReadU32LE(data + 0) != kDdsMagic) {
        return false;
    }
    const uint32_t hdrSize = ReadU32LE(data + 4);
    const uint32_t height  = ReadU32LE(data + 12);
    const uint32_t width   = ReadU32LE(data + 16);
    uint32_t       mips    = ReadU32LE(data + 28);
    if (hdrSize != 124u) {
        return false;
    }
    if (width == 0u || height == 0u || width > 8192u || height > 8192u) {
        return false;
    }
    if (!IsPowerOfTwo(width) || !IsPowerOfTwo(height)) {
        return false;
    }
    if (mips == 0u) {
        mips = 1u;
    }
    if (mips > 15u) {
        return false;
    }

    const uint8_t* pf        = data + 76;
    const uint32_t pfSize    = ReadU32LE(pf + 0);
    const uint32_t pfFlags   = ReadU32LE(pf + 4);
    const uint32_t pfFourCC  = ReadU32LE(pf + 8);
    const uint32_t pfBitCnt  = ReadU32LE(pf + 12);
    const uint32_t pfRMask   = ReadU32LE(pf + 16);
    const uint32_t pfGMask   = ReadU32LE(pf + 20);
    const uint32_t pfBMask   = ReadU32LE(pf + 24);
    const uint32_t pfAMask   = ReadU32LE(pf + 28);
    if (pfSize != 32u) {
        return false;
    }

    if ((pfFlags & kDdpfFourCC) != 0u) {
        if (pfFourCC == kD3DFmtDx10) {
            return false;
        }
        if (pfFourCC == kD3DFmtDxt1) {
            out.d3dFormat    = kD3DFmtDxt1;
            out.isCompressed = true;
            out.blockBytes   = 8u;
        } else if (pfFourCC == kD3DFmtDxt3) {
            out.d3dFormat    = kD3DFmtDxt3;
            out.isCompressed = true;
            out.blockBytes   = 16u;
        } else if (pfFourCC == kD3DFmtDxt5) {
            out.d3dFormat    = kD3DFmtDxt5;
            out.isCompressed = true;
            out.blockBytes   = 16u;
        } else {
            return false;
        }
    } else if ((pfFlags & kDdpfRgb) != 0u && pfBitCnt == 32u && pfGMask == 0x0000FF00u &&
               ((pfRMask == 0x00FF0000u && pfBMask == 0x000000FFu) ||
                (pfRMask == 0x000000FFu && pfBMask == 0x00FF0000u))) {
        out.swapRB = (pfRMask == 0x000000FFu);
        if ((pfFlags & kDdpfAlphaPixels) != 0u && pfAMask == 0xFF000000u) {
            out.d3dFormat = kD3DFmtA8R8G8B8;
        } else if (pfAMask == 0u || (pfFlags & kDdpfAlphaPixels) == 0u) {
            out.d3dFormat = kD3DFmtX8R8G8B8;
        } else {
            return false;
        }
        out.isCompressed = false;
        out.pixelBytes   = 4u;
    } else {
        return false;
    }

    out.width      = width;
    out.height     = height;
    out.mipCount   = mips;
    out.dataOffset = 128u;

    size_t totalData = 0u;
    for (uint32_t lvl = 0u; lvl < mips; ++lvl) {
        uint32_t rowBytes = 0u;
        uint32_t numRows  = 0u;
        ComputeDdsMipLayout(out, lvl, rowBytes, numRows);
        const size_t levelBytes = static_cast<size_t>(rowBytes) * static_cast<size_t>(numRows);
        if (totalData + levelBytes < totalData) {
            return false;
        }
        totalData += levelBytes;
    }
    if (128u + totalData > size) {
        return false;
    }
    out.expectedDataBytes = totalData;
    return true;
}

const char* DdsFormatName(uint32_t d3dFormat) {
    switch (d3dFormat) {
        case kD3DFmtDxt1:     return "DXT1";
        case kD3DFmtDxt3:     return "DXT3";
        case kD3DFmtDxt5:     return "DXT5";
        case kD3DFmtA8R8G8B8: return "A8R8G8B8";
        case kD3DFmtX8R8G8B8: return "X8R8G8B8";
        default:              return "UNKNOWN";
    }
}

void SetHdTexD3D8Caps(bool supportDxt1, bool supportDxt3, bool supportDxt5) {
#ifdef _WIN32
    g_caps_dxt1 = supportDxt1;
    g_caps_dxt3 = supportDxt3;
    g_caps_dxt5 = supportDxt5;
#else
    (void)supportDxt1;
    (void)supportDxt3;
    (void)supportDxt5;
#endif
}

bool InstallHdTexReimplHooks(const HdTexConfig& cfg, HdTexLogFn logFn) {
#ifdef _WIN32
    if (g_hooks_installed) {
        return true;
    }
    g_cfg = cfg;
    g_log = logFn;
    if (!g_cfg.enableHdTextures) {
        return true;
    }

    if (!g_hdtex_lock_init) {
        InitializeCriticalSection(&g_hdtex_lock);
        g_hdtex_lock_init = true;
    }

    ResetHdTexSessionStats();
    ClearHdTexNegativeCache();
    ScanHdTexturesRoot();
    if (ShouldLogHdTexVerbose(g_cfg.logVerbose) && g_log) {
        g_log("HdTexReimpl: EnableHdTextures=1, dir='%s', indexed_dds=%zu",
              g_cfg.hdTexturesDir, g_dds_files.size());
    }

    static const uint8_t kSigTexLoad[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14, 0x8B, 0x45,
        0x08, 0x53, 0x56, 0x57, 0x33, 0xFF, 0x3B, 0xC7
    };
    static const uint8_t kSigSurfCleanup[16] = {
        0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x40, 0x01, 0x72,
        0x52, 0x8B, 0x46, 0x48, 0x56, 0x85, 0xC0, 0x74
    };
    static const uint8_t kSigSurfDtor[16] = {
        0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x83, 0x7E,
        0x40, 0x01, 0x72, 0x52, 0x8B, 0x46, 0x48, 0x56
    };
    static const uint8_t kSigUploadSurf[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x58, 0x8B, 0x55,
        0x08, 0x53, 0x56, 0x57, 0x8B, 0x42, 0x14, 0x8B
    };

    const bool okLoad = g_hook_tex_load.Install(
        fa_engine::FN_Tex_LoadFromVFS,
        kSigTexLoad, sizeof(kSigTexLoad), 6u,
        reinterpret_cast<void*>(&Hook_Tex_LoadFromVFS));
    const bool okCln = g_hook_surf_cleanup.Install(
        fa_engine::FN_CTexSurface_Cleanup,
        kSigSurfCleanup, sizeof(kSigSurfCleanup), 7u,
        reinterpret_cast<void*>(&Hook_CTexSurface_Cleanup));
    const bool okDtor = g_hook_surf_dtor.Install(
        fa_engine::FN_CTexSurface_Dtor,
        kSigSurfDtor, sizeof(kSigSurfDtor), 6u,
        reinterpret_cast<void*>(&Hook_CTexSurface_Dtor));
    const bool okUp = g_hook_upload_surf.Install(
        fa_engine::FN_D3D8_UploadTexSurface,
        kSigUploadSurf, sizeof(kSigUploadSurf), 6u,
        reinterpret_cast<void*>(&Hook_D3D8_UploadTexSurface));

    if (!okLoad || !okCln || !okDtor || !okUp) {
        if (g_log) {
            g_log("HdTexReimpl: FAILED to install hooks (Load=%d Cln=%d Dtor=%d Upload=%d); reverting.",
                  okLoad ? 1 : 0, okCln ? 1 : 0, okDtor ? 1 : 0, okUp ? 1 : 0);
        }
        g_hook_upload_surf.Uninstall();
        g_hook_surf_dtor.Uninstall();
        g_hook_surf_cleanup.Uninstall();
        g_hook_tex_load.Uninstall();
        return false;
    }

    g_orig_tex_load     = reinterpret_cast<PFN_Tex_LoadFromVFS>(g_hook_tex_load.trampoline);
    g_orig_surf_cleanup = reinterpret_cast<PFN_CTexSurface_Cleanup>(g_hook_surf_cleanup.trampoline);
    g_orig_surf_dtor    = reinterpret_cast<PFN_CTexSurface_Dtor>(g_hook_surf_dtor.trampoline);
    g_orig_upload_surf  = reinterpret_cast<PFN_D3D8_UploadTexSurface>(g_hook_upload_surf.trampoline);
    g_hooks_installed   = true;

    if (g_log) {
        g_log("HdTexReimpl: TexLoad=OK, SurfCln=OK, SurfDtor=OK, Upload=OK (dds=%zu)", g_dds_files.size());
    }
    return true;
#else
    (void)cfg;
    (void)logFn;
    return false;
#endif
}

void UninstallHdTexReimplHooks() {
#ifdef _WIN32
    LogHdTexSessionSummary();
    g_hook_upload_surf.Uninstall();
    g_hook_surf_dtor.Uninstall();
    g_hook_surf_cleanup.Uninstall();
    g_hook_tex_load.Uninstall();
    g_orig_tex_load     = nullptr;
    g_orig_surf_cleanup = nullptr;
    g_orig_surf_dtor    = nullptr;
    g_orig_upload_surf  = nullptr;
    g_hooks_installed   = false;
    {
        std::lock_guard<std::mutex> ioLock(g_io_mutex);
        std::vector<uint8_t>().swap(g_io_buf);
    }
    ClearHdTexNegativeCache();
    if (g_hdtex_lock_init) {
        EnterCriticalSection(&g_hdtex_lock);
        g_surface_map.clear();
        g_dds_files.clear();
        LeaveCriticalSection(&g_hdtex_lock);
        DeleteCriticalSection(&g_hdtex_lock);
        g_hdtex_lock_init = false;
    }
#endif
}

} // namespace fa_reimpl
