// The game's sound on the host: the native mixer (audio_mixer.h) over the game's voices, its frames pulled by the platform's
// output device (audio_device.h) with the master volume and the remote speaker, and the WAV dump the tests record.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <nebula_game_api.h>

namespace galaxy::host {

class NativeGameAudio {
public:
    NativeGameAudio();
    ~NativeGameAudio();
    NativeGameAudio(const NativeGameAudio&) = delete;
    NativeGameAudio& operator=(const NativeGameAudio&) = delete;

    // The game's audio calls (nebula_game_api.h audio_*), on its audio thread. setup opens the output device, or with `device`
    // false nothing pulls and the game's frames go only to the dump (deterministic mode). start: the device pulls, and when it
    // needs more `tick` has the game make its next frame (mix, frame) on the device's thread.
    void setup(NebulaVoice* voices, std::uint32_t count, const NebulaEffectLine* effects,
               bool device);
    // The game's voices grew (nebula_game_api.h voices_grow), on its audio thread: the mixer reads the new array.
    void grow(NebulaVoice* voices, std::uint32_t count);
    void start(std::function<void()> tick);
    void stop();
    void mix(float gain, std::uint32_t used);
    void frame();
    // The movie player's sound (nebula_game_api.h movie_audio*).
    void movie_audio_open(std::uint32_t rate, bool mono);
    int movie_audio(const void* record, std::uint32_t size);
    void movie_audio_gain(float gain, std::uint32_t milliseconds);
    void movie_audio_control(std::uint32_t what);
    double movie_audio_position();
    // The device stopped while the app is out of sight.
    void set_paused(bool paused);
    // The mixer's counters, and the output's fill and under-runs, for the log.
    [[nodiscard]] std::string stats_line() const;
    // The output as opened, once after each open or change of its fill or under-runs (else empty): said by the host's
    // report, never on the device's thread. One caller.
    [[nodiscard]] std::string take_output_note();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace galaxy::host
