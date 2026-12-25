// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The built-in denoiser's plug-in (tools/nrd_plugin; rt_nrd_abi.h), which the player downloads once: found (galaxy/nrd_library.h says where), loaded and
// kept until the program ends. Only the file whose hash Nebula knows is loaded. Without it nothing is traced that needs the built-in denoiser (rt_denoiser.h).

#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_nrd_abi.h"

#include <cstdint>

namespace galaxy::render::rt {

// Its functions, all of them there.
struct NrdLibrary {
    NebulaNrdAbiVersionFn abi_version = nullptr;
    NebulaNrdCreateFn create = nullptr;
    NebulaNrdDestroyFn destroy = nullptr;
    NebulaNrdGetDescFn get_desc = nullptr;
    NebulaNrdSetCommonFn set_common = nullptr;
    NebulaNrdSetReblurFn set_reblur = nullptr;
    NebulaNrdSetSigmaFn set_sigma = nullptr;
    NebulaNrdGetDispatchesFn get_dispatches = nullptr;
    NebulaNrdGetMetalLibraryFn get_metal_library = nullptr;
};

// The plug-in, looked for and loaded at the first call; null when there is none, or it does not load or speaks another version of the interface (told once).
// One that is downloaded later serves from the next start, whose screen makes its programs (nrd_programs_at_start).
[[nodiscard]] const NrdLibrary* nrd_library();
// The functions of a test's own in the plug-in's place, from now on; null: none installed.
void use_nrd_library(const NrdLibrary* library) noexcept;

// One of a plug-in's programs as this renderer takes it.
[[nodiscard]] ProgramCode nrd_program_code(const NrdLibrary& library, const NebulaNrdDesc& desc, const NebulaNrdPipeline& pipeline);
// Every program a frame may ask for, of the quality mode and of the performance mode, for the start to make with its own passes
// (rt_backend.h g_start_codes): called before a back end's start. None without a plug-in. The picture that shows what the denoiser takes
// (NEBULA_NRD_OUT_VALIDATION) and the five by five search are not among them: they are made if they are ever asked for.
void nrd_programs_at_start();

// A picture's format as the tracer's, and whether it has one.
[[nodiscard]] bool nrd_image_format(std::uint32_t format, ImageFormat& out) noexcept;

}  // namespace galaxy::render::rt
