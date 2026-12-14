// A window frame's coordinates (WindowCoords.hpp): read through a texture that repeats, no pixel of a frame piece takes
// anything from the texture's far side; a piece longer than its texture still runs on along its length.
#include "Game/Ui/WindowCoords.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }

    // How much of the wrapped texel a bilinear read at `at` (0 to 1 across `texels`) takes.
    f32 bleed(f32 at, f32 texels) {
        const f32 x = at * texels - 0.5f;
        if (x < 0.0f) {
            return std::min(-x, 1.0f);
        }
        return x > texels - 1.0f ? std::min(x - (texels - 1.0f), 1.0f) : 0.0f;
    }

    f32 worst(const f32 (&rCoords)[4][2], u32 axis, f32 texels, bool withinOnly) {
        f32 most = 0.0f;
        for (int i = 0; i <= 64; i++) {
            const f32 a = static_cast< f32 >(i) / 64.0f;
            for (int j = 0; j <= 64; j++) {
                const f32 b = static_cast< f32 >(j) / 64.0f;
                const f32 top = rCoords[0][axis] * (1 - a) + rCoords[1][axis] * a;
                const f32 low = rCoords[2][axis] * (1 - a) + rCoords[3][axis] * a;
                const f32 at = top * (1 - b) + low * b;
                if (!withinOnly || (at > -0.6f / texels && at < 0.5f)) {
                    most = std::max(most, bleed(at, texels));
                }
            }
        }
        return most;
    }

    // A piece `pieceW` x `pieceH` with its outer corner at `corner`, the texture's edge there (mirrored with the corner).
    void piece(f32 (&rOut)[4][2], u32 corner, f32 across, f32 down) {
        for (u32 i = 0; i < 4; i++) {
            const f32 u = (i & 1u) == (corner & 1u) ? 0.0f : across;
            const f32 v = (i & 2u) == (corner & 2u) ? 0.0f : down;
            rOut[i][0] = (corner & 1u) ? 1.0f - u : u;
            rOut[i][1] = (corner & 2u) ? 1.0f - v : v;
        }
    }
}  // namespace

int main() {
    const f32 texels[2] = {32.0f, 16.0f};
    const bool both[2] = {true, true};
    const bool none[2] = {false, false};
    for (u32 corner = 0; corner < 4; corner++) {
        f32 c[4][2];
        piece(c, corner, 1.0f, 1.0f);
        expect(worst(c, 0, 32.0f, false) > 0.4f && worst(c, 1, 16.0f, false) > 0.4f, "the piece as it was bleeds");
        WindowCoords::keepPieceInside(c, texels, both, corner);
        expect(worst(c, 0, 32.0f, false) < 1e-4f && worst(c, 1, 16.0f, false) < 1e-4f, "a piece of the texture's own size has no far side in it");

        // Ten times as long as its texture: the far end stays (the texture runs on), the outer end is clean.
        piece(c, corner, 10.0f, 0.5f);
        const f32 end = c[3u - corner][0];
        WindowCoords::keepPieceInside(c, texels, both, corner);
        expect(c[3u - corner][0] == end, "a long piece keeps its length");
        expect(std::fabs(c[corner][0] - ((corner & 1u) ? 1.0f - 0.5f / 32.0f : 0.5f / 32.0f)) < 1e-6f, "and starts half a texel in");
        expect(worst(c, 1, 16.0f, false) < 1e-4f, "across it nothing bleeds");
        expect(c[0][0] == c[2][0] && c[1][0] == c[3][0] && c[0][1] == c[1][1] && c[2][1] == c[3][1], "the piece stays a rectangle");

        // Turned a quarter: the piece's s runs down it.
        piece(c, corner, 1.0f, 1.0f);
        for (auto& rCorner : c) {
            std::swap(rCorner[0], rCorner[1]);
        }
        WindowCoords::keepPieceInside(c, texels, both, corner);
        expect(worst(c, 0, 32.0f, false) < 1e-4f && worst(c, 1, 16.0f, false) < 1e-4f, "turned a quarter too");

        // A texture held at its edges is drawn as it always was.
        f32 before[4][2];
        piece(before, corner, 1.0f, 1.0f);
        piece(c, corner, 1.0f, 1.0f);
        WindowCoords::keepPieceInside(c, texels, none, corner);
        expect(std::equal(&c[0][0], &c[0][0] + 8, &before[0][0]), "a held texture's coordinates stay");
    }
    if (failures == 0) {
        std::puts("window coords: all passed");
    }
    return failures == 0 ? 0 : 1;
}
