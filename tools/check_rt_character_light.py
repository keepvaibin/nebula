"""Ray tracing lights a character as it lights the ground under it: the traced sun, sky, bounce and lamps, nothing of
the game's character rig (its light set's key that follows the camera, its high ambient, its fill, its program's lit
channel multiplied again). A reading of runtime/shaders/rt, run by ctest (galaxy_rt_character_light_check).

Refused:
- a shader reading the character flag (kItemSetCharacter) to change light or colour: it may be read only by
  rt_frame.hlsli (its definition, the thin cut-out's rule), rt_ambient.hlsli's rt_item_light (a character takes the
  frame's light), and to set g_ray_own_slot (a ray passes over its own
  body at its start: geometry, not light);
- rt_item_light without its character clause;
- a light set's fill read past its 32 bytes (kSetFillBytes: no camera key beside it); the set's lights after it (the
  raster's rows) read anywhere but rt_set_light_alpha, or there as anything but an alpha: they light a colour
  program's lit alpha channel, the art's own alpha arithmetic (the Observatory floor's 1.4 (1 - RASA), RTQA-021),
  never a pixel;
- the rig's helpers back: rt_eye_key, rt_base_over, kEyeKeyShare, rt_item_character, and its fill rt_fill_light (the
  camera rig's light 1, unshadowed: the traced sky, bounce and lamps fill a face turned from the sun);
- what a ray meets: a glow's emission decoded twice (rt_lin(h.emission): its strength over 1 raised to the 2.4th
  power, a glowing body flat white in glass and mirrors), a character's emission over its art's colour (rt_hit_read
  without its being clause), the local lamps' light through a draw's sky share (rt_item_sky(own, d...): lamps
  dimmed on a dark-ambient draw, RTQA-026).
"""
import argparse
import pathlib
import re
import sys

SHADERS = "runtime/shaders/rt"
COMMON = "rt_common.hlsli"
AMBIENT = "rt_ambient.hlsli"  # rt_item_light's file (a draw's own light and the floors, shared with rt_reflect_out)
FLAG = "kItemSetCharacter"
GONE = ("rt_eye_key", "rt_base_over", "kEyeKeyShare", "rt_item_character", "rt_fill_light")
FILL_BYTES = 32
LIGHTS_READER = "rt_set_light_alpha"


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
    ambient = None
    shade = None
    for path in files:
        text = strip_comments(path.read_text(encoding="utf-8"))
        if path.name == COMMON:
            common = text
        if path.name == AMBIENT:
            ambient = text
        for word in GONE:
            for n, line in enumerate(text.splitlines(), 1):
                if re.search(r"\b" + word + r"\b", line):
                    found.append(f"{SHADERS}/{path.name}:{n}: {word}: the character rig's light is not ray tracing's")
        if path.name == "rt_frame.hlsli":
            continue
        allowed = set()
        if path.name == AMBIENT:
            for name in ("rt_item_light",):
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
            if int(m.group(1)) >= FILL_BYTES:
                n = text.count("\n", 0, m.start()) + 1
                found.append(f"{SHADERS}/{path.name}:{n}: reads a light set past its fill (+{m.group(1)})")
        m = re.search(r"static\s+const\s+uint\s+kSetBytes\s*=\s*(\d+)u?\s*;", text)
        if m and int(m.group(1)) != FILL_BYTES:
            found.append(f"{SHADERS}/{path.name}: kSetBytes {m.group(1)}: a light set is its fill alone ({FILL_BYTES})")
        m = re.search(r"\bkSetFillBytes\s*=\s*(\d+)u?", text)
        if m and int(m.group(1)) != FILL_BYTES:
            found.append(f"{SHADERS}/{path.name}: kSetFillBytes {m.group(1)}: a light set's fill is {FILL_BYTES} bytes")
        # The set's lights (after its fill): read by rt_set_light_alpha alone, as an alpha.
        reader = function_body(text, LIGHTS_READER)
        span = None
        if reader is not None:
            start = text.index(reader)
            span = (start, start + len(reader))
            for c in re.finditer(r"\blcol\.(?!a\b)\w+", reader):
                n = text.count("\n", 0, start + c.start()) + 1
                found.append(f"{SHADERS}/{path.name}:{n}: {LIGHTS_READER} reads a light's {c.group(0)}: its lights give an alpha alone, not a colour")
        for m in re.finditer(r"\bkSetFillBytes\b", text):
            line = text[text.rfind("\n", 0, m.start()) + 1:text.find("\n", m.start())]
            if re.match(r"\s*static\s+const\s+uint\b", line) or (span and span[0] <= m.start() < span[1]):
                continue
            n = text.count("\n", 0, m.start()) + 1
            found.append(f"{SHADERS}/{path.name}:{n}: reads a light set's lights outside {LIGHTS_READER}")
        for m in re.finditer(r"rt_lin\(\s*h\.emission\b", text):
            n = text.count("\n", 0, m.start()) + 1
            found.append(f"{SHADERS}/{path.name}:{n}: rt_lin(h.emission): an emission decoded twice, its strength raised to a power")
        for m in re.finditer(r"rt_item_sky\(\s*own\s*,\s*(d|d_seen|rt_grid_light_as)\b", text):
            n = text.count("\n", 0, m.start()) + 1
            found.append(f"{SHADERS}/{path.name}:{n}: the lamps' light through the draw's sky share (rt_item_sky)")
        if path.name == "rt_shade.hlsli":
            shade = text
    if common is None:
        return found + [f"{SHADERS}/{COMMON}: missing"]
    if ambient is None:
        return found + [f"{SHADERS}/{AMBIENT}: missing"]
    emission = re.search(r"h\.emission\s*=\s*own_most[^;]*;", shade or "", re.S)
    if emission is None or not re.search(r"h\.being\s*\?\s*1\.0f?", emission.group(0)):
        found.append(f"{SHADERS}/rt_shade.hlsli: rt_hit_read's emission has no being clause (a character shows its art's colour at most)")
    for name, why in (("rt_item_light", "a character takes the frame's light"),):
        body = function_body(ambient, name)
        if body is None:
            found.append(f"{SHADERS}/{AMBIENT}: {name} not found")
        elif FLAG not in body:
            found.append(f"{SHADERS}/{AMBIENT}: {name} has no character clause ({why})")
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
