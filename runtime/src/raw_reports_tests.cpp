// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A raw device closed by its mod at each moment it can be (galaxy/input/mod_raw_reports.h, C-13): it is freed exactly once, never while its
// events are still being delivered, and no event follows the close.
#include "galaxy/input/mod_raw_reports.h"

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {

int failures = 0;
void expect(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what.c_str());
    ++failures;
}

// The kernel's part: one node, queued or idle; a call runs the mod's function and says whether the mod is still there.
struct Device : galaxy::input::RawReports {
    ~Device() { ++freed; }
    static inline int freed = 0;
};
bool queued = false;
bool mod_gone = false;
std::function<void(const LumaEvent&)> heard;

int32_t post(LumaEventNode* node) {
    node->state = 1u;
    queued = true;
    return LUMA_OK;
}
int32_t call(const LumaMod*, const char*, LumaEventFn, void*, const LumaEvent* event) {
    if (mod_gone) return LUMA_E_CANCELLED;
    heard(*event);
    return mod_gone ? LUMA_E_CANCELLED : LUMA_OK;
}
LumaServiceKernel kernel() {
    LumaServiceKernel k{};
    k.size = sizeof(k);
    k.post = post;
    k.call = call;
    return k;
}

struct Run {
    LumaServiceKernel k = kernel();
    Device* device = new Device();
    std::vector<std::string> events;
    Run() {
        Device::freed = 0;
        queued = mod_gone = false;
        heard = [this](const LumaEvent& event) { note(event); };
    }
    void note(const LumaEvent& event) {
        events.push_back(event.status == LUMA_E_CLOSED ? "closed" : std::string(static_cast<const char*>(event.data), event.data_size) + (event.value != 0 ? "+" + std::to_string(event.value) : ""));
    }
    void push(const std::string& text) {
        device->push(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
        post(&device->node);
    }
    // A frame, as deliverMod has it: the node is idle before its deliver runs.
    void frame() {
        if (!queued) return;
        queued = false;
        device->node.state = 0u;
        if (device->deliver(&k)) delete device;
    }
    void drop() {
        queued = false;
        device->node.state = 0u;
        if (device->drop()) delete device;
    }
    void close() {
        if (device->close()) delete device;
    }
};

void in_its_event() {
    for (const bool last : {false, true}) {
        Run run;
        run.push("a");
        if (!last) run.push("b");
        run.device->push_gone();
        const std::string at = last ? "closed" : "a";
        bool early = false;
        heard = [&](const LumaEvent& event) {
            run.note(event);
            if (run.events.back() == at) {
                run.close();
                early = early || Device::freed != 0;
            }
        };
        run.frame();
        expect(!early, "not freed while its event runs (" + at + ")");
        expect(Device::freed == 1, "freed once its delivery ends (" + at + ")");
        expect(run.events.back() == at, "no event after the close (" + at + ")");
    }
}

void in_its_event_with_its_node_queued() {
    Run run;
    run.push("a");
    heard = [&](const LumaEvent& event) {
        run.note(event);
        run.push("b");  // the reader thread, before the close stops it
        run.close();
    };
    run.frame();
    expect(Device::freed == 0 && queued, "its queued node keeps it");
    run.frame();
    expect(Device::freed == 1 && run.events.size() == 1, "the next delivery frees it and tells nothing");
}

void with_its_mod() {
    // The mod stopped by a fault in its event: the kernel drops its queued node, then the provider closes its devices, both in the call.
    for (const bool waiting : {false, true}) {
        Run run;
        run.push("a");
        heard = [&](const LumaEvent& event) {
            run.note(event);
            if (waiting) {
                run.push("b");
                run.drop();
            }
            run.close();
            mod_gone = true;
        };
        run.frame();
        expect(Device::freed == 1 && run.events.size() == 1, waiting ? "freed once, its node dropped first" : "freed once with its mod");
    }
    Run run;
    run.push("a");
    run.close();
    expect(Device::freed == 0, "a queued device closed outside its event is kept");
    run.drop();
    expect(Device::freed == 1 && run.events.empty(), "and freed by the drop");
}

void at_rest() {
    Run run;
    run.close();
    expect(Device::freed == 1, "an idle device is freed at once");
}

void reports() {
    Run run;
    for (int n = 0; n < 70; ++n) run.push(std::to_string(n));
    run.device->push_gone();
    run.frame();
    expect(run.events.size() == 64 && run.events.front() == "6+6" && run.events.back() == "69", "the newest 64 are kept and the first says how many were dropped");
    expect(queued, "what is left waits for the next frame");
    run.frame();
    expect(run.events.size() == 65 && run.events.back() == "closed", "the end comes last, once");
    run.frame();
    expect(run.events.size() == 65 && !queued, "nothing more");
    const std::string longest(LUMA_INPUT_REPORT_MOST + 1u, 'x');
    unsigned flags = 0;
    heard = [&](const LumaEvent& event) {
        run.note(event);
        flags = event.flags;
    };
    run.push(longest);
    run.frame();
    expect(run.events.back().size() == LUMA_INPUT_REPORT_MOST && flags == 1u, "a report longer than the most is cut and says so");
    run.close();
}

}  // namespace

int main() {
    in_its_event();
    in_its_event_with_its_node_queued();
    with_its_mod();
    at_rest();
    reports();
    std::printf("raw reports tests %s\n", failures == 0 ? "passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
