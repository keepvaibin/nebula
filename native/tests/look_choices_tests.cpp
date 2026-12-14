// The looks' choices in place of the console's own draws (Game/Render/LookChoices.hpp, W4b): the original look draws
// everything as the console did; each choice the others make is checked here.
#include "Game/Render/LookChoices.hpp"
#include "Game/Render/SilhouetteRim.hpp"
#include "Game/Render/SurfaceDecal.hpp"

#include <cstdio>
#include <initializer_list>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}
}  // namespace

int main() {
    expect(LookChoices::reflectScreenBox(LookChoices::cOriginal), "the original look reflects him in the ice through the screen box");
    expect(LookChoices::reflectScreenBox(LookChoices::cEnhanced), "the enhanced look reflects him in the ice through the screen box");
    expect(!LookChoices::reflectScreenBox(LookChoices::cTraced), "the traced look draws no second body through a copy of the frame");
    expect(LookChoices::blackHoleReadsFrame(LookChoices::cOriginal), "the original look warps a copy of the frame about a black hole");
    expect(LookChoices::blackHoleReadsFrame(LookChoices::cEnhanced), "the enhanced look warps a copy of the frame about a black hole");
    expect(!LookChoices::blackHoleReadsFrame(LookChoices::cTraced), "the traced look bends its rays about the core and asks for no copy");

    // The player behind a surface (Game/Render/SilhouetteRim.hpp, W4d). The original look marks the stencil as the console
    // did (depth GEQUAL, no colour, the stencil counted up) for the fill's half black; the others draw a rim of light
    // strictly behind the depth, added by its share, and mark nothing, so the fill lays no box over his outline.
    const SilhouetteRim::BehindPass mark = SilhouetteRim::behindPass(LookChoices::cOriginal);
    expect(!SilhouetteRim::drawsRim(LookChoices::cOriginal) && mark.depth_test == 1 && mark.depth_func == NEBULA_COMPARE_GEQUAL && mark.depth_write == 0 &&
               mark.cull == NEBULA_CULL_BACK && mark.blend_op == NEBULA_BLEND_REPLACE && mark.blend_src == NEBULA_FACTOR_ONE && mark.blend_dst == NEBULA_FACTOR_ZERO &&
               mark.color_write == 0 && mark.alpha_write == 0 && mark.stencil_func == NEBULA_STENCIL_ALWAYS && mark.stencil_op == NEBULA_STENCIL_ADD,
           "the original look marks the stencil behind a surface for the fill, as the console did");
    for (const u32 look : {LookChoices::cEnhanced, LookChoices::cTraced}) {
        const SilhouetteRim::BehindPass rim = SilhouetteRim::behindPass(look);
        expect(SilhouetteRim::drawsRim(look) && rim.depth_test == 1 && rim.depth_func == NEBULA_COMPARE_GREATER && rim.depth_write == 0 &&
                   rim.cull == NEBULA_CULL_BACK && rim.blend_op == NEBULA_BLEND_ADD && rim.blend_src == NEBULA_FACTOR_SRC_ALPHA &&
                   rim.blend_dst == NEBULA_FACTOR_ONE && rim.color_write == 1 && rim.alpha_write == 0 && rim.stencil_func == NEBULA_STENCIL_OFF &&
                   rim.stencil_op == NEBULA_STENCIL_KEEP,
               "the enhanced and traced looks draw the rim strictly behind the depth and mark nothing for the fill's box");
    }
    f32 color[4];
    f32 shape[4];
    SilhouetteRim::rows(color, shape);
    expect(color[2] > 1.0f && color[3] == 1.0f && shape[0] >= 2.0f && shape[1] > 0.0f && shape[1] < 0.1f,
           "the rim's light passes white in a wide target, its edge whole, its exponent and core");

    // A footprint as a decal (Game/Render/SurfaceDecal.hpp, W4d): the original look draws its quad, the others record it.
    expect(!SurfaceDecals::drawsDecals(LookChoices::cOriginal) && SurfaceDecals::drawsDecals(LookChoices::cEnhanced) &&
               SurfaceDecals::drawsDecals(LookChoices::cTraced),
           "the original look draws the prints' quads; the enhanced and traced looks press them into the ground");
    {
        // A camera turned a quarter about y and moved: the eye's x is the world's -z, its z the world's x.
        const f32 view[3][4] = {{0.0f, 0.0f, -1.0f, 5.0f}, {0.0f, 1.0f, 0.0f, -3.0f}, {1.0f, 0.0f, 0.0f, -100.0f}};
        const Vec3f centre(40.0f, 0.0f, -10.0f), normal(0.0f, 2.0f, 0.0f), toe(0.0f, 0.0f, 3.0f);
        const auto unit = [&view](const NebulaSurfaceDecal& d, const Vec3f& world) {
            const Vec3f e = SurfaceDecals::eyePoint(view, world);
            Vec3f q;
            q.x = d.to_box[0][0] * e.x + d.to_box[0][1] * e.y + d.to_box[0][2] * e.z + d.to_box[0][3];
            q.y = d.to_box[1][0] * e.x + d.to_box[1][1] * e.y + d.to_box[1][2] * e.z + d.to_box[1][3];
            q.z = d.to_box[2][0] * e.x + d.to_box[2][1] * e.y + d.to_box[2][2] * e.z + d.to_box[2][3];
            return q;
        };
        const auto near = [](const Vec3f& a, f32 x, f32 y, f32 z) {
            return __builtin_fabsf(a.x - x) < 1e-5f && __builtin_fabsf(a.y - y) < 1e-5f && __builtin_fabsf(a.z - z) < 1e-5f;
        };
        NebulaSurfaceDecal print;
        NebulaSurfaceDecal other;
        const bool made = SurfaceDecals::footprint(&print, view, centre, normal, toe, 20.0f, 25.0f, false, 0.5f);
        const bool mirrored = SurfaceDecals::footprint(&other, view, centre, normal, toe, 20.0f, 25.0f, true, 1.7f);
        // DirectDraw's frame: across is the normal by the toe's way (here the world's x), along the toe's way.
        expect(made && near(unit(print, centre), 0.0f, 0.0f, 0.0f) && near(unit(print, Vec3f(60.0f, 0.0f, -10.0f)), 1.0f, 0.0f, 0.0f) &&
                   near(unit(print, Vec3f(40.0f, 0.0f, 15.0f)), 0.0f, 1.0f, 0.0f) &&
                   near(unit(print, Vec3f(40.0f, SurfaceDecals::cPrintReach, -10.0f)), 0.0f, 0.0f, 1.0f),
               "a print's box: its centre on the ground, across and along by its half sizes, out of the ground by its reach");
        expect(mirrored && near(unit(other, Vec3f(60.0f, 0.0f, -10.0f)), -1.0f, 0.0f, 0.0f) && near(unit(other, Vec3f(40.0f, 0.0f, 15.0f)), 0.0f, 1.0f, 0.0f),
               "the other foot's print is mirrored across, its toe the same way");
        expect(print.look[0] == SurfaceDecals::cPrintDarken && print.look[1] == SurfaceDecals::cPrintRoughness && print.look[2] == SurfaceDecals::cPrintDepth &&
                   print.look[3] == 0.5f && other.look[3] == 1.0f && print.look[0] > 0.0f && print.look[1] < 0.0f && print.look[2] > 0.0f,
               "a print darkens, smooths and dents the ground by its strength, held to 0-1");
        NebulaSurfaceDecal none;
        expect(!SurfaceDecals::footprint(&none, view, centre, normal, normal, 20.0f, 25.0f, false, 1.0f) &&
                   !SurfaceDecals::footprint(&none, view, centre, normal, toe, 0.0f, 25.0f, false, 1.0f),
               "a toe along the normal or a print of no size makes no decal");
    }

    if (failures != 0) {
        printf("look_choices_tests: %d failed\n", failures);
        return 1;
    }
    printf("look_choices_tests: all passed\n");
    return 0;
}
