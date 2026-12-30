// The real Wii Remote's motor as the host drives it (wiimote_hid.h, CT1): when it may run, and the reports it is sent.

#include "galaxy/wiimote_hid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <span>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << "\n";
        ++g_failures;
    }
}

using Bytes = std::vector<std::uint8_t>;

// CT1: the real Wii Remote's motor. It runs only while the motor bit is on, fresh (set within 100 ms), the remote is the
// input in use, the window has focus, no menu is open and the process is not stopping; a change is sent at once as a
// rumble report. Planted: switching away mid-pulse sends the remote its rumble-off (the motor buzzed on before).
void test_remote_motor() {
    namespace wm = galaxy::input::wiimote;
    wm::MotorGate gate;
    gate.asked = true;
    gate.asked_us = 1'000'000;
    gate.now_us = 1'050'000;
    gate.active = true;
    expect(wm::motor_wanted(gate), "CT1: motor bit on, fresh, in use, focused: runs");
    wm::MotorGate stalled = gate;
    stalled.now_us = 1'200'000;
    expect(!wm::motor_wanted(stalled), "CT1: no motor bit for over 100 ms (a stalled game): off");
    wm::MotorGate away = gate;
    away.active = false;
    expect(!wm::motor_wanted(away), "CT1: switched away from the remote: off");
    wm::MotorGate unfocused = gate;
    unfocused.focused = false;
    expect(!wm::motor_wanted(unfocused), "CT1: window without focus: off");
    wm::MotorGate paused = gate;
    paused.paused = true;
    expect(!wm::motor_wanted(paused), "CT1: pause or HOME menu: off");
    wm::MotorGate stopping = gate;
    stopping.stopping = true;
    expect(!wm::motor_wanted(stopping), "CT1: exit or crash: off");
    wm::MotorGate future = gate;
    future.asked_us = 2'000'000;
    expect(!wm::motor_wanted(future), "CT1: a motor bit from the future is not trusted");

    std::vector<Bytes> sent;
    const auto send = [&sent](std::span<const std::uint8_t> report) {
        sent.emplace_back(report.begin(), report.end());
        return true;
    };
    wm::RemoteMotor motor;
    expect(motor.apply(wm::motor_wanted(gate), send) && motor.on() && sent.size() == 1u && sent[0].size() >= 2u &&
               sent[0][0] == 0x10u && (sent[0][1] & 1u) == 1u,
           "CT1: the motor's start is sent at once (report 0x10, rumble bit on)");
    expect(!motor.apply(wm::motor_wanted(gate), send) && sent.size() == 1u, "CT1: no report while nothing changes");
    // The planted case: the player switches to a pad mid-pulse.
    expect(motor.apply(wm::motor_wanted(away), send) && !motor.on() && sent.size() == 2u && sent[1][0] == 0x10u &&
               (sent[1][1] & 1u) == 0u,
           "CT1: switching away mid-pulse emits the rumble-off");
    (void)motor.apply(true, send);
    expect(motor.release(send) && !motor.on() && sent.back()[0] == 0x10u && (sent.back()[1] & 1u) == 0u,
           "CT1: the worker letting the remote go sends its rumble-off");
    bool refuse = true;
    const auto failing = [&refuse](std::span<const std::uint8_t>) { return !refuse; };
    (void)motor.apply(true, send);
    expect(!motor.apply(false, failing) && motor.on(), "CT1: a rumble-off that did not go is still owed");
    refuse = false;
    expect(motor.apply(false, failing) && !motor.on(), "CT1: and is sent at the next call");
}

// RC12: the remote's own speaker. A reference decoder written here from WiiBrew's description (not the header's), so a
// mistake shared by the encoder and its own decoder still shows.
std::vector<std::int16_t> reference_decode(std::span<const std::uint8_t> bytes) {
    static constexpr int kDiff[8] = {1, 3, 5, 7, 9, 11, 13, 15};  // (2 * level + 1)
    static constexpr int kScale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
    std::vector<std::int16_t> out;
    long predictor = 0, step = 127;
    for (const std::uint8_t byte : bytes) {
        for (const int nibble : {byte >> 4, byte & 15}) {
            const long change = step * kDiff[nibble & 7] / 8;
            predictor += (nibble & 8) != 0 ? -change : change;
            predictor = predictor < -32768 ? -32768 : predictor > 32767 ? 32767 : predictor;
            step = step * kScale[nibble & 7] >> 8;
            step = step < 127 ? 127 : step > 24576 ? 24576 : step;
            out.push_back(static_cast<std::int16_t>(predictor));
        }
    }
    return out;
}

std::vector<std::int16_t> tone(std::size_t count, double hz, double amplitude) {
    std::vector<std::int16_t> out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = static_cast<std::int16_t>(std::lround(amplitude * std::sin(2.0 * 3.14159265358979 * hz * static_cast<double>(i) / 6000.0)));
    }
    return out;
}

void test_speaker_adpcm() {
    namespace wm = galaxy::input::wiimote;
    for (const double hz : {220.0, 440.0, 1000.0}) {
        const std::vector<std::int16_t> wave = tone(6000, hz, 9000.0);
        std::vector<std::uint8_t> bytes(wave.size() / 2u);
        wm::YamahaAdpcm encoder;
        encoder.encode(wave, bytes);
        const std::vector<std::int16_t> heard = reference_decode(bytes);
        double signal = 0.0, noise = 0.0;
        // The first 20 ms let the step grow from its start.
        for (std::size_t i = 120; i < wave.size(); ++i) {
            signal += static_cast<double>(wave[i]) * wave[i];
            noise += (static_cast<double>(wave[i]) - heard[i]) * (static_cast<double>(wave[i]) - heard[i]);
        }
        const double snr = 10.0 * std::log10(signal / std::max(noise, 1.0));
        std::cout << "RC12 ADPCM " << hz << " Hz: " << snr << " dB\n";
        expect(heard.size() == wave.size() && snr > 18.0, "RC12: a tone through 4-bit Yamaha ADPCM decodes within 18 dB SNR");
    }
    // The header's decoder (the remote's side) hears what the reference decoder hears, nibble for nibble.
    const std::vector<std::int16_t> wave = tone(400, 300.0, 12000.0);
    std::vector<std::uint8_t> bytes(wave.size() / 2u);
    wm::YamahaAdpcm encoder;
    encoder.encode(wave, bytes);
    const std::vector<std::int16_t> reference = reference_decode(bytes);
    wm::YamahaAdpcm decoder;
    bool same = true;
    for (std::size_t i = 0; i < wave.size(); ++i) {
        const auto nibble = static_cast<std::uint8_t>(i % 2u == 0u ? bytes[i / 2u] >> 4u : bytes[i / 2u] & 15u);
        same = same && decoder.decode(nibble) == reference[i];
    }
    expect(same, "RC12: the decoder the encoder tracks is the speaker's (the reference's) sample for sample");
    std::array<std::uint8_t, 2> odd{};
    const std::array<std::int16_t, 3> three{1000, -1000, 500};
    wm::YamahaAdpcm last;
    last.encode(three, odd);
    expect((odd[1] & 0x0fu) == 0u, "RC12: an odd count's last byte has its low nibble empty");
}

void test_speaker_reports() {
    namespace wm = galaxy::input::wiimote;
    std::array<std::uint8_t, wm::kOutputBytes> out{};
    std::array<std::uint8_t, 20> sound{};
    for (std::size_t i = 0; i < sound.size(); ++i) sound[i] = static_cast<std::uint8_t>(i + 1);
    expect(wm::build_speaker_data(sound, false, out) == 22u && out[0] == 0x18u && out[1] == 0xa0u && out[2] == 1u && out[21] == 20u,
           "RC12: a 0x18 report carries its 20 bytes, their count in the top five bits");
    expect(wm::build_speaker_data(sound, true, out) == 22u && out[1] == 0xa1u, "RC12: every speaker report keeps the motor bit");
    expect(wm::build_speaker_enable(true, false, out) == 2u && out[0] == 0x14u && out[1] == 0x04u, "RC12: 0x14 turns it on");
    expect(wm::build_speaker_mute(true, false, out) == 2u && out[0] == 0x19u && out[1] == 0x04u, "RC12: 0x19 mutes it");
    expect(wm::build_speaker_mute(false, true, out) == 2u && out[0] == 0x19u && out[1] == 0x01u, "RC12: 0x19 unmutes it, motor kept");
    constexpr auto config = wm::speaker_config(6000, 0x40);
    static_assert(config[0] == 0x00 && config[2] == 0xe8 && config[3] == 0x03 && config[4] == 0x40, "6 MHz / 6000 = 1000, volume 0x40");
    expect(config.size() == 7u, "RC12: seven configuration bytes");

    // The setup in WiiBrew's order, through a bus that records.
    struct Recorder final : wm::RegisterBus {
        std::vector<std::pair<std::uint32_t, Bytes>> writes;
        bool write(std::uint32_t address, std::span<const std::uint8_t> data) override {
            writes.emplace_back(address, Bytes(data.begin(), data.end()));
            return true;
        }
        bool read(std::uint32_t, std::span<std::uint8_t>) override { return true; }
        void settle(std::uint32_t) override {}
    } bus;
    std::vector<Bytes> sent;
    const auto send = [&sent](std::span<const std::uint8_t> report) {
        sent.emplace_back(report.begin(), report.end());
        return true;
    };
    expect(wm::setup_speaker(bus, false, send), "RC12: the setup goes through");
    expect(sent.size() == 2u && sent[0][0] == 0x14u && sent[0][1] == 0x04u && sent[1][0] == 0x19u && sent[1][1] == 0x04u,
           "RC12: on, then muted");
    expect(bus.writes.size() == 4u && bus.writes[0].first == 0xa20009u && bus.writes[0].second == Bytes{0x01} &&
               bus.writes[1].first == 0xa20001u && bus.writes[1].second == Bytes{0x08} && bus.writes[2].first == 0xa20001u &&
               bus.writes[2].second == Bytes(config.begin(), config.end()) && bus.writes[3].first == 0xa20008u &&
               bus.writes[3].second == Bytes{0x01},
           "RC12: reset, prepare, the configuration, start, in that order");
}

// The stream's reports: what was sent, by kind, at what time.
struct SpeakerLog {
    std::vector<std::uint64_t> data_us;
    std::vector<std::pair<std::uint64_t, bool>> mutes;  // when, muted
    std::uint64_t now = 0;
    bool refuse = false;
    auto sender() {
        return [this](std::span<const std::uint8_t> report) {
            if (refuse) return false;
            if (report[0] == 0x18u) data_us.push_back(now);
            if (report[0] == 0x19u) mutes.emplace_back(now, (report[1] & 0x04u) != 0u);
            return true;
        };
    }
};

void test_speaker_stream() {
    namespace wm = galaxy::input::wiimote;
    wm::SpeakerGate open;
    open.active = true;
    {
        // One second of sound, the worker waking every millisecond: 150 reports, each on its 6.67 ms, never early.
        wm::SpeakerStream stream;
        SpeakerLog log;
        const std::vector<std::int16_t> wave = tone(6000, 440.0, 8000.0);
        stream.push(wave);
        const std::uint64_t start = 1'000'000;
        for (log.now = start; log.now < start + 1'000'000; log.now += 1000) {
            expect(stream.tick(log.now, open, false, log.sender()), "RC12: ticks go through");
        }
        expect(log.data_us.size() == 150u, "RC12: 6000 samples a second go out as 150 reports of 40");
        bool on_time = true;
        for (std::size_t n = 0; n < log.data_us.size(); ++n) {
            const std::uint64_t due = start + (n * 40u * 1'000'000u + 5999u) / 6000u;
            on_time = on_time && log.data_us[n] >= due && log.data_us[n] < due + 1000u;
        }
        expect(on_time, "RC12: each report goes within a millisecond of its 6.67 ms slot, never before it");
        expect(!log.mutes.empty() && !log.mutes.front().second && log.mutes.front().first == start,
               "RC12: the speaker is unmuted as the sound starts");
    }
    {
        // A worker that wakes only every 15 ms (the system's default timer) still keeps the rate: what is due goes.
        wm::SpeakerStream stream;
        SpeakerLog log;
        stream.push(tone(6000, 440.0, 8000.0));
        for (log.now = 0; log.now <= 1'000'000; log.now += 15'000) (void)stream.tick(log.now, open, false, log.sender());
        // The last wake is at 990 ms: 990 ms * 6000 / 40 = 148.5, so reports 0 to 148 are due.
        expect(log.data_us.size() == 149u, "RC12: a late wake sends every report due");
    }
    {
        // The jitter buffer: nothing plays until 40 ms (240 samples) waits.
        wm::SpeakerStream stream;
        SpeakerLog log;
        const std::vector<std::int16_t> wave = tone(240, 440.0, 8000.0);
        stream.push(std::span(wave).first(200));
        (void)stream.tick(0, open, false, log.sender());
        expect(log.data_us.empty() && log.mutes.empty() && !stream.playing(), "RC12: under 40 ms waiting, nothing is sent");
        stream.push(std::span(wave).subspan(200));
        (void)stream.tick(1000, open, false, log.sender());
        expect(log.data_us.size() == 1u && stream.playing(), "RC12: at 40 ms the sound starts");
        for (log.now = 2000; log.now < 60'000; log.now += 1000) (void)stream.tick(log.now, open, false, log.sender());
        expect(log.data_us.size() == 6u && !stream.playing() && stream.underruns() == 1u && !log.mutes.empty() && log.mutes.back().second,
               "RC12: run dry, the speaker is muted and waits for 40 ms again");
    }
    {
        // Pause, the window losing focus, a disconnect: silence at once, nothing kept to play later.
        for (int closing = 0; closing < 3; ++closing) {
            wm::SpeakerStream stream;
            SpeakerLog log;
            stream.push(tone(3000, 440.0, 8000.0));
            for (log.now = 0; log.now < 100'000; log.now += 1000) (void)stream.tick(log.now, open, false, log.sender());
            const std::size_t before = log.data_us.size();
            wm::SpeakerGate gate = open;
            const char* what = "";
            if (closing == 0) {
                gate.paused = true;
                what = "RC12: a pause mutes the remote and drops what waits";
            } else if (closing == 1) {
                gate.focused = false;
                what = "RC12: the window losing focus mutes the remote and drops what waits";
            } else {
                stream.reset();
                what = "RC12: after a disconnect nothing is sent, nothing waits";
            }
            for (; log.now < 400'000; log.now += 1000) (void)stream.tick(log.now, gate, false, log.sender());
            const bool silent = log.data_us.size() == before && stream.waiting() == 0u && !stream.playing();
            const bool muted = closing == 2 ? true : !log.mutes.empty() && log.mutes.back().second;
            expect(silent && muted, what);
            if (closing == 2) {
                // The next connection's sound starts clean: 40 ms waited for again.
                stream.push(tone(100, 440.0, 8000.0));
                (void)stream.tick(log.now, open, false, log.sender());
                expect(log.data_us.size() == before, "RC12: a new connection waits for 40 ms of new sound");
            }
        }
    }
    {
        // Held up 300 ms: the oldest sound is dropped, so the remote never trails the game by more than 200 ms.
        wm::SpeakerStream stream;
        SpeakerLog log;
        stream.push(tone(6000, 440.0, 8000.0));
        (void)stream.tick(0, open, false, log.sender());
        log.now = 300'000;
        (void)stream.tick(log.now, open, false, log.sender());
        expect(stream.skipped() > 0u && log.data_us.size() <= 1u + 1200u / 40u + 1u, "RC12: a worker held up skips, not lags");
    }
    {
        // A report the link refused (the remote gone): the stream stops as at a disconnect.
        wm::SpeakerStream stream;
        SpeakerLog log;
        stream.push(tone(600, 440.0, 8000.0));
        log.refuse = true;
        expect(!stream.tick(0, open, false, log.sender()) && stream.waiting() == 0u && !stream.playing(),
               "RC12: a refused report stops the stream");
    }
    {
        wm::SpeakerSamples queue;
        bool was_empty = false;
        const std::vector<std::int16_t> wave = tone(wm::SpeakerSamples::kSize + 100u, 440.0, 8000.0);
        expect(queue.push(std::span(wave).first(10), &was_empty) == 10u && was_empty, "RC12: the queue takes samples");
        std::array<std::int16_t, 10> got{};
        expect(queue.pop(got) == 10u && got[3] == wave[3] && queue.empty(), "RC12: in order, oldest first");
        expect(queue.push(wave) == wm::SpeakerSamples::kSize, "RC12: a full queue drops the newest");
        queue.drop();
        expect(queue.empty(), "RC12: a disconnect drops what waits");
    }
}

// GitHub 148: the remote's decoder starts over only when the speaker is set up, so after a run dry or a pause the encoder
// goes on from where it was: everything the remote is sent, decoded in one pass as the remote does, stays the tone.
void test_speaker_decoder_stays_in_step() {
    namespace wm = galaxy::input::wiimote;
    wm::SpeakerGate open;
    open.active = true;
    wm::SpeakerStream stream;
    wm::YamahaAdpcm remote;  // the remote's side: never told of a mute
    std::vector<std::int16_t> heard;
    const auto send = [&](std::span<const std::uint8_t> report) {
        if (report[0] != 0x18u) return true;
        for (std::size_t i = 2; i < 22; ++i) {
            heard.push_back(remote.decode(static_cast<std::uint8_t>(report[i] >> 4u)));
            heard.push_back(remote.decode(static_cast<std::uint8_t>(report[i] & 15u)));
        }
        return true;
    };
    // Two sounds with a silence between; the first stops at a peak of a loud tone.
    const std::vector<std::int16_t> first = tone(1520, 100.0, 20000.0), second = tone(2400, 300.0, 6000.0);
    std::uint64_t now = 0;
    stream.push(first);
    for (; now < 500'000; now += 1000) (void)stream.tick(now, open, false, send);
    const std::size_t at = heard.size();
    stream.push(second);
    for (; now < 1'200'000; now += 1000) (void)stream.tick(now, open, false, send);
    expect(at == first.size() && heard.size() == first.size() + second.size(), "148: both sounds go out whole");
    double signal = 0.0, noise = 0.0;
    for (std::size_t i = 120; i < second.size() && at + i < heard.size(); ++i) {
        signal += static_cast<double>(second[i]) * second[i];
        noise += (static_cast<double>(second[i]) - heard[at + i]) * (static_cast<double>(second[i]) - heard[at + i]);
    }
    const double snr = 10.0 * std::log10(signal / std::max(noise, 1.0));
    std::cout << "148 the second sound at the remote: " << snr << " dB\n";
    expect(snr > 18.0, "148: the sound after a silence decodes at the remote within 18 dB SNR");
}

}  // namespace

int main() {
    test_remote_motor();
    test_speaker_adpcm();
    test_speaker_reports();
    test_speaker_stream();
    test_speaker_decoder_stays_in_step();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "wiimote hid tests passed\n";
    return 0;
}
