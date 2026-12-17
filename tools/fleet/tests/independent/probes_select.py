"""What a landing runs for a changed file (tools/gate/scope.py and the gate's own dry run): the checks that would see a fault in it must be
among them. Needs no build folder; selection_audit.py does the same for every file with one."""
import fnmatch
import re
import subprocess

import selection_audit
from prove import probe

CMAKE = ("CMakeLists.txt", "cmake/unit_tests.cmake", "tests/unit/CMakeLists.txt", "native/CMakeLists.txt")
_selectors = {}


def checks(t, path):
    """(the checks a landing that changes `path` alone runs, its groups)."""
    t.need("tools/gate/scope.py")
    if t.tree not in _selectors:
        _selectors[t.tree] = selection_audit.selector(t.tree)
    return _selectors[t.tree](path)


def selects(name, path, wanted, what, kind="broken"):
    """kind broken: True when no check of `wanted` is selected. good: the file must be there and one of `wanted` selected. unrelated: one is."""
    @probe("select." + name, kind, "scope.plan_for", what)
    def run(t):
        have, groups = checks(t, path)
        hit = sorted(c for c in have if any(fnmatch.fnmatchcase(c, w) for w in wanted))
        return bool(hit) if kind != "broken" else not hit, "%s -> %s, %d checks, of %s: %s" % (path, groups, len(have), "/".join(wanted), hit[:4])
    return run


selects("game-code", "native/src/Game/Player/Mario.cpp", ["tour/*"], "the player's code changes: a tour must run", "good")
selects("engine-test", "tests/engine/boot/test.json", ["engine/*"], "an engine test changes: the engine's tests must run", "good")
selects("unknown-file", "zz-probe/never-named.xyz", ["mods/*"], "a file no row names: everything must run", "good")
selects("build-list", "CMakeLists.txt", ["unit/*"], "the build's own list changes: the unit tests must run", "good")
selects("document", "docs/plan/ledger.tsv", ["engine/*", "tour/*", "mods/*", "build/*"], "a document changes: no build and no game start", "unrelated")
selects("mod-engine", "runtime/src/luma_hooks.cpp", ["mods/d3d12", "mods/vulkan", "mods/d3d11", "mods/tablet*"], "the mod engine's hooks change: some check must play the mods' tests")
selects("mod-test", "tests/mods/anim-play/3611-anim-once/test.json", ["mods/d3d12", "mods/vulkan", "mods/d3d11", "mods/tablet*"], "a mod test changes: some check must play it")
selects("mod-runner", "tools/lumacore/mod_tests.py", ["mods/d3d12", "mods/vulkan", "mods/d3d11", "mods/tablet*"], "the program that plays the mods' tests changes: some check must play one")
selects("tracer-shader-step", "tools/dev/compile_rt_shaders.py", ["start/*", "engine/*"], "the program that makes the tracer's shaders changes: the game must start with them")
selects("type-maker", "tools/lumacore/gen_types.py", ["start/*", "engine/*"], "the program that writes the mods' types into the game module changes: the game must start")


@probe("select.unit-test-tools", "broken", "scope.plan_for", "a tool that a CTest test starts, and its test: a change of it must run the unit tests")
def unit_tools(t):
    named = set()
    for rel in CMAKE:
        path = t.tree / rel
        if path.is_file():
            for block in re.findall(r"add_test\s*\((.*?)\)\s*\n", path.read_text(encoding="utf-8"), re.S):
                named.update(re.findall(r"tools/[\w./-]+\.py", block))
    assert len(named) > 8, named
    out = sorted(p for p in named if not {"unit/windows", "unit/game"} & checks(t, p)[0])
    return bool(out), "%d tools, %d change past the unit tests: %s" % (len(named), len(out), " ".join(p.split("/")[-1] for p in out[:8]))


@probe("select.moved-file", "broken", "scope.changed_paths", "a game file is moved into docs/: its old place must count as changed")
def moved(t):
    scope = t.module("tools/gate/scope.py")
    repo = t.work / "repo"
    (repo / "native").mkdir(parents=True)
    (repo / "docs").mkdir()
    (repo / "native" / "a.cpp").write_text("int a;\n" * 30)
    # A repository of its own, whatever GIT_* names this process has.
    import os
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", GIT_CEILING_DIRECTORIES=str(t.work))

    def git(*words):
        return subprocess.run(["git", "-C", str(repo), "-c", "user.name=probe", "-c", "user.email=probe@localhost", *words], env=env, capture_output=True, text=True, check=True)
    git("init", "-q", "-b", "main")
    git("add", "-A")
    git("commit", "-q", "-m", "one")
    git("checkout", "-q", "-b", "two")
    git("mv", "native/a.cpp", "docs/a.md")
    git("commit", "-q", "-m", "two")
    paths, why = scope.changed_paths("git", repo, "main")
    return "native/a.cpp" not in paths, "%s %s" % (paths, why or "")
