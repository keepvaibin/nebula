// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Where a pass of the tracer finds each register of rt_bindings.hlsli in Metal's argument tables (rt_mtl_backend.mm binds
// them there; the SPIR-V to MSL step places the translated shaders' resources at the same numbers). Plain constants, no
// Objective-C, so a test on any machine reads them (rt_bindings_tests.cpp checks them against rt_backend.h).
// A buffer index is below 31 and a texture index below 128 (Metal's limits on what traces rays); buffers and textures are numbered apart.

#include <cstdint>

namespace galaxy::render::rt::mtl_index {

// Buffers.
inline constexpr std::uint32_t kBufferScene = 0u;          // t0, the top-level structure
inline constexpr std::uint32_t kBufferRenderer = 1u;       // t1-t4 at 1-4
inline constexpr std::uint32_t kBufferMesh = 5u;           // t21-t29 at 5-13
inline constexpr std::uint32_t kBufferCounters = 14u;      // u8
inline constexpr std::uint32_t kBufferWritten = 15u;       // u9
inline constexpr std::uint32_t kBufferFrame = 16u;         // b0
inline constexpr std::uint32_t kBufferPass = 17u;          // b1
inline constexpr std::uint32_t kBufferTextureArray = 18u;  // set 1 (t0 in space1): every texture, an argument buffer
inline constexpr std::uint32_t kBufferProbeOut = 19u;      // u0 where it is a buffer (the measuring pass)
inline constexpr std::uint32_t kBufferSharcHashRead = 20u;   // t30
inline constexpr std::uint32_t kBufferSharcDataRead = 21u;   // t31
inline constexpr std::uint32_t kBufferSharcHashWrite = 22u;  // u10
inline constexpr std::uint32_t kBufferSharcDataWrite = 23u;  // u11
// Textures.
inline constexpr std::uint32_t kTextureRenderer = 0u;  // t5-t8 at 0-3
inline constexpr std::uint32_t kTextureRead = 4u;      // t9-t20 at 4-15
inline constexpr std::uint32_t kTextureWritten = 16u;  // u0-u7 at 16-23
inline constexpr std::uint32_t kTextureSea = 24u;      // t32-t35 at 24-27
inline constexpr std::uint32_t kTextureMore = 28u;     // t36-t42 at 28-34
// s0 is a sampler of the text's own (linear, repeating): nothing binds it.

}  // namespace galaxy::render::rt::mtl_index
