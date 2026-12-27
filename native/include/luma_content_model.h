/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's content.model service (docs/modding/how-tos/adding-models.md): a model drawn with an actor of the game,
   following its base, one of its joints, or its whole skeleton by joint name; shown, hidden, detached; the player's
   parts listed. 1.2: an attached model moved, its materials shown, hidden and given other textures, and any actor's
   joint read. 1.3: an attached model's joints posed by the mod. Import: LUMA_SERVICE(slot, "content.model", "1.0"). */
#ifndef LUMA_CONTENT_MODEL_H
#define LUMA_CONTENT_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#include "luma_content.h"
#include "luma_draw.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_CONTENT_MODEL_NAME "content.model"
#define LUMA_CONTENT_MODEL_MAJOR 1u
#define LUMA_CONTENT_MODEL_MINOR 3u

/* Models one mod has attached and not yet detached, at once. */
#define LUMA_CONTENT_MODEL_MOST 64u
/* Textures one attached model holds in place of its own, at once. */
#define LUMA_CONTENT_MODEL_TEXTURES_MOST 16u
/* 1.3: joints of one attached model posed by set_joint_pose, at once. */
#define LUMA_CONTENT_MODEL_POSES_MOST 16u

/* A model a mod attached: owned by the mod, ended by detach, by its actor's death, by its scene's end, or by the
   mod's. */
typedef LumaHandle LumaContentModel;

/* What an attached model follows. */
typedef enum LumaContentModelFollow {
    LUMA_CONTENT_MODEL_ACTOR = 0,    /* the actor's base (its position, rotation and scale) */
    LUMA_CONTENT_MODEL_JOINT = 1,    /* one joint (or socket) of the actor, named by `joint` */
    LUMA_CONTENT_MODEL_SKELETON = 2  /* each joint of the model takes the actor's joint of its name, every frame; a
                                        joint with no such name on the actor moves with its own parent */
} LumaContentModelFollow;

/* One of the player's parts: a model of its own the game draws at a joint of the body. */
typedef struct LumaPlayerPart {
    uint32_t size;     /* sizeof(LumaPlayerPart) as the mod was built */
    const char* name;  /* "MarioHandR": the model, ObjectData/<name>.arc */
    const char* joint; /* the body's joint it is drawn at ("HandR"); "" for one drawn at the base */
} LumaPlayerPart;      /* 1.0: 24 bytes on 64-bit */

/* A place with a size: a position, a turn in degrees (X, Y, Z, composed as the game composes a joint's) and a scale.
   set_place takes one in the space the model follows (the actor's base for a skeleton; scale 1, 1, 1: the size it was
   attached at); joint_pose gives a joint's in the world. */
typedef struct LumaContentModelPose {
    uint32_t size; /* sizeof(LumaContentModelPose) as the mod was built */
    float pos[3];
    float rot[3];
    float scale[3];
} LumaContentModelPose; /* 1.2: 40 bytes */

typedef struct LumaContentModelService {
    LumaServiceTable base;
    /* 1.0. Game thread. The model `model` drawn with `actor`, following as `follow` says: the joint `joint` (null: the
       actor's base) for LUMA_CONTENT_MODEL_JOINT, offset and turned by `place` (null: none; ignored by
       LUMA_CONTENT_MODEL_SKELETON). It is drawn as the game draws its own models (the game's lights, shadows and
       draw order), hidden while the actor is hidden or clipped. LUMA_OK and *out. A model in no store: the placeholder
       model, LUMA_OK, and Content.MissingModel in the mod log; a joint the actor's model lacks: its base, LUMA_OK, and
       Content.MissingJoint. A null or dead actor, an actor that is not one or has no model, an empty name, a follow
       outside the enum, a null out, a place with a value that is not a number: LUMA_E_ARGUMENT, reported; a place below
       1.0's size: LUMA_E_ARGUMENT, reported (Service.StructSize); LUMA_CONTENT_MODEL_MOST attached: LUMA_E_LIMIT,
       reported. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*attach)(const LumaMod* mod, LumaActor actor, LumaModelName model, LumaContentModelFollow follow,
                      const char* joint, const LumaPlace* place, LumaContentModel* out);
    /* 1.0. Game thread. Stops drawing it; the handle ends. LUMA_OK; an ended handle: LUMA_E_HANDLE, reported; off the
       game thread: LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*detach)(const LumaMod* mod, LumaContentModel model);
    /* 1.0. Game thread. Shown (`on` true) or hidden (false); hidden with its actor as well. LUMA_OK; an ended handle:
       LUMA_E_HANDLE, reported; off the game thread: LUMA_E_THREAD, reported; while the game takes the mod out:
       LUMA_E_CANCELLED. */
    int32_t (*show)(const LumaMod* mod, LumaContentModel model, bool on);
    /* 1.0. Any thread. The player's parts, the first `count` into `parts` (each one's size set by the mod; null when
       count is 0), and their number in *total (null: not wanted). LUMA_OK; a part's size below 1.0's, or a null parts
       with a count: LUMA_E_ARGUMENT, reported (Service.StructSize). */
    int32_t (*player_parts)(const LumaMod* mod, LumaPlayerPart* parts, uint32_t count, uint32_t* total);
    /* 1.1. Game thread. A parameter of a material shader (content/materials.md): the attached model's material
       `material` takes `rgba` (four floats; a float parameter reads the first) as its parameter `param`, on this model
       only, until it is set again or a clip that moves that colour plays. The cook names each parameter's place in
       <model>.params beside the model: places 0 to 2 hold -4 to 4, places 3 to 6 hold 0 to 1, both in 255ths; a value
       outside is held to them. LUMA_OK. A material or parameter the model's parameters lack, or a model that shows
       nothing: LUMA_E_NOT_FOUND, Content.MissingParam in the mod log. An ended handle: LUMA_E_HANDLE, reported; a null
       material, param or rgba, or a value that is not a number: LUMA_E_ARGUMENT, reported. Off the game thread:
       LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED.
       1.2. A mod's glTF material also takes three parameters of its own, where the cook lists none of the name:
       "base_color" (red, green, blue as they are seen, 0 to 1), "alpha" (the first float, 0 to 1; a material exported
       with alphaMode BLEND fades, MASK cuts at its cutoff, OPAQUE has none) and "emissive" (the colour added after the
       light; a material exported with an emissive factor above 0 has it). One a material has not:
       LUMA_E_NOT_FOUND, Content.MissingParam. */
    int32_t (*set_param)(const LumaMod* mod, LumaContentModel model, const char* material, const char* param,
                         const float* rgba);
    /* 1.2. Game thread. The model's place from now on in the space it follows (the joint's, or the actor's base):
       `place`'s position, turn and scale in place of attach's. It lasts until set again, through hide and show, and the
       picture moves with it between the game's steps as with everything else. A model that follows a skeleton keeps the
       actor's pose and is moved, turned and sized as a whole on top of it, about the actor's base (a character's feet);
       the actor and its joints stay as they are, so what follows one of them (another model, a Mii's head) does not
       move with it. LUMA_OK. An ended handle: LUMA_E_HANDLE, reported; a null place, one below
       1.2's size, or a value that is not a number: LUMA_E_ARGUMENT, reported. Off the game thread: LUMA_E_THREAD,
       reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*set_place)(const LumaMod* mod, LumaContentModel model, const LumaContentModelPose* place);
    /* 1.2. Game thread. The meshes drawn with the material `material` shown (`on` true) or hidden, on this model only;
       until set again, through hide and show. LUMA_OK. A material the model lacks, or a model that shows nothing:
       LUMA_E_NOT_FOUND, Content.MissingMaterial in the mod log. An ended handle: LUMA_E_HANDLE, reported; a null
       material: LUMA_E_ARGUMENT, reported. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod
       out: LUMA_E_CANCELLED. */
    int32_t (*set_material_visible)(const LumaMod* mod, LumaContentModel model, const char* material, bool on);
    /* 1.2. Game thread. The material `material` reads `texture` (a texture of the draw service that is this mod's) in
       place of its texture in map `slot`, 0 to 7 (0: the base colour of a glTF material), on this model only; until set
       again, through hide and show. A clip that moves that map's texture wins while it plays another. The model keeps
       the texture alive while it shows it, also past draw.texture_free, and lets it go when the handle ends. LUMA_OK.
       A material the model lacks: LUMA_E_NOT_FOUND, Content.MissingMaterial; a slot the material does not read:
       LUMA_E_NOT_FOUND, not reported. An ended model or texture handle: LUMA_E_HANDLE, reported; a null material or a
       slot above 7: LUMA_E_ARGUMENT, reported; a model holding LUMA_CONTENT_MODEL_TEXTURES_MOST textures:
       LUMA_E_LIMIT, reported. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod out:
       LUMA_E_CANCELLED. */
    int32_t (*set_texture)(const LumaMod* mod, LumaContentModel model, const char* material, uint32_t slot,
                           LumaDrawTexture texture);
    /* 1.2. Game thread. The joint `joint` of the actor's model in the world, as the game's last step posed it (the
       same at every frame rate: the pose is the step's, not the picture's between two steps; a call from `on step` or
       `on frame` reads the step before the one being made). LUMA_OK and *out (its size set by the mod). A joint the
       model lacks: LUMA_E_NOT_FOUND, not reported. A null or dead actor, an actor that is not one or has no model, an
       empty joint, a null out or one below 1.2's size: LUMA_E_ARGUMENT, reported. Off the game thread: LUMA_E_THREAD,
       reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*joint_pose)(const LumaMod* mod, LumaActor actor, const char* joint, LumaContentModelPose* out);
    /* 1.2. Game thread. Lets every mod change this model's look from now on: show, set_param, set_place,
       set_material_visible and set_texture take its handle from any mod (a library hands its caller a model so);
       detach stays with the mod that attached it. What another mod's set_texture gave goes back when that mod ends.
       LUMA_OK. An ended handle, or one of another mod: LUMA_E_HANDLE, reported. Off the game thread:
       LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*share)(const LumaMod* mod, LumaContentModel model);
    /* 1.3. Game thread. The joint `joint` (null: every joint the model holds, with a null pose) of the attached
       model stands at `pose` (null: the joint given back) in the world (its size set by the mod; position, turn and scale as joint_pose gives them) from the game's next step on, whatever the model's clip
       or the actor's skeleton does; the joints below it keep their places relative to it. Set it again each step for a
       joint that moves (a head that looks, a hand that reaches). LUMA_OK. A joint the model lacks, or a model that shows nothing:
       LUMA_E_NOT_FOUND, Content.MissingJoint in the mod log. An ended handle: LUMA_E_HANDLE, reported; a null joint
       with a pose, a pose below this size or with a value that is not a number: LUMA_E_ARGUMENT, reported; more than
       LUMA_CONTENT_MODEL_POSES_MOST joints of one model: LUMA_E_LIMIT, reported. Off the game thread:
       LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED. A shared model takes it from
       any mod; a mod's end gives back the joints it posed. */
    int32_t (*set_joint_pose)(const LumaMod* mod, LumaContentModel model, const char* joint,
                              const LumaContentModelPose* pose);
} LumaContentModelService;

#ifdef __cplusplus
}
#endif

#endif
