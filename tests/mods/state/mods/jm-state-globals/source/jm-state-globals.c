/* jm-state-globals: a state holds the game's own globals too, one of the kind that starts as zero and one that starts
   with a value (NebulaStateSections.h's two parts). Both are changed after a capture; the restore puts them back. */
#include "../../../../src/loader/lt.h"
#include <luma_state.h>
#include <luma_time.h>

static const LumaTimeService* s_time;
static const LumaStateService* s_state;
static int32_t* category;
static int32_t* grand_stars;
static int32_t kept_category, kept_stars;
static LumaState saved;
static unsigned frames, rounds, asked, steady;

static void restored(void* user, const LumaEvent* event) {
    (void)user;
    lt_fact("restored", event->status);
    lt_fact("category_back", *category == kept_category);
    lt_fact("stars_back", *grand_stars == kept_stars);
    lt_fact("rounds", ++rounds);
}

static void captured(void* user, const LumaEvent* event) {
    (void)user;
    lt_fact("captured", event->status);
    kept_category = *category;
    kept_stars = *grand_stars;
}

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_PLAY) return;
    frames++;
    if (asked == 0) { /* two seconds of play in a row that can be captured: no landing, no cutscene, no change of scene */
        uint32_t why = 0;
        s_state->check_capture(lt_mod, &why);
        steady = why == LUMA_STATE_WHY_NONE ? steady + 1 : 0;
        if (steady < 120) return;
        lt_fact("capture", s_state->capture(lt_mod, 0, captured, 0, &saved));
        asked = frames;
    }
    if (frames == asked + 20) {
        *category = kept_category ^ 0x10000;
        *grand_stars = kept_stars + 3;
        lt_fact("changed", *category != kept_category && *grand_stars != kept_stars);
        lt_fact("restore", s_state->restore(lt_mod, saved, restored, 0));
    }
}

static const LumaImport imports[] = {
    LUMA_SERVICE(s_time, LUMA_TIME_NAME, "1.0"),
    LUMA_SERVICE(s_state, LUMA_STATE_NAME, "1.0"),
    LUMA_GLOBAL(category, "CubeCameraArea::sCubeCategory", "s32"),
    LUMA_GLOBAL(grand_stars, "GameDataHolder::sShownGrandStars", "s32"),
};

LT_START(s_time->on_frame(lt_mod, frame, 0))
LUMA_MOD(imports, start, 0);
