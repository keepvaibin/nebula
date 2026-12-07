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
constexpr unsigned kStored = 10u;       // kProgramStored
constexpr unsigned kBoundOffset = 5u;   // kProgramBoundOffset: a pixel program's bound-table forms, 5 to 9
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
};

// What every converted stage must hold (WP-A1, WP-A7): the draw's blocks at shader_msl.h's indices, the rewrite of a
// projective sample applied, and the arrays of every texture and sampler without a length. A break here is a build that
// stops, never a program that reads its material's rows from another buffer or links on one GPU only.
// Each `constant <Block>& <name> [[buffer(<n>)]]` SPIRV-Cross writes for a cbuffer: the block's name to its index.
struct BlockIndex {
    const char* name;
    std::uint32_t index;
};
constexpr BlockIndex kBlocks[] = {
    {"View", galaxy::render::mtl::kBufferView},
    {"MaterialVertex", galaxy::render::mtl::kBufferVertexRows},
    {"MaterialPixel", galaxy::render::mtl::kBufferPixelRows},
    {"Draw", galaxy::render::mtl::kBufferDraw},
};

std::string check_stage(Stage& stage) {
    const std::string& text = stage.msl;
    constexpr std::string_view kBuffer = "[[buffer(";
    for (std::size_t at = text.find(kBuffer); at != std::string::npos; at = text.find(kBuffer, at + 1u)) {
        const std::size_t line = text.rfind('\n', at);
        const std::string_view head(text.data() + (line == std::string::npos ? 0u : line + 1u),
                                    at - (line == std::string::npos ? 0u : line + 1u));
        const std::size_t amp = head.rfind('&');
        if (amp == std::string_view::npos || head.find("constant ") == std::string_view::npos) {
            continue;
        }
        // `constant <type>& <name> ` before the attribute: the type is the word before the ampersand.
        std::size_t begin = amp;
        while (begin > 0u && (std::isalnum(static_cast<unsigned char>(head[begin - 1u])) || head[begin - 1u] == '_')) {
            --begin;
        }
        std::string_view type = head.substr(begin, amp - begin);
        if (type.substr(0u, 5u) == "type_") {
            type.remove_prefix(5u);
        }
        const std::uint32_t index = static_cast<std::uint32_t>(std::strtoul(text.c_str() + at + kBuffer.size(), nullptr, 10));
        for (const BlockIndex& block : kBlocks) {
            if (type == block.name) {
                if (index != block.index) {
                    return std::string(block.name) + " is at buffer " + std::to_string(index) + ", not " +
                           std::to_string(block.index);
                }
                if (block.index == galaxy::render::mtl::kBufferPixelRows) {
                    ++stage.material_pixel;
                }
            }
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
    if (in.size() < kHeader || std::memcmp(in.data(), "NBPROG04", 8u) != 0) {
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
    std::size_t refused = 0u, material_pixel = 0u, pixel_stages = 0u;
    for (Stage& stage : stages) {
        const std::string why = check_stage(stage);
        material_pixel += stage.material_pixel;
        pixel_stages += stage.pixel ? 1u : 0u;
        if (!why.empty() && refused++ < 20u) {
            std::fprintf(stderr, "REFUSED %s stage at %u (%s): %s\n", stage.pixel ? "pixel" : "vertex", stage.offset,
                         stage.bound ? "bound tables" : "arrays", why.c_str());
        }
    }
    // The check has to have seen what it checks: the generated pixel programs read their rows from MaterialPixel.
    if (refused != 0u || (pixel_stages != 0u && material_pixel == 0u)) {
        std::fprintf(stderr, "programs msl check: %zu stages refused; %zu MaterialPixel blocks seen in %zu pixel stages\n",
                     refused, material_pixel, pixel_stages);
        return 1;
    }
    std::printf("programs msl check: %zu stages, %zu MaterialPixel blocks at buffer %u, no fused projection, arrays unbounded\n",
                stages.size(), material_pixel, galaxy::render::mtl::kBufferPixelRows);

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
