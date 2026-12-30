#!/usr/bin/env python3
"""Reconstruct N9 runtime plaintext firmware sections from fw_plain_runtime.log.

Usage:
  python3 reconstruct_fw_plain_runtime.py fw_plain_runtime.log \
      --out-dir fw_plain_runtime --plain-dir plain_sections

Each section is written as secN_runtime.bin.  With --plain-dir (containing
secN_plain.bin from decrypt_wifi_fw.py), the runtime snapshot is compared
against the clean load-time plaintext.  Runtime self-modification (data/BSS,
relocations, heap/log buffers) is expected, so md5 normally differs.
"""
import argparse
import hashlib
import re
import sys
from pathlib import Path

# (index, load address, length) from the MTKW header of WIFI_RAM_CODE_6735
SECTIONS = [
    (0, 0x0006A000, 8304),
    (1, 0x0209F800, 18000),
    (2, 0xF0006000, 296016),
    (3, 0xF0054400, 104832),
]


def block_diff_stats(clean: bytes, runtime: bytes):
    nb = len(clean) // 16
    same = 0
    ranges = []
    start = None
    for b in range(nb):
        eq = clean[b * 16:(b + 1) * 16] == runtime[b * 16:(b + 1) * 16]
        if eq:
            same += 1
            if start is not None:
                ranges.append((start, b))
                start = None
        elif start is None:
            start = b
    if start is not None:
        ranges.append((start, nb))
    return same, nb, ranges


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--out-dir", default="fw_plain_runtime")
    ap.add_argument("--plain-dir", default="",
                    help="optional dir with host-decrypted secN_plain.bin for comparison")
    args = ap.parse_args()

    log_path = Path(args.log)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    by_section = {idx: {} for idx, _, _ in SECTIONS}
    current = None
    sec_hdr = re.compile(r"^#\s*SEC\s+(\d+)\s+base=([0-9a-fA-F]+)\s+size=(\d+)")
    word_re = re.compile(r"^([0-9a-fA-F]{8})=([0-9a-fA-F]{8})$")
    missing_headers = set()

    for raw in log_path.read_text(errors="ignore").splitlines():
        line = raw.strip()
        m = sec_hdr.match(line)
        if m:
            current = int(m.group(1))
            if current not in by_section:
                print(f"ERROR: unexpected section {current} in log", file=sys.stderr)
                sys.exit(1)
            continue
        m = word_re.match(line)
        if m and current is not None:
            by_section[current][int(m.group(1), 16)] = int(m.group(2), 16)

    for idx, base, length in SECTIONS:
        words = by_section[idx]
        expected_words = (length + 3) // 4
        missing = [a for a in range(base, base + length, 4) if a not in words]
        if len(words) < expected_words or missing:
            print(f"ERROR: section {idx} incomplete: words={len(words)} "
                  f"expected={expected_words} missing={len(missing)}", file=sys.stderr)
            missing_headers.add(idx)
            continue
        buf = bytearray(length)
        for i in range(0, length, 4):
            n = min(4, length - i)
            buf[i:i + n] = words[base + i].to_bytes(4, "little")[:n]
        out_path = out_dir / f"sec{idx}_runtime.bin"
        out_path.write_bytes(buf)
        print(f"section[{idx}] base=0x{base:08x} size={length} "
              f"md5={hashlib.md5(buf).hexdigest()} wrote={out_path}")

        if args.plain_dir:
            clean_path = Path(args.plain_dir) / f"sec{idx}_plain.bin"
            if not clean_path.exists():
                print(f"  WARN: clean plaintext not found: {clean_path}")
                continue
            clean = clean_path.read_bytes()
            if len(clean) != length:
                print(f"  WARN: clean size {len(clean)} != runtime size {length}")
                continue
            same, nb, ranges = block_diff_stats(clean, bytes(buf))
            print(f"  compare clean vs runtime: blocks_same={same}/{nb} "
                  f"diff_ranges={len(ranges)}")
            for s, e in ranges[:8]:
                print(f"    diff 0x{s * 16:x}..0x{e * 16:x}")
            if len(ranges) > 8:
                print(f"    ... {len(ranges) - 8} more ranges")

    if missing_headers:
        print("ERROR: incomplete runtime dump; keep the device in the same WMT/WiFi "
              "state and run dump_fw_plain_runtime_device.sh again", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
