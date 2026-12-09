"""Ray tracing lights a character as it lights the ground under it: the traced sun, sky, bounce and lamps, nothing of
the game's character rig (its light set's key that follows the camera, its high ambient, its fill, its program's lit
channel multiplied again). A reading of runtime/shaders/rt, run by ctest (galaxy_rt_character_light_check).

Refused:
- a shader reading the character flag (kItemSetCharacter) to change light or colour: it may be read only by
  rt_frame.hlsli (its definition, the thin cut-out's rule), rt_common.hlsli's rt_item_light (a character takes the
  frame's light) and rt_fill_light (a character takes no fill), and to set g_ray_own_slot (a ray passes over its own
  body at its start: geometry, not light);
- rt_item_light or rt_fill_light without their character clause;
- a light set's table read past its fill (kSetBytes 32: the camera key is not uploaded);
- the rig's helpers back: rt_eye_key, rt_base_over, kEyeKeyShare, rt_item_character.
"""
import argparse
import pathlib
import re
import sys

SHADERS = "runtime/shaders/rt"
COMMON = "rt_common.hlsli"
FLAG = "kItemSetCharacter"
GONE = ("rt_eye_key", "rt_base_over", "kEyeKeyShare", "rt_item_character")
SET_BYTES = 32


def function_body(text, name):
    """The body (between its braces) of the function `name` defined in text, or None."""
    m = re.search(r"^[A-Za-z_][\w<>, ]*\s+" + re.escape(name) + r"\s*\([^)]*\)\s*\{", text, re.M)
    if not m:
        return None
    depth, i = 1, m.end()
    while i < len(text) and depth:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[m.end():i - 1]


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def problems(root):
    folder = pathlib.Path(root) / SHADERS
    found = []
    files = sorted(list(folder.glob("*.hlsl")) + list(folder.glob("*.hlsli")))
    if not files:
        return [f"{SHADERS}: no shaders found under {root}"]
    common = None
    for path in files:
        text = strip_comments(path.read_text(encoding="utf-8"))
        if path.name == COMMON:
            common = text
        for word in GONE:
            for n, line in enumerate(text.splitlines(), 1):
                if re.search(r"\b" + word + r"\b", line):
                    found.append(f"{SHADERS}/{path.name}:{n}: {word}: the character rig's light is not ray tracing's")
        if path.name == "rt_frame.hlsli":
            continue
        allowed = set()
        if path.name == COMMON:
            for name in ("rt_item_light", "rt_fill_light"):
                body = function_body(text, name)
                if body is not None:
                    start = text.count("\n", 0, text.index(body)) + 1
                    allowed.update(range(start, start + body.count("\n") + 1))
        for n, line in enumerate(text.splitlines(), 1):
            if FLAG not in line or n in allowed:
                continue
            if re.match(r"\s*g_ray_own_slot\s*=", line):
                continue
            found.append(f"{SHADERS}/{path.name}:{n}: reads {FLAG}: a character shaded apart from the ground under it")
        for m in re.finditer(r"kSetBytes\s*\+\s*(\d+)u?", text):
            if int(m.group(1)) >= SET_BYTES:
                n = text.count("\n", 0, m.start()) + 1
                found.append(f"{SHADERS}/{path.name}:{n}: reads a light set past its fill (+{m.group(1)})")
        m = re.search(r"static\s+const\s+uint\s+kSetBytes\s*=\s*(\d+)u?\s*;", text)
        if m and int(m.group(1)) != SET_BYTES:
            found.append(f"{SHADERS}/{path.name}: kSetBytes {m.group(1)}: a light set is its fill alone ({SET_BYTES})")
    if common is None:
        return found + [f"{SHADERS}/{COMMON}: missing"]
    for name, why in (("rt_item_light", "a character takes the frame's light"), ("rt_fill_light", "a character takes no fill")):
        body = function_body(common, name)
        if body is None:
            found.append(f"{SHADERS}/{COMMON}: {name} not found")
        elif FLAG not in body:
            found.append(f"{SHADERS}/{COMMON}: {name} has no character clause ({why})")
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parent.parent))
    args = parser.parse_args(argv)
    found = problems(args.root)
    for problem in found:
        print(problem)
    if found:
        print(f"check_rt_character_light: {len(found)} place(s) light a character apart from the ground")
        return 1
    print("check_rt_character_light: characters take the light the ground takes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
