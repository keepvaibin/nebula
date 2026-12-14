// SPDX-License-Identifier: GPL-3.0-only
// The compiled programs of the GPU's list (sky_post_gpu.h gpu_programs), for the back ends. A build has them where its
// shader step ran (runtime/shaders/pbr/compile_pbr_shaders.py; pbr_sources.cmake); one without gives none.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace galaxy::pbr {

// A program by its file and its entry; empty: this build has none. The bytes start at a multiple of four.
std::span<const std::byte> pbr_shader_dxil(std::string_view file, std::string_view entry);
std::span<const std::byte> pbr_shader_spirv(std::string_view file, std::string_view entry);

// Metal: a program's MSL 3.1 (entry main0) and where each register it binds lies in Metal's argument tables: `kind` 'b' a
// buffer, 't' a texture, 's' a sampler, at `index` (the textures of space 1 are one buffer: their handles). The scene's
// registers come first where the program reads the scene. `threads`: a compute program's threadgroup, 0 for the casters'.
struct PbrMslBinding {
    char reg_class;                  // b, t, u or s
    std::uint32_t reg, space;
    char kind;
    std::uint32_t index;
};
struct PbrMsl {
    std::string_view text;
    std::uint32_t threads[3];
    std::span<const PbrMslBinding> bindings;
};
// None: this build has no MSL of it.
std::optional<PbrMsl> pbr_shader_msl(std::string_view file, std::string_view entry);

}  // namespace galaxy::pbr
