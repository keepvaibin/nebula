// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The programs' file for the Metal renderer: tools/dev/compile_programs.py's SPIR-V file with every stage turned to
// MSL text (runtime/src/render/mtl/shader_msl.cpp). The same header and rows (core/program_table.cpp reads either);
// a stage's bytes are its MSL and a terminating zero.
//
//   programs_msl <programs_spirv.bin> <programs_msl.bin> macos|ios
#include "galaxy/render/mtl/shader_msl.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <string_view>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kHeader = 64u;
constexpr unsigned kStored = 12u;       // kProgramStored: six forms (the sixth the vis form) and their bound forms
constexpr unsigned kBoundOffset = 6u;   // kProgramBoundOffset: a pixel program's bound-table forms, 6 to 11
constexpr std::size_t kRow = 16u + 8u * kStored;

std::uint32_t word(const std::vector<unsigned char>& bytes, std::size_t at) {
    std::uint32_t value = 0u;
    std::memcpy(&value, bytes.data() + at, 4u);
    return value;
}

struct Stage {
    std::uint32_t offset = 0u, size = 0u;
    bool pixel = false, bound = false;
    std::string msl, error;
    std::uint32_t placed = 0u;
    unsigned material_pixel = 0u;  // MaterialPixel blocks found at their index (the check's own count)
    bool table_bias = false;       // a bound-table stage that reads its maps' own biases at buffer 5 (TABLE_BIAS)
};

// What every converted stage must hold (WP-A1, WP-A7): the draw's blocks at shader_msl.h's indices, the rewrite of a
// projective sample applied, and the arrays of every texture and sampler without a length. A break here is a build that
// stops, never a program that reads its material's rows from another buffer or links on one GPU only.
// The stages' SPIR-V carries no names (shader_compile_vk.cpp strip_debug_names), so a block is known by its own
// decorations: a uniform or storage block of set 0 at binding n (b0 View, b1 MaterialVertex, b2 MaterialPixel, t16 to
// t18 at 3 to 5) belongs at buffer n, the push constants (b3, Draw) at kBufferDraw. SPIRV-Cross names an unnamed
// variable _<id>: its parameter is `... _<id> [[buffer(<n>)]]`.
struct Block {
    std::uint32_t id = 0u;
    std::uint32_t index = 0u;  // the Metal buffer it belongs at
};

std::vector<Block> stage_blocks(const unsigned char* bytes, std::size_t size) {
    constexpr std::uint32_t kOpVariable = 59u, kOpDecorate = 71u;
    constexpr std::uint32_t kDecorationBinding = 33u, kDecorationDescriptorSet = 34u;
    constexpr std::uint32_t kUniform = 2u, kPushConstant = 9u, kStorageBuffer = 12u;
    const std::size_t count = size / 4u;
    const auto at = [&](std::size_t i) {
        std::uint32_t value = 0u;
        std::memcpy(&value, bytes + i * 4u, 4u);
        return value;
    };
    std::map<std::uint32_t, std::uint32_t> bindings, sets, classes;
    for (std::size_t i = 5u; i < count;) {
        const std::uint32_t head = at(i);
        const std::uint32_t words = head >> 16u, op = head & 0xFFFFu;
        if (words == 0u || i + words > count) {
            break;
        }
        if (op == kOpDecorate && words >= 4u && at(i + 2u) == kDecorationBinding) {
            bindings[at(i + 1u)] = at(i + 3u);
        } else if (op == kOpDecorate && words >= 4u && at(i + 2u) == kDecorationDescriptorSet) {
            sets[at(i + 1u)] = at(i + 3u);
        } else if (op == kOpVariable && words >= 4u) {
            classes[at(i + 2u)] = at(i + 3u);
        }
        i += words;
    }
    std::vector<Block> blocks;
    for (const auto& [id, storage] : classes) {
        if (storage == kPushConstant) {
            blocks.push_back(Block{id, galaxy::render::mtl::kBufferDraw});
        } else if ((storage == kUniform || storage == kStorageBuffer) && bindings.contains(id) &&
                   (!sets.contains(id) || sets[id] == 0u) && bindings[id] <= galaxy::render::mtl::kBufferTextureLists) {
            blocks.push_back(Block{id, bindings[id]});  // set 0's binding n is buffer n (shader_msl.cpp)
        }
    }
    return blocks;
}

std::string check_stage(Stage& stage, const unsigned char* spirv) {
    const std::string& text = stage.msl;
    for (const Block& block : stage_blocks(spirv, stage.size)) {
        // A block the stage never reads is not declared: nothing to check.
        const std::string declared = " _" + std::to_string(block.id) + " [[buffer(";
        const std::size_t at = text.find(declared);
        if (at == std::string::npos) {
            continue;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(std::strtoul(text.c_str() + at + declared.size(), nullptr, 10));
        if (index != block.index) {
            return "the block _" + std::to_string(block.id) + " is at buffer " + std::to_string(index) + ", not " +
                   std::to_string(block.index);
        }
        if (stage.pixel && block.index == galaxy::render::mtl::kBufferPixelRows) {
            ++stage.material_pixel;
        }
    }
    // shader_msl.cpp without_fused_projection: no `in.m_N.xy / float2(in.m_N.z|w)` is left for Apple's compiler to fuse.
    for (std::size_t at = text.find(".xy / float2(in.m_"); at != std::string::npos; at = text.find(".xy / float2(in.m_", at + 1u)) {
        std::size_t begin = at;
        while (begin > 0u && std::isdigit(static_cast<unsigned char>(text[begin - 1u]))) {
            --begin;
        }
        // The same interpolant's z or w after the divide: what the rewrite turns into a reciprocal multiply.
        const std::string name = text.substr(begin, at - begin);
        const std::string operand = "in.m_" + name + ".";
        const std::size_t after = at + std::string_view(".xy / float2(").size();
        const bool interpolant = begin >= 5u && text.compare(begin - 5u, 5u, "in.m_") == 0;
        if (interpolant && !name.empty() && text.compare(after, operand.size(), operand) == 0 && after + operand.size() < text.size() &&
            (text[after + operand.size()] == 'z' || text[after + operand.size()] == 'w')) {
            return "a projective sample is left as a divide (the reciprocal rewrite did not apply)";
        }
    }
    // program.hlsli TABLE_BIAS (P-391): in the bound-table form a sample with a level bias adds the map's own, read from
    // the sampler table's biases at t18 (buffer 5), for a Metal device whose samplers add none.
    if (stage.pixel && stage.bound && text.find("bias(") != std::string::npos) {
        if (text.find(" [[buffer(" + std::to_string(galaxy::render::mtl::kBufferTextureLists) + ")]]") == std::string::npos) {
            return "a sample with a level bias reads no map biases at buffer 5 (program.hlsli TABLE_BIAS)";
        }
        stage.table_bias = true;
    }
    // shader_msl.cpp with_runtime_arrays: the array form reads every texture and sampler through arrays without a length.
    if (stage.pixel && !stage.bound &&
        (text.find("array<texture2d<float>, 1>") != std::string::npos || text.find("array<sampler, 1>") != std::string::npos)) {
        return "an array of every texture or sampler has the length 1 (the runtime-array patch did not apply)";
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: programs_msl <programs_spirv.bin> <programs_msl.bin> macos|ios\n");
        return 2;
    }
    const bool ios = std::strcmp(argv[3], "ios") == 0;
    std::ifstream input(argv[1], std::ios::binary);
    std::vector<unsigned char> in((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (in.size() < kHeader || std::memcmp(in.data(), "NBPROG05", 8u) != 0) {
        std::fprintf(stderr, "%s is not a programs file\n", argv[1]);
        return 1;
    }
    const std::uint32_t vertex_rows = word(in, 8u), pixel_rows = word(in, 12u);
    const std::size_t rows = std::size_t{vertex_rows} + pixel_rows;
    if (in.size() < kHeader + rows * kRow) {
        std::fprintf(stderr, "%s is cut short\n", argv[1]);
        return 1;
    }
    // Each distinct stage once: a pixel stage in its bound-table form is another module than the same text's array form.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> index;
    std::vector<Stage> stages;
    for (std::size_t row = 0; row < rows; ++row) {
        const bool pixel = row >= vertex_rows;
        for (unsigned variant = 0; variant < kStored; ++variant) {
            const std::size_t at = kHeader + row * kRow + 16u + variant * 8u;
            const std::uint32_t offset = word(in, at), size = word(in, at + 4u);
            if (size == 0u) {
                continue;
            }
            if (std::size_t{offset} + size > in.size() || (size & 3u) != 0u) {
                std::fprintf(stderr, "row %zu variant %u lies outside the file\n", row, variant);
                return 1;
            }
            if (index.emplace(std::make_pair(offset, size), stages.size()).second) {
                Stage stage;
                stage.offset = offset;
                stage.size = size;
                stage.pixel = pixel;
                stage.bound = pixel && variant >= kBoundOffset;
                stages.push_back(std::move(stage));
            }
        }
    }

    std::atomic<std::size_t> next{0u};
    const unsigned workers = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> threads;
    for (unsigned worker = 0; worker < workers; ++worker) {
        threads.emplace_back([&] {
            for (std::size_t at = next.fetch_add(1u); at < stages.size(); at = next.fetch_add(1u)) {
                Stage& stage = stages[at];
                std::vector<std::uint32_t> spirv(stage.size / 4u);
                std::memcpy(spirv.data(), in.data() + stage.offset, stage.size);
                galaxy::render::mtl::MslOptions options;
                options.ios = ios;
                options.bound_tables = stage.bound;
                stage.msl = galaxy::render::mtl::spirv_to_msl(
                    spirv, stage.pixel ? galaxy::render::mtl::MslStage::Fragment : galaxy::render::mtl::MslStage::Vertex,
                    options, stage.error);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    std::size_t failed = 0u;
    for (const Stage& stage : stages) {
        if (stage.msl.empty()) {
            if (failed++ < 20u) {
                std::fprintf(stderr, "FAILED %s stage at %u (%s): %s\n", stage.pixel ? "pixel" : "vertex", stage.offset,
                             stage.bound ? "bound tables" : "arrays", stage.error.c_str());
            }
        }
    }
    if (failed != 0u) {
        std::fprintf(stderr, "%zu of %zu stages failed\n", failed, stages.size());
        return 1;
    }
    std::size_t refused = 0u, material_pixel = 0u, pixel_stages = 0u, table_bias = 0u;
    for (Stage& stage : stages) {
        const std::string why = check_stage(stage, in.data() + stage.offset);
        material_pixel += stage.material_pixel;
        pixel_stages += stage.pixel ? 1u : 0u;
        table_bias += stage.table_bias ? 1u : 0u;
        if (!why.empty() && refused++ < 20u) {
            std::fprintf(stderr, "REFUSED %s stage at %u (%s): %s\n", stage.pixel ? "pixel" : "vertex", stage.offset,
                         stage.bound ? "bound tables" : "arrays", why.c_str());
        }
    }
    // The check has to have seen what it checks: the generated pixel programs read their rows from MaterialPixel (b2).
    if (refused != 0u || (pixel_stages != 0u && (material_pixel == 0u || table_bias == 0u))) {
        std::fprintf(stderr,
                     "programs msl check: %zu stages refused; %zu MaterialPixel blocks seen in %zu pixel stages; %zu bound "
                     "stages read their maps' biases\n",
                     refused, material_pixel, pixel_stages, table_bias);
        // What the check looked for, against what SPIRV-Cross wrote: the first pixel stage with a b2 block.
        for (const Stage& stage : stages) {
            if (!stage.pixel) {
                continue;
            }
            const std::vector<Block> blocks = stage_blocks(in.data() + stage.offset, stage.size);
            const auto b2 = std::find_if(blocks.begin(), blocks.end(),
                                         [](const Block& block) { return block.index == galaxy::render::mtl::kBufferPixelRows; });
            if (b2 == blocks.end()) {
                continue;
            }
            std::fprintf(stderr, "the stage at %u has b2 as _%u; its buffers:\n", stage.offset, b2->id);
            for (std::size_t at = stage.msl.find("[[buffer("); at != std::string::npos; at = stage.msl.find("[[buffer(", at + 1u)) {
                const std::size_t line = stage.msl.rfind('\n', at);
                const std::size_t from = line == std::string::npos ? 0u : line + 1u;
                const std::size_t start = at > from + 80u ? at - 80u : from;
                std::fprintf(stderr, "  ...%s\n", stage.msl.substr(start, at + 14u - start).c_str());
            }
            break;
        }
        return 1;
    }
    std::printf("programs msl check: %zu stages, %zu MaterialPixel blocks at buffer %u, no fused projection, arrays unbounded, "
                "%zu bound-table stages add their maps' own biases\n",
                stages.size(), material_pixel, galaxy::render::mtl::kBufferPixelRows, table_bias);

    std::vector<unsigned char> out(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(kHeader + rows * kRow));
    for (Stage& stage : stages) {
        out.resize((out.size() + 15u) & ~std::size_t{15u}, 0u);
        stage.placed = static_cast<std::uint32_t>(out.size());
        out.insert(out.end(), stage.msl.begin(), stage.msl.end());
        out.push_back(0u);
    }
    for (std::size_t row = 0; row < rows; ++row) {
        for (unsigned variant = 0; variant < kStored; ++variant) {
            const std::size_t at = kHeader + row * kRow + 16u + variant * 8u;
            const std::uint32_t offset = word(in, at), size = word(in, at + 4u);
            if (size == 0u) {
                continue;
            }
            const Stage& stage = stages[index.at(std::make_pair(offset, size))];
            const std::uint32_t length = static_cast<std::uint32_t>(stage.msl.size());
            std::memcpy(out.data() + at, &stage.placed, 4u);
            std::memcpy(out.data() + at + 4u, &length, 4u);
        }
    }
    const std::string temporary = std::string(argv[2]) + ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!output) {
            std::fprintf(stderr, "%s cannot be written\n", temporary.c_str());
            return 1;
        }
    }
    if (std::rename(temporary.c_str(), argv[2]) != 0) {
        std::fprintf(stderr, "%s cannot be written\n", argv[2]);
        return 1;
    }
    std::printf("programs msl (%s): %zu stages, %zu bytes\n", ios ? "ios" : "macos", stages.size(), out.size());
    return 0;
}
