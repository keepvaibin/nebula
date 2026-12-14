// SPDX-License-Identifier: GPL-3.0-only
// The compiled programs of the GPU's list (sky_post_gpu.h gpu_programs), for the back ends. A build has them where its
// shader step ran (runtime/shaders/pbr/compile_pbr_shaders.py; pbr_sources.cmake); one without gives none.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace galaxy::pbr {

// A program by its file and its entry; empty: this build has none. The bytes start at a multiple of four.
std::span<const std::byte> pbr_shader_dxil(std::string_view file, std::string_view entry);
std::span<const std::byte> pbr_shader_spirv(std::string_view file, std::string_view entry);

}  // namespace galaxy::pbr
