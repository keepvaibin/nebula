"""Writes docs/modding/reference/lumakit/: one page for each LumaKit module, from the module's own source, and the
Modules table of the index.

  python -X utf8 -I tools/modding/lumakit_pages.py KIT [--out FOLDER] [--check]

KIT is LumaKit's folder (with source/). Each page has:
  - the module's intro: the page's own when it has one, else the line in INTROS;
  - "How the module works": the module's leading comment, without its "kit.<module>:" start;
  - the Declarations table and one section for each `pub` declaration (fn, task, struct, enum, let), in source order:
    its signature as declared (a whole struct or enum; a function without its body) and the comment just above it.
--check exits 1 when a page or the index differs from what it would write.
"""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
# The intro of a module whose page is new (an existing page keeps its own).
INTROS = {
    "debug": "What the game holds, read for tools: the scene's actors, the actor under the pointer, collision and "
             "gravity near a point, and wire shapes drawn in the world for a frame.",
    "player": "The player as a sandbox or a practice tool reads and moves them: where they are, how fast, and coins, "
              "star bits, health and air given as play gives them.",
    "ui.panel": "Panels in a corner of the screen in Nebula's own style: a title, values, bars, separators, key hints "
                "and text lines, shown over the HUD.",
}
# What the game does with a module's work that the module's source can't say: a section of its own on the page.
# ui.panel: the game draws the panels, and fits their rows (MODQA-026; NebulaPanelFit.hpp in Nebula).
GAME_SIDE = {
    "ui.panel": ("How wide a panel is",
                 "Every corner panel has the same steady width, 285 units or 32% of the screen's width, whichever is less, "
                 "so it never shifts as its rows change. A row that is wider is fitted inside the frame: a text is narrowed to 60% of its width at most, then cut short with an ellipsis; a "
                 "value keeps up to half the panel; keycaps narrow in the same way, and a keycap that still doesn't fit "
                 "isn't drawn. Nothing is drawn outside the frame. To show a whole text, keep it short or split it over "
                 "two `line` rows."),
}
# The docs are written in US spelling; the kit's comments are not always.
SPELLING = {"centred": "centered", "centre": "center", "colours": "colors", "colour": "color", "Colours": "Colors",
            "Colour": "Color", "behaviour": "behavior", "grey": "gray", "metres": "meters", "metre": "meter"}
KINDS = {"fn": "Function", "task": "Task", "struct": "Struct", "enum": "Enum", "let": "Constant"}
DECL = re.compile(r"^pub (fn|task|struct|enum|let) ([A-Za-z_][A-Za-z0-9_]*)")


def module_name(path):
    """source/player/state.lum -> player.state."""
    return ".".join(path.with_suffix("").parts)


def page_name(module):
    return module.replace(".", "-") + ".md"


def header(lines, module):
    """The module's leading comment as one paragraph, without its `kit.<module>:` start."""
    words = []
    start = 0
    while start < len(lines) and (lines[start].startswith("// SPDX-") or (start and not lines[start])):
        start += 1
    for line in lines[start:]:
        if not line.startswith("//"):
            break
        words.append(line[2:].strip())
    text = re.sub(r"\s+", " ", " ".join(w for w in words if w))
    text = re.sub(r"^kit\.%s:\s*" % re.escape(module), "", text)
    return text[:1].upper() + text[1:]


def declarations(lines):
    """Each pub declaration: (kind, name, signature, comment)."""
    out = []
    i = 0
    while i < len(lines):
        m = DECL.match(lines[i])
        if not m:
            i += 1
            continue
        kind, name = m.group(1), m.group(2)
        comment = []
        j = i - 1
        while j >= 0 and lines[j].startswith("//"):
            comment.insert(0, lines[j][2:].strip())
            j -= 1
        if kind in ("fn", "task"):
            sig, k = [], i
            while True:
                sig.append(lines[k])
                if lines[k].rstrip().endswith("{") or k + 1 >= len(lines):
                    break
                k += 1
            text = "\n".join(sig).rstrip()
            text = text[:-1].rstrip() if text.endswith("{") else text
            i = k + 1
        elif kind == "let":
            text = lines[i].rstrip()
            i += 1
        else:
            depth, k, body = 0, i, []
            while k < len(lines):
                body.append(lines[k].rstrip())
                depth += lines[k].count("{") - lines[k].count("}")
                if depth <= 0 and "{" in "".join(body):
                    break
                k += 1
            text = "\n".join(body)
            i = k + 1
        out.append((kind, name, text, " ".join(c for c in comment if c)))
    return out


def prose(text):
    """A comment as the docs write it: US spelling, a capital first letter."""
    for word, us in SPELLING.items():
        text = re.sub(r"\b%s\b" % word, us, text)
    return text[:1].upper() + text[1:]


def front(text):
    """A page's frontmatter intro, or None."""
    m = re.search(r'^intro: "(.*)"$', text, re.M)
    return m.group(1).replace('\\"', '"') if m else None


def page(module, source, intro):
    lines = source.split("\n")
    decls = declarations(lines)
    short = module
    gives = intro[:1].lower() + intro[1:]
    gives = gives if gives.endswith(".") else gives + "."
    out = [
        "---",
        f"title: kit.{module}",
        f"shortTitle: {short}",
        'intro: "%s"' % intro.replace('"', '\\"'),
        "contentType: reference",
        "---",
        "",
        f"## About kit.{module}",
        "",
        f"The `kit.{module}` module of LumaKit gives you {gives}",
        "",
        "To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:",
        "",
        "```lumascript",
        f"use kit.{module}",
        "```",
        "",
        "### How the module works",
        "",
        prose(header(lines, module)),
        "",
        "The module's source is `lumakit/source/%s.lum`." % module.replace(".", "/"),
        "",
        *([f"### {GAME_SIDE[module][0]}", "", GAME_SIDE[module][1], ""] if module in GAME_SIDE else []),
        "## Declarations",
        "",
        "| Name | Kind | Description |",
        "|---|---|---|",
    ]
    for kind, name, _, comment in decls:
        described = prose(comment).replace("|", "\\|")
        out.append(f"| [`{name}`](#{name.lower()}) | {KINDS[kind]} | {described} |")
    for kind, name, text, comment in decls:
        out += ["", f"### `{name}`", "", "```lumascript", text, "```"]
        if comment:
            out += ["", prose(comment)]
    out += ["", "## Further reading", "", "* [LumaKit reference](index.md)", "* [About LumaKit](../../concepts/lumakit.md)"]
    return "\n".join(out) + "\n"


def index(old, modules):
    """The index with its Modules table rewritten (every module, its intro as what it gives)."""
    rows = ["| Module | Gives |", "|---|---|"]
    for module, intro in modules:
        rows.append(f"| [`kit.{module}`]({page_name(module)}) | {intro[:1].lower() + intro[1:]} |")
    start = old.index("## Modules\n\n") + len("## Modules\n\n")
    end = old.index("\n\n## ", start)
    return old[:start] + "\n".join(rows) + old[end:]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kit", type=pathlib.Path)
    parser.add_argument("--out", type=pathlib.Path, default=ROOT / "docs" / "modding" / "reference" / "lumakit")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    source = args.kit / "source"
    pages = {}
    modules = []
    for path in sorted(source.rglob("*.lum")):
        module = module_name(path.relative_to(source))
        name = page_name(module)
        old = (args.out / name).read_text(encoding="utf-8") if (args.out / name).is_file() else ""
        intro = front(old) or INTROS.get(module)
        if intro is None:
            sys.exit(f"lumakit_pages.py: kit.{module} has no page and no intro in INTROS")
        pages[name] = page(module, path.read_text(encoding="utf-8").replace("\r\n", "\n"), intro)
        modules.append((module, intro))
    pages["index.md"] = index((args.out / "index.md").read_text(encoding="utf-8"), modules)
    stale = [n for n, text in pages.items() if not (args.out / n).is_file() or (args.out / n).read_text(encoding="utf-8") != text]
    if args.check:
        if stale:
            print("lumakit_pages.py: out of date: " + ", ".join(stale))
            return 1
        return 0
    for n in stale:
        (args.out / n).write_text(pages[n], encoding="utf-8", newline="\n")
    print(f"lumakit_pages.py: {len(stale)} of {len(pages)} pages written")
    return 0


if __name__ == "__main__":
    sys.exit(main())
