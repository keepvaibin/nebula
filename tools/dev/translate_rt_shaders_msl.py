# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's and the water's shaders for Metal: translate_rt_shaders_msl.py DXC SPIRV_CROSS OUT.h

One HLSL source serves every back end (compile_rt_shaders.py): dxc writes SPIR-V, and SPIRV-Cross writes MSL 3.1 from it.
runtime/shaders/rt/shaders.tsv lists the shaders. The header holds:

  kRtShaders        the table's rows, in RtShader's order: each shader's MSL text, its size and its threadgroup size
                    (rt_mtl_backend.mm make_pipeline reads all three; its entry is `main0`, SPIRV-Cross's name for `main`).
  kRtWaterPrograms  the water's programs (the `extra` rows named water_*), by name: the same three, and the place of each
                    of its registers in Metal's argument tables (kind, register, space, count -> buffer, texture or sampler
                    index), which the back end's make_program binds by.

Where each register lands is decided here, before SPIRV-Cross runs: dxc binds every register of the shader's source to
the Metal index it is to have (-fvk-bind-register), and SPIRV-Cross keeps those numbers (--msl-decoration-binding). The
table's shaders use rt_mtl_indices.h's places (the back end binds them there); a water program's registers are numbered
in register order within each Metal kind (buffers, textures, samplers apart). A register with no place, two registers
on one place, a source with no [numthreads] for its entry, a missing water row, or any message from either tool is
refused: no header is written.

translate_rt_shaders_msl.py bound DXC WORK [SPIRV_VAL]: the dxc half alone (each shader's SPIR-V at its Metal places,
validated), for a machine with no SPIRV-Cross. WORK then holds each shader's .spv and bound.tsv, the list of them with
their use, threadgroup and places.

translate_rt_shaders_msl.py cross SPIRV_CROSS WORK OUT.h [--metal SDK]: the other half, on a machine with no dxc (an Apple
build): SPIRV-Cross over the SPIR-V a `bound` run left in WORK, and the same header. With --metal, Apple's compiler
(xcrun -sdk SDK metal, MSL 3.1) takes every shader before the header is written; an error is refused. `build` takes
--metal too.

The texture table (t0 in space1, an array without a length) is a pointer to the renderer's texture handles, eight bytes
each, at kBufferTextureArray: SPIRV-Cross writes that form of an unsized array with argument buffers of tier 2
(--msl-argument-buffer-tier 1), which the back end's start asks of the device.

translate_rt_shaders_msl.py selftest: the rules above against stand-in tools (no SPIRV-Cross needed), each with its
planted fault, and the header's form.
"""
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCES = os.path.join(ROOT, "runtime", "shaders", "rt")
INDICES = os.path.join(ROOT, "runtime", "src", "render", "mtl", "rt_mtl_indices.h")
MSL_VERSION = "30100"  # MSL 3.1, as make_pipeline compiles it (MTLLanguageVersion3_1)
WATER_PREFIX = "water_"
# The water's programs (water_gpu_pass.h WaterProgram's table names): every one must have its row and its MSL.
WATER_PROGRAMS = ("water_fft_rows", "water_fft_columns", "water_fft_mips", "water_ripple_fused", "water_displace_clipmap",
                  "water_displace_surface", "water_gather_blas", "water_ribbon_plunge")

DECLARATION = re.compile(r"^\s*(?:\w+\([^)]*\)\s+|\[\[[^\]]*\]\]\s*|\[\[vk::[^\]]*\]\]\s*)*(?:globallycoherent\s+)?([A-Za-z_][\w<>, ]*?)\s+(\w+)\s*(\[\s*(\d*)\s*\])?\s*:\s*register\(\s*([tsub])(\d+)\s*(?:,\s*space(\d+)\s*)?\)",
                         re.M)
CBUFFER = re.compile(r"^\s*cbuffer\s+(\w+)\s*:\s*register\(\s*(b)(\d+)\s*(?:,\s*space(\d+)\s*)?\)", re.M)
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


def read_source(path, seen=None):
    """The source and every file it includes (relative to it, then to runtime/shaders/rt), once each, in order."""
    seen = set() if seen is None else seen
    path = os.path.normpath(path)
    if path in seen:
        return ""
    seen.add(path)
    with open(path, encoding="utf-8") as f:
        text = f.read()
    out = []
    for m in INCLUDE.finditer(text):
        for base in (os.path.dirname(path), SOURCES):
            candidate = os.path.join(base, m.group(1))
            if os.path.exists(candidate):
                out.append(read_source(candidate, seen))
                break
    out.append(text)
    return "\n".join(out)


def metal_kind(type_name, register_class):
    """b: buffer, t: texture, s: sampler, as SPIRV-Cross places the HLSL type in MSL."""
    if register_class == "s":
        return "s"
    if register_class == "b":
        return "b"
    t = type_name.split("<")[0].strip().split()[-1]
    if t.startswith(("Texture", "RWTexture", "RasterizerOrdered")) or t in ("Buffer", "RWBuffer"):
        return "t"  # a texel buffer is a texture_buffer in MSL
    return "b"  # (RW)StructuredBuffer, (RW)ByteAddressBuffer, ConstantBuffer, RaytracingAccelerationStructure


def registers_of(text):
    """[(class, reg, space, count, metal kind, name)] declared in the text, in register order; one entry a register."""
    found = {}
    for m in DECLARATION.finditer(text):
        type_name, name, array, count, cls, reg, space = m.groups()
        if type_name.strip() in ("return", "else"):
            continue
        n = int(count) if array and count else (1 if not array else 0)
        key = (cls, int(reg), int(space or 0))
        found[key] = (cls, int(reg), int(space or 0), n, metal_kind(type_name, cls), name)
    for m in CBUFFER.finditer(text):
        name, cls, reg, space = m.groups()
        key = (cls, int(reg), int(space or 0))
        found[key] = (cls, int(reg), int(space or 0), 1, "b", name)
    return [found[k] for k in sorted(found, key=lambda k: (k[2], "btus".index(k[0]), k[1]))]


def table_places(path=INDICES):
    """rt_mtl_indices.h: {(class, reg, space): (metal kind, index)} for the tracer's table."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    consts = {m.group(1): int(m.group(2)) for m in re.finditer(r"k(\w+)\s*=\s*(\d+)u;", text)}
    places = {("t", 0, 0): ("b", consts["BufferScene"])}
    for r in range(1, 5):
        places[("t", r, 0)] = ("b", consts["BufferRenderer"] + r - 1)
    for r in range(21, 30):
        places[("t", r, 0)] = ("b", consts["BufferMesh"] + r - 21)
    places[("u", 8, 0)] = ("b", consts["BufferCounters"])
    places[("u", 9, 0)] = ("b", consts["BufferWritten"])
    places[("b", 0, 0)] = ("b", consts["BufferFrame"])
    places[("b", 1, 0)] = ("b", consts["BufferPass"])
    places[("t", 0, 1)] = ("b", consts["BufferTextureArray"])
    places[("t", 30, 0)] = ("b", consts["BufferSharcHashRead"])
    places[("t", 31, 0)] = ("b", consts["BufferSharcDataRead"])
    places[("u", 10, 0)] = ("b", consts["BufferSharcHashWrite"])
    places[("u", 11, 0)] = ("b", consts["BufferSharcDataWrite"])
    for r in range(5, 9):
        places[("t", r, 0)] = ("t", consts["TextureRenderer"] + r - 5)
    for r in range(9, 21):
        places[("t", r, 0)] = ("t", consts["TextureRead"] + r - 9)
    for r in range(0, 8):
        places[("u", r, 0)] = ("t", consts["TextureWritten"] + r)
    for r in range(32, 36):  # the sea's wave sets (rt_sea.hlsli)
        places[("t", r, 0)] = ("t", consts["TextureSea"] + r - 32)
    for r in range(36, 43):  # the images a pass reads past the twelve
        places[("t", r, 0)] = ("t", consts["TextureMore"] + r - 36)
    places[("s", 0, 0)] = ("s", 0)
    return places, consts["BufferProbeOut"]


def place_table(registers, places, probe_out):
    """[(class, reg, space, count, metal kind, index)] for a table shader; refuses a register with no place."""
    out = []
    for cls, reg, space, count, kind, name in registers:
        place = places.get((cls, reg, space))
        if place is None:
            raise ValueError("%s (%s%d, space%d) has no place in rt_mtl_indices.h" % (name, cls, reg, space))
        if (cls, reg, space) == ("u", 0, 0) and kind == "b":
            place = ("b", probe_out)  # u0 where it is a buffer: the measuring pass
        if place[0] != kind and (cls, reg, space) != ("t", 0, 1):
            raise ValueError("%s (%s%d) is a %s in the source, a %s in rt_mtl_indices.h" % (name, cls, reg, kind, place[0]))
        out.append((cls, reg, space, count, place[0], place[1]))
    return out


def place_water(registers):
    """A water program's registers numbered in register order within each Metal kind (buffers under 31)."""
    next_index = {"b": 0, "t": 0, "s": 0}
    out = []
    for cls, reg, space, count, kind, name in registers:
        out.append((cls, reg, space, count, kind, next_index[kind]))
        next_index[kind] += max(count, 1)
    if next_index["b"] > 31 or next_index["t"] > 128 or next_index["s"] > 16:
        raise ValueError("more resources than Metal's argument tables hold (%d buffers, %d textures, %d samplers)" %
                         (next_index["b"], next_index["t"], next_index["s"]))
    return out


def check_unique(placed, what):
    seen = {}
    for cls, reg, space, count, kind, index in placed:
        for i in range(index, index + max(count, 1)):
            if (kind, i) in seen:
                raise ValueError("%s: %s%d and %s both at %s index %d" % (what, seen[(kind, i)], reg, cls + str(reg), kind, i))
            seen[(kind, i)] = cls + str(reg)


def threads_of(text, entry):
    """The entry's group size: each a number, or the name of a `static const` whole number of the source."""
    m = re.search(r"\[\s*numthreads\(\s*(\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*\)\s*\]\s*(?:\[[^\]]*\]\s*)*void\s+%s\s*\(" % re.escape(entry), text)
    if m is None:
        raise ValueError("no [numthreads] before %s" % entry)
    said = {}
    for names in re.findall(r"^\s*static\s+const\s+u?int\s+([^;]*);", text, re.M):
        for name, value in re.findall(r"(?:^|,)\s*(\w+)\s*=\s*([^,]*)", names):
            said.setdefault(name, set()).add(value.strip())

    def number(word):
        values = said.get(word, {word})
        value = re.fullmatch(r"(\d+)[uU]?", next(iter(values))) if len(values) == 1 else None
        if value is None or int(value.group(1)) == 0:
            raise ValueError("[numthreads] of %s: %s is no one whole number of the source" % (entry, word))
        return int(value.group(1))

    return tuple(number(g) for g in m.groups())


def rows_of(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    if not lines or lines[0].split("\t") != ["name", "file", "entry", "use"]:
        raise ValueError("%s: the header is name, file, entry, use" % path)
    for line in lines[1:]:
        if line and not line.startswith("#"):
            rows.append(line.split("\t"))
    return rows


def wanted_rows(rows):
    """The rows Metal's tier has its MSL of: the table's and the water's programs (the denoisers' and MetalFX's packers stay out)."""
    return [r for r in rows if r[3] == "table" or r[0].startswith(WATER_PREFIX)]


def compile_bound(dxc, work, name, path, entry, placed, spirv_val=None):
    """The SPIR-V of one shader with every register at its Metal index (set 0), validated where spirv-val is given."""
    spv = os.path.join(work, name + ".spv")
    if os.path.exists(spv):
        os.remove(spv)
    command = [dxc, "-nologo", "-T", "cs_6_6", "-E", entry, "-O3", "-WX", "-HV", "2021", "-I", SOURCES, path, "-Fo", spv,
               "-spirv", "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-DNEBULA_VULKAN=1", "-DNEBULA_METAL=1",
               # The reference picture's shader passes DXC's default id limit while it is inlined (compile_rt_shaders.py SPIRV_ROOM).
               "-fspv-max-id", "16000000"]
    for cls, reg, space, _, _, index in placed:
        # Every register at its Metal index, set 0: SPIRV-Cross's decoration binding keeps the number per kind.
        command += ["-fvk-bind-register", "%s%d" % (cls, reg), str(space), str(index), "0"]
    done = subprocess.run(command, capture_output=True, text=True)
    said = (done.stdout + done.stderr).strip()
    if done.returncode != 0 or said or not os.path.exists(spv):
        raise ValueError("dxc: %s" % (said or "no output"))
    if spirv_val:
        done = subprocess.run([spirv_val, "--target-env", "vulkan1.2", spv], capture_output=True, text=True)
        said = (done.stdout + done.stderr).strip()
        if done.returncode != 0 or said:
            raise ValueError("spirv-val: %s" % (said or "refused"))
    return spv


# SPIRV-Cross's options for every shader: MSL 3.1, each register at the number dxc gave it, the unsized texture table as
# a pointer to texture handles (tier 2), and the wave operations over the SIMD-group on iOS as on macOS.
# Every variable is given a value: a SPIR-V phi that starts at OpUndef gets no assignment in the MSL, so the program
# copied variables nothing had written, which C++ and so MSL leave undefined (SPIR-V's OpUndef is only an unknown
# value). With the values left out, whole SIMD groups of the clear passes came out black on Apple's GPUs, in blocks of 8
# by 4 pixels (16 by 4 with the checkerboard).
CROSS_OPTIONS = ["--msl", "--msl-version", MSL_VERSION, "--msl-decoration-binding", "--msl-argument-buffer-tier", "1",
                 "--msl-ios-use-simdgroup-functions", "--force-zero-initialized-variables", "--stage", "comp",
                 "--entry", "main"]


def translate(dxc, spirv_cross, work, name, path, entry, placed):
    return cross_one(spirv_cross, compile_bound(dxc, work, name, path, entry, placed), work, name)


def cross_one(spirv_cross, spv, work, name):
    msl = os.path.join(work, name + ".metal")
    if os.path.exists(msl):
        os.remove(msl)
    command = [spirv_cross, spv] + CROSS_OPTIONS + ["--output", msl]
    done = subprocess.run(command, capture_output=True, text=True)
    said = (done.stdout + done.stderr).strip()
    if done.returncode != 0 or said or not os.path.exists(msl):
        raise ValueError("spirv-cross: %s" % (said or "no output"))
    with open(msl, "rb") as f:
        text = f.read()
    if b"kernel void main0(" not in text:
        raise ValueError("spirv-cross: the MSL has no kernel main0")
    return text


def metal_check(metal, work, name):
    """Apple's compiler over one shader's MSL (metal: the command, e.g. xcrun -sdk macosx metal). The number of its
    warnings (SPIRV-Cross's unused temporaries); an error is refused."""
    msl = os.path.join(work, name + ".metal")
    air = os.path.join(work, name + ".air")
    done = subprocess.run(list(metal) + ["-std=metal3.1", "-c", msl, "-o", air], capture_output=True, text=True)
    said = done.stdout + done.stderr
    if done.returncode != 0 or not os.path.exists(air):
        errors = [l for l in said.splitlines() if "error:" in l]
        raise ValueError("metal: %s" % ("; ".join(errors[:3]) if errors else (said.strip() or "refused")))
    return len(re.findall(r"warning:", said))


def metal_command(sdk):
    return ["xcrun", "-sdk", sdk, "metal"]


def c_bytes(label, data):
    lines = ["alignas(4) static const char %s[] = {" % label]
    for at in range(0, len(data), 24):
        lines.append("    " + ",".join(str(b if b < 128 else b - 256) for b in data[at:at + 24]) + ",")
    lines.append("    0};")  # the text ends in a zero; the size below leaves it out
    return lines


def placed_text(placed):
    return ";".join("%s:%d:%d:%d:%s:%d" % p for p in placed)


def placed_of(text):
    out = []
    for item in text.split(";") if text else []:
        cls, reg, space, count, kind, index = item.split(":")
        out.append((cls, int(reg), int(space), int(count), kind, int(index)))
    return out


def bound(dxc, work, spirv_val=None, tsv=None):
    """translate_rt_shaders_msl.py bound DXC WORK [SPIRV_VAL]: the first half alone, where no SPIRV-Cross is at hand: every
    table shader and water program compiled by the real dxc with each register at its Metal index, validated. One dxc on each
    processor; the list and the messages stay in shaders.tsv's order."""
    rows = rows_of(tsv or os.path.join(SOURCES, "shaders.tsv"))
    places, probe_out = table_places()
    os.makedirs(work, exist_ok=True)
    problems, done, manifest = [], 0, ["name\tuse\tthreads\tplaces"]
    manifest_path = os.path.join(work, "bound.tsv")
    if os.path.exists(manifest_path):
        os.remove(manifest_path)

    def one(row):
        """(the shader's line of bound.tsv, None) or (None, what is wrong with it)."""
        name, file, entry, use = row
        path = os.path.join(SOURCES, file)
        try:
            text = read_source(path)
            registers = registers_of(text)
            placed = place_table(registers, places, probe_out) if use == "table" else place_water(registers)
            check_unique(placed, name)
            threads = threads_of(text, entry)
            compile_bound(dxc, work, name, path, entry, placed, spirv_val)
            return "%s\t%s\t%d,%d,%d\t%s" % (name, "table" if use == "table" else "water", *threads, placed_text(placed)), None
        except (OSError, ValueError) as error:
            return None, "%s (%s %s): %s" % (name, file, entry, error)

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 1) as pool:
        for line, problem in pool.map(one, wanted_rows(rows)):
            if problem is not None:
                problems.append(problem)
                continue
            manifest.append(line)
            done += 1
    for p in problems:
        sys.stderr.write(p + "\n")
    if not problems:
        # Only a whole run leaves the list a `cross` run reads.
        with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(manifest) + "\n")
    print("bound: %d of %d shaders compiled at their Metal places%s, %d problem(s)" % (done, done + len(problems),
                                                                                    " and validated" if spirv_val else "", len(problems)))
    return 1 if problems else 0


def build(dxc, spirv_cross, out, tsv=None, places_path=INDICES, metal=None):
    rows = rows_of(tsv or os.path.join(SOURCES, "shaders.tsv"))
    places, probe_out = table_places(places_path)
    work = os.path.splitext(out)[0] + "_objects"
    os.makedirs(work, exist_ok=True)
    table, water, problems = [], [], []
    names = {r[0] for r in rows}
    for missing in WATER_PROGRAMS:
        if missing not in names:
            problems.append("%s: no row in shaders.tsv (every water program needs its MSL)" % missing)
    for name, file, entry, use in rows:
        if use != "table" and not name.startswith(WATER_PREFIX):
            continue  # the denoisers' and MetalFX's packers: Metal's tier has its own
        path = os.path.join(SOURCES, file)
        try:
            text = read_source(path)
            registers = registers_of(text)
            placed = place_table(registers, places, probe_out) if use == "table" else place_water(registers)
            check_unique(placed, name)
            threads = threads_of(text, entry)
            msl = translate(dxc, spirv_cross, work, name, path, entry, placed)
            warned = metal_check(metal, work, name) if metal else 0
        except (OSError, ValueError) as error:
            problems.append("%s (%s %s): %s" % (name, file, entry, error))
            continue
        (table if use == "table" else water).append((name, threads, msl, placed, warned))
    return write_header(out, table, water, problems, metal)


def cross(spirv_cross, work, out, metal=None, tsv=None):
    """The SPIRV-Cross half over a `bound` run's WORK: every table row and water program of shaders.tsv must be there."""
    rows = rows_of(tsv or os.path.join(SOURCES, "shaders.tsv"))
    manifest_path = os.path.join(work, "bound.tsv")
    problems, table, water = [], [], []
    try:
        listed = rows_of_manifest(manifest_path)
    except (OSError, ValueError) as error:
        sys.stderr.write("%s: %s\n1 problem(s): no header written\n" % (manifest_path, error))
        return 1
    by_name = {entry[0]: entry for entry in listed}
    wanted = wanted_rows(rows)
    for missing in WATER_PROGRAMS:
        if missing not in {r[0] for r in rows}:
            problems.append("%s: no row in shaders.tsv (every water program needs its MSL)" % missing)
    for name, file, entry, use in wanted:
        kind = "table" if use == "table" else "water"
        got = by_name.get(name)
        if got is None or got[1] != kind:
            problems.append("%s: not in %s as a %s shader (a `bound` run of this tree makes it)" % (name, manifest_path, kind))
            continue
        _, _, threads, placed = got
        try:
            msl = cross_one(spirv_cross, os.path.join(work, name + ".spv"), work, name)
            warned = metal_check(metal, work, name) if metal else 0
        except (OSError, ValueError) as error:
            problems.append("%s (%s %s): %s" % (name, file, entry, error))
            continue
        (table if kind == "table" else water).append((name, threads, msl, placed, warned))
    extra = sorted(set(by_name) - {r[0] for r in wanted})
    for name in extra:
        problems.append("%s: in %s but not a table or water row of shaders.tsv (a `bound` run of another tree)" % (name, manifest_path))
    return write_header(out, table, water, problems, metal)


def rows_of_manifest(path):
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    if not lines or lines[0].split("\t") != ["name", "use", "threads", "places"]:
        raise ValueError("the header is name, use, threads, places")
    out = []
    for line in lines[1:]:
        name, use, threads, places = (line.split("\t") + [""])[:4]
        out.append((name, use, tuple(int(t) for t in threads.split(",")), placed_of(places)))
    return out


def write_header(out, table, water, problems, metal):
    if problems:
        for p in problems:
            sys.stderr.write(p + "\n")
        sys.stderr.write("%d problem(s): no header written\n" % len(problems))
        return 1
    lines = ["// Generated by tools/dev/translate_rt_shaders_msl.py (MSL %s); do not edit." % MSL_VERSION, "#include <cstddef>", ""]
    for name, _, msl, _, _ in table + water:
        lines += c_bytes("g_rt_msl_%s" % name, msl)
    lines += ["", "// The shader table, in RtShader's order: MSL text (entry main0), its size, its threadgroup.",
              "static const struct { const char* data; std::size_t size; unsigned threads[3]; } kRtShaders[] = {"]
    for name, threads, msl, _, _ in table:
        lines.append("    {g_rt_msl_%s, %d, {%d, %d, %d}}," % (name, len(msl), *threads))
    lines += ["};", "",
              "// Where a water program's register sits in Metal's tables: kind 'b' buffer, 't' texture, 's' sampler.",
              "struct RtMslBinding { char reg_class; unsigned reg, space, count; char metal_kind; unsigned index; };"]
    for name, _, _, placed, _ in water:
        lines.append("static const RtMslBinding g_rt_msl_%s_bindings[] = {" % name)
        for cls, reg, space, count, kind, index in placed:
            lines.append("    {'%s', %d, %d, %d, '%s', %d}," % (cls, reg, space, count, kind, index))
        lines.append("};")
    lines += ["", "// The water's programs, by their table names (water_gpu_pass.h).",
              "static const struct { const char* name; const char* data; std::size_t size; unsigned threads[3]; "
              "const RtMslBinding* bindings; std::size_t binding_count; } kRtWaterPrograms[] = {"]
    for name, threads, msl, placed, _ in water:
        lines.append("    {\"%s\", g_rt_msl_%s, %d, {%d, %d, %d}, g_rt_msl_%s_bindings, %d}," % (name, name, len(msl), *threads, name, len(placed)))
    lines.append("};")
    text = "\n".join(lines) + "\n"
    old = None
    if os.path.exists(out):
        with open(out, encoding="utf-8") as f:
            old = f.read()
    if old != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    warned = sum(w for _, _, _, _, w in table + water)
    checked = ", every one taken by Apple's metal (%d warning(s), 0 errors)" % warned if metal else ""
    print("msl: %d table shaders, %d water programs, 0 messages%s" % (len(table), len(water), checked))
    return 0


# ---- selftest ----

FAKE_DXC = r'''
import sys, os
args = sys.argv[1:]
out = args[args.index("-Fo") + 1]
binds = [args[i + 1:i + 5] for i, a in enumerate(args) if a == "-fvk-bind-register"]
if os.environ.get("FAKE_DXC_SAY"):
    print(os.environ["FAKE_DXC_SAY"])
with open(out, "w") as f:
    f.write("spv %s %s\n" % (args[args.index("-E") + 1], " ".join(":".join(b) for b in binds)))
'''
FAKE_CROSS = r'''
import sys, os
args = sys.argv[1:]
spv, out = args[0], args[args.index("--output") + 1]
assert "--msl-decoration-binding" in args and args[args.index("--msl-version") + 1] == "30100"
assert args[args.index("--msl-argument-buffer-tier") + 1] == "1" and "--msl-ios-use-simdgroup-functions" in args
assert "--force-zero-initialized-variables" in args, "variables left without a value (black blocks on Apple)"
with open(spv) as f:
    body = f.read()
with open(out, "w") as f:
    f.write("#include <metal_stdlib>\n// %s" % body)
    if not os.environ.get("FAKE_CROSS_NO_KERNEL"):
        f.write("kernel void main0(uint3 id [[thread_position_in_grid]]) {}\n")
'''
FAKE_METAL = r'''
import sys, os
args = sys.argv[1:]
src, out = args[args.index("-c") + 1], args[args.index("-o") + 1]
assert "-std=metal3.1" in args
if os.environ.get("FAKE_METAL_ERROR") and src.endswith(os.environ["FAKE_METAL_ERROR"] + ".metal"):
    sys.stderr.write(src + ":1:1: error: cannot reserve 'buffer' resource location at index 1\n")
    sys.exit(1)
if os.environ.get("FAKE_METAL_WARN") and src.endswith(os.environ["FAKE_METAL_WARN"] + ".metal"):
    sys.stderr.write(src + ":1:1: warning: unused variable '_1' [-Wunused-variable]\n")
open(out, "w").write("air")
'''


def selftest():
    failures = []

    def check(ok, what):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            failures.append(what)

    with tempfile.TemporaryDirectory() as tmp:
        dxc = os.path.join(tmp, "dxc.py")
        cross_tool = os.path.join(tmp, "cross.py")
        with open(dxc, "w") as f:
            f.write(FAKE_DXC)
        with open(cross_tool, "w") as f:
            f.write(FAKE_CROSS)
        wrap = []
        metal = os.path.join(tmp, "metal.py")
        with open(metal, "w") as f:
            f.write(FAKE_METAL)
        for tool in (dxc, cross_tool, metal):
            launcher = tool + (".cmd" if os.name == "nt" else ".sh")
            with open(launcher, "w") as f:
                f.write(('@"%s" -I "%s" %%*\n' if os.name == "nt" else '#!/bin/sh\nexec "%s" -I "%s" "$@"\n') % (sys.executable, tool))
            os.chmod(launcher, 0o755)
            wrap.append(launcher)
        out = os.path.join(tmp, "rt_shaders_msl.h")

        def run(tsv=None, env=None):
            saved = dict(os.environ)
            os.environ.update(env or {})
            try:
                if os.path.exists(out):
                    os.remove(out)
                code = build(wrap[0], wrap[1], out, tsv)
            finally:
                os.environ.clear()
                os.environ.update(saved)
            return code, (open(out, encoding="utf-8").read() if os.path.exists(out) else "")

        code, header = run()
        rows = rows_of(os.path.join(SOURCES, "shaders.tsv"))
        table = [r for r in rows if r[3] == "table"]
        check(code == 0 and header.count("{g_rt_msl_") == len(table) + 0 and "kRtShaders[]" in header,
              "the table's %d shaders are in kRtShaders, in order" % len(table))
        order = re.findall(r"^    \{g_rt_msl_(\w+), \d+", header, re.M)
        check(order == [r[0] for r in table], "kRtShaders keeps RtShader's order")
        check(all('{"%s", g_rt_msl_%s,' % (w, w) in header for w in WATER_PROGRAMS), "every water program is in kRtWaterPrograms")
        disp = re.search(r"g_rt_msl_water_displace_clipmap_bindings\[\] = \{\n(.*?)\n\};", header, re.S)
        check(disp is not None and "{'t', 3, 0, 1, 't'," in disp.group(1), "the clipmap's depth field (t3) is a texture of its own")
        placed = re.findall(r"\{'(\w)', (\d+), (\d+), (\d+), '(\w)', (\d+)\}", disp.group(1) if disp else "")
        kinds = {}
        for _, _, _, count, kind, index in placed:
            kinds.setdefault(kind, []).append(int(index))
        check(all(v == sorted(v) and len(set(v)) == len(v) for v in kinds.values()) and kinds.get("b", [0])[0] == 0,
              "a water program's places count up from 0 in each kind, none twice")
        probe = re.search(r"\{g_rt_msl_(\w+), (\d+), \{(\d+), (\d+), (\d+)\}\}", header)
        check(probe is not None and int(probe.group(3)) * int(probe.group(4)) * int(probe.group(5)) > 0, "each shader carries its threadgroup")

        # Planted: a water row gone, a tool that speaks, an MSL with no kernel, a register with no place, a clash.
        # (the planted runs on a short list, the table's first row and the water's, to keep the test quick)
        with open(os.path.join(SOURCES, "shaders.tsv"), encoding="utf-8") as f:
            text = f.read().splitlines()
        short = [text[0], next(l for l in text[1:] if l.endswith("\ttable"))] + [l for l in text[1:] if l.startswith(WATER_PREFIX)]
        tsv = os.path.join(tmp, "short.tsv")
        with open(tsv, "w", encoding="utf-8") as f:
            f.write("\n".join(short) + "\n")
        code, header = run(tsv)
        check(code == 0 and header.count('{"water_') == len(WATER_PROGRAMS), "the short list translates whole (the plants' control)")
        less = os.path.join(tmp, "less.tsv")
        with open(less, "w", encoding="utf-8") as f:
            f.write("\n".join(l for l in short if not l.startswith("water_gather_blas\t")) + "\n")
        code, header = run(less)
        check(code == 1 and not header, "planted: a water program with no row is refused, no header written")
        code, header = run(tsv, env={"FAKE_DXC_SAY": "warning: something"})
        check(code == 1 and not header, "planted: a message from dxc is refused")
        code, header = run(tsv, env={"FAKE_CROSS_NO_KERNEL": "1"})
        check(code == 1 and not header, "planted: an MSL without its kernel main0 is refused")
        places, probe_out = table_places()
        try:
            place_table([("t", 40, 0, 1, "t", "g_nowhere")], places, probe_out)
            check(False, "planted: a register with no place in rt_mtl_indices.h is refused")
        except ValueError:
            check(True, "planted: a register with no place in rt_mtl_indices.h is refused")
        try:
            check_unique([("t", 1, 0, 1, "b", 3), ("t", 2, 0, 2, "b", 2)], "clash")
            check(False, "planted: two registers on one Metal index are refused")
        except ValueError:
            check(True, "planted: two registers on one Metal index are refused")
        try:
            threads_of("void main() {}", "main")
            check(False, "planted: an entry with no [numthreads] is refused")
        except ValueError:
            check(True, "planted: an entry with no [numthreads] is refused")
        side = "static const int kSide = 16, kAll = kSide * kSide;\nstatic const uint kOne = 1u;\n"
        sized = "[numthreads(kSide, 8, kOne)]\nvoid main() {}\n"
        check(threads_of("[numthreads(8, 4, 1)]\nvoid main() {}", "main") == (8, 4, 1) and threads_of(side + sized, "main") == (16, 8, 1),
              "a group size is read as numbers or as the source's constants")
        for what, source in (("no constant names", sized), ("is worked out", side + sized.replace("kSide", "kAll")),
                             ("has two values", side + "static const int kSide = 8;\n" + sized), ("is 0", side.replace("16", "0") + sized)):
            try:
                threads_of(source, "main")
                check(False, "planted: a group size that %s is refused" % what)
            except ValueError:
                check(True, "planted: a group size that %s is refused" % what)
        # The two halves on two machines: `bound` (dxc) leaves the SPIR-V and its list, `cross` (SPIRV-Cross, Apple's
        # metal) writes the header `build` writes in one go.
        # (on the short list, as the plants above)
        work = os.path.join(tmp, "bound")
        check(bound(wrap[0], work, tsv=tsv) == 0 and os.path.exists(os.path.join(work, "bound.tsv")), "bound leaves each shader's SPIR-V and bound.tsv")
        listed = rows_of_manifest(os.path.join(work, "bound.tsv"))
        check(len([e for e in listed if e[1] == "table"]) == 1 and
              {e[0] for e in listed if e[1] == "water"} == set(WATER_PROGRAMS), "bound.tsv lists the list's table shader and every water program")
        _, whole = run(tsv)
        crossed = os.path.join(tmp, "crossed.h")

        def run_cross(env=None, work_dir=work, metal_cmd=None):
            saved = dict(os.environ)
            os.environ.update(env or {})
            try:
                if os.path.exists(crossed):
                    os.remove(crossed)
                code = cross(wrap[1], work_dir, crossed, metal_cmd, tsv)
            finally:
                os.environ.clear()
                os.environ.update(saved)
            return code, (open(crossed, encoding="utf-8").read() if os.path.exists(crossed) else "")

        code, header = run_cross(metal_cmd=[wrap[2]])
        check(code == 0 and header == whole, "cross over bound's work writes the header build writes, byte for byte")
        code, header = run_cross(env={"FAKE_METAL_WARN": "water_fft_rows"}, metal_cmd=[wrap[2]])
        check(code == 0 and header == whole, "a warning of Apple's compiler is counted, not refused")
        code, header = run_cross(env={"FAKE_METAL_ERROR": "water_fft_rows"}, metal_cmd=[wrap[2]])
        check(code == 1 and not header, "planted: an error of Apple's compiler is refused, no header written")
        manifest_path = os.path.join(work, "bound.tsv")
        with open(manifest_path, encoding="utf-8") as f:
            manifest = f.read()
        try:
            with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(l for l in manifest.splitlines() if not l.startswith("water_ripple_fused\t")) + "\n")
            code, header = run_cross()
            check(code == 1 and not header, "planted: a bound.tsv without a water program is refused")
            with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(manifest + "water_nowhere\twater\t8,8,1\t\n")
            code, header = run_cross()
            check(code == 1 and not header, "planted: a bound.tsv shader shaders.tsv does not list is refused")
            with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(manifest.replace("\ttable\t", "\twater\t", 1))
            code, header = run_cross()
            check(code == 1 and not header, "planted: a table shader listed as a water program is refused")
        finally:
            with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(manifest)
        code, header = run_cross()
        check(code == 0 and header == whole, "restored: cross writes the header again")
        check(registers_of("Texture2D<float4> g_a[4] : register(t2, space1);\nRWByteAddressBuffer g_b : register(u3);\n") ==
              [("u", 3, 0, 1, "b", "g_b"), ("t", 2, 1, 4, "t", "g_a")], "registers: arrays, spaces and kinds read from declarations")
    print("translate_rt_shaders_msl selftest: %s" % ("all pass" if not failures else "%d failed" % len(failures)))
    return 1 if failures else 0


def main(argv):
    if len(argv) == 2 and argv[1] == "selftest":
        return selftest()
    if len(argv) in (4, 5) and argv[1] == "bound":
        return bound(argv[2], argv[3], argv[4] if len(argv) == 5 else None)
    args = list(argv[1:])
    metal = None
    if "--metal" in args:
        at = args.index("--metal")
        if at + 1 >= len(args):
            sys.stderr.write("--metal needs an SDK (macosx, iphoneos)\n")
            return 2
        metal = metal_command(args[at + 1])
        del args[at:at + 2]
    if len(args) == 4 and args[0] == "cross":
        return cross(args[1], args[2], args[3], metal)
    if len(args) != 3:
        sys.stderr.write(__doc__.splitlines()[0] + "\n")
        return 2
    return build(args[0], args[1], args[2], metal=metal)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
