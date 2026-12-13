// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_cube.h"

#include <algorithm>

namespace galaxy::pbr {

std::optional<SkyCube> SkyCube::attach(const PbrPak& pak, const PakSky& sky, std::span<const std::byte> stream, std::string& why) {
    if (stream.size() != sky.bytes) {
        why = "the sky's texels are " + std::to_string(stream.size()) + " bytes and should be " + std::to_string(sky.bytes);
        return std::nullopt;
    }
    if (reinterpret_cast<std::uintptr_t>(stream.data()) % alignof(std::uint32_t) != 0) {
        why = "the sky's texels do not start at a word";
        return std::nullopt;
    }
    if (pak_sum(stream) != sky.sum) {
        why = "the sky's texels are damaged";
        return std::nullopt;
    }
    SkyCube out;
    out.side = sky.side;
    out.fill = sky.fill;
    out.texels = {reinterpret_cast<const std::uint32_t*>(stream.data()), stream.size() / 4};
    out.mips = pak.mips(sky);
    out.cells = pak.cells(sky);
    out.stars = pak.stars(sky);
    return out;
}

std::span<const std::uint32_t> SkyCube::face(std::uint32_t level, std::uint32_t face) const {
    const PakMip& m = mips[level];
    const std::size_t size = std::size_t{m.side} * m.side;
    return texels.subspan(static_cast<std::size_t>(m.at / 4) + face * size, size);
}

float3 SkyCube::at(float3 toward, std::uint32_t level) const {
    const SkyPlace p = sky_cube_place(toward);
    const std::uint32_t side_ = mips[level].side;
    const auto texel = [side_](float v) { return std::min(static_cast<std::uint32_t>(saturate(v) * static_cast<float>(side_)), side_ - 1); };
    return record_detail::from_shared_exponent(face(level, p.face)[std::size_t{texel(p.v)} * side_ + texel(p.u)]);
}

}  // namespace galaxy::pbr
