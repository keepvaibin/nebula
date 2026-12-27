#pragma once

// A snow floor's height field on the GPU in the enhanced and traced looks (W4d): SnowFloor and SnowFloorTile keep their
// own coarse field on the CPU (their depths, 32 to 128 cells a side: what the player's walk and the floor's death read) and
// draw from it in the original look as the console did. The other looks draw from a field of 512 by 512 heights that the
// GPU presses (runtime/src/render/materials/snow_core.hlsli): the floor records each dig and walk as a stamp where it digs
// its own field, and at its draw the stamps are pressed into the field in one or more passes (snow_field.hlsl), each from
// one of two targets of the floor's into the other, the two taking turns. The field then lights the layers as snow
// (snow_surface.hlsl): its own normals, the light scattered through the grains, and glints.
//
// A field starts from the floor's own (the first draw, and after more stamps waited than the floor keeps: a look that draws
// no field never presses them) and settles toward it every pass (the snow the floor lets fall back, the snow its digs push
// aside), so the two never part.

#include <nebula_game_api.h>
#include <nebula_types.h>

#include "Game/Render/LookChoices.hpp"

class GameTexture;

namespace SnowFields {
    inline constexpr u32 cSide = 512;            // snow_core.hlsli kSnowFieldSide
    inline constexpr u32 cStampsAPass = 16;      // kSnowStampsMost
    inline constexpr u32 cStampsKept = 64;       // the stamps a floor keeps for its next draw
    inline constexpr u32 cWalk = 0;              // kSnowStampWalk
    inline constexpr u32 cDig = 1;               // kSnowStampDig
    // A walk's rim most above the floor's field, and the rim of a dig's amount (field units, 20 to a layer).
    inline constexpr f32 cRim = 16.0f;
    // How far the field rises toward the floor's in a pass, field units.
    inline constexpr f32 cRise = 1.0f;
    // A walk longer than this many radii in one step is a jump into the field (a first touch, a warp): a disc at its end.
    inline constexpr f32 cWalkMost = 4.0f;
    // The snow's light (snow_surface.hlsl): the light all about, the cool fill's share of it, the light through thin
    // edges, the glints' strength; the floor's own light where its draw has none of the game's (toward it, world), its
    // strength.
    inline constexpr f32 cSky[3] = {0.42f, 0.46f, 0.55f};
    inline constexpr f32 cFill = 0.6f;
    inline constexpr f32 cThrough = 0.5f;
    inline constexpr f32 cGlint = 0.6f;
    inline constexpr f32 cSun[4] = {0.3f, 1.0f, 0.2f, 0.85f};

    // Whether the look draws the floors from the GPU's field.
    inline bool drawsField(u32 look) {
        return look >= LookChoices::cEnhanced;
    }

    // A stamp as snow_field.hlsl reads it: its ends (the field's coordinates, 0 to 1), then its radius (the same), amount
    // (field units), rim (field units) and kind.
    struct Stamp {
        f32 ends[4];
        f32 shape[4];
    };

    // A walk from `from` to `to` of `radius`, `amount` deep; a disc at `to` when the walk is longer than cWalkMost radii.
    inline Stamp walk(f32 fromX, f32 fromY, f32 toX, f32 toY, f32 radius, f32 amount) {
        const f32 dx = toX - fromX, dy = toY - fromY;
        const bool joined = dx * dx + dy * dy <= cWalkMost * cWalkMost * radius * radius;
        const f32 rim = amount < cRim ? amount : cRim;
        return {{joined ? fromX : toX, joined ? fromY : toY, toX, toY}, {radius, amount, rim, static_cast< f32 >(cWalk)}};
    }
    // A dig (the floor's doErase): a disc at `at` of `radius` taking `amount` at its middle.
    inline Stamp dig(f32 atX, f32 atY, f32 radius, f32 amount) {
        return {{atX, atY, atX, atY}, {radius, amount, 0.0f, static_cast< f32 >(cDig)}};
    }

    // The stamps a floor keeps for its next draw and where its field stands.
    struct Waiting {
        Stamp mStamps[cStampsKept];
        u32 mCount = 0;
        bool mStarted = false;  // the field holds a pass (else the next starts from the floor's)
        u8 mDevice = 0;         // the graphics device it is on (NEBULA_OPTION_DEVICES_REMADE, its low byte)
        u32 mCurrent = 0;       // the target that holds it

        // Another stamp. Past cStampsKept the field starts again from the floor's (which holds every dig) at its next draw.
        void add(const Stamp& rStamp) {
            if (mCount == cStampsKept) {
                mCount = 0;
                mStarted = false;
                return;
            }
            mStamps[mCount++] = rStamp;
        }
        // The passes the next draw takes: one at least (the settling), one more for each cStampsAPass stamps past the first.
        u32 passes() const {
            return mCount == 0 ? 1 : (mCount + cStampsAPass - 1) / cStampsAPass;
        }
    };

    // One pass's constants (snow_field.hlsl MaterialConstants), `pass` of the draw's: the first settles and may start.
    inline u32 passConstants(f32* pOut, const Waiting& rWaiting, u32 pass) {
        const u32 first = pass * cStampsAPass;
        const u32 count = rWaiting.mCount > first ? (rWaiting.mCount - first < cStampsAPass ? rWaiting.mCount - first : cStampsAPass) : 0;
        pOut[0] = pass == 0 && !rWaiting.mStarted ? 1.0f : 0.0f;
        pOut[1] = pass == 0 ? cRise : 0.0f;
        pOut[2] = static_cast< f32 >(count);
        pOut[3] = cRim;
        for (u32 i = 0; i < count; i++) {
            const Stamp& rStamp = rWaiting.mStamps[first + i];
            for (u32 j = 0; j < 4; j++) {
                pOut[4 + i * 8 + j] = rStamp.ends[j];
                pOut[8 + i * 8 + j] = rStamp.shape[j];
            }
        }
        return count;
    }

    // A floor's heights as its texture holds them (NEBULA_TEXTURE_LINEAR_LA8): the height the alpha, which every reader cuts
    // by (color_tex_alpha.hlsl, snow_field.hlsl), the colour white. The tracer reads the same texel as the layer's colour
    // map (rt_walk.h rt_snow_layer).
    inline constexpr u32 cHeightBytes = 2;
    inline void writeHeight(u8* pImage, u32 index, f32 depth) {
        const s32 whole = static_cast< s32 >(depth);
        pImage[index * cHeightBytes] = 255;
        pImage[index * cHeightBytes + 1] = static_cast< u8 >(whole < 0 ? 0 : whole > 255 ? 255 : whole);
    }

    // The two targets a floor keeps and its waiting stamps. The floor's draw is const; the field's turn is the draw's.
    class Field {
    public:
        void init();
        void walk(f32 fromX, f32 fromY, f32 toX, f32 toY, f32 radius, f32 amount) {
            mWaiting.add(SnowFields::walk(fromX, fromY, toX, toY, radius, amount));
        }
        void dig(f32 atX, f32 atY, f32 radius, f32 amount) {
            mWaiting.add(SnowFields::dig(atX, atY, radius, amount));
        }
        // The waiting stamps pressed into the field, settling it toward `pCoarse` (the floor's own field texture: its
        // depths in the alpha): the passes into the targets, then the stamps let go.
        void press(const GameTexture* pCoarse) const;
        // The field as it stands after press.
        const GameTexture* field() const {
            return mTargets[mWaiting.mCurrent];
        }

    private:
        GameTexture* mTargets[2] = {nullptr, nullptr};
        mutable Waiting mWaiting;
    };

    // A layer of a floor's snow as snow_surface.hlsl reads it (MaterialConstants, 32 floats): flat (across, along, up in the
    // world) or a drum (its centre and axis); the layer's colour and threshold; the field's size in world units and its
    // depth's units.
    struct Layer {
        f32 color[4];
        f32 threshold;
        f32 unitsADepth;     // world units a field unit
        f32 extent[2];       // world units across and along the field
        bool drum;
        f32 axisA[3];        // flat: across; a drum: its centre
        f32 axisB[3];        // flat: along; a drum: its axis
        f32 axisC[3];        // flat: up
    };
    inline void layerConstants(f32* pOut, const Layer& rLayer) {
        for (u32 i = 0; i < 32; i++) {
            pOut[i] = 0.0f;
        }
        for (u32 i = 0; i < 4; i++) {
            pOut[i] = rLayer.color[i];
        }
        pOut[4] = rLayer.threshold;
        pOut[5] = rLayer.unitsADepth;
        pOut[6] = rLayer.extent[0] / static_cast< f32 >(cSide);
        pOut[7] = rLayer.extent[1] / static_cast< f32 >(cSide);
        pOut[8] = cSky[0];
        pOut[9] = cSky[1];
        pOut[10] = cSky[2];
        pOut[11] = cFill;
        pOut[12] = cThrough;
        pOut[13] = cGlint;
        pOut[14] = rLayer.drum ? 1.0f : 0.0f;
        pOut[15] = rLayer.extent[0];
        for (u32 i = 0; i < 3; i++) {
            pOut[16 + i] = rLayer.axisA[i];
            pOut[20 + i] = rLayer.axisB[i];
            pOut[24 + i] = rLayer.axisC[i];
            pOut[28 + i] = cSun[i];
        }
        pOut[19] = rLayer.extent[1];
        pOut[31] = cSun[3];
    }
}  // namespace SnowFields
