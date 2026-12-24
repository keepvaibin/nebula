// The looks' choices in place of the console's own draws (Game/Render/LookChoices.hpp, W4b): the original look draws
// everything as the console did; each choice the others make is checked here.
#include "Game/Render/LookChoices.hpp"
#include "Game/Render/SilhouetteRim.hpp"
#include "Game/Render/SnowField.hpp"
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
    expect(!LookChoices::lightsSprites(LookChoices::cOriginal) && !LookChoices::lightsSprites(LookChoices::cEnhanced) && LookChoices::lightsSprites(LookChoices::cTraced),
           "sprites take the light of the place in the traced look alone");
    expect(LookChoices::blackHoleReadsFrame(LookChoices::cOriginal), "the original look warps a copy of the frame about a black hole");
    expect(LookChoices::blackHoleReadsFrame(LookChoices::cEnhanced), "the enhanced look warps a copy of the frame about a black hole");
    expect(!LookChoices::blackHoleReadsFrame(LookChoices::cTraced), "the traced look bends its rays about the core and asks for no copy");

    // First person's fade (MarioActor::calc1stPersonView): a blended body is no surface of the traced picture, which showed a
    // black cut-out of him; there he is a solid, and all of him or none, for a share of his pixels is a pattern on the screen.
    expect(!LookChoices::fadesPlayerSolid(LookChoices::cOriginal) && !LookChoices::fadesPlayerSolid(LookChoices::cEnhanced) &&
               LookChoices::fadesPlayerSolid(LookChoices::cTraced),
           "the traced look alone fades the player as a solid");
    bool whole_or_none = true;
    for (u32 a = 0; a < 256; a++) {
        whole_or_none = whole_or_none && LookChoices::fadeSteps(static_cast< u8 >(a)) == (a == 0 ? 0 : NEBULA_ITEM_FADE_STEPS);
    }
    expect(whole_or_none, "no opacity draws him on a share of his pixels: whole until the game takes him out");
    expect(LookChoices::fadeFlags(NEBULA_ITEM_FADE_STEPS) == 0u && LookChoices::fadeFlags(5) == (NEBULA_ITEM_FADE | 5u << NEBULA_ITEM_FAR_NEAR_SHIFT) &&
               (LookChoices::fadeFlags(15) & (NEBULA_ITEM_FAR | NEBULA_ITEM_CATEGORY_MASK)) == 0u,
           "a whole draw carries no fade; a faded one its steps, and neither far nor another category");

    // The player behind a surface (Game/Render/SilhouetteRim.hpp, W4d). The original look marks the stencil as the console
    // did (depth GEQUAL, no colour, the stencil counted up) for the fill's half black; the others draw a rim of light
    // strictly behind the depth, a share of the surface's own light added to it, and mark nothing, so the fill lays no box
    // over his outline.
    const SilhouetteRim::BehindPass mark = SilhouetteRim::behindPass(LookChoices::cOriginal);
    expect(!SilhouetteRim::drawsRim(LookChoices::cOriginal) && mark.depth_test == 1 && mark.depth_func == NEBULA_COMPARE_GEQUAL && mark.depth_write == 0 &&
               mark.cull == NEBULA_CULL_BACK && mark.blend_op == NEBULA_BLEND_REPLACE && mark.blend_src == NEBULA_FACTOR_ONE && mark.blend_dst == NEBULA_FACTOR_ZERO &&
               mark.color_write == 0 && mark.alpha_write == 0 && mark.stencil_func == NEBULA_STENCIL_ALWAYS && mark.stencil_op == NEBULA_STENCIL_ADD,
           "the original look marks the stencil behind a surface for the fill, as the console did");
    for (const u32 look : {LookChoices::cEnhanced, LookChoices::cTraced}) {
        const SilhouetteRim::BehindPass rim = SilhouetteRim::behindPass(look);
        expect(SilhouetteRim::drawsRim(look) && rim.depth_test == 1 && rim.depth_func == NEBULA_COMPARE_GREATER && rim.depth_write == 0 &&
                   rim.cull == NEBULA_CULL_BACK && rim.blend_op == NEBULA_BLEND_ADD && rim.blend_src == NEBULA_FACTOR_DST_COLOR &&
                   rim.blend_dst == NEBULA_FACTOR_ONE && rim.color_write == 1 && rim.alpha_write == 0 && rim.stencil_func == NEBULA_STENCIL_OFF &&
                   rim.stencil_op == NEBULA_STENCIL_KEEP,
               "the enhanced and traced looks draw the rim strictly behind the depth and mark nothing for the fill's box");
    }
    f32 color[4];
    f32 shape[4];
    SilhouetteRim::rows(color, shape);
    expect(color[0] > 0.0f && color[0] <= 1.0f && color[1] > 0.0f && color[1] <= 1.0f && color[2] > 0.0f && color[2] <= 1.0f && color[3] == 1.0f &&
               shape[0] >= 2.0f && shape[1] > 0.0f && shape[1] < 0.1f,
           "the rim adds at most the surface's own light again, its edge whole, its exponent and core");

    // A footprint as a decal (Game/Render/SurfaceDecal.hpp, W4d): the original look draws its quad; the others record it
    // while the host's picture takes decals, and draw the quad while it does not (P0-5: no look loses its prints).
    const u32 decals = NEBULA_PICTURE_TAKES_DECALS, lens = NEBULA_PICTURE_TAKES_LENS;
    expect(!SurfaceDecals::drawsDecals(LookChoices::cOriginal, decals) && SurfaceDecals::drawsDecals(LookChoices::cEnhanced, decals) &&
               SurfaceDecals::drawsDecals(LookChoices::cTraced, decals | lens),
           "the original look draws the prints' quads; the enhanced and traced looks press them into a picture that takes them");
    expect(!SurfaceDecals::drawsDecals(LookChoices::cEnhanced, 0u) && !SurfaceDecals::drawsDecals(LookChoices::cTraced, lens),
           "a picture that takes no decals gets the quads in every look");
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

    // Snow floors (Game/Render/SnowField.hpp, W4d): the original look draws the floor's own field as the console did; the
    // others press its digs and walks into the GPU's field and light it as snow.
    expect(!SnowFields::drawsField(LookChoices::cOriginal) && SnowFields::drawsField(LookChoices::cEnhanced) &&
               SnowFields::drawsField(LookChoices::cTraced),
           "the original look draws the snow floors from their own field; the enhanced and traced looks from the GPU's");
    {
        // A step is a capsule from where the foot was; a jump into the field (more than four radii) a disc where it lands.
        const SnowFields::Stamp step = SnowFields::walk(0.40f, 0.5f, 0.42f, 0.5f, 0.02f, 600.0f);
        const SnowFields::Stamp jump = SnowFields::walk(0.0f, 0.0f, 0.42f, 0.5f, 0.02f, 600.0f);
        const SnowFields::Stamp pointer = SnowFields::walk(0.5f, 0.5f, 0.5f, 0.51f, 0.05f, 30.0f);
        const SnowFields::Stamp dig = SnowFields::dig(0.3f, 0.6f, 0.04f, 1000.0f);
        expect(step.ends[0] == 0.40f && step.ends[2] == 0.42f && step.shape[0] == 0.02f && step.shape[1] == 600.0f && step.shape[2] == SnowFields::cRim &&
                   step.shape[3] == static_cast< f32 >(SnowFields::cWalk),
               "a step presses a capsule from the last place, all its snow, a rim aside");
        expect(jump.ends[0] == 0.42f && jump.ends[1] == 0.5f && jump.ends[2] == 0.42f, "a jump into the field presses a disc where it lands");
        expect(pointer.shape[2] == 16.0f && SnowFields::walk(0.5f, 0.5f, 0.5f, 0.5f, 0.05f, 10.0f).shape[2] == 10.0f,
               "a shallow walk's rim is no higher than what it takes");
        expect(dig.ends[0] == dig.ends[2] && dig.ends[1] == dig.ends[3] && dig.shape[2] == 0.0f && dig.shape[3] == static_cast< f32 >(SnowFields::cDig),
               "a dig is a disc with no rim");

        // The waiting stamps: one pass at least (it settles the field), one more for each sixteen; the first starts a field
        // that holds no pass and rises; the next only press.
        SnowFields::Waiting waiting;
        expect(waiting.passes() == 1, "a draw with no stamps still settles the field");
        for (u32 i = 0; i < 20; i++) {
            waiting.add(SnowFields::walk(0.1f + 0.01f * i, 0.5f, 0.11f + 0.01f * i, 0.5f, 0.02f, 600.0f));
        }
        f32 first[4 + 8 * SnowFields::cStampsAPass] = {};
        f32 second[4 + 8 * SnowFields::cStampsAPass] = {};
        const u32 inFirst = SnowFields::passConstants(first, waiting, 0);
        const u32 inSecond = SnowFields::passConstants(second, waiting, 1);
        expect(waiting.passes() == 2 && inFirst == 16 && inSecond == 4 && first[0] == 1.0f && first[1] == SnowFields::cRise && first[2] == 16.0f &&
                   first[3] == SnowFields::cRim && second[0] == 0.0f && second[1] == 0.0f && second[2] == 4.0f,
               "twenty stamps take two passes: the first starts the field and rises, the second presses the last four");
        expect(first[4] == 0.1f && first[8] == 0.02f && first[11] == 0.0f && second[4] == waiting.mStamps[16].ends[0] && second[9] == 600.0f,
               "a pass's stamps are its rows in order, two rows each");
        waiting.mStarted = true;
        f32 again[4 + 8 * SnowFields::cStampsAPass] = {};
        SnowFields::passConstants(again, waiting, 0);
        expect(again[0] == 0.0f, "a field that holds a pass reads it");
        // Past the stamps a floor keeps (a look that draws no field never presses them), the field starts again from the
        // floor's own, which holds every dig.
        for (u32 i = waiting.mCount; i < SnowFields::cStampsKept; i++) {
            waiting.add(SnowFields::dig(0.5f, 0.5f, 0.01f, 1.0f));
        }
        expect(waiting.mCount == SnowFields::cStampsKept && waiting.mStarted, "a floor keeps its stamps up to its room");
        waiting.add(SnowFields::dig(0.5f, 0.5f, 0.01f, 1.0f));
        expect(waiting.mCount == 0 && !waiting.mStarted && waiting.passes() == 1, "past its room the field starts again from the floor's own");

        // A floor's texel: the height the alpha, white the colour (the tracer's map of a layer: row 651).
        u8 texels[4] = {1, 2, 3, 4};
        SnowFields::writeHeight(texels, 1, 150.7f);
        expect(texels[0] == 1 && texels[1] == 2 && texels[2] == 255 && texels[3] == 150, "a floor's height is its texel's alpha, its colour white");
        SnowFields::writeHeight(texels, 0, -3.0f);
        SnowFields::writeHeight(texels, 1, 700.0f);
        expect(texels[1] == 0 && texels[3] == 255, "a height is held to a byte");

        // A layer's constants as snow_surface.hlsl reads them.
        SnowFields::Layer layer = {{0.86f, 0.86f, 0.98f, 0.9f}, 21.0f, 0.3f, {256.0f, 512.0f}, false, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
        f32 rows[32];
        SnowFields::layerConstants(rows, layer);
        expect(rows[0] == 0.86f && rows[3] == 0.9f && rows[4] == 21.0f && rows[5] == 0.3f && rows[6] == 0.5f && rows[7] == 1.0f && rows[11] == SnowFields::cFill &&
                   rows[12] == SnowFields::cThrough && rows[13] == SnowFields::cGlint && rows[14] == 0.0f && rows[15] == 256.0f && rows[16] == 1.0f &&
                   rows[19] == 512.0f && rows[22] == 1.0f && rows[25] == 1.0f && rows[31] == SnowFields::cSun[3],
               "a layer's rows: colour, threshold, units, texel sizes, the light's shares, the frame and the floor's own light");
        layer.drum = true;
        SnowFields::layerConstants(rows, layer);
        expect(rows[14] == 1.0f, "a drum's layer says so");
    }

    if (failures != 0) {
        printf("look_choices_tests: %d failed\n", failures);
        return 1;
    }
    printf("look_choices_tests: all passed\n");
    return 0;
}
