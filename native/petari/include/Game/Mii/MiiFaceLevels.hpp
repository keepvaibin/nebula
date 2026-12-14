#pragma once

// The levels of a Mii's face texture: the face's side by side texels on top and, in a strip of half as many rows under
// them, its halves, quarters and so on side by side. mii_levels.hlsli reads them by the same places.

#include <nebula_types.h>

namespace Mii {
    namespace FaceLevels {
        // The smallest level's side: past it a face is a few pixels of one colour.
        const u32 cLeast = 8;
        // Texels a unit of the face's layout: a scene's head (256 units) has a face of 1024 by 1024, an icon's (its size in
        // units) four texels a unit.
        const u32 cTexelsAUnit = 4;

        inline u32 side(u32 units) {
            return units * cTexelsAUnit;
        }

        struct Level {
            u32 x, y, side;
        };

        inline u32 count(u32 side) {
            u32 levels = 1;
            while (side / 2 >= cLeast) {
                side /= 2;
                levels++;
            }
            return levels;
        }

        inline Level level(u32 side, u32 number) {
            const u32 own = side >> number;
            const Level whole = {0, 0, side};
            const Level small = {side - 2 * own, side, own};
            return number == 0 ? whole : small;
        }

        inline u32 width(u32 side) {
            return side;
        }
        inline u32 height(u32 side) {
            return side + side / 2;
        }
    }  // namespace FaceLevels
}  // namespace Mii
