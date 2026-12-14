// Blue-noise ranks (Game/Util/BlueNoise.cpp) and the dark mask's cut-off over them (Game/Player/DarkMask.hpp): every
// texel ranked once, the same seed the same ranks, the first ranks at every count spread evenly (no two close, the same
// number in every block), and the mask keeping the console's share of its tile at every step.
#include "Game/Player/DarkMask.hpp"
#include "Game/Util/BlueNoise.hpp"
#include <cmath>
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
}  // namespace

int main() {
    const u32 size = DarkMask::cSize;
    const u32 count = size * size;
    std::vector< f32 > work(BlueNoise::workFloats(size));
    std::vector< u16 > ranks(count), again(count);
    BlueNoise::ranks(ranks.data(), size, DarkMask::cSeed, work.data());
    BlueNoise::ranks(again.data(), size, DarkMask::cSeed, work.data());
    expect(ranks == again, "the same seed gives the same ranks");
    std::vector< u8 > seen(count, 0);
    bool permutation = true;
    for (u16 rank : ranks) {
        permutation = permutation && rank < count && seen[rank] == 0;
        if (rank < count) {
            seen[rank] = 1;
        }
    }
    expect(permutation, "every texel has its own rank, 0 to count - 1");

    // The first ranks at each count: no two nearer than half their even spacing, and every 8 x 8 block holding its share
    // within a quarter (white noise strays by a half and puts neighbours side by side).
    const u32 counts[] = {count / 16, count / 8, count / 4, count / 2};
    for (u32 k : counts) {
        f32 nearest = 1e9f;
        std::vector< u32 > on;
        for (u32 i = 0; i < count; i++) {
            if (ranks[i] < k) {
                on.push_back(i);
            }
        }
        for (u32 a = 0; a < on.size(); a++) {
            for (u32 b = a + 1; b < on.size(); b++) {
                s32 dx = static_cast< s32 >(on[a] % size) - static_cast< s32 >(on[b] % size);
                s32 dy = static_cast< s32 >(on[a] / size) - static_cast< s32 >(on[b] / size);
                dx = dx < 0 ? -dx : dx;
                dy = dy < 0 ? -dy : dy;
                dx = dx > static_cast< s32 >(size / 2) ? static_cast< s32 >(size) - dx : dx;
                dy = dy > static_cast< s32 >(size / 2) ? static_cast< s32 >(size) - dy : dy;
                const f32 d = std::sqrt(static_cast< f32 >(dx * dx + dy * dy));
                nearest = d < nearest ? d : nearest;
            }
        }
        const f32 spacing = std::sqrt(static_cast< f32 >(count) / static_cast< f32 >(k));
        const f32 share = 64.0f * static_cast< f32 >(k) / static_cast< f32 >(count);
        f32 worst = 0.0f;
        for (u32 by = 0; by < size; by += 8) {
            for (u32 bx = 0; bx < size; bx += 8) {
                u32 in = 0;
                for (u32 y = by; y < by + 8; y++) {
                    for (u32 x = bx; x < bx + 8; x++) {
                        in += ranks[x + y * size] < k ? 1u : 0u;
                    }
                }
                const f32 off = std::fabs(static_cast< f32 >(in) - share);
                worst = off > worst ? off : worst;
            }
        }
        if (nearest < spacing * 0.5f || worst > share * 0.25f + 1.0f) {
            printf("FAIL the first %u ranks: nearest two %g apart (spacing %g), a block %g off its %g\n", k, nearest, spacing, worst, share);
            sFailures++;
        }
    }

    // The alphas: the first rank 255, the last 1, falling with the rank.
    expect(BlueNoise::alphaOfRank(0, count) == 255 && BlueNoise::alphaOfRank(count - 1, count) == 1, "the first rank's alpha is 255, the last's 1");
    // The dark mask: the share of its tile kept (alpha above the reference) is the console's at every step.
    const u32 steps[] = {0, 1, 2, 10, 64, 128, 240, 1000, 65535};
    for (u32 step : steps) {
        const f32 reference = DarkMask::reference(step);
        u32 kept = 0;
        for (u32 i = 0; i < count; i++) {
            kept += static_cast< f32 >(BlueNoise::alphaOfRank(ranks[i], count)) > reference ? 1u : 0u;
        }
        f32 console = 1.0f;
        for (u32 i = 0; i < step && i < 4096; i++) {
            console *= 63.0f / 64.0f;
        }
        console = 1.0f - console;
        const f32 got = static_cast< f32 >(kept) / static_cast< f32 >(count);
        if (std::fabs(got - console) > 1.0f / 254.0f + 1.0f / static_cast< f32 >(count)) {
            printf("FAIL step %u: the mask keeps %g of its tile, the console's %g\n", step, got, console);
            sFailures++;
        }
    }
    expect(DarkMask::reference(0) >= 255.0f, "before its first step the mask marks nothing");

    if (sFailures != 0) {
        printf("blue_noise_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("blue_noise_tests: all passed\n");
    return 0;
}
