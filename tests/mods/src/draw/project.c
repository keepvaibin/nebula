/* draw 1.2 (luma_draw.h world_to_screen, screen_to_ray). The run step calls MR::getRandom(0, 2410) and the hook gives 1;
   from then each HUD frame puts a cross where a point 200 over the player is on the screen, and a world point draws a
   small square at that point itself: the two lie on each other. The first frame's facts, mod.jd-project.<name>:
   "status" (world_to_screen), "miss" (how far the ray through that screen point passes the point, units), "len" (the
   ray's way times 1000), "depth_err" (out->z against the point's distance along the middle ray), "behind" (a point
   behind the camera: E_NOT_FOUND), "beside" (a point far to the right: OK), "beside_off" (its x past the screen's
   width), "middle" (the pixels between the screen's middle and where the middle ray's point lands), "nan", "null",
   "nan_ray", and "w" (the screen's width, units). */
#include "../loader/lt.h"
#include <luma_draw.h>

#define RGBA(r, g, b, a) (((uint32_t)(r) << 24) | ((uint32_t)(g) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(a))

typedef struct Vec3 {
    float x, y, z;
} Vec3;

static const LumaDrawService* draw;
static const LumaFunction* get_player_pos; /* Vec3f* MR::getPlayerPos() */
static int32_t frames;
static LumaDrawVec3 target;

static float root(float v) {
    float x = v > 1.0f ? v : 1.0f; /* Newton: a freestanding mod has no libm */
    for (int i = 0; i < 40 && v > 0.0f; i++) x = 0.5f * (x + v / x);
    return v > 0.0f ? x : 0.0f;
}

static long long whole(float v) {
    return (long long)(v + (v < 0.0f ? -0.5f : 0.5f));
}

static void world(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    const LumaDrawVec3 a = {target.x, target.y - 6.0f, target.z};
    const LumaDrawVec3 b = {target.x, target.y + 6.0f, target.z};
    (void)draw->line3(lt_mod, &a, &b, 12.0f, RGBA(0, 255, 0, 255));
}

static void facts(const LumaDrawScreen* screen, const LumaDrawVec3* at, float x, float y, float z) {
    LumaDrawRay ray, middle;
    (void)draw->screen_to_ray(lt_mod, x, y, &ray);
    (void)draw->screen_to_ray(lt_mod, screen->w * 0.5f, screen->h * 0.5f, &middle);
    const float dx = at->x - ray.origin.x, dy = at->y - ray.origin.y, dz = at->z - ray.origin.z;
    const float along = dx * ray.dir.x + dy * ray.dir.y + dz * ray.dir.z;
    const float ex = dx - along * ray.dir.x, ey = dy - along * ray.dir.y, ez = dz - along * ray.dir.z;
    lt_fact("miss", whole(root(ex * ex + ey * ey + ez * ez)));
    lt_fact("len", whole(1000.0f * root(ray.dir.x * ray.dir.x + ray.dir.y * ray.dir.y + ray.dir.z * ray.dir.z)));
    const float ahead = dx * middle.dir.x + dy * middle.dir.y + dz * middle.dir.z;
    lt_fact("depth_err", whole(__builtin_fabsf(ahead - z)));
    const LumaDrawVec3 behind = {middle.origin.x - 500.0f * middle.dir.x, middle.origin.y - 500.0f * middle.dir.y,
                                 middle.origin.z - 500.0f * middle.dir.z};
    LumaDrawVec3 out;
    lt_fact("behind", draw->world_to_screen(lt_mod, &behind, &out));
    /* The camera's right: the way through the screen's right edge, less its part along the middle. */
    LumaDrawRay edge;
    (void)draw->screen_to_ray(lt_mod, screen->w, screen->h * 0.5f, &edge);
    const LumaDrawVec3 beside = {middle.origin.x + 500.0f * edge.dir.x + 500.0f * (edge.dir.x - middle.dir.x),
                                 middle.origin.y + 500.0f * edge.dir.y + 500.0f * (edge.dir.y - middle.dir.y),
                                 middle.origin.z + 500.0f * edge.dir.z + 500.0f * (edge.dir.z - middle.dir.z)};
    lt_fact("beside", draw->world_to_screen(lt_mod, &beside, &out));
    lt_fact("beside_off", out.x > screen->w);
    const LumaDrawVec3 front = {middle.origin.x + 1000.0f * middle.dir.x, middle.origin.y + 1000.0f * middle.dir.y,
                                middle.origin.z + 1000.0f * middle.dir.z};
    (void)draw->world_to_screen(lt_mod, &front, &out);
    const float cx = out.x - screen->w * 0.5f, cy = out.y - screen->h * 0.5f;
    lt_fact("middle", whole(root(cx * cx + cy * cy)));
    const float zero = 0.0f;
    const LumaDrawVec3 nan_ = {zero / zero, 0.0f, 0.0f};
    lt_fact("nan", draw->world_to_screen(lt_mod, &nan_, &out));
    lt_fact("null", draw->world_to_screen(lt_mod, at, 0));
    lt_fact("nan_ray", draw->screen_to_ray(lt_mod, zero / zero, 0.0f, &ray));
    lt_fact("w", whole(screen->w));
}

static void hud(void* user, const LumaDrawScreen* screen) {
    (void)user;
    const Vec3* at = 0;
    void* none[] = {0};
    get_player_pos->invoke(none, &at);
    if (at == 0) return;
    target.x = at->x;
    target.y = at->y + 200.0f;
    target.z = at->z;
    LumaDrawVec3 out;
    const int32_t status = draw->world_to_screen(lt_mod, &target, &out);
    if (frames++ == 0) {
        lt_fact("status", status);
        if (status == LUMA_OK) facts(screen, &target, out.x, out.y, out.z);
    }
    if (status != LUMA_OK) return;
    const LumaDrawVec2 l = {out.x - 24.0f, out.y}, r = {out.x + 24.0f, out.y}, u = {out.x, out.y - 24.0f},
                       d = {out.x, out.y + 24.0f};
    (void)draw->line(lt_mod, l, r, 2.0f, RGBA(255, 0, 255, 255));
    (void)draw->line(lt_mod, u, d, 2.0f, RGBA(255, 0, 255, 255));
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 2410) return 0;
    lt_fact("world", draw->at(lt_mod, LUMA_DRAW_WORLD_AFTER, world, 0));
    lt_fact("hud", draw->at(lt_mod, LUMA_DRAW_HUD_AFTER, hud, 0));
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(draw, LUMA_DRAW_NAME, "1.2"),
    LUMA_FUNCTION(get_player_pos, "MR::getPlayerPos", "Vec3f *()"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
