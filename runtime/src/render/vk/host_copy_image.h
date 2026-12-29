// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A texture's image made for host copies (VK_EXT_host_image_copy), and written by the host, or neither when the driver
// refuses it. That a format can be made so is asked of the device beforehand, but a GeForce 940MX on driver 580 answers yes
// and then fails the calls: the game ended at its first texture (GitHub report 130). The same image without host copies is
// written by staged copies, as on every device that lacks the extension. The first refusal of any call (the image, its
// memory, its view, the layout change, the copy) ends host copies for the rest of the device's life: told once.

#include <atomic>

namespace galaxy::render::vk {

class HostCopies {
public:
    // A new device: asked again.
    void reset() noexcept { refused_.store(false, std::memory_order_relaxed); }
    [[nodiscard]] bool refused() const noexcept { return refused_.load(std::memory_order_relaxed); }
    // True for the one caller that tells it. Any thread.
    bool refuse() noexcept { return !refused_.exchange(true, std::memory_order_relaxed); }

private:
    std::atomic<bool> refused_{false};
};

// `make(host)` makes one image and gives null when it is refused; what it reports about its failure is the last attempt's.
// `tell()` is called once, when host copies are given up because the same image was made without them. With both refused
// (no memory, say) nothing is concluded about host copies.
template <typename Make, typename Tell>
auto image_for_copies(HostCopies& copies, bool host, Make&& make, Tell&& tell) -> decltype(make(false)) {
    if (!host || copies.refused()) return make(false);
    if (auto image = make(true)) return image;
    auto image = make(false);
    if (image && copies.refuse()) tell();
    return image;
}

// Writes a new image from host memory: `transition()` then `copy()`, each a call's VkResult (negative: refused). False
// when host copies are given up, now or earlier: the caller writes the image by staged copies. `tell(what, result)` is
// called once. A lost device is the calls' own to report.
template <typename Transition, typename Copy, typename Tell>
bool write_from_host(HostCopies& copies, Transition&& transition, Copy&& copy, Tell&& tell) {
    if (copies.refused()) return false;
    const auto refused = [&](const char* what, auto result) {
        if (static_cast<int>(result) >= 0) return false;
        if (copies.refuse()) tell(what, result);
        return true;
    };
    return !refused("the layout change", transition()) && !refused("the copy", copy());
}

}  // namespace galaxy::render::vk
