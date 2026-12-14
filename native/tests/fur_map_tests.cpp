// The fur's strand field (Game/Util/FurMap.cpp): 256 x 256 LA8 with a whole chain of levels, each the mean of the one
// above; a strand round and as large as the console texel it replaces, solid at its middle and smooth at its edge,
// repeating across the map's sides; the console's strand count and kinds kept; and the host's byte count for the levels.
#include "Game/Util/FurMap.hpp"
#include "Game/Util/FurParam.hpp"
#include <nebula_cooked_texture.h>
#include <cstdio>
#include <vector>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    const u8* texel(const std::vector< u8 >& rMap, u32 level, u32 x, u32 y) {
        return rMap.data() + FurMap::levelOffset(level) + 2 * (x + (FurMap::cSize >> level) * y);
    }
}  // namespace

int main() {
    // The size: a full chain, laid out as the host reads a plain texture's levels.
    expect(FurMap::cSize >= 256u && (FurMap::cSize >> (FurMap::cLevels - 1)) == 1u, "the map is 256 or more across with every level down to one texel");
    expect(FurMap::bytes() == nebula_texture_level_bytes(FurMap::cSize, FurMap::cSize, FurMap::cLevels,
                                                         nebula_texture_linear_layout(NEBULA_TEXTURE_LINEAR_LA8)),
           "its levels are the bytes the host takes for an LA8 texture of that many levels");
    if (sFailures != 0) {
        printf("fur_map_tests: %d failed (the rest place strands at 256-texel places)\n", sFailures);
        return 1;
    }

    // One strand in an empty map at console texel (10.5, 20.5): solid at its middle, half at its edge, nothing outside.
    std::vector< u8 > map(FurMap::bytes());
    FurMap::clear(map.data());
    FurMap::Strand strand = {10.5f, 20.5f, 200, 240};
    FurMap::place(map.data(), strand);
    const u32 cx = 84, cy = 164;  // (10.5, 20.5) x 8
    expect(texel(map, 0, cx, cy)[0] == 200 && texel(map, 0, cx, cy)[1] == 240, "the strand's middle holds its length and thickness");
    u32 covered = 0, partial = 0;
    for (u32 y = cy - 8; y < cy + 8; y++) {
        for (u32 x = cx - 8; x < cx + 8; x++) {
            const u8 alpha = texel(map, 0, x, y)[1];
            covered += alpha;
            partial += alpha != 0 && alpha != 240 ? 1u : 0u;
        }
    }
    // The console texel's area, 8 x 8 of these texels, within a texel's width of edge.
    const f32 area = static_cast< f32 >(covered) / 240.0f;
    expect(area > 58.0f && area < 70.0f, "the strand covers the console texel's area (64 texels)");
    expect(partial > 8u, "its edge is smooth: texels part covered take part of its thickness");
    expect(texel(map, 0, cx + 7, cy)[1] == 0 && texel(map, 0, cx, cy + 7)[1] == 0, "nothing past its edge");
    // Repeating: a strand at the map's corner lands on all four corners.
    FurMap::clear(map.data());
    strand.mX = 0.0f;
    strand.mY = 0.0f;
    FurMap::place(map.data(), strand);
    expect(texel(map, 0, 0, 0)[1] != 0 && texel(map, 0, FurMap::cSize - 1, 0)[1] != 0 && texel(map, 0, 0, FurMap::cSize - 1)[1] != 0 &&
               texel(map, 0, FurMap::cSize - 1, FurMap::cSize - 1)[1] != 0,
           "a strand at the edge goes on across it, as the repeating texture does");

    // A whole map: the bee suit's kinds, made twice the same, with as much strand as the console's had.
    FurParam param = {};
    param.mDensity[0] = 0.25f;
    param.mDensity[1] = 0.1f;
    param.mThickness[0] = 0.9f;
    param.mThickness[1] = 0.6f;
    param.mLengthMap[0] = 40;
    param.mLengthMap[1] = 120;
    std::vector< u8 > again(FurMap::bytes());
    FurMap::make(param, 1u, map.data());
    FurMap::make(param, 1u, again.data());
    expect(map == again, "the same parameters make the same map");
    u32 strands = 0;
    for (u32 i = 0; i < FurMap::cSize * FurMap::cSize; i++) {
        strands += map[2 * i + 1] >= 216 ? 1u : 0u;  // the thick kind's middles (0.9 x 255 = 229, less a texel's edge)
    }
    // 256 strands of the thick kind (0.25 of 32 x 32), each ~52 solid texels, less those a later strand covered.
    expect(strands > 6000u && strands < 14000u, "the thick kind's strands are there in the console's number");
    // Each level the mean of the four above it.
    bool means = true;
    for (u32 level = 1; level < FurMap::cLevels && means; level++) {
        const u32 side = FurMap::cSize >> level;
        for (u32 y = 0; y < side && means; y++) {
            for (u32 x = 0; x < side && means; x++) {
                for (u32 c = 0; c < 2; c++) {
                    const u32 sum = texel(map, level - 1, 2 * x, 2 * y)[c] + texel(map, level - 1, 2 * x + 1, 2 * y)[c] +
                                    texel(map, level - 1, 2 * x, 2 * y + 1)[c] + texel(map, level - 1, 2 * x + 1, 2 * y + 1)[c];
                    means = means && texel(map, level, x, y)[c] == (sum + 2) / 4;
                }
            }
        }
    }
    expect(means, "each level is the mean of the four texels above it");
    const u8* last = texel(map, FurMap::cLevels - 1, 0, 0);
    expect(last[1] > 0 && last[1] < 240, "the last level holds the whole map's mean thickness");

    if (sFailures != 0) {
        printf("fur_map_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("fur_map_tests: all passed\n");
    return 0;
}
