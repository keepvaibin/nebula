#pragma once

// What the screen effects ask of the enhanced and traced pictures' lens (runtime/shaders/pbr/hdr_lens.hlsli) in place of
// the copies of the frame the original look draws them with: the effects' draw code writes this step's record, the frame
// list carries it to the host (NebulaScreenLens, screen_lens_record.h), and the picture takes the effects from its own
// light and depth. Header only, so native/tests holds each decision and each number to what the console drew.
//
// The original look (NEBULA_OPTION_LOOK 0) keeps every effect exactly as the console drew it, copies and all; the others
// draw none of them and take no copy of the frame.

#include <nebula_types.h>

#include "../../../../../runtime/include/galaxy/render/pbr/screen_lens_record.h"

namespace ScreenLens {
    // ---- Which effects the look draws itself. One word each, so that each effect's draw code asks its own question.
    inline bool depthOfFieldCopies(u32 look) {
        return look == 0u;
    }
    inline bool fullScreenBlurCopies(u32 look) {
        return look == 0u;
    }
    inline bool screenBlurCopies(u32 look) {
        return look == 0u;
    }
    inline bool lensFlareCopies(u32 look) {
        return look == 0u;
    }
    inline bool heatHazeBoard(u32 look) {
        return look == 0u;
    }
    inline bool cometOverlay(u32 look) {
        return look == 0u;
    }
    inline bool fallOutFieldMask(u32 look) {
        return look == 0u;
    }

    // This step's record: zeroed after the frame list takes it. Constant-initialised (the game module has no statics
    // made at run time).
    inline NebulaScreenLens gRecord = {};
    inline NebulaScreenLens& record() {
        return gRecord;
    }
    inline void clear(NebulaScreenLens& rRecord) {
        rRecord = NebulaScreenLens{};
    }

    // The eye's distance of a depth the console read (0 nearest, 1 farthest) through a perspective view of `nearZ` and
    // `farZ`: depth = far (z - near) / (z (far - near)).
    inline f32 eyeDistance(f32 depth, f32 nearZ, f32 farZ) {
        const f32 d = depth < 0.0f ? 0.0f : (depth > 1.0f ? 1.0f : depth);
        return farZ * nearZ / (farZ - d * (farZ - nearZ));
    }

    // ---- DepthOfFieldBlur. The console read the depth to a byte and blurred from none at byte 128 + near / 2 to all at
    // 128 + far / 2; the lens focuses at the first as a distance and is whole at the second. Its blur at full strength
    // (the quarter picture and the blur over it) spread about 0.012 of the picture's height; `strength` is the effect's
    // intensity times its fade. A ramp the other way round (far below near) blurs behind the nearer of the two.
    inline void focus(NebulaScreenLens& rRecord, f32 strength, s32 nearByte, s32 farByte, f32 nearZ, f32 farZ) {
        const f32 a = eyeDistance((128.0f + static_cast< f32 >(nearByte) * 0.5f) / 255.0f, nearZ, farZ);
        const f32 b = eyeDistance((128.0f + static_cast< f32 >(farByte) * 0.5f) / 255.0f, nearZ, farZ);
        const f32 most = 0.012f * (strength < 0.0f ? 0.0f : strength);
        if (most <= rRecord.focus_most) {
            return;
        }
        rRecord.focus_near = a < b ? a : b;
        rRecord.focus_far = a < b ? b : a;
        rRecord.focus_most = most;
    }

    // ---- MR::drawFullScreenBlur: the screen grown by `grow` and last frame's blur by `trailGrow` (each of the 4:3
    // frame's half height, NebulaFrameClock::cLayoutWidth across), at their alphas. A layer grown by a share s about the
    // middle shows each pixel the light s / (1 + s) of its way nearer the middle; the trail's alpha is what each frame's
    // blur keeps of the one before.
    inline void sweep(NebulaScreenLens& rRecord, f32 grow, f32 trailGrow, u8 alpha, u8 trailAlpha, f32 layoutWidth) {
        const f32 most = grow > trailGrow ? grow : trailGrow;
        const f32 share = most > 0.0f ? most * 2.0f / layoutWidth : 0.0f;
        const f32 length = share / (1.0f + share);
        const f32 keep = static_cast< f32 >(alpha > trailAlpha ? alpha : trailAlpha) / 255.0f;
        if (length <= 0.0f || keep <= 0.0f) {
            return;
        }
        rRecord.sweep_centre[0] = 0.0f;
        rRecord.sweep_centre[1] = 0.0f;
        rRecord.sweep_length = length > rRecord.sweep_length ? length : rRecord.sweep_length;
        rRecord.sweep_keep = keep > rRecord.sweep_keep ? keep : rRecord.sweep_keep;
        rRecord.sweep_beyond = 0.0f;  // the whole picture
    }

    // ---- ScreenBlurEffect: last frame's picture at `alpha` over what lies beyond the console's 240 of 255 (its 8-bit
    // capture rounded from 240.5): the trail of the far scene. As a sweep, a short one that keeps `alpha`.
    inline void trail(NebulaScreenLens& rRecord, f32 alpha, f32 nearZ, f32 farZ) {
        const f32 keep = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
        if (keep <= 0.0f) {
            return;
        }
        const f32 beyond = eyeDistance(240.5f / 255.0f, nearZ, farZ);
        const bool whole = rRecord.sweep_length > 0.0f && rRecord.sweep_beyond <= 0.0f;  // a full-screen blur this step
        const f32 length = 0.03f * keep;
        rRecord.sweep_beyond = whole ? 0.0f : (rRecord.sweep_length > 0.0f && rRecord.sweep_beyond < beyond ? rRecord.sweep_beyond : beyond);
        rRecord.sweep_length = length > rRecord.sweep_length ? length : rRecord.sweep_length;
        rRecord.sweep_keep = keep > rRecord.sweep_keep ? keep : rRecord.sweep_keep;
    }

    // ---- HeatHazeEffect: the board `distance` before the camera, whose indirect texture moved the frame behind it by
    // about three thousandths of the picture's height.
    inline void haze(NebulaScreenLens& rRecord, f32 distance) {
        rRecord.haze_strength = 0.003f;
        rRecord.haze_near = distance;
    }

    // ---- LensFlare: the strongest of the flare's models as it is shown (its strength by the place times its fade).
    inline void flare(NebulaScreenLens& rRecord, f32 strength) {
        const f32 s = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);
        rRecord.flare = s > rRecord.flare ? s : rRecord.flare;
    }

    // ---- GalaxyCometScreenFilter: the comet's colour over the picture (MR::getCometNameIdFromString: Red, Ghost, Dark,
    // Quick, Purple) as a grade on the linear light, its hue at each pixel's own luminance.
    inline constexpr f32 cCometTints[5][3] = {
        {1.0f, 0.42f, 0.36f},   // Red: the fast foe
        {0.72f, 0.78f, 1.0f},   // Ghost: the cosmic racer
        {0.86f, 0.38f, 0.56f},  // Dark: the daredevil
        {0.42f, 0.76f, 1.0f},   // Quick: the speedy
        {0.74f, 0.44f, 1.0f},   // Purple: the purple coins
    };
    inline bool comet(NebulaScreenLens& rRecord, s32 cometId) {
        const auto& cTints = cCometTints;
        if (cometId < 0 || cometId >= 5) {
            return false;
        }
        rRecord.grade_tint[0] = cTints[cometId][0];
        rRecord.grade_tint[1] = cTints[cometId][1];
        rRecord.grade_tint[2] = cTints[cometId][2];
        rRecord.grade_share = 0.25f;
        return true;
    }

    // ---- FallOutFieldDraw: the fill by the volumes, the glow of its edge colour.
    inline void field(NebulaScreenLens& rRecord, bool fillInside, u8 r, u8 g, u8 b, u8 a, f32 width) {
        rRecord.field_inside = fillInside ? 1u : 0u;
        rRecord.field_edge[0] = static_cast< f32 >(r) / 255.0f;
        rRecord.field_edge[1] = static_cast< f32 >(g) / 255.0f;
        rRecord.field_edge[2] = static_cast< f32 >(b) / 255.0f;
        rRecord.field_edge[3] = static_cast< f32 >(a) / 255.0f;
        rRecord.field_width = width;
    }
    // A volume: `eyeToWorld` the camera's inverse view (rows, 3 x 4), `worldToPlace` the inverse of the volume's matrix
    // (rows), `scale` its scale. The rows the record keeps take the eye's space to the shape's own units, as
    // ClipAreaShape::isInArea does: the place's inverse, then each axis over its scale. False: no room, or a scale of
    // nothing (which the game's test takes as outside).
    inline bool addShape(NebulaScreenLens& rRecord, u32 kind, const f32 (*eyeToWorld)[4], const f32 (*worldToPlace)[4], const f32* scale, f32 radius,
                         f32 height) {
        if (rRecord.field_count >= NEBULA_SCREEN_LENS_SHAPES) {
            return false;
        }
        for (u32 i = 0; i < 3u; i++) {
            const f32 s = scale[i] < 0.0f ? -scale[i] : scale[i];
            if (s < 1e-6f) {
                return false;
            }
        }
        NebulaLensShape& rShape = rRecord.field_shapes[rRecord.field_count];
        f32 least = 1e30f;
        for (u32 i = 0; i < 3u; i++) {
            const f32 over = 1.0f / scale[i];
            for (u32 j = 0; j < 4u; j++) {
                f32 v = 0.0f;
                for (u32 k = 0; k < 3u; k++) {
                    v += worldToPlace[i][k] * eyeToWorld[k][j];
                }
                rShape.rows[i][j] = (v + (j == 3u ? worldToPlace[i][3] : 0.0f)) * over;
            }
            const f32 s = scale[i] < 0.0f ? -scale[i] : scale[i];
            least = s < least ? s : least;
        }
        rShape.radius = radius;
        rShape.height = height;
        rShape.least_scale = least;
        rShape.kind = kind;
        rRecord.field_count++;
        return true;
    }
}  // namespace ScreenLens
