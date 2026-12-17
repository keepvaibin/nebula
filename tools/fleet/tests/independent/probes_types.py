"""The kept reading of the headers (tools/lumacore/gen_types.py, luma_types_read.kept): after each change the next run must write what a run in an
empty folder writes. The type table is in the game module, so an old reading is a wrong offset in a mod's hands.

Each probe has a made tree of three headers and the real libclang; nothing is compiled and nothing of the game is read."""
import json
import os
import pathlib
import shutil
import subprocess
import sys

from prove import Absent, probe

CLANG = pathlib.Path(os.environ.get("LLVM_ROOT") or "C:/Program Files/LLVM") / "bin" / "clang++.exe"
WRITES = ("luma_types_table.cpp", "luma_types.json", "luma_types.left")


class Made:
    def __init__(self, t):
        self.tool = t.tree / "tools" / "lumacore" / "gen_types.py"
        if not self.tool.is_file() or "luma_types_read.kept" not in self.tool.read_text(encoding="utf-8"):
            raise Absent("a kept reading in gen_types.py")
        if not CLANG.is_file():
            raise Absent("LLVM")
        self.work, self.tree = t.work, t.work / "tree"
        # The generator names each header by its place below its own root, so it plays from a copy beside the made tree.
        shutil.copytree(self.tool.parent, t.work / "tools" / "lumacore", ignore=lambda folder, names: [n for n in names if not n.endswith((".py", ".json"))])
        (t.work / "tools" / "gate").mkdir()
        shutil.copy2(t.tree / "tools" / "gate" / "selftest_guard.py", t.work / "tools" / "gate")
        self.tool = t.work / "tools" / "lumacore" / "gen_types.py"
        self.put("tree/Game/Star.h", '#pragma once\n#include "size.h"\n#if __has_include("extra.h")\n#include "extra.h"\n#else\n#define EXTRA 1\n#endif\nstruct Star {\n    int mParts[PARTS];\n    char mMore[EXTRA];\n    int mLast;\n};\n')
        self.put("tree/Game/Moon.h", "#pragma once\nstruct Moon {\n    short mPhase;\n};\n")
        self.put("second/size.h", "#pragma once\n#define PARTS 4\n")
        (t.work / "first").mkdir()
        self.put("src/Game/unit.cpp", '#include "Game/Star.h"\n')
        self.define = []

    def put(self, rel, text, age=60):
        path = self.work / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        back = path.stat().st_mtime - age          # a file younger than the run is never kept: the case must be a kept one
        os.utime(path, (back, back))

    def write(self, out):
        """What one run writes into that folder."""
        at = lambda *p: str(self.work.joinpath(*p))
        command = [str(CLANG), "-std=c++20", *self.define, "-I", at("tree"), "-I", at("first"), "-I", at("second"), "-c", at("src", "Game", "unit.cpp"), "-o", "unit.o"]
        commands = self.work / "commands.json"
        commands.write_text(json.dumps([{"directory": str(self.work), "file": at("src", "Game", "unit.cpp"), "arguments": command}]))
        r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(self.tool), "--commands", str(commands), "--out", str(self.work / out), "--tree", str(self.tree)], capture_output=True,
                           text=True, errors="replace", timeout=120, env={k: v for k, v in os.environ.items() if not k.startswith("NEBULA_")}, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if r.returncode:
            return {"exit": r.returncode, "said": (r.stdout + r.stderr)[-160:]}
        return {n: (self.work / out / n).read_bytes() for n in WRITES}


def after(name, what, change, kind="broken"):
    @probe("types." + name, kind, "gen_types.take_reading", what)
    def run(t):
        made = Made(t)
        first = made.write("out")
        if "exit" in first:
            raise RuntimeError("the made tree is not read: %s" % first["said"])
        kept = made.work / "out" / "luma_types_read.kept"
        if not kept.is_file():
            raise RuntimeError("no reading was kept: this case would prove nothing")
        change(made)
        second, whole = made.write("out"), made.write("empty")
        if kind == "good":
            return second == whole == first, "the same bytes: %s" % (second == whole == first)
        if whole == first:
            raise RuntimeError("the change changes nothing: this case proves nothing")
        return second != whole, "the kept run writes %s" % ("what an empty folder writes" if second == whole else "the OLD table" if second == first else "something else")
    return run


after("nothing-changed", "nothing changed", lambda m: None, kind="good")
after("unit-changed", "the .cpp of the command changed, no header did", lambda m: m.put("src/Game/unit.cpp", '#include "Game/Star.h"\nint gNew;\n'), kind="good")
after("header", "a header of the game changed", lambda m: m.put("tree/Game/Moon.h", "#pragma once\nstruct Moon {\n    long long mPhase;\n};\n"))
after("header-same-size-older", "the same with its length kept and an older time", lambda m: m.put("second/size.h", "#pragma once\n#define PARTS 7\n", age=9000))
after("define", "another define in the command", lambda m: (m.define.append("-DPARTS_ASKED"), m.put("tree/Game/Moon.h", "#pragma once\n#ifdef PARTS_ASKED\nstruct Sun { int a; };\n#endif\nstruct Moon {\n    short mPhase;\n};\n")))
after("header-added", "a new header of the game", lambda m: m.put("tree/Game/Sun.h", "#pragma once\nstruct Sun {\n    int mHeat;\n};\n"))
after("header-gone", "a header of the game is taken away", lambda m: (m.work / "tree/Game/Moon.h").unlink())
after("shadowed", "a new file of the same name in an earlier include folder (-I first -I second): every file that was read is still the same", lambda m: m.put("first/size.h", "#pragma once\n#define PARTS 9\n"))
after("has-include", "a file that __has_include asked for is there now", lambda m: m.put("first/extra.h", "#pragma once\n#define EXTRA 12\n"))


def cut(m):
    kept = m.work / "out" / "luma_types_read.kept"
    kept.write_bytes(kept.read_bytes()[:-40])
    m.put("tree/Game/Moon.h", "#pragma once\nstruct Moon {\n    long long mPhase;\n};\n")


after("kept-cut", "the kept file is cut, and a header changed", cut)
