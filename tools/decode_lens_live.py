#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read a1-lens-snap.bin from a diagnostic build (build.py --lens-live-log) and search it for known values.

Example: find a 16-bit field that is 3000 in entry 1 and 6000 in entry 3:
  decode_lens_live.py a1-lens-snap.bin --find 1=3000 3=6000
"""
from __future__ import annotations

import argparse
import struct
from pathlib import Path

MAGIC = b"A1LSNAP1"
LINE = 64


def snapshots(data: bytes):
    """Yield (entry, clock_ns, errors, {line address: 64 bytes}), with unchanged lines filled in."""
    if data[:8] != MAGIC:
        raise ValueError("not a lens snapshot file")
    memory: dict[int, bytes] = {}
    at = 8
    while at < len(data):
        if data[at:at + 4] != b"SNAP" or at + 32 > len(data):
            raise ValueError(f"bad snapshot header at {at:#x}")
        entry, errors, lines, clock = struct.unpack_from("<IIIQ", data, at + 4)
        at += 32
        if at + lines * (LINE + 4) > len(data):
            raise ValueError(f"snapshot {entry} is cut short")
        for _ in range(lines):
            memory[struct.unpack_from("<I", data, at)[0]] = data[at + 4:at + 4 + LINE]
            at += LINE + 4
        yield entry, clock, errors, dict(memory)


def count(data: bytes) -> int:
    try:
        return sum(1 for _ in snapshots(data))
    except ValueError:
        return 0


def find(snaps: dict[int, dict[int, bytes]], wanted: dict[int, int], size: int, tolerance: int = 0) -> list[int]:
    """Addresses whose little-endian value matches in every wanted entry."""
    hits: set[int] | None = None
    for entry, value in wanted.items():
        found = set()
        for base, line in snaps[entry].items():
            for off in range(0, LINE - size + 1):
                if abs(int.from_bytes(line[off:off + size], "little") - value) <= tolerance:
                    found.add(base + off)
        hits = found if hits is None else hits & found
    return sorted(hits or ())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("file", type=Path)
    parser.add_argument("--find", nargs="+", metavar="ENTRY=VALUE")
    parser.add_argument("--size", type=int, choices=(1, 2, 4), default=2, help="field size in bytes")
    parser.add_argument("--tolerance", type=int, default=0)
    args = parser.parse_args()
    snaps = {}
    for entry, clock, errors, memory in snapshots(args.file.read_bytes()):
        snaps[entry] = memory
        if not args.find:
            print(f"entry {entry}: clock {clock // 10**9}, {len(memory)} lines, {errors} read errors")
    if args.find:
        wanted = {int(k): int(v, 0) for k, v in (item.split("=") for item in args.find)}
        for address in find(snaps, wanted, args.size, args.tolerance):
            print(f"{address:#010x}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
