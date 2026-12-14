#include "Game/Util/FurMap.hpp"
#include "Game/Util/FurParam.hpp"
#include <nebula_geometry.hpp>
#include <cmath>

namespace {
    // A console texel is this many of the map's across, and a strand is a disc of its area: radius 8 / sqrt(pi).
    const f32 cScale = static_cast< f32 >(FurMap::cSize) / static_cast< f32 >(FurMap::cConsoleSize);
    const f32 cRadius = cScale * 0.5641896f;

    u32 wrap(s32 t) {
        const s32 size = static_cast< s32 >(FurMap::cSize);
        return static_cast< u32 >(((t % size) + size) % size);
    }
}  // namespace

namespace FurMap {
    u32 levelOffset(u32 level) {
        u32 offset = 0;
        for (u32 k = 0; k < level && k < cLevels; k++) {
            const u32 side = cSize >> k;
            offset += side * side * 2;
        }
        return offset;
    }

    u32 bytes() {
        return levelOffset(cLevels);
    }

    void clear(u8* pTexels) {
        for (u32 i = 0; i < cSize * cSize; i++) {
            pTexels[2 * i] = 255;
            pTexels[2 * i + 1] = 0;
        }
    }

    void place(u8* pTexels, const Strand& rStrand) {
        const f32 cx = rStrand.mX * cScale;
        const f32 cy = rStrand.mY * cScale;
        const s32 x0 = static_cast< s32 >(std::floor(cx - cRadius - 1.0f));
        const s32 x1 = static_cast< s32 >(std::ceil(cx + cRadius + 1.0f));
        const s32 y0 = static_cast< s32 >(std::floor(cy - cRadius - 1.0f));
        const s32 y1 = static_cast< s32 >(std::ceil(cy + cRadius + 1.0f));
        for (s32 ty = y0; ty <= y1; ty++) {
            for (s32 tx = x0; tx <= x1; tx++) {
                const f32 dx = static_cast< f32 >(tx) + 0.5f - cx;
                const f32 dy = static_cast< f32 >(ty) + 0.5f - cy;
                // The share of the texel inside the disc, over a texel-wide edge.
                f32 cover = cRadius + 0.5f - std::sqrt(dx * dx + dy * dy);
                cover = cover < 0.0f ? 0.0f : cover > 1.0f ? 1.0f : cover;
                if (cover <= 0.0f) {
                    continue;
                }
                u8* pTexel = pTexels + 2 * (wrap(tx) + cSize * wrap(ty));
                const u8 alpha = static_cast< u8 >(static_cast< f32 >(rStrand.mAlpha) * cover + 0.5f);
                if (cover >= 0.5f) {
                    pTexel[0] = rStrand.mIntensity;
                    pTexel[1] = alpha;
                } else if (alpha > pTexel[1]) {
                    if (pTexel[1] == 0) {
                        pTexel[0] = rStrand.mIntensity;
                    }
                    pTexel[1] = alpha;
                }
            }
        }
    }

    void finish(u8* pTexels) {
        for (u32 level = 1; level < cLevels; level++) {
            const u32 above = cSize >> (level - 1);
            const u32 side = cSize >> level;
            const u8* pAbove = pTexels + levelOffset(level - 1);
            u8* pLevel = pTexels + levelOffset(level);
            for (u32 y = 0; y < side; y++) {
                for (u32 x = 0; x < side; x++) {
                    for (u32 c = 0; c < 2; c++) {
                        const u32 sum = pAbove[2 * (2 * x + above * 2 * y) + c] + pAbove[2 * (2 * x + 1 + above * 2 * y) + c] +
                                        pAbove[2 * (2 * x + above * (2 * y + 1)) + c] + pAbove[2 * (2 * x + 1 + above * (2 * y + 1)) + c];
                        pLevel[2 * (x + side * y) + c] = static_cast< u8 >((sum + 2) / 4);
                    }
                }
            }
        }
    }

    void make(const FurParam& rParam, u32 seed, u8* pTexels) {
        clear(pTexels);
        // Its own sequence: the same parameters give the same strands, and making fur (at scene start, for every power-up
        // form) takes nothing from the game's random numbers. As many of each kind as the console's map held.
        FastRandom random(seed);
        const f32 console = static_cast< f32 >(cConsoleSize);
        for (u32 type = 0; type < 4; type++) {
            for (u32 i = 0; i < console * console * rParam.mDensity[type]; i++) {
                const f32 randY = random.getRandF();
                const f32 randX = random.getRandF();
                Strand strand;
                strand.mX = console * randX;
                strand.mY = console * randY;
                strand.mIntensity = static_cast< u8 >(255 - rParam.mLengthMap[type]);
                strand.mAlpha = static_cast< u8 >(static_cast< s32 >(255.0f * rParam.mThickness[type]));
                place(pTexels, strand);
            }
        }
        finish(pTexels);
    }
}  // namespace FurMap
