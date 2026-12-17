// A sound output that the system refuses or takes away (kept_output.h): the clock pulls meanwhile, the output is tried again
// until it opens, and the sound is never made by two threads at once.
#include "galaxy/kept_output.h"

#include <atomic>
#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

using namespace std::chrono_literals;
using galaxy::host::AudioDevice;
using galaxy::host::KeptOutput;

// A device whose thread renders each millisecond.
class Puller final : public AudioDevice {
public:
    ~Puller() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }
    std::uint32_t rate() const override { return 48000u; }
    void start(Render render) override {
        thread_ = std::thread([this, render = std::move(render)] {
            std::vector<float> out(96u);
            while (!stop_) {
                if (!paused_) render(out.data(), 48u, 48000u);
                std::this_thread::sleep_for(1ms);
            }
        });
    }
    void set_paused(bool paused) override { paused_ = paused; }

private:
    std::atomic<bool> stop_{false}, paused_{false};
    std::thread thread_;
};

template <class Done>
bool within(std::chrono::milliseconds limit, Done done) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

struct Rig {
    std::atomic<int> refuse{0}, refuse_begin{0}, tries{0}, rests{0}, clocks{0}, rendered{0}, inside{0};
    std::atomic<bool> overlapped{false};
    std::unique_ptr<Puller> output;
    AudioDevice::Render render = [this](float*, std::uint32_t, std::uint32_t) {
        if (++inside != 1) overlapped = true;
        ++rendered;
        std::this_thread::sleep_for(200us);
        --inside;
    };
    KeptOutput kept{{[this] { ++tries; return refuse.load() <= 0 || refuse-- <= 0; },
                     [this](bool paused) {
                         if (refuse_begin.load() > 0) {
                             --refuse_begin;
                             return false;
                         }
                         output = std::make_unique<Puller>();
                         output->set_paused(paused);
                         output->start(render);
                         return true;
                     },
                     [this] { ++rests; }},
                    [this](std::uint32_t) -> std::unique_ptr<AudioDevice> {
                        ++clocks;
                        return std::make_unique<Puller>();
                    },
                    20ms};
    bool goes_on() {
        const int before = rendered;
        return within(2s, [&] { return rendered > before + 3; });
    }
    ~Rig() {
        kept.stop();
        output.reset();
    }
};

}  // namespace

int main() {
    {
        Rig rig;
        expect(rig.kept.start(48000u, rig.render) && rig.clocks == 0, "an output that opens plays, and no clock runs");
        expect(rig.goes_on(), "its sound is made");
        // It goes, and the system refuses the next twice.
        rig.output.reset();
        rig.refuse = 2;
        rig.kept.lost();
        expect(!rig.kept.playing() && rig.clocks == 1 && rig.rests == 1, "the clock takes over");
        expect(rig.goes_on(), "the sound goes on being made with no output");
        expect(within(5s, [&] { return rig.kept.playing(); }) && rig.tries >= 4, "the output is tried until it opens");
        expect(rig.goes_on() && !rig.overlapped, "it plays again, and the clock and it never made the sound together");
    }
    {
        Rig rig;
        rig.refuse = 1;
        rig.refuse_begin = 1;
        expect(!rig.kept.start(48000u, rig.render) && rig.clocks == 1, "no output at the start: the clock");
        expect(within(5s, [&] { return rig.kept.playing(); }), "one that opens but does not start is tried again as well");
        expect(rig.clocks == 2 && rig.goes_on() && !rig.overlapped, "the clock went on between the two");
    }
    {
        Rig rig;
        rig.refuse = 1'000'000;
        (void)rig.kept.start(48000u, rig.render);
        rig.kept.set_paused(true);
        std::this_thread::sleep_for(30ms);
        const int tries = rig.tries, rendered = rig.rendered;
        std::this_thread::sleep_for(100ms);
        expect(rig.tries == tries && rig.rendered == rendered, "out of sight nothing is tried and nothing is made");
        rig.refuse = 0;
        rig.kept.set_paused(false);
        expect(within(5s, [&] { return rig.kept.playing(); }), "back in sight it is");
    }
    if (g_failures == 0) std::puts("kept output: all passed");
    return g_failures == 0 ? 0 : 1;
}
