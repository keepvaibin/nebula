#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""No shader reads or writes past the end of a vector or an array of a known length.

    spirv_index_check.py [--remove] <file>...

A file is utility_spirv_data.h (tools/dev/utility_spirv.cpp), programs_spirv.bin (tools/dev/compile_programs.py) or one
module (.spv); --remove takes a refused file away, so that the next build makes it again. Every index of theirs into a vector or an array whose length the module names has to be seen to lie in it:
a constant, or a value whose range follows from the module itself (min, clamp, &, %, a loop's own bound, a work group's
size). A shader that takes an index from outside bounds it, min(index, last), and an index one less than a value starts
from a value of one at least. Both sides of HLSL's ?: are worked out, so a condition there bounds nothing.

Why: such a read is memory the shader does not own. Desktop drivers answer it with some number; a phone's GPU may stop
there, and the device is lost (reports 82 and 83: game_bloom.hlsl read c[channel - 1] for channel 0, behind a ?:).

The builds run it on every program as it is compiled (compile_programs.py) and on the utility shaders' file. The tool that
writes that file holds the shaders' text itself, and a build for a phone is given it ready made: one made before a mend
writes the shader as it was. The ray tracer's shaders are not looked at: they index by relations this cannot follow.
"""
import os
import re
import struct
import sys

WORD = 1 << 32
UNKNOWN = (-(1 << 31), WORD - 1)
VECTOR, MATRIX, ARRAY, STRUCT, POINTER = 23, 24, 28, 30, 32
FUNCTION, PRIVATE, INPUT = 7, 6, 1
GROUP_ID, LOCAL_ID, GLOBAL_ID, LOCAL_INDEX = 26, 27, 28, 29
# Comparisons, as (what holds for the left side when true, when false); the right side takes the mirrored ones.
LESS = {176: ("<", ">="), 177: ("<", ">="), 178: ("<=", ">"), 179: ("<=", ">"), 172: (">", "<="), 173: (">", "<="),
        174: (">=", "<"), 175: (">=", "<"), 170: ("==", None), 171: (None, "==")}
MIRROR = {"<": ">", ">": "<", "<=": ">=", ">=": "<=", "==": "==", None: None}


class Module:
    def __init__(self, data):
        words = struct.unpack("<%dI" % (len(data) // 4), data)
        if words[0] != 0x07230203:
            raise ValueError("not a SPIR-V module")
        self.types, self.constants, self.parts, self.builtin, self.names, self.made = {}, {}, {}, {}, {}, {}
        self.kind = {}  # a value's type
        self.group = (1, 1, 1)
        self.home = {}  # a value's block
        self.stores, self.blocks, self.follows, self.sites, self.lost = {}, {}, {}, [], set()
        at, block, entry = 5, None, None
        while at < len(words):
            count, op = words[at] >> 16, words[at] & 0xFFFF
            a = words[at + 1:at + count]
            at += count
            if op == 5:
                self.names[a[0]] = struct.pack("<%dI" % len(a[1:]), *a[1:]).split(b"\0")[0].decode("utf-8", "replace")
            elif op == 16 and a[1] == 17:
                self.group = a[2:5]
            elif op == 71 and a[1] == 11:
                self.builtin[a[0]] = a[2]
            elif 19 <= op <= 39:
                self.types[a[0]] = (op, a[1:])
            elif op == 43:
                self.constants[a[1]], self.kind[a[1]] = a[2], a[0]
            elif op == 46:
                self.constants[a[1]], self.kind[a[1]] = 0, a[0]
            elif op == 44:
                self.parts[a[1]], self.kind[a[1]] = a[2:], a[0]
            elif op == 54:
                entry = None
            elif op == 248:
                block = a[0]
                self.blocks[block] = None
                entry = block if entry is None else entry
                self.follows.setdefault(block, set())
                self.root = entry
            elif op in (249, 250, 251):
                to = (a[0],) if op == 249 else a[1:3] if op == 250 else (a[1],) + tuple(a[3::2])
                self.blocks[block] = (op, a, entry)
                for t in to:
                    self.follows.setdefault(t, set()).add(block)
            elif op in (252, 253, 254, 255, 4416):
                self.blocks[block] = (op, a, entry)
            elif op == 62:
                self.stores.setdefault(self.root_of(a[0])[0], []).append((a[0], a[1], block))
            elif op in (246, 247, 3, 6, 72, 15, 17, 11, 14, 8, 63, 99, 224, 225, 317):
                pass
            elif op == 57:  # a call may write what it is given a pointer to
                self.made[a[1]], self.kind[a[1]] = (op, a), a[0]
                self.lost.update(self.root_of(x)[0] for x in a[3:])
            elif len(a) >= 2 and (op >= 41 or op == 12):
                self.made[a[1]], self.kind[a[1]], self.home[a[1]] = (op, a), a[0], block
                if op in (65, 66):
                    self.chain(a, block)
                elif op in (77, 78):
                    self.site(a[3 if op == 77 else 4], self.types[self.kind[a[2]]][1][1], block, a[2])
        self.above = None

    def root_of(self, pointer):
        """The variable a pointer goes into and its indices."""
        op, a = self.made.get(pointer, (0, ()))
        return (a[2], a[3:]) if op in (65, 66) else (pointer, ())

    def site(self, index, length, block, base):
        self.sites.append((index, length, block, self.names.get(base) or "%%%d" % base))

    def chain(self, a, block):
        op, t = self.types[self.kind[a[2]]]
        t = t[1]
        for index in a[3:]:
            op, inner = self.types[t]
            if op == STRUCT:
                t = inner[self.constants[index]]
                continue
            if op in (VECTOR, MATRIX):
                self.site(index, inner[1], block, a[2])
            elif op == ARRAY and inner[1] in self.constants:
                self.site(index, self.constants[inner[1]], block, a[2])
            t = inner[0]

    def dominators(self):
        """Every block's nearest block that all ways to it go through."""
        order, seen = [], set()
        for root in {b[2] for b in self.blocks.values() if b}:
            stack = [(root, False)]
            while stack:
                block, done = stack.pop()
                if done:
                    order.append(block)
                elif block not in seen:
                    seen.add(block)
                    stack.append((block, True))
                    end = self.blocks[block]
                    to = () if end[0] not in (249, 250, 251) else end[1][:1] if end[0] == 249 else end[1][1:3] if end[0] == 250 else (end[1][1],) + tuple(end[1][3::2])
                    stack.extend((t, False) for t in to)
        order.reverse()
        rank = {b: i for i, b in enumerate(order)}
        above = {}
        changed = True
        while changed:
            changed = False
            for block in order:
                ways = [p for p in self.follows[block] if p in rank and (p in above or self.blocks[p][2] == p)]
                if self.blocks[block][2] == block or not ways:
                    continue
                best = ways[0]
                for other in ways[1:]:
                    while best != other:
                        if rank[best] > rank[other]:
                            best = above[best]
                        else:
                            other = above[other]
                if above.get(block) != best:
                    above[block], changed = best, True
        self.above = above

    def known(self, value, block, depth=0, seen=()):
        """What the branches before a block say about a value there: its range."""
        low, high = UNKNOWN
        while block in self.above:
            before = self.above[block]
            end = self.blocks[before]
            if end[0] == 250 and end[1][1] != end[1][2] and block in end[1][1:3] and self.follows[block] == {before}:
                facts = [(end[1][0], block == end[1][1])]
                while facts:
                    fact, true = facts.pop()
                    op, a = self.made.get(fact, (0, ()))
                    if (op, true) in ((167, True), (166, False)):  # both of && when true, both of || when false
                        facts += [(a[2], true), (a[3], true)]
                    elif op == 168:
                        facts.append((a[2], not true))
                    elif op in LESS and value in a[2:4]:
                        said = LESS[op][0 if true else 1]
                        other = a[3] if value == a[2] else a[2]
                        said = said if value == a[2] else MIRROR[said]
                        lo, hi = self.range(other, None, before, depth, seen)
                        if said in ("<", "<=", "=="):
                            high = min(high, hi - (said == "<"))
                            if op in (176, 178, 172, 174):
                                low = max(low, 0)
                        if said in (">", ">=", "=="):
                            low = max(low, lo + (said == ">"))
            block = before
        return low, high

    def range(self, value, part, block, depth=0, seen=()):
        """The least and the most a whole number can be where a block uses it; `part`: of a vector, that component."""
        if value in self.constants:
            c = self.constants[value]
            return (c, c)
        if value in self.parts:
            return self.range(self.parts[value][part], None, block)
        if depth > 24 or (value, part) in seen or value not in self.made:
            return UNKNOWN
        low, high = self.worked_out(value, part, block, depth + 1, seen + ((value, part),))
        if part is None:
            lo, hi = self.known(value, block, depth + 1, seen + ((value, part),))
            low, high = max(low, lo), min(high, hi)
        return (low, high) if UNKNOWN[0] <= low <= high <= UNKNOWN[1] else UNKNOWN

    def worked_out(self, value, part, block, depth, seen):
        op, a = self.made[value]
        home = self.home.get(value, block)
        of = lambda x: self.range(x, part, home, depth, seen)  # noqa: E731
        signed = lambda r: tuple(v - WORD if r[0] >= 1 << 31 else v for v in r)  # noqa: E731  (x + 0xFFFFFFFF is x - 1)
        if op in (128, 130, 132):
            x, y = signed(of(a[2])), signed(of(a[3]))
            if UNKNOWN in (x, y):
                return self.in_group(value, part)
            ends = [x[0] + y[0], x[1] + y[1]] if op == 128 else [x[0] - y[1], x[1] - y[0]] if op == 130 else [i * j for i in x for j in y]
            return min(ends), max(ends)
        if op in (134, 137, 139, 135, 138, 194, 195, 196):
            x, y = of(a[2]), of(a[3])
            if y[0] != y[1] or y[0] <= 0 and op < 194 or y[0] < 0 or y[0] > 1 << 31:
                return UNKNOWN
            by = y[0] if op < 194 else 1 << min(y[0], 31)
            if op == 137 and x[0] < 0:
                x = (0, WORD - 1)
            if op in (137, 139, 138):
                return (0, min(x[1], by - 1)) if x[0] >= 0 or op != 138 else (1 - by, by - 1)
            if op == 196:
                return (x[0] * by, x[1] * by) if x != UNKNOWN else UNKNOWN
            if x[0] < 0:
                return (0, (WORD - 1) // by) if op in (134, 194) else UNKNOWN
            return x[0] // by, x[1] // by
        if op == 199:
            tops = [r[1] for r in (of(a[2]), of(a[3])) if r[0] >= 0]
            return (0, min(tops)) if tops else (0, WORD - 1)
        if op in (197, 198):
            x, y = of(a[2]), of(a[3])
            return (0, (1 << max(x[1], y[1]).bit_length()) - 1) if x[0] >= 0 and y[0] >= 0 else UNKNOWN
        if op == 169:
            x, y = of(a[3]), of(a[4])
            return min(x[0], y[0]), max(x[1], y[1])
        if op in (124, 128, 83, 400):
            return of(a[2])
        if op == 12:
            if a[3] in (38, 39):
                x, y = of(a[4]), of(a[5])
                return min(x[0], y[0]) if a[3] == 39 else (0 if min(x[0], y[0]) < 0 else min(x[0], y[0])), min(x[1], y[1])
            if a[3] in (41, 42):
                x, y = of(a[4]), of(a[5])
                return max(x[0], y[0]), max(x[1], y[1])
            if a[3] in (44, 45):
                x, lo, hi = of(a[4]), of(a[5]), of(a[6])
                return max(min(x[0], hi[0]), lo[0]), max(min(x[1], hi[1]), lo[1])
            return UNKNOWN
        if op == 245:
            ways = [(a[i], a[i + 1]) for i in range(2, len(a), 2)]
            start = [w for w in ways if not self.steps_up(w[0], value)]
            if len(start) < len(ways):  # a loop's counter: never below its start, and what the loop's test says of it
                return min(self.range(v, part, b, depth, seen)[0] for v, b in start), UNKNOWN[1]
            ends = [self.range(v, part, b, depth, seen) for v, b in ways]
            return min(e[0] for e in ends), max(e[1] for e in ends)
        if op == 80:
            at = 0
            for x in a[2:]:  # scalars and shorter vectors in a row
                kind, inner = self.types[self.kind[x]]
                size = inner[1] if kind == VECTOR else 1
                if part is not None and part < at + size:
                    return self.range(x, part - at if kind == VECTOR else None, home, depth, seen)
                at += size
            return UNKNOWN
        if op == 79:
            pick, first = a[4 + part], self.types[self.kind[a[2]]][1][1]
            return self.range(a[2] if pick < first else a[3], pick if pick < first else pick - first, home, depth, seen)
        if op == 81 and len(a) == 4 and self.types[self.kind[a[2]]][0] == VECTOR:
            return self.range(a[2], a[3], home, depth, seen)
        if op == 61:
            return self.loaded(a[2], part, depth, seen)
        return UNKNOWN

    def in_group(self, value, part):
        """The place in the work group written as the thread's place less the group's: id - group * size + a number."""
        terms, number = self.sum_of(value, part)
        ids = {k: n for k, n in terms.items() if n}
        for axis, size in enumerate(self.group):
            if ids == {(GLOBAL_ID, axis): 1, (GROUP_ID, axis): -size}:
                return number, number + size - 1
        return UNKNOWN

    def sum_of(self, value, part, depth=0):
        """A value as a sum: how often each input is in it, and a number. What is not such a sum counts as itself."""
        itself = {("value", value, part): 1}, 0
        if value in self.constants or value in self.parts:
            c = self.constants[self.parts[value][part] if value in self.parts else value]
            return {}, c - WORD if c >= 1 << 31 else c
        op, a = self.made.get(value, (0, ()))
        if depth > 12:
            return itself
        if op in (128, 130, 132):
            (x, n), (y, m) = self.sum_of(a[2], part, depth + 1), self.sum_of(a[3], part, depth + 1)
            if op == 132:
                if x and y:
                    return itself
                terms, by = (y, n) if not x else (x, m)
                return {k: v * by for k, v in terms.items()}, n * m
            sign = 1 if op == 128 else -1
            return {k: x.get(k, 0) + sign * y.get(k, 0) for k in {**x, **y}}, n + sign * m
        if op == 124:
            return self.sum_of(a[2], part, depth + 1)
        if op == 79 and part is not None:
            first = self.types[self.kind[a[2]]][1][1]
            pick = a[4 + part]
            return self.sum_of(a[2] if pick < first else a[3], pick if pick < first else pick - first, depth + 1)
        if op == 81 and len(a) == 4:
            return self.sum_of(a[2], a[3], depth + 1)
        if op == 61:
            variable, path = self.root_of(a[2])
            axis = self.constants.get(path[0]) if len(path) == 1 else part if not path else None
            if axis is not None and self.builtin.get(variable) in (GROUP_ID, GLOBAL_ID):
                return {(self.builtin[variable], axis): 1}, 0
            stored = self.stores.get(variable, ())
            if axis is not None and len(stored) == 1 and stored[0][0] == variable and self.own(variable):
                return self.sum_of(stored[0][1], axis, depth + 1)
        return itself

    def own(self, variable):
        """Whether only the shader's own stores write a variable."""
        op, a = self.made.get(variable, (0, ()))
        return op == 59 and a[2] in (FUNCTION, PRIVATE) and len(a) == 3 and variable not in self.lost

    def steps_up(self, value, counter):
        op, a = self.made.get(value, (0, ()))
        if op != 128 or counter not in a[2:4]:
            return False
        step = self.constants.get(a[3] if a[2] == counter else a[2], 0)
        return 0 < step < 1 << 16

    def loaded(self, pointer, part, depth, seen):
        """What a variable of the shader's own can hold: whatever is stored to it anywhere."""
        variable, path = self.root_of(pointer)
        op, a = self.made.get(variable, (0, ()))
        if op != 59:
            return UNKNOWN
        if a[2] == INPUT:
            if path and path[0] not in self.constants:
                return UNKNOWN
            if self.builtin.get(variable) == LOCAL_INDEX:
                return 0, self.group[0] * self.group[1] * self.group[2] - 1
            if self.builtin.get(variable) == LOCAL_ID:
                return 0, self.group[self.constants[path[0]] if path else part] - 1
            return UNKNOWN
        whole = self.types[self.types[a[0]][1][1]][0]
        if not self.own(variable) or len(path) > 1:
            return UNKNOWN
        if whole == ARRAY and path:  # a table: only constants are ever stored to it
            tables = [self.parts.get(v) if to == variable else None for to, v, _ in self.stores.get(variable, ())]
            if not tables or None in tables or any(v not in self.constants for t in tables for v in t):
                return UNKNOWN
            return min(self.constants[v] for t in tables for v in t), max(self.constants[v] for t in tables for v in t)
        if path and whole != VECTOR:
            return UNKNOWN
        if path and path[0] not in self.constants:
            return UNKNOWN
        wanted = self.constants[path[0]] if path else part
        low, high = [], []
        for to, value, block in self.stores.get(variable, ()):
            where = self.root_of(to)[1]
            if where and where[0] not in self.constants:
                return UNKNOWN
            if where and self.constants[where[0]] != wanted:
                continue
            r = self.range(value, None if where else wanted, block, depth, seen)
            low.append(r[0])
            high.append(r[1])
        return (min(low), max(high)) if low else UNKNOWN

    def outside(self):
        """(name, length, least, most) of every index not seen to lie in what it is an index of."""
        found = []
        for index, length, block, name in self.sites:
            if index in self.constants:
                low = high = self.constants[index]
            else:
                if self.above is None:
                    self.dominators()
                low, high = self.range(index, None, block)
            if low < 0 or high >= length:
                found.append((name, length, low, high))
        return found


def refused(data):
    """What is said of a module's every index not seen to lie in what it indexes."""
    lines = []
    for name, length, low, high in sorted(set(Module(data).outside())):
        said = "nothing bounds it" if (low, high) == UNKNOWN else "it can be %d to %d" % (low, high)
        lines.append("an index into the %d values of %s: %s" % (length, name, said))
    return lines


def modules(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] == b"NBPROG05":
        vertex, pixel = struct.unpack_from("<II", data, 8)
        row, stored = 64, 12
        places = {}
        for i in range(vertex + pixel):
            name = struct.unpack_from("<Q", data, row)[0]
            for v in range(stored):
                place = struct.unpack_from("<II", data, row + 16 + 8 * v)
                if place[1]:
                    places.setdefault(place, "%s %016x variant %d" % ("vertex" if i < vertex else "pixel", name, v))
            row += 16 + 8 * stored
        for (at, size), name in places.items():
            yield name, data[at:at + size]
    elif path.endswith(".spv"):
        yield path, data
    else:
        for name, words in re.findall(r"std::uint32_t g_spirv_(\w+)\[\] = \{([^}]*)\}", data.decode()):
            numbers = [int(w) for w in re.findall(r"\d+", words)]
            yield name, struct.pack("<%dI" % len(numbers), *numbers)


def main():
    wrong = False
    for path in [a for a in sys.argv[1:] if a != "--remove"]:
        shaders, lines = 0, []
        for name, data in modules(path):
            shaders += 1
            lines += ["%s: %s" % (name, line) for line in refused(data)]
        if shaders == 0:
            lines.append("no shader in it")
        print("\n".join(lines + ["spirv_index_check: %s: %d shaders, %d refused indices" % (os.path.basename(path), shaders, len(lines))]))
        if lines:
            wrong = True
            if "--remove" in sys.argv:
                os.remove(path)
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
