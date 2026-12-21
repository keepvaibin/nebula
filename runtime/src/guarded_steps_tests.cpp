// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Work on a thread of its own with a throw planted at each of its places (guarded_steps.h, C-14): every item still has its
// outcome, every last step still runs, and the thread ends.
#include "galaxy/guarded_steps.h"
#include "galaxy/ui/background_read.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n", what);
}
// A page's reading beside the menu (ui/background_read.h, C-15): the page never waits for one, one that began before a change
// is never shown, and one that threw leaves the next to be made.
void background_reads() {
    struct Disk {
        std::mutex mutex;
        std::condition_variable moved;
        int value = 1;
        bool held = false;
        int waiting = 0;
    } disk;
    const auto read = [&disk] {
        std::unique_lock<std::mutex> lock(disk.mutex);
        const int value = disk.value;  // the file as it was when the reading came to it
        ++disk.waiting;
        disk.moved.notify_all();
        disk.moved.wait(lock, [&] { return !disk.held; });
        --disk.waiting;
        if (value < 0) throw std::runtime_error("planted");
        return value;
    };
    const auto set = [&disk](int value, bool held) {
        const std::lock_guard<std::mutex> lock(disk.mutex);
        disk.value = value;
        disk.held = held;
        disk.moved.notify_all();
    };
    const auto reading = [&disk] {
        std::unique_lock<std::mutex> lock(disk.mutex);
        disk.moved.wait(lock, [&] { return disk.waiting != 0; });
    };
    galaxy::ui::BackgroundRead<int> page(read);
    const auto taken = [&page] {  // what the page has once no reading runs
        while (page.running()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return page.take().value_or(0);
    };
    page.ask();
    check(taken() == 1 && !page.take(), "a reading is given once");
    set(2, true);
    page.ask();
    reading();
    const auto before = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) check(!page.take(), "nothing is there while the disk is slow");
    check(std::chrono::steady_clock::now() - before < std::chrono::seconds(1), "and the page does not wait for it");
    {
        const std::lock_guard<std::mutex> lock(disk.mutex);
        disk.value = 3;  // a change after the running reading read the file
    }
    page.ask();
    set(3, false);
    check(taken() == 3, "the reading begun before the change is never shown");
    set(4, true);
    page.ask();
    reading();
    std::thread([&] { set(5, false); }).join();
    check(page.read_now() == 5, "a thread that may wait reads for itself");
    check(taken() == 0, "and the reading it overtook is dropped");
    set(-1, false);
    page.ask();
    check(taken() == 0, "a reading that threw gives nothing");
    set(6, false);
    page.ask();
    check(taken() == 6, "and the next one is made");
}
}  // namespace

int main() {
    background_reads();
    // Places: 0 and 1 the items, 2 an item's failed answer, 3 to 5 the last steps, 6 nowhere.
    for (int planted = 0; planted <= 6; ++planted) {
        std::atomic<int> answered{0}, shown{0}, done{0};
        std::vector<std::string> outcomes;
        const auto plant = [planted](int place) {
            if (place != planted) return;
            if (place % 2 == 0) throw std::runtime_error("planted");
            throw 7;  // not an exception of the library's
        };
        std::thread([&] {
            outcomes = galaxy::guarded_outcomes<std::string>(
                "a test's items", 2u,
                [&](std::size_t i) {
                    plant(static_cast<int>(i));
                    if (planted == 2 && i == 0u) throw std::runtime_error("planted");
                    return std::string("made");
                },
                [&](std::size_t) {
                    plant(2);
                    return std::string("failed");
                });
            galaxy::guarded_steps("a test's end", [&] { plant(3); ++answered; }, [&] { plant(4); ++shown; }, [&] { plant(5); }, [&] { ++done; });
        }).join();
        check(done == 1, "the last step runs whatever threw before it");
        check(answered == (planted == 3 ? 0 : 1) && shown == (planted == 4 ? 0 : 1), "each other step runs but the one that threw");
        if (planted == 2) {
            check(outcomes.size() == 1u && outcomes[0] == "made", "an answer that threw too leaves the other items' ");
        } else {
            check(outcomes.size() == 2u && outcomes[0] == (planted == 0 ? "failed" : "made") && outcomes[1] == (planted == 1 ? "failed" : "made"),
                  "an item that threw is told as failed, in its place");
        }
    }
    check(!galaxy::guarded_step("a test", [] { throw 1; }) && galaxy::guarded_step("a test", [] {}), "a step tells whether it ran");
    if (failures == 0) std::puts("guarded_steps: pass");
    return failures == 0 ? 0 : 1;
}
