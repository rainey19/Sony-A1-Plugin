#!/usr/bin/env python3
"""Build the read-only lens probe into firmware/diag/ and record its hash in firmware/manifest.json.

Usage: python src/lens-probe/build.py [--zig /path/to/zig]
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "src" / "unified"))

from build import audit_elf64_so, build_libdl_stub, find_zig, run_zig  # noqa: E402

OUT = ROOT / "firmware" / "diag" / "a1-lens-probe-ro.so"
MANIFEST = ROOT / "firmware" / "manifest.json"


def update_manifest(size: int, digest: str) -> None:
    """Replace only this artifact's size and hash, leaving the rest of the file byte-identical."""
    raw = MANIFEST.read_bytes()
    pattern = rb'("lens_probe_ro": \{[^}]*?"size": )\d+([^}]*?"sha256": ")[0-9a-f]{64}'
    new, count = re.subn(pattern, rb"\g<1>%d\g<2>%s" % (size, digest.encode()), raw)
    if count != 1:
        raise RuntimeError("lens_probe_ro entry not found in firmware/manifest.json")
    MANIFEST.write_bytes(new)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--zig")
    zig = find_zig(ap.parse_args().zig)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cache = work / "cache"
        stub = build_libdl_stub(zig, work, cache)
        run_zig(zig, [
            "cc", "-target", "aarch64-linux-gnu", "-shared", "-fPIC", "-nostdlib", "-Os",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-sanitize=all",
            "-Wall", "-Wextra", "-Werror", "-s",
            "-Wl,-z,now", "-Wl,-z,noexecstack", "-Wl,--no-undefined", "-Wl,-soname,libJit.so",
            "-o", str(OUT), str(HERE / "lens_probe_ro.c"), str(stub),
        ], cache)
    audit = audit_elf64_so(OUT)
    update_manifest(OUT.stat().st_size, hashlib.sha256(OUT.read_bytes()).hexdigest())
    print(f"{OUT.relative_to(ROOT)}: {audit}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
