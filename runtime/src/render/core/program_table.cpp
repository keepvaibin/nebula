// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The compiled programs' file, linked into the program. Written by tools/dev/compile_programs.py:
//   "NBPROG05", vertex rows u32, pixel rows u32, the interface (40 hexadecimal digits), padding to 64 bytes;
//   rows sorted by id within each stage: id u64, flags u32, coords u32 (a written vertex program's texture coordinate
//   inputs, 0 for others), then per stored variant (kProgramStored: the variants, then a pixel program's bound-table
//   forms) offset u32 and size u32.
#include "galaxy/render/program_table.h"

#include "galaxy/launch_args.h"
#include "galaxy/platform_paths.h"
#include "galaxy/render/mod_shaders.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#elif defined(__APPLE__)
__asm__(".section __TEXT,__const\n.balign 16\n.globl _nebula_programs_begin\n.private_extern _nebula_programs_begin\n"
        "_nebula_programs_begin:\n.incbin \"" GALAXY_PROGRAM_BLOB "\"\n.text\n");
extern "C" const unsigned char nebula_programs_begin[];
#else
__asm__(".section .rodata\n.balign 16\n.global nebula_programs_begin\nnebula_programs_begin:\n.incbin \"" GALAXY_PROGRAM_BLOB
        "\"\n.previous\n");
extern "C" const unsigned char nebula_programs_begin[];
#endif

namespace galaxy::render {
namespace {

constexpr std::uint32_t kReadsWorld = 1u;
constexpr std::uint32_t kLit = 2u;

struct Row {
    std::uint64_t id;
    std::uint32_t flags;
    std::uint32_t coords;
    struct {
        std::uint32_t offset, size;
    } variants[kProgramStored];
};
static_assert(sizeof(Row) == 16u + 8u * kProgramStored);

struct Blob {
    const unsigned char* bytes = nullptr;
    const Row* vertex = nullptr;
    const Row* pixel = nullptr;
    std::uint32_t vertex_count = 0u, pixel_count = 0u;
    char interface_text[41]{};
    std::uint64_t identity = 0u;  // program_set_identity
};

// A dev run's programs: dev/programs.bin beside the program, kept for the run.
std::vector<unsigned char> g_dev_programs;

// A programs file of `size` bytes (0: not known) whose counts and every program's place lie inside it.
bool fits(const unsigned char* bytes, std::size_t size) noexcept {
    if (size == 0u) {
        return true;
    }
    if (size < 64u) {
        return false;
    }
    std::uint32_t vertex_count = 0u, pixel_count = 0u;
    std::memcpy(&vertex_count, bytes + 8u, 4u);
    std::memcpy(&pixel_count, bytes + 12u, 4u);
    const std::uint64_t rows = std::uint64_t{vertex_count} + pixel_count;
    if (rows > (size - 64u) / sizeof(Row)) {
        return false;
    }
    for (std::uint64_t r = 0; r < rows; ++r) {
        Row row;
        std::memcpy(&row, bytes + 64u + r * sizeof(Row), sizeof(Row));
        for (const auto& variant : row.variants) {
            if (variant.offset > size || variant.size > size - variant.offset) {
                return false;
            }
        }
    }
    return true;
}

Blob open_blob() noexcept {
    Blob blob;
    try {
        if (dev_shader_file("programs.bin", g_dev_programs)) {
            if (g_dev_programs.size() >= 64u && std::memcmp(g_dev_programs.data(), "NBPROG05", 8u) == 0 &&
                fits(g_dev_programs.data(), g_dev_programs.size())) {
                blob.bytes = g_dev_programs.data();
                std::fprintf(stderr, "[dev-shaders] programs from dev/programs.bin (%zu bytes, interface %.40s)\n",
                             g_dev_programs.size(), reinterpret_cast<const char*>(g_dev_programs.data() + 16u));
            } else {
                std::fprintf(stderr, "[dev-shaders] dev/programs.bin refused (not a programs file, or its counts or places "
                                     "run past its end): the linked ones\n");
            }
        }
    } catch (const std::exception&) {
        blob.bytes = nullptr;
    }
    if (blob.bytes == nullptr) {  // the linked programs
#if defined(_WIN32)
    const HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    if (resource == nullptr) {
        return blob;
    }
    blob.bytes = static_cast<const unsigned char*>(LockResource(LoadResource(module, resource)));
    if (blob.bytes != nullptr && !fits(blob.bytes, SizeofResource(module, resource))) {
        std::fprintf(stderr, "[programs] the linked programs' counts or places run past their end: none loaded\n");
        blob.bytes = nullptr;
        return blob;
    }
#else
    blob.bytes = nebula_programs_begin;
#endif
    }
    if (blob.bytes == nullptr || std::memcmp(blob.bytes, "NBPROG05", 8u) != 0) {
        blob.bytes = nullptr;
        return blob;
    }
    std::memcpy(&blob.vertex_count, blob.bytes + 8u, 4u);
    std::memcpy(&blob.pixel_count, blob.bytes + 12u, 4u);
    std::memcpy(blob.interface_text, blob.bytes + 16u, 40u);
    blob.vertex = reinterpret_cast<const Row*>(blob.bytes + 64u);
    blob.pixel = blob.vertex + blob.vertex_count;
    std::memcpy(&blob.identity, blob.bytes + 56u, 8u);
    if (blob.identity == 0u) {
        // A file from before the cook wrote one: the header and the rows (where every program is, and how long).
        const std::size_t size = 64u + (std::size_t{blob.vertex_count} + blob.pixel_count) * sizeof(Row);
        std::uint64_t hash = 14695981039346656037ull;
        for (std::size_t i = 0; i < size; ++i) {
            hash = (hash ^ blob.bytes[i]) * 1099511628211ull;
        }
        blob.identity = hash != 0u ? hash : 1u;
    }
    return blob;
}

const Blob& blob() noexcept {
    static const Blob opened = open_blob();
    return opened;
}

const Row* find(std::uint64_t id, bool pixel) noexcept {
    const Blob& b = blob();
    const Row* first = pixel ? b.pixel : b.vertex;
    const Row* last = first + (pixel ? b.pixel_count : b.vertex_count);
    const Row* at = std::lower_bound(first, last, id, [](const Row& row, std::uint64_t value) { return row.id < value; });
    return at != last && at->id == id ? at : nullptr;
}

std::atomic<bool> g_bound_tables{false};

bool exists(std::uint64_t id, unsigned variant, bool pixel) noexcept {
    return program_bytes(id, variant, pixel).size != 0u;
}

}  // namespace

void program_use_bound_tables(bool bound) noexcept {
    g_bound_tables.store(bound, std::memory_order_relaxed);
}

bool program_bound_tables() noexcept {
    return g_bound_tables.load(std::memory_order_relaxed);
}

ProgramBytes program_bytes(std::uint64_t id, unsigned variant, bool pixel) noexcept {
    if (variant >= kProgramVariants) {
        return {};
    }
    // A vertex stage of the pixel-only forms is the base form's.
    if (!pixel && (variant == kProgramReactive || variant == kProgramLayer || variant == kProgramSample)) {
        variant = kProgramBase;
    }
    // A vertex stage reads no texture: one form serves both.
    if (pixel && g_bound_tables.load(std::memory_order_relaxed)) {
        variant += kProgramBoundOffset;
    }
    const Row* row = find(id, pixel);
    if (row == nullptr) {
        return mod_program_bytes(id, variant, pixel);
    }
    if (row->variants[variant].size == 0u) {
        return {};
    }
    return {blob().bytes + row->variants[variant].offset, row->variants[variant].size};
}

unsigned program_variant(std::uint64_t vertex, std::uint64_t pixel, unsigned aux, unsigned samples_log2) noexcept {
    // The visibility form where both stages have one (their structures carry the instance between them).
    const bool vis = aux_vis_form(aux) && exists(vertex, kProgramVis, false) && exists(pixel, kProgramVis, true);
    const bool sample = program_form(aux, true, vis) == kProgramSample && samples_log2 != 0u && exists(pixel, kProgramSample, true);
    return program_form(aux, sample, vis);
}

unsigned program_variant(std::uint64_t pixel, unsigned aux, unsigned samples_log2) noexcept {
    // Without the vertex program the visibility form cannot be checked: the motion form's.
    const bool sample = program_form(aux, true, false) == kProgramSample && samples_log2 != 0u && exists(pixel, kProgramSample, true);
    return program_form(aux, sample, false);
}

namespace {

// A program with no row is a mod's: its flags are the cook's (mod_program_flags, flags.tsv). One the cook never named
// reads the world (the safe choice) and is otherwise plain.
std::uint32_t flags_of(std::uint64_t id, bool pixel) noexcept {
    const Row* row = find(id, pixel);
    if (row != nullptr) {
        return row->flags;
    }
    const ModProgramFlags mod = mod_program_flags(id, pixel);
    return mod.known ? mod.flags : pixel ? 0u : kReadsWorld;
}

}  // namespace

bool program_reads_world(std::uint64_t vertex) noexcept {
    return (flags_of(vertex, false) & kReadsWorld) != 0u;
}

std::uint32_t program_coords(std::uint64_t vertex) noexcept {
    const Row* row = find(vertex, false);
    return row != nullptr ? row->coords : mod_program_flags(vertex, false).coords;
}

bool program_lit(std::uint64_t pixel) noexcept {
    return (flags_of(pixel, true) & kLit) != 0u;
}


const char* program_file_name() noexcept {
#if defined(NEBULA_GPU_VULKAN)
    return "spirv.shaders";
#elif defined(NEBULA_GPU_METAL)
    return "msl.shaders";
#elif defined(NEBULA_GPU_D3D11)
    return "dxbc.shaders";
#else
    return "dxil.shaders";
#endif
}

const char* program_interface() noexcept {
    return blob().interface_text;
}

std::uint64_t program_set_identity() noexcept {
    return blob().identity;
}

bool dev_shader_file(const char* name, std::vector<unsigned char>& into) {
    into.clear();
    if (::galaxy::launch_args().diagnostics == 0u && ::galaxy::launch_args().rt_diagnostics == 0u) {
        return false;
    }
    const std::filesystem::path folder = ::galaxy::program_directory();
    std::FILE* const file = folder.empty() ? nullptr : ::galaxy::open_path(folder / "dev" / name, "rb");
    if (file == nullptr) {
        return false;
    }
    unsigned char chunk[65536];
    for (std::size_t got = 0; (got = std::fread(chunk, 1u, sizeof(chunk), file)) != 0u;) {
        into.insert(into.end(), chunk, chunk + got);
    }
    std::fclose(file);
    return !into.empty();
}

}  // namespace galaxy::render
