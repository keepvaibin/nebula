/* SPDX-License-Identifier: GPL-3.0-only */
/* A cooked movie, NMOV (crates/nebula-import/src/cook/thp.rs writes it from a THP, movie_cook.rs from a mod's AV1 video),
   host order. A 64-byte header (MovieStream.hpp MovieFileHeader: the frame count at 4, the frame table's offset at 0x10,
   the codec, colour, flags and sound rate words at 0x24 to 0x30), then the frame table: one NebulaMovieFrame per frame, in
   playing order; then the frames, each at a multiple of NEBULA_MOVIE_FRAME_ALIGN: its video, then each sound track's
   record (`audio` bytes each: its stereo sample count as a u32, then the samples, PCM16, left and right in turn), then
   zeros to its size. The game (MovieStream) and the host (render/movie_playback.cpp) read the table where the file holds
   it; nothing walks the frames. */
#pragma once

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEBULA_MOVIE_HEADER 0x40u
#define NEBULA_MOVIE_FRAME_ALIGN 32u

typedef struct NebulaMovieFrame {
    uint32_t at;    /* the frame's offset in the file */
    uint32_t size;  /* its bytes, padding included */
    uint32_t video; /* its video's bytes, from `at` */
    uint32_t audio; /* one sound track's record's bytes, after the video (0 with no sound) */
} NebulaMovieFrame;

#ifdef __cplusplus
static_assert(sizeof(NebulaMovieFrame) == 16, "a frame table entry is 16 bytes");
#else
_Static_assert(sizeof(NebulaMovieFrame) == 16, "a frame table entry is 16 bytes");
#endif

/* Frame `index` of the `frames` entries of the table at `table_at` (the header's word at 0x10) of a file of `file_size`
   bytes with `tracks` sound tracks: 1 when the table lies inside the file, the frame after it and inside the file, aligned,
   and holding its video and records; else 0. The entry is copied out (the table need not be aligned in memory). */
static inline int nebula_movie_frame(const uint8_t* data, uint64_t file_size, uint32_t table_at, uint32_t frames,
                                     uint32_t tracks, uint32_t index, NebulaMovieFrame* out) {
    const uint64_t table_end = (uint64_t)table_at + (uint64_t)frames * sizeof(NebulaMovieFrame);
    if (data == 0 || index >= frames || table_at < NEBULA_MOVIE_HEADER || table_end > file_size) {
        return 0;
    }
    memcpy(out, data + table_at + (uint64_t)index * sizeof(NebulaMovieFrame), sizeof(*out));
    const uint64_t used = (uint64_t)out->video + (uint64_t)out->audio * tracks;
    return out->at >= table_end && (uint64_t)out->at + out->size <= file_size && used <= out->size &&
           out->at % NEBULA_MOVIE_FRAME_ALIGN == 0u;
}

#ifdef __cplusplus
}
#endif
