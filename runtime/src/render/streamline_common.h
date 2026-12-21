// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What DLSS is told on either backend.

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>

#include "galaxy/render/halton.h"
#include "galaxy/windows_later.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>

namespace galaxy::render::streamline_common {

// Where sl.common.dll lies, from one start of Streamline to the next. It gives NVIDIA's libraries a function of its own, and
// nvngx_dlssg.dll stays loaded over slShutdown with that pointer while sl.common.dll goes: the next start calls the old address.
// That is right where Windows loads sl.common.dll there again, else a crash (slSetVulkanInfo: 24) or a wait without end. So its
// image and its addresses are kept for it, and a start that finds it elsewhere stops before the first call that could use the
// pointer. (Kept loaded instead, it keeps its state too, and the next start finds no DLSS.)
class CommonPlace {
public:
    // Before slShutdown.
    void note() noexcept {
        HMODULE const module = GetModuleHandleW(L"sl.common.dll");
        if (module == nullptr) {
            return;
        }
        base_ = module;
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(module);
        size_ = reinterpret_cast<const IMAGE_NT_HEADERS*>(bytes + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes)->e_lfanew)->OptionalHeader.SizeOfImage;
        if (section_ == nullptr) {  // while one is open, Windows gives the image the same address again
            static wchar_t path[32768];  // any length
            path[GetModuleFileNameW(module, path, 32767u)] = L'\0';
            const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0u, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                section_ = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE, 0u, 0u, nullptr);
                CloseHandle(file);
            }
        }
    }
    // After slShutdown: nothing else takes the addresses.
    void keep() noexcept {
        if (base_ != nullptr && kept_ == nullptr && GetModuleHandleW(L"sl.common.dll") == nullptr) {
            kept_ = VirtualAlloc(base_, size_, MEM_RESERVE, PAGE_NOACCESS);
        }
    }
    // Right before slInit.
    void give() noexcept {
        if (kept_ != nullptr) {
            (void)VirtualFree(std::exchange(kept_, nullptr), 0u, MEM_RELEASE);
        }
    }
    // After slInit: it lies where it lay, or this is the first start.
    [[nodiscard]] bool same() const noexcept { return base_ == nullptr || GetModuleHandleW(L"sl.common.dll") == base_; }

private:
    void* base_ = nullptr;
    std::size_t size_ = 0u;
    HANDLE section_ = nullptr;
    void* kept_ = nullptr;
};
inline CommonPlace common_place;  // the render thread's, of both renderers

inline sl::DLSSMode dlss_mode(unsigned quality) {
    switch (quality) {
    case 0: return sl::DLSSMode::eDLAA;
    case 1:
    case 5: return sl::DLSSMode::eMaxQuality;  // 5 ultra quality, a mode DLSS does not have
    case 2: return sl::DLSSMode::eBalanced;
    case 3: return sl::DLSSMode::eMaxPerformance;
    default: return sl::DLSSMode::eUltraPerformance;
    }
}

// Each DLSS context's own viewport handle (P-049): Streamline frees a feature's resources by viewport, so an old context
// freed after its replacement is made frees only its own, and the two live side by side while the old one's last frames
// finish on the GPU. 0 stays frame generation's (DLSS-G's tags, options and state).
inline std::uint32_t next_dlss_viewport() noexcept {
    static std::atomic<std::uint32_t> next{1u};
    std::uint32_t id = next.fetch_add(1u, std::memory_order_relaxed);
    return id != 0u ? id : next.fetch_add(1u, std::memory_order_relaxed);
}

// DLSS programming guide: at least 8 phases times the area ratio.
inline unsigned jitter_phases(unsigned render_width, unsigned output_width) {
    const float ratio = static_cast<float>(output_width) / static_cast<float>(std::max(render_width, 1u));
    return std::max(8u, static_cast<unsigned>(std::ceil(8.0f * ratio * ratio)));
}

inline void jitter(unsigned index, unsigned phase_count, float& x, float& y) {
    const unsigned i = phase_count != 0u ? index % phase_count + 1u : index + 1u;
    x = halton(i, 2u) - 0.5f;
    y = halton(i, 3u) - 0.5f;
}

inline void identity(sl::float4x4& m) {
    for (unsigned r = 0; r < 4u; ++r) {
        m[r] = sl::float4(r == 0u ? 1.0f : 0.0f, r == 1u ? 1.0f : 0.0f, r == 2u ? 1.0f : 0.0f, r == 3u ? 1.0f : 0.0f);
    }
}

// Motion vectors are dense (camera motion included): the matrices only describe the projection.
template <typename Inputs>
void fill_constants(sl::Constants& constants, const Inputs& in) {
    const float aspect = static_cast<float>(in.output_width) / static_cast<float>(std::max(in.output_height, 1u));
    const float y_scale = 1.0f / std::tan(0.5f * in.fov_y);
    identity(constants.cameraViewToClip);
    constants.cameraViewToClip[0].x = y_scale / aspect;
    constants.cameraViewToClip[1].y = y_scale;
    identity(constants.clipToCameraView);
    constants.clipToCameraView[0].x = aspect / y_scale;
    constants.clipToCameraView[1].y = 1.0f / y_scale;
    identity(constants.clipToLensClip);
    identity(constants.clipToPrevClip);
    identity(constants.prevClipToClip);
    constants.jitterOffset = sl::float2(in.jitter_x, in.jitter_y);
    constants.mvecScale = sl::float2(1.0f / static_cast<float>(in.render_width), 1.0f / static_cast<float>(in.render_height));
    constants.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    constants.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    constants.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    constants.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    constants.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    if (in.view_known) {
        // The view's rows are the camera's right, up and back in world space (orthonormal for the game's cameras); its
        // position is -R^T t. Frame generation's scene change detection reads them.
        const auto& v = in.view;
        constants.cameraRight = sl::float3(v[0], v[1], v[2]);
        constants.cameraUp = sl::float3(v[4], v[5], v[6]);
        constants.cameraFwd = sl::float3(-v[8], -v[9], -v[10]);
        constants.cameraPos = sl::float3(-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]), -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                                         -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]));
    }
    constants.cameraNear = in.camera_near;
    constants.cameraFar = in.camera_far;
    constants.cameraFOV = in.fov_y;
    constants.cameraAspectRatio = aspect;
    constants.depthInverted = sl::Boolean::eTrue;
    constants.cameraMotionIncluded = sl::Boolean::eTrue;
    constants.motionVectors3D = sl::Boolean::eFalse;
    constants.reset = in.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    constants.orthographicProjection = sl::Boolean::eFalse;
    constants.motionVectorsDilated = sl::Boolean::eFalse;
    constants.motionVectorsJittered = sl::Boolean::eFalse;
}

// A world-to-eye matrix (rows 3x4, the eye looking down -z) as Streamline's camera space (+z ahead), for row
// vectors (v' = v M), and its inverse.
inline void camera_matrices(const float (&view)[12], sl::float4x4& world_to_view, sl::float4x4& view_to_world) {
    const float sign[3] = {1.0f, 1.0f, -1.0f};
    float m[4][4] = {};
    for (unsigned c = 0u; c < 3u; ++c) {
        for (unsigned r = 0u; r < 3u; ++r) {
            m[r][c] = sign[c] * view[c * 4u + r];
        }
        m[3][c] = sign[c] * view[c * 4u + 3u];
    }
    m[3][3] = 1.0f;
    // The inverse of a turn and a move: the turn's transpose, the move undone.
    float inv[4][4] = {};
    for (unsigned r = 0u; r < 3u; ++r) {
        for (unsigned c = 0u; c < 3u; ++c) {
            inv[r][c] = m[c][r];
        }
    }
    for (unsigned c = 0u; c < 3u; ++c) {
        inv[3][c] = -(m[3][0] * inv[0][c] + m[3][1] * inv[1][c] + m[3][2] * inv[2][c]);
    }
    inv[3][3] = 1.0f;
    for (unsigned r = 0u; r < 4u; ++r) {
        world_to_view[r] = sl::float4(m[r][0], m[r][1], m[r][2], m[r][3]);
        view_to_world[r] = sl::float4(inv[r][0], inv[r][1], inv[r][2], inv[r][3]);
    }
}

// The eye's projection for DLSS Ray Reconstruction, which reads the specular hit distance through it: Streamline's
// camera space (+z ahead), reversed depth.
template <typename Inputs>
void rr_projection(sl::Constants& constants, const Inputs& in) {
    const float aspect = static_cast<float>(in.output_width) / static_cast<float>(std::max(in.output_height, 1u));
    const float y_scale = 1.0f / std::tan(0.5f * in.fov_y);
    const float n = in.camera_near, f = in.camera_far;
    const float b = n * f / std::max(f - n, 1e-6f), a = -n / std::max(f - n, 1e-6f);
    constants.cameraViewToClip[0] = sl::float4(y_scale / aspect, 0.0f, 0.0f, 0.0f);
    constants.cameraViewToClip[1] = sl::float4(0.0f, y_scale, 0.0f, 0.0f);
    constants.cameraViewToClip[2] = sl::float4(0.0f, 0.0f, a, 1.0f);
    constants.cameraViewToClip[3] = sl::float4(0.0f, 0.0f, b, 0.0f);
    constants.clipToCameraView[0] = sl::float4(aspect / y_scale, 0.0f, 0.0f, 0.0f);
    constants.clipToCameraView[1] = sl::float4(0.0f, 1.0f / y_scale, 0.0f, 0.0f);
    constants.clipToCameraView[2] = sl::float4(0.0f, 0.0f, 0.0f, 1.0f / b);
    constants.clipToCameraView[3] = sl::float4(0.0f, 0.0f, 1.0f, -a / b);
}

}  // namespace galaxy::render::streamline_common
