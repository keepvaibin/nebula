// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Direct3D 12's present choices (PW1, PW2): what the swap chain keeps of the pictures (present_slots.h dxgi_swap_queue,
// RendererD3D12::swap_queue) follows whether the chain was made with ALLOW_TEARING, and the presents' proof runs only
// where its probe rate keeps the game's steps (variable_refresh.h probe_keeps_steps), as on Vulkan.
#include "galaxy/render/present_slots.h"
#include "galaxy/render/variable_refresh.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace galaxy::render;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

std::string read(const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

// The text between `from` and the next `to`, empty where `from` is not there.
std::string span_after(const std::string& source, const std::string& from, const std::string& to) {
    const std::size_t at = source.find(from);
    if (at == std::string::npos) return {};
    const std::size_t end = source.find(to, at);
    return source.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

void the_swap_queue_follows_tearing() {
    check(dxgi_swap_queue(true, true) == SwapQueue::EveryPicture && dxgi_swap_queue(true, false) == SwapQueue::EveryPicture,
          "VSync on keeps every picture, tearing allowed or not");
    check(dxgi_swap_queue(false, true) == SwapQueue::Tearing, "VSync off on a chain made with ALLOW_TEARING tears");
    check(dxgi_swap_queue(false, false) == SwapQueue::NewestPicture,
          "VSync off without ALLOW_TEARING keeps the newest picture, whole from a refresh on (not tearing)");
    check(pictures_on_refreshes(dxgi_swap_queue(false, false)), "a chain that cannot tear still shows pictures on refreshes");
    check(!presents_timed(dxgi_swap_queue(false, false)), "a newest-picture queue asks no presentation times");
}

void the_renderer_asks_them() {
    const std::string header = read(GALAXY_RENDERER_D3D12_H);
    const std::string source = read(GALAXY_RENDERER_D3D12_CPP);
    check(!header.empty() && !source.empty(), "renderer_d3d12.h and .cpp read");
    const std::string queue = span_after(header, "SwapQueue swap_queue() const noexcept {", "}");
    check(queue.find("dxgi_swap_queue(") != std::string::npos && queue.find("tearing_allowed_") != std::string::npos,
          "PW2: RendererD3D12::swap_queue asks dxgi_swap_queue with tearing_allowed_");
    const std::string probe = span_after(source, "refresh_probe_hz_ = refresh_answer_.probe(", ";");
    check(probe.find("probe_keeps_steps(display_refresh_hz_") != std::string::npos,
          "PW1: the presents' proof on Direct3D 12 runs only where probe_keeps_steps holds");
    check(!probe_keeps_steps(60.0, 60.0) && probe_keeps_steps(120.0, 60.0), "probe_keeps_steps: not at 60 Hz, at 120 Hz");
}

}  // namespace

int main() {
    the_swap_queue_follows_tearing();
    the_renderer_asks_them();
    if (failures != 0) {
        std::printf("present choices: %d failed\n", failures);
        return 1;
    }
    std::printf("present choices: all passed\n");
    return 0;
}
