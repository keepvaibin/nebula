#pragma once

// How a part of a mod's Mii head is shown (svc.mii 1.2): the values a mod may give and what a draw makes of them.
// MiiHead.cpp draws by it, LumaMii.cpp takes the values, native/tests/mii_part_look_tests.cpp runs it (header only).

#include <cmath>

namespace Mii {
    struct PartLook {
        bool visible = true;
        float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // rgb the colour, a the part's opacity
        float tintMix = 0.0f;                      // 0 the part's colour times the tint, 1 the tint alone
        float emissive[3] = {0.0f, 0.0f, 0.0f};    // added after the light
    };

    enum PartShown { PartHidden, PartSolid, PartFaded };

    inline bool inUnit(float value) {
        return value >= 0.0f && value <= 1.0f;  // false for NaN
    }

    // The values set_part_look takes: tint, opacity and mix in 0..1, emissive finite and not negative.
    inline bool lookValid(const PartLook& rLook) {
        for (const float value : rLook.tint) {
            if (!inUnit(value)) {
                return false;
            }
        }
        for (const float value : rLook.emissive) {
            if (!(value >= 0.0f) || !std::isfinite(value)) {
                return false;
            }
        }
        return inUnit(rLook.tintMix);
    }

    // A part's opacity under its head's.
    inline float partAlpha(const PartLook& rLook, float headOpacity) {
        return rLook.visible ? headOpacity * rLook.tint[3] : 0.0f;
    }

    inline PartShown partShown(float alpha) {
        return !(alpha > 0.0f) ? PartHidden : alpha < 0.999f ? PartFaded : PartSolid;
    }

    // mii_face.hlsl MaterialConstants rows 5 and 6 (tint_rgba, tint_extra): a part that is not faded draws at alpha 1.
    inline void lookConstants(const PartLook& rLook, float headOpacity, float out[8]) {
        const float alpha = partAlpha(rLook, headOpacity);
        for (unsigned c = 0; c < 3; ++c) {
            out[c] = rLook.tint[c];
            out[4 + c] = rLook.emissive[c];
        }
        out[3] = partShown(alpha) == PartFaded ? alpha : 1.0f;
        out[7] = rLook.tintMix;
    }
}  // namespace Mii
