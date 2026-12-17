"""prove.py: does each verification method detect the failure it claims to detect?

    python -X utf8 -I tools/fleet/tests/independent/prove.py [--tree TREE] [--only ID ...] [--json OUT] [--known known-missed.tsv | --no-known]

Each probe (probes_*.py) hands one method of TREE (the gate, the test runners, the judges, the selector, the locks) an input whose right
answer is known before the method is asked:

  broken     the method must refuse it. Accepted: a FALSE SUCCESS.
  good       the method must accept it. Refused: a FALSE FAILURE.
  unrelated  a change or a fault outside the method's subject: its answer must not move.

TREE is any checkout: the same probes judge the code this branch started from and every later rewrite of it. Nothing here builds, starts
a game, takes a lock or reaches a device. Every input is made in a temporary folder of the probe's own, and the live-state guard
(tools/gate/selftest_guard.py) is on, so a probe that would open D:/NebulaWork/plan is an error, not a silent reach.

A probe that raises is an ERROR: it proves nothing and is never counted with the right answers. A probe whose subject is not in TREE is
ABSENT, said on its own line.

known-missed.tsv names the defects that are found and not yet mended (id, owner, class, finding). The class is `defect` (a red result read as
green that the programs of today can produce), `gap` (no check stands between a stale, cut or foreign input and a pass, and no program of today
was seen to make that input) or `policy` (a written rule of the development gate that is unsafe as release evidence). It changes no outcome: every one is printed as
the false answer it is. It only decides the exit code: 0 when the wrong answers are exactly the listed ones, 1 when one is not listed, when a
listed one is now right (its line must go), or when any probe is an ERROR.
"""
import argparse
import collections
import importlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import traceback

HERE = pathlib.Path(__file__).resolve().parent
PROBES = collections.OrderedDict()
KINDS = ("broken", "good", "unrelated")
CLASSES = ("defect", "gap", "policy")
RIGHT, FALSE_SUCCESS, FALSE_FAILURE, MOVED, ERROR, ABSENT = "right", "FALSE SUCCESS", "FALSE FAILURE", "MOVED", "ERROR", "ABSENT"


class Absent(Exception):
    """The method a probe judges is not in the tree."""


def probe(ident, kind, method, what):
    """Registers f(t) -> (accepted: bool, detail) or, for `unrelated`, (moved: bool, detail)."""
    assert kind in KINDS, kind

    def keep(function):
        assert ident not in PROBES, ident
        PROBES[ident] = {"id": ident, "kind": kind, "method": method, "what": what, "run": function}
        return function
    return keep


class Tools:
    """What a probe is given: the tree under proof, a folder of its own, this suite's corpus."""

    def __init__(self, tree, work):
        self.tree, self.work, self.corpus = tree, work, HERE / "corpus"

    def need(self, rel):
        path = self.tree / rel
        if not path.exists():
            raise Absent(rel)
        return path

    def module(self, rel):
        """The tree's module at `rel` (its folder first on the path)."""
        path = self.need(rel)
        folder = str(path.parent)
        # Two folders of the tree hold modules of one name (tools/fleet/verdict.py, tools/verify/v2_judges/verdict.py): first on the path is
        # this one, and a module of the same name that came from elsewhere is forgotten, as in a process of its own.
        sys.path[:] = [folder] + [p for p in sys.path if p != folder]
        for other in path.parent.glob("*.py"):
            loaded = getattr(sys.modules.get(other.stem), "__file__", None)
            if loaded and other.stem not in ("prove", "__main__") and pathlib.Path(loaded).resolve() != other.resolve():
                del sys.modules[other.stem]
        module = importlib.import_module(path.stem)
        assert pathlib.Path(module.__file__).resolve() == path.resolve(), "%s was loaded from %s" % (rel, module.__file__)
        return module


def outcome_of(kind, said):
    if kind == "unrelated":
        return MOVED if said else RIGHT
    if kind == "broken":
        return FALSE_SUCCESS if said else RIGHT
    return RIGHT if said else FALSE_FAILURE


FIRST_PATH = []


def forget(tree):
    """Each probe meets the tree's modules as a new process does: what an earlier one loaded or put on the path is gone (the tree holds two
    verdict.py, and a module that a probe changed must not answer the next)."""
    top = str(pathlib.Path(tree).resolve()).lower() + os.sep
    FIRST_PATH[:] = FIRST_PATH or sys.path      # as main left it, before the first probe
    sys.path[:] = FIRST_PATH
    for name, module in list(sys.modules.items()):
        made = getattr(module, "__file__", None)
        if made and name != "__main__" and str(pathlib.Path(made).resolve()).lower().startswith(top) and not pathlib.Path(made).resolve().is_relative_to(HERE):
            del sys.modules[name]


def run_probe(row, tree):
    started = time.monotonic()
    forget(tree)
    with tempfile.TemporaryDirectory(prefix="prove-", ignore_cleanup_errors=True) as folder:
        try:
            said, detail = row["run"](Tools(tree, pathlib.Path(folder)))
            if not isinstance(said, bool):
                raise TypeError("the probe answered %r, not True or False" % (said,))
            outcome = outcome_of(row["kind"], said)
        except Absent as error:
            outcome, detail = ABSENT, "not in this tree: %s" % error
        except BaseException as error:  # noqa: BLE001 - a probe that raised (SystemExit too) proves nothing
            if isinstance(error, KeyboardInterrupt):
                raise
            outcome, detail = ERROR, "%s: %s\n%s" % (type(error).__name__, error, traceback.format_exc())
    return {"id": row["id"], "kind": row["kind"], "method": row["method"], "what": row["what"], "outcome": outcome,
            "detail": str(detail), "seconds": round(time.monotonic() - started, 3)}


def read_known(path):
    out = {}
    for n, line in enumerate(pathlib.Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#") or line.startswith("id\t"):
            continue
        cells = line.split("\t")
        if len(cells) != 4 or not all(c.strip() for c in cells) or cells[2] not in CLASSES or cells[0] in out:
            raise SystemExit("%s:%d: a line is an id (once), its owner, %s and the finding, with tabs between" % (path, n, "/".join(CLASSES)))
        out[cells[0]] = cells[1:]
    return out


def verdict(results, known, whole):
    """(exit code, lines) of the results against the known defects. `whole`: every probe ran, so a listed id no probe has is a fault."""
    wrong = {r["id"] for r in results if r["outcome"] in (FALSE_SUCCESS, FALSE_FAILURE, MOVED)}
    errors = [r["id"] for r in results if r["outcome"] == ERROR]
    right = {r["id"] for r in results if r["outcome"] == RIGHT}
    lines = []
    if errors:
        lines.append("no answer (a probe raised): " + ", ".join(errors))
    new = sorted(wrong - set(known))
    if new:
        lines.append("wrong and not in the known list: " + ", ".join(new))
    mended = sorted(right & set(known))
    if mended:
        lines.append("right now, so the line must go: " + ", ".join(mended))
    gone = sorted(set(known) - {r["id"] for r in results}) if whole else []
    if gone:
        lines.append("in the known list and no probe has the name: " + ", ".join(gone))
    if not results:
        lines.append("no probe ran")
    return (1 if lines else 0), lines


def load_probes():
    sys.path.insert(0, str(HERE))
    sys.modules.setdefault("prove", sys.modules[__name__])
    for path in sorted(HERE.glob("probes_*.py")):
        importlib.import_module(path.stem)


def head_of(tree):
    r = subprocess.run(["git", "-C", str(tree), "log", "-1", "--format=%H"], capture_output=True, text=True)
    s = subprocess.run(["git", "-C", str(tree), "status", "--porcelain"], capture_output=True, text=True)
    return (r.stdout.strip() or "unknown"), bool(s.stdout.strip()) if s.returncode == 0 else None


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--tree", default=str(HERE.parents[3]))
    p.add_argument("--only", action="append", default=[], help="an id, or the start of one (repeat)")
    p.add_argument("--json", help="write every result here")
    p.add_argument("--known", default=str(HERE / "known-missed.tsv"))
    p.add_argument("--no-known", action="store_true", help="no list: any wrong answer is exit 1")
    p.add_argument("--list", action="store_true")
    a = p.parse_args(argv)
    # No probe starts a game, shows a window or plays a sound. The PC's own switch of the background mode (tools/fleet/background.py) must not
    # turn the methods under proof into new programs: the suite has a switch of its own, which is off.
    os.environ["NEBULA_BACKGROUND_SWITCH"] = str(HERE / "no-switch")
    os.environ.pop("NEBULA_BACKGROUND", None)
    tree = pathlib.Path(a.tree).resolve()
    load_probes()
    rows = [r for r in PROBES.values() if not a.only or any(r["id"].startswith(o) for o in a.only)]
    unused = [o for o in a.only if not any(i.startswith(o) for i in PROBES)]
    if unused:
        raise SystemExit("--only names no probe: %s" % ", ".join(unused))
    if a.list:
        for r in rows:
            print("%-44s %-9s %s" % (r["id"], r["kind"], r["what"]))
        return 0
    commit, dirty = head_of(tree)
    guard = tree / "tools" / "gate" / "selftest_guard.py"
    if guard.is_file():
        sys.path.insert(0, str(guard.parent))
        import selftest_guard
        selftest_guard.install()
    results = []
    for row in rows:
        r = run_probe(row, tree)
        results.append(r)
        print("%-13s %-44s %s" % (r["outcome"], r["id"], r["detail"].splitlines()[0][:230] if r["detail"] else ""), flush=True)
        if r["outcome"] == ERROR:
            print("    " + "\n    ".join(r["detail"].splitlines()[1:]), flush=True)
    known = {} if a.no_known else read_known(a.known)
    code, lines = verdict(results, known, not a.only)
    counts = collections.Counter(r["outcome"] for r in results)
    print("\n%s %s%s" % (tree, commit[:12], " (uncommitted changes)" if dirty else ""))
    print("%d probes: %s" % (len(results), ", ".join("%d %s" % (n, k) for k, n in counts.most_common())))
    for line in lines:
        print("prove: " + line)
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"schema": "nebula-proving/1", "tree": str(tree), "commit": commit, "dirty": dirty,
                                                    "exit": code, "counts": counts, "faults": lines, "results": results}, indent=1) + "\n",
                                        encoding="utf-8")
    return code


if __name__ == "__main__":
    sys.exit(main())
