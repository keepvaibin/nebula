// SPDX-License-Identifier: GPL-3.0-only
// A running mod's two names, read the same way by the host and the game module.
//
// Its session id: what the mods list, its settings, its data folder, its saves and every report name it by. A mod's own
// luma.json id, or for a modpack's member "<pack id>+<mod id>" (galaxy/mods.h pack_member_key), so the same mod alone and
// in a pack keep their own data.
// Its content id: its luma.json id alone, the part after the '+'. What other mods need it by, and the folder its cooked
// files are under (Luma/<content id>/...). One copy of a content id is on at a time.
//
// Each question has one answer here: where are its files (nebula_mod_content_id), and is this running mod the one that
// id names (nebula_mod_is). No other place splits a session id.
#pragma once

#include <stddef.h>

// The longest session id: two ids of 64 characters and the '+' (galaxy/luma.h kSessionModIdMost), then its end.
#define NEBULA_MOD_ID_MOST 129u
#define NEBULA_MOD_ID_BYTES 130u

// Where the content id starts in the `length` bytes of `id`: 0 for a mod's own id.
static inline size_t nebula_mod_content_at(const char* id, size_t length) {
    size_t i;
    for (i = length; i > 0; i--) {
        if (id[i - 1] == '+') {
            return i;
        }
    }
    return 0;
}

// The content id of a session id, a part of the same text. Null for null.
static inline const char* nebula_mod_content_id(const char* id) {
    size_t length = 0;
    if (id == NULL) {
        return NULL;
    }
    while (id[length] != 0) {
        length++;
    }
    return id + nebula_mod_content_at(id, length);
}

// Whether the running mod `session` (its session id) is the one `id` names: the same session id, or its content id.
static inline int nebula_mod_is(const char* session, size_t session_length, const char* id, size_t id_length) {
    size_t from = 0;
    int pass;
    for (pass = 0; pass < 2; pass++) {
        if (session_length - from == id_length) {
            size_t i = 0;
            while (i < id_length && session[from + i] == id[i]) {
                i++;
            }
            if (i == id_length) {
                return 1;
            }
        }
        from = nebula_mod_content_at(session, session_length);
        if (from == 0) {
            return 0;
        }
    }
    return 0;
}
