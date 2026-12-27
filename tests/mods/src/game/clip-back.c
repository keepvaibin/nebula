/* clip-back: what a player sees of a stage stays there, and a broken coconut comes back unseen. A test's steps give it its
   codes through MR::getRandom(0, CODE):
   7600        the camera held at the first coconut's place, from 1200 units off
   7601        the same camera turned 70 degrees aside: the place is off a 16:9 screen, in the volume of every screen
   7602, 7603  every coconut meets its end by its own code: in a death area, in water
   7604        how many coconuts stand, and how many are gone with their place off the screen
   7610 + h    the game's own camera held where it is, turned h eighths of a circle about the player's up
   7618        the camera 600 m above, looking up
   7620        counts the actors with their centre in the picture, and those of them clipping has taken out of it
   A coconut that comes back with its place on the screen is counted in popped_in the step it does. */
#include "../loader/lt.h"

#include <luma_draw_view.h>
#include <luma_inspect.h>

typedef struct Vec3 {
    float x, y, z;
} Vec3;
typedef struct Mtx34 {
    float m[3][4];
} Mtx34;

/* LiveActorFlag's bytes. */
enum { FLAG_DEAD = 0, FLAG_HIDDEN = 4, FLAG_CLIPPED = 7, FLAG_DRAWN_CLIPPED = 9 };

/* Nothing of these is seen, near or far: walls, areas, sounds and points. */
static const char* const cUnseen[] = {"InvisiblePolygonObj", "AreaPolygon",          "SoundEmitter",
                                      "CollisionBlocker",    "PowerStarAppearPoint", "CameraTargetDemoActor"};

static const LumaDrawViewService* view;
static const LumaInspectService* inspect;
static const LumaFunction *f_view, *f_fovy, *f_aspect, *f_gravity, *f_director, *f_find, *f_hit, *f_ground_shown;
static int32_t at_gravity, at_flag, at_holder, at_group, at_center, at_spawn;

#define ACTORS 6000
static LumaInspectActor actors[ACTORS];
static uint32_t actor_count;

#define NUTS 64
static char* nuts[NUTS];
static Vec3 places[NUTS];
static int there[NUTS];
static int nut_count;
static int popped_in, came_back;
static int step_now, end_steps, end_kind;

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) a++, b++;
    return *a == *b;
}
static float root(float v) {
    if (!(v > 0.0f)) return 0.0f;
    float r = v > 1.0f ? v : 1.0f;
    for (int i = 0; i < 60; i++) r = 0.5f * (r + v / r);
    return r;
}
static float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec3 mad(Vec3 a, Vec3 b, float s) { return (Vec3){a.x + b.x * s, a.y + b.y * s, a.z + b.z * s}; }
static Vec3 cross(Vec3 a, Vec3 b) { return (Vec3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static Vec3 unit(Vec3 a) {
    const float l = root(dot(a, a));
    return (Vec3){a.x / l, a.y / l, a.z / l};
}
static float sine(float x) {
    while (x > 3.14159265f) x -= 6.28318531f;
    while (x < -3.14159265f) x += 6.28318531f;
    const float q = x * x;
    return x * (1.0f - q / 6.0f * (1.0f - q / 20.0f * (1.0f - q / 42.0f * (1.0f - q / 72.0f * (1.0f - q / 110.0f)))));
}
static float cosine(float x) { return sine(x + 1.57079633f); }

static float number(const LumaFunction* f) {
    float v = 0.0f;
    void* none[] = {0};
    f->invoke(none, &v);
    return v;
}
static const Mtx34* camera(void) {
    const Mtx34* m = 0;
    void* none[] = {0};
    f_view->invoke(none, &m);
    return m;
}

/* Whether the window's picture shows any of the ball: 16:9's height and wider, or 16:9's width and taller. */
static int on_screen(Vec3 p, float r) {
    const Mtx34* const v = camera();
    if (v == 0) return 0;
    const float aspect = number(f_aspect);
    const float half = number(f_fovy) * 3.14159265f / 360.0f;
    const float t = sine(half) / cosine(half);
    const float up = aspect >= 16.0f / 9.0f ? t : t * (16.0f / 9.0f) / aspect;
    const float across = up * aspect;
    const float x = v->m[0][0] * p.x + v->m[0][1] * p.y + v->m[0][2] * p.z + v->m[0][3];
    const float y = v->m[1][0] * p.x + v->m[1][1] * p.y + v->m[1][2] * p.z + v->m[1][3];
    const float z = -(v->m[2][0] * p.x + v->m[2][1] * p.y + v->m[2][2] * p.z + v->m[2][3]);
    return z > -r && (x < 0 ? -x : x) - z * across < r * root(1 + across * across) && (y < 0 ? -y : y) - z * up < r * root(1 + up * up);
}

static void list_actors(void) {
    actor_count = 0;
    for (int i = 0; i < ACTORS; i++) actors[i].size = (uint32_t)sizeof(LumaInspectActor);
    if (inspect->scene_actors(lt_mod, actors, ACTORS, &actor_count) != LUMA_OK) actor_count = 0;
    if (actor_count > ACTORS) actor_count = ACTORS;
}
static const char* flags_of(const char* actor) { return actor + at_flag; }

static void find_nuts(void) {
    list_actors();
    for (uint32_t i = 0; i < actor_count && nut_count < NUTS; i++) {
        if (!same(actors[i].klass, "CocoNut")) continue;
        nuts[nut_count] = (char*)(uintptr_t)actors[i].handle;
        places[nut_count] = *(const Vec3*)(nuts[nut_count] + at_spawn);
        there[nut_count] = flags_of(nuts[nut_count])[FLAG_HIDDEN] == 0;
        nut_count++;
    }
    lt_fact("nuts", nut_count);
}

static int32_t each_step(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    step_now++;
    if (end_steps > 0) end_steps--;
    for (int i = 0; i < nut_count; i++) {
        const int now = flags_of(nuts[i])[FLAG_HIDDEN] == 0;
        if (now && !there[i]) {
            came_back++;
            if (on_screen(places[i], 60.0f)) popped_in++;
        }
        there[i] = now;
    }
    return 0;
}

static void set_eye(Vec3 eye, Vec3 look, Vec3 up) {
    const Vec3 to = mad(eye, look, 1000.0f);
    const LumaDrawViewEye e = {.eye = {eye.x, eye.y, eye.z}, .at = {to.x, to.y, to.z}, .up = {up.x, up.y, up.z}, .fov_y = 45.0f};
    lt_fact("eye", view->main_eye(lt_mod, &e));
}
static Vec3 turned(Vec3 look, Vec3 up, float degrees) {
    const float a = degrees * 0.0174532925f;
    return mad(mad(mad(look, look, cosine(a) - 1.0f), cross(up, look), sine(a)), up, dot(up, look) * (1.0f - cosine(a)));
}

static void look_at_nut(float degrees) {
    if (nut_count == 0) find_nuts();
    if (nut_count == 0) return;
    const Vec3 g = *(const Vec3*)(nuts[0] + at_gravity);
    const Vec3 up = unit((Vec3){-g.x, -g.y, -g.z});
    Vec3 along = {1, 0, 0};
    if (up.x > 0.8f || up.x < -0.8f) along = (Vec3){0, 0, 1};
    along = unit(mad(along, up, -dot(along, up)));
    const Vec3 eye = mad(mad(places[0], along, -1050.0f), up, 580.0f);
    const Vec3 look = unit((Vec3){places[0].x - eye.x, places[0].y - eye.y, places[0].z - eye.z});
    set_eye(eye, turned(look, up, degrees), up);
}

static void hold_game_eye(int eighth) {
    static Vec3 eye, look, up;
    static int held;
    if (!held) {
        const Mtx34* const v = camera();
        if (v == 0) return;
        held = 1;
        const Vec3* g = 0;
        void* none[] = {0};
        f_gravity->invoke(none, &g);
        up = g != 0 ? unit((Vec3){-g->x, -g->y, -g->z}) : (Vec3){0, 1, 0};
        look = unit((Vec3){-v->m[2][0], -v->m[2][1], -v->m[2][2]});
        const Vec3 t = {v->m[0][3], v->m[1][3], v->m[2][3]};
        eye.x = -(v->m[0][0] * t.x + v->m[1][0] * t.y + v->m[2][0] * t.z);
        eye.y = -(v->m[0][1] * t.x + v->m[1][1] * t.y + v->m[2][1] * t.z);
        eye.z = -(v->m[0][2] * t.x + v->m[1][2] * t.y + v->m[2][2] * t.z);
    }
    if (eighth == 8) {
        set_eye(mad(eye, up, 60000.0f), up, look);
    } else {
        set_eye(eye, turned(look, up, 45.0f * (float)eighth), up);
    }
}

static char* info_of(const char* actor) {
    char* director = 0;
    void* none[] = {0};
    f_director->invoke(none, &director);
    if (director == 0) return 0;
    char* holder = *(char**)(director + at_holder);
    char* info = 0;
    const void* a = actor;
    void* args[2] = {holder, &a};
    f_find->invoke(args, &info);
    return info;
}

/* In the picture, not taken out by its own code or its level (its view group, its planet), and taken out by clipping. */
static void count_left_out(void) {
    list_actors();
    int in_view = 0, left_out = 0;
    for (uint32_t i = 0; i < actor_count; i++) {
        const char* const actor = (const char*)(uintptr_t)actors[i].handle;
        const char* const f = flags_of(actor);
        if (f[FLAG_DEAD] != 0 || f[FLAG_HIDDEN] != 0) continue;
        char* const info = info_of(actor);
        const Vec3* const center = info != 0 ? *(const Vec3**)(info + at_center) : 0;
        if (!on_screen(center != 0 ? *center : *(const Vec3*)actors[i].pos, 0.0f)) continue;
        in_view++;
        if (f[FLAG_CLIPPED] == 0 || f[FLAG_DRAWN_CLIPPED] != 0) continue;
        int unseen = 0;
        for (unsigned k = 0; k < sizeof(cUnseen) / sizeof(cUnseen[0]); k++) unseen |= same(actors[i].klass, cUnseen[k]);
        if (unseen) continue;
        if (info != 0) {
            const char* const group = *(const char**)(info + at_group);
            unsigned char ground = 1;
            void* args[1] = {info};
            f_ground_shown->invoke(args, &ground);
            if ((group != 0 && group[3] != 0) || !ground) continue;
        }
        if (left_out++ < 12) {
            char line[200];
            char* at = lt_put(line, "left out in the picture: ");
            for (const char* c = actors[i].klass; *c != 0 && at < line + 120; c++) *at++ = *c;
            *at = 0;
            lt_say(line);
        }
    }
    lt_fact("in_view", in_view);
    lt_fact("left_out", left_out);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t);
    if (k < 7600 || k > 7620) return 0;
    LUMA_RESULT(call, int32_t) = 1;
    if (k == 7600 || k == 7601) {
        look_at_nut(k == 7600 ? 0.0f : 70.0f);
    } else if (k == 7602 || k == 7603) {
        end_steps = 4;
        end_kind = k - 7602;
        for (int i = 0; i < nut_count; i++) {
            Vec3 front = {0, 0, 1};
            float speed = 5.0f;
            void* args[3] = {nuts[i], &front, &speed};
            f_hit->invoke(args, 0);
        }
    } else if (k == 7604) {
        int stand = 0, gone_unseen = 0;
        for (int i = 0; i < nut_count; i++) {
            stand += there[i];
            gone_unseen += !there[i] && !on_screen(places[i], 300.0f);
        }
        lt_fact("nuts_there", stand);
        lt_fact("gone_unseen", gone_unseen);
        lt_fact("came_back", came_back);
        lt_fact("popped_in", popped_in);
    } else if (k >= 7610 && k <= 7618) {
        hold_game_eye(k - 7610);
    } else if (k == 7620) {
        count_left_out();
    }
    return 0;
}

/* A death area, or water, is where each nut is for the few steps its end takes. */
static int32_t ends_here(LumaCall* call, int kind) {
    const char* const who = LUMA_ARG(call, 1, const char*);
    for (int i = 0; end_steps > 0 && end_kind == kind && i < nut_count; i++) {
        if (nuts[i] == who) {
            LUMA_RESULT(call, unsigned char) = 1;
            return 1;
        }
    }
    return 0;
}
static int32_t in_death(LumaCall* call, void* user) {
    (void)user;
    return ends_here(call, 0);
}
static int32_t in_water(LumaCall* call, void* user) {
    (void)user;
    return ends_here(call, 1);
}

static const LumaImport imports[] = {
    LUMA_SERVICE(view, "draw.view", "1.2"),
    LUMA_SERVICE(inspect, LUMA_INSPECT_NAME, "1.0"),
    LUMA_FUNCTION(f_view, "MR::getCameraViewMtx", "const Pos3f &()"),
    LUMA_FUNCTION(f_fovy, "MR::getFovy", "f32()"),
    LUMA_FUNCTION(f_aspect, "MR::getAspect", "f32()"),
    LUMA_FUNCTION(f_gravity, "MR::getPlayerGravity", "const Vec3f *()"),
    LUMA_FUNCTION(f_director, "MR::getClippingDirector", "ClippingDirector *()"),
    LUMA_FUNCTION(f_find, "ClippingActorHolder::find", "ClippingActorInfo *(const LiveActor *) const"),
    LUMA_FUNCTION(f_hit, "CocoNut::hit", "void(const Vec3f &, f32)"),
    LUMA_FUNCTION(f_ground_shown, "ClippingActorInfo::isGroundShown", "bool()"),
    LUMA_FIELD(at_gravity, "LiveActor.mGravity", "Vec3f"),
    LUMA_FIELD(at_flag, "LiveActor.mFlag", "LiveActorFlag"),
    LUMA_FIELD(at_holder, "ClippingDirector.mActorHolder", "ClippingActorHolder *"),
    LUMA_FIELD(at_group, "ClippingActorInfo.mViewGroup", "ViewGroupCtrlDataEntry *"),
    LUMA_FIELD(at_center, "ClippingActorInfo.mCenter", "const Vec3f *"),
    LUMA_FIELD(at_spawn, "CocoNut.mSpawnPosition", "Vec3f"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_HOOK_ON("SceneFunction::executeMovementList", "void()", LUMA_AFTER, each_step),
    LUMA_HOOK_ON("MR::isInDeath", "bool(const LiveActor *, const Vec3f &)", LUMA_BEFORE, in_death),
    LUMA_HOOK_ON("MR::isInWater", "bool(const LiveActor *, const Vec3f &)", LUMA_BEFORE, in_water),
};

LT_START({})
LUMA_MOD(imports, start, 0);
