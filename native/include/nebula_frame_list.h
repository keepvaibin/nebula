/* What a game frame hands the renderer: passes in draw order, each naming a range of items, and the blocks, views, light
   sets and constants those items read. The game builds it in memory it owns and hands it over by pointer (submit_frame); the
   renderer reads it until it releases it (`released`), keeping the last two to interpolate between.

   Plain C structs, used by the game module and the host. */
#ifndef NEBULA_FRAME_LIST_H
#define NEBULA_FRAME_LIST_H

#include "luma_draw_native.h"

#include <stdint.h>
#include "nebula_limits.h"
#include "nebula_screen_lens_record.h"

#ifdef __cplusplus
extern "C" {
#endif


/* What a camera is for: two frames' cameras pair by this. */
enum { NEBULA_CAMERA_SCENE = 0, NEBULA_CAMERA_MIRROR = 1, NEBULA_CAMERA_OTHER = 2, NEBULA_CAMERA_SHADOW = 3, NEBULA_CAMERA_ROLE_COUNT = 4 };

/* A camera: eye from world, for the blocks made under it. */
typedef struct NebulaFrameCamera {
    float view[3][4];
    uint32_t role;
} NebulaFrameCamera;

/* How draws project and which part of the target they cover, one record. `projection`: the whole matrix in the host's
   depth terms (clip z / w from 1 at the near plane to 0 at the far one); `near_z`, `far_z`, `fov_y`: a perspective view's
   planes and vertical field of view in radians as the game built it, 0 for an orthographic one. */
typedef struct NebulaFrameView {
    float projection[4][4];
    float near_z;
    float far_z;
    float fov_y;
    float viewport[6]; /* left, top, width, height (NEBULA_FRAME_UNITS: all of the pass's target), near, far */
    float scissor[4];  /* left, top, width, height */
    uint8_t orthographic;
    uint8_t reserved[3];
    uint32_t move;     /* 1 + the index of its move in the list's moves; 0: drawn where the step put it */
    /* A plane in the view's eye space (a x + b y + c z + d >= 0 kept) the projection's near plane lies on (an oblique
       near plane: the mirror's view, W4b), or all 0: none. Only the projection's depth row moved onto it: its w row is
       the eye distance as before, so fog and anything reading the eye distance from w stay linear, while the depth
       buffer's values no longer follow near_z and far_z (no depth of such a view may be turned back into a distance by
       them). */
    float clip_plane[4];
} NebulaFrameView;

/* What a view's draws follow at the picture's moment, not the step's (P-078, P-163): the render thread moves them by the
   newest pointer's (or finger's) distance from `from`, on the axes `axes` names, the newest first held to `least`..`most`.
   Positions are the input sample's pointer terms, -1..1 across the picture, right and down; `units`: the view's own units
   (before its projection) per one of them, across and down. With NEBULA_MOVE_WEIGHTED each vertex moves by that distance
   times weight . (x, y, z, 1), its place in the view's units (A2.6): (0, 0, 1, 0) moves a vertex by its depth (a trail drawn
   with its head at depth 1 and the rest at 0), a plane 0 at one end of a line and 1 at the other stretches the line (a
   tether held at its object); without it the whole view moves. The game's rules keep the step's position. */
enum {
    NEBULA_MOVE_POINTER = 0, /* player 1's pointer */
    NEBULA_MOVE_FINGER = 1,  /* the finger on a touch screen, as Nebula's menus take it */
};
enum {
    NEBULA_MOVE_ACROSS = 1u << 0,
    NEBULA_MOVE_DOWN = 1u << 1,
    NEBULA_MOVE_WEIGHTED = 1u << 2, /* each vertex by `weight` (above) */
};
typedef struct NebulaFrameMove {
    uint32_t source; /* NEBULA_MOVE_POINTER, NEBULA_MOVE_FINGER */
    uint32_t axes;   /* NEBULA_MOVE_ACROSS, NEBULA_MOVE_DOWN */
    float from[2];
    float least[2];
    float most[2];
    float units[2];
    float weight[4]; /* NEBULA_MOVE_WEIGHTED: x, y, z and 1's terms of the share of the move a vertex takes */
} NebulaFrameMove;

/* A light of a light set, as the shaders read it (program.hlsli light_term): colour as 0-255 floats, attenuation terms,
   position and direction in the world, or in eye space for a light that follows the camera (its follow bit). The walk's
   compose pass takes a world light into each picture's view (FRAME-MODEL 2.14); the shaders read eye space. */
typedef struct NebulaFrameLight {
    float color[4];
    float angle[3];
    float distance[3];
    float position[3];
    float direction[3];
} NebulaFrameLight;

/* A light set: `count` lights, list->lights[first ...), as many as the game lit. A material names a light by its number in
   the set; a number past `count` lights nothing. Bit n % 32 of list->light_follow[follow_first + n / 32] says light n
   follows the camera, given in eye space (ceil(count / 32) words); the others are in the world. The list holds each set
   once. */
typedef struct NebulaFrameLightSet {
    uint32_t first;
    uint32_t count;
    uint32_t follow_first;
    uint32_t camera_plus_one; /* camera whose view the world lights take; 0: none (they are left as they are) */
} NebulaFrameLightSet;
/* A set's light 4 is the point light; the lights from number 8 on are more point lights, asked at the same time, and
   nothing else (program.hlsli light_term sums them into light 4's term). */

/* Block flags. */
enum {
    NEBULA_BLOCK_WORLD_ROWS = 1u << 0, /* a material reads world position or normal: keep its world rows for the vertex stage */
    NEBULA_BLOCK_EYE_SPACE = 1u << 1,  /* its matrices are already in eye space: the view's matrix is not applied */
    NEBULA_BLOCK_NO_MOTION = 1u << 2,  /* drawn at its real position on every frame */
    NEBULA_BLOCK_AT_CAMERA = 1u << 4,  /* calc mode 0, centred on each picture's camera (a sky): base's column 3 is the
                                          place the game centred it on, which its joints' places less turn with the
                                          picture's camera alone; its world rows stay the game's */
    NEBULA_BLOCK_REACH = 1u << 5,      /* a volume that marks how far a thing reaches, through walls too: no lamp's light */
};

/* One model's or one draw site's world matrices for this frame, under a camera. Identity is `slot` and `generation`.

   `joints` is `joint_count` matrices of 12 floats each, world from the joint's own space. `model`: the registered model whose
   draw matrix table turns them into the rows the vertex stage reads (0: each joint is one draw matrix). `scale_flags`: one bit
   per joint, set when the joint carries no scale (its normal matrix is its place). `camera`: index in the list's cameras,
   NEBULA_NONE32 when the matrices are already in eye space. */
typedef struct NebulaFrameBlock {
    const float (*joints)[4];
    const uint32_t* scale_flags;
    uint32_t model;
    uint32_t joint_count;
    uint32_t slot;
    uint32_t generation;
    uint32_t flags;
    uint32_t camera;
    uint32_t calc_mode;        /* 0 camera * joint, 1 the joint as it is, 2 camera * base * joint */
    float base[3][4];          /* calc_mode 2; NEBULA_BLOCK_AT_CAMERA: column 3 the centre */
    float normal_scale[3];     /* a bump model's normal rows, 0 none */
    uint32_t normals_from;     /* the earlier block whose normal rows it reads, or NEBULA_NONE32 */
} NebulaFrameBlock;

/* What a mesh is to the tracer. */
enum {
    NEBULA_MESH_PLAIN = 0,    /* its corners are gathered anew for each picture that traces it */
    NEBULA_MESH_STANDING = 1  /* a shape that never changes, its vertices a place, a normal and a coordinate (eight floats),
                                 drawn by its indices: the tracer builds it once, as a model's mesh, and places it by its
                                 draw's matrix */
};

/* Vertices and indices built once (mesh_register): one interleaved stream. */
typedef struct NebulaFrameMesh {
    const void* vertices;
    uint32_t vertex_bytes;
    uint32_t stride;
    const uint32_t* indices;
    uint32_t index_count;
    uint32_t kind; /* NEBULA_MESH_* */
} NebulaFrameMesh;

/* A source written (FRAME-MODEL 2.11): a value a material's rows are made from, by what NebulaModelRowSource names
   (`source`, `index`), `rows` rows of four floats from row `value` of the list's source_values (3 for a coordinate's
   matrix, else 1). In the list's `sources`, a material instance's values written this step; in a constants record's,
   that draw's own values, over its instance's. */
typedef struct NebulaFrameSource {
    uint32_t instance; /* the list's: the instance written; a record's: unused */
    uint8_t source;    /* NEBULA_SOURCE_* (nebula_model.h) */
    uint8_t rows;
    uint8_t flags;     /* NEBULA_FRAME_SOURCE_* */
    uint8_t reserved;
    uint32_t index;
    uint32_t value;
} NebulaFrameSource;

enum {
    /* The first of the instance's values in this list starts its record over: every source it holds follows. The game
       writes it at an instance's first write and again after a long time unnamed (the renderer forgets an instance no
       list named for NEBULA_INSTANCE_FORGET_LISTS lists; the game writes it whole again after NEBULA_INSTANCE_RESEND_LISTS). */
    NEBULA_FRAME_SOURCE_FIRST = 1u << 0,
};
enum { NEBULA_INSTANCE_RESEND_LISTS = 256u, NEBULA_INSTANCE_FORGET_LISTS = 1024u };

/* A material's constants as an item reads them: a registered slot (static), or rows in this frame's list, `vertex_rows` then
   `pixel_rows` of four floats. Rows animate between frames by `identity`.
   A material form's record (FRAME-MODEL 2.11): `slot` is the form's registered block
   (material_form_register: CBLK and CROW), `rows` null; its rows are that block's with the values of `instance` (the
   renderer's record of a material written since its load), the ambient pair `ambient` and the record's own `sources` over
   them, in that order, each where the form's CROW names it. A record with none of the three is the slot as it is.
   `camera`: the list's camera whose view turns the rows CROW marks NEBULA_SOURCE_EYE_ON_BILLBOARD (a billboard's
   coordinate that reads the eye, R3.7), at each picture as that picture has the camera; NEBULA_NONE32 for a form with none. */
typedef struct NebulaFrameConstants {
    uint32_t slot;               /* material_form_register's id (a record with `rows`: NEBULA_NONE32) */
    uint32_t vertex_rows, pixel_rows;
    const float (*rows)[4];
    const uint32_t* coord_rows;  /* each names the first of three rows moving as a coordinate matrix */
    uint32_t coord_row_count;
    uint32_t flags;              /* NEBULA_CONSTANTS_*: which path of a switched step wrote them (FRAME-MODEL 2.7.3); no step is switched now */
    uint32_t instance;           /* NEBULA_NONE32: none */
    uint32_t ambient;            /* the list's ambient pair in effect at the draw (two rows from 2 * ambient), or NEBULA_NONE32 */
    const NebulaFrameSource* sources;
    uint32_t source_count;
    uint32_t camera;             /* NEBULA_NONE32: none */
} NebulaFrameConstants;

/* NebulaFrameConstants.flags: one bit per step of E3 while its two paths live side by side (Game/Render/RenderPath.hpp);
   set when the step's new path wrote the record. Two records of different paths never mix between two steps. Step 3's
   bit went with its old path (R3.13); the later steps (R4 to R6) add theirs. */

/* A texture of a table: a registered texture and how it is sampled. */
typedef struct NebulaFrameTexture {
    uint32_t texture;           /* texture_register or a target's id; 0 none */
    uint8_t wrap_s, wrap_t;     /* 0 clamp, 1 repeat, 2 mirror */
    uint8_t min_linear, mag_linear;
    uint8_t mip_filter;         /* 0 the first level only, 1 the nearest level, 2 between levels */
    uint8_t anisotropy, reserved[2];
    float min_lod, max_lod, lod_bias;
} NebulaFrameTexture;

/* Item flags. */
enum {
    NEBULA_ITEM_RING = 1u << 0,        /* vertices in the frame's ring, not a registered mesh */
    NEBULA_ITEM_INDEXED = 1u << 1,     /* ring only: 32-bit indices in the frame's index ring */
    NEBULA_ITEM_REFLECT_AO = 1u << 2,  /* writes depth and colour before the opaque end: an object for occlusion */
    NEBULA_ITEM_PLAIN_MESH = 1u << 3,  /* never the curved form of its mesh */
    NEBULA_ITEM_NO_CULL = 1u << 4,     /* not culled by its bounds */
    NEBULA_ITEM_TRACED = 1u << 5,      /* draw.native's shape for the tracer: drawn only in a picture the tracer lights; in
                                          every other the mod's own commands draw it */
    NEBULA_ITEM_DISCRETE_VERTICES = 1u << 6, /* regenerated or sorted topology: vertex ordinals have no identity */
    NEBULA_ITEM_INSTANCES = 1u << 7,   /* `ring_count` instances of `mesh` rows each from row `ring_at` of the list's
                                          `instance_rows`, `count` vertices each: the pipeline's vertex stage reads them */
    NEBULA_ITEM_WIDE = 1u << 8,        /* ring corners of widened lines or points */
    NEBULA_ITEM_ONE_MATRIX = 1u << 9,  /* a registered mesh under one matrix, whatever its vertices name */
    NEBULA_ITEM_SPREAD_LINES = 1u << 10,
    NEBULA_ITEM_SPREAD_POINTS = 1u << 11,
    NEBULA_ITEM_FAR = 1u << 15,        /* a model the console would not have drawn (its actor unseen by the clipping judge:
                                          past its far clip distance): the renderer leaves it out, faded, where the GPU's
                                          time runs short (detail_governor.h); also while it fades between the two after
                                          its actor crossed that distance (NEBULA_ITEM_FAR_NEAR_SHIFT) */
    NEBULA_ITEM_BAND = 1u << 13,       /* a registered mesh of band records (FRAME-MODEL 2.12's band sites): each vertex a
                                          point's position, side (the normal) and front (the tangent) and its corner's two
                                          numbers (the binormal's x and y): the corner is position + side x + front y */
    NEBULA_ITEM_BEFORE_MESH = 1u << 14, /* a registered mesh: `ring_count` names the mesh of its shape a list before (its
                                          positions are the draw's motion when it has as many vertices) */
    NEBULA_ITEM_PATTERN = 1u << 12,    /* ring vertices drawn by a registered index list of quads, strips or fans
                                          (FRAME-MODEL 2.12): `first` its mesh id, `count` indices from its start, counted
                                          from the item's first vertex; with NEBULA_ITEM_RING, never NEBULA_ITEM_INDEXED */
    NEBULA_ITEM_FADE = 1u << 28,       /* a solid draw the game fades in place of blending it (the player as the camera nears his
                                          head, traced: Game/Render/LookChoices.hpp): bits NEBULA_ITEM_FAR_NEAR_SHIFT and up
                                          are its whole share, in steps of 1 / NEBULA_ITEM_FADE_STEPS, whatever the detail
                                          level. Never with NEBULA_ITEM_FAR */
    NEBULA_ITEM_CATEGORY_SHIFT = 16,   /* bits 16-23: the item's category, NEBULA_CATEGORY_* */
    NEBULA_ITEM_CATEGORY_MASK = 0xFFu << 16,
};

/* What kind of thing the game drew an item as: the draw buffer its actor registered in (the game's
   MR::DrawBufferType + 1), or NEBULA_CATEGORY_DRAW + the draw type of a draw made by code; 0 none. The game knows it
   for every draw, a mod's actors too: a renderer that needs to tell the sky from the world, crystal from stone or a
   glow from a surface reads it here. */
enum {
    NEBULA_CATEGORY_NONE = 0,
    NEBULA_CATEGORY_CLIPPED_MAP_PARTS = 1,
    NEBULA_CATEGORY_SKY = 2,
    NEBULA_CATEGORY_AIR = 3,
    NEBULA_CATEGORY_SUN = 4,
    NEBULA_CATEGORY_PLANET = 5,
    NEBULA_CATEGORY_PLANET_LOW = 6,
    NEBULA_CATEGORY_ENVIRONMENT = 7,
    NEBULA_CATEGORY_ENVIRONMENT_STRONG_LIGHT = 8,
    NEBULA_CATEGORY_MAP_OBJ = 9,
    NEBULA_CATEGORY_MAP_OBJ_WEAK_LIGHT = 10,
    NEBULA_CATEGORY_MAP_OBJ_STRONG_LIGHT = 11,
    NEBULA_CATEGORY_NO_SHADOWED_MAP_OBJ = 12,
    NEBULA_CATEGORY_NO_SHADOWED_MAP_OBJ_STRONG_LIGHT = 13,
    NEBULA_CATEGORY_NO_SILHOUETTED_MAP_OBJ = 14,
    NEBULA_CATEGORY_NO_SILHOUETTED_MAP_OBJ_WEAK_LIGHT = 15,
    NEBULA_CATEGORY_NO_SILHOUETTED_MAP_OBJ_STRONG_LIGHT = 16,
    NEBULA_CATEGORY_NPC = 17,
    NEBULA_CATEGORY_RIDE = 18,
    NEBULA_CATEGORY_ENEMY = 19,
    NEBULA_CATEGORY_ENEMY_DECORATION = 20,
    NEBULA_CATEGORY_PLAYER = 21,
    NEBULA_CATEGORY_PLAYER_DECORATION = 22,
    NEBULA_CATEGORY_CRYSTAL_BOX = 23,
    NEBULA_CATEGORY_PLAYER_PARTS = 24,
    NEBULA_CATEGORY_INDIRECT_MAP_OBJ = 25,
    NEBULA_CATEGORY_INDIRECT_MAP_OBJ_STRONG_LIGHT = 26,
    NEBULA_CATEGORY_INDIRECT_NPC = 27,
    NEBULA_CATEGORY_INDIRECT_ENEMY = 28,
    NEBULA_CATEGORY_INDIRECT_PLANET = 29,
    NEBULA_CATEGORY_BLOOM_MODEL = 30,
    NEBULA_CATEGORY_TRIPOD_BOSS = 31,
    NEBULA_CATEGORY_CRYSTAL = 32,
    NEBULA_CATEGORY_CRYSTAL_ITEM = 33,
    NEBULA_CATEGORY_GLARING_LIGHT = 34,
    NEBULA_CATEGORY_ASTRO_DOME_SKY = 35,
    NEBULA_CATEGORY_MODEL_3D_FOR_2D = 36,
    NEBULA_CATEGORY_MIRROR_MAP_OBJ = 37,
    NEBULA_CATEGORY_GAME_SHADOW = 127, /* a shadow the game draws itself: a drop shadow's volume and its fill, the
                                          player's alpha shadow, a shadow surface */
    NEBULA_CATEGORY_DRAW = 128, /* + the game's MR::DrawType (those under 128) */
    NEBULA_CATEGORY_DRAW_PLAYER = NEBULA_CATEGORY_DRAW + 30, /* MR::DrawType_Player: the player's body */
};

/* A particle the particle material's shapes program draws (particle_shapes.hlsl, R4.4): eight rows of four, in the world.
   The program builds its shape from the camera of the picture drawn, by kind (`kind`'s low byte):
   - NEBULA_PARTICLE_WORLD: the material's quad (two, crossed) on the shape's planes, its corner `now + a x + b y + c z`
     (a, b, c the shape's matrix's columns, scaled).
   - NEBULA_PARTICLE_BILLBOARD: the quad in the view's plane, a = (size x, size y, sine), b[0] the cosine of its turn.
   - NEBULA_PARTICLE_Y_BILLBOARD: the same values; the view turned about its x axis only, so its up stays the world's.
   - NEBULA_PARTICLE_D_BILLBOARD: a = (size x, size y, 0), b the way the particle faces; its x along that way turned
     square to the view.
   - NEBULA_PARTICLE_POINT: a point widened by c[0] lines of the 456-line picture (the draw's point scale).
   - NEBULA_PARTICLE_LINE: from now to a (a game frame ago: before and b), widened by c[0] lines (the line scale).
   - NEBULA_PARTICLE_STRIPE: a stripe's two corners now and a (before and b), joined to the next instance's as the old
     strip's two triangles; c[0] their t, c[1] how many pieces the curve to the next one is cut into.
   Bits 8-9: the coordinates: the corner's own; NEBULA_PARTICLE_COORD_ROWS, the shape's animation at `frame`;
   NEBULA_PARTICLE_COORD_PROJECTION, the emitter's projection of the corner's place in the view. Colours
   R << 24 | G << 16 | B << 8 | A. */
enum NebulaParticleKind {
    NEBULA_PARTICLE_WORLD = 0,
    NEBULA_PARTICLE_BILLBOARD = 1,
    NEBULA_PARTICLE_Y_BILLBOARD = 2,
    NEBULA_PARTICLE_D_BILLBOARD = 3,
    NEBULA_PARTICLE_POINT = 4,
    NEBULA_PARTICLE_LINE = 5,
    NEBULA_PARTICLE_STRIPE = 6,
    NEBULA_PARTICLE_COORD_ROWS = 1u << 8,
    NEBULA_PARTICLE_COORD_PROJECTION = 2u << 8,
    NEBULA_PARTICLE_STRIPE_FIRST = 1u << 10, /* no particle of the stripe is before this one */
    NEBULA_PARTICLE_STRIPE_LAST = 1u << 11,  /* none is after the next one */
    NEBULA_PARTICLE_IN_AIR = 1u << 12        /* a bubble's particle clear of every water (the tracer: a sphere over a sea) */
};

typedef struct NebulaParticleShape {
    float now[3];    /* its place this game frame */
    uint32_t kind;
    float before[3]; /* and a game frame ago (the same when it did not move on from one) */
    uint32_t prm;
    float a[3];
    uint32_t env;
    float b[3];
    float frame;     /* NEBULA_PARTICLE_COORD_ROWS: the animation's frame */
    float c[3];
    uint32_t colour_mode; /* the material's colour mode (particle.hlsl params.x) plus one; 0 not given. The shapes
                             program does not read it: the tracer lights by an effect's particles in the colour they show */
    /* a, b, c (a stripe's and a line's a and b aside), the colours and the frame a game frame ago: a picture between
       two game frames shows the particle's size, turn, way, colours and coordinates between theirs. */
    float a_before[3];
    uint32_t prm_before;
    float b_before[3];
    uint32_t env_before;
    float c_before[3];
    float frame_before;
} NebulaParticleShape;

/* A glyph a NEBULA_ITEM_INSTANCES draw places (glyph_instances.hlsl, Ui::CharWriter's runs): three rows of four. Its
   quad in the draw matrix's plane z = 0, corners top left, top right, bottom right, bottom left. */
typedef struct NebulaGlyphInstance {
    float left, top, right, bottom;
    float s0, t0, s1, t1;  /* the sheet's coordinates at the top left and the bottom right */
    uint32_t colors[4];    /* the corners' colours in that order, R << 24 | G << 16 | B << 8 | A */
} NebulaGlyphInstance;

/* A shape a NEBULA_ITEM_INSTANCES draw makes (shape_instances.hlsl, TDDraw's shapes from their numbers, R4.1): six rows
   of four, in the draw matrix's space. Colours R << 24 | G << 16 | B << 8 | A. By kind (`kind`'s low byte):
   - NEBULA_SHAPE_FAN: 3 vertices a segment; rim point k at angle `d[0] + k * d[1]`: `origin + c + a cos + b sin`
     (`c` the rim's part along the normal), coordinates `(cos, sin) * e[0]` (the centre's 0); `color0` the centre's,
     `color1` the rim's. With NEBULA_SHAPE_FACING_Y or _AXIS, a, b and c come from the view of the picture drawn:
     the normal its z (MR::getCamZdir), the first rim point its y or the normal's square axis (DirectDraw's rule),
     at the length d[2].
   - NEBULA_SHAPE_QUAD: 6 vertices; corners origin, a, b, c; coordinates e: s left, t top, s right, t bottom; color0.
   - NEBULA_SHAPE_BOX: 36 vertices; centre origin, height a, side b, front c (drawFillBox3D's faces); color0.
   - NEBULA_SHAPE_CYLINDER: 6 vertices a segment; base origin, rim axes a and b, height c; angle step d[1]; color0 the
     base's, color1 the top's.
   - NEBULA_SHAPE_SPHERE: 6 vertices a segment of each; centre origin, side a, up b, front c; `count` azimuth segments;
     d: radius, first and last azimuth; `count2` polar segments; e[0], e[1] the first and last polar angle; color0.
   - NEBULA_SHAPE_LINE: 6 vertices; a segment from origin to a, widened by the draw's line width in pixels as a widened
     line's corners (TypedDraw::widen's, R4.5); color0 origin's, color1 a's.
   - NEBULA_SHAPE_TRIANGLE: 3 vertices; corners origin, a, b; their colours color0, color1 and `count` (R4.7: the mods'
     triangles); coordinates 0. */
enum {
    NEBULA_SHAPE_FAN = 0,
    NEBULA_SHAPE_QUAD = 1,
    NEBULA_SHAPE_BOX = 2,
    NEBULA_SHAPE_CYLINDER = 3,
    NEBULA_SHAPE_SPHERE = 4,
    NEBULA_SHAPE_LINE = 5,
    NEBULA_SHAPE_TRIANGLE = 6,
    NEBULA_SHAPE_FACING_Y = 1u << 8,
    NEBULA_SHAPE_FACING_AXIS = 1u << 9
};
typedef struct NebulaShapeInstance {
    float origin[3];
    uint32_t kind;
    float a[3];
    uint32_t color0;
    float b[3];
    uint32_t color1;
    float c[3];
    uint32_t count;
    float d[3];
    uint32_t count2;
    float e[4];
} NebulaShapeInstance;

/* One draw. Everything it needs is named here. `slot`, `generation`, `part` and the view name it from frame to frame. */
typedef struct NebulaFrameItem {
    uint32_t mesh;             /* registered mesh; the bytes of a ring vertex with NEBULA_ITEM_RING; an instance's rows
                                  with NEBULA_ITEM_INSTANCES */
    uint32_t pipeline;         /* pipeline_register's id */
    uint32_t constants;        /* index in the list's constants */
    uint32_t textures;         /* texture_table's id */
    uint32_t block;            /* index in the list's blocks */
    uint32_t ring_at;          /* ring only: the byte its vertices start at */
    uint32_t ring_count;       /* ring only: how many vertices */
    uint32_t first, count;     /* ring only: first index (with NEBULA_ITEM_INDEXED) and how many indices or vertices */
    uint32_t slot;
    uint32_t source_hash;      /* material or effect name's hash; 0 none */
    uint32_t generation;
    uint32_t part;
    uint32_t matrix;           /* the draw matrix meshes without a matrix per vertex take */
    uint32_t view;
    uint32_t light_set;        /* NEBULA_NONE32: none */
    uint32_t flags;
    float line_width, point_size; /* NATIVE_WIDE programs, in pixels */
} NebulaFrameItem;

/* What a clear writes (NEBULA_PASS_CLEAR): the colour, every channel the target has, to the clear's rgba as given;
   the depth to far, with the stencil to 0; the stencil alone to 0. */
typedef enum NebulaClearChannels {
    NEBULA_CLEAR_COLOR = 1u,
    NEBULA_CLEAR_DEPTH = 4u,
    NEBULA_CLEAR_STENCIL = 8u
} NebulaClearChannels;

/* What a pass does, in list order. */
typedef enum NebulaPassKind {
    NEBULA_PASS_DRAW = 0,    /* the items, into `target` */
    NEBULA_PASS_CLEAR,       /* `clear_channels` of the open target's drawn part to `clear_rgba` and far */
    NEBULA_PASS_COPY_FRAME,  /* the frame so far becomes `target`'s picture, carrying `channels`; the frame goes on;
                                `arg0` NEBULA_COPY_LIST_ONLY or 0 */
    NEBULA_PASS_TAKE_FRAME,  /* the frame so far is `target` now; the frame goes on in a new picture, the next draw fills it */
    NEBULA_PASS_OPAQUE_END,  /* the scene's opaque surfaces are drawn: occlusion goes here */
    NEBULA_PASS_SCENE_END,   /* the 3D scene ends: the upscaled, antialiased picture is the frame from here on */
    NEBULA_PASS_BLOOM_HOLD,  /* the game's bloom, named by host (game_bloom.h); the hold keeps the frame's colour aside
                                and leaves it black (alpha 1), its depth and stencil kept, for the bloom's objects;
                                normal and simple: their values in the
                                instance row at `first_item` (threshold in authored 8-bit units, level 1's and level
                                2's tap weights 0-1, intensity 0-1), `arg0` the channel, `arg1` the ring's radius per
                                unit (float bits) */
    NEBULA_PASS_BLOOM_NORMAL,
    NEBULA_PASS_BLOOM_SIMPLE,
    NEBULA_PASS_SHOW,       /* the frame drawn so far is the picture this frame shows */
    NEBULA_PASS_SCENE_BEGIN, /* the 3D scene starts: `scene_camera`, `scene_view` */
    NEBULA_PASS_POST,        /* draw.post: program `arg0` (post_register) over the frame into a new picture, the frame
                                from here; its params the 4 rows of instance_rows from `first_item`; with `item_count` 5 the
                                row after them holds four texture ids (bits, 0 none): the pass's pictures */
    NEBULA_PASS_NATIVE,      /* draw.native: native_calls[first_item] called with the frame at draw point `arg0` */
    NEBULA_PASS_COPY_DEPTH,  /* the frame's depth so far becomes `target`'s picture at full precision, in the host's
                                encoding (reversed: 1 nearest, 0 far); the frame goes on */
} NebulaPassKind;

/* NEBULA_PASS_COPY_FRAME's arg0: the picture's readers are this list's passes and the next list's before its own copy of
   it, no later list (the game's distortion capture, G10.16). The renderer leaves it unmade where no pass of its list reads
   the target (render/core/frame_plan.h); where the next list reads it before its own copy, the renderer makes it there,
   from the frame as it stands (or the picture shown last before the list draws the frame). */
#define NEBULA_COPY_LIST_ONLY 1u
/* svc.xr: the picture also goes to eye (arg0 >> NEBULA_COPY_XR_EYE_SHIFT) & 1 of the headset, drawn from the located
   frame whose serial is arg1. */
#define NEBULA_COPY_XR_EYE 2u
#define NEBULA_COPY_XR_EYE_SHIFT 2u
/* The picture keeps the frame's light past white where the frame has it (a view of svc.viewport under HDR output). */
#define NEBULA_COPY_WIDE 16u

/* A NEBULA_ITEM_FAR item's flags, bits NEBULA_ITEM_FAR_NEAR_SHIFT and up (4 bits, above the category's): the share of
   the drawn-whole it still keeps, in steps of 1 / NEBULA_ITEM_FAR_NEAR_STEPS, 0 none (its far share alone). A model
   whose actor crosses its far clip distance moves one step a game step, out to far or back in, so the renderer's far
   fade never switches it between two pictures (G10.15). */
#define NEBULA_ITEM_FAR_NEAR_SHIFT 24u
#define NEBULA_ITEM_FAR_NEAR_STEPS 12u
#define NEBULA_ITEM_FADE_STEPS 16u

/* NebulaFrameItem::part of a mod's Mii head (svc.mii), from this number up: placed in the world, its meshes standing
   ones, so the tracer takes it as it takes a model. The game's own Mii characters keep their numbers below. */
#define NEBULA_PART_MOD_MII 64u

/* draw.native (services/draw.md): what a native call is given, valid only during it (one struct with the mods'). */
typedef LumaDrawNativeFrame NebulaFrame;

/* A native call: the game's trampoline and its word. The host calls it on its render thread at the pass, for every picture
   it draws from the list, with its own render pass ended (Vulkan) or its list open (D3D12), and restores its state
   after. */
typedef struct NebulaCall {
    void (*fn)(void* user, const NebulaFrame* frame);
    void* user;
} NebulaCall;

/* Pass layers: which output variant a draw pass's items take. */
enum {
    NEBULA_LAYER_SCENE = 0,  /* the 3D scene: jittered, motion and reactive where the settings want them */
    NEBULA_LAYER_MIRROR = 1, /* the mirror's own views */
    NEBULA_LAYER_SCREEN = 2, /* after the scene: at output resolution */
    NEBULA_LAYER_TARGET = 3, /* a texture target */
};

/* A pass. Consecutive draws in one target share `open` = 0 and just continue it; load and store are what tile GPUs need. */
typedef struct NebulaFramePass {
    uint8_t kind;              /* NebulaPassKind */
    uint8_t layer;             /* NEBULA_LAYER_* */
    uint8_t phase;             /* ScenePhase of the game's draw3D, 0xFF none */
    uint8_t clear_channels;    /* NebulaClearChannels: 1 colour (every channel), 4 depth and stencil, 8 stencil */
    uint32_t target;           /* a target's texture id; 0 the frame */
    uint32_t first_item, item_count;
    uint32_t clear_rgba;       /* R << 24 | G << 16 | B << 8 | A */
    uint32_t width, height;    /* DRAW into a target: NEBULA_FRAME_UNITS relative to the frame, else pixels by `pixels` */
    uint32_t channels;         /* COPY_FRAME and the end of a target pass: NebulaTargetChannels */
    uint32_t arg0, arg1;
    uint8_t pixels;            /* width and height are pixels */
    uint8_t load;              /* DRAW: 0 keep, 1 clear to clear_rgba and far */
    uint8_t reserved;
    uint32_t over_frame_texture, over_frame_depth; /* a target pass reading the frame while the frame stays open; 0 none */
    uint32_t over_frame_channels;
    uint32_t scene_camera;    /* the scene's camera, for occlusion, the upscaler and the sky */
    uint32_t scene_view;       /* its projection */
    /* What the pass reads and writes (FRAME-MODEL 2.15 landing 1): keys in the list's pass_keys from first_key, its
       read_count reads, then its write_count writes, each key once. */
    uint32_t first_key;
    uint16_t read_count, write_count;
} NebulaFramePass;

/* A pass's keys: the frame's colour, depth and stencil, or a target's texture id (NEBULA_TEXTURE_TARGET set: a target
   pass's picture, a frame copy or take, a copy a target pass makes of the frame). A draw pass reads the targets its
   items' texture tables name, the frame's depth where an item tests it and its stencil where an item's stencil is on;
   it writes its target (the frame's colour for none), the frame's depth and stencil where an item writes them, and the
   copies of the frame it makes over it (reading the frame). A clear writes what it clears (the frame's depth clear
   clears its stencil); a copy reads the frame's colour and writes its target, a take also writes the frame's colour (a
   new picture); the opaque end reads the depth; the scene's end, the bloom and draw.post read the colour and write it
   (the scene's end and draw.post also read the depth); the show reads it; draw.native reads and writes all three. */
#define NEBULA_TEXTURE_TARGET 0x80000000u /* set in a target's texture id (texture_target) */
enum {
    NEBULA_KEY_FRAME_COLOR = 1u,
    NEBULA_KEY_FRAME_DEPTH = 2u,
    NEBULA_KEY_FRAME_STENCIL = 3u,
};

/* Frame flags. */
enum {
    NEBULA_FRAME_HAS_SCENE = 1u << 1,  /* draws a 3D scene */
    NEBULA_FRAME_HOLD = 1u << 2,       /* nothing new to show: the picture shown stays */
    NEBULA_FRAME_CAMERA_IN_WATER = 1u << 3, /* the scene's camera is inside a body of water (the game's water areas) */
    /* The list draws its scene once for each of several views (svc.viewport, svc.xr), each copied from the frame after
       its end: no history of one picture goes into the next, and no ray tracing. */
    NEBULA_FRAME_SPLIT_VIEWS = 1u << 4,
};

/* Draws the game orders far to near at a camera (FRAME-MODEL 2.15, R7.2): a run of `entry_count` entries from
   `first_entry` in the list's sort_entries, all in draw pass `pass`, each the items [first_item, first_item + item_count),
   one after another in the order the game drew them at the step's camera. An in-between picture draws the entries in its
   own order at `camera` as that picture has it: by `rank`, smaller first; then far first, by the depth of `point` (world
   space) along the camera's view plus `bias`; then in the game's order. */
typedef struct NebulaFrameSortEntry {
    uint32_t first_item, item_count;
    uint32_t rank;
    float point[3];
    float bias;
} NebulaFrameSortEntry;

typedef struct NebulaFrameSortRun {
    uint32_t pass;
    uint32_t camera;
    uint32_t first_entry, entry_count;
} NebulaFrameSortRun;

/* A print pressed into a surface in the enhanced and traced looks (W4d: FootPrint), put on the surface before any light
   reaches it (runtime/shaders/pbr/surface_decal_core.hlsli): `to_box`, rows of a 3x4 matrix taking a point of the scene
   camera's eye space to the unit box (x across the print, y heel to toe, z out of the surface; inside where each is
   within 1); `look`: x the share of the colour taken at the print's floor, y the roughness added there (negative:
   smoother), z the dent's depth in units, w its strength (0 to 1). The original look records none. */
#define NEBULA_SURFACE_DECALS_MOST 256u
typedef struct NebulaSurfaceDecal {
    float to_box[3][4];
    float look[4];
} NebulaSurfaceDecal;

/* A body that moves through a water surface this step (RB-04, GAME-009: Game/Map/WaterContacts): the middle of its body
   at the step before (`last`) and now (`now`), world space, and its radius, units. One whose sphere reaches both into
   and out of the stage's water (MR::isInWater: the water areas and the oceans) is listed, the player not (the renderer
   has him), nearest to the camera first, at most NEBULA_WATER_CONTACTS_MOST; a body just come is listed with `last`
   one step's velocity back. Only a list made after a world step has any: none while the world is held. */
#define NEBULA_WATER_CONTACTS_MOST 64u
typedef struct NebulaWaterContact {
    float last[3];
    float now[3];
    float radius;
    uint32_t reserved;
} NebulaWaterContact;

/* A zone the stage holds in the chosen scenario, and the layers of it the game placed (RB-28: what a cooked record of a
   zone's layer, a water body first, belongs to). `zone_hash`: FNV-1a (32 bits, offset 2166136261, prime 16777619) of
   the zone's name as the stage's StageObjInfo names it (its archive, "HeavensDoorGalaxy"), ASCII letters lower-cased.
   `layers`: bit i set when the zone's layer i was placed: 0 Common, 1 LayerA, 2 LayerB ... 16 LayerP ... 31 LayerAE
   (the scenario's ScenarioData row for the zone, and Common). `zone_id`: the game's number of the zone (0 the stage
   itself). `placement`: the zone's frame in the world, row-major 3x4, game units (the stage's own: identity). Set once
   the scenario is chosen and kept until the stage ends: every list in between carries the same zones. */
#define NEBULA_ZONES_MOST 64u
typedef struct NebulaZoneLayers {
    uint32_t zone_hash;
    uint32_t layers;
    int32_t zone_id;
    uint32_t reserved;
    float placement[3][4];
} NebulaZoneLayers;

/* The list. */
typedef struct NebulaFrameList {
    const NebulaFramePass* passes;
    NebulaFrameItem* items;     /* the host orders a pass's opaque items */
    const NebulaFrameView* views;
    const NebulaFrameCamera* cameras;
    const NebulaFrameBlock* blocks;
    const NebulaFrameLightSet* light_sets;
    const NebulaFrameLight* lights;  /* every set's lights, one run per set */
    const uint32_t* light_follow;    /* every set's follow words */
    const NebulaFrameConstants* constants;
    const void* ring_vertices;
    const uint32_t* ring_indices;
    const float (*instance_rows)[4]; /* NEBULA_ITEM_INSTANCES draws' instances (NebulaParticleShape, NebulaGlyphInstance) */
    uint32_t pass_count, item_count, view_count, camera_count;
    uint32_t block_count, light_set_count, constants_count;
    uint32_t light_count, light_follow_count;
    uint64_t ring_vertex_bytes;
    uint32_t ring_index_count;
    uint32_t instance_row_count;
    uint32_t flags;
    uint32_t camera_epoch;     /* the game's camera cuts so far: two lists with different ones blend nothing between them */
    float sky_up[3];           /* the player's up, unit length, in eye space of the scene's view */
    uint32_t sky_up_known;
    /* A point of the still surface of the water the scene's camera is in (NEBULA_FRAME_CAMERA_IN_WATER) or a little over, and the
       way out of the water there, unit length, world space; no way (all 0): no water by it. Where a picture passes the surface
       (frame_core.h eye_in_water). */
    float water_point[3];
    float water_up[3];
    uint32_t game_frame;       /* set by the host: the game frame that made the list */
    /* Set by the renderer when it no longer reads this list: written with nebula_frame_list_release, read with
       nebula_frame_list_released (the game's other writes come before submit_frame). */
    volatile uint32_t released;
    /* The steps the stage's world has moved since the stage began (luma::time::worldSteps): none while the pause menu, the
       settings, a warning or a mod holds it. What the renderer moves by itself, the traced water, goes by it. */
    uint32_t world_steps;
    const NebulaCall* native_calls; /* NEBULA_PASS_NATIVE's calls */
    uint32_t native_call_count;
    uint32_t reserved_native;
    /* Step 3's new path (FRAME-MODEL 2.11): the material instances' sources written this step, in the order written; the
       rows of their values and of the records' own; the ambient pairs in effect at the draws, two rows each. */
    const NebulaFrameSource* sources;
    const float (*source_values)[4];
    const float (*ambients)[4];
    uint32_t source_count, source_value_count, ambient_count;
    uint32_t reserved_sources;
    const NebulaFrameMove* moves; /* the views' moves (NebulaFrameView.move) */
    uint32_t move_count;
    uint32_t reserved_moves;
    const uint32_t* pass_keys; /* every pass's keys (NebulaFramePass.first_key) */
    uint32_t pass_key_count;
    uint32_t reserved_keys;
    const NebulaFrameSortEntry* sort_entries; /* the sort runs' entries */
    const NebulaFrameSortRun* sort_runs;      /* draws ordered at a camera, in list order */
    uint32_t sort_entry_count, sort_run_count;
    /* The step's screen effects for the enhanced and traced pictures' lens (W4b): what the original look draws with
       copies of the frame, which those pictures take from their own light and depth (galaxy/render/pbr/hdr_post.h
       post_lens_of). All zero in the original look. */
    NebulaScreenLens screen_lens;
    /* The step's decals on the scene's surfaces (W4d), in the scene camera's eye space; none in the original look. */
    const NebulaSurfaceDecal* surface_decals;
    uint32_t surface_decal_count;
    uint32_t reserved_decals;
    /* The bodies moving through the water at the step that made the list (NebulaWaterContact). */
    const NebulaWaterContact* water_contacts;
    uint32_t water_contact_count;
    uint32_t reserved_contacts;
    /* The stage's zones and their placed layers in this scenario (NebulaZoneLayers), none outside a stage. `scenario`:
       the chosen scenario's number (1 the first; 0 none). `zones_stamp` moves only when the zones or the scenario do:
       a reader keeps what it made of them while it stands. */
    const NebulaZoneLayers* zones;
    uint32_t zone_count;
    uint32_t scenario;
    uint32_t zones_stamp;
    uint32_t reserved_zones;
} NebulaFrameList;

/* A pipeline: two programs named by their texts' hashes, or for a written shader NEBULA_PROGRAM_SITE | shader number << 1
   (vertex: | 1 its widened lines and points' variant), a state word (NEBULA_STATE_* in nebula_model.h) and a vertex layout:
   position first (stream 0, `position_stride`), the vertex's matrix number (stream 2, or zero for a ring), then
   `input_count` NebulaLayoutInput, as many as the layout names. */
#define NEBULA_PROGRAM_SITE (1ull << 63)
enum { NEBULA_STREAM_ZERO = 15 /* no buffer: the input reads zero */ };

typedef struct NebulaLayoutInput {
    uint16_t semantic; /* NEBULA_INPUT_* (nebula_model.h); a coordinate NEBULA_INPUT_COORD0 + the program's number, in the order of its form's inputs */
    uint8_t stream;
    uint8_t format;   /* 0 three floats, 1 two floats, 2 RGBA8 unorm, 3 one uint */
    uint32_t offset, stride;
} NebulaLayoutInput;

typedef struct NebulaPipelineDesc {
    uint64_t vertex, pixel;
    uint32_t state;
    uint32_t input_count;
    uint32_t position_stride;
} NebulaPipelineDesc;

/* Pipelines.bin (NebulaData/, written by the cooker): "NBPIPEL2", the record count u32, 4 reserved bytes; then each record,
   NEBULA_PIPELINE_RECORD_BYTES of NebulaPipelineDesc's fields in order (no padding) and its `input_count` NebulaLayoutInput
   (12 bytes each) straight after, so a record is NEBULA_PIPELINE_RECORD_BYTES + 12 * input_count bytes. Records are not aligned:
   read them with memcpy. */
#define NEBULA_PIPELINE_FILE_MAGIC "NBPIPEL2"
enum { NEBULA_PIPELINE_FILE_HEADER_BYTES = 16, NEBULA_PIPELINE_RECORD_BYTES = 28, NEBULA_LAYOUT_INPUT_BYTES = 12 };

/* A list let go of (P-005): the renderer's reads of it come before the store of `released` (release), and the game's
   reuse of its memory after a load that sees it (acquire), on every processor, ARM's included. */
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static __forceinline void nebula_frame_list_release(NebulaFrameList* list) {
#if defined(_M_ARM64)
    __stlr32((unsigned __int32 volatile*)&list->released, 1u);
#else
    _ReadWriteBarrier(); /* x86 and x64: stores are not reordered with earlier loads and stores */
    list->released = 1u;
#endif
}
static __forceinline uint32_t nebula_frame_list_released(const NebulaFrameList* list) {
#if defined(_M_ARM64)
    return __ldar32((unsigned __int32 volatile*)&list->released);
#else
    const uint32_t released = list->released;
    _ReadWriteBarrier(); /* x86 and x64: loads are not reordered with later loads and stores */
    return released;
#endif
}
#else
static inline void nebula_frame_list_release(NebulaFrameList* list) {
    __atomic_store_n(&list->released, 1u, __ATOMIC_RELEASE);
}
static inline uint32_t nebula_frame_list_released(const NebulaFrameList* list) {
    return __atomic_load_n(&list->released, __ATOMIC_ACQUIRE);
}
#endif

#ifdef __cplusplus
}
#endif

#endif
