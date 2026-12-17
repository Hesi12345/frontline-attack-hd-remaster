#pragma once
/**
 * camera_reimpl.h — Reimplementacja 1:1 w C++ logiki budowania macierzy widoku
 * i projekcji FA.ex2 (0x006DE980, 0x006DEA80, 0x006DEB90) z opcjonalnym patchem
 * proporcji obrazu (Widescreen Hor+) oraz skalowaniem FOV.
 */

#include <stdint.h>

namespace fa_reimpl {

struct CameraReimplConfig {
    bool  fix_aspect_ratio    = false;
    float fov_scale           = 1.0f;
    float max_zoom_scale      = 1.0f;
    bool  scale_fog_with_zoom = false;
    bool  unlock_camera_pitch = false;
    bool  log_verbose         = false;
};

struct ScaledFloatState {
    bool  initialized = false;
    float baseValue   = 0.0f;
    float lastScaled  = 0.0f;
};

// Bezpieczne jednorazowe skalowanie wartosci bez kumulacji miedzy klatkami (odporne na przeladowania)
void ApplyScaledFloatValue(float* targetPtr, ScaledFloatState& state, float scale);
float ComputeFogSlopeInverseScale(float zoomScale, float fogExp);

struct Mat4 {
    float m[4][4];
};

// Czyste funkcje matematyczne DirectX 8 zgodne 1:1 z FA.ex2 (007BD12F / 007BD3BF: Right-Handed, row-major)
void Mat4LookAtRH(Mat4& out, const float eye[3], const float at[3], const float up[3]);
void Mat4PerspectiveFovRH(Mat4& out, float fovY, float aspect, float zn, float zf);
void Mat4Mul(Mat4& out, const Mat4& a, const Mat4& b);
void Vec3TransformCoord4(float out[4], const float v[3], const Mat4& m);
float Mat4MaxAbsDiff(const Mat4& a, const Mat4& b);

// Funkcje pomocnicze do testow offline i logiki 1:1 Camera_UpdateTick / Camera_ApplyTransform
float ComputeCameraTickDelta(uint64_t delta_tsc, uint32_t ticks_per_ms);
void GetEffectivePitchBounds(
    int pitch_clamp_flag, float view_angle_min, float view_angle_max,
    bool unlock_pitch, float& out_min, float& out_max);
float ClampCameraPitch(
    float pitch, int pitch_clamp_flag, float view_angle_min,
    float view_angle_max, bool unlock_pitch);
float ClampCameraZoomDist(
    float dist, float zoom_min, float zoom_max, float zoom_lock_val,
    bool zoom_lock_active, float raw_pitch, float view_angle_min, float view_angle_max);

// Reimplementacja 1:1 funkcji FA.ex2 (wykorzystujacych aktualne globalne zmienne silnika)
void __cdecl Reimpl_Camera_BuildViewProjectionMatrix(); // 0x006DE980
void __cdecl Reimpl_Camera_BuildViewProjectionAlt();    // 0x006DEA80
void __cdecl Reimpl_Camera_WorldToScreenDynamic(float* x, float* y, float* z); // 0x006DEB90
void __cdecl Reimpl_Camera_UpdateTick();                // 0x006DB1F0
void __fastcall Reimpl_Camera_ApplyTransform(
    void* thisPtr, void* edx,
    float targetX, float targetY, float dist,
    float yaw, float pitch, int32_t forceFlag);         // 0x006DB710

typedef void (*CameraLogFn)(const char* fmt, ...);

bool InstallCameraReimplHooks(const CameraReimplConfig& cfg, CameraLogFn log);
void UninstallCameraReimplHooks();

} // namespace fa_reimpl
