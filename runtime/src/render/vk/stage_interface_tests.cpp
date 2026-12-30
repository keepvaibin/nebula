// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The stage interface of compile_hlsl's modules (shader_compile_vk.h): a pixel stage keeps every varying its HLSL
// declares, read or not, so a vertex stage that writes the same Varyings (the program set's pairs share one struct,
// one vertex program among pixel programs that read different parts of it) has no output the pixel stage does not take:
// the validation layer's WARNING-Shader-OutputNotConsumed. Built-ins stay as the legalization leaves them (an unread
// SampleId would turn on sample shading); a vertex stage still loses an input it does not read (the vertex layout
// fetches all it declares). Every module passes the SPIR-V validator for Vulkan 1.0.
#include "galaxy/render/vk/shader_compile_vk.h"
#include "../core/spirv_outputs.h"

#include <spirv-tools/libspirv.h>

#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using galaxy::render::vk::compile_hlsl;
using galaxy::render::vk::ShaderStage;

int g_failed = 0;
int g_checks = 0;

void expect(bool condition, const std::string& message) {
    ++g_checks;
    if (!condition) {
        ++g_failed;
        std::cerr << "FAILED: " << message << '\n';
    }
}

// One stage variable of a module: on the entry point's interface or not, its location or built-in.
struct Variable {
    std::uint32_t storage = 0;
    std::int64_t location = -1;
    std::int64_t builtin = -1;
    bool listed = false;
};

struct Interface {
    std::map<std::uint32_t, Variable> variables;  // id -> the Input and Output variables
    std::set<std::uint32_t> pointer_types;        // Input pointer types
    std::set<std::uint32_t> referenced;           // every id an instruction other than its definition names

    std::set<std::int64_t> locations(std::uint32_t storage) const {
        std::set<std::int64_t> out;
        for (const auto& [id, v] : variables) {
            if (v.storage == storage && v.listed && v.location >= 0) {
                out.insert(v.location);
            }
        }
        return out;
    }
    bool has_builtin(std::uint32_t storage, std::int64_t builtin) const {
        for (const auto& [id, v] : variables) {
            if (v.storage == storage && v.listed && v.builtin == builtin) {
                return true;
            }
        }
        return false;
    }
    bool every_variable_listed() const {
        for (const auto& [id, v] : variables) {
            if (!v.listed) {
                return false;
            }
        }
        return true;
    }
};

constexpr std::uint32_t kInput = 1;
constexpr std::uint32_t kOutput = 3;
constexpr std::int64_t kBuiltInFragCoord = 15;
constexpr std::int64_t kBuiltInSampleId = 18;
constexpr std::int64_t kBuiltInFrontFacing = 17;

Interface interface_of(const std::vector<std::uint32_t>& spirv) {
    Interface out;
    std::vector<std::uint32_t> listed;
    for (std::size_t at = 5; at < spirv.size();) {
        const std::uint32_t count = spirv[at] >> 16u;
        const std::uint32_t op = spirv[at] & 0xffffu;
        if (count == 0u || at + count > spirv.size()) {
            break;
        }
        if (op == 15u) {  // OpEntryPoint: model, function, name, interface
            std::size_t k = at + 3u;
            while (k < at + count && (spirv[k] >> 24u) != 0u) {
                ++k;
            }
            listed.assign(spirv.begin() + static_cast<std::ptrdiff_t>(k + 1u),
                          spirv.begin() + static_cast<std::ptrdiff_t>(at + count));
        } else if (op == 59u && (spirv[at + 3] == kInput || spirv[at + 3] == kOutput)) {  // OpVariable
            out.variables[spirv[at + 2]].storage = spirv[at + 3];
        } else if (op == 71u && count >= 4u && spirv[at + 2] == 30u) {  // OpDecorate Location
            out.variables[spirv[at + 1]].location = spirv[at + 3];
        } else if (op == 71u && count >= 4u && spirv[at + 2] == 11u) {  // OpDecorate BuiltIn
            out.variables[spirv[at + 1]].builtin = spirv[at + 3];
        } else if (op == 32u && spirv[at + 2] == kInput) {  // OpTypePointer Input
            out.pointer_types.insert(spirv[at + 1]);
        }
        const bool defines = op == 32u || op == 59u;
        for (std::size_t k = at + 1u; k < at + count; ++k) {
            if (!(defines && k == at + (op == 59u ? 2u : 1u))) {
                out.referenced.insert(spirv[k]);
            }
        }
        at += count;
    }
    // Decorations name other ids too (a decorated block); only the stage variables are kept.
    for (auto it = out.variables.begin(); it != out.variables.end();) {
        if (it->second.storage == 0u) {
            it = out.variables.erase(it);
        } else {
            ++it;
        }
    }
    for (const std::uint32_t id : listed) {
        if (const auto it = out.variables.find(id); it != out.variables.end()) {
            it->second.listed = true;
        }
    }
    return out;
}

bool valid(const std::vector<std::uint32_t>& spirv, std::string& message) {
    spv_context context = spvContextCreate(SPV_ENV_VULKAN_1_0);
    spv_diagnostic diagnostic = nullptr;
    const bool ok = spvValidateBinary(context, spirv.data(), spirv.size(), &diagnostic) == SPV_SUCCESS;
    if (!ok && diagnostic != nullptr && diagnostic->error != nullptr) {
        message = diagnostic->error;
    }
    spvDiagnosticDestroy(diagnostic);
    spvContextDestroy(context);
    return ok;
}

std::vector<std::uint32_t> compile(const std::string& source, ShaderStage stage, const char* entry) {
    std::string error;
    std::vector<std::uint32_t> spirv = compile_hlsl(source, stage, entry, {}, error);
    expect(!spirv.empty(), std::string(entry) + " compiles: " + error);
    if (!spirv.empty()) {
        std::string message;
        expect(valid(spirv, message), std::string(entry) + " passes the SPIR-V validator: " + message);
    }
    return spirv;
}

// One Varyings for both stages, as the cook writes a material's two programs (programs.rs varyings): coordinates from
// TEXCOORD0, then the lit three (eye, normal and the light word, a flat uint), a vertex colour.
const char* const kVaryings = R"(
struct Varyings {
    float3 lit_eye : TEXCOORD2;
    float3 lit_nrm : TEXCOORD3;
    nointerpolation uint lit_light : TEXCOORD4;
    float4 pos : SV_Position;
    float4 color : COLOR0;
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD1;
};
)";

// The vertex stage writes all of it; it declares a normal it does not read.
const std::string kVertex = std::string(kVaryings) + R"(
struct VertexIn {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR0;
    float2 uv0 : TEXCOORD0;
};
Varyings vs_main(VertexIn v) {
    Varyings o;
    o.pos = float4(v.position, 1.0);
    o.lit_eye = v.position;
    o.lit_nrm = float3(0.0, 0.0, 1.0);
    o.lit_light = 3u;
    o.color = v.color;
    o.uv0 = v.uv0;
    o.uv1 = v.uv0 * 2.0;
    return o;
}
)";

// The pixel stage of a lit form whose stages read no light (an environment coordinate made from the normal): the two
// coordinates alone. Its sample index and facing are declared and unread.
const std::string kPixelUnread = std::string(kVaryings) + R"(
float4 ps_unread(Varyings i, uint sample_index : SV_SampleIndex, bool front : SV_IsFrontFace) : SV_Target0 {
    return float4(i.uv0, i.uv1);
}
)";

// A pixel stage that reads the light word and the facing (both kept as read).
const std::string kPixelRead = std::string(kVaryings) + R"(
float4 ps_read(Varyings i, bool front : SV_IsFrontFace) : SV_Target0 {
    return float4(i.uv0 * float(i.lit_light), front ? i.lit_eye.x : i.lit_nrm.y, i.color.a);
}
)";

void the_pair_agrees_as_its_hlsl_does() {
    const std::vector<std::uint32_t> vs = compile(kVertex, ShaderStage::Vertex, "vs_main");
    const std::vector<std::uint32_t> unread = compile(kPixelUnread, ShaderStage::Fragment, "ps_unread");
    const std::vector<std::uint32_t> read = compile(kPixelRead, ShaderStage::Fragment, "ps_read");
    if (vs.empty() || unread.empty() || read.empty()) {
        return;
    }
    const Interface v = interface_of(vs);
    const std::set<std::int64_t> written = v.locations(kOutput);
    // COLOR0 0, TEXCOORDn 2 + n (shader_compile_vk.h).
    expect(written == std::set<std::int64_t>{0, 2, 3, 4, 5, 6}, "the vertex stage writes COLOR0 and TEXCOORD0-4");
    for (const auto* pixel : {&unread, &read}) {
        const Interface p = interface_of(*pixel);
        const std::set<std::int64_t> taken = p.locations(kInput);
        expect(taken == written, "every varying the vertex stage writes is one the pixel stage takes (no "
                                 "OutputNotConsumed), and no other");
        expect(p.every_variable_listed(), "every stage variable of the pixel stage is on its interface");
        for (const std::uint32_t type : p.pointer_types) {
            expect(p.referenced.contains(type), "no Input pointer type is left that nothing uses");
        }
    }
    const Interface u = interface_of(unread);
    expect(!u.has_builtin(kInput, kBuiltInSampleId),
           "an unread SV_SampleIndex is not on the interface (no sample shading)");
    expect(!u.has_builtin(kInput, kBuiltInFrontFacing), "an unread SV_IsFrontFace is not on the interface");
    expect(!u.has_builtin(kInput, kBuiltInFragCoord), "an unread SV_Position is not on the interface");
    expect(interface_of(read).has_builtin(kInput, kBuiltInFrontFacing), "a read SV_IsFrontFace is");
}

void a_vertex_stage_still_drops_an_unread_input() {
    const std::vector<std::uint32_t> vs = compile(kVertex, ShaderStage::Vertex, "vs_main");
    if (vs.empty()) {
        return;
    }
    // POSITION 0, COLOR0 4, TEXCOORD0 9; NORMAL (1) is declared and unread.
    expect(interface_of(vs).locations(kInput) == std::set<std::int64_t>{0, 4, 9},
           "the vertex stage takes POSITION, COLOR0 and TEXCOORD0, not its unread NORMAL");
}

// A reactive program in the shared temporal pass (spirv_outputs.h): its mask goes from output 1 to 2, its colour and every
// input stay, an input at location 1 too (a second vertex colour), and the module is still one Vulkan takes.
void the_mask_moves_beside_the_motion() {
    const std::string source = R"(
struct In { float4 pos : SV_Position; float4 color : COLOR0; float4 second : COLOR1; };
struct Out { float4 color : SV_Target0; float mask : SV_Target1; };
Out ps_mask(In i) { Out o; o.color = i.color + i.second; o.mask = i.color.a; return o; }
float4 ps_plain(In i) : SV_Target0 { return i.color + i.second; }
)";
    const std::vector<std::uint32_t> made = compile(source, ShaderStage::Fragment, "ps_mask");
    const std::vector<std::uint32_t> plain = compile(source, ShaderStage::Fragment, "ps_plain");
    if (made.empty() || plain.empty()) {
        return;
    }
    using galaxy::render::core::move_spirv_output;
    const std::vector<std::uint32_t> moved = move_spirv_output(made.data(), made.size(), 1u, 2u);
    const Interface before = interface_of(made), after = interface_of(moved);
    expect(before.locations(kOutput) == std::set<std::int64_t>{0, 1}, "a reactive program writes the colour and output 1");
    expect(after.locations(kOutput) == std::set<std::int64_t>{0, 2}, "in the shared pass its mask is output 2");
    expect(after.locations(kInput) == before.locations(kInput) && before.locations(kInput).contains(1), "its inputs stay");
    std::string message;
    expect(valid(moved, message), "the moved module is valid: " + message);
    expect(move_spirv_output(plain.data(), plain.size(), 1u, 2u) == plain, "a program without a mask is as it was");
    std::vector<std::uint32_t> cut(made.begin(), made.end() - 1);
    expect(move_spirv_output(cut.data(), cut.size(), 1u, 2u).size() == cut.size(), "a cut module is not read past its end");
}

}  // namespace

// A mod program's defines (compile_mod_stage): "NAME" is 1, "NAME=VALUE" its value. Metal's bound-table form passes
// "NEBULA_METAL_TABLE_BIAS=1", which once became "#define NEBULA_METAL_TABLE_BIAS=1 1", no HLSL.
void mod_defines() {
    const std::string source =
        "float4 program_ps() : SV_TARGET0 {\n#if NEBULA_METAL_TABLE_BIAS == 1\n    return float4(SCALE, FLAG, 0, 0);\n#endif\n}\n";
    std::string problem;
    const std::vector<std::uint32_t> spirv = galaxy::render::vk::compile_mod_stage(
        source, {}, true, {"NEBULA_METAL_TABLE_BIAS=1", "SCALE=0.25", "FLAG"}, problem, false);
    expect(!spirv.empty(), "a mod program's NAME=VALUE defines compile: " + problem);
}

int main() {
    mod_defines();
    the_mask_moves_beside_the_motion();
    the_pair_agrees_as_its_hlsl_does();
    a_vertex_stage_still_drops_an_unread_input();
    std::cout << g_checks << " checks, " << g_failed << " failed\n";
    if (g_failed == 0) {
        std::cout << "stage interface tests passed\n";
    }
    return g_failed == 0 ? 0 : 1;
}
