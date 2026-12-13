"""The game's compiled program set. build_programs.py DISC WORK [--write]

DISC is a disc image or an emulator's extraction, as `nebula-import import` takes. Asks the importer for every program text
(`nebula-import programs`), compiles each once in its base form and groups them by
compiled instructions and stage signature: each group is one program. --write puts one text per group in
runtime/src/render/programs/ and table.tsv there, which maps every text's hash to its program. Fails if two programs in that folder compile the same, so the set can't grow a duplicate.

Each pixel program is written with its visibility input (vis_inputs): NATIVE_VIS_INPUT declared before program.hlsli and
VARYINGS_VIS in its Varyings, beside VARYINGS_MOTION, so its NATIVE_VIS form reads the raster's SV_PrimitiveID for the
visibility buffer's word (program.hlsli). The pixel stage's inputs alone: a vertex program's outputs never carry it.
build_programs.py vis-inputs: the same to the programs already in runtime/src/render/programs/, in place (a text that has
it is left as it is). table.tsv names the importer's texts, so neither changes the program set (compile_programs.py
check_store_programs)."""
import hashlib
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DXC = os.environ.get("DXC", "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/dxc.exe")
IMPORT = os.environ.get("NEBULA_IMPORT", os.path.join(ROOT, "target", "release", "nebula-import.exe"))
INCLUDE = os.path.join(ROOT, "runtime", "src", "render", "materials")
OUT = os.path.join(ROOT, "runtime", "src", "render", "programs")


INCLUDE_LINE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)


def source_key(src):
    """The text and every header it includes, at any depth (from the including file's folder, then INCLUDE, as dxc
    looks), as one hash. A header that is not found counts by its name."""
    parts = {}
    todo = [os.path.normpath(src)]
    while todo:
        path = todo.pop()
        if path in parts:
            continue
        with open(path, "rb") as f:
            data = f.read()
        parts[path] = hashlib.sha256(data).hexdigest()
        for name in INCLUDE_LINE.findall(data.decode("utf-8", "replace")):
            found = [p for p in (os.path.join(os.path.dirname(path), name), os.path.join(INCLUDE, name)) if os.path.isfile(p)]
            if found:
                todo.append(os.path.normpath(found[0]))
            else:
                parts["missing:" + name] = ""
    # The text first, then its headers by name: the same files give the same key wherever the work folder is.
    first = parts.pop(os.path.normpath(src))
    rest = sorted((os.path.basename(p), h) for p, h in parts.items())
    return hashlib.sha256(repr((first, rest)).encode()).hexdigest()


def compile_one(job):
    """One text compiled to its listing, unless the listing there was compiled from this text and these headers
    (`source_key`, kept beside it as .key): a changed header compiles again (P-308)."""
    src, out, stage = job
    key = source_key(src)
    stamp = out + ".key"
    if os.path.exists(out) and os.path.getsize(out) and os.path.exists(stamp):
        with open(stamp, encoding="ascii") as f:
            if f.read() == key:
                return None
    if os.path.exists(stamp):
        os.remove(stamp)
    profile, entry = ("vs_6_0", "program_vs") if stage == "v" else ("ps_6_0", "program_ps")
    r = subprocess.run([DXC, "-nologo", "-T", profile, "-E", entry, "-O3", "-Qstrip_debug", "-I", INCLUDE, "-Fc", out, "-Fo", out + ".o", src],
                       capture_output=True, text=True)
    if os.path.exists(out + ".o"):
        os.remove(out + ".o")
    if r.returncode:
        return src + "\n" + r.stderr[:1500]
    with open(stamp, "w", encoding="ascii") as f:
        f.write(key)
    return None


def key_of(path):
    """Stage signatures and instructions; not the reflection, the hashes or the metadata numbers."""
    text = open(path, encoding="utf-8", errors="replace").read()
    signature = []
    for name in ("; Input signature:", "; Output signature:"):
        # The whole table, to the two bare ";" lines that close it. ("\n;\n;" alone matched between the header's
        # own ";" line and "; Name": the key held no signature, and two pixel programs with the same instructions
        # and different inputs were grouped as one, and pipelines were refused.)
        at = text.find(name)
        end = text.find("\n;\n;\n", at) if at >= 0 else -1
        table = text[at:end] if end > at else ""
        if "; Name" not in table or "-----" not in table:
            raise SystemExit(f"build_programs: {path}: no whole '{name}' table (the grouping key needs it)")
        signature.append(table)
    begin = text.find("define void @")
    end = text.find("\n}\n", begin)
    body = text[begin:end]
    body = re.sub(r"!\w+ !\d+", "", body)
    body = re.sub(r", !\w+", "", body)
    return "\n".join(signature) + body


VIS_DEFINE = "#define NATIVE_VIS_INPUT 1"
VIS_MEMBER = "VARYINGS_VIS"


def vis_inputs(text):
    """A generated pixel program's text with its visibility input (the module's docstring): NATIVE_VIS_INPUT declared
    first and VARYINGS_VIS after the VARYINGS_MOTION line of its Varyings. Line endings as the text has them; a text that
    has both is returned as it is. Raises for a text without exactly one Varyings structure holding VARYINGS_MOTION."""
    nl = "\r\n" if "\r\n" in text else "\n"
    body = text.replace("\r\n", "\n")
    lines = body.split("\n")
    have_define = any(line.strip() == VIS_DEFINE for line in lines)
    begin = [i for i, line in enumerate(lines) if line.strip() == "struct Varyings {"]
    if len(begin) != 1:
        raise ValueError("%d Varyings structures, not one" % len(begin))
    end = next((i for i in range(begin[0], len(lines)) if lines[i].strip() == "};"), None)
    if end is None:
        raise ValueError("the Varyings structure does not close")
    members = [line.strip() for line in lines[begin[0] + 1:end]]
    if members.count("VARYINGS_MOTION") != 1:
        raise ValueError("the Varyings structure holds VARYINGS_MOTION %d times, not once" % members.count("VARYINGS_MOTION"))
    if have_define and VIS_MEMBER in members:
        return text
    if not have_define:
        include = next((i for i, line in enumerate(lines) if line.strip() == '#include "program.hlsli"'), None)
        if include is None:
            raise ValueError('no #include "program.hlsli"')
        lines.insert(include, VIS_DEFINE)
        begin[0] += 1
        end += 1
    if VIS_MEMBER not in members:
        motion = next(i for i in range(begin[0] + 1, end) if lines[i].strip() == "VARYINGS_MOTION")
        indent = lines[motion][:len(lines[motion]) - len(lines[motion].lstrip())]
        lines.insert(motion + 1, indent + VIS_MEMBER)
    return nl.join(lines)


def vis_inputs_in_place():
    """build_programs.py vis-inputs: every pixel program in OUT given its visibility input."""
    changed = 0
    names = sorted(n for n in os.listdir(OUT) if n.startswith("p") and n.endswith(".hlsl"))
    for name in names:
        path = os.path.join(OUT, name)
        with open(path, encoding="utf-8", newline="") as f:
            text = f.read()
        try:
            new = vis_inputs(text)
        except ValueError as problem:
            print(f"build_programs: {name}: {problem}")
            return 1
        if new != text:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(new)
            changed += 1
    print(f"vis inputs: {len(names)} pixel programs, {changed} changed")
    return 0


def main():
    if sys.argv[1:] == ["vis-inputs"]:
        return vis_inputs_in_place()
    disc, work = sys.argv[1], sys.argv[2]
    write = "--write" in sys.argv[3:]
    texts = os.path.join(work, "texts")
    ll = os.path.join(work, "ll")
    os.makedirs(ll, exist_ok=True)
    subprocess.run([IMPORT, "programs", disc, texts], check=True)
    names = sorted(n[:-5] for n in os.listdir(texts) if n.endswith(".hlsl"))
    jobs = [(os.path.join(texts, n + ".hlsl"), os.path.join(ll, n + ".ll"), n[0]) for n in names]
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as pool:
        failed = [r for r in pool.map(compile_one, jobs) if r]
    for f in failed[:10]:
        print("FAILED", f)
    if failed:
        print(len(failed), "failed of", len(jobs))
        return 1
    groups = {}
    for n in names:
        # A text whose base form leaves out what its per-sample form keeps (programs.rs alpha_test_lines: an alpha test
        # its own references always pass) stays its own program, so that form stays its own.
        with open(os.path.join(texts, n + ".hlsl"), encoding="utf-8", errors="replace") as f:
            text = f.read()
        own = n if "#if NATIVE_SAMPLE" in text else None
        listing = os.path.join(ll, n + ".ll")
        groups.setdefault((n[0], key_of(listing), own), []).append(n)
    vertex = sum(1 for k in groups if k[0] == "v")
    pixel = sum(1 for k in groups if k[0] == "p")
    group_of = {}
    def program(members):
        return min(members)

    for (stage, _, _), members in groups.items():
        for m in members:
            group_of[m] = program(members)
    pairs = set()
    with open(os.path.join(texts, "forms.tsv"), encoding="utf-8", errors="replace") as forms:
        plain = set()
        materials = 0
        for line in forms:
            f = line.rstrip("\n").split("\t")
            materials += 1
            pair = (group_of["v" + f[5]], group_of["p" + f[6]])
            pairs.add(pair)
            if f[2] == "0" and f[3] == "0" and f[4] == "0":
                plain.add(pair)
    print(f"texts {len(names)} vertex {vertex} pixel {pixel} pairs {len(pairs)} plain pairs {len(plain)} forms {materials}")
    if write:
        os.makedirs(OUT, exist_ok=True)
        keep = sorted({program(m) for m in groups.values()})
        for n in os.listdir(OUT):
            if n.endswith(".hlsl") and n[:-5] not in keep:
                os.remove(os.path.join(OUT, n))
        for n in keep:
            with open(os.path.join(texts, n + ".hlsl"), encoding="utf-8", newline="") as src, open(os.path.join(OUT, n + ".hlsl"), "w", encoding="utf-8", newline="") as dst:
                text = src.read()
                dst.write(vis_inputs(text) if n.startswith("p") else text)
        with open(os.path.join(OUT, "table.tsv"), "w", encoding="utf-8", newline="\n") as table:
            for n in sorted(names):
                table.write(f"{n[0]}\t{n[1:]}\t{group_of[n]}\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
