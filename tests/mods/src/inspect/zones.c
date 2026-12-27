/* J's inspect 1.1 conformance mod (ji-more). Run steps call MR::getRandom(0, 4100 + k) and the hook gives 1.
   k 1: the stage's areas, switches, actors' sensors and rails; what a handle gives back; refusals. */
#include "../loader/lt.h"
#include <luma_inspect.h>

static const LumaInspectService* look;

static LumaInspectActor actors[2048];
static LumaInspectArea areas[256];
static LumaInspectSensor sensors[16];
static LumaInspectPoint points[256];
static LumaInspectSwitch switches[64];

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void say(const char* key, const char* text) {
    char line[200];
    char* at = lt_put(line, "fact ");
    at = lt_put(at, key);
    at = lt_put(at, " \"");
    at = lt_put(at, text);
    at = lt_put(at, "\"");
    *at = 0;
    lt_say(line);
}

static void run(void) {
    uint32_t count = 0;
    lt_fact("areas_null_count", look->areas(lt_mod, areas, 256u, 0));
    for (uint32_t i = 0; i < 256u; i++) areas[i].size = sizeof(LumaInspectArea);
    lt_fact("areas", look->areas(lt_mod, areas, 256u, &count));
    lt_fact("areas_any", count > 0u);
    uint32_t boxes = 0, spheres = 0, cylinders = 0, named = 0, sane = 1;
    for (uint32_t i = 0; i < count && i < 256u; i++) {
        const LumaInspectArea* a = &areas[i];
        if (a->shape == LUMA_INSPECT_AREA_BOX) {
            boxes++;
            sane &= a->box_max[0] > a->box_min[0] && a->box_max[1] > a->box_min[1] && a->box_max[2] > a->box_min[2];
        }
        if (a->shape == LUMA_INSPECT_AREA_SPHERE) {
            spheres++;
            sane &= a->radius > 0.0f;
        }
        if (a->shape == LUMA_INSPECT_AREA_CYLINDER) {
            cylinders++;
            sane &= a->radius > 0.0f && a->height > 0.0f;
        }
        named += a->name[0] != 0;
    }
    lt_fact("area_count", count);
    lt_fact("boxes", boxes);
    lt_fact("spheres", spheres);
    lt_fact("cylinders", cylinders);
    lt_fact("areas_named", named == (count < 256u ? count : 256u));
    lt_fact("areas_sane", sane);
    if (count > 0u) say("first_area", areas[0].name);

    for (uint32_t i = 0; i < 2048u; i++) actors[i].size = sizeof(LumaInspectActor);
    uint32_t total = 0;
    lt_fact("actors", look->scene_actors(lt_mod, actors, 2048u, &total));
    if (total > 2048u) total = 2048u;
    uint32_t with_sensor = 0, sensors_ok = 0, rails = 0, rails_ok = 0, round = 1, same_actor = 1, radius_said = 0;
    for (uint32_t i = 0; i < total; i++) {
        const uint64_t h = actors[i].handle;
        for (uint32_t k = 0; k < 16u; k++) sensors[k].size = sizeof(LumaInspectSensor);
        uint32_t n = 0;
        if (look->hit_sensors(lt_mod, h, sensors, 16u, &n) != LUMA_OK) {
            continue;
        }
        sensors_ok++;
        with_sensor += n > 0u;
        for (uint32_t k = 0; k < n && !radius_said; k++) {
            if (sensors[k].radius > 0.0f) {
                radius_said = 1u;
                say("sensor_of", actors[i].name);
                say("sensor", sensors[k].name);
                lt_fact("sensor_radius", (long long)(sensors[k].radius * 10.0f + 0.5f));
            }
        }
        LumaActor actor = 0;
        LumaInspectActor one;
        one.size = sizeof(one);
        same_actor &= look->actor_from_handle(lt_mod, h, &actor) == LUMA_OK && actor != 0;
        same_actor &= look->actor(lt_mod, h, &one) == LUMA_OK && one.handle == h && same(one.name, actors[i].name);
        LumaInspectRail rail;
        rail.size = sizeof(rail);
        if (look->rail(lt_mod, h, &rail) != LUMA_OK) {
            continue;
        }
        rails++;
        for (uint32_t k = 0; k < 256u; k++) points[k].size = sizeof(LumaInspectPoint);
        uint32_t p = 0;
        LumaInspectPoint start;
        start.size = sizeof(start);
        if (look->rail_points(lt_mod, h, points, 256u, &p) == LUMA_OK && p == rail.points && p >= 2u && rail.length > 0.0f
            && rail.coord >= 0.0f && rail.coord <= rail.length + 1.0f
            && look->rail_position(lt_mod, h, 0.0f, &start) == LUMA_OK) {
            rails_ok++;
            for (uint32_t c = 0; c < 3u; c++) {
                const float d = start.pos[c] - points[0].pos[c];
                round &= d > -1.0f && d < 1.0f;
            }
            if (rails_ok == 1u) {
                lt_fact("past_end", look->rail_position(lt_mod, h, rail.length + 100.0f, &start));
                lt_fact("nan_coord", look->rail_position(lt_mod, h, __builtin_nanf(""), &start));
            }
        }
    }
    lt_fact("all_answer", sensors_ok == total);
    lt_fact("with_sensor_any", with_sensor > 0u);
    lt_fact("same_actor", same_actor);
    lt_fact("rails_any", rails > 0u);
    lt_fact("rails_whole", rails_ok == rails);
    lt_fact("rail_start_on_first_point", round);
    lt_fact("rail_count", rails);

    uint32_t n = 0;
    LumaActor actor = 0;
    lt_fact("unknown_sensors", look->hit_sensors(lt_mod, 12345u, sensors, 16u, &n));
    lt_fact("unknown_actor", look->actor_from_handle(lt_mod, 12345u, &actor));
    lt_fact("null_actor_out", look->actor_from_handle(lt_mod, actors[0].handle, 0));

    uint32_t on = 7u;
    lt_fact("switch_unset", look->switch_on(lt_mod, -1, 127u, &on));
    lt_fact("switch_unset_on", on);
    lt_fact("switch_bad_zone", look->switch_on(lt_mod, -2, 0u, &on));
    lt_fact("switch_null", look->switch_on(lt_mod, 0, 0u, 0));
    for (uint32_t i = 0; i < 64u; i++) switches[i].size = sizeof(LumaInspectSwitch);
    uint32_t set = 0;
    lt_fact("switches", look->switches(lt_mod, switches, 64u, &set));
    lt_fact("switch_count", set);
    uint32_t agree = 1;
    for (uint32_t i = 0; i < set && i < 64u; i++) {
        uint32_t now = 0;
        agree &= look->switch_on(lt_mod, switches[i].zone, switches[i].number, &now) == LUMA_OK && now == 1u;
    }
    lt_fact("switches_agree", agree);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 4101) return 0;
    run();
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(look, LUMA_INSPECT_NAME, "1.1"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
