"""harness_memory_test.py: the harness's memory fact (a test's "memory"), what a soak run (tools/gate/soak.py) watches,
without the game.

python -X utf8 -I tools/test_driver/tests/harness_memory_test.py [--work <folder>]

1. The runner (tools/lumacore/luma_test.py): a test without "memory" writes no memory line; "memory": 10 writes
   `memory 10`; 0, 3601, a fraction, a string and true are harness errors that name the key.
2. The host half (tools/test_driver/extension/harness.cpp with process_memory.cpp, built as harness_wait_test.py builds
   it): `memory 1` writes process.memory at frame 0 with the seconds since frame 0 and the process's own bytes (not
   zero); no memory line writes none; `memory 0`, `memory 3601` and a bare `memory`
   are refused (the run does not start). Each fact's `video` is the process's video memory in bytes on Windows (a whole
   number) and null elsewhere (P-376); its `heap` and `heaps_other` the committed bytes of the default heap and of every
   other heap on Windows (P-343), elsewhere the C allocator's bytes and 0; `heap_allocated` the bytes of its blocks in
   use, above 0 and within `heap` (N-1093's test judges it).
3. Windows: process_memory_selftest.cpp (process_video_bytes against a 64 MB render target on the first hardware adapter:
   the figure rises by at least 60 MB and falls back when it is released; process_heap_bytes against 64 MB from malloc and
   32 MB in a heap of its own, each in its own part and given back). Without a hardware adapter it is said, and the
   test fails unless --no-gpu is given (a machine with no graphics card). Elsewhere its heap half, built with c++: 64 MB
   in 16 MB blocks (mapped) and 64 MB in 1 KB blocks each seen in the allocator's count and given back.
Exit 0 only when every check holds.
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools" / "lumacore"))
sys.path.insert(0, str(TREE / "tools" / "lumacore" / "tests"))
import harness_wait_test  # noqa: E402
import luma_test  # noqa: E402

BASE = {"harness": 1, "name": "t", "about": "a", "bare": True, "steps": [{"at": 10, "end": True}],
        "expect": [{"no_log": "never"}]}


def read(work, name, extra):
    folder = work / name
    folder.mkdir()
    (folder / "test.json").write_text(json.dumps(dict(BASE, **extra)), encoding="utf-8")
    return luma_test.read_test(folder)


def selftest(work):
    """Builds and runs process_memory_selftest.cpp: (exit code, its line)."""
    extension = TREE / "tools/test_driver/extension"
    if os.name != "nt":
        exe = work / "process_memory_selftest"
        built = subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(extension), "-o", str(exe),
                                str(TREE / "tools/test_driver/tests/process_memory_selftest.cpp"),
                                str(extension / "process_memory.cpp")], capture_output=True, text=True)
        if built.returncode != 0:
            return 1, "build failed: " + (built.stdout + built.stderr)[-600:]
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
        return result.returncode, " ".join(result.stdout.split("\n")).strip() or result.stderr.strip()
    exe = work / "process_memory_selftest.exe"
    vswhere = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    root = subprocess.run([str(vswhere), "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
    vcvars = pathlib.Path(root) / "VC/Auxiliary/Build/vcvars64.bat"
    flags = ["/nologo", "/std:c++20", "/EHsc", "/W4", "/WX", "/permissive-", "/Fe:" + str(exe), "/Fo:" + work.as_posix() + "/",
             "/I" + str(extension), str(TREE / "tools/test_driver/tests/process_memory_selftest.cpp"),
             str(extension / "process_memory.cpp"), "d3d11.lib", "dxgi.lib"]
    script = work / "selftest.cmd"
    script.write_text('@call "%s" >nul\r\n@cl %s\r\n' % (vcvars, " ".join('"%s"' % f for f in flags)), encoding="utf-8")
    built = subprocess.run([os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "cmd.exe"), "/c", str(script)],
                           capture_output=True, text=True)
    if built.returncode != 0:
        return 1, "build failed: " + (built.stdout + built.stderr)[-600:]
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
    return result.returncode, result.stdout.strip() or result.stderr.strip()


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    # 1. The runner.
    plain = read(work, "plain", {})
    check(plain.get("memory", "absent") is None, "a test without the key has no memory: %r" % plain.get("memory", "absent"))
    check(not any(l.startswith("memory") for l in luma_test.plan_text(plain, work / "out").splitlines()),
          "a plan without the key has no memory line")
    every = read(work, "every", {"memory": 10})
    check(every.get("memory") == 10 and "memory 10" in luma_test.plan_text(every, work / "out").splitlines(),
          "\"memory\": 10 writes `memory 10`")
    for n, bad in enumerate((0, 3601, 1.5, "10", True)):
        try:
            read(work, "bad%d" % n, {"memory": bad})
            failed.append("no harness error for memory %r" % (bad,))
        except luma_test.HarnessError as error:
            check("memory" in str(error), "the error for memory %r names the key: %s" % (bad, error))

    # 2. The host half.
    exe = harness_wait_test.build(work)
    for name, line, want in (("none", None, 0), ("one", "memory 1", 1), ("zero", "memory 0", None),
                             ("long", "memory 3601", None), ("empty", "memory", None)):
        out = work / ("half-" + name)
        out.mkdir()
        plan = out / "plan.txt"
        plan.write_text("harness 1\nout %s\nbare 1\n%sstep 5 end\n" % (out.as_posix(), line + "\n" if line else ""),
                        encoding="utf-8")
        result = subprocess.run([str(exe), str(plan), "10"], capture_output=True, text=True)
        facts_file = out / "facts.jsonl"
        facts = [json.loads(l) for l in facts_file.read_text(encoding="utf-8").splitlines() if l] if facts_file.is_file() else []
        memory = [f for f in facts if f["key"] == "process.memory"]
        if want is None:
            check(result.returncode != 0 and not memory, "`%s` is refused: exit %d, %d facts" % (line, result.returncode, len(memory)))
            continue
        check(result.returncode == 0, "%s: exit %d (%s)" % (line, result.returncode, result.stderr.strip()[-200:]))
        check(len(memory) >= want and (want or not memory), "%s: %d process.memory facts" % (line, len(memory)))
        if want and memory:
            first = memory[0]
            v = first["value"]
            check(first["frame"] == 0, "the first is at frame 0: %r" % first)
            check(isinstance(v.get("seconds"), (int, float)) and 0 <= v["seconds"] < 1, "seconds from frame 0: %r" % v)
            check(isinstance(v.get("bytes"), int) and v["bytes"] > 0, "the process's own bytes: %r" % v)
            if os.name == "nt":
                check(isinstance(v.get("video"), int) and not isinstance(v.get("video"), bool) and v["video"] >= 0,
                      "the process's video memory, a whole number: %r" % v)
                for part in ("heap", "heaps_other"):
                    check(isinstance(v.get(part), int) and not isinstance(v.get(part), bool) and v[part] > 0,
                          "the process's %s bytes, a whole number above 0 (P-343): %r" % (part, v))
                check(v.get("heap", 0) + v.get("heaps_other", 0) <= v.get("bytes", 0),
                      "the heaps are a part of private bytes: %r" % v)
            else:
                check("video" in v and v["video"] is None, "no video memory figure off Windows: %r" % v)
                check(isinstance(v.get("heap"), int) and not isinstance(v.get("heap"), bool) and v["heap"] > 0,
                      "the C allocator's bytes, a whole number above 0: %r" % v)
                check(v.get("heaps_other") == 0, "no other heap told apart off Windows: %r" % v)
            allocated = v.get("heap_allocated")
            check(isinstance(allocated, int) and not isinstance(allocated, bool) and 0 < allocated <= (v.get("heap") or 0),
                  "the heap's blocks in use, above 0 and within its bytes: %r" % v)

    # 3. The heap figures and the video memory figure against known allocations.
    if os.name != "nt":
        code, said = selftest(work)
        print("process_memory_selftest: exit %d: %s" % (code, said))
        check(code == 0, "the allocator's count sees 64 MB in small blocks and 64 MB in large ones, given back: " + said)
    else:
        code, said = selftest(work)
        print("process_memory_selftest: exit %d: %s" % (code, said))
        if code == 3:
            check("--no-gpu" in sys.argv, "no hardware adapter to read the video memory figure on (the heaps held): " + said)
        else:
            check(code == 0, "the heaps' 64 MB and 32 MB and a 64 MB render target are seen in their figures: " + said)

    for f in failed:
        print("FAIL", f)
    print("harness_memory_test: %s" % ("pass" if not failed else "%d failed" % len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
