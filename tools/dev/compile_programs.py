"""Every program in every output variant, into one file. compile_programs.py dxil|dxbc|spirv OUT.bin [SPIRV_TOOL]
compile_programs.py record: records the program set at the store version (store_programs.txt, see check_store_programs).
compile_programs.py includes: checks that no source reads a file its stages' keys leave out (dxc -M, in every variant).

The generated programs are runtime/src/render/programs/ (build_programs.py); table.tsv maps every text's hash to the program
that compiled the same. The written shaders are `WRITTEN` in NebulaShaderId order, from 1. Compiled stages are kept by
content in OUT's folder, keyed by what each source itself includes (shader_cache.Sources), so a rebuild compiles what
changed; the stages of earlier edits stay beside them up to KEEP_BYTES, so an edit taken back, or a change of branch,
compiles nothing twice. OUT.d names every file read, for ninja. NEBULA_PROGRAM_STAGES names another folder for them (one
folder of stages per backend in it), which GitHub's jobs keep between runs with the compiler cache (N-1045). Format:
core/program_table.cpp."""
import hashlib
import os
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_cache  # noqa: E402
import spirv_index_check  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MATERIALS = os.path.join(ROOT, "runtime", "src", "render", "materials")
PROGRAMS = os.path.join(ROOT, "runtime", "src", "render", "programs")
STORE = os.path.join(ROOT, "runtime", "include", "galaxy")
DXC = os.environ.get("GALAXY_DXC", "dxc")
FXC = os.environ.get("GALAXY_FXC", "fxc")  # dxbc: Direct3D 11, shader model 5.0
JOBS = int(os.environ.get("JOBS", "24"))
KEEP_BYTES = 256 << 20  # stages of no program of this tree, kept beside its own (none under NEBULA_PROGRAM_STAGES)
# spirv for the Metal renderer (the Apple build: its programs are this file turned to MSL, platform/apple/tools/programs_msl):
# the bound-table form also adds each map's own level bias where Metal's sampler adds none (program.hlsli TABLE_BIAS).
METAL = os.environ.get("GALAXY_PROGRAMS_METAL") == "1"
SITE = 1 << 63

WRITTEN = """whirlpool ocean_bowl screen_blur flat_color - big_bubble whirlpool_accelerator spin_driver_path spider_thread
tex_modulate water_plant ocean_ring_pipe_inside ocean_sphere ocean_sphere_env ocean_ring ocean_ring_bloom water_road
ocean_ring_pipe_outside color_tex_alpha vertex_color dd_texture dd_texture_color tex_vertex_alpha tex_alpha_lerp trample_star
tex_const_alpha font_text j2d_picture fur particle ocean_bowl_bloom mii_face mii_texture image_effect gaussian_blur dof_final
normal_map movie water_camera frame_ripple - - glyph_instances flare_sight flare_blend
shape_instances warp_tube shadow_oval particle_shapes field_mask fade_pattern silhouette_rim snow_field snow_surface
view_compose""".split()
# `-`: a retired id (NEBULA_SHADER_RETIRED_*), no program.
# Vertex stages of another's pixel stage, never widened: particle_shapes (particle.hlsl's pixel stage), glyph_instances
# (font_text.hlsl's), shape_instances (the TDDraw site's own: vertex_color.hlsl, dd_texture.hlsl and the like).
VERTEX_ONLY = {"glyph_instances", "shape_instances", "particle_shapes"}

VARIANTS = {
    "base": (0, []),
    "reactive": (1, ["NATIVE_REACTIVE"]),
    "layer": (2, ["NATIVE_REACTIVE", "NATIVE_LAYER"]),
    "motion": (3, ["NATIVE_MOTION"]),
    "sample": (4, ["NATIVE_SAMPLE"]),
    # The motion form with the visibility buffer's word (program.hlsli NATIVE_VIS; program_table.h kProgramVis): its
    # vertex stage hands the pixel stage the draw's instance, so both stages are compiled (VERTEX_FORMS).
    "vis": (5, ["NATIVE_MOTION", "NATIVE_VIS"]),
}
VERTEX_FORMS = ("base", "motion", "vis")
# Direct3D 11 (dxbc): no temporal upscaler or frame generation reads motion, the reactive mask or the layer, so only
# these are compiled; and its pixel programs are the bound-table form only (shader model 5.0 has no
# unbounded arrays), stored at the variant + BOUND_OFFSET with 16 maps to a table (d3d11::kBoundTableSlots).
DXBC_FORMS = ("base", "sample")
DXBC_TABLE = ["NEBULA_BOUND_TABLES", "NEBULA_TABLE_SLOTS=16", "NEBULA_VIEW_FORMS"]
# A Vulkan device without descriptor indexing reads each pixel program's bound-table form (program.hlsli
# NEBULA_BOUND_TABLES): stored at the variant + BOUND_OFFSET, STORED variants to a row (core/program_table.h).
BOUND_OFFSET = 6
STORED = 12
# The file's magic: a row's width (16 + 8 * STORED) is the format's, so another STORED is another format.
MAGIC = b"NBPROG05"
READS_WORLD = 1
LIT = 2


def native_coords(path):
    """The texture coordinates a written shader's vertex stage reads: its NATIVE_COORDS, from the file or the .hlsl it includes."""
    text = read(path)
    found = re.search(r"^\s*#\s*define\s+NATIVE_COORDS\s+(\d+)", text, re.M)
    if found:
        return int(found.group(1))
    for name in re.findall(r'^\s*#\s*include\s+"([^"]+\.hlsl)"', text, re.M):
        inner = native_coords(os.path.join(MATERIALS, name))
        if inner is not None:
            return inner
    return None


def vertex_unused_inputs(data):
    """A SPIR-V vertex module's input variables no instruction names (only their names, their decorations and the entry
    point's list), as their locations (-1 a built-in): every one is fetched for every draw all the same. None for
    a module that is not a vertex stage or not SPIR-V."""
    count = len(data) // 4
    words = struct.unpack("<%dI" % count, data[:count * 4])
    if count < 5 or words[0] != 0x07230203:
        return None
    vertex = False
    inputs, location, used = set(), {}, set()
    at = 5
    while at < count:
        n, op = words[at] >> 16, words[at] & 0xFFFF
        if n == 0 or at + n > count:
            break
        if op == 15:  # OpEntryPoint: execution model (0 vertex), id, name, interface ids
            vertex = vertex or words[at + 1] == 0
        elif op == 59 and n >= 4:  # OpVariable: type, id, storage class (1 input), initializer
            if words[at + 3] == 1:
                inputs.add(words[at + 2])
            used.update(words[at + 4:at + n])
        elif op == 71 and n >= 4 and words[at + 2] == 30:  # OpDecorate id Location n
            location[words[at + 1]] = words[at + 3]
        elif op not in (5, 6, 71, 72):  # OpName, OpMemberName, OpDecorate, OpMemberDecorate
            used.update(words[at + 1:at + n])
        at += n
    if not vertex:
        return None
    return sorted(location.get(v, -1) for v in inputs - used)


def read(path):
    with open(path, encoding="utf-8", errors="replace", newline="") as f:
        return f.read().replace("\r\n", "\n")


def source_id(sources, source):
    """One source's part of its stages' keys: its text, and the name and text of every file it includes."""
    files, _ = sources.closure(source)
    digest = hashlib.sha256(read(source).encode())
    for path in files[1:]:
        digest.update(b"\0" + os.path.relpath(path, ROOT).replace("\\", "/").encode() + b"\0" + read(path).encode())
    return digest.hexdigest()


def whole(data):
    """Whether a kept stage is a compiler's whole output: a DXIL or DXBC container of the size it states, or SPIR-V words."""
    if data[:4] == b"DXBC":
        return len(data) >= 28 and struct.unpack_from("<I", data, 24)[0] == len(data)
    return data[:4] == b"\x03\x02\x23\x07" and len(data) % 4 == 0


def drop_spare(cache, live, keep_bytes):
    """Removes the stages no program of this tree has, the oldest first, past `keep_bytes` of them."""
    spare = []
    for entry in os.scandir(cache):
        if entry.name not in live and not entry.name.endswith(".tmp"):
            at = entry.stat()
            spare.append((at.st_mtime, at.st_size, entry.path))
    total = 0
    for _, size, path in sorted(spare, reverse=True):
        total += size
        if total > keep_bytes:
            os.remove(path)


def spirv_tool_id():
    """What decides galaxy_native_spirv's output, not its bytes (an MSVC link is not reproducible, and the host's CPU
    flags cannot change SPIR-V): the tool's own sources with every header of the repository they include, and the
    glslang, SPIRV-Tools and SPIRV-Headers archives cmake/vulkan_deps.cmake pins (with the build options it gives
    them). The SDL builds run the Windows Vulkan build's tool (platform/sdl/CMakeLists.txt NEBULA_HOST_TOOLS)."""
    parts = []
    pending = [os.path.join(ROOT, "tools", "dev", "native_spirv.cpp"),
               os.path.join(ROOT, "runtime", "src", "render", "vk", "shader_compile_vk.cpp")]
    seen = set()
    while pending:
        path = os.path.normpath(pending.pop(0))
        if path in seen:
            continue
        seen.add(path)
        text = read(path)
        parts.append(os.path.relpath(path, ROOT).replace("\\", "/") + "\0" + text)
        for name in re.findall(r'^\s*#\s*include\s+"([^"]+)"', text, re.M):
            for base in (os.path.dirname(path), os.path.join(ROOT, "runtime", "include")):
                candidate = os.path.join(base, name)
                if os.path.isfile(candidate):
                    pending.append(candidate)
                    break
            else:
                raise SystemExit(f"compile_programs.py: {path} includes {name}, found in neither its folder nor runtime/include")
    deps = read(os.path.join(ROOT, "cmake", "vulkan_deps.cmake"))
    # Each pinned archive of the compiler (URL and its SHA-256), and the options its build is given.
    pins = re.findall(r"(https://\S*(?:glslang|SPIRV)\S*)\s+(?:URL_HASH\s+SHA256=)?([0-9a-f]{64})", deps)
    if len(pins) != 3:
        raise SystemExit(f"compile_programs.py: cmake/vulkan_deps.cmake pins {len(pins)} compiler archives, not glslang, SPIRV-Tools and SPIRV-Headers")
    options = re.findall(r"^set\(((?:ENABLE|GLSLANG|SPIRV)_\w+ .*)\)$", deps, re.M)
    return "\0".join(sorted(parts) + [" ".join(p) for p in pins] + options)


def check_layout():
    """The variants and the file's layout are core/program_table.h's and .cpp's (a host reading another layout reads
    every program at the wrong place): kProgramVis and each variant's number, kProgramVariants, kProgramBoundOffset,
    kProgramStored, and the magic program_table.cpp checks. Every generated pixel program carries its visibility input
    (build_programs.py vis_inputs), so its vis form reads the raster's triangle. A list of what differs."""
    header = read(os.path.join(STORE, "render", "program_table.h"))
    source = read(os.path.join(ROOT, "runtime", "src", "render", "core", "program_table.cpp"))
    numbers = {name: int(value) for name, value in re.findall(r"\b(kProgram\w+)\s*=\s*(\d+)u", header)}
    want = {"kProgramBase": VARIANTS["base"][0], "kProgramReactive": VARIANTS["reactive"][0], "kProgramLayer": VARIANTS["layer"][0],
            "kProgramMotion": VARIANTS["motion"][0], "kProgramSample": VARIANTS["sample"][0], "kProgramVis": VARIANTS["vis"][0],
            "kProgramVariants": len(VARIANTS), "kProgramBoundOffset": BOUND_OFFSET, "kProgramStored": STORED}
    problems = [f"program_table.h {name} is {numbers.get(name)}, compile_programs.py's {value}" for name, value in want.items()
                if numbers.get(name) != value]
    if BOUND_OFFSET != len(VARIANTS) or STORED != 2 * BOUND_OFFSET:
        problems.append(f"BOUND_OFFSET {BOUND_OFFSET} and STORED {STORED} do not hold the {len(VARIANTS)} variants twice")
    if VARIANTS["vis"][1] != ["NATIVE_MOTION", "NATIVE_VIS"]:
        problems.append("the vis form is the motion form with NATIVE_VIS")
    magic = MAGIC.decode()
    if source.count('"' + magic + '"') < 2 or re.search(r'"NBPROG(?!' + magic[6:] + r')\d\d"', source):
        problems.append(f"program_table.cpp reads another magic than {magic}")
    for name in sorted(n for n in os.listdir(PROGRAMS) if n.startswith("p") and n.endswith(".hlsl")):
        text = read(os.path.join(PROGRAMS, name))
        if "#define NATIVE_VIS_INPUT 1" not in text or not re.search(r"^\s*VARYINGS_VIS\s*$", text, re.M):
            problems.append(f"{name} has no visibility input: run python tools/dev/build_programs.py vis-inputs")
            break
    return problems


def program_set():
    """The program texts a cooked game.pak names: the importer's text hashes (table.tsv's stage and hash), as one digest."""
    names = sorted("".join(line.split("\t")[:2]) for line in read(os.path.join(PROGRAMS, "table.tsv")).splitlines() if line)
    return hashlib.sha256("\n".join(names).encode()).hexdigest()


def check_store_programs(record=False):
    """A game.pak names its programs by text hash; a host without one of them skips its draws. The store version
    (store_version.inc) is what makes an older game.pak set up again, so the program set may change only with it:
    store_programs.txt holds the version and the program set it was recorded at, and the build stops when they differ."""
    version = read(os.path.join(STORE, "store_version.inc")).strip()
    digest = program_set()
    path = os.path.join(STORE, "store_programs.txt")
    if record:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(f"{version} {digest}\n")
        print(f"recorded the program set at store version {version}")
        return True
    recorded = read(path).split() if os.path.exists(path) else []
    if recorded == [version, digest]:
        return True
    if recorded[:1] == [version]:
        print(f"The program texts (runtime/src/render/programs/table.tsv) changed but the store version did not ({version}): "
              "a game.pak cooked before names programs this build does not have, and their draws would be skipped. "
              "Raise runtime/include/galaxy/store_version.inc by one, then run python tools/dev/compile_programs.py record "
              "and commit both files.")
    else:
        print(f"store_programs.txt was recorded at store version {' '.join(recorded[:1]) or 'none'}, the store is {version}: "
              "run python tools/dev/compile_programs.py record and commit runtime/include/galaxy/store_programs.txt.")
    return False


def command_of(backend, spirv_tool, source, stage, entry, out, defines):
    """The command that compiles one stage. Its options are in the stage's key."""
    if backend == "spirv":
        return [spirv_tool, source, MATERIALS, stage, entry, out] + defines
    if backend == "dxil":
        return [DXC] + ["-D" + d + "=1" for d in reversed(defines)] + [
            "-nologo", "-T", stage + "_6_0", "-E", entry, "-O3", "-WX", "-Qstrip_debug", "-Qstrip_reflect", "-I", MATERIALS, "-Fo", out, source]
    # Warnings are errors here as with dxc: a stage fxc doubts stops the build.
    return [FXC] + ["/D" + (d if "=" in d else d + "=1") for d in reversed(defines)] + [
        "/nologo", "/WX", "/T", stage + "_5_0", "/E", entry, "/O3", "/Qstrip_debug", "/Qstrip_reflect", "/I", MATERIALS, "/Fo", out, source]


def tool_id_of(backend):
    """The compiler by its bytes and the options every stage gets: a stage folder kept between builds outlives both (D-46). The SPIR-V
    tool's options are in its sources (spirv_tool_id)."""
    if backend == "spirv":
        return backend + hashlib.sha256(spirv_tool_id().encode()).hexdigest()
    program = DXC if backend == "dxil" else FXC
    options = [word for word in command_of(backend, None, "", "", "", "", []) if word not in (program, MATERIALS)]
    return "\0".join([backend, shader_cache.compiler_id(program)] + options)


def check_includes():
    """compile_programs.py includes: every source in every variant, dxc -M against shader_cache's reading (dxc stands
    in for fxc and galaxy_native_spirv: the same defines choose the includes)."""
    units = []
    names = [os.path.join(MATERIALS, n + ".hlsl") for n in WRITTEN if n != "-"]
    names += [os.path.join(PROGRAMS, n) for n in sorted(os.listdir(PROGRAMS)) if n.endswith(".hlsl")]
    for source in names:
        for variant, (_, defines) in VARIANTS.items():
            for more in ([], ["NATIVE_WIDE"] + DXBC_TABLE):
                options = ["-nologo", "-T", "ps_6_0", "-E", "main"]
                options += ["-D" + (d if "=" in d else d + "=1") for d in defines + more]
                units.append((os.path.basename(source) + " " + variant, source, options, ""))
    missed = shader_cache.includes_check(DXC, units, shader_cache.Sources([MATERIALS], [MATERIALS, PROGRAMS]))
    for line in missed[:40]:
        print("compile_programs.py:", line)
    print(f"programs includes: {len(names)} sources, {len(units)} readings, {len(missed)} file(s) a key leaves out")
    return 1 if missed else 0


def main():
    if sys.argv[1:] == ["record"]:
        return 0 if check_store_programs(record=True) else 1
    layout = check_layout()
    for problem in layout:
        print("compile_programs.py:", problem)
    if sys.argv[1:] == ["check"]:
        return 1 if layout else 0
    if sys.argv[1:] == ["includes"]:
        return check_includes()
    if layout or not check_store_programs():
        return 1
    backend, out = sys.argv[1], sys.argv[2]
    args = sys.argv[3:]
    spirv_tool = args[0] if args else None
    stages = os.environ.get("NEBULA_PROGRAM_STAGES", "")
    cache = os.path.join(stages, backend) if stages else out + ".stages"
    os.makedirs(cache, exist_ok=True)
    headers = "".join(read(os.path.join(MATERIALS, n)) for n in sorted(os.listdir(MATERIALS)) if n.endswith(".hlsli"))
    # A stage's key: the compiler and its options (tool_id_of), the source with every file it includes (source_id), the stage, entry and
    # defines.
    tool_id = tool_id_of(backend)

    # (stage, id) -> {variant index: job}
    jobs = {}
    rows = {}
    flags = {}
    coords = {}
    sources = shader_cache.Sources([MATERIALS], [MATERIALS, PROGRAMS])
    source_ids = {}
    stamps = {}

    def stamp(source):
        """The time and size of everything a source reads, so that an edit made while its stages compile is seen."""
        return [(at.st_mtime_ns, at.st_size) for at in map(os.stat, sources.closure(source)[0])]

    def add(stage, row, source, entry, defines, variant, bound_form=True):
        if source not in source_ids:
            stamps[source] = stamp(source)
            source_ids[source] = source_id(sources, source)
        text = source_ids[source]
        if backend == "dxbc":
            # Both stages declare the tables (program.hlsli); only a pixel program reads its stored bound form.
            defines = defines + DXBC_TABLE
            if stage == "ps":
                variant += BOUND_OFFSET
            bound_form = False
        key = hashlib.sha1(("\0".join([tool_id, text, stage, entry] + defines)).encode()).hexdigest()
        jobs[key] = (source, stage, entry, defines)
        rows.setdefault((stage, row), {})[variant] = key
        if backend == "spirv" and stage == "ps" and bound_form:
            bound = defines + ["NEBULA_BOUND_TABLES"] + (["NEBULA_METAL_TABLE_BIAS"] if METAL else [])
            bound_key = hashlib.sha1(("\0".join([tool_id, text, stage, entry] + bound)).encode()).hexdigest()
            jobs[bound_key] = (source, stage, entry, bound)
            rows[(stage, row)][variant + BOUND_OFFSET] = bound_key

    def kept(name):
        return backend != "dxbc" or name in DXBC_FORMS

    def add_program(stage, row, source, entry):
        text = read(source)
        if stage == "vs":
            for name in filter(kept, VERTEX_FORMS):
                index, defines = VARIANTS[name]
                add(stage, row, source, entry, defines, index)
            flags[(stage, row)] = READS_WORLD if "world_" in text else 0
            return
        for name, (index, defines) in VARIANTS.items():
            if (name == "sample" and "discard" not in text) or not kept(name):
                continue
            add(stage, row, source, entry, defines, index)
        flags[(stage, row)] = LIT if "program_lit.hlsli" in text else 0

    for number, name in enumerate(WRITTEN, 1):
        if name == "-":
            continue
        source = os.path.join(MATERIALS, name + ".hlsl")
        row = SITE | number << 1
        count = native_coords(source)
        if count is None:
            print(f"{source} defines no NATIVE_COORDS")
            return 1
        coords[("vs", row)] = coords[("vs", row | 1)] = count
        add_program("vs", row, source, "native_vs")
        if name in VERTEX_ONLY:
            continue
        add_program("ps", row, source, "native_ps")
        # Lines and points are widened in this form.
        for form in filter(kept, VERTEX_FORMS):
            index, defines = VARIANTS[form]
            add("vs", row | 1, source, "native_vs", defines + ["NATIVE_WIDE"], index)
        flags[("vs", row | 1)] = 0

    table = {}
    for line in read(os.path.join(PROGRAMS, "table.tsv")).splitlines():
        stage, text_hash, group = line.split("\t")
        table[("vs" if stage == "v" else "ps", int(text_hash, 16))] = group
    groups = {}
    for (stage, text_hash), group in table.items():
        if group not in groups:
            add_program(stage, int(group[1:], 16), os.path.join(PROGRAMS, group + ".hlsl"), "program_" + stage)
            groups[group] = (stage, int(group[1:], 16))

    refused = [line for source in source_ids for line in sources.refused(source)]
    if refused:
        print("\n".join("compile_programs.py: " + line for line in refused[:40]))
        return 1

    def compile_job(item):
        key, (source, stage, entry, defines) = item
        target = os.path.join(cache, key)
        temp = target + ".tmp"
        result = subprocess.run(command_of(backend, spirv_tool, source, stage, entry, temp, defines), capture_output=True, text=True)
        if result.returncode != 0 or not os.path.exists(temp):
            return f"{source} {stage} {' '.join(defines)}\n{result.stdout[:800]}{result.stderr[:1500]}"
        if backend == "spirv":
            with open(temp, "rb") as f:
                outside = spirv_index_check.refused(f.read())
            if outside:
                return f"{source} {stage} {' '.join(defines)} (tools/dev/spirv_index_check.py)\n" + "\n".join(outside)
        # The key is the text read above: a stage of another text must not be kept under it.
        if stamp(source) != stamps[source]:
            return f"{source} was edited while it was compiled: build again"
        os.replace(temp, target)
        return None

    have = {entry.name for entry in os.scandir(cache) if entry.stat().st_size != 0}
    missing = [item for item in jobs.items() if item[0] not in have]
    print(f"programs {backend}: {len(jobs)} stages, {len(missing)} to compile, {JOBS} jobs", flush=True)
    with ThreadPoolExecutor(JOBS) as pool:
        failed = [r for r in pool.map(compile_job, missing) if r]
    for f in failed[:40]:
        print("FAILED", f)
    if failed:
        print(len(failed), "of", len(jobs), "failed")
        return 1

    made = {}
    for key in jobs:
        with open(os.path.join(cache, key), "rb") as f:
            made[key] = f.read()
    digest_of = {key: hashlib.sha256(data).digest() for key, data in made.items()}
    damaged = [key for key, data in made.items() if not whole(data)]
    for key in damaged:
        os.remove(os.path.join(cache, key))
    if damaged:
        print(f"{len(damaged)} kept stages were damaged on the disk and are removed: build again")
        return 1

    # A SPIR-V vertex module reads its every input. DXIL keeps its signature as declared; its drivers fetch only what
    # a shader reads.
    if backend == "spirv":
        unread = []
        for key, (source, stage, entry, defines) in sorted(jobs.items()):
            if stage != "vs":
                continue
            locations = vertex_unused_inputs(made[key])
            if locations:
                unread.append(f"{os.path.basename(source)} {' '.join(defines) or 'base'}: input locations {locations}")
        for u in unread[:40]:
            print("UNREAD INPUT", u)
        if unread:
            print(len(unread), "vertex modules declare an input they never read")
            return 1

    # Two programs compiling the same in every form mean the set's dedupe missed: the build fails. (Two may share a base
    # form where another form differs: build_programs.py keeps a text whose base leaves out what other forms keep apart.)
    seen = {}
    for stage, row in groups.values():
        digest = hashlib.sha256()
        for variant, key in sorted(rows[(stage, row)].items()):
            digest.update(struct.pack("<I", variant) + digest_of[key])
        digest = (stage, digest.digest())
        # fxc folds texts dxc keeps apart into the same bytes: the set's dedupe is judged on the other backends.
        if digest in seen and backend != "dxbc":
            print(f"programs {seen[digest]:016x} and {row:016x} compile the same")
            return 1
        seen[digest] = row

    # Every text's hash reads its program's row.
    for (stage, text_hash), group in table.items():
        rows.setdefault((stage, text_hash), rows[(stage, groups[group][1])])
        flags.setdefault((stage, text_hash), flags[(stage, groups[group][1])])

    interface = hashlib.sha1(headers.encode()).hexdigest()
    vertex = sorted(r for s, r in rows if s == "vs")
    pixel = sorted(r for s, r in rows if s == "ps")
    at = 64 + (len(vertex) + len(pixel)) * (16 + 8 * STORED)
    placed = {}
    chunks = []
    sizes = {}
    digests = []

    def place(key):
        nonlocal at
        if key in placed:
            return placed[key]
        data, digest = made[key], digest_of[key]
        if digest in sizes:
            placed[key] = sizes[digest]
            return placed[key]
        pad = -at % 16
        chunks.append(b"\0" * pad + data)
        digests.append(digest)
        at += pad
        placed[key] = sizes[digest] = (at, len(data))
        at += len(data)
        return placed[key]

    packed = []
    for stage, ids in (("vs", vertex), ("ps", pixel)):
        for row in ids:
            words = [(0, 0)] * STORED
            for variant, key in rows[(stage, row)].items():
                words[variant] = place(key)
            packed.append(struct.pack("<QII", row, flags[(stage, row)], coords.get((stage, row), 0)) + b"".join(struct.pack("<II", *w) for w in words))
    # Bytes 56-63, the programs' identity: every program's bytes and where it is, so a driver cache of pipelines made from
    # another build's programs is known as one at the start (program_set_identity, the pipelines' targets file).
    identity = hashlib.sha256(b"".join(packed) + b"".join(digests)).digest()[:8]
    if identity == b"\0" * 8:
        identity = b"\0" * 7 + b"\1"
    head = MAGIC + struct.pack("<II", len(vertex), len(pixel)) + interface.encode() + identity
    blob = head + b"".join(packed) + b"".join(chunks)
    shader_cache.write_if_changed(out, blob)
    print(f"programs {backend}: vertex {len(vertex)} pixel {len(pixel)} ids, {len(jobs)} stages, {len(sizes)} distinct, {len(blob)} bytes")
    shader_cache.write_depfile(out + ".d", out, [path for source in source_ids for path in sources.closure(source)[0]])
    drop_spare(cache, jobs, 0 if stages else KEEP_BYTES)
    return 0


if __name__ == "__main__":
    sys.exit(main())
