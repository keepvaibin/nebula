"""The ray tracer's GPU time a pass, as a table: reads the `[rt] pass times` lines a run with
`--rt-diagnose=rt-pass-times` writes (rt_walk.cpp RtWalk::read_pass_times, a line every 300 frames: the size, the parts
word, the frames' mean walk time, its passes and dependency levels, then each pass's mean time) and prints, a column a
size and parts word (1440p and 4K side by side), each pass's mean in ms over every line of that size, the walk's total,
and the passes' share of it.

    python -X utf8 -I tools/rt_pass_times.py run-1440p.log run-4k.log [--markdown] [--skip 1] [--budget-ms 8.3]

--skip drops each log's first lines of a size (default 1: the first 300 frames hold the stage's load and the shaders'
first use). A log with no line left is refused (exit 2: the run did not time, the diagnostic was not on, or it was
too short); --budget-ms refuses (exit 1) a column whose walk takes longer. The QA stops qa-pt-<stage>-q/k/ku (rtqa)
run 1800 frames at 1440p High, 4K High and 4K Ultra.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import sys
from dataclasses import dataclass, field

LINE = re.compile(
    r"\[rt\] pass times (?P<w>\d+)x(?P<h>\d+) parts 0x(?P<parts>[0-9A-Fa-f]+), mean of (?P<frames>\d+) frames: "
    r"walk (?P<walk>\d+\.\d+) ms \((?P<passes>\d+) passes in (?P<levels>\d+) levels\);(?P<rest>.*)$"
)
PASS = re.compile(r"\s*([a-z][a-z0-9-]*) (\d+\.\d+)")


@dataclass
class Column:
    """Every line of one size and parts word: the frames' weighted means."""

    width: int
    height: int
    parts: int
    frames: int = 0
    walk: float = 0.0  # ms x frames
    passes: int = 0
    levels: int = 0
    times: dict[str, float] = field(default_factory=dict)  # ms x frames, by pass

    @property
    def title(self) -> str:
        names = {1440: "1440p", 2160: "4K", 1080: "1080p", 720: "720p"}
        return f"{names.get(self.height, f'{self.height}p')} {self.width}x{self.height} 0x{self.parts:X}"

    def mean(self, name: str) -> float | None:
        return self.times[name] / self.frames if name in self.times and self.frames else None

    @property
    def walk_ms(self) -> float:
        return self.walk / self.frames if self.frames else 0.0


def parse(text: str) -> list[tuple[int, int, int, int, float, int, int, list[tuple[str, float]]]]:
    """Each pass-times line of a log: (width, height, parts, frames, walk ms, passes, levels, [(pass, ms)])."""
    found = []
    for raw in text.splitlines():
        match = LINE.search(raw)
        if not match:
            continue
        rest = match["rest"]
        pairs = [(name, float(ms)) for name, ms in PASS.findall(rest)]
        if PASS.sub("", rest).strip():
            raise ValueError(f"a pass-times line this tool cannot read: {raw.strip()}")
        found.append((int(match["w"]), int(match["h"]), int(match["parts"], 16), int(match["frames"]),
                      float(match["walk"]), int(match["passes"]), int(match["levels"]), pairs))
    return found


def steady(text: str, skip: int) -> list:
    """A log's lines past its first `skip` of each size and parts word."""
    seen: dict[tuple[int, int, int], int] = {}
    kept = []
    for line in parse(text):
        key = line[:3]
        seen[key] = seen.get(key, 0) + 1
        if seen[key] > skip:
            kept.append(line)
    return kept


def gather(texts: list[str], skip: int = 0) -> list[Column]:
    columns: dict[tuple[int, int, int], Column] = {}
    for text in texts:
        for width, height, parts, frames, walk, passes, levels, pairs in steady(text, skip):
            column = columns.setdefault((width, height, parts), Column(width, height, parts))
            column.frames += frames
            column.walk += walk * frames
            column.passes = max(column.passes, passes)
            column.levels = max(column.levels, levels)
            for name, ms in pairs:
                column.times[name] = column.times.get(name, 0.0) + ms * frames
    return sorted(columns.values(), key=lambda c: (c.height, c.width, c.parts))


def table(columns: list[Column], markdown: bool) -> str:
    order: list[str] = []
    for column in columns:
        for name in column.times:
            if name not in order:
                order.append(name)
    head = ["pass"] + [column.title for column in columns]
    rows = []
    for name in order:
        row = [name]
        for column in columns:
            mean = column.mean(name)
            row.append("-" if mean is None else f"{mean:.3f} ({100.0 * mean / column.walk_ms:.0f}%)" if column.walk_ms else f"{mean:.3f}")
        rows.append(row)
    rows.append(["passes' sum"] + [f"{sum(column.mean(n) or 0.0 for n in column.times):.3f}" for column in columns])
    rows.append(["walk"] + [f"{column.walk_ms:.3f}" for column in columns])
    rows.append(["passes / levels"] + [f"{column.passes} / {column.levels}" for column in columns])
    rows.append(["frames"] + [str(column.frames) for column in columns])
    if markdown:
        lines = ["| " + " | ".join(head) + " |", "|" + "|".join([" --- "] + [" ---: "] * len(columns)) + "|"]
        lines += ["| " + " | ".join(row) + " |" for row in rows]
        return "\n".join(lines)
    widths = [max(len(r[i]) for r in [head] + rows) for i in range(len(head))]
    out = [head] + rows
    return "\n".join("  ".join(cell.ljust(widths[i]) if i == 0 else cell.rjust(widths[i]) for i, cell in enumerate(r)) for r in out)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("logs", nargs="+", type=pathlib.Path)
    parser.add_argument("--markdown", action="store_true")
    parser.add_argument("--skip", type=int, default=1)
    parser.add_argument("--budget-ms", type=float, default=None)
    args = parser.parse_args(argv)
    texts = []
    for log in args.logs:
        text = log.read_text(encoding="utf-8", errors="replace")
        if not steady(text, args.skip):
            print(f"rt_pass_times: {log} holds no `[rt] pass times` line past the first {args.skip} (run with the "
                  f"diagnostic rt-pass-times, ray tracing on, 300 frames a line)", file=sys.stderr)
            return 2
        texts.append(text)
    columns = gather(texts, args.skip)
    print(table(columns, args.markdown))
    if args.budget_ms is not None:
        over = [column for column in columns if column.walk_ms > args.budget_ms]
        for column in over:
            print(f"rt_pass_times: {column.title}: walk {column.walk_ms:.3f} ms over the budget {args.budget_ms:.3f} ms",
                  file=sys.stderr)
        if over:
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
