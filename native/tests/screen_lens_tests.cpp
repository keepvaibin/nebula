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

int main() {
    // Which look draws which effect itself.
    for (u32 look = 0; look < 3; look++) {
        const bool original = look == 0;
        expect(ScreenLens::depthOfFieldCopies(look) == original, "the depth of field copies the frame in the original look alone");
        expect(ScreenLens::fullScreenBlurCopies(look) == original, "the full-screen blur copies the screen in the original look alone");
        expect(ScreenLens::screenBlurCopies(look) == original, "the screen blur captures the frame in the original look alone");
        expect(ScreenLens::lensFlareCopies(look) == original, "the lens flare copies the frame twice in the original look alone");
        expect(ScreenLens::heatHazeBoard(look) == original, "the heat haze's board copies the frame in the original look alone");
        expect(ScreenLens::cometOverlay(look) == original, "the comet's filter lays its overlay in the original look alone");
        expect(ScreenLens::fallOutFieldMask(look) == original, "the fall-out field draws its half-size mask in the original look alone");
    }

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
