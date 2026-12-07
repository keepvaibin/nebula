#include "galaxy/render/gpu_drains.h"

#include <atomic>
#include <cstdio>

namespace galaxy::render::gpu_drains {
namespace {
std::atomic<std::uint64_t> g_play_frame{0};   // the frame in play; 0: not playing
std::atomic<std::uint64_t> g_play_frames{0};  // the last frame noted, for end_play's line
std::atomic<std::uint64_t> g_drains{0};
std::atomic<std::uint64_t> g_between{0};  // waits inside a BetweenFrames scope while playing
thread_local unsigned t_between_depth = 0u;
constexpr std::uint64_t kDrainsNamed = 8u;
}  // namespace

BetweenFrames::BetweenFrames() noexcept {
    ++t_between_depth;
}

BetweenFrames::~BetweenFrames() {
    --t_between_depth;
}

void note_play_frame(std::uint64_t frame) noexcept {
    g_play_frame.store(frame, std::memory_order_relaxed);
    if (frame != 0u) {
        g_play_frames.store(frame, std::memory_order_relaxed);
    }
}

void note(const char* renderer, const char* call) noexcept {
    const std::uint64_t frame = g_play_frame.load(std::memory_order_relaxed);
    if (frame == 0u) {
        return;
    }
    if (t_between_depth != 0u) {
        g_between.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    if (g_drains.fetch_add(1u, std::memory_order_relaxed) < kDrainsNamed) {
        std::fprintf(stderr, "[%s] a GPU drain in play: %s at frame %llu\n", renderer, call,
                     static_cast<unsigned long long>(frame));
    }
}

void end_play(const char* renderer) noexcept {
    if (g_play_frame.exchange(0u, std::memory_order_relaxed) == 0u) {
        return;
    }
    std::fprintf(stderr,
                 "[%s] GPU drains in play: %llu in frames 1 to %llu; waits between frames for a size or format change: "
                 "%llu\n",
                 renderer,static_cast<unsigned long long>(g_drains.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_play_frames.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_between.load(std::memory_order_relaxed)));
}

std::uint64_t count() noexcept {
    return g_drains.load(std::memory_order_relaxed);
}

std::uint64_t between_frames_count() noexcept {
    return g_between.load(std::memory_order_relaxed);
}

}  // namespace galaxy::render::gpu_drains
