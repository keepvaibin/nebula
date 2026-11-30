#include "galaxy/movie_audio.h"

#include <algorithm>
#include <cstring>

namespace galaxy::audio {

void MovieAudio::open(bool mono, std::uint32_t rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    open_ = true;
    mono_ = mono;
    rate_ = std::clamp(rate, kLowestRate, kHighestRate);
    queue_.clear();
    started_ = false;
    ends_.clear();
    made_ = 0;
    unplayed_ = 0u;
    heard_ = 0;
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
    queue_.clear();
    started_ = false;
    ends_.clear();
    made_ = 0;
    unplayed_ = 0u;
    heard_ = 0;
}

void MovieAudio::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    started_ = false;
    ends_.clear();
    made_ = 0;
    unplayed_ = 0u;
    heard_ = 0;
    gain_ = target_;
    ramp_ = 0;
}

void MovieAudio::set_gain(float gain, std::int32_t milliseconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    target_ = gain > 0.0f ? std::min(gain, 1.0f) : 0.0f;  // NaN is silence
    milliseconds = std::clamp(milliseconds, 0, 60000);
    // The ramp's samples at the movie's rate; with none open the gain is set at once (an open sets it to 1 anyway).
    ramp_ = static_cast<std::int32_t>(static_cast<std::int64_t>(rate_) * milliseconds / 1000);
    if (ramp_ > 0) {
        step_ = (target_ - gain_) / static_cast<float>(ramp_);
    } else {
        ramp_ = 0;
        gain_ = target_;
    }
}

std::uint32_t MovieAudio::rate() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return rate_;
}

void MovieAudio::resume() {
    std::lock_guard<std::mutex> lock(mutex_);
    resuming_ = true;
}

bool MovieAudio::push(const std::uint8_t* record, std::size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.size() >= kQueueFrames) {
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
    Frame frame;
    frame.samples.resize(static_cast<std::size_t>(samples) * 2u);
    std::memcpy(frame.samples.data(), record + sizeof(samples), frame.samples.size() * sizeof(std::int16_t));
    queue_.push_back(std::move(frame));
    return true;
}

void MovieAudio::set_unplayed(std::uint64_t frames, std::uint32_t output_rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    unplayed_ = output_rate != 0u ? static_cast<std::size_t>(frames * rate_ / output_rate) : 0u;
}

double MovieAudio::position() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::int64_t reached = made_ - static_cast<std::int64_t>(unplayed_);
    while (!ends_.empty() && ends_.front().end <= reached) {
        ends_.pop_front();
        ++heard_;
    }
    // The next frame: one finished and not yet heard, else the one playing (its end from where it started).
    Span next{0, 0};
    if (!ends_.empty()) {
        next = ends_.front();
    } else if (!queue_.empty() && queue_.front().read != 0u) {
        next = {queue_.front().start,
                queue_.front().start + static_cast<std::int64_t>(queue_.front().samples.size() / 2u)};
    }
    if (next.end <= next.start || reached <= next.start) {
        return heard_;
    }
    return heard_ + static_cast<double>(reached - next.start) / static_cast<double>(next.end - next.start);
}

std::size_t MovieAudio::room() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size() < kQueueFrames ? kQueueFrames - queue_.size() : 0u;
}

void MovieAudio::pull(float* out, std::size_t count, std::uint32_t rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_ || rate != rate_) {
        return;
    }
    const std::int64_t base = made_;
    made_ += static_cast<std::int64_t>(count);
    if (resuming_) {
        resuming_ = false;
        fade_ = 0.0f;
        fade_step_ = 200.0f / static_cast<float>(rate_);  // 5 ms
        if (queue_.size() < 3u) {
            return;
        }
    } else if (!started_ && queue_.size() < 2u) {
        return;
    }
    started_ = true;
    std::int64_t at = base;
    while (count != 0u && !queue_.empty()) {
        Frame& frame = queue_.front();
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
            ends_.push_back(Span{frame.start, at});
            queue_.pop_front();
        }
    }
}

}  // namespace galaxy::audio
