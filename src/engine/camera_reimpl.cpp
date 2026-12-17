#include "camera_reimpl.h"
#include "engine_globals.h"
#include "inline_hook.h"
#include <math.h>
#include <string.h>

namespace fa_reimpl {

namespace {

constexpr float kOrigFovY   = 0.48307693f;  // 0x3EF755DC (~27.68 deg)
constexpr float kOrigAspect = -1.33000004f; // 0xBFAA3D71 (-4:3)

CameraReimplConfig  g_cam_cfg{};
CameraLogFn         g_cam_log = nullptr;
bool                g_selfcheck_done = false;
fa_hook::InlineHook g_hook_build_vp;
fa_hook::InlineHook g_hook_build_vp_alt;
fa_hook::InlineHook g_hook_w2s_dyn;
fa_hook::InlineHook g_hook_cam_tick;
fa_hook::InlineHook g_hook_cam_apply;
ScaledFloatState    g_zoom_max_state{};
ScaledFloatState    g_zoom_lock_state{};
ScaledFloatState    g_cam_farz_state{};
ScaledFloatState    g_fog_dist_min_state{};
ScaledFloatState    g_fog_dist_state{};
ScaledFloatState    g_fog_dist_max_state{};
ScaledFloatState    g_fog_slope_state{};

inline float ClampFovScale(float s) {
    if (s < 0.25f || s > 3.0f || isnan(s)) {
        return 1.0f;
    }
    return s;
}

inline float ClampMaxZoomScale(float s) {
    if (s < 0.5f || s > 4.0f || isnan(s)) {
        return 1.0f;
    }
    return s;
}

inline void ApplyActiveZoomScale() {
    using namespace fa_engine;
    const float zoomScale = ClampMaxZoomScale(g_cam_cfg.max_zoom_scale);
    if (fabsf(zoomScale - 1.0f) <= 0.001f) {
        return;
    }

    ApplyScaledFloatValue(
        reinterpret_cast<float*>(ADDR_g_CamZoomMax),
        g_zoom_max_state,
        zoomScale);

    if (EngineGlobal<int32_t>(ADDR_g_CamZoomLockActive) != 0 &&
        EngineGlobal<float>(ADDR_g_CamZoomLockVal) > 0.0f) {
        ApplyScaledFloatValue(
            reinterpret_cast<float*>(ADDR_g_CamZoomLockVal),
            g_zoom_lock_state,
            zoomScale);
    }

    if (zoomScale > 1.0f) {
        ApplyScaledFloatValue(
            reinterpret_cast<float*>(ADDR_g_CamFarZ),
            g_cam_farz_state,
            zoomScale);

        if (g_cam_cfg.scale_fog_with_zoom) {
            ApplyScaledFloatValue(
                reinterpret_cast<float*>(ADDR_g_FogDrawDistMin),
                g_fog_dist_min_state,
                zoomScale);
            ApplyScaledFloatValue(
                reinterpret_cast<float*>(ADDR_g_FogDrawDist),
                g_fog_dist_state,
                zoomScale);
            ApplyScaledFloatValue(
                reinterpret_cast<float*>(ADDR_g_FogDrawDistMax),
                g_fog_dist_max_state,
                zoomScale);

            const float fogSlope = EngineGlobal<float>(ADDR_g_FogSlope);
            if (fogSlope > 0.0f) {
                const float fogInv = ComputeFogSlopeInverseScale(
                    zoomScale, EngineGlobal<float>(ADDR_g_FogExp));
                ApplyScaledFloatValue(
                    reinterpret_cast<float*>(ADDR_g_FogSlope),
                    g_fog_slope_state,
                    fogInv);
            }
        }
    }
}

inline void ComputeCameraVectors(float eye[3], float at[3], float up[3]) {
    using namespace fa_engine;
    const float tx    = EngineGlobal<float>(ADDR_g_CameraTargetX);
    const float ty    = EngineGlobal<float>(ADDR_g_CameraTargetY);
    const float tz    = EngineGlobal<float>(ADDR_g_CameraTargetZ);
    const float dist  = EngineGlobal<float>(ADDR_g_CameraDistance);
    const float cosY  = EngineGlobal<float>(ADDR_g_CamDirCosYaw);
    const float sinY  = EngineGlobal<float>(ADDR_g_CamDirSinYaw);
    const float sinP  = EngineGlobal<float>(ADDR_g_CamDirSinPitch);
    const float cosP  = EngineGlobal<float>(ADDR_g_CamDirCosPitch);

    at[0] = tx;
    at[1] = ty;
    at[2] = tz;

    // 0x006DD730: pozycja oka wzgledem celu i kierunkow sferycznych kamery
    eye[0] = tx - cosY * cosP * dist;
    eye[1] = sinY * cosP * dist + ty;
    eye[2] = sinP * dist + tz;

    // W FA.ex2 wektor gory swiata to +Z (0, 0, 1)
    up[0] = 0.0f;
    up[1] = 0.0f;
    up[2] = 1.0f;
}

inline void ComputeProjectionParams(float& outFovY, float& outAspect, float& outZn, float& outZf) {
    using namespace fa_engine;
    outFovY = kOrigFovY * ClampFovScale(g_cam_cfg.fov_scale);
    outAspect = kOrigAspect;

    if (g_cam_cfg.fix_aspect_ratio) {
        const uint32_t w = EngineGlobal<uint32_t>(ADDR_g_ScreenWidth);
        const uint32_t h = EngineGlobal<uint32_t>(ADDR_g_ScreenHeight);
        if (w > 0 && h > 0) {
            outAspect = -(static_cast<float>(w) / static_cast<float>(h));
        }
    }

    outZn = EngineGlobal<float>(ADDR_g_CamNearZ);
    outZf = EngineGlobal<float>(ADDR_g_CamFarZ);
}

inline void Normalize3(float v[3]) {
    const float lenSq = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (lenSq > 1e-12f) {
        const float inv = 1.0f / sqrtf(lenSq);
        v[0] *= inv;
        v[1] *= inv;
        v[2] *= inv;
    }
}

inline void Cross3(float out[3], const float a[3], const float b[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

inline float Dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

} // namespace

// 1:1 z 0x007BD12F (D3DXMatrixLookAtRH) w FA.ex2
void Mat4LookAtRH(Mat4& out, const float eye[3], const float at[3], const float up[3]) {
    float zaxis[3] = { eye[0] - at[0], eye[1] - at[1], eye[2] - at[2] };
    Normalize3(zaxis);

    float xaxis[3];
    Cross3(xaxis, up, zaxis);
    Normalize3(xaxis);

    float yaxis[3];
    Cross3(yaxis, zaxis, xaxis);

    out.m[0][0] = xaxis[0]; out.m[0][1] = yaxis[0]; out.m[0][2] = zaxis[0]; out.m[0][3] = 0.0f;
    out.m[1][0] = xaxis[1]; out.m[1][1] = yaxis[1]; out.m[1][2] = zaxis[1]; out.m[1][3] = 0.0f;
    out.m[2][0] = xaxis[2]; out.m[2][1] = yaxis[2]; out.m[2][2] = zaxis[2]; out.m[2][3] = 0.0f;
    out.m[3][0] = -Dot3(xaxis, eye);
    out.m[3][1] = -Dot3(yaxis, eye);
    out.m[3][2] = -Dot3(zaxis, eye);
    out.m[3][3] = 1.0f;
}

// 1:1 z 0x007BD3BF (D3DXMatrixPerspectiveFovRH) w FA.ex2
void Mat4PerspectiveFovRH(Mat4& out, float fovY, float aspect, float zn, float zf) {
    memset(&out, 0, sizeof(out));
    const float halfFov = fovY * 0.5f;
    const float yScale = cosf(halfFov) / sinf(halfFov);
    const float xScale = yScale / aspect;
    const float q = zf / (zn - zf);

    out.m[0][0] = xScale;
    out.m[1][1] = yScale;
    out.m[2][2] = q;
    out.m[2][3] = -1.0f;
    out.m[3][2] = zn * q;
}

void Mat4Mul(Mat4& out, const Mat4& a, const Mat4& b) {
    Mat4 tmp;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            tmp.m[r][c] = a.m[r][0] * b.m[0][c]
                        + a.m[r][1] * b.m[1][c]
                        + a.m[r][2] * b.m[2][c]
                        + a.m[r][3] * b.m[3][c];
        }
    }
    out = tmp;
}

void Vec3TransformCoord4(float out[4], const float v[3], const Mat4& m) {
    out[0] = v[0] * m.m[0][0] + v[1] * m.m[1][0] + v[2] * m.m[2][0] + m.m[3][0];
    out[1] = v[0] * m.m[0][1] + v[1] * m.m[1][1] + v[2] * m.m[2][1] + m.m[3][1];
    out[2] = v[0] * m.m[0][2] + v[1] * m.m[1][2] + v[2] * m.m[2][2] + m.m[3][2];
    out[3] = v[0] * m.m[0][3] + v[1] * m.m[1][3] + v[2] * m.m[2][3] + m.m[3][3];
}

float Mat4MaxAbsDiff(const Mat4& a, const Mat4& b) {
    float maxDiff = 0.0f;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float d = fabsf(a.m[r][c] - b.m[r][c]);
            if (d > maxDiff) {
                maxDiff = d;
            }
        }
    }
    return maxDiff;
}

void ApplyScaledFloatValue(float* targetPtr, ScaledFloatState& state, float scale) {
    if (!targetPtr || fabsf(scale - 1.0f) <= 0.001f) {
        return;
    }
    const float cur = *targetPtr;
    if (!state.initialized || fabsf(cur - state.lastScaled) > 1e-4f) {
        state.baseValue   = cur;
        state.lastScaled  = cur * scale;
        state.initialized = true;
        *targetPtr        = state.lastScaled;
    }
}

float ComputeFogSlopeInverseScale(float zoomScale, float fogExp) {
    if (zoomScale <= 1.0f || isnan(zoomScale)) {
        return 1.0f;
    }
    float clampedExp = fogExp;
    if (isnan(clampedExp) || clampedExp < 0.25f) {
        clampedExp = 0.25f;
    } else if (clampedExp > 4.0f) {
        clampedExp = 4.0f;
    }
    return 1.0f / powf(zoomScale, clampedExp);
}

// Reimplementacja 0x006DE980 (Camera_BuildViewProjectionMatrix)
void __cdecl Reimpl_Camera_BuildViewProjectionMatrix() {
    using namespace fa_engine;
    ApplyActiveZoomScale();

    auto& matView     = EngineGlobal<Mat4>(ADDR_g_MatView);
    auto& matProj     = EngineGlobal<Mat4>(ADDR_g_MatProj);
    auto& matViewProj = EngineGlobal<Mat4>(ADDR_g_MatViewProj);

    float eye[3], at[3], up[3];
    ComputeCameraVectors(eye, at, up);

    // Jednorazowy self-check porownujacy oryginalna trampoline z funkcja C++ (bazowe -1.33f i FovScale=1.0)
    if (!g_selfcheck_done && g_cam_cfg.log_verbose && g_cam_log) {
        g_selfcheck_done = true;
        typedef void (__cdecl* PFN_BuildVP)();
        auto orig = g_hook_build_vp.Trampoline<PFN_BuildVP>();
        if (orig) {
            orig();
            const Mat4 origView = matView;
            const Mat4 origProj = matProj;
            const Mat4 origVP   = matViewProj;

            Mat4 refView, refProj, refVP;
            Mat4LookAtRH(refView, eye, at, up);
            Mat4PerspectiveFovRH(
                refProj,
                kOrigFovY,
                kOrigAspect,
                EngineGlobal<float>(ADDR_g_CamNearZ),
                EngineGlobal<float>(ADDR_g_CamFarZ));
            Mat4Mul(refVP, refView, refProj);

            g_cam_log(
                "CameraReimpl self-check (trampoline vs C++ RH @ aspect=-1.33, FovScale=1.0): "
                "max_abs_diff View=%.7g, Proj=%.7g, ViewProj=%.7g",
                Mat4MaxAbsDiff(origView, refView),
                Mat4MaxAbsDiff(origProj, refProj),
                Mat4MaxAbsDiff(origVP, refVP));
        }
    }

    float fovY, aspect, zn, zf;
    ComputeProjectionParams(fovY, aspect, zn, zf);

    Mat4LookAtRH(matView, eye, at, up);
    Mat4PerspectiveFovRH(matProj, fovY, aspect, zn, zf);
    Mat4Mul(matViewProj, matView, matProj);
}

// Reimplementacja 0x006DEA80 (Camera_BuildViewProjectionAlt)
void __cdecl Reimpl_Camera_BuildViewProjectionAlt() {
    using namespace fa_engine;
    ApplyActiveZoomScale();
    float eye[3], at[3], up[3];
    ComputeCameraVectors(eye, at, up);

    float fovY, aspect, zn, zf;
    ComputeProjectionParams(fovY, aspect, zn, zf);

    auto& matView        = EngineGlobal<Mat4>(ADDR_g_MatView);
    auto& matProj        = EngineGlobal<Mat4>(ADDR_g_MatProj);
    const auto& matWorld = EngineGlobal<Mat4>(0x00B69CC8); // macierz swiata / obiektu
    auto& matViewProjAlt = EngineGlobal<Mat4>(ADDR_g_MatViewProjAlt);

    Mat4LookAtRH(matView, eye, at, up);
    Mat4PerspectiveFovRH(matProj, fovY, aspect, zn, zf);

    Mat4 worldView;
    Mat4Mul(worldView, matWorld, matView);
    Mat4Mul(matViewProjAlt, worldView, matProj);
}

// Reimplementacja 0x006DEB90 (Camera_WorldToScreenDynamic)
void __cdecl Reimpl_Camera_WorldToScreenDynamic(float* x, float* y, float* z) {
    using namespace fa_engine;
    ApplyActiveZoomScale();
    float eye[3], at[3], up[3];
    ComputeCameraVectors(eye, at, up);

    float fovY, aspect, zn, zf;
    ComputeProjectionParams(fovY, aspect, zn, zf);

    auto& matView     = EngineGlobal<Mat4>(ADDR_g_MatView);
    auto& matProj     = EngineGlobal<Mat4>(ADDR_g_MatProj);
    auto& matViewProj = EngineGlobal<Mat4>(ADDR_g_MatViewProj);

    Mat4LookAtRH(matView, eye, at, up);
    Mat4PerspectiveFovRH(matProj, fovY, aspect, zn, zf);
    Mat4Mul(matViewProj, matView, matProj);

    const float inVec[3] = { *x, *y, *z };
    float clip[4];
    Vec3TransformCoord4(clip, inVec, matViewProj);

    const float invW = 1.0f / clip[3];
    *x = clip[0] * invW;
    *y = clip[1] * invW;
    *z = clip[2] * invW;
}

// -----------------------------------------------------------------------------
// Etap 10: Reimplementacja 1:1 Camera_UpdateTick (0x006DB1F0) i Camera_ApplyTransform (0x006DB710)
// -----------------------------------------------------------------------------
namespace {

constexpr float kTwoPiApprox        = 6.28318f;
constexpr float kDefaultMaxPitch    = 1.55334175f;  // 0x008203F4 (~89 deg)
constexpr float kUnlockedMinPitch   = 0.08f;        // bezpieczny kat z gory (~4.6 deg)
constexpr float kUnlockedMaxPitch   = 1.42f;        // bezpieczny niski kat filmowy (~81.4 deg)
constexpr float kPitchStepRad       = 0.00017453279f; // 0x008203E0 (~0.01 deg)
constexpr float kTrigByteScale      = 40.743698f;   // 0x008203F0 (256 / 2pi)
constexpr float kTerrainHeightScale = 0.00390625f;  // 0x0081C5DC (1/256)

inline int32_t TruncToInt(float v) {
    return static_cast<int32_t>(v);
}

int32_t SampleTerrainCornerHeight(
    const uint16_t* waterMap,
    const uint16_t* heightMap,
    int32_t minX,
    int32_t minY,
    int32_t maxX,
    int32_t maxY,
    int32_t cx,
    int32_t cy,
    bool forceWaterHeight,
    bool hasFollowUnit,
    uint16_t followUnitMinZ)
{
    auto sampleCell = [&](int32_t gx, int32_t gy) -> uint32_t {
        if (forceWaterHeight) {
            return 0x800u;
        }
        const int32_t idx = gy * 256 + gx;
        const uint32_t w = static_cast<uint32_t>(waterMap[idx] & 0x1FFFu);
        const uint32_t h = static_cast<uint32_t>(heightMap[idx]);
        return (w <= h) ? h : w;
    };

    const uint32_t centerH = sampleCell(cx, cy);
    if (hasFollowUnit) {
        return static_cast<int32_t>((centerH < followUnitMinZ) ? followUnitMinZ : centerH);
    }

    int32_t x0 = cx - 2;
    if (x0 < minX) x0 = minX;
    int32_t x1 = cx + 2;
    if (maxX - 1 <= x1) x1 = maxX - 1;

    int32_t y0 = cy - 2;
    if (y0 < minY) y0 = minY;
    int32_t y1 = cy + 2;
    if (maxY - 1 <= y1) y1 = maxY - 1;

    uint32_t sum = 0;
    for (int32_t gx = x0; gx <= x1; ++gx) {
        for (int32_t gy = y0; gy <= y1; ++gy) {
            sum += sampleCell(gx, gy);
        }
    }
    const int32_t avg25 = static_cast<int32_t>(sum) / 25;
    return (avg25 <= static_cast<int32_t>(centerH)) ? static_cast<int32_t>(centerH) : avg25;
}

float EvalTerrainBilinearHeight(
    const uint16_t* waterMap,
    const uint16_t* heightMap,
    int32_t minX,
    int32_t minY,
    int32_t maxX,
    int32_t maxY,
    float px,
    float py,
    int32_t ix,
    int32_t iy,
    bool forceWaterHeight,
    bool hasFollowUnit,
    uint16_t followUnitMinZ)
{
    const float h00 = static_cast<float>(SampleTerrainCornerHeight(
        waterMap, heightMap, minX, minY, maxX, maxY, ix, iy, forceWaterHeight, hasFollowUnit, followUnitMinZ));
    const float h01 = static_cast<float>(SampleTerrainCornerHeight(
        waterMap, heightMap, minX, minY, maxX, maxY, ix, iy + 1, forceWaterHeight, hasFollowUnit, followUnitMinZ));
    const float h10 = static_cast<float>(SampleTerrainCornerHeight(
        waterMap, heightMap, minX, minY, maxX, maxY, ix + 1, iy, forceWaterHeight, hasFollowUnit, followUnitMinZ));
    const float h11 = static_cast<float>(SampleTerrainCornerHeight(
        waterMap, heightMap, minX, minY, maxX, maxY, ix + 1, iy + 1, forceWaterHeight, hasFollowUnit, followUnitMinZ));

    const float fx = px - static_cast<float>(ix);
    const float fy = py - static_cast<float>(iy);
    const float top = (h10 - h00) * fx + h00;
    const float bot = (h11 - h01) * fx + h01;
    return ((fy * (bot - top)) + top) * kTerrainHeightScale;
}

inline void StorePitchTrig(
    float* slotF,
    uint32_t* slotU,
    float pitch,
    bool writeSlot16,
    float& outCosPitch,
    float& outSinPitch)
{
    outCosPitch = cosf(pitch);
    outSinPitch = sinf(pitch);
    const uint32_t byteAngle = static_cast<uint32_t>(TruncToInt(pitch * kTrigByteScale)) & 0xFFu;
    slotU[0x14] = byteAngle;
    slotF[0x15] = pitch;
    if (writeSlot16) {
        slotF[0x16] = pitch;
    }
    slotF[0x1C] = outCosPitch;
    slotF[0x1D] = outSinPitch;
    slotF[0x1E] = -outSinPitch;
    slotF[0x1F] = outCosPitch;
}

} // namespace

float ComputeCameraTickDelta(uint64_t delta_tsc, uint32_t ticks_per_ms) {
    if (ticks_per_ms == 0u) {
        return 0.0f;
    }
    float dt = (static_cast<float>(delta_tsc) / (static_cast<float>(ticks_per_ms) * 1000.0f)) * 20.0f;
    if (dt > 20.0f) {
        dt = 20.0f;
    }
    return dt;
}

void GetEffectivePitchBounds(
    int pitch_clamp_flag, float view_angle_min, float view_angle_max,
    bool unlock_pitch, float& out_min, float& out_max)
{
    if (unlock_pitch) {
        out_min = kUnlockedMinPitch;
        out_max = kUnlockedMaxPitch;
        return;
    }
    if (pitch_clamp_flag != 0) {
        out_min = view_angle_min;
        out_max = view_angle_max;
        return;
    }
    out_min = 0.0f;
    out_max = kDefaultMaxPitch;
}

float ClampCameraPitch(
    float pitch, int pitch_clamp_flag, float view_angle_min,
    float view_angle_max, bool unlock_pitch)
{
    float minP = 0.0f, maxP = kDefaultMaxPitch;
    GetEffectivePitchBounds(pitch_clamp_flag, view_angle_min, view_angle_max, unlock_pitch, minP, maxP);
    if (pitch > maxP) {
        pitch = maxP;
    }
    if (pitch < minP) {
        pitch = minP;
    }
    return pitch;
}

float ClampCameraZoomDist(
    float dist, float zoom_min, float zoom_max, float zoom_lock_val,
    bool zoom_lock_active, float raw_pitch, float view_angle_min, float view_angle_max)
{
    const float effMax = (zoom_lock_val > zoom_max) ? zoom_lock_val : zoom_max;
    if (zoom_lock_active) {
        const float denom = view_angle_max - view_angle_min;
        if (fabsf(denom) > 1e-6f) {
            dist = ((view_angle_max - raw_pitch) * (effMax - zoom_min)) / denom + zoom_min;
        } else {
            dist = zoom_min;
        }
    }
    if (dist > effMax) {
        dist = effMax;
    }
    if (dist < zoom_min) {
        dist = zoom_min;
    }
    return dist;
}

// Reimplementacja 0x006DB710 (Camera_ApplyTransform, __thiscall, 6 argow stosowych, ret 0x18)
void __fastcall Reimpl_Camera_ApplyTransform(
    void* thisPtr, void* edx,
    float targetX, float targetY, float dist,
    float yaw, float pitch, int32_t forceFlag)
{
    (void)edx;
    using namespace fa_engine;

    float*    slotF = reinterpret_cast<float*>(thisPtr);
    int32_t*  slotI = reinterpret_cast<int32_t*>(thisPtr);
    uint32_t* slotU = reinterpret_cast<uint32_t*>(thisPtr);

    void* const savedLevel = EngineGlobal<void*>(ADDR_g_ActiveLevelPtr);

    // Jesli forceFlag == 0 i kamera zablokowana (+0xB8 != 0), wyjdz bez zmian
    if (forceFlag == 0 && slotI[0x2E] != 0) {
        return;
    }

    const int32_t slotIdx = slotI[0x23]; // +0x8C
    if (slotIdx >= 0) {
        void** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
        EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = levelSlots[slotIdx];
    }

    if (targetX < 0.0f) targetX = slotF[6];     // +0x18
    if (targetY < 0.0f) targetY = slotF[7];     // +0x1C
    if (yaw < 0.0f)     yaw     = slotF[0x10];  // +0x40
    if (pitch < 0.0f)   pitch   = slotF[0x16];  // +0x58
    if (dist < 0.0f)    dist    = slotF[8];     // +0x20

    const float viewAngleMax   = EngineGlobal<float>(ADDR_g_CamViewAngleMax);
    const float viewAngleMin   = EngineGlobal<float>(ADDR_g_CamViewAngleMin);
    const float zoomMax        = EngineGlobal<float>(ADDR_g_CamZoomMax);
    const float zoomMin        = EngineGlobal<float>(ADDR_g_CamZoomMin);
    const float zoomLockVal    = EngineGlobal<float>(ADDR_g_CamZoomLockVal);
    const bool  zoomLockActive = (EngineGlobal<int32_t>(ADDR_g_CamZoomLockActive) != 0);

    // W trybie zoomLock przelicza dystans z surowego pitch przed ograniczeniami
    if (zoomLockActive) {
        const float effMax = (zoomLockVal > zoomMax) ? zoomLockVal : zoomMax;
        const float denom  = viewAngleMax - viewAngleMin;
        if (fabsf(denom) > 1e-6f) {
            dist = ((viewAngleMax - pitch) * (effMax - zoomMin)) / denom + zoomMin;
        }
    }

    uint8_t* levelObj   = nullptr;
    void*    followUnit = nullptr;
    int32_t  minX_raw = 0, minY_raw = 0, maxX_raw = 0, maxY_raw = 0;

    if (slotIdx >= 0) {
        uint32_t* unit = reinterpret_cast<uint32_t*>(slotU[0x31]); // +0xC4
        if (unit != nullptr) {
            bool unitActive = ((unit[1] & 4u) != 0u);
            if (!unitActive) {
                typedef uint32_t (__fastcall* PFN_UnitFlags)(void* self, void* edx);
                auto fnFlags = reinterpret_cast<PFN_UnitFlags>(*reinterpret_cast<uintptr_t*>(unit[0]));
                unitActive = ((fnFlags(unit, nullptr) & 0x20101u) == 0x20101u);
            }
            bool following = false;
            if (unitActive && ((unit[1] & 2u) != 0u)) {
                typedef void* (__fastcall* PFN_GetCtrl)(void* self, void* edx);
                auto fnGetCtrl = EngineFunc<PFN_GetCtrl>(FN_Level_GetFollowUnitCtrl);
                void* hudCtrl  = EngineGlobal<void*>(ADDR_g_pTooltipOrHudCtrl);
                uint8_t* ctrl  = reinterpret_cast<uint8_t*>(fnGetCtrl(hudCtrl, nullptr));
                uint16_t factionTag = *reinterpret_cast<uint16_t*>(
                    *reinterpret_cast<uint8_t**>(ctrl + 8) + 0x30);

                typedef int (__fastcall* PFN_IsVisibleTo)(void* self, void* edx, uint32_t tag);
                auto fnVis = reinterpret_cast<PFN_IsVisibleTo>(
                    *reinterpret_cast<uintptr_t*>(unit[0] + 0x570));
                if (fnVis(unit, nullptr, factionTag) != 0) {
                    typedef int32_t (__fastcall* PFN_GetCoord)(void* self, void* edx);
                    auto fnGetX = reinterpret_cast<PFN_GetCoord>(*reinterpret_cast<uintptr_t*>(unit[0] + 0x118));
                    auto fnGetY = reinterpret_cast<PFN_GetCoord>(*reinterpret_cast<uintptr_t*>(unit[0] + 0x11C));
                    targetX = static_cast<float>(fnGetX(unit, nullptr)) * kTerrainHeightScale;
                    targetY = static_cast<float>(fnGetY(unit, nullptr)) * kTerrainHeightScale;
                    if (slotU[0x32] != 0u) {
                        const uint8_t dirByte = *reinterpret_cast<const uint8_t*>(
                            reinterpret_cast<const uint8_t*>(unit) + 0x36);
                        yaw = static_cast<float>(dirByte) * 0.024543673f;
                    }
                    followUnit = unit;
                    following = true;
                }
            }
            if (!following && ((unit[1] & 0x10000u) == 0u)) {
                if (unit[2] > 0u) {
                    unit[2] -= 1u;
                    if (unit[2] == 0u) {
                        if ((unit[1] & 1u) != 0u) {
                            typedef void (__fastcall* PFN_PreDtor)(void* self, void* edx);
                            reinterpret_cast<PFN_PreDtor>(
                                *reinterpret_cast<uintptr_t*>(unit[0] + 0x14))(unit, nullptr);
                        }
                        typedef void (__fastcall* PFN_ScalarDtor)(void* self, void* edx, int flags);
                        reinterpret_cast<PFN_ScalarDtor>(
                            *reinterpret_cast<uintptr_t*>(unit[0] + 0x0C))(unit, nullptr, 1);
                    }
                }
                slotU[0x31] = 0u;
            }
        }

        void** levelSlots = reinterpret_cast<void**>(ADDR_g_LevelSlots);
        levelObj = reinterpret_cast<uint8_t*>(levelSlots[slotIdx]);
        const int32_t* levelI = reinterpret_cast<const int32_t*>(levelObj);
        minX_raw = levelI[2];
        minY_raw = levelI[3];
        maxX_raw = levelI[4];
        maxY_raw = levelI[5];

        const int32_t borderInt = (EngineGlobal<int32_t>(ADDR_g_CamBorderMarginFlag) != 0)
            ? levelI[0x1A] // +0x68
            : 0;
        const float border = static_cast<float>(borderInt);

        const int32_t* boundsPtr = (EngineGlobal<int32_t>(ADDR_g_CamBoundsOvActive) != 0)
            ? reinterpret_cast<const int32_t*>(ADDR_g_CamBoundsOverride)
            : reinterpret_cast<const int32_t*>(
                *reinterpret_cast<const uint8_t* const*>(levelObj + 0x20) + 0x94);

        float minBoundX = static_cast<float>(boundsPtr[0]);
        const float levelMinX = static_cast<float>(minX_raw) + border + 1.0f;
        if (minBoundX < levelMinX) minBoundX = levelMinX;

        float maxBoundX = (boundsPtr[2] == 0) ? 1e6f : static_cast<float>(boundsPtr[2]);
        const float levelMaxX = static_cast<float>(maxX_raw) - 2.0f - border;
        if (levelMaxX < maxBoundX) maxBoundX = levelMaxX;

        float minBoundY = static_cast<float>(boundsPtr[1]);
        const float levelMinY = static_cast<float>(minY_raw) + border + 1.0f;
        if (minBoundY < levelMinY) minBoundY = levelMinY;

        float maxBoundY = (boundsPtr[3] == 0) ? 1e6f : static_cast<float>(boundsPtr[3]);
        const float levelMaxY = static_cast<float>(maxY_raw) - 2.0f - border;
        if (levelMaxY < maxBoundY) maxBoundY = levelMaxY;

        if (maxBoundX < minBoundX) {
            minBoundX = maxBoundX = (maxBoundX + minBoundX) * 0.5f;
        }
        if (maxBoundY < minBoundY) {
            minBoundY = maxBoundY = (maxBoundY + minBoundY) * 0.5f;
        }

        if (targetX < minBoundX) targetX = minBoundX;
        if (targetX > maxBoundX) targetX = maxBoundX;
        if (targetY < minBoundY) targetY = minBoundY;
        if (targetY > maxBoundY) targetY = maxBoundY;

        dist = ClampCameraZoomDist(dist, zoomMin, zoomMax, zoomLockVal, false, pitch, viewAngleMin, viewAngleMax);

        while (yaw > kTwoPiApprox) {
            yaw -= kTwoPiApprox;
        }
        while (yaw < 0.0f) {
            yaw += kTwoPiApprox;
        }

        const int pitchClampFlag = EngineGlobal<int32_t>(ADDR_g_CamPitchClampFlag);
        pitch = ClampCameraPitch(
            pitch, pitchClampFlag, viewAngleMin, viewAngleMax, g_cam_cfg.unlock_camera_pitch);
    }

    const float cosYaw = cosf(yaw);
    const float sinYaw = sinf(yaw);
    slotU[0x11] = static_cast<uint32_t>(TruncToInt(yaw * kTrigByteScale)) & 0xFFu;
    slotF[0x10] = yaw;
    slotF[0x18] = cosYaw;
    slotF[0x19] = sinYaw;
    slotF[0x1A] = -sinYaw;
    slotF[0x1B] = cosYaw;

    float cosPitch = 1.0f;
    float sinPitch = 0.0f;
    StorePitchTrig(slotF, slotU, pitch, false, cosPitch, sinPitch);

    const int32_t ix = TruncToInt(targetX);
    const int32_t iy = TruncToInt(targetY);

    const uint16_t* waterMap  = reinterpret_cast<const uint16_t*>(ADDR_g_TerrainWaterMap);
    const uint16_t* heightMap = reinterpret_cast<const uint16_t*>(ADDR_g_TerrainHeightMap);
    const bool forceWater     = (slotF[0x22] != 0.0f);
    const bool hasFollow      = (followUnit != nullptr);
    const uint16_t followMinZ = hasFollow
        ? *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(followUnit) + 0x34)
        : 0u;

    float targetTerrainH = 0.0f;
    if (slotIdx >= 0) {
        targetTerrainH = EvalTerrainBilinearHeight(
            waterMap, heightMap, minX_raw, minY_raw, maxX_raw, maxY_raw,
            targetX, targetY, ix, iy, forceWater, hasFollow, followMinZ);
    }

    slotF[8] = dist;
    if (slotU[0x33] != 0u) {
        slotF[4]    = targetTerrainH;
        slotU[0x33] = 0u;
    }
    if (cosPitch * dist + slotF[4] < targetTerrainH + zoomMin) {
        slotF[4] = targetTerrainH;
    }

    const float dz = targetTerrainH - slotF[4];
    float dirSign = 0.0f;
    if (dz > 0.3f) {
        dirSign = 1.0f;
    } else if (dz < -0.3f) {
        dirSign = -1.0f;
    }

    const float zAccel = EngineGlobal<float>(ADDR_g_CamZAccel);
    const float zDamp  = EngineGlobal<float>(ADDR_g_CamZDamp);
    slotF[0x0C] = dirSign * zAccel - zDamp * slotF[0x0C];
    if (fabsf(slotF[0x0C]) < zDamp * 0.01f) {
        slotF[0x0C] = 0.0f;
    }
    slotF[4] += slotF[0x0C];
    if (slotF[0] >= 0.0f) {
        slotF[4] = slotF[0];
    }

    slotF[6] = targetX;
    slotF[7] = targetY;
    slotF[3] = slotF[4] / cosPitch + dist;

    if (slotIdx >= 0) {
        const int pitchClampFlag = EngineGlobal<int32_t>(ADDR_g_CamPitchClampFlag);
        slotF[0x16] = pitch;
        float effMinPitch = 0.0f, effMaxPitch = kDefaultMaxPitch;
        GetEffectivePitchBounds(
            pitchClampFlag, viewAngleMin, viewAngleMax,
            g_cam_cfg.unlock_camera_pitch, effMinPitch, effMaxPitch);
        (void)effMaxPitch;

        float t = dist * 0.69f;
        const float tEnd  = dist * 0.95f;
        const float tStep = dist * 0.10f;
        while (t < tEnd) {
            for (;;) {
                const float rx = targetX - t * sinYaw * sinPitch;
                const float ry = targetY + t * cosYaw * sinPitch;
                const float rz = t * cosPitch + slotF[4];
                const int32_t rix = TruncToInt(rx);
                const int32_t riy = TruncToInt(ry);
                if (rix < minX_raw + 1 || rix > maxX_raw - 2 ||
                    riy < minY_raw + 1 || riy > maxY_raw - 2) {
                    break;
                }
                const float rayTerrainH = EvalTerrainBilinearHeight(
                    waterMap, heightMap, minX_raw, minY_raw, maxX_raw, maxY_raw,
                    rx, ry, rix, riy, forceWater, hasFollow, followMinZ);
                if (rayTerrainH + (t / dist) <= rz) {
                    break;
                }
                bool hitMin = false;
                pitch -= kPitchStepRad;
                if (pitch < effMinPitch) {
                    pitch = effMinPitch;
                    hitMin = true;
                }
                StorePitchTrig(slotF, slotU, pitch, true, cosPitch, sinPitch);
                if (hitMin) {
                    break;
                }
            }
            t += tStep;
        }
    }

    const float eyeR = (slotF[4] / cosPitch) * (-sinPitch);
    slotF[1] = eyeR * sinYaw - targetX;
    slotF[2] = -(eyeR * cosYaw) - targetY;
    EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = savedLevel;
}

// Reimplementacja 0x006DB1F0 (Camera_UpdateTick, __cdecl)
void __cdecl Reimpl_Camera_UpdateTick() {
    using namespace fa_engine;

    if (EngineGlobal<int32_t>(ADDR_g_CameraActiveFlag) == 0) {
        return;
    }

    void* const savedLevel = EngineGlobal<void*>(ADDR_g_ActiveLevelPtr);

    typedef uint64_t (__cdecl* PFN_ReadTSC)();
    typedef void (__cdecl* PFN_CalibrateCpu)();
    const uint64_t nowTsc = EngineFunc<PFN_ReadTSC>(FN_Timer_ReadTSC)();
    uint64_t prevTsc = EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC);
    if (prevTsc == 0ull) {
        prevTsc = nowTsc;
        EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC) = prevTsc;
    }
    if (EngineGlobal<uint32_t>(ADDR_g_CpuTicksPerMs) == 0u) {
        EngineFunc<PFN_CalibrateCpu>(FN_Timer_CalibrateCpuFreq)();
        prevTsc = EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC);
    }

    const float dt = ComputeCameraTickDelta(
        nowTsc - prevTsc, EngineGlobal<uint32_t>(ADDR_g_CpuTicksPerMs));
    EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC) = nowTsc;

    const int32_t slotCount = EngineGlobal<int32_t>(ADDR_g_CamSlotsCount);
    uint8_t* const slotsBase = EngineGlobal<uint8_t*>(ADDR_g_CamSlotsPtr);
    for (int32_t i = 0; i < slotCount; ++i) {
        uint8_t* slot = slotsBase + static_cast<size_t>(i) * 0xD0u;
        const int32_t locked     = *reinterpret_cast<const int32_t*>(slot + 0xB8);
        const int32_t lockFrames = *reinterpret_cast<const int32_t*>(slot + 0xBC);
        const float   velX       = *reinterpret_cast<const float*>(slot + 0x24);
        const float   velY       = *reinterpret_cast<const float*>(slot + 0x28);

        if ((locked == 0 || lockFrames < 1) && (velX != 0.0f || velY != 0.0f)) {
            const float targetX = *reinterpret_cast<const float*>(slot + 0x18);
            const float targetY = *reinterpret_cast<const float*>(slot + 0x1C);
            const float d1 = dt * velX;
            const float d2 = dt * velY;
            Reimpl_Camera_ApplyTransform(
                slot, nullptr,
                d1 * (*reinterpret_cast<const float*>(slot + 0x60)) + targetX,
                d1 * (*reinterpret_cast<const float*>(slot + 0x64)) + targetY,
                -1.0f, -1.0f, -1.0f, 1);
            Reimpl_Camera_ApplyTransform(
                slot, nullptr,
                d2 * (*reinterpret_cast<const float*>(slot + 0x68)) + *reinterpret_cast<const float*>(slot + 0x18),
                d2 * (*reinterpret_cast<const float*>(slot + 0x6C)) + *reinterpret_cast<const float*>(slot + 0x1C),
                -1.0f, -1.0f, -1.0f, 1);
        }
        EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC) = nowTsc;
        Reimpl_Camera_ApplyTransform(
            slot, nullptr, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, 1);
    }

    EngineGlobal<uint64_t>(ADDR_g_CamLastTickTSC) = nowTsc;
    EngineGlobal<void*>(ADDR_g_ActiveLevelPtr) = savedLevel;
}

bool InstallCameraReimplHooks(const CameraReimplConfig& cfg, CameraLogFn log) {
    g_cam_cfg = cfg;
    g_cam_cfg.fov_scale      = ClampFovScale(cfg.fov_scale);
    g_cam_cfg.max_zoom_scale = ClampMaxZoomScale(cfg.max_zoom_scale);
    g_cam_log            = log;
    g_selfcheck_done     = false;
    g_zoom_max_state     = ScaledFloatState{};
    g_zoom_lock_state    = ScaledFloatState{};
    g_cam_farz_state     = ScaledFloatState{};
    g_fog_dist_min_state = ScaledFloatState{};
    g_fog_dist_state     = ScaledFloatState{};
    g_fog_dist_max_state = ScaledFloatState{};
    g_fog_slope_state    = ScaledFloatState{};

    // 16-bajtowe sygnatury prologow zweryfikowane w bin/FA.ex2
    static const uint8_t kSig6DE980[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x30, 0xD9, 0x05,
        0x20, 0x94, 0xB6, 0x00, 0xD9, 0x5D, 0xF4, 0xD9
    };
    static const uint8_t kSig6DEA80[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x70, 0xD9, 0x05,
        0x20, 0x94, 0xB6, 0x00, 0xD9, 0x5D, 0xF4, 0xD9
    };
    static const uint8_t kSig6DEB90[16] = {
        0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x50, 0x01, 0x00,
        0x00, 0xD9, 0x05, 0x20, 0x94, 0xB6, 0x00, 0xD9
    };
    static const uint8_t kSig6DB1F0[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0xA1, 0xB0,
        0x9B, 0xB6, 0x00, 0x53, 0x33, 0xDB, 0x3B, 0xC3
    };
    static const uint8_t kSig6DB710[16] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x54, 0x8B, 0x45,
        0x1C, 0x53, 0x57, 0x33, 0xDB, 0x8B, 0xF9, 0x3B
    };

    bool ok1 = g_hook_build_vp.Install(
        fa_engine::FN_Camera_BuildViewProj, kSig6DE980, sizeof(kSig6DE980), 6,
        reinterpret_cast<void*>(&Reimpl_Camera_BuildViewProjectionMatrix));

    bool ok2 = g_hook_build_vp_alt.Install(
        fa_engine::FN_Camera_BuildViewProjAlt, kSig6DEA80, sizeof(kSig6DEA80), 6,
        reinterpret_cast<void*>(&Reimpl_Camera_BuildViewProjectionAlt));

    bool ok3 = g_hook_w2s_dyn.Install(
        fa_engine::FN_Camera_WorldToScreenDyn, kSig6DEB90, sizeof(kSig6DEB90), 9,
        reinterpret_cast<void*>(&Reimpl_Camera_WorldToScreenDynamic));

    bool ok4 = g_hook_cam_tick.Install(
        fa_engine::FN_Camera_UpdateTick, kSig6DB1F0, sizeof(kSig6DB1F0), 6,
        reinterpret_cast<void*>(&Reimpl_Camera_UpdateTick));

    bool ok5 = g_hook_cam_apply.Install(
        fa_engine::FN_Camera_ApplyTransform, kSig6DB710, sizeof(kSig6DB710), 6,
        reinterpret_cast<void*>(&Reimpl_Camera_ApplyTransform));

    if (ok1 && ok2 && ok3 && ok4 && ok5) {
        if (log) {
            log("CameraReimpl: hooks installed (FixAspectRatio=%d, FovScale=%.3f, MaxZoomScale=%.3f, ScaleFogWithZoom=%d, UnlockCameraPitch=%d)",
                g_cam_cfg.fix_aspect_ratio ? 1 : 0,
                g_cam_cfg.fov_scale,
                g_cam_cfg.max_zoom_scale,
                g_cam_cfg.scale_fog_with_zoom ? 1 : 0,
                g_cam_cfg.unlock_camera_pitch ? 1 : 0);
        }
        return true;
    }

    if (log) {
        log("CameraReimpl: FAILED to install hooks (006DE980=%d, 006DEA80=%d, 006DEB90=%d, 006DB1F0=%d, 006DB710=%d); reverting.",
            ok1 ? 1 : 0, ok2 ? 1 : 0, ok3 ? 1 : 0, ok4 ? 1 : 0, ok5 ? 1 : 0);
    }
    UninstallCameraReimplHooks();
    return false;
}

void UninstallCameraReimplHooks() {
    g_hook_cam_apply.Uninstall();
    g_hook_cam_tick.Uninstall();
    g_hook_w2s_dyn.Uninstall();
    g_hook_build_vp_alt.Uninstall();
    g_hook_build_vp.Uninstall();
}

} // namespace fa_reimpl
