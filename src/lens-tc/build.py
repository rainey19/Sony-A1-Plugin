#!/usr/bin/env python3
"""Build the teleconverter test modules into firmware/diag/ and record them in firmware/manifest.json.

Usage: python src/lens-tc/build.py [--zig /path/to/zig]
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

from build import (  # noqa: E402
    audit_elf64_so, build_libdl_stub, encode_thumb_branch, find_zig, fmt_c_array, parse_elf32, run_zig,
)

ACTIONS = ("status", "apply", "af", "af-full", "remove", "record")  # index is LENS_TC_ACTION
MANIFEST = ROOT / "firmware" / "manifest.json"
RECORDER_VA, RECORDER_MAX = 0x00F41F88, 120


def update_manifest(name: str, size: int, digest: str) -> None:
    """Replace only this artifact's size and hash, leaving the rest of the file byte-identical."""
    raw = MANIFEST.read_bytes()
    pattern = rb'("%s": \{[^}]*?"size": )\d+([^}]*?"sha256": ")[0-9a-f]{64}' % name.encode()
    new, count = re.subn(pattern, rb"\g<1>%d\g<2>%s" % (size, digest.encode()), raw)
    if count != 1:
        raise RuntimeError(f"{name} entry not found in firmware/manifest.json")
    MANIFEST.write_bytes(new)


def build_recorder(zig: Path, work: Path, cache: Path) -> None:
    """Assemble recorder.S and write recorder.h: its bytes and the two branches that reach it."""
    obj, elf = work / "recorder.o", work / "recorder.elf"
    run_zig(zig, ["cc", "-target", "thumb-freestanding-eabi", "-mcpu=cortex_a9", "-mthumb",
                  "-c", str(HERE / "recorder.S"), "-o", str(obj)], cache)
    run_zig(zig, ["ld.lld", "-T", str(HERE / "recorder.ld"), "-nostdlib", "-o", str(elf), str(obj)], cache)
    sections, _loads, syms = parse_elf32(elf)
    va, code = sections[".text"]
    if va != RECORDER_VA or len(code) > RECORDER_MAX or not syms["rec_rx"] & syms["rec_tx"] & 1:
        raise RuntimeError(f"Unexpected recorder: va={va:#x} len={len(code)}")
    rx = encode_thumb_branch(0x00941B68, syms["rec_rx"] & ~1, False)
    tx = encode_thumb_branch(0x0098AB64, syms["rec_tx"] & ~1, True)
    code += bytes(-len(code) % 4)
    (work / "recorder.h").write_text(
        f"#define REC_VA 0x{RECORDER_VA:08X}u\n#define REC_RX_BRANCH 0x{rx:08X}u\n#define REC_TX_BRANCH 0x{tx:08X}u\n"
        + fmt_c_array("k_recorder", code) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--zig")
    zig = find_zig(ap.parse_args().zig)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cache = work / "cache"
        stub = build_libdl_stub(zig, work, cache)
        build_recorder(zig, work, cache)
        for number, action in enumerate(ACTIONS):
            out = ROOT / "firmware" / "diag" / f"a1-lens-tc-{action}.so"
            out.parent.mkdir(parents=True, exist_ok=True)
            run_zig(zig, [
                "cc", "-target", "aarch64-linux-gnu", "-shared", "-fPIC", "-nostdlib", "-Os",
                "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-sanitize=all",
                "-Wall", "-Wextra", "-Werror", "-s", f"-DLENS_TC_ACTION={number}", "-I", str(work),
                "-Wl,-z,now", "-Wl,-z,noexecstack", "-Wl,--no-undefined", "-Wl,-soname,libJit.so",
                "-o", str(out), str(HERE / "lens_tc_test.c"), str(stub),
            ], cache)
            out.chmod(0o644)
            audit = audit_elf64_so(out)
            update_manifest(f"lens_tc_{action.replace('-', '_')}", out.stat().st_size, hashlib.sha256(out.read_bytes()).hexdigest())
            print(f"{out.relative_to(ROOT)}: {audit}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
