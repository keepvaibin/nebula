// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The capture services (luma_capture.cpp) through their own tables, with a kernel and a device of this test's: a run that has
// no memory is the mod's event and never the game's end, the player can see which mod has a device, and a device is let go
// while the window is hidden. This computer's microphone and camera are never opened.
#include "galaxy/luma_capture_service.h"
#include "galaxy/test_wait.h"

#include <luma_capture.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace capture = galaxy::luma_capture;

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
}

std::mutex g_posted_lock;
std::vector<LumaEventNode*> g_posted;

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod* mod) { return reinterpret_cast<const char*>(mod); };
        out.mod_order = [](const LumaMod*) -> std::int32_t { return 0; };
        out.granted = [](const LumaMod*, const char*) -> std::int32_t { return 1; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod*, const char* where, std::uint32_t code, const char* const*, std::uint32_t) {
            std::printf("  (report %u at %s)\n", code, where);
        };
        out.post = [](LumaEventNode* node) -> std::int32_t {
            const std::lock_guard lock(g_posted_lock);
            g_posted.push_back(node);
            return LUMA_OK;
        };
        out.call = [](const LumaMod*, const char*, LumaEventFn fn, void* user, const LumaEvent* event) -> std::int32_t {
            fn(user, event);
            return LUMA_OK;
        };
        out.unknown_mod = [](const char*) {};
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;

        out.copy_text = [](const LumaMod*, const char* from, char* to, std::uint64_t room, std::uint64_t* length) -> std::int32_t {
            std::uint64_t n = 0;
            for (; n + 1u < room && from[n] != '\0'; ++n) to[n] = from[n];
            to[n] = '\0';
            *length = n;
            return from[n] == '\0' ? LUMA_OK : LUMA_E_TOO_LARGE;
        };
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

void deliver_all() {
    std::vector<LumaEventNode*> now;
    {
        const std::lock_guard lock(g_posted_lock);
        now.swap(g_posted);
    }
    for (LumaEventNode* node : now) node->deliver(node);
}

const LumaMod* mod(const char* id) { return reinterpret_cast<const LumaMod*>(id); }

struct Got {
    int samples = 0;
    float first = 0.0f;
    int ended = 0;
    std::int32_t status = LUMA_OK;
};

void on_event(void* user, const LumaEvent* event) {
    auto& got = *static_cast<Got*>(user);
    if (event->kind == LUMA_AUDIO_MICROPHONE_EVENT_SAMPLES) {
        if (got.samples++ == 0) got.first = static_cast<const float*>(event->data)[0];
    } else {
        ++got.ended;
        got.status = event->status;
    }
}

const LumaAudioMicrophoneService* g_microphone = nullptr;
const LumaCaptureCameraService* g_camera = nullptr;

LumaHandle open_microphone(const char* who, Got& got) {
    LumaAudioMicrophoneDesc desc{};
    desc.size = sizeof(desc);
    desc.channels = 1u;
    LumaHandle handle = 0;
    check(g_microphone->open(mod(who), &desc, on_event, &got, &handle) == LUMA_OK, std::string(who) + " opens the microphone");
    return handle;
}

// Whether it comes to be. Once something never came, what follows from it will not either: no more long waits.
template <typename F>
bool until(F done) {
    static bool gave_up = false;
    const bool came = galaxy::test_wait(
        [&] {
            deliver_all();
            return done();
        },
        std::chrono::milliseconds(5), gave_up ? std::chrono::milliseconds(100) : std::chrono::milliseconds(20000));
    gave_up |= !came;
    return came;
}

std::atomic<int> g_runs{0};
std::atomic<int> g_ended{0};

// A device that is there until it is to be let go.
std::int32_t steady(const capture::TestDevice& device) {
    ++g_runs;
    device.opened();
    while (!device.leave()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ++g_ended;
    return LUMA_OK;
}

void a_fault_is_the_mods_event() {
    capture::set_test_device([](const capture::TestDevice& device) -> std::int32_t {
        device.opened();
        throw std::bad_alloc();
    });
    Got got;
    (void)open_microphone("no-memory", got);
    check(until([&] { return got.ended == 1; }) && got.status == LUMA_E_MEMORY, "no memory on the device's thread is the mod's ENDED event");
    check(capture::devices_in_use().empty(), "and the device is no longer in use");
    capture::set_test_device([](const capture::TestDevice&) -> std::int32_t { throw std::runtime_error("a device's own"); });
    Got other;
    (void)open_microphone("thrown", other);
    check(until([&] { return other.ended == 1; }) && other.status == LUMA_E_IO, "anything else thrown there too");
}

void samples_reach_the_mod() {
    capture::set_test_device([](const capture::TestDevice& device) -> std::int32_t {
        device.opened();
        const std::vector<float> heard(LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES + 8u, 0.25f);
        device.heard(heard.data(), heard.size(), 1u, 48000u);
        while (!device.leave()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return LUMA_OK;
    });
    Got got;
    const LumaHandle handle = open_microphone("listener", got);
    check(until([&] { return got.samples == 1; }) && got.first == 0.25f, "what the device heard reaches the mod");
    check(g_microphone->close(mod("listener"), handle) == LUMA_OK, "and it closes");
}

void the_player_sees_who() {
    capture::set_test_device(steady);
    g_runs = g_ended = 0;
    Got one, two;
    const LumaHandle microphone = open_microphone("listener", one);
    check(until([] { return capture::devices_in_use().size() == 1u; }), "a microphone in use is told");
    LumaCaptureCameraDesc desc{};
    desc.size = sizeof(desc);
    LumaHandle camera = 0;
    check(g_camera->open(mod("watcher"), &desc, on_event, &two, &camera) == LUMA_OK, "the camera opens");
    check(until([] { return capture::devices_in_use() == std::vector<capture::DeviceInUse>{{"listener", false}, {"watcher", true}}; }),
          "each with its mod and which device");
    check(g_microphone->close(mod("listener"), microphone) == LUMA_OK &&
              capture::devices_in_use() == std::vector<capture::DeviceInUse>{{"watcher", true}},
          "closed: told no more");
    check(g_camera->close(mod("watcher"), camera) == LUMA_OK && capture::devices_in_use().empty(), "none in use");
    check(until([] { return g_ended == 2; }) && one.ended == 0 && two.ended == 0, "both let go, with no event after a close");
}

void a_hidden_window_lets_go() {
    capture::set_test_device(steady);
    g_runs = g_ended = 0;
    Got got;
    const LumaHandle handle = open_microphone("listener", got);
    check(until([] { return capture::devices_in_use().size() == 1u; }), "the window shown: in use");
    capture::set_window_hidden(true, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(g_ended == 0 && capture::devices_in_use().size() == 1u, "hidden, and the player allowed it: it goes on");
    capture::set_window_hidden(true, false);
    check(until([] { return g_ended == 1; }) && until([] { return capture::devices_in_use().empty(); }), "hidden: let go");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(g_runs == 1 && got.ended == 0, "and not opened again while it is hidden, nor ended for the mod");
    capture::set_window_hidden(false, false);
    check(until([] { return g_runs == 2 && capture::devices_in_use().size() == 1u; }), "back: opened again");
    capture::set_window_hidden(true, false);
    check(until([] { return g_ended == 2; }), "hidden again");
    check(g_microphone->close(mod("listener"), handle) == LUMA_OK, "a close while it is hidden");
    capture::set_window_hidden(false, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(g_runs == 2, "and it stays closed as the window comes back");

    // The system's own question to the player puts the app behind it on a phone: the device is not had then, nor missing.
    capture::set_test_device([](const capture::TestDevice& device) -> std::int32_t {
        if (++g_runs == 1) {
            capture::set_window_hidden(true, false);
            return LUMA_E_ABSENT;
        }
        device.opened();
        while (!device.leave()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return LUMA_OK;
    });
    g_runs = 0;
    Got asked;
    const LumaHandle again = open_microphone("asker", asked);
    check(until([] { return g_runs == 1; }), "the question is up");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    capture::set_window_hidden(false, false);
    check(until([] { return capture::devices_in_use().size() == 1u; }) && asked.ended == 0, "answered: the device is had, with no ENDED event");
    check(g_microphone->close(mod("asker"), again) == LUMA_OK, "and it closes");
}

std::string g_asked_for;

void the_list_and_a_chosen_one() {
    const std::vector<capture::ListedDevice> two = {{"id-a", "Desk microphone", false, 0u},
                                                    {"id-b", std::string(126, 'x') + "\xc3\xa9", true, 3u}};
    capture::set_test_device_list(&two);
    LumaAudioMicrophoneDevice out[3]{};
    for (LumaAudioMicrophoneDevice& one : out) one.size = sizeof(one);
    std::uint32_t found = 99;
    check(g_microphone->devices(mod("lister"), out, 3u, &found) == LUMA_OK && found == 2u, "two microphones");
    check(std::string(out[0].id) == "id-a" && std::string(out[0].name) == "Desk microphone" && out[0].is_default == 0u &&
              out[1].is_default == 1u && out[1].kind == 3u,
          "their ids, names, kinds and which is the default");
    check(std::string(out[1].name) == std::string(126, 'x'), "a long name is cut at a whole character");
    found = 99;
    check(g_microphone->devices(mod("lister"), nullptr, 0u, &found) == LUMA_OK && found == 2u, "capacity 0 counts");
    check(g_microphone->devices(mod("lister"), nullptr, 2u, &found) == LUMA_E_ARGUMENT, "a null out with room is refused");
    check(g_microphone->devices(mod("lister"), out, 3u, nullptr) == LUMA_E_ARGUMENT, "a null found is refused");
    out[0].size = 8u;
    check(g_microphone->devices(mod("lister"), out, 3u, &found) == LUMA_E_ARGUMENT, "a short struct is refused");
    capture::set_test_device_list(nullptr);

    capture::set_test_device([](const capture::TestDevice& device) -> std::int32_t {
        g_asked_for = device.id();
        device.opened();
        while (!device.leave()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return LUMA_OK;
    });
    LumaAudioMicrophoneDesc desc{};
    desc.size = sizeof(desc);
    desc.channels = 1u;
    Got got;
    LumaHandle handle = 0;
    check(g_microphone->open_device(mod("chooser"), "id-b", &desc, on_event, &got, &handle) == LUMA_OK, "a chosen one opens");
    check(until([] { return capture::devices_in_use().size() == 1u; }) && g_asked_for == "id-b", "the device of that id");
    check(g_microphone->close(mod("chooser"), handle) == LUMA_OK && until([] { return capture::devices_in_use().empty(); }), "closed");
    check(g_microphone->open_device(mod("chooser"), nullptr, &desc, on_event, &got, &handle) == LUMA_OK, "null is the default");
    check(until([] { return capture::devices_in_use().size() == 1u; }) && g_asked_for.empty(), "no id asked for");
    check(g_microphone->close(mod("chooser"), handle) == LUMA_OK, "closed again");
    const std::string long_id(300, 'a');
    check(g_microphone->open_device(mod("chooser"), long_id.c_str(), &desc, on_event, &got, &handle) == LUMA_E_ARGUMENT,
          "an id of 300 bytes is refused");
}

}  // namespace

int main() {
    for (const LumaServiceProvider* provider : capture::providers(nullptr)) {
        provider->registered(provider->user, &kernel());
        const std::string name = provider->name;
        if (name == LUMA_AUDIO_MICROPHONE_NAME) g_microphone = reinterpret_cast<const LumaAudioMicrophoneService*>(provider->table);
        if (name == LUMA_CAPTURE_CAMERA_NAME) g_camera = reinterpret_cast<const LumaCaptureCameraService*>(provider->table);
    }
    check(g_microphone != nullptr && g_camera != nullptr, "both services");
    if (g_microphone == nullptr || g_camera == nullptr) return 1;
    a_fault_is_the_mods_event();
    samples_reach_the_mod();
    the_player_sees_who();
    a_hidden_window_lets_go();
    the_list_and_a_chosen_one();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
