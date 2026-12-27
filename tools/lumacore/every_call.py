"""every_call.py HEADERS OUT.c: writes the source of the mod that calls every function of every service.

The functions, their parameters and the structs they take are read from the SDK's own headers (native/include/luma_*.h), so a
new function is called from the day its header has it. Each call takes values that fit the types and are odd in every way a mod
can get wrong: nothing, the ends of the range, numbers that are none, names of nothing, handles that ended, lists that are
empty, structs of the wrong size. The mod (tests/mods/services/mods/every-call) makes some calls a frame, in play and while
drawing, and writes how many functions it called and how many of them answered LUMA_OK at least once. The game must go on."""
import pathlib
import re
import sys

# What the mod does not call, and why.
LEFT_OUT = {
    ("LumaGameService", "warp"): "leaves the stage: called now and then only (BIG)",
    ("LumaInspectService", "stage_reload"): "leaves the stage: called now and then only (BIG)",
}
# What opens a question the game waits in until the player answers: called at the very end, odd values and all.
ASKS = {("LumaModsInstallService", "request"), ("LumaModsInstallService", "propose_stack")}
# After these the mod puts the clock back, or the run would stand still, and its own frame function, or it would call no more.
AFTER = {"hold": "release(lt_mod)", "set_rate": "set_rate(lt_mod, 1000)", "on_frame": "on_frame(lt_mod, frame, 0)"}
FLOATS = {"float", "double"}
INTS = {"uint8_t", "int8_t", "uint16_t", "int16_t", "uint32_t", "int32_t", "uint64_t", "int64_t", "bool", "char"}
COUNT = re.compile(r"count|length|len|size|room|most|bytes|capacity|num|frames|samples")


def plain(path):
    return re.sub(r"/\*.*?\*/", " ", path.read_text(encoding="utf-8"), flags=re.S)


def declared(text):
    """`const float a[3], b` as [(type, name, array)]."""
    out = []
    for piece in filter(None, (" ".join(p.split()) for p in text.split(";"))):
        if "(*" in piece:
            m = re.match(r"(.*)\(\*(\w+)\)\((.*)\)$", piece)
            out.append(("fn " + piece.replace("(*%s)" % m[2], "(*)"), m[2], ""))
            continue
        m = re.match(r"((?:const |struct |unsigned )*\w+)\s*(.*)$", piece)
        for one in m[2].split(","):
            n = re.match(r"\s*((?:\*|\bconst\b|\s)*)(\w+)\s*((?:\[[^\]]*\])*)\s*$", one)
            if not n:
                raise SystemExit("every_call: cannot read %r" % piece)
            out.append((m[1] + n[1].replace(" ", ""), n[2], n[3]))
    return out


def main():
    include, target = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    structs, enums, handles, callbacks, services, names, heads = {}, set(), set(), set(), [], {}, []
    for path in sorted(include.glob("luma_*.h")):
        text = plain(path)
        # The headers that hold no service a mod calls: the host's side, the test extension's and C++'s.
        if path.name != "luma_services.h" and (path.name == "luma_harness.h" or not re.search(r"typedef struct Luma\w+Service \{", text)):
            continue
        enums.update(re.findall(r"typedef enum (\w+)", text))
        handles.update(re.findall(r"typedef LumaHandle (\w+);", text))
        callbacks.update(re.findall(r"typedef \w+ \(\*(\w+)\)", text))
        for name, body in re.findall(r"typedef struct (Luma\w+) \{(.*?)\n\} \1;", text, flags=re.S):
            if not name.endswith("Service"):
                structs[name] = declared(body)
                continue
            functions = []
            for m in re.finditer(r"([\w ]+?[\w\*]\s*)\(\*(\w+)\)\((.*?)\);", body, flags=re.S):
                functions.append((m[1].strip(), m[2], [" ".join(p.split()) for p in m[3].split(",")]))
            services.append((name, functions))
        for macro, value in re.findall(r"#define (LUMA_\w+)_NAME \"([\w.]+)\"", text):
            names[macro] = value
        heads.append(path.name)
    # A service's struct and its name macro: LumaNetLocalService and LUMA_NET_LOCAL.
    macro_of = {}
    for name, _ in services:
        key = re.sub(r"(?<!^)(?=[A-Z])", "_", name[4:-7]).upper()
        hits = [m for m in names if m[5:] == key]
        macro_of[name] = hits
    c = []
    put = c.append
    put('/* Written by tools/lumacore/every_call.py from the SDK\'s headers: do not edit. */')
    put('#include "../../../../src/loader/lt.h"')
    for h in heads:
        put("#include <%s>" % h)
    put(BASE)
    pools = sorted(handles | {"LumaHandle"})
    for h in pools:
        put("static uint64_t pool_%s[16]; static unsigned pooled_%s;" % (h, h))
        put("static uint64_t any_%s(void) { return any_handle(pool_%s, pooled_%s); }" % (h, h, h))
        put("static void keep_%s(uint64_t h) { if (h != 0) pool_%s[pooled_%s++ %% 16u] = h; }" % (h, h, h))
    for s in structs:
        put("static void fill_%s(%s* p, int deep);" % (s, s))

    def value(kind, name):
        """An expression of the type by value, or None."""
        t = kind.replace("const ", "")
        if t in FLOATS:
            return "any_float()"
        if t == "bool":
            return "(rnd(2) != 0)"
        if t in INTS:
            if name == "buttons":  # never HOME: its menu waits for the player too
                return "(%s)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME)" % t
            return "(%s)any_int()" % t
        if t in enums:
            return "(%s)any_small()" % t
        if t in handles or t == "LumaHandle":
            return "any_%s()" % t
        if t == "LumaColor":
            return "(uint32_t)next()"
        if t == "LumaActor":
            return "any_actor()"
        if t in ("LumaEffectName", "LumaModelName"):
            return "any_text()"
        if t in callbacks:
            return "(%s)(void*)%s" % (t, "called" if t != "LumaDrawFn" else "drawn")
        return None

    def pointer(kind, deep):
        """An expression for a pointer to `kind` (without its last star)."""
        const = "const " in kind
        t = kind.replace("const ", "")
        if t == "char":
            return "any_text()" if const else "(char*)room(0)"
        if t in structs:
            return "(%s*)some_%s(%s, %s)" % (t, t, "1" if const else "0", deep)
        if t in FLOATS and const:
            return "(const float*)floats()"
        if t.endswith("*") or t == "void*":
            return "(void*)room(0)"
        return "(void*)room(%d)" % (1 if const else 0)

    for s in structs:
        put("static %s* some_%s(int in, int deep) {" % (s, s))
        put("    if (rnd(24) == 0) return 0;")
        put("    %s* p = (%s*)room(0);" % (s, s))
        put("    if (p == 0) return 0;")
        put("    const int before = calm;")
        put("    if (deep == 0) calm = rnd(3) == 0;")
        put("    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_%s(p + i, deep + 1);" % s)
        if structs[s] and structs[s][0][1] == "size" and structs[s][0][0] == "uint32_t":
            put("    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);")
            # The first entry's size is how far apart a list's entries are: a list of 64 must still fit the room.
            put("    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();")
        put("    calm = before;")
        put("    return p;")
        put("}")
    for s, fields in structs.items():
        put("static void fill_%s(%s* p, int deep) {" % (s, s))
        put("    (void)deep;")
        before = ""
        for i, (kind, name, array) in enumerate(fields):
            if i == 0 and name == "size" and kind == "uint32_t":
                put("    p->size = sizeof(*p);")
                continue
            at = "p->" + name
            if kind.startswith("fn "):
                put("    *(void**)&%s = rnd(4) ? (void*)called : (void*)0;" % at)
                continue
            if kind.endswith("*"):
                inner = kind[:-1]
                t = inner.replace("const ", "")
                if array:
                    put("    for (unsigned i = 0; i < sizeof(%s) / sizeof(%s[0]); i++) *(const void**)&%s[i] = %s;" % (at, at, at, pointer(inner, "deep")))
                elif t in structs:
                    put("    *(const void**)&%s = deep < 3 ? (const void*)%s : (const void*)0;" % (at, pointer(inner, "deep")))
                else:
                    put("    *(const void**)&%s = %s;" % (at, pointer(inner, "deep")))
                before = "pointer"
                continue
            t = kind.replace("const ", "")
            if array:
                if t == "char":
                    if array.count("[") > 1:
                        put("    for (unsigned i = 0; i < sizeof(%s) / sizeof(%s[0]); i++) copy_text(%s[i], sizeof(%s[0]));" % (at, at, at, at))
                    else:
                        put("    copy_text(%s, sizeof(%s));" % (at, at))
                elif t in structs:
                    put("    for (unsigned i = 0; i < sizeof(%s) / sizeof(%s); i++) fill_%s(((%s*)%s) + i, deep + 1);" % (at, t, t, t, at))
                else:
                    v = value(t, name)
                    if v is None:
                        raise SystemExit("every_call: no value for %s %s.%s" % (kind, s, name))
                    put("    for (unsigned i = 0; i < sizeof(%s) / sizeof(%s); i++) ((%s*)%s)[i] = %s;" % (at, t, t, at, v))
            elif t in structs:
                put("    fill_%s(&%s, deep + 1);" % (t, at))
            elif COUNT.search(name) and before == "pointer":
                put("    %s = (%s)any_count(1);" % (at, t))
            else:
                v = value(t, name)
                if v is None:
                    raise SystemExit("every_call: no value for %s %s.%s" % (kind, s, name))
                put("    %s = %s;" % (at, v))
            before = ""
        put("}")
    # The services: each optional, so one the player did not allow is only not called.
    slots, calls, labels = [], [], []
    for name, functions in services:
        for macro in macro_of[name]:
            slot = "s_" + macro.lower()
            slots.append((name, slot, macro))
            for back, fn, params in functions:
                calls.append((name, slot, macro, back, fn, params))
    for name, slot, macro in slots:
        put("static const %s* %s;" % (name, slot))
    put("static void one_call(unsigned which) {")
    put("    long long status = 0;")
    put("    switch (which) {")
    for i, (name, slot, macro, back, fn, params) in enumerate(calls):
        labels.append("%s.%s" % (names[macro], fn))
        args, keep, before, outs = [], [], "", []
        put("    case %d: {" % i)
        for k, p in enumerate(params):
            m = re.match(r"(.*?)\b(\w+)\s*((?:\[\w*\])?)$", p)
            kind, pname, array = m[1].strip(), m[2], m[3]
            kind = re.sub(r"\s*\*", "*", kind)
            if array:
                kind += "*"
            if kind == "const LumaMod*":
                args.append("lt_mod")
                continue
            if kind.endswith("*"):
                inner = kind[:-1]
                t = inner.replace("const ", "")
                listed = k + 1 < len(params) and "*" not in params[k + 1] and COUNT.search(params[k + 1])
                put("        void* a%d = (void*)%s;" % (k, pointer(inner, "0").replace("(0, 0)", "(2, 0)" if listed else "(0, 0)")))
                if "const " not in inner:
                    # What it may write there: one of its kind, or as many as the count after it says.
                    outs.append([k, "1" if t in ("void", "char") or t.endswith("*") else "sizeof(%s)" % t, "1u"])
                    if t in structs and structs[t] and tuple(structs[t][0][:2]) == ("uint32_t", "size"):
                        outs[-1][1] = "stride(%d, sizeof(%s))" % (len(outs) - 1, t)
                    if t.endswith("*") or (t == "void" and not (k + 1 < len(params) and COUNT.search(params[k + 1]))):
                        outs[-1][1] = "sizeof(void*)"
                args.append("(%s)a%d" % (kind, k))
                if "const " not in inner and (t in handles or t == "LumaHandle"):
                    keep.append("if (status >= 0 && a%d != 0) keep_%s(*(uint64_t*)a%d);" % (k, t, k))
                before = "in" if "const " in inner else "out"
                continue
            if kind in structs:
                put("        %s a%d; fill_%s(&a%d, 0);" % (kind, k, kind, k))
                args.append("a%d" % k)
            elif COUNT.search(pname) and before:
                put("        const %s n%d = (%s)any_count(%d);" % (kind, k, kind, 1 if before == "in" else 0))
                args.append("n%d" % k)
                if before == "out" and outs and outs[-1][0] == k - 1:
                    outs[-1][2] = "n%d" % k
            else:
                v = value(kind, pname)
                if v is None:
                    raise SystemExit("every_call: no value for %s %s of %s" % (kind, pname, fn))
                args.append(v)
            before = ""
        put("        if (%s == 0) { status = -1000; break; }" % slot)
        for n, (k, one, many) in enumerate(outs):
            put("        before_call(%d, a%d);" % (n, k))
        call = "%s->%s(%s)" % (slot, fn, ", ".join(args))
        put("        %s%s;" % ("" if back == "void" else "status = (long long)" + ("(uintptr_t)" if back.endswith("*") else ""), call))
        for n, (k, one, many) in enumerate(outs):
            put("        after_call(%d, a%d, (uint64_t)%s * (uint64_t)(%s), which);" % (n, k, one, many))
        for line in keep:
            put("        " + line)
        if name == "LumaTimeService" and fn in AFTER:
            put("        %s->%s;" % (slot, AFTER[fn]))
        if name == "LumaModsInstallService" and fn in ("request", "propose_stack"):  # nobody is there to answer the question
            put("        if (status >= 0 && a4 != 0) %s->cancel(lt_mod, *(uint64_t*)a4);" % slot)
        put("        break;")
        put("    }")
    put("    default: break;")
    put("    }")
    put("    note(which, status);")
    put("}")
    put("#define CALLS %du" % len(calls))
    put("static const char* const label[CALLS] = {%s};" % ", ".join('"%s"' % n for n in labels))
    order = list(dict.fromkeys(x.rsplit(".", 1)[0] for x in labels))
    put("static const unsigned char owner[CALLS] = {%s}; /* its service: %s */" % (", ".join("%d" % (order.index(x.rsplit(".", 1)[0]) + 1) for x in labels),
                                                                                  ", ".join("%d %s" % (i + 1, x) for i, x in enumerate(order))))
    big = [i for i, x in enumerate(calls) if (x[0], x[4]) in LEFT_OUT]
    put("static const unsigned big[] = {%s};" % ", ".join("%du" % i for i in big))
    put("static const unsigned asks[] = {%s};" % ", ".join("%du" % i for i, x in enumerate(calls) if (x[0], x[4]) in ASKS))
    put("static const unsigned drawing[] = {%s};" % ", ".join("%du" % i for i, x in enumerate(calls) if names[x[2]].startswith("draw")))
    put(DRIVE)
    put("static const LumaImport imports[] = {")
    for name, slot, macro in slots:
        put("    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, %s_NAME, \"1.0\", &%s, 0, 0, 0}," % (macro, slot))
    put('    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, begin),')
    put("};")
    put(END)
    target.write_text("\n".join(c) + "\n", encoding="utf-8", newline="\n")
    print("every_call: %d functions of %d services, %d structs" % (len(calls), len(slots), len(structs)))


BASE = r'''
#define ROOM 65536u
static void frame(void* user, const LumaTimeNow* now);
static uint64_t state = 0x9E3779B97F4A7C15ull;
static uint64_t next(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}
static unsigned rnd(unsigned n) {
    return (unsigned)((next() >> 20) % n);
}
/* A call's pointers: rooms of 64 KB from a ring, so that what a service reads past the call is never the mod's stack. */
static _Alignas(64) unsigned char rooms[256][ROOM];
static unsigned roomed;
static void* room(int in) {
    if (rnd(24) == 0) return 0;
    unsigned char* p = rooms[roomed++ % 256u];
    const unsigned kind = in ? rnd(4) : 0u;
    for (unsigned i = 0; i < ROOM / 8u; i++) ((uint64_t*)p)[i] = kind == 0 ? 0 : kind == 1 ? next() : kind == 2 ? ~0ull : 0x3F8000003F800000ull;
    return p;
}
static uint64_t any_int(void) {
    static const uint64_t odd[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 16, 31, 32, 33, 63, 64, 65, 100, 127, 128, 255, 256, 257, 500,
        999, 1000, 1024, 4096, 16000, 48000, 65535, 65536, 1000000, 0x7FFFFFFFull, 0x80000000ull, 0xFFFFFFFFull, 0x100000000ull,
        0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, ~0ull};
    return rnd(3) != 0 ? rnd(12) : rnd(8) == 0 ? next() : odd[rnd(sizeof(odd) / sizeof(odd[0]))];
}
static uint32_t any_small(void) {
    return rnd(8) != 0 ? rnd(8) : (uint32_t)any_int();
}
/* How many a list has: the truth is at most the room; one too long is said of the lists a service reads (in). */
static uint64_t any_count(int in) {
    const unsigned pick = rnd(in ? 20 : 16);
    return pick < 12 ? pick % 5u : pick < 15 ? 16u : pick == 15 ? 64u : pick == 16 ? 0xFFFFFFFFull : pick == 17 ? ~0ull : pick == 18 ? 0x80000000ull : 100000000ull;
}
/* A struct in three holds calm numbers, or a service that wants several good ones at once would only ever refuse. */
static int calm;
static float any_float(void) {
    static const uint32_t odd[] = {0u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x00000001u,
        0x7F7FFFFFu, 0xFF7FFFFFu, 0x34000000u, 0x4B800000u, 0x501502F9u, 0x43340000u, 0x43B40000u};
    union { uint32_t u; float f; } v;
    if (calm) return (float)(1 + rnd(127)) / 256.0f;
    if (rnd(3) != 0) return (float)((int)rnd(20001) - 10000) / (float)(1u << rnd(14));
    v.u = odd[rnd(sizeof(odd) / sizeof(odd[0]))];
    return v.f;
}
static void* floats(void) {
    float* p = (float*)room(0);
    for (unsigned i = 0; p != 0 && i < 256; i++) p[i] = any_float();
    return p;
}
static char longest[8192];
static const char* const text[] = {"", "a", "EggStarGalaxy", "AstroGalaxy", "FileSelect", "PeachCastleGardenGalaxy", "NoSuchGalaxy", "Mario", "MarioActor",
    "Kuribo", "Coin", "Wait", "Run", "every-call", "every-call/a", "content/a.png", "content/box.model", "content/../../x", "/", "\\", "C:\\x", "a.bin", "sound/a.wav",
    "SE_SY_PAUSE_ON", "BGM_EGG_STAR", "ViewCompleteEnding", "HitPoint", "Luma", "http://127.0.0.1:9/", "127.0.0.1", "::1", "%s%n%d", "a\nb\tc", "\xFF\xFE\x80", "\xED\xA0\x80",
    "\xE3\x83\x9E\xE3\x83\xAA\xE3\x82\xAA", " ", ".", "..", "con", "nul", "a:b", "0", "-1", "1e999", "{}", "{\"a\":1}", "AstroDome", "Marking", "Dossun", "CounterLife", "PauseMenu", "TxtTitle"};
static const char* any_text(void) {
    const unsigned pick = rnd(64);
    return pick == 0 ? 0 : pick < 3 ? longest : text[rnd(sizeof(text) / sizeof(text[0]))];
}
static void copy_text(char* to, unsigned room) {
    const char* from = any_text();
    unsigned i = 0;
    for (; from != 0 && from[i] != 0 && i + 1u < room; i++) to[i] = from[i];
    if (rnd(16) != 0) to[i] = 0;
}
static uint64_t any_handle(const uint64_t* pool, unsigned count) {
    const unsigned pick = rnd(20);
    if (pick == 0) return 0;
    if (pick == 1) return next();
    if (pick == 2) return any_int();
    return count == 0 ? 0 : pool[rnd(count < 16u ? count : 16u)];
}
static void* actors[64];
static unsigned actorCount;
static void* any_actor(void) {
    const unsigned pick = rnd(16);
    if (pick == 0 || actorCount == 0) return 0;
    if (pick == 1) return rooms[rnd(256)];
    return actors[rnd(actorCount)];
}
static uint64_t heard;
static void called(void* user, const void* what) {
    (void)user;
    (void)what;
    heard++;
}
static void draw_some(void);
static void drawn(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    draw_some();
}
static void note(unsigned which, long long status);
/* What a service writes stays within what the call said it may: the room behind it is compared with how it was. */
static _Alignas(64) unsigned char was[4][ROOM];
static uint64_t past;
static const char* label_of(unsigned which);
static void before_call(unsigned n, const void* p) {
    for (unsigned i = 0; p != 0 && i < ROOM / 8u; i++) ((uint64_t*)was[n])[i] = ((const uint64_t*)p)[i];
}
static uint64_t stride(unsigned n, uint64_t least) {
    const uint32_t size = *(const uint32_t*)was[n];
    return size > least ? size : least;
}
static void after_call(unsigned n, const void* p, uint64_t may, unsigned which) {
    if (p == 0) return;
    for (uint64_t i = may; i < ROOM; i++) {
        if ((i & 7u) == 0) {
            while (i + 8u <= ROOM && ((const uint64_t*)p)[i / 8u] == ((const uint64_t*)was[n])[i / 8u]) i += 8u;
            if (i >= ROOM) return;
        }
        if (((const unsigned char*)p)[i] == was[n][i]) continue;
        if (past++ < 20) {
            char line[200];
            char* at = lt_put(line, "wrote past: ");
            at = lt_put(at, label_of(which));
            at = lt_put(at, " may ");
            at = lt_num(at, (long long)may);
            at = lt_put(at, " wrote at ");
            at = lt_num(at, (long long)i);
            *at = 0;
            lt_core->log(lt_mod, line);
        }
        return;
    }
}
'''

DRIVE = r'''
#define CALLS_A_FRAME 8u
#define FRAMES 6000u
static uint32_t made[CALLS], good[CALLS], refused[CALLS];
static const char* label_of(unsigned which) { return label[which]; }
static uint64_t calls, frames;
static void note(unsigned which, long long status) {
    if (status == -1000) return;
    made[which]++;
    calls++;
    if (status >= 0) good[which]++;
    else refused[which]++;
}
static void say(unsigned which) {
    char line[128];
    char* at = lt_put(line, "call ");
    at = lt_num(at, (long long)calls);
    *at++ = ' ';
    at = lt_put(at, label[which]);
    *at = 0;
    lt_core->log(lt_mod, line);
}
static unsigned only; /* 0: every service; else the one of this number (owner) */
static unsigned last(void) { return only == 0 ? FRAMES : FRAMES / 4u; } /* one service alone: a quarter calls each of its functions often */
static int skipped(unsigned which) {
    if (only != 0 && owner[which] != only) return 1;
    for (unsigned i = 0; i < sizeof(big) / sizeof(big[0]); i++) if (big[i] == which) return 1;
    for (unsigned i = 0; i < sizeof(asks) / sizeof(asks[0]); i++) if (asks[i] == which) return 1;
    return 0;
}
static unsigned turn;
static int inside, begun;
static void draw_some(void) {
    if (inside || !begun || frames >= last()) return;
    inside = 1;
    for (unsigned i = 0; i < 4; i++) {
        const unsigned which = drawing[rnd(sizeof(drawing) / sizeof(drawing[0]))];
        if (skipped(which)) continue;
        say(which);
        one_call(which);
    }
    inside = 0;
}
/* The test's step MR::getRandom(0, 8000 + n) begins the calls, with n for their seed: the same n, the same calls. n from
   1000: the services' number (owner) is n / 1000 and nothing else is called, to find the one that does something. */
static int32_t begin(LumaCall* call, void* user) {
    (void)user;
    const int32_t n = LUMA_ARG(call, 2, int32_t) - 8000;
    if (n < 0 || n > 255999) return 0;
    only = (unsigned)n / 1000u;
    state = 0x9E3779B97F4A7C15ull * (uint64_t)(n + 1);
    begun = 1;
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}
static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (!begun || now->state == LUMA_TIME_BOOT || now->state == LUMA_TIME_LOADING || frames >= last()) return;
    frames++;
    if (frames % 60u == 1u) {
        LumaInspectActor* all = (LumaInspectActor*)rooms[0];
        uint32_t count = 0;
        const unsigned most = (unsigned)(sizeof(rooms) / sizeof(LumaInspectActor)) < 4096u ? (unsigned)(sizeof(rooms) / sizeof(LumaInspectActor)) : 4096u;
        for (unsigned i = 0; i < most; i++) all[i].size = sizeof(LumaInspectActor);
        actorCount = 0;
        if (s_luma_inspect != 0 && s_luma_inspect->scene_actors(lt_mod, all, most, &count) == LUMA_OK) {
            if (count > most) count = most;
            for (unsigned i = 0; i < 64 && count != 0; i++) if (s_luma_inspect->actor_from_handle(lt_mod, all[rnd(count)].handle, &actors[actorCount]) == LUMA_OK) actorCount++;
        }
        roomed = 0;
    }
    if (frames % 120u == 1u && s_luma_draw != 0) s_luma_draw->at(lt_mod, (LumaDrawPoint)(frames / 120u % 6u), drawn, 0);
    inside = 1;
    for (unsigned i = 0; i < CALLS_A_FRAME; i++) {
        for (unsigned n = 0; only != 0 && n < CALLS && skipped(turn % CALLS); n++) turn++;
        const unsigned which = turn++ % CALLS;
        if (skipped(which)) continue;
        say(which);
        one_call(which);
    }
    if (frames % 900u == 899u) {
        const unsigned which = big[rnd(sizeof(big) / sizeof(big[0]))];
        say(which);
        one_call(which);
    }
    if (frames == last() && (only == 0 || only == owner[asks[0]])) {
        for (unsigned i = 0; i < 64u; i++) {
            const unsigned which = asks[i % (sizeof(asks) / sizeof(asks[0]))];
            say(which);
            one_call(which);
        }
    }
    inside = 0;
    if (frames == last()) {
        unsigned functions = 0, answered = 0;
        for (unsigned i = 0; i < CALLS; i++) {
            functions += made[i] != 0;
            answered += good[i] != 0;
            if (made[i] != 0 && good[i] == 0) {
                char line[160];
                char* at = lt_put(line, "never good: ");
                at = lt_put(at, label[i]);
                *at = 0;
                lt_core->log(lt_mod, line);
            }
        }
        lt_fact("calls", (long long)calls);
        lt_fact("functions", functions);
        lt_fact("answered", answered);
        lt_fact("heard", (long long)heard);
        lt_fact("past", (long long)past);
        lt_fact("done", 1);
    }
}
'''

END = r'''
LT_START({
    for (unsigned i = 0; i + 1u < sizeof(longest); i++) longest[i] = (char)('a' + i % 26u);
    if (s_luma_time != 0) s_luma_time->on_frame(lt_mod, frame, 0);
})
static void stop(void) {}

LUMA_MOD(imports, start, stop);
'''

if __name__ == "__main__":
    main()
