// The movie player's sound (nebula_game_api.h movie_audio*): each movie frame's audio record (its stereo sample count, then
// its PCM16 samples, cook/thp.rs) queued, up to 20 frames ahead; the mixer takes it at the movie's own rate (named at open,
// from NMOV's header) each audio frame with the player's gain (linear, ramped in a straight line per sample), its fade-in
// after a pause and, in mono output, the mean of the two sides at -3 dB. Playback starts once two frames wait. The player
// shows the frame at this queue's front (MoviePlayerSimple::exePlaying).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <vector>

namespace galaxy::audio {

class MovieAudio {
public:
    static constexpr std::size_t kQueueFrames = 20u;
    // The rates a movie's sound may have (nebula_game_api.h); another is taken as the nearest.
    static constexpr std::uint32_t kLowestRate = 8000u;
    static constexpr std::uint32_t kHighestRate = 192000u;

    // A movie's sound at `rate` Hz, its gain 1.
    void open(bool mono, std::uint32_t rate);
    void close();
    // The queued frames dropped, the gain at its target.
    void reset();
    // The gain (linear, 0 to 1), reached in a straight line over `milliseconds` (at most 60000) of the movie's samples.
    void set_gain(float gain, std::int32_t milliseconds);
    // After a pause: the next pull gives nothing unless three frames wait; the sound fades in over 5 ms from it (the gain
    // times the square of a straight line from 0 to 1).
    void resume();
    // The open movie's rate in Hz; 0 when none is open.
    [[nodiscard]] std::uint32_t rate() const;
    // One frame's record; false when the queue is full or the record is malformed (nothing
    // taken). Null asks only whether there is room.
    bool push(const std::uint8_t* record, std::size_t size);
    // `count` stereo samples at `rate` (the movie's, as rate() gave it), interleaved (left, right), added to `out`; none
    // when another movie has opened at another rate since.
    void pull(float* out, std::size_t count, std::uint32_t rate);
    // The frames that could still be queued.
    [[nodiscard]] std::size_t room() const;
    // How much of what the mixer made (the movie's and every other sound's) has not been played yet, as the output takes
    // it: `frames` at the output's `output_rate`.
    void set_unplayed(std::uint64_t frames, std::uint32_t output_rate);
    // Where playing has reached: the frames played in full and the fraction of the next.
    [[nodiscard]] double position();

private:
    struct Frame {
        std::vector<std::int16_t> samples;  // interleaved (left, right)
        std::size_t read{};
        std::int64_t start{};  // where its first sample went, in made_ (set when it starts playing)
    };

    mutable std::mutex mutex_;
    std::deque<Frame> queue_;
    bool open_{};
    bool started_{};
    // One clock for the picture, in the movie's samples: made_ counts every sample the mixer asked pull for since open
    // (movie or not), and each frame pull finished is stamped there with where its first sample went and the place after
    // its last.
    // made_ - unplayed_ is what the output has played, so a frame is heard once its last sample has left the output,
    // with or without other sound after the movie.
    struct Span {
        std::int64_t start;
        std::int64_t end;
    };
    std::deque<Span> ends_;
    std::int64_t made_{};
    std::size_t unplayed_{};
    std::int32_t heard_{};
    bool mono_{};
    std::uint32_t rate_{};
    float gain_{1.0f};
    float target_{1.0f};
    float step_{};
    std::int32_t ramp_{};
    bool resuming_{};
    float fade_{1.0f};
    float fade_step_{};
};

}  // namespace galaxy::audio
