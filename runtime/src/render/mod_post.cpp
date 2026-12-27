// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// draw.post's host side: the registry of mods' post programs, their prelude and entry point (mod_post.h).
#include "galaxy/render/mod_post.h"
#include "galaxy/render/compile_within.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cctype>
#include <mutex>
#include <unordered_map>

namespace galaxy::render {
namespace {

// Before the mod's text. The cooked text uses PostIn, scene, scene_texel, depth, motion and
// post_params (its parameters are #defines onto it) and defines `float4 post(PostIn i)`; it declares no binding.
constexpr const char* kPrelude = R"(// draw.post prelude (host; contract draw 15)
struct PostIn {
    float2 uv;    // 0 to 1, top left 0, at the pixel's centre
    float2 pixel; // pixels, at the pixel's centre
    float2 size;  // the frame's pixels
    float time;   // seconds, the materials' time
};
#if defined(NEBULA_POST_SPIRV)
[[vk::push_constant]] cbuffer NebulaPostBlock {
#else
cbuffer NebulaPostBlock : register(b0) {
#endif
    float2 nebula_post_size;
    float2 nebula_post_inv_size;
    float nebula_post_time;
    uint nebula_post_frame;
    uint nebula_post_flags;
    float nebula_post_reserved0;
    float4 nebula_post_depth_terms;
    float2 nebula_post_motion_scale;
    float2 nebula_post_scene_share;
    float4 post_params[4];
};
#if defined(NEBULA_POST_SPIRV)
[[vk::binding(0, 0)]] Texture2D<float4> nebula_post_frame_in;
[[vk::binding(1, 0)]] Texture2D<float> nebula_post_depth_in;
[[vk::binding(2, 0)]] Texture2D<float2> nebula_post_motion_in;
[[vk::binding(3, 0)]] SamplerState nebula_post_linear;
[[vk::binding(4, 0)]] SamplerState nebula_post_point;
#else
Texture2D<float4> nebula_post_frame_in : register(t0);
Texture2D<float> nebula_post_depth_in : register(t1);
Texture2D<float2> nebula_post_motion_in : register(t2);
SamplerState nebula_post_linear : register(s0);
SamplerState nebula_post_point : register(s1);
#endif
// The frame so far (display-encoded, 0 to 1), with the stage's posts before this one applied. Its picture may be larger
// than the frame (the frame is its first nebula_post_size pixels): every read stays in the frame.
float4 scene(float2 uv) {
    float2 dims;
    nebula_post_frame_in.GetDimensions(dims.x, dims.y);
    return nebula_post_frame_in.SampleLevel(nebula_post_linear, min(uv * nebula_post_size, nebula_post_size - 0.5) / dims,
                                            0.0);
}
// A frame uv in the scene's part of a depth or motion target of `dims` texels, held inside it.
float2 nebula_post_scene_uv(float2 uv, float2 dims) {
    const float2 share = nebula_post_scene_share.x > 0.0 ? nebula_post_scene_share : float2(1.0, 1.0);
    return min(uv * share, share - 0.5 / dims);
}
float4 scene_texel(int2 pixel) {
    const int2 last = int2(nebula_post_size) - int2(1, 1);
    return nebula_post_frame_in.Load(int3(clamp(pixel, int2(0, 0), last), 0));
}
// The distance from the eye along the view axis, game units; the far plane's where nothing was drawn.
float depth(float2 uv) {
    const float far_distance = nebula_post_depth_terms.w;
    if ((nebula_post_flags & 1u) == 0u) {
        return far_distance;
    }
    float2 dims;
    nebula_post_depth_in.GetDimensions(dims.x, dims.y);
    const float d = nebula_post_depth_in.SampleLevel(nebula_post_point, nebula_post_scene_uv(uv, dims), 0.0);
    const float below = d * nebula_post_depth_terms.y + nebula_post_depth_terms.z;
    return below > 0.0 ? min(nebula_post_depth_terms.x / below, far_distance) : far_distance;
}
// Where that surface was the frame before, minus uv (uv units); 0 where the frame has no motion.
float2 motion(float2 uv) {
    if ((nebula_post_flags & 2u) == 0u) {
        return float2(0.0, 0.0);
    }
    float2 dims;
    nebula_post_motion_in.GetDimensions(dims.x, dims.y);
    return nebula_post_motion_in.SampleLevel(nebula_post_point, nebula_post_scene_uv(uv, dims), 0.0) *
           nebula_post_motion_scale;
}
#line 1
)";

// The pass's pictures (draw.post set_texture, 1.1), after kPrelude. Left out for a program that declares one of these
// names itself: a 2.0.0 program compiles as it did.
constexpr const char* kPictures = R"(// The pass's pictures. A slot with none reads 0 and has size 0.
#if defined(NEBULA_POST_SPIRV)
[[vk::binding(5, 0)]] Texture2D<float4> nebula_post_image0;
[[vk::binding(6, 0)]] Texture2D<float4> nebula_post_image1;
[[vk::binding(7, 0)]] Texture2D<float4> nebula_post_image2;
[[vk::binding(8, 0)]] Texture2D<float4> nebula_post_image3;
#else
Texture2D<float4> nebula_post_image0 : register(t3);
Texture2D<float4> nebula_post_image1 : register(t4);
Texture2D<float4> nebula_post_image2 : register(t5);
Texture2D<float4> nebula_post_image3 : register(t6);
#endif
bool nebula_post_has_image(uint slot) { return slot < 4u && (nebula_post_flags & (4u << slot)) != 0u; }
float4 post_image(uint slot, float2 uv) {
    if (!nebula_post_has_image(slot)) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    if (slot == 0u) {
        return nebula_post_image0.SampleLevel(nebula_post_linear, uv, 0.0);
    }
    if (slot == 1u) {
        return nebula_post_image1.SampleLevel(nebula_post_linear, uv, 0.0);
    }
    if (slot == 2u) {
        return nebula_post_image2.SampleLevel(nebula_post_linear, uv, 0.0);
    }
    return nebula_post_image3.SampleLevel(nebula_post_linear, uv, 0.0);
}
float2 post_image_size(uint slot) {
    float2 dims = float2(0.0, 0.0);
    if (!nebula_post_has_image(slot)) {
        return dims;
    }
    if (slot == 0u) {
        nebula_post_image0.GetDimensions(dims.x, dims.y);
    } else if (slot == 1u) {
        nebula_post_image1.GetDimensions(dims.x, dims.y);
    } else if (slot == 2u) {
        nebula_post_image2.GetDimensions(dims.x, dims.y);
    } else {
        nebula_post_image3.GetDimensions(dims.x, dims.y);
    }
    return dims;
}
float4 post_image_texel(uint slot, int2 texel) {
    if (!nebula_post_has_image(slot)) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const int3 at = int3(clamp(texel, int2(0, 0), int2(post_image_size(slot)) - int2(1, 1)), 0);
    if (slot == 0u) {
        return nebula_post_image0.Load(at);
    }
    if (slot == 1u) {
        return nebula_post_image1.Load(at);
    }
    if (slot == 2u) {
        return nebula_post_image2.Load(at);
    }
    return nebula_post_image3.Load(at);
}
#line 1
)";

// After it: the host's entry points. The triangle covers the target whatever the backend's y; uv comes from the
// pixel's position, so it is top-left based on both.
constexpr const char* kEntry = R"(
float4 program_vs(uint id : SV_VertexID) : SV_Position {
    const float2 corner = float2((id << 1u) & 2u, id & 2u);
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}
float4 program_ps(float4 position : SV_Position) : SV_Target0 {
    PostIn i;
    i.pixel = position.xy;
    i.size = nebula_post_size;
    i.uv = position.xy * nebula_post_inv_size;
    i.time = nebula_post_time;
    return float4(post(i).rgb, 1.0);
}
)";

struct Registry {
    std::mutex mutex;
    ModPostCompiler compiler = nullptr;
    ModPostChecker checker = nullptr;
    bool spirv = false;
    std::filesystem::path work;
    std::vector<std::uint8_t> vertex;  // compiled once per compiler
    std::uint32_t next = 1u;
    std::unordered_map<std::uint32_t, std::shared_ptr<const ModPostProgram>> programs;
};

Registry& registry() {
    static Registry r;
    return r;
}

std::atomic<std::uint64_t> g_epoch{0u};
// Whether the frame can give motion: the renderer sets it once a frame, a registration reads it.
std::atomic<bool> g_motion{false};

std::int32_t refuse(char* error, std::uint32_t capacity, const std::string& why, std::int32_t result = kModPostCompile) {
    if (error != nullptr && capacity != 0u) {
        const std::size_t n = std::min<std::size_t>(why.size(), capacity - 1u);
        std::memcpy(error, why.data(), n);
        error[n] = '\0';
    }
    return result;
}

// The first line of a compiler's report that names an error (the whole first line when none does).
std::string first_error(const std::string& problem) {
    std::size_t start = 0u;
    while (start < problem.size()) {
        std::size_t end = problem.find('\n', start);
        if (end == std::string::npos) {
            end = problem.size();
        }
        const std::string line = problem.substr(start, end - start);
        if (line.find("error") != std::string::npos) {
            return line;
        }
        start = end + 1u;
    }
    return problem.substr(0u, problem.find('\n'));
}

}  // namespace

void set_mod_post_compiler(ModPostCompiler compiler, bool spirv) noexcept {
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (r.compiler != compiler || r.spirv != spirv) {
        r.vertex.clear();
    }
    r.compiler = compiler;
    r.spirv = spirv;
}

void set_mod_post_checker(ModPostChecker checker) noexcept {
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    r.checker = checker;
}

void set_mod_post_motion(bool available) noexcept {
    g_motion.store(available, std::memory_order_relaxed);
}

void set_mod_post_work_folder(const std::filesystem::path& folder) {
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    r.work = folder;
}

namespace {

// Whether the text declares one of the pictures' names: one of them right after a word (a type, "struct") that is not
// "return" or "else". A call of them follows an operator or a bracket.
bool declares_picture_name(std::string_view text) {
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    std::string_view last;  // the word before, empty after anything else
    for (std::size_t at = 0; at < text.size();) {
        if (text.compare(at, 2, "//") == 0) {
            at = text.find('\n', at);
        } else if (text.compare(at, 2, "/*") == 0) {
            const std::size_t end = text.find("*/", at + 2);
            at = end == std::string_view::npos ? end : end + 2;
        } else if (word(text[at])) {
            std::size_t end = at;
            while (end < text.size() && word(text[end])) {
                ++end;
            }
            const std::string_view here = text.substr(at, end - at);
            if (!last.empty() && last != "return" && last != "else" &&
                (here.starts_with("post_image") || here.starts_with("nebula_post_image") || here == "nebula_post_has_image")) {
                return true;
            }
            last = here;
            at = end;
        } else {
            if (std::isspace(static_cast<unsigned char>(text[at])) == 0) {
                last = {};
            }
            ++at;
        }
    }
    return false;
}

std::string post_source(std::string_view text, bool spirv, bool pictures) {
    std::string source;
    source.reserve(text.size() + 4096u);
    if (spirv) {
        source += "#define NEBULA_POST_SPIRV 1\n";
    }
    source += kPrelude;
    if (pictures) {
        source += kPictures;
        source += "#line 1\n";
    }
    source.append(text.data(), text.size());
    source += kEntry;
    return source;
}

}  // namespace

std::string mod_post_source(std::string_view text, bool spirv) {
    return post_source(text, spirv, !declares_picture_name(text));
}

std::int32_t mod_post_register(const void* text, std::uint32_t size, std::uint32_t reads, std::uint32_t* out, char* error,
                               std::uint32_t capacity) {
    if (out == nullptr) {
        return refuse(error, capacity, "no place for the program's id");
    }
    *out = 0u;
    if (text == nullptr || size == 0u) {
        return refuse(error, capacity, "the program has no text");
    }
    if ((reads & ~kModPostReadsAll) != 0u) {
        return refuse(error, capacity, "reads has a bit the host does not know");
    }
    if ((reads & kModPostReadsMotion) != 0u && !g_motion.load(std::memory_order_relaxed)) {
        return refuse(error, capacity, "no motion: the frame has no motion vectors (temporal upscaling is off)",
                      kModPostNoMotion);
    }
    ModPostCompiler compiler;
    ModPostChecker checker;
    bool spirv;
    std::filesystem::path work;
    {
        Registry& r = registry();
        const std::lock_guard<std::mutex> lock(r.mutex);
        compiler = r.compiler;
        checker = r.checker;
        spirv = r.spirv;
        work = r.work;
    }
    if (compiler == nullptr) {
        return refuse(error, capacity, "no compiler for post programs on this renderer");
    }
    {
        std::error_code ignored;
        if (work.empty()) {
            work = std::filesystem::temp_directory_path(ignored);
        }
        // The cooked-mods folder exists only once a mod's files were cooked.
        std::filesystem::create_directories(work, ignored);
    }
    auto program = std::make_shared<ModPostProgram>();
    program->reads = reads;
    // The text is the mod's: a NUL inside it would end the compiler's read early, so it is refused.
    const std::string_view body(static_cast<const char*>(text), size);
    if (body.find('\0') != std::string_view::npos) {
        return refuse(error, capacity, "the program's text holds a NUL");
    }
    // The cook's whole check of a screen pass, before any compile (M-162); none installed refuses.
    if (checker == nullptr) {
        return refuse(error, capacity, "no check for post programs");
    }
    {
        std::string why;
        if (!checker(body, why)) {
            return refuse(error, capacity, why);
        }
    }
    const std::string source = mod_post_source(body, spirv);
    std::string problem;
    program->pixel = compile_within([compiler, source, work](std::string& words) { return compiler(source, work, true, words); }, problem);
    if (program->pixel.empty()) {
        // A name the check above does not see (a second name after a comma): without the pictures, as 2.0.0 compiled it.
        const std::string plain = post_source(body, spirv, false);
        std::string unused;
        program->pixel = compile_within([compiler, plain, work](std::string& words) { return compiler(plain, work, true, words); }, unused);
    }
    if (program->pixel.empty()) {
        return refuse(error, capacity, first_error(problem.empty() ? std::string("the compiler gave nothing") : problem));
    }
    Registry& r = registry();
    std::vector<std::uint8_t> vertex;
    {
        const std::lock_guard<std::mutex> lock(r.mutex);
        vertex = r.vertex;
    }
    if (vertex.empty()) {
        // The vertex stage is the host's own and the same for every program: compiled with the first.
        problem.clear();
        vertex = compile_within([compiler, source, work](std::string& words) { return compiler(source, work, false, words); }, problem);
        if (vertex.empty()) {
            return refuse(error, capacity, "the host's vertex stage: " + first_error(problem));
        }
    }
    program->vertex = vertex;
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (r.compiler != compiler) {
        return refuse(error, capacity, "the renderer changed while the program compiled");
    }
    if (r.vertex.empty()) {
        r.vertex = vertex;
    }
    // Ids are never reused in a session, so a list naming a freed program can never draw another one.
    if (r.next == 0u) {
        return refuse(error, capacity, "no program id is left");
    }
    program->id = r.next++;
    r.programs.emplace(program->id, program);
    *out = program->id;
    return kModPostOk;
}

void mod_post_free(std::uint32_t program) {
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (r.programs.erase(program) != 0u) {
        g_epoch.fetch_add(1u, std::memory_order_release);
    }
}

std::shared_ptr<const ModPostProgram> mod_post_program(std::uint32_t program) {
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    const auto it = r.programs.find(program);
    return it == r.programs.end() ? nullptr : it->second;
}

std::uint64_t mod_post_epoch() noexcept {
    return g_epoch.load(std::memory_order_acquire);
}

}  // namespace galaxy::render
