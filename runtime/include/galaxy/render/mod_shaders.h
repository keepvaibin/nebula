// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Programs a converted mod brings (a .luma's shaders/ folder): the program table asks here for an id it doesn't hold. One file
// per graphics interface, compiled when the mod was converted.
//   Header: "NBSHADER", version u32, count u32, the program interface it was compiled for (40 hexadecimal digits).
//   Entry: program id u64 (its text's hash), variant u8, stage u8 (0 vertex, 1 pixel), 6 reserved, offset u64 from the file's
//   start, size u64.

#include "galaxy/render/compile_within.h"
#include "galaxy/render/program_table.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::render {

enum class ModShadersResult { Loaded, Unreadable, OtherInterface };
// One stage of a shaders file: its bytes are `size` bytes at `offset` of the file.
struct ModShaderEntry {
    std::uint64_t id = 0u;
    std::uint8_t variant = 0u;
    bool pixel = false;
    std::size_t offset = 0u;
    std::size_t size = 0u;
};
// A shaders file's bytes read: every entry, or (anything wrong anywhere) none.
ModShadersResult read_mod_shaders(std::string_view file, std::vector<ModShaderEntry>& entries);
// Loads one file; anything else adds nothing. Before the renderer starts, or while it runs (Dev Mode's shader reload):
// the program table's readers on any thread see the programs before the load or after it, never locked. A program
// already loaded keeps its bytes (the same text in two mods is one program). OtherInterface: compiled for a build whose
// program headers differ: the mod must be converted again.
ModShadersResult load_mod_shaders(const std::filesystem::path& file);
[[nodiscard]] ProgramBytes mod_program_bytes(std::uint64_t id, unsigned variant, bool pixel) noexcept;
// A mod's program has no program_table row: what the table keeps a row for (its flags: 1 reads the world, 2 lit, 4 sums
// the key; a vertex stage's coordinates) comes from the cook's flags.tsv beside the texts (one line a text:
// "<v|p><16 hex digits>\t<flags>\t<coords>"). Loaded with load_mod_shaders, as it is; a line that is not one of those
// is skipped. False when the file is absent or unreadable.
bool load_mod_program_flags(const std::filesystem::path& file);
struct ModProgramFlags {
    bool known = false;  // flags.tsv names the program
    std::uint32_t flags = 0u;
    std::uint32_t coords = 0u;
};
[[nodiscard]] ModProgramFlags mod_program_flags(std::uint64_t id, bool pixel) noexcept;
// What a modder is told of a program that did not compile (Dev Mode's shader reload, the start's build): the compiler's
// first error as "<file>:<line>: <words>", whichever compiler said it (dxc's "<file>:<line>:<column>: error: <words>",
// glslang's "ERROR: <file>:<line>: <words>", the Direct3D 11 compiler's "<file>(<line>,<column>): error X<n>: <words>").
// The file is the mod's own shader's package path where the error is in its code (the cook's #line), else "program",
// the part the game generates. The text as it was when no line is of those forms.
[[nodiscard]] std::string first_compile_error(std::string_view said);
// The forms of a program that this renderer on this device can ever draw with. What a setting can turn on while the game
// runs (a temporal upscaler, ray tracing) is in the set whether it is on or not.
struct ModShaderForms {
    bool bound_pixels = false;  // the pixel stage's bound-table form and not the bindless one (program_table.h)
    bool temporal = true;       // motion, reactive and layer: the renderer has temporal upscaling
    bool vis = true;            // the visibility form: the build has ray tracing
};
// This build's, on the device the renderer chose (program_use_bound_tables): asked once it has started.
[[nodiscard]] ModShaderForms mod_shader_forms() noexcept;
struct ModShaderOptions {
    ModShaderForms forms = mod_shader_forms();
    std::string build;  // the host's words for the Nebula build that compiles (the cooker's identity)
    std::chrono::seconds limit{kModCompileSeconds};
    unsigned workers = 0u;  // 0: mod_compile_workers of this device
};
// What building a mod's missing programs came to.
struct ModShaderBuild {
    unsigned wanted = 0;  // programs with a form that neither the build, `brought` nor `output` held
    unsigned built = 0;   // of those, the ones that now have every form
    unsigned failed = 0;  // programs that lack a form: those of this call and those remembered from an earlier one
    unsigned again = 0;   // of the failed, the ones the next call tries again
    unsigned stages = 0;  // the forms compiled by this call
    bool added = false;   // stages were added to `output` on disk
    std::string problem;  // the first thing that went wrong (a compile error: first_compile_error's form)
};
// Every program in `sources` (the cooker's v<hash>.hlsl and p<hash>.hlsl, and the headers they include) that neither this
// build nor a file of `brought` holds, in the forms of `options`, built into `output` in this format. What `output` holds
// already from the same compiler and build is kept, so a call compiles only what is missing: after an interrupted build,
// a damaged file, or a change of device. What failed is written to `output` with ".record" added: a program the compiler
// refused with a place in its text is not compiled again until its text (its id), the compiler or the build changes; one
// that took longer than the limit is tried at kModShaderTries calls; anything else is tried at every call.
ModShaderBuild build_missing_mod_shaders(const std::filesystem::path& sources, const std::vector<std::filesystem::path>& brought,
                                         const std::filesystem::path& output, const std::function<void(unsigned, unsigned)>& progress,
                                         const ModShaderOptions& options = {});
// How many stages build_missing_mod_shaders would compile now: 0 when `output` is complete. Nothing is written.
[[nodiscard]] unsigned missing_mod_shader_stages(const std::filesystem::path& sources, const std::vector<std::filesystem::path>& brought,
                                                 const std::filesystem::path& output, const ModShaderOptions& options = {});
inline constexpr unsigned kModShaderTries = 3u;
// A define as compile_mod_shader_stage takes one, "NAME" (its value 1) or "NAME=VALUE".
struct ShaderDefine {
    std::string name;
    std::string value;
};
[[nodiscard]] inline ShaderDefine split_define(std::string_view define) {
    const std::size_t equals = define.find('=');
    if (equals == std::string_view::npos) {
        return {std::string(define), "1"};
    }
    return {std::string(define.substr(0u, equals)), std::string(define.substr(equals + 1u))};
}
// What, besides the program interface, decides compile_mod_shader_stage's bytes for the same text: Vulkan's HLSL front
// end and its location rules (vk::kCompilerRevision); 0 for D3D12, whose programs bind by name. Shaders built for
// mods on this device are built again when it changes.
[[nodiscard]] std::uint32_t mod_shader_compiler_revision() noexcept;
// Whether the compiler compile_mod_shader_stage uses is here and runs: "" when it is,
// else what is missing, in English for the developer's log. Direct3D 12: Microsoft's dxc beside the game, its version run
// once per install of it (the files' sizes and times kept in `cache_folder`); Vulkan: its front end is linked in, always
// ""; Metal: "" (a mod's own programs are refused one by one there, not every mod).
[[nodiscard]] std::string mod_shader_compiler_missing(const std::filesystem::path& cache_folder);
// One stage of a program for this build's graphics interface; empty, with the reason, when it can't be. `defines`: "NAME"
// or "NAME=VALUE". `bound_tables`: the bound-table form (program.hlsli NEBULA_BOUND_TABLES), for a device without
// descriptor indexing, stored at the variant + kProgramBoundOffset (Vulkan and Metal; Direct3D 11's programs are that
// form as they are, and Direct3D 12 has none).
std::vector<std::uint8_t> compile_mod_shader_stage(const std::string& source, const std::filesystem::path& includes, bool pixel,
                                                   const std::vector<const char*>& defines, std::string& problem,
                                                   bool bound_tables = false);

}  // namespace galaxy::render
