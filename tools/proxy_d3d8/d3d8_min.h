#pragma once
/*
 * Minimalne definicje COM dla Direct3D 8 (32-bit x86), bez konieczności
 * posiadania DirectX 8 SDK.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stddef.h>

static_assert(sizeof(void*) == 4, "proxy_d3d8 musi byc kompilowane jako 32-bit x86");

typedef uint32_t D3DFORMAT;
typedef uint32_t D3DDEVTYPE;
typedef uint32_t D3DSWAPEFFECT;
typedef uint32_t D3DMULTISAMPLE_TYPE;

typedef struct _D3DADAPTER_IDENTIFIER8 {
    char     Driver[512];
    char     Description[512];
    LARGE_INTEGER DriverVersion;
    DWORD    VendorId;
    DWORD    DeviceId;
    DWORD    SubSysId;
    DWORD    Revision;
    GUID     DeviceIdentifier;
    DWORD    WHQLLevel;
} D3DADAPTER_IDENTIFIER8;

typedef struct _D3DDISPLAYMODE {
    UINT      Width;
    UINT      Height;
    UINT      RefreshRate;
    D3DFORMAT Format;
} D3DDISPLAYMODE;

typedef struct _D3DPRESENT_PARAMETERS_ {
    UINT                BackBufferWidth;
    UINT                BackBufferHeight;
    D3DFORMAT           BackBufferFormat;
    UINT                BackBufferCount;
    D3DMULTISAMPLE_TYPE MultiSampleType;
    D3DSWAPEFFECT       SwapEffect;
    HWND                hDeviceWindow;
    BOOL                Windowed;
    BOOL                EnableAutoDepthStencil;
    D3DFORMAT           AutoDepthStencilFormat;
    DWORD               Flags;
    UINT                FullScreen_RefreshRateInHz;
    UINT                FullScreen_PresentationInterval;
} D3DPRESENT_PARAMETERS;

static_assert(sizeof(D3DPRESENT_PARAMETERS) == 52, "Nieprawidlowy rozmiar D3DPRESENT_PARAMETERS");

struct IDirect3DDevice8;

typedef struct _D3DCAPS8 {
    DWORD DeviceType;               // 0x00
    UINT  AdapterOrdinal;           // 0x04
    DWORD Caps;                     // 0x08
    DWORD Caps2;                    // 0x0C
    DWORD Caps3;                    // 0x10
    DWORD PresentationIntervals;    // 0x14
    DWORD CursorCaps;               // 0x18
    DWORD DevCaps;                  // 0x1C
    DWORD PrimitiveMiscCaps;        // 0x20
    DWORD RasterCaps;               // 0x24
    DWORD ZCmpCaps;                 // 0x28
    DWORD SrcBlendCaps;             // 0x2C
    DWORD DestBlendCaps;            // 0x30
    DWORD AlphaCmpCaps;             // 0x34
    DWORD ShadeCaps;                // 0x38
    DWORD TextureCaps;              // 0x3C
    DWORD TextureFilterCaps;        // 0x40
    DWORD CubeTextureFilterCaps;    // 0x44
    DWORD VolumeTextureFilterCaps;  // 0x48
    DWORD TextureAddressCaps;       // 0x4C
    DWORD VolumeTextureAddressCaps; // 0x50
    DWORD LineCaps;                 // 0x54
    DWORD MaxTextureWidth;          // 0x58
    DWORD MaxTextureHeight;         // 0x5C
    DWORD MaxVolumeExtent;          // 0x60
    DWORD MaxTextureRepeat;         // 0x64
    DWORD MaxTextureAspectRatio;    // 0x68
    DWORD MaxAnisotropy;            // 0x6C
    float MaxVertexW;               // 0x70
    float GuardBandLeft;            // 0x74
    float GuardBandTop;             // 0x78
    float GuardBandRight;           // 0x7C
    float GuardBandBottom;          // 0x80
    float ExtentsAdjust;            // 0x84
    DWORD StencilCaps;              // 0x88
    DWORD FVFCaps;                  // 0x8C
    DWORD TextureOpCaps;            // 0x90
    DWORD MaxTextureBlendStages;    // 0x94
    DWORD MaxSimultaneousTextures;  // 0x98
    DWORD VertexProcessingCaps;     // 0x9C
    DWORD MaxActiveLights;          // 0xA0
    DWORD MaxUserClipPlanes;        // 0xA4
    DWORD MaxVertexBlendMatrices;   // 0xA8
    DWORD MaxVertexBlendMatrixIndex;// 0xAC
    float MaxPointSize;             // 0xB0
    DWORD MaxPrimitiveCount;        // 0xB4
    DWORD MaxVertexIndex;           // 0xB8
    DWORD MaxStreams;               // 0xBC
    DWORD MaxStreamStride;          // 0xC0
    DWORD VertexShaderVersion;      // 0xC4
    DWORD MaxVertexShaderConst;     // 0xC8
    DWORD PixelShaderVersion;       // 0xCC
    float MaxPixelShaderValue;      // 0xD0
} D3DCAPS8;

static_assert(sizeof(D3DCAPS8) == 212, "Nieprawidlowy rozmiar D3DCAPS8");
static_assert(offsetof(D3DCAPS8, MaxAnisotropy) == 0x6C && offsetof(D3DCAPS8, MaxPrimitiveCount) == 0xB4,
              "Nieprawidlowe offsety pol D3DCAPS8");

/* Czysty interfejs COM odpowiadający układowi vtable IDirect3D8 (offsety 0x00..0x3C). */
struct IDirect3D8 {
    virtual HRESULT __stdcall QueryInterface(REFIID riid, void** ppvObj) = 0;                 // 0x00
    virtual ULONG   __stdcall AddRef() = 0;                                                   // 0x04
    virtual ULONG   __stdcall Release() = 0;                                                  // 0x08
    virtual HRESULT __stdcall RegisterSoftwareDevice(void* pInitializeFunction) = 0;          // 0x0C
    virtual UINT    __stdcall GetAdapterCount() = 0;                                          // 0x10
    virtual HRESULT __stdcall GetAdapterIdentifier(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier) = 0; // 0x14
    virtual UINT    __stdcall GetAdapterModeCount(UINT Adapter) = 0;                          // 0x18
    virtual HRESULT __stdcall EnumAdapterModes(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode) = 0; // 0x1C
    virtual HRESULT __stdcall GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode) = 0; // 0x20
    virtual HRESULT __stdcall CheckDeviceType(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, BOOL Windowed) = 0; // 0x24
    virtual HRESULT __stdcall CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, DWORD RType, D3DFORMAT CheckFormat) = 0; // 0x28
    virtual HRESULT __stdcall CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType) = 0; // 0x2C
    virtual HRESULT __stdcall CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) = 0; // 0x30
    virtual HRESULT __stdcall GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps) = 0; // 0x34
    virtual HMONITOR __stdcall GetAdapterMonitor(UINT Adapter) = 0;                           // 0x38
    virtual HRESULT __stdcall CreateDevice(
        UINT Adapter,
        D3DDEVTYPE DeviceType,
        HWND hFocusWindow,
        DWORD BehaviorFlags,
        D3DPRESENT_PARAMETERS* pPresentationParameters,
        IDirect3DDevice8** ppReturnedDeviceInterface) = 0;                                    // 0x3C
};

#define D3DCREATE_FPU_PRESERVE              0x00000002u
#define D3DCREATE_MULTITHREADED             0x00000004u
#define D3DCREATE_PUREDEVICE                0x00000010u
#define D3DCREATE_SOFTWARE_VERTEXPROCESSING 0x00000020u
#define D3DCREATE_HARDWARE_VERTEXPROCESSING 0x00000040u
#define D3DCREATE_MIXED_VERTEXPROCESSING    0x00000080u

#define D3DFMT_DXT1                         0x31545844u
#define D3DFMT_DXT3                         0x33545844u
#define D3DFMT_DXT5                         0x35545844u
#define D3DRTYPE_TEXTURE                    3u
#define D3DPTFILTERCAPS_MINFANISOTROPIC     0x00000400u

#define D3DTSS_MAGFILTER                    16u
#define D3DTSS_MINFILTER                    17u
#define D3DTSS_MIPFILTER                    18u
#define D3DTSS_MAXANISOTROPY                21u
#define D3DTEXF_POINT                       1u
#define D3DTEXF_LINEAR                      2u
#define D3DTEXF_ANISOTROPIC                 3u

inline const char* D3DFmtName(D3DFORMAT fmt) {
    switch (fmt) {
        case 0:  return "D3DFMT_UNKNOWN";
        case 20: return "D3DFMT_R8G8B8";
        case 21: return "D3DFMT_A8R8G8B8";
        case 22: return "D3DFMT_X8R8G8B8";
        case 23: return "D3DFMT_R5G6B5";
        case 24: return "D3DFMT_X1R5G5B5";
        case 25: return "D3DFMT_A1R5G5B5";
        case 70: return "D3DFMT_D16_LOCKABLE";
        case 71: return "D3DFMT_D32";
        case 73: return "D3DFMT_D15S1";
        case 75: return "D3DFMT_D24S8";
        case 77: return "D3DFMT_D24X8";
        case 79: return "D3DFMT_D24X4S4";
        case 80: return "D3DFMT_D16";
        case D3DFMT_DXT1: return "D3DFMT_DXT1";
        case D3DFMT_DXT3: return "D3DFMT_DXT3";
        case D3DFMT_DXT5: return "D3DFMT_DXT5";
        default: return "D3DFMT_OTHER";
    }
}
