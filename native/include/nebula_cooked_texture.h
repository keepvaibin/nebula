/* SPDX-License-Identifier: GPL-3.0-only */
/* A texture as Nebula keeps it: a 64-byte header, then its levels, largest first. Level l is max(1, width >> l) by
   max(1, height >> l) texels in rows from the top, packed (no row padding), each texel as `layout` says.

   The cooker (crates/nebula-import) writes one where a disc file held a texture's image: the image's offset in the
   file (ResTIMG, TPL, a font's sheets) then points at this record, colour-indexed images come with their palette
   applied, and the levels are what the renderer samples. Images the game makes while it runs are records too
   (NEBULA_TEXTURE_LINEAR_*). The renderer takes a record whole (texture_register, NEBULA_TEXTURE_IMAGE) and never decodes. */
#pragma once

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEBULA_TEXTURE_MAGIC "NbTextur"
#define NEBULA_TEXTURE_VERSION 4u
#define NEBULA_TEXTURE_HEADER 64u
#define NEBULA_TEXTURE_MAX_LEVELS 32u
/* NebulaTextureImage.format of a record handed over whole (texture_register). */
#define NEBULA_TEXTURE_IMAGE 0x40u
/* NebulaTextureImage.format of texels the game wrote, one level in rows from the top, packed, laid out as
   NEBULA_TEXTURE_L8 / _LA8 / _RGBA8 (nebula_texture_linear_layout): the host keeps them as a record. */
#define NEBULA_TEXTURE_LINEAR_L8 0x41u
#define NEBULA_TEXTURE_LINEAR_LA8 0x42u
#define NEBULA_TEXTURE_LINEAR_RGBA8 0x43u
/* source_format of a record the game made while running. */
#define NEBULA_TEXTURE_MADE 0xFFu

enum {
    NEBULA_TEXTURE_RGBA8 = 0, /* r, g, b, a */
    NEBULA_TEXTURE_L8 = 1,    /* l: r = g = b = a = l */
    NEBULA_TEXTURE_LA8 = 2,   /* l, a: r = g = b = l */
    /* The disc's CMPR textures (opaque, whole blocks only; anything else cooks as RGBA8) in the form the cooking device's
       GPU samples (crates/nebula-import/src/cook/block_forms.rs), 4x4 blocks in rows, ceil(width / 4) across. BC1: 8
       bytes a block, two RGB565 colours c0, c1 (little-endian), then 16 2-bit indices (little-endian; texel (x, y) of
       the block at bit 2 * (4y + x)); with c0 > c1, 2 and 3 are (2 c0 + c1) / 3 and (c0 + 2 c1) / 3, else 2 is
       (c0 + c1) / 2 and 3 transparent black (never used: the blocks are opaque). The endpoints are refit so that BC1's
       thirds come nearest the console's 5/8 + 3/8 mixes. ASTC4: 16 bytes a block, ASTC 4x4 LDR (one partition, RGB direct
       endpoints at 8 bits, weights at 3, 4, 6, 8 or 12 levels), fitted to the console's colours. BC7 (a computer's):
       16 bytes a block, Direct3D 11's BC7, encoded from the console's decoded colours and the cook's made levels (no
       level held in RGB565). A GPU that samples none of them has the blocks decoded to texels when they are uploaded
       (render/texture_blocks.h). */
    NEBULA_TEXTURE_BC1 = 3,
    NEBULA_TEXTURE_ASTC4 = 4,
    NEBULA_TEXTURE_BC7 = 5,
};

enum {
    /* Levels below the first were made by the cook from the first, in linear light: Original draws keep to the first level,
       Enhanced and Ray Traced sample them (render/core/material_block.h keeps_first_level). */
    NEBULA_TEXTURE_GENERATED_LEVELS = 1u << 0,
    /* The record's own levels were drawn by hand, not made smaller from the first (the cook's judge, cook/texture.rs
       authored_levels, the same as the runtime's detail::authored_levels): a draw shows the level the game showed. Never
       with NEBULA_TEXTURE_GENERATED_LEVELS. A record the game makes (NEBULA_TEXTURE_MADE) has no cook behind it: the
       runtime judges it once when it is registered. */
    NEBULA_TEXTURE_AUTHORED_LEVELS = 1u << 1,
};

/* The layout of texels handed over as NEBULA_TEXTURE_LINEAR_L8 / _LA8 / _RGBA8. */
static inline uint8_t nebula_texture_linear_layout(uint8_t format) {
    return format == NEBULA_TEXTURE_LINEAR_L8    ? (uint8_t)NEBULA_TEXTURE_L8
           : format == NEBULA_TEXTURE_LINEAR_LA8 ? (uint8_t)NEBULA_TEXTURE_LA8
                                                 : (uint8_t)NEBULA_TEXTURE_RGBA8;
}

/* The NEBULA_TEXTURE_LINEAR_* code of a layout of texels (RGBA8, L8, LA8): texture packs name a record the game made by
   it and its texels. */
static inline uint8_t nebula_texture_linear_code(uint8_t layout) {
    return layout == NEBULA_TEXTURE_L8    ? (uint8_t)NEBULA_TEXTURE_LINEAR_L8
           : layout == NEBULA_TEXTURE_LA8 ? (uint8_t)NEBULA_TEXTURE_LINEAR_LA8
                                          : (uint8_t)NEBULA_TEXTURE_LINEAR_RGBA8;
}

/* Standalone native texture metadata. The image record follows at image_at.
   Particle and Mii source headers are migrated with their own batches. */
#define NEBULA_TEXTURE_INFO_MAGIC 0x4954424Eu /* NBTI */
#define NEBULA_TEXTURE_INFO_VERSION 1u
typedef struct NebulaTextureInfo {
    uint32_t magic, version, width, height;
    uint32_t levels, image_at;
    float min_lod, max_lod, lod_bias;
    uint8_t format, transparency, wrap_s, wrap_t;
    uint8_t mipmap, anisotropy, min_filter, mag_filter;
    uint8_t reserved[20];
} NebulaTextureInfo;

typedef struct NebulaTexture {
    char magic[8];          /* NEBULA_TEXTURE_MAGIC, no terminator */
    uint32_t version;       /* NEBULA_TEXTURE_VERSION */
    uint32_t size;          /* the whole record, header included */
    uint32_t width, height; /* level 0, in texels */
    uint32_t levels;         /* 1 .. NEBULA_TEXTURE_MAX_LEVELS */
    uint8_t layout;         /* NEBULA_TEXTURE_RGBA8, _L8, _LA8, _BC1, _ASTC4 or _BC7 */
    uint8_t source_format;  /* the pixel format the image was authored in (texture-pack names), NEBULA_TEXTURE_MADE (the host
                               names one by nebula_texture_linear_code and its level-0 texels) */
    uint8_t flags;          /* NEBULA_TEXTURE_GENERATED_LEVELS, NEBULA_TEXTURE_AUTHORED_LEVELS */
    uint8_t reserved_byte;
    /* image_id: the same for every record of one source image (a model groups its draws by it). name_hash: FNV-1a 64 of
       the texture's name in lower case, "<model stem>/<texture>" or "<file stem>" (NebulaData/TextureNames.tsv), which
       texture packs replace it by; 0 for one without a name (an image the game makes). */
    uint64_t image_id;
    uint64_t name_hash;
    uint8_t reserved[16];
} NebulaTexture;

#ifdef __cplusplus
static_assert(sizeof(NebulaTextureInfo) == 64);
static_assert(sizeof(NebulaTexture) == NEBULA_TEXTURE_HEADER, "the texture header is 64 bytes");
#else
_Static_assert(sizeof(NebulaTexture) == NEBULA_TEXTURE_HEADER, "the texture header is 64 bytes");
#endif

/* The bytes of one texel in a layout of texels (RGBA8, L8, LA8). */
static inline uint32_t nebula_texture_texel_bytes(uint8_t layout) {
    return layout == NEBULA_TEXTURE_RGBA8 ? 4u : layout == NEBULA_TEXTURE_LA8 ? 2u : 1u;
}

/* How a texture wraps and filters, as texture headers and layouts store them. A minifying filter also says how it uses
   levels: the first only (nearest, linear), the nearest level, or between levels. */
enum { NEBULA_WRAP_CLAMP = 0, NEBULA_WRAP_REPEAT = 1, NEBULA_WRAP_MIRROR = 2 };
enum {
    NEBULA_FILTER_NEAREST = 0,
    NEBULA_FILTER_LINEAR = 1,
    NEBULA_FILTER_NEAREST_NEAREST_LEVEL = 2,
    NEBULA_FILTER_LINEAR_NEAREST_LEVEL = 3,
    NEBULA_FILTER_NEAREST_BETWEEN_LEVELS = 4,
    NEBULA_FILTER_LINEAR_BETWEEN_LEVELS = 5,
};

/* The bytes of `levels` levels of a width x height texture in `layout`, header excluded. Counted in 64 bits: a
   record's size check compares it with the record's bytes, and a 32-bit sum of a large image wraps (65536 x 65536
   RGBA8 is 2^34 bytes, 0 in 32 bits). */
static inline uint64_t nebula_texture_level_bytes(uint32_t width, uint32_t height, uint32_t levels, uint8_t layout) {
    uint64_t total = 0;
    for (uint32_t l = 0; l < levels && l < 32u; l++) {
        const uint64_t w = width >> l != 0 ? width >> l : 1u;
        const uint64_t h = height >> l != 0 ? height >> l : 1u;
        total += layout == NEBULA_TEXTURE_BC1                                     ? ((w + 3u) / 4u) * ((h + 3u) / 4u) * 8u
                 : layout == NEBULA_TEXTURE_ASTC4 || layout == NEBULA_TEXTURE_BC7 ? ((w + 3u) / 4u) * ((h + 3u) / 4u) * 16u
                                                                                  : w * h * nebula_texture_texel_bytes(layout);
    }
    return total;
}

/* The record at `p`, or NULL when `p` holds none (or one of another version). */
static inline const NebulaTexture* nebula_texture_record(const void* p) {
    const NebulaTexture* t = (const NebulaTexture*)p;
    if (p == NULL || memcmp(t->magic, NEBULA_TEXTURE_MAGIC, 8) != 0 || t->version != NEBULA_TEXTURE_VERSION) {
        return NULL;
    }
    return t;
}

/* Writes a record's header at `p` for an image the game makes; its levels follow at p + NEBULA_TEXTURE_HEADER. */
static inline void nebula_texture_init(void* p, uint32_t width, uint32_t height, uint32_t levels, uint8_t layout,
                                       uint8_t flags) {
    NebulaTexture* t = (NebulaTexture*)p;
    memset(t, 0, sizeof(*t));
    memcpy(t->magic, NEBULA_TEXTURE_MAGIC, 8);
    t->version = NEBULA_TEXTURE_VERSION;
    t->width = width;
    t->height = height;
    t->levels = levels;
    t->layout = layout;
    t->source_format = NEBULA_TEXTURE_MADE;
    t->flags = flags;
    /* An image the game makes: its size fits a record's 32 bits (the largest is a few megabytes). */
    t->size = (uint32_t)(NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(width, height, levels, layout));
}

#ifdef __cplusplus
}
#endif
