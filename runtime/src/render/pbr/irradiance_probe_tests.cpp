// SPDX-License-Identifier: GPL-3.0-only
// A stage's baked light as the renderer reads it (probes_golden.npro and .txt, written by crates/nebula-import/src/cook/
// probe_bake.rs): the light of two hundred places is the importer's, none of it is under nothing at any bearing, and a
// file that is cut short, damaged or made by hand is refused whole.
#include "pbr_tests.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <sstream>

#include "galaxy/render/pbr/irradiance_probes.h"
#include "galaxy/render/pbr/pbr_pak.h"

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

struct Asked {
    float3 at, n, view, light;
    float bodies = 0.0f, held = 0.0f;
};
std::vector<Asked> asked(const std::string& folder) {
    std::vector<Asked> out;
    for (const std::string& line : lines_of(folder + "/probes_golden.txt")) {
        std::istringstream words(line);
        std::array<float, 14> v{};
        for (float& f : v) {
            std::uint32_t w = 0;
            words >> std::hex >> w;
            f = std::bit_cast<float>(w);
        }
        expect(!words.fail(), "a line of fourteen words");
        out.push_back({{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, {v[6], v[7], v[8]}, {v[9], v[10], v[11]}, v[12], v[13]});
    }
    return out;
}

// Places whose light here is not the importer's. `bias`, `turn`: faults planted in what is asked.
int differ(const IrradianceProbes& probes, const std::vector<Asked>& all, float bias, float turn) {
    int out = 0;
    for (const Asked& a : all) {
        const float3 n = normalize(a.n + float3(turn, 0.0f, 0.0f));
        const PbrProbeLight got = probes.light(a.at + a.n * bias, n, a.view);
        const float off = 2e-4f * (most_of(a.light) + 1e-3f);
        out += near(got.light, a.light, off) && near(got.bodies, a.bodies, 2e-4f) && near(got.held, a.held, 2e-4f) ? 0 : 1;
    }
    return out;
}

void put(Bytes& b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
std::uint32_t get(const Bytes& b, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, b.span().data() + at, 4);
    return v;
}
// The sum as the importer would have it, so that what is refused is the fault and not the sum.
void sum(Bytes& b) {
    const std::uint64_t s = pak_sum(b.span().subspan(32));
    std::memcpy(b.data() + 24, &s, 8);
}

}  // namespace

void the_baked_light(const std::string& folder) {
    const Bytes file = bytes_of(folder + "/probes_golden.npro");
    std::string why;
    const std::optional<IrradianceProbes> probes = IrradianceProbes::open(file.span(), why);
    expect(probes.has_value(), "the importer's file opens: " + why);
    if (!probes) {
        return;
    }
    expect(probes->bytes().data() == file.span().data() && probes->bytes().size() == file.size, "it is read where it lies");
    expect(!probes->stage().empty() && probes->probes() >= 128, "it names its stage and has its probes");
    const std::vector<Asked> all = asked(folder);
    expect(all.size() == 200, "two hundred places were asked");
    expect(differ(*probes, all, 0.0f, 0.0f) == 0, "the light is the importer's: " + std::to_string(differ(*probes, all, 0.0f, 0.0f)) + " places differ");
    // What a pass keeps of a place for the pixels about it (probe_gather.hlsl) gives the same light by any bearing, to
    // what a signed byte holds of nine harmonics; without the second order's four it would not.
    float kept_off = 0.0f, planted_off = 0.0f;
    for (const Asked& a : all) {
        const ProbeWords words{probes->bytes().data()};
        const PbrProbeHeld whole = pbr_probe_gather(words, probes->field(), a.at, a.n, a.view);
        const PbrProbeKept k = pbr_probe_keep(whole, {1.0f, 1.0f, 1.0f}, 0.5f);
        for (const float3 n : {a.n, a.view, -a.n}) {
            const float3 want = pbr_probe_face(whole, n), got = pbr_probe_face(pbr_probe_kept(k.a, k.b), n);
            kept_off = std::fmax(kept_off, most_of(float3(std::fabs(want.x - got.x) / whole.mean.x, std::fabs(want.y - got.y) / whole.mean.y, std::fabs(want.z - got.z) / whole.mean.z)));
            const uint4 less{k.b.x, 0u, k.b.z, 0u};
            planted_off = std::fmax(planted_off, std::fabs(want.y - pbr_probe_face(pbr_probe_kept(k.a, less), n).y) / whole.mean.y);
        }
    }
    expect(kept_off < 0.025f, "what is kept of a place's light is the light: " + std::to_string(kept_off));
    expect(planted_off > 0.05f, "planted: half the harmonics left out are seen: " + std::to_string(planted_off));
    std::printf("the kept light: %.4f of its mean off at most; planted, without half the harmonics: %.3f\n", kept_off, planted_off);
    // Out in the open neighbouring probes are alike; near the ground every place tells.
    const int moved = differ(*probes, all, 3.0f, 0.0f);
    expect(moved > 100, "planted: a point looked up three units off is seen: at " + std::to_string(moved) + " of 200 places");
    expect(differ(*probes, all, 0.0f, 0.02f) > 150, "planted: a bearing a degree off is seen");

    // No bearing of any probe is darker than nothing, by the numbers as they lie (the shader's own floor left out).
    const ProbeWords words{file.span().data()};
    float least = 1.0f;
    for (uint p = 0; p < probes->probes(); ++p) {
        const uint4 a = words.four(probes->field().records + p * kProbeRecord), b = words.four(probes->field().records + p * kProbeRecord + 4);
        for (int i = 0; i < 64; ++i) {
            const float z = 1.0f - (2.0f * static_cast<float>(i) + 1.0f) / 64.0f, r = std::sqrt(1.0f - z * z), t = 2.39996323f * static_cast<float>(i);
            const PbrProbeLobe l = pbr_probe_lobe({r * std::cos(t), r * std::sin(t), z});
            for (const auto& [x, y] : {std::pair{a.y, a.z}, std::pair{a.w, b.x}, std::pair{b.y, b.z}}) {
                float sum_ = 1.0f;
                const float la[4] = {l.a.x, l.a.y, l.a.z, l.a.w}, lb[4] = {l.b.x, l.b.y, l.b.z, l.b.w};
                for (uint k = 0; k < 4; ++k) {
                    sum_ += pbr_probe_signed(x, k) * la[k] + pbr_probe_signed(y, k) * lb[k];
                }
                least = std::fmin(least, sum_);
            }
        }
    }
    expect(least >= -0.02f, "no probe takes light from a face: the least is " + std::to_string(least));

    // Cut short anywhere: refused, and nothing past the end is read.
    int opened = 0;
    for (std::size_t n = 0; n < file.size; n += n < 400 ? 1 : 977) {
        const Bytes cut(file.span().data(), n);
        opened += IrradianceProbes::open(cut.span(), why) ? 1 : 0;
    }
    expect(opened == 0, "a file cut short is refused wherever it is cut");
    // One byte changed anywhere, its sum as it was.
    for (std::size_t n = 0; n < file.size; n += 331) {
        Bytes hurt = file;
        hurt.data()[n] ^= std::byte{0x10};
        opened += IrradianceProbes::open(hurt.span(), why) ? 1 : 0;
    }
    expect(opened == 0, "a damaged file is refused: " + std::to_string(opened) + " opened");
    // Faults whose sum is right.
    const std::size_t records = std::size_t{probes->field().records} * 4;
    const struct {
        const char* what;
        std::function<void(Bytes&)> plant;
    } faults[] = {
        {"another file", [](Bytes& b) { put(b, 0, 0x5250424Eu); }},
        {"a later version", [](Bytes& b) { put(b, 4, 2); }},
        {"a head of another size", [](Bytes& b) { put(b, 8, 144); }},
        {"a length that is not its own", [](Bytes& b) { put(b, 16, get(b, 16) + 160); }},
        {"a lattice that starts nowhere", [](Bytes& b) { put(b, 32, 0x7FC00000u); }},
        {"a lattice of no size", [](Bytes& b) { put(b, 44, 0); }},
        {"a lattice of no bricks", [](Bytes& b) { put(b, 48, 0); }},
        {"a lattice past its index", [](Bytes& b) { put(b, 48, get(b, 48) + 1); }},
        {"a brick more than the file holds", [](Bytes& b) { put(b, 60, get(b, 60) + 1); }},
        {"a stage of no name", [](Bytes& b) { put(b, 96, 0); }},
        {"a brick out of its order",
         [](Bytes& b) {
             for (std::size_t n = 160; n < b.size; n += 2) {
                 std::uint16_t v;
                 std::memcpy(&v, b.data() + n, 2);
                 if (v == 1) {
                     v = 2;
                     std::memcpy(b.data() + n, &v, 2);
                     return;
                 }
             }
         }},
        {"harmonics that take light from a face", [records](Bytes& b) { put(b, records + 4, 0x007F7F7Fu); }},
        {"a byte no bake writes", [records](Bytes& b) { put(b, records + 8, 0x00000080u); }},
        {"a spare byte in use", [records](Bytes& b) { put(b, records + 28, get(b, records + 28) | 0x01000000u); }},
        {"the open's light less than none", [](Bytes& b) { put(b, 132, 0x007F7F7Fu); }},
    };
    for (const auto& f : faults) {
        Bytes hurt = file;
        f.plant(hurt);
        sum(hurt);
        expect(!IrradianceProbes::open(hurt.span(), why) && !why.empty(), std::string("refused: ") + f.what);
    }
    Bytes same = file;
    sum(same);
    expect(IrradianceProbes::open(same.span(), why).has_value(), "the same file with its sum made again opens");
    const Bytes off(file.span().data(), file.size);
    expect(!IrradianceProbes::open(off.span().subspan(4), why), "bytes that do not start at a multiple of sixteen are refused");
}

}  // namespace pbr_tests
