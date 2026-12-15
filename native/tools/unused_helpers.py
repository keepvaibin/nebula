"""Functions Nebula's own game headers declare that no code names: a helper left behind when its last caller went, or a
declaration whose definition went. Each function declared or defined in the checked headers must be named again
somewhere in the code that builds with them (the game, the host, the runtime, the platforms, the tests, the shaders).
A name whose only mention is its own declaration fails the check, with its file and line.

    unused_helpers.py --tree <repository>      the check (ctest native_unused_helpers_check)
    unused_helpers.py --self-test             each planted fault refused (ctest native_unused_helpers_self_test)

The checked headers are Nebula's own (HEADERS): the math library, the host's headers, and the game's Nebula and Luma
headers. Petari's headers keep the console game's declarations as they are and are not checked.
"""
import argparse
import os
import re
import sys
import tempfile

HEADERS = (
    ("native/math/include", lambda name: name.endswith((".h", ".hpp"))),
    ("native/host", lambda name: name.endswith((".h", ".hpp"))),
    ("native/petari/include/Game", lambda name: name.endswith(".hpp") and name.startswith(("Nebula", "Luma"))),
)
# Where a name counts as used: every text the game, the host, the runtime and the platforms build from.
SEARCH = ("native", "runtime", "platform", "installer/native")
SOURCES = (".c", ".cpp", ".h", ".hpp", ".inc", ".mm", ".m", ".hlsl", ".hlsli")
# Generated tables name every class: not a use.
SKIPPED_DIRS = {"generated", "pgo", "third_party", ".git"}

QUALIFIERS = r"(?:(?:static|inline|constexpr|virtual|extern|explicit|friend|NEBULA_GAME_API|\[\[nodiscard\]\]|\[\[maybe_unused\]\])\s+)*"
# A declaration line: qualifiers, a return type that ends in a word, '>', '*' or '&', then the name and its parameters,
# ending the line with its body's brace, a ';' or the parameters' continuation.
DECLARATION = re.compile(r"^\s*" + QUALIFIERS + r"(?:const\s+)?[A-Za-z_][\w:]*(?:\s*<[^;()]*>)?[\s\*&]+(?:[\w:]+::)?([A-Za-z_]\w*)\s*\(([^;{}]*)\)?"
                         r"\s*(?:const\s*)?(?:noexcept\s*)?(?:override\s*)?(?:\{|;|$|=\s*0\s*;|=\s*delete\s*;)")
NOT_TYPES = {"return", "else", "case", "goto", "new", "delete", "throw", "using", "typedef", "sizeof", "co_return"}
NOT_NAMES = {"if", "for", "while", "switch", "sizeof", "operator", "defined", "static_assert", "decltype", "alignof", "main"}
WORD = re.compile(r"[A-Za-z_]\w*")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)


def checked_headers(tree):
    for folder, wanted in HEADERS:
        root = os.path.join(tree, folder)
        for dirpath, dirnames, files in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in SKIPPED_DIRS]
            for name in sorted(files):
                if wanted(name):
                    yield os.path.join(dirpath, name)


def declared(path):
    """(name, line) of each function a header declares or defines."""
    text = open(path, encoding="utf-8", errors="replace").read()
    # Comments out, line numbers kept.
    text = COMMENT.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    found = []
    for number, line in enumerate(text.split("\n"), 1):
        if line.lstrip().startswith("#"):
            continue
        match = DECLARATION.match(line)
        if not match:
            continue
        first = WORD.match(line.strip())
        if first and first.group(0) in NOT_TYPES:
            continue
        name = match.group(1)
        if name in NOT_NAMES or name.startswith("__"):
            continue
        found.append((name, number))
    return found


def word_counts(tree, names):
    counts = dict.fromkeys(names, 0)
    for folder in SEARCH:
        for dirpath, dirnames, files in os.walk(os.path.join(tree, folder)):
            dirnames[:] = [d for d in dirnames if d not in SKIPPED_DIRS]
            for name in files:
                if not name.endswith(SOURCES):
                    continue
                text = open(os.path.join(dirpath, name), encoding="utf-8", errors="replace").read()
                for word in WORD.findall(text):
                    if word in counts:
                        counts[word] += 1
    return counts


def unused(tree):
    declarations = [(path, name, line) for path in checked_headers(tree) for name, line in declared(path)]
    counts = word_counts(tree, {name for _, name, _ in declarations})
    return [(os.path.relpath(path, tree).replace(os.sep, "/"), line, name)
            for path, name, line in declarations if counts[name] <= 1]


def check(tree):
    found = unused(tree)
    for path, line, name in found:
        print(f"{path}:{line}: {name} is declared here and named nowhere else: remove it, or the code that should call it is missing")
    headers = sum(1 for _ in checked_headers(tree))
    print(f"unused_helpers: {headers} headers, {len(found)} unused")
    return 1 if found else 0


def self_test():
    """A small tree with each fault planted: the check must name it, and must pass the tree without it."""
    base = {
        "native/math/include/nebula_math.h": "static inline float NebulaUsedOne(float x) {\n    return x;\n}\n",
        "native/host/cpu_level.h": "static bool host_used();\n",
        "native/petari/include/Game/System/NebulaThing.hpp": (
            "namespace NebulaThing {\n    // The thing.\n    void init();\n    inline u32 count() {\n        return 1;\n    }\n}\n"),
        "native/petari/include/Game/System/PetariOwn.hpp": "void consoleOnly();\n",
        "native/petari/src/Game/System/NebulaThing.cpp": (
            "#include \"NebulaThing.hpp\"\nvoid NebulaThing::init() {\n    NebulaUsedOne(NebulaThing::count());\n}\n"),
        "runtime/src/host.cpp": "bool host_used() { return true; }\n",
    }
    plants = [
        ("an inline helper no code calls", "native/math/include/nebula_math.h",
         "static inline float NebulaLeftOver(float x) {\n    return -x;\n}\n", "NebulaLeftOver"),
        ("a declaration whose definition and callers went", "native/petari/include/Game/System/NebulaThing.hpp",
         "namespace NebulaThing {\n    void noteDrawn(const void* pSheet);\n}\n", "noteDrawn"),
        ("a member function of a class no code calls", "native/math/include/nebula_math.h",
         "struct Pair {\n    float a, b;\n    inline float sum() const {\n        return a + b;\n    }\n};\n", "sum"),
        ("a host helper no code calls", "native/host/cpu_level.h", "static inline int host_left_over(int x) { return x; }\n",
         "host_left_over"),
        ("a template helper no code calls", "native/petari/include/Game/System/NebulaThing.hpp",
         "template < typename T >\ninline T maxOf(T a, T b) {\n    return a > b ? a : b;\n}\n", "maxOf"),
    ]
    refused = 0
    with tempfile.TemporaryDirectory() as root:
        def write(files):
            for relative, text in files.items():
                path = os.path.join(root, relative)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)

        write(base)
        clean = unused(root)
        if clean:
            print(f"self-test: the clean tree fails: {clean}")
            return 1
        for what, relative, added, name in plants:
            write({relative: base.get(relative, "") + added})
            names = [n for _, _, n in unused(root)]
            write({relative: base.get(relative, "")} if relative in base else {})
            if relative not in base:
                os.remove(os.path.join(root, relative))
            if names == [name]:
                refused += 1
                print(f"refused: {what} ({name})")
            else:
                print(f"NOT refused: {what}: the check named {names}")
        if unused(root):
            print("self-test: the tree is not clean after the plants")
            return 1
    print(f"self-test: {refused} of {len(plants)} faults refused")
    return 0 if refused == len(plants) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tree", help="the repository")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.tree:
        parser.error("--tree or --self-test")
    return check(args.tree)


if __name__ == "__main__":
    sys.exit(main())
