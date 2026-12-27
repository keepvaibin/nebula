#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Functions of the game cut out of their files, word for word, for a unit test that runs them without the rest of the
file: a header with the functions, the constants of their file they name and a nerve that does nothing for each they name.

    python -X utf8 -I native/tests/cut_functions.py OUT GAME_SRC FILE|CLASS::FUNCTION...

FILE is a file of GAME_SRC (native/petari/src/Game). A function that is not there, or stands there twice, ends the build."""
import pathlib
import re
import sys


def cut(text, function, where):
    found = re.findall(r"^[A-Za-z_][^\n;{}=]*\b%s\([^;{}]*\)[^;{}\n]*\{\n.*?^\}\n" % re.escape(function), text, re.M | re.S)
    if len(found) != 1:
        raise SystemExit("cut_functions: %s stands %d times in %s" % (function, len(found), where))
    return found[0]


def main(out, src, *asked):
    constants, nerves, bodies = {}, set(), []
    for one in asked:
        name, function = one.split("|")
        text = (pathlib.Path(src) / name).read_text(encoding="utf-8")
        body = cut(text, function, name)
        bodies.append("// %s\n%s" % (name, body))
        nerves |= set(re.findall(r"GET_NERVE\((\w+), (\w+)\)", body))
        own = "\n".join(re.findall(r"^namespace \{\n.*?^\}", text, re.M | re.S))
        for line, constant in re.findall(r"^(    (?:static )?const \w+ (\w+) = [^\n]*;)", own, re.M):
            if re.search(r"\b%s\b" % constant, body) and constants.setdefault(constant, line) != line:
                raise SystemExit("cut_functions: two files give %s two values" % constant)
    lines = ["// Made by cut_functions.py: the game's own text.", "namespace {"] + list(constants.values()) + ["}  // namespace"]
    for owner in sorted({o for o, _ in nerves}):
        lines.append("namespace Nrv%s {" % owner)
        for nerve in sorted(n for o, n in nerves if o == owner):
            lines += ["    struct %s : Nerve {" % nerve, "        void execute(Spine*) const override {", "        }", "        static const %s sInstance;" % nerve,
                      "    };", "    const %s %s::sInstance;" % (nerve, nerve)]
        lines.append("}  // namespace Nrv%s" % owner)
    text = "\n".join(lines) + "\n\n" + "\n".join(bodies)
    out = pathlib.Path(out)
    if not out.is_file() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8", newline="\n")
    else:
        out.touch()
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
