// The movie player's sound (nebula_game_api.h movie_audio*): each movie frame's audio record (its stereo sample count, then
// its PCM16 samples, cook/thp.rs) queued, up to 20 frames ahead; the mixer takes it at the movie's own rate (named at open,
// from NMOV's header) each audio frame with the player's gain (linear, ramped in a straight line per sample), its fade-in
// after a pause and, in mono output, the mean of the two sides at -3 dB. Playback starts once two frames wait. The player
// shows the frame at this queue's front (MoviePlayerSimple::exePlaying).
// AU2: the queue is a ring of kQueueFrames slots, one producer (the movie player's thread: push, open, close, reset,
// set_gain, resume, room, position, rate) and one consumer (the mixer's pull, on the device's thread). A record is copied
// into its slot (allocating there, if the slot's room is smaller) with no lock held; a slot played keeps its room for the
// next. The lock guards only the picture's clock and the gain, never held across an allocation or a copy of a record.
// set_unplayed (the device's thread) takes no lock.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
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

    // The slot at a count of frames pushed or played (kQueueFrames of them, reused).
    [[nodiscard]] Frame& slot(std::size_t count) { return slots_[count % kQueueFrames]; }
    [[nodiscard]] std::size_t queued() const {
        return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
    }
    // Under mutex_: the frames queued dropped (the producer's head moved to its tail), the clock started again.
    void clear_locked();

    mutable std::mutex mutex_;
    std::array<Frame, kQueueFrames> slots_{};
    // Frames played (the consumer moves it, under mutex_) and pushed (the producer moves it); slots in [head, tail) wait.
    std::atomic<std::size_t> head_{0u};
    std::atomic<std::size_t> tail_{0u};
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
    // The frames finished and not yet heard, oldest first: a ring (no allocation on the device's thread). At most every
    // queued frame finished at once plus those already waiting: twice the queue.
    static constexpr std::size_t kEnds = kQueueFrames * 2u;
    std::array<Span, kEnds> ends_{};
    std::size_t ends_first_{};
    std::size_t ends_count_{};
    std::int64_t made_{};
    std::atomic<std::size_t> unplayed_{0u};
    std::int32_t heard_{};
    bool mono_{};
    std::atomic<std::uint32_t> rate_{0u};  // set at open and close; read by set_unplayed on the device's thread
    float gain_{1.0f};
    float target_{1.0f};
    float step_{};
    std::int32_t ramp_{};
    bool resuming_{};
    float fade_{1.0f};
    float fade_step_{};
};

}  // namespace galaxy::audio
