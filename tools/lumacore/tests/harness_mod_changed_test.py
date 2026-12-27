"""harness_mod_changed_test.py: what mod_tests.py --changed plays, and when a built LumaLink is taken as it is. No game, no build.

- a changed file brings every test that depends on it; the mod engine's and the runner's files bring the quick set; a file that concerns no
  mod is passed over; a file of tests/mods that reaches no test is told, beside whatever else changed;
- a file that is gone brings the tests its suite still has, and the quick set when the suite is gone too;
- ENGINE names every file that includes a mod header, but for the ones listed here that only use the mods;
- mod_tests.lumalink_state moves with each thing LumaLink is built from, and there is none right after a write.
Exit 0 when every case holds.
"""
import os
import pathlib
import re
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import mod_tests  # noqa: E402

TREE = mod_tests.TREE
problems = []


def check(ok, what):
    print("%s  %s" % ("holds" if ok else "FAILS", what))
    problems.extend([] if ok else [what])


TESTS = {"a/one": {"tests/mods/a/one/test.json", "tests/mods/src/s.h", "tests/mods/a/mods/m/luma.json"},
         "a/two": {"tests/mods/a/two/test.json"}, "b/three": {"tests/mods/b/three/test.json", "tests/mods/src/s.h"}}
SUITES = {"a": ["one", "two"], "b": ["three"]}


def chosen(*paths, gone=()):
    return mod_tests.by_changes(paths, TESTS, lambda p: p not in gone, SUITES)


check(chosen("tests/mods/a/two/test.json") == ({"a/two"}, False, []), "a test's own file brings that test")
check(chosen("tests/mods/src/s.h") == ({"a/one", "b/three"}, False, []), "a shared source brings every test that reads it, of every suite")
check(chosen("runtime/src/luma_input.cpp") == (set(), True, []), "a file of the mod engine brings the quick set")
check(chosen("tools/lumacore/mod_tests.py", "tests/mods/b/three/test.json") == ({"b/three"}, True, []), "the runner and a test: both")
check(chosen("docs/README.md", "runtime/src/render/renderer_d3d12.cpp") == (set(), False, []), "files that concern no mod are passed over")
check(chosen("tests/mods/a/mods/unused/luma.json", "runtime/src/luma.cpp")[2] == ["tests/mods/a/mods/unused/luma.json"], "a file no test uses is told, whatever else changed")
check(chosen("tests/mods/a/old/test.json", gone=("tests/mods/a/old/test.json",)) == ({"a/one", "a/two"}, False, []), "a test that is gone brings its suite's others")
check(chosen("tests/mods/c/old/test.json", gone=("tests/mods/c/old/test.json",)) == (set(), True, []), "a suite that is gone brings the quick set")
check(chosen("tests/mods/src/old.h", gone=("tests/mods/src/old.h",)) == (set(), True, []), "and so does a shared source that is gone")
check(chosen("tests/mods/a/pending.json") == ({"a/one", "a/two"}, False, []), "a file of the suite itself brings the suite")
for path, engine in (("runtime/src/luma_hooks.cpp", True), ("runtime/src/render/vk/mod_post_vk.cpp", True), ("runtime/include/galaxy/mods.h", True), ("native/include/luma_draw.h", True),
                     ("native/petari/src/Game/System/LumaEvents.cpp", True), ("native/petari/include/Game/System/LumaCore.hpp", True), ("runtime/src/render/renderer_d3d12.cpp", False),
                     ("xruntime/src/luma.cpp", False), ("native/petari/src/Game/Player/Mario.cpp", False), ("tests/mods/quick.json", True)):
    check(mod_tests.is_engine(path) == engine, "%s is %sthe mod engine's" % (path, "" if engine else "not "))
for pattern in mod_tests.ENGINE:
    found = any(mod_tests.is_engine(p.relative_to(TREE).as_posix(), (pattern,)) for p in (TREE / pattern.split("*")[0].rsplit("/", 1)[0]).rglob("*")) if "*" in pattern else (TREE / pattern).is_file()
    check(found, "ENGINE's %s names a file there is" % pattern)

# Files that only use the mods or the services' types: their own tests and the game's tests judge them, the mods' tests do not.
USERS = {
    "native/host/host_main.cpp", "platform/apple/host_window_apple.mm", "platform/apple/pasteboard_image_apple.h", "platform/sdl/capture_probe.cpp",
    "platform/sdl/crash_log.cpp", "platform/sdl/host_window_sdl.cpp", "runtime/src/input/live_controls_engine.cpp", "runtime/src/native_audio.cpp",
    "runtime/src/render/host_window_win32.cpp", "runtime/src/render/render_config.cpp", "runtime/src/render/render_core.cpp", "runtime/src/ui/menu_steps.cpp",
    "native/petari/src/Game/Effect/MultiEmitter.cpp", "native/petari/src/Game/Scene/GameScene.cpp", "native/petari/src/Game/Screen/NebulaModPanels.cpp",
    "platform/apple/pasteboard_image_apple.mm", "platform/apple/tools/capture_check.mm", "runtime/include/galaxy/render/d3d11/renderer_d3d11.h",
    "runtime/include/galaxy/render/mtl/renderer_mtl.h", "runtime/include/galaxy/render/renderer_d3d12.h", "runtime/include/galaxy/render/vk/renderer_vk.h",
    "runtime/src/render/core/program_table.cpp", "runtime/src/render/d3d11/compile_stage_d3d11.cpp", "runtime/src/runtime_settings.cpp",
    "runtime/src/ui/native_settings.cpp", "runtime/src/ui/refused/allowed.cpp", "runtime/src/ui/refused/mods_setter_without_token.cpp",
    "runtime/include/galaxy/ui/log_groups.h",
    "native/petari/src/Game/LiveActor/ClippingJudge.cpp", "native/petari/src/Game/LiveActor/ViewGroupCtrl.cpp", "platform/sdl/native_game_host_sdl.cpp",
    "platform/sdl/rumble_level_sdl.h", "runtime/src/input/co_star.cpp", "runtime/src/input/host_input.cpp",
}
MOD_HEADER = re.compile(rb'^\s*#\s*include\s*[<"](?:luma[a-z_]*\.h|galaxy/(?:[a-z0-9_]+/)*(?:mod|luma)[a-z_]*\.h)[>"]', re.M)
including = {p.relative_to(TREE).as_posix() for top in ("runtime", "native", "platform") for p in (TREE / top).rglob("*")
             if p.suffix in (".c", ".cpp", ".h", ".hpp", ".mm") and p.is_file() and MOD_HEADER.search(p.read_bytes())}
including = {p for p in including if not re.search(r"_tests?\.(cpp|mm|c)$", p)}
unplaced = sorted(p for p in including if not mod_tests.is_engine(p) and p not in USERS)
check(len(including) > 60 and not unplaced, "each of the %d files that include a mod header is in ENGINE or among its users: %s" % (len(including), unplaced))
check(not sorted(USERS - including), "and each user still includes one: %s" % sorted(USERS - including))

with tempfile.TemporaryDirectory() as tmp:
    # The runner's own file is one of the things a state holds: here one that was not written just now.
    own_file, mod_tests.__file__ = mod_tests.__file__, str(pathlib.Path(tmp) / "mod_tests.py")
    pathlib.Path(mod_tests.__file__).write_bytes(b"one")
    os.utime(mod_tests.__file__, (1, 1))
    cache, tree, home = (pathlib.Path(tmp) / n for n in ("cache", "tree", "cargo"))
    exe = cache / "target" / "release" / ("lumalink.exe" if os.name == "nt" else "lumalink")
    files = {"a source of the checkout": cache / "crates" / "a.rs", "a file of its nebula/ copy": cache / "nebula" / "n.rs", "a file of this tree it is built from": tree / "data" / "t.tsv",
             "the program itself": exe, "the runner": pathlib.Path(mod_tests.__file__), "cargo's settings": home / "config.toml", "the Rust version": home / "toolchains" / "stable" / "lib" / "rustlib" / "multirust-channel-manifest.toml"}
    for path in files.values():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"one")
        os.utime(path, (1, 1))
    other = cache / "target" / "release" / "deps" / "x.d"
    other.parent.mkdir(parents=True)
    other.write_bytes(b"one")
    kept, environ = (mod_tests.TREE, mod_tests.NEBULA_INPUTS), dict(os.environ)
    mod_tests.TREE, mod_tests.NEBULA_INPUTS = tree, ("data", "absent")
    os.environ.update(CARGO_HOME=str(home), RUSTUP_HOME=str(home))
    try:
        state = mod_tests.lumalink_state(cache, "pin")
        check(state is not None and state == mod_tests.lumalink_state(cache, "pin"), "nothing moved: the same state")
        check(state != mod_tests.lumalink_state(cache, "other pin"), "another pin is another state")
        for what, path in files.items():
            path.write_bytes(b"two")
            check(mod_tests.lumalink_state(cache, "pin") is None, "%s just written: no state yet" % what)
            os.utime(path, (2, 2))
            check(mod_tests.lumalink_state(cache, "pin") not in (None, state), "%s changed: another state" % what)
            path.unlink()
            check(mod_tests.lumalink_state(cache, "pin") not in (None, state), "%s gone: another state" % what)
            path.write_bytes(b"one")
            os.utime(path, (1, 1))
        check(state == mod_tests.lumalink_state(cache, "pin"), "all as before: the state as before")
        new = cache / "crates" / "new.rs"
        new.write_bytes(b"new")
        os.utime(new, (1, 1))
        check(mod_tests.lumalink_state(cache, "pin") != state, "a new file of the checkout: another state")
        new.unlink()
        os.environ["RUSTFLAGS"] = "-C opt-level=0"
        check(mod_tests.lumalink_state(cache, "pin") != state, "other compiler flags: another state")
        os.environ.pop("RUSTFLAGS")
        # The stamp: no state, or another, builds; the whole run (no trust) always does.
        (cache / "target" / mod_tests.LUMALINK_STAMP).write_text('{"state": "%s"}' % state, encoding="utf-8")
        pin, asked = mod_tests.LUMALINK_PIN, []
        mod_tests.LUMALINK_PIN = pathlib.Path(tmp) / "pin"
        mod_tests.LUMALINK_PIN.write_text("0" * 40, encoding="utf-8")
        real = mod_tests.subprocess.run
        mod_tests.subprocess.run = lambda *a, **k: asked.append(a) or (_ for _ in ()).throw(SystemExit("asked"))

        def taken(trust):
            """Whether the built program was taken without asking git or cargo, with the stamp of the state now or of `before`."""
            asked.clear()
            try:
                mod_tests.pinned_lumalink(cache, trust=trust)
            except SystemExit:
                pass
            return not asked
        try:
            stamp = cache / "target" / mod_tests.LUMALINK_STAMP
            good = '{"state": "%s"}' % mod_tests.lumalink_state(cache, "0" * 40)
            (cache / ".git").mkdir()
            for trust, text, want, what in ((True, good, True, "a stamp of this state: taken as it is"), (False, good, False, "a whole run asks git and cargo all the same"),
                                            (True, '{"state": "x"}', False, "a stamp of another state: built"), (True, '{"sta', False, "a damaged stamp: built"), (True, "null", False, "an empty stamp: built")):
                stamp.write_text(text, encoding="utf-8")
                check(taken(trust) == want, what)
            check(not stamp.exists(), "a build that does not end leaves no stamp")
        finally:
            mod_tests.subprocess.run, mod_tests.LUMALINK_PIN = real, pin
    finally:
        mod_tests.TREE, mod_tests.NEBULA_INPUTS = kept
        mod_tests.__file__ = own_file
        os.environ.clear()
        os.environ.update(environ)
print("harness mod changed: %s" % ("every case holds" if not problems else "%d FAIL" % len(problems)))
sys.exit(1 if problems else 0)
