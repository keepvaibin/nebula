// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A texture's image made for host copies (VK_EXT_host_image_copy), or without them when the device refuses it. That a
// format can be made so is asked of the device beforehand, but a GeForce 940MX on driver 580 answers yes and then makes
// no such image: the game ended at its first texture (GitHub report 130). The same image without host copies is written
// by staged copies, as on every device that lacks the extension. `make(host)` makes one image and gives null when it is
// refused; what it reports about its failure is the last attempt's.
namespace galaxy::render::vk {

template <typename Make>
auto image_for_copies(bool host, Make&& make) -> decltype(make(false)) {
    if (host) {
        if (auto image = make(true)) return image;
    }
    return make(false);
}

}  // namespace galaxy::render::vk
