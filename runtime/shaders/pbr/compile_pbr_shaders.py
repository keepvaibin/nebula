# SPDX-License-Identifier: GPL-3.0-only
"""The shared shading's programs, compiled into one header: compile_pbr_shaders.py dxil|spirv DXC OUT.h

The programs are the ones the GPU's list can hold (runtime/src/render/pbr/gpu_binds_golden.txt, the file the list and the
shaders are both held to), by file and entry. dxc writes DXIL (shader model 6.6) for Direct3D 12 and SPIR-V (Vulkan 1.2)
for Vulkan, each with warnings as errors. A build takes the headers from a folder of its own: pbr_shaders_dxil.h where
GALAXY_PBR_SHADER_DIR_DXIL says and pbr_shaders_spirv.h where GALAXY_PBR_SHADER_DIR_SPIRV does (pbr_sources.cmake).

Vulkan: registers keep their numbers within a kind: t at 0, s at 100, u at 200, b at 300 of the set their space names, as
the tracer's (runtime/shaders/rt/rt_bindings.hlsli). Every entry point is `main` there.

Metal: compile_pbr_shaders.py msl DXC SPIRV_CROSS OUT.h [--metal SDK] writes pbr_shaders_msl.h, each program's MSL 3.1
(SPIRV-Cross over dxc's SPIR-V, entry main0) with its threadgroup and the place of each register it binds in Metal's
argument tables (kind and index: 'b' buffer, 't' texture, 's' sampler), which sky_post_mtl.mm binds by. The registers a
program binds are its line of the golden list, and the scene's (b0, t1, t21 to t29, the textures of space 1 and s0)
where the line says "scene"; the casters' constants are b2 (no push constants on Metal). They are numbered within each
Metal kind in register order, the scene's first; any other register the sources declare comes after them, and is
refused if SPIRV-Cross's MSL still declares it (a binding the list does not name). With --metal, Apple's compiler takes
each program before the header is written; an error is refused. As the tracer's (tools/dev/translate_rt_shaders_msl.py),
the two halves run apart where one machine lacks a tool: `bound DXC WORK` writes each program's SPIR-V and
pbr_bound.tsv into WORK, `cross SPIRV_CROSS WORK OUT.h [--metal SDK]` the header from them (an Apple build: no dxc)."""
import concurrent.futures
import importlib.util
import os
import re
import subprocess
import sys

SOURCES = os.path.dirname(os.path.abspath(__file__))
PROGRAMS = os.path.join(SOURCES, "..", "..", "src", "render", "pbr", "gpu_binds_golden.txt")
SPIRV = ["-spirv", "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-fvk-t-shift", "0", "all", "-fvk-s-shift", "100", "all",
         "-fvk-u-shift", "200", "all", "-fvk-b-shift", "300", "all", "-DNEBULA_VULKAN=1"]


# The casters of the shadow maps are drawn; everything else is computed.
KINDS = {"corner": "vs_6_6", "holes": "ps_6_6"}


def programs():
    with open(PROGRAMS, encoding="utf-8") as f:
        return [tuple(line.split()[:2]) for line in f if line.strip() and not line.startswith("#")]


ROOT = os.path.normpath(os.path.join(SOURCES, "..", "..", ".."))
# The scene's registers (runtime/shaders/rt/rt_bindings.hlsli), for a program the list marks "scene".
SCENE = [("b", 0, 0), ("t", 1, 0)] + [("t", n, 0) for n in range(21, 30)] + [("t", 0, 1), ("s", 0, 0)]
STAGES = {"corner": "vert", "holes": "frag"}
MSL_ENTRY = {"comp": "kernel void main0(", "vert": "vertex ", "frag": "fragment "}


def translator():
    """The tracer's translator, for its declaration reader, its SPIRV-Cross options and Apple's compiler check."""
    spec = importlib.util.spec_from_file_location("translate_rt_shaders_msl", os.path.join(ROOT, "tools", "dev", "translate_rt_shaders_msl.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def golden_lines():
    with open(PROGRAMS, encoding="utf-8") as f:
        return [line.split() for line in f if line.strip() and not line.startswith("#")]


def placed_of_program(tr, file, words):
    """[(class, reg, space, count, metal kind, index)] for one program: its line's registers and the scene's first."""
    declared = {(r[0], r[1], r[2]): r for r in tr.registers_of(tr.read_source(os.path.join(SOURCES, file)))}
    wanted = []
    if "scene" in words:
        wanted += SCENE
    for word in words:
        if word != "scene":
            wanted.append((word[0], int(word[1:].rstrip("*")), 0))
    if file == "casters.hlsl":
        wanted.append(("b", 2, 0))  # the draw's constants (push constants on Vulkan)
    if len(set(wanted)) != len(wanted):
        raise ValueError("%s: a register is named twice (the scene's and the list's together)" % file)
    next_index = {"b": 0, "t": 0, "s": 0}
    placed = []

    def place(key):
        if key not in declared:
            raise ValueError("%s%d (space%d) is bound by the list but declared nowhere in %s" % (key[0], key[1], key[2], file))
        cls, reg, space, count, kind, name = declared[key]
        if count == 0:
            kind = "b"  # an array without a length: SPIRV-Cross's pointer to texture handles (argument buffers tier 2)
        placed.append((cls, reg, space, count, kind, next_index[kind]))
        next_index[kind] += max(count, 1)

    for key in wanted:
        place(key)
    used = len(placed)
    for key in sorted(declared, key=lambda k: (k[2], "btus".index(k[0]), k[1])):
        if key not in wanted:
            place(key)
    return placed, used


def bound_spirv(tr, dxc, work, file, entry, placed):
    spv = os.path.join(work, "%s.%s.spv" % (file, entry))
    if os.path.exists(spv):
        os.remove(spv)
    command = [dxc, "-nologo", "-T", KINDS.get(entry, "cs_6_6"), "-E", entry, "-O3", "-WX", "-HV", "2021", os.path.join(SOURCES, file), "-Fo", spv,
               "-spirv", "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-DNEBULA_METAL=1"]
    for cls, reg, space, _, _, index in placed:
        command += ["-fvk-bind-register", "%s%d" % (cls, reg), str(space), str(index), "0"]
    done = subprocess.run(command, capture_output=True, text=True)
    said = (done.stdout + done.stderr).strip()
    if done.returncode != 0 or said or not os.path.exists(spv):
        raise ValueError("%s %s: dxc: %s" % (file, entry, said or "no output"))
    return spv


def cross_program(tr, spirv_cross, work, file, entry, placed, used, metal):
    """The MSL of one program from its SPIR-V; refuses a resource it declares that the list does not bind."""
    stage = STAGES.get(entry, "comp")
    spv = os.path.join(work, "%s.%s.spv" % (file, entry))
    msl = os.path.join(work, "%s.%s.metal" % (file, entry))
    if os.path.exists(msl):
        os.remove(msl)
    options = [o if o != "comp" else stage for o in tr.CROSS_OPTIONS]
    done = subprocess.run([spirv_cross, spv] + options + ["--output", msl], capture_output=True, text=True)
    said = (done.stdout + done.stderr).strip()
    if done.returncode != 0 or said or not os.path.exists(msl):
        raise ValueError("%s %s: spirv-cross: %s" % (file, entry, said or "no output"))
    with open(msl, "rb") as f:
        text = f.read()
    if MSL_ENTRY[stage].encode() not in text or b" main0(" not in text:
        raise ValueError("%s %s: the MSL has no %s main0" % (file, entry, stage))
    bound = {(kind, index) for _, _, _, count, kind, index in placed[:used] for index in range(index, index + max(count, 1))}
    signature = text[text.index(b" main0("):]
    signature = signature[:signature.index(b")\n")]
    for kind, index in re.findall(rb"\[\[(buffer|texture|sampler)\((\d+)\)\]\]", signature):
        key = ({b"buffer": "b", b"texture": "t", b"sampler": "s"}[kind], int(index))
        if key not in bound:
            raise ValueError("%s %s: its MSL binds %s %d, which the golden list does not name" % (file, entry, kind.decode(), key[1]))
    warned = tr.metal_check(metal, work, "%s.%s" % (file, entry)) if metal else 0
    return text, warned


def threads_of_program(tr, file, entry):
    if entry in STAGES:
        return (0, 0, 0)
    return tr.threads_of(tr.read_source(os.path.join(SOURCES, file)), entry)


def write_msl_header(out, rows, metal):
    lines = ["// Generated by runtime/shaders/pbr/compile_pbr_shaders.py (msl); do not edit.", ""]
    for n, (file, entry, threads, placed, used, text, _) in enumerate(rows):
        lines.append("alignas(4) static const char g_pbr_%d[] = {" % n)
        lines += ["    " + ",".join(str(b if b < 128 else b - 256) for b in text[at:at + 24]) + "," for at in range(0, len(text), 24)]
        lines.append("    0};")
        lines.append("static const PbrMslBinding g_pbr_%d_bindings[] = {" % n)
        lines += ["    {'%s', %d, %d, '%s', %d}," % (cls, reg, space, kind, index) for cls, reg, space, _, kind, index in placed[:used]]
        lines.append("};")
    lines.append("static const struct { const char* file; const char* entry; const char* data; decltype(sizeof 0) size; unsigned threads[3]; "
                 "const PbrMslBinding* bindings; decltype(sizeof 0) binding_count; } kPbrShaders[] = {")
    for n, (file, entry, threads, placed, used, text, _) in enumerate(rows):
        lines.append("    {\"%s\", \"%s\", g_pbr_%d, %d, {%d, %d, %d}, g_pbr_%d_bindings, %d}," % (file, entry, n, len(text), *threads, n, used))
    lines.append("};")
    text = "\n".join(lines) + "\n"
    old = None
    if os.path.exists(out):
        with open(out, encoding="utf-8", newline="") as f:
            old = f.read()
    if old != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    warned = sum(row[6] for row in rows)
    checked = ", every one taken by Apple's metal (%d warning(s), 0 errors)" % warned if metal else ""
    print("msl: %d programs, %d bytes, 0 messages%s" % (len(rows), sum(len(row[5]) for row in rows), checked))
    return 0


def metal_main(args):
    tr = translator()
    metal = None
    if "--metal" in args:
        at = args.index("--metal")
        metal = tr.metal_command(args[at + 1])
        del args[at:at + 2]
    form = args[0]
    lines = golden_lines()
    faults, rows = [], []
    if form == "bound":
        dxc, work = args[1:]
        os.makedirs(work, exist_ok=True)
        manifest = ["file\tentry\tthreads\tused\tplaces"]
        for words in lines:
            file, entry = words[:2]
            try:
                placed, used = placed_of_program(tr, file, words[2:])
                bound_spirv(tr, dxc, work, file, entry, placed)
                threads = threads_of_program(tr, file, entry)
                manifest.append("%s\t%s\t%d,%d,%d\t%d\t%s" % (file, entry, *threads, used, tr.placed_text(placed)))
            except ValueError as error:
                faults.append(str(error))
        if faults:
            sys.stderr.write("\n".join(faults) + "\n%d problem(s)\n" % len(faults))
            return 1
        with open(os.path.join(work, "pbr_bound.tsv"), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(manifest) + "\n")
        print("bound: %d programs at their Metal places, 0 problem(s)" % len(lines))
        return 0
    if form == "msl":
        dxc, spirv_cross, out = args[1:]
        work = os.path.splitext(out)[0] + "_objects"
        os.makedirs(work, exist_ok=True)
        listed = {}
        for words in lines:
            file, entry = words[:2]
            try:
                placed, used = placed_of_program(tr, file, words[2:])
                bound_spirv(tr, dxc, work, file, entry, placed)
                listed[(file, entry)] = (threads_of_program(tr, file, entry), placed, used)
            except ValueError as error:
                faults.append(str(error))
    else:
        spirv_cross, work, out = args[1:]
        listed = {}
        try:
            with open(os.path.join(work, "pbr_bound.tsv"), encoding="utf-8") as f:
                for line in f.read().splitlines()[1:]:
                    file, entry, threads, used, places = line.split("\t")
                    listed[(file, entry)] = (tuple(int(v) for v in threads.split(",")), tr.placed_of(places), int(used))
        except (OSError, ValueError) as error:
            sys.stderr.write("%s: %s\nno header written\n" % (os.path.join(work, "pbr_bound.tsv"), error))
            return 1
        for words in lines:
            if tuple(words[:2]) not in listed:
                faults.append("%s %s: not in pbr_bound.tsv (a `bound` run of this tree makes it)" % tuple(words[:2]))
        if len(listed) != len(lines):
            faults.append("pbr_bound.tsv lists %d programs, the golden list %d" % (len(listed), len(lines)))
    for words in lines:
        key = tuple(words[:2])
        if key not in listed:
            continue
        threads, placed, used = listed[key]
        try:
            text, warned = cross_program(tr, spirv_cross, work, key[0], key[1], placed, used, metal)
            rows.append((key[0], key[1], threads, placed, used, text, warned))
        except ValueError as error:
            faults.append(str(error))
    if faults or not lines:
        sys.stderr.write("\n".join(faults or ["no programs in " + PROGRAMS]) + "\n%d problem(s): no header written\n" % len(faults))
        return 1
    return write_msl_header(out, rows, metal)


def main():
    args = sys.argv[1:]
    if args and args[0] in ("msl", "bound", "cross"):
        bare = [a for a in args if a != "--metal"]
        wanted = {"msl": 4, "bound": 3, "cross": 4}[args[0]] + (1 if "--metal" in args else 0)
        if len(bare) != wanted or (args[0] == "bound" and "--metal" in args):
            sys.stderr.write("compile_pbr_shaders.py msl DXC SPIRV_CROSS OUT.h [--metal SDK] | bound DXC WORK | cross SPIRV_CROSS WORK OUT.h [--metal SDK]\n")
            return 2
        return metal_main(args)
    if len(sys.argv) != 4 or sys.argv[1] not in ("dxil", "spirv"):
        sys.stderr.write("compile_pbr_shaders.py dxil|spirv DXC OUT.h\n")
        return 2
    form, dxc, out = sys.argv[1:]
    work = os.path.splitext(out)[0] + "_objects"
    os.makedirs(work, exist_ok=True)

    def compile_one(program):
        file, entry = program
        target = os.path.join(work, "%s.%s.%s" % (file, entry, "dxil" if form == "dxil" else "spv"))
        if os.path.exists(target):
            os.remove(target)
        command = [dxc, "-nologo", "-T", KINDS.get(entry, "cs_6_6"), "-E", entry, "-O3", "-WX", "-HV", "2021", os.path.join(SOURCES, file), "-Fo", target]
        done = subprocess.run(command + (SPIRV if form == "spirv" else []), capture_output=True, text=True)
        said = (done.stdout + done.stderr).strip()
        if done.returncode != 0 or said or not os.path.exists(target):
            return None, "%s %s (%s): %s" % (file, entry, form, said or "no output")
        with open(target, "rb") as f:
            return f.read(), ""

    listed = programs()
    with concurrent.futures.ThreadPoolExecutor() as pool:
        made = list(pool.map(compile_one, listed))
    faults = [why for _, why in made if why]
    if faults or not listed:
        sys.stderr.write("\n".join(faults or ["no programs in " + PROGRAMS]) + "\n")
        return 1

    lines = ["// Generated by runtime/shaders/pbr/compile_pbr_shaders.py (" + form + "); do not edit.", ""]
    for n, (data, _) in enumerate(made):
        lines.append("alignas(4) static const unsigned char g_pbr_%d[] = {" % n)
        lines += ["    " + ",".join(str(b) for b in data[at:at + 24]) + "," for at in range(0, len(data), 24)]
        lines.append("};")
    lines.append("static const struct { const char* file; const char* entry; const unsigned char* data; decltype(sizeof 0) size; } kPbrShaders[] = {")
    lines += ["    {\"%s\", \"%s\", g_pbr_%d, sizeof g_pbr_%d}," % (file, entry, n, n) for n, (file, entry) in enumerate(listed)]
    lines.append("};")
    text = "\n".join(lines) + "\n"
    old = None
    if os.path.exists(out):
        with open(out, encoding="utf-8", newline="") as f:
            old = f.read()
    if old != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print("%s: %d programs, %d bytes, 0 warnings" % (form, len(made), sum(len(data) for data, _ in made)))
    return 0


sys.exit(main())
