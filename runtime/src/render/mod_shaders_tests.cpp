// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Mods' programs (mod_shaders.h): a file loaded before the renderer starts and files loaded while it runs (Dev Mode's
// shader reload), read by the program table from another thread the whole time. What a load adds is found after it;
// what was there stays, with its bytes; the same program in a later file keeps the first's; the cook's flags likewise.
#include "galaxy/render/mod_shaders.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace galaxy::render {
// The program interface this test's files are compiled for (the build's own is program_table.cpp's).
const char* program_interface() noexcept {
    return "0123456789abcdef0123456789abcdef01234567";
}
}  // namespace galaxy::render

namespace {

int s_failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        ++s_failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

struct Program {
    std::uint64_t id;
    std::uint8_t variant;
    bool pixel;
    std::uint32_t word;  // its one word of bytes
};

// A mod's shaders file of `programs`, as mod_shader_build writes it.
void write_shaders(const std::filesystem::path& file, const std::vector<Program>& programs) {
    std::vector<unsigned char> bytes(56u + programs.size() * 32u, 0u);
    std::memcpy(bytes.data(), "NBSHADER", 8);
    const std::uint32_t version = 3u;
    const auto count = static_cast<std::uint32_t>(programs.size());
    std::memcpy(bytes.data() + 8, &version, 4);
    std::memcpy(bytes.data() + 12, &count, 4);
    std::memcpy(bytes.data() + 16, galaxy::render::program_interface(), 40);
    for (std::size_t i = 0; i < programs.size(); ++i) {
        const std::uint64_t offset = bytes.size();
        const std::uint64_t length = 8u;
        bytes.resize(bytes.size() + 8u, 0u);
        std::memcpy(bytes.data() + offset, &programs[i].word, 4);
        unsigned char* const entry = bytes.data() + 56u + i * 32u;
        std::memcpy(entry, &programs[i].id, 8);
        entry[8] = programs[i].variant;
        entry[9] = programs[i].pixel ? 1u : 0u;
        std::memcpy(entry + 16, &offset, 8);
        std::memcpy(entry + 24, &length, 8);
    }
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A shaders file of one program that is `text`, of the text's own length.
void write_text_shader(const std::filesystem::path& file, std::uint64_t id, const std::string& text) {
    write_shaders(file, {{id, 0u, true, 0u}});
    std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
    const std::uint64_t length = text.size();
    out.seekp(56 + 24);
    out.write(reinterpret_cast<const char*>(&length), 8);
    out.seekp(56 + 32);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    std::filesystem::resize_file(file, 56u + 32u + text.size());
}

std::uint32_t word_of(std::uint64_t id, bool pixel) {
    const galaxy::render::ProgramBytes bytes = galaxy::render::mod_program_bytes(id, 0u, pixel);
    if (bytes.data == nullptr || bytes.size < 4u) return 0u;
    std::uint32_t word = 0u;
    std::memcpy(&word, bytes.data, 4);
    return word;
}

}  // namespace

int main() {
    using namespace galaxy::render;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "galaxy_mod_shaders_tests";
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder);

    expect(mod_program_bytes(1u, 0u, true).data == nullptr, "nothing before a load");
    write_shaders(folder / "start.shaders", {{1u, 0u, true, 0x11111111u}, {1u, 0u, false, 0x22222222u}});
    expect(load_mod_shaders(folder / "start.shaders") == ModShadersResult::Loaded, "the start's file loads");
    expect(word_of(1u, true) == 0x11111111u && word_of(1u, false) == 0x22222222u, "its programs are found, each stage");
    expect(mod_program_bytes(2u, 0u, true).data == nullptr, "an unknown program is not");

    // Loads while the program table reads from another thread: what was there is always found with its bytes.
    std::atomic<bool> reading{true};
    std::atomic<int> wrong{0};
    std::thread reader([&] {
        while (reading.load(std::memory_order_relaxed)) {
            if (word_of(1u, true) != 0x11111111u) wrong.fetch_add(1);
            (void)mod_program_flags(1u, true);
        }
    });
    for (std::uint32_t n = 0; n < 200u; ++n) {
        const std::filesystem::path file = folder / ("reload-" + std::to_string(n) + ".shaders");
        // A new program, and program 1 again with other bytes (an older text's hash is the same program).
        write_shaders(file, {{100u + n, 0u, true, 0x30000000u + n}, {1u, 0u, true, 0xBADBADBAu}});
        expect(load_mod_shaders(file) == ModShadersResult::Loaded, "a reload's file loads");
        expect(word_of(100u + n, true) == 0x30000000u + n, "a program loaded while the game runs is found after the load");
    }
    reading.store(false);
    reader.join();
    expect(wrong.load() == 0, "a program already there keeps its bytes through every load, on the reading thread");
    expect(word_of(100u, true) == 0x30000000u && word_of(299u, true) == 0x30000000u + 199u, "every reload's programs stay");

    // A program of any length in bytes: Metal's are source text, taken whole on Apple; SPIR-V and DXIL are words.
    const std::string source = "fragment float4 main0() { return 1; }\n";  // 38 bytes, no multiple of four
    write_text_shader(folder / "text.shaders", 900u, source);
    const ModShadersResult text = load_mod_shaders(folder / "text.shaders");
#if defined(__APPLE__)
    expect(source.size() % 4u != 0u && text == ModShadersResult::Loaded, "a text program of any length loads");
    const ProgramBytes held = mod_program_bytes(900u, 0u, true);
    expect(held.size == source.size() && std::memcmp(held.data, source.data(), source.size()) == 0, "with every byte of it");
#else
    expect(source.size() % 4u != 0u && text == ModShadersResult::Unreadable, "a binary program that is not whole words is refused");
    expect(mod_program_bytes(900u, 0u, true).data == nullptr, "and nothing of its file is used");
#endif

    // The cook's flags: loaded alike, the first of a program staying.
    {
        std::ofstream(folder / "flags.tsv") << "p0000000000000001\t2\t0\nv0000000000000001\t1\t3\nnot a line\n";
        std::ofstream(folder / "flags-2.tsv") << "p0000000000000001\t4\t0\np0000000000000064\t2\t0\n";
    }
    expect(load_mod_program_flags(folder / "flags.tsv"), "the flags load");
    expect(mod_program_flags(1u, true).known && mod_program_flags(1u, true).flags == 2u, "a pixel stage's flags");
    expect(mod_program_flags(1u, false).flags == 1u && mod_program_flags(1u, false).coords == 3u, "a vertex stage's flags and coordinates");
    expect(load_mod_program_flags(folder / "flags-2.tsv"), "a reload's flags load");
    expect(mod_program_flags(1u, true).flags == 2u, "a program's flags stay the first's");
    expect(mod_program_flags(100u, true).known && mod_program_flags(100u, true).flags == 2u, "a reload's new program has its flags");
    expect(word_of(1u, false) == 0x22222222u, "the start's programs are all still there");

    // A compile error as a modder reads it: the first error's file and line, from each compiler's words.
    const std::string dxc = first_compile_error(
        "a program didn't compile:\nlayers/base/assets/Stripes.hlsl:12:5: warning: unused\n"
        "layers/base/assets/Stripes.hlsl:14:9: error: use of undeclared identifier 'colr'\n    return colr;\n");
    expect(dxc == "layers/base/assets/Stripes.hlsl:14: use of undeclared identifier 'colr'", "dxc's first error, not its warning");
    expect(first_compile_error("C:\\x\\program:3:1: error: expected ';'") == "C:\\x\\program:3: expected ';'",
           "dxc's error in the generated part, a drive in the path");
    expect(first_compile_error("ERROR: D:/m/layers/base/assets/Stripes.hlsl:7: 'colr' : undeclared identifier\nERROR: 1 compilation errors.") ==
               "D:/m/layers/base/assets/Stripes.hlsl:7: 'colr' : undeclared identifier",
           "glslang's first error");
    expect(first_compile_error("layers/base/assets/Stripes.hlsl(21,3-9): error X3004: undeclared identifier 'colr'") ==
               "layers/base/assets/Stripes.hlsl:21: undeclared identifier 'colr'",
           "the Direct3D 11 compiler's error");
    expect(first_compile_error("a program took too long to compile") == "a program took too long to compile",
           "words with no place stay as they are");

    std::filesystem::remove_all(folder, error);
    if (s_failures != 0) {
        std::fprintf(stderr, "mod shaders tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::printf("mod shaders tests passed\n");
    return 0;
}
