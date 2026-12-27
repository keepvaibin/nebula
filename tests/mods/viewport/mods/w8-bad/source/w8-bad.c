/* svc.viewport 1.1: every wrong argument refused, each status a fact mod.w8-bad.<name> (0: LUMA_OK). */
#include "../../../../src/loader/lt.h"
#include <luma_draw.h>
#include <luma_viewport.h>

static const LumaViewportService* vp;
static const LumaDrawService* draw;
static int frames;

static int32_t steps(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    if (++frames != 60) {
        return 0;
    }
    const float nan = __builtin_nanf("");
    const float inf = __builtin_inff();
    const LumaViewportRect rect = {0.0f, 0.0f, 1.0f, 1.0f};
    LumaViewportRegion view = 0, gone = 0;
    lt_fact("add", vp->add(lt_mod, &rect, &view));
    lt_fact("add2", vp->add(lt_mod, &rect, &gone));
    lt_fact("removed", vp->remove(lt_mod, gone));
    const LumaDrawVec2 square[4] = {{0.2f, 0.2f}, {0.8f, 0.2f}, {0.8f, 0.8f}, {0.2f, 0.8f}};
    const LumaDrawVec2 dent[5] = {{0.1f, 0.1f}, {0.9f, 0.1f}, {0.5f, 0.4f}, {0.9f, 0.9f}, {0.1f, 0.9f}};
    const LumaDrawVec2 nine[9] = {{0.1f, 0.1f}, {0.2f, 0.1f}, {0.3f, 0.1f}, {0.4f, 0.1f}, {0.5f, 0.1f}, {0.9f, 0.1f}, {0.9f, 0.9f},
                                  {0.5f, 0.9f}, {0.1f, 0.9f}};
    const LumaDrawVec2 broken[3] = {{__builtin_nanf(""), 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    const LumaDrawVec2 outside[3] = {{-0.5f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    lt_fact("good_polygon", vp->set_clip_polygon(lt_mod, view, square, 4, 0.0f));
    lt_fact("concave", vp->set_clip_polygon(lt_mod, view, dent, 5, 0.0f));
    lt_fact("nine", vp->set_clip_polygon(lt_mod, view, nine, 9, 0.0f));
    lt_fact("one", vp->set_clip_polygon(lt_mod, view, square, 1, 0.0f));
    lt_fact("two", vp->set_clip_polygon(lt_mod, view, square, 2, 0.0f));
    lt_fact("nan_point", vp->set_clip_polygon(lt_mod, view, broken, 3, 0.0f));
    lt_fact("outside", vp->set_clip_polygon(lt_mod, view, outside, 3, 0.0f));
    lt_fact("null_points", vp->set_clip_polygon(lt_mod, view, 0, 3, 0.0f));
    lt_fact("feather_negative", vp->set_clip_polygon(lt_mod, view, square, 4, -1.0f));
    lt_fact("feather_inf", vp->set_clip_polygon(lt_mod, view, square, 4, inf));
    lt_fact("radius_nan", vp->set_clip_rounded(lt_mod, view, nan, 0.0f));
    lt_fact("radius_negative", vp->set_clip_rounded(lt_mod, view, -2.0f, 0.0f));
    lt_fact("round_feather_nan", vp->set_clip_rounded(lt_mod, view, 4.0f, nan));
    LumaViewportStyle style = {sizeof(LumaViewportStyle), 0, 1.0f, 0.0f, 0xFFFFFFFFu};
    lt_fact("good_style", vp->set_style(lt_mod, view, &style));
    lt_fact("style_null", vp->set_style(lt_mod, view, 0));
    style.size = 16;
    lt_fact("style_small", vp->set_style(lt_mod, view, &style));
    style.size = sizeof(style);
    style.opacity = 1.5f;
    lt_fact("opacity_over", vp->set_style(lt_mod, view, &style));
    style.opacity = nan;
    lt_fact("opacity_nan", vp->set_style(lt_mod, view, &style));
    style.opacity = 1.0f;
    style.border_px = 65.0f;
    lt_fact("border_over", vp->set_style(lt_mod, view, &style));
    style.border_px = -1.0f;
    lt_fact("border_negative", vp->set_style(lt_mod, view, &style));
    lt_fact("shift_over", vp->set_lens_shift(lt_mod, view, 0.6f, 0.0f));
    lt_fact("shift_nan", vp->set_lens_shift(lt_mod, view, 0.0f, nan));
    lt_fact("good_shift", vp->set_lens_shift(lt_mod, view, -0.5f, 0.5f));
    /* Another mod's texture (w8-other's lies among these handles), this mod's own, then the same one freed. */
    long long others = 0;
    for (LumaDrawTexture t = 1; t <= 32; t++) {
        others += vp->set_clip_mask(lt_mod, view, t) == LUMA_E_HANDLE;
    }
    lt_fact("others_refused", others);
    const unsigned char white[4] = {255, 255, 255, 255};
    LumaDrawTexture own = 0;
    lt_fact("own_made", draw->texture_from_pixels(lt_mod, 1, 1, white, 0, &own));
    lt_fact("own_mask", vp->set_clip_mask(lt_mod, view, own));
    lt_fact("freed", draw->texture_free(lt_mod, own));
    lt_fact("freed_mask", vp->set_clip_mask(lt_mod, view, own));
    lt_fact("no_mask", vp->set_clip_mask(lt_mod, view, 0));
    lt_fact("ended_polygon", vp->set_clip_polygon(lt_mod, gone, square, 4, 0.0f));
    lt_fact("ended_rounded", vp->set_clip_rounded(lt_mod, gone, 4.0f, 0.0f));
    lt_fact("ended_mask", vp->set_clip_mask(lt_mod, gone, 0));
    style.border_px = 0.0f;
    lt_fact("ended_style", vp->set_style(lt_mod, gone, &style));
    lt_fact("ended_shift", vp->set_lens_shift(lt_mod, gone, 0.0f, 0.0f));
    lt_fact("reset", vp->set_clip_polygon(lt_mod, view, 0, 0, 0.0f));
    lt_fact("done", vp->remove(lt_mod, view));
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(vp, LUMA_VIEWPORT_NAME, "1.1"),
    LUMA_SERVICE(draw, "draw", "1.0"),
    LUMA_HOOK_ON("MarioActor::movement", "void()", LUMA_AFTER, steps),
};

LT_START((void)0)

LUMA_MOD(imports, start, 0);
