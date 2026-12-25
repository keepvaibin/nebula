// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The plain C interface between Nebula and its denoiser plug-in (nebula_nrd.dll, libnebula_nrd.so, libnebula_nrd.dylib).
// The plug-in is built outside this repository (tools/nrd_plugin) and downloaded by the player. This header names only
// Nebula's own types: none of it comes from the denoiser's SDK, and the plug-in's shim translates.
//
// The plug-in records nothing itself. It hands over programs, pictures and, each frame, a list of dispatches; the renderer
// (rt::Backend) makes the programs and the pictures and records the list. Everything returned stays the plug-in's: a
// description until the instance is destroyed, a dispatch list until the next nebula_nrd_get_dispatches of that instance.
// An instance is used from one thread at a time.
#ifndef GALAXY_RENDER_RT_RT_NRD_ABI_H
#define GALAXY_RENDER_RT_RT_NRD_ABI_H

#include <stdint.h>

#define NEBULA_NRD_ABI_VERSION 1u

#if defined(_WIN32)
#define NEBULA_NRD_CALL __cdecl
#if defined(NEBULA_NRD_BUILD)
#define NEBULA_NRD_EXPORT __declspec(dllexport)
#else
#define NEBULA_NRD_EXPORT
#endif
#else
#define NEBULA_NRD_CALL
#if defined(NEBULA_NRD_BUILD)
#define NEBULA_NRD_EXPORT __attribute__((visibility("default")))
#else
#define NEBULA_NRD_EXPORT
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NebulaNrdInstance NebulaNrdInstance;

typedef enum NebulaNrdResult {
    NEBULA_NRD_OK = 0,
    NEBULA_NRD_BAD_ARGUMENT = 1,
    NEBULA_NRD_UNSUPPORTED = 2,
    NEBULA_NRD_FAILED = 3
} NebulaNrdResult;

// nebula_nrd_create: `flags`.
#define NEBULA_NRD_PERFORMANCE_MODE 1u  // the faster build of the light's denoiser (Medium and Low); fixed for an instance
#define NEBULA_NRD_CHECKERBOARD 2u      // noisy pictures may come packed in the left half (NebulaNrdReblurSettings::checkerboard)

// The two denoisers an instance holds, for nebula_nrd_get_dispatches. They may be asked for in one call or in two (the sun's
// shadow is ready before the light).
#define NEBULA_NRD_LIGHT 1u  // diffuse and specular light
#define NEBULA_NRD_SUN 2u    // the sun's shadow with its colour

typedef enum NebulaNrdFormat {
    NEBULA_NRD_FORMAT_UNKNOWN = 0,  // a format this interface has no name for: the renderer refuses the instance
    NEBULA_NRD_FORMAT_R8_UNORM,
    NEBULA_NRD_FORMAT_R8_UINT,
    NEBULA_NRD_FORMAT_RG8_UNORM,
    NEBULA_NRD_FORMAT_RG8_UINT,
    NEBULA_NRD_FORMAT_RGBA8_UNORM,
    NEBULA_NRD_FORMAT_RGBA8_UINT,
    NEBULA_NRD_FORMAT_R16_UNORM,
    NEBULA_NRD_FORMAT_R16_UINT,
    NEBULA_NRD_FORMAT_R16_SFLOAT,
    NEBULA_NRD_FORMAT_RG16_UNORM,
    NEBULA_NRD_FORMAT_RG16_UINT,
    NEBULA_NRD_FORMAT_RG16_SFLOAT,
    NEBULA_NRD_FORMAT_RGBA16_UNORM,
    NEBULA_NRD_FORMAT_RGBA16_UINT,
    NEBULA_NRD_FORMAT_RGBA16_SFLOAT,
    NEBULA_NRD_FORMAT_R32_UINT,
    NEBULA_NRD_FORMAT_R32_SFLOAT,
    NEBULA_NRD_FORMAT_RG32_UINT,
    NEBULA_NRD_FORMAT_RG32_SFLOAT,
    NEBULA_NRD_FORMAT_RGBA32_UINT,
    NEBULA_NRD_FORMAT_RGBA32_SFLOAT,
    NEBULA_NRD_FORMAT_R10G10B10A2_UNORM,
    NEBULA_NRD_FORMAT_R10G10B10A2_UINT,
    NEBULA_NRD_FORMAT_R11G11B10_SFLOAT
} NebulaNrdFormat;

// A picture a dispatch reads or writes.
typedef enum NebulaNrdPicture {
    NEBULA_NRD_PICTURE_UNKNOWN = 0,
    NEBULA_NRD_IN_MOTION,             // to the place a frame ago (NebulaNrdCommonSettings::motion_scale)
    NEBULA_NRD_IN_NORMAL_ROUGHNESS,   // R10G10B10A2_UNORM: octahedral world normal, linear roughness, two bits of material
    NEBULA_NRD_IN_VIEW_Z,             // R32_SFLOAT: the eye-space z with its sign
    NEBULA_NRD_IN_DIFFUSE_CONFIDENCE,
    NEBULA_NRD_IN_SPECULAR_CONFIDENCE,
    NEBULA_NRD_IN_DIFFUSE,            // RGBA16_SFLOAT: light and normalized hit distance
    NEBULA_NRD_IN_SPECULAR,
    NEBULA_NRD_IN_PENUMBRA,           // R16_SFLOAT
    NEBULA_NRD_IN_TRANSLUCENCY,       // RGBA8_UNORM or wider
    NEBULA_NRD_OUT_DIFFUSE,
    NEBULA_NRD_OUT_SPECULAR,
    NEBULA_NRD_OUT_SHADOW,            // the sun's shadow with its colour; it is also the shadow's history
    NEBULA_NRD_OUT_VALIDATION,        // RGBA8_UNORM; only with NebulaNrdCommonSettings::validation
    NEBULA_NRD_PERMANENT,             // NebulaNrdDesc::permanent[index], kept between frames
    NEBULA_NRD_TRANSIENT              // NebulaNrdDesc::transient[index], one frame's
} NebulaNrdPicture;

typedef struct NebulaNrdPoolPicture {
    uint32_t format;      // NebulaNrdFormat
    uint32_t downsample;  // its size is the instance's divided by this, rounded up
} NebulaNrdPoolPicture;

typedef struct NebulaNrdCode {
    const void* bytes;  // null when this build of the plug-in has none for that renderer
    uint64_t size;
} NebulaNrdCode;

typedef struct NebulaNrdPipeline {
    const char* name;            // unique in the plug-in and the same in every build of one shader: the key of a pipeline cache
    NebulaNrdCode dxil;          // Direct3D 12
    NebulaNrdCode spirv;         // Vulkan
    const char* metal_function;  // Metal: the function's name in nebula_nrd_get_metal_library
    uint32_t reads;              // pictures read, bound at texture registers from read_register on
    uint32_t writes;             // pictures written, bound at storage registers from write_register on
    uint32_t has_constants;
    uint32_t group_x, group_y;   // threads a group (Metal needs them at the dispatch)
} NebulaNrdPipeline;

typedef struct NebulaNrdDesc {
    uint32_t struct_size;  // set by the caller to sizeof(NebulaNrdDesc)
    const char* entry_point;  // of dxil and spirv
    const NebulaNrdPipeline* pipelines;
    uint32_t pipeline_count;
    const NebulaNrdPoolPicture* permanent;
    uint32_t permanent_count;
    const NebulaNrdPoolPicture* transient;
    uint32_t transient_count;
    uint32_t constants_max;  // bytes of the largest dispatch's constants

    // Direct3D 12: registers and spaces. Samplers: nearest clamp at sampler_register, linear clamp at sampler_register + 1.
    uint32_t constants_register, sampler_register, read_register, write_register;
    uint32_t constants_sampler_space, picture_space;
    // Vulkan: what is added to those registers for a binding number, and the two sets (equal to the two spaces).
    uint32_t spirv_sampler_offset, spirv_read_offset, spirv_constants_offset, spirv_write_offset;
    // Metal: buffer index of the constants, first texture index of what is read and of what is written, first sampler index.
    uint32_t metal_constants_buffer, metal_read_texture, metal_write_texture, metal_sampler;
} NebulaNrdDesc;

// Matrices: column vectors, column-major, without the picture's jitter. Lengths in the game's own units.
typedef struct NebulaNrdCommonSettings {
    uint32_t struct_size;
    float view_to_clip[16];
    float view_to_clip_before[16];
    float world_to_view[16];
    float world_to_view_before[16];
    float motion_scale[3];  // a picture's motion times this is the way to its place a frame ago, in parts of the picture
    float jitter[2];        // pixels, -0.5 to 0.5
    float jitter_before[2];
    uint32_t size[2];       // of the pictures (nebula_nrd_create)
    uint32_t used[2];       // the part of them drawn this frame, and the frame before
    uint32_t used_before[2];
    float milliseconds;     // since the frame before
    float range;            // what lies farther is not denoised (the sky)
    float disocclusion;     // 0: the plug-in's own
    uint32_t frame;
    uint32_t restart;       // 0 goes on, 1 forgets the history, 2 forgets it and clears the pictures (a cut, a new size)
    uint32_t has_confidence;
    uint32_t validation;    // OUT_VALIDATION is written
} NebulaNrdCommonSettings;

typedef struct NebulaNrdReblurSettings {
    uint32_t struct_size;
    float hit_distance[3];         // A, B, C of the normalized hit distance, A in the game's units
    uint32_t max_frames;           // kept at most
    uint32_t max_fast_frames;
    uint32_t max_stabilized_frames;
    uint32_t history_fix_frames;
    float diffuse_prepass_radius;  // pixels
    float specular_prepass_radius;
    float min_blur_radius;
    float max_blur_radius;
    float antilag_sigma;           // 0: the plug-in's own, here and below
    float antilag_sensitivity;
    float lobe_angle_fraction;
    float roughness_fraction;
    float plane_distance;
    float firefly_scale;
    uint32_t anti_firefly;
    uint32_t checkerboard;         // 0 off; 1 or 2: which half of the squares has the diffuse light on even frames
    uint32_t reconstruct;          // hit distances from neighbours: 0 off, 1 three by three, 2 five by five
    float min_material_diffuse;    // materials below it count as one
    float min_material_specular;
} NebulaNrdReblurSettings;

typedef struct NebulaNrdSigmaSettings {
    uint32_t struct_size;
    float to_light[3];             // world direction to the sun, one unit long
    float plane_distance;          // 0: the plug-in's own
    uint32_t max_stabilized_frames;
} NebulaNrdSigmaSettings;

typedef struct NebulaNrdBinding {
    uint32_t picture;  // NebulaNrdPicture
    uint32_t index;    // of a PERMANENT or TRANSIENT one
} NebulaNrdBinding;

typedef struct NebulaNrdDispatch {
    const char* name;
    uint32_t pipeline;                // NebulaNrdDesc::pipelines
    const NebulaNrdBinding* pictures; // first those read, then those written, in register order
    uint32_t picture_count;
    const void* constants;
    uint32_t constants_size;
    uint32_t same_constants;          // the bytes are those of the dispatch before
    uint32_t groups_x, groups_y;
} NebulaNrdDispatch;

NEBULA_NRD_EXPORT uint32_t NEBULA_NRD_CALL nebula_nrd_abi_version(void);
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_create(uint32_t width, uint32_t height, uint32_t flags,
                                                            NebulaNrdInstance** out);
NEBULA_NRD_EXPORT void NEBULA_NRD_CALL nebula_nrd_destroy(NebulaNrdInstance* instance);
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_get_desc(const NebulaNrdInstance* instance, NebulaNrdDesc* out);
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_set_common(NebulaNrdInstance* instance,
                                                                const NebulaNrdCommonSettings* settings);
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_set_reblur(NebulaNrdInstance* instance,
                                                                const NebulaNrdReblurSettings* settings);
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_set_sigma(NebulaNrdInstance* instance,
                                                               const NebulaNrdSigmaSettings* settings);
// `denoisers`: NEBULA_NRD_LIGHT, NEBULA_NRD_SUN or both.
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_get_dispatches(NebulaNrdInstance* instance, uint32_t denoisers,
                                                                    const NebulaNrdDispatch** out, uint32_t* out_count);
// macOS: one library with every pipeline's function, made at the plug-in's build. Elsewhere NEBULA_NRD_UNSUPPORTED.
NEBULA_NRD_EXPORT int32_t NEBULA_NRD_CALL nebula_nrd_get_metal_library(const void** bytes, uint64_t* size);

typedef uint32_t(NEBULA_NRD_CALL* NebulaNrdAbiVersionFn)(void);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdCreateFn)(uint32_t, uint32_t, uint32_t, NebulaNrdInstance**);
typedef void(NEBULA_NRD_CALL* NebulaNrdDestroyFn)(NebulaNrdInstance*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdGetDescFn)(const NebulaNrdInstance*, NebulaNrdDesc*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdSetCommonFn)(NebulaNrdInstance*, const NebulaNrdCommonSettings*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdSetReblurFn)(NebulaNrdInstance*, const NebulaNrdReblurSettings*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdSetSigmaFn)(NebulaNrdInstance*, const NebulaNrdSigmaSettings*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdGetDispatchesFn)(NebulaNrdInstance*, uint32_t, const NebulaNrdDispatch**, uint32_t*);
typedef int32_t(NEBULA_NRD_CALL* NebulaNrdGetMetalLibraryFn)(const void**, uint64_t*);

#ifdef __cplusplus
}
#endif

#endif
