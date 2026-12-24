// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer's binding table, held to one story across files (spec trap 13): the registers rt_bindings.hlsli lists, the
// slots of rt_backend.h's PassBinds, the SHaRC registers' numbers, and every back end's source (Direct3D 12, Vulkan,
// Metal, the stand-in) naming the same four cache slots. The files are read as text (their paths come from the build), so
// a register moved in one place and not the others fails here, not in a shader compile on another API.
#include "galaxy/render/rt/rt_backend.h"
#include "render/mtl/rt_mtl_indices.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef NEBULA_RT_BINDINGS_HLSLI
#error "the build gives the paths of the files read (rt_sources.cmake)"
#endif

namespace {

using namespace galaxy::render::rt;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

std::string read(const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::string line;
    for (const char c : text) {
        if (c == '\n') {
            lines.push_back(line);
            line.clear();
        } else if (c != '\r') {
            line.push_back(c);
        }
    }
    lines.push_back(line);
    return lines;
}

// A register name as the files write it: a letter (t, u, b, s) and a number.
struct Reg {
    char kind = 0;
    unsigned number = 0;
    [[nodiscard]] bool operator<(const Reg& o) const { return kind != o.kind ? kind < o.kind : number < o.number; }
    [[nodiscard]] bool operator==(const Reg& o) const { return kind == o.kind && number == o.number; }
};

// The registers a token names: "t30", "t1-t4", "u0-u7"; the rest of the text is ignored. False: no register there.
bool parse_registers(const std::string& text, std::size_t at, std::vector<Reg>& out, std::size_t* end = nullptr) {
    const auto number_at = [&](std::size_t i, unsigned& value) {
        std::size_t j = i;
        value = 0;
        while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) {
            value = value * 10u + static_cast<unsigned>(text[j] - '0');
            ++j;
        }
        return j > i ? j : std::string::npos;
    };
    if (at >= text.size() || (text[at] != 't' && text[at] != 'u' && text[at] != 'b')) {
        return false;
    }
    unsigned first = 0;
    std::size_t i = number_at(at + 1u, first);
    if (i == std::string::npos) {
        return false;
    }
    unsigned last = first;
    if (i + 2u < text.size() && text[i] == '-' && text[i + 1u] == text[at]) {
        unsigned value = 0;
        const std::size_t j = number_at(i + 2u, value);
        if (j != std::string::npos) {
            last = value;
            i = j;
        }
    }
    for (unsigned n = first; n <= last; ++n) {
        out.push_back({text[at], n});
    }
    if (end != nullptr) {
        *end = i;
    }
    return true;
}

// The registers the hlsli's opening comment lists: each line "//   t30-t31  ..." or "//   u8 ...; u9 ...", `b0 ...; b1`.
std::set<Reg> hlsli_documented(const std::vector<std::string>& lines, std::map<std::string, unsigned>& ranges_by_text) {
    std::set<Reg> all;
    for (const std::string& line : lines) {
        if (line.rfind("//   ", 0) != 0 || line.size() < 8u) {
            continue;
        }
        std::vector<Reg> here;
        std::size_t end = 0;
        if (!parse_registers(line, 5u, here, &end)) {
            continue;
        }
        // "u8       the counters; u9 a buffer ...", "b0 ...; b1 the pass's": a second register after "; ".
        const std::size_t semi = line.find("; ", end);
        if (semi != std::string::npos) {
            parse_registers(line, semi + 2u, here);
        }
        const std::string key = line.substr(5u, end - 5u);
        ranges_by_text[key] = static_cast<unsigned>(here.size());
        for (const Reg& r : here) {
            all.insert(r);
        }
    }
    return all;
}

// The slots of PassBinds: each member's comment begins with the register it takes ("// t30: ...", "// t1-t4", "// u0-u7").
std::set<Reg> passbinds_documented(const std::vector<std::string>& lines) {
    std::set<Reg> all;
    bool inside = false;
    for (const std::string& line : lines) {
        if (line.find("struct PassBinds {") != std::string::npos) {
            inside = true;
            continue;
        }
        if (inside && line.rfind("};", 0) == 0) {
            break;
        }
        const std::size_t slashes = line.find("// ");
        if (!inside || slashes == std::string::npos) {
            continue;
        }
        std::vector<Reg> here;
        if (parse_registers(line, slashes + 3u, here)) {
            for (const Reg& r : here) {
                all.insert(r);
            }
        }
    }
    return all;
}

// The register a resource of the hlsli is declared at: "... g_name : register(t30);".
bool declared_register(const std::string& hlsli, const std::string& name, Reg& out) {
    const std::size_t at = hlsli.find(name + " : register(");
    if (at == std::string::npos) {
        return false;
    }
    std::vector<Reg> regs;
    if (!parse_registers(hlsli, at + name.size() + 12u, regs) || regs.size() != 1u) {
        return false;
    }
    out = regs[0];
    return true;
}

std::string count_text(const std::set<Reg>& s) {
    std::string out;
    for (const Reg& r : s) {
        out += r.kind;
        out += std::to_string(r.number);
        out += ' ';
    }
    return out;
}

bool the_registers_agree() {
    const std::string hlsli = read(NEBULA_RT_BINDINGS_HLSLI);
    const std::string backend = read(NEBULA_RT_BACKEND_H);
    bool ok = expect(!hlsli.empty() && !backend.empty(), "both files were read");
    if (!ok) {
        return false;
    }
    std::map<std::string, unsigned> rows;
    const std::set<Reg> in_hlsli = hlsli_documented(lines_of(hlsli), rows);
    const std::set<Reg> in_backend = passbinds_documented(lines_of(backend));
    if (in_hlsli != in_backend) {
        std::cerr << "hlsli:   " << count_text(in_hlsli) << "\nbackend: " << count_text(in_backend) << '\n';
    }
    ok &= expect(in_hlsli == in_backend, "the hlsli's registers and PassBinds' slots are the same set");
    // Every register once: the rows do not overlap, and the numbers are the ones the counts say.
    unsigned total = 0;
    for (const auto& [key, size] : rows) {
        total += size;
    }
    ok &= expect(total == in_hlsli.size(), "no register is listed twice in the hlsli");
    ok &= expect(rows["t1-t4"] == kPassBuffers && rows["t5-t8"] == kPassTextures && rows["t9-t20"] == kPassReads &&
                     rows["t21-t29"] == kPassMeshBuffers && rows["u0-u7"] == kPassWrites &&
                     rows["t32-t35"] == kPassSea && in_hlsli.count({'t', kPassSeaRegister}) == 1u && rows["t36-t42"] == kPassMore &&
                     in_hlsli.count({'t', kPassMoreRegister}) == 1u,
                 "the rows' sizes are the counts rt_backend.h gives");
    ok &= expect(in_hlsli.count({'t', 0}) == 1u && in_hlsli.count({'u', 8}) == 1u && in_hlsli.count({'u', 9}) == 1u &&
                     in_hlsli.count({'b', 0}) == 1u && in_hlsli.count({'b', 1}) == 1u,
                 "t0, u8, u9, b0 and b1 are listed");
    // The new slots, and nothing past them.
    ok &= expect(in_hlsli.count({'t', 30}) == 1u && in_hlsli.count({'t', 31}) == 1u && in_hlsli.count({'u', 10}) == 1u &&
                     in_hlsli.count({'u', 11}) == 1u,
                 "t30, t31, u10 and u11 are listed");
    ok &= expect(in_hlsli.size() == 1u + kPassBuffers + kPassTextures + kPassReads + kPassMeshBuffers + 2u + kPassWrites + 2u + 2u + 2u + kPassSea + kPassMore,
                 "the listed registers are every one and only those");
    return ok;
}

bool the_sharc_slots_agree() {
    const std::string hlsli = read(NEBULA_RT_BINDINGS_HLSLI);
    bool ok = true;
    struct Slot {
        const char* name;
        char kind;
        unsigned number;
        const char* member;
    };
    const Slot slots[] = {
        {"g_sharc_hash_read", 't', kSharcHashReadRegister, "sharc_hash_read"},
        {"g_sharc_data_read", 't', kSharcDataReadRegister, "sharc_data_read"},
        {"g_sharc_hash_rw", 'u', kSharcHashWriteRegister, "sharc_hash_write"},
        {"g_sharc_data_rw", 'u', kSharcDataWriteRegister, "sharc_data_write"},
    };
    ok &= expect(kSharcHashReadRegister == 30u && kSharcDataReadRegister == 31u && kSharcHashWriteRegister == 10u &&
                     kSharcDataWriteRegister == 11u,
                 "the cache is t30, t31, u10, u11 (spec 2.2)");
    // Vulkan's source and its pass slots' table (the set layout and the update template are made from it).
    const std::string files[] = {read(NEBULA_RT_BACKEND_D3D12), read(NEBULA_RT_BACKEND_VK) + read(NEBULA_RT_BACKEND_VK_SLOTS), read(NEBULA_RT_BACKEND_MTL),
                                 read(NEBULA_RT_BACKEND_FAKE)};
    const char* const file_names[] = {"Direct3D 12", "Vulkan", "Metal", "the stand-in"};
    for (const Slot& slot : slots) {
        Reg declared;
        ok &= expect(declared_register(hlsli, slot.name, declared) && declared.kind == slot.kind && declared.number == slot.number,
                     "the hlsli declares each cache resource at the register rt_backend.h names");
        for (unsigned i = 0; i < 4u; ++i) {
            ok &= expect(!files[i].empty() && files[i].find(slot.member) != std::string::npos, file_names[i]);
        }
    }
    // The Vulkan layout places the cache by the registers' own constants, with the u shift the hlsli documents.
    ok &= expect(files[1].find("200u + kSharcHashWriteRegister") != std::string::npos &&
                     files[1].find("200u + kSharcDataWriteRegister") != std::string::npos &&
                     files[1].find("kSharcHashReadRegister") != std::string::npos && files[1].find("kSharcDataReadRegister") != std::string::npos,
                 "Vulkan binds t at its number and u at 200 + its number");
    ok &= expect(hlsli.find("-fvk-t-shift 0") != std::string::npos && hlsli.find("-fvk-s-shift 100") != std::string::npos &&
                     hlsli.find("-fvk-u-shift 200") != std::string::npos && hlsli.find("-fvk-b-shift 300") != std::string::npos,
                 "the hlsli documents the Vulkan shifts the layout uses");
    // Direct3D 12's root signature takes the same registers by the same constants.
    ok &= expect(files[0].find("= kSharcHashReadRegister") != std::string::npos && files[0].find("= kSharcDataReadRegister") != std::string::npos &&
                     files[0].find("= kSharcHashWriteRegister") != std::string::npos && files[0].find("= kSharcDataWriteRegister") != std::string::npos,
                 "Direct3D 12's root parameters take the cache's registers");
    return ok;
}

// Metal's argument indices: every buffer slot below the limit of 31 and each used once.
bool metal_indices_are_distinct() {
    using namespace galaxy::render::rt::mtl_index;
    const std::vector<unsigned> buffers = {kBufferScene,        kBufferRenderer,     kBufferRenderer + kPassBuffers - 1u,
                                           kBufferMesh,         kBufferMesh + kPassMeshBuffers - 1u,
                                           kBufferCounters,     kBufferWritten,      kBufferFrame,
                                           kBufferPass,         kBufferTextureArray, kBufferProbeOut,
                                           kBufferSharcHashRead, kBufferSharcDataRead, kBufferSharcHashWrite,
                                           kBufferSharcDataWrite};
    std::set<unsigned> used;
    bool ok = true;
    for (unsigned i = kBufferRenderer; i < kBufferRenderer + kPassBuffers; ++i) {
        ok &= expect(used.insert(i).second, "a renderer buffer's index is its own");
    }
    for (unsigned i = kBufferMesh; i < kBufferMesh + kPassMeshBuffers; ++i) {
        ok &= expect(used.insert(i).second, "a mesh buffer's index is its own");
    }
    for (const unsigned single : {kBufferScene, kBufferCounters, kBufferWritten, kBufferFrame, kBufferPass, kBufferTextureArray,
                                  kBufferProbeOut, kBufferSharcHashRead, kBufferSharcDataRead, kBufferSharcHashWrite,
                                  kBufferSharcDataWrite}) {
        ok &= expect(used.insert(single).second, "every named buffer index is used once");
    }
    for (const unsigned at : buffers) {
        ok &= expect(at < 31u, "a buffer index is below Metal's limit");
    }
    ok &= expect(kTextureRenderer + kPassTextures == kTextureRead && kTextureRead + kPassReads == kTextureWritten &&
                     kTextureWritten + kPassWrites == kTextureSea && kTextureSea + kPassSea == kTextureMore && kTextureMore + kPassMore <= 128u,
                 "the texture indices follow one another");
    return ok;
}

}  // namespace

int main() {
    bool ok = the_registers_agree();
    ok &= the_sharc_slots_agree();
    ok &= metal_indices_are_distinct();
    if (ok) {
        std::cout << "rt bindings tests passed\n";
    }
    return ok ? 0 : 1;
}
