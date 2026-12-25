# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The denoiser plug-in's shaders (tools/nrd_plugin/CMakeLists.txt runs this).

nrd_programs.py compile DXC NRD MATHLIB OUT     every program of the table below, from NVIDIA's own source outside this
                                                repository: OUT/NAME.dxil, OUT/NAME.spv and OUT/programs.tsv
nrd_programs.py metal PROGRAMS SPIRV_CROSS OUT.metallib [--minimum 14.0]
                                                on a Mac: the same programs' SPIR-V as one Metal library
nrd_programs.py embed PROGRAMS OUT.cpp [--dxil] [--spirv] [--metal OUT.metallib]
                                                the table and the bytes as a C++ file for nebula_nrd_shim.cpp
nrd_programs.py config OUT                      the denoiser's build switches for its C++, which no mode changes
nrd_programs.py texts NRD MATHLIB SHADERMAKE NOTICE OUT [SSE2NEON]
                                                OUT/NRD-LICENSE.txt, NVIDIA's license as it stands, and OUT/NOTICE-NVIDIA.txt,
                                                our notice with the libraries' licenses after it
nrd_programs.py selftest                        the rules below against files made here, each with its planted fault

A machine with no dxc (a Mac) takes the folder a `compile` run left on another one. The light's programs exist twice, for
the denoiser's quality and for its performance mode; a performance program whose bytes are those of the quality one is
kept once, under one name. The Vulkan programs may ask for nothing past Vulkan 1.2: a capability that is not in
VULKAN_CAPABILITIES is refused, because the renderer would have to switch an extension on for it.
"""
import argparse
import concurrent.futures
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

BOTH = ("NRD_SIGNAL=NRD_SIGNAL_BOTH", "NRD_MODE=NRD_MODE_RADIANCE")
# our name, the source, its switches in the order the denoiser names them, and whether the two modes differ
TABLE = (
    ("light_tiles", "REBLUR_ClassifyTiles", (), True),
    ("light_distance_3x3", "REBLUR_HitDistReconstruction", BOTH + ("MODE_5X5=0",), True),
    ("light_distance_5x5", "REBLUR_HitDistReconstruction", BOTH + ("MODE_5X5=1",), True),
    ("light_prepass", "REBLUR_PrePass", BOTH, True),
    ("light_time", "REBLUR_TemporalAccumulation", BOTH, True),
    ("light_history_fix", "REBLUR_HistoryFix", BOTH, True),
    ("light_blur", "REBLUR_Blur", BOTH, True),
    ("light_blur_last", "REBLUR_PostBlur", BOTH + ("TEMPORAL_STABILIZATION=0",), True),
    ("light_blur_steady", "REBLUR_PostBlur", BOTH + ("TEMPORAL_STABILIZATION=1",), True),
    ("light_steady", "REBLUR_TemporalStabilization", BOTH, True),
    ("light_validation", "REBLUR_Validation", (), True),
    ("sun_tiles", "SIGMA_ClassifyTiles", ("TRANSLUCENCY=1",), False),
    ("sun_tiles_smooth", "SIGMA_SmoothTiles", (), False),
    ("sun_copy", "SIGMA_Copy", (), False),
    ("sun_blur", "SIGMA_Blur", ("TRANSLUCENCY=1", "FIRST_PASS=1"), False),
    ("sun_blur_last", "SIGMA_Blur", ("TRANSLUCENCY=1", "FIRST_PASS=0"), False),
    ("sun_steady", "SIGMA_TemporalStabilization", ("TRANSLUCENCY=1",), False),
    ("clear_float", "Clear", ("FLOAT=1",), False),
    ("clear_uint", "Clear", ("FLOAT=0",), False),
)

# What is added to a register for a Vulkan binding, and, kept by SPIRV-Cross, the index in Metal's argument tables.
SAMPLER_OFFSET, CONSTANTS_OFFSET, WRITE_OFFSET, READ_OFFSET = 0, 2, 3, 20

# The denoiser's build switches (its README). Normals are R10G10B10A2 with an octahedral normal, roughness is linear.
# Reading the pixel quad's neighbours in a compute shader has a defined order on Direct3D 12; on Vulkan it has one only
# with VK_KHR_compute_shader_derivatives, which not every ray tracing driver offers.
CONFIG = {"NRD_NORMAL_ENCODING": 2, "NRD_ROUGHNESS_ENCODING": 1, "NRD_SUPPORTS_VIEWPORT_OFFSET": 0,
          "NRD_SUPPORTS_CHECKERBOARD": 1, "NRD_SUPPORTS_HISTORY_CONFIDENCE": 1,
          "NRD_SUPPORTS_DISOCCLUSION_THRESHOLD_MIX": 0, "NRD_SUPPORTS_ANTIFIREFLY": 1}

# Shader, StorageImageExtendedFormats, ImageQuery, the two *WithoutFormat: core features every ray tracing device has.
VULKAN_CAPABILITIES = {1: "Shader", 49: "StorageImageExtendedFormats", 50: "ImageQuery",
                       55: "StorageImageReadWithoutFormat", 56: "StorageImageWriteWithoutFormat"}
COLUMNS = ("name", "source", "fast", "group_x", "group_y", "reads", "writes", "constants")


class Refused(Exception):
    pass


def write_config(folder, fast, quads):
    """The denoiser's NRDConfig.hlsli, which its own CMake would write into its source."""
    os.makedirs(folder, exist_ok=True)
    values = dict(CONFIG, NRD_SUPPORTS_QUAD_INTRINSICS=int(quads), REBLUR_PERFORMANCE_MODE=int(fast))
    text = "".join("#define %s %d\n" % row for row in values.items())
    path = os.path.join(folder, "NRDConfig.hlsli")
    if not os.path.exists(path) or open(path, encoding="ascii").read() != text:
        with open(path, "w", encoding="ascii", newline="\n") as f:
            f.write(text)


def identifier(source, switches):
    return "|".join((source + ".cs.hlsl",) + tuple(switches))


def read_spirv(data):
    """(group size, {(class, set, binding)}, capabilities, extensions) of a compute module."""
    if len(data) < 20 or len(data) % 4 or struct.unpack_from("<I", data)[0] != 0x07230203:
        raise Refused("not SPIR-V")
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    group, capabilities, extensions, sets, bindings = None, set(), set(), {}, {}
    types, pointers, variables = {}, {}, []
    at = 5
    while at < len(words):
        count, op = words[at] >> 16, words[at] & 0xffff
        if count == 0 or at + count > len(words):
            raise Refused("SPIR-V ends in an instruction")
        w = words[at + 1:at + count]
        if op == 17:
            capabilities.add(w[0])
        elif op == 10:
            extensions.add(struct.pack("<%dI" % len(w), *w).split(b"\0")[0].decode("ascii"))
        elif op == 16 and w[1] == 17:
            group = (w[2], w[3], w[4])
        elif op == 71 and w[1] == 33:
            bindings[w[0]] = w[2]
        elif op == 71 and w[1] == 34:
            sets[w[0]] = w[2]
        elif op == 25:  # an image: sampled 1, storage 2
            types[w[0]] = "read" if w[6] == 1 else "write"
        elif op == 26:
            types[w[0]] = "sampler"
        elif op == 30:
            types[w[0]] = "constants"
        elif op == 32:
            pointers[w[0]] = w[2]
        elif op == 59:
            variables.append((w[0], w[1]))
        at += count
    if group is None:
        raise Refused("no group size")
    places = {(types.get(pointers[t], "?"), sets.get(v, 0), bindings[v]) for t, v in variables if v in bindings}
    return group, places, capabilities, extensions


def check_spirv(name, data):
    """The program's row, or a refusal: the bindings lie where nebula_nrd_get_desc says, and no extension is needed."""
    group, places, capabilities, extensions = read_spirv(data)
    strange = sorted(capabilities - set(VULKAN_CAPABILITIES))
    if strange or extensions:
        raise Refused("%s asks for capabilities %s and extensions %s" % (name, strange, sorted(extensions)))
    reads = writes = 0
    constants = False
    for kind, space, binding in places:
        if kind == "read" and space == 0 and READ_OFFSET <= binding < READ_OFFSET + 32:
            reads = max(reads, binding - READ_OFFSET + 1)
        elif kind == "write" and space == 0 and WRITE_OFFSET <= binding < READ_OFFSET:
            writes = max(writes, binding - WRITE_OFFSET + 1)
        elif kind == "constants" and (space, binding) == (1, CONSTANTS_OFFSET):
            constants = True
        elif kind == "sampler" and space == 1 and binding in (SAMPLER_OFFSET, SAMPLER_OFFSET + 1):
            pass
        else:
            raise Refused("%s has a %s at set %d, binding %d" % (name, kind, space, binding))
    if group[2] != 1 or not writes:
        raise Refused("%s has a group of %s and writes %d pictures" % (name, group, writes))
    return {"group_x": group[0], "group_y": group[1], "reads": reads, "writes": writes, "constants": int(constants)}


def run(command, what, folder=None):
    done = subprocess.run(command, cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = done.stdout.decode("utf-8", "replace").strip()
    if done.returncode or text:
        raise Refused("%s: %s" % (what, text or "exit code %d" % done.returncode))


def compile_programs(dxc, nrd, mathlib, out):
    shaders = os.path.join(nrd, "Shaders")
    os.makedirs(out, exist_ok=True)
    configs = {}
    for fast in (False, True):
        for quads in (False, True):
            configs[fast, quads] = os.path.join(out, "config%d%d" % (fast, quads))
            write_config(configs[fast, quads], fast, quads)
    jobs = [(name + ("_fast" if fast else ""), source, switches, fast)
            for name, source, switches, two in TABLE for fast in ((False, True) if two else (False,))]

    def one(job):
        name, source, switches, fast = job
        target = os.path.join(out, name)
        for kind, extra in (("dxil", ["-Qstrip_debug"]),
                            ("spv", ["-spirv", "-fspv-target-env=vulkan1.2"]
                             + [w for flag, offset in (("s", SAMPLER_OFFSET), ("b", CONSTANTS_OFFSET), ("u", WRITE_OFFSET),
                                                       ("t", READ_OFFSET)) for space in ("0", "1")
                                for w in ("-fvk-%s-shift" % flag, str(offset), space)])):
            command = [dxc, "-nologo", "-T", "cs_6_5", "-E", "main", "-O3", "-WX", "-all_resources_bound", "-Qstrip_reflect",
                       "-I", configs[fast, kind == "dxil"], "-I", mathlib, "-I", shaders, "-D", "NRD_INTERNAL"]
            for switch in switches:
                command += ["-D", switch]
            if kind == "spv":
                command.remove("-Qstrip_reflect")
            run(command + extra + [os.path.join(shaders, source + ".cs.hlsl"), "-Fo", target + "." + kind], name)
        with open(target + ".spv", "rb") as f:
            row = check_spirv(name, f.read())
        return dict(row, name=name, source=identifier(source, switches), fast=int(fast))

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(16, os.cpu_count() or 4)) as pool:
        rows = list(pool.map(one, jobs))
    write_table(out, merge_equal(out, rows))


def merge_equal(out, rows):
    """A performance program with the quality program's bytes is that program."""
    def digest(name):
        h = hashlib.sha256()
        for kind in (".dxil", ".spv"):
            with open(os.path.join(out, name + kind), "rb") as f:
                h.update(f.read())
        return h.digest()

    made = []
    for row in rows:
        if row["fast"]:
            plain = row["name"][:-len("_fast")]
            if digest(plain) == digest(row["name"]):
                for kind in (".dxil", ".spv"):
                    os.remove(os.path.join(out, row["name"] + kind))
                row = dict(row, name=plain)
        made.append(row)
    return made


def write_table(folder, rows):
    with open(os.path.join(folder, "programs.tsv"), "w", encoding="ascii", newline="\n") as f:
        f.write("\t".join(COLUMNS) + "\n")
        for row in rows:
            f.write("\t".join(str(row[c]) for c in COLUMNS) + "\n")


def read_table(folder):
    with open(os.path.join(folder, "programs.tsv"), encoding="ascii") as f:
        lines = [line.rstrip("\n").split("\t") for line in f if line.strip()]
    if tuple(lines[0]) != COLUMNS:
        raise Refused("programs.tsv has other columns")
    rows = [dict(zip(COLUMNS, line)) for line in lines[1:]]
    for row in rows:
        for c in COLUMNS[2:]:
            row[c] = int(row[c])
    wanted = {(identifier(source, switches), fast) for _, source, switches, two in TABLE for fast in ((0, 1) if two else (0,))}
    if {(r["source"], r["fast"]) for r in rows} != wanted or len(rows) != len(wanted):
        raise Refused("programs.tsv does not hold the table's programs")
    return rows


def metal_library(programs, spirv_cross, out, minimum):
    """One library with a function for each program, under the program's name."""
    out = os.path.abspath(out)
    spirv_cross = os.path.abspath(spirv_cross)
    names = sorted({r["name"] for r in read_table(programs)})
    work = tempfile.mkdtemp(prefix="nebula-nrd-metal-")

    def one(name):
        metal = name + ".metal"
        run([spirv_cross, os.path.join(os.path.abspath(programs), name + ".spv"), "--msl", "--msl-version", "30100",
             "--msl-decoration-binding", "--rename-entry-point", "main", name, "comp", "--output", metal], name, work)
        with open(os.path.join(work, metal), encoding="utf-8") as f:
            if "kernel void %s(" % name not in f.read():
                raise Refused("%s: no function of its name in the Metal source" % name)
        run(["xcrun", "-sdk", "macosx", "metal", "-c", "-std=metal3.1", "-mmacosx-version-min=" + minimum, "-O2",
             "-Wno-unused-variable", "-Wno-unused-const-variable", metal, "-o", name + ".air"], name, work)

    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
            list(pool.map(one, names))
        run(["xcrun", "-sdk", "macosx", "metallib"] + [n + ".air" for n in names] + ["-o", out], "metallib", work)
    finally:
        shutil.rmtree(work)


def embed(programs, out, dxil, spirv, metal):
    rows = read_table(programs)
    text = ["// Generated by tools/nrd_plugin/nrd_programs.py; not for a repository.\n",
            '#include "nebula_nrd_programs.h"\n\n#include <cstdint>\n\nnamespace {\n']

    def array(symbol, path):
        with open(path, "rb") as f:
            data = f.read()
        size = len(data)
        data += b"\0" * (-size % 8)
        words = struct.unpack("<%dQ" % (len(data) // 8), data)
        text.append("alignas(16) const std::uint64_t %s[] = {\n" % symbol)
        for i in range(0, len(words), 6):
            text.append(",".join("0x%xull" % w for w in words[i:i + 6]) + ",\n")
        text.append("};\n")
        return size

    codes = {}
    for name in sorted({r["name"] for r in rows}):
        code = []
        for wanted, kind in ((dxil, "dxil"), (spirv, "spv")):
            if wanted:
                symbol = "k_%s_%s" % (name, kind)
                code.append("{%s, %du}" % (symbol, array(symbol, os.path.join(programs, name + "." + kind))))
            else:
                code.append("{nullptr, 0u}")
        codes[name] = ", ".join(code)
    size = array("kMetal", metal) if metal else 0
    text.append("}  // namespace\n\nconst NebulaNrdProgram kNebulaNrdPrograms[] = {\n")
    for r in rows:
        text.append('{"%s", %du, "%s", %s, %du, %du, %du, %du},\n' % (
            r["source"], r["fast"], r["name"], codes[r["name"]], r["group_x"], r["group_y"], r["reads"], r["writes"]))
    text.append("};\nconst unsigned kNebulaNrdProgramCount = %du;\n" % len(rows))
    text.append("const void* const kNebulaNrdMetalLibrary = %s;\n" % ("kMetal" if metal else "nullptr"))
    text.append("const unsigned long long kNebulaNrdMetalLibrarySize = %dull;\n" % size)
    with open(out, "w", encoding="ascii", newline="\n") as f:
        f.write("".join(text))


def write_texts(nrd, mathlib, shadermake, notice, out, sse2neon):
    def text(path):
        with open(path, encoding="utf-8", newline="") as f:
            return f.read().replace("\r\n", "\n")

    parts = [text(notice)]
    for name, folder in (("MathLib", mathlib), ("ShaderMake", shadermake), ("sse2neon", sse2neon)):
        if folder:
            path = os.path.join(folder, "LICENSE.txt" if folder != sse2neon else "LICENSE")
            parts.append("\n%s\n%s\n%s\n" % (name, "-" * len(name), text(path).strip()))
    for name, content in (("NRD-LICENSE.txt", text(os.path.join(nrd, "LICENSE.txt"))), ("NOTICE-NVIDIA.txt", "".join(parts))):
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(content)


def fake_module(capabilities=(1,), extensions=(), group=(8, 16, 1), pictures=((1, 0, 20), (2, 0, 3)), constants=(1, 2)):
    """A module with nothing but what read_spirv reads. pictures: (sampled, set, binding)."""
    def op(code, *w):
        return [(len(w) + 1) << 16 | code] + list(w)

    words = [0x07230203, 0x10500, 0, 100, 0]
    for c in capabilities:
        words += op(17, c)
    for e in extensions:
        raw = e.encode("ascii") + b"\0" * (4 - len(e) % 4)
        words += op(10, *struct.unpack("<%dI" % (len(raw) // 4), raw))
    if group:
        words += op(16, 1, 17, *group)
    ids, body = 2, []
    for sampled, space, binding in pictures:
        words += op(71, ids + 2, 33, binding) + op(71, ids + 2, 34, space)
        body += op(25, ids, 1, 1, 0, 0, 0, sampled, 0) + op(32, ids + 1, 0, ids) + op(59, ids + 1, ids + 2, 0)
        ids += 3
    if constants:
        words += op(71, ids + 2, 33, constants[1]) + op(71, ids + 2, 34, constants[0])
        body += op(30, ids) + op(32, ids + 1, 2, ids) + op(59, ids + 1, ids + 2, 2)
    words += body
    return struct.pack("<%dI" % len(words), *words)


def selftest():
    row = check_spirv("right", fake_module())
    assert row == {"group_x": 8, "group_y": 16, "reads": 1, "writes": 1, "constants": 1}, row
    assert check_spirv("three", fake_module(pictures=((1, 0, 22), (2, 0, 5), (2, 0, 3))))["reads"] == 3
    planted = {
        "a capability that needs an extension": fake_module(capabilities=(1, 5288)),
        "an extension": fake_module(extensions=("SPV_KHR_compute_shader_derivatives",)),
        "a picture in the constants' set": fake_module(pictures=((1, 1, 20), (2, 0, 3))),
        "a picture under the first read": fake_module(pictures=((1, 0, 19), (2, 0, 3))),
        "constants in the pictures' set": fake_module(constants=(0, 2)),
        "a program that writes nothing": fake_module(pictures=((1, 0, 20),)),
        "no group size": fake_module(group=None),
        "a cut file": fake_module()[:-4],
        "another file": b"not a shader at all, sir",
    }
    for fault, data in planted.items():
        try:
            check_spirv(fault, data)
        except Refused:
            continue
        raise AssertionError("not refused: " + fault)
    folder = tempfile.mkdtemp(prefix="nebula-nrd-selftest-")
    try:
        rows = []
        for name, source, switches, two in TABLE:
            for fast in ((0, 1) if two else (0,)):
                n = name + ("_fast" if fast else "")
                same = name == "light_tiles"  # its two modes have the same bytes
                for kind in ("dxil", "spv"):
                    with open(os.path.join(folder, n + "." + kind), "wb") as f:
                        f.write((name if same else n).encode("ascii") + kind.encode("ascii"))
                rows.append(dict(row, name=n, source=identifier(source, switches), fast=fast))
        rows = merge_equal(folder, rows)
        names = [r["name"] for r in rows]
        assert names.count("light_tiles") == 2 and "light_tiles_fast" not in names and "light_blur_fast" in names, names
        assert not os.path.exists(os.path.join(folder, "light_tiles_fast.spv"))
        write_table(folder, rows)
        assert read_table(folder) == rows
        out = os.path.join(folder, "out.cpp")
        embed(folder, out, True, False, None)
        with open(out, encoding="ascii") as f:
            text = f.read()
        assert "k_light_blur_fast_dxil" in text and "_spv" not in text and "kNebulaNrdMetalLibrary = nullptr" in text
        write_table(folder, rows[1:])
        try:
            read_table(folder)
        except Refused:
            pass
        else:
            raise AssertionError("not refused: a table with a program missing")
    finally:
        shutil.rmtree(folder)
    print("nrd_programs selftest: right, %d planted faults refused" % (len(planted) + 1))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    p = sub.add_parser("compile")
    for name in ("dxc", "nrd", "mathlib", "out"):
        p.add_argument(name)
    p = sub.add_parser("metal")
    for name in ("programs", "spirv_cross", "out"):
        p.add_argument(name)
    p.add_argument("--minimum", default="14.0")
    p = sub.add_parser("embed")
    p.add_argument("programs")
    p.add_argument("out")
    p.add_argument("--dxil", action="store_true")
    p.add_argument("--spirv", action="store_true")
    p.add_argument("--metal")
    p = sub.add_parser("texts")
    for name in ("nrd", "mathlib", "shadermake", "notice", "out"):
        p.add_argument(name)
    p.add_argument("sse2neon", nargs="?")
    p = sub.add_parser("config")
    p.add_argument("out")
    sub.add_parser("selftest")
    a = parser.parse_args()
    try:
        if a.what == "compile":
            compile_programs(a.dxc, a.nrd, a.mathlib, a.out)
        elif a.what == "metal":
            metal_library(a.programs, a.spirv_cross, a.out, a.minimum)
        elif a.what == "texts":
            write_texts(a.nrd, a.mathlib, a.shadermake, a.notice, a.out, a.sse2neon)
        elif a.what == "config":
            write_config(a.out, fast=False, quads=False)
        elif a.what == "embed":
            embed(a.programs, a.out, a.dxil, a.spirv, a.metal)
        else:
            selftest()
    except Refused as refused:
        sys.exit("nrd_programs: %s" % refused)


if __name__ == "__main__":
    main()
