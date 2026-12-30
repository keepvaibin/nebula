/* SPDX-FileCopyrightText: 2026 keepvaibin */
/* SPDX-License-Identifier: GPL-3.0-only */
/* The HD pictures and cutscenes of the player's own copy of the Switch version, as a mod's files (switch_assets.rs).
   Resolved by name from nebula_import (Windows, Linux, Android) or linked (Apple). Paths are UTF-8. */
#ifndef NEBULA_SWITCH_H
#define NEBULA_SWITCH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Given the bytes done and all there are; zero stops the conversion. */
typedef int32_t (*NebulaSwitchProgress)(void* context, uint64_t done, uint64_t total);

typedef struct NebulaSwitchReport {
    uint32_t size; /* sizeof(NebulaSwitchReport) */
    uint32_t movies; /* cutscenes in the dump, and those written */
    uint32_t movies_written;
    uint32_t reserved;
    uint64_t pictures; /* HD pictures in the dump, without their smaller levels */
    uint64_t matched;  /* those with a texture of the Wii game, and written */
    uint64_t damaged;  /* those that could not be read */
    uint64_t files;    /* files written, and their bytes */
    uint64_t bytes;
} NebulaSwitchReport;

/* Non-zero when `path` is, holds or is inside an extracted copy of the Switch version. Reads folder names only. */
int32_t nebula_switch_find(const char* path);

/* Writes the dump at `path` into `folder` as a mod's textures/ (under Dolphin's names) and, when `with_movies`, movies/.
   Returns 1, or 0 with why in `why`: "CANCELLED", "NO ROOM" (it needs more than `room` bytes), or words. */
int32_t nebula_switch_convert(const char* path, const char* folder, int32_t with_movies, uint64_t room,
                              NebulaSwitchProgress progress, void* context, NebulaSwitchReport* report, char* why,
                              uint32_t why_size);

#ifdef __cplusplus
}
#endif

#endif
