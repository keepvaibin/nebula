#pragma once

#include <nebula_types.h>

// A window frame's texture coordinates kept off the far side of its texture. A frame piece starts on the texture's very
// edge, where a texture that repeats blends its first texel with its last (a line of the border's other side along the
// window): that end moves in by half a texel, and so does the other end of a piece that lies within the texture. A texture
// held at its edges needs nothing. Header only.
namespace WindowCoords {
    // One axis of a piece's four coordinates: `pStart` the two at the piece's outer edge and `pEnd` the two at its inner one
    // have each the same value.
    inline void keepInside(f32& rStart0, f32& rStart1, f32& rEnd0, f32& rEnd1, f32 texels) {
        const f32 half = texels > 1.0f ? 0.5f / texels : 0.0f;
        const f32 start = rStart0;
        const f32 end = rEnd0;
        if (half == 0.0f || start == end) {
            return;
        }
        const f32 way = end > start ? half : -half;
        rStart0 = rStart1 = start + way;
        if (end >= -0.0001f && end <= 1.0001f) {
            rEnd0 = rEnd1 = end < half ? half : end > 1.0f - half ? 1.0f - half : end;
        }
    }

    // A piece's corners in the order the frame draws them (left top, right top, left bottom, right bottom), (s, t) each;
    // `repeats` by axis.
    inline void keepPieceInside(f32 (*pCoords)[2], const f32 (&rTexels)[2], const bool (&rRepeats)[2], u32 outerCorner) {
        // The corner across from the outer one shares no edge with it.
        const u32 inner = 3u - outerCorner;
        for (u32 axis = 0; axis < 2; axis++) {
            if (!rRepeats[axis]) {
                continue;
            }
            // The other corner with the outer one's value on this axis: beside it or below it, as the piece is turned.
            const u32 beside = outerCorner ^ 1u;
            const u32 same = pCoords[beside][axis] == pCoords[outerCorner][axis] ? beside : outerCorner ^ 2u;
            const u32 other = 3u - same;
            keepInside(pCoords[outerCorner][axis], pCoords[same][axis], pCoords[inner][axis], pCoords[other][axis], rTexels[axis]);
        }
    }
}  // namespace WindowCoords
