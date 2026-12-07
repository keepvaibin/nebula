/* fm-mirror (M-056): the game's mirror reflects the main camera a mod holds (draw.view main_eye), as everything else
   that reads the camera does. HeavenlyBeachGalaxy's ColdTwinFallZone has a frozen lake mirror
   (MirrorReflectionTwinFallLake, its plane at about (4930, 15330, 38777), facing up) inside a MirrorAreaCube; the
   mirror camera works out its view (MR::getMirrorCameraViewMtx) each step the player is in the area.
   Run steps call MR::getRandom(0, 2750 + k); the hook gives 1.
   k 6: the player put 350 above the mirror's middle (MR::setPlayerPos), inside the area ("placed").
   k 1: "mirror" (MR::isExistMirrorCamera); "in_area" (MR::isPlayerInAreaObj("MirrorArea")); the mirror's plane: its
        point ("plane_x", "plane_y", "plane_z", rounded) and its normal's y (x1000, "normal_y"); the player's place,
        rounded ("player_x", "player_y", "player_z").
   k 2: main_eye 500 to the player's side and 300 up, looking at him ("main").
   k 3: the mirror's view against the reflection of the camera's view now (the main camera's, set again before the last
        step's poses): "mirror_of_camera" 1 when every rotation element is within 0.01 and the place within 0.5;
        "camera_is_main" 1 when the camera's eye is main_eye's within 1; "mirror_set" 1 when the mirror's view is not the
        identity it starts as.
   k 4: main_eye null ("main_back"). k 5, some steps on: "mirror_of_game", the same comparison with the game's own view. */
#include "../loader/lt.h"
#include <luma_draw_view.h>
#include <stdint.h>

typedef struct Vec3 {
    float x, y, z;
} Vec3;

typedef struct Mtx34 {
    float m[3][4];
} Mtx34;

static const LumaDrawViewService* view;
static const LumaFunction* get_player_pos; /* Vec3f* MR::getPlayerPos() */
static const LumaFunction* mirror_exists;  /* bool MR::isExistMirrorCamera() */
static const LumaFunction* mirror_of;      /* MirrorCamera* MR::getMirrorCamera() */
static const LumaFunction* mirror_view;    /* const Pos3f& MR::getMirrorCameraViewMtx() */
static const LumaFunction* camera_inv;     /* const Pos3f& MR::getCameraInvViewMtx() */
static const LumaFunction* set_player_pos; /* void MR::setPlayerPos(const Vec3f&) */
static const LumaFunction* in_area_obj;    /* bool MR::isPlayerInAreaObj(const char*) */
static int32_t pos_at, normal_at, plane_at; /* MirrorCamera.mMirrorPos, .mMirrorNormal, .mPlaneD */
static Vec3 main_eye_at;

static Vec3 player_pos(void) {
    const Vec3* at = 0;
    void* none[] = {0};
    get_player_pos->invoke(none, &at);
    Vec3 out = {0, 0, 0};
    if (at != 0) out = *at;
    return out;
}

static long long rounded(float v) {
    return (long long)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

static const Mtx34* matrix_of(const LumaFunction* fn) {
    const Mtx34* m = 0;
    void* none[] = {0};
    fn->invoke(none, &m);
    return m;
}

static const char* mirror(void) {
    unsigned char there = 0;
    void* none[] = {0};
    mirror_exists->invoke(none, &there);
    if (there == 0) return 0;
    const char* it = 0;
    mirror_of->invoke(none, &it);
    return it;
}

static float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vec3 column(const Mtx34* m, int c) {
    Vec3 v = {m->m[0][c], m->m[1][c], m->m[2][c]};
    return v;
}

static float absf(float v) {
    return v < 0.0f ? -v : v;
}

/* 1 when the mirror's view is the reflection of the camera's (MirrorCamera::updateViewMtx's rule): the camera's frame
   (its inverse view) reflected in the plane, its x the reflected y cross the reflected z, against the mirror view's
   inverse ([R|t]^-1 = [R^T | -R^T t]). */
static long long mirror_matches_camera(void) {
    const char* const it = mirror();
    const Mtx34* const inv = matrix_of(camera_inv);
    const Mtx34* const got = matrix_of(mirror_view);
    if (it == 0 || inv == 0 || got == 0) return -1;
    const Vec3 n = *(const Vec3*)(it + normal_at);
    const float d = *(const float*)(it + plane_at);
    Vec3 y = column(inv, 1), z = column(inv, 2), t = column(inv, 3);
    const float ky = 2.0f * dot(n, y), kz = 2.0f * dot(n, z), kt = 2.0f * (dot(n, t) + d);
    y.x -= n.x * ky, y.y -= n.y * ky, y.z -= n.z * ky;
    z.x -= n.x * kz, z.y -= n.y * kz, z.z -= n.z * kz;
    t.x -= n.x * kt, t.y -= n.y * kt, t.z -= n.z * kt;
    const Vec3 x = {y.y * z.z - y.z * z.y, y.z * z.x - y.x * z.z, y.x * z.y - y.y * z.x};
    const Vec3 want[4] = {x, y, z, t};
    /* the mirror view's inverse: rotation R^T, place -R^T t */
    for (int c = 0; c < 3; c++) {
        const Vec3 row_as_column = {got->m[c][0], got->m[c][1], got->m[c][2]};
        const float* w = &want[c].x;
        const float* g = &row_as_column.x;
        for (int r = 0; r < 3; r++) {
            if (absf(w[r] - g[r]) > 0.01f) return 0;
        }
    }
    for (int r = 0; r < 3; r++) {
        const float place = -(got->m[0][r] * got->m[0][3] + got->m[1][r] * got->m[1][3] + got->m[2][r] * got->m[2][3]);
        if (absf((&want[3].x)[r] - place) > 0.5f) return 0;
    }
    return 1;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 2750;
    if (k < 1 || k > 6) return 0;
    if (k == 6) {
        Vec3 above = {4930.0f, 15680.0f, 38777.0f};
        void* args[2] = {0, (void*)&above};
        set_player_pos->invoke(args, 0);
        lt_fact("placed", 1);
    }
    if (k == 1) {
        const char* const it = mirror();
        lt_fact("mirror", it != 0);
        unsigned char inside = 0;
        const char* area = "MirrorArea";
        void* area_args[2] = {0, &area};
        in_area_obj->invoke(area_args, &inside);
        lt_fact("in_area", inside != 0);
        if (it != 0) {
            const Vec3 pos = *(const Vec3*)(it + pos_at);
            const Vec3 n = *(const Vec3*)(it + normal_at);
            lt_fact("plane_x", rounded(pos.x));
            lt_fact("plane_y", rounded(pos.y));
            lt_fact("plane_z", rounded(pos.z));
            lt_fact("normal_y", rounded(n.y * 1000.0f));
        }
        const Vec3 p = player_pos();
        lt_fact("player_x", rounded(p.x));
        lt_fact("player_y", rounded(p.y));
        lt_fact("player_z", rounded(p.z));
    }
    if (k == 2) {
        const Vec3 p = player_pos();
        LumaDrawViewEye eye = {.eye = {p.x + 500.0f, p.y + 300.0f, p.z}, .at = {p.x, p.y, p.z}, .up = {0.0f, 1.0f, 0.0f},
                               .fov_y = 50.0f};
        main_eye_at.x = eye.eye[0], main_eye_at.y = eye.eye[1], main_eye_at.z = eye.eye[2];
        lt_fact("main", view->main_eye(lt_mod, &eye));
    }
    if (k == 3) {
        const Mtx34* const inv = matrix_of(camera_inv);
        const Mtx34* const got = matrix_of(mirror_view);
        lt_fact("camera_is_main", inv != 0 && absf(inv->m[0][3] - main_eye_at.x) < 1.0f &&
                                      absf(inv->m[1][3] - main_eye_at.y) < 1.0f && absf(inv->m[2][3] - main_eye_at.z) < 1.0f);
        lt_fact("mirror_set", got != 0 && (absf(got->m[0][3]) + absf(got->m[1][3]) + absf(got->m[2][3]) > 0.0f ||
                                           absf(got->m[0][0] - 1.0f) > 0.0f));
        lt_fact("mirror_of_camera", mirror_matches_camera());
    }
    if (k == 4) lt_fact("main_back", view->main_eye(lt_mod, 0));
    if (k == 5) lt_fact("mirror_of_game", mirror_matches_camera());
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(view, LUMA_DRAW_VIEW_NAME, "1.0"),
    LUMA_FUNCTION(get_player_pos, "MR::getPlayerPos", "Vec3f *()"),
    LUMA_FUNCTION(mirror_exists, "MR::isExistMirrorCamera", "bool()"),
    LUMA_FUNCTION(mirror_of, "MR::getMirrorCamera", "MirrorCamera *()"),
    LUMA_FUNCTION(mirror_view, "MR::getMirrorCameraViewMtx", "const Pos3f &()"),
    LUMA_FUNCTION(camera_inv, "MR::getCameraInvViewMtx", "const Pos3f &()"),
    LUMA_FUNCTION(set_player_pos, "MR::setPlayerPos", "void(const Vec3f &)"),
    LUMA_FUNCTION(in_area_obj, "MR::isPlayerInAreaObj", "bool(const char *)"),
    LUMA_FIELD(pos_at, "MirrorCamera.mMirrorPos", "Vec3f"),
    LUMA_FIELD(normal_at, "MirrorCamera.mMirrorNormal", "Vec3f"),
    LUMA_FIELD(plane_at, "MirrorCamera.mPlaneD", "f32"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};
LT_START({})
LUMA_MOD(imports, start, 0);
