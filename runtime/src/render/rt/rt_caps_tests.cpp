// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ray tracing capability record (rt_caps.h): a device traces only when it reports everything the tracer needs, each
// missing piece has its own reason, unified memory refuses nothing, the stored record reads back as set, and a Direct3D 12
// build holds the tracer's shaders.
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/program_table.h"
#include "render/rt/rt_backend_d3d12.h"
#if defined(GALAXY_RT_DXIL69)
#include "rt_shaders_dxil69.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <iostream>
#include <thread>
#include <vector>

namespace galaxy::render {
// The game reads a dev run's shaders from dev/ beside the program under its diagnostics (program_table.cpp); a test has
// no such folder, so the table it reads is the one linked.
bool dev_shader_file(const char*, std::vector<unsigned char>& into) {
    into.clear();
    return false;
}
}  // namespace galaxy::render

namespace {

using galaxy::render::RtCaps;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

RtCaps full() {
    RtCaps caps;
    caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.shaders = caps.enabled = true;
    return caps;
}

bool each_missing_piece_refuses() {
    bool ok = expect(galaxy::render::rt_capable(full()), "a device with everything traces");
    ok &= expect(!galaxy::render::rt_capable(RtCaps{}), "a device with nothing does not");
    // empty_slots: a device that cannot leave a pass's slot empty (Vulkan without null descriptors) would read through
    // whatever an earlier pass left in a reused descriptor set.
    bool RtCaps::* const pieces[] = {&RtCaps::ray_queries, &RtCaps::acceleration_structures, &RtCaps::bindless, &RtCaps::shaders,
                                     &RtCaps::enabled, &RtCaps::empty_slots};
    constexpr unsigned kPieces = static_cast<unsigned>(std::size(pieces));
    const char* reasons[kPieces]{};
    for (unsigned i = 0; i < kPieces; ++i) {
        RtCaps caps = full();
        caps.*pieces[i] = false;
        reasons[i] = galaxy::render::rt_refusal(caps);
        ok &= expect(reasons[i] != nullptr && !galaxy::render::rt_capable(caps), "a missing piece refuses");
    }
    for (unsigned i = 0; ok && i < kPieces; ++i) {
        for (unsigned j = i + 1u; j < kPieces; ++j) {
            ok &= expect(std::strcmp(reasons[i], reasons[j]) != 0, "each missing piece has its own reason");
        }
    }
    return ok;
}

bool unified_memory_and_micromaps_refuse_nothing() {
    RtCaps caps = full();
    caps.unified_memory = true;
    bool ok = expect(galaxy::render::rt_capable(caps), "an integrated GPU that reports ray queries traces");
    caps.micromaps = true;
    ok &= expect(galaxy::render::rt_capable(caps), "micromaps are optional");
    return ok;
}

bool the_record_reads_back() {
    bool ok = true;
    for (unsigned bits = 0; bits < 512u; ++bits) {
        RtCaps caps;
        caps.ray_queries = (bits & 1u) != 0u;
        caps.acceleration_structures = (bits & 2u) != 0u;
        caps.bindless = (bits & 4u) != 0u;
        caps.shaders = (bits & 8u) != 0u;
        caps.micromaps = (bits & 16u) != 0u;
        caps.unified_memory = (bits & 32u) != 0u;
        caps.enabled = (bits & 64u) != 0u;
        caps.triangle_ids = (bits & 128u) != 0u;
        caps.empty_slots = (bits & 256u) != 0u;
        galaxy::render::set_rt_caps(caps);
        const RtCaps back = galaxy::render::rt_caps();
        ok &= back.ray_queries == caps.ray_queries && back.acceleration_structures == caps.acceleration_structures &&
              back.bindless == caps.bindless && back.shaders == caps.shaders && back.micromaps == caps.micromaps &&
              back.unified_memory == caps.unified_memory && back.enabled == caps.enabled &&
              back.triangle_ids == caps.triangle_ids && back.empty_slots == caps.empty_slots;
    }
    galaxy::render::set_rt_caps(RtCaps{});
    ok &= expect(galaxy::render::rt_caps().empty_slots, "a record never set leaves slots empty as Direct3D 12 does");
    return expect(ok, "every record reads back as it was set, the prepass's triangle numbers and empty slots too");
}

// A build with ray tracing (NEBULA_RAY_TRACING) holds every tracer shader; one without holds none.
bool the_build_holds_the_shaders() {
    const galaxy::render::RtShaderBytes probe = galaxy::render::rt_shader(galaxy::render::RtShader::Probe);
    bool ok = true;
    if (galaxy::render::rt_shaders_present()) {
        ok &= expect(probe.size > 4u && std::memcmp(probe.data, "DXBC", 4u) == 0, "the measuring shader is a DXIL container");
        // Every pass the start makes is one a cold driver cache compiles in seconds (RTQA-051): the reference's, made
        // at their first use under its diagnostics, are the developer's wait.
        for (unsigned index = 0; index < static_cast<unsigned>(galaxy::render::RtShader::Count); ++index) {
            const auto shader = static_cast<galaxy::render::RtShader>(index);
            const std::size_t size = galaxy::render::rt_shader(shader).size;
            if (!galaxy::render::rt_shader_made_on_first_use(shader) && size > galaxy::render::kRtStartPassBytesMost) {
                std::fprintf(stderr, "  %s: %zu bytes of DXIL\n", galaxy::render::kRtShaderNames[index], size);
                ok &= expect(false, "a pass made at the start holds at most kRtStartPassBytesMost of DXIL");
            }
        }
#if defined(GALAXY_RT_DXIL69)
        // The table of Shader Model 6.9 beside it: each pass, that model, no larger than the start allows. The other table is 6.6 throughout.
        ok &= expect(std::size(kRtShaders69) == static_cast<std::size_t>(galaxy::render::RtShader::Count), "the 6.9 table has every pass");
        for (unsigned index = 0; index < std::min<std::size_t>(std::size(kRtShaders69), static_cast<std::size_t>(galaxy::render::RtShader::Count)); ++index) {
            const auto shader = static_cast<galaxy::render::RtShader>(index);
            const galaxy::render::RtShaderBytes plain = galaxy::render::rt_shader(shader);
            ok &= expect(galaxy::render::rt::dxil_shader_model(kRtShaders69[index].data, kRtShaders69[index].size) == 69u &&
                             galaxy::render::rt::dxil_shader_model(static_cast<const unsigned char*>(plain.data), plain.size) == 66u,
                         "each table is of its own shader model");
            ok &= expect(galaxy::render::rt_shader_made_on_first_use(shader) || kRtShaders69[index].size <= galaxy::render::kRtStartPassBytesMost,
                         "a 6.9 pass made at the start holds at most kRtStartPassBytesMost of DXIL");
        }
#endif
    } else {
        ok &= expect(probe.size == 0u, "a build without ray tracing holds no tracer shader");
        galaxy::render::RtCaps caps;
        caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.enabled = true;
        ok &= expect(!galaxy::render::rt_capable(caps), "a build without ray tracing never traces");
    }
    ok &= expect(galaxy::render::rt_shader(galaxy::render::RtShader::Count).size == 0u, "a number past the table is empty");
    // The reference picture's passes, its running mean among them, are made at their first use; play's are not (C10).
    using galaxy::render::RtShader;
    ok &= expect(galaxy::render::rt_shader_made_on_first_use(RtShader::Accumulate) &&
                     galaxy::render::rt_shader_made_on_first_use(RtShader::Reference) &&
                     !galaxy::render::rt_shader_made_on_first_use(RtShader::Apply) &&
                     !galaxy::render::rt_shader_made_on_first_use(RtShader::Transmit),
                 "the reference's passes, Accumulate too, wait for their first use; play's are made at the start");
    // A diagnostic that draws them makes them with the start's, under its hold (gold-ref3, gold-ref-q1: NEB-N05).
    ok &= expect(galaxy::render::rt_shader_made_at_start(RtShader::Reference, true) &&
                     galaxy::render::rt_shader_made_at_start(RtShader::TransmitReference, true) &&
                     !galaxy::render::rt_shader_made_at_start(RtShader::Reference, false) &&
                     galaxy::render::rt_shader_made_at_start(RtShader::Apply, false),
                 "a reference drawn makes its passes at the start; play leaves them to their first use");
    // The signals' measure: with the start's where the run asks for it (in play the back end compiles nothing, and it was refused
    // in every frame), none of it in any other run.
    for (const std::uint32_t asked : {0u, std::uint32_t{galaxy::kRtDiagnosePassTimes}, std::uint32_t{galaxy::kRtDiagnoseSignals},
                                      std::uint32_t{1u} << galaxy::kRtDiagnoseSignalShift}) {
        galaxy::g_launch_args.rt_diagnostics = asked;
        for (const RtShader measure : {RtShader::Signals, RtShader::SignalsLight}) {
            ok &= expect(galaxy::render::rt_shader_made_at_start(measure, false) ==
                             ((asked & (galaxy::kRtDiagnoseSignals | galaxy::kRtDiagnoseSignal)) != 0u),
                         "the signals' measure is made at the start where the run asks for it, and only there");
        }
    }
    galaxy::g_launch_args.rt_diagnostics = 0u;
    // The hold's watch: a slow start that moves (a pass made every 20 s for 200 s) holds on; a frozen one (nothing made
    // for 61 s) ends; a pass made after a long still starts the count again.
    {
        using clock = std::chrono::steady_clock;
        const clock::time_point t0{};
        galaxy::render::RtHoldWatch moving{0u, t0};
        bool ended = false;
        for (std::uint32_t s = 1u; s <= 200u; ++s) {
            ended |= moving.still_too_long(s / 20u, t0 + std::chrono::seconds(s));
        }
        ok &= expect(!ended, "a hold whose passes keep being made never ends on its own");
        galaxy::render::RtHoldWatch frozen{3u, t0};
        ok &= expect(!frozen.still_too_long(3u, t0 + std::chrono::seconds(59)) && frozen.still_too_long(3u, t0 + std::chrono::seconds(61)),
                     "a hold with no pass made for over 60 s ends (a frozen compile)");
        ok &= expect(!frozen.still_too_long(4u, t0 + std::chrono::seconds(62)) && !frozen.still_too_long(4u, t0 + std::chrono::seconds(121)) &&
                         frozen.still_too_long(4u, t0 + std::chrono::seconds(123)),
                     "a pass made starts the count again");
    }
    return ok;
}

}  // namespace

// A start's making (RtMaking): not done while one pass is still being made, and that pass is counted as being made; a pass
// refused makes the making refused.
bool the_start_waits_for_every_pass() {
    using galaxy::render::RtShader;
    bool ok = true;
    const std::vector<unsigned> passes = {static_cast<unsigned>(RtShader::Sun), static_cast<unsigned>(RtShader::Transmit),
                                          static_cast<unsigned>(RtShader::Apply), static_cast<unsigned>(RtShader::Clear)};
    const auto until = [](auto done) {
        const auto start = std::chrono::steady_clock::now();
        while (!done() && std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
            std::this_thread::yield();
        }
        return done();
    };
    {
        std::atomic<bool> release{false};
        galaxy::render::RtMaking making;
        making.begin(passes, [&](unsigned p) {
            if (p == static_cast<unsigned>(RtShader::Transmit)) {
                until([&] { return release.load(); });
            }
            return true;
        });
        ok &= expect(until([&] { return galaxy::render::g_rt_pipelines_making.load() == 1u; }), "transmit held is the one pass left");
        ok &= expect(making.result() == 0, "the making is not done while transmit is held");
        release.store(true);
        making.wait();
        ok &= expect(making.result() == 1, "then every one made");
        ok &= expect(galaxy::render::g_rt_pipelines_making.load() == 0u, "and none is left");
    }
    {
        galaxy::render::RtMaking making;
        making.begin(passes, [](unsigned p) { return p != static_cast<unsigned>(RtShader::Apply); });
        making.wait();
        ok &= expect(making.result() < 0, "one refused: the making refused");
        ok &= expect(galaxy::render::g_rt_pipelines_making.load() == 0u, "a refused pass is not waited for either");
    }
    return ok;
}

// Ray tracing turned off while its passes are being made (RtMaking::let_go, TO-PEER 55): nobody waits, the compiles begun go
// on and the rest are left out; on again, each pass is made once and the making ends made.
bool a_start_let_go_is_taken_up_again() {
    using galaxy::render::RtShader;
    bool ok = true;
    constexpr unsigned kMany = static_cast<unsigned>(RtShader::Count);
    std::vector<unsigned> passes;
    for (unsigned p = 0; p < kMany; ++p) {
        passes.push_back(p);
    }
    std::atomic<bool> release{false};
    std::atomic<unsigned> begun{0u};
    std::array<std::atomic<unsigned>, kMany> made{};
    const auto until = [](auto done) {
        const auto start = std::chrono::steady_clock::now();
        while (!done() && std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
            std::this_thread::yield();
        }
        return done();
    };
    const unsigned processors = std::thread::hardware_concurrency();
    const unsigned workers = std::min(kMany, processors > 2u ? processors - 2u : 1u);
    galaxy::render::RtMaking making;
    making.begin(passes, [&](unsigned p) {
        begun.fetch_add(1u);
        until([&] { return release.load(); });  // a compile that takes its time
        made[p].fetch_add(1u);
        return true;
    });
    ok &= expect(until([&] { return begun.load() == workers; }), "each thread has a compile");
    const auto off = std::chrono::steady_clock::now();
    making.let_go();
    ok &= expect(!making.resume() && making.busy() && making.result() == 0, "let go while compiles go on: not made, and none begun");
    ok &= expect(std::chrono::steady_clock::now() - off < std::chrono::seconds(1), "letting go waits for no compile");
    release.store(true);
    ok &= expect(until([&] { return !making.busy(); }), "the compiles begun end");
    ok &= expect(begun.load() == workers && !making.resume(), "nothing more is begun while it is let go");
    ok &= expect(workers == kMany ? making.result() == 1 : making.result() == 0, "what was left out is neither made nor refused");
    ok &= expect(galaxy::render::g_rt_pipelines_making.load() == 0u, "and no load waits for it");
    making.take_up();
    (void)making.resume();
    making.wait();
    bool once = true;
    for (const std::atomic<unsigned>& count : made) {
        once &= count.load() == 1u;
    }
    ok &= expect(once && making.result() == 1, "on again: every pass made, each once");
    return ok;
}

int main() {
    bool ok = each_missing_piece_refuses();
    ok &= unified_memory_and_micromaps_refuse_nothing();
    ok &= the_record_reads_back();
    ok &= the_build_holds_the_shaders();
    ok &= the_start_waits_for_every_pass();
    ok &= a_start_let_go_is_taken_up_again();
    if (ok) {
        std::cout << "rt caps tests passed\n";
    }
    return ok ? 0 : 1;
}
