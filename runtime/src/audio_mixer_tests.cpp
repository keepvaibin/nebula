#include "galaxy/audio_mixer.h"
#include "galaxy/audio_pacing.h"
#include "galaxy/loss_report.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <span>
#include <vector>

// A sanitizer that tracks memory brings its own operator new and delete: a second definition does not link (TSan's
// runtime) or takes its place. Under one, allocations are not counted; every other build counts them.
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define NEBULA_SANITIZER_OWNS_NEW 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || \
    __has_feature(hwaddress_sanitizer)
#define NEBULA_SANITIZER_OWNS_NEW 1
#endif
#endif
#ifndef NEBULA_SANITIZER_OWNS_NEW
#define NEBULA_SANITIZER_OWNS_NEW 0
#endif

// Every allocation this program makes is counted (end_frame makes none after the first frame).
std::atomic<std::uint64_t> g_allocations{0u};

#if !NEBULA_SANITIZER_OWNS_NEW
void* operator new(std::size_t size) {
    g_allocations.fetch_add(1u, std::memory_order_relaxed);
    if (void* const block = std::malloc(size != 0u ? size : 1u)) {
        return block;
    }
    throw std::bad_alloc();
}

void operator delete(void* block) noexcept {
    std::free(block);
}

void operator delete(void* block, std::size_t) noexcept {
    std::free(block);
}
#endif

namespace {

using galaxy::audio::AudioMixer;

int g_failures = 0;

void expect(bool condition, const char* what, double actual = 0.0) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s (actual %g)\n", what, actual);
        ++g_failures;
    }
}

bool near(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

constexpr double kPi = 3.14159265358979323846;
// The console's mix, sample for sample: the tests of its laws choose it.
constexpr galaxy::audio::DspSettings kAuthored{galaxy::audio::DspProfile::Authored, galaxy::audio::SpaceChoice::Auto, false};

// The game's side: 64 voices, 4 effect lines, a sound memory of big-endian waves.
struct Game {
    std::vector<NebulaVoice> voices = std::vector<NebulaVoice>(64);
    std::vector<NebulaEffectLine> effects = std::vector<NebulaEffectLine>(4);
    std::vector<std::byte> sound = std::vector<std::byte>(1u << 20);

    void put16(std::uint32_t offset, std::int16_t value) {
        std::memcpy(&sound[offset], &value, sizeof(value));
    }
    void attach(AudioMixer& mixer) {
        mixer.setup(voices.data(), 64u, effects.data());
    }
    // A PCM16 voice over `samples` samples at offset `wave`, one send to `bus` at `volume`.
    NebulaVoice& pcm16(std::uint32_t index, std::uint32_t wave, std::uint32_t samples, std::uint16_t bus,
                            std::int16_t volume, bool loop = false) {
        NebulaVoice& v = voices[index];
        v = {};
        v.active = 1u;
        v.starting = 1u;
        v.rate = 32000.0f;
        v.format = NEBULA_AUDIO_PCM16;
        v.wave = reinterpret_cast<const std::uint8_t*>(sound.data()) + wave;
        v.wave_end = reinterpret_cast<const std::uint8_t*>(sound.data()) + sound.size();
        v.end = samples;
        v.loop = loop ? 1u : 0u;
        v.sends[0] = {bus, volume / 65536.0f, volume / 65536.0f};
        return v;
    }
};

// Runs `subframes` subframes as one frame; returns the output (left, right).
std::vector<float> run(AudioMixer& mixer, std::uint32_t subframes, float gain = 1.0f) {
    for (std::uint32_t i = 0; i < subframes; ++i) {
        mixer.mix(gain);
    }
    const std::span<const float> out = mixer.end_frame();
    return {out.begin(), out.end()};
}

// Two mixers on one thread (a capture's beside the game's): the frame end_frame returns is the mixer's own, valid until
// that mixer's next call, and once the first frame is made a game frame allocates nothing in end_frame.
void test_frames_are_the_mixers_own() {
    Game up;
    Game down;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        up.put16(i * 2u, 8192);
        down.put16(i * 2u, -8192);
    }
    up.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    down.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    AudioMixer first(48000u);
    AudioMixer second(48000u);
    up.attach(first);
    down.attach(second);
    for (std::uint32_t i = 0; i < 4u; ++i) {
        first.mix(1.0f);
    }
    const std::span<const float> first_frame = first.end_frame();
    const std::vector<float> first_kept(first_frame.begin(), first_frame.end());
    for (std::uint32_t i = 0; i < 4u; ++i) {
        second.mix(1.0f);
    }
    const std::span<const float> second_frame = second.end_frame();
    for (std::uint32_t i = 0; i < 4u; ++i) {
        second.mix(1.0f);  // the second mixer's next frame, built while the first one's is still being read
    }
    expect(first_frame.size() == 4u * 120u * 2u && first_kept[2u * 200u] > 0.0f && second_frame[2u * 200u] < 0.0f &&
               std::equal(first_frame.begin(), first_frame.end(), first_kept.begin()),
           "each mixer's frame is its own until its next end_frame, whatever the other mixer on the thread does",
           first_frame[2u * 200u]);
    (void)second.end_frame();
    std::uint64_t allocated = 0u;
    for (std::uint32_t frame = 0; frame < 8u; ++frame) {
        for (std::uint32_t i = 0; i < 4u; ++i) {
            first.mix(1.0f);
        }
        const std::uint64_t before = g_allocations.load(std::memory_order_relaxed);
        (void)first.end_frame();
        allocated += g_allocations.load(std::memory_order_relaxed) - before;
    }
    expect(NEBULA_SANITIZER_OWNS_NEW || allocated == 0u, "end_frame allocates nothing after the first frame",
           static_cast<double>(allocated));
}

void test_subframe_lengths() {
    Game game;
    AudioMixer mixer48(48000u);
    game.attach(mixer48);
    expect(run(mixer48, 7u).size() == 7u * 120u * 2u, "48 kHz: 120 samples a subframe");
    AudioMixer mixer44(44100u);
    game.attach(mixer44);
    expect(run(mixer44, 4u).size() == 441u * 2u, "44.1 kHz: 441 samples every 4 subframes");
}

// A constant through a send of 32767 (half the voice) at gain 4: the level the game's mix was made at.
void test_gain_chain() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 8192);  // 0.25
    }
    game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 7u, 4.0f);
    const double expected = 0.25 * 32767.0 / 65536.0 * 4.0;
    expect(near(out[2u * 400u], expected, 1e-4), "left level", out[2u * 400u]);
    expect(near(out[2u * 400u + 1u], 0.0, 1e-6), "right silent", out[2u * 400u + 1u]);
    // 7 subframes of pitch 1.0 read 560 source samples.
    expect(game.voices[0].left == 4096u - 560u, "PCM position", game.voices[0].left);
}

// A send's volume ramps from its current value to its target by 65/80 of the subframe, then holds.
void test_ramp() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 0);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    (void)run(mixer, 2u);
    v.sends[0].target = 0.25f;
    const std::vector<float> out = run(mixer, 1u);
    expect(near(out[0], 0.0, 1e-4), "ramp starts at the current volume", out[0]);
    const double full = 0.5 * 16384.0 / 65536.0;
    expect(near(out[2u * 100u], full, 1e-4), "ramp done by 65/80", out[2u * 100u]);
    expect(near(out[2u * 48u], full * (48.0 * 80.0 / 120.0 - 1.0) / 64.0, 2e-3), "ramp linear", out[2u * 48u]);
    expect(v.sends[0].current == 0.25f, "current = target after the subframe", v.sends[0].current);
}

// The interpolation kernel: at a sample position its weights are even about that sample, every phase sums to one, and
// between two phases the weights are the straight line from one to the other (the nearest phase alone is off by up to half
// a phase, which a pure tone shows as noise).
void test_kernel() {
    const galaxy::audio::InterpolationKernel kernel(4u, 0.753, 7.05, 64u);
    const auto weights = [&kernel](double f) {
        const galaxy::audio::InterpolationKernel::Phase p = kernel.phase(f);
        std::array<float, 4> w{};
        for (std::size_t k = 0; k < 4u; ++k) {
            w[k] = p.from[k] + (p.to[k] - p.from[k]) * p.part;
        }
        return w;
    };
    const std::array<float, 4> w = weights(0.0);
    expect(near(w[0], w[2], 1e-6) && near(w[0], 0.0998, 0.002) && near(w[1], 0.8024, 0.004) && near(w[3], 0.0, 0.002),
           "kernel at fraction 0", w[1]);
    const std::array<float, 4> below = weights(31.0 / 64.0);
    const std::array<float, 4> above = weights(33.0 / 64.0);
    expect(near(below[0], above[3], 1e-6) && near(below[1], above[2], 1e-6), "kernel symmetric about one half",
           below[1] - above[2]);
    for (double f = 0.0; f < 1.0; f += 0.01) {
        const std::array<float, 4> p = weights(f);
        expect(near(p[0] + p[1] + p[2] + p[3], 1.0, 1e-5), "kernel unity gain", f);
    }
    // A quarter of the way between two phases.
    const std::array<float, 4> a = weights(10.0 / 64.0), b = weights(11.0 / 64.0), part = weights(10.25 / 64.0);
    expect(near(part[1], a[1] + 0.25 * (b[1] - a[1]), 1e-6) && a[1] != b[1], "kernel on the line between two phases", part[1]);
    // The voices' kernels read a pure tone 80 dB over what they add to it, at every place between two samples.
    for (const double hz : {1000.0, 6000.0, 11000.0}) {
        std::vector<float> tone(4096u);
        for (std::size_t i = 0; i < tone.size(); ++i) {
            tone[i] = static_cast<float>(std::sin(2.0 * kPi * hz * static_cast<double>(i) / 32000.0));
        }
        const galaxy::audio::InterpolationKernel& voice = galaxy::audio::voice_kernel(1.0);
        double most = 0.0;
        for (double place = 100.0; place < 3900.0; place += 0.6180339887) {
            const double whole = std::floor(place);
            const float read = voice.read(&tone[static_cast<std::size_t>(whole) - (voice.taps() / 2u - 1u)], place - whole);
            most = std::max(most, std::fabs(read - std::sin(2.0 * kPi * hz * place / 32000.0)));
        }
        expect(most < 1e-4, "the voices' kernel is within 80 dB of the tone", most);
    }
}

// A 1 kHz sine at 32 kHz, played at pitch 1, comes out as 1 kHz at 48 kHz.
void test_resampled_sine() {
    Game game;
    for (std::uint32_t i = 0; i < 32000u; ++i) {
        game.put16(i * 2u, static_cast<std::int16_t>(std::lround(16384.0 * std::sin(2.0 * kPi * 1000.0 * i / 32000.0))));
    }
    game.pcm16(0u, 0u, 32000u, NEBULA_AUDIO_BUS_LEFT, 32767);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 70u, 2.0f);
    double re = 0.0;
    double im = 0.0;
    double energy = 0.0;
    const std::size_t from = 2400u;
    const std::size_t count = 4800u;
    for (std::size_t i = from; i < from + count; ++i) {
        const double x = out[i * 2u];
        re += x * std::cos(2.0 * kPi * 1000.0 * i / 48000.0);
        im += x * std::sin(2.0 * kPi * 1000.0 * i / 48000.0);
        energy += x * x;
    }
    const double amplitude = 2.0 * std::sqrt(re * re + im * im) / count;
    const double expected = 0.5 * 32767.0 / 65536.0 * 2.0;
    expect(near(amplitude, expected, expected * 0.01), "1 kHz amplitude", amplitude);
    const double tone_energy = amplitude * amplitude / 2.0 * count;
    expect(energy - tone_energy < tone_energy * 1e-3, "no other content", (energy - tone_energy) / tone_energy);
}

// GH/84, 89, 93: the output device changes rate under a playing voice (a headset plugged in, the default device moved:
// audio_device_wasapi.cpp reopens and calls set_rate) 48 -> 44.1 -> 32 -> 48 kHz. After each change the 1 kHz tone of a
// looping 32 kHz voice is again 1 kHz at its level, no sample is past its peak or not finite, and from the second frame
// on no step between samples is larger than the tone's own (no screech, no stuck or doubled reading of the wave).
void test_rate_change_mid_voice() {
    Game game;
    for (std::uint32_t i = 0; i < 1024u; ++i) {  // 32 whole cycles
        game.put16(i * 2u, static_cast<std::int16_t>(std::lround(16384.0 * std::sin(2.0 * kPi * 1000.0 * i / 32000.0))));
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 1024u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    v.loop_start = 0u;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const double peak = 0.5 * 32767.0 / 65536.0;
    for (const std::uint32_t rate : {48000u, 44100u, 32000u, 48000u}) {
        mixer.set_rate(rate);
        std::vector<float> left;
        bool finite = true;
        double most = 0.0;
        double most_step = 0.0;
        for (std::uint32_t frame = 0; frame < 20u; ++frame) {
            const std::vector<float> out = run(mixer, 16u);
            for (std::size_t i = 0; i < out.size(); i += 2u) {
                finite = finite && std::isfinite(out[i]) && std::isfinite(out[i + 1u]);
                most = std::max(most, static_cast<double>(std::abs(out[i])));
                if (frame >= 1u && !left.empty()) {
                    most_step = std::max(most_step, static_cast<double>(std::abs(out[i] - left.back())));
                }
                left.push_back(out[i]);
            }
        }
        expect(finite, "a rate change: every sample finite", rate);
        expect(most < peak * 1.02, "a rate change: no sample past the tone's peak", most);
        const double tone_step = peak * 2.0 * kPi * 1000.0 / rate;
        expect(most_step < tone_step * 1.05, "a rate change: no step larger than the tone's own", most_step / tone_step);
        double re = 0.0, im = 0.0;
        const std::size_t from = rate / 10u;  // past the first frames
        const std::size_t count = rate / 10u;  // 100 whole cycles
        for (std::size_t i = from; i < from + count; ++i) {
            re += left[i] * std::cos(2.0 * kPi * 1000.0 * static_cast<double>(i) / rate);
            im += left[i] * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / rate);
        }
        const double amplitude = 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(count);
        expect(near(amplitude, peak, peak * 0.01), "a rate change: the tone at 1 kHz and its level", amplitude);
        expect(v.finished == 0u && v.active == 1u, "a rate change: the looping voice plays on", v.finished);
    }
}

void test_pcm_loop() {
    Game game;
    for (std::uint32_t i = 0; i < 100u; ++i) {
        game.put16(i * 2u, 1000);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 100u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    v.loop_start = 20u;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    (void)run(mixer, 20u);
    expect(v.finished == 0u, "a loop never finishes", v.finished);
    expect(v.left <= 80u, "inside the loop", v.left);
}

// An effect line: what its input bus gets comes back after its delay, sent to left at its volume, and again
// (through the FIR's feedback) one delay later.
void test_effect_delay() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, i < 80u ? 8192 : 0);
    }
    game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_EFFECT0, 32767);
    NebulaEffectLine& e = game.effects[0];
    e.filter = 1u;
    e.subframes = 4u;
    e.bus_a = NEBULA_AUDIO_BUS_LEFT;
    e.volume_a = 0.5f;
    e.fir[7] = 0.5f;  // one sample back, half
    e.generation = 1u;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    const std::vector<float> out = run(mixer, 12u);
    double first = 0.0;
    double second = 0.0;
    double before = 0.0;
    for (std::size_t i = 0; i < 480u; ++i) {
        before += std::fabs(out[i * 2u]);
    }
    for (std::size_t i = 480u; i < 960u; ++i) {
        first += std::fabs(out[i * 2u]);
    }
    for (std::size_t i = 960u; i < 1440u; ++i) {
        second += std::fabs(out[i * 2u]);
    }
    expect(before < 1e-6, "nothing before the delay", before);
    expect(first > 0.0, "the echo after the delay", first);
    expect(near(second / first, 0.5, 0.05), "the second echo at the feedback's gain", second / first);
}

// The panner: hard left, front, gives the left bus only; rear content reaches left and right through the surround
// matrix one subframe later.
void test_panner() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_NONE, 0);
    v.panner = 1u;
    v.pan = 0.0f;
    v.rear = 0.0f;
    v.panner_volume = 0.25f;
    v.panner_target = 0.25f;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    std::vector<float> out = run(mixer, 2u);
    const double gain = std::sin(kPi * 127.0 / 256.0) * std::sin(kPi * 127.0 / 256.0);
    expect(near(out[2u * 200u], 0.5 * gain * 16384.0 / 65536.0, 1e-4), "pan left: left", out[2u * 200u]);
    expect(near(out[2u * 200u + 1u], 0.0, 1e-6), "pan left: right silent", out[2u * 200u + 1u]);
    v.rear = 1.0f;
    out = run(mixer, 3u);
    const double rear = 0.5 * gain * 16384.0 / 65536.0;
    expect(near(out[2u * 300u], rear * 26500.0 / 32768.0 * 32767.0 / 32768.0, 2e-4), "rear left on left",
           out[2u * 300u]);
    expect(near(out[2u * 300u + 1u], -rear * 26500.0 / 32768.0 * 18400.0 / 32768.0, 2e-4), "rear left on right",
           out[2u * 300u + 1u]);
}

// Speakers of their own (the surround law, point 5): a rear voice leaves left and right silent and comes out of the rear
// left at once, no subframe late.
void test_placed_surround() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_NONE, 0);
    v.panner = 1u;
    v.pan = 0.0f;
    v.rear = 1.0f;
    v.panner_volume = 0.25f;
    v.panner_target = 0.25f;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    mixer.set_layout(true, true);
    for (int i = 0; i < 3; ++i) {
        mixer.mix(1.0f);
    }
    const std::span<const float> front = mixer.end_frame();
    const std::span<const float> rear = mixer.surround();
    expect(rear.size() == front.size() / 2u * 3u, "three more channels a frame", static_cast<double>(rear.size()));
    const double level = 0.5 * 16384.0 / 65536.0;
    // Sample 60 is in the first subframe (120 at 48 kHz): the old fold put nothing there.
    for (const std::size_t at : {std::size_t{60}, std::size_t{150}, std::size_t{300}}) {
        expect(near(front[2u * at], 0.0, 1e-6), "rear voice: left silent", front[2u * at]);
        expect(near(front[2u * at + 1u], 0.0, 1e-6), "rear voice: right silent", front[2u * at + 1u]);
        expect(near(rear[3u * at], 0.0, 1e-6), "rear voice: center silent", rear[3u * at]);
        // The sinc kernel rings for half its taps after a sound's first sample.
        expect(near(rear[3u * at + 1u], level, at < 100u ? 2e-3 : 2e-4), "rear voice: rear left from the first samples", rear[3u * at + 1u]);
        expect(near(rear[3u * at + 2u], 0.0, 1e-6), "rear voice: rear right silent", rear[3u * at + 2u]);
    }
    mixer.set_layout(false, false);
    mixer.mix(1.0f);
    (void)mixer.end_frame();
    expect(mixer.surround().empty(), "matrix again: nothing apart", static_cast<double>(mixer.surround().size()));
}

// The Authored profile is the old mix sample for sample; a space or headphones chosen under it change
// nothing.
void test_dsp_authored_null() {
    const auto make = [](bool touched) {
        Game game;
        for (std::uint32_t i = 0; i < 8192u; ++i) {
            game.put16(i * 2u, static_cast<std::int16_t>(12000.0 * std::sin(2.0 * kPi * 440.0 * i / 32000.0)));
        }
        game.pcm16(0u, 0u, 8192u, NEBULA_AUDIO_BUS_EFFECT0, 30000);
        NebulaVoice& v = game.pcm16(1u, 0u, 8192u, NEBULA_AUDIO_BUS_NONE, 0);
        v.panner = 1u;
        v.pan = 0.3f;
        v.rear = 0.6f;
        v.panner_volume = 0.3f;
        v.panner_target = 0.3f;
        NebulaEffectLine& e = game.effects[0];
        e.filter = 1u;
        e.subframes = 20u;
        e.bus_a = NEBULA_AUDIO_BUS_LEFT;
        e.volume_a = 0.4f;
        e.fir[7] = 0.6f;
        e.generation = 1u;
        AudioMixer mixer(48000u);
        game.attach(mixer);
        mixer.set_dsp(touched ? galaxy::audio::DspSettings{galaxy::audio::DspProfile::Authored, galaxy::audio::SpaceChoice::Cave, true}
                              : kAuthored);
        return run(mixer, 200u);
    };
    expect(AudioMixer(48000u).dsp().profile == galaxy::audio::DspProfile::Native, "the default profile is Native");
    expect(make(false) == make(true), "Authored: a space or headphones chosen leave every sample as it was");
}

// The Native profile: echo-line sends go through the network, not the authored lines; a sound dies away and stays finite.
void test_dsp_native_reverb() {
    const auto tail = [](float loop_gain, galaxy::audio::DspProfile profile) {
        Game game;
        for (std::uint32_t i = 0; i < 8192u; ++i) {
            game.put16(i * 2u, i < 1600u ? static_cast<std::int16_t>(16000.0 * std::sin(2.0 * kPi * 500.0 * i / 32000.0)) : 0);
        }
        game.pcm16(0u, 0u, 8192u, NEBULA_AUDIO_BUS_EFFECT0, 32767);
        NebulaEffectLine& e = game.effects[0];
        e.filter = 1u;
        e.subframes = 40u;  // 100 ms
        e.bus_a = NEBULA_AUDIO_BUS_LEFT;
        e.bus_b = NEBULA_AUDIO_BUS_RIGHT;
        e.volume_a = 0.5f;
        e.volume_b = 0.5f;
        e.fir[7] = loop_gain;
        e.generation = 1u;
        AudioMixer mixer(48000u);
        game.attach(mixer);
        mixer.set_dsp({profile, galaxy::audio::SpaceChoice::Auto, false});
        std::vector<float> all;
        for (int f = 0; f < 60; ++f) {  // 60 frames of 20 subframes: 3 s
            const std::vector<float> out = run(mixer, 20u);
            all.insert(all.end(), out.begin(), out.end());
        }
        return all;
    };
    const auto energy = [](const std::vector<float>& x, double from_s, double to_s) {
        double s = 0.0;
        for (std::size_t i = static_cast<std::size_t>(from_s * 48000.0) * 2u; i < static_cast<std::size_t>(to_s * 48000.0) * 2u; ++i) {
            s += static_cast<double>(x[i]) * x[i];
        }
        return s;
    };
    const std::vector<float> ringing = tail(0.9f, galaxy::audio::DspProfile::Native);
    const std::vector<float> dry = tail(0.2f, galaxy::audio::DspProfile::Native);
    expect(std::all_of(ringing.begin(), ringing.end(), [](float v) { return std::isfinite(v); }), "Native: every sample finite");
    expect(energy(ringing, 0.1, 0.4) > 0.0, "Native: the echo-line send sounds through the network");
    expect(energy(ringing, 1.5, 2.0) > energy(dry, 1.5, 2.0) * 100.0,
           "Native, Auto: a line ringing at 0.9 makes a far longer space than one at 0.2 (the space from the game's lines)",
           energy(ringing, 1.5, 2.0) / std::max(energy(dry, 1.5, 2.0), 1e-30));
    expect(energy(dry, 2.5, 3.0) < energy(dry, 0.1, 0.4) * 1e-6, "Native: a short space dies away");
    // The authored line's discrete echo at 100 ms is not there: Authored rings the line, Native does not.
    const std::vector<float> authored = tail(0.9f, galaxy::audio::DspProfile::Authored);
    expect(energy(authored, 2.5, 3.0) > 0.0 && ringing != authored, "the two profiles differ");
}

// The Native profile on each form: a voice panned hard into the rear left.
void test_dsp_native_forms() {
    const auto rear_left = [](galaxy::audio::DspSettings dsp, bool placed, std::span<const float>* apart_out,
                              std::span<const float>* low_out, AudioMixer& mixer, Game& game) {
        for (std::uint32_t i = 0; i < 8192u; ++i) {
            game.put16(i * 2u, 16384);
        }
        NebulaVoice& v = game.pcm16(0u, 0u, 8192u, NEBULA_AUDIO_BUS_NONE, 0);
        v.panner = 1u;
        v.pan = 0.0f;
        v.rear = 1.0f;
        v.panner_volume = 0.25f;
        v.panner_target = 0.25f;
        game.attach(mixer);
        mixer.set_layout(placed, placed);
        mixer.set_dsp(dsp);
        std::vector<float> out;
        for (int f = 0; f < 3; ++f) out = run(mixer, 20u);
        *apart_out = mixer.surround();
        *low_out = mixer.low_frequency();
        return out;
    };
    const double level = 0.5 * 16384.0 / 65536.0;
    std::span<const float> apart, low;
    {
        Game game;
        AudioMixer mixer(48000u);
        const std::vector<float> out = rear_left({galaxy::audio::DspProfile::Native, galaxy::audio::SpaceChoice::Auto, false}, false, &apart, &low, mixer, game);
        expect(near(out[2u * 400u], level * 0.70710678, 2e-4), "Native, two speakers: the rear left folds to the left at -3 dB (BS.775)",
               out[2u * 400u]);
        expect(near(out[2u * 400u + 1u], 0.0, 1e-6), "Native, two speakers: nothing on the right", out[2u * 400u + 1u]);
        expect(apart.empty() && low.empty(), "Native, two speakers: nothing apart");
        expect(mixer.placed() == false, "the device's form is still two channels");
    }
    {
        Game game;
        AudioMixer mixer(48000u);
        const std::vector<float> out = rear_left({galaxy::audio::DspProfile::Native, galaxy::audio::SpaceChoice::Auto, true}, false, &apart, &low, mixer, game);
        // A steady level from 110 degrees left: both ears hear it at DC (the head shadows only the highs), each at
        // 1 / sqrt 2.
        expect(near(out[2u * 400u], level * 0.70710678, 2e-3) && near(out[2u * 400u + 1u], level * 0.70710678, 2e-3),
               "Native, headphones: a steady rear-left level reaches both ears at -3 dB", out[2u * 400u + 1u]);
    }
    {
        Game game;
        AudioMixer mixer(48000u);
        const std::vector<float> out = rear_left({galaxy::audio::DspProfile::Native, galaxy::audio::SpaceChoice::Auto, false}, true, &apart, &low, mixer, game);
        expect(apart.size() == out.size() / 2u * 3u && low.size() == out.size() / 2u, "Native, placed: three buses apart and the subwoofer feed");
        expect(near(apart[3u * 400u + 1u], level, 2e-4) && near(out[2u * 400u], 0.0, 1e-6), "Native, placed: the rear left as it is");
        expect(near(low[400u], level * 0.31622777, 2e-3), "Native, placed: the subwoofer takes the lows at -10 dB", low[400u]);
    }
}

// The Native profile's volumes: one line from the last target to the new one over the whole subframe, every sample a step
// of it (the authored ramp stops at 65/80 and holds: 400 corners a second on a moving envelope).
void test_native_ramp() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 0);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    (void)run(mixer, 2u);
    v.sends[0].target = 0.2f;
    const std::vector<float> up = run(mixer, 1u);
    v.sends[0].target = 0.4f;
    const std::vector<float> on = run(mixer, 1u);
    double most = 0.0;
    for (std::size_t i = 0; i < 120u; ++i) {
        most = std::max(most, std::fabs(up[2u * i] - 0.5 * 0.2 * static_cast<double>(i + 1u) / 120.0));
        most = std::max(most, std::fabs(on[2u * i] - 0.5 * (0.2 + 0.2 * static_cast<double>(i + 1u) / 120.0)));
    }
    expect(most < 1e-4, "Native: a volume moves in one straight line, sample by sample", most);
}

// A 2637 Hz square in the Native profile has no tones but its own (16 dB less of them than the authored one).
void test_native_oscillator() {
    const auto images = [](const galaxy::audio::DspSettings& dsp) {
        Game game;
        NebulaVoice& v = game.voices[0];
        v = {};
        v.active = 1u;
        v.starting = 1u;
        v.rate = 2637.0f;
        v.format = NEBULA_AUDIO_OSCILLATOR;
        v.oscillator = NEBULA_AUDIO_SQUARE;
        v.sends[0] = {NEBULA_AUDIO_BUS_LEFT, 0.5f, 0.5f};
        AudioMixer mixer(48000u);
        game.attach(mixer);
        mixer.set_dsp(dsp);
        const std::vector<float> out = run(mixer, 400u);
        double sum = 0.0;
        for (int k = 19; k < 120; k += 2) {
            double at = std::fmod(k * 2637.0, 48000.0);
            at = std::min(at, 48000.0 - at);
            if (at > 8000.0) continue;
            double re = 0.0, im = 0.0;
            for (std::size_t i = 0; i < 48000u; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / 48000.0);
                re += w * out[i * 2u] * std::cos(2.0 * kPi * at * static_cast<double>(i) / 48000.0);
                im += w * out[i * 2u] * std::sin(2.0 * kPi * at * static_cast<double>(i) / 48000.0);
            }
            sum += re * re + im * im;
        }
        return std::sqrt(sum);
    };
    const double native = images({}), plain = images(kAuthored);
    expect(native * 6.3 < plain, "Native: a square's folded images are 16 dB down", plain / native);
}

// A voice with a place, on headphones in the Native profile: it is heard from there, above and below told apart, further
// away duller, behind a wall quieter and duller; and nothing of it goes through the five virtual speakers.
void test_native_place() {
    const auto play = [](std::array<float, 3> place, float occlusion, double hz, bool headphones = true, bool has_place = true) {
        Game game;
        for (std::uint32_t i = 0; i < 16000u; ++i) {
            game.put16(i * 2u, static_cast<std::int16_t>(std::lround(8000.0 * std::sin(2.0 * kPi * hz * i / 32000.0))));
        }
        NebulaVoice& v = game.pcm16(0u, 0u, 16000u, NEBULA_AUDIO_BUS_NONE, 0);
        v.panner = NEBULA_VOICE_PLACED;
        v.pan = 0.5f;
        v.panner_volume = 0.25f;
        v.panner_target = 0.25f;
        v.has_place = has_place ? 1u : 0u;
        std::copy(place.begin(), place.end(), v.place);
        v.occlusion = occlusion;
        AudioMixer mixer(48000u);
        game.attach(mixer);
        mixer.set_dsp({galaxy::audio::DspProfile::Native, galaxy::audio::SpaceChoice::Auto, headphones});
        const std::vector<float> out = run(mixer, 100u);
        double l = 0.0, r = 0.0;
        for (std::size_t i = 4800u; i < 12000u; ++i) {
            l += static_cast<double>(out[i * 2u]) * out[i * 2u];
            r += static_cast<double>(out[i * 2u + 1u]) * out[i * 2u + 1u];
        }
        return std::pair{std::sqrt(l), std::sqrt(r)};
    };
    const auto decibels = [](double a, double b) { return 20.0 * std::log10(a / b); };
    const auto right = play({3.0f, 0.0f, 0.0f}, 0.0f, 6000.0);
    const auto left = play({-3.0f, 0.0f, 0.0f}, 0.0f, 6000.0);
    expect(decibels(right.second, right.first) > 10.0, "a sound at the right is louder in the right ear", decibels(right.second, right.first));
    expect(near(right.second, left.first, 1e-4) && near(right.first, left.second, 1e-4), "and at the left in the left ear");
    double apart = 0.0;
    for (const double hz : {6000.0, 7000.0, 8000.0, 9000.0, 10000.0}) {
        apart = std::max(apart, std::fabs(decibels(play({0.0f, 2.0f, -2.0f}, 0.0f, hz).first, play({0.0f, -2.0f, -2.0f}, 0.0f, hz).first)));
    }
    expect(apart > 4.0, "a sound above and one below are told apart", apart);
    const auto close = play({0.0f, 0.0f, -2.0f}, 0.0f, 8000.0), far = play({0.0f, 0.0f, -80.0f}, 0.0f, 8000.0);
    expect(decibels(close.first, far.first) > 5.0 && decibels(close.first, far.first) < 11.0, "the air dulls a sound 80 m away",
           decibels(close.first, far.first));
    const auto hidden = play({0.0f, 0.0f, -2.0f}, 1.0f, 4000.0), clear = play({0.0f, 0.0f, -2.0f}, 0.0f, 4000.0);
    expect(decibels(clear.first, hidden.first) > 15.0, "a wall between takes the highs", decibels(clear.first, hidden.first));
    const auto low_hidden = play({0.0f, 0.0f, -2.0f}, 1.0f, 100.0), low_clear = play({0.0f, 0.0f, -2.0f}, 0.0f, 100.0);
    expect(near(decibels(low_clear.first, low_hidden.first), 8.0, 0.5), "and 8 dB of the lows", decibels(low_clear.first, low_hidden.first));
    // On speakers the same voice goes to the buses by its pan, with the air and the wall still taken off.
    const auto front = play({0.0f, 0.0f, -2.0f}, 0.0f, 1000.0, false), plain = play({0.0f, 0.0f, -2.0f}, 0.0f, 1000.0, false, false);
    expect(near(decibels(front.first, plain.first), 0.0, 0.2), "on speakers a sound nearby is as it was", decibels(front.first, plain.first));
    expect(decibels(front.first, play({0.0f, 0.0f, -2.0f}, 1.0f, 4000.0, false).first) > 12.0, "and one behind a wall is not");
}

// A place that jumps is glided to: no click.
void test_native_place_glides() {
    Game game;
    for (std::uint32_t i = 0; i < 64000u; ++i) {
        game.put16(i * 2u, static_cast<std::int16_t>(std::lround(8000.0 * std::sin(2.0 * kPi * 400.0 * i / 32000.0))));
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 64000u, NEBULA_AUDIO_BUS_NONE, 0);
    v.panner = NEBULA_VOICE_PLACED;
    v.panner_volume = 0.25f;
    v.panner_target = 0.25f;
    v.has_place = 1u;
    v.place[0] = 3.0f;
    v.place[2] = -1.0f;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp({galaxy::audio::DspProfile::Native, galaxy::audio::SpaceChoice::Auto, true});
    const auto most_step = [](const std::vector<float>& x) {
        double most = 0.0;
        for (std::size_t i = 2u; i < x.size(); i += 2u) {
            most = std::max(most, static_cast<double>(std::fabs(x[i] - x[i - 2u])));
        }
        return most;
    };
    (void)run(mixer, 100u);
    const double near_right = most_step(run(mixer, 100u));
    v.place[0] = -3.0f;
    const double moving = most_step(run(mixer, 60u));
    const double near_left = most_step(run(mixer, 100u));
    expect(moving <= std::max(near_right, near_left) * 1.25, "a place that jumps makes no click", moving / std::max(near_right, near_left));
}

// FIR {1 at 8 samples back}: a delay of 8 samples at 32 kHz, 12 at 48 kHz.
void test_fir_delay() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, i >= 200u ? 16384 : 0);
    }
    NebulaVoice& plain = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    NebulaVoice& filtered = game.pcm16(1u, 0u, 4096u, NEBULA_AUDIO_BUS_RIGHT, 32767);
    filtered.fir_taps = 8u;
    filtered.fir[0] = 32767.0f / 32768.0f;
    (void)plain;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    const std::vector<float> out = run(mixer, 7u);
    std::size_t rise_left = 0;
    std::size_t rise_right = 0;
    for (std::size_t i = 0; i < 840u; ++i) {
        if (rise_left == 0 && out[i * 2u] > 0.06f) rise_left = i;
        if (rise_right == 0 && out[i * 2u + 1u] > 0.06f) rise_right = i;
    }
    expect(rise_right == rise_left + 12u, "FIR delay at 48 kHz", static_cast<double>(rise_right) - rise_left);
}

// IIR {0.5, 0.5, 0, 0}: DC passes; the top of the source's band (16 kHz at 32 kHz, its zero) loses more than half.
void test_iir() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
        game.put16(16384u + i * 2u, (i & 1u) != 0u ? 16384 : -16384);
    }
    NebulaVoice& dc = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    NebulaVoice& nyquist = game.pcm16(1u, 16384u, 4096u, NEBULA_AUDIO_BUS_RIGHT, 32767);
    for (NebulaVoice* v : {&dc, &nyquist}) {
        v->iir_on = 1u;
        v->iir[0] = 0.5f;
        v->iir[1] = 0.5f;
    }
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 7u);
    expect(near(out[2u * 600u], 0.5 * 32767.0 / 65536.0, 1e-3), "IIR passes DC", out[2u * 600u]);
    double high = 0.0;
    for (std::size_t i = 400u; i < 800u; ++i) {
        high = std::max(high, std::fabs(static_cast<double>(out[i * 2u + 1u])));
    }
    expect(high < 0.25 * 0.5, "IIR lowers the top", high);
}

// A filter whose output is not a number starts again from silence, the mix stays finite and the restart is counted (the
// player's log says the count, GitHub 123).
void test_iir_restart_counted() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    v.iir_on = 1u;
    v.iir[0] = std::numeric_limits<float>::quiet_NaN();
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 2u);
    expect(mixer.filter_restarts() > 0u, "a filter that gave no number is counted", static_cast<double>(mixer.filter_restarts()));
    expect(std::all_of(out.begin(), out.end(), [](float x) { return std::isfinite(x); }), "and the mix stays finite");
}

// GitHub 123: a volume that is not a number, or an absurd one, reaches an echo line or the reverb once. The sound after it
// is a fresh mixer's: nothing of it stays in a feedback line.
void test_poisoned_send_does_not_stay() {
    const auto sounds = [](AudioMixer& mixer, Game& game) {
        NebulaVoice& v = game.pcm16(1u, 0u, 4096u, NEBULA_AUDIO_BUS_EFFECT0, 16000, true);
        v.sends[1] = {NEBULA_AUDIO_BUS_LEFT, 0.25f, 0.25f};
        std::vector<float> all;
        for (int f = 0; f < 10; ++f) {
            const std::vector<float> out = run(mixer, 20u);
            all.insert(all.end(), out.begin(), out.end());
        }
        v.active = 0u;
        return all;
    };
    const auto setup = [](Game& game) {
        for (std::uint32_t i = 0; i < 4096u; ++i) {
            game.put16(i * 2u, static_cast<std::int16_t>(i % 64u < 32u ? 8000 : -8000));
        }
        NebulaEffectLine& e = game.effects[0];
        e.filter = 1u;
        e.subframes = 8u;
        e.bus_a = NEBULA_AUDIO_BUS_EFFECT0;  // back into itself: a loop
        e.volume_a = 1.0f;
        e.bus_b = NEBULA_AUDIO_BUS_LEFT;
        e.volume_b = 0.5f;
        e.fir[7] = 0.25f;
        e.generation = 1u;
    };
    for (const auto profile : {galaxy::audio::DspProfile::Authored, galaxy::audio::DspProfile::Native}) {
        for (const float poison : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 3.0e38f}) {
            Game game, clean;
            setup(game);
            setup(clean);
            AudioMixer mixer(48000u), fresh(48000u);
            game.attach(mixer);
            clean.attach(fresh);
            mixer.set_dsp({profile, galaxy::audio::SpaceChoice::Auto, false});
            fresh.set_dsp({profile, galaxy::audio::SpaceChoice::Auto, false});
            NebulaVoice& bad = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_EFFECT0, 16000, true);
            bad.sends[0] = {NEBULA_AUDIO_BUS_EFFECT0, poison, poison};
            (void)run(mixer, 20u);
            bad.active = 0u;
            for (int f = 0; f < 600; ++f) {  // 30 s of silence, past every tail
                (void)run(mixer, 20u);
                (void)run(fresh, f == 0 ? 40u : 20u);
            }
            const std::vector<float> got = sounds(mixer, game);
            const std::vector<float> want = sounds(fresh, clean);
            double difference = 0.0, level = 0.0;
            for (std::size_t i = 0; i < std::min(got.size(), want.size()); ++i) {
                difference += std::isfinite(got[i]) ? std::fabs(static_cast<double>(got[i]) - want[i]) : 1.0;
                level += std::fabs(static_cast<double>(want[i]));
            }
            expect(level > 1.0 && difference < 0.01 * level, "123: after a bad volume the sound is a fresh mixer's", difference / level);
        }
    }
}

// GitHub 123: a playing voice whose rate is not a number for a moment plays on once it is one again.
void test_voice_rate_not_a_number() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 8192);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    (void)run(mixer, 4u);
    v.rate = std::numeric_limits<float>::quiet_NaN();
    (void)run(mixer, 4u);
    v.rate = 32000.0f;
    const std::vector<float> out = run(mixer, 8u);
    expect(std::all_of(out.begin(), out.end(), [](float x) { return std::isfinite(x); }) && std::fabs(out[out.size() - 2u]) > 0.01f,
           "123: a voice plays on after a rate that was not a number", out[out.size() - 2u]);
}

// AD3: a voice's IIR switched on (the underwater filter coming in), changed and switched off moves from the old filter
// to the new over 64 samples, both running: the output bends no more at the switch than the tone does on its own (its
// second difference stays under 1.5 times the steady sound's). A change asked during a fade (8 kHz: a subframe is 20
// samples) waits for it, and the filter asked last is the one that plays. AD2: the filter's output stays float past full
// scale (the console's saturated at 16 bits; the output's limiter keeps the sum in range).
void test_iir_switch_fades() {
    const auto tone_game = [](Game& game) {
        for (std::uint32_t i = 0; i < 32768u; ++i) {
            game.put16(i * 2u, static_cast<std::int16_t>(std::lround(12000.0 * std::sin(2.0 * kPi * 1500.0 * i / 32000.0))));
        }
        return &game.pcm16(0u, 0u, 32768u, NEBULA_AUDIO_BUS_LEFT, 32767);
    };
    for (const std::uint32_t rate : {48000u, 8000u}) {
        Game game;
        NebulaVoice& v = *tone_game(game);
        AudioMixer mixer(rate);
        game.attach(mixer);
        std::vector<float> left;
        std::vector<std::size_t> switches;
        // Off, the underwater filter on, a darker one, a darker one again during that fade (8 kHz), off again.
        const auto set = [&](bool on, float c0, float c2) {
            v.iir_on = on ? 1u : 0u;
            v.iir[0] = c0;
            v.iir[1] = 0.0f;
            v.iir[2] = c2;
            v.iir[3] = 0.0f;
            switches.push_back(left.size());
        };
        for (std::uint32_t s = 0; s < 160u; ++s) {
            if (s == 40u) set(true, 0.25f, 0.75f);
            if (s == 80u) set(true, 0.1f, 0.9f);
            if (s == 81u) set(true, 0.05f, 0.95f);
            if (s == 120u) set(false, 0.0f, 0.0f);
            mixer.mix(1.0f);
            const std::span<const float> out = mixer.end_frame();
            for (std::size_t i = 0; i < out.size(); i += 2u) {
                left.push_back(out[i]);
            }
        }
        const auto bend = [&](std::size_t from, std::size_t to) {
            double most = 0.0;
            for (std::size_t i = std::max<std::size_t>(from, 2u); i < to; ++i) {
                most = std::max(most, std::fabs(static_cast<double>(left[i]) - 2.0 * left[i - 1u] + left[i - 2u]));
            }
            return most;
        };
        const std::size_t sub = rate / 400u;
        // The steady sound's bend: the unfiltered tone (the most it bends) well clear of any switch.
        const double steady = bend(10u * sub, 38u * sub);
        double worst = 0.0;
        for (const std::size_t at : switches) {
            worst = std::max(worst, bend(at - 2u, at + 3u * 64u));
        }
        expect(worst <= 1.5 * steady, rate == 48000u ? "AD3: no step at an IIR switch (48 kHz)" : "AD3: no step at an IIR switch (8 kHz)",
               worst / steady);
        // The filter asked last plays: well after the switches at 80 and 81, the level of the 0.05/0.95 filter on from
        // the start (and not the 0.1/0.9 one's, which is far louder at 1.5 kHz).
        const auto level_of = [&](const std::vector<float>& samples) {
            double level = 0.0;
            for (std::size_t i = 100u * sub; i < 118u * sub; ++i) {
                level = std::max(level, std::fabs(static_cast<double>(samples[i])));
            }
            return level;
        };
        Game alone_game;
        NebulaVoice& alone = *tone_game(alone_game);
        alone.iir_on = 1u;
        alone.iir[0] = 0.05f;
        alone.iir[2] = 0.95f;
        AudioMixer alone_mixer(rate);
        alone_game.attach(alone_mixer);
        std::vector<float> reference;
        for (std::uint32_t s = 0; s < 120u; ++s) {
            alone_mixer.mix(1.0f);
            const std::span<const float> out = alone_mixer.end_frame();
            for (std::size_t i = 0; i < out.size(); i += 2u) {
                reference.push_back(out[i]);
            }
        }
        const double ratio = level_of(left) / level_of(reference);
        expect(near(ratio, 1.0, 0.02), "AD3: the filter asked last is the one that plays", ratio);
    }
    // AD2: a filter with a DC gain of 1.6 on a full-scale wave: the voice's output past 1, not held at 32767/32768.
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 32767);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    v.iir_on = 1u;
    v.iir[0] = 0.8f;
    v.iir[2] = 0.5f;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 7u);
    expect(out[2u * 700u] > 0.75f, "AD2: the IIR's output stays float past full scale", out[2u * 700u]);
}

// Oscillators: `rate` is the frequency.
void test_square() {
    Game game;
    NebulaVoice& v = game.voices[0];
    v = {};
    v.active = 1u;
    v.starting = 1u;
    v.rate = 2000.0f;
    v.format = NEBULA_AUDIO_OSCILLATOR;
    v.oscillator = NEBULA_AUDIO_SQUARE;
    v.sends[0] = {NEBULA_AUDIO_BUS_LEFT, 32767 / 65536.0f, 32767 / 65536.0f};
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 10u);
    int changes = 0;
    for (std::size_t i = 1; i < 1200u; ++i) {
        if ((out[i * 2u] > 0.0f) != (out[(i - 1u) * 2u] > 0.0f)) ++changes;
    }
    // 25 ms at 2 kHz: 50 cycles, 100 edges.
    expect(changes >= 99 && changes <= 100, "square frequency", changes);
}

// Volume categories: a voice follows the setting the game names.
void test_categories() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, 16384);
    }
    game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767).category = NEBULA_SOUND_MUSIC;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    mixer.set_category_gains({1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f});
    const std::vector<float> out = run(mixer, 2u);
    expect(near(out[2u * 100u], 0.0, 1e-6), "muted music", out[2u * 100u]);
    // A voice in the voices category follows that gain; music ramps back up over 10 ms.
    NebulaVoice& named = game.pcm16(1u, 0u, 4096u, NEBULA_AUDIO_BUS_RIGHT, 32767);
    named.category = NEBULA_SOUND_VOICE;
    mixer.set_category_gains({1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f});
    const std::vector<float> named_out = run(mixer, 7u);
    expect(near(named_out[2u * 100u + 1u], 0.0, 1e-6), "muted voices", named_out[2u * 100u + 1u]);
    expect(near(named_out[2u * 800u], 0.5 * 32767.0 / 65536.0, 1e-3), "music back on", named_out[2u * 800u]);
}

// A movie frame's audio record: its stereo sample count, then a constant left and right.
std::vector<std::uint8_t> thp_record(std::uint32_t samples, std::int16_t left, std::int16_t right) {
    std::vector<std::uint8_t> record(4u + samples * 4u);
    std::memcpy(record.data(), &samples, sizeof(samples));
    for (std::uint32_t i = 0; i < samples; ++i) {
        std::memcpy(record.data() + 4u + i * 4u, &left, sizeof(left));
        std::memcpy(record.data() + 6u + i * 4u, &right, sizeof(right));
    }
    return record;
}

// A movie record: its stereo sample count, then the samples.
void test_movie_record() {
    galaxy::audio::MovieAudio movie;
    movie.open(false, 32000u);
    const std::uint32_t samples = 2u;
    std::array<std::uint8_t, 4u + 8u> record{};
    std::memcpy(record.data(), &samples, sizeof(samples));
    const std::array<std::int16_t, 4> pcm{16384, -16384, 8192, -8192};
    std::memcpy(record.data() + 4u, pcm.data(), sizeof(pcm));
    expect(movie.push(record.data(), record.size()), "a record queues");
    expect(movie.push(record.data(), record.size()), "the next queues");
    expect(!movie.push(record.data(), 8u), "a short record is refused");
    std::array<float, 4> out{};
    movie.pull(out.data(), 2u, 32000u);
    expect(near(out[0], 0.5, 1e-4), "left", out[0]);
    expect(near(out[1], -0.5, 1e-4), "right", out[1]);
    expect(near(out[2], 0.25, 1e-4), "left, next", out[2]);
}

// The room the player reads its sound ahead by; two frames start it; after that any frame plays, so the last plays out.
void test_movie_room() {
    galaxy::audio::MovieAudio movie;
    movie.open(false, 32000u);
    const std::vector<std::uint8_t> record = thp_record(100u, 2048, -2048);
    expect(movie.room() == galaxy::audio::MovieAudio::kQueueFrames, "an empty queue has all its room");
    expect(movie.push(record.data(), record.size()), "the first frame queues");
    expect(movie.room() == galaxy::audio::MovieAudio::kQueueFrames - 1u, "one frame less room");
    std::vector<float> out(2u * 150u, 0.0f);
    movie.pull(out.data(), 150u, 32000u);
    expect(out[0] == 0.0f, "one frame waiting: silent", out[0]);
    expect(movie.push(record.data(), record.size()), "the second frame queues");
    movie.pull(out.data(), 150u, 32000u);
    expect(out[0] != 0.0f, "two frames waiting: it starts", out[0]);
    std::fill(out.begin(), out.end(), 0.0f);
    movie.pull(out.data(), 50u, 32000u);
    expect(out[0] != 0.0f, "the last frame plays out", out[0]);
    expect(movie.room() == galaxy::audio::MovieAudio::kQueueFrames, "the queue is dry");
    movie.set_unplayed(150u, 32000u);
    expect(near(movie.position(), 0.5, 1e-9), "half of the first frame played", movie.position());
    movie.set_unplayed(100u, 32000u);
    expect(near(movie.position(), 1.0, 1e-9), "the first frame played", movie.position());
    movie.set_unplayed(25u, 32000u);
    expect(near(movie.position(), 1.75, 1e-9), "three quarters of the second", movie.position());
    movie.set_unplayed(0u, 32000u);
    expect(near(movie.position(), 2.0, 1e-9), "both played", movie.position());
    expect(movie.push(record.data(), record.size()), "another frame queues");
    std::fill(out.begin(), out.end(), 0.0f);
    movie.pull(out.data(), 40u, 32000u);
    expect(out[0] != 0.0f, "a frame after a dry moment plays at once", out[0]);
    for (std::size_t i = movie.room(); i != 0u; --i) {
        expect(movie.push(record.data(), record.size()), "room for a frame");
    }
    expect(movie.room() == 0u && !movie.push(nullptr, 0u), "a full queue has no room");
}

// The movie's end is heard once its last sample has left the output, while the mixer goes on making other sound after
// it (the output's latency stays in unplayed for good): position reaches the frame count.
void test_movie_end_heard() {
    galaxy::audio::MovieAudio movie;
    movie.open(false, 32000u);
    const std::vector<std::uint8_t> record = thp_record(100u, 2048, -2048);
    expect(movie.push(record.data(), record.size()), "the first frame queues");
    expect(movie.push(record.data(), record.size()), "the second frame queues");
    std::vector<float> out(2u * 300u, 0.0f);
    movie.pull(out.data(), 300u, 32000u);  // both frames, then 100 samples of the mixer's other sound
    movie.set_unplayed(300u, 32000u);
    expect(near(movie.position(), 0.0, 1e-9), "nothing played yet", movie.position());
    movie.set_unplayed(150u, 32000u);
    expect(near(movie.position(), 1.5, 1e-9), "half of the second frame played", movie.position());
    for (int i = 0; i < 4; ++i) {
        movie.pull(out.data(), 300u, 32000u);  // the mixer goes on; the output keeps its latency
        movie.set_unplayed(300u, 32000u);
    }
    expect(near(movie.position(), 2.0, 1e-9), "the last frame is heard with the latency still queued", movie.position());
}

// The movie's 32 kHz sound at 48 kHz: its level through the player's gain, and silent until the frame after the current
// one is decoded too.
void test_stream() {
    Game game;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    galaxy::audio::MovieAudio& movie = mixer.movie();
    movie.open(false, 32000u);
    const std::vector<std::uint8_t> record = thp_record(560u, 2048, -2048);
    std::vector<float> out;
    expect(movie.push(record.data(), record.size()), "room for a frame");
    for (int s = 0; s < 7; ++s) mixer.mix(1.0f);
    const std::span<const float> first = mixer.end_frame();
    expect(near(first[2u * 400u], 0.0, 1e-6), "one frame waiting: silent", first[2u * 400u]);
    for (int f = 0; f < 3; ++f) {
        expect(movie.push(record.data(), record.size()), "room for a frame");
        for (int s = 0; s < 7; ++s) mixer.mix(1.0f);
        const std::span<const float> frame = mixer.end_frame();
        out.assign(frame.begin(), frame.end());
    }
    expect(out.size() == 840u * 2u, "stream frame length", static_cast<double>(out.size()));
    expect(near(out[2u * 400u], 0.0625, 1e-3), "stream left", out[2u * 400u]);
    expect(near(out[2u * 400u + 1u], -0.0625, 1e-3), "stream right", out[2u * 400u + 1u]);
    movie.set_gain(0.25f, 0);
    for (int f = 0; f < 2; ++f) {
        movie.push(record.data(), record.size());
        for (int s = 0; s < 7; ++s) mixer.mix(1.0f);
        const std::span<const float> frame = mixer.end_frame();
        out.assign(frame.begin(), frame.end());
    }
    expect(near(out[2u * 400u], 0.0625 * 0.25, 1e-4), "gain 0.25", out[2u * 400u]);
    for (int f = 0; f < 30; ++f) {
        if (!movie.push(record.data(), record.size())) break;
    }
    expect(!movie.push(nullptr, 0u), "20 frames waiting: no room");
}

// A movie's sound as the cook writes it: `value(i)` on both sides from sample 0 on, in records of a 30th of a second.
struct MovieSignal {
    std::uint32_t rate;
    std::function<std::int16_t(std::uint64_t)> value;
    std::uint64_t next = 0u;

    // Fills the player's queue: every frame it has room for.
    void feed(galaxy::audio::MovieAudio& movie) {
        while (movie.room() != 0u) {
            const std::uint32_t samples = rate / 30u;
            std::vector<std::uint8_t> record(4u + samples * 4u);
            std::memcpy(record.data(), &samples, sizeof(samples));
            for (std::uint32_t i = 0; i < samples; ++i) {
                const std::int16_t v = value(next++);
                std::memcpy(record.data() + 4u + i * 4u, &v, sizeof(v));
                std::memcpy(record.data() + 6u + i * 4u, &v, sizeof(v));
            }
            expect(movie.push(record.data(), record.size()), "a record queues");
        }
    }
};

// The subframes of the test's frames in turn: 6, 7, 8 (a frame is 15 to 20 ms).
std::uint32_t frame_subframes(std::size_t frame) {
    return 6u + static_cast<std::uint32_t>(frame % 3u);
}

// Plays `frames` frames of `signal` through a mixer at `output` Hz; the output's left side (and each frame's length).
std::vector<float> play_movie(std::uint32_t output, MovieSignal& signal, std::size_t frames,
                              std::vector<std::size_t>* lengths = nullptr) {
    Game game;
    AudioMixer mixer(output);
    game.attach(mixer);
    galaxy::audio::MovieAudio& movie = mixer.movie();
    movie.open(false, signal.rate);
    std::vector<float> left;
    for (std::size_t f = 0; f < frames; ++f) {
        signal.feed(movie);
        for (std::uint32_t s = 0; s < frame_subframes(f); ++s) {
            mixer.mix(1.0f);
        }
        const std::span<const float> out = mixer.end_frame();
        for (std::size_t i = 0; i < out.size(); i += 2u) {
            left.push_back(out[i]);
        }
        if (lengths != nullptr) {
            lengths->push_back(out.size() / 2u);
        }
    }
    return left;
}

// A tone's frequency in Hz from its rising zero crossings (each placed between its two samples) over `samples` at `rate`.
double tone_frequency(const std::vector<float>& samples, std::size_t from, std::uint32_t rate) {
    double first = -1.0;
    double last = -1.0;
    std::size_t crossings = 0u;
    for (std::size_t i = from + 1u; i < samples.size(); ++i) {
        if (samples[i - 1u] < 0.0f && samples[i] >= 0.0f) {
            const double at = static_cast<double>(i - 1u) + samples[i - 1u] / (samples[i - 1u] - samples[i]);
            if (crossings == 0u) {
                first = at;
            }
            last = at;
            ++crossings;
        }
    }
    return crossings < 2u ? 0.0 : static_cast<double>(crossings - 1u) * rate / (last - first);
}

// A movie at 44.1 or 48 kHz plays at its own speed at either output rate: a 1 kHz tone stays 1 kHz, and the movie's
// clock (position) has taken exactly the samples its rate gives the subframes run.
void test_stream_rates() {
    for (const std::uint32_t movie_rate : {44100u, 48000u, 32000u}) {
        for (const std::uint32_t output : {48000u, 44100u}) {
            MovieSignal signal{movie_rate, [movie_rate](std::uint64_t i) {
                                   return static_cast<std::int16_t>(std::lround(8192.0 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / movie_rate)));
                               }};
            Game game;
            AudioMixer mixer(output);
            game.attach(mixer);
            galaxy::audio::MovieAudio& movie = mixer.movie();
            movie.open(false, movie_rate);
            std::vector<float> left;
            std::uint64_t subframes = 0u;
            for (std::size_t f = 0; f < 120u; ++f) {
                signal.feed(movie);
                for (std::uint32_t s = 0; s < frame_subframes(f); ++s) {
                    mixer.mix(1.0f);
                }
                subframes += frame_subframes(f);
                const std::span<const float> out = mixer.end_frame();
                for (std::size_t i = 0; i < out.size(); i += 2u) {
                    left.push_back(out[i]);
                }
            }
            const double hertz = tone_frequency(left, output / 10u, output);
            expect(near(hertz, 1000.0, 0.5), "a 1 kHz tone plays at 1 kHz", hertz);
            // The movie's clock (its samples, a record a 30th of a second): half a second of output unplayed is half a
            // second of the movie; all played, it has taken exactly its rate's share of the subframes run.
            const double record = static_cast<double>(movie_rate / 30u);
            movie.set_unplayed(output / 2u, output);
            const double half = movie.position() * record;
            movie.set_unplayed(0u, output);
            const double taken = movie.position() * record;
            expect(near(taken, static_cast<double>(subframes * movie_rate / 400u), 1.0), "the movie's samples taken", taken);
            expect(near(taken - half, movie_rate / 2.0, 1.0), "half a second unplayed is half a second of the movie",
                   taken - half);
        }
    }
}

// A movie above the output's rate is cut at the output's Nyquist: a 20 kHz tone of a 48 kHz movie does not fold into a
// 32 kHz output (it would sound at 12 kHz).
void test_stream_above_output() {
    MovieSignal signal{48000u, [](std::uint64_t i) {
                           return static_cast<std::int16_t>(std::lround(8192.0 * std::sin(2.0 * kPi * 20000.0 * static_cast<double>(i) / 48000.0)));
                       }};
    const std::vector<float> left = play_movie(32000u, signal, 60u);
    double energy = 0.0;
    for (std::size_t i = 3200u; i < left.size(); ++i) {
        energy += static_cast<double>(left[i]) * left[i];
    }
    const double rms = std::sqrt(energy / static_cast<double>(left.size() - 3200u));
    expect(rms < 0.25 * 0.01, "a tone above the output's Nyquist is held under 1% (-40 dB)", rms);
}

// AU5: the movie's kernels are made with the output's rate, never at a movie's start on the device's thread: a 96 kHz,
// an 88.2 kHz and a 90 kHz movie (between two standard rates) at a 48 kHz output make none. The 90 kHz one takes the
// 96 kHz kernel (a lower cutoff), so its 30 kHz tone (folding to 18 kHz if it passed) stays out too. A change of the
// output's rate makes them anew, once.
void test_stream_kernels_made_at_open() {
    Game game;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::uint64_t at_open = mixer.stats().stream_kernels_made;
    expect(at_open == 6u, "AU5: one kernel for each standard rate above 48 kHz", static_cast<double>(at_open));
    for (const std::uint32_t movie_rate : {96000u, 88200u, 90000u}) {
        MovieSignal signal{movie_rate, [movie_rate](std::uint64_t i) {
                               return static_cast<std::int16_t>(
                                   std::lround(8192.0 * std::sin(2.0 * kPi * 30000.0 * static_cast<double>(i) / movie_rate)));
                           }};
        galaxy::audio::MovieAudio& movie = mixer.movie();
        movie.open(false, movie_rate);
        std::vector<float> left;
        for (std::size_t f = 0; f < 60u; ++f) {
            signal.feed(movie);
            for (std::uint32_t s = 0; s < frame_subframes(f); ++s) {
                mixer.mix(1.0f);
            }
            const std::span<const float> out = mixer.end_frame();
            for (std::size_t i = 0; i < out.size(); i += 2u) {
                left.push_back(out[i]);
            }
        }
        double energy = 0.0;
        for (std::size_t i = 4800u; i < left.size(); ++i) {
            energy += static_cast<double>(left[i]) * left[i];
        }
        const double rms = std::sqrt(energy / static_cast<double>(left.size() - 4800u));
        expect(rms < 0.25 * 0.01, "AU5: a tone above the output's Nyquist held under -40 dB", rms);
        expect(mixer.stats().stream_kernels_made == at_open, "AU5: no kernel made at the movie's start",
               static_cast<double>(mixer.stats().stream_kernels_made));
        movie.close();
        (void)mixer.end_frame();
    }
    mixer.set_rate(44100u);
    expect(mixer.stats().stream_kernels_made == at_open + 7u, "AU5: a new output rate makes its own, once",
           static_cast<double>(mixer.stats().stream_kernels_made - at_open));
    mixer.set_rate(44100u);
    expect(mixer.stats().stream_kernels_made == at_open + 7u, "AU5: the same rate again makes none",
           static_cast<double>(mixer.stats().stream_kernels_made - at_open));
}

// AU6: the shared voice kernels read a 12 kHz tone of a 48 kHz sound a fraction between its samples within -50 dB of the
// tone itself (a straight line between two samples misses by more than -20 dB); a loop of whole cycles read across its
// seam through the taps (loop end, then loop start) is the tone unbroken; the mixer and the mods' sounds share one set.
void test_shared_voice_kernels() {
    using galaxy::audio::kernel_read;
    using galaxy::audio::voice_kernel;
    const auto tone = [](double at) { return static_cast<float>(0.5 * std::sin(2.0 * kPi * 12000.0 * at / 48000.0)); };
    std::vector<float> sound(4800u);
    for (std::size_t i = 0; i < sound.size(); ++i) {
        sound[i] = tone(static_cast<double>(i));
    }
    const auto at = [&sound](std::int64_t j) {
        return j < 0 || j >= static_cast<std::int64_t>(sound.size()) ? 0.0f : sound[static_cast<std::size_t>(j)];
    };
    double most_sinc = 0.0;
    double most_line = 0.0;
    for (double place = 100.37; place < 4700.0; place += 1.0) {
        const double truth = tone(place);
        const double read = kernel_read(voice_kernel(1.0), place, at);
        most_sinc = std::max(most_sinc, std::abs(read - truth));
        const auto whole = static_cast<std::size_t>(place);
        const double t = place - static_cast<double>(whole);
        most_line = std::max(most_line, std::abs(sound[whole] + (sound[whole + 1u] - sound[whole]) * t - truth));
    }
    expect(most_sinc < 0.5 * 0.00316, "AU6: the sinc read within -50 dB of the tone", most_sinc);
    expect(most_line > 0.5 * 0.1, "AU6: (a straight line misses by more than -20 dB)", most_line);
    // A loop of 400 samples (100 whole cycles) from 1000: read on past its end, the taps take its start.
    const auto looped = [&sound](std::int64_t j) {
        if (j >= 1400) {
            j = 1000 + (j - 1000) % 400;
        }
        return sound[static_cast<std::size_t>(j)];
    };
    double most_seam = 0.0;
    for (double place = 1390.25; place < 1410.0; place += 0.5) {
        const double read = kernel_read(voice_kernel(1.0), place, looped);
        most_seam = std::max(most_seam, std::abs(read - static_cast<double>(tone(place))));
    }
    expect(most_seam < 0.5 * 0.00316, "AU6: a loop's seam is the tone unbroken", most_seam);
    expect(&voice_kernel(1.0) == &voice_kernel(1.02) && &voice_kernel(1.0) != &voice_kernel(1.5) &&
               voice_kernel(3.0).taps() == galaxy::audio::kVoiceKernelTaps,
           "AU6: one set of kernels, chosen by the step");
}

// The disc's movies (32 kHz): every output is the sum over the taps of the movie's samples round its place, as written here
// the long way, at every output rate, below the movie's too, at full gain.
void test_stream_32k_as_before() {
    const auto value = [](std::uint64_t i) {
        const double t = static_cast<double>(i) / 32000.0;
        const std::uint32_t noise = static_cast<std::uint32_t>(i * 2654435761u) >> 20;  // 0..4095
        return static_cast<std::int16_t>(std::lround(9000.0 * std::sin(2.0 * kPi * 997.0 * t) + 6000.0 * std::sin(2.0 * kPi * 7919.0 * t)) +
                                         static_cast<std::int32_t>(noise) - 2048);
    };
    for (const std::uint32_t output : {22050u, 32000u, 44100u, 48000u, 96000u}) {
        MovieSignal signal{32000u, value};
        std::vector<std::size_t> lengths;
        const std::vector<float> left = play_movie(output, signal, 90u, &lengths);
        // As it was: the kernel cut at min(1, output / 32 kHz), 80 samples a subframe, outputs a step of 32 kHz / output
        // apart with the place carried from frame to frame.
        const double ratio = static_cast<double>(output) / 32000u;
        const galaxy::audio::InterpolationKernel kernel(128u, std::min(1.0, ratio), 7.0, 512u);
        const std::size_t taps = kernel.taps();
        const std::size_t keep = taps + 1u;
        std::vector<float> history(keep * 2u, 0.0f);
        std::vector<float> x;
        double place = 0.0;
        std::uint64_t next = 0u;
        std::size_t at_out = 0u;
        std::size_t differ = 0u;
        for (std::size_t f = 0; f < lengths.size(); ++f) {
            const std::size_t outputs = lengths[f];
            const std::uint32_t frames = frame_subframes(f) * 80u;
            x.assign(history.begin(), history.end());
            for (std::uint32_t i = 0; i < frames; ++i) {
                const float v = value(next++) * (1.0f / 32768.0f);
                x.push_back(v);
                x.push_back(v);
            }
            const double step = 1.0 / ratio;
            const double origin = static_cast<double>(taps / 2u) + place;
            for (std::size_t j = 0; j < outputs; ++j) {
                const double at = origin + static_cast<double>(j) * step;
                const auto whole = static_cast<std::size_t>(at);
                const galaxy::audio::InterpolationKernel::Phase p = kernel.phase(at - static_cast<double>(whole));
                const std::size_t lead = taps / 2u - 1u;
                const std::size_t first = whole >= lead ? whole - lead : 0u;
                float l = 0.0f;
                for (std::size_t k = 0; k < taps; ++k) {
                    l += (p.from[k] + (p.to[k] - p.from[k]) * p.part) * x[(first + k) * 2u];
                }
                if (left[at_out++] != 0.0f + l) {
                    ++differ;
                }
            }
            place += static_cast<double>(outputs) * step - static_cast<double>(frames);
            std::copy(x.end() - static_cast<std::ptrdiff_t>(keep * 2u), x.end(), history.begin());
        }
        expect(at_out == left.size() && !left.empty(), "every output compared", static_cast<double>(at_out));
        expect(differ == 0u, "a 32 kHz movie's samples as before", static_cast<double>(differ));
    }
}

// A fade of the movie's gain moves every sample, not in 128 steps: 0 to 1 over 100 ms is a straight line of 3200 steps
// at 32 kHz and 4800 at 48 kHz (the ramp is the movie's milliseconds).
void test_movie_fade_steps() {
    for (const std::uint32_t rate : {32000u, 48000u}) {
        galaxy::audio::MovieAudio movie;
        movie.open(false, rate);
        movie.set_gain(0.0f, 0);
        const std::uint32_t samples = rate / 10u;
        const std::vector<std::uint8_t> record = thp_record(samples, 16384, 16384);
        expect(movie.push(record.data(), record.size()) && movie.push(record.data(), record.size()), "two frames queue");
        movie.set_gain(1.0f, 100);
        std::vector<float> out(2u * samples, 0.0f);
        movie.pull(out.data(), samples, rate);
        std::size_t levels = 1u;
        bool rising = true;
        for (std::size_t i = 1; i < samples; ++i) {
            levels += out[i * 2u] != out[(i - 1u) * 2u] ? 1u : 0u;
            rising = rising && out[i * 2u] > out[(i - 1u) * 2u];
        }
        expect(levels == samples && rising, "every sample of the fade a level of its own", static_cast<double>(levels));
        expect(near(out[(samples / 2u) * 2u], 0.25, 1e-3), "half way: half the gain (a straight line)", out[(samples / 2u) * 2u]);
        expect(near(out[(samples - 1u) * 2u], 0.5, 1e-3), "the fade's end: full", out[(samples - 1u) * 2u]);
        std::fill(out.begin(), out.end(), 0.0f);
        movie.pull(out.data(), 1u, rate);
        expect(out[0] == 0.5f, "after the fade: the target", out[0]);
    }
}

// A forced stop halves the volume each subframe and finishes the voice.
void test_forced_stop() {
    Game game;
    for (std::uint32_t i = 0; i < 40960u; ++i) {
        game.put16(i * 2u, 1000);
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 40960u, NEBULA_AUDIO_BUS_LEFT, 12000);
    AudioMixer mixer(48000u);
    game.attach(mixer);
    (void)run(mixer, 1u);
    v.forced_stop = 1u;
    (void)run(mixer, 20u);
    expect(v.finished == 1u, "forced stop finishes", v.finished);
}

// A loop shorter than a read (one sample, about 80 wraps a subframe) plays on as long as it is asked for (P-286); a
// loop of no samples ends its voice and is noted in the loss report.
void test_pcm_short_loop() {
    Game game;
    for (std::uint32_t i = 0; i < 16u; ++i) {
        game.put16(i * 2u, 8192);  // 0.25
    }
    NebulaVoice& v = game.pcm16(0u, 0u, 16u, NEBULA_AUDIO_BUS_LEFT, 32767, true);
    v.loop_start = 15u;
    AudioMixer mixer(48000u);
    game.attach(mixer);
    const std::vector<float> out = run(mixer, 40u);
    const double level = 0.25 * 32767.0 / 65536.0;
    expect(v.finished == 0u, "a one-sample loop never finishes", v.finished);
    for (const std::size_t at : {std::size_t{1000}, std::size_t{2000}, std::size_t{4700}}) {
        expect(near(out[at * 2u], level, 1e-4), "a one-sample loop plays its sample on", out[at * 2u]);
    }
    const auto lost = [] {
        return galaxy::loss::counters[static_cast<unsigned>(galaxy::loss::Kind::SoundLoop)].load(std::memory_order_relaxed);
    };
    const std::uint64_t before = lost();
    NebulaVoice& empty = game.pcm16(1u, 0u, 16u, NEBULA_AUDIO_BUS_RIGHT, 32767, true);
    empty.loop_start = 16u;
    const std::vector<float> after = run(mixer, 20u);
    expect(empty.finished == 1u, "a loop of no samples ends the voice", empty.finished);
    expect(lost() == before + 1u, "a loop of no samples is a loss", static_cast<double>(lost() - before));
    expect(near(after[1000u * 2u + 1u], 0.0, 1e-6), "a loop of no samples: silence after it", after[1000u * 2u + 1u]);
}

// The longest FIR (31 taps back at 32 kHz; a larger tap count is cut to it) at the highest output rate: the whole of its
// reach and a subframe pass through the scratch made with the rate (P-286): a step comes out 31 x 6 samples later.
void test_fir_longest() {
    Game game;
    for (std::uint32_t i = 0; i < 4096u; ++i) {
        game.put16(i * 2u, i >= 200u ? 16384 : 0);
    }
    (void)game.pcm16(0u, 0u, 4096u, NEBULA_AUDIO_BUS_LEFT, 32767);
    NebulaVoice& filtered = game.pcm16(1u, 0u, 4096u, NEBULA_AUDIO_BUS_RIGHT, 32767);
    filtered.fir_taps = 255u;
    filtered.fir[0] = 32767.0f / 32768.0f;
    AudioMixer mixer(192000u);
    game.attach(mixer);
    mixer.set_dsp(kAuthored);
    const std::vector<float> out = run(mixer, 8u);
    std::size_t rise_left = 0;
    std::size_t rise_right = 0;
    for (std::size_t i = 0; i < out.size() / 2u; ++i) {
        if (rise_left == 0 && out[i * 2u] > 0.06f) rise_left = i;
        if (rise_right == 0 && out[i * 2u + 1u] > 0.06f) rise_right = i;
    }
    expect(rise_left != 0u && rise_right == rise_left + 186u, "the longest FIR at 192 kHz: 186 samples late",
           static_cast<double>(rise_right) - static_cast<double>(rise_left));
}

// A device of any rate gets sound at one the mixer takes: its own, else a whole division of it.
static_assert(galaxy::host::stream_rate(44100u) == 44100u && galaxy::host::stream_rate(192000u) == 192000u);
static_assert(galaxy::host::stream_rate(384000u) == 192000u && galaxy::host::stream_rate(352800u) == 176400u &&
              galaxy::host::stream_rate(768000u) == 192000u);
static_assert(galaxy::host::stream_rate(0u) == 48000u);

// No device: the clock gives the rate's frames each second whatever the steps' grain (44.1 kHz in 5 ms steps is 220.5
// frames a step), and a stall starts it over with no burst (P-286).
void test_pull_clock() {
    using galaxy::host::PullClock;
    for (const std::uint32_t rate : {44100u, 48000u, 22050u, 96000u}) {
        PullClock clock;
        std::int64_t now = 7'000'000'000;  // any origin
        clock.start(now, rate);
        std::uint64_t made = 0u;
        // 10 minutes of steps of 4 to 6 ms (a wait's grain), in a fixed pattern.
        const std::int64_t steps[] = {5'000'000, 4'000'000, 6'000'000, 5'300'000, 4'700'000};
        std::uint32_t most = 0u;
        for (std::size_t i = 0; now < 7'000'000'000 + 600 * PullClock::kSecondNs; ++i) {
            now += steps[i % 5u];
            const std::uint32_t frames = clock.take(now);
            made += frames;
            most = std::max(most, frames);
        }
        const std::int64_t elapsed = now - 7'000'000'000;
        const auto due = static_cast<std::uint64_t>(elapsed / PullClock::kSecondNs * rate +
                                                    elapsed % PullClock::kSecondNs * rate / PullClock::kSecondNs);
        expect(made == due, "the clock: every frame of 10 minutes, none lost to rounding", static_cast<double>(made) - static_cast<double>(due));
        expect(most <= rate * 6u / 1000u + 1u, "the clock: a step's frames, no more", most);
        // A stall of 2 s: nothing owed for it, then the rate again from that moment.
        now += 2 * PullClock::kSecondNs;
        expect(clock.take(now) == 0u, "after a stall: no burst", 0.0);
        std::uint64_t again = 0u;
        for (int i = 0; i < 200; ++i) {
            now += 5'000'000;
            again += clock.take(now);
        }
        expect(again == rate, "after a stall: the rate again", static_cast<double>(again));
    }
}

// The Windows fill (P-072): two periods from the start; a late wake raises it a period and two quiet minutes lower it
// again; an under-run raises the floor, which comes down a period after each ten quiet minutes (AU3); never past four
// periods or the buffer, never below two.
void test_fill_policy() {
    using galaxy::host::FillPolicy;
    constexpr std::int64_t kMs = 1'000'000;
    FillPolicy fill;
    fill.open(480u, 4800u, 48000u);  // 10 ms periods
    std::int64_t now = 0;
    fill.started(now);
    expect(fill.fill() == 960u, "the fill starts at two periods", fill.fill());
    const auto steady = [&](std::int64_t for_ns) {
        bool changed = false;
        for (const std::int64_t end = now + for_ns; now < end;) {
            now += 10 * kMs;
            changed = fill.wake(now, 480u) != FillPolicy::Change::None || changed;
        }
        return changed;
    };
    expect(!steady(600 * 1000 * kMs), "ten steady minutes: no change", fill.fill());
    now += 16 * kMs;  // a wake more than one and a half periods late
    expect(fill.wake(now, 480u) == FillPolicy::Change::Raised && fill.periods() == 3u, "a late wake raises a period",
           fill.periods());
    (void)steady(100 * 1000 * kMs);
    expect(fill.periods() == 3u, "kept through 100 quiet seconds", fill.periods());
    (void)steady(30 * 1000 * kMs);
    expect(fill.periods() == 2u, "lowered after two quiet minutes", fill.periods());
    (void)steady(600 * 1000 * kMs);
    expect(fill.periods() == 2u, "never below two periods", fill.periods());
    // An under-run at two periods: three is the floor from now on.
    now += 10 * kMs;
    expect(fill.wake(now, 0u) == FillPolicy::Change::Raised && fill.periods() == 3u && fill.underruns() == 1u,
           "an under-run raises and is counted", static_cast<double>(fill.underruns()));
    (void)steady(590 * 1000 * kMs);
    expect(fill.periods() == 3u && fill.floor_periods() == 3u, "a level once needed is kept through ten quiet minutes",
           fill.periods());
    (void)steady(20 * 1000 * kMs);
    expect(fill.periods() == 2u && fill.floor_periods() == 2u, "AU3: past ten quiet minutes the floor and the fill come down",
           fill.periods());
    // Planted: the floor raised again, then trouble within its ten minutes: the quiet starts again from the trouble.
    now += 10 * kMs;
    expect(fill.wake(now, 0u) == FillPolicy::Change::Raised && fill.floor_periods() == 3u, "an under-run raises it again",
           fill.floor_periods());
    (void)steady(400 * 1000 * kMs);
    now += 16 * kMs;  // a late wake: trouble
    (void)fill.wake(now, 480u);
    (void)steady(400 * 1000 * kMs);
    expect(fill.floor_periods() == 3u, "AU3: trouble within the ten minutes keeps the floor", fill.floor_periods());
    (void)steady(210 * 1000 * kMs);
    expect(fill.floor_periods() == 2u && fill.periods() == 2u, "AU3: ten quiet minutes after the last trouble it comes down",
           fill.periods());
    now += 10 * kMs;
    (void)fill.wake(now, 0u);  // at two: the floor is three again
    (void)steady(130 * 1000 * kMs);
    // A slow render raises above the floor; the quiet takes it back to the floor, no lower.
    expect(fill.rendered(now, now + 8 * kMs) == FillPolicy::Change::Raised && fill.periods() == 4u,
           "a render over three quarters of a period raises", fill.periods());
    now += 10 * kMs;
    expect(fill.wake(now, 0u) == FillPolicy::Change::None && fill.periods() == 4u, "never past four periods", fill.periods());
    (void)steady(590 * 1000 * kMs);
    expect(fill.periods() == 4u && fill.floor_periods() == 4u, "the floor rose with the under-run at four", fill.periods());
    // A stream opened again keeps the session's floor; a small buffer caps the fill at the whole periods it holds and
    // asks for a larger one.
    fill.open(480u, 1000u, 48000u);
    expect(fill.periods() == 4u && fill.fill() == 960u && fill.wants_bigger_buffer(),
           "reopened: the floor kept, the buffer's whole periods the most", fill.fill());
    // AU3: the larger buffer's stream starts the floor's quiet again; each ten quiet minutes take a period off, to two.
    fill.open(480u, 4800u, 48000u);
    fill.started(now);
    (void)steady(590 * 1000 * kMs);
    expect(fill.periods() == 4u, "AU3: reopened: the floor kept for ten quiet minutes", fill.periods());
    (void)steady(20 * 1000 * kMs);
    expect(fill.periods() == 3u && fill.floor_periods() == 3u, "AU3: then a period off", fill.periods());
    (void)steady(600 * 1000 * kMs);
    expect(fill.periods() == 2u && fill.floor_periods() == 2u, "AU3: and another", fill.periods());
    (void)steady(1200 * 1000 * kMs);
    expect(fill.periods() == 2u && fill.floor_periods() == 2u, "AU3: never below two", fill.periods());
    FillPolicy fresh;
    fresh.open(480u, 4800u, 48000u);
    expect(fresh.fill() == 960u && fresh.underruns() == 0u, "a new session starts at two periods", fresh.fill());
}

// A device that drains one period each wake, fed the fill less what it holds, as audio_device_wasapi.cpp does: the
// frames written in `seconds` and the wakes that found it empty.
struct DrainResult {
    std::uint64_t written = 0u;
    std::uint64_t empty_wakes = 0u;
    std::uint32_t least_fill = 0xFFFFFFFFu;
    bool whole_periods = true;
    bool within_buffer = true;
};

DrainResult drain(galaxy::host::FillPolicy& fill, std::uint32_t period, std::uint32_t buffer, std::uint32_t rate,
                  std::int64_t& now, std::int64_t seconds, std::uint32_t trouble_every = 0u) {
    DrainResult out;
    const std::int64_t period_ns = static_cast<std::int64_t>(period) * 1'000'000'000 / rate;
    std::uint32_t padding = fill.fill();
    const std::int64_t wakes = seconds * 1'000'000'000 / period_ns;
    for (std::int64_t i = 0; i < wakes; ++i) {
        now += period_ns;
        padding = padding > period ? padding - period : 0u;
        if (trouble_every != 0u && i % trouble_every == 0) {
            padding = 0u;  // a stall: the device ran dry
        }
        out.empty_wakes += padding == 0u ? 1u : 0u;
        (void)fill.wake(now, padding);
        const std::uint32_t f = fill.fill();
        out.least_fill = std::min(out.least_fill, f);
        out.whole_periods = out.whole_periods && f % period == 0u;
        out.within_buffer = out.within_buffer && f <= buffer;
        if (padding < f) {
            out.written += f - padding;
            padding = f;
        }
    }
    return out;
}

// The low-latency stream of the 2-core laptop's logs (buffer 1056, period 480 frames, 2.2 periods): the fill is whole
// periods inside the buffer however many under-runs and quiet minutes pass, the device is fed the whole rate, and the
// periods wanted past the buffer ask for a larger one. The fill once counted down from 1056 in periods to 96 frames and
// fed a fifth of the rate (80 sound blocks a second): never again.
void test_fill_low_latency_buffer() {
    using galaxy::host::FillPolicy;
    constexpr std::int64_t kMs = 1'000'000;
    FillPolicy fill;
    fill.open(480u, 1056u, 48000u);
    std::int64_t now = 0;
    fill.started(now);
    expect(fill.capacity() == 2u && fill.fill() == 960u && !fill.wants_bigger_buffer(),
           "1056/480: two whole periods to start", fill.fill());
    // Repeated under-runs (a stall every half second for a minute), then ten quiet minutes, three times over.
    for (int round = 0; round < 3; ++round) {
        const DrainResult stalls = drain(fill, 480u, 1056u, 48000u, now, 60, 50u);
        expect(stalls.whole_periods && stalls.within_buffer && stalls.least_fill >= 960u,
               "1056/480 under-runs: whole periods inside the buffer", stalls.least_fill);
        const DrainResult quiet = drain(fill, 480u, 1056u, 48000u, now, 600);
        expect(quiet.whole_periods && quiet.within_buffer && quiet.least_fill >= 960u && quiet.empty_wakes == 0u,
               "1056/480 quiet: never below two periods, never empty", quiet.least_fill);
        const double per_second = static_cast<double>(quiet.written) / 600.0;
        expect(per_second > 47900.0 && per_second < 48100.0, "1056/480 quiet: the whole rate fed", per_second);
    }
    expect(fill.wants_bigger_buffer(), "1056/480: under-runs want more periods than the buffer holds", fill.periods());
    // The larger buffer (40 ms, 1920 frames): the same floor, four periods held, nothing more asked.
    fill.open(480u, 1920u, 48000u);
    expect(fill.capacity() == 4u && fill.fill() == fill.periods() * 480u && !fill.wants_bigger_buffer(),
           "the larger buffer holds the periods wanted", fill.fill());
    const DrainResult larger = drain(fill, 480u, 1920u, 48000u, now, 600);
    expect(larger.empty_wakes == 0u && larger.whole_periods && larger.within_buffer, "the larger buffer: never empty",
           static_cast<double>(larger.empty_wakes));
    // Another endpoint: the last one's floor is forgotten.
    fill.forget();
    fill.open(480u, 1056u, 48000u);
    expect(fill.periods() == 2u && fill.fill() == 960u && !fill.wants_bigger_buffer(),
           "a new endpoint starts at two periods", fill.periods());
    // 44.1 kHz: 448-frame periods (10.16 ms, not a whole number of milliseconds) in a 1032-frame buffer (2.3 periods).
    FillPolicy cd;
    cd.open(448u, 1032u, 44100u);
    std::int64_t t = 0;
    cd.started(t);
    const DrainResult at44 = drain(cd, 448u, 1032u, 44100u, t, 60, 37u);
    expect(at44.whole_periods && at44.within_buffer && at44.least_fill == 896u, "44.1 kHz: whole 448-frame periods",
           at44.least_fill);
    const DrainResult at44_quiet = drain(cd, 448u, 1032u, 44100u, t, 600);
    const double cd_rate = static_cast<double>(at44_quiet.written) / 600.0;
    expect(at44_quiet.empty_wakes == 0u && cd_rate > 44000.0 && cd_rate < 44200.0, "44.1 kHz: the whole rate fed", cd_rate);
    // A buffer smaller than one period still keeps one whole period.
    FillPolicy tiny;
    tiny.open(480u, 300u, 48000u);
    expect(tiny.fill() == 480u, "a buffer under a period: one period", tiny.fill());
    (void)kMs;
}

// GH/84, 89, 93: a low-latency stream of 128-frame periods (2.7 ms at 48 kHz) under a game whose sound frame comes 15 ms
// late ten times a second (a slow machine's stage entry, the game thread behind other windows). Four periods, the most
// there was, are 10.7 ms: every late frame emptied the device and the sound faded in again from silence (GainRamp), a
// buzz for as long as it lasted, and the buffer was never made larger. The fill is a time as well as periods: it grows
// past the 128-frame stream's buffer, the stream is opened again with the 40 ms buffer as the device does, and no late
// frame empties it after. A 10 ms stream keeps two periods to start, four at most, one a step.
void test_fill_covers_slow_frames() {
    using galaxy::host::FillPolicy;
    constexpr std::uint32_t kRate = 48000u;
    constexpr std::int64_t kMs = 1'000'000;
    FillPolicy fill;
    std::uint32_t period = 128u, buffer = 512u;
    fill.open(period, buffer, kRate);
    expect(fill.start_periods() == 4u && fill.fill() == 512u, "2.7 ms periods: 10.7 ms to start, not 5.3", fill.fill());
    expect(fill.most_periods() == 15u && fill.step() == 2u, "2.7 ms periods: 40 ms at most, 5 ms a step", fill.most_periods());
    std::int64_t now = 0;
    fill.started(now);
    std::uint32_t padding = fill.fill();
    bool reopened = false;
    std::uint64_t empty_first = 0u, empty_last = 0u;
    std::int64_t next_stall = 100 * kMs;
    const auto frames_in = [](std::int64_t ns) { return static_cast<std::uint32_t>(ns * kRate / 1'000'000'000); };
    while (now < 60'000 * kMs) {
        const std::int64_t period_ns = static_cast<std::int64_t>(period) * 1'000'000'000 / kRate;
        std::int64_t step = period_ns;
        if (now >= next_stall) {
            step = 15 * kMs;  // the thread wakes 15 ms on
            next_stall += 100 * kMs;
        }
        now += step;
        const std::uint32_t drained = frames_in(step);
        padding = padding > drained ? padding - drained : 0u;
        if (padding == 0u) {
            (now < 30'000 * kMs ? empty_first : empty_last) += 1u;
        }
        (void)fill.wake(now, padding);
        if (!reopened && fill.wants_bigger_buffer()) {
            // audio_device_wasapi.cpp needs_larger_buffer(): the plain stream, 10 ms periods in a 40 ms buffer.
            reopened = true;
            period = 480u;
            buffer = 1920u;
            fill.open(period, buffer, kRate);
            fill.started(now);
            padding = 0u;
        }
        padding = std::max(padding, fill.fill());
        expect(fill.fill() % period == 0u && fill.fill() <= buffer, "whole periods inside the buffer", fill.fill());
    }
    expect(reopened, "the 2.7 ms stream asks for the larger buffer", fill.periods());
    expect(empty_first <= 2u, "at most the first late frames empty the device", static_cast<double>(empty_first));
    expect(empty_last == 0u, "then no late frame empties it", static_cast<double>(empty_last));
    expect(fill.fill() >= frames_in(15 * kMs), "the fill covers the late frame", fill.fill());
    // The 10 ms stream as it was.
    FillPolicy ten;
    ten.open(480u, 1920u, kRate);
    expect(ten.start_periods() == 2u && ten.most_periods() == 4u && ten.step() == 1u && ten.fill() == 960u,
           "10 ms periods: two to start, four at most, one a step", ten.fill());
    FillPolicy cd;
    cd.open(448u, 1792u, 44100u);
    expect(cd.start_periods() == 2u && cd.most_periods() == 4u && cd.step() == 1u, "44.1 kHz 10.2 ms periods: the same",
           cd.most_periods());
}

// The gain ramp: from silence to full in 5 ms with no step, full untouched, down to nothing and silent after.
void test_gain_ramp() {
    galaxy::host::GainRamp ramp;
    ramp.set_rate(48000u);  // 240 frames
    std::vector<float> ones(600u * 2u, 1.0f);
    ramp.apply(ones.data(), 600u, 2u);
    expect(ones.front() == 1.0f && ones.back() == 1.0f, "ramp: full gain leaves the sound alone", ones.front());
    ramp.from_silence();
    std::fill(ones.begin(), ones.end(), 1.0f);
    ramp.apply(ones.data(), 600u, 2u);
    float largest_step = ones[0];
    for (std::size_t i = 1; i < 600u; ++i) {
        largest_step = std::max(largest_step, std::fabs(ones[i * 2u] - ones[(i - 1u) * 2u]));
    }
    expect(ones[0] < 0.01f && ones[0] == ones[1], "ramp: rises from silence, both channels alike", ones[0]);
    expect(largest_step <= 1.0f / 239.0f && ones[242u * 2u] == 1.0f && ones.back() == 1.0f,
           "ramp: full in 240 frames, no step larger than 1/240", largest_step);
    ramp.toward(false);
    std::fill(ones.begin(), ones.end(), 1.0f);
    expect(!ramp.silent(), "ramp: not silent while falling", ramp.gain());
    ramp.apply(ones.data(), 600u, 2u);
    expect(ones[0] > 0.99f && ones[242u * 2u] == 0.0f && ones.back() == 0.0f && ramp.silent(),
           "ramp: falls to nothing in 240 frames and stays", ones[120u * 2u]);
}

}  // namespace

int main() {
    test_frames_are_the_mixers_own();
    test_subframe_lengths();
    test_gain_chain();
    test_ramp();
    test_kernel();
    test_resampled_sine();
    test_rate_change_mid_voice();
    test_pcm_loop();
    test_effect_delay();
    test_panner();
    test_placed_surround();
    test_fir_delay();
    test_iir();
    test_iir_restart_counted();
    test_poisoned_send_does_not_stay();
    test_voice_rate_not_a_number();
    test_iir_switch_fades();
    test_square();
    test_categories();
    test_movie_record();
    test_movie_room();
    test_movie_end_heard();
    test_stream();
    test_stream_rates();
    test_stream_above_output();
    test_stream_kernels_made_at_open();
    test_shared_voice_kernels();
    test_stream_32k_as_before();
    test_movie_fade_steps();
    test_forced_stop();
    test_pcm_short_loop();
    test_fir_longest();
    test_pull_clock();
    test_fill_policy();
    test_fill_low_latency_buffer();
    test_fill_covers_slow_frames();
    test_gain_ramp();
    test_dsp_authored_null();
    test_dsp_native_reverb();
    test_dsp_native_forms();
    test_native_ramp();
    test_native_oscillator();
    test_native_place();
    test_native_place_glides();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("audio mixer tests passed");
    return 0;
}
