#!/usr/bin/env python3
"""
Offline decoder for ILCE-1 4.00 lens probe captures (src/lens-probe/lens_probe_ro.c).

  python tools/decode_lens_probe.py CAPTURE.bin             # fields and rejection checks
  python tools/decode_lens_probe.py A.bin B.bin [C.bin...]  # the same, plus differing bytes

Field meanings come from disassembly of the 4.00 CP image. "Checks" re-evaluate conditions found in
the lens startup code against captured data; they do not prove which branch the camera took.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

MAGIC = b"A1LENSP1"
VERSION = 1
HEADER = struct.Struct("<8s4I")
REGION = struct.Struct("<2I")
SAMPLE = struct.Struct("<Q2I")

STATUS = {
    0: "OK",
    1: "camera DMA functions not found",
    2: "DMA buffer allocation failed",
    3: "/dev/mem could not be opened",
    4: "DMA buffer could not be mapped",
    5: "CP code does not match stock 4.00",
}

RECORD_VA = 0x01AD5C70
REGION_NAMES = {
    RECORD_VA: "record",
    0x01486C20: "pointer",
    0x01486A00: "class",
    0x0148700C: "startup",
    0x0156E940: "status",
    0x010BC9E4: "body_version",
    0x0123CF98: "allowed",
    0x0011C000: "recorder",
    0x003AE68C: "code_accept",
    0x009894E4: "code_messages",
    0x00941B68: "code_rec_rx",
    0x0098AB64: "code_rec_tx",
}
# Stock contents of the code words that src/lens-tc/lens_tc_test.c can change.
STOCK_CODE = {
    "code_accept": bytes.fromhex("40f0f681"),
    "code_messages": bytes.fromhex("40780842"),
    "code_rec_rx": bytes.fromhex("48f2d403"),
    "code_rec_tx": bytes.fromhex("481ec0b2"),
}


def parse(raw: bytes) -> dict:
    """Return {"status": int, "samples": [{"t_us": int, "regions": {name: bytes or None}}]}."""
    if len(raw) < HEADER.size:
        raise ValueError("Lens probe capture is truncated")
    magic, version, status, n_regions, n_samples = HEADER.unpack_from(raw)
    if magic != MAGIC or version != VERSION:
        raise ValueError("Not a version 1 lens probe capture")
    if len(raw) < HEADER.size + n_regions * REGION.size:
        raise ValueError("Lens probe capture is truncated")
    regions = [REGION.unpack_from(raw, HEADER.size + i * REGION.size) for i in range(n_regions)]
    pos = HEADER.size + n_regions * REGION.size
    expected = pos + n_samples * (SAMPLE.size + sum(length for _va, length in regions))
    if len(raw) != expected:
        raise ValueError(f"Lens probe capture has {len(raw)} bytes, expected {expected}")
    samples = []
    for _ in range(n_samples):
        t_us, ok_mask, _zero = SAMPLE.unpack_from(raw, pos)
        pos += SAMPLE.size
        data = {}
        for i, (va, length) in enumerate(regions):
            data[REGION_NAMES.get(va, f"{va:#010x}")] = raw[pos : pos + length] if ok_mask >> i & 1 else None
            pos += length
        samples.append({"t_us": t_us, "regions": data})
    return {"status": status, "samples": samples}


def fields(regions: dict) -> dict:
    """Named values from one sample. Values from a region that was not read are None."""
    def u8(name, off):
        data = regions.get(name)
        return None if data is None else data[off]

    def u16(name, off):
        data = regions.get(name)
        return None if data is None else struct.unpack_from("<H", data, off)[0]

    def u32(name, off):
        data = regions.get(name)
        return None if data is None else struct.unpack_from("<I", data, off)[0]

    lens_type = u8("record", 34)
    record = regions.get("record")
    return {
        # Message 0x3F: id, one unknown byte, then the NUL-padded model name.
        "lens_name": None if record is None else record[379:443].split(b"\0")[0].decode("ascii", "replace"),
        "record_pointer": u32("pointer", 12),
        "attach_state": u32("class", 16),
        "lens_class": u32("class", 32),
        "startup_code": u32("startup", 0),
        "startup_step": u32("startup", 8),
        "error_byte": u8("status", 32),
        "lens_type": None if lens_type is None else lens_type & 3,
        "lens_version": u16("record", 36),
        "firmware_error": u8("record", 38),
        "lens_id": u16("record", 43),
        "msg4c_version": None if regions.get("record") is None else tuple(regions["record"][444:446]),
        "body_version": None if regions.get("body_version") is None else tuple(regions["body_version"][:2]),
        "msg4e_flags": u8("record", 452),
    }


def checks(regions: dict) -> dict[str, bool] | None:
    """Rejection conditions that captured data can settle, or None if there is no usable record."""
    record, body = regions.get("record"), regions.get("body_version")
    f = fields(regions)
    if record is None or body is None or f["record_pointer"] != RECORD_VA or not any(record[33:68]):
        return None
    return {
        "R1 lens type is not 1 or 2 (LENS UNKNOWN)": f["lens_type"] not in (1, 2),
        "R2 lens reports a firmware error (LENS FIRMERR)": f["firmware_error"] != 0,
        # Record bytes outlive a lens change, so message 0x4E only counts if this lens advertises it.
        # Message 1 lists supported messages: bit (n - 1) of the bytes from +1 stands for message n.
        "R3 message 0x4E bit 0 is set": bool(record[10] & 0x20 and f["msg4e_flags"] & 1),
        # The CP compares each byte separately rather than as one version number.
        "R4 message 0x4C version is above the body's": body[0] < record[444] or body[1] < record[445],
    }


def loaded_patches(regions: dict) -> list[str] | None:
    """lens-tc changes present in CP memory, or None if the capture did not read them."""
    if any(regions.get(name) is None for name in STOCK_CODE):
        return None
    return [name.removeprefix("code_") for name, stock in STOCK_CODE.items() if regions[name] != stock]


def messages(regions: dict) -> list[tuple[int, bool, int, int, bytes, bytes]]:
    """(message, allowed, times sent, times received, start of last sent, start of last received).

    The counts come from src/lens-tc/recorder.S and stay zero unless it is installed.
    """
    allowed, rec = regions.get("allowed"), regions.get("recorder")
    if allowed is None or rec is None:
        return []
    sent, received = struct.unpack_from("<128I", rec, 0), struct.unpack_from("<128I", rec, 0x200)
    return [
        (n, n < 100 and allowed[n] != 0, sent[n], received[n], rec[0xC00 + n * 8 :][:8], rec[0x400 + n * 16 :][:16])
        for n in range(128)
        if (n < 100 and allowed[n]) or sent[n] or received[n]
    ]


def stable_bytes(capture: dict, name: str) -> dict[int, int]:
    """Offsets in a region whose value was the same in every sample."""
    data = [s["regions"].get(name) for s in capture["samples"]]
    if not data or any(d is None for d in data):
        return {}
    return {i: column[0] for i, column in enumerate(zip(*data)) if len(set(column)) == 1}


def differences(captures: list[dict], name: str) -> list[tuple[int, list[int]]]:
    """Offsets that are steady within each capture but not equal across captures."""
    stable = [stable_bytes(c, name) for c in captures]
    common = set.intersection(*(set(s) for s in stable))
    return [(i, [s[i] for s in stable]) for i in sorted(common) if len({s[i] for s in stable}) > 1]


def _show(name: str, value) -> str:
    if value is None:
        return "not read"
    if isinstance(value, tuple):
        return ".".join(f"{v:02x}" for v in value)
    if isinstance(value, str):
        return repr(value)
    if name == "lens_version":
        return f"{value >> 8:x}.{value & 0xFF:02x}"
    return f"{value:#x} ({value})"


def report(capture: dict) -> str:
    status = capture["status"]
    lines = [f"status: {STATUS.get(status, status)}, samples: {len(capture['samples'])}"]
    if not capture["samples"]:
        return "\n".join(lines)
    per_sample = [fields(s["regions"]) for s in capture["samples"]]
    for name in per_sample[0]:
        seen = list(dict.fromkeys(_show(name, f[name]) for f in per_sample))
        lines.append(f"  {name:<15} {' -> '.join(seen)}")
    patches = loaded_patches(capture["samples"][-1]["regions"])
    if patches is not None:
        lines.append("  lens-tc patches loaded now: " + (", ".join(patches) or "none (stock code)"))
    table = messages(capture["samples"][-1]["regions"])
    if table:
        lines.append("  allowed messages: " + " ".join(f"{m[0]:02x}" for m in table if m[1]))
    if any(m[2] or m[3] for m in table):
        lines.append("  recorded since the recorder was installed (data may run into the next message):")
        lines.append("    msg allowed     sent received  last sent                last received")
        for n, ok, sent, received, tx, rx in table:
            lines.append(f"    {n:02x}  {'yes' if ok else 'NO ':<7} {sent:>8} {received:>8}  {tx.hex(' ')}  {rx.hex(' ')}")
    results = [checks(s["regions"]) for s in capture["samples"]]
    if any(r is None for r in results):
        lines.append("  No usable lens record in at least one sample; the checks were not evaluated.")
        return "\n".join(lines)
    for name in results[0]:
        hits = sum(r[name] for r in results)
        lines.append(f"  [{'MATCH' if hits else 'clear'}] {name}" + (f" in {hits}/{len(results)}" if hits else ""))
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Decode and compare ILCE-1 4.00 lens probe captures")
    ap.add_argument("captures", nargs="+", type=Path)
    args = ap.parse_args(argv)
    try:
        captures = [parse(p.read_bytes()) for p in args.captures]
    except (OSError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    for path, capture in zip(args.captures, captures):
        print(f"== {path}\n{report(capture)}\n")
    if len(captures) > 1:
        print("Bytes that are steady within each capture but differ between them, in the order given:")
        for name in ("record", "pointer", "class", "startup", "status", "body_version", "allowed"):
            for off, values in differences(captures, name):
                print(f"  {name:<12} +{off:<4} {'  '.join(f'{v:02x}' for v in values)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
