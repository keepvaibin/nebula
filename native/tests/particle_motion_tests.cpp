// What a particle shows between two game frames and what it is made of (ParticleMotion.hpp, ParticleSubstance.hpp).

#include "Game/Particle/ParticleMotion.hpp"
#include "Game/Particle/ParticleSubstance.hpp"
#include <cmath>
#include <cstdio>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            std::printf("FAILED: %s\n", pWhat);
            sFailures++;
        }
    }

    bool near(const f32* pAt, f32 x, f32 y, f32 z) {
        return std::fabs(pAt[0] - x) < 0.001f && std::fabs(pAt[1] - y) < 0.001f && std::fabs(pAt[2] - z) < 0.001f;
    }

    void testNewborn() {
        // Its first step moved it by its velocity in its emitter's scale: that is where it was born.
        const f32 now[3] = {10.0f, 20.0f, 30.0f};
        const f32 velocity[3] = {1.0f, -2.0f, 4.0f};
        const f32 scale[3] = {2.0f, 2.0f, 0.5f};
        f32 before[3];
        ParticleMotion::placeBefore(before, now, velocity, scale);
        expect(near(before, 8.0f, 24.0f, 28.0f), "a newborn comes from where its velocity has it from");
        const f32 still[3] = {0.0f, 0.0f, 0.0f};
        ParticleMotion::placeBefore(before, now, still, scale);
        expect(near(before, 10.0f, 20.0f, 30.0f), "a newborn that does not move stands");
        const f32 far[3] = {1.0e6f, 0.0f, 0.0f};
        ParticleMotion::placeBefore(before, now, far, scale);
        expect(near(before, 10.0f, 20.0f, 30.0f), "a newborn does not cross the world");
        const f32 unknown[3] = {NAN, 0.0f, 0.0f};
        ParticleMotion::placeBefore(before, now, unknown, scale);
        expect(near(before, 10.0f, 20.0f, 30.0f), "a velocity that is no number moves nothing");
    }

    void testJump() {
        const f32 from[3] = {0.0f, 0.0f, 0.0f};
        const f32 step[3] = {1200.0f, 1200.0f, 1000.0f};
        const f32 jump[3] = {1200.0f, 1200.0f, 1100.0f};
        expect(!ParticleMotion::jumped(from, step) && ParticleMotion::jumped(from, jump), "a move past 2000 units is a jump");
        expect(ParticleMotion::frameBefore(4.0f) == 3.0f && ParticleMotion::frameBefore(0.5f) == 0.0f, "no animation runs before its start");
    }

    void testOrder() {
        const f32 depths[7] = {5.0f, 9.0f, 1.0f, 9.0f, 7.0f, 5.0f, 12.0f};
        const u32 want[7] = {6, 1, 3, 4, 0, 5, 2};
        for (u32 count = 0; count <= 7; count++) {
            u32 order[8] = {99, 99, 99, 99, 99, 99, 99, 99};
            u32 spare[7];
            ParticleMotion::farthestFirst(depths, count, order, spare);
            bool right = order[count] == 99;
            for (u32 i = 0; i + 1 < count; i++) {
                const f32 a = depths[order[i]];
                const f32 b = depths[order[i + 1]];
                right = right && (a > b || (a == b && order[i] < order[i + 1]));
            }
            expect(right, "the farthest goes first, equals in their own order");
            for (u32 i = 0; count == 7 && i < 7; i++) {
                expect(order[i] == want[i], "the order of seven");
            }
        }
    }

    void testSubstance() {
        // As the cook sorts them.
        const ParticleSubstanceData rows[4] = {
            {10, 0, ParticleSubstance::Kind_Smoke, 0}, {20, 1200, ParticleSubstance::Kind_Fire, 1}, {30, 80, ParticleSubstance::Kind_Glow, 1}, {0xFFFFFFF0u, 0, 200, 0}};
        for (u32 i = 0; i < 4; i++) {
            expect(ParticleSubstance::find(rows, 4, rows[i].mEffect) == &rows[i], "each effect's row is found");
        }
        expect(ParticleSubstance::find(rows, 4, 5) == nullptr && ParticleSubstance::find(rows, 4, 25) == nullptr &&
                   ParticleSubstance::find(rows, 4, 0xFFFFFFFFu) == nullptr && ParticleSubstance::find(nullptr, 0, 10) == nullptr,
               "an effect with no row has none");

        const ParticleSubstance::Optics none = ParticleSubstance::opticsOf(nullptr);
        const ParticleSubstance::Optics smoke = ParticleSubstance::opticsOf(&rows[0]);
        const ParticleSubstance::Optics fire = ParticleSubstance::opticsOf(&rows[1]);
        const ParticleSubstance::Optics glow = ParticleSubstance::opticsOf(&rows[2]);
        expect(none.mGain == 1.0f && none.mScatter == 0.0f, "an effect with no row is as painted");
        expect(ParticleSubstance::opticsOf(&rows[3]).mScatter == none.mScatter, "a substance not known is none");
        expect(smoke.mScatter == 1.0f && smoke.mAsymmetry > 0.0f && smoke.mGain == 1.0f, "smoke takes its light from about it");
        expect(fire.mGain == 6.0f && fire.mScatter == 0.0f, "fire is as bright as its row says over paper white");
        expect(glow.mGain == 1.0f, "a glow under paper white keeps its colour");

        bool close = true;
        for (u32 v = 0; v < 256; v++) {
            close = close && std::fabs(ParticleSubstance::linear(static_cast< u8 >(v)) - std::pow(v / 255.0f, 2.2f)) < 0.001f;
        }
        expect(close, "a display value in linear light");
    }

    void testSoft() {
        using ParticleSubstance::softBy;
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, true, false) == 1, "a covering sprite fades by its alpha");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_ONE, true, false) == 1, "light weighed by alpha fades by its alpha");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_ONE, NEBULA_FACTOR_ONE, true, false) == 2, "added light fades by its colour");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_ONE, NEBULA_FACTOR_INV_SRC_ALPHA, true, false) == 3, "weighed colours fade by both");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_ZERO, NEBULA_FACTOR_SRC_COLOR, true, false) == 0, "what darkens by its colour does not go black");
        expect(softBy(NEBULA_BLEND_REPLACE, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, true, false) == 0, "what replaces has no soft edge");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, true, true) == 0, "what writes the depth has no soft edge");
        expect(softBy(NEBULA_BLEND_ADD, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, false, false) == 0, "what is over everything has no soft edge");
        expect(ParticleSubstance::isLayered(NEBULA_BLEND_ADD, NEBULA_FACTOR_INV_SRC_ALPHA) && !ParticleSubstance::isLayered(NEBULA_BLEND_ADD, NEBULA_FACTOR_ONE) &&
                   !ParticleSubstance::isLayered(NEBULA_BLEND_REPLACE, NEBULA_FACTOR_INV_SRC_ALPHA),
               "only what covers is put in order");
    }
}  // namespace

int main() {
    testNewborn();
    testJump();
    testOrder();
    testSubstance();
    testSoft();
    if (sFailures == 0) {
        std::printf("particle motion: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
