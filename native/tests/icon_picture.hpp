#pragma once

// An icon of shapes (Ui::IconInk) drawn on the CPU as font_text.hlsl's icon_ink draws it, for the tests: the same steps,
// one pixel of the picture `1 / scale` of the icon's.
#include "Game/Ui/IconInk.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace icon_picture {
    struct Pixel {
        float r = 0, g = 0, b = 0, a = 0;  // straight alpha
    };

    inline float saturate(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

    inline float box(float x, float y, float hw, float hh, float radius) {
        const float qx = std::fabs(x) - (hw - radius), qy = std::fabs(y) - (hh - radius);
        return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - radius;
    }

    inline float stroke(float x, float y, const float (*s)[4]) {
        const float fx = x - s[0][1], fy = y - s[0][2];
        if (s[0][0] == 0.0f) {
            const float dx = s[0][3] - s[0][1], dy = s[1][0] - s[0][2];
            const float t = saturate((fx * dx + fy * dy) / std::max(dx * dx + dy * dy, 1e-9f));
            return std::hypot(fx - dx * t, fy - dy * t);
        }
        const float r = s[0][3];
        if (s[1][0] * fy - s[1][1] * fx >= 0.0f && fx * s[1][3] - fy * s[1][2] >= 0.0f) {
            return std::fabs(std::hypot(fx, fy) - r);
        }
        return std::min(std::hypot(fx - r * s[1][0], fy - r * s[1][1]), std::hypot(fx - r * s[1][2], fy - r * s[1][3]));
    }

    inline float distance(float x, float y, const float (*l)[4]) {
        const float fx = x - l[1][0], fy = y - l[1][1], hw = l[1][2], hh = l[1][3];
        float d = 1e6f;
        switch (static_cast<int>(l[0][0])) {
        case 0: d = box(fx, fy, hw, hh, l[2][0]); break;
        case 1: d = std::min(box(fx, fy, hh, hw, l[2][0]), box(fx, fy, hw, hh, l[2][0])); break;
        case 2: {
            const bool upright = l[2][2] != 0.0f;
            const float along = upright ? fy : fx, across = upright ? fx : fy;
            const float length = upright ? hh : hw, half = upright ? hw : hh;
            const float body = std::hypot(std::max(std::fabs(along) - (length - half), 0.0f), across) - half;
            d = std::max(body, length * 1.2f - std::hypot(along, across - l[2][1] * (half * 0.3f + length * 1.2f)));
            break;
        }
        default:
            for (int i = 0; i < static_cast<int>(l[0][3]); ++i) d = std::min(d, stroke(x, y, l + 5 + i * 2));
            d -= l[2][0];
        }
        return l[0][2] > 0.0f ? std::fabs(d) - l[0][2] : d;
    }

    inline Pixel colour(std::uint32_t w) {
        return {(w >> 24 & 255u) / 255.0f, (w >> 16 & 255u) / 255.0f, (w >> 8 & 255u) / 255.0f, (w & 255u) / 255.0f};
    }

    inline Pixel at(const Ui::Icon& icon, float x, float y, float pixel) {
        Pixel out;
        const auto blend = [&out](const Pixel& c, float share) {
            share *= c.a;
            out.r = out.r * (1 - share) + c.r * share;
            out.g = out.g * (1 - share) + c.g * share;
            out.b = out.b * (1 - share) + c.b * share;
            out.a = out.a * (1 - share) + share;
        };
        std::uint32_t row = 0;
        for (std::uint32_t n = 0; n < icon.layerNum; ++n) {
            const float (*l)[4] = icon.pRows + row;
            std::uint32_t words[3];
            std::memcpy(words, l[4], sizeof(words));
            const float d = distance(x, y, l);
            const float past = std::max(std::max(l[3][0] - x, x - l[3][2]), std::max(l[3][1] - y, y - l[3][3]));
            const float within = saturate(0.5f - past / pixel), wide = l[2][3] > 0.0f ? l[2][3] : pixel;
            if (l[0][1] > 0.0f) blend(colour(words[0]), saturate(0.5f - d / wide) * within);
            const float t = saturate((y - (l[1][1] - l[1][3])) / std::max(l[1][3] * 2.0f, 1e-5f));
            const Pixel top = colour(words[1]), foot = colour(words[2]);
            blend({top.r + (foot.r - top.r) * t, top.g + (foot.g - top.g) * t, top.b + (foot.b - top.b) * t, top.a + (foot.a - top.a) * t},
                  saturate(0.5f - (d + l[0][1]) / wide) * within);
            row += 5u + static_cast<std::uint32_t>(l[0][3]) * 2u;
        }
        if (out.a > 0.0f) {
            out.r /= out.a;
            out.g /= out.a;
            out.b /= out.a;
        }
        return out;
    }

    inline std::vector<Pixel> picture(const Ui::Icon& icon, int scale) {
        const int w = static_cast<int>(icon.width) * scale, h = static_cast<int>(icon.height) * scale;
        std::vector<Pixel> out(static_cast<std::size_t>(w) * h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) out[static_cast<std::size_t>(y) * w + x] = at(icon, (x + 0.5f) / scale, (y + 0.5f) / scale, 1.0f / scale);
        }
        return out;
    }
}  // namespace icon_picture
