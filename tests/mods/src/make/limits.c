/* G8.4's conformance mod (P-192, P-148): actors and classes far past the largest scene's numbers, none dropped.

   mk-limits: in start it defines 1000 classes of its own (LcLim0000 to LcLim0999, each from JetTurtle); every one has
   its own number, class_of finds it by name, and the numbers are all different. After
   StageDataHolder::initPlacementMario (the scene making its objects) it makes 4096 Kuribo in four calls of 1024, in a
   grid tight enough that each one's body touches its neighbours' (each sensor's list of touching sensors grows past its
   group size, P-148): every one made, of class Kuribo and alive. It makes one object of the last class defined, whose
   class is that class. At the harness's call (MR::getRandom(0, 1409)) the scene has run 150 frames with all of them. */
#include "../loader/lt.h"

#define CLASSES 1000
#define PER_CALL 1024
#define CALLS 4
#define ACTORS (PER_CALL * CALLS)
#define GRID 64

static int32_t f_flag, f_dead;
static int32_t c_kuribo;
static int32_t numbers[CLASSES];
static char names[CLASSES][12];
static void* made[ACTORS];
static LumaMakePlace places[PER_CALL];

static int is_dead(void* object) {
    return *((const unsigned char*)object + f_flag + f_dead) != 0;
}

static void name_of(char* out, int32_t i) {
    const char* const stem = "LcLim";
    int k = 0;
    for (; stem[k] != 0; k++) {
        out[k] = stem[k];
    }
    out[k++] = (char)('0' + i / 1000 % 10);
    out[k++] = (char)('0' + i / 100 % 10);
    out[k++] = (char)('0' + i / 10 % 10);
    out[k++] = (char)('0' + i % 10);
    out[k] = 0;
}

static void place_at(LumaMakePlace* p, int32_t i) {
    p->size = sizeof(LumaMakePlace);
    /* 60 units apart: a Kuribo's body sensor reaches past its neighbours. */
    p->pos[0] = 1000.0f + 60.0f * (float)(i % GRID);
    p->pos[1] = 500.0f + 40.0f * (float)(i / (GRID * GRID));
    p->pos[2] = -300.0f - 60.0f * (float)(i / GRID % GRID);
    p->rot[0] = p->rot[1] = p->rot[2] = 0.0f;
    p->scale[0] = p->scale[1] = p->scale[2] = 1.0f;
    for (int k = 0; k < 8; k++) {
        p->args[k] = -1;
    }
}

static int32_t on_mario(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    /* Every scene that makes its objects: the stage's are the ones the call at frame 150 finds. */
    int32_t total = 0;
    for (int32_t c = 0; c < CALLS; c++) {
        for (int32_t i = 0; i < PER_CALL; i++) {
            place_at(&places[i], c * PER_CALL + i);
        }
        total += lt_core->make(lt_mod, "Kuribo", PER_CALL, places, 0, &made[c * PER_CALL]);
    }
    lt_fact("made", total);
    int32_t present = 0, class_ok = 1, alive = 1;
    for (int32_t i = 0; i < ACTORS; i++) {
        if (made[i] == 0) {
            class_ok = alive = 0;
            continue;
        }
        present++;
        class_ok &= lt_core->own_class(lt_mod, made[i]) == c_kuribo;
        alive &= !is_dead(made[i]);
    }
    lt_fact("present", present);
    lt_fact("class_ok", class_ok);
    lt_fact("alive_ok", alive);
    void* last = 0;
    place_at(&places[0], 0);
    lt_fact("last_made", lt_core->make(lt_mod, names[CLASSES - 1], 1, &places[0], 0, &last));
    lt_fact("last_class", last != 0 && lt_core->own_class(lt_mod, last) == numbers[CLASSES - 1]);
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 1409) {
        return 0;
    }
    int32_t present = 0;
    for (int32_t i = 0; i < ACTORS; i++) {
        present += made[i] != 0;
    }
    lt_fact("ran", present);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_HOOK_ON("StageDataHolder::initPlacementMario", "void()", LUMA_AFTER, on_mario),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_FIELD(f_flag, "LiveActor.mFlag", "LiveActorFlag"),
    LUMA_FIELD(f_dead, "LiveActorFlag.mIsDead", "bool"),
    LUMA_CLASS(c_kuribo, "Kuribo"),
};

/* In start: the classes, each by its own name (a function: LT_START takes one argument). */
static void define_all(const LumaCore* core, const LumaMod* mod) {
    int32_t defined = 0, found = 1, distinct = 1;
    for (int32_t i = 0; i < CLASSES; i++) {
        name_of(names[i], i);
        LumaClassDef d = {.size = sizeof(LumaClassDef), .name = names[i], .base = "JetTurtle"};
        numbers[i] = core->define_class(mod, &d);
        if (numbers[i] < 0) {
            found = distinct = 0;
            continue;
        }
        defined++;
        found &= core->class_of(names[i]) == numbers[i];
        distinct &= i == 0 || numbers[i] > numbers[i - 1];
    }
    lt_fact("defined", defined);
    lt_fact("found", found);
    lt_fact("distinct", distinct);
}

LT_START(define_all(core, mod))
LUMA_MOD(imports, start, 0);
