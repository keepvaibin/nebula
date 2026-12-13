#include "galaxy/movie_audio.h"

#include <algorithm>
#include <cstring>

namespace galaxy::audio {

void MovieAudio::clear_locked() {
    head_.store(tail_.load(std::memory_order_relaxed), std::memory_order_release);
    started_ = false;
    ends_first_ = 0u;
    ends_count_ = 0u;
    made_ = 0;
    unplayed_.store(0u, std::memory_order_relaxed);
    heard_ = 0;
}

void MovieAudio::open(bool mono, std::uint32_t rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    open_ = true;
    mono_ = mono;
    rate_ = std::clamp(rate, kLowestRate, kHighestRate);
    clear_locked();
    gain_ = target_ = 1.0f;
    ramp_ = 0;
    resuming_ = false;
    fade_ = 1.0f;
    fade_step_ = 0.0f;
}

void MovieAudio::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    open_ = false;
    rate_ = 0u;
    clear_locked();
}

void MovieAudio::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    clear_locked();
    gain_ = target_;
    ramp_ = 0;
}

void MovieAudio::set_gain(float gain, std::int32_t milliseconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    target_ = gain > 0.0f ? std::min(gain, 1.0f) : 0.0f;  // NaN is silence
    milliseconds = std::clamp(milliseconds, 0, 60000);
    // The ramp's samples at the movie's rate; with none open the gain is set at once (an open sets it to 1 anyway).
    ramp_ = static_cast<std::int32_t>(static_cast<std::int64_t>(rate_.load(std::memory_order_relaxed)) * milliseconds / 1000);
    if (ramp_ > 0) {
        step_ = (target_ - gain_) / static_cast<float>(ramp_);
    } else {
        ramp_ = 0;
        gain_ = target_;
    }
}

std::uint32_t MovieAudio::rate() const {
    return rate_.load(std::memory_order_relaxed);
}

void MovieAudio::resume() {
    std::lock_guard<std::mutex> lock(mutex_);
    resuming_ = true;
}

// The producer's: no lock. The slot at the tail is the producer's until the tail moves past it.
bool MovieAudio::push(const std::uint8_t* record, std::size_t size) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) >= kQueueFrames) {
        return false;
    }
    if (record == nullptr) {
        return true;
    }
    std::uint32_t samples = 0u;
    if (size < sizeof(samples)) {
        return false;
    }
    std::memcpy(&samples, record, sizeof(samples));
    if (samples > (size - sizeof(samples)) / (2u * sizeof(std::int16_t))) {
        return false;
    }
    Frame& frame = slot(tail);
    frame.samples.resize(static_cast<std::size_t>(samples) * 2u);
    std::memcpy(frame.samples.data(), record + sizeof(samples), frame.samples.size() * sizeof(std::int16_t));
    frame.read = 0u;
    frame.start = 0;
    tail_.store(tail + 1u, std::memory_order_release);
    return true;
}

void MovieAudio::set_unplayed(std::uint64_t frames, std::uint32_t output_rate) {
    const std::uint32_t rate = rate_.load(std::memory_order_relaxed);
    unplayed_.store(output_rate != 0u ? static_cast<std::size_t>(frames * rate / output_rate) : 0u, std::memory_order_relaxed);
}

double MovieAudio::position() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::int64_t reached = made_ - static_cast<std::int64_t>(unplayed_.load(std::memory_order_relaxed));
    while (ends_count_ != 0u && ends_[ends_first_].end <= reached) {
        ends_first_ = (ends_first_ + 1u) % kEnds;
        --ends_count_;
        ++heard_;
    }
    // The next frame: one finished and not yet heard, else the one playing (its end from where it started). The
    // playing one is the consumer's: read under the lock, which pull holds while it plays.
    Span next{0, 0};
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (ends_count_ != 0u) {
        next = ends_[ends_first_];
    } else if (tail_.load(std::memory_order_acquire) != head && slot(head).read != 0u) {
        next = {slot(head).start, slot(head).start + static_cast<std::int64_t>(slot(head).samples.size() / 2u)};
    }
    if (next.end <= next.start || reached <= next.start) {
        return heard_;
    }
    return heard_ + static_cast<double>(reached - next.start) / static_cast<double>(next.end - next.start);
}

std::size_t MovieAudio::room() const {
    const std::size_t waiting = queued();
    return waiting < kQueueFrames ? kQueueFrames - waiting : 0u;
}

void MovieAudio::pull(float* out, std::size_t count, std::uint32_t rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_ || rate != rate_.load(std::memory_order_relaxed)) {
        return;
    }
    const std::int64_t base = made_;
    made_ += static_cast<std::int64_t>(count);
    std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    if (resuming_) {
        resuming_ = false;
        fade_ = 0.0f;
        fade_step_ = 200.0f / static_cast<float>(rate_.load(std::memory_order_relaxed));  // 5 ms
        if (tail - head < 3u) {
            return;
        }
    } else if (!started_ && tail - head < 2u) {
        return;
    }
    started_ = true;
    std::int64_t at = base;
    while (count != 0u && head != tail) {
        Frame& frame = slot(head);
        if (frame.read == 0u) {
            frame.start = at;
        }
        const std::size_t available = (frame.samples.size() - frame.read) / 2u;
        const std::size_t n = std::min(available, count);
        for (std::size_t i = 0; i < n; ++i) {
            if (ramp_ != 0) {
                --ramp_;
                gain_ += step_;
            } else {
                gain_ = target_;
            }
            float level = gain_;
            if (fade_ < 1.0f) {
                level = gain_ * fade_ * fade_;
                fade_ += fade_step_;
                if (fade_ >= 1.0f) {
                    fade_ = 1.0f;
                    fade_step_ = 0.0f;
                }
            }
            const float gain = level / 32768.0f;
            float left = frame.samples[frame.read] * gain;
            float right = frame.samples[frame.read + 1u] * gain;
            if (mono_) {
                left = right = 0.707f * (left + right) / 2.0f;
            }
            out[0] += left;
            out[1] += right;
            out += 2;
            frame.read += 2u;
        }
        at += static_cast<std::int64_t>(n);
        count -= n;
        if (frame.read >= frame.samples.size()) {
            if (ends_count_ == kEnds) {
                // Never reached (position() is asked each step); the oldest is taken as heard rather than lost.
                ends_first_ = (ends_first_ + 1u) % kEnds;
                --ends_count_;
                ++heard_;
            }
            ends_[(ends_first_ + ends_count_) % kEnds] = Span{frame.start, at};
            ++ends_count_;
            ++head;
            head_.store(head, std::memory_order_release);  // the slot is the producer's again
        }
    }
}

}  // namespace galaxy::audio
