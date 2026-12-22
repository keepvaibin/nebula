// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#ifndef NEBULA_MOD_LOG_ROWS_H
#define NEBULA_MOD_LOG_ROWS_H
/* Which entries of the mod log are one problem. A package carries its code once for each platform, so one mistake in it is
   found up to nine times: the same finding of code/windows-x64/mod.dll, code/linux-x64/mod.so and the rest. The Mods > Log
   page shows those as one row (galaxy/ui/log_groups.h), and the notice at the start counts them once
   (Game/System/LumaModLog.cpp). Both ask here, so the notice's number is the page's.

   Header-only, no library calls: the game module and the host use it. */

namespace nebula_mod_log {

/* What an entry says, as both keep it. `text` is the played language's; no pointer is null. */
struct Said {
    unsigned source;
    unsigned level;
    unsigned code;
    unsigned line;
    const char* file;
    const char* text;
    const char* code_name;
};

/* In "code/<platform>/<name>": where <name> starts; 0 for any other file. */
inline unsigned code_file_name(const char* file) {
    const char* const folder = "code/";
    unsigned at = 0;
    while (folder[at] != 0) {
        if (file[at] != folder[at]) return 0;
        at++;
    }
    const unsigned platform = at;
    while (file[at] != 0 && file[at] != '/') at++;
    return at == platform || file[at] == 0 || file[at + 1] == 0 ? 0u : at + 1;
}

/* The length of `part` where `text` starts with it, else 0. */
inline unsigned starts_with(const char* text, const char* part) {
    unsigned n = 0;
    while (part[n] != 0) {
        if (text[n] != part[n]) return 0;
        n++;
    }
    return n;
}

/* Two entries of one mod are one problem: the same finding (source, level, code) of two platforms' code, with no line,
   in words alike but for each one's own file. */
inline bool one_problem(const Said& a, const Said& b) {
    if (a.source != b.source || a.level != b.level || a.code != b.code || a.line != 0 || b.line != 0) return false;
    if (code_file_name(a.file) == 0 || code_file_name(b.file) == 0) return false;
    const auto alike = [](const char* p, const char* q) {
        while (*p != 0 && *p == *q) {
            p++;
            q++;
        }
        return *p == *q;
    };
    if (!alike(a.code_name, b.code_name)) return false;
    const char* p = a.text;
    const char* q = b.text;
    while (*p != 0 || *q != 0) {
        const unsigned in_a = starts_with(p, a.file);
        const unsigned in_b = starts_with(q, b.file);
        if ((in_a == 0) != (in_b == 0)) return false;
        if (in_a == 0 && *p != *q) return false;
        p += in_a != 0 ? in_a : 1u;
        q += in_b != 0 ? in_b : 1u;
    }
    return true;
}

}  // namespace nebula_mod_log
#endif
