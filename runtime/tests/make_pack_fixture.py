# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Writes runtime/tests/pack-fixture.lumas, the .lumas modpack the runtime's and the importer's tests read: pack.json
first, then two member .luma files stored (method 0) under mods/, as the .lumas form has them (CONTRACT-M1-M2 6).
"pack-alpha" is required and on by default; "pack-beta" is optional and off by default. The pack plays from its own
saves. Run it again only when the form changes: the file is checked in, byte for byte the same each run."""

import hashlib
import json
import pathlib
import struct
import zlib


def zip_bytes(entries):
    """Stored entries in the given order, times 0, MS-DOS made-by: the layout luma-validate's tests write."""
    out = bytearray()
    central = bytearray()
    for name, data in entries:
        crc = zlib.crc32(data) & 0xFFFFFFFF
        offset = len(out)
        raw = name.encode("utf-8")
        out += struct.pack("<IHHHIIIIHH", 0x04034B50, 20, 0, 0, 0, crc, len(data), len(data), len(raw), 0)
        out += raw + data
        central += struct.pack("<IHHHHIIIIHHHHHII", 0x02014B50, 20, 20, 0, 0, 0, crc, len(data), len(data), len(raw), 0, 0, 0, 0, 0, offset)
        central += raw
    start = len(out)
    out += central
    out += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(entries), len(entries), len(central), start, 0)
    return bytes(out)


def member(mod_id, name):
    manifest = {
        "format": "1.0",
        "id": mod_id,
        "version": "1.0.0",
        "name": name,
        "summary": "A member of the test pack.",
        "authors": ["keepvaibin"],
        "game": {"id": "RMG"},
    }
    return zip_bytes([("luma.json", (json.dumps(manifest, indent=2) + "\n").encode("utf-8"))])


def main():
    alpha = member("pack-alpha", "Pack Alpha")
    beta = member("pack-beta", "Pack Beta")
    sha = lambda data: hashlib.sha256(data).hexdigest()
    pack = {
        "format": "1.0",
        "id": "test-pack",
        "name": "Test Pack",
        "version": "1.0.0",
        "summary": "A pack made to test the install.",
        "authors": ["keepvaibin"],
        "game": {"id": "RMG"},
        "saves": "own",
        "mods": [
            {"id": "pack-alpha", "version": "1.0.0", "file": "mods/pack-alpha.luma", "sha256": sha(alpha), "required": True,
             "enabled_by_default": True, "role": "Base"},
            {"id": "pack-beta", "version": "1.0.0", "file": "mods/pack-beta.luma", "sha256": sha(beta), "required": False,
             "enabled_by_default": False, "role": "Optional"},
        ],
    }
    data = zip_bytes([
        ("pack.json", (json.dumps(pack, indent=2) + "\n").encode("utf-8")),
        ("mods/pack-alpha.luma", alpha),
        ("mods/pack-beta.luma", beta),
    ])
    (pathlib.Path(__file__).resolve().parent / "pack-fixture.lumas").write_bytes(data)


if __name__ == "__main__":
    main()
