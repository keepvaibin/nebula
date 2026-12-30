// What a particle takes from its area's lights (ParticleSubstance::lightsOf) and gives back toward the eye
// (particle_shapes.hlsl particle_light, its sum written out here): white spray is white under every stage's day light,
// and a light of one colour still tints it. The lights taken to linear light one by one, as they once were, and a puff
// that scatters its light only once, are refused.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "Game/Particle/ParticleSubstance.hpp"

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    struct Area {
        const char* name;
        u8 key[3], fill[3], ambient[3];
    };

    // The Strong lights of LightData.bcsv for the areas the falls stand in.
    const Area cAreas[] = {
        {"Beach Bowl", {150, 135, 92}, {0, 138, 188}, {91, 105, 137}},
        {"the cold twin falls", {150, 150, 128}, {40, 60, 90}, {64, 75, 85}},
        {"Honeyhive", {227, 203, 141}, {124, 148, 137}, {40, 40, 70}},
    };

    struct Colour {
        float r, g, b;
        float least() const { return std::min(r, std::min(g, b)); }
        float most() const { return std::max(r, std::max(g, b)); }
    };

    // A white puff's face toward a key light behind the eye, as the display shows it: steam's g, `many` its light
    // scattered many times over.
    Colour shown(const f32 (&rKey)[3], const f32 (&rAbout)[3], float many) {
        const float g = 0.7f;
        const float once = (1.0f - g * g) / std::pow(1.0f + g * g + 2.0f * g, 1.5f);
        const float phase = once + (1.0f - once) * many;
        const auto at = [&](int c) { return std::pow(std::min(rAbout[c] + rKey[c] * phase, 1.0f), 1.0f / 2.2f); };
        return {at(0), at(1), at(2)};
    }
}  // namespace

int main() {
    const float cManyTimes = 0.75f;  // PARTICLE_MANY_TIMES
    for (const Area& rArea : cAreas) {
        f32 key[3], about[3];
        ParticleSubstance::lightsOf(rArea.key, rArea.fill, rArea.ambient, key, about);
        const Colour c = shown(key, about, cManyTimes);
        printf("%s: (%.2f, %.2f, %.2f)\n", rArea.name, c.r, c.g, c.b);
        expect(c.least() > 0.75f && c.least() > 0.85f * c.most(), "white spray is white");
        expect(c.r > 0.93f * c.b, "the fill light's blue leaves no cyan on it");
        // Planted: the lights to linear light one by one, and a puff that scatters once.
        f32 keyAlone[3], aboutAlone[3];
        for (int k = 0; k < 3; k++) {
            keyAlone[k] = ParticleSubstance::linear(rArea.key[k]);
            aboutAlone[k] = ParticleSubstance::linear(rArea.ambient[k]) + 0.5f * ParticleSubstance::linear(rArea.fill[k]);
        }
        const Colour old = shown(keyAlone, aboutAlone, 0.0f);
        expect(!(old.least() > 0.75f && old.least() > 0.85f * old.most()), "the planted dark blue spray is refused");
        expect(shown(key, about, 0.0f).least() < 0.75f, "a puff that scatters once is refused");
    }
    // A red light alone: red; no light: none; and no light adds past white.
    f32 key[3], about[3];
    ParticleSubstance::lightsOf({200, 0, 0}, {0, 0, 0}, {20, 20, 20}, key, about);
    expect(key[0] > 0.5f && key[1] == 0.0f && key[2] == 0.0f, "a red light gives red");
    ParticleSubstance::lightsOf({255, 255, 255}, {255, 255, 255}, {255, 255, 255}, key, about);
    expect(key[0] == 0.0f && std::fabs(about[0] - 1.0f) < 0.002f, "an ambient of white leaves no more to add");
    ParticleSubstance::lightsOf({0, 0, 0}, {0, 0, 0}, {0, 0, 0}, key, about);
    expect(key[0] == 0.0f && about[0] == 0.0f, "no light gives none");
    ParticleSubstance::lightsOf({0, 0, 0}, {0, 138, 188}, {91, 91, 91}, key, about);
    expect(about[0] == about[1] && about[1] == about[2] && about[0] > ParticleSubstance::linear(91), "a blue fill light adds strength, not its hue");
    // White dust is white by a blue night and by a grey hall, in the key light and out of it, and darker where it is darker. Planted: the light as it was found.
    float last = 0.0f;
    for (int place = 0; place < 4; place++) {
        const float seen = place % 2 != 0 ? 1.0f : 0.0f;
        if (place < 2) {
            ParticleSubstance::lightsOf({60, 60, 60}, {0, 0, 0}, {90, 90, 90}, key, about);
        } else {
            ParticleSubstance::lightsOf({60, 90, 130}, {0, 0, 0}, {40, 100, 150}, key, about);
        }
        const auto white = [&] {
            const float all[3] = {about[0] + seen * key[0], about[1] + seen * key[1], about[2] + seen * key[2]};
            return std::min({all[0], all[1], all[2]}) > 0.45f && std::max({all[0], all[1], all[2]}) < 1.1f && all[0] > 0.5f * all[2];
        };
        // Its side away from the light: well over half as light as the side in it, or it stands on snow as a dark ball.
        const auto soft = [&] { return ParticleSubstance::brightOf(about) > 0.6f * (ParticleSubstance::brightOf(about) + seen * ParticleSubstance::brightOf(key)); };
        expect(!white(), "the planted dyed or dark dust is refused");
        expect(seen == 0.0f || !soft(), "the planted dark underside is refused");
        ParticleSubstance::whiten(key, about, seen);
        expect(white(), "white dust is white");
        expect(soft(), "white dust has no dark underside");
        const float all = ParticleSubstance::brightOf(about) + seen * ParticleSubstance::brightOf(key);
        expect(place % 2 == 0 || all > last, "it is lighter in the key light than out of it");
        last = all;
    }
    // The galaxy choice's puffs keep their paint: the launch star's white puff was brown by the dome's room light. Mario's
    // own dust there takes the light of the place.
    {
        const ParticleSubstanceData dust = {0, 0, ParticleSubstance::Kind_Dust, 0};
        const auto shared = [&](const char* pName) {
            const ParticleSubstance::Optics optics = ParticleSubstance::opticsOf(&dust);
            return ParticleSubstance::isGalaxyChoicePuff(ParticleSubstance::hashOf(pName)) ? ParticleSubstance::asPainted(optics).mScatter : optics.mScatter;
        };
        expect(shared("SuperSpinDriverAppear00") == 0.0f && shared("superspindriverappear01") == 0.0f && shared("MiniatureGalaxyUnKnown00") == 0.0f,
               "the galaxy choice's puffs are as painted");
        expect(shared("MarioRunSmoke00") == 1.0f && shared("AstroDomeEntranceAppear01") == 1.0f, "other dust is lit where it is");
    }
    if (sFailures == 0) {
        printf("PASS\n");
    }
    return sFailures == 0 ? 0 : 1;
}
