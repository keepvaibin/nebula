# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Finds draws whose colour stage waits for a value that nothing hands it.

  python tools/check_vertex_stages.py [--root TREE] [--table]

Exit 0: none. 1: one or more, each printed with its file and line. 2: a source cannot be read as this check reads it, which is
no pass. Run by ctest (galaxy_vertex_stages_check); its own checks are check_vertex_stages_test.py. --table prints every
written shader with what its colour stage needs of its own vertex stage, and every place that draws shapes with it.

A written shader (runtime/src/render/materials/<name>.hlsl) is two stages in one file: material_vertex, which hands on values,
and material_color, which takes them. TDDraw's shapes, the particles and the glyphs are drawn with another vertex stage in place
of the shader's own (shape_instances.hlsl, particle_shapes.hlsl, glyph_instances.hlsl). Nothing else in the build looks at the
pair: a value only the shader's own vertex stage makes arrives as something else, without a word. In 2.0.0 tex_const_alpha.hlsl
took its alpha from its own vertex stage and FullScreenBlur drew it as a shape: each layer of the blur covered the picture whole.

The rules:
  1. A shader drawn as a shape takes from its vertex stage only what a shape hands on: the shape's colour and its first
     coordinate. What it reads of the material it reads in the colour stage. Two kinds of place may differ, and each place is
     proved here: one that writes neither colour nor alpha (the mark and the wipe of a stencil), and one that gives the shape
     the very value the constant has (CARRIED).
  2. The other two vertex stages write every value their one colour stage reads.
  3. A draw site (TypedDraw) keeps a copy of the material it was made with. A material changed after that is given to it again
     (setMaterial) before it draws. In 2.0.0 FullScreenBlur's second layer was set on the material alone, and the first was
     drawn twice.
"""
import argparse
import pathlib
import re
import sys

MATERIALS = "runtime/src/render/materials"
GAME = "native/petari/src"
FRAME_LIST = "native/petari/src/Game/Render/FrameList.cpp"
SHAPES = "shape_instances"
# A shape's own hand-on, by the name its number has in a shader's own vertex stage.
HANDED = {**{f"color.{c}": f"v.color0.{c}" for c in "rgba"}, "uv[0].x": "v.uv[0].x", "uv[0].y": "v.uv[0].y", "uv[0].z": "1.0", "uv[0].w": "0.0"}
# The mesh's colour, or white where a mesh has none: a shape always has its own.
OR_WHITE = "(draw_flags&4u)!=0u?v.color0:float4(1.0,1.0,1.0,1.0)"
# A shader whose place gives the shape the constant's own value: the component, the constant, and the two texts of the place, the
# colour's name in both.
CARRIED = {
    "tex_modulate": ("color.a", "material.params.x",
                     r"\b(?:worldImageMaterial|imageMaterial)\(\w+,\w+,static_cast<u8>\((\w+)&0xFFu\)\);", r"\bdrawShape\(quadShape\(\w+,\w+,\w+,{0},",
                     r"rMaterial\.constants\[0\]=alpha/255\.0f;"),
}
REFUSED = "REFUSED: "
# What a vertex stage leaves out though its colour stage's text reads it, with the text that would make it matter: the particles'
# fog, whose kind (row 19 of particle.hlsl's constants) nothing sets.
UNUSED = {("particle_shapes", "fog_eye"): ("native/petari/src/Game/Particle/ParticleResource.cpp", r"constants\[(?:7[2-9]|1[89]\*4)")}
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "defined"}


class Unread(Exception):
    pass


def bare(text):
    """The text without comments and the insides of strings, line for line."""
    def blank(m):
        word = m.group(0)
        return '""' if word[0] == '"' else word if word[0] == "'" else "\n" * word.count("\n") or " "
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'', blank, text, flags=re.S)


def closing(text, at):
    """The place after the bracket that closes the one at `at`."""
    pairs = {"(": ")", "{": "}", "[": "]"}
    left, right, depth = text[at], pairs[text[at]], 0
    for k in range(at, len(text)):
        depth += (text[k] == left) - (text[k] == right)
        if depth == 0:
            return k + 1
    raise Unread(f"an open {left} without its end: {text[at:at + 60]!r}")


def parts(text):
    """The text cut at its outermost commas."""
    out, depth, start = [], 0, 0
    for k, c in enumerate(text):
        depth += (c in "([{") - (c in ")]}")
        if c == "," and depth == 0:
            out.append(text[start:k])
            start = k + 1
    return [p for p in out + [text[start:]] if p]


def tight(text):
    return re.sub(r"\s+", "", text)


# ---- The shaders.

class Shader:
    """One written shader: the numbers its colour stage reads, and what its own vertex stage puts in each."""

    def __init__(self, folder, name, texts=None):
        self.name = name
        self.text = bare(self.whole(folder, name + ".hlsl", texts or {}, set()))
        self.functions = {}
        for m in re.finditer(r"^[ \t]*(?:static\s+|inline\s+)*\w+\s+(\w+)\s*\(([^;{}]*?)\)\s*\{", self.text, re.M):
            if m.group(1) not in KEYWORDS:
                self.functions.setdefault(m.group(1), []).append((m.group(2), self.text[m.end():closing(self.text, m.end() - 1) - 1]))
        self.own_vertex = "NATIVE_OWN_VERTEX 1" in self.text
        self.discards = False
        # Two stages of its own with values of its own between them (fade_pattern): nothing of it goes with another's.
        self.alone = "native_vs" in self.functions and "native_ps" in self.functions
        self.reads = set() if self.alone else self.read()
        self.makes = {} if self.alone or self.own_vertex else self.made()

    @staticmethod
    def whole(folder, file, texts, seen):
        """The file with its own headers in it: not the frame every shader shares."""
        seen.add(file)
        text = texts.get(file)
        if text is None:
            text = (folder / file).read_text(encoding="utf-8")
        def put(m):
            other = m.group(1)
            if other in ("native_material.hlsli", "program.hlsli", "program_lit.hlsli", "nebula_limits.hlsli") or other in seen or not (folder / other).is_file():
                return ""
            return Shader.whole(folder, other, texts, seen)
        return re.sub(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"[^\n]*', put, text, flags=re.M)

    def called(self, first):
        """A function and every one it calls, each with its parameters and its body."""
        seen, left = set(), [first]
        while left:
            name = left.pop()
            if name in seen:
                continue
            seen.add(name)
            for heads, body in self.functions.get(name, []):
                left += [w for w in re.findall(r"\b(\w+)\s*\(", body) if w in self.functions]
                yield heads, body

    def read(self):
        if "material_color" not in self.functions:
            raise Unread(f"{self.name}.hlsl has no material_color")
        out = set()
        for heads, body in self.called("material_color"):
            self.discards |= bool(re.search(r"\bdiscard\b", body))
            for given in re.findall(r"\bNativeVaryings\s+(\w+)", heads):
                for m in re.finditer(r"\b%s\.(color1|color|fog_eye|pos|uv)\b(\s*\[([^\]]*)\])?(?:\.([xyzwrgba]+)\b)?" % given, body):
                    out |= self.numbers(m.group(1), m.group(3), m.group(4))
        return out

    @staticmethod
    def numbers(field, index, swizzle):
        if field == "pos":
            return set()  # the place itself: every vertex stage makes it
        letters = "xyzw" if field in ("uv", "fog_eye") else "rgba"
        chosen = [("xyzw".index(c) if c in "xyzw" else "rgba".index(c)) for c in swizzle] if swizzle else range(3 if field == "fog_eye" else 4)
        if field != "uv":
            return {f"{field}.{letters[c]}" for c in chosen}
        at = re.fullmatch(r"\s*(\d+)u?\s*", index or "")
        return {f"uv[{n}].{letters[c]}" for n in ([int(at.group(1))] if at else range(6)) for c in chosen}

    def made(self):
        if "material_vertex" not in self.functions:
            raise Unread(f"{self.name}.hlsl has no material_vertex")
        heads, body = self.functions["material_vertex"][0]
        given = re.search(r"\bNativeVaryings\s+(\w+)", heads).group(1)
        out = {}
        for m in re.finditer(r"\b%s\.(color1|color|fog_eye|uv)\b(\s*\[([^\]]*)\])?(?:\.([xyzwrgba]+))?\s*([-+*/]?=)\s*([^;]+);" % given, body):
            field, index, swizzle, how, value = m.group(1), m.group(3), m.group(4), m.group(5), tight(m.group(6))
            letters = "xyzw" if field in ("uv", "fog_eye") else "rgba"
            order = ["xyzwrgba".index(c) % 4 for c in swizzle] if swizzle else range(3 if field == "fog_eye" else 4)
            numbers = [n for c in order for n in sorted(self.numbers(field, index, letters[c]))]
            values = self.spread(value, len(numbers)) if how == "=" and (field != "uv" or len(numbers) == len(list(order))) else None
            for k, n in enumerate(numbers):
                out[n] = values[k] if values and n not in out else f"{out.get(n, '')}{how}{value}"
        return out

    @staticmethod
    def spread(value, count):
        """A value's numbers one by one, where its text tells them apart."""
        def width(p):
            m = re.fullmatch(r"([\w.]+(?:\[\d+u?\])?)\.([xyzwrgba]+)", p)
            if m:
                return [f"{m.group(1)}.{c}" for c in m.group(2)]
            if re.fullmatch(r"v\.color[01]|material\.\w+", p):
                return [f"{p}.{c}" for c in "rgba"]
            if re.fullmatch(r"v\.uv\[\d+u?\]", p):
                return [f"{p}.{c}" for c in "xy"]
            return [p]
        if value == OR_WHITE:
            value = "v.color0"
        m = re.fullmatch(r"float[234]\((.*)\)", value)
        flat = [n for p in (parts(m.group(1)) if m else [value]) for n in width(p)]
        return flat if len(flat) == count else [f"({value})"] * count

    def needs(self):
        """The numbers this shader reads that a shape does not hand on, with what its own vertex stage puts there."""
        if self.alone:
            return {"what its own native_vs makes": "all of it"}
        out = {}
        for n in sorted(self.reads):
            own, shape = self.makes.get(n, "0.0"), HANDED.get(n, "0.0")
            if own != shape:
                out[n] = own
        return out


def vertex_writes(shader):
    """The numbers a vertex stage of its own (particle_shapes, glyph_instances) writes: native_vs and what it calls, not the
    material_vertex of the shader it includes."""
    out = set()
    for heads, body in shader.called("native_vs"):
        for given in set(re.findall(r"\bNativeVaryings\s+(\w+)", heads + ";" + body)):
            for m in re.finditer(r"\b%s\.(color1|color|fog_eye|uv)\b(\s*\[([^\]]*)\])?(?:\.([xyzwrgba]+))?\s*=[^=]" % given, body):
                out |= Shader.numbers(m.group(1), m.group(3), m.group(4))
    return out


# ---- The draws.

class Material:
    """What a material holds where it is read: the shaders it may have, whether it writes colour and alpha (1, 0; None: not told)."""

    def __init__(self, shaders=(), color=None, alpha=None):
        self.shaders, self.color, self.alpha = frozenset(shaders), color, alpha

    def with_(self, **changes):
        out = Material(self.shaders, self.color, self.alpha)
        out.__dict__.update(changes)
        return out


class Site:
    """A TypedDraw: the material's name and the copy it took, and whether that material changed since."""

    def __init__(self, name, material, told=None):
        self.name, self.material, self.stale = name, material, False
        self.told = told or name  # the material's name where the site was made


class Function:
    def __init__(self, source, name, heads, start, end):
        self.source, self.name, self.start = source, name, start
        self.heads = [h.strip() for h in parts(heads)]
        self.body = source.text[start:end]

    def given(self, kind):
        """The numbers of the parameters of a kind, with their names."""
        out = {}
        for k, head in enumerate(self.heads):
            m = re.search(r"\b%s\s*(?:const\s*)?[&*]\s*(\w+)\s*(?:=.*)?$" % kind, head)
            if m:
                out[k] = m.group(1)
        return out


class Source:
    """One source of the game, its functions in it wherever they stand (a namespace, a class)."""

    def __init__(self, name, text):
        # Lines of the preprocessor are blank: a macro's braces are no code of the place they stand at.
        text = re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", lambda m: "\n" * m.group(0).count("\n"), bare(text), flags=re.M)
        self.name, self.text, self.functions = name, text, []
        self.scan(0, len(text))

    def scan(self, at, end):
        head = at
        while at < end:
            c = self.text[at]
            if c in ";}":
                head = at + 1
            elif c == "(":
                at = closing(self.text, at)
                continue
            elif c == "{":
                last = closing(self.text, at)
                before = self.text[head:at]
                called = re.search(r"((?:\w+::)*~?\w+)\s*\(", before)
                if called is None:
                    if re.search(r"\b(?:namespace|struct|class|union|extern)\b", before) and "=" not in before:
                        self.scan(at + 1, last - 1)
                    at = last
                    if "=" not in before:
                        head = at
                    continue
                after = closing(self.text, head + called.end() - 1)
                tail = self.text[after:at]
                if re.match(r"[^{]*:(?!:)", tail) and re.search(r"[\w>]\s*$", tail) and not re.search(r"\)\s*(?:const|override|noexcept)\s*$", tail):
                    at = last  # a member's first value in braces
                    continue
                self.functions.append(Function(self, called.group(1).split("::")[-1], self.text[head + called.end():after - 1], at + 1, last - 1))
                at = head = last
                continue
            at += 1

    def line(self, at):
        return self.text.count("\n", 0, at) + 1


class Game:
    # What a site does without its material.
    QUIET = {"setMaterial", "setForm", "setWorld", "setEye", "setSource", "setNormalsScaled", "setReach", "setPart", "setFlags", "setModelJoints"}
    LIBRARY = ("Game/Render/TypedDraw.cpp", "Game/Util/DirectDraw.cpp")
    WATCH = re.compile(
        r"\bSiteMaterial\s*&?\s*(?P<made>\w+)\s*(?P<value>=\s*[^;]+)?;"
        r"|\bTypedDraw\s+(?P<site>\w+)\s*(?:=\s*(?P<maker>[\w:]+)\s*)?\((?P<args>[^;]*)\)\s*;"
        r"|(?<![\w.>])(?P<object>\w+)(?:\.|->)(?P<call>\w+)\b(?P<rest>[^;{}]*)"
        r"|(?<![\w.>])(?P<function>(?:\w+::)*\w+)\s*\(")

    def __init__(self, texts, shaders):
        self.sources = [once(Source, name, text) for name, text in sorted(texts.items())]
        self.shaders = shaders
        self.faults, self.places, self.reached = [], [], set()
        self.named = {}
        for source in self.sources:
            for f in source.functions:
                if f.given("SiteMaterial") or f.given("TypedDraw"):
                    self.named.setdefault(f.name, []).append(f)

    def run(self):
        for source in self.sources:
            for f in source.functions:
                self.follow(f, {n: Material({"?"}) for n in f.given("SiteMaterial").values()}, {}, None, 0)
        # Every shape drawn in the sources was read with the shader it has.
        for source in self.sources:
            if source.name.endswith(self.LIBRARY):
                continue
            for m in re.finditer(r"(?:\.|->)drawShapes?\s*\(|\bTDDraw::draw\w+\s*\(", source.text):
                if (source.name, m.start()) not in self.reached:
                    self.fault(source, m.start(), "a shape is drawn, and this check cannot tell with which shader")

    def fault(self, source, at, text):
        told = f"{source.name}:{source.line(at)}: {text}"
        if told not in self.faults:
            self.faults.append(told)

    def definition(self, caller, name, count):
        """The function a call means: this source's own before another's, the one that takes as many values, and of several forms
        under one name one that is not the caller."""
        source = caller.source
        found = self.named.get(name, [])
        found = [f for f in found if f.source is source] or found
        found = [f for f in found if f is not caller] or found
        fits = [f for f in found if len(f.heads) == count] or [f for f in found if len(f.heads) > count and "=" in f.heads[count]]
        return fits[0] if fits and all(f.source is fits[0].source for f in fits) else None

    @staticmethod
    def twice(body):
        """The text's stretches with each loop's inside twice: what one turn leaves is there at the next."""
        loops = []
        for m in re.finditer(r"\b(?:for|while)\s*\(", body):
            inside = closing(body, m.end() - 1)
            brace = re.match(r"\s*\{", body[inside:])
            if brace:
                loops.append((inside + brace.end(), closing(body, inside + brace.end() - 1)))
        out, at = [], 0
        for start, end in sorted(loops, key=lambda r: (r[0], -r[1])):
            if start >= at:
                out += [(at, end), (start, end)]
                at = end
        return out + [(at, len(body))]

    def follow(self, f, materials, sites, told, depth):
        """Runs through a function's text with the materials and sites it was given, by its own names. `told`: the call outside this
        function whose place stands for what it draws (none: its own places). Leaves the two as they are at the end."""
        source, body = f.source, f.body
        level = [0]
        for c in body:
            level.append(level[-1] + (c == "{") - (c == "}"))
        born = {name: 0 for name in materials}

        def change(name, at, **new):
            old = materials[name]
            if level[at] > born.get(name, 0):  # in one branch only: what it was may be drawn too
                if "shaders" in new:
                    new["shaders"] = new["shaders"] | (old.shaders - {"?"} if new["shaders"] != {"?"} else old.shaders)
                for which in ("color", "alpha"):
                    if which in new and new[which] != getattr(old, which) and old.shaders:
                        new[which] = None
            materials[name] = old.with_(**new)
            for site in sites.values():
                if site.name == name:
                    site.stale = True

        def known(text, make=False):
            word = re.sub(r"^\s*[&*]?\s*(?:this->)?", "", text).strip()
            if word in materials:
                return word
            if make and re.fullmatch(r"\w+", word):
                materials[word] = Material({"?"})
                return word
            return None

        def stale(name, at):
            where, here = told or (f, at)
            self.fault(where.source, where.start + here, f"a site draws with its material as it was: {sites[name].told} was changed after the site took it (setMaterial)")

        for first, last in self.twice(body):
            at = first
            while True:
                m = self.WATCH.search(body, at, last)
                if m is None:
                    break
                here = m.start()
                at = m.end()
                if m.group("made"):
                    other = known(m.group("value").lstrip("= ")) if m.group("value") else None
                    materials[m.group("made")] = materials[other] if other else Material({"?"} if m.group("value") else ())
                    born[m.group("made")] = level[here]
                elif m.group("site"):
                    values = parts(m.group("args"))
                    name = known(values[0], True) if values and not (m.group("maker") or "").endswith("eyeSpace") or len(values) > 1 else None
                    sites[m.group("site")] = Site(name, materials[name] if name else Material({"?"}))
                elif m.group("object") and m.group("object") in sites:
                    name, call = m.group("object"), m.group("call")
                    at = m.end("call")
                    if call == "setMaterial":
                        open_at = body.index("(", at)
                        given = known(body[open_at + 1:closing(body, open_at) - 1], True)
                        sites[name] = Site(given, materials[given] if given else Material({"?"}))
                    elif call == "setForm":
                        sites[name] = Site(None, Material({"?"}))
                    elif call not in self.QUIET:
                        if sites[name].stale:
                            stale(name, here)
                        if call in ("drawShape", "drawShapes"):
                            self.shape(f, here + len(name), sites[name], told)
                elif m.group("object"):
                    name, call = m.group("object"), m.group("call")
                    at = m.end("call")
                    if name not in materials:
                        continue
                    rest = tight(m.group("rest"))
                    if call in ("init", "setShader"):
                        shaders = frozenset(n.lower() for n in re.findall(r"\bNEBULA_SHADER_(\w+)", m.group("rest"))) or frozenset({"?"})
                        change(name, here, shaders=shaders, **({"color": 1, "alpha": 1} if call == "init" else {}))
                    elif call.startswith("set"):
                        change(name, here)
                    elif re.match(r"(?:[.\[][^=]*)?(?<![=!<>])[-+*/|&]?=(?!=)|\.(?:clear|ensure)\(", rest) or call in ("clear", "ensure"):
                        write = re.match(r"\.(color|alpha)_write=(.*)", rest) if call == "mState" else None
                        change(name, here, **({write.group(1): int(write.group(2)) if write.group(2) in ("0", "1") else None} if write else {}))
                else:
                    word = m.group("function").split("::")[-1]
                    if word in KEYWORDS:
                        continue
                    values = parts(body[m.end():closing(body, m.end() - 1) - 1])
                    drawn = re.match(r"TDDraw::draw\w+$", m.group("function"))
                    if word == "setupNative" and values and known(values[0]):
                        shader = {"0": "vertex_color", "1": "dd_texture", "2": "dd_texture_color"}.get(tight(values[1]), "?")
                        change(known(values[0]), here, shaders=frozenset({shader}), color=1, alpha=1)
                        continue
                    called = self.definition(f, word, len(values)) if depth < 6 else None
                    if called is None:
                        for value in values:
                            name = known(value)
                            if name and word in self.named:
                                change(name, here, shaders=frozenset({"?"}))
                            if value.strip() in sites and sites[value.strip()].stale:
                                stale(value.strip(), here)
                        continue
                    their_materials, their_sites, back = {}, {}, {}
                    for k, theirs in called.given("SiteMaterial").items():
                        name = known(values[k]) if k < len(values) else None
                        their_materials[theirs] = materials[name] if name else Material({"?"})
                        if name:
                            back[theirs] = name
                    alias = {name: theirs for theirs, name in back.items()}
                    for k, theirs in called.given("TypedDraw").items():
                        site = sites.get(values[k].strip()) if k < len(values) else None
                        if site is not None:
                            their_sites[theirs] = Site(alias.get(site.name, ("outside", site.name)), site.material, site.told)
                            their_sites[theirs].stale = site.stale
                    place = told or (f, here)
                    before = dict(their_materials)
                    self.follow(called, their_materials, their_sites, place, depth + 1)
                    for theirs, name in back.items():
                        if their_materials[theirs] is not before[theirs] and "const" not in called.heads[[k for k, n in called.given("SiteMaterial").items() if n == theirs][0]]:
                            change(name, here, **{k: v for k, v in their_materials[theirs].__dict__.items()})
                    for k, theirs in called.given("TypedDraw").items():
                        name = values[k].strip() if k < len(values) else ""
                        if name in sites:
                            site = their_sites[theirs]
                            sites[name].name = back.get(site.name, site.name[1] if isinstance(site.name, tuple) else site.name)
                            sites[name].material, sites[name].stale, sites[name].told = site.material, site.stale, sites[name].name
                    if drawn and any(v.strip() in sites for v in values) and "?" not in next(sites[v.strip()] for v in values if v.strip() in sites).material.shaders:
                        self.reached.add((source.name, f.start + here))

    def shape(self, f, at, site, told):
        """A shape drawn through a site, `at`: its call's own place."""
        shaders = site.material.shaders
        if not shaders or "?" in shaders:
            return  # a function that is given its material: read where it is called, or nowhere (run)
        self.reached.add((f.source.name, f.start + at))
        where, here = told or (f, at)
        self.reached.add((where.source.name, where.start + here))
        for name in sorted(shaders):
            verdict = self.verdict(name, site.material, where, where.start + here)
            place = (name, where.source.name, where.source.line(where.start + here), verdict)
            if place in self.places:
                continue
            self.places.append(place)
            if verdict.startswith(REFUSED):
                self.fault(where.source, where.start + here, f"{name}.hlsl is drawn as a shape: {verdict[len(REFUSED):]}")

    def verdict(self, name, material, f, at):
        shader = self.shaders.get(name)
        if shader is None:
            return REFUSED + "there is no such shader"
        needs = shader.needs()
        if not needs:
            return "takes only what a shape hands on"
        if material.color == 0 and material.alpha == 0 and not shader.discards:
            return "writes neither colour nor alpha here"
        if name in CARRIED:
            number, constant, given, shape, helper = CARRIED[name]
            text = tight(f.body)
            m = re.search(given, text)
            if needs == {number: constant} and m and re.search(shape.format(m.group(1)), text) and re.search(helper, tight(f.source.text)):
                return f"the shape's colour carries {constant}"
        told = ", ".join(f"{n} (its own vertex stage puts {v} there)" for n, v in needs.items())
        return f"{REFUSED}its colour stage reads {told}, which a shape does not hand on; read the constant in material_color"


READ = {}


def once(make, *what):
    """What `make` gives for a file of the tree, made the first time only (the check's own checks read the tree many times)."""
    if (make, what) not in READ:
        READ[make, what] = make(*what)
    return READ[make, what]


def draws_of(root):
    """The game's sources that draw with a site or set a material, and the one that makes the pipelines, by name."""
    texts = {p.relative_to(root).as_posix(): p.read_text(encoding="utf-8") for p in (root / GAME).rglob("*.cpp")}
    return {n: t for n, t in texts.items() if "TypedDraw" in t or "SiteMaterial" in t or n == FRAME_LIST}


def pairs(text):
    """The other vertex stages and the one colour stage each has, as FrameList makes their pipelines."""
    out, shapes = {}, 0
    for m in re.finditer(r"\binstancePipeline\s*\(\s*NEBULA_SHADER_(\w+)\s*,\s*(\w+)", bare(text)):
        vertex, pixel = m.group(1).lower(), m.group(2)
        if vertex == SHAPES:
            shapes += 1
        elif pixel.startswith("NEBULA_SHADER_"):
            out[vertex] = pixel[len("NEBULA_SHADER_"):].lower()
        else:
            raise Unread(f"{vertex} is drawn with a colour stage this check does not know ({pixel})")
    if shapes != 1 or not out:
        raise Unread("FrameList.cpp makes its instanced pipelines in another way than this check reads")
    return out


def check(root, shader_texts=None, game_texts=None):
    """The faults, the shaders and the places. `shader_texts` and `game_texts`: files in place of the tree's (the tests'); with "*" in
    `game_texts` those sources alone."""
    root = pathlib.Path(root)
    folder = root / MATERIALS
    names = sorted(p.stem for p in folder.glob("*.hlsl"))
    shaders = {n: Shader(folder, n, shader_texts) if shader_texts else once(Shader, folder, n) for n in names if n != SHAPES}
    game_texts = dict(game_texts or {})
    whole = "*" not in game_texts
    texts = dict(once(draws_of, root)) if whole else {}
    game_texts.pop("*", None)
    texts.update(game_texts)
    game = Game(texts, shaders)
    game.run()
    faults = game.faults
    if whole:
        for vertex, pixel in pairs(texts.get(FRAME_LIST, "")).items():
            missing = shaders[pixel].reads - vertex_writes(shaders[vertex])
            for (stage, field), (file, used) in UNUSED.items():
                if stage == vertex and file in texts and not re.search(used, tight(bare(texts[file]))):
                    missing = {n for n in missing if not n.startswith(field)}
            if missing:
                faults.append(f"{MATERIALS}/{vertex}.hlsl does not write {', '.join(sorted(missing))}, which {pixel}.hlsl reads")
    return faults, shaders, game.places


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parents[1]))
    parser.add_argument("--table", action="store_true")
    args = parser.parse_args()
    try:
        faults, shaders, places = check(args.root)
        if not places:
            raise Unread("no shape is drawn anywhere: this check reads the game's sources wrongly")
    except (Unread, OSError) as error:
        print(f"check_vertex_stages: {error}")
        return 2
    if args.table:
        for name, shader in shaders.items():
            if shader.own_vertex:
                print(f"{name}\ta vertex stage")
                continue
            needs = shader.needs()
            print(f"{name}\t{', '.join(f'{n} = {v}' for n, v in needs.items()) or 'nothing'}")
            for _, file, line, verdict in sorted(p for p in places if p[0] == name):
                print(f"\t{file}:{line}\t{verdict}")
    for fault in faults:
        print(fault)
    print(f"check_vertex_stages: {len(shaders)} shaders, {len(places)} places that draw shapes, {len(faults)} faults")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
