// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A texture's image on Vulkan (render/vk/host_copy_image.h): made for host copies where the device makes one, and without
// them where it refuses, as a GeForce 940MX on driver 580 does although it reports the format's host copies.
#include "host_copy_image.h"

#include <cstdio>
#include <memory>
#include <vector>

namespace {

struct Image {
    bool host;
};

// A device that makes images for host copies, others, both or none; what it was asked, and whether its last refusal was
// for want of memory.
struct Device {
    bool makes_host = true;
    bool makes_plain = true;
    bool full = false;
    std::vector<bool> asked;
    bool no_memory = false;
    std::shared_ptr<Image> make(bool host) {
        asked.push_back(host);
        no_memory = false;
        if (host ? makes_host : makes_plain) return std::make_shared<Image>(Image{host});
        no_memory = full;
        return {};
    }
};

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

}  // namespace

int main() {
    using galaxy::render::vk::image_for_copies;
    bool ok = true;
    const auto made = [](Device& device, bool host) { return image_for_copies(host, [&](bool h) { return device.make(h); }); };

    Device good;
    auto image = made(good, true);
    ok &= expect(image && image->host && good.asked == std::vector<bool>{true}, "a device that makes it: one image, for host copies");
    good.asked.clear();
    image = made(good, false);
    ok &= expect(image && !image->host && good.asked == std::vector<bool>{false}, "no host copies wanted: never asked for");

    Device maxwell;
    maxwell.makes_host = false;
    image = made(maxwell, true);
    ok &= expect(image && !image->host && maxwell.asked == std::vector<bool>({true, false}), "refused with host copies: the same image without them");
    ok &= expect(!maxwell.no_memory, "the first refusal is not reported once the second attempt made it");

    Device none;
    none.makes_host = none.makes_plain = false;
    none.full = true;
    ok &= expect(!made(none, true) && none.asked.size() == 2u && none.no_memory, "both refused: no image, and why");

    if (ok) std::puts("host_copy_image_tests: ok");
    return ok ? 0 : 1;
}
