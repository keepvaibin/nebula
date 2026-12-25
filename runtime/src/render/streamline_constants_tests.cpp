// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What DLSS is told of the camera (streamline_common.h), against a point of the world seen by both frames' eyes, and how long the
// two bridges say their images hold (read as text).
#include "streamline_common.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace {

namespace common = galaxy::render::streamline_common;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Inputs {  // TemporalUpscaleInputs' camera
    unsigned render_width = 2954u, render_height = 1662u, output_width = 3840u, output_height = 2160u;
    float jitter_x = 0.25f, jitter_y = -0.375f;
    float camera_near = 100.0f, camera_far = 200000.0f, fov_y = 0.8f;
    bool reset = false, view_known = true;
    std::array<float, 12> view{};
};

using Vec4 = std::array<double, 4>;

// An eye at `at`, turned by `yaw` then `pitch`: world to eye, rows 3x4, looking down -z.
std::array<float, 12> eye(double x, double y, double z, double yaw, double pitch) {
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const double r[3][3] = {{cy, 0.0, -sy}, {sy * sp, cp, cy * sp}, {sy * cp, -sp, cy * cp}};
    std::array<float, 12> v{};
    for (unsigned i = 0u; i < 3u; ++i) {
        for (unsigned c = 0u; c < 3u; ++c) v[i * 4u + c] = static_cast<float>(r[i][c]);
        v[i * 4u + 3u] = static_cast<float>(-(r[i][0] * x + r[i][1] * y + r[i][2] * z));
    }
    return v;
}

// The game's own way from the world to clip space, worked out apart from the header: the eye looks down -z, w = -z.
Vec4 clip_of(const Inputs& in, double x, double y, double z) {
    double e[3];
    for (unsigned i = 0u; i < 3u; ++i) e[i] = in.view[i * 4u] * x + in.view[i * 4u + 1u] * y + in.view[i * 4u + 2u] * z + in.view[i * 4u + 3u];
    const double high = 1.0 / std::tan(0.5 * in.fov_y), aspect = static_cast<double>(in.output_width) / in.output_height;
    const double n = in.camera_near, f = in.camera_far, w = -e[2];
    return {e[0] * high / aspect, e[1] * high, (n * f - n * w) / (f - n), w};
}

Vec4 through(const Vec4& v, const sl::float4x4& m) {
    Vec4 to{};
    for (unsigned r = 0u; r < 4u; ++r) {
        const double cells[4] = {m[r].x, m[r].y, m[r].z, m[r].w};
        for (unsigned c = 0u; c < 4u; ++c) to[c] += v[r] * cells[c];
    }
    return to;
}

// Two clip positions apart, in render pixels, and in depth.
double pixels_apart(const Inputs& in, const Vec4& a, const Vec4& b) {
    const double x = (a[0] / a[3] - b[0] / b[3]) * 0.5 * in.render_width, y = (a[1] / a[3] - b[1] / b[3]) * 0.5 * in.render_height;
    return std::sqrt(x * x + y * y);
}
double depth_apart(const Vec4& a, const Vec4& b) { return std::fabs(a[2] / a[3] - b[2] / b[3]); }

double most_off_identity(const sl::float4x4& a, const sl::float4x4& b) {
    const common::Matrix p = common::matrix(a) * common::matrix(b);
    double most = 0.0;
    for (unsigned r = 0u; r < 4u; ++r) {
        for (unsigned c = 0u; c < 4u; ++c) most = std::max(most, std::fabs(p.m[r][c] - (r == c ? 1.0 : 0.0)));
    }
    return most;
}

bool identity(const sl::float4x4& m) {
    sl::float4x4 one;
    common::identity(one);
    for (unsigned r = 0u; r < 4u; ++r) {
        if (m[r].x != one[r].x || m[r].y != one[r].y || m[r].z != one[r].z || m[r].w != one[r].w) return false;
    }
    return true;
}

constexpr double kPoints[][3] = {{1200.0, 900.0, -2500.0}, {-3400.0, 1500.0, -9000.0}, {300.0, -200.0, -700.0}, {8000.0, 4000.0, -60000.0}};

void a_moving_camera() {
    Inputs then, now;
    then.view = eye(40.0, 300.0, 900.0, 0.10, -0.05);
    now.view = eye(55.0, 306.0, 880.0, 0.13, -0.04);
    now.fov_y = 0.79f;  // a zoom, and the near and far planes the game moves with its scene
    now.camera_near = 90.0f;
    now.camera_far = 180000.0f;
    common::CameraHistory camera;
    sl::Constants first{}, second{};
    common::fill_constants(first, then, camera);
    check(identity(first.clipToPrevClip) && identity(first.prevClipToClip), "the first frame has none before it");
    common::fill_constants(second, now, camera);
    double moved = 0.0;
    for (const auto& p : kPoints) {
        const Vec4 here = clip_of(now, p[0], p[1], p[2]), there = clip_of(then, p[0], p[1], p[2]);
        const Vec4 told = through(here, second.clipToPrevClip), back = through(there, second.prevClipToClip);
        check(pixels_apart(now, told, there) < 0.02 && depth_apart(told, there) < 1e-6, "a still point: where the frame before saw it");
        check(pixels_apart(now, back, here) < 0.02 && depth_apart(back, here) < 1e-6, "and back again");
        check(told[3] > 0.0, "ahead of the eye in both");
        moved = std::max(moved, pixels_apart(now, here, there));
        // Planted: the identity this replaced, and the two frames changed about.
        check(pixels_apart(now, here, there) > 2.0, "the identity is refused: the camera moved");
        check(pixels_apart(now, through(here, second.prevClipToClip), there) > 2.0, "the other way round is refused");
    }
    check(moved > 20.0, "the camera's step is one that shows");
    check(most_off_identity(second.clipToPrevClip, second.prevClipToClip) < 2e-3, "one is the other's inverse");
    check(most_off_identity(second.cameraViewToClip, second.clipToCameraView) < 1e-6, "the projection and its inverse");
    // The pair goes on from the last frame, not the first; a frame at rest is the identity's motion.
    sl::Constants still{};
    common::fill_constants(still, now, camera);
    for (const auto& p : kPoints) {
        const Vec4 here = clip_of(now, p[0], p[1], p[2]);
        check(pixels_apart(now, through(here, still.clipToPrevClip), here) < 0.02, "a camera at rest");
    }
}

void far_from_the_origin() {
    // Tens of thousands of units out, one unit a frame.
    Inputs then, now;
    then.view = eye(41000.0, -23000.0, 37000.0, 2.1, 0.3);
    now.view = eye(41001.0, -23000.5, 37000.5, 2.101, 0.3);
    common::CameraHistory camera;
    sl::Constants c{};
    common::fill_constants(c, then, camera);
    common::fill_constants(c, now, camera);
    const double at[3] = {41000.0 - 1500.0 * std::sin(2.1), -23000.0 + 400.0, 37000.0 - 1500.0 * std::cos(2.1)};
    const Vec4 here = clip_of(now, at[0], at[1], at[2]), there = clip_of(then, at[0], at[1], at[2]);
    check(here[3] > 100.0, "the point is ahead of the eye");
    check(pixels_apart(now, through(here, c.clipToPrevClip), there) < 0.05, "far out: still to a twentieth of a pixel");
}

void a_cut_starts_over() {
    Inputs a, b, cut;
    a.view = eye(0.0, 0.0, 0.0, 0.0, 0.0);
    b.view = eye(10.0, 0.0, 0.0, 0.02, 0.0);
    cut.view = eye(9000.0, 500.0, -400.0, 1.5, 0.1);
    cut.reset = true;
    common::CameraHistory camera;
    sl::Constants c{};
    common::fill_constants(c, a, camera);
    common::fill_constants(c, b, camera);
    check(!identity(c.clipToPrevClip), "a frame after a frame");
    common::fill_constants(c, cut, camera);
    check(identity(c.clipToPrevClip) && identity(c.prevClipToClip) && c.reset == sl::Boolean::eTrue, "a cut has no frame before it");
    Inputs after = cut;
    after.reset = false;
    after.view = eye(9012.0, 500.0, -400.0, 1.5, 0.1);
    common::fill_constants(c, after, camera);
    const Vec4 here = clip_of(after, 9000.0 - 3000.0, 700.0, -400.0), there = clip_of(cut, 9000.0 - 3000.0, 700.0, -400.0);
    check(here[3] > 0.0 && pixels_apart(after, through(here, c.clipToPrevClip), there) < 0.02, "the frame after it goes on from the cut's own camera");
    Inputs unknown = after;
    unknown.view_known = false;
    common::fill_constants(c, unknown, camera);
    check(identity(c.clipToPrevClip), "a scene whose camera is not known");
    common::fill_constants(c, after, camera);
    check(identity(c.clipToPrevClip), "and the first known after it");
}

void the_camera_is_one_space() {
    // Streamline's camera space has +z ahead: the view, the projection and the camera's axes say so together.
    Inputs in;
    in.view = eye(120.0, 40.0, -70.0, 0.4, 0.2);
    common::CameraHistory camera;
    sl::Constants c{};
    common::fill_constants(c, in, camera);
    sl::float4x4 to_view, to_world;
    float view[12];
    std::copy(in.view.begin(), in.view.end(), view);
    common::camera_matrices(view, to_view, to_world);
    check(most_off_identity(to_view, to_world) < 1e-4, "the view and its inverse");
    const Vec4 ahead = through({c.cameraPos.x + 500.0 * c.cameraFwd.x, c.cameraPos.y + 500.0 * c.cameraFwd.y, c.cameraPos.z + 500.0 * c.cameraFwd.z, 1.0}, to_view);
    check(std::fabs(ahead[0]) < 0.01 && std::fabs(ahead[1]) < 0.01 && std::fabs(ahead[2] - 500.0) < 0.01, "what the camera looks at is ahead");
    for (const auto& p : kPoints) {
        const Vec4 told = through(through({p[0], p[1], p[2], 1.0}, to_view), c.cameraViewToClip), here = clip_of(in, p[0], p[1], p[2]);
        check(std::fabs(told[3] - here[3]) < 0.05 && pixels_apart(in, told, here) < 0.02 && depth_apart(told, here) < 1e-6,
              "the view then the projection: where the game draws it");
    }
    check(c.jitterOffset.x == in.jitter_x && c.jitterOffset.y == in.jitter_y, "the jitter as the scene is drawn with it");
}

std::string read(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');  // a checkout with CRLF ends reads the same
    return text;
}
std::size_t count(const std::string& text, const std::string& word) {
    std::size_t n = 0u;
    for (std::size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + word.size())) ++n;
    return n;
}
// The text from `from` to the next `to`; none where either is missing.
std::string part(const std::string& text, const char* from, const char* to) {
    const std::size_t a = text.find(from), b = a == std::string::npos ? a : text.find(to, a);
    return b == std::string::npos ? std::string{} : text.substr(a, b - a);
}

// DLSS reads its images right where they are tagged: valid until it is evaluated, so Streamline copies none. Frame generation reads
// its two at the present, when the scene's targets are another frame's: those are copied when tagged.
bool lifetimes_hold(const std::string& upscaler, const std::string& generation) {
    return count(upscaler, "sl::ResourceLifecycle::eValidUntilEvaluate") == 15u && count(upscaler, "eOnlyValidNow") == 0u &&
           count(generation, "sl::ResourceLifecycle::eOnlyValidNow") == 2u && count(generation, "eValidUntilEvaluate") == 0u;
}
void what_is_copied() {
    const std::string d3d12 = read(GALAXY_STREAMLINE_D3D12_CPP), vulkan = read(GALAXY_STREAMLINE_VK_CPP);
    const char* const upscaler = "class DlssUpscaler final";
    const std::string ours[2] = {part(d3d12, upscaler, "}  // namespace\n"), part(vulkan, upscaler, "}  // namespace\n")};
    const std::string generation[2] = {part(d3d12, "bool tag_frame_generation(", "\n}\n"), part(vulkan, "void tag_generation_inputs(", "\n}\n")};
    for (unsigned i = 0u; i < 2u; ++i) {
        check(lifetimes_hold(ours[i], generation[i]), i == 0u ? "Direct3D 12: DLSS's images uncopied, frame generation's copied"
                                                              : "Vulkan: DLSS's images uncopied, frame generation's copied");
        // Planted: one image of DLSS's copied again; frame generation's left to change under it.
        const auto swapped = [](std::string text, const std::string& from, const std::string& to) {
            const std::size_t at = text.find(from);
            return at == std::string::npos ? text : text.replace(at, from.size(), to);
        };
        check(!lifetimes_hold(swapped(ours[i], "eValidUntilEvaluate", "eOnlyValidNow"), generation[i]), "a copied image is refused");
        check(!lifetimes_hold(ours[i], swapped(generation[i], "eOnlyValidNow", "eValidUntilEvaluate")), "an uncopied one of frame generation's too");
        check(count(ours[i], "useAutoExposure = sl::Boolean::eFalse") == 1u && count(ours[i], "useAutoExposure") == 1u, "no exposure of DLSS's own");
        check(count(ours[i], "fill_constants(constants, in, camera_)") == 1u, "each upscaler has its own camera's history");
    }
}

// The jitter's places: 32 or more with Ray Reconstruction at every mode, DLSS's own number without it, all different, and spread over the pixel.
void the_jitter_is_long_enough() {
    const unsigned output = 3840u;
    for (const unsigned width : {3840u, 2560u, 2227u, 1920u, 1280u}) {
        const unsigned alone = common::jitter_phases(width, output, false), both = common::jitter_phases(width, output, true);
        const float ratio = static_cast<float>(output) / static_cast<float>(width);
        check(static_cast<float>(alone) >= 8.0f * ratio * ratio && both == std::max(alone, 32u), "phases enough for the size, and 32 at the least with Ray Reconstruction");
        float sum[2] = {};
        for (unsigned i = 0u; i < both; ++i) {
            float x = 0.0f, y = 0.0f;
            common::jitter(i, both, x, y);
            sum[0] += x / static_cast<float>(both);
            sum[1] += y / static_cast<float>(both);
            for (unsigned k = 0u; k < i; ++k) {
                float a = 0.0f, b = 0.0f;
                common::jitter(k, both, a, b);
                check(a != x || b != y, "no place twice in a round");
            }
        }
        check(std::fabs(sum[0]) < 0.04f && std::fabs(sum[1]) < 0.04f, "the places stand about the pixel's middle");
    }
    for (const char* file : {GALAXY_STREAMLINE_D3D12_CPP, GALAXY_STREAMLINE_VK_CPP}) {
        check(count(read(file), "jitter_phases(render_width, output_width, rr_)") == 1u, "each renderer's upscaler says which it is");
    }
}

// The model without rows in a moving sky, on every mode but ultra performance, whose default is one of its kind; both renderers ask for it.
void the_model_draws_no_rows() {
    sl::DLSSOptions options{};
    common::dlss_models(options);
    for (const sl::DLSSPreset preset : {options.dlaaPreset, options.qualityPreset, options.balancedPreset, options.performancePreset, options.ultraQualityPreset}) {
        check(preset == sl::DLSSPreset::ePresetM, "model M");
    }
    check(options.ultraPerformancePreset == sl::DLSSPreset::eDefault, "ultra performance keeps its default");
    for (const char* file : {GALAXY_STREAMLINE_D3D12_CPP, GALAXY_STREAMLINE_VK_CPP}) {
        check(count(read(file), "streamline_common::dlss_models(options_);") == 1u, "each renderer asks for the model");
    }
}

}  // namespace

int main() {
    the_model_draws_no_rows();
    a_moving_camera();
    far_from_the_origin();
    a_cut_starts_over();
    the_camera_is_one_space();
    what_is_copied();
    the_jitter_is_long_enough();
    std::puts(failures == 0 ? "streamline constants tests passed" : "streamline constants tests FAILED");
    return failures == 0 ? 0 : 1;
}
