// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// nebula_nrd_test LIBRARY: loads the denoiser plug-in as the game does and goes through a description and a few frames of
// each kind of instance. No graphics device is needed: what the renderer would record is checked, not run.
#include "galaxy/render/rt/rt_nrd_abi.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

int failures = 0;

void check(bool right, const std::string& what) {
    if (!right) {
        std::printf("WRONG: %s\n", what.c_str());
        ++failures;
    }
}

struct Library {
    NebulaNrdAbiVersionFn abi_version;
    NebulaNrdCreateFn create;
    NebulaNrdDestroyFn destroy;
    NebulaNrdGetDescFn get_desc;
    NebulaNrdSetCommonFn set_common;
    NebulaNrdSetReblurFn set_reblur;
    NebulaNrdSetSigmaFn set_sigma;
    NebulaNrdGetDispatchesFn get_dispatches;
    NebulaNrdGetMetalLibraryFn get_metal_library;
};

#if defined(_WIN32)
void* open_library(const char* path) { return LoadLibraryA(path); }
void* symbol(void* library, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
}
#else
void* open_library(const char* path) {
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) {
        std::printf("%s\n", dlerror());
    }
    return library;
}
void* symbol(void* library, const char* name) { return dlsym(library, name); }
#endif

template <typename Function>
void find(void* library, const char* name, Function& function) {
    void* found = symbol(library, name);
    check(found != nullptr, std::string("no function ") + name);
    std::memcpy(&function, &found, sizeof found);
}

NebulaNrdCommonSettings common_settings(std::uint32_t width, std::uint32_t height, std::uint32_t frame) {
    NebulaNrdCommonSettings s = {};
    s.struct_size = sizeof s;
    const float near_plane = 10.0f, tangent = std::tan(0.4f);
    s.view_to_clip[0] = static_cast<float>(height) / static_cast<float>(width) / tangent;
    s.view_to_clip[5] = 1.0f / tangent;
    s.view_to_clip[11] = -1.0f;  // right-handed, the far end at 0 and infinitely far
    s.view_to_clip[14] = near_plane;
    s.world_to_view[0] = s.world_to_view[5] = s.world_to_view[10] = s.world_to_view[15] = 1.0f;
    std::memcpy(s.view_to_clip_before, s.view_to_clip, sizeof s.view_to_clip);
    std::memcpy(s.world_to_view_before, s.world_to_view, sizeof s.world_to_view);
    s.motion_scale[0] = 1.0f / static_cast<float>(width);
    s.motion_scale[1] = 1.0f / static_cast<float>(height);
    s.size[0] = s.used[0] = s.used_before[0] = width;
    s.size[1] = s.used[1] = s.used_before[1] = height;
    s.milliseconds = 16.7f;
    s.range = 50000.0f;
    s.frame = frame;
    s.has_confidence = 1u;
    return s;
}

NebulaNrdReblurSettings reblur_settings() {
    NebulaNrdReblurSettings s = {};
    s.struct_size = sizeof s;
    s.hit_distance[0] = 300.0f;
    s.hit_distance[1] = 0.1f;
    s.hit_distance[2] = 20.0f;
    s.max_frames = 30u;
    s.max_fast_frames = 6u;
    s.max_stabilized_frames = 30u;
    s.history_fix_frames = 3u;
    s.diffuse_prepass_radius = 30.0f;
    s.specular_prepass_radius = 50.0f;
    s.min_blur_radius = 1.0f;
    s.max_blur_radius = 30.0f;
    s.anti_firefly = 1u;
    s.min_material_diffuse = s.min_material_specular = 4.0f;
    return s;
}

NebulaNrdSigmaSettings sigma_settings() {
    NebulaNrdSigmaSettings s = {};
    s.struct_size = sizeof s;
    s.to_light[1] = 1.0f;
    s.max_stabilized_frames = 5u;
    return s;
}

bool is_dxil(const NebulaNrdCode& code) {
    return code.bytes != nullptr && code.size > 200u && std::memcmp(code.bytes, "DXBC", 4u) == 0 &&
           std::memcmp(static_cast<const char*>(code.bytes) + 4, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16u) != 0;  // signed
}
bool is_spirv(const NebulaNrdCode& code) {
    const std::uint32_t magic = 0x07230203u;
    return code.bytes != nullptr && code.size > 200u && code.size % 4u == 0u && std::memcmp(code.bytes, &magic, 4u) == 0;
}

struct Names {
    std::set<std::string> pipelines;
};

Names check_desc(const Library& nrd, NebulaNrdInstance* instance, const char* kind) {
    Names names;
    const std::string at = std::string(kind) + ": ";
    NebulaNrdDesc desc = {};
    check(nrd.get_desc(instance, &desc) == NEBULA_NRD_BAD_ARGUMENT, at + "a description without its size is taken");
    desc.struct_size = sizeof desc;
    check(nrd.get_desc(instance, &desc) == NEBULA_NRD_OK, at + "no description");
    check(desc.entry_point != nullptr && std::strcmp(desc.entry_point, "main") == 0, at + "entry point");
    check(desc.pipeline_count == 19u, at + "pipelines: " + std::to_string(desc.pipeline_count));
    check(desc.permanent_count == 14u, at + "kept pictures: " + std::to_string(desc.permanent_count));
    check(desc.transient_count >= 8u && desc.transient_count <= 16u, at + "a frame's pictures: " + std::to_string(desc.transient_count));
    check(desc.constants_max >= 256u && desc.constants_max <= 1024u, at + "constants: " + std::to_string(desc.constants_max));
    check(desc.picture_space != desc.constants_sampler_space, at + "one space for all");
    std::set<std::string> functions;
    for (std::uint32_t i = 0u; i < desc.pipeline_count; ++i) {
        const NebulaNrdPipeline& p = desc.pipelines[i];
        const std::string name = p.name != nullptr ? p.name : "(none)";
        check(p.name != nullptr && names.pipelines.insert(name).second, at + "two pipelines named " + name);
#if defined(_WIN32)
        check(is_dxil(p.dxil), at + "no signed DXIL for " + name);
#else
        check(p.dxil.bytes == nullptr, at + "DXIL where none is used");
#endif
#if defined(__APPLE__)
        check(p.metal_function != nullptr && functions.insert(p.metal_function).second, at + "no Metal function for " + name);
#else
        check(is_spirv(p.spirv), at + "no SPIR-V for " + name);
        check(p.metal_function == nullptr, at + "a Metal function where there is no library");
#endif
        check(p.writes >= 1u && p.writes <= 8u && p.reads <= 32u && p.group_x >= 1u && p.group_y >= 1u, at + "numbers of " + name);
    }
    for (std::uint32_t i = 0u; i < desc.permanent_count + desc.transient_count; ++i) {
        const NebulaNrdPoolPicture& p = i < desc.permanent_count ? desc.permanent[i] : desc.transient[i - desc.permanent_count];
        check(p.format > NEBULA_NRD_FORMAT_UNKNOWN && p.format <= NEBULA_NRD_FORMAT_R11G11B10_SFLOAT, at + "a picture's format");
        check(p.downsample == 1u || p.downsample == 16u, at + "a picture's size");
    }
    return names;
}

// One frame's passes of `denoisers`: every place is filled, and what a pass reads was written before (or is an input).
std::vector<std::string> check_dispatches(const Library& nrd, NebulaNrdInstance* instance, std::uint32_t denoisers,
                                          const std::string& at, std::set<std::uint32_t>& written) {
    NebulaNrdDesc desc = {};
    desc.struct_size = sizeof desc;
    nrd.get_desc(instance, &desc);
    const NebulaNrdDispatch* list = nullptr;
    std::uint32_t count = 0u;
    check(nrd.get_dispatches(instance, denoisers, &list, &count) == NEBULA_NRD_OK && list != nullptr, at + "no passes");
    std::vector<std::string> names;
    for (std::uint32_t i = 0u; i < count; ++i) {
        const NebulaNrdDispatch& d = list[i];
        check(d.pipeline < desc.pipeline_count, at + "a pass without a pipeline");
        if (d.pipeline >= desc.pipeline_count) {
            continue;
        }
        const NebulaNrdPipeline& p = desc.pipelines[d.pipeline];
        names.push_back(p.name);
        check(d.picture_count == p.reads + p.writes, at + p.name + ": other pictures than its pipeline");
        check(d.groups_x >= 1u && d.groups_y >= 1u, at + p.name + ": no groups");
        check(d.constants != nullptr && d.constants_size > 0u && d.constants_size <= desc.constants_max, at + p.name + ": constants");
        if (d.same_constants != 0u) {
            check(i > 0u && list[i - 1u].constants_size == d.constants_size &&
                      std::memcmp(list[i - 1u].constants, d.constants, d.constants_size) == 0,
                  at + p.name + ": other constants than the pass before");
        }
        for (std::uint32_t r = 0u; r < d.picture_count; ++r) {
            const NebulaNrdBinding& b = d.pictures[r];
            check(b.picture > NEBULA_NRD_PICTURE_UNKNOWN && b.picture <= NEBULA_NRD_TRANSIENT, at + p.name + ": an unknown picture");
            check(b.picture != NEBULA_NRD_PERMANENT || b.index < desc.permanent_count, at + p.name + ": a kept picture's number");
            check(b.picture != NEBULA_NRD_TRANSIENT || b.index < desc.transient_count, at + p.name + ": a picture's number");
            const std::uint32_t key = b.picture * 256u + b.index;
            if (r >= p.reads) {
                written.insert(key);
            } else if (b.picture == NEBULA_NRD_PERMANENT || b.picture == NEBULA_NRD_TRANSIENT || b.picture == NEBULA_NRD_OUT_DIFFUSE ||
                       b.picture == NEBULA_NRD_OUT_SPECULAR || b.picture == NEBULA_NRD_OUT_SHADOW) {
                check(written.count(key) != 0u, at + p.name + " reads picture " + std::to_string(key) + " that nothing wrote");
            }
        }
    }
    return names;
}

bool has(const std::vector<std::string>& names, const char* name) {
    for (const std::string& one : names) {
        if (one == name) {
            return true;
        }
    }
    return false;
}

void check_kind(const Library& nrd, const char* kind, std::uint32_t flags, std::set<std::string>& all_names) {
    constexpr std::uint32_t kWidth = 1281u, kHeight = 721u;
    const std::string at = std::string(kind) + ": ";
    const bool fast = (flags & NEBULA_NRD_PERFORMANCE_MODE) != 0u;
    NebulaNrdInstance* instance = nullptr;
    check(nrd.create(kWidth, kHeight, flags, &instance) == NEBULA_NRD_OK && instance != nullptr, at + "not created");
    if (instance == nullptr) {
        return;
    }
    const Names names = check_desc(nrd, instance, kind);
    check((names.pipelines.count("light_blur_fast") == 1u) == fast && (names.pipelines.count("light_blur") == 1u) != fast,
          at + "the other mode's programs");
    all_names.insert(names.pipelines.begin(), names.pipelines.end());

    const NebulaNrdDispatch* list = nullptr;
    std::uint32_t count = 0u;
    check(nrd.get_dispatches(instance, NEBULA_NRD_LIGHT, &list, &count) == NEBULA_NRD_BAD_ARGUMENT, at + "passes without settings");
    NebulaNrdReblurSettings light = reblur_settings();
    NebulaNrdSigmaSettings sun = sigma_settings();
    check(nrd.set_reblur(instance, &light) == NEBULA_NRD_OK, at + "the light's settings");
    check(nrd.set_sigma(instance, &sun) == NEBULA_NRD_OK, at + "the sun's settings");
    std::set<std::uint32_t> written;
    for (std::uint32_t frame = 0u; frame < 4u; ++frame) {
        NebulaNrdCommonSettings common = common_settings(kWidth, kHeight, frame);
        common.restart = frame == 0u ? 2u : 0u;
        common.validation = frame == 3u ? 1u : 0u;
        check(nrd.set_common(instance, &common) == NEBULA_NRD_OK, at + "the frame's settings");
        // In two calls, as the renderer asks for them.
        const auto shadow = check_dispatches(nrd, instance, NEBULA_NRD_SUN, at + "sun: ", written);
        const auto lit = check_dispatches(nrd, instance, NEBULA_NRD_LIGHT, at + "light: ", written);
        check(has(shadow, "clear_float") == (frame == 0u) && has(lit, "clear_float") == (frame == 0u), at + "clearing");
        check(has(shadow, "sun_blur") && has(shadow, "sun_steady") && !has(shadow, "light_tiles"), at + "the sun's passes");
        check(has(lit, fast ? "light_time_fast" : "light_time") && !has(lit, "sun_blur"), at + "the light's passes");
        check(has(lit, "light_validation") == (frame == 3u), at + "the validation pass");
    }
    light.reconstruct = 1u;
    check(nrd.set_reblur(instance, &light) == NEBULA_NRD_OK, at + "hit distances from neighbours");
    const auto from_neighbours = check_dispatches(nrd, instance, NEBULA_NRD_LIGHT | NEBULA_NRD_SUN, at + "both: ", written);
    check(has(from_neighbours, fast ? "light_distance_3x3_fast" : "light_distance_3x3") && has(from_neighbours, "sun_blur"),
          at + "both in one call");
    light.reconstruct = 0u;
    light.checkerboard = 1u;
    check(nrd.set_reblur(instance, &light) == ((flags & NEBULA_NRD_CHECKERBOARD) != 0u ? NEBULA_NRD_OK : NEBULA_NRD_BAD_ARGUMENT),
          at + "packed pictures");

    // What a caller gets wrong is refused.
    NebulaNrdCommonSettings wrong = common_settings(kWidth, kHeight, 9u);
    wrong.struct_size -= 4u;
    check(nrd.set_common(instance, &wrong) == NEBULA_NRD_BAD_ARGUMENT, at + "another version's settings are taken");
    wrong = common_settings(kWidth, kHeight, 9u);
    wrong.used[0] = kWidth + 1u;
    check(nrd.set_common(instance, &wrong) == NEBULA_NRD_BAD_ARGUMENT, at + "more than the picture is taken");
    wrong = common_settings(kWidth, kHeight, 9u);
    wrong.jitter[0] = 0.7f;
    check(nrd.set_common(instance, &wrong) == NEBULA_NRD_BAD_ARGUMENT, at + "too wide a jitter is taken");
    light = reblur_settings();
    light.hit_distance[0] = 0.0f;
    check(nrd.set_reblur(instance, &light) == NEBULA_NRD_BAD_ARGUMENT, at + "no hit distance is taken");
    nrd.destroy(instance);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("nebula_nrd_test LIBRARY\n");
        return 2;
    }
    void* library = open_library(argv[1]);
    if (library == nullptr) {
        std::printf("WRONG: %s does not load\n", argv[1]);
        return 1;
    }
    Library nrd = {};
    find(library, "nebula_nrd_abi_version", nrd.abi_version);
    find(library, "nebula_nrd_create", nrd.create);
    find(library, "nebula_nrd_destroy", nrd.destroy);
    find(library, "nebula_nrd_get_desc", nrd.get_desc);
    find(library, "nebula_nrd_set_common", nrd.set_common);
    find(library, "nebula_nrd_set_reblur", nrd.set_reblur);
    find(library, "nebula_nrd_set_sigma", nrd.set_sigma);
    find(library, "nebula_nrd_get_dispatches", nrd.get_dispatches);
    find(library, "nebula_nrd_get_metal_library", nrd.get_metal_library);
    if (failures != 0) {
        return 1;
    }
    check(nrd.abi_version() == NEBULA_NRD_ABI_VERSION, "another version of the interface");
    NebulaNrdInstance* none = nullptr;
    check(nrd.create(0u, 720u, 0u, &none) == NEBULA_NRD_BAD_ARGUMENT && none == nullptr, "an empty picture is taken");
    check(nrd.create(1280u, 720u, 64u, &none) == NEBULA_NRD_BAD_ARGUMENT && none == nullptr, "an unknown flag is taken");
    nrd.destroy(nullptr);
    std::set<std::string> names;
    check_kind(nrd, "quality", NEBULA_NRD_CHECKERBOARD, names);
    check_kind(nrd, "performance", NEBULA_NRD_PERFORMANCE_MODE, names);
    const void* metal = nullptr;
    std::uint64_t metal_size = 0u;
#if defined(__APPLE__)
    check(nrd.get_metal_library(&metal, &metal_size) == NEBULA_NRD_OK && metal != nullptr && metal_size > 10000u &&
              std::memcmp(metal, "MTLB", 4u) == 0,
          "no Metal library");
    // The library's function list holds each name as text.
    const std::string text(static_cast<const char*>(metal), static_cast<std::size_t>(metal_size));
    for (const std::string& name : names) {
        check(text.find(name + '\0') != std::string::npos, "no " + name + " in the Metal library");
    }
#else
    check(nrd.get_metal_library(&metal, &metal_size) == NEBULA_NRD_UNSUPPORTED && metal == nullptr, "a Metal library");
#endif
    std::printf("%s: %zu programs, %d wrong\n", argv[1], names.size(), failures);
    return failures == 0 ? 0 : 1;
}
