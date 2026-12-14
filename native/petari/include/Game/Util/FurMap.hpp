#pragma once

#include <NebulaGpuTypes.h>

class FurParam;

// The fur's strand field (FurDrawer's fur map, runtime/src/render/materials/fur.hlsl texture 1): LA8 texels in rows, the
// strand's length as its intensity (255 less it) and its thickness as its alpha, every level of a whole chain. The console
// made a 32 x 32 map of single texels with no levels: magnified over Mario's bee suit or a Fluzzard's down each strand was
// a blurred square, and far off the shells shimmered. Here each strand the console placed is a round strand of the same
// area, 256 texels to the map's width, with a smooth edge, and every level below is the mean of the four above it.
namespace FurMap {
    const u32 cSize = 256;
    const u32 cLevels = 9;  // 256 x 256 down to 1 x 1
    // The console map's width: the strands are counted, placed and sized in its texels, so the fur keeps its density and
    // its look strand for strand.
    const u32 cConsoleSize = 32;

    // Every level's bytes, and level `level`'s first byte among them.
    u32 bytes();
    u32 levelOffset(u32 level);

    // One strand at (x, y) in console texels (0 to cConsoleSize, repeating), `intensity` and `alpha` its texel's bytes.
    struct Strand {
        f32 mX;
        f32 mY;
        u8 mIntensity;
        u8 mAlpha;
    };
    // The first level cleared (intensity 255, alpha 0: no strand).
    void clear(u8* pTexels);
    // A strand drawn into the first level over those before it: where it covers half a texel or more it is the texel's,
    // at its edge it only thickens a thinner texel (an empty one takes its length too).
    void place(u8* pTexels, const Strand& rStrand);
    // The levels under the first, each the mean of the four texels above.
    void finish(u8* pTexels);
    // The whole map for `rParam`'s four strand kinds as the console placed them (FurDrawer::createFurMap): its own
    // random sequence from `seed`, the same number of strands of each kind, each at the place its two numbers give.
    void make(const FurParam& rParam, u32 seed, u8* pTexels);
}  // namespace FurMap
