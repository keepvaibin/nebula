// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The game's compiled programs (tools/dev/compile_programs.py): named by a generated text's hash, or for a written shader
// NEBULA_PROGRAM_SITE | shader << 1 (a vertex program's | 1 is its widened lines and points' form).

#include <cstddef>
#include <cstdint>
#include <vector>

#include <nebula_frame_list.h>
#include <nebula_game_api.h>

namespace galaxy::render {

// Whether a pipeline's program is a written shader: NEBULA_PROGRAM_SITE and the shader's number. The one place that asks: a model's
// program is the hash of its text, and 7,696 of the disc's 18,925 have that bit too. By the bit alone the walls of the Observatory's
// dome rooms (98aed290959e64ee) were taken for draws of the game's own code, and left out of the traced picture as such.
[[nodiscard]] constexpr bool program_written(std::uint64_t id) noexcept {
    return (id & NEBULA_PROGRAM_SITE) != 0u && (id & ~NEBULA_PROGRAM_SITE) >> 1u < std::uint64_t{NEBULA_SHADER_COUNT};
}

struct ProgramBytes {
    const void* data = nullptr;
    std::size_t size = 0u;
};

enum ProgramVariant : unsigned {
    kProgramBase = 0u,
    kProgramReactive = 1u,  // + the reactive mask
    kProgramLayer = 2u,     // + the reactive mask and the effects layer's targets
    kProgramMotion = 3u,    // + the motion vector
    kProgramSample = 4u,    // an alpha-tested program under MSAA, per sample
    // + the motion vector and the visibility buffer's word (program.hlsli NATIVE_VIS: the draw's item from 1 and its
    // triangle, galaxy/render/rt/vis_buffer.h), the tracer's primary visibility. Its vertex stage is the motion form's
    // with the draw's instance handed on (program.hlsli Place::vis_instance).
    kProgramVis = 5u,
    kProgramVariants = 6u,
    // A Vulkan device without descriptor indexing runs each pixel program in a second form, reading its draw's bound table
    // (program.hlsli NEBULA_BOUND_TABLES): stored beside the others at this offset.
    kProgramBoundOffset = 6u,
    kProgramStored = 12u,
};

// A scene draw's "aux": the targets it writes beside the colour (0 none, 1 the motion, 2 the reactive mask, 3 that and
// the effects layer, 4 the motion target bound and left alone, 5 the motion and the visibility word, 6 the motion and
// visibility targets bound and both left alone, 7 the clear layer's first interface alone: the colour and motion bound
// and left alone, the word into its own target with a depth of its own). 5 and 6 are 1's and 4's forms while the tracer
// reads the raster's visibility buffer (aux_with_vis); 7 is the walk of the clear draws the tracer draws instead
// (RenderCore::rt_water_vis). Every aux is below kAuxForms (the pipeline table's key holds four bits of it).
// 8, 9 and 10 are 1's, 2's and 0's forms in one pass that binds the motion and the mask together, each draw writing only its
// own: a renderer that shares the temporal scene's targets (temporal_targets_shared: Vulkan) never closes the scene's pass
// between a solid and a blended draw. A tiled GPU stores and loads every target of the scene for each such close.
inline constexpr unsigned kAuxForms = 11u;
inline constexpr unsigned kAuxFirstInterface = 7u;
inline constexpr unsigned kAuxSharedMotion = 8u;
inline constexpr unsigned kAuxSharedReactive = 9u;
inline constexpr unsigned kAuxSharedColor = 10u;
[[nodiscard]] constexpr bool aux_shared(unsigned aux) noexcept { return aux >= kAuxSharedMotion && aux <= kAuxSharedColor; }
// scene_aux's form in the shared pass (the effects layer has targets of its own and is never drawn there: 3 writes the mask).
[[nodiscard]] constexpr unsigned aux_with_shared(unsigned aux) noexcept {
    return aux == 1u ? kAuxSharedMotion : aux == 2u || aux == 3u ? kAuxSharedReactive : aux == 0u || aux == 4u ? kAuxSharedColor : aux;
}
// The aux whose targets a draw of `aux` is drawn in: one for the shared pass's three, so neither the pass nor a recorded
// chunk ends between them.
[[nodiscard]] constexpr unsigned aux_bound(unsigned aux) noexcept { return aux_shared(aux) ? kAuxSharedMotion : aux; }
// The vertex stage's motion form (and its stream of last frame's positions): the visibility form's is one too.
[[nodiscard]] constexpr bool aux_motion_form(unsigned aux) noexcept { return aux == 1u || aux == 5u || aux == kAuxFirstInterface || aux == kAuxSharedMotion; }
// The visibility target is bound (the motion pass while the tracer reads the raster's visibility buffer).
[[nodiscard]] constexpr bool aux_vis(unsigned aux) noexcept { return aux == 5u || aux == 6u; }
// The programs' visibility form writes the word (aux 5 and 7).
[[nodiscard]] constexpr bool aux_vis_form(unsigned aux) noexcept { return aux == 5u || aux == kAuxFirstInterface; }
// A motion-pass draw's form with the visibility target bound beside the motion's: 1 writes the word too, 4 leaves it.
[[nodiscard]] constexpr unsigned aux_with_vis(unsigned aux) noexcept { return aux == 1u ? 5u : aux == 4u ? 6u : aux; }
// gpu::DrawRoot::vis_item of a draw whose first frame list item is `item`: item + 1 where the draw names its items (the
// visibility form, a call's instances the next items), else 0; 0 too past what the word's item holds (vis_buffer.hlsl
// kVisItemsMost: such a pixel names nothing, never another item).
inline constexpr std::uint32_t kVisListItemsMost = 1u << 21u;
[[nodiscard]] constexpr std::uint32_t vis_item_of(bool names_items, std::uint32_t item) noexcept {
    return names_items && item < kVisListItemsMost ? item + 1u : 0u;
}
// The colour targets a draw of `aux` binds: the colour, then the motion or the reactive mask, then the layer's two, the
// visibility word or (the shared pass) the reactive mask.
[[nodiscard]] constexpr unsigned aux_targets(unsigned aux) noexcept {
    return aux == 0u ? 1u : aux == 3u ? 4u : aux_vis(aux) || aux == kAuxFirstInterface || aux_shared(aux) ? 3u : 2u;
}

// The form program_bytes returns for pixel programs: true, the bound-table form (a Vulkan device without descriptor
// indexing, set once the device is chosen); false, the bindless form (Direct3D 12, and Vulkan with descriptor indexing).
void program_use_bound_tables(bool bound) noexcept;
[[nodiscard]] bool program_bound_tables() noexcept;

// The programs' form for a draw of `aux` (both stages take it), given whether the pixel program has a sample form and
// both programs a visibility form: aux 5 and 7 the visibility form (the motion form where the programs have none: a mod's
// built before it, the word then not written), 1 and 8 the motion form, 2 and 9 the reactive, 3 the layer; 0, 4, 6 and 10 (the colour
// alone written) the sample form where the scene is multisampled and the program has one, else the base.
[[nodiscard]] constexpr unsigned program_form(unsigned aux, bool sample_form, bool vis_forms) noexcept {
    if (aux_vis_form(aux)) {
        return vis_forms ? kProgramVis : kProgramMotion;
    }
    switch (aux) {
    case 1u:
    case kAuxSharedMotion: return kProgramMotion;
    case 2u:
    case kAuxSharedReactive: return kProgramReactive;
    case 3u: return kProgramLayer;
    default: return sample_form ? kProgramSample : kProgramBase;
    }
}
// program_form by the programs' own forms (the build's table, or a mod's).
[[nodiscard]] unsigned program_variant(std::uint64_t vertex, std::uint64_t pixel, unsigned aux, unsigned samples_log2) noexcept;
// The same without the vertex program (a renderer that draws no visibility buffer: 5 is the motion form).
[[nodiscard]] unsigned program_variant(std::uint64_t pixel, unsigned aux, unsigned samples_log2) noexcept;
// Empty when the build has none. A vertex program has only the base, motion and visibility forms: others read those.
[[nodiscard]] ProgramBytes program_bytes(std::uint64_t id, unsigned variant, bool pixel) noexcept;
// Its text reads the block's world rows.
[[nodiscard]] bool program_reads_world(std::uint64_t vertex) noexcept;
// The texture coordinates a written program's vertex stage reads (its NATIVE_COORDS); 0 for a generated program, whose
// inputs its form names.
[[nodiscard]] std::uint32_t program_coords(std::uint64_t vertex) noexcept;
// It lights at the pixel: a form drawn only under per-pixel or enhanced lighting.
[[nodiscard]] bool program_lit(std::uint64_t pixel) noexcept;

// The file of this build's graphics interface in a mod's shaders folder: "dxil.shaders" or "spirv.shaders".
[[nodiscard]] const char* program_file_name() noexcept;
// SHA-1 of the programs' headers.
[[nodiscard]] const char* program_interface() noexcept;
// The programs' identity: the one the cook wrote (every program's bytes and where it is), else, for a file from before it
// wrote one, a hash of the table of where each program is. Another build's programs have another. 0: no programs.
[[nodiscard]] std::uint64_t program_set_identity() noexcept;

// A dev run's file: with --diagnostics, dev/<name> beside the program, whole, into `into`; false (and `into`
// empty) without --diagnostics or the file. Used for dev/programs.bin (tools/f_stage.sh).
[[nodiscard]] bool dev_shader_file(const char* name, std::vector<unsigned char>& into);

}  // namespace galaxy::render
