/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's inspect service: what the game has loaded, read for tools (a stage list, the scene's actors, collision
   and gravity near a point), and two dev conveniences (reload the scenario, set the Observatory's Grand Star count).
   No permission, except set_grand_stars outside Dev Mode (permission "inspect.progress"). Import:
   LUMA_SERVICE(slot, "inspect", "1.0"). Every call is the game thread's; strings are UTF-8 with a NUL, cut at a
   character's end to fit. */
#ifndef LUMA_INSPECT_H
#define LUMA_INSPECT_H

#include <stdint.h>

#include "luma_content.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_INSPECT_NAME "inspect"
#define LUMA_INSPECT_MAJOR 1u
#define LUMA_INSPECT_MINOR 1u
#define LUMA_INSPECT_PROGRESS_PERMISSION "inspect.progress"

/* The most triangles one collision_near gives. */
#define LUMA_INSPECT_TRIS_MOST 4096u
/* The Grand Stars the Observatory counts. */
#define LUMA_INSPECT_GRAND_STARS_MOST 6u

/* A stage of the game, as the game's stage list has it, with the mods' stages added. */
typedef struct LumaInspectStage {
    uint32_t size;        /* sizeof(LumaInspectStage) as the mod was built */
    char name[64];        /* the stage's file name, e.g. "CosmosGardenGalaxy" */
    char display[128];    /* its name in the player's language */
    uint32_t scenarios;   /* its scenarios, 1 to 8 */
    uint32_t modded;      /* 1: a running mod adds or changes it */
    char stars[8][96];    /* each scenario's star name in the player's language; "" past `scenarios` */
} LumaInspectStage;       /* 1.0: 972 bytes */

/* Where the game is now. */
typedef struct LumaInspectNow {
    uint32_t size;        /* sizeof(LumaInspectNow) as the mod was built */
    char stage[64];       /* the stage's file name */
    uint32_t scenario;    /* 1 to 8 */
    uint32_t zone_count;  /* zones loaded */
    uint32_t grand_stars; /* as grand_stars gives it */
} LumaInspectNow;         /* 1.0: 80 bytes */

/* An actor of the scene. */
typedef struct LumaInspectActor {
    uint32_t size;        /* sizeof(LumaInspectActor) as the mod was built */
    uint32_t alive;       /* 1: not dead or killed */
    uint64_t handle;      /* stable while the actor lives; for pick_actor and the mod's own bookkeeping only */
    char name[64];        /* its placement name (the object's name in the stage's tables) */
    char klass[64];       /* the kind of actor it is, as the game names it */
    char nerve[64];       /* the state it is in now; "" when it has none */
    float pos[3];         /* world units */
    float rot[3];         /* degrees */
    float scale[3];
    float velocity[3];    /* world units a step */
    uint32_t clipped;     /* 1: not drawn this frame (out of view or out of range) */
    float sensor_radius;  /* its body sensor's radius; 0 without one */
} LumaInspectActor;       /* 1.0: 264 bytes */

/* A collision triangle's surface. */
typedef enum LumaInspectSurface {
    LUMA_INSPECT_FLOOR = 0,
    LUMA_INSPECT_WALL = 1,
    LUMA_INSPECT_CEILING = 2,
    LUMA_INSPECT_WATER = 3,
    LUMA_INSPECT_HAZARD = 4,
    LUMA_INSPECT_ICE = 5,
    LUMA_INSPECT_SAND = 6,
    LUMA_INSPECT_LAVA = 7
} LumaInspectSurface;

/* A collision triangle. */
typedef struct LumaInspectTri {
    uint32_t size;              /* sizeof(LumaInspectTri) as the mod was built */
    LumaInspectSurface surface; /* 4 bytes, a C enum */
    float v[3][3];              /* its corners, world units */
    float normal[3];
    uint32_t attribute;         /* the collision file's own attribute bits */
    uint32_t reserved;          /* 0 */
} LumaInspectTri;               /* 1.0: 64 bytes */

/* A gravity field. */
typedef struct LumaInspectGravity {
    uint32_t size;        /* sizeof(LumaInspectGravity) as the mod was built */
    uint32_t kind;        /* 0 parallel, 1 sphere, 2 cube, 3 disk, 4 cone, 5 cylinder, 6 wire, 7 other */
    float pos[3];         /* its centre, world units */
    float range;          /* its reach; 0: everywhere */
    int32_t priority;     /* the higher wins where fields overlap */
    float sample[3];      /* the pull it gives at the asked centre (a unit vector), 0 0 0 when it does not reach it */
    char klass[48];       /* the kind of field as the game names it */
    uint32_t reserved;    /* 0 */
} LumaInspectGravity;     /* 1.0: 92 bytes */

/* 1.1. An area's shape. */
typedef enum LumaInspectAreaShape {
    LUMA_INSPECT_AREA_BOX = 0,
    LUMA_INSPECT_AREA_SPHERE = 1,
    LUMA_INSPECT_AREA_CYLINDER = 2,
    LUMA_INSPECT_AREA_BOWL = 3,
    LUMA_INSPECT_AREA_OTHER = 4
} LumaInspectAreaShape;

/* 1.1. A switch of an area that is on, in LumaInspectArea.switches. */
#define LUMA_INSPECT_AREA_SWITCH_A 1u
#define LUMA_INSPECT_AREA_SWITCH_B 2u

/* 1.1. An invisible volume of the stage (water, death, camera, message and the other areas). */
typedef struct LumaInspectArea {
    uint32_t size;       /* sizeof(LumaInspectArea) as the mod was built */
    uint32_t shape;      /* a LumaInspectAreaShape */
    uint32_t valid;      /* 1: it works now */
    uint32_t switches;   /* LUMA_INSPECT_AREA_SWITCH_A and _B when its switch is on */
    char name[64];       /* its kind as the game names it, e.g. "DeathArea" */
    float pos[3];        /* world units: the placement's point */
    float rot[3];        /* degrees; 0 0 0 for a sphere, a cylinder and a bowl */
    float box_min[3];    /* a box: its corners from pos before rot; else 0 */
    float box_max[3];
    float radius;        /* a sphere, a cylinder or a bowl; else 0 */
    float height;        /* a cylinder; else 0 */
    float up[3];         /* a sphere, a cylinder or a bowl: its axis; else 0 */
    int32_t arg0;        /* the placement's Obj_arg0 to Obj_arg7 */
    int32_t arg1;
    int32_t arg2;
    int32_t arg3;
    int32_t arg4;
    int32_t arg5;
    int32_t arg6;
    int32_t arg7;
} LumaInspectArea;       /* 1.1: 180 bytes */

/* 1.1. A hit sensor of an actor: the sphere it touches others with. */
typedef struct LumaInspectSensor {
    uint32_t size;       /* sizeof(LumaInspectSensor) as the mod was built */
    uint32_t type;       /* the game's own number for the kind of sensor */
    uint32_t valid;      /* 1: it takes part now */
    float radius;        /* world units */
    float pos[3];
    char name[32];       /* as the actor names it, e.g. "body" */
} LumaInspectSensor;     /* 1.1: 60 bytes */

/* 1.1. The rail an actor rides. */
typedef struct LumaInspectRail {
    uint32_t size;       /* sizeof(LumaInspectRail) as the mod was built */
    uint32_t points;     /* its control points */
    uint32_t loop;       /* 1: it closes on itself */
    float length;        /* world units */
    float coord;         /* where the actor is on it, 0 to length */
    float speed;         /* world units a step */
} LumaInspectRail;       /* 1.1: 24 bytes */

/* 1.1. A point. */
typedef struct LumaInspectPoint {
    uint32_t size;       /* sizeof(LumaInspectPoint) as the mod was built */
    float pos[3];
} LumaInspectPoint;      /* 1.1: 16 bytes */

/* 1.1. A stage switch that is on. */
typedef struct LumaInspectSwitch {
    uint32_t size;       /* sizeof(LumaInspectSwitch) as the mod was built */
    int32_t zone;        /* the zone it belongs to; -1: one of the stage's shared switches (1000 and up in a placement) */
    uint32_t number;     /* its number; a shared switch's without the 1000 */
} LumaInspectSwitch;     /* 1.1: 12 bytes */

typedef struct LumaInspectService {
    LumaServiceTable base;
    /* 1.0. The stages into out[] (up to capacity; each out[i].size set by the caller), in the game's order then the
       mods' stages, and how many there are into *count (may exceed capacity). LUMA_OK; a null count, a null out with
       capacity above 0, a size below 1.0's: LUMA_E_ARGUMENT, reported. */
    int32_t (*stage_list)(const LumaMod* mod, LumaInspectStage* out, uint32_t capacity, uint32_t* count);
    /* 1.0. Where the game is now into *out. LUMA_OK; outside a stage (the title, the file select, loading):
       LUMA_E_STATE (an answer, not reported); a null out or a size below 1.0's: LUMA_E_ARGUMENT, reported. */
    int32_t (*stage_current)(const LumaMod* mod, LumaInspectNow* out);
    /* 1.0. Starts the current scenario again at the next frame, as the game's own restart does (no save written).
       LUMA_OK; outside a stage: LUMA_E_STATE (an answer, not reported). */
    int32_t (*stage_reload)(const LumaMod* mod);
    /* 1.0. The Grand Stars the Observatory counts now (0 to 6) into *out: the save's, or the count set_grand_stars
       gave this session. LUMA_OK; a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*grand_stars)(const LumaMod* mod, uint32_t* out);
    /* 1.0. The Observatory shows `count` Grand Stars (its domes, beacon and light: Grand Stars 1 to `count`) for this
       session, from its next load; 0 shows none. The save never changes for it. LUMA_OK; a count past 6:
       LUMA_E_ARGUMENT, reported; outside Dev Mode without the permission "inspect.progress": LUMA_E_DENIED,
       reported (Inspect.ProgressDenied). */
    int32_t (*set_grand_stars)(const LumaMod* mod, uint32_t count);
    /* 1.0. The scene's actors into out[] (up to capacity; each out[i].size set by the caller), in the scene's order,
       and how many there are into *count (may exceed capacity). LUMA_OK; outside a stage: LUMA_E_STATE (an answer,
       not reported); a null count, a null out with capacity above 0, a size below 1.0's: LUMA_E_ARGUMENT, reported. */
    int32_t (*scene_actors)(const LumaMod* mod, LumaInspectActor* out, uint32_t capacity, uint32_t* count);
    /* 1.0. The first actor whose body sensor the ray from `origin` along `dir` (need not be of length 1) meets within
       `max_dist` into *out. LUMA_OK; nothing met: LUMA_E_NOT_FOUND (an answer, not reported); outside a stage:
       LUMA_E_STATE; a null origin, dir or out, a dir of length 0, a number not finite, max_dist not above 0:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*pick_actor)(const LumaMod* mod, const float origin[3], const float dir[3], float max_dist,
                          LumaInspectActor* out);
    /* 1.0. The collision triangles touching the sphere at `center` of `radius` into out[] (up to capacity, at most
       LUMA_INSPECT_TRIS_MOST), nearest first, and how many touch it into *count (may exceed capacity). LUMA_OK;
       outside a stage: LUMA_E_STATE; a capacity past the most, a radius not above 0 or past 100000, a null center or
       count, a null out with capacity above 0, a size below 1.0's: LUMA_E_ARGUMENT, reported. */
    int32_t (*collision_near)(const LumaMod* mod, const float center[3], float radius, LumaInspectTri* out,
                              uint32_t capacity, uint32_t* count);
    /* 1.0. The gravity fields whose reach meets the sphere at `center` of `radius` into out[], highest priority
       first, and how many there are into *count (may exceed capacity). As collision_near for its answers. */
    int32_t (*gravity_fields)(const LumaMod* mod, const float center[3], float radius, LumaInspectGravity* out,
                              uint32_t capacity, uint32_t* count);
    /* 1.1. The stage's areas into out[] (up to capacity; each out[i].size set by the caller) and how many there are
       into *count (may exceed capacity). LUMA_OK; outside a stage: LUMA_E_STATE, not reported; a null count, a
       null out with capacity above 0, a size below 1.1's: LUMA_E_ARGUMENT, reported. */
    int32_t (*areas)(const LumaMod* mod, LumaInspectArea* out, uint32_t capacity, uint32_t* count);
    /* 1.1. The hit sensors of the actor `actor` (a handle of scene_actors or pick_actor), as areas. LUMA_OK; a handle
       that no actor of the scene has: LUMA_E_NOT_FOUND, not reported; else as areas. */
    int32_t (*hit_sensors)(const LumaMod* mod, uint64_t actor, LumaInspectSensor* out, uint32_t capacity, uint32_t* count);
    /* 1.1. The rail `actor` rides into *out. LUMA_OK; no such actor, or one with no rail: LUMA_E_NOT_FOUND, not
       reported; outside a stage: LUMA_E_STATE; a null out or a size below 1.1's: LUMA_E_ARGUMENT, reported. */
    int32_t (*rail)(const LumaMod* mod, uint64_t actor, LumaInspectRail* out);
    /* 1.1. The control points of that rail into out[], in order, and how many there are into *count. LUMA_OK;
       else as areas and rail. */
    int32_t (*rail_points)(const LumaMod* mod, uint64_t actor, LumaInspectPoint* out, uint32_t capacity, uint32_t* count);
    /* 1.1. The point of that rail at `coord` (0 to its length) into *out: the curve itself, between its control
       points. LUMA_OK; a coord out of range or not finite: LUMA_E_ARGUMENT, reported; no such actor or rail:
       LUMA_E_NOT_FOUND, not reported; else as rail. */
    int32_t (*rail_position)(const LumaMod* mod, uint64_t actor, float coord, LumaInspectPoint* out);
    /* 1.1. *on 1 when the stage switch `number` of `zone` is on (zone -1: a shared one, its number without the 1000).
       LUMA_OK, with 0 for a switch nothing has set; outside a stage: LUMA_E_STATE; a null on, a zone below -1:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*switch_on)(const LumaMod* mod, int32_t zone, uint32_t number, uint32_t* on);
    /* 1.1. Every stage switch that is on into out[], shared ones first, then by zone. LUMA_OK; else as
       areas. */
    int32_t (*switches)(const LumaMod* mod, LumaInspectSwitch* out, uint32_t capacity, uint32_t* count);
    /* 1.1. The actor of the handle `actor` into *out, to give to the services that take a LumaActor. LUMA_OK; no
       actor of the scene has it (it is gone): LUMA_E_NOT_FOUND, not reported; outside a stage: LUMA_E_STATE; a null
       out: LUMA_E_ARGUMENT, reported. The actor is good while the scene keeps it: take it again each frame. */
    int32_t (*actor_from_handle)(const LumaMod* mod, uint64_t actor, LumaActor* out);
    /* 1.1. What scene_actors says of that one actor, into *out. LUMA_OK; no actor of the scene has it: LUMA_E_NOT_FOUND, not reported; else
       as actor_from_handle. */
    int32_t (*actor)(const LumaMod* mod, uint64_t actor, LumaInspectActor* out);
} LumaInspectService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_INSPECT_H */
