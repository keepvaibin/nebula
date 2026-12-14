// The looks' choices in place of the console's own draws (Game/Render/LookChoices.hpp, W4b): the original look draws
// everything as the console did; each choice the others make is checked here.
#include "Game/Render/LookChoices.hpp"
#include "Game/Render/SilhouetteRim.hpp"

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

    if (failures != 0) {
        printf("look_choices_tests: %d failed\n", failures);
        return 1;
    }
    printf("look_choices_tests: all passed\n");
    return 0;
}
