// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ray-tracing record: the game side's rules (native/petari/include/Game/Util/RtRecord.hpp, the code the game module runs)
// and the bridge that finds and reads it (rt_game_bridge.h), against a stand-in for the game module.
#include "rt_game_bridge.h"

#include "../../native/petari/include/Game/Util/RtRecord.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <thread>

namespace {

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

// The stand-in for the game module: its one exported record and its export.
NebulaRtSignals g_fake = {NEBULA_RT_SIGNALS_VERSION, static_cast<std::uint32_t>(sizeof(NebulaRtSignals))};
const NebulaRtSignals* fake_export() {
    return &g_fake;
}
NebulaRtSignals g_other_version = {NEBULA_RT_SIGNALS_VERSION + 1u, static_cast<std::uint32_t>(sizeof(NebulaRtSignals))};
const NebulaRtSignals* other_version_export() {
    return &g_other_version;
}
NebulaRtSignals g_other_size = {NEBULA_RT_SIGNALS_VERSION, static_cast<std::uint32_t>(sizeof(NebulaRtSignals)) - 8u};
const NebulaRtSignals* other_size_export() {
    return &g_other_size;
}
const NebulaRtSignals* null_export() {
    return nullptr;
}
// The stand-in's nebula_rt_set_tracing: the last value it was given and how many times it was called.
std::uint32_t g_tracing_last = 0xdeadbeefu;
int g_tracing_calls = 0;
void fake_set_tracing(std::uint32_t on) {
    g_tracing_last = on;
    ++g_tracing_calls;
}
// The stand-in's nebula_picture_takes: the last bits it was given and how many times it was called.
std::uint32_t g_takes_last = 0xdeadbeefu;
int g_takes_calls = 0;
void fake_picture_takes(std::uint32_t bits) {
    g_takes_last = bits;
    ++g_takes_calls;
}
// A module with all its exports (the record from `Export`), and one whose only export is the record.
template <const NebulaRtSignals* (*Export)(void)>
void* resolver_with_setter(const char* name) {
    if (std::strcmp(name, NEBULA_RT_SET_TRACING_EXPORT) == 0) return reinterpret_cast<void*>(&fake_set_tracing);
    if (std::strcmp(name, NEBULA_PICTURE_TAKES_EXPORT) == 0) return reinterpret_cast<void*>(&fake_picture_takes);
    return std::strcmp(name, NEBULA_RT_SIGNALS_EXPORT) == 0 ? reinterpret_cast<void*>(Export) : nullptr;
}

template <const NebulaRtSignals* (*Export)(void)>
void* resolver_of(const char* name) {
    return std::strcmp(name, NEBULA_RT_SIGNALS_EXPORT) == 0 ? reinterpret_cast<void*>(Export) : nullptr;
}
void* resolver_with_nothing(const char*) {
    return nullptr;
}
// A module whose export is some other name.
void* resolver_other_name(const char* name) {
    return std::strcmp(name, "nebula_game_attach") == 0 ? reinterpret_cast<void*>(&fake_export) : nullptr;
}

NebulaRtLight light_of(std::uint64_t id, float x) {
    NebulaRtLight light = {};
    light.id = id;
    light.kind = NEBULA_RT_LIGHT_ACTOR;
    light.position[0] = x;
    light.reach = x * 2.0f;
    return light;
}

// What the game side does with a record: a frame's lights and shadows into a working record, published.
void test_record_rules() {
    auto work = std::make_unique<NebulaRtSignals>();
    auto out = std::make_unique<NebulaRtSignals>(NebulaRtSignals{NEBULA_RT_SIGNALS_VERSION, static_cast<std::uint32_t>(sizeof(NebulaRtSignals))});
    RtRecord::beginFrame(*work);
    expect(work->light_count == 0 && work->drop_shadow_count == 0, "a new frame starts empty");
    for (std::uint32_t i = 0; i < NEBULA_RT_MAX_LIGHTS + 5u; ++i) {
        RtRecord::addLight(*work, light_of(i + 1u, static_cast<float>(i)));
    }
    expect(work->light_count == NEBULA_RT_MAX_LIGHTS, "lights stop at the capacity");
    expect(work->light_overflow == 5u, "the lights that did not fit are counted");
    expect(work->lights[NEBULA_RT_MAX_LIGHTS - 1u].id == NEBULA_RT_MAX_LIGHTS, "the first lights are the ones kept");
    for (std::uint32_t i = 0; i < NEBULA_RT_MAX_DROP_SHADOWS + 2u; ++i) {
        NebulaRtDropShadow drop = {};
        drop.length = static_cast<float>(i);
        drop.volume = i + 1u;
        RtRecord::addDropShadow(*work, drop);
    }
    expect(work->drop_shadow_count == NEBULA_RT_MAX_DROP_SHADOWS && work->drop_shadow_overflow == 2u,
           "drop shadows stop at the capacity and the rest are counted");

    work->camera_epoch = 7;
    work->scene_serial = 3;
    work->tracing = 1;
    work->landing.valid = 1;
    work->landing.feet[1] = 12.0f;
    work->landing.gravity[1] = -1.0f;
    RtRecord::publish(*out, *work);
    expect(out->sequence == 2u, "a publish moves the sequence from 0 to 2 (even: whole)");
    expect(out->frame == 1u, "and counts the frame");
    expect(out->version == NEBULA_RT_SIGNALS_VERSION && out->size == sizeof(NebulaRtSignals), "and leaves version and size alone");
    expect(out->light_count == NEBULA_RT_MAX_LIGHTS && out->lights[10].id == 11u, "the lights are published");
    expect(out->drop_shadow_count == NEBULA_RT_MAX_DROP_SHADOWS && out->drop_shadows[5].volume == 6u, "the drop shadows are published");
    expect(out->camera_epoch == 7u && out->scene_serial == 3u, "the camera epoch and scene count are published");
    expect(out->tracing == 1u, "the tracing echo is published");
    expect(out->landing.valid == 1u && out->landing.feet[1] == 12.0f && out->landing.gravity[1] == -1.0f, "the landing cue's input is published");

    RtRecord::beginFrame(*work);
    RtRecord::addLight(*work, light_of(99, 1.0f));
    RtRecord::publish(*out, *work);
    expect(out->sequence == 4u && out->frame == 2u, "the next publish: sequence 4, frame 2");
    expect(out->light_count == 1u && out->lights[0].id == 99u, "a later frame replaces the lights");
    expect(out->light_overflow == 0u && out->drop_shadow_count == 0u, "and its counts");
}

void test_bind() {
    galaxy::rt_game_unbind();
    expect(!galaxy::rt_game_bind(nullptr), "no resolver: not bound");
    galaxy::rt_game_unbind();

    expect(!galaxy::rt_game_bind(&resolver_with_nothing), "a module with no export: not bound");
    expect(!galaxy::rt_game_bind(&resolver_other_name), "another export's name is not asked for: not bound");
    expect(!galaxy::rt_game_bind(&resolver_of<null_export>), "an export that gives nothing: not bound");
    expect(!galaxy::rt_game_bind(&resolver_of<other_version_export>), "a record of another version is refused");
    expect(!galaxy::rt_game_bind(&resolver_of<other_size_export>), "a record of another size is refused");

    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "a module with the export, this version and size: bound");
    expect(galaxy::rt_game_signals() == &g_fake, "the record is the module's own");
    // A bind that fails forgets the one before.
    expect(!galaxy::rt_game_bind(&resolver_with_nothing), "a later failed bind: not bound");
    expect(galaxy::rt_game_signals() != &g_fake, "and the old record is forgotten");
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "bound again");
    galaxy::rt_game_unbind();
    expect(galaxy::rt_game_signals() != &g_fake, "unbound: the record is gone");
}

void test_set_tracing() {
    galaxy::rt_game_unbind();
    g_tracing_calls = 0;
    g_tracing_last = 0xdeadbeefu;

    // Nothing bound: a no-op, the module is not reached.
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 0, "set_tracing with no module bound reaches nothing");

    // A module with both exports: the value reaches it.
    expect(galaxy::rt_game_bind(&resolver_with_setter<fake_export>), "a module with the record and the tracing export: bound");
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 1 && g_tracing_last == 1u, "set_tracing(true) reaches the module's export as 1");
    galaxy::rt_game_set_tracing(false);
    expect(g_tracing_calls == 2 && g_tracing_last == 0u, "set_tracing(false) reaches the module's export as 0");

    // Unbound again: the export is forgotten with the record.
    galaxy::rt_game_unbind();
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 2, "after unbind set_tracing reaches nothing");

    // A module with the record but no tracing export: bound, and the call is a no-op.
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "a module with the record only: bound");
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 2, "an absent tracing export is a no-op");
    galaxy::rt_game_unbind();

    // A record of another version or size is refused, and its tracing export is never called.
    expect(!galaxy::rt_game_bind(&resolver_with_setter<other_version_export>), "another version: refused");
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 2, "a module with another record version is never called");
    expect(!galaxy::rt_game_bind(&resolver_with_setter<other_size_export>), "another size: refused");
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 2, "a module with another record size is never called");

    // A failed bind forgets the export of the module bound before.
    expect(galaxy::rt_game_bind(&resolver_with_setter<fake_export>), "bound again");
    expect(!galaxy::rt_game_bind(&resolver_with_nothing), "a later failed bind: not bound");
    galaxy::rt_game_set_tracing(true);
    expect(g_tracing_calls == 2, "and the old export is forgotten");
    galaxy::rt_game_unbind();
}

// What the picture takes (P0-4/P0-5): reaches a bound module's export as given, and nothing otherwise.
void test_picture_takes() {
    galaxy::rt_game_unbind();
    g_takes_calls = 0;
    g_takes_last = 0xdeadbeefu;
    galaxy::rt_game_set_picture_takes(NEBULA_PICTURE_TAKES_DECALS);
    expect(g_takes_calls == 0, "picture_takes with no module bound reaches nothing");
    expect(galaxy::rt_game_bind(&resolver_with_setter<fake_export>), "a module with the picture export: bound");
    galaxy::rt_game_set_picture_takes(NEBULA_PICTURE_TAKES_DECALS | NEBULA_PICTURE_TAKES_LENS);
    expect(g_takes_calls == 1 && g_takes_last == 3u, "both bits reach the module as given");
    galaxy::rt_game_set_picture_takes(0u);
    expect(g_takes_calls == 2 && g_takes_last == 0u, "none: the game draws both itself");
    // The occlusion (P0-4): RtSignals.h's NEBULA_PICTURE_TAKES_OCCLUSION is 4 (review/duo-1); the bridge's own constant the
    // same bit, apart from the other two.
    static_assert(galaxy::kPictureTakesOcclusion == 4u, "the occlusion bit is RtSignals.h's 4");
    static_assert((galaxy::kPictureTakesOcclusion & (NEBULA_PICTURE_TAKES_DECALS | NEBULA_PICTURE_TAKES_LENS)) == 0u,
                  "the occlusion bit is its own");
    galaxy::rt_game_set_picture_takes(NEBULA_PICTURE_TAKES_DECALS | galaxy::kPictureTakesOcclusion);
    expect(g_takes_calls == 3 && g_takes_last == 5u, "decals and the occlusion reach the module as given");
    galaxy::rt_game_set_picture_takes(galaxy::kPictureTakesOcclusion);
    expect(g_takes_calls == 4 && g_takes_last == 4u, "the occlusion alone (no tracer, the screen's running)");
    galaxy::rt_game_unbind();
    galaxy::rt_game_set_picture_takes(NEBULA_PICTURE_TAKES_DECALS);
    expect(g_takes_calls == 4, "after unbind picture_takes reaches nothing");
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "a module with the record only: bound");
    galaxy::rt_game_set_picture_takes(NEBULA_PICTURE_TAKES_DECALS);
    expect(g_takes_calls == 4, "an absent picture export is a no-op");
    galaxy::rt_game_unbind();
}

void test_absent() {
    galaxy::rt_game_unbind();
    // This program is not the game: no loaded module has the export, so nothing binds.
    expect(!galaxy::rt_game_bind_loaded(), "no game module loaded: not bound");
    expect(galaxy::rt_game_signals() == nullptr, "and the record is null");
    NebulaRtSignals out = {};
    expect(!galaxy::rt_game_read(&out), "and a read gives nothing");
}

void test_read() {
    auto work = std::make_unique<NebulaRtSignals>();
    auto copy = std::make_unique<NebulaRtSignals>();
    g_fake.sequence = 0;
    g_fake.frame = 0;
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "bound for the reads");
    expect(!galaxy::rt_game_read(copy.get()), "before the game's first publish: nothing to read");
    expect(!galaxy::rt_game_read(nullptr), "no destination: false");

    RtRecord::beginFrame(*work);
    RtRecord::addLight(*work, light_of(5, 3.0f));
    work->camera_epoch = 2;
    RtRecord::publish(g_fake, *work);
    expect(galaxy::rt_game_read(copy.get()), "after a publish: a read");
    expect(copy->light_count == 1u && copy->lights[0].id == 5u && copy->camera_epoch == 2u && copy->frame == 1u, "the copy is the published record");
    expect(copy->sequence == 2u && copy->version == NEBULA_RT_SIGNALS_VERSION, "with its sequence and version");

    // The game in the middle of a publish (an odd sequence): no read.
    g_fake.sequence = 3u;
    expect(!galaxy::rt_game_read(copy.get()), "an odd sequence: the read gives up rather than a torn copy");
    g_fake.sequence = 2u;
    expect(galaxy::rt_game_read(copy.get()), "even again: read");

    // A count past the capacity (a torn header) is never read past: the read gives up.
    g_fake.light_count = 0xffffffffu;
    expect(!galaxy::rt_game_read(copy.get()), "a count past the capacity is refused, not read past");
    g_fake.light_count = 1u;
    galaxy::rt_game_unbind();
}

// The record taken as each frame list is handed over (rt_game_capture) is the one a later read for that list gets, whatever
// the game has published since; a list with none taken (or taken before any publish) reads the live record.
void test_taken() {
    auto work = std::make_unique<NebulaRtSignals>();
    auto copy = std::make_unique<NebulaRtSignals>();
    g_fake.sequence = 0;
    g_fake.frame = 0;
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "bound for the taken records");
    bool taken = true;
    galaxy::rt_game_capture(40u);  // before any publish: nothing taken
    expect(!galaxy::rt_game_read_for(40u, copy.get(), &taken) && !taken, "a list taken before the first publish: no record, none taken");
    RtRecord::beginFrame(*work);
    RtRecord::addLight(*work, light_of(7, 1.0f));
    work->landing.feet[0] = 41.0f;
    RtRecord::publish(g_fake, *work);
    galaxy::rt_game_capture(41u);
    // The game goes on to its next step and publishes it before the renderer walks list 41.
    RtRecord::beginFrame(*work);
    RtRecord::addLight(*work, light_of(8, 1.0f));
    RtRecord::addLight(*work, light_of(9, 1.0f));
    work->landing.feet[0] = 42.0f;
    RtRecord::publish(g_fake, *work);
    expect(galaxy::rt_game_read_for(41u, copy.get(), &taken) && taken, "list 41 reads the record taken with it");
    expect(copy->light_count == 1u && copy->lights[0].id == 7u && copy->landing.feet[0] == 41.0f && copy->frame == 1u,
           "its own step's lamps and landing, not the newer publish");
    expect(galaxy::rt_game_read_for(42u, copy.get(), &taken) && !taken && copy->light_count == 2u && copy->frame == 2u,
           "a list with nothing taken reads the live record");
    galaxy::rt_game_capture(42u);
    galaxy::rt_game_capture(42u + 8u);  // eight steps on (the renderer fell behind): 42 keeps its own
    expect(galaxy::rt_game_read_for(42u, copy.get(), &taken) && taken, "a list eight steps old still reads its own record");
    galaxy::rt_game_capture(42u + 64u);  // the slot of 42 taken over by a list sixty-four later
    expect(galaxy::rt_game_read_for(42u, copy.get(), &taken) && !taken, "a slot taken over by a later list is not read for an older one");
    galaxy::rt_game_unbind();
    expect(!galaxy::rt_game_read_for(41u, copy.get(), &taken) && !taken, "unbound: the taken records are forgotten");
}

// A read lost to the game's publishing gives the last whole record of the stage, and only that: none before the first
// publish, none of another stage, none once the module is gone.
void test_held() {
    auto work = std::make_unique<NebulaRtSignals>();
    auto copy = std::make_unique<NebulaRtSignals>();
    galaxy::RtSignalsReader reader;
    bool taken = false, held = true;
    int tries = 0;
    g_fake.sequence = 0;
    g_fake.frame = 0;
    expect(galaxy::rt_game_bind(&resolver_of<fake_export>), "bound for the held record");
    expect(!reader.read(1u, 5u, copy.get(), &taken, &tries, &held) && !held, "before the first publish: nothing is held");
    g_fake.sequence = 1u;  // mid-publish with nothing read yet in the stage
    expect(!reader.read(1u, 5u, copy.get(), &taken, &tries, &held) && !held && tries > 1, "every try lost, none read before: nothing");
    g_fake.sequence = 0u;
    RtRecord::beginFrame(*work);
    RtRecord::addLight(*work, light_of(5, 3.0f));
    RtRecord::publish(g_fake, *work);
    expect(reader.read(1u, 5u, copy.get(), &taken, &tries, &held) && !held && copy->light_count == 1u, "a whole record is read as it is");
    const std::uint32_t whole = g_fake.sequence;
    g_fake.sequence = whole + 1u;
    copy->light_count = 0u;
    expect(reader.read(2u, 5u, copy.get(), &taken, &tries, &held) && held && copy->light_count == 1u && copy->lights[0].id == 5u,
           "every try lost: the stage's last whole record");
    expect(!reader.read(3u, 6u, copy.get(), &taken, &tries, &held) && !held, "another stage: the last one's record is not its");
    expect(!reader.read(4u, 5u, copy.get(), &taken, &tries, &held), "and the first stage begun again starts with none");
    g_fake.sequence = whole;
    expect(reader.read(5u, 5u, copy.get(), &taken, &tries, &held) && !held, "even again: read");
    g_fake.sequence = 0u;
    expect(!reader.read(6u, 5u, copy.get(), &taken, &tries, &held) && !held, "a record begun again (never published): nothing is held");
    g_fake.sequence = whole;
    galaxy::rt_game_unbind();
    expect(!reader.read(7u, 5u, copy.get(), &taken, &tries, &held), "unbound: nothing is held");
}

// A writer thread publishes records whose every field says its frame number; a reader never gets two numbers in one copy.
void test_threads() {
    auto reader_copy = std::make_unique<NebulaRtSignals>();
    auto source = std::make_unique<NebulaRtSignals>(NebulaRtSignals{NEBULA_RT_SIGNALS_VERSION, static_cast<std::uint32_t>(sizeof(NebulaRtSignals))});
    static NebulaRtSignals* g_source = nullptr;
    g_source = source.get();
    expect(galaxy::rt_game_bind([](const char*) -> void* {
        return reinterpret_cast<void*>(+[]() -> const NebulaRtSignals* { return g_source; });
    }),
           "bound to the threaded record");
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        auto work = std::make_unique<NebulaRtSignals>();
        std::uint32_t n = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            ++n;
            RtRecord::beginFrame(*work);
            const std::uint32_t count = 1u + n % 40u;
            for (std::uint32_t i = 0; i < count; ++i) {
                RtRecord::addLight(*work, light_of(n, static_cast<float>(n)));
            }
            work->camera_epoch = n;
            work->landing.feet[0] = static_cast<float>(n);
            RtRecord::publish(*g_source, *work);
            // The game publishes once a frame; a writer with no pause would never leave the reader a whole record.
            std::this_thread::sleep_for(std::chrono::microseconds(150));
        }
    });
    std::uint32_t reads = 0;
    std::uint32_t bad = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    while (std::chrono::steady_clock::now() < until) {
        if (!galaxy::rt_game_read(reader_copy.get())) continue;
        ++reads;
        const std::uint32_t n = reader_copy->camera_epoch;
        bool whole = reader_copy->landing.feet[0] == static_cast<float>(n) && reader_copy->light_count == 1u + n % 40u &&
                     (reader_copy->sequence & 1u) == 0u;
        for (std::uint32_t k = 0; k < reader_copy->light_count && whole; ++k) {
            whole = reader_copy->lights[k].id == n && reader_copy->lights[k].position[0] == static_cast<float>(n);
        }
        if (!whole) ++bad;
    }
    stop.store(true);
    writer.join();
    galaxy::rt_game_unbind();
    expect(reads > 0u, "the reader got records while the game published");
    expect(bad == 0u, "no read ever mixed two frames");
}

}  // namespace

int main() {
    test_record_rules();
    test_bind();
    test_set_tracing();
    test_picture_takes();
    test_absent();
    test_read();
    test_taken();
    test_held();
    test_threads();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "rt game bridge tests passed\n";
    return 0;
}
