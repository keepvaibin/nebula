"""Compares an impact map (which files choose which mod test; `mod_tests.py --list`) with what the mod tests really use.

    python -X utf8 -I impact_audit.py --map IMPACT.jsonl --tree CHECKOUT --lumalink LUMALINK_CHECKOUT --work PRIVATE_FOLDER [--runs FOLDER ...]

What a test uses, found without the map's own code: every file of its folder; its suite's list; every file of each mod folder that its test.json names by a
path; every file clang reads for those mods; every other path in test.json that is a file of the tree; and the same of each test it needs to have
run before it. --runs: folders of real runs; each mod a run.log says was started must be one the map gives that test.
A file used and not in the map is one whose change would play no such test. Exit 1 when there is one. No game runs and no mod is built."""
import collections
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import mod_truth  # noqa: E402

STARTED = re.compile(r"\] mods: (\S+) \((?:mod\.dll|\S+\.dll|libmod\.so)\) started")


OWN_PICTURE = "a picture of its own"       # judged by this test alone: no later test depends on it


def strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for key, inner in value.items():
            yield key
            yield from strings(inner)
    elif isinstance(value, list):
        for inner in value:
            yield from strings(inner)


def mod_name(folder):
    """The name a mod goes by when it runs."""
    for name in ("luma.json", "mod.json"):
        if (folder / name).is_file():
            try:
                said = json.loads((folder / name).read_text(encoding="utf-8"))
                return said.get("id") or said.get("name") or folder.name
            except ValueError:
                pass
    return folder.name


def uses(tree, row, compiled):
    """({file: why}, {names of the mods}) of one test, by its own folder."""
    folder = tree / "tests" / "mods" / row["selector"]
    out, names = {}, set()

    def take(path, why):
        if path.is_file():
            out.setdefault(path.relative_to(tree).as_posix(), why)
    for path in folder.rglob("*"):
        take(path, OWN_PICTURE if "refs" in path.relative_to(folder).parts[:1] else "its own folder")
    take(folder.parent / "suite.json", "its suite's list")
    for text in set(strings(json.loads((folder / "test.json").read_text(encoding="utf-8")))):
        if not text or len(text) > 200 or re.search(r'[<>"|?*\n:]', text) or text in (".", ".."):
            continue
        for base in (folder, folder.parent):
            path = (base / text).resolve()
            if not path.is_relative_to(tree / "tests") or path in (folder, folder.parent):
                continue
            if path.is_file():
                take(path, "named in test.json")
            elif path.is_dir() and ((path / "luma.json").is_file() or "mods" in path.parts[-2:]) and (path / "luma.json").is_file():
                names.add(mod_name(path))
                for inner in path.rglob("*"):
                    take(inner, "the mod " + path.name)
                for name in compiled.get(path.relative_to(tree).as_posix(), ()):
                    out.setdefault(name, "compiled into the mod " + path.name)
    return out, names


def main():
    p = mod_truth.arguments(__doc__)
    p.add_argument("--map", required=True, type=pathlib.Path)
    p.add_argument("--runs", nargs="*", type=pathlib.Path, default=[])
    args = p.parse_args()
    tree = args.tree.resolve()
    rows = [json.loads(line) for line in args.map.read_text(encoding="utf-8").splitlines() if line.strip()]
    rows = {r["id"]: r for r in rows if (tree / "tests" / "mods" / r["selector"] / "test.json").is_file()}
    _, compiled, refused = mod_truth.ask_compiler(args.tree, args.lumalink, args.work, args.clang)
    asked = {p.parent.relative_to(tree / "tests" / "mods").as_posix() for p in (tree / "tests" / "mods").glob("*/*/test.json")}
    without = sorted(asked - {r["selector"] for r in rows.values()})
    found = {i: uses(tree, r, compiled) for i, r in rows.items()}
    missed, pairs, seen, odd = [], 0, 0, collections.Counter()
    for i, row in rows.items():
        have = {name.lower() for name in row["inputs"]}
        used = {f: "%s of %s, which it needs first" % (why, n) for n in row.get("needs", ()) if n in found for f, why in found[n][0].items() if why != OWN_PICTURE}
        used.update(found[i][0])
        pairs += len(used)
        missed += [(i, f, why) for f, why in sorted(used.items()) if f.lower() not in have]
    for folder in args.runs:
        for log in folder.rglob("run.log"):
            parts = log.parts
            for i in ["mods/%s/%s" % (parts[-4], parts[-3])] if len(parts) > 4 else []:
                if i not in rows:
                    continue
                started = set(STARTED.findall(log.read_text(encoding="utf-8", errors="replace"))) - {"luma-test"}
                seen += 1
                for name in started - {mod_name(tree / m) for m in rows[i]["mods"]}:
                    odd[i, name] += 1
    print("%d mod tests in the map, %d pairs of test and file used, %d MISSED; %d of the tree's tests are not in the map; %d sources clang refused" % (
        len(rows), pairs, len(missed), len(without), len(refused)))
    for i, f, why in missed[:30]:
        print("  MISSED %s uses %s (%s)" % (i, f, why))
    for name in without[:20]:
        print("  NOT IN THE MAP %s" % name)
    print("%d real runs looked at, %d tests with a mod started that the map does not give them" % (seen, len({i for i, _ in odd})))
    by_test = collections.defaultdict(set)
    for i, name in odd:
        by_test[i].add(name)
    for i, names in sorted(by_test.items()):
        print("  STARTED %s: %d mods, %s" % (i, len(names), " ".join(sorted(names)[:4])))
    return 1 if missed or without or odd or not pairs else 0


if __name__ == "__main__":
    sys.exit(main())
