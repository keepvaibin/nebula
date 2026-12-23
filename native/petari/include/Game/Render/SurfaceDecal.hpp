#pragma once

// Prints pressed into the scene's surfaces in the enhanced and traced looks (W4d). The original look draws FootPrint's
// prints as the console did: a black quad of its texture over the ground, faded as it melts. The others record each print
// as a decal (NebulaSurfaceDecal) that the picture puts on the ground before any light reaches it: the colour a little
// darker, the roughness lower (packed snow, pressed sand), the normal tilted along the dent's walls, so the sun and the
// sky light the print as a dent (runtime/shaders/pbr/surface_decal_core.hlsli).

#include <nebula_frame_list.h>
#include <nebula_geometry.hpp>
#include <nebula_types.h>

#include "Game/Render/LookChoices.hpp"
#include "Game/Util/RtSignals.h"

namespace SurfaceDecals {
    // A print's look: the colour's share taken at its floor, the roughness added there, the dent's depth in units.
    inline constexpr f32 cPrintDarken = 0.6f;
    inline constexpr f32 cPrintRoughness = -0.35f;
    inline constexpr f32 cPrintDepth = 3.0f;
    // The box's half depth, units: it reaches this far over the print's place, and three times as far under it (the drawn
    // ground lies under the place the game gives; surface_decal_core.hlsli kPbrDecalBelow).
    inline constexpr f32 cPrintReach = 12.0f;

    // Whether the look records the prints as decals (and draws none of their quads): only while the host's picture takes
    // them (`takes`: RtSignals.h NEBULA_PICTURE_TAKES_* bits, GameLightSignal::pictureTakes). Until it does, the game
    // draws its own quads in every look, so no look loses its footprints.
    inline bool drawsDecals(u32 look, u32 takes) {
        return look >= LookChoices::cEnhanced && (takes & NEBULA_PICTURE_TAKES_DECALS) != 0u;
    }

    // One row of the eye space's map to the unit box: `axis` and `centre` in the eye's space, `half` the box's half size.
    inline void row(f32 out[4], const Vec3f& rAxis, const Vec3f& rCentre, f32 half) {
        const f32 size = rAxis.dot(rAxis) * half;
        const f32 k = size > 0.0f ? 1.0f / size : 0.0f;
        out[0] = rAxis.x * k;
        out[1] = rAxis.y * k;
        out[2] = rAxis.z * k;
        out[3] = -rAxis.dot(rCentre) * k;
    }

    // A point and a direction of the world in the eye's space of `view` (the game's camera, MR::getCameraViewMtx).
    inline Vec3f eyePoint(const f32 (*pView)[4], const Vec3f& rPoint) {
        return Vec3f(pView[0][0] * rPoint.x + pView[0][1] * rPoint.y + pView[0][2] * rPoint.z + pView[0][3],
                     pView[1][0] * rPoint.x + pView[1][1] * rPoint.y + pView[1][2] * rPoint.z + pView[1][3],
                     pView[2][0] * rPoint.x + pView[2][1] * rPoint.y + pView[2][2] * rPoint.z + pView[2][3]);
    }
    inline Vec3f eyeWay(const f32 (*pView)[4], const Vec3f& rWay) {
        return Vec3f(pView[0][0] * rWay.x + pView[0][1] * rWay.y + pView[0][2] * rWay.z, pView[1][0] * rWay.x + pView[1][1] * rWay.y + pView[1][2] * rWay.z,
                     pView[2][0] * rWay.x + pView[2][1] * rWay.y + pView[2][2] * rWay.z);
    }

    // FootPrint's print as a decal: its place on the ground, the ground's normal, the way its toe points (the quad's up),
    // its half sizes across and along (the quad's: FootPrint mHeight and mWidth), mirrored for the other foot, its strength
    // (the share of its time left). False where the normal and the toe's way make no frame.
    inline bool footprint(NebulaSurfaceDecal* pOut, const f32 (*pView)[4], const Vec3f& rCentre, const Vec3f& rNormal, const Vec3f& rToe, f32 halfAcross,
                          f32 halfAlong, bool flipX, f32 strength) {
        // As DirectDraw's drawTexture3D frames the quad: across is the normal by the up, along is across by the normal.
        Vec3f across = rNormal.cross(rToe);
        Vec3f out = rNormal;
        const f32 acrossSize = across.dot(across), outSize = out.dot(out);
        if (!(acrossSize > 0.0f) || !(outSize > 0.0f) || !(halfAcross > 0.0f) || !(halfAlong > 0.0f)) {
            return false;
        }
        across = across * (1.0f / __builtin_sqrtf(acrossSize));
        out = out * (1.0f / __builtin_sqrtf(outSize));
        Vec3f along = across.cross(out);
        if (flipX) {
            across = across * -1.0f;
        }
        const Vec3f centre = eyePoint(pView, rCentre);
        row(pOut->to_box[0], eyeWay(pView, across), centre, halfAcross);
        row(pOut->to_box[1], eyeWay(pView, along), centre, halfAlong);
        row(pOut->to_box[2], eyeWay(pView, out), centre, cPrintReach);
        pOut->look[0] = cPrintDarken;
        pOut->look[1] = cPrintRoughness;
        pOut->look[2] = cPrintDepth;
        pOut->look[3] = strength < 0.0f ? 0.0f : strength > 1.0f ? 1.0f : strength;
        return true;
    }
}  // namespace SurfaceDecals
