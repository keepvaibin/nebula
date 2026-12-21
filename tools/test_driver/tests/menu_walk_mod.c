/* SPDX-FileCopyrightText: 2026 keepvaibin */
/* SPDX-License-Identifier: GPL-3.0-only */
/* The smallest mod: it binds nothing and does nothing. menu_walk_test.py puts its library where LumaLink would put a
   mod's built code, for the import's checks; no test here starts it. Its luma_mod is written out, since LUMA_MOD is for
   the compiler LumaLink builds mods with. */
#include <luma.h>

static int32_t start(const LumaCore* core, const LumaMod* self) {
    (void)core;
    (void)self;
    return 0;
}

LUMA_EXPORT const LumaModInfo luma_mod = {sizeof(LumaModInfo), LUMA_API, 0, 0, start};
