// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The shaders in the plug-in: nrd_programs.py writes the table and the bytes at the build.
#pragma once

struct NebulaNrdProgramCode {
    const void* bytes;
    unsigned size;
};
struct NebulaNrdProgram {
    const char* source;  // the denoiser's own name for it: file and switches
    unsigned fast;       // of the performance mode
    const char* name;    // ours: NebulaNrdPipeline::name, and the Metal function's
    NebulaNrdProgramCode dxil, spirv;
    unsigned group_x, group_y, reads, writes;
};
extern const NebulaNrdProgram kNebulaNrdPrograms[];
extern const unsigned kNebulaNrdProgramCount;
extern const void* const kNebulaNrdMetalLibrary;  // null in a build that is not for macOS
extern const unsigned long long kNebulaNrdMetalLibrarySize;
