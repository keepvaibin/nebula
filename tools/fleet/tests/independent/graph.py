"""graph.py: what a configured build really reads, from ninja's own files (build.ninja and a copy of .ninja_deps) and CTest's lists.

Reading only: no ninja is started, so no version of it can rewrite another's log. Independent of tools/fleet/route.py on purpose: the two are
compared with each other (selection_audit.py), so neither may read the other's answer."""
import collections
import pathlib
import re
import struct

ESCAPED = re.compile(r"\$(\n\s*|[ :$|])")


def _tokens(text):
    """Ninja's path list: spaces part paths, `$ ` `$:` `$$` are a space, a colon, a dollar."""
    out, word, i = [], "", 0
    while i < len(text):
        c = text[i]
        if c == "$" and i + 1 < len(text):
            word += text[i + 1]
            i += 2
            continue
        if c == " ":
            if word:
                out.append(word)
            word = ""
        else:
            word += c
        i += 1
    if word:
        out.append(word)
    return out


class Edge:
    __slots__ = ("outs", "ins", "order_only", "rule", "command", "tells")

    def __init__(self, outs, ins, order_only, rule):
        self.outs, self.ins, self.order_only, self.rule, self.command = outs, ins, order_only, rule, ""
        self.tells = False       # its program writes a list of what it read (a depfile, or the compiler's own list)


def read_ninja(path):
    """Every build statement of one build.ninja. A `$`-ended line goes on in the next."""
    text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace").replace("$\r\n", "").replace("$\n", "")
    edges, edge = [], None
    for line in text.splitlines():
        if line.startswith("build "):
            # The first colon that is neither escaped nor a drive's (`D$:` is how CMake writes one).
            m = re.match(r"build ((?:[^:$]|\$.)*): (\S+) ?(.*)$", line)
            if not m:
                raise ValueError("a build line of %s cannot be read: %s" % (path, line[:200]))
            outs, rule, ins = m.groups()
            order = ins.split(" || ", 1) if " || " in ins else (ins[3:] and ["", ins[3:]] if ins.startswith("|| ") else [ins, ""])
            edge = Edge([t for t in _tokens(outs) if t != "|"], [t for t in _tokens(order[0]) if t != "|"], _tokens(order[1]), rule)
            edges.append(edge)
        elif edge is not None and line.startswith("  COMMAND = "):
            edge.command = re.sub(r"\$(.)", r"\1", line[len("  COMMAND = "):])
        elif edge is not None and re.match(r"  (depfile|DEP_FILE) = \S|  deps = ", line):
            edge.tells = True
        elif not line.startswith(" "):
            edge = None
    return edges


def read_deps(path):
    """{output: [the files its compiler said it read]} of a .ninja_deps (version 3 and 4). The last record of an output counts."""
    data = pathlib.Path(path).read_bytes()
    if not data.startswith(b"# ninjadeps\n"):
        raise ValueError("%s is no ninja dependency log" % path)
    at = len(b"# ninjadeps\n")
    version = struct.unpack_from("<i", data, at)[0]
    if version not in (3, 4):
        raise ValueError("%s: version %d" % (path, version))
    at += 4
    names, out = [], {}
    while at + 4 <= len(data):
        head = struct.unpack_from("<I", data, at)[0]
        at += 4
        size = head & 0x7FFFFFFF
        if at + size > len(data):
            break      # a record cut short at the end: ninja drops it too
        body = data[at:at + size]
        at += size
        if head >> 31:
            ids = struct.unpack("<%di" % (size // 4), body)
            out[ids[0]] = ids[(3 if version == 4 else 2):]
        else:
            names.append(body[:-4].rstrip(b"\0").decode("utf-8", "replace"))
    return {names[k]: [names[i] for i in v] for k, v in out.items()}


def slashes(path):
    return path.replace("\\", "/")


class Graph:
    """The files of one source tree as one build folder uses them."""

    def __init__(self, ninja, deps, source, build):
        self.source, self.build = slashes(str(source)).rstrip("/") + "/", slashes(str(build)).rstrip("/") + "/"
        self.edges = read_ninja(ninja)
        rules = pathlib.Path(ninja).with_name("rules.ninja")      # CMake keeps the rules apart: a compiler's `deps = msvc` is there
        if not rules.is_file():
            raise ValueError("%s: copy CMakeFiles/rules.ninja beside it" % ninja)
        telling = set()
        for block in re.split(r"^(?=rule )", rules.read_text(encoding="utf-8", errors="replace"), flags=re.M):
            if re.search(r"^  (deps|depfile) = ", block, re.M):
                telling.add(block.split()[1])
        for e in self.edges:
            e.tells = e.tells or e.rule in telling
        self.readers = collections.defaultdict(set)       # file -> the edges that read it
        for i, e in enumerate(self.edges):
            for p in e.ins:
                self.readers[self.key(p)].add(i)
        self.maker = {self.key(o): i for i, e in enumerate(self.edges) for o in e.outs}
        self.logged = read_deps(deps) if deps and pathlib.Path(deps).is_file() else {}
        for out, reads in self.logged.items():
            i = self.maker.get(self.key(out))
            for p in reads if i is not None else ():
                self.readers[self.key(p)].add(i)

        told = {self.key(o) for o in self.logged}
        self.silent = [e for e in self.edges if e.tells and not any(self.key(o) in told for o in e.outs)]     # never built here

    def key(self, path):
        """One name for one file: its path under the build folder, or the whole path, in small letters (Windows)."""
        p = slashes(path)
        if not re.match(r"^([A-Za-z]:)?/", p):
            p = self.build + p
        parts = []
        for part in p.split("/"):
            if part == "..":
                parts.pop()
            elif part != ".":
                parts.append(part)
        return "/".join(parts).lower()

    def of_source(self, rel):
        return self.key(self.source + rel)

    def reached(self, rel):
        """Every output (its key) that a change of the source file `rel` makes ninja build again."""
        seen, todo = set(), [self.of_source(rel)]
        while todo:
            for i in self.readers.get(todo.pop(), ()):
                for out in self.edges[i].outs:
                    k = self.key(out)
                    if k not in seen:
                        seen.add(k)
                        todo.append(k)
        return seen


def read_ctest(path):
    """[(test's name, its command and properties)] of CTestTestfile.cmake text."""
    text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
    tests = {}
    for m in re.finditer(r"^add_test\((\[=\[|\")?([^\]\"\s]+)(?:\]=\]|\")?\s+(.*)\)$", text, re.M):
        tests[m.group(2)] = m.group(3)
    for m in re.finditer(r"^set_tests_properties\((\[=\[|\")?([^\]\"\s]+)(?:\]=\]|\")?\s+PROPERTIES\s+(.*)\)$", text, re.M):
        if m.group(2) in tests:
            tests[m.group(2)] += " " + m.group(3).split("_BACKTRACE_TRIPLES")[0]
    return tests
