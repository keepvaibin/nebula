#pragma once

// What the screen effects ask of the enhanced and traced pictures' lens (runtime/shaders/pbr/hdr_lens.hlsli) in place of
// the copies of the frame the original look draws them with: the effects' draw code writes this step's record, the frame
// list carries it to the host (NebulaScreenLens, nebula_screen_lens_record.h), and the picture takes the effects from its own
// light and depth. Header only, so native/tests holds each decision and each number to what the console drew.
//
// The original look (NEBULA_OPTION_LOOK 0) keeps every effect exactly as the console drew it, copies and all. The others
// leave an effect to the picture's lens only while the host's picture takes the record (RtSignals.h
// NEBULA_PICTURE_TAKES_LENS, GameLightSignal::pictureTakes): until it does, the game draws its own, so no look loses one.

#include <nebula_types.h>

#include <nebula_screen_lens_record.h>

#include "Game/Util/RtSignals.h"

namespace ScreenLens {
    // ---- Which effects the game draws itself, by the look and what the host's picture takes (`takes`:
    // NEBULA_PICTURE_TAKES_* bits). One word each, so that each effect's draw code asks its own question.
    inline bool drawsOwn(u32 look, u32 takes) {
        return look == 0u || (takes & NEBULA_PICTURE_TAKES_LENS) == 0u;
    }
    inline bool depthOfFieldCopies(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool fullScreenBlurCopies(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool screenBlurCopies(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool lensFlareCopies(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool heatHazeBoard(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool cometOverlay(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    inline bool fallOutFieldMask(u32 look, u32 takes) {
        return drawsOwn(look, takes);
    }
    // The player's wall shade (MarioActorDraw.cpp) stands in for the light a wall loses beside him: drawn unless the picture
    // darkens the wall itself, the traced light always, the enhanced look where its ambient occlusion runs.
    inline bool drawsWallShade(u32 look, u32 takes) {
        return look == 0u || (look == 1u && (takes & NEBULA_PICTURE_TAKES_OCCLUSION) == 0u);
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

    // ---- VolumeModelDrawer's beams.
    // Its stencil volumes: wherever the game draws its own effects (drawsOwn: the original look, and any look whose picture
    // does not take the lens), and the traced look's for a lamp's beam that shines down (the tracer traces it, its draws
    // giving way: rt_glue.cpp rt_light_volumes). Else the lens lights it. Routed by the look alone, an enhanced picture that
    // did not take the lens drew the beam by neither (W5/P0-4).
    inline bool beamStencil(u32 look, bool across, u32 takes) {
        return drawsOwn(look, takes) || (look == 2u && !across);
    }

    // A beam's shape in its model's units: from `origin` along the model's axis `axis` (0 x, 1 y, 2 z) by `sign`, `length`
    // long; its radius `radiusFrom` at the origin's end and `radiusTo` at the far one.
    struct BeamShape {
        f32 origin[3];
        u32 axis;
        f32 sign;
        f32 length;
        f32 radiusFrom;
        f32 radiusTo;
    };
    // Its axis the longest side of its model's bounds; its lamp's end the one nearer the model's origin (as
    // rt_light_volumes takes it), at the middle of the other two sides. Radii none yet (beamRadii). False: bounds of nothing.
    inline bool beamFrame(const f32* least, const f32* most, BeamShape& rOut) {
        u32 axis = 0;
        for (u32 c = 1; c < 3u; c++) {
            axis = most[c] - least[c] > most[axis] - least[axis] ? c : axis;
        }
        const f32 length = most[axis] - least[axis];
        if (!(length > 0.0f)) {
            return false;
        }
        const f32 toMost = most[axis] < 0.0f ? -most[axis] : most[axis];
        const f32 toLeast = least[axis] < 0.0f ? -least[axis] : least[axis];
        const bool fromMost = toMost < toLeast;
        for (u32 c = 0; c < 3u; c++) {
            rOut.origin[c] = 0.5f * (least[c] + most[c]);
        }
        rOut.origin[axis] = fromMost ? most[axis] : least[axis];
        rOut.axis = axis;
        rOut.sign = fromMost ? -1.0f : 1.0f;
        rOut.length = length;
        rOut.radiusFrom = 0.0f;
        rOut.radiusTo = 0.0f;
        return true;
    }
    // Its radii from its vertices (`count` places, three floats each): the farthest from the axis of those at either end
    // (within a hundredth of its length): a cut cone's or a cylinder's rims, a cone's apex none.
    inline void beamRadii(const f32* pPositions, u32 count, BeamShape& rShape) {
        const u32 a1 = (rShape.axis + 1u) % 3u, a2 = (rShape.axis + 2u) % 3u;
        const f32 band = 0.01f * rShape.length;
        for (u32 i = 0; i < count; i++) {
            const f32* v = pPositions + 3u * i;
            const f32 along = (v[rShape.axis] - rShape.origin[rShape.axis]) * rShape.sign;
            const f32 x = v[a1] - rShape.origin[a1], z = v[a2] - rShape.origin[a2];
            const f32 radial = __builtin_sqrtf(x * x + z * z);
            if (along <= band) {
                rShape.radiusFrom = radial > rShape.radiusFrom ? radial : rShape.radiusFrom;
            }
            if (along >= rShape.length - band) {
                rShape.radiusTo = radial > rShape.radiusTo ? radial : rShape.radiusTo;
            }
        }
    }
    // A beam runs across where its way (the model's axis through its matrix `mtx`, model to world rows) falls less than
    // 30 degrees under level by `up` (the player's up), as rt_light_volumes sorts them; with no up, it shines down.
    inline bool beamAcross(const BeamShape& rShape, const f32 (*mtx)[4], const f32* up) {
        f32 way[3];
        f32 wayLength = 0.0f, upLength = 0.0f, rise = 0.0f;
        for (u32 r = 0; r < 3u; r++) {
            way[r] = mtx[r][rShape.axis] * rShape.sign;
            wayLength += way[r] * way[r];
            upLength += up[r] * up[r];
            rise += way[r] * up[r];
        }
        if (!(wayLength > 0.0f) || !(upLength > 0.0f)) {
            return false;
        }
        return -rise / __builtin_sqrtf(wayLength * upLength) < 0.5f;
    }
    // A beam into the record: `eyeToWorld` the camera's inverse view (rows, 3 x 4), `mtx` its model's matrix (rows, model to
    // world), its colour (the game's bytes, the alpha as its glow takes it). The rows the record keeps take the eye's
    // space to the beam's own units: the model's, turned so its y runs along the beam from the lamp's end. False: no
    // room, or a matrix of no volume.
    inline bool addBeam(NebulaScreenLens& rRecord, const f32 (*eyeToWorld)[4], const f32 (*mtx)[4], const BeamShape& rShape, u8 r, u8 g, u8 b, u8 a) {
        if (rRecord.beam_count >= NEBULA_SCREEN_LENS_BEAMS) {
            return false;
        }
        // The model's matrix inverted: the adjugate of its 3 x 3 over its determinant, the place taken back.
        const f32 (*m)[4] = mtx;
        const f32 det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                        m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        if (!(det > 1e-12f || det < -1e-12f)) {
            return false;
        }
        const f32 over = 1.0f / det;
        f32 inv[3][4];
        inv[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * over;
        inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * over;
        inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * over;
        inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * over;
        inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * over;
        inv[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * over;
        inv[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * over;
        inv[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * over;
        inv[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * over;
        for (u32 i = 0; i < 3u; i++) {
            inv[i][3] = -(inv[i][0] * m[0][3] + inv[i][1] * m[1][3] + inv[i][2] * m[2][3]);
        }
        // The eye's space to the model's.
        f32 toModel[3][4];
        for (u32 i = 0; i < 3u; i++) {
            for (u32 j = 0; j < 4u; j++) {
                f32 v = 0.0f;
                for (u32 k = 0; k < 3u; k++) {
                    v += inv[i][k] * eyeToWorld[k][j];
                }
                toModel[i][j] = v + (j == 3u ? inv[i][3] : 0.0f);
            }
        }
        // The model's to the beam's: x and z the other two axes from its origin, y along it.
        const u32 a1 = (rShape.axis + 1u) % 3u, a2 = (rShape.axis + 2u) % 3u;
        NebulaLensBeam& rBeam = rRecord.beams[rRecord.beam_count];
        for (u32 j = 0; j < 4u; j++) {
            rBeam.rows[0][j] = toModel[a1][j] - (j == 3u ? rShape.origin[a1] : 0.0f);
            rBeam.rows[1][j] = (toModel[rShape.axis][j] - (j == 3u ? rShape.origin[rShape.axis] : 0.0f)) * rShape.sign;
            rBeam.rows[2][j] = toModel[a2][j] - (j == 3u ? rShape.origin[a2] : 0.0f);
        }
        f32 least = 1e30f;
        for (u32 c = 0; c < 3u; c++) {
            const f32 s = __builtin_sqrtf(m[0][c] * m[0][c] + m[1][c] * m[1][c] + m[2][c] * m[2][c]);
            least = s < least ? s : least;
        }
        rBeam.radius_from = rShape.radiusFrom;
        rBeam.radius_to = rShape.radiusTo;
        rBeam.height = rShape.length;
        rBeam.least_scale = least;
        rBeam.colour[0] = r / 255.0f;
        rBeam.colour[1] = g / 255.0f;
        rBeam.colour[2] = b / 255.0f;
        rBeam.colour[3] = a / 255.0f;
        rRecord.beam_count++;
        return true;
    }
}  // namespace ScreenLens
