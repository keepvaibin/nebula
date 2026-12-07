"""rekey.py: the game's profile (native/pgo/game.profdata) given the names a build in another folder gives its functions.

    python -X utf8 -I native/pgo/rekey.py --profile native/pgo/game.profdata --out BUILD/pgo/game.profdata \
        --ninja BUILD/build.ninja --tree TREE --build BUILD [--llvm LLVM_BIN]

The Microsoft C++ ABI names a function in an unnamed namespace with a hash of the path its translation unit was
compiled from (?A0x<hash>@): clang's is the low 32 bits of XXH3-64 of the main file's path exactly as the compiler was
given it. The profile is made in one folder (pgo.py make, its tree and build folder in game.profdata.txt), so a build
anywhere else (the release job's checkout, another work tree, the x86-64-v2 folder) finds none of those functions in it
and builds them without counts, silently: a function the profile lacks is neither out of date nor an unknown file, so
pgo.py check does not see it. A third of the profile's counted work is in such functions (the rows module compiles its
hooked copies of the game's sources inside the build folder, so all of its unnamed namespaces move with every build).

This reads every source the build compiles (build.ninja, the path as Ninja passes it), finds its path in the folders
the profile was made in (the same place under the recorded tree or build folder), and renames each such function to
this build's hash. The profile is written again only when its bytes change, so an unchanged build is not rebuilt.
"""
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

M64 = (1 << 64) - 1
PRIME64_1 = 0x9E3779B185EBCA87
PRIME64_2 = 0xC2B2AE3D27D4EB4F
PRIME64_3 = 0x165667B19E3779F9
# XXH3's 32-bit primes, written with separators: eight hex digits read as an address to the console inventory.
PRIME32_1 = 0x9E37_79B1
PRIME32_2 = 0x85EB_CA77
PRIME32_3 = 0xC2B2_AE3D
# XXH3's default secret (xxhash.h XXH3_kSecret; llvm/lib/Support/xxhash.cpp).
SECRET = bytes.fromhex(
    "b8fe6c3923a44bbe7c01812cf721ad1cded46de9839097db7240a4a4b7b3671f"
    "cb79e64eccc0e578825ad07dccff7221b8084674f743248ee03590e6813a264c"
    "3c2852bb91c300cb88d0658b1b532ea371644897a20df94e3819ef46a9deacd8"
    "a8fa763fe39c343ff9dcbbc7c70b4f1d8a51e04bcdb45931c89f7ec9d9787364"
    "eac5ac8334d3ebc3c581a0fffa1363eb170ddd51b7f0da49d316552629d4689e"
    "2b16be587d47a1fc8ff8b8d17ad031ce45cb3a8f95160428afd7fbcabb4b407e")
ANON = re.compile(r"\?A0x([0-9A-F]{1,8})@")


def _r64(data, at):
    return int.from_bytes(data[at:at + 8], "little")


def _r32(data, at):
    return int.from_bytes(data[at:at + 4], "little")


def _fold(a, b):
    product = a * b
    return (product & M64) ^ (product >> 64)


def _avalanche(h):
    h ^= h >> 37
    h = (h * 0x165667919E3779F9) & M64
    return h ^ (h >> 32)


def _xxh64_avalanche(h):
    h ^= h >> 33
    h = (h * PRIME64_2) & M64
    h ^= h >> 29
    h = (h * PRIME64_3) & M64
    return h ^ (h >> 32)


def _mix16(data, at, secret_at):
    return _fold(_r64(data, at) ^ _r64(SECRET, secret_at), _r64(data, at + 8) ^ _r64(SECRET, secret_at + 8))


def _round(acc, data, at, secret_at):
    # One stripe of XXH3's long hash (XXH3_accumulate_512, scalar), on eight 64-bit lanes.
    for lane in range(8):
        value = _r64(data, at + 8 * lane)
        key = value ^ _r64(SECRET, secret_at + 8 * lane)
        acc[lane ^ 1] = (acc[lane ^ 1] + value) & M64
        acc[lane] = (acc[lane] + (key & 0xFFFFFFFF) * (key >> 32)) & M64


def _scramble(acc):
    for lane in range(8):
        value = acc[lane]
        value ^= value >> 47
        value ^= _r64(SECRET, 192 - 64 + 8 * lane)
        acc[lane] = (value * PRIME32_1) & M64


def xxh3_64(data):
    """XXH3-64 with seed 0 and the default secret (llvm::xxh3_64bits)."""
    n = len(data)
    if n == 0:
        return _xxh64_avalanche(_r64(SECRET, 56) ^ _r64(SECRET, 64))
    if n <= 3:
        combined = (data[0] << 16) | (data[n >> 1] << 24) | data[n - 1] | (n << 8)
        return _xxh64_avalanche(combined ^ ((_r32(SECRET, 0) ^ _r32(SECRET, 4)) & 0xFFFFFFFF))
    if n <= 8:
        x = (_r32(data, n - 4) + (_r32(data, 0) << 32)) ^ (_r64(SECRET, 8) ^ _r64(SECRET, 16))
        x ^= ((x << 49) | (x >> 15)) & M64 ^ ((x << 24) | (x >> 40)) & M64
        x = (x * 0x9FB21C651E98DF25) & M64
        x ^= (x >> 35) + n
        x = (x * 0x9FB21C651E98DF25) & M64
        return x ^ (x >> 28)
    if n <= 16:
        lo = _r64(data, 0) ^ (_r64(SECRET, 24) ^ _r64(SECRET, 32))
        hi = _r64(data, n - 8) ^ (_r64(SECRET, 40) ^ _r64(SECRET, 48))
        swapped = int.from_bytes(lo.to_bytes(8, "little"), "big")
        return _avalanche((n + swapped + hi + _fold(lo, hi)) & M64)
    if n <= 128:
        acc = n * PRIME64_1
        if n > 32:
            if n > 64:
                if n > 96:
                    acc += _mix16(data, 48, 96) + _mix16(data, n - 64, 112)
                acc += _mix16(data, 32, 64) + _mix16(data, n - 48, 80)
            acc += _mix16(data, 16, 32) + _mix16(data, n - 32, 48)
        acc += _mix16(data, 0, 0) + _mix16(data, n - 16, 16)
        return _avalanche(acc & M64)
    if n <= 240:
        acc = n * PRIME64_1
        for i in range(8):
            acc += _mix16(data, 16 * i, 16 * i)
        acc = _avalanche(acc & M64)
        for i in range(8, n // 16):
            acc += _mix16(data, 16 * i, 16 * (i - 8) + 3)
        acc += _mix16(data, n - 16, 136 - 17)
        return _avalanche(acc & M64)
    # The long hash: stripes of 64 bytes, 16 to a block of the 192-byte secret, the accumulators scrambled per block.
    acc = [PRIME32_3, PRIME64_1, PRIME64_2, PRIME64_3, 0x85EBCA77C2B2AE63, PRIME32_2, 0x27D4EB2F165667C5, PRIME32_1]
    stripes_per_block = (192 - 64) // 8
    block = 64 * stripes_per_block
    blocks = (n - 1) // block
    for b in range(blocks):
        for s in range(stripes_per_block):
            _round(acc, data, b * block + 64 * s, 8 * s)
        _scramble(acc)
    stripes = ((n - 1) - block * blocks) // 64
    for s in range(stripes):
        _round(acc, data, blocks * block + 64 * s, 8 * s)
    _round(acc, data, n - 64, 192 - 64 - 7)
    result = (n * PRIME64_1) & M64
    for pair in range(4):
        result += _fold(acc[2 * pair] ^ _r64(SECRET, 11 + 16 * pair), acc[2 * pair + 1] ^ _r64(SECRET, 11 + 16 * pair + 8))
    return _avalanche(result & M64)


# Paths and the hashes clang 22.1.6 gives them (the -cc1 front end, a file system overlay putting a small file at each
# path), one or more in every length branch of XXH3. rekey checks itself against them first: a wrong hash would rename
# nothing and lose the counts as silently as no renaming.
CHECKS = tuple([("x.cpp", "E9028A8"), ("xxxx.cpp", "9648AD2D")] + [
    ("C:/" + "n" * (n - 9) + "/t.cpp", h) for n, h in (
        (12, "E7628C48"), (16, "D76806DC"), (17, "3A21D043"), (33, "E64FE6EF"), (65, "A5427795"), (97, "EB827FAF"),
        (128, "E21BB22A"), (129, "A5EFAC28"), (200, "2FFC6145"), (240, "6BE18177"), (241, "440075EF"),
        (500, "7BA69052"), (1024, "977A4EA3"))])


def anon_hash(path):
    """The ?A0x<hash>@ clang gives an unnamed namespace in a translation unit compiled from `path` as given."""
    return "%X" % (xxh3_64(path.encode("utf-8")) & 0xFFFFFFFF)


def ninja_sources(ninja):
    """Every compiled source of a build.ninja, as Ninja passes it to the compiler (its escapes undone)."""
    sources = []
    for line in ninja.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("build ") or "_COMPILER__" not in line:
            continue
        rest = line.split(": ", 1)[1] if ": " in line else ""
        parts = re.split(r"(?<!\$) ", rest)  # "$ " is a space inside a path
        if len(parts) < 2:
            continue
        source = parts[1].replace("$ ", " ").replace("$:", ":").replace("$$", "$")
        if source and source not in ("|", "||"):
            sources.append(source)
    return sources


def recorded_roots(note):
    """The folders the profile was made in, from its note (game.profdata.txt: `tree:` and `build:` lines)."""
    tree, builds = None, []
    for line in note.read_text(encoding="utf-8").splitlines():
        if line.startswith("tree: "):
            tree = line[6:].strip()
        elif line.startswith("build: "):
            builds.append(line[7:].strip())
    return tree, builds


def relative(path, root):
    prefix = root.rstrip("/") + "/"
    return path[len(prefix):] if path.lower().startswith(prefix.lower()) else None


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--profile", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--ninja", required=True)
    p.add_argument("--tree", required=True)
    p.add_argument("--build", required=True)
    p.add_argument("--llvm", default="C:/Program Files/LLVM/bin")
    a = p.parse_args(argv)
    wrong = [(path, want, anon_hash(path)) for path, want in CHECKS if anon_hash(path) != want]
    if wrong:
        print("rekey: the path hash is not clang's (%d of %d checks): %s" % (len(wrong), len(CHECKS), wrong[0]))
        return 1
    profile = pathlib.Path(a.profile)
    out = pathlib.Path(a.out)
    note = profile.with_name(profile.name + ".txt")
    old_tree, old_builds = recorded_roots(note) if note.is_file() else (None, [])
    if not old_tree or not old_builds:
        print("rekey: %s names no `tree:` and `build:` folders, so the profile's unnamed namespaces cannot be followed; "
              "write the folders it was made in there" % note)
        return 1
    new_tree = a.tree.replace("\\", "/").rstrip("/")
    new_build = a.build.replace("\\", "/").rstrip("/")

    moves = {}
    same = set()  # hashes this build gives as the profile's folders did (the same path)
    clashes = set()
    sources = ninja_sources(pathlib.Path(a.ninja))
    for source in sources:
        path = source.replace("\\", "/")
        rel = relative(path, new_build)
        olds = [b + "/" + rel for b in old_builds] if rel is not None else []
        if rel is None:
            rel = relative(path, new_tree)
            olds = [old_tree + "/" + rel] if rel is not None else []
        new = anon_hash(source)
        for old_path in olds:
            old = anon_hash(old_path)
            if old == new:
                same.add(old)
            else:
                if moves.get(old, new) != new:
                    clashes.add(old)
                moves[old] = new
    if clashes:
        print("rekey: %d hashes of the profile's folders stand for two files of this build; not renamed" % len(clashes))
        for old in clashes:
            moves.pop(old, None)

    llvm = pathlib.Path(a.llvm)
    profdata = str(llvm / "llvm-profdata.exe") if (llvm / "llvm-profdata.exe").is_file() else str(llvm / "llvm-profdata")
    with tempfile.TemporaryDirectory() as temp:
        text = pathlib.Path(temp) / "profile.proftext"
        done = subprocess.run([profdata, "merge", "--text", "-o", str(text), str(profile)], capture_output=True, text=True)
        if done.returncode != 0:
            print("rekey: llvm-profdata could not read %s: %s" % (profile, done.stderr.strip()[-400:]))
            return 1
        body = text.read_text(encoding="utf-8", errors="surrogateescape")
        seen, moved = set(), set()

        def rename(match):
            old = match.group(1)
            seen.add(old)
            new = moves.get(old)
            if new is None:
                return match.group(0)
            moved.add(old)
            return "?A0x%s@" % new

        body = ANON.sub(rename, body)
        text.write_text(body, encoding="utf-8", errors="surrogateescape")
        made = pathlib.Path(temp) / "game.profdata"
        done = subprocess.run([profdata, "merge", "-o", str(made), str(text)], capture_output=True, text=True)
        if done.returncode != 0:
            print("rekey: llvm-profdata could not write the renamed profile: %s" % done.stderr.strip()[-400:])
            return 1
        data = made.read_bytes()
    out.parent.mkdir(parents=True, exist_ok=True)
    written = not out.is_file() or out.read_bytes() != data
    if written:
        out.write_bytes(data)
    absent = seen - moved - same
    print("rekey: %d sources; of the profile's %d unnamed-namespace hashes, %d renamed to this build's folders, %d "
          "already this build's, %d of files this build does not compile (made in %s and %s)%s" % (
              len(sources), len(seen), len(moved), len(seen & same), len(absent), old_tree, ", ".join(old_builds),
              "" if written else "; the profile unchanged"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
