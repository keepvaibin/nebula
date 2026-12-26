"""Finds code built once and linked into the programs of several GPU APIs whose meaning depends on the API.

  python tools/check_gpu_shared.py --targets <build>/gpu_shared_targets.tsv --root <tree>

Exit 0: none. 1: one or more (each printed with its library, source, header and program). 2: the list of targets cannot be
used. Run by ctest (galaxy_gpu_shared_check); its own checks are check_gpu_shared_test.py.

The renderer of a program is chosen by a definition (NEBULA_GPU_VULKAN, NEBULA_GPU_METAL, NEBULA_GPU_D3D11; none of them:
Direct3D 12), and headers give their types another layout by it. A library compiled with one choice and linked into a program
of another therefore holds the same names with other layouts, and the linker keeps one body of their inline functions for
the whole program (NEB-T01 of 2.0.0: galaxy_picture_codecs and TexturePackPixels).

The rules:
  - In every program, a source of a library it links, compiled with another choice than the program's, neither asks for the
    choice itself nor includes, at any depth, a header that does. Conditions around an #include are not read: it counts.
  - Every header that asks for the choice includes galaxy/render/gpu_api.h, which refuses to be compiled in a source built
    once for several programs (NEBULA_GPU_NONE).
"""
import argparse
import pathlib
import re
import sys

CHOICES = ("NEBULA_GPU_VULKAN", "NEBULA_GPU_METAL", "NEBULA_GPU_D3D11")
GUARD = "galaxy/render/gpu_api.h"
SOURCES = {".c", ".cc", ".cpp", ".cxx", ".m", ".mm"}
HEADERS = {".h", ".hpp", ".hh", ".inl"}
HEADER_FOLDERS = ("runtime", "native/host", "native/include", "platform")
ASKS = re.compile(r"^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b(?:[^\n]*\\\n)*[^\n]*\b(?:%s)\b" % "|".join(CHOICES), re.M)
INCLUDE = re.compile(r'^[ \t]*#[ \t]*(?:include|import)[ \t]*(["<])([^">\n]+)[">]', re.M)
NAME = re.compile(r"[A-Za-z0-9_.+-]+(?:::[A-Za-z0-9_.+-]+)*")


def read_targets(path):
    targets = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if len(cells) != 3:
            raise ValueError(f"{path}: not name, field and value: {line[:120]!r}")
        value = cells[2] if cells[1] in ("type", "folder") else [part for part in cells[2].split(";") if part]
        targets.setdefault(cells[0], {"links": []})[cells[1]] = value
    return targets


def choice(target):
    """The GPU API a target's sources are compiled for."""
    names = {definition.removeprefix("-D").split("=")[0] for definition in target.get("definitions", [])}
    return tuple(name for name in CHOICES if name in names)


def linked(targets, program):
    """Every target of the build that ends up in a program, at any depth, whatever wraps its name (LINK_ONLY, TARGET_OBJECTS)."""
    found, left = set(), [program]
    while left:
        for link in targets[left.pop()]["links"]:
            for name in NAME.findall(link):
                if name in targets and name not in found and name != program:
                    found.add(name)
                    left.append(name)
    return found


class Includes:
    def __init__(self):
        self.texts = {}
        self.exists = {}

    def read(self, path):
        if path not in self.texts:
            text = path.read_text(encoding="utf-8", errors="replace")
            self.texts[path] = (ASKS.search(text) is not None, INCLUDE.findall(text))
        return self.texts[path]

    def is_file(self, path):
        if path not in self.exists:
            self.exists[path] = path.is_file()
        return self.exists[path]

    def asking(self, source, folders):
        """The chain of files from a source to the first one that asks for the choice, or None."""
        came, left = {source: None}, [source]
        while left:
            path = left.pop(0)
            asks, includes = self.read(path)
            if asks:
                chain = []
                while path is not None:
                    chain.append(path)
                    path = came[path]
                return chain[::-1]
            for quote, name in includes:
                for folder in ([path.parent] if quote == '"' else []) + folders:
                    at = pathlib.Path(folder, name)
                    if self.is_file(at):
                        at = at.resolve()
                        if at not in came:
                            came[at] = path
                            left.append(at)
                        break
        return None


def named(path, root):
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return path.as_posix()


def problems(targets, root):
    found, includes, read = [], Includes(), {}
    programs = [name for name in targets if targets[name].get("type") == "EXECUTABLE"]
    for program in programs:
        wants = choice(targets[program])
        for name in sorted(linked(targets, program)):
            library = targets[name]
            if "sources" not in library or choice(library) == wants:
                continue
            if name not in read:
                read[name] = []
                folders = [pathlib.Path(folder) for folder in library.get("includes", [])]
                for source in library["sources"]:
                    path = pathlib.Path(library["folder"], source)
                    if path.suffix.lower() in SOURCES and includes.is_file(path):
                        chain = includes.asking(path.resolve(), folders)
                        if chain:
                            read[name].append((chain, []))
            for chain, into in read[name]:
                into.append(program)
    for name, rows in read.items():
        for chain, into in rows:
            path = " -> ".join(named(part, root) for part in chain)
            shown = ", ".join(into[:4]) + (f" and {len(into) - 4} more" if len(into) > 4 else "")
            found.append(f"{name} is compiled for {'/'.join(choice(targets[name])) or 'Direct3D 12'} and linked into {shown}, "
                         f"compiled for another GPU API, but {path} asks for the API")
    for folder in HEADER_FOLDERS:
        for path in sorted((root / folder).rglob("*")) if (root / folder).is_dir() else []:
            if path.suffix in HEADERS and path.is_file() and named(path, root).endswith(GUARD) is False:
                asks, names = includes.read(path)
                if asks and GUARD not in [include for _, include in names]:
                    found.append(f"{named(path, root)} asks for the GPU API and does not include {GUARD}")
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--targets", type=pathlib.Path, required=True)
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parent.parent)
    args = parser.parse_args(argv)
    try:
        targets = read_targets(args.targets)
    except (OSError, ValueError) as error:
        print(f"check_gpu_shared: {error}")
        return 2
    root = args.root.resolve()
    programs = {choice(target) for target in targets.values() if target.get("type") == "EXECUTABLE"}
    shared = {name for program in targets if targets[program].get("type") == "EXECUTABLE"
              for name in linked(targets, program)
              if "sources" in targets[name] and choice(targets[name]) != choice(targets[program])}
    if not targets or not programs:
        print(f"check_gpu_shared: {args.targets} names no program")
        return 2
    found = problems(targets, root)
    for line in found:
        print(f"check_gpu_shared: {line}")
    print(f"check_gpu_shared: {len(targets)} targets, programs for {len(programs)} GPU API(s), {len(shared)} libraries in "
          f"programs of another API than their own: {len(found)} problem(s)")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
