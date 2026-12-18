// The screen effects' hand-over to the enhanced and traced pictures' lens (Game/Screen/ScreenLens.hpp): the original look
// draws every effect as the console did, copies and all, and the others draw none of them and copy nothing; each number
// the record carries is what the console's effect drew, turned into the lens's terms.
#include "Game/Screen/ScreenLens.hpp"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}
bool near(f32 a, f32 b, f32 off) {
    return std::fabs(a - b) <= off;
}
}  // namespace

// VolumeModelDrawer's beams (ScreenLens.hpp): the stencil by the look, the beam's frame and radii from its model, which
// way it runs, and the record's rows taking the eye's space to the beam's own units.
void beams() {
    const u32 lens = NEBULA_PICTURE_TAKES_LENS;
    expect(ScreenLens::beamStencil(0u, false, 0u) && ScreenLens::beamStencil(0u, true, lens), "beams: the original look draws its stencil volumes");
    expect(!ScreenLens::beamStencil(1u, false, lens) && !ScreenLens::beamStencil(1u, true, lens), "beams: an enhanced picture that takes the lens lights them in it");
    expect(ScreenLens::beamStencil(2u, false, lens) && !ScreenLens::beamStencil(2u, true, lens), "beams: the traced look traces one that shines down, lights one across in the lens");
    // W5/P0-4: a picture that takes no lens (every renderer's today: rt_glue.cpp tell_game) has the game draw the beam.
    expect(ScreenLens::beamStencil(1u, false, 0u) && ScreenLens::beamStencil(1u, true, NEBULA_PICTURE_TAKES_DECALS), "beams: no lens taken, the enhanced look draws them");
    expect(ScreenLens::beamStencil(2u, true, 0u), "beams: no lens taken, the traced look draws one across");
    // The wall shade (MarioActorDraw.cpp): drawn unless the picture darkens the wall itself.
    expect(ScreenLens::drawsWallShade(0u, NEBULA_PICTURE_TAKES_OCCLUSION) && ScreenLens::drawsWallShade(1u, 0u), "wall shade: the original look, and an enhanced one without occlusion");
    expect(!ScreenLens::drawsWallShade(1u, NEBULA_PICTURE_TAKES_OCCLUSION) && !ScreenLens::drawsWallShade(2u, 0u), "wall shade: not under occlusion or the traced light");
    // A cut cone along y from 0 (radius 10) to 100 (radius 30), with a ring at its middle.
    float positions[3 * 24];
    for (int i = 0; i < 24; i++) {
        const int ring = i / 8;
        const float a = 6.2831853f * static_cast<float>(i % 8) / 8.0f;
        const float y = 50.0f * static_cast<float>(ring), r = 10.0f + 10.0f * static_cast<float>(ring);
        positions[3 * i] = 5.0f + r * std::cos(a);
        positions[3 * i + 1] = y;
        positions[3 * i + 2] = -2.0f + r * std::sin(a);
    }
    const float least[3] = {-25.0f, 0.0f, -32.0f}, most[3] = {35.0f, 100.0f, 28.0f};
    ScreenLens::BeamShape shape;
    expect(ScreenLens::beamFrame(least, most, shape) && shape.axis == 1u && shape.sign == 1.0f && shape.length == 100.0f && shape.origin[1] == 0.0f &&
               shape.origin[0] == 5.0f && shape.origin[2] == -2.0f,
           "beams: its axis the longest side, from the end nearer the model's origin");
    ScreenLens::beamRadii(positions, 24u, shape);
    expect(std::fabs(shape.radiusFrom - 10.0f) < 1e-4f && std::fabs(shape.radiusTo - 30.0f) < 1e-4f, "beams: its radii at its two rims");
    const float flipped_least[3] = {-25.0f, -100.0f, -32.0f}, flipped_most[3] = {35.0f, 0.0f, 28.0f};
    ScreenLens::BeamShape flipped;
    expect(ScreenLens::beamFrame(flipped_least, flipped_most, flipped) && flipped.sign == -1.0f && flipped.origin[1] == 0.0f, "beams: a beam that runs down its axis");
    const float none[3] = {1.0f, 1.0f, 1.0f};
    expect(!ScreenLens::beamFrame(none, none, flipped), "beams: bounds of nothing are no beam");
    // Its way: down by the player's up shines down; level runs across; with no up it shines down.
    const float upright[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    const float level[3][4] = {{0.0f, 1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    const float up[3] = {0.0f, 1.0f, 0.0f}, no_up[3] = {0.0f, 0.0f, 0.0f};
    expect(!ScreenLens::beamAcross(shape, upright, up) && ScreenLens::beamAcross(shape, level, up) && !ScreenLens::beamAcross(shape, level, no_up),
           "beams: down shines down, level runs across, no up shines down");
    // The record's rows: a place of the model, through its matrix (scale 2, 3, 4, turned, moved) and the camera, comes back
    // to the beam's own units.
    const float c = std::cos(0.5f), s = std::sin(0.5f);
    const float mtx[3][4] = {{2.0f * c, 0.0f, 4.0f * s, 100.0f}, {0.0f, 3.0f, 0.0f, -40.0f}, {-2.0f * s, 0.0f, 4.0f * c, 7.0f}};
    const float cc = std::cos(0.3f), cs = std::sin(0.3f);
    const float eye_to_world[3][4] = {{cc, -cs, 0.0f, 10.0f}, {cs, cc, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f, 300.0f}};
    NebulaScreenLens& r = ScreenLens::record();
    ScreenLens::clear(r);
    expect(ScreenLens::addBeam(r, eye_to_world, mtx, shape, 255, 169, 0, 100) && r.beam_count == 1u, "beams: into the record");
    float worst = 0.0f;
    for (int i = 0; i < 24; i++) {
        const float* m = positions + 3 * i;
        float world[3], eye[3];
        for (int k = 0; k < 3; k++) {
            world[k] = mtx[k][0] * m[0] + mtx[k][1] * m[1] + mtx[k][2] * m[2] + mtx[k][3];
        }
        for (int k = 0; k < 3; k++) {  // the camera's view: the inverse of a turn and a move
            eye[k] = eye_to_world[0][k] * (world[0] - eye_to_world[0][3]) + eye_to_world[1][k] * (world[1] - eye_to_world[1][3]) +
                     eye_to_world[2][k] * (world[2] - eye_to_world[2][3]);
        }
        const float own[3] = {m[2] - (-2.0f), m[1] - 0.0f, m[0] - 5.0f};
        const NebulaLensBeam& b = r.beams[0];
        for (int k = 0; k < 3; k++) {
            const float got = b.rows[k][0] * eye[0] + b.rows[k][1] * eye[1] + b.rows[k][2] * eye[2] + b.rows[k][3];
            worst = std::fabs(got - own[k]) > worst ? std::fabs(got - own[k]) : worst;
        }
    }
    const NebulaLensBeam& b = r.beams[0];
    expect(worst < 1e-3f, "beams: the rows take the eye's space to the beam's own units");
    expect(near(b.least_scale, 2.0f, 1e-5f) && b.radius_from == shape.radiusFrom && b.radius_to == shape.radiusTo && b.height == 100.0f && b.colour[1] == 169.0f / 255.0f &&
               b.colour[3] == 100.0f / 255.0f,
           "beams: its size, least scale and colour");
    for (int n = 1; n < 4; n++) {
        ScreenLens::addBeam(r, eye_to_world, mtx, shape, 1, 2, 3, 4);
    }
    expect(r.beam_count == 4u && !ScreenLens::addBeam(r, eye_to_world, mtx, shape, 1, 2, 3, 4), "beams: no room past four");
    const float flat[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    ScreenLens::clear(r);
    expect(!ScreenLens::addBeam(r, eye_to_world, flat, shape, 1, 2, 3, 4) && r.beam_count == 0u, "beams: a matrix of no volume is no beam");
    printf("beams: radii %.3f and %.3f, the rows %.6f off\n", static_cast<double>(shape.radiusFrom), static_cast<double>(shape.radiusTo), static_cast<double>(worst));
}

int main() {
    beams();
    // Which look draws which effect itself: the original look always; the others only while the host's picture does not
    // take the record (P0-4: until its lens runs, the game's own effects stay).
    for (u32 look = 0; look < 3; look++) {
        for (u32 takes = 0u; takes <= (NEBULA_PICTURE_TAKES_DECALS | NEBULA_PICTURE_TAKES_LENS); takes++) {
            const bool own = look == 0 || (takes & NEBULA_PICTURE_TAKES_LENS) == 0u;
            expect(ScreenLens::depthOfFieldCopies(look, takes) == own, "the depth of field copies the frame unless the lens takes it");
            expect(ScreenLens::fullScreenBlurCopies(look, takes) == own, "the full-screen blur copies the screen unless the lens takes it");
            expect(ScreenLens::screenBlurCopies(look, takes) == own, "the screen blur captures the frame unless the lens takes it");
            expect(ScreenLens::lensFlareCopies(look, takes) == own, "the lens flare copies the frame twice unless the lens takes it");
            expect(ScreenLens::heatHazeBoard(look, takes) == own, "the heat haze's board copies the frame unless the lens takes it");
            expect(ScreenLens::cometOverlay(look, takes) == own, "the comet's filter lays its overlay unless the lens takes it");
            expect(ScreenLens::fallOutFieldMask(look, takes) == own, "the fall-out field draws its half-size mask unless the lens takes it");
        }
    }
    expect(ScreenLens::depthOfFieldCopies(1u, 0u) && ScreenLens::lensFlareCopies(2u, NEBULA_PICTURE_TAKES_DECALS),
           "the enhanced and traced looks keep the game's own effects while no lens takes them");

    // The depth the console read, back to the eye's distance: exact at both ends, rising, and the default areas'
    // bytes (242 near, 248 far) focus behind the player.
    const f32 nearZ = 50.0f, farZ = 100000.0f;
    expect(near(ScreenLens::eyeDistance(0.0f, nearZ, farZ), nearZ, 1e-3f) && near(ScreenLens::eyeDistance(1.0f, nearZ, farZ), farZ, 1.0f), "a depth's distance at the ends");
    f32 last = 0.0f;
    bool rising = true;
    for (int n = 0; n <= 1000; n++) {
        const f32 z = ScreenLens::eyeDistance(static_cast< f32 >(n) / 1000.0f, nearZ, farZ);
        rising = rising && z > last;
        last = z;
    }
    expect(rising, "a deeper depth is farther");
    NebulaScreenLens r = {};
    ScreenLens::focus(r, 1.0f, 242, 248, nearZ, farZ);
    const f32 d0 = (128.0f + 121.0f) / 255.0f, d1 = (128.0f + 124.0f) / 255.0f;
    expect(near(r.focus_near, ScreenLens::eyeDistance(d0, nearZ, farZ), 1e-2f) && near(r.focus_far, ScreenLens::eyeDistance(d1, nearZ, farZ), 1e-2f) &&
               r.focus_near > 1000.0f && r.focus_far > r.focus_near,
           "the focus at the console's ramp's two ends");
    expect(near(r.focus_most, 0.012f, 1e-6f), "the whole circle at full strength");
    NebulaScreenLens faded = {};
    ScreenLens::focus(faded, 0.25f, 242, 248, nearZ, farZ);
    NebulaScreenLens turned = {};
    ScreenLens::focus(turned, 1.0f, 248, 242, nearZ, farZ);
    expect(near(faded.focus_most, 0.003f, 1e-6f) && near(turned.focus_near, r.focus_near, 1e-3f) && near(turned.focus_far, r.focus_far, 1e-3f),
           "the fade narrows the circle; a ramp the other way blurs behind the nearer end");

    // The full-screen blur: CenterScreenBlur's 30 units at alpha 128 sweep 30 x 2 / 608 / (1 + that) of the way, keeping
    // half; the stronger of two calls in a step stands.
    NebulaScreenLens s = {};
    ScreenLens::sweep(s, 30.0f, 30.0f, 128, 128, 608.0f);
    const f32 share = 60.0f / 608.0f;
    expect(near(s.sweep_length, share / (1.0f + share), 1e-6f) && near(s.sweep_keep, 128.0f / 255.0f, 1e-6f) && s.sweep_beyond == 0.0f && s.sweep_centre[0] == 0.0f,
           "the blur's layers as a sweep toward the middle");
    ScreenLens::sweep(s, 4.0f, 10.0f, 200, 20, 608.0f);
    expect(near(s.sweep_length, share / (1.0f + share), 1e-6f) && near(s.sweep_keep, 200.0f / 255.0f, 1e-6f), "the strongest of a step's blurs");
    NebulaScreenLens none = {};
    ScreenLens::sweep(none, 0.0f, 0.0f, 255, 255, 608.0f);
    ScreenLens::sweep(none, 30.0f, 30.0f, 0, 0, 608.0f);
    expect(none.sweep_length == 0.0f, "a layer grown by nothing, or drawn clear, sweeps nothing");

    // The screen blur's trail beyond the console's 240 of 255; beside a full-screen blur of the same step, everything.
    NebulaScreenLens t = {};
    ScreenLens::trail(t, 0.5f, nearZ, farZ);
    expect(near(t.sweep_beyond, ScreenLens::eyeDistance(240.5f / 255.0f, nearZ, farZ), 1e-2f) && near(t.sweep_keep, 0.5f, 1e-6f) && t.sweep_length > 0.0f,
           "the screen blur trails the far scene alone");
    ScreenLens::trail(s, 0.9f, nearZ, farZ);
    expect(s.sweep_beyond == 0.0f && near(s.sweep_keep, 0.9f, 1e-6f), "beside a full-screen blur the trail reaches everything");

    // The haze's board, the flare's strongest model, the comet's tints.
    NebulaScreenLens h = {};
    ScreenLens::haze(h, 1500.0f);
    expect(h.haze_strength > 0.0f && h.haze_near == 1500.0f, "the haze behind its board");
    ScreenLens::flare(h, 0.4f);
    ScreenLens::flare(h, 0.7f);
    ScreenLens::flare(h, 0.2f);
    ScreenLens::flare(h, 3.0f);
    expect(h.flare == 1.0f, "the flare's strongest model, at most all");
    bool tints = true;
    for (s32 id = 0; id < 5; id++) {
        NebulaScreenLens c = {};
        tints = tints && ScreenLens::comet(c, id) && c.grade_share > 0.0f;
        for (s32 other = 0; other < id; other++) {
            NebulaScreenLens o = {};
            ScreenLens::comet(o, other);
            tints = tints && !(o.grade_tint[0] == c.grade_tint[0] && o.grade_tint[1] == c.grade_tint[1] && o.grade_tint[2] == c.grade_tint[2]);
        }
    }
    NebulaScreenLens no_comet = {};
    expect(tints && !ScreenLens::comet(no_comet, -1) && no_comet.grade_share == 0.0f && !ScreenLens::comet(no_comet, 5), "each comet its own tint, none without one");

    // The field's volumes: a sphere placed and scaled in the world, seen from a turned camera, takes the eye's places to its
    // own units as ClipAreaShape::isInArea does.
    NebulaScreenLens f = {};
    ScreenLens::field(f, true, 0, 46, 200, 128, 0.02f);
    // The camera at (100, 0, 0) turned a quarter about y: eye x is the world's -z, eye z the world's x.
    const f32 eyeToWorld[3][4] = {{0.0f, 0.0f, 1.0f, 100.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f, 0.0f}};
    // The volume at (0, 10, -40), not turned.
    const f32 worldToPlace[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, -10.0f}, {0.0f, 0.0f, 1.0f, 40.0f}};
    const f32 scale[3] = {2.0f, 1.0f, 4.0f};
    expect(ScreenLens::addShape(f, NEBULA_LENS_SHAPE_SPHERE, eyeToWorld, worldToPlace, scale, 5.0f, 0.0f), "a volume is taken");
    const NebulaLensShape& shape = f.field_shapes[0];
    bool places = true;
    for (int n = 0; n < 64; n++) {
        const f32 e[3] = {static_cast< f32 >(n % 4) * 7.0f - 10.0f, static_cast< f32 >((n / 4) % 4) * 5.0f, -static_cast< f32 >(n / 16) * 30.0f - 20.0f};
        f32 w[3], q[3], want[3];
        for (int i = 0; i < 3; i++) {
            w[i] = eyeToWorld[i][0] * e[0] + eyeToWorld[i][1] * e[1] + eyeToWorld[i][2] * e[2] + eyeToWorld[i][3];
        }
        for (int i = 0; i < 3; i++) {
            want[i] = (worldToPlace[i][0] * w[0] + worldToPlace[i][1] * w[1] + worldToPlace[i][2] * w[2] + worldToPlace[i][3]) / scale[i];
            q[i] = shape.rows[i][0] * e[0] + shape.rows[i][1] * e[1] + shape.rows[i][2] * e[2] + shape.rows[i][3];
            places = places && near(q[i], want[i], 1e-3f);
        }
    }
    expect(places && shape.least_scale == 1.0f && shape.kind == NEBULA_LENS_SHAPE_SPHERE && shape.radius == 5.0f, "the eye's places in the volume's own units");
    expect(f.field_inside == 1u && near(f.field_edge[2], 200.0f / 255.0f, 1e-6f) && near(f.field_edge[3], 128.0f / 255.0f, 1e-6f), "the field's edge and fill");
    const f32 flat[3] = {1.0f, 0.0f, 1.0f};
    expect(!ScreenLens::addShape(f, NEBULA_LENS_SHAPE_BOX, eyeToWorld, worldToPlace, flat, 1.0f, 0.0f) && f.field_count == 1u, "a flat volume is outside, as the game's test has it");
    for (u32 n = 1; n < NEBULA_SCREEN_LENS_SHAPES; n++) {
        ScreenLens::addShape(f, NEBULA_LENS_SHAPE_BOX, eyeToWorld, worldToPlace, scale, 1.0f, 0.0f);
    }
    expect(!ScreenLens::addShape(f, NEBULA_LENS_SHAPE_BOX, eyeToWorld, worldToPlace, scale, 1.0f, 0.0f) && f.field_count == NEBULA_SCREEN_LENS_SHAPES, "no more volumes than the record holds");

    ScreenLens::clear(f);
    expect(f.field_count == 0u && f.field_inside == 0u, "a step's record starts empty");

    if (failures != 0) {
        printf("screen_lens_tests: %d failed\n", failures);
        return 1;
    }
    printf("screen_lens_tests: all passed\n");
    return 0;
}
