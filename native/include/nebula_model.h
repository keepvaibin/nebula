/* SPDX-License-Identifier: GPL-3.0-only */
/* A model as the store keeps it: one flat block in host order, used in place. Every *_at is a byte offset from the
   block's start. crates/nebula-import/src/cook/model_write.rs writes this layout. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "nebula_limits.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEBULA_MODEL_MAGIC 0x4C444D4Eu /* "NMDL" */
#define NEBULA_MODEL_VERSION 14u /* 14: a material holds no console field: MSRC, COOR and CMTX in floats and names. 13: the arrays found by name in a section table */
#define NEBULA_MODEL_NONE NEBULA_NONE32

enum { NEBULA_SCALE_BASIC = 0, NEBULA_SCALE_SOFTIMAGE = 1, NEBULA_SCALE_MAYA = 2 };

/* NebulaModelHeader.flags, above the scale mode in the low 4 bits. */
enum {
    NEBULA_MODEL_HAS_BILLBOARD = 1u << 4,
    NEBULA_MODEL_MATERIALS_ONLY = 1u << 5, /* a material table for another model: no joints or meshes */
};

/* A pipeline's fixed state as one word, in one canonical form: what does nothing is zero. NEBULA_BLEND_*, NEBULA_FACTOR_*,
   NEBULA_COMPARE_*, NEBULA_CULL_*, NEBULA_STENCIL_*. */
#define NEBULA_STATE_BLEND(op, src, dst) ((uint32_t)(op) | (uint32_t)(op != 1 ? 0u : (uint32_t)(src)) << 2 | (uint32_t)(op != 1 ? 0u : (uint32_t)(dst)) << 6)
#define NEBULA_STATE_DEPTH(test, func, write) ((test) ? 1u << 10 | (uint32_t)(func) << 11 : 0u) | ((write) ? 1u << 14 : 0u)
#define NEBULA_STATE_CULL(cull) ((uint32_t)(cull) << 15)
#define NEBULA_STATE_COLOR_WRITE (1u << 17)
#define NEBULA_STATE_ALPHA_WRITE (1u << 18)
#define NEBULA_STATE_ALPHA_PASS (1u << 19) /* writes alpha where the pass's target keeps it */
#define NEBULA_STATE_STENCIL(func, op) \
    ((uint32_t)(func) << 20 | (uint32_t)((func) != 0 ? (op) & 3u : 0u) << 22 | (uint32_t)((func) != 0 ? (op) >> 2 & 1u : 0u) << 26)
#define NEBULA_STATE_STENCIL_OWN (1u << 24) /* its stencil, not the pass's; gone from the state a pipeline takes */
#define NEBULA_STATE_PIXEL_SHADING (1u << 25) /* alpha test cannot reject: shade per pixel, keep MSAA coverage */
#define NEBULA_STATE_STENCIL_VOLUME (1u << 26) /* the stencil's operation is a volume's: bits 22-23 0 NEBULA_STENCIL_VOLUME, 1
                                                  NEBULA_STENCIL_VOLUME_CLAMPED */
/* Bits 27-31 are the renderer's, never a game's or a mod's (its fade of far scenery, G10.15: runtime core/fade_stencil.h). */

/* A conservative proof independent of alpha and both reference values. Other compares may vary; NEVER and ALWAYS
   are constant. Used by dynamic materials to avoid sample-frequency shading for a uniformly passing alpha test. */
static inline int nebula_alpha_test_always(uint32_t compare0, uint32_t compare1, uint32_t logic) {
    switch (logic) {
    case 0: return compare0 == 7u && compare1 == 7u;
    case 1: return compare0 == 7u || compare1 == 7u;
    case 2: return (compare0 == 0u && compare1 == 7u) || (compare0 == 7u && compare1 == 0u);
    case 3: return (compare0 == 0u && compare1 == 0u) || (compare0 == 7u && compare1 == 7u);
    default: return 0;
    }
}

/* The block's start. Its arrays are found by name in the section table at `sections_at` (FRAME-MODEL 2.7.2, 2.8): a
   reader finds each section it knows, reads the fields it knows of each entry (fields are only added at an entry's
   end, so a section's stride may be larger than the reader's) and skips one it does not know, unless that one is
   flagged required: then it refuses the file, naming the section. */
typedef struct NebulaModelHeader {
    uint32_t magic, version, size, flags;
    uint32_t section_count, sections_at;
    uint32_t reserved[22]; /* zero: the header keeps 12's 112 bytes, so every array lies where 12 put it */
} NebulaModelHeader;

typedef struct NebulaModelSection {
    uint32_t name; /* four characters, the first in the low byte: NEBULA_MODEL_SECTION('J', 'N', 'T', 'S') */
    uint32_t flags; /* NEBULA_MODEL_SECTION_REQUIRED */
    uint32_t at, size; /* bytes from the block's start */
    uint32_t count, stride; /* entries and bytes an entry; a byte section has stride 1 and count its size */
} NebulaModelSection;

#define NEBULA_MODEL_SECTION(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define NEBULA_MODEL_SECTION_REQUIRED 1u

/* The section named `name`, or null. */
static inline const NebulaModelSection* nebula_model_section(const NebulaModelHeader* header, uint32_t name) {
    const NebulaModelSection* sections =
        (const NebulaModelSection*)((const unsigned char*)header + header->sections_at);
    for (uint32_t i = 0; i < header->section_count; i++) {
        if (sections[i].name == name) {
            return &sections[i];
        }
    }
    return 0;
}

/* What a reader of 14 uses, resolved once from the sections at load (nebula_model_view). */
typedef struct NebulaModelView {
    uint32_t joint_count, step_count, joint_mesh_count;
    uint32_t draw_matrix_count, full_weight_count, envelope_count, mix_count;
    uint32_t inverse_bind_count, important_count; /* inverse binds as written: none when the disc has none */
    uint32_t mesh_count, material_count, texture_count;
    uint32_t source_vertex_count; /* the shared positions the file had: a game that rewrites them writes this many */
    uint32_t joints_at, steps_at, joint_meshes_at;
    uint32_t draw_matrices_at, envelopes_at, mixes_at, inverse_binds_at, important_at;
    uint32_t meshes_at, materials_at, textures_at;
    uint32_t names_at, names_size;
    uint32_t geometry_at, geometry_size; /* every stream, for one copy to the GPU */
    uint32_t images_at, images_size;     /* the texture images (each texture's record_at lies inside) */
    /* A material's parts (FRAME-MODEL 2.9): materials_at is MATL's place, material_count its count. */
    uint32_t msrc_at, msrc_count;                     /* MSRC, NebulaModelSources */
    uint32_t forms_at, form_count;                    /* FORM, NebulaModelFormEntry */
    uint32_t slots_at, slot_count;                    /* SLOT, NebulaModelSlot */
    uint32_t coords_at, coord_count;                  /* COOR, NebulaModelCoordinate */
    uint32_t coord_matrices_at, coord_matrix_count;   /* CMTX, NebulaModelCoordMatrix */
    uint32_t maps_at, maps_size;                      /* FTEX, u8 material map numbers */
    uint32_t inputs_at, inputs_size;                  /* FINP, u8 NEBULA_INPUT_* */
    uint32_t samplers_at, sampler_count;              /* SAMP, NebulaModelSampler (FRAME-MODEL 2.10) */
    uint32_t blocks_at, block_count;                  /* CBLK, float[4] a form's row (FRAME-MODEL 2.11) */
    uint32_t sources_at, source_count;                /* CROW, NebulaModelRowSource a CBLK row */
    /* Each record section's stride as written: a reader steps by it, so a field added at a record's end is read past
       (FRAME-MODEL 2.7.2; nebula_model_entry). */
    uint32_t joint_stride, step_stride, draw_matrix_stride, envelope_stride, mix_stride, mesh_stride;
    uint32_t material_stride, msrc_stride, form_stride, slot_stride, coord_stride, coord_matrix_stride;
    uint32_t texture_stride, sampler_stride, source_stride;
} NebulaModelView;

/* nebula_model_view's answer: NEBULA_MODEL_FINE, or what stops the load and the section (or version) it names. */
enum {
    NEBULA_MODEL_FINE = 0,
    NEBULA_MODEL_NOT_A_MODEL,        /* no magic, or a header or table past the block's end */
    NEBULA_MODEL_OTHER_VERSION,      /* `what`: the version found */
    NEBULA_MODEL_MISSING_SECTION,    /* `what`: the section's name */
    NEBULA_MODEL_UNKNOWN_REQUIRED,   /* `what`: a required section this reader does not know */
    NEBULA_MODEL_BAD_SECTION,        /* `what`: a section past the block's end, or with entries shorter than this reader's */
    NEBULA_MODEL_BAD_RANGE,          /* `what`: the section a material's, a form's or an MSRC entry's range leaves */
};
typedef struct NebulaModelCheck {
    uint32_t fault, what;
} NebulaModelCheck;

static inline NebulaModelCheck nebula_model_ranges(const void* block, const NebulaModelView* view);

/* Entry `index` of a section at `at` whose entries are `stride` bytes apart. */
static inline const void* nebula_model_entry(const void* block, uint32_t at, uint32_t stride, uint32_t index) {
    return (const unsigned char*)block + at + (size_t)index * stride;
}

/* The sections of 14, in file order: the view's fields each fills, its least stride, the alignment of its place and
   stride, and whether the stride must be exactly that (a value list or bytes, not a record that can gain fields). */
typedef struct NebulaModelSectionUse {
    uint32_t name, at_field, count_field, size_field, stride_field;
    uint32_t stride, align, exact;
} NebulaModelSectionUse;
#define NEBULA_MODEL_VIEW_FIELD(field) ((uint32_t)(offsetof(NebulaModelView, field) / 4u))
#define NEBULA_MODEL_VIEW_NONE 0xFFFFFFFFu
static const NebulaModelSectionUse kNebulaModelSections[] = {
    {NEBULA_MODEL_SECTION('M', 'O', 'D', 'L'), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('J', 'N', 'T', 'S'), NEBULA_MODEL_VIEW_FIELD(joints_at), NEBULA_MODEL_VIEW_FIELD(joint_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(joint_stride), 96u, 4u, 0u},
    {NEBULA_MODEL_SECTION('S', 'T', 'E', 'P'), NEBULA_MODEL_VIEW_FIELD(steps_at), NEBULA_MODEL_VIEW_FIELD(step_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(step_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('J', 'M', 'S', 'H'), NEBULA_MODEL_VIEW_FIELD(joint_meshes_at), NEBULA_MODEL_VIEW_FIELD(joint_mesh_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, 4u, 4u, 1u},
    {NEBULA_MODEL_SECTION('D', 'M', 'T', 'X'), NEBULA_MODEL_VIEW_FIELD(draw_matrices_at), NEBULA_MODEL_VIEW_FIELD(draw_matrix_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(draw_matrix_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('E', 'N', 'V', 'L'), NEBULA_MODEL_VIEW_FIELD(envelopes_at), NEBULA_MODEL_VIEW_FIELD(envelope_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(envelope_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('M', 'I', 'X', 'S'), NEBULA_MODEL_VIEW_FIELD(mixes_at), NEBULA_MODEL_VIEW_FIELD(mix_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(mix_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('I', 'B', 'N', 'D'), NEBULA_MODEL_VIEW_FIELD(inverse_binds_at), NEBULA_MODEL_VIEW_FIELD(inverse_bind_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, 48u, 4u, 1u},
    {NEBULA_MODEL_SECTION('I', 'M', 'P', 'T'), NEBULA_MODEL_VIEW_FIELD(important_at), NEBULA_MODEL_VIEW_FIELD(important_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, 4u, 4u, 1u},
    {NEBULA_MODEL_SECTION('M', 'E', 'S', 'H'), NEBULA_MODEL_VIEW_FIELD(meshes_at), NEBULA_MODEL_VIEW_FIELD(mesh_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(mesh_stride), 100u, 4u, 0u},
    {NEBULA_MODEL_SECTION('M', 'A', 'T', 'L'), NEBULA_MODEL_VIEW_FIELD(materials_at), NEBULA_MODEL_VIEW_FIELD(material_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(material_stride), 64u, 4u, 0u},
    {NEBULA_MODEL_SECTION('M', 'S', 'R', 'C'), NEBULA_MODEL_VIEW_FIELD(msrc_at), NEBULA_MODEL_VIEW_FIELD(msrc_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(msrc_stride), 252u, 4u, 0u},
    {NEBULA_MODEL_SECTION('F', 'O', 'R', 'M'), NEBULA_MODEL_VIEW_FIELD(forms_at), NEBULA_MODEL_VIEW_FIELD(form_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(form_stride), 80u, 8u, 0u},
    {NEBULA_MODEL_SECTION('S', 'L', 'O', 'T'), NEBULA_MODEL_VIEW_FIELD(slots_at), NEBULA_MODEL_VIEW_FIELD(slot_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(slot_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('C', 'O', 'O', 'R'), NEBULA_MODEL_VIEW_FIELD(coords_at), NEBULA_MODEL_VIEW_FIELD(coord_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(coord_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('C', 'M', 'T', 'X'), NEBULA_MODEL_VIEW_FIELD(coord_matrices_at), NEBULA_MODEL_VIEW_FIELD(coord_matrix_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(coord_matrix_stride), 104u, 4u, 0u},
    {NEBULA_MODEL_SECTION('F', 'T', 'E', 'X'), NEBULA_MODEL_VIEW_FIELD(maps_at), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(maps_size), NEBULA_MODEL_VIEW_NONE, 1u, 1u, 1u},
    {NEBULA_MODEL_SECTION('F', 'I', 'N', 'P'), NEBULA_MODEL_VIEW_FIELD(inputs_at), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(inputs_size), NEBULA_MODEL_VIEW_NONE, 1u, 1u, 1u},
    {NEBULA_MODEL_SECTION('C', 'B', 'L', 'K'), NEBULA_MODEL_VIEW_FIELD(blocks_at), NEBULA_MODEL_VIEW_FIELD(block_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_NONE, 16u, 4u, 1u},
    {NEBULA_MODEL_SECTION('C', 'R', 'O', 'W'), NEBULA_MODEL_VIEW_FIELD(sources_at), NEBULA_MODEL_VIEW_FIELD(source_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(source_stride), 8u, 4u, 0u},
    {NEBULA_MODEL_SECTION('T', 'E', 'X', 'R'), NEBULA_MODEL_VIEW_FIELD(textures_at), NEBULA_MODEL_VIEW_FIELD(texture_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(texture_stride), 20u, 4u, 0u},
    {NEBULA_MODEL_SECTION('S', 'A', 'M', 'P'), NEBULA_MODEL_VIEW_FIELD(samplers_at), NEBULA_MODEL_VIEW_FIELD(sampler_count), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(sampler_stride), 20u, 4u, 0u},
    {NEBULA_MODEL_SECTION('N', 'A', 'M', 'E'), NEBULA_MODEL_VIEW_FIELD(names_at), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(names_size), NEBULA_MODEL_VIEW_NONE, 1u, 1u, 1u},
    {NEBULA_MODEL_SECTION('G', 'E', 'O', 'M'), NEBULA_MODEL_VIEW_FIELD(geometry_at), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(geometry_size), NEBULA_MODEL_VIEW_NONE, 1u, 1u, 1u},
    {NEBULA_MODEL_SECTION('T', 'I', 'M', 'G'), NEBULA_MODEL_VIEW_FIELD(images_at), NEBULA_MODEL_VIEW_NONE, NEBULA_MODEL_VIEW_FIELD(images_size), NEBULA_MODEL_VIEW_NONE, 1u, 1u, 1u},
};
#define NEBULA_MODEL_SECTION_COUNT (sizeof(kNebulaModelSections) / sizeof(kNebulaModelSections[0]))

/* A model block of `size` bytes resolved into `view`: every section of 14 found and inside the block, each entry at
   least as long as this reader reads, and no required section it does not know. On a fault `view` is partly filled
   and must not be used. */
static inline NebulaModelCheck nebula_model_view(const void* block, uint32_t size, NebulaModelView* view) {
    NebulaModelCheck check = {NEBULA_MODEL_FINE, 0u};
    const NebulaModelHeader* header = (const NebulaModelHeader*)block;
    if (size < sizeof(NebulaModelHeader) || header->magic != NEBULA_MODEL_MAGIC) {
        check.fault = NEBULA_MODEL_NOT_A_MODEL;
        return check;
    }
    if (header->version != NEBULA_MODEL_VERSION) {
        check.fault = NEBULA_MODEL_OTHER_VERSION;
        check.what = header->version;
        return check;
    }
    if (header->size > size || header->sections_at > header->size ||
        header->section_count > (header->size - header->sections_at) / sizeof(NebulaModelSection) ||
        header->sections_at % 4u != 0u) {
        check.fault = NEBULA_MODEL_NOT_A_MODEL;
        return check;
    }
    uint32_t* fields = (uint32_t*)view;
    for (uint32_t i = 0; i < sizeof(NebulaModelView) / 4u; i++) {
        fields[i] = 0u;
    }
    const NebulaModelSection* sections =
        (const NebulaModelSection*)((const unsigned char*)block + header->sections_at);
    for (uint32_t i = 0; i < header->section_count; i++) {
        uint32_t known = 0u;
        for (uint32_t k = 0; k < NEBULA_MODEL_SECTION_COUNT; k++) {
            if (kNebulaModelSections[k].name == sections[i].name) {
                known = 1u;
            }
        }
        if (!known && (sections[i].flags & NEBULA_MODEL_SECTION_REQUIRED) != 0u) {
            check.fault = NEBULA_MODEL_UNKNOWN_REQUIRED;
            check.what = sections[i].name;
            return check;
        }
    }
    for (uint32_t k = 0; k < NEBULA_MODEL_SECTION_COUNT; k++) {
        const NebulaModelSectionUse* use = &kNebulaModelSections[k];
        const NebulaModelSection* section = nebula_model_section(header, use->name);
        if (section == 0) {
            check.fault = NEBULA_MODEL_MISSING_SECTION;
            check.what = use->name;
            return check;
        }
        const uint64_t entries = (uint64_t)section->count * section->stride;
        if (section->at > header->size || section->size > header->size - section->at || section->stride < use->stride ||
            entries > section->size || (use->exact != 0u && section->stride != use->stride) ||
            section->at % use->align != 0u || section->stride % use->align != 0u) {
            check.fault = NEBULA_MODEL_BAD_SECTION;
            check.what = use->name;
            return check;
        }
        if (use->at_field != NEBULA_MODEL_VIEW_NONE) {
            fields[use->at_field] = section->at;
        }
        if (use->count_field != NEBULA_MODEL_VIEW_NONE) {
            fields[use->count_field] = section->count;
        }
        if (use->size_field != NEBULA_MODEL_VIEW_NONE) {
            fields[use->size_field] = section->size;
        }
        if (use->stride_field != NEBULA_MODEL_VIEW_NONE) {
            fields[use->stride_field] = section->stride;
        }
        if (use->name == NEBULA_MODEL_SECTION('M', 'O', 'D', 'L')) {
            if (section->count < 1u) {
                check.fault = NEBULA_MODEL_BAD_SECTION;
                check.what = use->name;
                return check;
            }
            const uint32_t* scalars = (const uint32_t*)((const unsigned char*)block + section->at);
            view->full_weight_count = scalars[0];
            view->source_vertex_count = scalars[1];
        }
    }
    /* Envelopes blend joints by their inverse binds: one a joint (12's readers assumed it and read past the array). */
    if (view->envelope_count != 0u && view->inverse_bind_count < view->joint_count) {
        check.fault = NEBULA_MODEL_BAD_SECTION;
        check.what = NEBULA_MODEL_SECTION('I', 'B', 'N', 'D');
        return check;
    }
    return nebula_model_ranges(block, view);
}

/* A section's name as text ("JNTS"), for a message. */
static inline void nebula_model_section_text(uint32_t name, char out[5]) {
    for (int i = 0; i < 4; i++) {
        const char c = (char)(name >> (8 * i));
        out[i] = c >= 0x20 && c < 0x7F ? c : '?';
    }
    out[4] = 0;
}


/* Joints by number, the number animation tracks and the game use. */
typedef struct NebulaModelJoint {
    float scale[3];
    float rotation[3];
    uint32_t parent;
    float translation[3];
    float radius, min[3], max[3];
    uint32_t child, younger; /* NEBULA_MODEL_NONE when there is none */
    uint32_t first_mesh, mesh_count; /* in joint_meshes: materials in entry order */
    uint8_t kind, scale_compensate, billboard, reserved;
    uint32_t name_at, name_hash;
} NebulaModelJoint;

/* The walk Skeleton::evaluate takes: enter a joint, later leave it, parents before children. */
enum { NEBULA_STEP_ENTER = 0, NEBULA_STEP_LEAVE = 1 };
typedef struct NebulaModelStep {
    uint32_t joint, op;
} NebulaModelStep;

typedef struct NebulaModelDrawMatrix {
    uint32_t weighted; /* 0: index names a joint; 1: index names an envelope */
    uint32_t index;
} NebulaModelDrawMatrix;

typedef struct NebulaModelEnvelope {
    uint32_t first_mix, mix_count;
} NebulaModelEnvelope;

typedef struct NebulaModelMix {
    uint32_t joint;
    float weight;
} NebulaModelMix;

/* NebulaModelMesh.attributes */
enum {
    NEBULA_MESH_NORMAL = 1u << 0,
    NEBULA_MESH_COLOR0 = 1u << 1,
    NEBULA_MESH_COLOR1 = 1u << 2,
    NEBULA_MESH_TANGENTS = 1u << 3,
    /* Level ground whose own normals lean at its rims: the tracer lights it by its planes (made_normals.h level_normals). */
    NEBULA_MESH_LEVEL = 1u << 4,
};

/* Where a mesh keeps coordinate n: stream 1 at 16 for coordinate 0, stream 3 at `offset` for the others;
   NEBULA_MESH_NO_COORD in `stream` when it has none. */
#define NEBULA_MESH_NO_COORD 0xFFu
typedef struct NebulaModelMeshCoord {
    uint8_t stream, reserved;
    uint16_t offset;
} NebulaModelMeshCoord;

/* Stream 0: position, 3 floats. Stream 1: normal 3 floats, colour word, coordinate 0 2 floats (24 bytes).
   Stream 2: draw matrix number, u32, present when single_matrix is NEBULA_MODEL_NONE. Stream 3: the further
   coordinates, 2 floats each in ascending order, then colour 1, then tangent and binormal. */
typedef struct NebulaModelMesh {
    float min[3], max[3], radius;
    uint32_t vertex_count, index_count;
    uint32_t positions_at, attributes_at, matrices_at, further_at, indices_at;
    uint32_t attributes;
    uint32_t further_stride;
    uint32_t single_matrix;
    uint32_t material;
    uint8_t index_bytes, billboard, reserved[2];
    /* Its bending triangles refined: the streams hold refined_vertex_count vertices, vertex_count of them the plain mesh's;
       refined_index_count indices at refined_indices_at draw it round, 0 when it has no bending triangles. */
    uint32_t refined_vertex_count, refined_index_count, refined_indices_at;
    float refined_bow; /* the largest distance a plain edge the refined triangles round stands off its arc, model units;
                          0 unknown (an older cook: the refined triangles are drawn wherever curved surfaces are on) */
    uint32_t coord_count, coords_at; /* NebulaModelMeshCoord by coordinate number, at coords_at from this record */
} NebulaModelMesh;

static inline const NebulaModelMeshCoord* nebula_mesh_coords(const NebulaModelMesh* mesh) {
    return (const NebulaModelMeshCoord*)((const uint8_t*)mesh + mesh->coords_at);
}

static inline int nebula_mesh_has_coord(const NebulaModelMesh* mesh, uint32_t coord) {
    return coord < mesh->coord_count && nebula_mesh_coords(mesh)[coord].stream != NEBULA_MESH_NO_COORD;
}

/* CROW: where a form's row takes its value (FRAME-MODEL 2.11), one for each row of CBLK: a form's rows are the
   FORM's vertex rows then its pixel rows, from first_vertex_row and first_pixel_row. CBLK holds the row in final
   floats, as the material's cooked values give it at load, where `flags` has NEBULA_SOURCE_AT_LOAD, and zeros where
   only the game knows it (the ambient pair, a coordinate's matrix). Every row names its source, since game code and
   mods write any register of any material; a row the material does not have (stage colours, fog) names none. */
enum {
    NEBULA_SOURCE_NONE = 0,           /* nothing writes it: the alpha reference, a warp row with no warp matrix, a row the material does not have */
    NEBULA_SOURCE_REGISTER = 1,       /* index: the stages' register (0 to 2: registers 1 to 3) */
    NEBULA_SOURCE_CONSTANT = 2,       /* index: constant colour 0 to 3 */
    NEBULA_SOURCE_MATERIAL_COLOR = 3, /* index: 0 or 1 */
    NEBULA_SOURCE_AMBIENT = 4,        /* index: 0 or 1, the pair in effect at the draw */
    NEBULA_SOURCE_FOG = 5,            /* start, end, near, far */
    NEBULA_SOURCE_FOG_COLOR = 6,
    NEBULA_SOURCE_PASS = 7,           /* the replacing pass's values */
    NEBULA_SOURCE_MAP_SIZE = 8,       /* index: map n (a scale row: map n's size and its scale map's, SLOT) */
    NEBULA_SOURCE_WARP = 9,           /* index: warp matrix n; part: its row, 0 or 1 */
    NEBULA_SOURCE_COORD = 10,         /* index: coordinate n; part: its matrix's row, 0 to 2 */
    NEBULA_SOURCE_FOG_ANCHOR = 11,    /* a frame record's own alone (no CROW names it): x, y, z and strength of a fog
                                         anchored on a place; each picture makes the record's NEBULA_SOURCE_FOG start and
                                         end from that place's depth in its own view (R5.6) */
};
enum {
    NEBULA_SOURCE_AT_LOAD = 1u << 0,         /* CBLK holds the row's value at load */
    NEBULA_SOURCE_EYE_ON_BILLBOARD = 1u << 1, /* a coordinate reading the eye under a billboard: the view turns it */
    NEBULA_SOURCE_EYE_POSITION = 1u << 2,     /* set by the game in the block it registers (material_form_register): the
                                                 coordinate reads a position, so the view's translation turns it too */
};
typedef struct NebulaModelRowSource {
    uint8_t source; /* NEBULA_SOURCE_* */
    uint8_t flags;  /* NEBULA_SOURCE_AT_LOAD, NEBULA_SOURCE_EYE_ON_BILLBOARD */
    uint8_t rows;   /* how it is written: 1 a copy, 3 a row of a coordinate's matrix, 2 a row of a warp matrix */
    uint8_t part;   /* the row of the matrix, 0 for a copy */
    uint32_t index;
} NebulaModelRowSource;

/* A form's vertex inputs after position and matrix. */
enum {
    NEBULA_INPUT_NORMAL = 0,
    NEBULA_INPUT_COLOR0 = 1,
    NEBULA_INPUT_COLOR1 = 2,
    NEBULA_INPUT_TANGENT = 3,
    NEBULA_INPUT_BINORMAL = 4,
    NEBULA_INPUT_WIDEN = 5, /* a site's widened corner: one uint, which corner */
    NEBULA_INPUT_MATRIX = 6, /* a site's vertex carrying its draw matrix: one uint */
    /* 7: unused from store 36 */
    NEBULA_INPUT_COORD0 = 16, /* + the mesh's coordinate number */
};

/* NebulaModelFormEntry.flags */
enum {
    NEBULA_FORM_NORMAL_COORD = 1u << 0, /* coordinate 0 is the normal through the identity */
    NEBULA_FORM_LIT = 1u << 1,          /* lit at the pixel */
    NEBULA_FORM_ALPHA_TEST = 1u << 2,
    NEBULA_FORM_FOG_LINEAR = 1u << 3,   /* linear fog over a material cooked without any */
};

/* NebulaModelFormEntry.kind: what the form is to the passes, decided at the cook (FRAME-MODEL 2.9). */
enum {
    NEBULA_FORM_KIND_OPAQUE = 0,
    NEBULA_FORM_KIND_ALPHA_TESTED = 1, /* tests alpha, not blended */
    NEBULA_FORM_KIND_BLENDED = 2,      /* its material is translucent (NEBULA_MATL_TRANSLUCENT) */
};

/* NebulaModelFormEntry.alpha_mode: the form's alpha test (R3.9). One compare of alpha with alpha_cutoff, or the
   program's own test of the material's two references. */
enum {
    NEBULA_FORM_ALPHA_NONE = 0,    /* every pixel is drawn */
    NEBULA_FORM_ALPHA_GREATER = 1, /* drawn where alpha > alpha_cutoff */
    NEBULA_FORM_ALPHA_GEQUAL = 2,  /* drawn where alpha >= alpha_cutoff */
    NEBULA_FORM_ALPHA_LESS = 3,    /* drawn where alpha < alpha_cutoff */
    NEBULA_FORM_ALPHA_LEQUAL = 4,  /* drawn where alpha <= alpha_cutoff */
    NEBULA_FORM_ALPHA_PROGRAM = 5, /* a band, an equality or two references: the program tests */
};

/* NebulaModelFormEntry.coord_from: what a coordinate is made from (R3.9). */
enum {
    NEBULA_FORM_COORD_NONE = 0,
    NEBULA_FORM_COORD_OBJECT_POSITION = 1,
    NEBULA_FORM_COORD_OBJECT_NORMAL = 2,
    NEBULA_FORM_COORD_WORLD_POSITION = 3,
    NEBULA_FORM_COORD_WORLD_NORMAL = 4,
    NEBULA_FORM_COORD_EYE_POSITION = 5,
    NEBULA_FORM_COORD_EYE_NORMAL = 6,
    NEBULA_FORM_COORD_TANGENT = 7,
    NEBULA_FORM_COORD_BINORMAL = 8,
    NEBULA_FORM_COORD_COLOR = 9,
    NEBULA_FORM_COORD_UV0 = 16, /* + the mesh's coordinate set */
};

/* NebulaModelFormEntry.coord_kind: how a coordinate is made (R3.9). */
enum {
    NEBULA_FORM_COORD_KIND_NONE = 0,
    NEBULA_FORM_COORD_KIND_UV = 1,          /* a mesh coordinate through a transform */
    NEBULA_FORM_COORD_KIND_ENVIRONMENT = 2, /* from a normal: an environment map */
    NEBULA_FORM_COORD_KIND_PROJECTION = 3,  /* three rows, divided per pixel (a projection) */
    NEBULA_FORM_COORD_KIND_PLANAR = 4,      /* a position through two rows, not divided */
    NEBULA_FORM_COORD_KIND_COLOR = 5,       /* a vertex colour's red and green */
};

/* NebulaModelFormEntry.pass: an edit of the material the programs were written from. */
enum {
    NEBULA_FORM_PASS_PLAYER_LIGHT = 1,
    NEBULA_FORM_PASS_REFLECTION_ALPHA = 2,
    NEBULA_FORM_PASS_PLAYER_OPACITY = 16,
    NEBULA_FORM_PASS_FLEXIBLE_COORDINATES = 32,
};

/* NebulaModelCoordinate.input: what a material's coordinate is made from; a mesh's coordinate set n is UV0 + n. */
enum {
    NEBULA_COORD_INPUT_POSITION = 0,
    NEBULA_COORD_INPUT_NORMAL = 1,
    NEBULA_COORD_INPUT_TANGENT = 2,
    NEBULA_COORD_INPUT_BINORMAL = 3,
    NEBULA_COORD_INPUT_COLOR = 4,
    NEBULA_COORD_INPUT_UV0 = 16,
    NEBULA_COORD_INPUT_NONE = 0xFF, /* an input no program reads */
};

/* NebulaModelCoordinate.matrix: the matrix place (a slot of CMTX) of a coordinate with none. */
#define NEBULA_COORD_IDENTITY NEBULA_NONE32

/* COOR: a material's coordinate: its input by name, its rows (2, or 3 for a projection) and the place of its matrix. */
typedef struct NebulaModelCoordinate {
    uint8_t input; /* NEBULA_COORD_INPUT_* */
    uint8_t rows;  /* 2 or 3 */
    uint8_t reserved[2];
    uint32_t matrix; /* the CMTX slot it reads, NEBULA_COORD_IDENTITY none */
} NebulaModelCoordinate;

/* NebulaModelCoordMatrix.mode: how the matrix is made, by name. Two modes are made as another and keep their number. */
enum {
    NEBULA_COORD_MODE_NONE = 0,
    NEBULA_COORD_MODE_ENVMAP_BASIC = 1,
    NEBULA_COORD_MODE_PROJMAP_BASIC = 2,
    NEBULA_COORD_MODE_VIEW_PROJMAP_BASIC = 3,
    NEBULA_COORD_MODE_VIEW_PROJMAP_BASIC2 = 4, /* made as VIEW_PROJMAP_BASIC */
    NEBULA_COORD_MODE_PROJMAP_BASIC2 = 5,      /* made as PROJMAP_BASIC */
    NEBULA_COORD_MODE_ENVMAP_OLD = 6,
    NEBULA_COORD_MODE_ENVMAP = 7,
    NEBULA_COORD_MODE_PROJMAP = 8,
    NEBULA_COORD_MODE_VIEW_PROJMAP = 9,
    NEBULA_COORD_MODE_ENVMAP_OLD_EFFECT_MTX = 10,
    NEBULA_COORD_MODE_ENVMAP_EFFECT_MTX = 11,
};

/* NebulaModelCoordMatrix.order: the order scale, rotation and translation are applied in. */
enum { NEBULA_COORD_ORDER_BASIC = 0, NEBULA_COORD_ORDER_MAYA = 1 };

/* CMTX: a coordinate matrix of a material, from what the game's texture animation changes (center, scale, rotation,
   translation) and the effect matrix. */
typedef struct NebulaModelCoordMatrix {
    uint32_t slot; /* which of the material's matrices */
    uint8_t mode;  /* NEBULA_COORD_MODE_* */
    uint8_t order; /* NEBULA_COORD_ORDER_* */
    uint8_t projection, reserved;
    float center[3];
    float scale[2];
    float rotation;
    float translation[2];
    float effect[4][4];
} NebulaModelCoordMatrix;

/* NebulaModelFog.curve: the fog's fall-off; the numbers are the cook's input's. */
enum {
    NEBULA_FOG_NONE = 0,
    NEBULA_FOG_LINEAR = 2,
    NEBULA_FOG_EXP = 4,
    NEBULA_FOG_EXP2 = 5,
    NEBULA_FOG_REVERSE_EXP = 6,
    NEBULA_FOG_REVERSE_EXP2 = 7,
};

typedef struct NebulaModelFog {
    uint8_t curve;        /* NEBULA_FOG_* */
    uint8_t orthographic; /* 1: its depth is the view's, not the distance */
    uint8_t reserved[2];
    float start, end, near_z, far_z;
    float color[4];
} NebulaModelFog;

/* NebulaModelSources.flags: what the material has. */
enum {
    NEBULA_SOURCES_AMBIENT = 1u << 0,
    NEBULA_SOURCES_STAGE_COLORS = 1u << 1,
    NEBULA_SOURCES_INDIRECT = 1u << 2,
    NEBULA_SOURCES_FOG = 1u << 3,
};

/* NebulaModelSlot.uses: the stages read the map, the stages or warp orders read the coordinate. */
enum { NEBULA_SLOT_USES_MAP = 1u << 0, NEBULA_SLOT_USES_COORD = 1u << 1 };
#define NEBULA_SLOT_NO_MAP 0xFFFFu

/* A material's slot n: map n, coordinate n and matrix n, as many as anything in the material names. */
typedef struct NebulaModelSlot {
    uint32_t texture;   /* the model texture map n shows, NEBULA_MODEL_NONE none */
    uint16_t scale_map; /* the map coordinate n's scale comes from, NEBULA_SLOT_NO_MAP none */
    uint8_t uses, reserved;
} NebulaModelSlot;



/* MATL: a material apart from the console's fields (FRAME-MODEL 2.9). Its parts by index and count in their
   sections; names are offsets of the block. */
enum {
    NEBULA_MATL_TRANSLUCENT = 1u << 0,  /* drawn in the translucent buffer (decided at the cook) */
    NEBULA_MATL_NORMAL_SCALE = 1u << 1, /* its normals are scaled by normal_scale */
    NEBULA_MATL_ON_BILLBOARD = 1u << 2, /* its joint turns to the eye; eye-space coordinates read world rows */
    /* Drawn blended only so that the game can fade it: opaque in every texel and corner while the value named here is (four
       bits: 0 no such material, 1 to 3 the registers C0 to C2, 4 to 7 the constants, 8 and 9 the material's colours, 15 none
       of them; material_marks.rs mark_fades). */
    NEBULA_MATL_FADES_SHIFT = 3,
    NEBULA_MATL_FADES_MASK = 15u << NEBULA_MATL_FADES_SHIFT,
    NEBULA_MATL_FADES_NONE = 15u,
    /* How far light comes round its bends inside it (skin, fruit, cream, snow), a byte each for red, green and blue in
       steps of 1/1024 of a right angle's cosine; 0 for everything else (pbr_pack.rs wraps_of, program_lit.hlsli). */
    NEBULA_MATL_WRAP_SHIFT = 8,
};
typedef struct NebulaModelMatl {
    uint32_t name_at, name_hash;
    uint32_t same_as; /* materials of a model with one value are the same in everything */
    uint32_t mesh, joint;
    uint32_t flags;          /* NEBULA_MATL_* */
    uint32_t state;          /* its pipeline state, NEBULA_STATE_* */
    uint8_t light_masks[4];  /* each light channel's lights; 0 for a channel that is off */
    uint32_t sources;        /* its MSRC entry */
    uint32_t first_slot, slot_count; /* in SLOT */
    uint32_t first_form, form_count; /* in FORM */
    float normal_scale[3];
} NebulaModelMatl;

/* FORM: one program pair of a material, its rows, map numbers and inputs by range. */
typedef struct NebulaModelFormEntry {
    uint64_t vertex, pixel; /* the programs' hashes */
    uint32_t material;
    uint32_t first_vertex_row, vertex_row_count, first_pixel_row, pixel_row_count; /* in CBLK and CROW */
    uint32_t first_texture, texture_count; /* in FTEX: the material's map numbers */
    uint32_t first_input, input_count;     /* in FINP: NEBULA_INPUT_* */
    uint8_t replace, flags; /* replace: 0 the material's stages, else the replacing pass */
    uint8_t pass, reserved;
    /* Added at FORM's end with their first reader (FRAME-MODEL 2.9): */
    uint8_t kind;           /* NEBULA_FORM_KIND_*, decided at the cook (R3.2b) */
    /* What the form's program does, described (R3.9, P-303 and P-304): */
    uint8_t alpha_mode;     /* NEBULA_FORM_ALPHA_* */
    uint8_t base_slot;      /* the slot whose map the first stage reads as its colour; NEBULA_NONE8 none */
    uint8_t glow_row;       /* the pixel row (of this form's) a stage adds as its colour; NEBULA_NONE8 none */
    float alpha_cutoff;     /* with NEBULA_FORM_ALPHA_GREATER to _LEQUAL */
    uint8_t coord_from[8];  /* each coordinate the material has: NEBULA_FORM_COORD_* */
    uint8_t coord_kind[8];  /* NEBULA_FORM_COORD_KIND_* */
} NebulaModelFormEntry;

/* MSRC: what the game starts a material's sources from (FRAME-MODEL 2.9, 2.11), in floats. */
typedef struct NebulaModelSources {
    uint32_t flags; /* NEBULA_SOURCES_* */
    float material_color[2][4], ambient_color[2][4];
    float registers[4][4];
    float constants[4][4];
    NebulaModelFog fog;
    uint32_t first_coord, coord_count;   /* in COOR */
    uint32_t first_matrix, matrix_count; /* in CMTX */
    uint32_t warp_count;                 /* its indirect matrices (their rows are CBLK's) */
} NebulaModelSources;

/* TEXR: a texture; its image is the record at record_at (TIMG). */
typedef struct NebulaModelTexture {
    uint32_t name_at, record_at;
    uint32_t width, height;
    uint32_t sampler; /* its SAMP entry */
} NebulaModelTexture;

/* SAMP: a sampler as the renderer takes it (NebulaFrameTexture's sampler fields), decoded at the cook
   (FRAME-MODEL 2.10). */
typedef struct NebulaModelSampler {
    uint8_t wrap_s, wrap_t; /* 0 clamp, 1 repeat, 2 mirror */
    uint8_t min_linear, mag_linear;
    uint8_t mip_filter;     /* 0 the first level only, 1 the nearest level, 2 between levels */
    uint8_t anisotropy, reserved[2];
    float min_lod, max_lod, lod_bias;
} NebulaModelSampler;

/* A sampler from the console's codes, the rule the cook applies to a model's textures (model_write.rs
   sampler_bytes). The game's draw sites decide theirs by the same rule once, when a picture is set up
   (SiteTextures); a picture put in a model's place hands over the sampler it decided (ModelData::setTexture). */
static inline NebulaModelSampler nebula_sampler_from_codes(uint8_t wrap_s, uint8_t wrap_t, uint8_t min_code, uint8_t mag_code,
                                                           uint8_t anisotropy, float min_lod, float max_lod, float lod_bias) {
    NebulaModelSampler s;
    s.wrap_s = wrap_s;
    s.wrap_t = wrap_t;
    s.min_linear = (uint8_t)(min_code == 1u || min_code == 3u || min_code == 5u);
    s.mag_linear = (uint8_t)(mag_code != 0u);
    s.mip_filter = (uint8_t)(min_code < 2u ? 0u : min_code < 4u ? 1u : 2u);
    s.anisotropy = anisotropy;
    s.reserved[0] = 0u;
    s.reserved[1] = 0u;
    s.min_lod = min_lod;
    s.max_lod = max_lod;
    s.lod_bias = lod_bias;
    return s;
}

/* Every material's, form's and MSRC entry's parts lie inside their sections (FRAME-MODEL 2.9), and every texture's
   sampler in SAMP (2.10), so a reader indexes them without a check. A fault names the section a range leaves. */
static inline int nebula_model_range_out(uint32_t first, uint32_t count, uint32_t total) {
    return (uint64_t)first + count > total;
}
static inline NebulaModelCheck nebula_model_ranges(const void* block, const NebulaModelView* view) {
    NebulaModelCheck check = {NEBULA_MODEL_FINE, 0u};
    const unsigned char* base = (const unsigned char*)block;
    for (uint32_t i = 0; i < view->material_count && check.fault == NEBULA_MODEL_FINE; i++) {
        const NebulaModelMatl* matl = (const NebulaModelMatl*)nebula_model_entry(base, view->materials_at, view->material_stride, i);
        check.fault = NEBULA_MODEL_BAD_RANGE;
        if (matl->sources >= view->msrc_count) {
            check.what = NEBULA_MODEL_SECTION('M', 'S', 'R', 'C');
        } else if (nebula_model_range_out(matl->first_slot, matl->slot_count, view->slot_count)) {
            check.what = NEBULA_MODEL_SECTION('S', 'L', 'O', 'T');
        } else if (nebula_model_range_out(matl->first_form, matl->form_count, view->form_count)) {
            check.what = NEBULA_MODEL_SECTION('F', 'O', 'R', 'M');
        } else {
            check.fault = NEBULA_MODEL_FINE;
        }
    }
    for (uint32_t i = 0; i < view->msrc_count && check.fault == NEBULA_MODEL_FINE; i++) {
        const NebulaModelSources* sources =
            (const NebulaModelSources*)nebula_model_entry(base, view->msrc_at, view->msrc_stride, i);
        check.fault = NEBULA_MODEL_BAD_RANGE;
        if (nebula_model_range_out(sources->first_coord, sources->coord_count, view->coord_count)) {
            check.what = NEBULA_MODEL_SECTION('C', 'O', 'O', 'R');
        } else if (nebula_model_range_out(sources->first_matrix, sources->matrix_count, view->coord_matrix_count)) {
            check.what = NEBULA_MODEL_SECTION('C', 'M', 'T', 'X');
        } else {
            check.fault = NEBULA_MODEL_FINE;
        }
    }
    for (uint32_t i = 0; i < view->form_count && check.fault == NEBULA_MODEL_FINE; i++) {
        const NebulaModelFormEntry* form = (const NebulaModelFormEntry*)nebula_model_entry(base, view->forms_at, view->form_stride, i);
        check.fault = NEBULA_MODEL_BAD_RANGE;
        if (form->material >= view->material_count) {
            check.what = NEBULA_MODEL_SECTION('M', 'A', 'T', 'L');
        } else if (nebula_model_range_out(form->first_vertex_row, form->vertex_row_count, view->block_count) ||
                   nebula_model_range_out(form->first_pixel_row, form->pixel_row_count, view->block_count)) {
            check.what = NEBULA_MODEL_SECTION('C', 'B', 'L', 'K');
        } else if (nebula_model_range_out(form->first_texture, form->texture_count, view->maps_size)) {
            check.what = NEBULA_MODEL_SECTION('F', 'T', 'E', 'X');
        } else if (nebula_model_range_out(form->first_input, form->input_count, view->inputs_size)) {
            check.what = NEBULA_MODEL_SECTION('F', 'I', 'N', 'P');
        } else {
            check.fault = NEBULA_MODEL_FINE;
        }
    }
    /* CBLK and CROW hold one entry each for every row of every form, in the same order. */
    if (check.fault == NEBULA_MODEL_FINE && view->source_count != view->block_count) {
        check.fault = NEBULA_MODEL_BAD_RANGE;
        check.what = NEBULA_MODEL_SECTION('C', 'R', 'O', 'W');
    }
    for (uint32_t i = 0; i < view->texture_count && check.fault == NEBULA_MODEL_FINE; i++) {
        const NebulaModelTexture* texture =
            (const NebulaModelTexture*)nebula_model_entry(base, view->textures_at, view->texture_stride, i);
        if (texture->sampler >= view->sampler_count) {
            check.fault = NEBULA_MODEL_BAD_RANGE;
            check.what = NEBULA_MODEL_SECTION('S', 'A', 'M', 'P');
        }
    }
    return check;
}

/* RTOM (omm_bake.rs rtom_section): the cook's opacity micromaps for the tracer, an optional section (flags 0). A record
   of NEBULA_MODEL_RTOM_RECORD bytes a mesh (count: the model's mesh count; stride the record), then the micromaps. A
   record holds two NebulaModelMicromap: the mesh's plain triangles' micromap, then its refined triangles' (size 0:
   none). `at` is the micromap's byte in the section, a multiple of 256; its bytes are a tracer MicromapInput's as they
   are (rt_backend.h): 64 bytes of states a triangle (level 4, four states of two bits), at `triangles_at` an 8-byte
   descriptor a triangle (its states' byte, the level as 16 bits, the format as 16 bits), at `indices_at` a uint a
   triangle (its own number); both offsets the first multiple of 256 past what comes before, and nothing after the
   indices, so a micromap's layout names its triangle count exactly. The micromaps were made from the model's own maps: a
   replaced map makes them wrong, and the tracer gives none then. */
#define NEBULA_MODEL_RTOM_RECORD 32u
#define NEBULA_MODEL_RTOM_LEVEL 4u
#define NEBULA_MODEL_RTOM_FORMAT 2u
#define NEBULA_MODEL_RTOM_STATE_BYTES 64u

typedef struct NebulaModelMicromap {
    uint32_t at, size, triangles_at, indices_at;
} NebulaModelMicromap;

/* A model's RTOM section, found and checked whole (nebula_model_micromaps): its bytes and how many meshes it covers. */
typedef struct NebulaModelMicromaps {
    const unsigned char* bytes;
    uint32_t size, mesh_count;
} NebulaModelMicromaps;

typedef enum NebulaModelMicromapsCheck {
    NEBULA_MODEL_RTOM_NONE = 0, /* the file has no RTOM section */
    NEBULA_MODEL_RTOM_FINE = 1,
    NEBULA_MODEL_RTOM_BAD = 2   /* a section that does not hold together: read as none, and said */
} NebulaModelMicromapsCheck;

static inline uint32_t nebula_model_rtom_word(const unsigned char* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* One micromap of a found section, `refined` 0 for the plain triangles: NEBULA_MODEL_RTOM_FINE only when its record names
   one laid out for exactly `triangles` triangles (its descriptors on the first multiple of 256 past their states, its
   indices on the first past the descriptors, its size ending at the last index: a micromap of another count is never
   taken for this one) that holds together as a micromap input (each descriptor its own states at level 4 in four states,
   each index its own triangle); NEBULA_MODEL_RTOM_NONE where the record names none; NEBULA_MODEL_RTOM_BAD otherwise
   (another count, or bytes that do not hold together). */
static inline uint64_t nebula_model_rtom_round(uint64_t bytes) { return (bytes + 255u) / 256u * 256u; }

static inline NebulaModelMicromapsCheck nebula_model_micromap(const NebulaModelMicromaps* maps, uint32_t mesh, int refined,
                                                              uint32_t triangles, NebulaModelMicromap* out) {
    if (maps == 0 || maps->bytes == 0 || mesh >= maps->mesh_count) {
        return NEBULA_MODEL_RTOM_NONE;
    }
    const unsigned char* record = maps->bytes + (uint64_t)mesh * NEBULA_MODEL_RTOM_RECORD + (refined ? 16u : 0u);
    NebulaModelMicromap m;
    m.at = nebula_model_rtom_word(record);
    m.size = nebula_model_rtom_word(record + 4);
    m.triangles_at = nebula_model_rtom_word(record + 8);
    m.indices_at = nebula_model_rtom_word(record + 12);
    if (m.size == 0u) {
        return NEBULA_MODEL_RTOM_NONE;
    }
    const uint64_t states = (uint64_t)triangles * NEBULA_MODEL_RTOM_STATE_BYTES;
    if (triangles == 0u || m.at % 256u != 0u || (uint64_t)m.at + m.size > maps->size ||
        m.at < (uint64_t)maps->mesh_count * NEBULA_MODEL_RTOM_RECORD || m.triangles_at != nebula_model_rtom_round(states) ||
        m.indices_at != nebula_model_rtom_round((uint64_t)m.triangles_at + 8u * (uint64_t)triangles) ||
        (uint64_t)m.size != (uint64_t)m.indices_at + 4u * (uint64_t)triangles) {
        return NEBULA_MODEL_RTOM_BAD;
    }
    const unsigned char* base = maps->bytes + m.at;
    for (uint32_t t = 0; t < triangles; t++) {
        const unsigned char* d = base + m.triangles_at + (uint64_t)t * 8u;
        const uint32_t level_format = nebula_model_rtom_word(d + 4);
        if (nebula_model_rtom_word(d) != t * NEBULA_MODEL_RTOM_STATE_BYTES || (level_format & 0xFFFFu) != NEBULA_MODEL_RTOM_LEVEL ||
            level_format >> 16 != NEBULA_MODEL_RTOM_FORMAT || nebula_model_rtom_word(base + m.indices_at + (uint64_t)t * 4u) != t) {
            return NEBULA_MODEL_RTOM_BAD;
        }
    }
    *out = m;
    return NEBULA_MODEL_RTOM_FINE;
}

/* A model block's RTOM section (`block_size` bytes, `mesh_count` its meshes, nebula_model_view's): NEBULA_MODEL_RTOM_FINE
   with `out` filled when it is whole (inside the block, a record a mesh of the record's stride, every record's two
   micromaps either none or inside the section past the records, on 256 bytes); NEBULA_MODEL_RTOM_NONE without one;
   NEBULA_MODEL_RTOM_BAD for one that does not hold together (truncated, a record pointing past it), which the reader
   takes as none. Each micromap is checked against its triangles when it is used (nebula_model_micromap). */
static inline NebulaModelMicromapsCheck nebula_model_micromaps(const NebulaModelHeader* header, uint32_t block_size,
                                                               uint32_t mesh_count, NebulaModelMicromaps* out) {
    out->bytes = 0;
    out->size = 0u;
    out->mesh_count = 0u;
    const NebulaModelSection* rtom = nebula_model_section(header, NEBULA_MODEL_SECTION('R', 'T', 'O', 'M'));
    if (rtom == 0) {
        return NEBULA_MODEL_RTOM_NONE;
    }
    const uint64_t records = (uint64_t)mesh_count * NEBULA_MODEL_RTOM_RECORD;
    if (rtom->stride != NEBULA_MODEL_RTOM_RECORD || rtom->count != mesh_count || rtom->at % 4u != 0u ||
        (uint64_t)rtom->at + rtom->size > header->size || header->size > block_size || records > rtom->size) {
        return NEBULA_MODEL_RTOM_BAD;
    }
    const unsigned char* bytes = (const unsigned char*)header + rtom->at;
    for (uint32_t r = 0; r < 2u * mesh_count; r++) {
        const unsigned char* form = bytes + (uint64_t)r * 16u;
        const uint32_t at = nebula_model_rtom_word(form), size = nebula_model_rtom_word(form + 4);
        if (size != 0u && (at % 256u != 0u || at < records || (uint64_t)at + size > rtom->size)) {
            return NEBULA_MODEL_RTOM_BAD;
        }
    }
    out->bytes = bytes;
    out->size = rtom->size;
    out->mesh_count = mesh_count;
    return NEBULA_MODEL_RTOM_FINE;
}

/* SKN4, TANG and BNRM (model_write.rs cook_sections): optional sections of a vertex stream a mesh. A record a mesh (count:
   the model's mesh count, stride NEBULA_MODEL_STREAM_RECORD): its first vertex among the section's vertices and its vertex
   count (0, 0: none for that mesh), then every mesh's vertices in mesh order, `item` bytes each:
   - SKN4, 16 bytes: four joints (u16, the model's joints) and four weights (unorm16, summing to 65535), for a mesh of
     more than one matrix; its vertices are the mesh's (refined_vertex_count where it has a refined form, else
     vertex_count), in its positions' order.
   - TANG, 8 bytes: the MikkTSpace tangent of the refined triangles, snorm16 x, y, z in the vertex's own space, and its
     sign (snorm16 w, +-32767).
   - BNRM, 8 bytes: the shading normal (card_trim's bent normals), snorm16 x, y, z, 0, in the vertex's own space. */
#define NEBULA_MODEL_STREAM_RECORD 8u
#define NEBULA_MODEL_SKN4_ITEM 16u
#define NEBULA_MODEL_TANG_ITEM 8u
#define NEBULA_MODEL_BNRM_ITEM 8u

typedef struct NebulaModelMeshStream {
    const unsigned char* bytes; /* the mesh's first vertex's item */
    uint32_t count;             /* its vertices */
} NebulaModelMeshStream;

/* Mesh `mesh`'s vertices of section `name` (`item` bytes each) in a model block of `block_size` bytes with `mesh_count`
   meshes: NEBULA_MODEL_RTOM_FINE with `out` set when the section and the record hold together (the records inside the
   section, of its stride and the meshes' count; the mesh's vertices inside it); NEBULA_MODEL_RTOM_NONE without the
   section or with a record of no vertices; NEBULA_MODEL_RTOM_BAD for a section or record that does not hold together. */
static inline NebulaModelMicromapsCheck nebula_model_mesh_stream(const NebulaModelHeader* header, uint32_t block_size, uint32_t name,
                                                                 uint32_t mesh_count, uint32_t item, uint32_t mesh,
                                                                 NebulaModelMeshStream* out) {
    out->bytes = 0;
    out->count = 0u;
    const NebulaModelSection* section = nebula_model_section(header, name);
    if (section == 0) {
        return NEBULA_MODEL_RTOM_NONE;
    }
    const uint64_t records = (uint64_t)mesh_count * NEBULA_MODEL_STREAM_RECORD;
    if (section->stride != NEBULA_MODEL_STREAM_RECORD || section->count != mesh_count || section->at % 4u != 0u ||
        (uint64_t)section->at + section->size > header->size || header->size > block_size || records > section->size ||
        mesh >= mesh_count || item == 0u) {
        return NEBULA_MODEL_RTOM_BAD;
    }
    const unsigned char* bytes = (const unsigned char*)header + section->at;
    const uint32_t first = nebula_model_rtom_word(bytes + (uint64_t)mesh * NEBULA_MODEL_STREAM_RECORD);
    const uint32_t count = nebula_model_rtom_word(bytes + (uint64_t)mesh * NEBULA_MODEL_STREAM_RECORD + 4u);
    if (count == 0u) {
        return NEBULA_MODEL_RTOM_NONE;
    }
    const uint64_t at = records + (uint64_t)first * item;
    if (at + (uint64_t)count * item > section->size) {
        return NEBULA_MODEL_RTOM_BAD;
    }
    out->bytes = bytes + at;
    out->count = count;
    return NEBULA_MODEL_RTOM_FINE;
}

#ifdef __cplusplus
}
static_assert(sizeof(NebulaModelMicromap) == 16);
static_assert(sizeof(NebulaModelCoordinate) == 8);
static_assert(sizeof(NebulaModelMeshCoord) == 4);
static_assert(sizeof(NebulaModelSlot) == 8);
static_assert(sizeof(NebulaModelStep) == 8);
static_assert(sizeof(NebulaModelDrawMatrix) == 8);
static_assert(sizeof(NebulaModelHeader) == 28 * 4);
static_assert(sizeof(NebulaModelJoint) == 96);
static_assert(sizeof(NebulaModelMesh) == 100);
static_assert(sizeof(NebulaModelMatl) == 64);
static_assert(sizeof(NebulaModelFormEntry) == 80);
static_assert(sizeof(NebulaModelSources) == 252);
static_assert(sizeof(NebulaModelTexture) == 20);
static_assert(sizeof(NebulaModelSampler) == 20);
static_assert(sizeof(NebulaModelCoordMatrix) == 104);
static_assert(sizeof(NebulaModelFog) == 36);
static_assert(sizeof(NebulaModelRowSource) == 8);
#endif
