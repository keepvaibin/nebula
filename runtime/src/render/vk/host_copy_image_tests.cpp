// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A texture's image on Vulkan (render/vk/host_copy_image.h): made for host copies where the device makes one, and without
// them where it refuses, as a GeForce 940MX on driver 580 does although it reports the format's host copies.
#include "host_copy_image.h"

#include <cstdio>
#include <cstring>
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
    using galaxy::render::vk::HostCopies;
    using galaxy::render::vk::image_for_copies;
    using galaxy::render::vk::write_from_host;
    bool ok = true;
    int told = 0;
    const auto made = [&told](HostCopies& copies, Device& device, bool host) {
        return image_for_copies(copies, host, [&](bool h) { return device.make(h); }, [&] { ++told; });
    };

    HostCopies copies;
    Device good;
    auto image = made(copies, good, true);
    ok &= expect(image && image->host && good.asked == std::vector<bool>{true}, "a device that makes it: one image, for host copies");
    good.asked.clear();
    image = made(copies, good, false);
    ok &= expect(image && !image->host && good.asked == std::vector<bool>{false}, "no host copies wanted: never asked for");
    ok &= expect(told == 0 && !copies.refused(), "nothing was refused");

    Device none;
    none.makes_host = none.makes_plain = false;
    none.full = true;
    ok &= expect(!made(copies, none, true) && none.asked.size() == 2u && none.no_memory, "both refused: no image, and why");
    ok &= expect(told == 0 && !copies.refused(), "no memory says nothing about host copies");

    // The image refused (its creation, its memory or its view): the same one without host copies, told once, and no later
    // image is asked for with them.
    Device maxwell;
    maxwell.makes_host = false;
    image = made(copies, maxwell, true);
    ok &= expect(image && !image->host && maxwell.asked == std::vector<bool>({true, false}), "refused with host copies: the same image without them");
    ok &= expect(!maxwell.no_memory, "the first refusal is not reported once the second attempt made it");
    maxwell.asked.clear();
    image = made(copies, maxwell, true);
    ok &= expect(image && maxwell.asked == std::vector<bool>{false} && told == 1, "a later image: not asked again, not told again");

    // The layout change or the copy refused, at the first image or a later one.
    for (const int refused_call : {0, 1}) {
        for (const int good_images : {0, 3}) {
            copies.reset();
            int transitions = 0, copies_made = 0, tells = 0, result_told = 0;
            const char* what_told = "";
            const auto write = [&] {
                // Each call succeeds `good_images` times; the planted one is refused from then on.
                const auto call = [&](int& made_so_far, int which, int refusal) {
                    return made_so_far++ >= good_images && which == refused_call ? refusal : 0;
                };
                return write_from_host(
                    copies, [&] { return call(transitions, 0, -5); }, [&] { return call(copies_made, 1, -1); },
                    [&](const char* what, int result) { ++tells, what_told = what, result_told = result; });
            };
            for (int i = 0; i < good_images; ++i) ok &= expect(write(), "a good image is written by the host");
            ok &= expect(!write() && copies.refused(), "a refused call: the caller writes by staged copies");
            const int after = transitions + copies_made;
            ok &= expect(!write() && transitions + copies_made == after && tells == 1, "later images make no host call; told once");
            ok &= expect(result_told == (refused_call == 0 ? -5 : -1) &&
                             std::strcmp(what_told, refused_call == 0 ? "the layout change" : "the copy") == 0,
                         "the reason names the call and its VkResult");
        }
    }
    copies.reset();
    ok &= expect(!copies.refused(), "a new device is asked again");

    if (ok) std::puts("host_copy_image_tests: ok");
    return ok ? 0 : 1;
}
