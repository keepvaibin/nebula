// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/irradiance_probes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <vector>

#include "galaxy/render/pbr/pbr_pak.h"

namespace galaxy::pbr {
namespace {

static_assert(std::endian::native == std::endian::little, "the file is read where it lies");

constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kName = 96, kNameBytes = 32;
constexpr std::uint64_t kCellsMost = 1u << 24;

bool zero(std::span<const std::byte> bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte b) { return b == std::byte{0}; });
}

// The bearings a probe's light is held above nothing on (probe_bake.rs `Held`): a golden spiral's and the cube's 26.
std::vector<PbrProbeLobe> bearings() {
    std::vector<PbrProbeLobe> out;
    constexpr int kSpiral = 486;
    for (int i = 0; i < kSpiral; ++i) {
        const double z = 1.0 - (2.0 * i + 1.0) / kSpiral;
        const double turn = i * 0.618033988749895;
        const double a = 2.0 * 3.14159265358979323846 * (turn - std::floor(turn)), r = std::sqrt(1.0 - z * z);
        out.push_back(pbr_probe_lobe({static_cast<float>(r * std::cos(a)), static_cast<float>(r * std::sin(a)), static_cast<float>(z)}));
    }
    for (int n = 0; n < 27; ++n) {
        if (n != 13) {
            const float3 d(static_cast<float>(n % 3 - 1), static_cast<float>(n / 3 % 3 - 1), static_cast<float>(n / 9 - 1));
            out.push_back(pbr_probe_lobe(normalize(d)));
        }
    }
    return out;
}

// Whether one colour's harmonics leave some bearing less than no light, or hold a byte no bake writes.
bool takes_light(std::span<const PbrProbeLobe> all, uint a, uint b) {
    std::array<float, 8> k{};
    for (uint n = 0; n < 8; ++n) {
        const uint w = n < 4 ? a : b;
        if (((w >> (8 * (n % 4))) & 255u) == 128u) {
            return true;
        }
        k[n] = pbr_probe_signed(w, n % 4);
    }
    // Without harmonics there is nothing to take.
    if (a == 0 && b == 0) {
        return false;
    }
    return std::any_of(all.begin(), all.end(), [&k](const PbrProbeLobe& l) {
        return 1.0f + k[0] * l.a.x + k[1] * l.a.y + k[2] * l.a.z + k[3] * l.a.w + k[4] * l.b.x + k[5] * l.b.y + k[6] * l.b.z + k[7] * l.b.w < -1e-5f;
    });
}

}  // namespace

std::optional<IrradianceProbes> IrradianceProbes::open(std::span<const std::byte> bytes, std::string& why) {
    const auto refused = [&why](std::string what) {
        why = std::move(what);
        return std::nullopt;
    };
    if (bytes.size() < kHeadBytes || std::memcmp(bytes.data(), "NPRO", 4) != 0) {
        return refused("not a stage's probes");
    }
    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % 16 != 0) {
        return refused("the probes do not start at a multiple of sixteen");
    }
    const ProbeWords words{bytes.data()};
    if (words.word(1) != kVersion) {
        return refused("probes of version " + std::to_string(words.word(1)) + ", this game reads " + std::to_string(kVersion));
    }
    if (words.word(2) != kHeadBytes || words.word(3) != 0) {
        return refused("a head of another shape");
    }
    const auto wide = [&words](uint at) { return std::uint64_t{words.word(at)} | std::uint64_t{words.word(at + 1)} << 32; };
    if (wide(4) != bytes.size() || bytes.size() % 16 != 0) {
        return refused("the probes are " + std::to_string(bytes.size()) + " bytes long and say " + std::to_string(wide(4)));
    }
    if (wide(6) != pak_sum(bytes.subspan(32))) {
        return refused("the probes' sum is wrong: they are damaged");
    }
    std::uint64_t cells = 0, bricks = 0;
    std::array<std::uint64_t, 2> cells_to{}, bricks_to{};
    for (uint l = 0; l < 2; ++l) {
        const uint at = 8 + 8 * l;
        for (uint k = 0; k < 3; ++k) {
            const float v = asfloat(words.word(at + k));
            if (!std::isfinite(v) || std::fabs(v) > 1e7f) {
                return refused("a lattice that starts nowhere");
            }
        }
        const float spacing = asfloat(words.word(at + 3));
        if (!(spacing >= 1.0f && spacing <= 1e7f)) {
            return refused("a lattice of no size");
        }
        std::uint64_t own = 1;
        for (uint k = 0; k < 3; ++k) {
            const uint side = words.word(at + 4 + k);
            if (side < 1 || side > 4096) {
                return refused("a lattice of " + std::to_string(side) + " bricks a side");
            }
            own *= side;
        }
        const uint there = words.word(at + 7);
        cells += own;
        if (cells > kCellsMost || there == 0 || there >= kProbeNoBrick) {
            return refused(std::to_string(there) + " bricks of " + std::to_string(cells));
        }
        bricks += there;
        cells_to[l] = cells;
        bricks_to[l] = bricks;
    }
    const std::uint64_t index_end = kHeadBytes + cells * 2, records = (index_end + 15) / 16 * 16;
    const std::uint64_t probes = bricks * 64;
    if (bricks >= kProbeNoBrick || records + probes * (kRecordBytes + kDepthBytes) != bytes.size()) {
        return refused(std::to_string(bricks) + " bricks of " + std::to_string(cells) + " in " + std::to_string(bytes.size()) + " bytes");
    }
    const char* name = reinterpret_cast<const char*>(bytes.data()) + kName;
    const std::size_t length = static_cast<std::size_t>(std::find(name, name + kNameBytes, '\0') - name);
    if (length == 0 || length == kNameBytes || !zero(bytes.subspan(kName + length, kNameBytes - length))) {
        return refused("probes of no stage");
    }
    std::uint64_t next = 0;
    for (uint l = 0, cell = 0; l < 2; ++l) {
        for (; cell < cells_to[l]; ++cell) {
            const uint number = (words.word(kProbeHead + cell / 2) >> (16 * (cell & 1))) & 0xFFFFu;
            if (number == kProbeNoBrick) {
                continue;
            }
            if (number != next) {
                return refused("brick " + std::to_string(number) + " is out of its order");
            }
            ++next;
        }
        if (next != bricks_to[l]) {
            return refused(std::to_string(next) + " bricks on the lattices and " + std::to_string(bricks_to[l]) + " in the file");
        }
    }
    if (!zero(bytes.subspan(static_cast<std::size_t>(index_end), static_cast<std::size_t>(records - index_end)))) {
        return refused("the index ends in something");
    }
    const std::vector<PbrProbeLobe> all = bearings();
    for (std::uint64_t n = 0; n <= probes; ++n) {
        const uint at = n == probes ? kProbeOpen : static_cast<uint>(records / 4 + n * kProbeRecord);
        if (words.word(at + 7) >> 16 != 0) {
            return refused("a spare byte of probe " + std::to_string(n) + " is not zero");
        }
        if (takes_light(all, words.word(at + 1), words.word(at + 2)) || takes_light(all, words.word(at + 3), words.word(at + 4)) ||
            takes_light(all, words.word(at + 5), words.word(at + 6))) {
            return refused("probe " + std::to_string(n) + " gives a face less than no light");
        }
    }
    IrradianceProbes out;
    out.bytes_ = bytes;
    out.stage_ = {name, length};
    out.field_ = pbr_probe_field(words);
    out.probes_ = static_cast<std::uint32_t>(probes);
    return out;
}

}  // namespace galaxy::pbr
