"""No raster row that does nothing: each row of data/rt_materials.tsv marked `traced raster` (a blended overlay left to
the game's raster, drawn over the traced picture) must name a material the game draws blended.

The tracer leaves a raster look to the game only on a blended draw (rt_glue.cpp: a draw that blends, or writes no
depth); an opaque draw with the mark is traced as an ordinary solid, the mark read and ignored, no line in the log
(RTAAA-005: the Starshroom's windows). This check reads the cook's census (`nebula-import rt-census DISC OUT
census.tsv`: a record a row, its blend in column 13, 0 opaque, by rt_measure.rs CENSUS_HEAD) against the table's
raster rows, matched as the cook matches them (hit_record.rs name_matches: the model's stem exactly, the material's
name exactly or by its head before a trailing *, both case-blind), and refuses:

  opaque  a raster row matching a record cooked opaque (blend 0): the mark does nothing there
  none    a raster row matching no record of the census: it names nothing the game draws

    python -X utf8 -I tools/rt_raster_rows.py CENSUS.tsv [--materials crates/nebula-import/data/rt_materials.tsv]

Exit 1 when a row is refused, 2 when the census cannot be read; 0 otherwise. (The cook's blend reads a fading
material as opaque where the renderer blends it, so a refusal is a row to look at, never a row that passes wrongly.)
"""
from __future__ import annotations

import argparse
import pathlib
import sys
from dataclasses import dataclass

ROOT = pathlib.Path(__file__).resolve().parent.parent
MATERIALS = ROOT / "crates" / "nebula-import" / "data" / "rt_materials.tsv"
CENSUS_MODEL, CENSUS_MATERIAL, CENSUS_BLEND, CENSUS_COLUMNS = 0, 1, 12, 25


@dataclass(frozen=True)
class RasterRow:
    line: int
    model: str
    material: str


@dataclass(frozen=True)
class Record:
    model: str
    material: str
    blend: int


def name_matches(pattern: str, name: str) -> bool:
    pattern, name = pattern.strip().lower(), name.lower()
    return name.startswith(pattern[:-1]) if pattern.endswith("*") else pattern == name


def raster_rows(text: str) -> list[RasterRow]:
    rows, head = [], None
    for number, raw in enumerate(text.splitlines(), 1):
        if not raw.strip() or raw.startswith("#"):
            continue
        cells = raw.split("\t")
        if head is None:
            head = cells
            if "traced" not in head:
                raise ValueError("rt_materials.tsv: no `traced` column in its header")
            continue
        at = head.index("traced")
        if len(cells) > at and cells[at].strip().lower() == "raster":
            rows.append(RasterRow(number, cells[0].strip(), cells[1].strip()))
    return rows


def census(text: str) -> list[Record]:
    records = []
    for number, raw in enumerate(text.splitlines(), 1):
        if not raw.strip() or raw.startswith("model\t"):
            continue
        cells = raw.split("\t")
        if len(cells) < CENSUS_COLUMNS:
            raise ValueError(f"census line {number}: {len(cells)} columns, the census has {CENSUS_COLUMNS}")
        records.append(Record(cells[CENSUS_MODEL], cells[CENSUS_MATERIAL], int(cells[CENSUS_BLEND])))
    return records


def judge(rows: list[RasterRow], records: list[Record]) -> list[str]:
    faults = []
    for row in rows:
        matched = [r for r in records if r.model.lower() == row.model.lower() and name_matches(row.material, r.material)]
        if not matched:
            faults.append(f"none: line {row.line} {row.model} {row.material}: matches no record of the census")
            continue
        opaque = sorted({r.material for r in matched if r.blend == 0})
        if opaque:
            faults.append(f"opaque: line {row.line} {row.model} {row.material}: cooked opaque ({', '.join(opaque)}); "
                          f"the tracer traces it as a solid and the raster mark does nothing")
    return faults


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("census", type=pathlib.Path)
    parser.add_argument("--materials", type=pathlib.Path, default=MATERIALS)
    args = parser.parse_args(argv)
    try:
        records = census(args.census.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        print(f"rt_raster_rows: {error}", file=sys.stderr)
        return 2
    if not records:
        print(f"rt_raster_rows: {args.census} holds no record", file=sys.stderr)
        return 2
    rows = raster_rows(args.materials.read_text(encoding="utf-8"))
    faults = judge(rows, records)
    for fault in faults:
        print(f"REFUSED {fault}")
    print(f"rt_raster_rows: {len(rows)} raster rows over {len(records)} records, {len(faults)} refused")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
