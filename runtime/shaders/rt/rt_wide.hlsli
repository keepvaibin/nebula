// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Four words on sixteen bytes read as one (RT_WIDE; RT_WIDE3 its first three). Vulkan's compiler makes a raw buffer's Load4 four
// reads of a word each, the driver told of no more than a word's place: the surface pass, the light's and the sun's through water,
// which read whole items, records and rows, took 1.6 to 2.4 times what they take on Direct3D 12. There the same memory is bound a
// second time, as rows of four words. For the tracer's own passes alone: the raster's programs read as they did.
#ifndef NEBULA_RT_WIDE_HLSLI
#define NEBULA_RT_WIDE_HLSLI
#if defined(NEBULA_VULKAN) && !defined(NEBULA_METAL) && !defined(NEBULA_PBR_ENHANCED_SURFACE_HLSLI) && defined(__SHADER_STAGE_COMPUTE) && __SHADER_TARGET_STAGE == __SHADER_STAGE_COMPUTE
#define NEBULA_RT_WIDE 1
StructuredBuffer<uint4> g_items_wide : register(t1);
StructuredBuffer<uint4> g_drops_wide : register(t3);
StructuredBuffer<uint4> g_tiles_wide : register(t4);
StructuredBuffer<uint4> g_rows_wide : register(t29);
StructuredBuffer<uint2> g_sharc_hash_wide : register(t30);
StructuredBuffer<uint4> g_sharc_data_wide : register(t31);
#define RT_WIDE(buffer, at) buffer##_wide[(at) >> 4u]
#define RT_WIDE3(buffer, at) buffer##_wide[(at) >> 4u].xyz
#define RT_SHARC_KEY_AT(slot) g_sharc_hash_wide[slot]
#define RT_SHARC_CELL_AT(slot) g_sharc_data_wide[slot]
#else
#define RT_WIDE(buffer, at) buffer.Load4(at)
#define RT_WIDE3(buffer, at) buffer.Load3(at)
#define RT_SHARC_KEY_AT(slot) g_sharc_hash_read.Load2((slot) * 8u)
#define RT_SHARC_CELL_AT(slot) g_sharc_data_read.Load4((slot) * 16u)
#endif
#endif
