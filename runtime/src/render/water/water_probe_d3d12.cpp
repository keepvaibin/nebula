// SPDX-License-Identifier: GPL-3.0-only
// galaxy_water_probe: follows one water contact from the pass's input to the displaced surface, without the game.
//
// The product's own pass (water_gpu_pass.cpp) and its compiled shaders run on a headless Direct3D 12 device (the software
// adapter unless --hardware), over the cook's golden stage. The waves' transforms, the caustics and the falls' material
// are left out, so what moves the surface is the ripples alone. Each case's ripple grids are read back and held against
// the CPU reference (water_waves.cpp inject_ripples, ripple_substep) given the same contacts once each, so a link that
// drops, repeats or delays a contact is named:
//
//   dry          no contact: the grids stay at rest
//   touch        one contact
//   run          a contact every step, the window following it
//   fall         a fall's plunge line
//   rate2, rate3 `touch` drawn two and three times a game step: the same field as drawn once
//
//   galaxy_water_probe <folder of .dxil> [--case NAME]... [--hardware] [--step-alone] [--plant missing|duplicate|late]
//
// --step-alone: the probe puts the contacts into the ripple step's records itself, so the step and what follows it are
// judged apart from how the pass feeds them (without `fall`, whose records are the pass's own).
// Exit 0: every case holds; 1: a link is broken; 2: the probe itself could not run; 77: no device to run on (skipped).
// `--plant` feeds the pass wrongly and must end 1. The shaders' folder is the build tree's
// generated/rt_shaders/rt_shaders_dxil_objects (the rt shaders' step writes the water's programs there).
#include "water_probe_device.h"

#include "galaxy/render/water/water_waves.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>

using namespace galaxy::render::water;

namespace {

alignas(16) const unsigned char kGolden[] = {
#include "water_pak_golden.inc"
};

// The golden stage with its fall reaching the bowl: as it is, the fall ends 1050 over the bowl's plane, in no water.
std::vector<std::byte> golden(bool falls_in) {
    std::vector<std::byte> pak(reinterpret_cast<const std::byte*>(kGolden), reinterpret_cast<const std::byte*>(kGolden) + sizeof kGolden);
    if (falls_in) {
        const float was = 1300.0f, to_the_bowl = 2350.0f;
        std::uint32_t found = 0u;
        for (std::size_t at = 0; at + 4u <= pak.size(); at += 4u) {
            if (std::memcmp(&pak[at], &was, 4u) == 0) {
                std::memcpy(&pak[at], &to_the_bowl, 4u);
                ++found;
            }
        }
        if (found != 1u) {
            throw std::runtime_error("the golden fall's height is not where it was");
        }
        const std::uint32_t crc = nfld_crc(pak);
        std::memcpy(&pak[offsetof(NfldHeader, crc32)], &crc, 4u);
    }
    return pak;
}

struct Vertex {  // water_displace_clipmap.hlsl DisplacedVertex
    Vec3 position;
    float foam;
    Vec3 normal;
    float jacobian;
};
static_assert(sizeof(Vertex) == 32u);

struct Case {
    const char* name = "";
    std::uint32_t steps = 30u;
    std::uint32_t draws = 1u;                           // a game step
    std::vector<std::vector<RippleInjector>> contacts;  // by step
    std::vector<Vec2> centre;                           // by step; the last one stays
    bool fall = false;
    [[nodiscard]] Vec2 centre_at(std::uint32_t step) const { return centre[std::min<std::size_t>(step, centre.size() - 1u)]; }
    [[nodiscard]] std::vector<RippleInjector> contacts_at(std::uint32_t step) const {
        return step < contacts.size() ? contacts[step] : std::vector<RippleInjector>{};
    }
};

struct Field {
    std::array<std::int32_t, 2> origin{};  // the window's first texel
    float texel = kRippleTexel;
    std::vector<float> height;
    [[nodiscard]] float peak() const {
        float p = 0.0f;
        for (const float h : height) {
            p = std::max(p, std::fabs(h));
        }
        return p;
    }
};
struct Result {
    std::array<Field, 2> grid;
    std::vector<Vertex> ring;
    std::vector<std::array<float, 8>> plunges;  // the falls' splash records
    std::uint32_t fed = 0u;
    std::uint32_t misplaced = 0u;  // records past the slots one step's falls fill
    bool no_input = false;
};

std::int32_t window(float centre, float texel) {
    return static_cast<std::int32_t>(std::floor(centre / texel)) - static_cast<std::int32_t>(kRippleSize / 2u);
}

// The contacts as this build's pass takes them; false where its pass has no input for them.
template <class State>
bool give(State& state, const std::vector<RippleInjector>& contacts) {
    if constexpr (requires { state.contacts; }) {
        state.contacts = contacts;
        return true;
    } else {
        return contacts.empty();
    }
}
std::array<float, 8> record_of(const RippleInjector& j) {
    std::array<float, 8> r{j.position.x, j.position.z, j.radius, j.strength, 0.0f, 0.0f, 0.0f, 0.0f};
    return r;
}
// The buffer the last ripple step wrote (a pass without a word of its own swaps it every frame drawn).
template <class Pass>
std::uint32_t ripple_buffer(const Pass& pass, std::uint64_t frame) {
    if constexpr (requires { pass.ripple_buffer(); }) {
        return pass.ripple_buffer();
    } else {
        return static_cast<std::uint32_t>(frame & 1u);
    }
}

Result play(ProbeDevice& device, const Case& c, const std::string& plant, bool put_in) {
    WaterGpuStage stage;
    const std::vector<std::byte> pak = golden(c.fall);
    if (stage.load(pak) != PakError::None) {
        throw std::runtime_error("the golden stage was refused");
    }
    const WaterStageData& data = stage.data();
    WaterGpuPass pass;
    if (!pass.begin_stage(device, stage)) {
        throw std::runtime_error("the stage's resources were refused");
    }
    std::array<ClipmapRing, kClipmapRings> rings;
    std::array<RingBlasSlots, kClipmapRings> slots;
    Result out;
    std::uint64_t frame = 0u;
    std::uint32_t plunge_groups = 0u;
    for (std::uint32_t step = 0; step < c.steps; ++step) {
        const Vec2 centre = c.centre_at(step);
        for (std::uint32_t draw = 0; draw < c.draws; ++draw, ++frame) {
            WaterFramePlan plan;
            WaterComputeInput input;
            WaterFrameState state;
            std::vector<WaterComputeBody> bodies;
            std::vector<WaterBodyGeometry> geometry(data.bodies().size());
            input.body_eyes.assign(data.bodies().size(), Vec2{});
            for (std::uint32_t i = 0; i < data.bodies().size(); ++i) {
                WaterComputeBody b;
                b.index = i;
                b.desc = data.body_desc(i);
                if ((data.bodies()[i].flags & kNfldBodyFall) != 0u) {
                    b.fall = true;
                    b.fall_atlas_across = 16u;
                    b.fall_atlas_along = 16u;
                    b.fall_plunge_samples = 64u;
                    plan.bodies.push_back({i, c.fall, false, false, 0.0f});
                } else if (b.desc.kind == FluidBodyKind::Bowl) {
                    const Boundary boundary = Boundary::of_body(b.desc);
                    const Vec2 eye = clipmap_eye(boundary, centre);
                    input.body_eyes[i] = eye;
                    rings = build_clipmap(boundary, eye);
                    for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                        const RingBlasLayout layout = ring_blas_layout(boundary, r);
                        slots[r] = ring_blas_slots(rings[r], layout);
                        b.ring_vertices[r] = static_cast<std::uint32_t>(rings[r].vertices.size());
                        b.ring_blas_triangles[r] = layout.triangles();
                        geometry[i].rings[r] = &rings[r];
                        geometry[i].slots[r] = &slots[r];
                    }
                    plan.bodies.push_back({i, true, true, true, 3.0f});
                } else {
                    plan.bodies.push_back({i, false, false, false, 0.0f});
                }
                bodies.push_back(b);
            }
            plan.ripple_step = draw == 0u;
            plan.wake_substep = plan.ripple_step && step % 2u == 0u;
            input.frame = frame;
            input.fence_value = frame + 1u;
            input.async_compute = false;
            input.separate_families = false;
            input.focus = {centre.x, 0.0f, centre.y};
            state.time = static_cast<float>(step) / kGameStepRate;
            state.ripple_centre = centre;   // the contacts are given on the bowl's plane
            for (std::uint32_t i = 0; i < bodies.size(); ++i) {
                state.ripple_body = bodies[i].desc.kind == FluidBodyKind::Bowl ? i : state.ripple_body;
            }
            input.last = pass.copies();
            // A game step's contacts come with the draw that steps.
            std::vector<RippleInjector> given = draw == 0u ? c.contacts_at(step) : std::vector<RippleInjector>{};
            if (plant == "missing") {
                given.clear();
            } else if (plant == "duplicate") {
                const std::vector<RippleInjector> again = given;
                given.insert(given.end(), again.begin(), again.end());
            } else if (plant == "late" && draw == 0u) {
                given = step > 0u ? c.contacts_at(step - 1u) : std::vector<RippleInjector>{};
            }
            device.putting_in = put_in;
            device.put_in.clear();
            if (put_in) {
                for (const RippleInjector& j : given) {
                    device.put_in.push_back(record_of(j));
                }
            } else {
                out.no_input = !give(state, given) || out.no_input;
            }
            out.fed += static_cast<std::uint32_t>(given.size());
            const WaterComputePlan compute = plan_water_compute(plan, bodies, input);
            for (const ComputeDispatch& d : compute.dispatches) {
                plunge_groups = d.pass == WaterPass::RibbonPlunge ? d.groups[0] : plunge_groups;
            }
            device.displaced.clear();
            const std::vector<std::string> why = pass.record_async(device, compute, bodies, input, geometry, state);
            if (!why.empty()) {
                throw std::runtime_error("the pass refused the frame: " + why.front());
            }
            device.flush();
        }
    }
    const std::uint32_t buffer = ripple_buffer(pass, frame - 1u);
    const Vec2 centre = c.centre_at(c.steps - 1u);
    for (std::uint32_t g = 0; g < 2u; ++g) {
        Field& f = out.grid[g];
        f.texel = g == 0u ? kRippleTexel : kWakeTexel;
        f.origin = {window(centre.x, f.texel), window(centre.y, f.texel)};
        const std::vector<std::uint8_t> bytes = device.read(pass.resource(WaterResource::RippleState, buffer), g);
        f.height.resize(std::size_t{kRippleSize} * kRippleSize);
        constexpr auto kSize = static_cast<std::int32_t>(kRippleSize);
        for (std::int32_t y = 0; y < kSize; ++y) {
            for (std::int32_t x = 0; x < kSize; ++x) {
                const auto tx = static_cast<std::size_t>((f.origin[0] + x) & (kSize - 1));
                const auto ty = static_cast<std::size_t>((f.origin[1] + y) & (kSize - 1));
                std::memcpy(&f.height[static_cast<std::size_t>(y * kSize + x)], &bytes[(ty * kRippleSize + tx) * 8u], 4u);
            }
        }
    }
    if (!device.displaced.empty()) {
        const std::vector<std::uint8_t> bytes = device.read(device.displaced.front());
        out.ring.resize(bytes.size() / sizeof(Vertex));
        std::memcpy(out.ring.data(), bytes.data(), out.ring.size() * sizeof(Vertex));
    }
    if (c.fall) {
        // The falls' records, each once, wherever in the two buffers the pass left them; and where a step looks for them.
        for (std::uint32_t b = 0; b < 2u; ++b) {
            const std::vector<std::uint8_t> bytes = device.read(pass.resource(WaterResource::Splashes, b));
            for (std::size_t at = 0; at + 32u <= bytes.size(); at += 32u) {
                std::array<float, 8> record;
                std::memcpy(record.data(), &bytes[at], 32u);
                if (record[2] <= 0.0f) {
                    continue;
                }
                out.misplaced += at / 32u >= std::size_t{plunge_groups} * 64u ? 1u : 0u;
                if (std::find(out.plunges.begin(), out.plunges.end(), record) == out.plunges.end()) {
                    out.plunges.push_back(record);
                }
            }
        }
    }
    pass.end_stage(device);
    device.flush();
    return out;
}

// The same contacts, once each, on the CPU reference, over the window the GPU's ended at.
Field reference(const Case& c, std::uint32_t g, const Result& gpu) {
    Field f;
    f.texel = g == 0u ? kRippleTexel : kWakeTexel;
    f.origin = gpu.grid[g].origin;
    RippleGrid grid(kRippleSize, f.texel, {static_cast<float>(f.origin[0]) * f.texel, static_cast<float>(f.origin[1]) * f.texel});
    for (std::uint32_t step = 0; step < c.steps; ++step) {
        std::vector<RippleInjector> now;
        for (const RippleInjector& j : c.contacts_at(step)) {
            now.push_back(j);
        }
        if (c.fall) {
            const float time = static_cast<float>(step) / kGameStepRate;
            for (const std::array<float, 8>& p : gpu.plunges) {
                RippleInjector j;
                j.position = {p[0], 0.0f, p[1]};
                j.radius = p[2];
                j.strength = p[3] * std::sin(p[4] * time + p[5]);
                now.push_back(j);
            }
        }
        inject_ripples(grid, now);
        if (g == 1u && step % 2u != 0u) {
            continue;  // the wake grid moves on every second game step; what stirred it in between is kept for that one
        }
        for (std::uint32_t s = 0; s < (g == 0u ? kRippleSubsteps : 1u); ++s) {
            ripple_substep(grid, g == 0u ? 1.0f / (kGameStepRate * static_cast<float>(kRippleSubsteps)) : 2.0f / kGameStepRate);
        }
    }
    f.height = grid.now;
    return f;
}

struct Verdict {
    std::string why;  // empty: the link holds
    float gpu = 0.0f, cpu = 0.0f, share = 1.0f, off = 0.0f;
};
Verdict compare(const Field& gpu, const Field& cpu, const char* grid) {
    Verdict v;
    v.gpu = gpu.peak();
    v.cpu = cpu.peak();
    double gc = 0.0, cc = 0.0;
    for (std::size_t i = 0; i < gpu.height.size(); ++i) {
        gc += static_cast<double>(gpu.height[i]) * cpu.height[i];
        cc += static_cast<double>(cpu.height[i]) * cpu.height[i];
        v.off = std::max(v.off, std::fabs(gpu.height[i] - cpu.height[i]));
    }
    v.share = cc > 0.0 ? static_cast<float>(gc / cc) : (v.gpu > 0.0f ? std::numeric_limits<float>::infinity() : 1.0f);
    const std::string on = std::string(" (") + grid + " grid)";
    if (v.off <= 2e-3f * v.cpu + 1e-5f) {
        return v;
    }
    if (v.cpu == 0.0f) {
        v.why = "a ripple without a contact" + on;
    } else if (v.gpu == 0.0f) {
        v.why = "MISSING: the contacts left no ripple" + on;
    } else if (std::fabs(v.share - 2.0f) < 0.02f) {
        v.why = "DUPLICATE: every contact answered twice" + on;
    } else {
        v.why = "another field than the contacts make" + on;
    }
    return v;
}

std::vector<Case> all_cases() {
    const Vec2 at{100.0f, 50.0f};
    RippleInjector touch;
    touch.position = {140.0f, 0.0f, 74.0f};
    touch.radius = 30.0f;
    touch.strength = 6.0f;
    const std::vector<std::vector<RippleInjector>> once{{}, {}, {touch}};
    Case run{"run", 30u, 1u, {}, {}, false};
    for (std::uint32_t s = 0; s < run.steps; ++s) {
        const Vec2 p{at.x + 10.0f * static_cast<float>(s), at.y + 2.0f * static_cast<float>(s)};
        RippleInjector foot;
        foot.position = {p.x, 0.0f, p.y};
        foot.strength = 1.5f;
        run.centre.push_back(p);
        run.contacts.push_back({foot});
    }
    Case fall{"fall", 12u, 1u, {}, {at}, true};
    WaterGpuStage stage;
    const std::vector<std::byte> pak = golden(true);
    (void)stage.load(pak);
    for (std::uint32_t i = 0; i < stage.data().bodies().size(); ++i) {
        if ((stage.data().bodies()[i].flags & kNfldBodyFall) != 0u) {
            const WaterfallRibbonDesc r = stage.data().fall_desc(i);
            const Vec3 base = (r.lip.front() + r.lip.back()) * 0.5f + r.down * r.drop;
            fall.centre = {{base.x, base.z}};
        }
    }
    return {{"dry", 12u, 1u, {}, {at}, false}, {"touch", 30u, 1u, once, {at}, false}, run, fall, {"rate2", 30u, 2u, once, {at}, false},
            {"rate3", 30u, 3u, once, {at}, false}};
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0u);
    std::string shaders, plant;
    std::vector<std::string> only;
    bool hardware = false, put_in = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--hardware") {
            hardware = true;
        } else if (a == "--step-alone") {
            put_in = true;
        } else if (a == "--case" && i + 1 < argc) {
            only.emplace_back(argv[++i]);
        } else if (a == "--plant" && i + 1 < argc) {
            plant = argv[++i];
        } else if (shaders.empty() && !a.empty() && a[0] != '-') {
            shaders = a;
        } else {
            std::printf("not an argument: %s\n", a.c_str());
            return 2;
        }
    }
    if (shaders.empty() || (!plant.empty() && plant != "missing" && plant != "duplicate" && plant != "late")) {
        std::printf("galaxy_water_probe <folder of .dxil> [--case NAME]... [--hardware] [--step-alone] [--plant missing|duplicate|late]\n");
        return 2;
    }
    int broken = 0, ran = 0;
    try {
        const auto began = std::chrono::steady_clock::now();
        ProbeDevice device(shaders, hardware);
        std::printf("%-6s %8s %9s %9s %7s %9s %9s  %s\n", "case", "contacts", "gpu peak", "cpu peak", "share", "surface", "tilt deg", "verdict");
        for (const Case& c : all_cases()) {
            if ((put_in && c.fall) || (!only.empty() && std::find(only.begin(), only.end(), c.name) == only.end())) {
                continue;
            }
            ++ran;
            const Result wet = play(device, c, plant, put_in);
            Case still = c;
            still.contacts.clear();
            still.fall = false;
            const Result dry = play(device, still, "", put_in);
            std::vector<std::string> why;
            if (wet.no_input) {
                why.emplace_back("the pass has no input for a contact");
            }
            const Verdict ripple = compare(wet.grid[0], reference(c, 0u, wet), "ripple");
            for (const Verdict& v : {ripple, compare(wet.grid[1], reference(c, 1u, wet), "wake")}) {
                if (!v.why.empty()) {
                    why.push_back(v.why);
                }
            }
            // The surface the tracer is given: how far the ripples moved and turned the innermost ring.
            float moved = 0.0f, tilt = 0.0f;
            for (std::size_t i = 0; i < wet.ring.size() && i < dry.ring.size(); ++i) {
                moved = std::max(moved, length(wet.ring[i].position - dry.ring[i].position));
                tilt = std::max(tilt, 2.0f * std::asin(std::min(0.5f * length(wet.ring[i].normal - dry.ring[i].normal), 1.0f)) * 57.29578f);
            }
            if (wet.misplaced != 0u) {
                why.push_back(std::to_string(wet.misplaced) + " records of the falls lie past the slots a step fills");
            }
            if (ripple.cpu == 0.0f && (c.fall || !c.contacts.empty())) {
                why.emplace_back("the case asks for a ripple and its reference has none: nothing was tested");
            }
            if (ripple.cpu > 0.0f && ripple.why.empty() && !c.fall && !(moved > 0.0f && tilt > 0.0f)) {
                why.emplace_back("the ripple is not on the surface's mesh");
            }
            std::printf("%-6s %8u %9.4f %9.4f %7.3f %9.4f %9.3f  %s\n", c.name, wet.fed, ripple.gpu, ripple.cpu, ripple.share, moved, tilt,
                        why.empty() ? "holds" : why.front().c_str());
            for (std::size_t i = 1; i < why.size(); ++i) {
                std::printf("%-63s  %s\n", "", why[i].c_str());
            }
            broken += why.empty() ? 0 : 1;
        }
        std::printf("%d of %d cases hold; %.2f s\n", ran - broken, ran,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
    } catch (const ProbeNoDevice& e) {
        std::printf("no device to run on, skipped: %s\n", e.what());
        return 77;
    } catch (const std::exception& e) {
        std::printf("the probe could not run: %s\n", e.what());
        return 2;
    }
    return ran == 0 ? 2 : broken != 0 ? 1 : 0;
}
