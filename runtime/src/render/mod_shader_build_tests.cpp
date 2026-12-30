// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Building a mod's programs on the player's device (mod_shaders.h build_missing_mod_shaders), with a compiler of the
// test's own: which forms each renderer is given, that a later call compiles only what is missing (a setting or a card
// changed, a build stopped, a file damaged, 2.0.2's state), when a failed program is compiled again, and the compile
// threads' limits (compile_within.h).
#include "galaxy/render/mod_shaders.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__)
#include <pthread.h>
#endif

namespace {

// The test's compiler: what it was asked, and what it answers for a text.
std::mutex s_lock;
std::vector<std::string> s_asked;  // "<v|p> <defines>[ bound]"
std::atomic<unsigned> s_running{0u};
std::atomic<unsigned> s_most{0u};
std::filesystem::path s_watched;  // a file looked for when a text says "look"
std::atomic<bool> s_seen{false};

}  // namespace

namespace galaxy::render {

const char* program_interface() noexcept {
    return "0123456789abcdef0123456789abcdef01234567";
}
const char* program_file_name() noexcept {
    return "test.shaders";
}
bool program_bound_tables() noexcept {
    return false;
}
ProgramBytes program_bytes(std::uint64_t id, unsigned variant, bool pixel) noexcept {
    return mod_program_bytes(id, variant, pixel);
}
std::uint32_t mod_shader_compiler_revision() noexcept {
    return 7u;
}

// The text's words decide: "refuse" (an error at a place), "break" (a failure with no place), "slow" (past any limit
// the test sets), "look" (says whether s_watched is there, after three seconds).
std::vector<std::uint8_t> compile_mod_shader_stage(const std::string& source, const std::filesystem::path&, bool pixel,
                                                   const std::vector<const char*>& defines, std::string& problem, bool bound) {
    const unsigned now = s_running.fetch_add(1u) + 1u;
    for (unsigned most = s_most.load(); most < now && !s_most.compare_exchange_weak(most, now);) {
    }
    std::string asked = pixel ? "p" : "v";
    for (const char* define : defines) {
        asked += std::string(" ") + define;
    }
    asked += bound ? " bound" : "";
    {
        const std::lock_guard<std::mutex> lock(s_lock);
        s_asked.push_back(asked);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(source.find("slow") != std::string::npos ? 1500 : 5));
    if (source.find("look") != std::string::npos) {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        std::error_code error;
        s_seen = std::filesystem::exists(s_watched, error);
    }
    s_running.fetch_sub(1u);
    if (source.find("refuse") != std::string::npos) {
        problem = "a program didn't compile:\nERROR: Luma/a.mod/shaders/x.hlsl:3: 'oops' : undeclared identifier";
        return {};
    }
    if (source.find("break") != std::string::npos) {
        problem = "the shader compiler isn't installed";
        return {};
    }
    return std::vector<std::uint8_t>(8u, 1u);
}

}  // namespace galaxy::render

namespace {

using namespace galaxy::render;
namespace fs = std::filesystem;

int s_failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        ++s_failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

fs::path s_folder;

void write_text(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

std::string name_of(char stage, unsigned id) {
    char name[32];
    std::snprintf(name, sizeof(name), "%c%016x.hlsl", stage, id);
    return name;
}

// A cooked sources folder: one vertex and one pixel program.
fs::path sources_of(const std::string& folder, unsigned id, const std::string& vertex, const std::string& pixel) {
    const fs::path sources = s_folder / folder;
    fs::remove_all(sources);
    fs::create_directories(sources);
    write_text(sources / name_of('v', id), vertex);
    write_text(sources / name_of('p', id), pixel);
    return sources;
}

ModShaderOptions options_of(bool bound, bool temporal, bool vis, const std::string& build = "nebula-1") {
    ModShaderOptions options;
    options.forms = {bound, temporal, vis};
    options.build = build;
    options.limit = std::chrono::seconds(1);
    return options;
}

// The stages a file holds, as "<v|p><variant>".
std::set<std::string> held(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<ModShaderEntry> entries;
    std::set<std::string> out;
    if (read_mod_shaders(bytes, entries) == ModShadersResult::Loaded) {
        for (const ModShaderEntry& entry : entries) {
            out.insert((entry.pixel ? "p" : "v") + std::to_string(entry.variant));
        }
    }
    return out;
}

ModShaderBuild build(const fs::path& sources, const fs::path& output, const ModShaderOptions& options,
                     const std::vector<fs::path>& brought = {}) {
    {
        const std::lock_guard<std::mutex> lock(s_lock);
        s_asked.clear();
    }
    return build_missing_mod_shaders(sources, brought, output, {}, options);
}

using Held = std::set<std::string>;

void forms_of_each_renderer() {
    const fs::path sources = sources_of("forms", 1u, "vertex", "pixel discard");
    const auto made = [&](const char* name, const ModShaderOptions& options) {
        const fs::path output = s_folder / name;
        const ModShaderBuild result = build(sources, output, options);
        expect(result.wanted == 2u && result.built == 2u && result.failed == 0u && result.added && result.stages == s_asked.size(),
               name);
        return held(output);
    };
    expect(made("d3d12", options_of(false, true, true)) == Held{"v0", "v3", "v5", "p0", "p1", "p2", "p3", "p4", "p5"},
           "Direct3D 12 and Vulkan with descriptor indexing: every form once, no bound table");
    expect(s_asked.size() == 9u, "Direct3D 12: nine compiles");
    expect(made("vk-bound", options_of(true, true, true)) ==
               Held{"v0", "v3", "v5", "p6", "p7", "p8", "p9", "p10", "p11"},
           "a device without descriptor indexing: the pixel program's bound-table forms alone");
    expect(made("android", options_of(false, true, false)) == Held{"v0", "v3", "p0", "p1", "p2", "p3", "p4"},
           "Android: no visibility form; the temporal ones are there for an upscaler turned on in play");
    expect(made("d3d11", options_of(true, false, false)) == Held{"v0", "p6", "p10"},
           "Direct3D 11: the base and the alpha-tested sample form");
}

void only_what_is_missing() {
    const fs::path sources = sources_of("later", 2u, "vertex", "pixel");
    const fs::path output = s_folder / "later.shaders";
    build(sources, output, options_of(false, false, false));
    expect(held(output) == Held{"v0", "p0"} && s_asked.size() == 2u, "the first set");
    expect(missing_mod_shader_stages(sources, {}, output, options_of(false, false, false)) == 0u && s_asked.size() == 2u,
           "the same set: nothing is missing");
    build(sources, output, options_of(false, false, false));
    expect(s_asked.empty(), "the same set again: nothing is compiled");
    expect(missing_mod_shader_stages(sources, {}, output, options_of(false, true, true)) == 6u,
           "more turned on: what is missing is counted");
    ModShaderBuild result = build(sources, output, options_of(false, true, true));
    expect(s_asked.size() == 6u && result.added && held(output) == Held{"v0", "v3", "v5", "p0", "p1", "p2", "p3", "p5"},
           "more turned on: only the new forms are compiled, the old kept");
    build(sources, output, options_of(true, true, true));
    expect(s_asked.size() == 5u && held(output).count("p6") == 1u && held(output).count("p0") == 1u,
           "another card (bound tables): the bound forms are built, the others kept");

    fs::resize_file(output, fs::file_size(output) - 5u);
    result = build(sources, output, options_of(false, true, true));
    expect(s_asked.size() == 8u && held(output).count("p5") == 1u, "a damaged file is built again");
    fs::remove(output);
    build(sources, output, options_of(false, true, true));
    expect(s_asked.size() == 8u, "a missing file is built again, though its record is there");
    fs::remove(fs::path(output) += ".record");
    build(sources, output, options_of(false, true, true));
    expect(s_asked.size() == 8u, "2.0.2's file, with no record of what compiled it, is built again");
    result = build(sources, output, options_of(false, true, true, "nebula-2"));
    expect(s_asked.size() == 8u, "another Nebula builds them again");
}

void failures() {
    const fs::path sources = sources_of("bad", 3u, "vertex", "pixel refuse");
    const fs::path output = s_folder / "bad.shaders";
    ModShaderBuild result = build(sources, output, options_of(false, true, false));
    expect(result.wanted == 2u && result.built == 1u && result.failed == 1u && result.again == 0u && result.added,
           "a refused program: the others are built");
    expect(result.problem == "Luma/a.mod/shaders/x.hlsl:3: 'oops' : undeclared identifier", "its first error");
    result = build(sources, output, options_of(false, true, false));
    expect(s_asked.empty() && result.failed == 1u && result.again == 0u && !result.added &&
               result.problem.find("undeclared") != std::string::npos,
           "the next call compiles nothing and says it again");
    build(sources, output, options_of(false, true, false, "nebula-2"));
    expect(std::count_if(s_asked.begin(), s_asked.end(), [](const std::string& a) { return a[0] == 'p'; }) != 0,
           "another Nebula tries it again");
    write_text(sources / name_of('p', 4u), "pixel");
    fs::remove(sources / name_of('p', 3u));
    result = build(sources, output, options_of(false, true, false, "nebula-2"));
    expect(result.built == 1u && result.failed == 0u && held(output).count("p0") == 1u, "the mod's new text is compiled");

    const fs::path other = sources_of("broken", 5u, "vertex", "pixel break");
    const fs::path other_output = s_folder / "broken.shaders";
    for (int start = 0; start < 5; ++start) {
        result = build(other, other_output, options_of(false, false, false));
        expect(result.failed == 1u && result.again == 1u && !s_asked.empty() &&
                   std::any_of(s_asked.begin(), s_asked.end(), [](const std::string& a) { return a == "p"; }),
               "a failure with no place in the text is tried at every call");
    }

    const fs::path slow = sources_of("slow", 6u, "vertex", "pixel slow");
    const fs::path slow_output = s_folder / "slow.shaders";
    unsigned tried = 0u;
    for (unsigned start = 0u; start < kModShaderTries + 2u; ++start) {
        result = build(slow, slow_output, options_of(false, true, false));
        {
            const std::lock_guard<std::mutex> lock(s_lock);  // a compile past the limit still runs
            tried += std::count(s_asked.begin(), s_asked.end(), "p") != 0 ? 1u : 0u;
        }
        expect(result.failed == 1u && result.problem.find("took more than") != std::string::npos, "a slow program is said");
    }
    expect(tried == kModShaderTries && result.again == 0u, "a program past the limit is tried at three calls");
    std::this_thread::sleep_for(std::chrono::seconds(1));  // the compiles past the limit end on their own

    const fs::path blocked = s_folder / "blocked.shaders";
    fs::create_directories(blocked / "in the way");
    result = build(sources, blocked, options_of(false, false, false));
    expect(!result.added && result.failed != 0u && result.again != 0u && result.problem == "the built shaders could not be written",
           "a file that cannot be written is said, and nothing counts as added");
}

void kept_as_it_goes() {
    const fs::path sources = sources_of("stopped", 7u, "vertex", "pixel");
    write_text(sources / name_of('v', 8u), "vertex look");
    fs::remove(sources / name_of('p', 7u));
    write_text(sources / name_of('v', 9u), "vertex look");
    const fs::path output = s_folder / "stopped.shaders";
    s_watched = output;
    s_seen = false;
    ModShaderOptions options = options_of(false, false, false);
    options.limit = std::chrono::seconds(10);
    options.workers = 1u;
    build(sources, output, options);
    expect(s_seen, "a build's programs are on disk while it goes on");
}

void brought_files() {
    const fs::path sources = sources_of("brought", 10u, "vertex", "pixel");
    const fs::path theirs = s_folder / "theirs.shaders";
    build(sources, theirs, options_of(false, true, true));
    const fs::path output = s_folder / "beside.shaders";
    ModShaderBuild result = build(sources, output, options_of(false, true, true), {theirs});
    expect(s_asked.empty() && result.wanted == 0u, "what a mod's own file holds is not compiled");
    result = build(sources, output, options_of(true, false, false), {theirs});
    expect(result.built == 1u && held(output) == Held{"p6"}, "a mod's file without the bound form this device draws with");
}

void threads() {
    expect(mod_compile_workers(8u, 0u, true) == 4u, "a phone: four at most");
    expect(mod_compile_workers(8u, std::uint64_t{1300} << 20u, true) == 3u, "a phone with 1.3 GB free: three");
    expect(mod_compile_workers(8u, std::uint64_t{100} << 20u, true) == 1u, "never none");
    expect(mod_compile_workers(32u, std::uint64_t{64} << 30u, false) == 32u, "a PC: one a processor");
    const fs::path sources = sources_of("many", 11u, "vertex", "pixel");
    for (unsigned id = 12u; id < 20u; ++id) {
        write_text(sources / name_of('v', id), "vertex");
    }
    ModShaderOptions options = options_of(false, false, false);
    options.workers = 2u;
    s_most = 0u;
    build(sources, s_folder / "many.shaders", options);
    expect(s_most == 2u, "no more compiles side by side than asked");

    // A compile past its limit writes into nothing of the caller's, and one that throws is a refusal.
    std::string problem;
    bool slow = false;
    {
        const std::string text(100000u, 'x');
        compile_within(
            [text](std::string& words) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1300));
                words = text;
                return std::vector<std::uint8_t>(text.begin(), text.end());
            },
            problem, std::chrono::seconds(1), &slow);
    }
    expect(slow && problem == "the compiler took more than 1 seconds", "the limit");
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    compile_within([](std::string&) -> std::vector<std::uint8_t> { throw std::bad_alloc(); }, problem, std::chrono::seconds(5),
                   &slow);
    expect(!slow && problem.rfind("the compiler failed", 0) == 0, "a compiler that throws");
#if defined(__linux__) && !defined(__ANDROID__)
    std::size_t stack = 0u;
    compile_within(
        [&stack](std::string&) {
            pthread_attr_t attributes;
            if (pthread_getattr_np(pthread_self(), &attributes) == 0) {
                pthread_attr_getstacksize(&attributes, &stack);
                pthread_attr_destroy(&attributes);
            }
            return std::vector<std::uint8_t>(1u);
        },
        problem, std::chrono::seconds(5));
    expect(stack >= (std::size_t{4} << 20u), "the compile thread's stack is at least 4 MB");
#endif

    expect(split_define("NATIVE_VIS").value == "1" && split_define("NEBULA_METAL_TABLE_BIAS=1").name == "NEBULA_METAL_TABLE_BIAS" &&
               split_define("NEBULA_METAL_TABLE_BIAS=1").value == "1" && split_define("A=b=c").value == "b=c",
           "a define and its value");
}

}  // namespace

int main() {
    std::error_code error;
    s_folder = fs::temp_directory_path() / "galaxy_mod_shader_build_tests";
    fs::remove_all(s_folder, error);
    fs::create_directories(s_folder);
    forms_of_each_renderer();
    only_what_is_missing();
    failures();
    kept_as_it_goes();
    brought_files();
    threads();
    fs::remove_all(s_folder, error);
    if (s_failures != 0) {
        std::fprintf(stderr, "%d failed\n", s_failures);
        return 1;
    }
    std::puts("mod shader build tests passed");
    return 0;
}
