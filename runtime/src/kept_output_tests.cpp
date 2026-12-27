// A sound output that the system refuses or takes away (kept_output.h): the clock pulls meanwhile, the output is tried again
// until it opens, and the sound is never made by two threads at once. And one the system opens and takes back again and again
// (lost_streams.h, Android): it is opened a few times a second at most, in plainer ways, and the sound comes back.
// On a full machine any of the threads here can stand still for seconds, so nothing passes or fails by how long it took to
// happen: a wait is for the event itself (test_wait.h), and what is looked at beside the thread that tries again is held still
// by refusing it. The times asked for are least times, which other work only makes longer.
#include "galaxy/kept_output.h"
#include "galaxy/lost_streams.h"
#include "galaxy/test_wait.h"

#include <algorithm>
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
using galaxy::host::LostStreams;
using galaxy::host::StreamWay;
using galaxy::test_wait;
using TestClock = std::chrono::steady_clock;

constexpr int kAlways = 1'000'000'000;  // refused until the test says otherwise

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

struct Rig {
    explicit Rig(std::chrono::milliseconds between = 20ms) : again(between) {}
    const std::chrono::milliseconds again;
    std::atomic<int> refuse{0}, refuse_begin{0}, tries{0}, rests{0}, clocks{0}, rendered{0}, inside{0};
    std::atomic<bool> overlapped{false};
    std::atomic<TestClock::time_point> first_try{TestClock::time_point{}};  // since it was last set to nothing
    std::unique_ptr<Puller> output;
    AudioDevice::Render render = [this](float*, std::uint32_t, std::uint32_t) {
        if (++inside != 1) overlapped = true;
        ++rendered;
        std::this_thread::sleep_for(200us);
        --inside;
    };
    KeptOutput kept{{[this] {
                         TestClock::time_point none{};
                         (void)first_try.compare_exchange_strong(none, TestClock::now());
                         ++tries;
                         return refuse.load() <= 0 || refuse-- <= 0;
                     },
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
                    again};
    bool goes_on() {
        const int before = rendered;
        return test_wait([&] { return rendered > before + 3; }, 1ms);
    }
    bool plays() {
        return test_wait([&] { return kept.playing(); }, 1ms);
    }
    // The sound is made, and never by two at once.
    void expect_sound(const char* what) {
        const bool goes = goes_on();
        if (!goes || overlapped) {
            std::fprintf(stderr, "sound goes on %d, made by two at once %d, clocks %d\n", goes, overlapped.load(), clocks.load());
        }
        expect(goes && !overlapped, what);
    }
    ~Rig() {
        kept.stop();
        output.reset();
    }
};

// A phone, in its own time: every stream of the ways it dislikes is taken back `lives` ms after it opened, until `well`.
// SDL opens the next at once (RecoverAAudioDevice) but for the losses LostStreams calls too many; then the stream is closed
// and the next is opened after the pause, as audio_device_sdl.cpp does.
struct Phone {
    std::int64_t lives = 43;                          // the Motorola's median
    StreamWay held = StreamWay::Other;                // the first way whose streams it leaves alone
    std::int64_t well = INT64_MAX;                    // from when on it leaves every stream alone
    std::vector<std::int64_t> losses_at;              // instead of all that: these losses alone
    std::vector<std::int64_t> opens;                  // when a stream opened
    StreamWay way = StreamWay::Quick;                 // the last stream's
    bool plays = false;                               // at the end

    void run(std::int64_t end) {
        LostStreams streams;
        std::int64_t now = 0;
        for (std::size_t loss = 0;;) {
            streams.opened();
            way = streams.way();
            for (;;) {
                opens.push_back(now);
                std::int64_t lost = INT64_MAX;
                if (!losses_at.empty()) {
                    lost = loss < losses_at.size() ? losses_at[loss++] : INT64_MAX;
                } else if (way < held && now < well) {
                    lost = now + lives;
                }
                if (lost >= end) {
                    plays = true;
                    return;
                }
                now = lost;
                if (streams.lost(now)) {
                    break;
                }
            }
            now += streams.pause_ms();
            if (now >= end) {
                return;
            }
        }
    }
    // The most streams opened within any one second.
    [[nodiscard]] std::size_t most_in_a_second() const {
        std::size_t most = 0u;
        for (std::size_t i = 0u, first = 0u; i < opens.size(); ++i) {
            while (opens[i] - opens[first] >= 1'000) ++first;
            most = std::max(most, i - first + 1u);
        }
        return most;
    }
};

}  // namespace

int main() {
    {
        // The Motorola's play: 269 s of streams lost after 43 ms each, which SDL alone opened 5698 times.
        Phone phone;
        phone.run(269'000);
        expect(phone.plays && phone.way == StreamWay::Other && phone.opens.size() == 9u && phone.opens.back() < 4'000,
               "a phone that takes every AAudio stream back plays through the other interface within four seconds");
        expect(phone.most_in_a_second() <= 4u, "and four streams a second are the most it was asked for");
    }
    {
        Phone phone;
        phone.held = StreamWay::Plain;
        phone.run(269'000);
        expect(phone.plays && phone.way == StreamWay::Plain && phone.opens.size() == 5u, "one that dislikes the low latency path plays without it");
    }
    {
        Phone phone;
        phone.held = static_cast<StreamWay>(9);
        phone.run(3'600'000);
        expect(phone.most_in_a_second() <= 4u && phone.opens.size() < 2'000u, "one that takes back everything, for an hour, is never asked in a hurry");
        phone = Phone{};
        phone.held = static_cast<StreamWay>(9);
        phone.well = 600'000;
        phone.run(700'000);
        expect(phone.plays && phone.opens.back() < 610'000, "and when it leaves the streams alone the sound is back by itself");
    }
    {
        Phone phone;
        phone.losses_at = {30'000};
        phone.run(600'000);
        expect(phone.plays && phone.way == StreamWay::Quick && phone.opens == std::vector<std::int64_t>({0, 30'000}),
               "headphones pulled out: one new stream, at once, in the same way");
        phone = Phone{};
        phone.losses_at = {30'000, 30'050, 30'900, 90'000, 90'400, 90'500, 200'000};
        phone.run(600'000);
        expect(phone.plays && phone.way == StreamWay::Quick && phone.opens.size() == 8u, "a car's and a call's changes as well");
        phone = Phone{};
        phone.lives = 4'000;
        phone.run(269'000);
        expect(phone.plays && phone.way == StreamWay::Other && phone.opens.back() < 100'000, "a stream lost every few seconds for a minute is no route change");
    }
    {
        // Any platform's output, lost and told of a change without end (each open that itself brings the next change).
        Rig rig(500ms);
        (void)rig.kept.start(48000u, rig.render);
        // Eight, and one after each pause: thirteen at most. On a full machine the eight can take longer than this: the same again
        // for each two seconds more.
        const auto from = TestClock::now();
        while (TestClock::now() - from < 1'500ms || (rig.tries < 8 && TestClock::now() - from < galaxy::kTestWaitDeadline)) {
            rig.kept.renew([&] { rig.output.reset(); }, 0ms);
            rig.kept.try_now();
            std::this_thread::sleep_for(1ms);
        }
        const long long tries = rig.tries, most = 13 * (1 + (TestClock::now() - from) / 2s);
        if (tries < 8 || tries > most) {
            std::fprintf(stderr, "%lld tries, %lld at most\n", tries, most);
        }
        expect(tries >= 8 && tries <= most, "an output lost for ever is opened eight times in two seconds and after a pause, never at once");
        expect(rig.plays(), "it opens when it is left alone");
        rig.expect_sound("and plays then");
    }
    {
        Rig rig;
        (void)rig.kept.start(48000u, rig.render);
        rig.refuse = kAlways;  // so that it is still closed when it is looked at
        rig.first_try = TestClock::time_point{};
        const auto from = TestClock::now();
        rig.kept.renew([&] { rig.output.reset(); }, 200ms);
        expect(!rig.kept.playing() && rig.clocks == 1 && rig.goes_on(), "an output that is no good is closed, and the clock takes over");
        rig.refuse = 0;
        expect(rig.plays() && rig.first_try.load() - from >= 195ms, "the next is opened after the pause, not before");
        rig.expect_sound("and plays, with the sound made by one at a time");
    }
    {
        // The pause is the renewal's alone: one of an hour, cut short by a change in the system, is not there at the next loss.
        Rig rig;
        (void)rig.kept.start(48000u, rig.render);
        rig.kept.renew([&] { rig.output.reset(); }, 1h);
        rig.kept.try_now();
        expect(rig.plays(), "a change in the system cuts the pause short");
        rig.output.reset();
        rig.refuse = 1;
        rig.kept.lost();
        expect(rig.plays(), "one lost later is tried as ever");
    }
    {
        Rig rig;
        expect(rig.kept.start(48000u, rig.render) && rig.clocks == 0, "an output that opens plays, and no clock runs");
        expect(rig.goes_on(), "its sound is made");
        // It goes, and the system refuses the next twice.
        rig.output.reset();
        rig.refuse = kAlways;
        rig.kept.lost();
        expect(!rig.kept.playing() && rig.clocks == 1 && rig.rests == 1, "the clock takes over");
        expect(rig.goes_on(), "the sound goes on being made with no output");
        rig.refuse = 2;
        expect(rig.plays() && rig.tries >= 4, "the output is tried until it opens");
        rig.expect_sound("it plays again, and the clock and it never made the sound together");
    }
    {
        Rig rig;
        rig.refuse = kAlways;
        rig.refuse_begin = 1;
        expect(!rig.kept.start(48000u, rig.render) && rig.clocks == 1, "no output at the start: the clock");
        rig.refuse = 0;
        expect(rig.plays(), "one that opens but does not start is tried again as well");
        if (rig.clocks != 2) {
            std::fprintf(stderr, "clocks %d\n", rig.clocks.load());
        }
        expect(rig.clocks == 2, "the clock went on between the two");
        rig.expect_sound("and it plays, with the sound made by one at a time");
    }
    {
        Rig rig;
        rig.refuse = kAlways;
        (void)rig.kept.start(48000u, rig.render);
        rig.kept.set_paused(true);
        // No try is under way once set_paused has returned. The clock's thread may be in one render call, and stand still in it.
        const int tries = rig.tries, rendered = rig.rendered;
        std::this_thread::sleep_for(130ms);
        expect(rig.tries == tries && rig.rendered <= rendered + 1, "out of sight nothing is tried and nothing is made");
        rig.refuse = 0;
        rig.kept.set_paused(false);
        expect(rig.plays(), "back in sight it is");
    }
    if (g_failures == 0) std::puts("kept output: all passed");
    return g_failures == 0 ? 0 : 1;
}
