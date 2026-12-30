#pragma once

#include <cmath>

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

    // MotionSignal::emitterName's hash of an effect: FNV-1a over "effect/" and its name in lower case.
    constexpr u32 hashOf(const char* pName) {
        u32 hash = 2166136261u;
        for (const char* c = "effect/"; *c != '\0'; ++c) {
            hash = (hash ^ static_cast< u8 >(*c)) * 16777619u;
        }
        for (const char* c = pName; *c != '\0'; ++c) {
            hash = (hash ^ static_cast< u8 >(*c >= 'A' && *c <= 'Z' ? *c + ('a' - 'A') : *c)) * 16777619u;
        }
        return hash;
    }

    // The puffs of the galaxy choice in a dome: the launch star's as it forms round the player and shoots, and those of the
    // small galaxies. They are signs on a map in open space. By the dome's dim room light the star's white puff was brown.
    inline bool isGalaxyChoicePuff(u32 effect) {
        constexpr u32 cPuffs[] = {hashOf("SuperSpinDriverAppear00"),   hashOf("SuperSpinDriverAppear01"),
                                  hashOf("SuperSpinDriverShootSmoke00"), hashOf("SuperSpinDriverShootLightInd00"),
                                  hashOf("MiniatureGalaxyNewOpen01"),  hashOf("MiniatureGalaxyUnKnown00")};
        for (const u32 puff : cPuffs) {
            if (puff == effect) {
                return true;
            }
        }
        return false;
    }

    // The substance with none of its light from the place it is in: as painted.
    inline Optics asPainted(Optics optics) {
        optics.mScatter = 0.0f;
        return optics;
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

    // The second light of an area fills what the first leaves dark, from one side: round a whole puff a quarter of it, the
    // mean of a cosine over a ball. It stands for no thing that shines: by its strength alone (Rec. 709's luminance), for
    // by its hue Beach Bowl's (0, 138, 188) made white spray cyan.
    const f32 cFillShare = 0.25f;

    // What an area's three colours give a particle, in linear light: the key light's part and the light from all about.
    // The game adds them as the display shows them (a face square to the key is the ambient and the key together, at most
    // white), so each light is what it adds to the ambient there. Taken to linear light one by one, Beach Bowl's
    // (91, 105, 137) and (150, 135, 92), white together, made its falls' white spray a dark blue.
    inline void lightsOf(const u8 (&rKey)[3], const u8 (&rFill)[3], const u8 (&rAmbient)[3], f32 (&rKeyOut)[3], f32 (&rAboutOut)[3]) {
        const f32 share[3] = {0.2126f, 0.7152f, 0.0722f};
        f32 fill = 0.0f;
        for (u32 c = 0; c < 3; c++) {
            const u32 lit = u32(rAmbient[c]) + rKey[c];
            const u32 filled = u32(rAmbient[c]) + rFill[c];
            rAboutOut[c] = linear(rAmbient[c]);
            rKeyOut[c] = linear(static_cast< u8 >(lit < 255 ? lit : 255)) - rAboutOut[c];
            fill += share[c] * (linear(static_cast< u8 >(filled < 255 ? filled : 255)) - rAboutOut[c]);
        }
        for (u32 c = 0; c < 3; c++) {
            rAboutOut[c] += cFillShare * fill;
        }
    }

    // Smoke, steam and dust are white, and the eye, used to the light of the place, sees them so: they take a quarter of a light's hue, and of its strength
    // the fourth root (a fifth of white is two thirds of it). With all of both Mario's dust was pale blue at the Star Festival, sand brown at Drip Drop and
    // a dark grey in the Observatory. A darker place still gives darker smoke. `seen`: how much of the key light reaches it.
    // Light goes through white smoke and lights its far side: three fifths of the key light count as light from all about, or the snow's puffs at
    // Mario's feet had dark undersides on white snow.
    const f32 cSmokeHue = 0.25f;
    const f32 cSmokeThrough = 0.6f;
    inline bool isWhite(const ParticleSubstanceData* pRow) {
        return pRow != nullptr && (pRow->mSubstance == Kind_Smoke || pRow->mSubstance == Kind_Steam || pRow->mSubstance == Kind_Dust);
    }
    inline f32 brightOf(const f32 (&rLight)[3]) {
        return 0.2126f * rLight[0] + 0.7152f * rLight[1] + 0.0722f * rLight[2];
    }
    inline void whiten(f32 (&rKey)[3], f32 (&rAbout)[3], f32 seen) {
        const f32 key = brightOf(rKey);
        const f32 about = brightOf(rAbout);
        const f32 all = about + key * seen;
        const f32 lift = all > 0.001f && all < 1.0f ? std::sqrt(std::sqrt(all)) / all : 1.0f;
        for (u32 c = 0; c < 3; c++) {
            rKey[c] = lift * (key + cSmokeHue * (rKey[c] - key));
            rAbout[c] = lift * (about + cSmokeHue * (rAbout[c] - about)) + cSmokeThrough * seen * rKey[c];
            rKey[c] *= 1.0f - cSmokeThrough;
        }
    }
}  // namespace ParticleSubstance
