#pragma once

#include <nebula_game_api.h>
#include <nebula_geometry.hpp>

#include "Game/Particle/ParticleData.hpp"

// What a particle is made of, as its drawing needs it: how bright it is, how it scatters the light about it, how softly
// it meets a surface. The names by effect come cooked (crates/nebula-import/data/particles_substances.tsv); the numbers
// by substance are here. Nothing of the drawing (native/tests/particle_substance_tests.cpp).
namespace ParticleSubstance {
    // As crates/nebula-import materials_table.rs PARTICLE_SUBSTANCES has them, from 1.
    enum Kind {
        Kind_None,
        Kind_Smoke,
        Kind_Steam,
        Kind_Dust,
        Kind_Streak,
        Kind_Drops,
        Kind_Bubbles,
        Kind_Debris,
        Kind_Leaves,
        Kind_IceChips,
        Kind_Fire,
        Kind_Sparkle,
        Kind_Glow,
        Kind_Beam,
        Kind_DarkPuff,
        Kind_Mark,
        Kind_Num
    };

    struct Optics {
        f32 mGain;       // how many times paper white the brightest of its sprite is, in linear light; 1 no more than white
        f32 mScatter;    // the share of its light it scatters from the light about it (the rest is as painted)
        f32 mAsymmetry;  // Henyey-Greenstein's g: 0 alike every way, toward 1 on the way the light goes
        f32 mFade;       // the way over which it fades in front of a surface, in the world's units (Mario stands 160)
    };

    // Paper white, in cd/m2 (the runtime's kPaperWhiteDefault): the table's emissions are against it.
    const f32 cPaperWhite = 200.0f;

    inline Optics opticsOf(const ParticleSubstanceData* pRow) {
        static const Optics cOptics[Kind_Num] = {
            {1.0f, 0.0f, 0.0f, 25.0f},   // no row (a mod's own effect): as painted
            {1.0f, 1.0f, 0.35f, 60.0f},  // smoke
            {1.0f, 1.0f, 0.70f, 60.0f},  // steam
            {1.0f, 1.0f, 0.45f, 40.0f},  // dust
            {1.0f, 0.6f, 0.50f, 25.0f},  // streak
            {1.0f, 0.7f, 0.85f, 8.0f},   // drops
            {1.0f, 0.5f, 0.80f, 8.0f},   // bubbles
            {1.0f, 1.0f, 0.0f, 6.0f},    // debris
            {1.0f, 1.0f, 0.20f, 6.0f},   // leaves
            {1.0f, 0.8f, 0.60f, 6.0f},   // ice-chips
            {1.0f, 0.0f, 0.0f, 40.0f},   // fire
            {1.0f, 0.0f, 0.0f, 10.0f},   // sparkle
            {1.0f, 0.0f, 0.0f, 40.0f},   // glow
            {1.0f, 0.0f, 0.0f, 25.0f},   // beam
            {1.0f, 0.0f, 0.0f, 40.0f},   // dark-puff
            {1.0f, 0.0f, 0.0f, 0.0f},    // mark: a sign, whole in front of everything
        };
        Optics optics = cOptics[pRow != nullptr && pRow->mSubstance < Kind_Num ? pRow->mSubstance : 0];
        if (pRow != nullptr && pRow->mEmission > cPaperWhite) {
            optics.mGain = pRow->mEmission / cPaperWhite;
        }
        return optics;
    }

    // The effect's row, by the hash of its name (MotionSignal::emitterName); the rows are in the hashes' order.
    inline const ParticleSubstanceData* find(const ParticleSubstanceData* pRows, u32 count, u32 hash) {
        u32 first = 0;
        u32 last = count;
        while (first < last) {
            const u32 middle = first + (last - first) / 2;
            if (pRows[middle].mEffect == hash) {
                return &pRows[middle];
            }
            if (pRows[middle].mEffect < hash) {
                first = middle + 1;
            } else {
                last = middle;
            }
        }
        return nullptr;
    }

    // What the fade toward a surface takes (particle.hlsl ambient.w): bit 0 the alpha, bit 1 the colour, by which the
    // blend leaves the picture behind as it is when they are 0. None for a shape that blends by neither, writes the
    // depth, or is drawn over everything.
    inline u32 softBy(u8 op, u8 src, u8 dst, bool depthTest, bool depthWrite) {
        if (!depthTest || depthWrite || op == NEBULA_BLEND_REPLACE) {
            return 0;
        }
        if (op == NEBULA_BLEND_SUBTRACT) {
            return 2;
        }
        if (src == NEBULA_FACTOR_SRC_ALPHA) {
            return dst == NEBULA_FACTOR_INV_SRC_ALPHA || dst == NEBULA_FACTOR_ONE ? 1 : 0;
        }
        if (src == NEBULA_FACTOR_ONE) {
            return dst == NEBULA_FACTOR_INV_SRC_ALPHA ? 3 : dst == NEBULA_FACTOR_ONE || dst == NEBULA_FACTOR_INV_SRC_COLOR ? 2 : 0;
        }
        return src == NEBULA_FACTOR_ZERO && dst == NEBULA_FACTOR_INV_SRC_COLOR ? 2 : 0;
    }

    // Whether what is drawn later lies over what was drawn before: those draws go farthest first. Added light is the same
    // in any order.
    inline bool isLayered(u8 op, u8 dst) {
        return op == NEBULA_BLEND_ADD && dst == NEBULA_FACTOR_INV_SRC_ALPHA;
    }

    // A display value (0-255) in linear light.
    inline f32 linear(u8 value) {
        const f32 v = value / 255.0f;
        // v^2.2 within 0.001 over the range: v^2 * (v^0.2 by a quadratic).
        return v * v * (0.6445f + v * (0.5365f - 0.1819f * v));
    }
}  // namespace ParticleSubstance
