// What waits to be written to a HID controller (hid_output_queue.h), with made-up packets and a made-up handle that
// refuses, loses and delays them. GH/101: a light or a motor that was never sent was taken for shown.
#include "galaxy/hid_output_queue.h"
#include "galaxy/playstation_controller.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using galaxy::host::HidOutput;
using galaxy::host::HidOutputQueue;
namespace ps = galaxy::input::playstation;

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << "\n";
        ++g_failures;
    }
}

std::array<std::uint8_t, HidOutputQueue::kLargest + 1> report{};

// One byte reports, told apart by it.
bool add(HidOutputQueue& queue, std::uint8_t mark, HidOutput kind, bool replace = true) {
    report = {};
    report[0] = mark;
    return queue.add(report.data(), 1, 8, false, kind, replace);
}

std::vector<std::uint8_t> marks(HidOutputQueue& queue) {
    std::vector<std::uint8_t> got;
    while (auto next = queue.take()) got.push_back(next->bytes[0]);
    return got;
}

void test_refused() {
    HidOutputQueue queue;
    report.fill(7);
    expect(!queue.add(report.data(), 78, 64, false, HidOutput::Light), "a Bluetooth report does not fit a 64 byte handle");
    expect(!queue.add(report.data(), 0, 64, false, HidOutput::Motor) && !queue.add(nullptr, 4, 64, false, HidOutput::Motor),
           "nothing built, nothing sent");
    expect(!queue.add(report.data(), 32, HidOutputQueue::kLargest + 1, false, HidOutput::Motor), "a handle longer than any known");
    expect(queue.empty() && !queue.light_lost() && !queue.motor_lost(), "a refusal leaves nothing behind");
    expect(add(queue, 1, HidOutput::Light) && !queue.add(report.data(), 78, 64, false, HidOutput::Light) && queue.size() == 1u,
           "a refused colour does not take the place of the one waiting");
    queue.clear();

    // The handles Windows gives: the report's length is the link's, the padding the handle's.
    for (const std::size_t handle : {std::size_t{78}, std::size_t{547}, HidOutputQueue::kLargest}) {
        report.fill(7);
        expect(queue.add(report.data(), 78, handle, false, HidOutput::Light), "a Bluetooth handle takes a Bluetooth report");
        const auto sent = queue.take();
        bool zero = sent && sent->bytes.size() == handle && sent->bytes[77] == 7;
        for (std::size_t i = 78; zero && i < handle; ++i) zero = sent->bytes[i] == 0;
        expect(zero, "written at the handle's full length, zero past the report");
    }
    expect(queue.add(report.data(), 64, 2, true, HidOutput::Plain) && queue.take()->bytes.size() == 64u,
           "a feature report goes at its own length");
}

// Every pad, link and handle: either the whole report goes out or the caller is told it did not.
void test_pads() {
    for (const ps::Model model : {ps::Model::DualShock4, ps::Model::DualSense, ps::Model::DualSenseEdge}) {
        for (const ps::Transport link : {ps::Transport::Usb, ps::Transport::Bluetooth}) {
            ps::Effects light;
            light.apply_led = true;
            light.led = {9, 8, 7};
            std::array<std::uint8_t, HidOutputQueue::kLargest> out{};
            const std::size_t built = ps::build_pad_report(model, link, ps::Capabilities{}, light, out);
            for (const std::size_t handle : {2u, 31u, 32u, 47u, 48u, 64u, 77u, 78u, 547u, 600u, 601u}) {
                HidOutputQueue queue;
                const bool fits = built <= handle && handle <= HidOutputQueue::kLargest;
                expect(queue.add(out.data(), built, handle, false, HidOutput::Light) == fits && queue.empty() == !fits,
                       "refused exactly when the report does not fit");
            }
        }
    }
}

void test_order() {
    HidOutputQueue queue;
    expect(add(queue, 1, HidOutput::Plain) && add(queue, 2, HidOutput::Motor) && add(queue, 3, HidOutput::Light) &&
               add(queue, 4, HidOutput::Motor) && add(queue, 5, HidOutput::Light),
           "queued");
    expect(marks(queue) == std::vector<std::uint8_t>{1, 4, 5}, "a newer motor or colour replaces the one waiting");
    expect(add(queue, 1, HidOutput::Motor) && add(queue, 2, HidOutput::Motor, false), "queued");
    expect(marks(queue) == std::vector<std::uint8_t>{1, 2}, "the second of a pair joins the first");
    queue.add_read(0x05, 41);
    const auto read = queue.take();
    expect(read && read->get == 0x05 && read->bytes.size() == 41u && read->bytes[0] == 0x05 && read->feature, "a feature read");
}

// A controller whose radio takes nothing for a while, then all of it.
void test_lost() {
    HidOutputQueue queue;
    unsigned sent = 0;
    const auto until_given_up = [&](HidOutput kind, auto lost, auto take) {
        sent = 0;
        expect(add(queue, 1, kind), "queued");
        for (;;) {
            (void)queue.take();
            queue.done(kind, false);
            ++sent;
            if (!lost()) {
                expect(!take(), "given up is given up");
                break;
            }
            expect(take(), "what is lost may be sent again");
            expect(add(queue, 1, kind), "queued again");
        }
    };
    const auto motor = [&] { return queue.motor_lost(); };
    const auto take_motor = [&] { return queue.take_lost_motor(true); };
    const auto light = [&] { return queue.light_lost(); };
    const auto take_light = [&] { return queue.take_lost_light(); };
    until_given_up(HidOutput::Motor, motor, take_motor);
    expect(sent == HidOutputQueue::kMostResends + 1u, "a stop is sent again ten times, no more");
    until_given_up(HidOutput::Light, light, take_light);
    expect(sent == HidOutputQueue::kMostResends + 1u, "a colour is sent again ten times, no more");
    queue.done(HidOutput::Light, true);
    queue.done(HidOutput::Light, false);
    expect(queue.light_lost() && !queue.motor_lost(), "one that arrived starts the count afresh, for its own kind");
    expect(queue.take_lost_light() && !queue.light_lost() && !queue.take_lost_light(), "a loss is taken once");
    queue.done(HidOutput::Motor, true);
    queue.done(HidOutput::Motor, false);
    expect(!queue.take_lost_motor(false) && !queue.motor_lost(), "a loss nobody cares for is forgotten");
    queue.done(HidOutput::Plain, false);
    queue.done(HidOutput::Read, false);
    expect(!queue.motor_lost() && !queue.light_lost(), "a setting or a read that failed is no motor and no light");
}

// A radio that stalls: what is pushed out of a full queue counts as lost.
void test_full() {
    HidOutputQueue queue;
    expect(add(queue, 1, HidOutput::Light) && add(queue, 2, HidOutput::Motor), "queued");
    for (std::uint8_t i = 0; i < HidOutputQueue::kMost - 2u; ++i) expect(add(queue, 10, HidOutput::Plain), "queued");
    expect(queue.size() == HidOutputQueue::kMost && !queue.light_lost(), "full");
    expect(add(queue, 11, HidOutput::Plain) && queue.size() == HidOutputQueue::kMost && queue.light_lost() && !queue.motor_lost(),
           "the oldest goes, and a colour that goes is lost");
    queue.add_read(5, 8);
    expect(queue.motor_lost(), "and a motor's");
}

}  // namespace

int main() {
    test_refused();
    test_pads();
    test_order();
    test_lost();
    test_full();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "hid output queue tests passed\n";
    return 0;
}
