// The places of a Mii face's levels (Game/Mii/MiiFaceLevels.hpp): inside their picture, none over another, each half the
// one before, and the same places mii_levels.hlsli reads.
#include "Game/Mii/MiiFaceLevels.hpp"

#include <cmath>
#include <cstdio>

namespace {
    int failures = 0;

    void expect(bool ok, const char* what, u32 side) {
        if (!ok) {
            std::printf("FAILED: %s (side %u)\n", what, side);
            failures++;
        }
    }
}  // namespace

int main() {
    using namespace Mii::FaceLevels;
    expect(side(256) == 1024, "a scene's head has a face of 1024 by 1024", 1024);
    expect(count(1024) == 8, "its levels go down to 8 texels", 1024);
    for (u32 s = 256; s <= 1024; s *= 2) {
        const u32 levels = count(s);
        for (u32 n = 0; n < levels; n++) {
            const Level a = level(s, n);
            expect(a.side == s >> n && a.side >= cLeast, "a level is half the one before", s);
            expect(a.x + a.side <= width(s) && a.y + a.side <= height(s), "a level lies in the picture", s);
            for (u32 m = 0; m < n; m++) {
                const Level b = level(s, m);
                const bool apart = a.x + a.side <= b.x || b.x + b.side <= a.x || a.y + a.side <= b.y || b.y + b.side <= a.y;
                expect(apart, "no level lies over another", s);
            }
            // mii_levels.hlsli face_on_level.
            const float wide = static_cast< float >(s) * std::exp2(-static_cast< float >(n));
            const float x = n == 0 ? 0.0f : static_cast< float >(s) - 2.0f * wide, y = n == 0 ? 0.0f : static_cast< float >(s);
            expect(static_cast< float >(a.x) == x && static_cast< float >(a.y) == y, "the shader reads it where it lies", s);
        }
        expect(std::log2(static_cast< float >(s) / 8.0f) == static_cast< float >(levels - 1), "the shader's last level", s);
    }
    if (failures == 0) {
        std::printf("mii face levels: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
